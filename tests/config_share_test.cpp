// config_share_test - two players on one remoct.conf.
//
// Every player used to write all settings as it had read them at its start, so the last
// one to save undid what the other had saved: a playlist, favourites, play counts, a
// login. Two DigiConfig objects are two players here; the file is a private one.
//
//   1. what a player did not change stays as the other one saved it, and it still does
//      at its next saves
//   2. entries are added and removed one by one, plays of both are added up
//   3. two changed playlists: the last one is written, the other is kept as a file and
//      named, and the same list grown does not make a second file
//   4. a login, which is encrypted anew at each writing, is no change
//   5. saving copies the present values first (before_save)
//   6. many saves at the same time: nothing is lost and the file is always whole
//   7. alone, a file is written as before, and one that was removed is written anew
#include "Config.h"
#include "LibraryIndex.h"
#include "private_temp.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static std::string conf() {
    std::ifstream f(DigiConfig::configPath(), std::ios::binary);
    std::stringstream s; s << f.rdbuf();
    return s.str();
}
static int times(const std::string& t, const std::string& what) {
    int n = 0;
    for (std::size_t i = 0; (i = t.find(what, i)) != std::string::npos; i += what.size()) ++n;
    return n;
}
template <class V, class T> static bool in(const V& v, const T& x) { return std::find(v.begin(), v.end(), x) != v.end(); }
static std::vector<fs::path> keptFiles() {
    std::vector<fs::path> v;
    for (const auto& e : fs::directory_iterator(fs::path(DigiConfig::configPath()).parent_path()))
        if (e.path().extension() == ".m3u8") v.push_back(e.path());
    return v;
}
static std::string key(const std::string& p) { return libidx::detail::foldPathKey(p); }   // as load() leaves them
static DigiConfig read() { DigiConfig c; c.load(); return c; }

// The file as a version with one playlist leaves it: without the signature.
static void olderSaved() {
    std::ifstream f(DigiConfig::configPath(), std::ios::binary);
    std::string out, line;
    while (std::getline(f, line)) if (line.rfind("playlist_sig=", 0) != 0) out += line + "\n";
    f.close();
    std::ofstream(DigiConfig::configPath(), std::ios::binary | std::ios::trunc) << out;
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    PrivateTemp temp;
    CHECK(DigiConfig::configPath().find(temp.dir.string()) == 0);
    if (g_fail) return 1;                                    // never the user's own file

    {   // the file both players start from
        DigiConfig c;
        c.playlist_paths = {"/m/1.mp3", "/m/2.mp3"};
        c.playlist_current = 1;
        c.fav_tracks = {"/m/f1.mp3", "/m/f2.mp3"};
        c.recent_tracks = {"/m/r1.mp3"};
        c.lastfm_session = "invented-session";
        c.track_stats[key("/m/1.mp3")] = {10, 100};
        c.save();
    }

    {   // 1, 2, 4
        DigiConfig a, b;
        a.load(); b.load();
        CHECK(a.lastfm_session == "invented-session");
        a.volume = 0.25f;
        a.playlist_paths = {"/m/1.mp3", "/m/2.mp3", "/m/3.mp3"};
        a.playlist_current = 2;
        a.fav_tracks = {"/m/f2.mp3", "/m/f3.mp3"};           // one removed, one added
        a.track_stats[key("/m/1.mp3")] = {13, 300};
        a.track_stats[key("/m/9.mp3")] = {1, 300};
        a.addRecentTrack("/m/ra.mp3");
        a.save();
        b.shuffle = !b.shuffle;
        b.track_stats[key("/m/1.mp3")] = {12, 200};
        b.addRecentTrack("/m/rb.mp3");
        for (int i = 0; i < 3; ++i) {                        // not only at its first save
            b.save();
            DigiConfig c = read();
            CHECK(c.volume == 0.25f);
            CHECK(c.shuffle == b.shuffle);
            CHECK(c.playlist_paths == a.playlist_paths && c.playlist_current == 2);
            CHECK(c.fav_tracks.size() == 2 && in(c.fav_tracks, std::string("/m/f3.mp3")) && !in(c.fav_tracks, std::string("/m/f1.mp3")));
            CHECK(c.track_stats[key("/m/1.mp3")].play_count == 15 && c.track_stats[key("/m/1.mp3")].last_played == 300);
            CHECK(c.track_stats.count(key("/m/9.mp3")) == 1);
            CHECK(in(c.recent_tracks, std::string("/m/ra.mp3")) && in(c.recent_tracks, std::string("/m/rb.mp3")));
            CHECK(c.lastfm_session == "invented-session");
            CHECK(c.displaced_playlist.empty());
        }
        // One more play here, and the volume there: both arrive.
        b.track_stats[key("/m/1.mp3")].play_count = 13;
        b.save();
        CHECK(read().track_stats[key("/m/1.mp3")].play_count == 16);
        a.lastfm_session.clear();                            // signed out over there
        a.save();
        b.save();
        DigiConfig c = read();
        CHECK(c.lastfm_session.empty());
        CHECK(c.track_stats[key("/m/1.mp3")].play_count == 16);
        CHECK(c.shuffle == b.shuffle);
        CHECK(keptFiles().empty());
    }

    {   // 3
        DigiConfig a, b;
        a.load(); b.load();
        a.playlist_paths = {"/a/1.mp3"};
        a.save();
        olderSaved();
        b.playlist_paths = {"/b/1.mp3", "/b/2.mp3"};
        b.playlist_current = 1;
        b.save();
        DigiConfig c = read();
        CHECK(c.playlist_paths == b.playlist_paths && c.playlist_current == 1);
        CHECK(keptFiles().size() == 1);
        CHECK(!c.displaced_playlist.empty() && fs::exists(c.displaced_playlist));
        std::ifstream k(c.displaced_playlist); std::stringstream s; s << k.rdbuf(); k.close();
        CHECK(s.str() == "#EXTM3U\n/a/1.mp3\n");
        a.save();                                            // nothing new in it: the other list stays
        CHECK(read().playlist_paths == b.playlist_paths);
        olderSaved();
        a.playlist_paths.push_back("/a/2.mp3");
        a.save();
        CHECK(read().playlist_paths == a.playlist_paths);
        olderSaved();
        b.playlist_paths.push_back("/b/3.mp3");
        b.save();
        CHECK(read().playlist_paths == b.playlist_paths);
        CHECK(keptFiles().size() == 2);                      // one of each player, each with all of it
        // With its signature the list stands in a file of its own as well: no copy of it.
        a.playlist_paths.push_back("/a/3.mp3");
        a.save();
        CHECK(keptFiles().size() == 2);
        b.playlist_paths.push_back("/b/4.mp3");
        b.save();
        CHECK(keptFiles().size() == 2);
        // Told once, then gone from the settings; the file stays.
        c = read();
        c.displaced_playlist.clear();
        c.save();
        CHECK(read().displaced_playlist.empty());
        CHECK(keptFiles().size() == 2);
    }

    {   // 5
        DigiConfig c;
        c.load();
        float now = 0.5f;
        c.before_save = [&] { c.volume = now; };
        c.settled();
        now = 0.75f;
        c.save();
        CHECK(read().volume == 0.75f);
        // What the start made of the settings is no change of this player.
        DigiConfig d;
        d.load();
        d.before_save = [&] { d.playlist_paths = {"/restored/differently.mp3"}; };
        d.settled();
        DigiConfig e;
        e.load();
        e.playlist_paths = {"/e/1.mp3"};
        e.save();
        d.save();
        CHECK(read().playlist_paths == e.playlist_paths);
    }

    {   // 6
        constexpr int PLAYERS = 4, SAVES = 50;
        std::atomic<bool> done { false };
        std::atomic<int>  broken { 0 };
        std::atomic<int>  refused { 0 };
        std::thread watch([&] {
            while (!done.load()) {
                std::ifstream f(DigiConfig::configPath(), std::ios::binary);
                std::stringstream t;
                if (!f) ++refused;                           // being replaced at this moment
                else if (t << f.rdbuf(); t.str().find("\nvolume=") == std::string::npos || t.str().back() != '\n') ++broken;
                f.close();
                std::this_thread::sleep_for(std::chrono::microseconds(200));
            }
        });
        std::vector<std::thread> th;
        for (int p = 0; p < PLAYERS; ++p) th.emplace_back([p] {
            DigiConfig c;
            c.load();
            for (int i = 0; i < SAVES; ++i) {
                c.fav_tracks.push_back("/p" + std::to_string(p) + "/" + std::to_string(i) + ".mp3");
                c.track_stats[key("/shared.mp3")].play_count++;
                c.save();
            }
        });
        for (auto& t : th) t.join();
        done.store(true);
        watch.join();
        DigiConfig c = read();
        int favs = 0;
        for (const auto& f : c.fav_tracks) favs += f.rfind("/p", 0) == 0;
        std::printf("at the same time: %d of %d entries, %d plays, %d times not whole, %d times not to be opened\n",
                    favs, PLAYERS * SAVES, c.track_stats[key("/shared.mp3")].play_count, broken.load(), refused.load());
        CHECK(favs == PLAYERS * SAVES);
        CHECK(c.track_stats[key("/shared.mp3")].play_count == PLAYERS * SAVES);
        CHECK(broken.load() == 0);
    }

    {   // 7
        DigiConfig c;
        c.load();
        fs::remove(DigiConfig::configPath());
        c.save();
        const std::string t = conf();
        CHECK(times(t, "\nvolume=") == 1 && times(t, "\nplaylist_current=") == 1);
        CHECK(read().fav_tracks == c.fav_tracks);
        // An older version wrote the file and does not know a setting: ours stays.
        {
            std::string old = conf();
            const std::size_t i = old.find("follow_playing="), j = old.find('\n', i);
            CHECK(i != std::string::npos);
            old.erase(i, j - i + 1);
            std::ofstream(DigiConfig::configPath(), std::ios::trunc | std::ios::binary) << old;
            c.save();
            CHECK(times(conf(), "\nfollow_playing=") == 1);
        }
        for (const auto& e : fs::directory_iterator(fs::path(DigiConfig::configPath()).parent_path()))
            CHECK(e.path().extension() != ".tmp");
    }

    std::printf(g_fail ? "config_share_test: %d FAILURE(S)\n" : "config_share_test: ALL PASS\n", g_fail);
    return g_fail ? 1 : 0;
}
