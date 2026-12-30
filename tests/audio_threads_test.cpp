// audio_threads_test - what the audio thread and the program's own thread share in AudioManager:
// the current track, the prepared one, the position, the samples of the spectrum, the equalizer.
//
// AudioManager.cpp is compiled into this file. The target has miniaudio's null backend only:
// its thread calls the callback in real time, and no sound device is opened in any build.
//
//   1. A prepared track that is dropped while the callback reads it is not freed before the
//      callback has returned, and the change that the callback made meanwhile is not lost,
//      also when another track is prepared at that moment.
//      The callback is held inside the read, so this does not depend on luck.
//   2. The same at the end of a crossfade, and while playback is paused in the middle of one.
//   3. The position is that of the decoder, after reads and after seeks.
//   4. An equalizer gain that is set while the coefficients are computed is not forgotten.
//   5. The window of a CD's BPM stays as it is while it is copied, whatever the callback does.
//   6. Everything at once, for the thread sanitizer: many short tracks, one after the other,
//      while the position, the bit rate and the samples are read, tracks are prepared and
//      dropped, and gains, speed, crossfade and output change. Without the sanitizer it only
//      shows that nothing hangs or crashes.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#include "core/ICdIo.h"
#include "core/IHttp.h"
#include "private_temp.h"
#define private public            // the members that the two threads share are the subject
#include "AudioManager.h"
#undef private
#include "../src/AudioManager.cpp"

namespace core {
struct NoDrive final : ICdIo { std::unique_ptr<ICdDevice> open(const std::string&) override { return {}; } };
struct NoHttp final : IHttp { HttpResponse fetch(const HttpRequest&) override { return {}; } };
ICdIo& cdio() { static NoDrive d; return d; }
IHttp& http() { static NoHttp h; return h; }
const char* pluginLoadName(PluginLoad) { return "none"; }
std::unique_ptr<LoadedPlugin> loadPlugin(const std::string&, PluginLoad*, IPluginLoader*) { return {}; }
}

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %d  %s\n", __LINE__, #c); std::fflush(stdout); } } while (0)
static void nap(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
static bool until(const std::function<bool()>& f, int ms = 8000) { for (int i = 0; i < ms; ++i) { if (f()) return true; nap(1); } return f(); }

static void wav(const std::string& path, double secs, int rate = 44100) {
    const uint32_t n = (uint32_t)(secs * rate), bytes = n * 4; std::ofstream f(std::filesystem::path(path), std::ios::binary);
    auto u32 = [&](uint32_t v) { f.write((const char*)&v, 4); }; auto u16 = [&](uint16_t v) { f.write((const char*)&v, 2); };
    f.write("RIFF", 4); u32(36 + bytes); f.write("WAVEfmt ", 8); u32(16); u16(1); u16(2); u32((uint32_t)rate); u32((uint32_t)rate * 4); u16(4); u16(16); f.write("data", 4); u32(bytes);
    for (uint32_t i = 0; i < n; ++i) { const uint16_t s = (uint16_t)(int16_t)std::lrint(8000 * std::sin(0.05 * i)); u16(s); u16(s); }
}

// A prepared track that stays in its read until it is let go, and says when it is freed.
struct Hold { std::atomic<bool> armed { true }, inside { false }, go { false }, freed_inside { false }; };
struct Held final : LocalFileSource {
    Hold& h; explicit Held(Hold& x) : h(x) {}
    ~Held() override { if (h.inside.load()) h.freed_inside = true; }
    uint32_t readFrames(float* d, uint32_t n) override {
        Hold& x = h;                                  // the object may be gone after the wait: that is the fault looked for
        if (!x.armed.exchange(false)) return LocalFileSource::readFrames(d, n);
        std::memset(d, 0, (size_t)n * 2 * sizeof(float));
        x.inside = true; for (int i = 0; i < 4000 && !x.go.load(); ++i) nap(1);
        x.inside = false; return n;
    }
};
static void prepare(AudioManager& a, const std::string& path, Hold& h) {
    auto s = std::make_unique<Held>(h); CHECK(s->open(path));
    a.clearNext(); a.next_track_info_ = s->info(); a.next_src_ = std::move(s); a.next_decoder_initialised_.store(true);
}

int main() {
    PrivateTemp temp; const std::string dir = temp.dir.string();
    const std::string s1 = dir + "/short1.wav", s2 = dir + "/short2.wav", s3 = dir + "/other-rate.wav", l1 = dir + "/long1.wav", l2 = dir + "/long2.wav";
    wav(s1, 0.05); wav(s2, 0.04); wav(s3, 0.05, 48000); wav(l1, 30); wav(l2, 30);

    // ── 1. Dropped while the callback reads it, at the end of a track ──
    { AudioManager a; int ended = 0; a.setTrackEndCallback([&] { ++ended; }); Hold h; CHECK(a.play(s1)); prepare(a, l2, h);
      CHECK(until([&] { return h.inside.load(); }));
      std::thread later([&] { nap(120); h.go = true; });
      a.clearNext(); later.join(); CHECK(until([&] { return !h.inside.load(); }));
      CHECK(!h.freed_inside.load());
      a.pollEvents(); CHECK(a.currentTrack().path == l2 && ended == 1);      // the change that was heard is the one that is shown
      CHECK(until([&] { return a.positionSec() > 0.05; })); a.stop(); }
    // Another track is prepared at that moment: the one that is heard keeps its own title.
    { AudioManager a; int ended = 0; a.setTrackEndCallback([&] { ++ended; }); Hold h; CHECK(a.play(s1)); prepare(a, l2, h);
      CHECK(until([&] { return h.inside.load(); }));
      std::thread later([&] { nap(120); h.go = true; });
      CHECK(a.preloadNext(s3)); later.join();
      a.pollEvents(); CHECK(a.currentTrack().path == l2 && ended == 1); CHECK(a.next_path_ == s3); a.stop(); }

    // ── 2. In a crossfade: at any time, and paused ──
    { AudioManager a; a.crossfade_secs = 29.95f; Hold h; CHECK(a.play(l1)); prepare(a, l2, h);
      CHECK(until([&] { return h.inside.load(); })); CHECK(a.isCrossfading());
      std::thread later([&] { nap(120); h.go = true; });
      a.clearNext(); later.join(); CHECK(until([&] { return !h.inside.load(); }));
      CHECK(!h.freed_inside.load()); a.pollEvents(); CHECK(a.currentTrack().path == l1 && !a.isCrossfading());
      const double p = a.positionSec(); CHECK(until([&] { return a.positionSec() > p + 0.05; }));
      CHECK(a.preloadNext(l2)); CHECK(until([&] { return a.isCrossfading(); })); a.pause(); a.clearNext(); CHECK(!a.isCrossfading());
      a.resume(); CHECK(until([&] { return a.positionSec() > p + 0.15; })); CHECK(a.currentTrack().path == l1); a.stop(); }

    // ── 3. The position ──
    for (const std::string& path : { l1, s3 }) { LocalFileSource s; CHECK(s.open(path)); std::vector<float> d(2 * 700); CHECK(s.positionSec() == 0.0);
      CHECK(s.readFrames(d.data(), 700) == 700); CHECK(std::fabs(s.positionSec() - 700 / 44100.0) < 1e-9); CHECK(s.readFrames(d.data(), 300) == 300); CHECK(std::fabs(s.positionSec() - 1000 / 44100.0) < 1e-9);
      CHECK(s.seekTo(0.02)); CHECK(std::fabs(s.positionSec() - 0.02) < 1e-4); s.seekToFrame(0); CHECK(s.positionSec() == 0.0); }
    { LocalFileSource s; CHECK(s.open(s1)); std::vector<float> d(2 * 4096); uint32_t n = 0, got; while ((got = s.readFrames(d.data(), 4096)) > 0) n += got; CHECK(std::fabs(s.positionSec() - n / 44100.0) < 1e-9 && n == 2205); }

    // ── 4. The equalizer: the gain that was set last is the one that is used ──
    { AudioManager a; std::atomic<bool> stop { false }; std::atomic<uint64_t> passes { 0 };
      std::thread audio([&] { while (!stop.load()) { if (a.eq_dirty_) a.rebuildEqCoeffs(); passes.fetch_add(1); } });
      int wrong = 0;
      for (int i = 0; i < 20000; ++i) {
          const float db = (float)(i % 23) - 11.0f; a.setEqGain(AudioManager::EQ_BANDS - 1, -db); a.setEqGain(0, db);      // the second comes while the first is worked on
          const uint64_t p = passes.load(); while (passes.load() < p + 2) std::this_thread::yield();
          const auto want = AudioManager::makePeakingEq(EQ_FREQS[0], db, EQ_Q, 44100.0f); if (a.eq_coeffs_[0].a0 != want.a0 || a.eq_coeffs_[0].b2 != want.b2) ++wrong;
      }
      stop = true; audio.join(); if (wrong) std::printf("the equalizer kept an old gain %d times\n", wrong); CHECK(wrong == 0); }

    // ── 5. The BPM of a CD: the window is copied while the track changes ──
    // The copy begins with the end of the last analysis. A thread stands for that one and does here what the callback can do meanwhile.
    { AudioManager a; a.cd_bpm_buf_.assign(AudioManager::CD_BPM_FRAMES, 1.0f); a.cd_source_.current_track_ = 1; a.cd_bpm_track_ = 1; a.cd_mode_ = true; a.cd_bpm_fill_ = AudioManager::CD_BPM_FRAMES; a.cd_bpm_ready_ = true;
      std::vector<float> o(2 * 4096); std::atomic<bool> ended { false }; bool waited = false, whole = false;
      a.callback_count_.fetch_add(1); std::thread running([&] { nap(60); ended = true; a.callback_count_.fetch_add(1); });          // one callback is running when the copy is due
      a.bpm_cancel_ = false; a.bpm_thread_ = std::thread([&] { until([&] { return a.bpm_cancel_.load(); }); waited = ended.load(); a.cd_bpm_reset_ = true;
          for (int i = 0; i < 3; ++i) a.onDataCallback(o.data(), 4096); whole = a.cd_bpm_ready_.load() && a.cd_bpm_buf_[0] == 1.0f; });
      a.pollEvents(); running.join(); CHECK(waited); CHECK(whole);
      a.onDataCallback(o.data(), 4096); CHECK(!a.cd_bpm_ready_.load() && a.cd_bpm_buf_[0] == 0.0f);      // and the change is caught up on
      a.stopBpmDetection(); a.cd_mode_ = false; a.cd_source_.current_track_ = CDSource::kNoTrack; }
    // The same with the callback at its own pace, for the thread sanitizer.
    { AudioManager a; a.cd_bpm_buf_.assign(AudioManager::CD_BPM_FRAMES, 0.0f); a.cd_source_.current_track_ = 1; a.cd_mode_ = true; std::atomic<bool> stop { false }; std::atomic<int> full { 0 }, polls { 0 };
      std::thread audio([&] { std::vector<float> o(2 * 4096); int i = 0; while (!stop.load()) { a.onDataCallback(o.data(), 4096); if (a.cd_bpm_ready_.load()) { for (const int p = polls.load(); polls.load() == p && !stop.load();) {} const auto t = std::chrono::steady_clock::now() + std::chrono::microseconds(100 * (++i % 12)); while (std::chrono::steady_clock::now() < t) {} ++full; a.cd_bpm_reset_ = true; } } });
      CHECK(until([&] { ++polls; a.pollEvents(); return full.load() >= 150; }, 20000)); stop = true; audio.join(); a.stopBpmDetection(); a.cd_mode_ = false; a.cd_source_.current_track_ = CDSource::kNoTrack; }

    // ── 6. Everything at once ──
    { AudioManager a; std::mt19937 r(7); int ended = 0; const std::string tracks[] = { s1, s2, s3 }; std::vector<float> d(AudioManager::VIZ_BUF_SIZE / 2); size_t at = 0; double sum = 0;
      a.setTrackEndCallback([&] { ++ended; if (!a.takeTrackEndAdvanced()) a.play(tracks[++at % 3]); a.preloadNext(tracks[++at % 3]); });
      a.setPreloadNextCallback([&] { a.preloadNext(tracks[++at % 3]); });
      a.setEqEnabled(true); CHECK(a.play(s1)); a.preloadNext(s2);
      const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(6);
      while (std::chrono::steady_clock::now() < end) {
          a.pollEvents(); sum += a.positionSec() + a.durationSec() + a.bitrateKbps(); a.copySamples(d.data(), (int)d.size()); for (float x : d) sum += x;
          switch (r() % 24) { case 0: case 1: case 2: a.clearNext(); break; case 3: case 4: case 5: case 6: a.preloadNext(tracks[r() % 3]); break; case 7: a.setEqGain((int)(r() % AudioManager::EQ_BANDS), (float)(r() % 20) - 10); break;
              case 8: a.seekBy(0.01); break; case 9: a.setSpeed(r() % 2 ? 1.0f : 1.25f); break; case 10: a.togglePause(); a.togglePause(); break; case 11: if (r() % 8 == 0) a.setDevice(nullptr); break; case 12: a.setRepeatOne(r() % 8 == 0); break; default: break; }
          std::this_thread::sleep_for(std::chrono::microseconds(300));
      }
      a.stop(); CHECK(std::isfinite(sum)); CHECK(ended > 20); std::printf("%d tracks came to their end\n", ended); }

    if (g_fail) { std::printf("audio_threads_test: %d FAILURE(S)\n", g_fail); return 1; }
    std::printf("audio_threads_test: ALL PASS\n"); return 0;
}
