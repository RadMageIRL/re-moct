// cd_rip_result_test - what a rip has written, and whether it may take the place of a CD
// track in the playlist: the REAL CDRipper with an imitation drive (core::ICdIo is injected).
// The bytes of each WAV are compared with the disc, sample by sample, with and without a
// drive offset, so the account that counts given-up sectors can not have moved anything.
//
// Nothing goes out: core::http() is defined here and refuses. HONEST LIMIT: an imitation
// answers at once and says so when it can not read; a scratched disc in a real drive does not.
#include "CDRipper.h"
#include "PortUtil.h"
#include "core/ICdIo.h"
#include "core/IHttp.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

static int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } } while (0)

static int g_requests = 0;
namespace core {
IHttp& http() {
    struct None final : IHttp { HttpResponse fetch(const HttpRequest&) override { ++g_requests; return {}; } };
    static None n; return n;
}
}

static constexpr uint32_t LEN = 300;                       // sectors a track
static constexpr int      TRACKS = 3;
static int16_t sampleAt(int64_t n, int ch) {               // the disc: every sample of its own
    if (n < 0 || n >= (int64_t)LEN * TRACKS * 588) return 0;
    return (int16_t)((n * 7919 + ch * 101) % 30011 - 15000);
}

struct Disc { int64_t bad = -1; int64_t shaky = -1; int reads = 0; int slow_ms = 0; };
struct Device final : core::ICdDevice {
    Disc& d; explicit Device(Disc& x) : d(x) {}
    bool readToc(core::CdToc&) override { return false; }
    bool lastSessionFirstTrack(uint8_t&) override { return false; }
    bool readRaw(uint32_t lba, uint32_t n, bool c2, void* out, std::size_t size, std::size_t& got) override {
        ++d.reads; if (d.slow_ms) port::sleepMs((uint32_t)d.slow_ms);
        if (d.bad >= 0 && lba <= d.bad && d.bad < (int64_t)lba + n) return false;
        const std::size_t ss = c2 ? 2646 : 2352;
        std::memset(out, 0, size); got = 0;
        for (uint32_t s = 0; s < n && got + ss <= size; ++s, got += ss) {
            auto* p = reinterpret_cast<int16_t*>(static_cast<uint8_t*>(out) + got);
            for (int i = 0; i < 588; ++i) for (int ch = 0; ch < 2; ++ch) p[2 * i + ch] = sampleAt((int64_t)(lba + s) * 588 + i, ch);
            if (d.shaky == (int64_t)lba + s) p[0] = (int16_t)d.reads;                       // never the same twice
        }
        return true;
    }
    void setSpeed(uint16_t) override {}
    bool mediaPresent() override { return true; }
    std::string model() override { return "IMITATION DRIVE"; }
};
struct Io final : core::ICdIo {
    Disc d;
    std::unique_ptr<core::ICdDevice> open(const std::string&) override { return std::make_unique<Device>(d); }
};

static std::vector<int16_t> pcm(const std::string& path) {
    std::ifstream f(std::filesystem::path(path), std::ios::binary);
    std::string all((std::istreambuf_iterator<char>(f)), {});
    const auto at = all.find("data");
    if (at == std::string::npos) return {};
    std::vector<int16_t> v((all.size() - at - 8) / 2);
    std::memcpy(v.data(), all.data() + at + 8, v.size() * 2);
    return v;
}
// Differences between the file of track `t` (1..) and the disc; sectors in [skip, skip+1) not looked at.
static long wrong(const std::string& path, int t, int offset, int64_t skip = -1) {
    const auto v = pcm(path);
    if (v.size() != (std::size_t)LEN * 1176) return -1;
    long bad = 0;
    for (int64_t i = 0; i < (int64_t)LEN * 588; ++i) {
        const int64_t n = (int64_t)(t - 1) * LEN * 588 + i + offset;
        if (skip >= 0 && n / 588 == skip) continue;
        bad += v[(std::size_t)(2 * i)] != sampleAt(n, 0) || v[(std::size_t)(2 * i + 1)] != sampleAt(n, 1);
    }
    return bad;
}

int main() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("remoct_cd_rip_" + std::to_string(port::tickMs()));
    std::vector<CDTrack> toc;
    for (int i = 0; i < TRACKS; ++i) { CDTrack t{}; t.number = i + 1; t.start_frame = 150 + (uint32_t)i * LEN; t.length_lba = LEN; t.duration_sec = LEN / 75; toc.push_back(t); }
    const MBRelease none;
    RipOptions wav; wav.formats = { RipFormat::Wav };

    Io io; CDRipper rip(&io);
    CDRipper::Disc from; from.drive = "F"; from.model = "IMITATION DRIVE"; from.leadout_frame = 150 + TRACKS * LEN;
    int run = 0;
    std::string said;
    auto go = [&](RipMode mode, const std::vector<int>& sel = {}, int cancel_after_ms = -1) {
        const std::string out = (dir / std::to_string(++run)).string();
        std::error_code ec; fs::create_directories(out, ec);
        if (!rip.start(from, toc, out, none, mode, wav, [&](const RipProgress& p) { if (p.state == RipState::Done) said = p.status_msg; }, sel)) return false;
        const uint32_t t0 = port::tickMs();
        while (rip.isActive() && port::tickMs() - t0 < 120000) {
            if (cancel_after_ms >= 0 && port::tickMs() - t0 > (uint32_t)cancel_after_ms) rip.cancel();
            port::sleepMs(5);
        }
        return !rip.isActive();
    };

    // The whole disc, every byte of it.
    CHECK(go(RipMode::Local));
    auto r = rip.ripped();
    CHECK(r.size() == 3);
    for (const auto& x : r) CHECK(x.clean && x.files.size() == 1 && wrong(x.files[0].path, x.track, 0) == 0);

    // A drive with an offset: the same samples, moved by exactly that.
    from.read_offset = 30;
    CHECK(go(RipMode::Local));
    r = rip.ripped(); CHECK(r.size() == 3);
    for (const auto& x : r) { CHECK(x.clean); const long w = wrong(x.files[0].path, x.track, 30); if (w) std::printf("track %d: %ld samples differ\n", x.track, w); CHECK(w == 0); }
    from.read_offset = 0;

    // A place on track 2 that can not be read: the file is there, and it is not clean.
    io.d.bad = LEN + 100;
    CHECK(go(RipMode::Local));
    r = rip.ripped(); CHECK(r.size() == 3);
    for (const auto& x : r) { CHECK(x.clean == (x.track != 2)); CHECK(wrong(x.files[0].path, x.track, 0, io.d.bad) == 0); }

    // Only the selected tracks are spoken of, and nothing of the rip before.
    CHECK(go(RipMode::Local, { 0, 2 }));
    r = rip.ripped(); CHECK(r.size() == 2 && r[0].track == 1 && r[1].track == 3 && r[0].clean && r[1].clean);
    io.d.bad = -1;

    // Read twice, with two results: not clean, though every sector was read.
    io.d.shaky = 2 * LEN + 50;
    CHECK(go(RipMode::LocalVerify));
    r = rip.ripped(); CHECK(r.size() == 3);
    for (const auto& x : r) CHECK(x.clean == (x.track != 3));
    CHECK(said.find("1 track read differently") != std::string::npos);
    io.d.shaky = -1;
    CHECK(go(RipMode::LocalVerify) && said.find("differently") == std::string::npos);      // and no false alarm
    for (const auto& x : rip.ripped()) CHECK(x.clean);

    // Refused, and the next one starts all the same.
    CHECK(!rip.start(from, toc, (dir / "refused").string(), none, RipMode::CUETools, wav, nullptr, { 1 }));
    CHECK(!rip.isActive());

    // Broken off: what was not finished is not clean.
    io.d.slow_ms = 15;
    CHECK(go(RipMode::Local, {}, 1200));
    for (const auto& x : rip.ripped()) if (x.clean) CHECK(wrong(x.files[0].path, x.track, 0) == 0);
    CHECK(rip.ripped().size() < 3 || !rip.ripped().back().clean);
    io.d.slow_ms = 0;
    CHECK(go(RipMode::Local, { 1 }) && rip.ripped().size() == 1 && rip.ripped()[0].clean);

    std::printf("cd_rip_result_test: %s (%d requests refused)\n", g_fail ? "FAILED" : "ALL PASS", g_requests);
    return g_fail ? 1 : 0;
}
