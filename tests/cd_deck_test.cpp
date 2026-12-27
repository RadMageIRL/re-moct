// cd_deck_test - the CD beside the playlist, through the REAL AudioManager and the real
// playlist, with imitations of two drives and three discs (core::cdio() is defined
// here). Built with miniaudio's null backend only: no sound device is opened anywhere.
//
// HONEST LIMIT: the imitation answers at once. Spin-up, a tray that opens under a
// running disc and a real device's timing stay a job for a disc in a drive.
#include "CdDeck.h"
#include "MBLookup.h"
#include "PortUtil.h"
#include "StringUtils.h"
#include "core/ICdIo.h"

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

static int g_fail = 0;
#define CHECK(cond) do { \
    if (!(cond)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

// ─── Discs and drives ────────────────────────────────────────────────────────────
struct FakeDisc { int tracks; uint32_t first_frame; uint32_t len; };      // len in sectors
static const FakeDisc DISC_A{ 3, 150, 150 };                              // three times two seconds
static const FakeDisc DISC_B{ 4, 150, 225 };
static const FakeDisc DISC_H{ 2, 150 + 750, 150 };                        // ten seconds before track 1

static std::map<std::string, const FakeDisc*> g_drives;                   // nullptr = empty tray
static std::map<std::string, bool>            g_busy;
static std::map<std::string, int>             g_opens;

struct Device final : core::ICdDevice {
    std::string drive;
    const FakeDisc* d;
    Device(std::string n, const FakeDisc* f) : drive(std::move(n)), d(f) {}
    static void msf(core::CdTocEntry& e, uint32_t f) {
        e.msf[0] = (uint8_t)(f / 4500); e.msf[1] = (uint8_t)((f % 4500) / 75); e.msf[2] = (uint8_t)(f % 75);
    }
    bool readToc(core::CdToc& t) override {
        if (!d) return false;
        t.first = 1; t.last = (uint8_t)d->tracks;
        for (int i = 0; i <= d->tracks; ++i) {
            t.entries[(size_t)i].track = i < d->tracks ? (uint8_t)(i + 1) : (uint8_t)0xAA;
            msf(t.entries[(size_t)i], d->first_frame + (uint32_t)i * d->len);
        }
        return true;
    }
    bool lastSessionFirstTrack(uint8_t& out) override { out = 1; return true; }
    bool readRaw(uint32_t, uint32_t, bool, void* out, std::size_t size, std::size_t& got) override {
        auto* p = static_cast<int16_t*>(out);
        for (std::size_t i = 0; i < size / 2; ++i) p[i] = 1000;
        got = size; return true;
    }
    void setSpeed(uint16_t) override {}
    bool mediaPresent() override { return d != nullptr; }
    std::string model() override { return "IMITATION DRIVE"; }
};
struct Io final : core::ICdIo {
    std::unique_ptr<core::ICdDevice> open(const std::string& n) override {
        ++g_opens[n];
        if (g_busy[n]) return nullptr;
        auto it = g_drives.find(n);
        if (it == g_drives.end()) return nullptr;
        return std::make_unique<Device>(n, it->second);
    }
};
namespace core { ICdIo& cdio() { static Io io; return io; } }

// ─── The rest of the bench ───────────────────────────────────────────────────────
static std::string wav(const std::filesystem::path& p, double secs) {
    const uint32_t frames = (uint32_t)(44100 * secs), bytes = frames * 4;
    std::ofstream f(p, std::ios::binary);
    auto u32 = [&](uint32_t v) { f.write((const char*)&v, 4); };
    auto u16 = [&](uint16_t v) { f.write((const char*)&v, 2); };
    f << "RIFF"; u32(36 + bytes); f << "WAVEfmt "; u32(16); u16(1); u16(2); u32(44100); u32(176400); u16(4); u16(16);
    f << "data"; u32(bytes);
    const std::vector<int16_t> s(frames * 2, 1000);
    f.write((const char*)s.data(), bytes);
    f.close();
    return p.string();
}

struct Bench {
    AudioManager    audio;
    PlaylistManager list;
    CdDeck          deck{ audio, list, MBLookup::computeDiscId };
    std::string     a, b, c;
    int             changed = 0;
    std::vector<std::string> heard;

    explicit Bench(const std::filesystem::path& dir) {
        deck.retry_ms = 0;
        deck.setDiscChanged([this] { ++changed; });
        a = wav(dir / "one.wav", 30); b = wav(dir / "two.wav", 30); c = wav(dir / "three.wav", 1.5);
        list.addTrack(a); list.addTrack(b); list.addTrack("http://127.0.0.1:9/station");
        audio.setTrackEndCallback([this] {                 // what main.cpp does
            if (deck.discPlays()) { deck.discTrackEnded(); return; }
            if (deck.playQueue()) return;
            if (list.repeatMode() == RepeatMode::One) { if (auto p = list.currentPath()) deck.startPath(*p); return; }
            if (!deck.playlistNext()) audio.stop();
        });
    }
    bool until(const std::function<bool()>& f, uint32_t ms) {
        const uint32_t t0 = port::tickMs();
        while (port::tickMs() - t0 < ms) { audio.pollEvents(); if (f()) return true; port::sleepMs(5); }
        return false;
    }
    int  cd() const { return audio.cdMode() ? audio.cdCurrentTrack() : -1; }
    bool plays(const std::string& p) { return !audio.cdMode() && audio.state() == PlaybackState::Playing && audio.currentTrack().path == p; }
};

static std::vector<std::string> paths(const PlaylistManager& p) {
    std::vector<std::string> v; for (const auto& e : p.entries()) v.push_back(e.path); return v;
}
static cdid::Note named(int n) { return { "The Band", "Song " + std::to_string(n), "The Album", 0, false }; }

int main() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("remoct_cd_deck_" + std::to_string(port::tickMs()));
    std::error_code ec; fs::create_directories(dir, ec);

    // ── The two kinds of path ────────────────────────────────────────────────────
    {
        const std::string id = "abcdefghijklmnopqrstuvwxyz._";
        const std::string p = cdid::make(id, 5);
        std::string i; int n = -1;
        CHECK(p == "cdda:" + id + "#05");
        CHECK(cdid::parse(p, i, n) && i == id && n == 5);
        CHECK(cdid::parse(cdid::make(id, 0), i, n) && n == 0);
        CHECK(cdid::parse(cdid::make(id, 99), i, n) && n == 99);
        for (const char* bad : { "", "cdda:", "cdda:abc#01", "cdda:abcdefghijklmnopqrstuvwxyz._", "cdda:abcdefghijklmnopqrstuvwxyz._#",
                                 "cdda:abcdefghijklmnopqrstuvwxyz._#123", "cdda:abcdefghijklmnopqrstuvwxyz._#1x",
                                 "cdda:abcdefghijklmnopqrstuvwxyz/_#01", "G:CD Track 01" })
            CHECK(!cdid::isPath(bad));
        CHECK(isCDTrackPath(p) && !isLoadedCDPath(p) && cdTrackNumber(p) == -1);
        CHECK(isCDTrackPath("G:CD Track 01") && isLoadedCDPath("sr0:CD Track 01"));
        CHECK(!isCDTrackPath("C:/music/song.flac") && !isStreamPath(p));
        // Names whose first part looks like the scheme are files.
        CHECK(!isCDTrackPath("cdda:notes.txt"));
    }

    g_drives = { { "F", &DISC_A }, { "G", nullptr } };
    { AudioManager probe; if (!probe.openCD("F")) { std::printf("no playback device, not even the silent one: SKIP\n"); return 77; } }

    // ── Loading leaves the playlist, its position, the queue and the music alone ─
    {
        Bench t(dir);
        const auto before = paths(t.list);
        t.list.selectAt(1); t.list.queueAdd(t.list.at(0));
        CHECK(t.deck.startPath(t.b) == CdDeck::Start::Started);
        t.audio.seekTo(12.0);
        CHECK(t.until([&] { return t.audio.positionSec() > 12.2; }, 3000));
        CHECK(t.deck.load("F", false) == CdDeck::Open::Ready);
        CHECK(t.plays(t.b));
        CHECK(paths(t.list) == before && t.list.current() == 1 && t.list.queueSize() == 1);
        CHECK(t.deck.hasOwnList() && t.deck.rows().size() == 3 && t.deck.disc().id.size() == cdid::kIdLen);
        CHECK(t.deck.rows().at(0).path == "F:CD Track 01" && t.deck.rows().at(0).duration_sec == 2);
        CHECK(t.changed == 1);
        CHECK(t.deck.load("F", false) == CdDeck::Open::Ready && t.changed == 1);          // the same disc again
        CHECK(t.deck.load("G", false) == CdDeck::Open::NoDisc && t.deck.hasOwnList());    // an empty tray takes nothing away
        CHECK(!t.deck.discPlays());

        // The disc plays; its own order, not the queue; then silence, and nothing resumes.
        const double at = t.audio.positionSec();
        CHECK(t.deck.playDiscRow(0) == CdDeck::Start::Started && t.deck.discPlays() && t.cd() == 1);
        CHECK(t.deck.session().valid && t.deck.session().path == t.b && t.deck.session().pos >= at);
        CHECK(t.deck.discNext() && t.cd() == 2);
        CHECK(t.deck.discPrevious() && t.cd() == 1);
        CHECK(t.deck.playDiscRow(1) == CdDeck::Start::Started);
        CHECK(t.until([&] { return t.cd() == 3; }, 5000));                                 // by itself
        CHECK(t.list.queueSize() == 1 && t.list.current() == 1);
        CHECK(t.until([&] { return t.audio.state() == PlaybackState::Stopped; }, 6000));
        CHECK(!t.until([&] { return t.audio.state() != PlaybackState::Stopped; }, 400));   // nothing starts
        CHECK(paths(t.list) == before && t.deck.discPlays());

        // The disc again: the session is still the file and not the end of the disc.
        CHECK(t.deck.playDiscRow(0) == CdDeck::Start::Started && t.deck.session().path == t.b);
        t.audio.stop();
        CHECK(t.deck.resumeSession() && t.plays(t.b) && !t.deck.discPlays());
        CHECK(t.until([&] { return t.audio.positionSec() >= at; }, 2000) && t.audio.positionSec() < at + 5);
        CHECK(t.list.current() == 1 && !t.deck.session().valid);
        CHECK(!t.deck.resumeSession());

        // Whoever plays a file from somewhere else ends the disc's turn.
        CHECK(t.deck.playDiscRow(0) == CdDeck::Start::Started);
        t.audio.closeCD(); t.audio.play(t.a);
        CHECK(!t.deck.discPlays() && !t.deck.session().valid);

        // Eject while the disc plays: silence, the list is as it was, and can go on.
        t.list.selectAt(0); CHECK(t.deck.startPath(t.a) == CdDeck::Start::Started);
        CHECK(t.deck.playDiscRow(2) == CdDeck::Start::Started);
        t.deck.unload();
        CHECK(t.audio.state() == PlaybackState::Stopped && !t.audio.cdMode());
        CHECK(!t.deck.disc().loaded() && t.deck.rows().empty() && paths(t.list) == before);
        CHECK(!t.until([&] { return t.audio.state() != PlaybackState::Stopped; }, 300));
        CHECK(t.deck.resumeSession() && t.plays(t.a));
        // Eject of a disc that does not play: the music goes on.
        CHECK(t.deck.load("F", false) == CdDeck::Open::Ready);
        t.deck.unload();
        CHECK(t.plays(t.a));
    }

    // ── Repeat and shuffle on the disc ───────────────────────────────────────────
    {
        Bench t(dir);
        CHECK(t.deck.load("F", false) == CdDeck::Open::Ready);
        t.list.setRepeat(RepeatMode::One);
        CHECK(t.deck.playDiscRow(1) == CdDeck::Start::Started);
        CHECK(!t.until([&] { return t.cd() != 2; }, 2600));                                // over once, and again
        t.list.setRepeat(RepeatMode::All);
        CHECK(t.until([&] { return t.cd() == 3; }, 4000) && t.until([&] { return t.cd() == 1; }, 4000));
        t.list.setRepeat(RepeatMode::Off); t.list.setShuffle(true);
        CHECK(t.deck.playDiscRow(0) == CdDeck::Start::Started);
        CHECK(t.deck.rows().shuffle() && t.deck.rows().repeatMode() == RepeatMode::Off);
        std::map<int, int> seen; seen[t.cd()]++;
        while (t.deck.discNext()) seen[t.cd()]++;
        for (const auto& kv : seen) CHECK(kv.second == 1);                                 // none twice
        t.audio.stop();
    }

    // ── CD entries: adding, playing in a mixed list, absent, another disc, back ──
    {
        Bench t(dir);
        CHECK(t.deck.load("F", false) == CdDeck::Open::Ready);
        const std::string id = t.deck.disc().id;
        CHECK(t.deck.append({ 2, 3 }, named) == 2);
        CHECK(t.deck.append({ 2, 3, 9 }, named) == 0);                                     // there already; no such track
        CHECK(t.list.size() == 5 && t.list.at(3).path == cdid::make(id, 2));
        CHECK(t.list.at(3).display_title == "The Band - Song 2" && t.list.at(3).duration_sec == 2);
        CHECK(t.deck.note(t.list.at(4).path) && t.deck.note(t.list.at(4).path)->album == "The Album");
        CHECK(t.deck.available(t.list.at(3).path) && t.deck.available(t.a));

        t.list.removeAt(2);                                                                // the station out of the way
        t.list.addTrack(t.c);                                                              // a b CD2 CD3 c
        t.list.selectAt(1);
        CHECK(t.deck.playlistNext() && t.cd() == 2 && t.list.current() == 2 && !t.deck.discPlays());
        CHECK(t.until([&] { return t.cd() == 3; }, 5000) && t.list.current() == 3);
        CHECK(t.until([&] { return t.plays(t.c); }, 5000) && t.list.current() == 4);       // and on to a file
        CHECK(t.until([&] { return t.audio.state() == PlaybackState::Stopped; }, 5000));
        CHECK(t.deck.playlistPrevious() && t.cd() == 3);

        // The CD view from inside a CD entry, and back to that entry.
        CHECK(t.deck.playDiscRow(0) == CdDeck::Start::Started && t.deck.session().path == cdid::make(id, 3));
        CHECK(t.deck.resumeSession() && t.cd() == 3 && !t.deck.discPlays());

        // Out of the drive: kept, marked, passed over; a drive is not asked for that.
        t.deck.unload(); g_drives["F"] = nullptr;
        CHECK(t.list.size() == 5 && !t.deck.available(t.list.at(2).path));
        CHECK(t.deck.missing(t.list.at(2).path) && !t.deck.looked() && !t.deck.missing(t.a));   // known without a look
        const int opens = g_opens["F"] + g_opens["G"];
        CHECK(t.deck.startPath(t.list.at(2).path) == CdDeck::Start::NoDisc);
        t.list.selectAt(1);
        CHECK(t.deck.playlistNext() && t.plays(t.c) && t.list.current() == 4);
        CHECK(t.deck.playlistPrevious() && t.plays(t.b) && t.list.current() == 1);
        CHECK(g_opens["F"] + g_opens["G"] == opens);

        // Another disc is never taken for it, whichever way it got there.
        g_drives["F"] = &DISC_B;
        t.deck.lookInto({ "F", "G" });
        CHECK(!t.deck.available(t.list.at(2).path) && t.deck.startPath(t.list.at(2).path) == CdDeck::Start::NoDisc);
        CHECK(t.plays(t.b));                                                               // and the music went on
        // Nothing but absent entries left: the end, not a loop.
        t.list.clear(); t.deck.restore(cdid::make(id, 1), named(1)); t.deck.restore(cdid::make(id, 2), named(2));
        t.list.setRepeat(RepeatMode::All);
        CHECK(!t.deck.playlistNext());
        t.list.setRepeat(RepeatMode::Off);

        // Back, in the other drive.
        g_drives["G"] = &DISC_A;
        t.deck.lookInto({ "F", "G" });
        CHECK(t.deck.driveOf(id) == "G" && t.deck.available(t.list.at(0).path));
        CHECK(t.deck.startPath(t.list.at(0).path) == CdDeck::Start::Started && t.cd() == 1);
        CHECK(t.audio.cdSource().driveLetter() == "G" && t.deck.disc().drive == "G" && t.deck.hasOwnList());

        // Changed behind the program's back: the disc that was seen there is another now.
        t.audio.stop(); g_drives["G"] = &DISC_B;
        CHECK(t.deck.startPath(t.list.at(1).path) == CdDeck::Start::OtherDisc && !t.audio.cdMode());
        CHECK(!t.deck.available(t.list.at(1).path));
        CHECK(t.deck.playDiscRow(0) == CdDeck::Start::OtherDisc && !t.audio.cdMode());

        // Two drives, two discs, one playlist: each entry from its own drive.
        g_drives["F"] = &DISC_A;
        CHECK(t.deck.load("G", false) == CdDeck::Open::Ready && t.deck.append({ 4 }, named) == 1);
        t.deck.renameEntries([](int n) { return cdid::Note{ "Other", "Name " + std::to_string(n), "", 0, false }; });
        CHECK(t.list.at(2).display_title == "Other - Name 4" && t.list.at(0).display_title == "The Band - Song 1");
        t.deck.lookInto({ "F" });
        CHECK(t.deck.startPath(t.list.at(0).path) == CdDeck::Start::Started && t.audio.cdSource().driveLetter() == "F" && t.cd() == 1);
        CHECK(t.deck.startPath(t.list.at(2).path) == CdDeck::Start::Started && t.audio.cdSource().driveLetter() == "G" && t.cd() == 4);

        // Busy is not empty.
        t.audio.stop(); g_busy["F"] = true;
        CHECK(t.deck.startPath(t.list.at(0).path) == CdDeck::Start::Busy && t.deck.available(t.list.at(0).path));
        CHECK(t.deck.load("F", false) == CdDeck::Open::Busy);
        g_busy["F"] = false;

        // The queue: an entry without its disc falls out, the next one plays.
        t.deck.forgetDrive("F"); g_drives["F"] = nullptr;
        PlaylistEntry q; q.path = cdid::make(id, 1); t.list.queueAdd(q); q.path = t.a; t.list.queueAdd(q);
        CHECK(t.deck.playQueue() && t.plays(t.a) && t.list.queueEmpty());
        t.audio.stop();
    }

    // ── What is known about discs that nobody has looked for ─────────────────────
    {
        Bench t(dir);
        g_drives = { { "F", &DISC_A }, { "G", nullptr } };
        Bench other(dir);
        CHECK(other.deck.load("F", false) == CdDeck::Open::Ready);
        const std::string id = other.deck.disc().id;
        t.list.clear();
        t.deck.restore(cdid::make(id, 1), named(1)); t.deck.restore(cdid::make(id, 2), named(2));   // a new start
        CHECK(!t.deck.available(t.list.at(0).path) && !t.deck.missing(t.list.at(0).path));
        // The first CD entry whose turn comes has the drives looked into, once.
        int asked = 0;
        t.deck.setDrives([&] { ++asked; return std::vector<std::string>{ "F", "G" }; });
        t.list.addTrack(t.a); t.list.selectAt(2); t.list.setRepeat(RepeatMode::All);
        CHECK(t.deck.playlistNext() && t.cd() == 1 && asked == 1);
        t.audio.stop(); g_drives["F"] = nullptr; t.deck.forgetDrive("F");
        CHECK(t.deck.missing(t.list.at(0).path));
        t.list.selectAt(2);
        CHECK(t.deck.playlistNext() && t.plays(t.a) && asked == 1);
        t.audio.stop();
    }

    // ── Is the loaded disc still the one in the drive? And a drive in other hands ──
    {
        Bench t(dir);
        g_drives = { { "F", &DISC_A }, { "G", nullptr } };
        CHECK(t.deck.check() == CdDeck::Open::NoDisc);
        CHECK(t.deck.load("F", false) == CdDeck::Open::Ready && t.deck.check() == CdDeck::Open::Ready);
        CHECK(t.deck.startPath(t.a) == CdDeck::Start::Started);
        g_drives["F"] = &DISC_B;
        CHECK(t.deck.check() == CdDeck::Open::OtherDisc && t.plays(t.a));                  // asking disturbs nothing
        g_busy["F"] = true;  CHECK(t.deck.check() == CdDeck::Open::Busy);
        g_busy["F"] = false; g_drives["F"] = nullptr;
        CHECK(t.deck.check() == CdDeck::Open::NoDisc && t.deck.disc().loaded());
        // Loading an emptied drive tells that its disc is gone.
        CHECK(t.deck.load("F", false) == CdDeck::Open::NoDisc && !t.deck.disc().loaded() && t.plays(t.a));

        g_drives["F"] = &DISC_A;
        CHECK(t.deck.load("F", false) == CdDeck::Open::Ready && t.deck.append({ 1 }, named) == 1);
        bool ripping = true;
        t.deck.setInUse([&](const std::string& d) { return ripping && d == "F"; });
        const int opens = g_opens["F"];
        CHECK(t.deck.playDiscRow(0) == CdDeck::Start::Busy && t.plays(t.a));
        CHECK(t.deck.startPath(t.list.at(3).path) == CdDeck::Start::Busy && t.plays(t.a));
        CHECK(t.deck.load("F", false) == CdDeck::Open::Busy && t.deck.disc().loaded());
        CHECK(g_opens["F"] == opens);                                                      // not touched at all
        // Its turn in the list, while the drive is in use: passed over.
        t.list.selectAt(1); t.list.removeAt(2);
        CHECK(!t.deck.playlistNext() || t.audio.state() != PlaybackState::Playing || !t.audio.cdMode());
        ripping = false;
        CHECK(t.deck.startPath(t.list.at(2).path) == CdDeck::Start::Started && t.cd() == 1);
        ripping = true;                                                                    // and if it stands open here
        CHECK(t.deck.startPath(t.list.at(2).path) == CdDeck::Start::Busy && t.deck.playDiscRow(1) == CdDeck::Start::Busy && t.cd() == 1);
        ripping = false;
        t.audio.stop();
    }

    // ── A session that can not go on is not lost ─────────────────────────────────
    {
        Bench t(dir);
        g_drives = { { "F", &DISC_A }, { "G", &DISC_B } };
        CHECK(t.deck.load("F", false) == CdDeck::Open::Ready && t.deck.append({ 2 }, named) == 1);
        t.list.selectAt(3);
        CHECK(t.deck.startPath(t.list.at(3).path) == CdDeck::Start::Started);
        CHECK(t.deck.load("G", false) == CdDeck::Open::Ready && t.deck.playDiscRow(0) == CdDeck::Start::Started);
        const std::string was = t.deck.session().path;
        CHECK(cdid::isPath(was));
        t.audio.stop(); g_drives["F"] = nullptr; t.deck.forgetDrive("F");
        CHECK(!t.deck.resumeSession() && t.deck.session().valid && t.deck.session().path == was);
        // The drive is known and busy: the try fails later, and the session stays all the same.
        g_drives["F"] = &DISC_A; t.deck.lookInto({ "F" }); g_busy["F"] = true;
        CHECK(!t.deck.resumeSession() && t.deck.session().valid && t.deck.session().path == was);
        g_busy["F"] = false;
        // A drive in other hands: refused, and neither the disc's turn nor the session goes.
        CHECK(t.deck.playDiscRow(0) == CdDeck::Start::Started && t.deck.session().path == was);
        bool ripping = true;
        t.deck.setInUse([&](const std::string& d) { return ripping && d == "F"; });
        CHECK(t.deck.startPath(was) == CdDeck::Start::Busy && t.deck.discPlays() && t.cd() == 1 && t.deck.session().path == was);
        ripping = false;
        // An entry of a disc that is nowhere, while another one is loaded: that one is not asked.
        const std::string none = cdid::make("abcdefghijklmnopqrstuvwxyz._", 1);
        const int opens = g_opens["F"] + g_opens["G"];
        CHECK(t.deck.startPath(none) == CdDeck::Start::NoDisc && t.deck.discPlays() && t.cd() == 1);
        CHECK(g_opens["F"] + g_opens["G"] == opens);
        t.audio.stop();
        g_drives["F"] = &DISC_A; t.deck.lookInto({ "F" });
        CHECK(t.deck.resumeSession() && t.cd() == 2 && t.audio.cdSource().driveLetter() == "F" && !t.deck.session().valid);
        t.audio.stop();
    }

    // ── A CD track that can not be played ends nothing ───────────────────────────
    {
        // The deck has seen the disc and does not know yet that it is gone.
        Bench t(dir);
        g_drives = { { "F", &DISC_A }, { "G", &DISC_B } };
        CHECK(t.deck.load("F", false) == CdDeck::Open::Ready && t.deck.append({ 1, 2 }, named) == 2);
        const std::string e = t.list.at(3).path;
        CHECK(t.deck.startPath(t.a) == CdDeck::Start::Started && t.plays(t.a));
        const auto gen = t.audio.playGeneration();
        g_drives["F"] = &DISC_B;
        CHECK(t.deck.startPath(e) == CdDeck::Start::OtherDisc && t.plays(t.a) && t.audio.playGeneration() == gen);
        CHECK(t.deck.playDiscRow(0) == CdDeck::Start::OtherDisc && t.plays(t.a) && !t.deck.discPlays() && !t.deck.session().valid);
        g_drives["F"] = &DISC_A; t.deck.lookInto({ "F" }); CHECK(t.deck.available(e));
        g_drives["F"] = nullptr;
        CHECK(t.deck.startPath(e) == CdDeck::Start::NoDisc && t.plays(t.a) && t.audio.playGeneration() == gen);
        g_drives["F"] = &DISC_A; t.deck.lookInto({ "F" }); g_busy["F"] = true;
        CHECK(t.deck.startPath(e) == CdDeck::Start::Busy && t.plays(t.a) && t.audio.playGeneration() == gen);
        g_busy["F"] = false;
        // The same while a CD plays from another drive.
        CHECK(t.deck.load("G", false) == CdDeck::Open::Ready && t.deck.playDiscRow(1) == CdDeck::Start::Started && t.cd() == 2);
        g_drives["F"] = nullptr;
        CHECK(t.deck.startPath(e) == CdDeck::Start::NoDisc && t.cd() == 2 && t.deck.discPlays() && t.audio.cdSource().driveLetter() == "G");
        g_drives["F"] = &DISC_A; t.deck.lookInto({ "F" });
        CHECK(t.deck.startPath(e) == CdDeck::Start::Started && t.cd() == 1 && t.audio.cdSource().driveLetter() == "F");
    }

    // ── A file takes the place of an entry ───────────────────────────────────────
    {
        Bench t(dir);
        g_drives = { { "F", &DISC_A } };
        CHECK(t.deck.load("F", false) == CdDeck::Open::Ready && t.deck.append({ 1, 2 }, named) == 2);
        t.list.selectAt(1);
        const std::string first = t.list.at(3).path;
        CHECK(t.list.replacePath(first, t.c));
        CHECK(t.list.size() == 5 && t.list.at(3).path == t.c && t.list.at(3).duration_sec == 1 && t.list.current() == 1);
        CHECK(cdid::isPath(t.list.at(4).path));
        const auto before = paths(t.list);
        CHECK(!t.list.replacePath(first, t.a) && !t.list.replacePath(t.list.at(4).path, (dir / "none.flac").string()));
        CHECK(paths(t.list) == before);
    }

    // ── The hidden track ─────────────────────────────────────────────────────────
    {
        Bench t(dir);
        g_drives = { { "F", &DISC_H } };
        CHECK(t.deck.load("F", false) == CdDeck::Open::Ready);
        CHECK(t.deck.rows().size() == 3 && t.deck.rows().at(0).path == "F:CD Track 00" && t.deck.disc().hidden_sec == 10);
        CHECK(t.deck.allTracks() == std::vector<int>({ 0, 1, 2 }));
        CHECK(t.deck.append(t.deck.allTracks(), nullptr) == 3 && t.list.at(3).display_title == "CD Track 00");
        CHECK(t.deck.startPath(t.list.at(3).path) == CdDeck::Start::Started && t.cd() == 0);
        t.deck.renameEntries(named);
        CHECK(t.list.at(4).display_title == "The Band - Song 1");
    }

    // ── The old way ──────────────────────────────────────────────────────────────
    {
        Bench t(dir);
        g_drives = { { "F", &DISC_A }, { "G", &DISC_B } };
        CHECK(t.deck.startPath(t.a) == CdDeck::Start::Started);
        CHECK(t.deck.load("F", true) == CdDeck::Open::Ready);
        CHECK(!t.deck.hasOwnList() && t.list.size() == 3 && t.list.at(0).path == "F:CD Track 01");
        CHECK(&t.deck.rows() == &t.list && t.audio.state() == PlaybackState::Stopped);
        CHECK(t.deck.startPath(t.list.at(0).path) == CdDeck::Start::Started && t.cd() == 1 && !t.deck.discPlays());
        CHECK(t.until([&] { return t.cd() == 2; }, 5000) && t.list.current() == 1);        // Linux too, now
        t.list.addTrack(t.a);
        CHECK(t.deck.load("F", true) == CdDeck::Open::Ready && t.list.size() == 3);        // again: cleared again
        t.list.addTrack(t.a);
        CHECK(t.deck.append({ 1 }, named) == 1);                                           // adding is there too
        t.deck.unload();
        CHECK(t.list.size() == 2 && t.list.at(0).path == t.a && cdid::isPath(t.list.at(1).path));
        // From the old way to the new one: what is in the playlist is not touched, but
        // for the rows of the disc that goes.
        CHECK(t.deck.load("F", true) == CdDeck::Open::Ready);
        t.list.addTrack(t.b);
        CHECK(t.deck.load("G", false) == CdDeck::Open::Ready && t.deck.hasOwnList() && t.deck.rows().size() == 4);
        CHECK(t.list.size() == 1 && t.list.at(0).path == t.b);
    }

    if (g_fail == 0) { std::printf("cd_deck_test: ALL PASS\n"); return 0; }
    std::printf("cd_deck_test: %d FAILURE(S)\n", g_fail);
    return 1;
}
