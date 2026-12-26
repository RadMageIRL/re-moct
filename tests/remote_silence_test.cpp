// remote_silence_test - what the interface does when the engine is slow, says
// goodbye or falls silent. The engine here is an imitation that this test holds
// in its hand; endpoint, wire format and RemotePlayer are the real ones. No audio.
// Experimental (detachable engine).
//
// It takes three quarters of a minute, because that is how long an interface
// gives a silent engine.

#include "EngineLink.h"
#include "PlayerWire.h"
#include "RemotePlayer.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <mutex>
#include <cmath>
#include <string>
#include <thread>
#include <vector>
#ifndef _WIN32
#  include <unistd.h>
#else
#  include <process.h>
#endif

using engineproto::Cmd;
using clk = std::chrono::steady_clock;
static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)
static void nap(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
static double since(clk::time_point t) { return std::chrono::duration<double>(clk::now() - t).count(); }

// One client, one thread. A frame is made at the moment it is asked for and sent `late_ms` afterwards.
struct Imitation {
    static constexpr int kRows = enginewire::kMaxRowsPerList * 2;
    std::string name; std::unique_ptr<core::ILocalListener> lis; std::thread t;
    std::atomic<bool> over { false }, frozen { false }, leave { false };
    std::atomic<int> late_ms { 0 }, frames { 0 }, viz { 0 }, commands { 0 };
    std::mutex mx; PlayerState state;                       // what it says it does; set() from the test
    void set(int st, double pos, double dur, float speed) { std::lock_guard<std::mutex> g(mx); state.state = st; state.position = pos; state.duration = dur; state.speed = speed; }
    std::atomic<float> volume { 0.25f };
    bool lists = false; std::uint64_t rev = 1;              // a playlist of two pieces that becomes another one after its first piece was sent
    explicit Imitation(const char* what, bool with_lists = false) : lists(with_lists) {
#ifndef _WIN32
        name = std::string("rmx-") + what + std::to_string(::getpid());
#else
        name = std::string("rmx-") + what + std::to_string(::_getpid());
#endif
        core::ListenResult r; std::string why; lis = core::listenLocal(name, r, why); CHECK(lis != nullptr);
        t = std::thread([this] { run(); });
    }
    ~Imitation() { over = true; t.join(); }
    void run() {
        std::unique_ptr<core::ILocalConn> c; while (!over && !c) c = lis->accept(50);
        if (!c) return;
        enginelink::Link l; l.conn = std::move(c); l.send(enginewire::hello("test", "remoct-x"));
        struct Later { clk::time_point when; std::string text; }; std::vector<Later> later;
        while (!over && !l.ended) {
            if (leave) { l.send(enginewire::bye("the imitation goes home")); return; }          // said, and gone at once
            const std::string m = l.next(2); std::string why;
            if (enginewire::kindOf(m) == "frame" || m.find("\"frame\"") != std::string::npos) {
                playerwire::Ask a; if (playerwire::decodeAsk(m, a, why) && a.kind == playerwire::Ask::Kind::Frame) {
                    ++frames; if (a.viz) ++viz; PlayerState s; { std::lock_guard<std::mutex> g(mx); s = state; } std::string samples; if (a.viz) { float x[100]; for (int i = 0; i < 100; ++i) x[i] = static_cast<float>(i) / 100.0f; samples = playerwire::packSamples(x, 100); } s.volume = volume.load(); if (lists) { s.rows = kRows; s.rows_rev = s.rows_base = rev; }
                    if (!frozen) later.push_back({ clk::now() + std::chrono::milliseconds(late_ms.load()), playerwire::encodeFrame(a.id, s, playerwire::situationOf(s), {}, samples) });
                }
            } else if (enginewire::Request q0; !m.empty() && enginewire::decodeRequest(m, q0, why) && q0.kind == enginewire::Request::Kind::Shutdown) {
                engineproto::Reply x; x.id = q0.id; x.result = engineproto::Result::Refused; l.send(enginewire::encode(x));      // it does not want to
            } else if (enginewire::Request q; !m.empty() && enginewire::decodeRequest(m, q, why) && q.kind == enginewire::Request::Kind::Rows) {
                std::vector<enginewire::Row> v; for (int i = q.from; i < kRows && static_cast<int>(v.size()) < enginewire::kMaxRowsPerList; ++i) { enginewire::Row w; w.path = "/" + std::to_string(rev) + "/" + std::to_string(i); w.title = "t"; v.push_back(w); }
                l.send(enginewire::encodeList(q.id, "rows", q.from, kRows, v, rev)); if (rev == 1) rev = 2;
            } else if (!m.empty()) {
                playerwire::Ask a; if (playerwire::decodeAsk(m, a, why) && a.kind == playerwire::Ask::Kind::Devices) {      // first an answer to something else
                    playerwire::Answer x; x.ok = true; x.id = a.id + 1000; x.names = { "not asked for" }; l.send(playerwire::encodeAnswer(x)); x.id = a.id; x.names = { "a device" }; l.send(playerwire::encodeAnswer(x)); continue; }
                if (a.kind == playerwire::Ask::Kind::Cover) {                       // a picture of two pieces that is another one by the time the second is asked for
                    playerwire::Answer x; x.id = a.id; x.ok = true; x.version = a.index == 0 ? 1 : 2; x.total = 2 * playerwire::kCoverPiece; x.bytes.assign(playerwire::kCoverPiece, a.index == 0 ? 'a' : 'b'); l.send(playerwire::encodeAnswer(x)); continue; }
                engineproto::Command k; if (enginewire::decodeCommand(m, k, why)) ++commands;
                if (k.cmd == Cmd::SetVolume) { volume = static_cast<float>(k.number / 100.0); engineproto::Reply r; r.id = k.id; l.send(enginewire::encode(r)); }
            }
            while (!later.empty() && later.front().when <= clk::now()) { l.send(later.front().text); later.erase(later.begin()); }
        }
    }
    std::unique_ptr<RemotePlayer> attach() {
        enginelink::Link l; std::string why; if (enginelink::open(l, name, "test", "remoct-x", why) != enginelink::Open::Ok) { std::printf("attach: %s\n", why.c_str()); return nullptr; }
        auto r = std::make_unique<RemotePlayer>(std::move(l)); if (!r->ready(why)) { std::printf("ready: %s\n", why.c_str()); return nullptr; }
        return r;
    }
};

int main() {
    std::printf("remote_silence_test\n");
    {   // A frame that was on its way when something was changed does not count as the state after the change.
        Imitation e("old"); auto r = e.attach(); CHECK(r != nullptr); if (!r) return 1;
        CHECK(r->volume() == 0.25f); e.late_ms = 60; int right = 0;
        for (int i = 1; i <= 10; ++i) { r->pump(); nap(5); r->command(Cmd::SetVolume, i); if (std::abs(r->volume() - static_cast<float>(i) / 100.0f) < 1e-4f) ++right; }
        CHECK(right == 10);
    }
    {   // A list that became another one between two of its pieces is not put together from both.
        Imitation e("list", true); auto r = e.attach(); CHECK(r != nullptr); if (!r) return 1; int of_the_new = 0;
        for (std::size_t i = 0; i < r->playlist().size(); ++i) of_the_new += r->playlist().at(i).path.rfind("/2/", 0) == 0;
        CHECK(r->playlist().size() == static_cast<std::size_t>(Imitation::kRows) && of_the_new == Imitation::kRows);
    }
    {   // The clock between two frames, the spectrum, and what is not sent at all.
        Imitation e("clock"); const int playing = static_cast<int>(PlaybackState::Playing), stopped = static_cast<int>(PlaybackState::Stopped);
        e.set(playing, 10.0, 100.0, 1.0f); auto r = e.attach(); CHECK(r != nullptr); if (!r) return 1;
        auto fresh = [&] { for (int i = 0; i < 6; ++i) { r->pump(); nap(8); } };
        auto about = [](double a, double b, double by) { const bool ok = std::fabs(a - b) <= by; if (!ok) std::printf("  %.3f, not %.3f\n", a, b); return ok; };
        fresh(); nap(200); double p = r->positionSec(); CHECK(p > 10.15 && p < 10.5); nap(700); CHECK(about(r->positionSec(), 10.5, 1e-9));      // half a second ahead of the last frame and no further
        e.set(playing, 10.0, 100.0, 2.0f); fresh(); nap(700); CHECK(about(r->positionSec(), 11.0, 1e-6));                  // twice as fast
        e.set(playing, 99.9, 100.0, 1.0f); fresh(); nap(700); CHECK(about(r->positionSec(), 100.0, 1e-9));                 // not behind the end
        const int none = e.viz.load(); fresh(); CHECK(e.viz.load() == none && none == 0);                                 // nobody looks at a spectrum: none is asked for
        std::vector<float> x(300, 9.0f); CHECK(r->copySamples(x.data(), 300) == 0); fresh(); CHECK(e.viz.load() > 0);
        CHECK(r->copySamples(x.data(), 40) == 40 && about(x[0], 0.60, 1e-3) && about(x[39], 0.99, 1e-3));                   // the newest ones
        CHECK(r->copySamples(x.data(), 300) == 300 && x[0] == 0.0f && x[199] == 0.0f && about(x[201], 0.01, 1e-3) && about(x[299], 0.99, 1e-3));      // silence in front
        nap(1100); fresh(); const int was = e.viz.load(); fresh(); CHECK(e.viz.load() == was);                            // nobody looks any more
        e.set(stopped, 0.0, 0.0, 1.0f); fresh(); CHECK(r->copySamples(x.data(), 300) == 0);
        const std::vector<std::string> d = r->devices(); CHECK(d.size() == 1 && d[0] == "a device");                      // the answer to this question and no other
        engineproto::Command bad; bad.cmd = Cmd::EqGain; bad.index = 10; const int sent = e.commands.load(); CHECK(r->execute(bad).result == engineproto::Result::BadArgument); nap(30); CHECK(e.commands.load() == sent);
        CHECK(!r->shutdownEngine() && r->alive());                                                                        // it refused, and nobody says it ended
    }
    {   // Nor is a picture.
        Imitation e("cover"); e.state.cover_version = 1; e.state.cover_size = 2 * playerwire::kCoverPiece; e.state.cover_key = "k"; e.state.cover_done = true;
        auto r = e.attach(); CHECK(r != nullptr); if (!r) return 1;
        for (int i = 0; i < 4; ++i) { r->pump(); nap(8); } CHECK(!r->stationCover().bytes);
    }
    {   // The engine says why it goes and is gone before the interface looks. The next thing the user does finds a closed line, and still the reason is told.
        Imitation e("bye"); auto r = e.attach(); CHECK(r != nullptr); if (!r) return 1;
        for (int i = 0; i < 20; ++i) { r->pump(); nap(5); }
        e.leave = true; nap(400); const auto k = r->execute({ Cmd::Pause });
        CHECK(k.result == engineproto::Result::Refused && !r->alive() && r->lostWhy() == "the imitation goes home"); std::printf("said: %s\n", r->lostWhy().c_str());
    }
    {   // An engine that is there and answers nothing: it is not flooded with questions, and it is given up after 45 seconds.
        Imitation e("mute"); auto r = e.attach(); CHECK(r != nullptr); if (!r) return 1;
        for (int i = 0; i < 20; ++i) { r->pump(); nap(5); }
        e.frozen = true; const int n = e.frames.load(); const auto t0 = clk::now();
        while (r->alive() && since(t0) < 60.0) { const auto t1 = clk::now(); r->pump(); CHECK(since(t1) < 1.0); nap(100); }
        const double took = since(t0); std::printf("a silent engine: %d questions, given up after %.0f s\n", e.frames.load() - n, took);
        CHECK(e.frames.load() - n <= 2 && !r->alive() && took > 40.0 && took < 55.0 && r->lostWhy() == "the engine does not answer any more");
    }
    if (g_fail == 0) std::printf("remote_silence_test: ALL PASS (%d checks)\n", g_checks); else std::printf("remote_silence_test: %d FAILURE(S) of %d checks\n", g_fail, g_checks);
    return g_fail != 0;
}
