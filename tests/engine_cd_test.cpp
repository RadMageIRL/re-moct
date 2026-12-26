// engine_cd_test - a CD in the engine, with an IMITATION of a drive (core::cdio()
// is defined here and nowhere else in this test): opened from an interface in
// another place, played with nobody there, stopped and opened again, busy, empty,
// pulled out. What a real drive does (spin-up, read errors, a stuck tray) is not
// tested by this. Real audio manager on a muted device, both systems.
// Experimental (detachable engine, step F4). Exit 77: no audio device here.

#include "Engine.h"
#include "EngineServer.h"
#include "LocalPlayer.h"
#include "MBLookup.h"
#include "RemotePlayer.h"
#include "core/ICdIo.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>
#ifndef _WIN32
#  include <cstdlib>
#  include <unistd.h>
#else
#  include <process.h>
#endif

using engineproto::Cmd;
using Kind = services::Notice::Kind;
static std::atomic<int> g_fail { 0 }, g_checks { 0 };
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); std::fflush(stdout); } } while (0)
static void nap(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// ── The imitation ────────────────────────────────────────────────────────────
struct Drive {
    std::atomic<bool> busy { false }, disc { true }; std::atomic<int> opens { 0 }, reads { 0 }, busy_for { 0 }; std::atomic<int> second_disc { 0 };
} g_drive;
static void msf(core::CdTocEntry& e, std::uint32_t f) { e.msf[0] = static_cast<std::uint8_t>(f / 4500); e.msf[1] = static_cast<std::uint8_t>(f % 4500 / 75); e.msf[2] = static_cast<std::uint8_t>(f % 75); }
struct Device : core::ICdDevice {
    bool readToc(core::CdToc& t) override {
        if (!g_drive.disc) return false;
        const std::uint32_t len = g_drive.second_disc ? 300 : 225;      // tracks of three seconds, or four
        t = {}; t.first = 1; t.last = 3;
        for (std::uint32_t i = 0; i < 3; ++i) { t.entries[i].track = static_cast<std::uint8_t>(i + 1); msf(t.entries[i], 150 + i * len); }
        t.entries[3].track = 0xAA; msf(t.entries[3], 150 + 3 * len);
        return true;
    }
    bool lastSessionFirstTrack(std::uint8_t& o) override { o = 1; return true; }
    bool readRaw(std::uint32_t lba, std::uint32_t n, bool, void* out, std::size_t size, std::size_t& got) override {
        ++g_drive.reads; if (!g_drive.disc) return false;
        auto* p = static_cast<std::int16_t*>(out); for (std::size_t i = 0; i < static_cast<std::size_t>(n) * 1176 && i * 2 < size; ++i) p[i] = static_cast<std::int16_t>(3000 * std::sin(static_cast<double>(lba * 588 + i / 2) * 0.05));
        got = size; return true;
    }
    void setSpeed(std::uint16_t) override {}
    bool mediaPresent() override { return g_drive.disc; }
    std::string model() override { return "IMITATION DRIVE"; }
};
struct Io : core::ICdIo {
    std::unique_ptr<core::ICdDevice> open(const std::string& d) override {
        ++g_drive.opens; if (d != "Z" || g_drive.busy) return nullptr;
        if (g_drive.busy_for > 0) { --g_drive.busy_for; return nullptr; }
        return std::make_unique<Device>();
    }
};
namespace core { ICdIo& cdio() { static Io io; return io; } }

struct NoStore : services::Store {
    std::vector<std::string> plays;
    bool servicesWanted() const override { return true; } services::Accounts accounts() const override { return {}; } void recordPlay(const std::string& p) override { plays.push_back(p); }
    double bookPosition(const std::string&) const override { return 0; } void setBookPosition(const std::string&, double) override {} double episodePosition(const std::string&) const override { return 0; }
    void setEpisodePosition(const std::string&, double) override {} void setEpisodePlayed(const std::string&, bool) override {} void save() override {}
};

int main() {
#ifdef _WIN32
    const int pid = _getpid();
#else
    const int pid = static_cast<int>(::getpid());
    const auto dir = std::filesystem::temp_directory_path() / ("remoct_engine_cd_" + std::to_string(pid)); std::filesystem::create_directories(dir); std::filesystem::permissions(dir, std::filesystem::perms::owner_all); ::setenv("XDG_RUNTIME_DIR", dir.string().c_str(), 1);
#endif
    const std::string name = "rmx-cdt-" + std::to_string(pid);
    {
        NoStore store; AudioManager am; PlaylistManager pl; am.setVolume(0.0f); am.toggleMute(); Engine engine(am, pl); engine.installAdvancePolicy(); engine.services().attachStore(&store);
        EngineServer server(engine, pl, "test", "remoct-x"); core::ListenResult lr; std::string why; CHECK(server.start(name, lr, why)); engine.startClock(); LocalPlayer local(engine, am, pl);
        auto attach = [&] { enginelink::Link l; std::unique_ptr<RemotePlayer> r; if (enginelink::open(l, name, "test", "remoct-x", why) == enginelink::Open::Ok) { r = std::make_unique<RemotePlayer>(std::move(l)); if (!r->ready(why)) r.reset(); } return r; };
        auto held = [&](auto f) { Engine::Guard g(engine); return f(); };
        auto until = [&](auto p, int ms) { for (int t = 0; t < ms; t += 10) { if (p()) return true; nap(10); } return p(); };
        // What the interface's [Drives] does, from the other side of the pipe.
        auto load = [&](RemotePlayer& r) { if (!r.openCD("Z")) return false; r.edit().clear(); for (const CDTrack& t : r.cdTracks()) r.edit().addCDTrack("Z:CD Track 0" + std::to_string(t.number), "CD Track 0" + std::to_string(t.number), t.duration_sec); r.rowMoved(0); return true; };
        auto row = [&](RemotePlayer& r, int i) { engineproto::Command k; k.cmd = Cmd::PlayRow; k.index = i; return r.execute(k); };
        auto kinds = [&](RemotePlayer& r) { std::vector<Kind> v; for (int i = 0; i < 12; ++i) { r.pump(); nap(10); for (const auto& n : r.takeNotices()) v.push_back(n.kind); } return v; };
        auto has = [](const std::vector<Kind>& v, Kind k) { int n = 0; for (const Kind x : v) n += x == k; return n; };

        auto r = attach(); CHECK(r != nullptr); if (!r) return 1;
        CHECK(!r->openCD("Y") && !r->cdMode());                                     // no such drive
        if (!load(*r)) { std::printf("no audio device\n"); return g_fail ? 1 : 77; }
        // 1. Opened from there: the disc is the engine's, its facts are everybody's.
        CHECK(r->cdMode() && r->playlist().size() == 3); const CdInfo a = r->cdSource(), b = held([&] { return local.cdSource(); });
        CHECK(a.driveLetter() == "Z" && a.driveModel() == "IMITATION DRIVE" && a.tracks().size() == 3 && a.tocOffsets() == b.tocOffsets() && a.fullLeadoutFrame() == b.fullLeadoutFrame() && a.fullLeadoutFrame() == 150 + 675);
        CHECK(held([&] { return am.cdSource().tocOffsets(); }) == a.tocOffsets());
        CHECK(row(*r, 0).result == engineproto::Result::Ok && r->state() == PlaybackState::Playing && r->cdCurrentTrack() == 1);
        // 2. The titles are told, then the interface goes. The disc plays on by itself, from track to track, and is scrobbled under its names.
        std::map<int, nowplaying::DiscTrack> t; for (int i = 1; i <= 3; ++i) { t[i].title = "Song " + std::to_string(i); t[i].artist = "Band"; t[i].album = "Disc"; } 
          const auto keep = [&] { return held([&] { return engine.services().nowPlaying().keep; }); };
          r->setDiscTitles(t, true); CHECK(keep() == nowplaying::Keep::DiscAssumed); r->clearDiscTitles(); CHECK(keep() == nowplaying::Keep::DiscUnmatched);
          r->setDiscTitles(t, false); CHECK(keep() == nowplaying::Keep::No); r.reset();
        CHECK(until([&] { return server.clients() == 0; }, 3000));
        CHECK(until([&] { return held([&] { return am.cdCurrentTrack() == 2 && am.cdPositionSec() >= 1; }); }, 8000));       // the second track, with nobody there
        { const nowplaying::Record rec = held([&] { return engine.services().nowPlaying(); }); CHECK(rec.kind == nowplaying::Kind::Disc && rec.artist == "Band" && rec.title == "Song 2" && rec.album == "Disc" && rec.duration == 3); }
        r = attach(); CHECK(r && r->cdMode() && r->cdCurrentTrack() >= 2 && r->playlist().at(0).path == "Z:CD Track 01" && r->playlist().current() >= 1); if (!r) return 1;
        CHECK(r->takeNotices().empty());
        CHECK(until([&] { r->pump(); return r->state() == PlaybackState::Stopped; }, 9000)); CHECK(held([&] { return !am.cdMode(); }));       // the end of the disc: stopped, and the drive is let go
        // 3. A row of the loaded disc, after the stop: opened again, and said so once to each.
        auto r2 = attach(); CHECK(r2 != nullptr); const int before = g_drive.opens;
        CHECK(row(*r, 1).result == engineproto::Result::Ok && r->cdCurrentTrack() == 2 && g_drive.opens == before + 1); CHECK(has(kinds(*r), Kind::CdOpenedAgain) == 1 && has(kinds(*r2), Kind::CdOpenedAgain) == 1);
        r->command(Cmd::Pause); CHECK(r->state() == PlaybackState::Paused && r->cdSource().paused()); r->command(Cmd::Resume); r->command(Cmd::SeekTo, 2.0); CHECK(until([&] { r->pump(); return r->cdPositionSec() == 2; }, 900));
        // A drive that is busy for a moment is waited for.
        r->command(Cmd::Stop); g_drive.busy_for = 2; CHECK(row(*r, 0).result == engineproto::Result::Ok && r->cdCurrentTrack() == 1); (void)kinds(*r);
        // Busy for good: refused, and the rows stay.
        r->command(Cmd::Stop); g_drive.busy = true; CHECK(row(*r, 0).result == engineproto::Result::Refused && !r->openCDAgain("Z")); { const auto k = kinds(*r); CHECK(has(k, Kind::CdBusy) == 2 && has(k, Kind::CdGone) == 0); } CHECK(r->playlist().size() == 3); g_drive.busy = false;
        // Another disc in the drive after a stop: it is opened, and its table of contents is the new one.
        g_drive.second_disc = 1; CHECK(r->openCDAgain("Z") && r->cdTracks()[0].length_lba == 300); CHECK(MBLookup::computeDiscId(1, 3, r->cdSource().tocOffsets()) != MBLookup::computeDiscId(1, 3, a.tocOffsets())); g_drive.second_disc = 0;
        // 4. An empty tray: the disc's rows go, in the list and in the queue, and nothing else does.
        r->command(Cmd::Stop); r->edit().addStream("http://127.0.0.1:9/x", "RADIO: x"); PlaylistEntry q; q.path = "Z:CD Track 03"; r->edit().queueAdd(q); (void)kinds(*r); g_drive.disc = false;
        CHECK(row(*r, 0).result == engineproto::Result::Refused); CHECK(r->playlist().size() == 1 && r->playlist().at(0).path == "http://127.0.0.1:9/x" && r->playlist().queueSize() == 0); { const auto k = kinds(*r); CHECK(has(k, Kind::CdGone) == 1 && has(k, Kind::CdBusy) == 0); }
        CHECK(has(kinds(*r2), Kind::CdGone) == 1); g_drive.disc = true;
        // 5. Pulled out while it plays, with nobody there to notice.
        CHECK(load(*r) && row(*r, 0).result == engineproto::Result::Ok); r2.reset(); r.reset(); nap(300); g_drive.disc = false;
        CHECK(until([&] { return held([&] { return !am.cdMode() && pl.empty(); }); }, 12000)); g_drive.disc = true;
        // 6. A rip: playback from the drive ends, the disc stays loaded, and the drive's facts are what the ripper needs.
        r = attach(); CHECK(r && load(*r) && row(*r, 0).result == engineproto::Result::Ok); if (!r) return 1; const int reads0 = g_drive.reads; CHECK(reads0 > 0); r->quietReader(); CHECK(r->cdCurrentTrack() == CDSource::kNoTrack && r->cdSource().tracks().size() == 3 && r->cdSource().driveLetter() == "Z");
        nap(50); const int reads1 = g_drive.reads; nap(300); CHECK(g_drive.reads == reads1); r->ripEnds();
        r->closeCD(true); CHECK(!r->cdMode());
        std::printf("plays counted: %zu, the drive was opened %d times\n", held([&] { return store.plays.size(); }), g_drive.opens.load());
        r.reset(); server.stop(); engine.stopClock(); Engine::Guard g(engine); am.stop();
    }
#ifndef _WIN32
    std::error_code ec; std::filesystem::remove_all(dir, ec);
#endif
    if (g_fail == 0) std::printf("engine_cd_test: ALL PASS (%d checks)\n", g_checks.load());
    else             std::printf("engine_cd_test: %d FAILURE(S) of %d checks\n", g_fail.load(), g_checks.load());
    return g_fail != 0;
}
