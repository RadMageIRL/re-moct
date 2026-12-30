// settings_merge_test - one settings file, several processes (SettingsMerge.h and
// DigiConfig::save/adopt). Experimental (detachable engine, step F2c).
//
//   1. The rule by itself: scalars, lists by entry, both sides changed, removed,
//      added, what an attached interface may not write.
//   2. A single writer writes what it always wrote.
//   3. Two holders of the file: neither undoes the other; adopt() takes over what
//      the other wrote and keeps what is not saved yet.
//   4. A protected secret that did not change keeps its bytes.
//   5. Several threads, each with settings of its own, all saving at once: nothing
//      is lost and the file is whole at every moment.
//
// The settings folder is a temporary one, by the variable configPath() reads; the
// test ends before it writes anything when that did not work.

#include "Config.h"
#include "SettingsMerge.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#  include <windows.h>
#else
#  include <unistd.h>
#endif

namespace fs = std::filesystem;

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static std::string readFile(const std::string& p) { std::ifstream f(p); std::ostringstream o; o << f.rdbuf(); return o.str(); }
static bool hasLine(const std::string& text, const std::string& line) { return ("\n" + text).find("\n" + line + "\n") != std::string::npos; }
static int  countOf(const std::string& text, const std::string& what) { int n = 0; for (std::size_t i = text.find(what); i != std::string::npos; i = text.find(what, i + 1)) ++n; return n; }

static void rule() {
    using settingsmerge::merge;
    // Nobody touched anything; one side did; both did.
    CHECK(merge("a=1\n", "a=1\n", "a=1\n", false) == "a=1\n");
    CHECK(merge("a=1\n", "a=1\n", "a=2\n", false) == "a=2\n");
    CHECK(merge("a=1\n", "a=3\n", "a=1\n", false) == "a=3\n");
    CHECK(merge("a=1\n", "a=3\n", "a=2\n", false) == "a=3\n");
    // A key that came or went on either side.
    CHECK(merge("a=1\n", "a=1\n", "a=1\nb=2\n", false) == "a=1\nb=2\n");
    CHECK(merge("a=1\nb=2\n", "a=1\nb=2\n", "a=1\n", false) == "a=1\n");
    CHECK(merge("a=1\nb=2\n", "a=1\n", "a=1\nb=2\n", false) == "a=1\n");
    CHECK(merge("a=1\n", "a=1\nb=2\n", "a=1\n", false) == "a=1\nb=2\n");
    // Line ends of either kind, no line end at the end, empty lines, '=' in a value.
    CHECK(merge("a=1\r\n", "a=1\n", "a=1\r\n\r\nb=x=y", false) == "a=1\nb=x=y\n");
    CHECK(merge("", "", "", false).empty());
    // Lists by entry: each added one, each keeps both.
    CHECK(merge("fav=1\n", "fav=1\nfav=2\n", "fav=1\nfav=3\n", false) == "fav=1\nfav=2\nfav=3\n");
    CHECK(merge("fav=1\nfav=2\n", "fav=2\n", "fav=1\nfav=2\nfav=3\n", false) == "fav=2\nfav=3\n");       // I removed 1, they added 3
    CHECK(merge("fav=1\nfav=2\n", "fav=1\nfav=2\nfav=4\n", "fav=2\n", false) == "fav=2\nfav=4\n");       // they removed 1, I added 4
    CHECK(merge("recent=1\n", "recent=2\nrecent=1\n", "recent=3\nrecent=1\n", false) == "recent=3\nrecent=2\nrecent=1\n");
    // An entry is named by its address or file, not by what stands behind it.
    CHECK(merge("station=u\tA\n", "station=u\tB\nstation=v\n", "station=u\tA\nstation=w\n", false) == "station=u\tB\nstation=v\nstation=w\n");
    CHECK(merge("station=u\tA\n", "station=u\tA\nstation=v\n", "station=u\tC\n", false) == "station=u\tC\nstation=v\n");
    CHECK(merge("book=/a|b.m4b|10\n", "book=/c.m4b|0\nbook=/a|b.m4b|10\n", "book=/a|b.m4b|77.5\n", false) == "book=/c.m4b|0\nbook=/a|b.m4b|77.5\n");
    CHECK(merge("stat=/a|3|100\n", "stat=/a|3|100\nstat=/b|1|5\n", "stat=/a|4|200\n", false) == "stat=/a|4|200\nstat=/b|1|5\n");
    CHECK(merge("pod_ep=x\t5\t0\npod_ep=y\t1\t0\n", "pod_ep=x\t5\t1\npod_ep=y\t1\t0\n", "pod_ep=x\t5\t0\npod_ep=y\t9\t0\n", false) == "pod_ep=x\t5\t1\npod_ep=y\t9\t0\n");
    CHECK(merge("cdtrack=cdda:a#01\t20\n", "cdtrack=cdda:a#01\t20\ncdtrack=cdda:a#02\t9\n", "cdtrack=cdda:a#01\t20\tOne\n", false) == "cdtrack=cdda:a#01\t20\tOne\ncdtrack=cdda:a#02\t9\n");
    // Both sides changed one entry: it stands once, and mine is what stands.
    CHECK(merge("book=/a|10\n", "book=/a|20\n", "book=/a|30\n", false) == "book=/a|20\n");
    CHECK(merge("pod_ep=x\t1\t0\n", "pod_ep=x\t2\t0\n", "pod_ep=x\t3\t1\n", false) == "pod_ep=x\t2\t0\n");
    CHECK(merge("station=u\tA\n", "station=u\tB\n", "station=u\tC\n", false) == "station=u\tB\n");
    // What the engine owns, an attached interface does not write, whatever it has.
    for (const char* k : { "track", "cdtrack", "stat", "playlist_current", "volume", "repeat_mode", "shuffle", "eq_enabled", "eq_0", "eq_9" }) {
        const std::string key = k;
        CHECK(merge(key + "=1\n", key + "=2\n", key + "=1\n", true) == key + "=1\n");
        CHECK(merge(key + "=1\n", key + "=2\n", "", true).empty());
        CHECK(merge(key + "=1\n", key + "=2\n", key + "=1\n", false) == key + "=2\n");
    }
    CHECK(merge("toast_enabled=1\nawesome_theme=1\n", "toast_enabled=0\nawesome_theme=2\n", "toast_enabled=1\nawesome_theme=1\n", true) == "toast_enabled=0\nawesome_theme=2\n");
    CHECK(!settingsmerge::engineOwned("eq_10") && !settingsmerge::engineOwned("fav") && !settingsmerge::engineOwned("lastfm-session"));
    // Both counted the same file: no play is lost.
    CHECK(merge("stat=/a|3|100\n", "stat=/a|5|150\n", "stat=/a|4|200\n", false) == "stat=/a|6|200\n");
    CHECK(merge("", "stat=/a|1|150\n", "stat=/a|2|100\n", false) == "stat=/a|3|150\n");
    CHECK(settingsmerge::entryId("stat", "stat=x") == "stat=x" && settingsmerge::entryId("stat", "stat=x|1") == "stat=x|1");      // broken lines name themselves
}

static void oneWriter(const std::string& conf) {
    DigiConfig a;
    a.last_dir = "/music"; a.volume = 0.35f; a.fav_tracks = { "/f1", "/f2" }; a.playlist_paths = { "/t1", "/t2" };
    a.radio_stations = { "http://s1" }; a.radio_station_names["http://s1"] = "One";
    a.recordPlay("/t1"); a.addAudiobook("/b.m4b"); a.setBookPos("/b.m4b", 12.5);
    a.save();
    const std::string first = readFile(conf);
    CHECK(hasLine(first, "fav=/f2") && hasLine(first, "track=/t1") && hasLine(first, "station=http://s1\tOne") && hasLine(first, "book=/b.m4b|12.5"));
    a.save();
    CHECK(readFile(conf) == first);
    DigiConfig b; b.load(); b.save();
    CHECK(readFile(conf) == first);                                // read and written back: the same file
    CHECK(!b.adopt());                                             // nobody else: nothing to take over
    // Settings that never read the file write it whole, as they always did.
    DigiConfig c; c.fav_tracks = { "/only" }; c.save();
    const std::string whole = readFile(conf);
    CHECK(hasLine(whole, "fav=/only") && countOf(whole, "\nfav=") == 1 && whole.find("track=") == std::string::npos);
    // A key this version does not know was dropped at a save before, and is now.
    { std::ofstream f(conf, std::ios::app); f << "no_such_key=1\n"; }
    DigiConfig d; d.load(); d.save();
    CHECK(readFile(conf) == whole);
}

static void twoHolders(const std::string& conf) {
    { DigiConfig z; z.fav_tracks = { "/f1" }; z.playlist_paths = { "/t1" }; z.volume = 0.5f; z.save(); }
    DigiConfig engine, ui;
    engine.load(); ui.load(); ui.attached_client = true;
    // Each changes something of its own and saves.
    engine.volume = 0.8f; engine.playlist_paths.push_back("/t2"); engine.recordPlay("/t1"); engine.save();
    ui.fav_tracks.push_back("/f2"); ui.awesome_mode = !ui.awesome_mode; ui.volume = 0.1f; ui.playlist_paths.clear();
    const bool awesome = ui.awesome_mode;
    ui.save();
    std::string t = readFile(conf);
    CHECK(hasLine(t, "volume=0.8") && hasLine(t, "track=/t2") && hasLine(t, "fav=/f1") && hasLine(t, "fav=/f2") && countOf(t, "\nstat=") == 1);
    CHECK(hasLine(t, std::string("awesome_mode=") + (awesome ? "1" : "0")));
    // The engine saves again without having looked: the interface's changes stay.
    engine.volume = 0.7f; engine.save();
    t = readFile(conf);
    CHECK(hasLine(t, "volume=0.7") && hasLine(t, "fav=/f2") && hasLine(t, std::string("awesome_mode=") + (awesome ? "1" : "0")));
    CHECK(engine.fav_tracks.size() == 1);                          // a save changes nothing in memory
    // And once more, still without looking (the second save must not undo it either).
    engine.save();
    CHECK(hasLine(readFile(conf), "fav=/f2"));
    // Now it looks. What it changed and did not save stays its own.
    engine.volume = 0.6f;
    CHECK(engine.adopt());
    CHECK(engine.fav_tracks.size() == 2 && engine.volume == 0.6f && engine.awesome_mode == awesome && engine.playlist_paths.size() == 2);
    engine.save();
    CHECK(hasLine(readFile(conf), "volume=0.6") && hasLine(readFile(conf), "fav=/f2"));
    // The interface takes over only when it is told that something changed.
    CHECK(ui.adopt());                                             // (its own last save found the engine's changes)
    CHECK(ui.volume == 0.6f && ui.playlist_paths.size() == 2);     // the file as it is now, not as it was at that save
    engine.volume = 0.55f; engine.save();
    CHECK(!ui.adopt());                                            // not told yet
    ui.poke(); CHECK(ui.adopt()); CHECK(ui.volume == 0.55f);
    ui.poke(); CHECK(!ui.adopt());                                 // nothing new in the file
    // Taken away on one side: gone on the other after it looked, and not brought back by its save.
    ui.removeFavTrack("/f1"); ui.save();
    engine.poke(); CHECK(engine.adopt()); CHECK(engine.fav_tracks.size() == 1 && engine.fav_tracks[0] == "/f2");
    engine.save(); CHECK(!hasLine(readFile(conf), "fav=/f1"));
    // What is noted in memory only is known to be unwritten, and nothing else is.
    CHECK(!ui.unsaved()); ui.addAudiobook("/new.m4b"); CHECK(ui.unsaved()); ui.save(); CHECK(!ui.unsaved()); CHECK(hasLine(readFile(conf), "book=/new.m4b|0"));
    engine.poke(); engine.adopt(); CHECK(engine.isSavedBook("/new.m4b")); engine.setBookPos("/new.m4b", 31.5); engine.save();
    ui.poke(); ui.adopt(); CHECK(ui.bookPos("/new.m4b") == 31.5); ui.save(); CHECK(hasLine(readFile(conf), "book=/new.m4b|31.5"));
    { DigiConfig fresh; fresh.addFavTrack("/x"); CHECK(!fresh.unsaved()); }                     // it never had the file: nothing to say
    // Every save writes the present values, whoever asks for it.
    float now = 0.45f; engine.before_save = [&] { engine.volume = now; };
    engine.save(); now = 0.25f; engine.save(); engine.before_save = nullptr;
    CHECK(hasLine(readFile(conf), "volume=0.25"));
    ui.poke(); ui.adopt();
    // A login made in the interface reaches the engine through the file; a logout too.
    ui.listenbrainz_token = "tok"; ui.lastfm_session = "ses"; ui.save();
    engine.poke(); CHECK(engine.adopt()); CHECK(engine.listenbrainz_token == "tok" && engine.lastfm_session == "ses");
    ui.listenbrainz_token.clear(); ui.save();
    engine.poke(); CHECK(engine.adopt()); CHECK(engine.listenbrainz_token.empty() && engine.lastfm_session == "ses");
}

static void secrets(const std::string& conf) {
    { DigiConfig z; z.lastfm_session = "first-secret"; z.listenbrainz_token = "second-secret"; z.save(); }
    auto line = [&](const std::string& key) { const std::string t = "\n" + readFile(conf); const auto i = t.find("\n" + key + "="); return i == std::string::npos ? std::string() : t.substr(i + 1, t.find('\n', i + 1) - i - 1); };
    const std::string lf = line("lastfm-session"), lb = line("lb-token");
    CHECK(!lf.empty() && !lb.empty() && lf.find("first-secret") == std::string::npos && lb.find("second-secret") == std::string::npos);
    DigiConfig a, b; a.load(); b.load(); b.attached_client = true;
    CHECK(a.lastfm_session == "first-secret");
    a.toast_enabled = !a.toast_enabled; a.save();
    CHECK(line("lastfm-session") == lf && line("lb-token") == lb);  // untouched secrets keep their bytes
    b.listenbrainz_token = "third-secret"; b.save();
    CHECK(line("lastfm-session") == lf && line("lb-token") != lb);
    a.save();                                                       // it still has the old one in memory, unchanged: the new one stays
    a.poke(); CHECK(a.adopt()); CHECK(a.listenbrainz_token == "third-secret" && a.lastfm_session == "first-secret");
    // Plain text of an old file is protected at the next save.
    { std::ofstream f(conf, std::ios::trunc); f << "lastfm-session=plain\n"; }
    DigiConfig c; c.load(); CHECK(c.lastfm_session == "plain"); c.save();
    CHECK(line("lastfm-session").find("enc:") != std::string::npos);
}

static void manyAtOnce(const std::string& conf) {
    { DigiConfig z; z.save(); }
    constexpr int kWriters = 6, kRounds = 25;
    std::atomic<bool> done { false }; std::atomic<int> torn { 0 }, looks { 0 };
    std::thread reader([&] {
        while (!done.load()) {
            const std::string t = readFile(conf);
            // Windows: the instant of the swap may find no file to open. What is read is whole.
            if (!t.empty()) { ++looks; if (t.rfind("# RE-MOCT configuration", 0) != 0 || t.back() != '\n') ++torn; }
        }
    });
    std::vector<std::thread> w;
    for (int k = 0; k < kWriters; ++k) w.emplace_back([k] {
        DigiConfig c; c.load(); c.attached_client = k != 0;
        for (int r = 0; r < kRounds; ++r) {
            c.fav_tracks.push_back("/w" + std::to_string(k) + "/" + std::to_string(r));
            if (k == 0) c.playlist_paths.push_back("/row" + std::to_string(r));
            c.save();
            if (r % 5 == k % 5) { c.poke(); c.adopt(); }
        }
    });
    for (auto& t : w) t.join();
    done.store(true); reader.join();
    DigiConfig end; end.load();
    CHECK(end.fav_tracks.size() == static_cast<std::size_t>(kWriters * kRounds));
    CHECK(end.playlist_paths.size() == static_cast<std::size_t>(kRounds));
    CHECK(torn.load() == 0);
    std::printf("many at once: %zu of %d entries, %d looks, %d torn\n", end.fav_tracks.size(), kWriters * kRounds, looks.load(), torn.load());
}

int main() {
    rule();
    std::error_code ec;
#ifdef _WIN32
    const fs::path dir = fs::temp_directory_path() / ("remoct_settings_merge_" + std::to_string(GetCurrentProcessId()));
    fs::create_directories(dir, ec);
    _putenv_s("APPDATA", dir.string().c_str()); SetEnvironmentVariableA("APPDATA", dir.string().c_str());
#else
    const fs::path dir = fs::temp_directory_path() / ("remoct_settings_merge_" + std::to_string(::getpid()));
    fs::create_directories(dir, ec);
    ::setenv("HOME", dir.string().c_str(), 1);
#endif
    const std::string conf = DigiConfig::configPath();
    if (conf.find("remoct_settings_merge_") == std::string::npos) { std::printf("the settings folder could not be redirected: nothing was written\n"); return 1; }
    oneWriter(conf);
    twoHolders(conf);
    secrets(conf);
    manyAtOnce(conf);
    fs::remove_all(dir, ec);
    if (g_fail == 0) std::printf("settings_merge_test: ALL PASS (%d checks)\n", g_checks);
    else             std::printf("settings_merge_test: %d FAILURE(S) of %d checks\n", g_fail, g_checks);
    return g_fail != 0;
}
