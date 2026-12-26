// engine_server_test - the engine reached by other processes of the same user
// (EngineServer over core::ILocalEndpoint, in the format of EngineWire.h).
//
// The REAL AudioManager, PlaylistManager and Engine on a real (muted) device, no
// UI, and clients that talk to it over the system's own local endpoint (a named
// pipe here), as a command line or an attached view would:
//
//   1. Hello both ways, then commands by name, replies, the status, the rows.
//   2. A second client is told when the situation changes.
//   3. What a client can not do: a wrong value is answered and the connection
//      stays; anything that is no request ends it with one sentence; so does a
//      frame over the limit, a first message that is no hello, a hello from
//      another protocol, and no hello at all.
//   4. A client that does not read is dropped; the engine's tick never waited.
//   5. A seventeenth client is turned away. A second engine under the same name
//      is told that one is running.
//   6. One listen is one scrobble and one play counted, while clients connect,
//      subscribe, command and vanish a hundred times.
//   7. Shutdown is asked for by a client and done by the host; the clients are
//      told goodbye; the name is free again.
//
// Needs an audio device: SKIPs (exit 77) when none can be opened. Windows only,
// like engine_clock_test. Every endpoint name is the test's own.
#ifdef _WIN32
#include "AudioManager.h"
#include "Engine.h"
#include "EngineServer.h"
#include "EngineWire.h"
#include "PlaylistManager.h"

#include <windows.h>
#include <process.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

static int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } } while (0)

using engineproto::Cmd; using engineproto::Command; using engineproto::Reply; using engineproto::Result; using engineproto::Status;

static bool writeWav(const std::string& path, double secs, double freq) {
    const uint32_t sr = 44100, frames = (uint32_t)(secs * sr), bytes = frames * 4;
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); u32(36 + bytes); std::fwrite("WAVEfmt ", 1, 8, f); u32(16);
    u16(1); u16(2); u32(sr); u32(sr * 4); u16(4); u16(16);
    std::fwrite("data", 1, 4, f); u32(bytes);
    for (uint32_t i = 0; i < frames; ++i) {
        const int16_t s = (int16_t)(0.3 * 32767.0 * std::sin(2.0 * 3.14159265358979 * freq * (double)i / sr));
        u16((uint16_t)s); u16((uint16_t)s);
    }
    std::fclose(f);
    return true;
}

// A client, as another process would be one: a connection and the wire format.
struct Client {
    std::unique_ptr<core::ILocalConn> conn;
    enginewire::FrameReader           frames;
    std::vector<std::string>          ready;
    std::uint64_t                     next_id = 0;
    bool                              broken = false;      // the reader found a frame it does not take

    bool open(const std::string& name) { std::string why; conn = core::connectLocal(name, why); return conn != nullptr; }
    bool sendText(const std::string& text) { const std::string f = enginewire::frame(text); return conn && conn->send(f.data(), f.size()); }
    bool sendRaw(const std::string& bytes) { return conn && conn->send(bytes.data(), bytes.size()); }
    // The next message, waiting at most `ms`. "" when none came or the connection ended.
    std::string next(int ms = 3000) {
        const DWORD t0 = GetTickCount();
        for (;;) {
            if (!ready.empty()) { std::string t = ready.front(); ready.erase(ready.begin()); return t; }
            if (!conn || (int)(GetTickCount() - t0) >= ms) return {};
            char buf[8192];
            const int n = conn->recv(buf, sizeof buf, 50);
            if (n < 0) { ended = true; return {}; }
            if (n > 0 && !frames.feed(buf, (std::size_t)n, ready)) broken = true;
        }
    }
    bool ended = false;
    // True when the connection is closed by the other side within `ms`.
    bool closedWithin(int ms) { const DWORD t0 = GetTickCount(); while ((int)(GetTickCount() - t0) < ms) { if (ended) return true; (void)next(50); } return ended; }
    // Hello both ways.
    bool greet(const std::string& name, enginewire::Hello* theirs = nullptr) {
        if (!open(name)) return false;
        enginewire::Hello h; std::string why;
        if (!enginewire::decodeHello(next(), h, why)) return false;
        if (theirs) *theirs = h;
        return sendText(enginewire::hello("test", "engine_server_test"));
    }
    // A command and its reply (messages of other kinds that come first are skipped).
    Reply ask(Command c) {
        c.id = ++next_id;
        Reply r; r.result = Result::Refused; r.message = "<no reply>"; r.started = false;
        if (!sendText(enginewire::encode(c))) return r;
        for (int i = 0; i < 200; ++i) {
            const std::string t = next();
            if (t.empty()) break;
            Reply got; std::string why;
            if (enginewire::kindOf(t) == "reply" && enginewire::decodeReply(t, got, why) && got.id == c.id) return got;
        }
        return r;
    }
    bool status(Status& s, int* clients = nullptr) {
        const std::uint64_t id = ++next_id;
        Command c{ Cmd::GetStatus, "" }; c.id = id;
        if (!sendText(enginewire::encode(c))) return false;
        for (int i = 0; i < 200; ++i) {
            const std::string t = next();
            if (t.empty()) return false;
            std::uint64_t got_id = 0; int n = -1; std::string why;
            enginewire::statusExtras(t, got_id, n);
            if (enginewire::kindOf(t) == "status" && got_id == id && enginewire::decodeStatus(t, s, why)) { if (clients) *clients = n; return true; }
        }
        return false;
    }
    std::string byeReason(int ms = 3000) {
        const DWORD t0 = GetTickCount();
        while ((int)(GetTickCount() - t0) < ms) {
            const std::string t = next(100);
            std::string left, why;
            if (!t.empty() && enginewire::decodeBye(t, left, why)) return left;
            if (ended) break;
        }
        return "<no bye>";
    }
};

int main() {
    const std::string NAME = "rmx-srvtest-" + std::to_string((long)_getpid());
    const std::string A = "srv_a.wav", B = "srv_b.wav", C = "srv_c.wav", LIMG = "srv_long.wav", LSHEET = "srv_long.cue";
    CHECK(writeWav(A, 20.0, 440.0) && writeWav(B, 20.0, 660.0) && writeWav(C, 20.0, 880.0) && writeWav(LIMG, 68.0, 330.0));
    {
        FILE* f = std::fopen(LSHEET.c_str(), "wb");
        CHECK(f != nullptr);
        if (f) {
            std::fputs("PERFORMER \"Long P\"\r\nTITLE \"Long Album\"\r\nFILE \"srv_long.wav\" WAVE\r\n"
                       "  TRACK 01 AUDIO\r\n    TITLE \"L1\"\r\n    INDEX 01 00:00:00\r\n"
                       "  TRACK 02 AUDIO\r\n    TITLE \"L2\"\r\n    INDEX 01 00:34:00\r\n", f);
            std::fclose(f);
        }
    }
    if (g_fail) return 1;

    struct Ledger : services::Store {
        bool servicesWanted() const override { return true; }
        services::Accounts accounts() const override { return {}; }
        void   recordPlay(const std::string& p) override { plays.push_back(p); }
        double bookPosition(const std::string&) const override { return 0.0; }
        void   setBookPosition(const std::string&, double) override {}
        double episodePosition(const std::string&) const override { return 0.0; }
        void   setEpisodePosition(const std::string&, double) override {}
        void   setEpisodePlayed(const std::string&, bool) override {}
        void   save() override {}
        std::vector<std::string> plays;
    } ledger;

    AudioManager am;
    am.setVolume(0.0f);
    am.toggleMute();
    am.crossfade_secs = 0.0f;
    PlaylistManager pl;
    Engine engine(am, pl);
    engine.installAdvancePolicy();
    std::mutex mx;
    std::vector<scrobble::Decision> sent;
    engine.services().attachStore(&ledger);
    engine.services().send = [&](const scrobble::Decision& d) { std::lock_guard<std::mutex> lk(mx); sent.push_back(d); };
    {   // is there a device at all?
        Engine::Guard g(engine);
        pl.addTrack(A);
        const bool ok = am.play(A);
        am.stop();
        pl.clear();
        if (!ok) { std::printf("engine_server_test: SKIP (no audio device)\n"); return 77; }
    }
    engine.startClock();

    EngineServer server(engine, pl, "1.7.0-test", "remoct-x-test");
    core::ListenResult lres = core::ListenResult::Failed; std::string lwhy;
    CHECK(server.start(NAME, lres, lwhy) && lres == core::ListenResult::Ok);
    if (lres != core::ListenResult::Ok) { std::printf("engine_server_test: can not listen (%s)\n", lwhy.c_str()); return 1; }
    auto until = [&](auto pred, int ms) { const DWORD t0 = GetTickCount(); while ((long)(GetTickCount() - t0) < ms) { if (pred()) return true; Sleep(10); } return pred(); };

    // ── 1. Hello, commands, replies, status, rows ────────────────────────────
    {
        Client c; enginewire::Hello h;
        CHECK(c.greet(NAME, &h));
        CHECK(h.protocol == engineproto::kProtocolVersion && h.version == "1.7.0-test" && h.app == "remoct-x-test");
        Status s; int n = -1;
        CHECK(c.status(s, &n) && s.state == "stopped" && s.playlist_length == 0 && n == 1);
        CHECK(c.ask({ Cmd::PlaylistAdd, A }).result == Result::Ok);
        CHECK(c.ask({ Cmd::PlaylistAdd, B }).result == Result::Ok);
        CHECK(c.ask({ Cmd::PlaylistAdd, C }).result == Result::Ok);
        CHECK(c.ask({ Cmd::PlaylistAdd, "srv_nosuch.wav" }).message == "no such file");
        CHECK(c.status(s) && s.state == "stopped" && s.playlist_length == 3);          // added, nothing started
        // The rows, as a client is shown them.
        CHECK(c.sendText(enginewire::encodeRequest("rows", 77)));
        enginewire::List l; std::string why;
        CHECK(enginewire::decodeList(c.next(), l, why) && l.id == 77 && l.what == "rows" && l.total == 3 && l.rows.size() == 3);
        if (l.rows.size() == 3) CHECK(l.rows[0].path == A && l.rows[1].path == B && l.rows[2].path == C && l.rows[1].duration == 20);
        CHECK(c.sendText(enginewire::encodeRequest("rows", 78, "", 2)));
        CHECK(enginewire::decodeList(c.next(), l, why) && l.from == 2 && l.total == 3 && l.rows.size() == 1);
        // Transport by name.
        Reply r = c.ask({ Cmd::PlayRow, "", 0.0, 1 });
        CHECK(r.result == Result::Ok && r.started && r.row_changed);
        CHECK(until([&] { Status t; return c.status(t) && t.state == "playing" && t.path == B && t.playlist_index == 1 && t.duration == 20.0; }, 3000));
        CHECK(c.ask({ Cmd::SetVolume, "", 30.0 }).result == Result::Ok);
        CHECK(c.ask({ Cmd::Pause, "" }).result == Result::Ok);
        CHECK(c.ask({ Cmd::SeekTo, "", 7.0 }).result == Result::Ok);
        CHECK(c.status(s) && s.state == "paused" && s.volume == 30 && s.position > 6.9 && s.position < 7.3);
        CHECK(c.ask({ Cmd::QueueAdd, C }).result == Result::Ok);
        CHECK(c.sendText(enginewire::encodeRequest("queue_list", 79)));
        CHECK(enginewire::decodeList(c.next(), l, why) && l.what == "queue" && l.total == 1 && l.rows.size() == 1 && l.rows[0].path == C);
        CHECK(c.ask({ Cmd::Next, "" }).result == Result::Ok);
        CHECK(until([&] { Status t; return c.status(t) && t.state == "playing" && t.path == C && t.queue_length == 0; }, 3000));
        // "play this", emptying the list first.
        r = c.ask({ Cmd::Play, A, 0.0, -1, true });
        CHECK(r.result == Result::Ok);
        CHECK(until([&] { Status t; return c.status(t) && t.path == A && t.playlist_length == 1 && t.playlist_index == 0; }, 3000));
        CHECK(c.ask({ Cmd::PlaylistRemove, "", 0.0, 5 }).message == "no such row");
        // The playlist written to a file.
        CHECK(c.sendText(enginewire::encodeRequest("queue_save", 80, "srv_saved.m3u")));
        Reply sr; CHECK(enginewire::decodeReply(c.next(), sr, why) && sr.id == 80 && sr.result == Result::Ok);
        { FILE* f = std::fopen("srv_saved.m3u", "rb"); CHECK(f != nullptr); if (f) { char b[512] = {0}; const size_t k = std::fread(b, 1, sizeof b - 1, f); std::fclose(f); CHECK(k > 0 && std::string(b).find("srv_a.wav") != std::string::npos); } }
        std::remove("srv_saved.m3u");
        CHECK(c.ask({ Cmd::Stop, "" }).result == Result::Ok);
        CHECK(c.sendText(enginewire::bye("done")));
        CHECK(until([&] { return server.clients() == 0; }, 3000));                      // a client that says goodbye is let go
    }

    // ── 2. A second client is told when the situation changes ───────────────
    {
        Client actor, watcher;
        CHECK(actor.greet(NAME) && watcher.greet(NAME));
        CHECK(watcher.sendText(enginewire::encodeRequest("subscribe", 5)));
        Status s; std::string why;
        std::uint64_t id = 0; int n = -1;
        const std::string first = watcher.next();
        enginewire::statusExtras(first, id, n);
        CHECK(enginewire::decodeStatus(first, s, why) && id == 5 && n == 2 && s.state == "stopped");
        CHECK(actor.ask({ Cmd::PlayRow, "", 0.0, 0 }).started);
        auto heard = [&](const char* state) {
            for (int i = 0; i < 50; ++i) {
                const std::string t = watcher.next(2000);
                if (t.empty()) return false;
                Status e; std::uint64_t eid = 9; int en = -1;
                enginewire::statusExtras(t, eid, en);
                if (enginewire::decodeStatus(t, e, why) && e.state == state) { CHECK(eid == 0 && en == 2); return true; }
            }
            return false;
        };
        CHECK(heard("playing"));
        CHECK(actor.ask({ Cmd::Pause, "" }).result == Result::Ok);
        CHECK(heard("paused"));
        CHECK(actor.ask({ Cmd::Stop, "" }).result == Result::Ok);
        CHECK(heard("stopped"));
        // The one that did not subscribe was told nothing it did not ask for.
        CHECK(actor.next(300).empty());
    }
    CHECK(until([&] { return server.clients() == 0; }, 3000));                          // both went away without a word: noticed

    // ── 3. What a client can not do ──────────────────────────────────────────
    {   // a wrong value: answered, and the connection stays
        Client c; CHECK(c.greet(NAME));
        CHECK(c.sendText(R"({"t":"cmd","id":31,"cmd":"volume","number":999})"));
        Reply r; std::string why;
        CHECK(enginewire::decodeReply(c.next(), r, why) && r.id == 31 && r.result == Result::BadArgument && r.message == "the volume is 0 to 200" && !r.started);
        CHECK(c.sendText(R"({"t":"cmd","id":32,"cmd":"selfdestruct"})"));
        CHECK(enginewire::decodeReply(c.next(), r, why) && r.id == 32 && r.result == Result::BadArgument && r.message == "unknown command");
        Status s; CHECK(c.status(s) && s.volume == 30);                                 // nothing happened, and it still answers
    }
    const std::uint64_t dropped0 = server.dropped();
    { Client c; CHECK(c.greet(NAME)); CHECK(c.sendText(enginewire::encode(Reply())));           // a reply is no request
      CHECK(c.byeReason().find("not a request") == 0 && c.closedWithin(3000)); }
    { Client c; CHECK(c.greet(NAME)); CHECK(c.sendText("this is not JSON"));
      CHECK(c.byeReason() == "not a request (not JSON)" && c.closedWithin(3000)); }
    { Client c; CHECK(c.greet(NAME)); CHECK(c.sendRaw(std::string("\x01\x00\x10\x00", 4)));      // a frame of 1 MiB and a byte
      CHECK(c.byeReason() == "a frame is empty or longer than the limit" && c.closedWithin(3000)); }
    { Client c; CHECK(c.greet(NAME)); CHECK(c.sendRaw(std::string("\x00\x00\x00\x00", 4)));
      CHECK(c.byeReason() == "a frame is empty or longer than the limit" && c.closedWithin(3000)); }
    { Client c; CHECK(c.open(NAME)); (void)c.next();                                              // the engine's hello
      CHECK(c.sendText(enginewire::encode(Command{ Cmd::Stop, "" })));                            // no hello of its own
      CHECK(c.byeReason().find("the first message must be a hello") == 0 && c.closedWithin(3000)); }
    { Client c; CHECK(c.open(NAME)); (void)c.next();
      CHECK(c.sendText(R"({"t":"hello","protocol":2,"version":"9.9"})"));
      CHECK(c.byeReason() == "the client (9.9) is newer: it speaks protocol 2, this side speaks 1" && c.closedWithin(3000)); }
    { Client c; CHECK(c.open(NAME)); (void)c.next();                                              // says nothing at all
      const DWORD t0 = GetTickCount();
      CHECK(c.byeReason(9000) == "no hello");
      const long ms = (long)(GetTickCount() - t0); CHECK(ms >= 4500 && ms < 8500); }
    CHECK(server.dropped() == dropped0 + 7);
    { Engine::Guard g(engine); CHECK(am.state() == PlaybackState::Stopped && pl.size() == 1); }   // none of it reached the engine

    // ── 4. A client that does not read ──────────────────────────────────────
    {
        Client slow, good;
        CHECK(slow.greet(NAME) && good.greet(NAME));
        const std::uint64_t before = server.dropped();
        const std::uint32_t tick_before = engine.longestTickMs();
        // It asks and asks and never takes an answer. 24000 answers are about ten megabytes.
        Command st{ Cmd::GetStatus, "" };
        bool sent_all = true;
        for (int i = 0; i < 24000 && sent_all; ++i) { st.id = (std::uint64_t)i + 1; sent_all = slow.sendText(enginewire::encode(st)); }
        CHECK(until([&] { return server.dropped() == before + 1; }, 20000));            // let go
        // The other client was served all the while, and the engine's tick never waited for a pipe.
        Status s; const DWORD t0 = GetTickCount();
        CHECK(good.status(s) && (long)(GetTickCount() - t0) < 1000);
        CHECK(good.ask({ Cmd::SetVolume, "", 31.0 }).result == Result::Ok);
        std::printf("S4 slow client: requests sent=%s dropped=%llu longest_tick=%u ms (before: %u)\n", sent_all ? "all" : "some",
                    (unsigned long long)(server.dropped() - before), engine.longestTickMs(), tick_before);
        CHECK(engine.longestTickMs() < 250);
    }

    // ── 5. Too many clients; a second engine under the same name ────────────
    {
        std::vector<std::unique_ptr<Client>> many;
        for (int i = 0; i < EngineServer::kMaxClients; ++i) { many.push_back(std::make_unique<Client>()); CHECK(many.back()->greet(NAME)); }
        CHECK(until([&] { return server.clients() == EngineServer::kMaxClients; }, 3000));
        Client extra; CHECK(extra.open(NAME));
        CHECK(extra.byeReason() == "too many clients" && extra.closedWithin(3000));
        Status s; CHECK(many[3]->status(s));                                            // the sixteen are still served
        many.clear();
        CHECK(until([&] { return server.clients() == 0; }, 5000));
        Client again; CHECK(again.greet(NAME)); CHECK(again.status(s));                 // and there is room again
    }
    {
        EngineServer second(engine, pl, "x", "y");
        core::ListenResult r2 = core::ListenResult::Ok; std::string w2;
        CHECK(!second.start(NAME, r2, w2) && r2 == core::ListenResult::AlreadyRunning);
        Client c; Status s; CHECK(c.greet(NAME) && c.status(s));                        // the first is not harmed
    }

    // ── 6. One listen, one scrobble, one play counted, whatever clients do ──
    {
        using What = scrobble::Decision::What;
        auto count = [&](What w, const char* title) { std::lock_guard<std::mutex> lk(mx); int n = 0; for (const auto& d : sent) n += (d.what == w && d.title == title); return n; };
        Client c; CHECK(c.greet(NAME));
        CHECK(c.ask({ Cmd::Play, LSHEET, 0.0, -1, true }).result == Result::Ok);         // the album, in place of what was there
        // Clients that connect, greet, subscribe, ask, command and vanish, some with a goodbye and some without.
        std::size_t plays_before = 0; { Engine::Guard g(engine); plays_before = ledger.plays.size(); }
        std::atomic<bool> churn { true }; std::atomic<int> cycles { 0 }, failures { 0 };
        std::thread crowd([&] {
            int i = 0;
            while (churn.load()) {
                Client k;
                if (!k.greet(NAME)) { failures.fetch_add(1); Sleep(20); continue; }
                k.sendText(enginewire::encodeRequest("subscribe", 1));
                Status s; if (!k.status(s)) failures.fetch_add(1);
                if (k.ask({ Cmd::SetVolume, "", (double)(20 + i % 5) }).result != Result::Ok) failures.fetch_add(1);
                k.sendText(enginewire::encodeRequest("rows", 2));
                if (i % 2) k.sendText(enginewire::bye("leaving"));
                ++i; cycles.fetch_add(1);
            }
        });
        CHECK(until([&] { return count(What::NowPlaying, "L1") == 1; }, 3000));
        Sleep(600);
        CHECK(count(What::Scrobble, "L1") == 0);
        CHECK(c.ask({ Cmd::SeekTo, "", 20.0 }).result == Result::Ok);
        CHECK(until([&] { return count(What::Scrobble, "L1") == 1; }, 3000));
        Sleep(800);
        c.ask({ Cmd::Pause, "" }); Sleep(200); c.ask({ Cmd::Resume, "" });
        c.ask({ Cmd::SeekTo, "", 3.0 }); Sleep(300); c.ask({ Cmd::SeekTo, "", 25.0 }); Sleep(400);
        CHECK(count(What::NowPlaying, "L1") == 1 && count(What::Scrobble, "L1") == 1);
        c.ask({ Cmd::SeekTo, "", 33.0 });
        CHECK(until([&] { return count(What::NowPlaying, "L2") == 1; }, 5000));
        c.ask({ Cmd::SeekTo, "", 20.0 });
        CHECK(until([&] { return count(What::Scrobble, "L2") == 1; }, 3000));
        Sleep(600);
        churn.store(false);
        crowd.join();
        c.ask({ Cmd::Stop, "" });
        const int np1 = count(What::NowPlaying, "L1"), np2 = count(What::NowPlaying, "L2"), sc1 = count(What::Scrobble, "L1"), sc2 = count(What::Scrobble, "L2");
        std::size_t plays = 0; { Engine::Guard g(engine); plays = ledger.plays.size(); }
        std::printf("S6 one listen, one scrobble: now_playing L1=%d L2=%d scrobbles L1=%d L2=%d plays_counted=%zu client_cycles=%d client_failures=%d accepted=%llu\n",
                    np1, np2, sc1, sc2, plays, cycles.load(), failures.load(), (unsigned long long)server.accepted());
        CHECK(np1 == 1 && np2 == 1 && sc1 == 1 && sc2 == 1);
        CHECK(cycles.load() >= 30 && failures.load() == 0);
        // One play was counted in that time: the album moving on to its second track.
        // Nothing was counted because a client came or went.
        CHECK(plays == plays_before + 1);
    }

    // ── 7. Shutdown ──────────────────────────────────────────────────────────
    {
        Client asker, bystander;
        CHECK(asker.greet(NAME) && bystander.greet(NAME));
        Status s; CHECK(bystander.status(s));
        CHECK(!server.shutdownRequested());
        CHECK(asker.sendText(enginewire::encodeRequest("shutdown", 9)));
        Reply r; std::string why;
        CHECK(enginewire::decodeReply(asker.next(), r, why) && r.id == 9 && r.result == Result::Ok);
        CHECK(until([&] { return server.shutdownRequested(); }, 2000));
        // The server ends nothing by itself: the host does, in its own order.
        std::thread host([&] { server.stop(); });
        CHECK(bystander.byeReason() == "the engine is shutting down" && bystander.closedWithin(3000));
        CHECK(asker.byeReason() == "the engine is shutting down");
        host.join();
        Client late; CHECK(!late.open(NAME));                                           // nobody listens any more
        core::ListenResult r3 = core::ListenResult::Failed; std::string w3;
        EngineServer next(engine, pl, "1.7.0-test", "remoct-x-test");
        CHECK(next.start(NAME, r3, w3) && r3 == core::ListenResult::Ok);                // the name is free again
        Client c; CHECK(c.greet(NAME) && c.status(s));
        { Engine::Guard g(engine); CHECK(engine.on_reply != nullptr && engine.on_status != nullptr); }   // a running server listens to the engine
        next.stop();
        { Engine::Guard g(engine); CHECK(engine.on_reply == nullptr && engine.on_status == nullptr); }   // a stopped one has let go of it
    }

    engine.stopClock();
    std::printf("engine_server_test: accepted=%llu dropped=%llu commands=%llu longest_tick=%u ms\n", (unsigned long long)server.accepted(),
                (unsigned long long)server.dropped(), (unsigned long long)server.commands(), engine.longestTickMs());
    for (const std::string& f : { A, B, C, LIMG, LSHEET }) std::remove(f.c_str());
    if (g_fail == 0) std::printf("engine_server_test: ALL PASS\n");
    else             std::printf("engine_server_test: %d FAILURE(S)\n", g_fail);
    return g_fail != 0;
}
#else
#include <cstdio>
int main() { std::printf("engine_server_test: SKIP (the device tests of the engine are Windows only; the server is driven through the command line on Linux)\n"); return 77; }
#endif
