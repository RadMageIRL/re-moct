// cd_advance_test - one CD track after the other through the REAL AudioManager,
// with an imitation of a drive (core::cdio() is defined here): every track is
// heard to its end, and none is skipped at the change. The target is built with
// miniaudio's null backend only, so no sound device is opened anywhere.
//
// HONEST LIMIT: the imitation answers at once. Spin-up, read errors and a real
// device's callback timing stay a job for a disc in a drive.
#include "AudioManager.h"
#include "PortUtil.h"
#include "core/ICdIo.h"

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

static int g_fail = 0;
#define CHECK(cond) do { \
    if (!(cond)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

static constexpr int      TRACKS = 3;
static constexpr uint32_t LEN    = 150;          // two seconds a track

struct Device final : core::ICdDevice {
    static void msf(core::CdTocEntry& e, uint32_t f) {
        e.msf[0] = (uint8_t)(f / 4500); e.msf[1] = (uint8_t)((f % 4500) / 75); e.msf[2] = (uint8_t)(f % 75);
    }
    bool readToc(core::CdToc& t) override {
        t.first = 1; t.last = TRACKS;
        for (int i = 0; i <= TRACKS; ++i) {
            t.entries[(size_t)i].track = i < TRACKS ? (uint8_t)(i + 1) : (uint8_t)0xAA;
            msf(t.entries[(size_t)i], 150 + (uint32_t)i * LEN);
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
    bool mediaPresent() override { return true; }
    std::string model() override { return "IMITATION DRIVE"; }
};
struct Io final : core::ICdIo {
    std::unique_ptr<core::ICdDevice> open(const std::string&) override { return std::make_unique<Device>(); }
};
namespace core { ICdIo& cdio() { static Io io; return io; } }

int main() {
    AudioManager audio;
    if (!audio.openCD("F")) { std::printf("no playback device, not even the silent one: SKIP\n"); return 77; }

    struct Heard { int track; uint32_t ms; };
    std::vector<Heard> heard;
    uint32_t began = 0;
    const int LAPS = 3;                          // the skip came and went: more than one try
    audio.setTrackEndCallback([&] {              // what main.cpp does, without a playlist
        const int t = audio.cdCurrentTrack();
        heard.push_back({ t, port::tickMs() - began });
        if (heard.size() >= (size_t)(LAPS * TRACKS)) { audio.stop(); return; }
        // A drive takes its time before the next track begins, and all the while the
        // callback finds the old one over and says so again. Without this pause the
        // skip that this test is about came once in many runs.
        port::sleepMs(60);
        CHECK(audio.playCDTrack(t % TRACKS + 1));
        began = port::tickMs();
    });
    CHECK(audio.playCDTrack(1));
    began = port::tickMs();
    const uint32_t t0 = port::tickMs();
    while (heard.size() < (size_t)(LAPS * TRACKS) && port::tickMs() - t0 < 60000) {
        audio.pollEvents();
        port::sleepMs(5);
    }

    CHECK(heard.size() == (size_t)(LAPS * TRACKS));
    for (size_t i = 0; i < heard.size(); ++i) {
        std::printf("track %d, %u ms\n", heard[i].track, (unsigned)heard[i].ms);
        CHECK(heard[i].track == (int)(i % TRACKS) + 1);          // none left out, none twice
        // Two seconds long. The end used to come 1.3 s early (half the ring).
        CHECK(heard[i].ms >= 1900 && heard[i].ms < 4000);
    }
    if (g_fail == 0) { std::printf("cd_advance_test: ALL PASS\n"); return 0; }
    std::printf("cd_advance_test: %d FAILURE(S)\n", g_fail);
    return 1;
}
