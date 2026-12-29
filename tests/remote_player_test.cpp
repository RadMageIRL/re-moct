// remote_player_test - an interface's two players side by side: the engine in
// this process (LocalPlayer) and the same engine reached over the system's local
// endpoint (EngineServer, RemotePlayer). Real audio manager, muted device, real
// pipe or socket. Runs on both systems; under the thread sanitizer it is what
// looks at the server, the engine's lock and playback together.
// Experimental (detachable engine, step F3).
//
//   1  every reader of the two gives the same, in every situation tried
//   2  every change to the playlist leaves engine and copies the same, also when
//      several clients change it at random
//   3  notices reach everybody once; commands from anywhere are seen everywhere
//   4  attach and detach again and again: playback does not notice
//   5  a client that dies in the middle of a rip leaves nothing behind
//   6  the engine ends: the client says so and refuses, and hangs in nothing
//
// Exit 77: no audio device here.

#include "Engine.h"
#include "EngineServer.h"
#include "LocalPlayer.h"
#include "ListsClient.h"
#include "RemotePlayer.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <thread>
#include <vector>
#ifndef _WIN32
#  include <unistd.h>
#else
#  include <process.h>
#endif

namespace fs = std::filesystem;
using engineproto::Cmd;
using clk = std::chrono::steady_clock;

static std::atomic<int> g_fail { 0 }, g_checks { 0 };
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); std::fflush(stdout); } } while (0)
static void nap(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

static std::string wav(const fs::path& dir, const std::string& name, double sec, double hz) {
    const std::string p = (dir / name).string(); std::ofstream f(p, std::ios::binary);
    const std::uint32_t n = static_cast<std::uint32_t>(sec * 44100), bytes = n * 4;
    auto u32 = [&](std::uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); }; auto u16 = [&](std::uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    f << "RIFF"; u32(36 + bytes); f << "WAVEfmt "; u32(16); u16(1); u16(2); u32(44100); u32(176400); u16(4); u16(16); f << "data"; u32(bytes);
    for (std::uint32_t i = 0; i < n; ++i) { const auto v = static_cast<std::int16_t>(9000 * std::sin(6.283185307 * hz * i / 44100)); u16(static_cast<std::uint16_t>(v)); u16(static_cast<std::uint16_t>(v)); }
    return p;
}

static std::string rowsOf(const PlaylistManager& p) {
    std::string s; for (const auto& e : p.entries()) s += e.path + "|" + e.display_title + "|" + std::to_string(e.duration_sec) + "\n";
    s += "Q\n"; for (int i = 0; i < p.queueSize(); ++i) s += p.queueAt(i).path + "|" + p.queueAt(i).display_title + "|" + std::to_string(p.queueAt(i).duration_sec) + "\n";
    return s + std::to_string(p.current()) + (p.shuffle() ? "S" : "-") + std::to_string(static_cast<int>(p.repeatMode())) + p.sortLabel() + std::to_string(p.contentRevision());
}

// Everything the interface can read, as text. The place in the track is left out: it moves.
static std::string readAll(PlayerPort& p) {
    char b[256]; std::string s; auto add = [&](const char* k, const std::string& v) { s += std::string(k) + "=" + v + "\n"; }; auto num = [&](const char* k, double v) { std::snprintf(b, sizeof b, "%.9g", v); add(k, b); };
    const TrackInfo& t = p.currentTrack(); num("state", static_cast<int>(p.state())); add("path", t.path); add("title", t.title); add("artist", t.artist); add("album", t.album); num("tdur", t.duration_sec); num("tbr", t.bitrate_kbps); num("tsr", t.sample_rate); num("tch", t.channels);
    add("genre", t.genre); add("comment", t.comment); num("year", t.year); num("no", t.track_num); num("rg", t.replaygain_db); num("size", static_cast<double>(t.file_size_bytes)); add("source", t.source_path);
    num("dur", p.durationSec()); num("br", p.bitrateKbps()); num("vol", p.volume()); num("mute", p.muted()); num("bal", p.balance()); num("speed", p.speed()); num("rgon", p.replayGain()); num("eq", p.eqEnabled());
    for (int i = -1; i <= kEqBands; ++i) if (i >= 0 && i < kEqBands) num("band", p.getEqGain(i));
    num("mix", p.endpointMixRate()); num("bpa", p.bitPerfectActive()); num("bpr", p.bitPerfectRequested()); num("dsp", p.dspActive()); num("dev", p.selectedDeviceIndex());
    num("stream", p.streamMode()); num("conn", p.streamConnecting()); num("buf", p.streamBuffering()); add("url", p.streamUrl()); add("np", p.streamNowPlaying()); add("art", p.streamArtUrl());
    const RemoctStreamInfo i = p.streamInfo(); num("sp", i.protocol); num("sf", i.format); num("ssr", i.sample_rate); num("skb", i.kbps_measured); num("sid", static_cast<double>(i.station_id)); num("caps", p.streamEncodedCaps());
    num("drain", p.recordingDrainSupported()); num("copy", p.recordingCopySupported()); const RecorderInfo r = p.recorder(); num("rec", r.recording()); num("cut", r.cutIndex()); num("cuts", r.finishedCuts()); num("ads", r.adsSkipped()); add("rerr", r.lastError());
    num("cd", p.cdMode()); num("cdt", p.cdCurrentTrack()); num("cdd", p.cdDurationSec()); const CdInfo c = p.cdSource(); add("drive", c.driveLetter()); add("model", c.driveModel()); num("tracks", static_cast<double>(c.tracks().size())); num("fail", static_cast<int>(c.lastOpenFail()));
    num("slm", p.sleepMinutes()); num("sll", p.sleepRemaining()); num("ep", p.playingEpisode()); add("epid", p.episodeId()); add("epp", p.episodePath()); add("epa", p.episodeExtras().art); add("epd", p.episodeExtras().art_disk); add("epc", p.episodeExtras().chapters); num("epf", p.episodeExtras().art_is_feed);
    for (const ListInfo& l : p.lists()) { num("list", l.id); add("name", l.name); num("n", static_cast<double>(l.rows)); num("at", static_cast<double>(l.row)); num("rev", static_cast<double>(l.rev)); num("sum", static_cast<double>(l.seconds)); num("sort", l.sort); num("load", l.loading); num("discs", l.discs); }
    num("plays", p.playingList()); num("several", p.severalLists());
    return s + rowsOf(p.playlist());
}

struct NoStore : services::Store {
    bool servicesWanted() const override { return false; } services::Accounts accounts() const override { return {}; } void recordPlay(const std::string&) override {}
    double bookPosition(const std::string&) const override { return 0; } void setBookPosition(const std::string&, double) override {} double episodePosition(const std::string&) const override { return 0; }
    void setEpisodePosition(const std::string&, double) override {} void setEpisodePlayed(const std::string&, bool) override {} void save() override {}
};

struct World {
    NoStore store;
    fs::path dir; std::string A, B, C, LONGA; std::string name;
    AudioManager am; PlaylistManager pl; std::unique_ptr<Engine> engine; std::unique_ptr<EngineServer> server; std::unique_ptr<LocalPlayer> local;
    std::shared_ptr<const std::vector<std::uint8_t>> cover; std::atomic<std::uint64_t> cover_version { 1 }; std::atomic<int> wanted { 0 }, told { 0 }, written { 0 };
    World() {
#ifdef _WIN32
        const int pid = _getpid();
#else
        const int pid = static_cast<int>(::getpid());
#endif
        name = "rmx-rpt-" + std::to_string(pid);
        dir = fs::temp_directory_path() / ("remoct_remote_player_" + std::to_string(pid)); fs::create_directories(dir);
#ifndef _WIN32
        ::setenv("XDG_RUNTIME_DIR", dir.string().c_str(), 1); fs::permissions(dir, fs::perms::owner_all);
#endif
        A = wav(dir, "A one.wav", 3, 220); B = wav(dir, "B two.wav", 3, 330); C = wav(dir, "C three.wav", 3, 440); LONGA = wav(dir, "D long.wav", 120, 262);
        am.setVolume(0.0f); am.toggleMute(); am.crossfade_secs = 0.0f;
        engine = std::make_unique<Engine>(am, pl); engine->installAdvancePolicy(); engine->services().attachStore(&store);
        std::vector<std::uint8_t> b(700000); for (std::size_t i = 0; i < b.size(); ++i) b[i] = static_cast<std::uint8_t>(i * 7 + i / 251); cover = std::make_shared<const std::vector<std::uint8_t>>(std::move(b));
        engine->cover_now = [this] { StationCover c; c.key = "A\tB"; c.resolved = true; c.bytes = cover; c.version = cover_version.load(); return c; };
        engine->cover_wanted = [this] { ++wanted; };
        engine->settings_changed = [this] { ++told; }; engine->settings_write = [this] { ++written; }; engine->settings_revision = [this] { return static_cast<std::uint64_t>(told.load()); };
        server = std::make_unique<EngineServer>(*engine, pl, "test", "remoct-x");
        core::ListenResult lr; std::string why; if (!server->start(name, lr, why)) std::printf("no endpoint: %s\n", why.c_str());
        engine->startClock(); local = std::make_unique<LocalPlayer>(*engine, am, pl);
    }
    ~World() { if (server) server->stop(); engine->stopClock(); { Engine::Guard g(*engine); am.stop(); } std::error_code ec; fs::remove_all(dir, ec); }
    std::unique_ptr<RemotePlayer> attach() {
        enginelink::Link l; std::string why;
        if (enginelink::open(l, name, "test", "remoct-x", why) != enginelink::Open::Ok) { std::printf("attach: %s\n", why.c_str()); return nullptr; }
        auto r = std::make_unique<RemotePlayer>(std::move(l)); if (!r->ready(why)) { std::printf("ready: %s\n", why.c_str()); return nullptr; }
        return r;
    }
    std::string localAll() { Engine::Guard g(*engine); return readAll(*local); }
    std::string localRows() { Engine::Guard g(*engine); return rowsOf(pl); }
};

// The two in the same situation. A frame is a moment old, so a few looks are allowed.
static bool same(World& w, RemotePlayer& r) {
    std::string a, b;
    for (int i = 0; i < 60; ++i) { r.pump(); nap(5); r.pump(); a = w.localAll(); b = readAll(r); if (a == b) return true; nap(10); }
    std::size_t k = 0; while (k < a.size() && k < b.size() && a[k] == b[k]) ++k; const std::size_t s = a.rfind('\n', k ? k - 1 : 0) + 1;
    std::printf("  engine: %.120s\n  client: %.120s\n", a.c_str() + s, b.c_str() + s);
    return false;
}

static bool parity(World& w) {
    auto r = w.attach(); CHECK(r != nullptr); if (!r) return false;
    CHECK(same(w, *r)); CHECK(r->remote() && r->alive() && !w.local->remote());
    PlaylistGate& e = r->edit();
    CHECK(e.addTrack(w.A) == 0 && e.addTrack(w.B) == 1 && e.addTrack(w.LONGA) == 2 && e.addTrack(w.C) == 3 && e.addTrack(w.B) == 1);
    CHECK(r->playlist().size() == 4 && r->playlist().at(2).path == w.LONGA && r->playlist().at(2).duration_sec == 120);        // at once, without a pump
    engineproto::Command play; play.cmd = Cmd::PlayRow; play.index = 2; const engineproto::Reply p = r->execute(play);
    CHECK(p.result == engineproto::Result::Ok);
    if (!p.started) { std::printf("no audio device\n"); return false; }
    CHECK(r->state() == PlaybackState::Playing && r->playlist().current() == 2 && r->currentTrack().path == w.LONGA);             // the same
    CHECK(same(w, *r));
    // Every setting, set by the remote client, read on both.
    r->setBalance(-0.3f); r->adjustSpeed(0.02f); r->setReplayGain(true); r->setEqEnabled(true); for (int b = 0; b < kEqBands; ++b) r->setEqGain(b, static_cast<float>(b) * 1.3f - 6.0f); r->setEqGain(3, 99.0f);
    r->command(Cmd::SetVolume, 35.0); r->command(Cmd::SetShuffle, 0, -1, true); r->command(Cmd::SetRepeat, 0, 2); r->command(Cmd::SetSleep, 0, 30); r->command(Cmd::ToggleMute); r->command(Cmd::ToggleMute);
    CHECK(r->balance() == -0.3f && r->eqEnabled() && r->getEqGain(3) == 12.0f && r->replayGain() && r->sleepMinutes() == 30 && std::fabs(r->volume() - 0.35f) < 1e-6f && r->playlist().shuffle() && r->playlist().repeatMode() == RepeatMode::All);
    { Engine::Guard g(*w.engine); CHECK(w.am.balance() == -0.3f && w.am.getEqGain(0) == -6.0f && w.am.replayGain()); }
    CHECK(same(w, *r));
    r->resetEq(); r->setEqEnabled(false); r->setBalance(0.0f); r->adjustSpeed(-0.02f); r->setReplayGain(false); r->command(Cmd::SetShuffle); r->command(Cmd::SetRepeat, 0, 0); r->command(Cmd::SetSleep, 0, 0);
    r->setPreferDigital(true); r->setProbeMinted(false); r->setRepinMode(2); r->setDeepLog(false); CHECK(same(w, *r));
    // The place in the track, between frames too.
    r->command(Cmd::SeekTo, 50.0); double p1 = r->positionSec(); CHECK(p1 >= 49.9 && p1 < 52.0); nap(300); double p2 = r->positionSec(); CHECK(p2 > p1 + 0.2 && p2 < p1 + 0.6);
    r->command(Cmd::Pause); CHECK(r->state() == PlaybackState::Paused); p1 = r->positionSec(); nap(100); CHECK(r->positionSec() == p1); CHECK(same(w, *r)); r->command(Cmd::Resume);
    // An episode and what belongs to it.
    engineproto::Command ep; ep.cmd = Cmd::PlayPath; ep.text = w.A; CHECK(r->execute(ep).started); r->markEpisode(w.A, "ep 1"); r->episodeArt("http://f/a", "/c/x", true); r->episodeChapters("http://f/c");
    CHECK(r->playingEpisode() && r->episodeId() == "ep 1" && r->episodeExtras().art == "http://f/a" && r->episodeExtras().art_is_feed && r->episodeExtras().chapters == "http://f/c"); CHECK(same(w, *r));
    r->execute(play); nap(150); r->pump(); nap(20); r->pump(); CHECK(!r->playingEpisode() && r->episodeExtras().art.empty()); CHECK(same(w, *r));
    // Refusals come back as such.
    engineproto::Command bad; bad.cmd = Cmd::PlayRow; bad.index = 99; CHECK(r->execute(bad).result == engineproto::Result::Refused); bad.cmd = Cmd::EqGain; bad.index = 10; CHECK(r->execute(bad).result == engineproto::Result::BadArgument);
    CHECK(!r->openCD("QQQ")); CHECK(!r->cdMode());
    RecOptions o; const engineproto::Reply rec = r->beginRecording(o, "S", w.dir.string()); CHECK(rec.result == engineproto::Result::Refused && !rec.message.empty());          // no station plays
    // Devices: the same names, and one that is not in the list is refused.
    std::vector<std::string> d1 = r->devices(), d2; { Engine::Guard g(*w.engine); d2 = w.local->devices(); } CHECK(d1 == d2 && !d1.empty());
    engineproto::Command dv; dv.cmd = Cmd::SetDevice; dv.index = 0; dv.text = "no such device"; CHECK(r->execute(dv).result == engineproto::Result::Refused); dv.index = 1000; dv.text.clear(); CHECK(r->execute(dv).result == engineproto::Result::Refused);
    // The spectrum's samples: they come once they are wanted. (The try to open a drive has stopped playback.)
    CHECK(r->execute(play).started);
    std::vector<float> x(static_cast<std::size_t>(kVizSamples)); int n = 0; float peak = 0;
    for (int i = 0; i < 80 && n == 0; ++i) { n = r->copySamples(x.data(), kVizSamples); r->pump(); nap(15); }
    CHECK(n == kVizSamples); n = 0; for (int i = 0; i < 40; ++i) { r->copySamples(x.data(), kVizSamples); for (float v : x) peak = std::max(peak, std::fabs(v)); r->pump(); nap(10); }
    std::printf("samples: %d, peak %.3f\n", kVizSamples, static_cast<double>(peak));
    // The cover, in pieces.
    StationCover c = r->stationCover(); CHECK(c.bytes && *c.bytes == *w.cover && c.key == "A\tB" && c.resolved); const auto same_bytes = c.bytes; c = r->stationCover(); CHECK(c.bytes == same_bytes);      // fetched once
    for (int i = 0; i < 4; ++i) { r->pump(); nap(15); } CHECK(w.wanted.load() > 0);
    // Settings.
    r->settleSettings(); CHECK(w.written.load() == 1); const auto rev = r->settingsRevision(); r->settingsWritten(); CHECK(w.told.load() == 1 && r->settingsRevision() != rev);
    return true;
}

static void changes(World& w) {
    auto a = w.attach(), b = w.attach(); CHECK(a && b); if (!a || !b) return;
    a->edit().clear(); CHECK(a->playlist().empty());
    // Rows added at the end are the only ones that are fetched.
    std::vector<PlaylistEntry> many; for (int i = 0; i < 950; ++i) a->edit().addIndexedTrack("/lib/" + std::to_string(i) + ".flac", "Artist", "Title " + std::to_string(i), 100 + i);
    CHECK(a->playlist().size() == 950 && a->playlist().at(949).display_title == "Artist - Title 949"); std::uint64_t f = a->rowsFetched();
    a->edit().addTrack(w.A); CHECK(a->rowsFetched() == f + 1);
    a->edit().setDisplayTitle(5, "Renamed"); CHECK(a->rowsFetched() == f + 1 + 951 && a->playlist().at(5).display_title == "Renamed");
    b->pump(); nap(10); b->pump(); nap(10); b->pump(); CHECK(rowsOf(b->playlist()) == w.localRows());
    // Each change once, by a, seen by b and the engine.
    PlaylistGate& e = a->edit(); auto seen = [&] { for (int i = 0; i < 60; ++i) { a->pump(); b->pump(); nap(5); const std::string y = w.localRows(); if (rowsOf(b->playlist()) == y && rowsOf(a->playlist()) == y) break; } const std::string x = w.localRows(); return rowsOf(a->playlist()) == x && rowsOf(b->playlist()) == x; };
    e.removeAt(0); CHECK(seen());
    { const std::string x = a->playlist().at(3).path, y = a->playlist().at(2).path;            // up is up and down is down, not only the same on both sides
      e.moveUp(3); CHECK(seen() && a->playlist().at(2).path == x && a->playlist().at(3).path == y); e.moveDown(2); CHECK(seen() && a->playlist().at(3).path == x && a->playlist().at(2).path == y); }
    e.moveDown(3); CHECK(seen()); e.cycleSort(); CHECK(seen()); e.addStream("http://x/y", "RADIO: y"); CHECK(seen()); e.addCDTrack("F:CD Track 01", "CD Track 01", 60); CHECK(seen());
    e.removeIf([](const PlaylistEntry& x) { return x.path.rfind("F:CD", 0) == 0 || x.duration_sec % 2 == 0; }); CHECK(seen()); CHECK(a->playlist().size() < 500);
    PlaylistEntry q; q.path = w.B; q.display_title = "Queued"; q.duration_sec = 3; e.queueAdd(q); e.queueAdd(q); q.path = w.C; e.queueAdd(q); CHECK(seen() && a->playlist().queueSize() == 3 && a->playlist().queueAt(0).duration_sec == 3 && a->playlist().queueAt(0).display_title == "Queued"); e.queueRemoveAt(0); CHECK(seen());
    e.queueRemoveIf([&](const PlaylistEntry& x) { return x.path == w.C; }); CHECK(seen() && a->playlist().queueSize() == 1); e.queueClear(); CHECK(seen());
    { std::ofstream m(w.dir / "list.m3u"); m << w.A << "\n" << w.B << "\n" << (w.dir / "gone.wav").string() << "\n"; } int missing = -1; e.clear(); const int n = e.loadPlaylist((w.dir / "list.m3u").string(), &missing); CHECK(n == 2 && missing == 1 && seen() && a->playlist().size() == 2);
    e.clear(); e.addDirectoryAsync(w.dir.string()); for (int i = 0; i < 200 && a->playlist().size() < 4; ++i) { a->pump(); nap(20); } CHECK(a->playlist().size() == 4 && seen());
    { std::ofstream s(w.dir / "x.cue"); s << "FILE \"D long.wav\" WAVE\n TRACK 01 AUDIO\n  TITLE \"One\"\n  INDEX 01 00:00:00\n TRACK 02 AUDIO\n  TITLE \"Two\"\n  INDEX 01 00:30:00\n"; } int added = 0; e.clear(); CHECK(e.addCueAlbum((w.dir / "x.cue").string(), &added) == 0 && added == 2 && seen() && a->playlist().at(1).display_title.find("Two") != std::string::npos);
    e.removeAt(999); CHECK(a->alive() && seen());                              // no such row: refused, nothing breaks
    CHECK(a->playlist().savePlaylist((w.dir / "saved.m3u").string()) && fs::exists(w.dir / "saved.m3u"));      // from its copy of the rows
    // Three at once, at random: two clients on threads of their own and the engine's own side.
    e.clear(); std::atomic<bool> go { true }; std::atomic<int> made { 0 };
    auto worker = [&](const std::function<PlaylistGate&()>& gate, const std::function<const PlaylistManager&()>& list, const std::function<void(const std::function<void()>&)>& held, unsigned seed) {
        std::mt19937 rng(seed);
        for (int i = 0; i < 160; ++i) held([&] {
            PlaylistGate& g = gate();                                       // edit() names the list for the call after it, so it belongs under the lock
            const std::size_t size = list().size(), at = size ? rng() % size : 0;
            switch (rng() % 9) { case 0: case 1: case 2: g.addIndexedTrack("/r/" + std::to_string(rng() % 300), "R", std::to_string(rng() % 99), 10); break; case 3: if (size) g.removeAt(at); break; case 4: if (size) g.moveUp(at); break; case 5: if (size) g.moveDown(at); break;
                                 case 6: if (size) g.setDisplayTitle(at, "t" + std::to_string(rng() % 9)); break; case 7: { PlaylistEntry x; x.path = "/q/" + std::to_string(rng() % 9); g.queueAdd(x); break; } default: if (list().queueSize()) g.queueRemoveAt(0); break; }
            ++made;
        });
    };
    auto free = [](const std::function<void()>& f2) { f2(); };
    std::thread t1([&] { worker([&]() -> PlaylistGate& { return a->edit(); }, [&]() -> const PlaylistManager& { return a->playlist(); }, free, 1); }), t2([&] { worker([&]() -> PlaylistGate& { return b->edit(); }, [&]() -> const PlaylistManager& { return b->playlist(); }, free, 2); });
    worker([&]() -> PlaylistGate& { return w.engine->edit(); }, [&]() -> const PlaylistManager& { return w.pl; }, [&](const std::function<void()>& f2) { Engine::Guard g(*w.engine); f2(); }, 3); t1.join(); t2.join(); (void)go;
    CHECK(made.load() == 480 && seen());
    std::printf("changes: 480 by three at once, %zu rows left, the same everywhere\n", a->playlist().size());
}

// Several playlists: each interface shows one of its own, one plays, and it is the engine that has them all.
static void severalLists(World& w) {
    auto a = w.attach(), b = w.attach(); CHECK(a && b); if (!a || !b) return;
    ListsClient la(*a), lb(*b); { Engine::Guard g(*w.engine); w.am.stop(); }
    auto even = [&] { for (int i = 0; i < 8; ++i) { a->pump(); b->pump(); nap(8); } };
    CHECK(la.several() && la.count() == 1 && la.playing() == la.idAt(0));
    const int one = la.idAt(0); a->edit(one).clear(); a->edit(one).queueClear(); while (a->playlist().sortMode() != PlaylistManager::SortMode::None) a->edit(one).cycleSort(); a->edit(one).addTrack(w.LONGA); a->edit(one).addTrack(w.A);
    const int two = la.add("Two"), three = la.add("Three"); CHECK(two > 0 && three > two && la.count() == 3 && la.info(two).rows == 0 && la.name(three) == "Three");
    la.shown(two); CHECK(a->edit(two).addTrack(w.B) == 0 && a->edit(two).addTrack(w.C) == 1 && la.rows(two).size() == 2 && a->playlist().size() == 2 && a->playlist().at(0).path == w.LONGA);
    CHECK(a->edit(three).addTrack(w.C) == 0 && la.info(three).rows == 1 && la.info(three).seconds == 3 && la.rows(three).empty());                               // not on screen here: known, not fetched
    even(); lb.shown(three); CHECK(lb.rows(three).size() == 1 && lb.rows(three).at(0).path == w.C && la.rows(two).size() == 2 && lb.name(two) == "Two");

    // A row of the list on screen is played: that list plays, for everybody. What the other one shows stays.
    engineproto::Command k; k.cmd = Cmd::PlayRow; k.index = 0; k.list = one; CHECK(a->execute(k).started && la.playing() == one);
    k.index = 1; k.list = two; CHECK(a->execute(k).started && la.playing() == two && a->playlist().at(1).path == w.C && a->playlist().current() == 1 && la.rows(two).size() == 2);
    even(); CHECK(lb.playing() == two && b->playlist().size() == 2 && b->playlist().at(0).path == w.B && lb.rows(three).size() == 1);
    k.index = 0; k.list = three; CHECK(b->execute(k).started && lb.playing() == three && b->playlist().size() == 1 && lb.rows(three).size() == 1);                // the one on screen here changes its place with the playing one
    even(); CHECK(la.playing() == three && a->playlist().size() == 1 && la.rows(two).size() == 2 && la.rows(two).at(1).path == w.C);
    k.index = 5; k.list = one; CHECK(a->execute(k).result == engineproto::Result::Refused && la.playing() == three && a->state() == PlaybackState::Playing);        // no such row: nothing changes
    k.index = 0; k.list = 999; CHECK(a->execute(k).result == engineproto::Result::Refused || la.playing() == three);

    // Next and previous go on in the list that plays, wherever they are pressed.
    k.index = 0; k.list = one; CHECK(b->execute(k).started); even();
    engineproto::Command nx; nx.cmd = Cmd::Next; nx.list = two; CHECK(a->execute(nx).started && a->playlist().at(a->playlist().current()).path == w.A && la.playing() == one);
    a->command(Cmd::SetShuffle, 0, -1, true); a->command(Cmd::SetRepeat, 0, 2); k.index = 0; k.list = two; CHECK(a->execute(k).started && a->playlist().shuffle() && a->playlist().repeatMode() == RepeatMode::All);   // one setting for all
    a->command(Cmd::SetShuffle); a->command(Cmd::SetRepeat, 0, 0); even();
    // Every list keeps its own row.
    CHECK(la.info(one).row == 1 && la.info(two).row == 0);

    // The queue is one for all; its tracks play and no list changes.
    PlaylistEntry q; q.path = w.LONGA; q.display_title = "Queued"; q.duration_sec = 120; a->edit(two).queueAdd(q); even(); CHECK(b->playlist().queueSize() == 1); nx.list = 0; CHECK(b->execute(nx).started && b->currentTrack().path == w.LONGA && lb.playing() == two); even(); CHECK(a->playlist().queueSize() == 0);

    // Names, places, copies.
    CHECK(la.rename(two, "Zwei") && !la.rename(two, "") && !la.rename(999, "x") && la.move(two, 1) && !la.move(two, 1) && la.placeOf(two) == 2); even(); CHECK(lb.name(two) == "Zwei" && lb.idAt(2) == two && lb.neighbour(two, 1) == one);
    const int four = la.copy(one, "Copy"); CHECK(four > two && la.placeOf(four) == 1 && la.info(four).rows == 2 && la.info(four).seconds == la.info(one).seconds); even(); CHECK(lb.has(four));
    int all = 0; lb.each([&](const PlaylistManager& l) { all += static_cast<int>(l.size()); }); CHECK(all == 2 + 2 + 1 + 2);
    b->edit().retitle(w.C, "New words"); even(); CHECK(la.rows(two).at(1).display_title == "New words" && lb.rows(three).at(0).display_title == "New words");

    // One of them is deleted while it is on screen elsewhere; then the one that plays.
    CHECK(la.remove(three)); even(); CHECK(!lb.has(three) && lb.rows(three).empty() && b->alive() && b->edit(three).addTrack(w.A) == std::string::npos);                                 // its rows go nowhere else
    b->edit(three).queueAdd(q); CHECK(b->playlist().queueSize() == 1); b->edit(three).queueRemoveIf([](const PlaylistEntry&) { return true; }); CHECK(b->playlist().queueSize() == 0);           // the queue is no list's
    la.shown(four); a->edit(four).removeIf([&](const PlaylistEntry& e) { return e.path == w.A; }); CHECK(la.info(four).rows == 1 && la.info(one).rows == 2); (void)a->edit(four).addTrack(w.A);
    CHECK(la.playing() == two && la.remove(two) && la.playing() == 0 && a->state() == PlaybackState::Playing && a->playlist().empty()); even(); CHECK(lb.playing() == 0 && b->playlist().empty() && b->currentTrack().path == w.LONGA);
    la.shown(one); nx.list = one; nx.index = -1; CHECK(a->execute(nx).result == engineproto::Result::Ok && la.playing() == one && a->playlist().size() == 2);        // the next key belongs to the list on screen then
    CHECK(la.remove(four) && !la.remove(one) && la.count() == 1);

    // Its only track is repeated and the list is deleted: the track plays to its end, and then nothing.
    { const int s = la.add("Short"); a->edit(s).addTrack(w.A); a->command(Cmd::SetRepeat, 0, 1); k.index = 0; k.list = s; CHECK(a->execute(k).started && la.remove(s) && a->state() == PlaybackState::Playing);
      for (int i = 0; i < 300 && a->state() != PlaybackState::Stopped; ++i) { a->pump(); nap(20); } CHECK(a->state() == PlaybackState::Stopped); a->command(Cmd::SetRepeat, 0, 0); }

    // Everybody goes and somebody comes: the lists, the names, what plays and what was on screen are the engine's.
    const int five = la.add("Five"); a->edit(five).addTrack(w.A); la.shown(five); k.index = 0; k.list = one; CHECK(a->execute(k).started); const std::string before = w.localAll().substr(w.localAll().find("list="));
    a.reset(); b.reset(); nap(100); auto c = w.attach(); CHECK(c != nullptr); if (!c) return; ListsClient lc(*c);
    CHECK(lc.count() == 2 && lc.shownId() == five && lc.rows(five).size() == 1 && lc.rows(five).at(0).path == w.A && lc.playing() == one && c->state() == PlaybackState::Playing); { const std::string x = readAll(*c); CHECK(x.substr(x.find("list=")) == before); }

    // At random: two interfaces that make, fill, play and delete lists, each looking at another one.
    std::atomic<int> done { 0 }; { Engine::Guard g(*w.engine); w.am.stop(); }
    auto worker = [&](unsigned seed) {
        auto r = w.attach(); if (!r) { ++g_fail; return; } ListsClient l(*r); std::mt19937 rng(seed);
        for (int i = 0; i < 150; ++i) {
            const auto v = l.all(); const int id = v[rng() % v.size()].id;
            switch (rng() % 9) { case 0: if (v.size() < 9) l.add("L" + std::to_string(seed) + "-" + std::to_string(i)); break; case 1: if (v.size() > 3) l.remove(id); break; case 2: l.shown(id); break;
                                 case 3: { engineproto::Command p; p.cmd = Cmd::PlayRow; p.index = 0; p.list = id; r->execute(p); break; } case 4: l.move(id, rng() % 2 ? 1 : -1); break; case 5: if (v.size() < 9) l.copy(id, "C" + std::to_string(seed) + "-" + std::to_string(i)); break;
                                 default: r->edit(id).addIndexedTrack("/z/" + std::to_string(rng() % 99), "R", std::to_string(i), 10); break; }
            const int s = l.shownId(); if (l.has(s)) (void)l.rows(s).size();
            ++done;
        }
    };
    std::thread t1([&] { worker(1); }), t2([&] { worker(2); }); t1.join(); t2.join(); CHECK(done.load() == 300 && c->alive()); CHECK(same(w, *c));
    for (const ListInfo& l : lc.all()) { lc.shown(l.id); if (l.id == lc.playing()) continue; const std::string mine = rowsOf(lc.rows(l.id)); Engine::Guard g(*w.engine); const std::string its = rowsOf(std::as_const(*w.engine).lists().rows(l.id)); CHECK(mine.substr(0, mine.find("Q\n")) == its.substr(0, its.find("Q\n"))); }
    std::printf("lists: 300 by two at once, %zu lists left, the same everywhere\n", lc.count());
    for (const ListInfo& l : lc.all()) if (lc.count() > 1) lc.remove(l.id);
}

// Requests as they lie on the wire, from a client that does not ask itself first whether they make sense.
static void rawRequests(World& w) {
    enginelink::Link l; std::string why; CHECK(enginelink::open(l, w.name, "test", "remoct-x", why) == enginelink::Open::Ok); if (!l.conn) return;
    auto answer = [&](const std::string& text, playerwire::Answer& a) { if (!l.send(text)) return false; for (int i = 0; i < 100; ++i) { const std::string t = l.next(50); if (enginewire::kindOf(t) == "answer") return playerwire::decodeAnswer(t, a, why); } return false; };
    auto edit = [&](std::uint64_t id, const char* op, long long index, const std::vector<std::uint64_t>& rows) { playerwire::json j = playerwire::base("edit", id); j["op"] = op; if (index >= 0) j["index"] = index; if (!rows.empty()) j["rows"] = rows; return playerwire::dump(j); };
    { Engine::Guard g(*w.engine); w.pl.clear(); w.pl.addTrack(w.A); w.pl.addTrack(w.B); } const std::string before = w.localRows();
    playerwire::Answer a;
    for (const char* op : { "remove", "up", "down", "title", "queue_remove" }) { a = {}; CHECK(answer(edit(1, op, 100000, {}), a) && a.id == 1 && !a.ok && a.message == "no such row"); }
    for (const char* op : { "remove_rows", "queue_remove_rows" }) { a = {}; CHECK(answer(edit(2, op, -1, { 0, 100000 }), a) && !a.ok && a.message == "no such row"); }
    CHECK(w.localRows() == before);
    a = {}; CHECK(answer(playerwire::askCover(3, w.cover->size() + 100), a) && !a.ok && a.bytes.empty()); a = {}; CHECK(answer(playerwire::askCover(4, w.cover->size() - 5), a) && a.ok && a.bytes.size() == 5);
    // What does not change is told once.
    auto frame = [&](std::uint64_t id) { l.send(playerwire::askFrame(id, false, false)); for (int i = 0; i < 100; ++i) { std::string t = l.next(50); if (enginewire::kindOf(t) == "frame") return t.size(); } return std::size_t(0); };
    { Engine::Guard g(*w.engine); w.am.stop(); } const std::size_t first = frame(5), second = frame(6); CHECK(first > 0 && second > 0 && second * 2 < first); std::printf("a frame with everything: %zu bytes, the next one: %zu\n", first, second);
}

static void everybodyOnce(World& w) {
    auto a = w.attach(), b = w.attach(); CHECK(a && b); if (!a || !b) return;
    { Engine::Guard g(*w.engine); (void)w.local->takeNotices(); } (void)a->takeNotices(); (void)b->takeNotices();
    a->edit().clear(); a->edit().addTrack(w.A);
    a->command(Cmd::SetSleep, 0, 1); { Engine::Guard g(*w.engine); w.engine->services().backdateSleepForTest(std::chrono::seconds(61)); }
    auto fired = [](std::vector<services::Notice> v) { int n = 0; for (const auto& x : v) n += x.kind == services::Notice::Kind::SleepTimerFired; return n; };
    int na = 0, nb = 0, nl = 0; for (int i = 0; i < 40; ++i) { a->pump(); b->pump(); nap(15); na += fired(a->takeNotices()); nb += fired(b->takeNotices()); Engine::Guard g(*w.engine); nl += fired(w.local->takeNotices()); }
    CHECK(na == 1 && nb == 1 && nl == 1);
    auto late = w.attach(); CHECK(late != nullptr); if (late) { for (int i = 0; i < 5; ++i) { late->pump(); nap(10); } CHECK(late->takeNotices().empty()); }      // what was before it came is not told to it
    // What nobody could be told when the engine began: the next one that comes, and only that one.
    { { Engine::Guard g(*w.engine); w.engine->say_at_start = "from the start"; } auto first = w.attach(), second = w.attach(); CHECK(first && second); if (!first || !second) return; const auto x = first->takeNotices();
      CHECK(x.size() == 1 && x[0].kind == services::Notice::Kind::AtStart && x[0].text == "from the start" && second->takeNotices().empty()); first.reset(); second.reset(); for (int i = 0; i < 100 && w.server->clients() > 3; ++i) nap(10); }
    b->command(Cmd::SetVolume, 0.0); a->pump(); nap(20); a->pump(); nap(20); a->pump(); CHECK(a->volume() == 0.0f && a->clients() == 3);
}

static void comeAndGo(World& w) {
    std::uint64_t play; double pos; { Engine::Guard g(*w.engine); w.pl.clear(); w.pl.addTrack(w.LONGA); engineproto::Command k; k.cmd = Cmd::PlayRow; k.index = 0; CHECK(w.engine->execute(k).started); play = w.am.playGeneration(); pos = w.am.positionSec(); }
    const auto t0 = clk::now(); std::atomic<int> cycles { 0 }; std::vector<std::thread> v;
    for (int k = 0; k < 4; ++k) v.emplace_back([&, k] { for (int i = 0; i < 25; ++i) { auto r = w.attach(); if (!r) { ++g_fail; return; } std::vector<float> x(static_cast<std::size_t>(kVizSamples)); for (int j = 0; j < i % 4; ++j) { r->copySamples(x.data(), kVizSamples); r->pump(); } if (k == 0) (void)r->devices(); ++cycles; } });
    for (auto& t : v) t.join();
    const double wall = std::chrono::duration<double>(clk::now() - t0).count(); double after; { Engine::Guard g(*w.engine); after = w.am.positionSec(); CHECK(w.am.playGeneration() == play && w.am.state() == PlaybackState::Playing); }
    CHECK(cycles.load() == 100 && std::fabs((after - pos) - wall) < 1.0);     // the clock of the music ran on as if nobody had been there
    std::printf("100 clients in %.1f s; the music went on by %.1f s; the engine's longest tick %u ms\n", wall, after - pos, w.engine->longestTickMs());
    for (int i = 0; i < 100 && w.server->clients() > 0; ++i) nap(20);
    CHECK(w.server->clients() == 0);
}

static void aRipThatDies(World& w) {
    { auto r = w.attach(); CHECK(r != nullptr); if (!r) return; r->quietReader(); { Engine::Guard g(*w.engine); CHECK(w.engine->ripActive()); } }        // it goes without a word about the rip
    bool over = false; for (int i = 0; i < 150 && !over; ++i) { nap(20); Engine::Guard g(*w.engine); over = !w.engine->ripActive(); } CHECK(over);
    auto r = w.attach(); if (!r) return; r->quietReader(); r->ripEnds(); Engine::Guard g(*w.engine); CHECK(!w.engine->ripActive());
}

static void theEngineEnds(World& w) {
    auto a = w.attach(), b = w.attach(); CHECK(a && b); if (!a || !b) return;
    CHECK(b->shutdownEngine()); for (int i = 0; i < 100 && !w.server->shutdownRequested(); ++i) nap(5);      // (the answer goes out first, then the wish is noted)
    CHECK(w.server->shutdownRequested());                                     // what the program does with it is main's
    w.server->stop();
    const auto t0 = clk::now(); for (int i = 0; i < 100 && a->alive(); ++i) { a->pump(); nap(10); }
    CHECK(!a->alive() && a->lostWhy() == "the engine is shutting down"); if (a->lostWhy() != "the engine is shutting down") std::printf("  said: %s\n", a->lostWhy().c_str()); CHECK(a->state() == PlaybackState::Stopped);
    CHECK(a->execute({ Cmd::Pause }).result == engineproto::Result::Refused); CHECK(a->edit().addTrack(w.A) == std::string::npos); CHECK(a->devices().empty()); a->pump(); (void)readAll(*a); (void)a->stationCover(); a->settleSettings();
    CHECK(std::chrono::duration<double>(clk::now() - t0).count() < 5.0);
    std::string why; enginelink::Link l; CHECK(enginelink::open(l, w.name, "test", "remoct-x", why) == enginelink::Open::NoEngine);
}

// What an interface waits for a key press: one command, there and back and a frame.
static void howLong(World& w) {
    auto r = w.attach(); if (!r) return; std::vector<double> c, e;
    for (int i = 0; i < 60; ++i) { auto t = clk::now(); r->command(Cmd::SetVolume, 0.0); c.push_back(std::chrono::duration<double, std::milli>(clk::now() - t).count()); t = clk::now(); r->edit().addIndexedTrack("/t/" + std::to_string(i), "a", "b", 1); e.push_back(std::chrono::duration<double, std::milli>(clk::now() - t).count()); }
    std::sort(c.begin(), c.end()); std::sort(e.begin(), e.end());
    std::printf("a command with the new state: median %.1f ms, worst %.1f; a row added: median %.1f ms, worst %.1f\n", c[30], c[59], e[30], e[59]);
}

int main() {
    std::printf("remote_player_test\n");
    World w;
    const bool device = parity(w);
    if (!device && g_fail == 0) return 77;
    howLong(w); changes(w); severalLists(w); rawRequests(w); everybodyOnce(w); comeAndGo(w); aRipThatDies(w); theEngineEnds(w);
    if (g_fail == 0) std::printf("remote_player_test: ALL PASS (%d checks)\n", g_checks.load());
    else             std::printf("remote_player_test: %d FAILURE(S) of %d checks\n", g_fail.load(), g_checks.load());
    return g_fail != 0;
}
