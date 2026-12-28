// cd_bpm_test - the BPM of a CD, in the REAL AudioManager: once for each 20 seconds of a track
// that were heard, never one of the track or position before, and none left for a file.
//
// AudioManager.cpp is compiled into this file, because the window and the callback are private.
// The device is miniaudio's null one and rests: the test asks for the samples in its place, so
// nothing here depends on the clock. The disc clicks at 100 BPM (track 1) and at 140 (track 2).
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
#include "private_temp.h"
#define private public            // the window, the callback and the source's ring are the subject
#include "AudioManager.h"
#undef private
#include "../src/AudioManager.cpp"

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %d  %s\n", __LINE__, #c); } } while (0)

// ── The disc: two tracks of three minutes ─────────────────────────────────────
static int16_t click(uint64_t frame, uint32_t beat) {
    const uint32_t at = (uint32_t)(frame % beat);
    return at < 2205 ? (int16_t)(at & 32 ? 12000 : -12000) : (int16_t)0;
}
static constexpr uint32_t BPM100 = 26460, BPM140 = 18900, TRACK = 75 * 180;   // frames of audio in a beat; sectors
struct Disc final : core::ICdDevice {
    bool readToc(core::CdToc& t) override {
        t.first = 1; t.last = 2;
        for (uint32_t i = 0; i < 3; ++i) { auto& e = t.entries[i]; const uint32_t at = 150 + i * TRACK; e.track = i == 2 ? (uint8_t)0xAA : (uint8_t)(i + 1); e.msf[0] = (uint8_t)(at / 4500); e.msf[1] = (uint8_t)(at % 4500 / 75); e.msf[2] = (uint8_t)(at % 75); }
        return true;
    }
    bool lastSessionFirstTrack(uint8_t& o) override { o = 1; return true; }
    bool readRaw(uint32_t lba, uint32_t, bool, void* out, std::size_t size, std::size_t& got) override {
        auto* p = static_cast<int16_t*>(out);
        for (std::size_t i = 0; i < size / 4; ++i) p[i * 2] = p[i * 2 + 1] = click((uint64_t)lba * 588 + i, lba < TRACK ? BPM100 : BPM140);
        got = size; return true;
    }
    void setSpeed(uint16_t) override {}
    bool mediaPresent() override { return true; }
    std::string model() override { return "IMITATION DRIVE"; }
};
struct Drives final : core::ICdIo { std::unique_ptr<core::ICdDevice> open(const std::string&) override { return std::make_unique<Disc>(); } };
struct NoHttp final : core::IHttp { core::HttpResponse fetch(const core::HttpRequest&) override { return {}; } };
namespace core {
ICdIo& cdio() { static Drives d; return d; }
IHttp& http() { static NoHttp h; return h; }
const char* pluginLoadName(PluginLoad) { return "test"; }
std::unique_ptr<LoadedPlugin> loadPlugin(const std::string&, PluginLoad* out, IPluginLoader*) { if (out) *out = PluginLoad::ModuleLoadFailed; return nullptr; }
}

// ── Helpers ───────────────────────────────────────────────────────────────────
static void still(AudioManager& a) { ma_device_stop(&a.device_); }
// The device's part: blocks of 512, each only when the reader has delivered it.
static void hear(AudioManager& a, uint32_t frames) {
    static float out[1024];
    for (uint32_t done = 0; done < frames; done += 512) {
        for (int i = 0; i < 4000 && a.cd_source_.ringAvailable() < 1024 && !a.cd_source_.paused(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        a.onDataCallback(out, 512);
    }
}
static constexpr uint32_t WINDOW = 44100 * 20, BLOCK = 512;
// An analysis that is under way ends and leaves its result.
static void settle(AudioManager& a) { if (a.bpm_thread_.joinable()) a.bpm_thread_.join(); }
static bool heard(AudioManager& a, int want) { hear(a, WINDOW + BLOCK); a.pollEvents(); settle(a); return a.currentBpm() == want; }
static std::string wav(const std::string& p, uint32_t beat) {
    std::ofstream o(p, std::ios::binary); auto w = [&](uint32_t v, int n) { o.write((const char*)&v, n); }; const uint32_t frames = 44100 * 25;
    o << "RIFF"; w(36 + frames * 4, 4); o << "WAVEfmt "; w(16, 4); w(1, 2); w(2, 2); w(44100, 4); w(176400, 4); w(4, 2); w(16, 2); o << "data"; w(frames * 4, 4);
    for (uint32_t i = 0; i < frames; ++i) for (int c = 0; c < 2; ++c) w((uint16_t)click(i, beat), 2);
    return p;
}

int main() {
    PrivateTemp tmp; std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::string file = wav(std::filesystem::temp_directory_path().string() + "/file.wav", BPM140);
    AudioManager a; CHECK(a.openCD("F")); still(a); CHECK(a.playCDTrack(1));

    // ── 1. After 20 seconds, not before ──
    hear(a, WINDOW - 4 * BLOCK); a.pollEvents(); settle(a); CHECK(a.currentBpm() == 0);
    hear(a, 6 * BLOCK); a.pollEvents(); settle(a); CHECK(a.currentBpm() == 100);

    // ── 2. Analysed once: a second analysis would write over the mark ──
    a.live_bpm_.store(7);
    for (int i = 0; i < 200; ++i) { hear(a, BLOCK); a.pollEvents(); settle(a); if (a.currentBpm() != 7) { CHECK(!"the same window was analysed again"); break; } }
    a.live_bpm_.store(100);
    a.cd_source_.pause(true); hear(a, 40 * BLOCK); a.pollEvents(); settle(a); CHECK(a.currentBpm() == 100);
    a.cd_source_.pause(false); hear(a, 40 * BLOCK); a.pollEvents(); settle(a); CHECK(a.currentBpm() == 100);

    // ── 3. A track change and a seek: nothing of before, and a new value 20 seconds later ──
    struct { const char* name; std::function<void()> act; int then; } acts[] = {
        { "next track",     [&] { CHECK(a.playCDTrack(2)); }, 140 },
        { "seek forward",   [&] { a.seekBy(30); },            140 },
        { "seek back",      [&] { a.seekBy(-15); },           140 },
        { "track before",   [&] { CHECK(a.playCDTrack(1)); }, 100 },
    };
    // `polled`: the full window was analysed before. Otherwise it had just become full.
    for (const bool polled : { true, false }) for (auto& t : acts) {
        if (polled) { hear(a, 4 * BLOCK); a.pollEvents(); settle(a); }
        t.act();
        a.pollEvents(); hear(a, BLOCK); settle(a);           // the interface is first, the device after it, the analysis last
        a.pollEvents(); settle(a);
        if (a.currentBpm() != 0) { ++g_fail; std::printf("FAIL %s (%s): %d is left\n", t.name, polled ? "analysed" : "just full", a.currentBpm()); }
        hear(a, WINDOW / 2); a.pollEvents(); settle(a); CHECK(a.currentBpm() == 0);
        if (polled) { if (!heard(a, t.then)) { ++g_fail; std::printf("FAIL %s: %d, expected %d\n", t.name, a.currentBpm(), t.then); } }
        else hear(a, WINDOW);                                // full again, and not yet looked at
    }

    // ── 4. Two changes at once, and a seek in the middle of a window ──
    CHECK(a.playCDTrack(2)); CHECK(a.playCDTrack(1)); a.pollEvents(); hear(a, BLOCK); CHECK(heard(a, 100));
    hear(a, WINDOW / 2); a.seekBy(20); hear(a, WINDOW - 4 * BLOCK); a.pollEvents(); settle(a); CHECK(a.currentBpm() == 0);
    hear(a, 6 * BLOCK); a.pollEvents(); settle(a); CHECK(a.currentBpm() == 100);

    // ── 5. A file after the CD has its own BPM ──
    for (const bool polled : { true, false }) {
        CHECK(a.openCD("F")); still(a); CHECK(a.playCDTrack(1)); hear(a, WINDOW + BLOCK); if (polled) { a.pollEvents(); hear(a, BLOCK); }
        CHECK(a.play(file)); still(a); settle(a); a.pollEvents(); settle(a);
        if (a.currentBpm() != 140) { ++g_fail; std::printf("FAIL a file after a CD (%s): %d, expected 140\n", polled ? "analysed" : "just full", a.currentBpm()); }
    }
    CHECK(a.openCD("F")); still(a); CHECK(a.playCDTrack(2)); hear(a, BLOCK); a.pollEvents(); CHECK(a.currentBpm() == 0); CHECK(heard(a, 140));
    a.stop();
    if (g_fail) { std::printf("cd_bpm_test: %d FAILURE(S)\n", g_fail); return 1; }
    std::printf("cd_bpm_test: ALL PASS\n"); return 0;
}
