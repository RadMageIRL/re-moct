// cd_config_test - cd_preserve_playlist and the CD tracks of the playlist in remoct.conf.
// On when the key is missing: a new file, and a file of an older version. The config
// folder is a new one in temp; nothing is written before that is certain.
#include "Config.h"
#include "PortUtil.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#ifdef _WIN32
#  include <windows.h>
#endif

namespace fs = std::filesystem;
static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static void write(const std::string& text) { std::ofstream(DigiConfig::configPath(), std::ios::trunc | std::ios::binary) << text; }
static std::string file() { std::ifstream f(DigiConfig::configPath(), std::ios::binary); return { std::istreambuf_iterator<char>(f), {} }; }

int main() {
    const std::string name = "remoct_cdconf_" + std::to_string(port::tickMs());
    const fs::path tmp = fs::temp_directory_path() / name;
    std::error_code ec; fs::create_directories(tmp, ec);
#ifdef _WIN32
    SetEnvironmentVariableA("APPDATA", tmp.string().c_str());
#else
    setenv("HOME", tmp.string().c_str(), 1); setenv("XDG_CONFIG_HOME", (tmp / ".config").string().c_str(), 1);
#endif
    if (DigiConfig::configPath().find(name) == std::string::npos) { std::printf("the real config would be used: nothing done\n"); return 1; }
    fs::create_directories(fs::path(DigiConfig::configPath()).parent_path(), ec);

    { DigiConfig c; CHECK(c.cd_preserve_playlist); }                                       // no file at all
    write("volume=0.5\ntrack=/music/a.flac\n");                                            // as 1.6.6 wrote it
    { DigiConfig c; c.load(); CHECK(c.cd_preserve_playlist); CHECK(c.playlist_paths.size() == 1); c.save(); }
    CHECK(file().find("cd_preserve_playlist=1") != std::string::npos);
    write("cd_preserve_playlist=0\n");
    { DigiConfig c; c.load(); CHECK(!c.cd_preserve_playlist); c.save(); DigiConfig d; d.load(); CHECK(!d.cd_preserve_playlist); }
    for (const char* v : { "", "1", "yes" }) { write(std::string("cd_preserve_playlist=") + v + "\n"); DigiConfig c; c.load(); CHECK(c.cd_preserve_playlist); }

    // The words of a CD track come back as they were, whatever is in them.
    const std::string id = "abcdefghijklmnopqrstuvwxyz._", p1 = cdid::make(id, 0), p2 = cdid::make(id, 12);
    DigiConfig c;
    c.playlist_paths = { "/music/a.flac", p1, "http://127.0.0.1:9/x", p2 };
    c.cd_notes[p1] = { "Bj\xC3\xB6rk", "A=B # C", "", 187, true };
    c.cd_notes[p2] = { "One\tTwo", "Line\nbreak", "The Album", 61, false };
    c.cd_notes[cdid::make(id, 7)] = { "x", "not in the playlist", "x", 5, false };
    c.save();
    CHECK(file().find("#07") == std::string::npos);
    DigiConfig d; d.load();
    CHECK(d.playlist_paths == c.playlist_paths && d.cd_notes.size() == 2);
    CHECK(d.cd_notes[p1].artist == "Bj\xC3\xB6rk" && d.cd_notes[p1].title == "A=B # C" && d.cd_notes[p1].album.empty()
          && d.cd_notes[p1].duration_sec == 187 && d.cd_notes[p1].assumed);
    CHECK(d.cd_notes[p2].artist == "One Two" && d.cd_notes[p2].album == "The Album" && !d.cd_notes[p2].assumed);
    d.save(); const std::string once = file(); d.save(); CHECK(file() == once);
    { DigiConfig again; again.load(); CHECK(again.playlist_paths == c.playlist_paths && again.cd_notes.size() == 2); }

    // Damaged lines cost their own words and nothing else.
    write("cdtrack=\ncdtrack=" + p1 + "\ncdtrack=G:CD Track 01\t1\t0\ta\tb\tc\ncdtrack=" + p2 + "\tmany\t0\ta\tb\tc\ntrack=" + p1 + "\nvolume=0.5\n");
    DigiConfig e; e.load();
    CHECK(e.playlist_paths.size() == 1 && e.cd_notes.size() == 1 && e.cd_notes[p2].duration_sec == 0 && e.cd_notes[p2].title == "b");
    CHECK(e.volume == 0.5f);
    d.load(); CHECK(d.cd_notes.size() == 1 && !d.cd_notes.count(p1));                      // read again: what is gone is gone

    std::printf("cd_config_test: %s\n", g_fail ? "FAILED" : "ALL PASS");
    return g_fail ? 1 : 0;
}
