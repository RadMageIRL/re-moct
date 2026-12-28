// audio_output_test - what leaves the REAL AudioManager for the sound device: the volume of a
// file, a CD and a radio stream, how the device is opened, and that nothing is lost on the way.
//
// AudioManager.cpp is compiled into this file, so that the calls to open and start a device
// pass through the hooks below. They imitate a device that takes exactly what it is asked for,
// one that takes it and converts (as exclusive devices do), and one that refuses. The target
// has miniaudio's null backend only: no sound device is opened in any build. The drive, the
// radio plugin and HTTP are defined here as well.
//
// HONEST LIMIT: the hooks answer as WASAPI and ALSA are documented to. A real device's
// timing, and what a sound server does with the samples afterwards, are not seen here.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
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
#include "audio_fixtures.h"
#include "private_temp.h"
#define private public            // the device and its callback are private, and they are the subject
#include "AudioManager.h"
#undef private

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %d  %s\n", __LINE__, #c); } } while (0)

// ── The imitated output device ────────────────────────────────────────────────
enum class Answer { Exact, Converts, RefusesExclusive, RefusesAll };
static struct Output {
    Answer answer = Answer::Exact;
    int exclusive = 0, shared = 0, starts = 0, refuse_start = 0;
    std::set<ma_device*> open;
    void clear(Answer a) { answer = a; exclusive = shared = starts = 0; }
} g_out;

static ma_result initConverting(ma_device* d, const ma_device_config* c, ma_device_descriptor* p, ma_device_descriptor* cap) {
    p->format = ma_format_s16; p->sampleRate = 48000;      // the format such a device really runs at
    return ma_device_init__null(d, c, p, cap);
}
static ma_context& converting() {
    static ma_context c; static bool made = false;
    if (!made) { const ma_backend b = ma_backend_null; made = ma_context_init(&b, 1, nullptr, &c) == MA_SUCCESS; c.callbacks.onDeviceInit = initConverting; }
    return c;
}
static ma_result hookInit(ma_context*, const ma_device_config* c, ma_device* d) {
    const bool ex = c->playback.shareMode == ma_share_mode_exclusive;
    ++(ex ? g_out.exclusive : g_out.shared);
    if (g_out.answer == Answer::RefusesAll) return MA_NO_DEVICE;
    if (ex && g_out.answer == Answer::RefusesExclusive) return MA_SHARE_MODE_NOT_SUPPORTED;
    const ma_result r = ma_device_init(ex && g_out.answer == Answer::Converts ? &converting() : nullptr, c, d);
    if (r == MA_SUCCESS) g_out.open.insert(d);
    return r;
}
static ma_result hookStart(ma_device* d) {
    // A device's own thread keeps the address it was opened with. One that was copied
    // somewhere else waits for ever at its first start: say so here instead of hanging.
    if (!g_out.open.count(d)) { std::printf("FAIL: a device is started at another address than it was opened at\n"); std::fflush(stdout); std::_Exit(1); }
    ++g_out.starts;
    if (g_out.refuse_start > 0) { --g_out.refuse_start; return MA_DEVICE_NOT_STARTED; }
    return ma_device_start(d);
}
static void hookUninit(ma_device* d) { g_out.open.erase(d); ma_device_uninit(d); }
#define ma_device_init   hookInit
#define ma_device_start  hookStart
#define ma_device_uninit hookUninit
#include "../src/AudioManager.cpp"
#undef ma_device_init
#undef ma_device_start
#undef ma_device_uninit

// ── The drive, the radio station, HTTP ────────────────────────────────────────
static constexpr int16_t LEVEL = 8192;                       // 0.25: room for a volume of 200%
// Left says the place on the disc, one more in every sector; right is the constant level.
static constexpr uint32_t DISC_SECTORS = 75 * 400;
struct Disc final : core::ICdDevice {
    bool readToc(core::CdToc& t) override {
        t.first = 1; t.last = 1; const uint32_t at[] = { 150, 150 + DISC_SECTORS };
        for (int i = 0; i < 2; ++i) { auto& e = t.entries[(size_t)i]; e.track = i ? 0xAA : 1; e.msf[0] = (uint8_t)(at[i] / 4500); e.msf[1] = (uint8_t)(at[i] % 4500 / 75); e.msf[2] = (uint8_t)(at[i] % 75); }
        return true;
    }
    bool lastSessionFirstTrack(uint8_t& o) override { o = 1; return true; }
    bool readRaw(uint32_t lba, uint32_t, bool, void* out, std::size_t size, std::size_t& got) override { auto* p = static_cast<int16_t*>(out); for (std::size_t i = 0; i < size / 2; i += 2) { p[i] = (int16_t)(lba + i / 1176 + 1); p[i + 1] = LEVEL; } got = size; return true; }
    void setSpeed(uint16_t) override {}
    bool mediaPresent() override { return true; }
    std::string model() override { return "IMITATION DRIVE"; }
};
struct Drives final : core::ICdIo { std::unique_ptr<core::ICdDevice> open(const std::string&) override { return std::make_unique<Disc>(); } };
struct NoHttp final : core::IHttp { core::HttpResponse fetch(const core::HttpRequest&) override { return {}; } };
// "silent" in the address: the station never answers, and open() comes back when it is given up.
static std::atomic<bool> g_cancel{ false }; static std::atomic<int> g_opened{ 0 }, g_waiting{ 0 };
static int32_t tune(void*, const char* url) {
    ++g_opened; if (std::string(url).find("silent") == std::string::npos) return 0;
    ++g_waiting; for (int i = 0; i < 8000 && !g_cancel; i += 5) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    --g_waiting; return 1;
}
static void config(void*, const char* k, const char* v) { if (std::string(k) == "cancel_open") g_cancel = v[0] == '1'; }
static uint32_t station(void*, float* d, uint32_t n) { std::fill(d, d + n * 2, LEVEL / 32768.0f); return n; }
namespace core {
ICdIo& cdio() { static Drives d; return d; }
IHttp& http() { static NoHttp h; return h; }
const char* pluginLoadName(PluginLoad) { return "test"; }
std::unique_ptr<LoadedPlugin> loadPlugin(const std::string&, PluginLoad* out, IPluginLoader*) {
    static RemoctPlugin p {}; static int self;
    p.abi_version = REMOCT_ABI_VERSION; p.struct_size = (uint32_t)sizeof p; p.name = "station";
    p.create = [](const RemoctHostServices*, void*) -> void* { return &self; }; p.destroy = [](void*) {};
    p.open = tune; p.read_frames = station; p.close = [](void*) {};
    p.set_paused = [](void*, int32_t) {}; p.is_buffering = [](void*) -> int32_t { return 0; };
    p.position_sec = [](void*) { return 0.0; }; p.set_config = config;
    if (out) *out = PluginLoad::Ok;
    return std::make_unique<LoadedPlugin>(nullptr, &p);
}
}

// ── Helpers ───────────────────────────────────────────────────────────────────
static void nap(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
static std::string wav(const std::string& p, uint32_t frames, const std::function<int16_t(uint32_t, int)>& f) {
    std::ofstream o(p, std::ios::binary); auto w = [&](uint32_t v, int n) { o.write((const char*)&v, n); };
    o << "RIFF"; w(36 + frames * 4, 4); o << "WAVEfmt "; w(16, 4); w(1, 2); w(2, 2); w(44100, 4); w(176400, 4); w(4, 2); w(16, 2); o << "data"; w(frames * 4, 4);
    for (uint32_t i = 0; i < frames; ++i) for (int c = 0; c < 2; ++c) w((uint16_t)f(i, c), 2);
    return p;
}
// The device's thread rests; the test asks for the samples in its place, through miniaudio's
// own playback path, so its volume and its conversion are in what comes out.
static void still(AudioManager& a) { ma_device_stop(&a.device_); }
static std::vector<float> pull(AudioManager& a, uint32_t frames) {
    std::vector<float> v((size_t)frames * 2);
    for (uint32_t i = 0; i < frames; i += 512) ma_device_handle_backend_data_callback(&a.device_, &v[(size_t)i * 2], nullptr, std::min(512u, frames - i));
    return v;
}
static float level(AudioManager& a) { return pull(a, 6144).back(); }   // miniaudio keeps the rest of a period: pass it by
static bool within(float x, float y, float by) { return std::fabs(x - y) <= by; }
static bool until(const std::function<bool()>& f, int ms = 8000) { for (int t = 0; t < ms; t += 5) { if (f()) return true; nap(5); } return f(); }
static bool radio(AudioManager& a) { a.play("http://station.invalid/live"); return until([&] { a.pollEvents(); return a.streamMode(); }); }

static void volumes(const char* what, AudioManager& a, const std::function<bool()>& begin) {
    a.setVolume(0.5f);                                       // the volume of the settings, there before the device is
    const bool on = begin(); CHECK(on); if (!on) return;
    still(a); CHECK(until([&] { return level(a) != 0.0f; }));
    if (!within(level(a), 0.125f, 1e-4f)) { ++g_fail; std::printf("FAIL %s: a volume set before the start gives %.4f, expected 0.125\n", what, level(a)); }
    for (float v : { 1.0f, 0.75f, 0.5f, 0.25f, 0.1f, 0.05f, 0.0f, 1.5f, 2.0f, 1.0f }) {
        a.setVolume(v); nap(30);
        const float got = level(a);
        if (!within(got, 0.25f * v, 1e-4f)) { ++g_fail; std::printf("FAIL %s at %3.0f%%: %.4f, expected %.4f\n", what, v * 100, got, 0.25f * v); }
    }
    a.toggleMute(); CHECK(level(a) == 0.0f); a.toggleMute(); CHECK(within(level(a), 0.25f, 1e-4f));
    a.setDevice(nullptr); still(a); a.setVolume(0.25f); nap(30);              // opened again on another output
    CHECK(until([&] { return within(level(a), 0.0625f, 1e-4f); }));
    a.setVolume(1.0f); a.stop();
}

static int16_t count(uint32_t i, int c) { const int16_t n = (int16_t)(i % 30000 + 1); return c ? (int16_t)-n : n; }
// Every sample is the number after the one before it, for the whole length.
static bool counts(const std::vector<float>& v, float volume = 1.0f) {
    int before = 0;
    for (size_t i = 0; i + 1 < v.size(); i += 2) {
        const float x = v[i] * 32768.0f / volume; const int n = (int)std::lround(x);
        if (std::fabs(x - n) > 0.01f || v[i + 1] != -v[i]) return false;
        if (before && n != before % 30000 + 1) { std::printf("     at %zu: %d after %d\n", i / 2, n, before); return false; }
        before = n;
    }
    return before != 0;
}

int main() {
    PrivateTemp tmp; std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::string dir = std::filesystem::temp_directory_path().string() + "/";
    const std::string flat = wav(dir + "flat.wav", 44100 * 20, [](uint32_t, int) { return LEVEL; });
    const std::string one = wav(dir + "one.wav", 30000 * 3, count), two = wav(dir + "two.wav", 30000 * 3, count);
    const std::string lossy = dir + "lossy.mp3"; { const auto b = fx::mp3(fx::sine(3, 44100, 2, 440), 44100, 2); std::ofstream(lossy, std::ios::binary).write((const char*)b.data(), (std::streamsize)b.size()); }

    // ── 1. One volume, applied once, whatever plays ──
    { AudioManager a; volumes("file", a, [&] { return a.play(flat); });
      volumes("CD", a, [&] { return a.openCD("F") && a.playCDTrack(1); });
      volumes("radio", a, [&] { return radio(a); }); }
    CHECK(g_out.open.empty());

    // ── 2. How the device is opened, and what is claimed about it ──
    struct Case { const char* name; Answer answer; bool asked; const std::string* file; int exclusive, shared; bool exact; };
    const Case cases[] = {
        { "not asked for",                   Answer::Exact,            false, &one,   0, 1, false },
        { "accepted as asked",               Answer::Exact,            true,  &one,   1, 0, true  },
        { "accepted, but converted",         Answer::Converts,         true,  &one,   1, 1, false },
        { "exclusive use refused",           Answer::RefusesExclusive, true,  &one,   1, 1, false },
        { "a lossy file is not tried",       Answer::Exact,            true,  &lossy, 0, 1, false },
    };
    for (const Case& c : cases) {
        AudioManager a; g_out.clear(c.answer); a.setBitPerfect(c.asked);
        const bool on = a.play(*c.file);
        g_out.shared -= g_out.shared > c.shared;              // the one-time warm-up, if this was the first device
        if (!on || g_out.exclusive != c.exclusive || g_out.shared != c.shared || a.bitPerfectActive() != c.exact) {
            ++g_fail; std::printf("FAIL %s: playing %d, exclusive %d, shared %d, exact %d\n", c.name, on, g_out.exclusive, g_out.shared, a.bitPerfectActive()); }
        CHECK(ma_device_get_state(&a.device_) == ma_device_state_started);
        const double p = a.positionSec(); nap(400); CHECK(a.positionSec() > p + 0.2);     // it runs by itself
        a.pause(); const double q = a.positionSec(); nap(150); CHECK(a.positionSec() == q); a.resume(); nap(300); CHECK(a.positionSec() > q + 0.1);
        a.seekTo(0.5); nap(100); CHECK(a.positionSec() >= 0.5 && a.positionSec() < 1.2);
        a.stop(); CHECK(g_out.open.empty());
    }
    { AudioManager a; g_out.clear(Answer::RefusesAll); a.setBitPerfect(true); CHECK(!a.play(one)); CHECK(a.state() == PlaybackState::Stopped); CHECK(!a.bitPerfectActive());
      g_out.clear(Answer::Exact); CHECK(a.play(one)); CHECK(a.bitPerfectActive()); a.stop(); }

    // ── 3. The claim ends with the device it was made for ──
    { AudioManager a; g_out.clear(Answer::Exact); a.setBitPerfect(true);
      CHECK(a.play(one) && a.bitPerfectActive()); CHECK(a.openCD("F") && a.playCDTrack(1)); CHECK(!a.bitPerfectActive());
      CHECK(a.play(one) && a.bitPerfectActive()); CHECK(radio(a)); CHECK(!a.bitPerfectActive());
      CHECK(a.play(one) && a.bitPerfectActive()); a.stop(); CHECK(!a.bitPerfectActive());
      for (int i = 0; i < 20; ++i) { CHECK(a.play(i % 2 ? one : lossy)); CHECK(a.bitPerfectActive() == (i % 2 == 1)); }
      a.stop(); CHECK(g_out.open.empty()); }

    // ── 4. Nothing is lost or changed: sample for sample, also across two files ──
    for (bool asked : { false, true }) for (float v : { 1.0f, 0.5f }) {
        AudioManager a; g_out.clear(Answer::Exact); a.setBitPerfect(asked); a.setVolume(v);
        CHECK(a.play(one) && a.preloadNext(two)); still(a);
        const auto s = pull(a, 30000 * 5);                   // over the seam: both files begin with 1 and end with 30000
        CHECK(counts(s, v)); a.stop();
    }
    { AudioManager a; a.setVolume(1.0f); CHECK(a.play(one)); still(a);         // the volume moves while it plays
      const auto x = pull(a, 8192); a.setVolume(0.5f); const auto y = pull(a, 8192); a.setVolume(1.0f); const auto z = pull(a, 16384);
      auto at = [](const std::vector<float>& w, size_t i, float vol) { return (int)std::lround(w[i * 2] * 32768.0f / vol); };
      const int first = at(x, 0, 1) - 1;                      // the count begins again after 30000
      CHECK(first >= 0 && at(y, 8191, 0.5f) == (first + 16383) % 30000 + 1 && at(z, 16383, 1) == (first + 32767) % 30000 + 1); a.stop(); }

    // ── 5. A jump on a CD is as long as it says, counted from what is heard ──
    { AudioManager a; a.setVolume(1.0f); g_out.clear(Answer::Exact); CHECK(a.openCD("F") && a.playCDTrack(1)); still(a);
      // Seconds from the start of the track of the next sample. What miniaudio kept of the period before is passed by.
      auto heard = [&] { pull(a, 1024); float x = 0; for (int i = 0; i < 4000 && x == 0; ++i) { x = pull(a, 64)[0]; if (x == 0) nap(1); } return (x * 32768.0 - 1) / 75.0; };
      auto ahead = [&] { until([&] { return a.cd_source_.ringAvailable() > CDSource::RING_SECTORS * 1176 / 2; }); };   // the reader is as far in front as it gets
      const double end = DISC_SECTORS / 75.0;
      for (double from : { 0.0, 3.0, 60.4, 199.9, 390.0 }) for (double by : { 5.0, -5.0, 1.0, -1.0, 2.5, 30.0, -30.0, 120.0, -120.0 }) {
          a.cd_source_.seekTo(from); heard(); ahead(); const double h = heard(), shown = a.cd_source_.positionSec();
          if (std::fabs(h - shown) > 0.1) { ++g_fail; std::printf("FAIL at %.1f s: shown %.2f, heard %.2f\n", from, shown, h); }
          ahead(); a.seekBy(by); double to = heard(); const double want = std::clamp(h + by, 0.0, end);
          if (to < 0 && want == end) to = a.cd_source_.positionSec();      // one sector is left there, less than heard() passes by
          if (std::fabs(to - want) > 0.12) { ++g_fail; std::printf("FAIL a jump of %+.1f s from %.2f lands at %.2f, expected %.2f\n", by, h, to, want); }
      }
      a.cd_source_.seekTo(100); double h = heard(); for (int i = 0; i < 10; ++i) { heard(); ahead(); a.seekBy(5); } double g = heard(); CHECK(within((float)(g - h), 50, 0.4f));   // ten in a row, and what is heard between them
      for (int i = 0; i < 10; ++i) { heard(); ahead(); a.seekBy(-5); } CHECK(within((float)(heard() - h), 0, 0.7f));                                          // and back again
      a.cd_source_.pause(true); g = a.cd_source_.positionSec(); nap(60); CHECK(a.cd_source_.positionSec() == g); a.seekBy(5); CHECK(within((float)(a.cd_source_.positionSec() - g), 5, 0.03f)); a.cd_source_.pause(false); CHECK(within((float)(heard() - g), 5, 0.12f));
      a.seekBy(-1000); CHECK(heard() < 0.1); a.seekBy(1000); CHECK(heard() > end - 1.1 || a.cd_source_.positionSec() > end - 1.1);
      a.stop(); }

    // ── 6. A station that does not answer holds nobody up ──
    { const char *silent = "http://silent.invalid/a", *good = "http://station.invalid/live";
      auto t0 = std::chrono::steady_clock::now(); auto quick = [&] { return std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(1500); };
      auto dead = [&](AudioManager& a) { g_opened = 0; a.takeStreamFailed(); a.takeStreamConnected(); a.play(silent); CHECK(until([] { return g_waiting == 1; })); t0 = std::chrono::steady_clock::now(); };
      auto calm = [&](AudioManager& a) { CHECK(until([&] { a.pollEvents(); return !a.streamConnecting(); })); CHECK(quick()); };
      { AudioManager a; dead(a); a.play(good); CHECK(until([&] { a.pollEvents(); return a.streamMode(); })); CHECK(quick());
        CHECK(!a.takeStreamFailed()); CHECK(a.takeStreamConnected()); CHECK(g_opened == 2);                    // and nothing is said about the one that was left
        dead(a); a.play("http://silent.invalid/b"); a.play(good); CHECK(until([&] { a.pollEvents(); return a.streamMode(); })); CHECK(quick() && g_opened == 2);   // the last one counts
        dead(a); a.stop(); calm(a); CHECK(!a.streamMode() && !a.takeStreamFailed() && a.state() == PlaybackState::Stopped && g_opened == 1); CHECK(g_out.open.empty());
        dead(a); a.play(good); a.play(one); calm(a); for (int i = 0; i < 20; ++i) { a.pollEvents(); nap(5); }                     // a file, while another station waits its turn
        CHECK(!a.streamMode() && a.state() == PlaybackState::Playing && g_opened == 1 && !a.takeStreamFailed());
        dead(a); a.play(silent); nap(100); CHECK(g_waiting == 1 && g_opened == 1);                                                // chosen twice: it goes on
        a.play(good); CHECK(until([&] { a.pollEvents(); return a.streamMode(); })); a.stop(); }
      { auto a = std::make_unique<AudioManager>(); dead(*a); a.reset(); CHECK(quick()); }                                          // the program ends
      { AudioManager a; dead(a); CHECK(a.openCD("F") && a.playCDTrack(1)); calm(a); CHECK(!a.streamMode() && !a.takeStreamFailed()); a.stop(); } }

    // ── 7. The device of a station: opened while the connection is made, kept for the next one ──
    { const char *silent = "http://silent.invalid/a", *good = "http://station.invalid/live";
      auto on = [&](AudioManager& a) { return until([&] { a.pollEvents(); return a.streamMode(); }); };
      { AudioManager a; std::atomic<int> woken{ 0 }; a.setWake([&] { ++woken; }); g_out.clear(Answer::Exact); g_opened = 0; a.play(silent); CHECK(until([] { return g_waiting == 1; })); a.pollEvents();
        CHECK(g_out.open.size() == 1 && g_out.shared == 1 && g_out.starts == 0 && !a.streamMode() && a.state() != PlaybackState::Playing);      // open, and nothing sounds
        for (int i = 0; i < 5; ++i) a.pollEvents();
        CHECK(g_out.shared == 1); a.setDevice(nullptr); CHECK(g_out.open.empty());                             // another output is chosen meanwhile
        a.play(good); CHECK(until([&] { return woken >= 1; })); CHECK(on(a)); CHECK(g_out.starts == 1 && g_out.open.size() == 1);
        const int opened = g_out.shared; a.setVolume(0.5f); a.play(good); CHECK(on(a)); CHECK(g_out.shared == opened && g_out.starts == 2);   // the next station: the same device
        still(a); CHECK(until([&] { return within(level(a), 0.125f, 1e-4f); })); a.setVolume(1.0f);
        a.play(one); CHECK(g_out.open.size() == 1 && g_out.shared == opened + 1); a.play(good); CHECK(on(a)); CHECK(g_out.shared == opened + 2);   // a file has its own
        a.play(silent); CHECK(until([] { return g_waiting == 1; })); a.pollEvents(); CHECK(ma_device_get_state(&a.device_) == ma_device_state_stopped);
        a.stop(); CHECK(g_out.open.empty()); CHECK(until([&] { a.pollEvents(); return !a.streamConnecting(); })); CHECK(g_out.open.empty()); a.setWake({}); }
      { AudioManager a; g_opened = 0; a.play(silent); CHECK(until([] { return g_waiting == 1; })); a.pollEvents(); g_cancel = true;                 // the station fails: the device goes
        CHECK(until([&] { a.pollEvents(); return a.takeStreamFailed(); })); CHECK(g_out.open.empty() && a.state() == PlaybackState::Stopped); }
      { AudioManager a; g_out.clear(Answer::RefusesAll); a.play(good); until([&] { a.pollEvents(); return !a.streamConnecting(); }); CHECK(!a.streamMode() && a.takeStreamFailed() && g_out.open.empty());   // no device at all
        g_out.clear(Answer::Exact); a.play(good); CHECK(on(a)); CHECK(a.openCD("F") && a.playCDTrack(1)); CHECK(g_out.open.size() == 1); a.play(good); CHECK(on(a)); CHECK(g_out.open.size() == 1);
        g_out.refuse_start = 1; a.play(good); CHECK(on(a)); CHECK(ma_device_get_state(&a.device_) == ma_device_state_started);                  // gone in the meantime: opened again
        a.stop(); } }

    CHECK(g_out.open.empty());
    if (g_fail) { std::printf("audio_output_test: %d FAILURE(S)\n", g_fail); return 1; }
    std::printf("audio_output_test: ALL PASS, %d starts of a device\n", g_out.starts); return 0;
}
