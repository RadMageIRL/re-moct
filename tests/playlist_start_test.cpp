// playlist_start_test - the playlists at the start and at the end of the program
// (PlaylistStart.h). An older version's one list is taken over whole; older versions go on
// finding their list and adding to it; an end by force between any two steps loses nothing.
// The settings file is in a folder of its own. No sound: nothing is played.
#include "PlaylistStart.h"

#include "AudioManager.h"
#include "MBLookup.h"
#include "PortUtil.h"
#include "core/ICdIo.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <memory>
#ifdef _WIN32
#  include <windows.h>
#endif

namespace fs = std::filesystem;
static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

namespace core {
ICdIo& cdio() {                                        // there is no drive
    struct None final : ICdIo {
        std::unique_ptr<ICdDevice> open(const std::string&) override { return nullptr; }
    };
    static None none;
    return none;
}
}

using V = std::vector<std::string>;
static std::string slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return { std::istreambuf_iterator<char>(f), {} };
}
static std::string without(const std::string& text, const std::string& key) {
    std::string out;
    for (std::size_t at = 0; at < text.size();) {
        std::size_t end = text.find('\n', at); end = end == std::string::npos ? text.size() : end + 1;
        const std::string line = text.substr(at, end - at);
        if (line.rfind(key, 0) != 0) out += line;
        at = end;
    }
    return out;
}
static V paths(const PlaylistManager& p) {
    V v; for (const auto& e : p.entries()) v.push_back(e.path);
    return v;
}

struct Program {                                       // main(), as far as the lists go
    DigiConfig      config;
    AudioManager    audio;
    PlaylistManager playing;
    Playlists       lists{ playing };
    CdDeck          deck{ audio, playing, MBLookup::computeDiscId };
    plstart::Started started;
    Program() { config.load(); started = plstart::open(lists, config, deck); }
    void quit() { lists.save(); plstart::firstList(lists, deck, config); config.save(); }
};

static const std::string CD = "cdda:abcdefghijklmnopqrstuvwxyz1-#03";
static const std::string RADIO = "https://radio.example/live.m3u8";

// What a version before the playlists does to the file: it knows neither the signature nor
// the folder, and writes its one list.
static void older(const V& add, int current) {
    DigiConfig c; c.load();
    for (const auto& p : add) c.playlist_paths.push_back(p);
    if (current >= 0) c.playlist_current = (std::size_t)current;
    c.save();
    const std::string conf = DigiConfig::configPath(), text = without(slurp(conf), "playlist_sig=");
    std::ofstream(conf, std::ios::binary | std::ios::trunc) << text;
}

int main() {
    const std::string name = "remoct_plstart_" + std::to_string(port::tickMs());
    const fs::path tmp = fs::temp_directory_path() / name;
    std::error_code ec; fs::create_directories(tmp, ec);
#ifdef _WIN32
    SetEnvironmentVariableA("APPDATA", tmp.string().c_str());
#else
    setenv("HOME", tmp.string().c_str(), 1); setenv("XDG_CONFIG_HOME", (tmp / ".config").string().c_str(), 1);
#endif
    const std::string conf = DigiConfig::configPath();
    if (conf.find(name) == std::string::npos) { std::printf("the real config would be used: nothing done\n"); return 1; }
    const std::string dir = plstart::folder(), saved = conf + ".before-playlists";
    CHECK(dir.find(name) != std::string::npos);

    // ── No settings at all: one empty list, and nothing is copied ────────────────
    {
        Program p;
        CHECK(p.lists.count() == 1 && p.playing.empty() && p.started.say.empty());
        CHECK(!fs::exists(saved));
        p.quit();
    }
    fs::remove_all(dir); fs::remove(conf);

    // ── The list of an older version ─────────────────────────────────────────────
    const V old = { "/music/one.mp3", RADIO, CD, "/music/two.flac" };
    {
        DigiConfig c; c.playlist_paths = old; c.playlist_current = 2; c.volume = 0.42f;
        cdid::Note n; n.artist = "Artist"; n.title = "Title"; n.album = "Album"; n.duration_sec = 200;
        c.cd_notes[CD] = n;
        c.addRadioStation(RADIO, "My station");
        c.save();
    }
    older({}, -1);
    const std::string original = slurp(conf);
    CHECK(original.find("playlist_sig") == std::string::npos);
    auto whole = [&](Program& p) {
        CHECK(paths(p.playing) == old && p.playing.current() == 2);
        CHECK(p.playing.size() == 4 && p.playing.at(1).display_title == "RADIO: My station");
        CHECK(p.playing.size() == 4 && p.playing.at(2).duration_sec == 200);
        const cdid::Note* n = p.deck.note(CD);
        CHECK(n && n->album == "Album" && n->title == "Title");
    };
    {   // Ended by force right after the start: everything is there already.
        Program p;
        whole(p);
        CHECK(p.lists.count() == 1 && p.started.say.empty());
        CHECK(slurp(saved) == original);
    }
    { Program p; whole(p); CHECK(p.lists.count() == 1); p.quit(); }
    CHECK(slurp(saved) == original);
    {   // Settings of the older version are untouched, and it finds its list.
        DigiConfig c; c.load();
        CHECK(c.playlist_paths == old && c.playlist_current == 2 && c.volume > 0.41f && c.volume < 0.43f);
        CHECK(c.cd_notes.count(CD) == 1 && c.radioStationName(RADIO) == "My station");
    }

    // ── An end by force between the steps of the first start ─────────────────────
    for (int step = 0; step < 3; ++step) {
        const std::string conf_now = slurp(conf);
        fs::remove_all(dir);
        if (step == 0) fs::remove(saved);                                   // before anything
        if (step == 2) { DigiConfig c; c.load(); Program p; }               // the lists are written ...
        std::ofstream(conf, std::ios::binary | std::ios::trunc) << original;   // ... and remoct.conf is not
        Program p;
        whole(p);
        CHECK(p.lists.count() == 1 && p.started.say.empty());
        CHECK(slurp(saved) == original);
        (void)conf_now;
    }

    // ── Several lists ────────────────────────────────────────────────────────────
    int two = 0;
    {
        Program p;
        two = p.lists.add("Two");
        p.lists.rows(two).addTrack("/music/three.mp3");
        p.lists.rows(two).addTrack("/music/four.mp3");
        p.lists.rows(two).selectAt(1);
        p.lists.play(two); p.lists.shown(two);
        p.playing.removeAt(0);
        p.quit();
        DigiConfig c; c.load();
        CHECK(c.playlist_paths == old);                                     // always the first
    }
    {   // Ended by force after a change of the first list: remoct.conf is older than it.
        Program p;
        CHECK(p.lists.count() == 2 && p.started.shown == two && p.lists.playing() == two);
        CHECK(paths(p.playing) == V({ "/music/four.mp3" }));
        p.lists.rows(1).addTrack("/music/five.mp3");
        p.lists.save();
    }
    {
        Program p;
        CHECK(p.lists.count() == 2 && p.started.say.empty() && p.lists.rows(1).size() == 5);
        p.quit();
    }

    // ── An older version in between ──────────────────────────────────────────────
    older({}, -1);                                                          // it changed nothing
    { Program p; CHECK(p.lists.count() == 2 && p.started.say.empty()); }
    { Program p; CHECK(p.lists.count() == 2); p.quit(); }
    older({ "/music/six.mp3" }, 5);                                         // it added a track
    {
        Program p;
        CHECK(p.lists.count() == 3 && !p.started.say.empty());
        CHECK(p.lists.rows(1).size() == 5 && p.lists.rows(two).size() == 1);
        const PlaylistManager& in = p.lists.rows(p.lists.idAt(2));
        CHECK(in.size() == 6 && in.current() == 5 && in.at(5).path == "/music/six.mp3");
        CHECK(in.size() == 6 && in.at(2).duration_sec == 200);
        CHECK(p.lists.playing() == two && p.started.shown == two);          // what was shown stays shown
    }
    { Program p; CHECK(p.lists.count() == 3 && p.started.say.empty()); p.quit(); }     // once
    {   // It emptied its list: nothing to take over, and nothing here goes.
        DigiConfig c; c.load(); c.playlist_paths.clear(); c.playlist_current = 0; c.save(); older({}, -1);
        Program p;
        CHECK(p.lists.count() == 3 && p.lists.rows(1).size() == 5 && p.started.say.empty());
        p.quit();
    }

    // ── A damaged list is said, and the settings file does not take its place ────
    { std::ofstream(plstore::listFile(dir, two), std::ios::binary | std::ios::trunc) << "re-moct playlist 1\nname=Two\nrow=/a\t"; }
    { Program p; CHECK(!p.started.say.empty() && p.lists.count() == 3); p.quit(); }
    CHECK(slurp(saved) == original);

    fs::remove_all(tmp, ec);
    std::printf(g_fail ? "playlist_start_test: %d FAILED\n" : "playlist_start_test: ok\n", g_fail);
    return g_fail ? 1 : 0;
}
