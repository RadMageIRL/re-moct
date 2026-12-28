// engine_clock_test - the playback engine's own clock (experimental-detachengine, B2a).
//
// The REAL AudioManager, PlaylistManager and Engine on a real (muted) device,
// and NO UI at all. Until this step, something had to call
// AudioManager::pollEvents and arm the next track from a loop of its own; the
// terminal UI's key loop did. Here nobody does: the test starts a track and
// then only watches. Everything that happens after that is the engine's clock.
//
//   1. An album of three cue tracks plays through and stops at its end, with
//      no call into the engine from this thread: titles in order, one play
//      instance, no restart, every track end handled on the clock.
//   2. Three plain files, the same.
//   3. The lock: while this thread holds it, the clock does not tick and the
//      playlist does not move, although the audio goes on (the callback takes
//      no lock); a track that was armed before still starts on time, because
//      the swap happens in the callback. When the lock is given back the
//      engine catches up and the list still ends in order.
//   4. REMOCT_X_CLOCK=off is modelled by not starting the clock: then nothing
//      advances until somebody ticks, which is what the UI loop did before.
//
// Needs an audio device: SKIPs (exit 77) when none can be opened. Windows only,
// like xfade_handoff_test, whose fixtures and shape it shares.
#ifdef _WIN32
#include "AudioManager.h"
#include "CueResolve.h"
#include "Engine.h"
#include "M4aEncoder.h"
#include "PlaylistManager.h"

#include <windows.h>

#include <algorithm>
#include <map>
#include <atomic>
#include <chrono>
#include <ctime>
#include <thread>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

static int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } } while (0)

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

// An audiobook for the accounting block, written with the program's own encoder.
static bool writeM4b(const std::string& path, double secs) {
    M4aEncoder enc;
    const uint64_t frames = (uint64_t)(secs * 44100.0);
    if (!enc.open(path, frames)) return false;
    std::vector<int16_t> buf(4096 * 2);
    for (uint64_t i = 0; i < frames; ) {
        const size_t n = (size_t)std::min<uint64_t>(4096, frames - i);
        for (size_t k = 0; k < n; ++k) {
            const int16_t v = (int16_t)(0.2 * 32767.0 * std::sin(2.0 * 3.14159265358979 * 220.0 * (double)(i + k) / 44100.0));
            buf[2 * k] = v; buf[2 * k + 1] = v;
        }
        if (!enc.writeFrames(buf.data(), n)) return false;
        i += n;
    }
    return enc.finalize(true);
}

struct Seen { std::vector<std::string> titles; bool stopped = false; };

// Watches, under the lock for an instant at a time, and never ticks.
static Seen watch(Engine& engine, AudioManager& am, int timeout_ms) {
    Seen s;
    bool was_playing = false;
    const DWORD t0 = GetTickCount();
    while ((long)(GetTickCount() - t0) < timeout_ms) {
        {
            Engine::Guard g(engine);
            if (am.state() == PlaybackState::Playing) {
                was_playing = true;
                const std::string t = am.currentTrack().title;
                if (s.titles.empty() || s.titles.back() != t) s.titles.push_back(t);
            } else if (was_playing && am.state() == PlaybackState::Stopped) { s.stopped = true; break; }
        }
        Sleep(20);
    }
    return s;
}

int main() {
    const std::string IMG = "eng_image.wav", SHEET = "eng_image.cue";
    const std::string A = "eng_a.wav", B = "eng_b.wav", C = "eng_c.wav";
    CHECK(writeWav(IMG, 6.0, 500.0));
    CHECK(writeWav(A, 2.0, 440.0) && writeWav(B, 2.0, 660.0) && writeWav(C, 2.0, 880.0));
    {
        FILE* f = std::fopen(SHEET.c_str(), "wb");
        CHECK(f != nullptr);
        if (f) {
            std::fputs("PERFORMER \"P\"\r\nTITLE \"Album\"\r\nFILE \"eng_image.wav\" WAVE\r\n"
                       "  TRACK 01 AUDIO\r\n    TITLE \"One\"\r\n    INDEX 01 00:00:00\r\n"
                       "  TRACK 02 AUDIO\r\n    TITLE \"Two\"\r\n    INDEX 01 00:02:00\r\n"
                       "  TRACK 03 AUDIO\r\n    TITLE \"Three\"\r\n    INDEX 01 00:04:00\r\n", f);
            std::fclose(f);
        }
    }
    if (g_fail) return 1;

    // ── 0. The lock is given up altogether, and taken back as it was ─────────
    // The interface gives it up around every write to the terminal. If one level
    // stayed, a terminal that takes nothing would stop the music.
    {
        AudioManager am; PlaylistManager pl; Engine engine(am, pl);
        const auto other = [&] {                          // can another thread have it now?
            std::atomic<bool> got { false };
            std::thread t([&] { Engine::Guard g(engine); got.store(true); });
            for (int i = 0; i < 40 && !got.load(); ++i) Sleep(5);
            const bool r = got.load();
            const int held = engine.letGo(); t.join(); engine.takeBack(held);
            return r;
        };
        CHECK(other());                                   // nobody holds it
        { Engine::Release r(engine); CHECK(other()); }    // giving up what is not held is allowed
        CHECK(other());
        {
            Engine::Guard a(engine); Engine::Guard b(engine); Engine::Guard c(engine);
            CHECK(!other());
            { Engine::Release r(engine); CHECK(other()); { Engine::Release again(engine); CHECK(other()); } CHECK(other()); }
            CHECK(!other());                              // held again
            CHECK(engine.letGo() == 3); engine.takeBack(3);    // three times, as before
        }
        CHECK(other() && engine.letGo() == 0);
    }

    // ── 1. A cue album on the engine's clock alone ───────────────────────────
    {
        AudioManager am;
        am.setVolume(0.0f);
        am.toggleMute();
        am.crossfade_secs = 0.0f;
        PlaylistManager pl;
        pl.addCueAlbum(SHEET);
        pl.selectAt(0);
        Engine engine(am, pl);
        engine.installAdvancePolicy();
        bool started = false;
        std::uint64_t gen = 0;
        {
            Engine::Guard g(engine);
            started = am.play(pl.currentPath().value_or(""));
            gen = am.playGeneration();
        }
        if (!started) { std::printf("engine_clock_test: SKIP (no audio device)\n"); return 77; }
        engine.startClock();
        // What is armed behind each track, and when a play instance begins: read
        // every 20 ms, printed once per change.
        Seen s;
        {
            bool was = false; std::string last; std::uint64_t last_gen = gen; int armed_polls = 0, shared_polls = 0, polls = 0;
            const DWORD t0 = GetTickCount();
            while ((long)(GetTickCount() - t0) < 20000) {
                {
                    Engine::Guard g(engine);
                    if (am.state() == PlaybackState::Playing) {
                        was = true;
                        const std::string t = am.currentTrack().title;
                        ++polls; if (am.hasNextArmed()) ++armed_polls; if (am.nextSharesDecoder()) ++shared_polls;
                        if (t != last || am.playGeneration() != last_gen) {
                            std::printf("   t=%4ldms title=%s pos=%.2f gen=%llu armed=%d shared=%d row=%zu\n", (long)(GetTickCount() - t0),
                                        t.c_str(), am.positionSec(), (unsigned long long)am.playGeneration(),
                                        (int)am.hasNextArmed(), (int)am.nextSharesDecoder(), pl.current());
                            last = t; last_gen = am.playGeneration();
                        }
                        if (s.titles.empty() || s.titles.back() != t) s.titles.push_back(t);
                    } else if (was && am.state() == PlaybackState::Stopped) { s.stopped = true; break; }
                }
                Sleep(20);
            }
            std::printf("   polls=%d armed=%d shared=%d longest_tick=%ums\n", polls, armed_polls, shared_polls, engine.longestTickMs());
        }
        engine.stopClock();
        std::printf("E1 album: titles=%zu stopped=%d ticks=%llu clock_ticks=%llu advances=%llu on_clock=%llu restarts=%llu gen=%llu->%llu\n",
                    s.titles.size(), (int)s.stopped, (unsigned long long)engine.ticks(),
                    (unsigned long long)engine.clockTicks(), (unsigned long long)engine.advances(),
                    (unsigned long long)engine.clockAdvances(), (unsigned long long)engine.restarts(),
                    (unsigned long long)gen, (unsigned long long)am.playGeneration());
        CHECK(s.stopped);
        CHECK(s.titles.size() == 3 && s.titles[0] == "One" && s.titles[1] == "Two" && s.titles[2] == "Three");
        CHECK(engine.ticks() == engine.clockTicks());         // this thread never ticked
        CHECK(engine.clockTicks() > 100);
        CHECK(engine.advances() == 3 && engine.clockAdvances() == 3);   // two swaps and the end, all on the clock
        CHECK(am.playGeneration() == gen);                    // one play instance: the album ran on swaps
        CHECK(engine.restarts() == 0);                        // nothing had to be started again
        CHECK(engine.longestTickMs() < 250);                  // and no tick ever stood still (it once waited 1.8 s for the tempo analysis)
        CHECK(pl.currentPath().value_or("") == cue::makePath(SHEET, 3));
    }

    // ── 2. Three plain files, the same ────────────────────────────────────────
    {
        AudioManager am;
        am.setVolume(0.0f);
        am.toggleMute();
        am.crossfade_secs = 0.0f;
        PlaylistManager pl;
        pl.addTrack(A); pl.addTrack(B); pl.addTrack(C);
        pl.selectAt(0);
        Engine engine(am, pl);
        engine.installAdvancePolicy();
        { Engine::Guard g(engine); CHECK(am.play(A)); }
        engine.startClock();
        std::vector<std::string> paths;
        bool stopped = false, was = false;
        const DWORD t0 = GetTickCount();
        while ((long)(GetTickCount() - t0) < 20000 && !stopped) {
            {
                Engine::Guard g(engine);
                if (am.state() == PlaybackState::Playing) {
                    was = true;
                    const std::string p = am.currentTrack().path;
                    if (paths.empty() || paths.back() != p) paths.push_back(p);
                } else if (was) stopped = true;
            }
            Sleep(20);
        }
        engine.stopClock();
        std::printf("E2 files: seen=%zu stopped=%d advances=%llu\n", paths.size(), (int)stopped,
                    (unsigned long long)engine.advances());
        CHECK(stopped);
        CHECK(paths.size() == 3 && paths[0] == A && paths[1] == B && paths[2] == C);
        CHECK(engine.ticks() == engine.clockTicks());
        CHECK(pl.currentPath().value_or("") == C);
    }

    // ── 3. The lock: held by another thread, the clock waits; the audio does not ─
    {
        AudioManager am;
        am.setVolume(0.0f);
        am.toggleMute();
        am.crossfade_secs = 0.0f;
        PlaylistManager pl;
        pl.addTrack(A); pl.addTrack(B); pl.addTrack(C);
        pl.selectAt(0);
        Engine engine(am, pl);
        engine.installAdvancePolicy();
        { Engine::Guard g(engine); CHECK(am.play(A)); }
        engine.startClock();
        Sleep(700);                                  // the clock arms B behind A
        std::uint64_t ticks_before = 0, ticks_after = 0;
        std::size_t row_during = 99;
        bool b_audible = false;
        {
            Engine::Guard g(engine);                 // as a UI that is busy for 2.3 seconds
            ticks_before = engine.clockTicks();
            const DWORD t0 = GetTickCount();
            while ((long)(GetTickCount() - t0) < 2300) {
                // A ends at 2.0 s while the lock is held. The swap to B happens in the
                // audio callback, which takes no lock; what waits is the bookkeeping.
                if (am.positionSec() < 0.5 && (long)(GetTickCount() - t0) > 1000) b_audible = true;
                Sleep(10);
            }
            ticks_after = engine.clockTicks();
            row_during  = pl.current();
        }
        std::printf("E3 lock: clock ticks while held=%llu row_while_held=%zu next_track_sounding=%d\n",
                    (unsigned long long)(ticks_after - ticks_before), row_during, (int)b_audible);
        CHECK(ticks_after == ticks_before);          // the clock did not tick under a held lock
        CHECK(row_during == 0);                      // and the playlist did not move
        CHECK(b_audible);                            // but the next track started on time
        std::vector<std::string> paths;
        bool stopped = false;
        const DWORD t1 = GetTickCount();
        while ((long)(GetTickCount() - t1) < 20000 && !stopped) {
            {
                Engine::Guard g(engine);
                if (am.state() == PlaybackState::Playing) {
                    const std::string p = am.currentTrack().path;
                    if (paths.empty() || paths.back() != p) paths.push_back(p);
                } else stopped = true;
            }
            Sleep(20);
        }
        engine.stopClock();
        CHECK(stopped);
        CHECK(!paths.empty() && paths.back() == C);  // caught up, and the list ended where it should
        CHECK(pl.currentPath().value_or("") == C);
    }

    // ── 4. Without the clock nothing advances until somebody ticks ────────────
    {
        AudioManager am;
        am.setVolume(0.0f);
        am.toggleMute();
        am.crossfade_secs = 0.0f;
        PlaylistManager pl;
        pl.addTrack(A); pl.addTrack(B);
        pl.selectAt(0);
        Engine engine(am, pl);
        engine.installAdvancePolicy();
        { Engine::Guard g(engine); CHECK(am.play(A)); }
        Sleep(2600);                                 // A (2 s) is over; nobody ticked
        CHECK(engine.ticks() == 0);
        CHECK(pl.current() == 0);                    // the list has not moved
        CHECK(am.currentTrack().path == A);          // and the engine still says A
        bool stopped = false;
        const DWORD t0 = GetTickCount();
        while ((long)(GetTickCount() - t0) < 12000 && !stopped) {
            { Engine::Guard g(engine); engine.tick(); stopped = am.state() == PlaybackState::Stopped; }
            Sleep(10);                               // the UI loop's part, done by hand
        }
        std::printf("E4 no clock: ticks=%llu clock_ticks=%llu row=%zu stopped=%d\n",
                    (unsigned long long)engine.ticks(), (unsigned long long)engine.clockTicks(), pl.current(), (int)stopped);
        CHECK(stopped);
        CHECK(engine.clockTicks() == 0 && engine.ticks() > 0);
        CHECK(pl.currentPath().value_or("") == B);
    }

    // ── 5. Commands and events (EngineProtocol.h), from another thread ────────
    // This thread only posts commands and reads what comes back. Every command
    // is executed by the engine's clock; the replies and the changes of
    // situation arrive through the two callbacks.
    {
        AudioManager am;
        am.setVolume(0.0f);
        am.toggleMute();                             // stays muted whatever the volume is set to
        am.crossfade_secs = 0.0f;
        PlaylistManager pl;
        Engine engine(am, pl);
        engine.installAdvancePolicy();
        std::mutex mx;
        std::vector<engineproto::Reply>  replies;
        std::vector<engineproto::Status> events;
        engine.on_reply  = [&](const engineproto::Reply& r)  { std::lock_guard<std::mutex> lk(mx); replies.push_back(r); };
        engine.on_status = [&](const engineproto::Status& s) { std::lock_guard<std::mutex> lk(mx); events.push_back(s); };
        std::uint64_t next_id = 100;
        // Fills the queue while nothing ticks: the 65th is refused, nothing is lost.
        int taken = 0;
        for (int i = 0; i < 70; ++i) if (engine.post({ engineproto::Cmd::GetStatus, "", 0, -1, false, 1 })) ++taken;
        CHECK(taken == 64);
        engine.startClock();
        {   // the first tick takes the whole queue; all 64 are answered
            const DWORD t0 = GetTickCount();
            std::size_t n = 0;
            while ((long)(GetTickCount() - t0) < 3000 && n < 64) { { std::lock_guard<std::mutex> lk(mx); n = replies.size(); } Sleep(5); }
            CHECK(n == 64);
        }
        auto send = [&](engineproto::Command c) {
            c.id = ++next_id;
            const std::uint64_t id = c.id;
            CHECK(engine.post(c));
            const DWORD t0 = GetTickCount();
            while ((long)(GetTickCount() - t0) < 5000) {
                { std::lock_guard<std::mutex> lk(mx);
                  for (const auto& r : replies) if (r.id == id) return r; }
                Sleep(5);
            }
            engineproto::Reply none; none.result = engineproto::Result::Refused; none.message = "<no reply>";
            return none;
        };
        auto now = [&]() { Engine::Guard g(engine); return engine.status(); };
        auto settle = [&](auto pred) { const DWORD t0 = GetTickCount(); while ((long)(GetTickCount() - t0) < 4000) { if (pred(now())) return true; Sleep(10); } return false; };
        using engineproto::Cmd; using engineproto::Result;

        CHECK(now().state == "stopped" && now().protocol == engineproto::kProtocolVersion && !now().version.empty());
        CHECK(send({ Cmd::SeekBy, "", 5.0 }).message == "nothing is playing");
        CHECK(send({ Cmd::Play, "eng_nosuch.wav" }).message == "no such file");
        CHECK(send({ Cmd::Play, "" }).result == Result::BadArgument);
        CHECK(send({ Cmd::SetVolume, "", 500.0 }).result == Result::BadArgument);
        CHECK(send({ Cmd::QueueRemove, "", 0, 5 }).message == "no such entry");
        CHECK(now().state == "stopped" && now().playlist_length == 0);      // none of them did anything

        engineproto::Reply r = send({ Cmd::Play, A });
        CHECK(r.result == Result::Ok && r.row_changed);
        CHECK(settle([&](const engineproto::Status& s) { return s.state == "playing" && s.path == A; }));
        CHECK(now().playlist_length == 1 && now().duration == 2.0);
        CHECK(send({ Cmd::Pause }).result == Result::Ok && now().state == "paused");
        CHECK(send({ Cmd::Pause }).result == Result::Ok && now().state == "paused");        // twice is still paused
        CHECK(send({ Cmd::Resume }).result == Result::Ok && now().state == "playing");
        CHECK(send({ Cmd::Toggle }).result == Result::Ok && now().state == "paused");
        CHECK(send({ Cmd::Toggle }).result == Result::Ok && now().state == "playing");
        CHECK(send({ Cmd::SetVolume, "", 30.0 }).result == Result::Ok && now().volume == 30);
        CHECK(send({ Cmd::VolumeBy, "", 5.0 }).result == Result::Ok && now().volume == 35);
        CHECK(send({ Cmd::VolumeBy, "", -5.0 }).result == Result::Ok && now().volume == 30);
        CHECK(send({ Cmd::VolumeBy, "", -200.0 }).result == Result::Ok && now().volume == 0);      // stops at the floor
        CHECK(send({ Cmd::SetVolume, "", 30.0 }).result == Result::Ok && now().volume == 30);
        CHECK(send({ Cmd::SetRepeat, "", 0, 2 }).result == Result::Ok && now().repeat == "all");
        CHECK(send({ Cmd::SetRepeat, "", 0, 0 }).result == Result::Ok && now().repeat == "off");
        CHECK(send({ Cmd::SetShuffle, "", 0, -1, true }).result == Result::Ok && now().shuffle);
        CHECK(send({ Cmd::SetShuffle, "", 0, -1, false }).result == Result::Ok && !now().shuffle);
        CHECK(send({ Cmd::Pause }).result == Result::Ok);                    // hold still for the seeks
        CHECK(send({ Cmd::SeekTo, "", 1.5 }).result == Result::Ok);
        CHECK(now().position > 1.45 && now().position < 1.6);
        CHECK(send({ Cmd::SeekBy, "", -1.0 }).result == Result::Ok);
        CHECK(now().position > 0.45 && now().position < 0.6);
        // A second and a third row, then the keys of a transport.
        { Engine::Guard g(engine); pl.addTrack(B); pl.addTrack(C); }
        r = send({ Cmd::Next });
        CHECK(r.result == Result::Ok && r.row_changed);
        CHECK(settle([&](const engineproto::Status& s) { return s.state == "playing" && s.path == B && s.playlist_index == 1; }));
        r = send({ Cmd::Previous });
        CHECK(r.row_changed);
        CHECK(settle([&](const engineproto::Status& s) { return s.path == A && s.playlist_index == 0; }));
        // A row by its number, as Enter on it.
        r = send({ Cmd::PlayRow, "", 0, 2 });
        CHECK(r.result == Result::Ok && r.row_changed);
        CHECK(settle([&](const engineproto::Status& s) { return s.state == "playing" && s.path == C && s.playlist_index == 2; }));
        CHECK(send({ Cmd::PlayRow, "", 0, 3 }).message == "no such row");
        CHECK(now().path == C && now().playlist_index == 2);                 // the refused one moved nothing
        r = send({ Cmd::PlayRow, "", 0, 0 });
        CHECK(settle([&](const engineproto::Status& s) { return s.path == A && s.playlist_index == 0; }));
        // A file by itself: it plays, and neither a row nor the selection changes.
        {
            const int rows_before = now().playlist_length, index_before = now().playlist_index;
            r = send({ Cmd::PlayPath, B });
            CHECK(r.result == Result::Ok && r.started && !r.row_changed);
            CHECK(settle([&](const engineproto::Status& s) { return s.state == "playing" && s.path == B; }));
            CHECK(now().playlist_length == rows_before && now().playlist_index == index_before);
            r = send({ Cmd::PlayPath, "eng_nosuch.wav" });
            CHECK(r.result == Result::Ok && !r.started);                    // said to the caller, not thrown away
            r = send({ Cmd::PlayStream, "http://127.0.0.1:9/none", 0, 77 });
            CHECK(r.result == Result::Refused && r.message == "no such row" && !r.started);
            CHECK(send({ Cmd::PlayRow, "", 0, 0 }).started);
            CHECK(settle([&](const engineproto::Status& s) { return s.path == A && s.playlist_index == 0; }));
        }
        // The side panes' next and previous: the queue is left alone.
        CHECK(send({ Cmd::QueueAdd, C }).result == Result::Ok && now().queue_length == 1);
        r = send({ Cmd::Next, "", 0, -1, true });
        CHECK(r.result == Result::Ok);
        CHECK(settle([&](const engineproto::Status& s) { return s.path == B && s.playlist_index == 1 && s.queue_length == 1; }));
        r = send({ Cmd::Previous, "", 0, -1, true });
        CHECK(settle([&](const engineproto::Status& s) { return s.path == A && s.playlist_index == 0 && s.queue_length == 1; }));
        CHECK(send({ Cmd::QueueClear }).result == Result::Ok && now().queue_length == 0);
        // The queue goes first and moves no row.
        CHECK(send({ Cmd::QueueAdd, C }).result == Result::Ok && now().queue_length == 1);
        CHECK(send({ Cmd::QueueAdd, "eng_nosuch.wav" }).result == Result::Refused && now().queue_length == 1);
        r = send({ Cmd::Next });
        CHECK(r.result == Result::Ok && !r.row_changed);
        CHECK(settle([&](const engineproto::Status& s) { return s.path == C && s.queue_length == 0 && s.playlist_index == 0; }));
        CHECK(send({ Cmd::QueueAdd, B }).result == Result::Ok && send({ Cmd::QueueAdd, A }).result == Result::Ok && now().queue_length == 2);
        CHECK(send({ Cmd::QueueRemove, "", 0, 0 }).result == Result::Ok && now().queue_length == 1);
        CHECK(send({ Cmd::QueueClear }).result == Result::Ok && now().queue_length == 0);
        // A cue track and a cue sheet by name.
        CHECK(send({ Cmd::Play, cue::makePath(SHEET, 2) }).result == Result::Ok);
        CHECK(settle([&](const engineproto::Status& s) { return s.title == "Two" && s.state == "playing"; }));
        CHECK(send({ Cmd::Play, cue::makePath(SHEET, 9) }).message == "that cue track can not be played");
        CHECK(send({ Cmd::Stop }).result == Result::Ok);
        CHECK(settle([&](const engineproto::Status& s) { return s.state == "stopped" && s.path.empty(); }));
        {   // the announcement of it follows within a twentieth of a second
            const DWORD t0 = GetTickCount();
            bool told = false;
            while ((long)(GetTickCount() - t0) < 2000 && !told) { { std::lock_guard<std::mutex> lk(mx); told = !events.empty() && events.back().state == "stopped"; } Sleep(5); }
            CHECK(told);
        }
        engine.stopClock();
        std::vector<engineproto::Status> ev;
        { std::lock_guard<std::mutex> lk(mx); ev = events; }
        std::printf("E5 commands: replies=%zu events=%zu first=%s/%s last=%s\n", replies.size(), ev.size(),
                    ev.empty() ? "-" : ev.front().state.c_str(), ev.empty() ? "-" : ev.front().path.c_str(),
                    ev.empty() ? "-" : ev.back().state.c_str());
        CHECK(ev.size() >= 12);                      // every change above was announced
        CHECK(!ev.empty() && ev.back().state == "stopped");
        bool saw_paused = false, saw_b = false, saw_queue = false, saw_vol = false;
        for (const auto& e : ev) { saw_paused |= e.state == "paused"; saw_b |= e.path == B; saw_queue |= e.queue_length > 0; saw_vol |= e.volume == 30; }
        CHECK(saw_paused && saw_b && saw_queue && saw_vol);
        for (std::size_t i = 1; i < ev.size(); ++i) CHECK(!engineproto::sameSituation(ev[i - 1], ev[i]));   // only changes are announced
        CHECK(engine.ticks() == engine.clockTicks());   // this thread never ticked
        CHECK(engine.services().steps() == 0);          // no store was given: the rule never ran
    }

    // ── 6. The services: one scrobble, however many clients come and go ──────
    // The scrobble rule is the engine's (PlaybackServices.h). Here it runs on
    // the engine's clock with NO UI, which is "the UI is absent"; and a thread
    // plays the part of a client that attaches and detaches all the time,
    // setting and taking away everything a client sets on the engine and reading
    // what a client reads. What the rule sends is counted. Two tracks of 34
    // seconds; the positions are reached by seeking.
    {
        const std::string LIMG = "eng_long.wav", LSHEET = "eng_long.cue";
        CHECK(writeWav(LIMG, 68.0, 330.0));
        {
            FILE* f = std::fopen(LSHEET.c_str(), "wb");
            CHECK(f != nullptr);
            if (f) {
                std::fputs("PERFORMER \"Long P\"\r\nTITLE \"Long Album\"\r\nFILE \"eng_long.wav\" WAVE\r\n"
                           "  TRACK 01 AUDIO\r\n    TITLE \"L1\"\r\n    INDEX 01 00:00:00\r\n"
                           "  TRACK 02 AUDIO\r\n    TITLE \"L2\"\r\n    INDEX 01 00:34:00\r\n", f);
                std::fclose(f);
            }
        }
        struct WantedStore : services::Store {
            bool servicesWanted() const override { return true; }
            services::Accounts accounts() const override { return {}; }
            void   recordPlay(const std::string&) override {}
            double bookPosition(const std::string&) const override { return 0.0; }
            void   setBookPosition(const std::string&, double) override {}
            double episodePosition(const std::string&) const override { return 0.0; }
            void   setEpisodePosition(const std::string&, double) override {}
            void   setEpisodePlayed(const std::string&, bool) override {}
            void   save() override {}
        } store;
        using What = scrobble::Decision::What;
        using engineproto::Cmd;
        AudioManager am;
        am.setVolume(0.0f);
        am.toggleMute();
        am.crossfade_secs = 0.0f;
        PlaylistManager pl;
        pl.addCueAlbum(LSHEET);
        Engine engine(am, pl);
        engine.installAdvancePolicy();
        std::mutex mx;
        std::vector<scrobble::Decision> sent;
        engine.services().attachStore(&store);
        engine.services().send = [&](const scrobble::Decision& d) { std::lock_guard<std::mutex> lk(mx); sent.push_back(d); };
        engine.startClock();
        auto count = [&](What w, const char* title) {
            std::lock_guard<std::mutex> lk(mx);
            int n = 0;
            for (const auto& d : sent) n += (d.what == w && d.title == title);
            return n;
        };
        auto until = [&](auto pred, int ms) { const DWORD t0 = GetTickCount(); while ((long)(GetTickCount() - t0) < ms) { if (pred()) return true; Sleep(10); } return pred(); };
        auto cmd = [&](engineproto::Command c) { Engine::Guard g(engine); return engine.execute(c); };

        // The client that never stays.
        std::atomic<bool> churn { true };
        std::atomic<int>  cycles { 0 };
        std::thread client([&] {
            while (churn.load()) {
                {
                    Engine::Guard g(engine);                         // attach: everything a client sets
                    engine.on_status         = [](const engineproto::Status&) {};
                    engine.on_reply          = [](const engineproto::Reply&) {};
                    (void)engine.status();                           // and everything it reads
                    (void)engine.services().nowPlaying();
                    (void)engine.services().takeNotices();
                }
                Sleep(3);
                {
                    Engine::Guard g(engine);                         // detach: all of it taken away again
                }
                Sleep(2);
                cycles.fetch_add(1);
            }
        });

        const long began = (long)std::time(nullptr);
        CHECK(cmd({ Cmd::PlayRow, "", 0.0, 0 }).started);
        CHECK(until([&] { return count(What::NowPlaying, "L1") == 1; }, 3000));
        Sleep(700);
        CHECK(count(What::NowPlaying, "L1") == 1 && count(What::Scrobble, "L1") == 0);      // told once, nothing counted yet
        CHECK(cmd({ Cmd::SeekTo, "", 16.0 }).result == engineproto::Result::Ok);
        Sleep(400);
        CHECK(count(What::Scrobble, "L1") == 0);                                            // 16 of 34: not half
        CHECK(cmd({ Cmd::SeekTo, "", 20.0 }).result == engineproto::Result::Ok);
        CHECK(until([&] { return count(What::Scrobble, "L1") == 1; }, 3000));               // past half: one listen
        {
            std::lock_guard<std::mutex> lk(mx);
            for (const auto& d : sent) if (d.what == What::Scrobble) {
                CHECK(d.artist == "Long P" && d.album == "Long Album" && d.chosen);
                CHECK(d.started >= began - 1 && d.started <= began + 3);                    // when the listen began, not when it was counted
            }
        }
        // Everything that must NOT count it again: time, a pause, seeking back and forth.
        Sleep(600);
        cmd({ Cmd::Pause }); Sleep(200); cmd({ Cmd::Resume });
        cmd({ Cmd::SeekTo, "", 2.0 });  Sleep(300);
        cmd({ Cmd::SeekTo, "", 25.0 }); Sleep(400);
        CHECK(count(What::NowPlaying, "L1") == 1 && count(What::Scrobble, "L1") == 1);
        // On into the second track by itself: announced once, not counted before its own half.
        cmd({ Cmd::SeekTo, "", 33.0 });
        CHECK(until([&] { return count(What::NowPlaying, "L2") == 1; }, 5000));
        Sleep(500);
        CHECK(count(What::Scrobble, "L2") == 0 && count(What::Scrobble, "L1") == 1);
        cmd({ Cmd::SeekTo, "", 20.0 });
        CHECK(until([&] { return count(What::Scrobble, "L2") == 1; }, 3000));
        // The same track started again is a new listen ...
        CHECK(cmd({ Cmd::PlayRow, "", 0.0, 1 }).started);
        CHECK(until([&] { return count(What::NowPlaying, "L2") == 2; }, 3000));
        cmd({ Cmd::SeekTo, "", 20.0 });
        CHECK(until([&] { return count(What::Scrobble, "L2") == 2; }, 3000));
        // ... and so is the same track after a stop.
        cmd({ Cmd::Stop });
        CHECK(until([&] { Engine::Guard g(engine); return engine.services().rule().identity().empty(); }, 2000));
        CHECK(cmd({ Cmd::PlayRow, "", 0.0, 1 }).started);
        CHECK(until([&] { return count(What::NowPlaying, "L2") == 3; }, 3000));
        Sleep(500);
        churn.store(false);
        client.join();
        cmd({ Cmd::Stop });
        engine.stopClock();
        const int np1 = count(What::NowPlaying, "L1"), np2 = count(What::NowPlaying, "L2");
        const int sc1 = count(What::Scrobble, "L1"),   sc2 = count(What::Scrobble, "L2");
        std::printf("E6 services: now_playing L1=%d L2=%d scrobbles L1=%d L2=%d sent=%zu client_cycles=%d rule_steps=%lu ui_ticks=%llu\n",
                    np1, np2, sc1, sc2, sent.size(), cycles.load(), engine.services().steps(),
                    (unsigned long long)(engine.ticks() - engine.clockTicks()));
        CHECK(np1 == 1 && np2 == 3 && sc1 == 1 && sc2 == 2 && sent.size() == 7);
        CHECK(cycles.load() >= 100);                       // the client really came and went all the time
        CHECK(engine.ticks() == engine.clockTicks());      // nobody but the clock ticked: no UI
        for (const std::string& f : { LIMG, LSHEET }) std::remove(f.c_str());
    }

    // ── 7. Accounting with no UI: play counts and the audiobook position ─────
    // Both were lines of the UI loop. Here the engine does them on its own
    // clock, into a ledger that stands in for the settings. No account is set
    // up: the accounting runs all the same.
    {
        const std::string BOOK = "eng_book.m4b";
        CHECK(writeM4b(BOOK, 40.0));
        struct Ledger : services::Store {
            bool servicesWanted() const override { return false; }
            services::Accounts accounts() const override { return {}; }
            void   recordPlay(const std::string& p) override { plays.push_back(p); }
            double bookPosition(const std::string& p) const override { auto it = book.find(p); return it == book.end() ? 0.0 : it->second; }
            void   setBookPosition(const std::string& p, double sec) override { book[p] = sec; sets.push_back(sec); }
            double episodePosition(const std::string&) const override { return 0.0; }
            void   setEpisodePosition(const std::string&, double) override {}
            void   setEpisodePlayed(const std::string&, bool) override {}
            void   save() override { ++saves; }
            std::vector<std::string> plays; std::map<std::string, double> book; std::vector<double> sets; int saves = 0;
        } ledger;
        using engineproto::Cmd;
        AudioManager am;
        am.setVolume(0.0f);
        am.toggleMute();
        am.crossfade_secs = 0.0f;
        PlaylistManager pl;
        pl.addTrack(A); pl.addTrack(B); pl.addTrack(C); pl.addTrack(BOOK);        // rows 0 to 3
        Engine engine(am, pl);
        engine.installAdvancePolicy();
        engine.services().attachStore(&ledger);
        engine.startClock();
        auto until = [&](auto pred, int ms) { const DWORD t0 = GetTickCount(); while ((long)(GetTickCount() - t0) < ms) { if (pred()) return true; Sleep(10); } return pred(); };
        auto cmd   = [&](engineproto::Command c) { Engine::Guard g(engine); return engine.execute(c); };
        auto plays = [&] { Engine::Guard g(engine); return ledger.plays; };
        auto pos   = [&] { Engine::Guard g(engine); return am.positionSec(); };
        auto lastSet = [&] { Engine::Guard g(engine); return ledger.sets.empty() ? -1.0 : ledger.sets.back(); };
        auto settled = [&] { Sleep(180); };                                       // three looks of the services

        // The trigger is "the current row changed while a file is loaded", as it was.
        CHECK(cmd({ Cmd::PlayRow, "", 0.0, 0 }).started); settled();
        CHECK(plays().empty());                                 // the row the list stood on: no change, no count (as before)
        CHECK(cmd({ Cmd::PlayRow, "", 0.0, 1 }).started); settled();
        CHECK(plays() == std::vector<std::string>{ B });
        CHECK(until([&] { return plays().size() == 2; }, 4000));                  // B ends, the clock advances to C
        CHECK(plays().back() == C);
        CHECK(cmd({ Cmd::PlayRow, "", 0.0, 2 }).started); settled();
        CHECK(plays().size() == 2);                             // the same row again: not counted
        CHECK(cmd({ Cmd::QueueAdd, A }).result == engineproto::Result::Ok);
        cmd({ Cmd::Next }); settled();
        CHECK(plays().size() == 2);                             // from the queue: the row did not move
        { Engine::Guard g(engine); pl.selectAt(0); engine.services().rowMoved(); }   // rows moved for a reason that is no start
        settled();
        CHECK(plays().size() == 2);
        { Engine::Guard g(engine); pl.selectAt(1); }            // moved and nobody said so: counted, with the file that is loaded
        settled();
        CHECK(plays().size() == 3 && plays().back() == A);
        {   // each count was told to whoever listens, with the title
            Engine::Guard g(engine);
            int told = 0;
            for (const auto& n : engine.services().takeNotices()) told += (n.kind == services::Notice::Kind::TrackCounted && !n.text.empty());
            CHECK(told == 3);
        }

        // The audiobook: nothing remembered, so nothing is sought.
        CHECK(cmd({ Cmd::PlayRow, "", 0.0, 3 }).started);
        CHECK(until([&] { return plays().size() == 4; }, 2000) && plays().back() == BOOK);
        { Engine::Guard g(engine); CHECK(am.durationSec() > 39.0 && am.durationSec() < 41.0); }
        Sleep(400);
        CHECK(pos() < 3.0);
        // Stopped in the middle: the place is written.
        cmd({ Cmd::SeekTo, "", 20.0 }); Sleep(300);
        cmd({ Cmd::Stop });
        CHECK(until([&] { return lastSet() > 19.0 && lastSet() < 22.0; }, 2000));
        { Engine::Guard g(engine); CHECK(ledger.saves == 1 && ledger.book[BOOK] > 19.0); }
        // Played again: sought there once, by the engine, with nobody asking.
        CHECK(cmd({ Cmd::PlayRow, "", 0.0, 3 }).started);
        CHECK(until([&] { return pos() > 19.0; }, 3000));
        CHECK(pos() < 24.0);
        cmd({ Cmd::SeekTo, "", 5.5 }); Sleep(300);
        CHECK(pos() < 8.0);                                     // once means once: a seek back is not undone
        cmd({ Cmd::SeekTo, "", 0.5 }); Sleep(300);
        CHECK(pos() < 3.0);                                     // not even one to the very beginning, where the first look was made
        // Stopped near the end: finished, so the next time starts at the beginning.
        cmd({ Cmd::SeekTo, "", 30.0 }); Sleep(300);
        cmd({ Cmd::Stop });
        CHECK(until([&] { Engine::Guard g(engine); return ledger.saves == 2; }, 2000));
        CHECK(lastSet() == 0.0);
        CHECK(cmd({ Cmd::PlayRow, "", 0.0, 3 }).started); Sleep(500);
        CHECK(pos() < 3.0);
        // Stopped near the start: not begun.
        cmd({ Cmd::Stop });
        CHECK(until([&] { Engine::Guard g(engine); return ledger.saves == 3; }, 2000));
        CHECK(lastSet() == 0.0);
        // A place chosen by hand wins over a remembered one.
        { Engine::Guard g(engine); ledger.book[BOOK] = 25.0; engine.services().bookChosen(BOOK); }
        CHECK(cmd({ Cmd::PlayRow, "", 0.0, 3 }).started);
        Sleep(300);
        CHECK(pos() < 3.0);                                     // the engine does not go to 25 by itself this time
        cmd({ Cmd::SeekTo, "", 10.0 }); Sleep(700);
        CHECK(pos() > 9.5 && pos() < 14.0);                     // and the place chosen by hand stays
        // Something else plays: the book's place is written without a stop.
        CHECK(cmd({ Cmd::PlayRow, "", 0.0, 0 }).started);
        CHECK(until([&] { return lastSet() > 9.5 && lastSet() < 14.0; }, 2000));
        // And at the end of the program: whatever book plays is written.
        CHECK(cmd({ Cmd::PlayRow, "", 0.0, 3 }).started);
        CHECK(until([&] { return pos() > 9.0; }, 3000));        // sought to the place just written
        cmd({ Cmd::SeekTo, "", 15.0 }); Sleep(300);
        int saves_before = 0;
        { Engine::Guard g(engine); saves_before = ledger.saves; engine.services().flushBook(); }
        { Engine::Guard g(engine); CHECK(ledger.saves == saves_before + 1 && ledger.sets.back() > 14.5 && ledger.sets.back() < 18.0); }
        cmd({ Cmd::Stop });
        engine.stopClock();
        std::printf("E7 accounting: plays=%zu book_writes=%zu saves=%d ui_ticks=%llu\n", ledger.plays.size(), ledger.sets.size(), ledger.saves,
                    (unsigned long long)(engine.ticks() - engine.clockTicks()));
        CHECK(engine.ticks() == engine.clockTicks());
        std::remove(BOOK.c_str());
    }

    // ── 8. A podcast episode, with no UI ─────────────────────────────────────
    // What an episode is was the UI's knowledge: the engine asked it through two
    // hooks (is one playing, did one just end). The engine knows it itself now.
    // An episode is a file started by itself and marked; it does not scrobble,
    // nothing is armed behind it, playback stops at its end, and where it was
    // left is remembered under its id.
    {
        const std::string EP = "eng_episode.wav", EPL = "eng_episode_long.wav";
        CHECK(writeWav(EP, 4.0, 300.0) && writeWav(EPL, 40.0, 310.0));
        struct Pod : services::Store {
            bool servicesWanted() const override { return true; }                 // an account is set up: an episode must still not be sent
            services::Accounts accounts() const override { return {}; }
            void   recordPlay(const std::string&) override {}
            double bookPosition(const std::string&) const override { return 0.0; }
            void   setBookPosition(const std::string&, double) override {}
            double episodePosition(const std::string& id) const override { auto it = pos.find(id); return it == pos.end() ? 0.0 : it->second; }
            void   setEpisodePosition(const std::string& id, double sec) override { pos[id] = sec; writes.push_back(id + "=" + std::to_string((int)sec)); }
            void   setEpisodePlayed(const std::string& id, bool p) override { if (p) played.push_back(id); }
            void   save() override { ++saves; }
            std::map<std::string, double> pos; std::vector<std::string> writes, played; int saves = 0;
        } pod;
        using engineproto::Cmd;
        AudioManager am;
        am.setVolume(0.0f);
        am.toggleMute();
        am.crossfade_secs = 0.0f;
        PlaylistManager pl;
        pl.addCueAlbum(SHEET);                                                     // three rows of music: One, Two, Three
        Engine engine(am, pl);
        engine.installAdvancePolicy();
        std::mutex mx;
        std::vector<scrobble::Decision> sent;
        engine.services().attachStore(&pod);
        engine.services().send = [&](const scrobble::Decision& d) { std::lock_guard<std::mutex> lk(mx); sent.push_back(d); };
        engine.startClock();
        auto until = [&](auto pred, int ms) { const DWORD t0 = GetTickCount(); while ((long)(GetTickCount() - t0) < ms) { if (pred()) return true; Sleep(10); } return pred(); };
        auto cmd   = [&](engineproto::Command c) { Engine::Guard g(engine); return engine.execute(c); };
        auto pos   = [&] { Engine::Guard g(engine); return am.positionSec(); };
        auto episode = [&](const std::string& path, const std::string& id) {       // what the UI does when an episode is started
            Engine::Guard g(engine);
            const bool ok = engine.execute({ Cmd::PlayPath, path }).started;
            engine.services().markEpisode(path, id);
            return ok;
        };
        auto notices = [&] { Engine::Guard g(engine); std::vector<std::string> v; for (const auto& n : engine.services().takeNotices()) if (n.kind == services::Notice::Kind::EpisodeLeft) v.push_back(n.text); return v; };
        auto sentTitles = [&] { std::lock_guard<std::mutex> lk(mx); std::string all; for (const auto& d : sent) all += d.title + ";"; return all; };

        // Music plays; an episode is started over it and plays to its end.
        CHECK(cmd({ Cmd::PlayRow, "", 0.0, 0 }).started);
        CHECK(until([&] { return sentTitles() == "One;"; }, 2000));                // music is announced
        CHECK(episode(EP, "ep-short"));
        {
            Engine::Guard g(engine);
            CHECK(engine.services().playingEpisode() && engine.services().episodeId() == "ep-short" && engine.services().episodePath() == EP);
            const nowplaying::Record r = engine.services().nowPlaying();
            CHECK(r.kind == nowplaying::Kind::Episode && r.named && r.keep == nowplaying::Keep::Episode);
            CHECK(pl.current() == 0);                                              // the episode has no row and moved none
        }
        const std::uint64_t advances_before = engine.advances();
        CHECK(until([&] { Engine::Guard g(engine); return am.state() == PlaybackState::Stopped; }, 8000));   // it ends: playback stops
        Sleep(400);
        {
            Engine::Guard g(engine);
            CHECK(am.state() == PlaybackState::Stopped);                           // and stays stopped: nothing ran on into the music
            CHECK(pl.current() == 0);
            CHECK(!engine.services().playingEpisode() && engine.services().episodeId().empty());
            CHECK(pod.played == std::vector<std::string>{ "ep-short" });           // heard
            CHECK(pod.pos["ep-short"] == 0.0 && pod.saves == 1);
        }
        CHECK(notices() == std::vector<std::string>{ "ended" });
        CHECK(sentTitles() == "One;");                                             // the episode was never announced or counted
        std::printf("   episode end: advances %llu -> %llu\n", (unsigned long long)advances_before, (unsigned long long)engine.advances());

        // A longer one that was left at 8 seconds: sought there once.
        { Engine::Guard g(engine); pod.pos["ep-long"] = 8.0; }
        CHECK(episode(EPL, "ep-long"));
        CHECK(until([&] { return pos() > 7.5; }, 3000));
        CHECK(pos() < 12.0);
        cmd({ Cmd::SeekTo, "", 2.0 }); Sleep(300);
        CHECK(pos() < 4.0);                                                        // once means once
        // Music takes over in the middle: the place is written, the episode is not "heard".
        cmd({ Cmd::SeekTo, "", 12.0 }); Sleep(300);
        CHECK(cmd({ Cmd::PlayRow, "", 0.0, 1 }).started);
        CHECK(until([&] { Engine::Guard g(engine); return pod.saves == 2; }, 2000));
        {
            Engine::Guard g(engine);
            CHECK(pod.pos["ep-long"] > 11.5 && pod.pos["ep-long"] < 15.0);
            CHECK(pod.played.size() == 1);
            CHECK(engine.services().episodeId().empty() && !engine.services().playingEpisode());
        }
        CHECK(notices() == std::vector<std::string>{ "" });
        // Started again and a place chosen by hand at once: no seek to the remembered one.
        // (Start, mark and choice under one hold of the lock, as the UI does them:
        // otherwise the clock may look in between and seek, which is what it should do.)
        {
            Engine::Guard g(engine);
            CHECK(engine.execute({ Cmd::PlayPath, EPL }).started);
            engine.services().markEpisode(EPL, "ep-long");
            engine.services().episodeChosen();
        }
        Sleep(700);
        CHECK(pos() < 3.0);
        // Stopped near its end: heard, and it starts over the next time.
        cmd({ Cmd::SeekTo, "", 30.0 }); Sleep(300);
        cmd({ Cmd::Stop });
        CHECK(until([&] { Engine::Guard g(engine); return pod.saves == 3; }, 2000));
        { Engine::Guard g(engine); CHECK(pod.pos["ep-long"] == 0.0 && pod.played.size() == 2 && pod.played.back() == "ep-long"); }
        // Stopped near its start: not begun, not heard.
        CHECK(episode(EPL, "ep-third")); Sleep(400);
        cmd({ Cmd::Stop });
        CHECK(until([&] { Engine::Guard g(engine); return pod.saves == 4; }, 2000));
        { Engine::Guard g(engine); CHECK(pod.pos["ep-third"] == 0.0 && pod.played.size() == 2); }
        // At the end of the program: where the episode is now.
        CHECK(episode(EPL, "ep-fourth"));
        cmd({ Cmd::SeekTo, "", 9.0 }); Sleep(300);
        { Engine::Guard g(engine); engine.services().flushEpisode(); CHECK(pod.saves == 5 && pod.pos["ep-fourth"] > 8.5 && pod.pos["ep-fourth"] < 12.0); }
        // The mark is the file's: the same file played as a row of music is no episode.
        cmd({ Cmd::Stop }); Sleep(200);
        (void)notices();
        { Engine::Guard g(engine); pl.addTrack(EPL); }
        CHECK(cmd({ Cmd::PlayRow, "", 0.0, 3 }).started); Sleep(200);
        { Engine::Guard g(engine); CHECK(!engine.services().playingEpisode() && engine.services().nowPlaying().kind == nowplaying::Kind::File); }
        cmd({ Cmd::Stop });
        engine.stopClock();
        std::printf("E8 episode: heard=%zu position_writes=%zu saves=%d sent=%s ui_ticks=%llu\n", pod.played.size(), pod.writes.size(), pod.saves, sentTitles().c_str(),
                    (unsigned long long)(engine.ticks() - engine.clockTicks()));
        CHECK(engine.ticks() == engine.clockTicks());
        for (const std::string& f : { EP, EPL }) std::remove(f.c_str());
    }

    // ── 9. The sleep timer, with no UI ───────────────────────────────────────
    // It was a pair of fields of the UI and a check in its loop. The engine
    // keeps it now and stops playback when it runs out, with nobody watching.
    // The clock is not waited for: the timer's start is moved back instead.
    {
        const std::string LONG = "eng_sleep.wav";
        CHECK(writeWav(LONG, 30.0, 280.0));
        using engineproto::Cmd;
        AudioManager am;
        am.setVolume(0.0f);
        am.toggleMute();
        am.crossfade_secs = 0.0f;
        PlaylistManager pl;
        pl.addTrack(LONG);
        Engine engine(am, pl);
        engine.installAdvancePolicy();
        engine.startClock();
        auto until = [&](auto pred, int ms) { const DWORD t0 = GetTickCount(); while ((long)(GetTickCount() - t0) < ms) { if (pred()) return true; Sleep(10); } return pred(); };
        auto cmd   = [&](engineproto::Command c) { Engine::Guard g(engine); return engine.execute(c); };
        auto playing = [&] { Engine::Guard g(engine); return am.state() == PlaybackState::Playing; };
        CHECK(cmd({ Cmd::PlayRow, "", 0.0, 0 }).started);
        { Engine::Guard g(engine); CHECK(engine.services().sleepMinutes() == 0 && engine.services().sleepRemaining() == 0); }
        CHECK(cmd({ Cmd::SetSleep, "", 0.0, 15 }).result == engineproto::Result::Ok);
        { Engine::Guard g(engine); CHECK(engine.services().sleepMinutes() == 15 && engine.services().sleepRemaining() == 15); }
        CHECK(cmd({ Cmd::SetSleep, "", 0.0, 5000 }).result == engineproto::Result::BadArgument);
        { Engine::Guard g(engine); CHECK(engine.services().sleepMinutes() == 15); }
        // 14 minutes and 58 seconds later: one minute is shown, and it still plays.
        { Engine::Guard g(engine); engine.services().backdateSleepForTest(std::chrono::seconds(14 * 60 + 58)); }
        Sleep(300);
        { Engine::Guard g(engine); CHECK(engine.services().sleepRemaining() == 1); }
        CHECK(playing());
        // Two seconds more and it is over: stopped, the timer is off, and it was said.
        CHECK(until([&] { return !playing(); }, 5000));
        {
            Engine::Guard g(engine);
            CHECK(am.state() == PlaybackState::Stopped && engine.services().sleepMinutes() == 0);
            int said = 0;
            for (const auto& n : engine.services().takeNotices()) said += (n.kind == services::Notice::Kind::SleepTimerFired);
            CHECK(said == 1);
        }
        // Switched off before it runs out: nothing happens.
        CHECK(cmd({ Cmd::PlayRow, "", 0.0, 0 }).started);
        cmd({ Cmd::SetSleep, "", 0.0, 30 });
        cmd({ Cmd::SetSleep, "", 0.0, 0 });
        { Engine::Guard g(engine); engine.services().backdateSleepForTest(std::chrono::seconds(31 * 60)); }
        Sleep(500);
        CHECK(playing());
        cmd({ Cmd::Stop });
        engine.stopClock();
        std::printf("E9 sleep timer: ui_ticks=%llu\n", (unsigned long long)(engine.ticks() - engine.clockTicks()));
        CHECK(engine.ticks() == engine.clockTicks());
        std::remove(LONG.c_str());
    }

    // ── 10. The gate for playlist and queue changes (PlaylistEdit.h) ─────────
    // A client holds the playlist read-only; what it may change goes through
    // Engine::edit(). The gate decides once what a change means beyond the row:
    // rows that move for a reason that is no start are no play, and a queued
    // track must not be passed by.
    {
        struct Counts : services::Store {
            bool servicesWanted() const override { return false; }
            services::Accounts accounts() const override { return {}; }
            void   recordPlay(const std::string& p) override { plays.push_back(p); }
            double bookPosition(const std::string&) const override { return 0.0; }
            void   setBookPosition(const std::string&, double) override {}
            double episodePosition(const std::string&) const override { return 0.0; }
            void   setEpisodePosition(const std::string&, double) override {}
            void   setEpisodePlayed(const std::string&, bool) override {}
            void   save() override {}
            std::vector<std::string> plays;
        } counts;
        using engineproto::Cmd;
        const std::string LONGA = "eng_gate.wav";
        CHECK(writeWav(LONGA, 20.0, 260.0));
        AudioManager am;
        am.setVolume(0.0f);
        am.toggleMute();
        am.crossfade_secs = 0.0f;
        PlaylistManager pl;
        Engine engine(am, pl);
        engine.installAdvancePolicy();
        engine.services().attachStore(&counts);
        engine.startClock();
        const PlaylistManager& view = pl;                         // what a client has
        auto until = [&](auto pred, int ms) { const DWORD t0 = GetTickCount(); while ((long)(GetTickCount() - t0) < ms) { if (pred()) return true; Sleep(10); } return pred(); };
        auto cmd   = [&](engineproto::Command c) { Engine::Guard g(engine); return engine.execute(c); };
        auto plays = [&] { Engine::Guard g(engine); return counts.plays.size(); };
        auto settled = [&] { Sleep(180); };
        {
            Engine::Guard g(engine);
            PlaylistEdit& edit = engine.edit();
            CHECK(edit.edits() == 0);
            CHECK(edit.addTrack(A) == 0 && edit.addTrack(B) == 1 && edit.addTrack(LONGA) == 2 && edit.addTrack(C) == 3);
            CHECK(edit.addTrack(B) == 1);                         // a path that is there already: its row
            CHECK(edit.addStream("http://127.0.0.1:9/none", "RADIO: none") == 4);
            CHECK(view.size() == 5 && edit.edits() == 6);
            edit.setDisplayTitle(4, "RADIO: renamed");
            CHECK(view.at(4).display_title == "RADIO: renamed");
            edit.removeAt(4);
            CHECK(view.size() == 4);
        }
        // LONGA plays on row 2. Rows above it are moved and removed: the current row's
        // number changes each time, and none of it is a play.
        CHECK(cmd({ Cmd::PlayRow, "", 0.0, 2 }).started); settled();
        CHECK(plays() == 1);
        { Engine::Guard g(engine); engine.edit().moveUp(2); CHECK(view.current() == 1 && view.at(1).path == LONGA); }
        settled(); CHECK(plays() == 1);
        { Engine::Guard g(engine); engine.edit().moveDown(1); CHECK(view.current() == 2); }
        settled(); CHECK(plays() == 1);
        { Engine::Guard g(engine); engine.edit().removeAt(0); CHECK(view.current() == 1 && view.size() == 3); }
        settled(); CHECK(plays() == 1);
        { Engine::Guard g(engine); engine.edit().cycleSort(); }
        settled(); CHECK(plays() == 1);
        { Engine::Guard g(engine); CHECK(am.state() == PlaybackState::Playing && am.currentTrack().path == LONGA); }   // and it played on through all of it
        // The same shift made past the gate is read as a play: the gate is what tells the two apart.
        { Engine::Guard g(engine); const std::size_t cur = view.current(); pl.selectAt(cur == 0 ? 1 : 0); }
        settled(); CHECK(plays() == 2);
        // Queued while a next track is armed: the queued one is heard next, not the armed one.
        std::string queued;
        {
            Engine::Guard g(engine);
            pl.selectAt(pl.size() - 1);                          // put the list on its last row, whatever the sort made of it
            engine.services().rowMoved();
            queued = view.at(0).path == LONGA ? view.at(1).path : view.at(0).path;
            PlaylistEntry qe; qe.path = queued;
            engine.edit().queueAdd(qe);
            CHECK(view.queueSize() == 1);
        }
        cmd({ Cmd::SeekTo, "", 19.3 });
        CHECK(until([&] { Engine::Guard g(engine); return am.currentTrack().path == queued && am.state() == PlaybackState::Playing; }, 5000));
        // The new track shows one tick before the queue gives up its entry: the audio thread marks the two one after the other.
        CHECK(until([&] { Engine::Guard g(engine); return view.queueSize() == 0; }, 1000));
        {
            Engine::Guard g(engine);
            PlaylistEntry q1; q1.path = A; PlaylistEntry q2; q2.path = B;
            engine.edit().queueAdd(q1); engine.edit().queueAdd(q2);
            engine.edit().queueRemoveAt(0);
            CHECK(view.queueSize() == 1 && view.queueAt(0).path == B);
            engine.edit().queueRemoveIf([&](const PlaylistEntry& e) { return e.path == B; });
            CHECK(view.queueSize() == 0);
            engine.edit().queueAdd(q1); engine.edit().queueClear();
            CHECK(view.queueSize() == 0);
            engine.edit().removeIf([&](const PlaylistEntry& e) { return e.path == LONGA; });
            CHECK(view.size() == 2);
            engine.edit().clear();
            CHECK(view.empty());
            CHECK(engine.edit().edits() >= 20);
        }
        // "Play this" (the command line's play with a source) empties the list
        // first, so the new row has the number the old one had. It is a play
        // all the same, every time. A source that is refused is none, and it
        // does not count the file that was loaded before either.
        {
            auto last = [&] { Engine::Guard g(engine); return counts.plays.empty() ? std::string() : counts.plays.back(); };
            const std::size_t n0 = plays();
            engineproto::Command p{ Cmd::Play, A }; p.flag = true;
            CHECK(cmd(p).result == engineproto::Result::Ok); settled();
            CHECK(plays() == n0 + 1 && last() == A);
            p.text = B;
            CHECK(cmd(p).result == engineproto::Result::Ok); settled();
            CHECK(plays() == n0 + 2 && last() == B);              // row 0 again, and counted
            CHECK(cmd({ Cmd::PlaylistAdd, A }).result == engineproto::Result::Ok);
            CHECK(cmd({ Cmd::PlayRow, "", 0.0, 1 }).started); settled();
            CHECK(plays() == n0 + 3 && last() == A);              // an ordinary move to another row
            p.text = "eng_no_such_file.wav";
            CHECK(cmd(p).result == engineproto::Result::Refused); settled();
            CHECK(plays() == n0 + 3);                             // refused: nothing counted, not the file before it either
            { Engine::Guard g(engine); CHECK(view.empty()); }
            // A station row is no play of the file that is still loaded: the list
            // moves to it (past the gate, so the move is seen) and nothing is counted.
            {
                Engine::Guard g(engine);
                CHECK(engine.edit().addTrack(B) == 0);
                const std::size_t station = engine.edit().addStream("http://127.0.0.1:9/none", "RADIO: none");
                CHECK(station == 1 && pl.selectAt(station));
                CHECK(!am.currentTrack().path.empty());           // a file is loaded, and it is not what the row says
            }
            settled(); CHECK(plays() == n0 + 3);
        }
        cmd({ Cmd::Stop });
        engine.stopClock();
        std::printf("E10 gate: edits=%llu plays=%zu ui_ticks=%llu\n", (unsigned long long)engine.edit().edits(), counts.plays.size(),
                    (unsigned long long)(engine.ticks() - engine.clockTicks()));
        std::remove(LONGA.c_str());
    }

    for (const std::string& f : { IMG, SHEET, A, B, C }) std::remove(f.c_str());
    if (g_fail == 0) { std::printf("engine_clock_test: ALL PASS\n"); return 0; }
    std::printf("engine_clock_test: %d FAILURE(S)\n", g_fail);
    return 1;
}
#else
int main() { return 0; }
#endif
