// engine_cd_test - a CD in the engine, with an IMITATION of a drive (core::cdio()
// is defined here and nowhere else in this test): opened from an interface in
// another place, played with nobody there, stopped and opened again, busy, empty,
// pulled out. What a real drive does (spin-up, read errors, a stuck tray) is not
// tested by this. Then the CD beside the playlist (CdDeck.h) as an engine owns it and
// interfaces come and go. Real audio manager on a muted device, both systems.
// Experimental (detachable engine, step F4). Exit 77: no audio device here.

#include "CdClient.h"
#include "Engine.h"
#include "EngineServer.h"
#include "LocalPlayer.h"
#include "MBLookup.h"
#include "RemotePlayer.h"
#include "core/ICdIo.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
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
    std::atomic<std::uint32_t> watched { 0 }; std::atomic<bool> read_there { false };      // did a read begin at this sector?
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
        ++g_drive.reads; if (lba == g_drive.watched) g_drive.read_there = true; if (!g_drive.disc) return false;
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

// ── The CD beside the playlist, seen from another process ────────────────────
// The deck itself is tested in cd_deck_test. Here: that the engine owns it. The disc,
// its list, whose turn it is and what it interrupted are there with no interface, are
// the same for everybody, and are found again by the interface that comes back.
static std::string tone(const std::filesystem::path& dir, const char* name, int seconds) {
    const std::filesystem::path f = dir / name;
    std::FILE* o = std::fopen(f.string().c_str(), "wb"); if (!o) return {};
    const std::uint32_t rate = 44100, n = rate * static_cast<std::uint32_t>(seconds) * 4;
    auto u32 = [&](std::uint32_t v) { std::fwrite(&v, 4, 1, o); }; auto u16 = [&](std::uint16_t v) { std::fwrite(&v, 2, 1, o); };
    std::fwrite("RIFF", 1, 4, o); u32(36 + n); std::fwrite("WAVEfmt ", 1, 8, o); u32(16); u16(1); u16(2); u32(rate); u32(rate * 4); u16(4); u16(16); std::fwrite("data", 1, 4, o); u32(n);
    for (std::uint32_t i = 0; i < n / 4; ++i) { const auto s = static_cast<std::int16_t>(2000 * std::sin(i * 0.03)); std::fwrite(&s, 2, 1, o); std::fwrite(&s, 2, 1, o); }
    std::fclose(o); return f.string();
}

static void deck_beside_the_playlist(const std::string& name, const std::filesystem::path& dir) {
    using engineproto::Result;
    g_drive.disc = true; g_drive.busy = false; g_drive.second_disc = 0;
    const std::string f1 = tone(dir, "one.wav", 20), f2 = tone(dir, "two.wav", 20), f3 = tone(dir, "three.wav", 20);
    NoStore store; AudioManager am; PlaylistManager pl; am.setVolume(0.0f); am.toggleMute();
    Engine engine(am, pl, MBLookup::computeDiscId); engine.drives = [] { return std::vector<std::string>{ "Y", "Z" }; };      // Y never answers
    engine.installAdvancePolicy(); engine.services().attachStore(&store);
    EngineServer server(engine, pl, "test", "remoct-x"); core::ListenResult lr; std::string why; CHECK(server.start(name, lr, why)); engine.startClock();
    auto attach = [&] { enginelink::Link l; std::unique_ptr<RemotePlayer> r; if (enginelink::open(l, name, "test", "remoct-x", why) == enginelink::Open::Ok) { r = std::make_unique<RemotePlayer>(std::move(l)); if (!r->ready(why)) r.reset(); } return r; };
    auto held = [&](auto f) { Engine::Guard g(engine); return f(); };
    auto until = [&](auto p, int ms) { for (int t = 0; t < ms; t += 10) { if (p()) return true; nap(10); } return p(); };
    auto kinds = [&](RemotePlayer& r) { std::vector<services::Notice> v; for (int i = 0; i < 12; ++i) { r.pump(); nap(10); for (auto& n : r.takeNotices()) v.push_back(n); } return v; };
    auto count = [](const std::vector<services::Notice>& v, Kind k) { int n = 0; for (const auto& x : v) n += x.kind == k; return n; };
    auto row = [&](RemotePlayer& r, int i) { engineproto::Command k; k.cmd = Cmd::PlayRow; k.index = i; return r.execute(k); };
    auto say = [&](RemotePlayer& r, Cmd c, const std::string& t = {}, int index = -1, bool flag = false) { engineproto::Command k; k.cmd = c; k.text = t; k.index = index; k.flag = flag; return r.execute(k); };

    auto r = attach(); CHECK(r != nullptr); if (!r) return; auto c = std::make_unique<CdClient>(*r);
    for (const std::string& f : { f1, f2, f3 }) CHECK(r->edit().addTrack(f) != std::string::npos);
    CHECK(row(*r, 1).result == Result::Ok && r->state() == PlaybackState::Playing); r->command(Cmd::SeekTo, 6.0);
    // 1. A disc is loaded: nothing else happens. What plays goes on, the playlist is as it was.
    CHECK(!c->disc().loaded() && c->rev() > 0 && !c->hasOwnList()); const std::uint64_t gen = held([&] { return am.playGeneration(); });
    CHECK(c->load("Y", false) == CdOpen::Busy || c->load("Y", false) == CdOpen::NoDisc);
    CHECK(c->load("Z", false) == CdOpen::Ready && c->hasOwnList() && c->disc().drive == "Z" && c->disc().tracks.size() == 3 && c->disc().model == "IMITATION DRIVE" && c->disc().leadout_frame == 150 + 675 && c->rows().size() == 3 && c->rows().at(1).path == "Z:CD Track 02");
    CHECK(c->disc().id.size() == 28 && c->disc().id == held([&] { return engine.deck().disc().id; }) && c->disc().offsets == held([&] { return engine.deck().disc().offsets; }));
    CHECK(r->playlist().size() == 3 && r->playlist().current() == 1 && r->state() == PlaybackState::Playing && !r->cdMode() && r->currentTrack().path == f2 && held([&] { return am.playGeneration(); }) == gen && !c->discPlays() && !c->session().valid);
    const std::string id = c->disc().id;
    // 2. Its words, told by one interface, are everybody's, and no reason to think of another disc.
    auto r2 = attach(); CHECK(r2 != nullptr); if (!r2) return; CdClient c2(*r2); const std::uint64_t load = r2->cdSheet().load, rev = c2.rev();
    { std::map<int, nowplaying::DiscTrack> t; for (int i = 1; i <= 3; ++i) t[i] = { "Song " + std::to_string(i), "Band", "Disc" }; r->setDiscTitles(t, false); }
    CHECK(until([&] { r2->pump(); return c2.rev() != rev; }, 2000)); CHECK(c2.titles().size() == 3 && c2.titles().at(2).title == "Song 2" && c2.rows().at(1).display_title == "Band - Song 2" && r2->cdSheet().load == load && !c2.assumed());
    // 3. The disc plays. The playlist stands still, and the engine knows what was interrupted.
    CHECK(c->playDiscRow(1) && c->discPlays() && r->cdMode() && r->cdCurrentTrack() == 2 && r->playlist().current() == 1 && r->playlist().size() == 3); { const CdSession s = c->session(); CHECK(s.valid && s.path == f2 && s.pos >= 5.5 && s.pos < 12.0 && !s.live); }
    CHECK(until([&] { r2->pump(); return c2.discPlays() && c2.session().valid && c2.rows().current() == 1; }, 2000));
    CHECK(c->rowStamp() != static_cast<int>(r->playlist().current()));
    // 4. Everybody leaves. The disc goes on in its own list, and who comes back finds both.
    c.reset(); r.reset(); r2.reset(); CHECK(until([&] { return server.clients() == 0; }, 3000));
    CHECK(until([&] { return held([&] { return am.cdCurrentTrack() == 3; }); }, 8000)); CHECK(held([&] { return pl.current() == 1 && pl.size() == 3; }));
    CHECK(held([&] { const auto n = engine.services().nowPlaying(); return n.kind == nowplaying::Kind::Disc && n.title == "Song 3" && n.artist == "Band" && n.album == "Disc"; }));
    { const engineproto::Status s = held([&] { return engine.status(); }); CHECK(s.path == cdid::make(id, 3) && s.title == "Song 3" && s.artist == "Band" && s.disc_id == id && s.disc_drive == "Z" && s.disc_tracks == 3 && s.disc_plays && s.disc_waits == f2); }
    r = attach(); CHECK(r != nullptr); if (!r) return; c = std::make_unique<CdClient>(*r);
    CHECK(c->discPlays() && c->hasOwnList() && c->disc().id == id && c->rows().current() == 2 && c->titles().size() == 3 && c->rows().at(2).display_title == "Band - Song 3" && c->session().path == f2 && r->playlist().current() == 1);
    // 5. The end of the disc's list is an end. Then what it interrupted goes on, from its place.
    CHECK(until([&] { r->pump(); return r->state() == PlaybackState::Stopped; }, 9000)); CHECK(c->session().valid && r->playlist().current() == 1);
    CHECK(c->resumeSession().result == Result::Ok && r->currentTrack().path == f2 && !c->discPlays() && !c->session().valid); CHECK(until([&] { r->pump(); return r->positionSec() >= 5.5; }, 1500));
    { const auto x = c->resumeSession(); CHECK(x.result == Result::Refused && x.message == "nothing waits"); }
    // Space right after an end: the engine says that there was nothing to pause, and the interface goes on with what waits.
    { const auto x = say(*r, Cmd::Toggle), y = say(*r, Cmd::Toggle); CHECK(x.result == Result::Ok && x.started && y.started); }
    // 6. Next and previous belong to what plays. When nothing does, to what the interface shows.
    CHECK(c->playDiscRow(0)); say(*r, Cmd::Next); CHECK(r->cdCurrentTrack() == 2 && r->playlist().current() == 1); say(*r, Cmd::Previous); CHECK(r->cdCurrentTrack() == 1 && r->playlist().current() == 1);
    r->command(Cmd::Stop); say(*r, Cmd::Next, "", 1); CHECK(c->discPlays() && r->cdCurrentTrack() == 2); r->command(Cmd::Stop); { const auto x = say(*r, Cmd::Next); CHECK(x.row_changed); } CHECK(!c->discPlays() && r->currentTrack().path == f3 && r->playlist().current() == 2);
    // 7. Into the playlist, on purpose, behind what is there. Not twice.
    const std::uint64_t gen2 = held([&] { return am.playGeneration(); });
    CHECK(c->append({ 3, 1 }, 0) == 2 && c->append({ 1 }, 0) == 0 && r->playlist().size() == 5 && r->playlist().at(3).path == cdid::make(id, 3) && r->playlist().at(3).display_title == "Band - Song 3" && r->playlist().at(4).path == cdid::make(id, 1));
    CHECK(held([&] { return am.playGeneration(); }) == gen2 && r->state() == PlaybackState::Playing);
    // Words that are found later (another release was chosen) are in the playlist too.
    { std::map<int, nowplaying::DiscTrack> t; for (int i = 1; i <= 3; ++i) t[i] = { "Tune " + std::to_string(i), "Band", "Disc" }; r->setDiscTitles(t, false); }
    CHECK(until([&] { r->pump(); return r->playlist().at(3).display_title == "Band - Tune 3"; }, 2000)); CHECK(c->rows().at(0).display_title == "Band - Tune 1");
    { std::map<int, nowplaying::DiscTrack> t; for (int i = 1; i <= 3; ++i) t[i] = { "Song " + std::to_string(i), "Band", "Disc" }; r->setDiscTitles(t, false); }
    CHECK(row(*r, 4).result == Result::Ok && r->cdCurrentTrack() == 1 && !c->discPlays() && r->playlist().current() == 4);
    CHECK(until([&] { r->pump(); return r->state() == PlaybackState::Stopped; }, 6000)); CHECK(r->playlist().current() == 4);         // the playlist's last row
    CHECK(row(*r, 3).result == Result::Ok); CHECK(until([&] { r->pump(); return r->cdCurrentTrack() == 1; }, 6000)); CHECK(r->playlist().current() == 4 && !c->discPlays());       // from entry to entry
    // 8. In the queue under the disc's name. A disc nobody loaded has no track to queue.
    CHECK(say(*r, Cmd::QueueAdd, cdid::make(id, 2)).result == Result::Ok && r->playlist().queueSize() == 1 && r->playlist().queueAt(0).display_title == "Band - Song 2"); CHECK(say(*r, Cmd::QueueAdd, "cdda:AAAAAAAAAAAAAAAAAAAAAAAAAAA-#01").result == Result::Refused);
    say(*r, Cmd::Next); CHECK(r->cdCurrentTrack() == 2 && r->playlist().queueSize() == 0 && r->playlist().current() == 4);
    // 9. Another disc in the drive. Its tracks are never played for the first one's: the entries wait, and what plays goes on.
    CHECK(row(*r, 0).result == Result::Ok); (void)kinds(*r); g_drive.second_disc = 1; const std::uint64_t gen3 = held([&] { return am.playGeneration(); });
    { const auto x = row(*r, 3); CHECK(x.result == Result::Refused && x.code == static_cast<int>(CdStart::OtherDisc) && x.message.find("Disc") != std::string::npos); } CHECK(r->currentTrack().path == f1 && r->playlist().current() == 0 && held([&] { return am.playGeneration(); }) == gen3);
    { const auto k = kinds(*r); CHECK(count(k, Kind::CdMissing) == 1 && count(k, Kind::CdGone) == 0); for (const auto& n : k) if (n.kind == Kind::CdMissing) CHECK(n.text == "Disc" && n.text2 == cdid::make(id, 3)); } CHECK(c->missing(cdid::make(id, 3)) && !c->missing(f1));
    const std::uint64_t load9 = r->cdSheet().load; CHECK(!c->check()); CHECK(r->cdSheet().load != load9); CHECK(c->disc().loaded() && c->disc().id != id && c->rows().size() == 3 && c->titles().empty() && c->rows().at(0).display_title.find("Song") == std::string::npos); { const auto k = kinds(*r); CHECK(count(k, Kind::CdSwapped) == 1); }
    CHECK(r->playlist().size() == 5 && r->currentTrack().path == f1);
    // The first disc again: found when it is asked for by name, also after somebody has looked into the drives.
    c->lookInto({ "Y", "Z" }); CHECK(c->missing(cdid::make(id, 3)));
    g_drive.second_disc = 0; CHECK(row(*r, 3).result == Result::Ok && r->cdCurrentTrack() == 3 && r->playlist().current() == 3); CHECK(!c->missing(cdid::make(id, 3)));
    // Changed while its rows are on the screen: the row is not played from the new disc, which is shown instead.
    CHECK(c->load("Z", false) == CdOpen::Ready && c->disc().id == id && row(*r, 0).result == Result::Ok); (void)kinds(*r); g_drive.second_disc = 1; CHECK(!c->playDiscRow(1));
    CHECK(c->disc().id != id && c->hasOwnList() && !c->discPlays() && r->state() == PlaybackState::Playing && r->currentTrack().path == f1); { const auto k = kinds(*r); CHECK(count(k, Kind::CdSwapped) == 1); }
    // Taken out: asked, it is gone, and the playlist keeps its entries.
    g_drive.disc = false; CHECK(!c->check() && !c->disc().loaded() && !c->hasOwnList() && r->playlist().size() == 5 && r->state() == PlaybackState::Playing); { const auto k = kinds(*r); CHECK(count(k, Kind::CdGone) == 1); }
    g_drive.disc = true; g_drive.second_disc = 0;
    // 10. A rip takes the drive for itself. Music from elsewhere goes on; the drive is refused, even to a media key.
    CHECK(c->load("Z", false) == CdOpen::Ready && c->disc().id == id && c->titles().size() >= 2);          // the entries brought their words along
    CHECK(row(*r, 0).result == Result::Ok); const std::uint64_t gen4 = held([&] { return am.playGeneration(); }); r->quietReader("Z"); CHECK(r->state() == PlaybackState::Playing && r->currentTrack().path == f1 && held([&] { return am.playGeneration(); }) == gen4);
    { const int reads = g_drive.reads, opens = g_drive.opens; CHECK(!c->playDiscRow(0) && row(*r, 3).code == static_cast<int>(CdStart::Busy) && !c->check() && c->load("Z", false) == CdOpen::Busy); CHECK(g_drive.reads == reads && g_drive.opens == opens); } CHECK(r->state() == PlaybackState::Playing && r->currentTrack().path == f1 && c->disc().id == id);
    { const auto k = kinds(*r); CHECK(count(k, Kind::CdBusy) >= 2 && count(k, Kind::CdGone) == 0); } r->ripEnds(); CHECK(c->playDiscRow(0) && c->discPlays());
    r->quietReader("Z"); CHECK(r->state() == PlaybackState::Stopped && c->session().path == f1); r->ripEnds();             // the disc itself played: it stops
    // 11. Let go before an eject: only what plays from that drive stops.
    CHECK(c->playDiscRow(0)); c->forgetDrive("Z"); CHECK(r->state() == PlaybackState::Stopped && !c->disc().loaded() && c->rows().empty() && r->playlist().size() == 5 && c->missing(cdid::make(id, 1)));
    CHECK(row(*r, 0).result == Result::Ok && c->load("", false) == CdOpen::Ready && c->disc().drive == "Z"); c->forgetDrive("Z"); CHECK(r->state() == PlaybackState::Playing);
    // 12. Pulled out while its list plays, with nobody there. Silence, the entries stay, and the way back is kept.
    CHECK(c->load("Z", false) == CdOpen::Ready && c->playDiscRow(0)); c.reset(); r.reset(); nap(200); g_drive.disc = false;
    CHECK(until([&] { return held([&] { return !am.cdMode() && !engine.deck().disc().loaded(); }); }, 12000)); CHECK(held([&] { return pl.size() == 5 && am.state() == PlaybackState::Stopped && engine.deck().session().path == f1; }));
    r = attach(); CHECK(r != nullptr); if (!r) return; c = std::make_unique<CdClient>(*r); CHECK(c->session().valid && !c->disc().loaded() && c->missing(cdid::make(id, 1)));
    CHECK(c->load("Z", false) == CdOpen::NoDisc); g_drive.disc = true; CHECK(c->resumeSession().result == Result::Ok && r->currentTrack().path == f1);
    // A track by its address, in the place of the playlist. Refused, it empties nothing.
    CHECK(say(*r, Cmd::Play, cdid::make(id, 2), -1, true).result == Result::Refused && r->playlist().size() == 5 && r->state() == PlaybackState::Playing);
    CHECK(c->load("Z", false) == CdOpen::Ready && say(*r, Cmd::Play, cdid::make(id, 2), -1, true).result == Result::Ok && r->playlist().size() == 1 && r->cdCurrentTrack() == 2 && !c->discPlays());
    // 13. In the place of the playlist, on purpose: what was in it stops, with one command.
    CHECK(c->load("Z", false) == CdOpen::Ready && c->append({}, 0, true) == 3 && r->playlist().size() == 3 && r->playlist().at(0).path == cdid::make(id, 1) && r->state() == PlaybackState::Stopped);
    // A drive that is in use changes nothing.
    r->quietReader("Z"); CHECK(c->load("Z", true) == CdOpen::Busy && r->playlist().size() == 3); r->ripEnds();
    // 14. The old way, when somebody has set it: the disc is the playlist, and has no list of its own.
    CHECK(c->load("Z", true) == CdOpen::Ready && c->disc().in_playlist && !c->hasOwnList() && r->playlist().size() == 3 && r->playlist().at(0).path == "Z:CD Track 01" && c->rows().size() == 3 && !c->playDiscRow(0));
    CHECK(row(*r, 0).result == Result::Ok && !c->discPlays() && r->cdCurrentTrack() == 1); CHECK(until([&] { r->pump(); return r->playlist().current() == 1 && r->cdCurrentTrack() == 2; }, 6000));
    // 15. The playlist is emptied: what waited in it is forgotten.
    r->command(Cmd::Stop); { const auto x = say(*r, Cmd::Toggle); CHECK(x.result == Result::Ok && !x.started && r->state() == PlaybackState::Stopped); } CHECK(c->load("Z", false) == CdOpen::Ready); r->edit().clear(); r->edit().addTrack(f1); CHECK(row(*r, 0).result == Result::Ok && c->playDiscRow(0) && c->session().valid); r->edit().clear(); CHECK(!c->session().valid && c->discPlays());
    // 16. Repeat-one in the disc's list: the same track again, and the scrobbler is told that it is a new pass.
    { const auto was = held([&] { pl.setRepeat(RepeatMode::One); return engine.services().replays(); }); CHECK(c->playDiscRow(1)); CHECK(until([&] { return held([&] { return engine.services().replays(); }) > was; }, 6000)); r->pump(); CHECK(r->cdCurrentTrack() == 2 && c->discPlays()); held([&] { pl.setRepeat(RepeatMode::Off); return 0; }); }
    // A file ends, and a track of the CD waits in the queue: it comes next.
    { r->edit().clear(); r->edit().addTrack(tone(dir, "short.wav", 2)); r->edit().addTrack(f1); CHECK(say(*r, Cmd::QueueAdd, cdid::make(id, 2)).result == Result::Ok && row(*r, 0).result == Result::Ok && !r->cdMode());
      CHECK(until([&] { r->pump(); return r->cdCurrentTrack() == 2; }, 6000)); CHECK(r->playlist().queueSize() == 0 && !c->discPlays() && r->playlist().current() == 0);
      CHECK(c->load("Z", false) == CdOpen::Ready); }
    // 17. What was interrupted can not be played any more: that is said.
    { const std::string g = tone(dir, "gone.wav", 5); r->edit().clear(); r->edit().addTrack(g); CHECK(row(*r, 0).result == Result::Ok && c->playDiscRow(0) && c->session().path == g); std::error_code ec; std::filesystem::rename(dir / "gone.wav", dir / "away.wav", ec);
      if (!ec) { const auto x = c->resumeSession(); CHECK(x.result == Result::Refused && !x.message.empty()); } }
    std::printf("beside the playlist: plays counted %zu\n", held([&] { return store.plays.size(); }));
    c.reset(); r.reset(); server.stop(); engine.stopClock(); Engine::Guard g(engine); am.stop();
}

int main() {
#ifdef _WIN32
    const int pid = _getpid(); const auto dir = std::filesystem::temp_directory_path() / ("remoct_engine_cd_" + std::to_string(pid)); std::filesystem::create_directories(dir);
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
        r->command(Cmd::Pause); CHECK(r->state() == PlaybackState::Paused && r->cdSource().paused()); r->command(Cmd::Resume);
        // A seek. The position tells how far the drive was read, and this one reads the last second at once: 2 or 3. What the drive was
        // asked for tells where the seek went: track 2 begins at sector 225, two seconds later is 375, where no read of an unbroken run begins.
        g_drive.watched = 375; r->command(Cmd::SeekTo, 2.0); CHECK(until([&] { r->pump(); return g_drive.read_there && r->cdPositionSec() >= 2; }, 900));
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
    deck_beside_the_playlist(name + "-b", dir);
#ifndef _WIN32
    std::error_code ec; std::filesystem::remove_all(dir, ec);
#endif
    if (g_fail == 0) std::printf("engine_cd_test: ALL PASS (%d checks)\n", g_checks.load());
    else             std::printf("engine_cd_test: %d FAILURE(S) of %d checks\n", g_fail.load(), g_checks.load());
    return g_fail != 0;
}
