// playlists_test - several playlists that stay: the files they are kept in, the rows that
// change places when another list plays, and what is left after an end at any moment.
// No sound, no screen, no settings file.
#include "Playlists.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#  include <windows.h>
#else
#  include <csignal>
#  include <sys/wait.h>
#  include <unistd.h>
#endif

namespace fs = std::filesystem;
static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static std::string slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return { std::istreambuf_iterator<char>(f), {} };
}
static void spit(const std::string& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }
static std::string folder(const char* name) {
    static const fs::path root = fs::temp_directory_path() / ("remoct-playlists-" + std::to_string(std::rand()));
    const fs::path p = root / name;
    fs::remove_all(p); fs::create_directories(p);
    return p.string();
}
static std::vector<std::string> paths(const PlaylistManager& p) {
    std::vector<std::string> v;
    for (const auto& e : p.entries()) v.push_back(e.path);
    return v;
}
using V = std::vector<std::string>;
static PlaylistEntry row(const std::string& path, const std::string& title = "t", int sec = 10) {
    PlaylistEntry e; e.path = path; e.display_title = title; e.duration_sec = sec; return e;
}
static void fill(PlaylistManager& p, const V& v, std::size_t current = 0) {
    std::vector<PlaylistEntry> r;
    for (const auto& s : v) r.push_back(row(s, "title of " + s));
    p.restoreRows(std::move(r), current);
}

static const char* const kCd = "cdda:abcdefghijklmnopqrstuvwxyz1-#03";

static void formats() {
    plstore::List l; l.id = 4; l.name = "Stra\xC3\x9F""e\\n = \xE9\x9F\xB3";
    l.rows.push_back({ row("/m/a\nb\tc\\d.mp3", "T\r\n1", 61), {} });
    l.rows.push_back({ row("https://radio.example/x?a=b&c=d", "RADIO: x", 0), {} });
    l.rows.push_back({ row("/m/album.cue#track03", "3", 5), {} });
    const std::string text = plstore::formatList(l);
    plstore::List b;
    CHECK(plstore::parseList(text, b) == plstore::Read::Ok);
    CHECK(b.name == l.name && b.rows.size() == 3);
    for (std::size_t i = 0; i < b.rows.size() && i < 3; ++i) {
        CHECK(b.rows[i].entry.path == l.rows[i].entry.path);
        CHECK(b.rows[i].entry.display_title == l.rows[i].entry.display_title);
        CHECK(b.rows[i].entry.duration_sec == l.rows[i].entry.duration_sec);
    }
    // Cut anywhere: never whole, never a crash, and never a row that was not there.
    for (std::size_t n = 0; n + 1 < text.size(); ++n) {
        plstore::List c;
        const auto r = plstore::parseList(text.substr(0, n), c);
        CHECK(r == plstore::Read::Damaged);
        CHECK(c.rows.size() <= 3);
    }
    // Windows line ends, from an editor.
    std::string crlf;
    for (char c : text) { if (c == '\n') crlf += '\r'; crlf += c; }
    CHECK(plstore::parseList(crlf, b) == plstore::Read::Ok && b.rows.size() == 3);
    CHECK(plstore::parseList("re-moct playlist 2\nwhatever\n", b) == plstore::Read::Newer);
    CHECK(plstore::parseList("", b) == plstore::Read::Damaged);

    plstore::Index x; x.order = { { 3, 7, "/a\tb" }, { 1, 0, "" } }; x.viewed = 1; x.playing = 3;
    plstore::Index y;
    CHECK(plstore::parseIndex(plstore::formatIndex(x), y) == plstore::Read::Ok);
    CHECK(y.order.size() == 2 && y.order[0].id == 3 && y.order[0].row == 7 && y.order[0].path == "/a\tb");
    CHECK(y.viewed == 1 && y.playing == 3);

    CHECK(plstore::cleanName("  a\nb  ") == "a b");
    CHECK(plstore::cleanName(" \t ").empty());
    std::string e; for (int i = 0; i < 150; ++i) e += "\xC3\xA9";
    CHECK(plstore::cleanName(e).size() == 200);
}

static void switching() {
    PlaylistManager p;
    Playlists l(p);
    CHECK(l.count() == 1 && l.playing() == 1 && l.name(1) == "Playlist 1");
    fill(p, { "a", "b", "c" }, 2);
    p.queueAdd(row("q"));
    p.setRepeat(RepeatMode::All);
    const int two = l.add("Two");
    CHECK(two != 1 && l.name(two) == "Two" && l.rows(two).empty());
    fill(l.rows(two), { "x", "y" }, 1);

    // Another list's rows change nothing of what plays.
    CHECK(paths(p) == V({ "a", "b", "c" }) && p.current() == 2 && p.queueSize() == 1);
    CHECK(l.play(two));
    CHECK(l.playing() == two && paths(p) == V({ "x", "y" }) && p.current() == 1);
    CHECK(p.queueSize() == 1 && p.repeatMode() == RepeatMode::All);
    CHECK(paths(l.rows(1)) == V({ "a", "b", "c" }) && l.rows(1).current() == 2);
    CHECK(&l.rows(two) == &p);                          // the playing one is always the same object
    CHECK(l.play(1) && paths(p) == V({ "a", "b", "c" }) && p.current() == 2);
    CHECK(&l.rows(1) == &p && paths(l.rows(two)) == V({ "x", "y" }) && l.rows(two).current() == 1);
    CHECK(!l.play(77) && l.playing() == 1);

    // Round and round, order, names.
    const int three = l.add("");
    CHECK(l.name(three) == "Playlist 2");               // the first free one
    CHECK(l.neighbour(1, -1) == three && l.neighbour(three, 1) == 1 && l.neighbour(1, 1) == two);
    CHECK(l.move(three, -1) && l.idAt(1) == three && !l.move(1, -1) && !l.move(two, 1));
    CHECK(!l.rename(two, "  ") && l.name(two) == "Two");
    CHECK(l.rename(two, " New\n") && l.name(two) == "New");

    // A copy stands behind its original and is a list of its own.
    const int c = l.copy(1, "Copy");
    CHECK(l.idAt(1) == c && paths(l.rows(c)) == V({ "a", "b", "c" }) && l.rows(c).current() == 2);
    l.rows(c).removeAt(0);
    CHECK(l.rows(1).size() == 3);

    // Deleted while it plays: nothing takes its place, and the others are as they were.
    CHECK(l.remove(1) && l.playing() == 0 && p.empty() && p.queueSize() == 1);
    CHECK(paths(l.rows(two)) == V({ "x", "y" }));
    p.addTrack("https://radio.example/late");           // what plays leaves something behind
    CHECK(l.play(two) && paths(p) == V({ "x", "y" }) && p.current() == 1);
    CHECK(l.remove(c) && l.remove(three) && l.count() == 1);
    CHECK(!l.remove(two) && l.count() == 1);            // the last one stays
}

// Shuffle is one for all, its order is of each list alone.
static void shuffle() {
    PlaylistManager p;
    Playlists l(p);
    V many; for (int i = 0; i < 40; ++i) many.push_back("a" + std::to_string(i));
    fill(p, many);
    const int two = l.add("Two");
    V other; for (int i = 0; i < 15; ++i) other.push_back("b" + std::to_string(i));
    fill(l.rows(two), other);
    p.setShuffle(true);
    l.play(two);
    CHECK(p.shuffle());
    std::set<std::string> heard;
    for (int i = 0; i < 15; ++i) { if (auto x = p.currentPath()) heard.insert(*x); p.next(); }
    CHECK(heard.size() == 15);                          // each once, and only its own
    for (const auto& h : heard) CHECK(h[0] == 'b');
    l.play(1);
    heard.clear();
    for (int i = 0; i < 40; ++i) { if (auto x = p.currentPath()) heard.insert(*x); p.next(); }
    CHECK(heard.size() == 40);
    p.setShuffle(false);
    l.play(two);
    CHECK(!p.shuffle());
    p.selectAt(3); p.next();
    CHECK(p.current() == 4);
}

static void onDisk() {
    const std::string d = folder("disk");
    cdid::Note cd; cd.artist = "A"; cd.title = "T"; cd.album = "L"; cd.assumed = true;
    std::string id; int n = 0;
    CHECK(cdid::parse(kCd, id, n));
    int two = 0, three = 0;
    {
        PlaylistManager p; Playlists l(p);
        l.setNotes([&](const std::string& s) { return s == kCd ? &cd : nullptr; });
        const auto o = l.open(d);
        CHECK(o.fresh && l.count() == 1);
        fill(p, { "/m/1", "/m/2", "/m/3" }, 1);
        two = l.add("\xE9\x9F\xB3\xE6\xA5\xBD"); three = l.add("Three");
        fill(l.rows(two), { "/n/1", kCd, "https://radio.example/s", "/m/x.cue#track02" }, 3);
        l.move(three, -1);
        l.play(two); l.shown(three);
        l.save();
        CHECK(l.takeError().empty());
    }
    {
        PlaylistManager p; Playlists l(p);
        const auto o = l.open(d);
        CHECK(!o.fresh && o.problems.empty() && o.shown == three);
        CHECK(l.count() == 3 && l.idAt(1) == three && l.idAt(2) == two && l.playing() == two);
        CHECK(l.name(two) == "\xE9\x9F\xB3\xE6\xA5\xBD");
        CHECK(paths(p) == V({ "/n/1", kCd, "https://radio.example/s", "/m/x.cue#track02" }) && p.current() == 3);
        CHECK(p.at(0).display_title == "title of /n/1" && p.at(0).duration_sec == 10);
        CHECK(l.rows(1).current() == 1 && l.rows(1).size() == 3);
        CHECK(o.notes.size() == 1 && o.notes[0].second.album == "L" && o.notes[0].second.assumed);

        // A deleted list stays deleted, and its number is not given again.
        l.remove(three); const int four = l.add("Four");
        CHECK(four > three);
        l.save();
        CHECK(!fs::exists(plstore::listFile(d, three)));
    }
    {   // One change, one file: the others are not touched.
        PlaylistManager p; Playlists l(p); l.open(d);
        l.save();
        const auto before = fs::last_write_time(plstore::listFile(d, 1));
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        p.addTrack("https://radio.example/new");
        l.tick();
        l.save();
        CHECK(fs::last_write_time(plstore::listFile(d, 1)) == before);
        CHECK(slurp(plstore::listFile(d, two)).find("radio.example/new") != std::string::npos);
    }
}

static void damage() {
    const std::string d = folder("damage");
    int two = 0, three = 0;
    auto make = [&] {
        fs::remove_all(d); fs::create_directories(d);
        PlaylistManager p; Playlists l(p); l.open(d);
        fill(p, { "/1", "/2" }); two = l.add("Two"); three = l.add("Three");
        fill(l.rows(two), { "/a", "/b", "/c" }, 2); fill(l.rows(three), { "/z" });
        l.save();
    };
    make();                                             // cut in the middle
    const std::string f = plstore::listFile(d, two), whole = slurp(f);
    spit(f, whole.substr(0, whole.find("row=/c")));
    {
        PlaylistManager p; Playlists l(p);
        const auto o = l.open(d);
        CHECK(!o.problems.empty() && l.count() == 3);
        CHECK(paths(l.rows(two)) == V({ "/a", "/b" }) && paths(l.rows(three)) == V({ "/z" }));
        CHECK(fs::exists(f + ".damaged"));
        l.save();
    }
    { PlaylistManager p; Playlists l(p); CHECK(l.open(d).problems.empty() && l.rows(two).size() == 2); }

    make();                                             // no index, a damaged one, an empty one
    for (const char* text : { (const char*)nullptr, "nonsense", "" }) {
        if (text) spit(plstore::indexFile(d), text); else fs::remove(plstore::indexFile(d));
        PlaylistManager p; Playlists l(p); const auto o = l.open(d);
        CHECK(!o.fresh && l.count() == 3 && l.rows(two).size() == 3 && l.name(two) == "Two");
    }

    make();                                             // of a later version: left alone, its number too
    const std::string later = "re-moct playlist 9\nsecret=1\n";
    spit(f, later);
    {
        PlaylistManager p; Playlists l(p); const auto o = l.open(d);
        CHECK(l.count() == 2 && !l.has(two) && !o.problems.empty());
        CHECK(l.add("n") > three);
        l.save();
    }
    CHECK(slurp(f) == later);

    make();                                             // all lists of a later version
    for (int id : { 1, two, three }) spit(plstore::listFile(d, id), later);
    {
        PlaylistManager p; Playlists l(p); const auto o = l.open(d);
        CHECK(!o.fresh && l.count() == 1 && l.idAt(0) > three && l.playing() == l.idAt(0));
        l.save();
    }
    for (int id : { 1, two, three }) CHECK(slurp(plstore::listFile(d, id)) == later);
}

// A folder that can not be written to: it is said once, the lists go on, and all of it is
// written when it can be again.
// Two players at the same lists. Neither writes over what the other one has done.
static void twoPlayers() {
    const std::string d = folder("two");
    { PlaylistManager p; Playlists l(p); l.open(d); fill(p, { "/1", "/2" }); l.save(); }
    PlaylistManager p; Playlists a(p); a.open(d);
    PlaylistManager q; Playlists b(q); b.open(d);
    b.save();                                             // nothing changed: nothing to keep
    CHECK(b.takeKept().empty());
    fill(p, { "/1", "/2", "/a" }); a.save();
    CHECK(a.takeKept().empty());
    // A list this player has added and not written yet: its number may be the one the kept one takes.
    const int own = b.add("Own");
    fill(q, { "/1", "/2", "/b" }); fill(b.rows(own), { "/own" }); b.save();
    const std::string kept = b.takeKept();
    CHECK(kept.find("(2)") != std::string::npos);
    fill(q, { "/1", "/2", "/b", "/b2" }); b.save();       // its own version by now: not kept again
    CHECK(b.takeKept().empty());
    std::set<V> all;
    {
        PlaylistManager r; Playlists l(r); const auto o = l.open(d);
        CHECK(o.problems.empty());
        l.each([&](PlaylistManager& x) { all.insert(paths(x)); });
        CHECK(all.count({ "/1", "/2", "/a" }) && all.count({ "/1", "/2", "/b", "/b2" }) && all.count({ "/own" }));
    }
    // Removed here, changed there in the meantime: what was changed stays.
    const std::string e = folder("two-drop");
    int two = 0;
    { PlaylistManager x; Playlists l(x); l.open(e); fill(x, { "/1" }); two = l.add("Two"); fill(l.rows(two), { "/t" }); l.save(); }
    PlaylistManager x; Playlists f(x); f.open(e);
    PlaylistManager y; Playlists g(y); g.open(e);
    fill(f.rows(two), { "/t", "/new" }); f.save();
    CHECK(g.remove(two)); g.save();
    CHECK(!g.takeKept().empty());
    PlaylistManager z; Playlists l(z); l.open(e);
    std::set<V> left; l.each([&](PlaylistManager& w) { left.insert(paths(w)); });
    CHECK(left.count({ "/t", "/new" }) && !left.count({ "/t" }));
}

static void full() {
    const std::string d = folder("full");
    PlaylistManager p; Playlists l(p); l.open(d);
    fill(p, { "/1" });
    l.save();
    fs::remove_all(d); spit(d, "a file where the folder was");
    p.addTrack("https://radio.example/a");
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));       // one file is written once a second
    l.tick();
    std::this_thread::sleep_for(std::chrono::milliseconds(700));
    l.tick();
    CHECK(!l.takeError().empty());
    CHECK(l.takeError().empty());
    CHECK(p.size() == 2);
    fs::remove(d); fs::create_directories(d);
    l.save();
    PlaylistManager q; Playlists m(q); m.open(d);
    CHECK(q.size() == 2);
}

// The program is ended by force while it writes, again and again. What is there is always
// a whole list, at least as new as the last one that was finished.
static int childMain(const std::string& d) {
    PlaylistManager p; Playlists l(p); l.open(d);
    for (int n = (int)p.size();; ++n) {
        std::vector<PlaylistEntry> r = p.entries();
        r.push_back(row("/k/" + std::to_string(n), std::string(200, 'x')));
        p.restoreRows(std::move(r), (std::size_t)n);
        l.save();
        std::ofstream(d + "/done", std::ios::trunc) << n + 1;
    }
}
static void killed(const char* self) {
    const std::string d = folder("killed");
    std::size_t least = 0;
    for (int round = 0; round < 12; ++round) {
#ifdef _WIN32
        std::string cmd = std::string("\"") + self + "\" --child \"" + d + "\"";
        STARTUPINFOA si{}; si.cb = sizeof si; PROCESS_INFORMATION pi{};
        CHECK(CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi));
        std::this_thread::sleep_for(std::chrono::milliseconds(150 + round * 13));
        TerminateProcess(pi.hProcess, 9); WaitForSingleObject(pi.hProcess, INFINITE);
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
#else
        const pid_t c = fork();
        if (c == 0) { execl(self, self, "--child", d.c_str(), (char*)nullptr); _exit(127); }
        std::this_thread::sleep_for(std::chrono::milliseconds(150 + round * 13));
        kill(c, SIGKILL); int st = 0; waitpid(c, &st, 0);
#endif
        PlaylistManager p; Playlists l(p); const auto o = l.open(d);
        CHECK(o.problems.empty());
        CHECK(p.size() >= least);
        const std::string done = slurp(d + "/done");
        if (!done.empty()) CHECK(p.size() >= (std::size_t)std::atoi(done.c_str()));
        for (std::size_t i = 0; i < p.size(); ++i) CHECK(p.at(i).path == "/k/" + std::to_string(i));
        least = p.size();
    }
    CHECK(least > 12);
    std::printf("ended by force 12 times, %zu rows\n", least);
}

int main(int argc, char** argv) {
    if (argc > 2 && std::string(argv[1]) == "--child") return childMain(argv[2]);
    std::srand((unsigned)std::chrono::steady_clock::now().time_since_epoch().count());
    formats();
    switching();
    shuffle();
    onDisk();
    damage();
    twoPlayers();
    full();
    killed(argv[0]);
    fs::remove_all(fs::path(folder("end")).parent_path());
    std::printf(g_fail ? "playlists_test: %d FAILED\n" : "playlists_test: ok\n", g_fail);
    return g_fail ? 1 : 0;
}
