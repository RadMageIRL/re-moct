// cue_playlist_test - CUE virtual tracks as ordinary playlist rows.
//
// The REAL PlaylistManager and the REAL settings file code (Config.cpp), on a
// generated album. A virtual track is identified by its path alone, like every
// other row, so what has to hold is that the path survives everything a row
// goes through:
//   - add: one row per track (the tracks of one file must not collapse into
//     one), a second add of the same track adds nothing, titles and lengths
//     come from the sheet;
//   - order: next, previous, repeat and shuffle walk virtual rows like files,
//     and the "what plays next" resolver hands a virtual path to the preloader;
//   - playlist files: M3U, PLS and XSPF written and read back give the same
//     rows; a sheet that has gone is counted as missing, not silently dropped;
//   - the settings file: the saved session, favourites and recents carry the
//     path through a save and a load, "=" and "#" included.
//
// Device-free, both systems. Works in a folder of its own.

#define CUEFIX_WAV_ONLY
#include "cue_fixture.h"

#include "Config.h"
#include "CueResolve.h"
#include "NextArm.h"
#include "PlaylistManager.h"

#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>
#include <vector>

static int g_fail = 0;
static int g_checks = 0;
#define CHECK(cond, ...) do {                                                 \
    ++g_checks;                                                               \
    if (!(cond)) {                                                            \
        ++g_fail;                                                             \
        std::printf("FAIL %s:%d  %s\n  ", __FILE__, __LINE__, #cond);         \
        std::printf(__VA_ARGS__);                                             \
        std::printf("\n");                                                    \
    }                                                                         \
} while (0)

using cuefix::join;
static std::string g_dir, g_cue, g_wav, g_plain;

static const char kSheet[] =
    "PERFORMER \"The Counters\"\r\nTITLE \"Counting Up\"\r\n"
    "FILE \"image.wav\" WAVE\r\n"
    "  TRACK 01 AUDIO\r\n    TITLE \"One\"\r\n    INDEX 01 00:00:00\r\n"
    "  TRACK 02 AUDIO\r\n    TITLE \"Two\"\r\n    PERFORMER \"Guest\"\r\n    INDEX 01 00:02:00\r\n"
    "  TRACK 03 AUDIO\r\n    TITLE \"Three\"\r\n    INDEX 01 00:05:00\r\n"
    "  TRACK 04 AUDIO\r\n    TITLE \"Four\"\r\n    INDEX 01 00:07:37\r\n";

static std::string V(int n) { return cue::makePath(g_cue, n); }

static void test_add() {
    PlaylistManager pm;
    const std::size_t a = pm.addTrack(V(2));
    CHECK(a == 0 && pm.size() == 1, "one row");
    CHECK(pm.at(0).path == V(2), "the row's path is the virtual path");
    CHECK(pm.at(0).display_title == "Guest - Two", "%s", pm.at(0).display_title.c_str());
    CHECK(pm.at(0).duration_sec == 3, "%d s", pm.at(0).duration_sec);
    CHECK(pm.addTrack(V(2)) == 0 && pm.size() == 1, "the same track again adds nothing");
    CHECK(pm.addTrack(V(1)) == 1 && pm.addTrack(V(3)) == 2 && pm.addTrack(V(4)) == 3 && pm.size() == 4,
          "four tracks of one file are four rows, got %zu", pm.size());
    CHECK(pm.at(1).display_title == "The Counters - One", "%s", pm.at(1).display_title.c_str());
    CHECK(pm.addTrack(g_wav) == 4 && pm.size() == 5, "and the file itself is a fifth, different row");
    CHECK(pm.at(3).duration_sec == 4, "the last track runs to the end of the file: %d s", pm.at(3).duration_sec);
#ifdef _WIN32
    std::string upper = V(3);
    for (char& c : upper) if (c >= 'a' && c <= 'z') { c = (char)(c - 'a' + 'A'); break; }
    CHECK(pm.addTrack(upper) == 2 && pm.size() == 5, "another spelling of the same path is the same row");
#endif
    // A track whose sheet is not there still becomes a row (a restored session
    // keeps its rows), with a title that says what it was.
    PlaylistManager gone;
    const std::string lost = cue::makePath(join(g_dir, "lost album.cue"), 7);
    CHECK(gone.addTrack(lost) == 0 && gone.size() == 1 && gone.at(0).display_title == "lost album [7]",
          "%s", gone.size() ? gone.at(0).display_title.c_str() : "?");
    CHECK(gone.at(0).duration_sec == 0, "no length without a sheet");

    // The whole album.
    PlaylistManager al;
    int added = -1;
    CHECK(al.addCueAlbum(g_cue, &added) == 0 && added == 4 && al.size() == 4, "album add: %d rows", added);
    for (int i = 0; i < 4; ++i) CHECK(al.at((size_t)i).path == V(i + 1), "album order %d", i + 1);
    CHECK(al.addCueAlbum(g_cue, &added) == 0 && added == 0 && al.size() == 4, "the album again adds nothing");
    al.addTrack(g_plain);
    CHECK(al.addCueAlbum(g_cue, &added) == 0 && al.size() == 5, "first row of the album is reported");
    PlaylistManager none;
    CHECK(none.addCueAlbum(join(g_dir, "absent.cue"), &added) == std::string::npos && added == 0 && none.empty(), "no sheet, no rows");
    // An album with one track missing: the tracks that can be played are added.
    const std::string part = join(g_dir, "part.cue");
    cuefix::writeText(part, "FILE \"image.wav\" WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n"
                            "FILE \"gone.wav\" WAVE\nTRACK 02 AUDIO\nINDEX 01 00:00:00\n");
    PlaylistManager pt;
    CHECK(pt.addCueAlbum(part, &added) == 0 && added == 1 && pt.size() == 1, "one of two");
}

static void test_order() {
    PlaylistManager pm;
    pm.addCueAlbum(g_cue);
    CHECK(pm.selectAt(0) && pm.currentPath().value_or("") == V(1), "select");
    CHECK(pm.peekNext().value_or("") == V(2), "peek");
    CHECK(resolveNextPath(pm) == V(2), "a virtual track is handed to the preloader: %s", resolveNextPath(pm).c_str());
    CHECK(pm.next().value_or("") == V(2) && pm.next().value_or("") == V(3), "next");
    CHECK(pm.previous().value_or("") == V(2), "previous");
    pm.selectAt(3);
    CHECK(!pm.peekNext().has_value() && resolveNextPath(pm).empty(), "nothing after the last track");
    pm.setRepeat(RepeatMode::All);
    CHECK(pm.peekNext().value_or("") == V(1) && resolveNextPath(pm) == V(1), "repeat all wraps to track 1");
    pm.setRepeat(RepeatMode::One);
    CHECK(resolveNextPath(pm).empty(), "repeat one arms nothing");
    pm.setRepeat(RepeatMode::Off);
    // The queue beats the playlist, with a virtual track at its head.
    PlaylistEntry q; q.path = V(4); q.display_title = "x"; q.duration_sec = 1;
    pm.selectAt(0);
    pm.queueAdd(q);
    CHECK(resolveNextPath(pm) == V(4), "queue head");
    pm.queueClear();
    // Shuffle: every track once, none twice.
    for (int round = 0; round < 20; ++round) {
        PlaylistManager sh;
        sh.addCueAlbum(g_cue);
        sh.selectAt((size_t)(round % 4));
        sh.setShuffle(true);
        std::set<std::string> seen;
        seen.insert(sh.currentPath().value_or(""));
        for (int i = 0; i < 3; ++i) {
            const auto n = sh.next();
            CHECK(n.has_value(), "shuffle step %d", i);
            if (n) seen.insert(*n);
        }
        CHECK(seen.size() == 4 && seen.count(V(1)) && seen.count(V(2)) && seen.count(V(3)) && seen.count(V(4)),
              "shuffle round %d visited %zu tracks", round, seen.size());
        CHECK(!sh.next().has_value(), "and then the list is over");
    }
    // Sorting and removing keep virtual rows intact.
    PlaylistManager so;
    so.addCueAlbum(g_cue);
    so.selectAt(2);
    so.sortBy(PlaylistManager::SortMode::Title);
    CHECK(so.size() == 4 && so.currentPath().value_or("") == V(3), "the playing row survives a sort");
    so.removeAt(0);
    CHECK(so.size() == 3, "remove");
}

static void roundTrip(const char* ext) {
    PlaylistManager pm;
    pm.addTrack(g_plain);
    pm.addCueAlbum(g_cue);
    const std::string file = join(g_dir, std::string("saved.") + ext);
    CHECK(pm.savePlaylist(file), "%s saved", ext);
    PlaylistManager back;
    const int n = back.loadPlaylist(file);
    CHECK(n == 5 && back.size() == 5, "%s: %d rows loaded", ext, n);
    CHECK(back.lastLoadMissing() == 0, "%s: nothing missing", ext);
    for (std::size_t i = 0; i < pm.size() && i < back.size(); ++i) {
        CHECK(back.at(i).path == pm.at(i).path, "%s row %zu path: %s", ext, i, back.at(i).path.c_str());
        CHECK(back.at(i).display_title == pm.at(i).display_title, "%s row %zu title", ext, i);
        CHECK(back.at(i).duration_sec == pm.at(i).duration_sec, "%s row %zu length", ext, i);
    }
}

static void test_playlist_files() {
    roundTrip("m3u");
    roundTrip("m3u8");
    roundTrip("pls");
    roundTrip("xspf");
    // Lines written by hand: a relative virtual path, and a sheet named as an entry.
    const std::string hand = join(g_dir, "hand.m3u");
    cuefix::writeText(hand, "#EXTM3U\nimage.cue#cue=03\nplain.wav\nimage.cue\nnotes.txt\nimage.cue#cue=99\n");
    PlaylistManager pm;
    const int n = pm.loadPlaylist(hand);
    CHECK(pm.size() == 5, "%zu rows (track 3, the file, the other three of the album)", pm.size());
    CHECK(pm.size() == 5 && pm.at(0).path == V(3) && pm.at(1).path == g_plain && pm.at(2).path == V(1) &&
          pm.at(3).path == V(2) && pm.at(4).path == V(4), "order");
    CHECK(n >= 5, "%d", n);
    // The sheet goes away: its tracks are counted as missing, the file still loads.
    const std::string moved = join(g_dir, "moved.cue");
    cuefix::writeText(moved, kSheet);
    PlaylistManager w;
    w.addTrack(g_plain);
    w.addCueAlbum(moved);
    const std::string file = join(g_dir, "moved.m3u");
    CHECK(w.savePlaylist(file) && w.size() == 5, "saved");
    std::filesystem::remove(cuefix::toFs(moved));
    cue::clearCache();
    PlaylistManager back;
    back.loadPlaylist(file);
    CHECK(back.size() == 1 && back.at(0).path == g_plain, "%zu rows", back.size());
    CHECK(back.lastLoadMissing() == 4, "%d missing", back.lastLoadMissing());
}

static void test_folder_add() {
    const std::string folder = join(g_dir, "folder");
    std::filesystem::create_directories(cuefix::toFs(folder));
    cuefix::writeWav(join(folder, "image.wav"), cuefix::counterPcm(44100 * 9), 44100);
    cuefix::writeWav(join(folder, "other.wav"), cuefix::counterPcm(44100), 44100);
    cuefix::writeText(join(folder, "image.cue"), kSheet);
    cuefix::writeText(join(folder, "broken.cue"), "nothing here\n");
    // As it always was: the audio files, the sheets ignored.
    cue::sheetsPreferredSetting().store(false);
    PlaylistManager plain;
    plain.addDirectory(folder);
    CHECK(plain.size() == 2 && plain.at(0).path == join(folder, "image.wav") && plain.at(1).path == join(folder, "other.wav"),
          "default folder add: %zu rows", plain.size());
    // With the setting: the sheet's tracks stand for the file it covers, the
    // other file stays, a sheet that does not resolve changes nothing.
    cue::sheetsPreferredSetting().store(true);
    PlaylistManager pref;
    pref.addDirectory(folder);
    cue::sheetsPreferredSetting().store(false);
    CHECK(pref.size() == 5, "%zu rows", pref.size());
    std::set<std::string> got;
    for (std::size_t i = 0; i < pref.size(); ++i) got.insert(pref.at(i).path);
    CHECK(!got.count(join(folder, "image.wav")), "the covered file is left out");
    CHECK(got.count(join(folder, "other.wav")) == 1, "the other file stays");
    for (int i = 1; i <= 4; ++i) CHECK(got.count(cue::makePath(join(folder, "image.cue"), i)) == 1, "track %d", i);
}

static void test_settings() {
#ifdef _WIN32
    SetEnvironmentVariableW(L"APPDATA", utf8_to_wide(g_dir).c_str());
#else
    setenv("HOME", g_dir.c_str(), 1);
    setenv("XDG_CONFIG_HOME", join(g_dir, ".config").c_str(), 1);
#endif
    const std::string cp = DigiConfig::configPath();
    CHECK(cp.find(g_dir.substr(g_dir.size() > 12 ? g_dir.size() - 12 : 0)) != std::string::npos,
          "settings go to the test folder: %s", cp.c_str());
    if (cp.find("remoct_cue_playlist_test") == std::string::npos) return;   // never the user's own file
    {
        DigiConfig a;
        a.playlist_paths   = { g_plain, V(1), V(2), V(3), V(4) };
        a.playlist_current = 3;
        a.addFavTrack(V(2));
        a.addRecentTrack(V(4));
        a.cue_hide_sources = true;
        a.cue_encoding     = "shift_jis";
        a.save();
    }
    DigiConfig b;
    b.load();
    CHECK(b.playlist_paths.size() == 5, "%zu session rows", b.playlist_paths.size());
    if (b.playlist_paths.size() == 5) {
        CHECK(b.playlist_paths[0] == g_plain, "row 0");
        for (int i = 1; i <= 4; ++i) CHECK(b.playlist_paths[(size_t)i] == V(i), "session row %d: %s", i, b.playlist_paths[(size_t)i].c_str());
    }
    CHECK(b.playlist_current == 3, "current row");
    CHECK(b.isFav(V(2)) && !b.isFav(V(3)), "favourite");
    CHECK(!b.recent_tracks.empty() && b.recent_tracks[0] == V(4), "recent");
    CHECK(b.cue_hide_sources && b.cue_encoding == "shift_jis", "the two cue settings");
    // The restored session, added as main.cpp adds it, plays from the same rows.
    PlaylistManager pm;
    for (const std::string& p : b.playlist_paths) pm.addTrack(p);
    CHECK(pm.size() == 5 && pm.selectAt(b.playlist_current) && pm.currentPath().value_or("") == V(3), "restored row");
    CHECK(pm.at(3).display_title == "The Counters - Three" && pm.at(3).duration_sec == 2, "restored title and length");
    // Defaults: a settings file from before knows neither key.
    cuefix::writeText(cp, "volume=1\n");
    DigiConfig c;
    c.load();
    CHECK(!c.cue_hide_sources && c.cue_encoding == "auto", "defaults");
}

int main() {
    g_dir   = cuefix::makeWorkDir("cue_playlist_test");
    g_cue   = join(g_dir, "image.cue");
    g_wav   = join(g_dir, "image.wav");
    g_plain = join(g_dir, "plain.wav");
    cuefix::writeWav(g_wav, cuefix::counterPcm(44100 * 12 + 100), 44100);
    cuefix::writeWav(g_plain, cuefix::counterPcm(44100 * 2), 44100);
    cuefix::writeText(g_cue, kSheet);
    cuefix::writeText(join(g_dir, "notes.txt"), "text");

    test_add();
    test_order();
    test_playlist_files();
    test_folder_add();
    test_settings();

    cue::clearCache();
    cuefix::removeWorkDir(g_dir);
    if (g_fail == 0)
        std::printf("cue_playlist_test: ALL PASS (%d checks)\n", g_checks);
    else
        std::printf("cue_playlist_test: %d FAILURE(S) of %d checks\n", g_fail, g_checks);
    return g_fail != 0 ? 1 : 0;
}
