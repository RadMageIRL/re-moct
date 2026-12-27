// cd_rip_verify_test - rip mode [B], "read twice and compare": are the two reads really
// compared, and does the log say what happened? The REAL CDRipper and AudioManager with an
// imitation drive (core::cdio() is defined here) that keeps a cache like a real one, counts
// what it reads from the disc itself, and can fail in the ways a drive fails.
//
// Until 1.6.6 [B] compared two AccurateRip checksums that are not computed in this mode.
// Both were zero, and the log said "passes identical" whatever the drive had delivered.
//
// Nothing goes out (core::http() is defined here and refuses) and nothing is heard (the
// silent backend only). HONEST LIMIT: an imitation. What a scratched disc in a real drive
// does is not shown here, and neither is a drive with a cache of more than 4 MB.
#include "AudioManager.h"
#include "CDRipper.h"
#include "PortUtil.h"
#include "core/ICdIo.h"
#include "core/IHttp.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <string>
#include <vector>

static int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { ++g_fail; std::printf("FAIL %s:%d  [%s] %s\n", __FILE__, __LINE__, g_case, #cond); } } while (0)
static const char* g_case = "";

static int g_requests = 0;
namespace core {
IHttp& http() {
    struct None final : IHttp { HttpResponse fetch(const HttpRequest&) override { ++g_requests; return {}; } };
    static None n; return n;
}
}

// 1405 = 52 reads of 27 sectors and one of a single sector: that one has no second way to
// be read, so a track can also fail as a whole.
static constexpr uint32_t LEN = 1405;
static constexpr int      TRACKS = 3;
static constexpr int64_t  SECTORS = (int64_t)LEN * TRACKS;
static constexpr int64_t  SILENT = 200;                    // this sector of the disc is silence
static constexpr std::size_t CACHE = 4096 * 1024 / 2352;   // sectors a drive remembers

static int16_t sampleAt(int64_t n, int ch) {
    if (n < 0 || n >= SECTORS * 588 || n / 588 == SILENT) return 0;
    return (int16_t)((n * 7919 + ch * 101) % 30011 - 15000);
}

struct Disc {
    std::set<int64_t> bad;          // never readable
    int64_t bad_at_first = -1;      // not readable until it was asked for `bad_for` times
    int     bad_for = 0;
    int64_t bad_later = -1;         // readable only the first `good_for` times
    int     good_for = 1;
    int64_t shaky = -1;             // another answer each time the disc itself is read
    int64_t cut = -1;               // "yes", with fewer bytes than asked for
    bool    cut_alone = false;      // ... also when it is asked for on its own
    int     slow_ms = 0;
    std::string model = "IMITATION DRIVE";
    // what happened
    std::vector<int> from_disc = std::vector<int>((std::size_t)SECTORS, 0), asked = from_disc;
    std::deque<int64_t> cache;
    std::vector<int> stamp = from_disc;
};
static Disc g_disc;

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
    bool readRaw(uint32_t lba, uint32_t n, bool c2, void* out, std::size_t size, std::size_t& got) override {
        Disc& d = g_disc; got = 0;
        if (c2) return false;                                   // a drive without C2
        if (d.slow_ms) port::sleepMs((uint32_t)d.slow_ms);
        for (int64_t s = lba; s < (int64_t)lba + n; ++s) {
            if (s >= SECTORS) return false;
            const int nth = ++d.asked[(std::size_t)s];
            if (d.bad.count(s) || (s == d.bad_at_first && nth <= d.bad_for) || (s == d.bad_later && nth > d.good_for)) return false;
        }
        for (int64_t s = lba; s < (int64_t)lba + n && got + 2352 <= size; ++s) {
            if (s == d.cut && (n > 1 || d.cut_alone)) return true;
            bool cached = false;
            for (int64_t c : d.cache) if (c == s) { cached = true; break; }
            if (!cached) {
                ++d.from_disc[(std::size_t)s]; d.stamp[(std::size_t)s] = d.from_disc[(std::size_t)s];
                d.cache.push_back(s); if (d.cache.size() > CACHE) d.cache.pop_front();
            }
            auto* p = reinterpret_cast<int16_t*>(static_cast<uint8_t*>(out) + got);
            for (int i = 0; i < 588; ++i) for (int ch = 0; ch < 2; ++ch) p[2 * i + ch] = sampleAt(s * 588 + i, ch);
            if (s == d.shaky) p[0] = (int16_t)(100 + d.stamp[(std::size_t)s]);
            got += 2352;
        }
        return true;
    }
    void setSpeed(uint16_t) override {}
    bool mediaPresent() override { return true; }
    std::string model() override { return g_disc.model; }
};
struct Io final : core::ICdIo {
    std::unique_ptr<core::ICdDevice> open(const std::string&) override { return std::make_unique<Device>(); }
};
namespace core { ICdIo& cdio() { static Io io; return io; } }

namespace fs = std::filesystem;
static std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), {});
}
static bool has(const std::string& s, const std::string& what) { return s.find(what) != std::string::npos; }

// The CRC32 of track t (1..) as the disc has it, computed here and not by the program.
static std::string crcOf(int t, int offset) {
    uint32_t c = 0xFFFFFFFFu;
    for (int64_t i = 0; i < (int64_t)LEN * 588; ++i)
        for (int ch = 0; ch < 2; ++ch) {
            const uint16_t v = (uint16_t)sampleAt((int64_t)(t - 1) * LEN * 588 + i + offset, ch);
            for (int b = 0; b < 2; ++b) {
                c ^= (v >> (8 * b)) & 0xFF;
                for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            }
        }
    char s[9]; std::snprintf(s, sizeof s, "%08x", c ^ 0xFFFFFFFFu); return s;
}
// Samples of the file that are not those of the disc; `silent`: one sector expected as silence.
static long wrong(const fs::path& path, int t, int offset, int64_t silent = -1) {
    const std::string all = slurp(path);
    const auto at = all.find("data");
    if (at == std::string::npos || all.size() - at - 8 != (std::size_t)LEN * 2352) return -1;
    std::vector<int16_t> v((std::size_t)LEN * 1176);
    std::memcpy(v.data(), all.data() + at + 8, v.size() * 2);
    long bad = 0;
    for (int64_t i = 0; i < (int64_t)LEN * 588; ++i) {
        const int64_t n = (int64_t)(t - 1) * LEN * 588 + i + offset;
        const bool z = silent >= 0 && n / 588 == silent;
        bad += v[(std::size_t)(2 * i)] != (z ? 0 : sampleAt(n, 0)) || v[(std::size_t)(2 * i + 1)] != (z ? 0 : sampleAt(n, 1));
    }
    return bad;
}

int main() {
    const fs::path dir = fs::temp_directory_path() / ("remoct_cd_verify_" + std::to_string(port::tickMs()));
    const MBRelease none;
    RipOptions wav; wav.formats = { RipFormat::Wav };
    AudioManager audio;
    CDRipper rip;
    int run = 0;

    struct Result { bool ran = false; std::string said, log, seen; fs::path dir; };
    // `break_off`: cancel in the middle of the second read of the first track.
    auto go = [&](const Disc& d, RipMode mode, bool break_off = false) {
        Result r; g_disc = d;
        r.dir = dir / std::to_string(++run);
        std::error_code ec; fs::create_directories(r.dir, ec);
        if (!audio.openCD("F")) { std::printf("no drive, not even the imitation\n"); return r; }
        g_disc.cache.clear(); g_disc.from_disc.assign((std::size_t)SECTORS, 0); g_disc.asked = g_disc.from_disc;
        std::atomic<int> rounds { 0 }; int last = 0;
        CDRipper::Disc from;
        from.drive = audio.cdSource().driveLetter(); from.model = audio.cdSource().driveModel();
        from.read_offset = audio.cdSource().driveOffset(); from.leadout_frame = audio.cdSource().fullLeadoutFrame();
        if (!rip.start(from, audio.cdTracks(), r.dir.string(), none, mode, wav, [&](const RipProgress& p) {
                if (p.state == RipState::Done) r.said = p.status_msg; else r.seen += p.status_msg + "\n";
                if (p.pct < last) ++rounds;
                last = p.pct;
            })) return r;
        const uint32_t t0 = port::tickMs();
        while (rip.isActive() && port::tickMs() - t0 < 120000) {
            if (break_off && rounds.load() >= 1) { rip.cancel(); break; }
            port::sleepMs(2);
        }
        r.ran = !rip.isActive();
        for (const auto& e : fs::directory_iterator(r.dir / "logs", ec)) r.log += slurp(e.path());
        audio.closeCD();
        return r;
    };
    auto file = [](const Result& r, int t) { return r.dir / ("0" + std::to_string(t) + ".wav"); };
    auto line = [](const Result& r, int t) {               // the verdict of one track
        const auto a = r.log.find("Track " + std::to_string(t) + " determinism: ");
        return a == std::string::npos ? std::string() : r.log.substr(a, r.log.find('\n', a) - a);
    };
    auto leftovers = [](const Result& r) {
        std::error_code ec;
        for (const auto& e : fs::recursive_directory_iterator(r.dir, ec)) if (has(e.path().filename().string(), ".det")) return true;
        return false;
    };

    g_case = "two equal reads";
    {
        const auto r = go({}, RipMode::LocalVerify);
        CHECK(r.ran);
        for (int t = 1; t <= TRACKS; ++t) {
            const std::string c = crcOf(t, 0);
            CHECK(has(line(r, t), "OK (passes identical) (audio CRC32: pass1 " + c + "  pass2 " + c + ")"));
            CHECK(wrong(file(r, t), t, 0) == 0);
        }
        // Read from the disc twice, every sector: not once from the disc and once from the
        // memory of the drive.
        bool twice = true;
        for (int n : g_disc.from_disc) twice &= n >= 2;
        CHECK(twice);
        CHECK(has(r.log, "Two reads: 3 the same, 0 different, 0 not verified / 3 total"));
        CHECK(has(r.said, "Rip complete!  Read twice, the same: 3 / 3 tracks"));
        CHECK(has(r.seen, "Track 2 ripped, both reads the same"));
        CHECK(!leftovers(r));
    }
    g_case = "two different reads";
    {
        Disc d; d.shaky = 2 * LEN + 50;                      // on track 3
        const auto r = go(d, RipMode::LocalVerify);
        CHECK(r.ran);
        CHECK(has(line(r, 1), "OK (passes identical)") && has(line(r, 2), "OK (passes identical)"));
        CHECK(has(line(r, 3), "FAIL (passes differ -- bad rip)") && !has(line(r, 3), "silence"));
        const auto a = line(r, 3).find("pass1 "), b = line(r, 3).find("pass2 ");
        CHECK(a != std::string::npos && b != std::string::npos && line(r, 3).substr(a + 6, 8) != line(r, 3).substr(b + 6, 8));
        CHECK(has(r.log, "Two reads: 2 the same, 1 different, 0 not verified / 3 total"));
        CHECK(has(r.said, "Rip complete, but 1 track read differently the second time, see the log"));
        CHECK(has(r.seen, "Track 3 ripped, THE TWO READS DIFFER"));
        CHECK(wrong(file(r, 3), 3, 0) == 1 && !leftovers(r));  // the first read is kept
    }
    g_case = "the same place unreadable in both reads";
    {
        Disc d; d.bad = { LEN + 100, LEN + 700 };            // on track 2: silence both times, so equal
        const auto r = go(d, RipMode::LocalVerify);
        CHECK(r.ran);
        CHECK(has(line(r, 2), "NOT VERIFIED (some audio could not be read)"));
        CHECK(has(line(r, 2), "(sectors replaced by silence: pass1 2  pass2 2)"));
        CHECK(has(line(r, 1), "OK (passes identical)") && has(line(r, 3), "OK (passes identical)"));
        CHECK(has(r.log, "Two reads: 2 the same, 0 different, 1 not verified / 3 total"));
        CHECK(has(r.said, "Rip complete, but 1 track not verified, see the log"));
        CHECK(has(r.seen, "Track 2 ripped, NOT verified"));
    }
    g_case = "unreadable in the first read only";
    {
        // Asked for in a block twice and alone once before it is given up on; the block
        // before the second pass is the fourth.
        Disc d; d.bad_at_first = LEN + 100; d.bad_for = 3;
        const auto r = go(d, RipMode::LocalVerify);
        CHECK(has(line(r, 2), "FAIL (passes differ -- bad rip)") && has(line(r, 2), "pass1 1  pass2 0"));
        CHECK(wrong(file(r, 2), 2, 0, LEN + 100) == 0);
        // In a silent place of the disc the checksums are equal, and it is still not verified.
        Disc q; q.bad_at_first = SILENT; q.bad_for = 3;
        const auto s = go(q, RipMode::LocalVerify);
        CHECK(has(line(s, 1), "NOT VERIFIED (some audio could not be read)") && has(line(s, 1), "pass1 1  pass2 0"));
    }
    g_case = "unreadable in the second read only";
    {
        Disc d; d.bad_later = LEN + 100;
        const auto r = go(d, RipMode::LocalVerify);
        CHECK(has(line(r, 2), "FAIL (passes differ -- bad rip)") && has(line(r, 2), "pass1 0  pass2 1"));
        CHECK(wrong(file(r, 2), 2, 0) == 0);
    }
    g_case = "less delivered than asked for";
    {
        // In a block only: read again on its own, and right.
        Disc d; d.cut = LEN + 40;
        auto r = go(d, RipMode::LocalVerify);
        CHECK(has(line(r, 2), "OK (passes identical)") && wrong(file(r, 2), 2, 0) == 0);
        // Always: no read of that sector, and silence in the file instead of old sound.
        d.cut_alone = true;
        r = go(d, RipMode::LocalVerify);
        CHECK(has(line(r, 2), "NOT VERIFIED (some audio could not be read)") && has(line(r, 2), "pass1 1  pass2 1"));
        CHECK(wrong(file(r, 2), 2, 0, LEN + 40) == 0);
    }
    g_case = "a read that does not come to its end";
    {
        Disc d; d.bad = { 2 * LEN - 1 };                     // the last sector of track 2
        auto r = go(d, RipMode::LocalVerify);
        std::error_code ec;
        CHECK(has(line(r, 2), "NOT VERIFIED (pass 1 did not finish, the track was not saved)") && !has(line(r, 2), "CRC32"));
        CHECK(!fs::exists(file(r, 2), ec) && fs::exists(file(r, 1), ec) && fs::exists(file(r, 3), ec));
        CHECK(has(r.said, "1 track not verified") && has(r.seen, "Track 2 NOT saved"));
        // Only when it is read again. The reads that empty the drive's memory before the
        // second pass of track 1 touch this sector too, so its first pass is the second time.
        Disc q; q.bad_later = 2 * LEN - 1; q.good_for = 2;
        r = go(q, RipMode::LocalVerify);
        CHECK(has(line(r, 2), "NOT VERIFIED (pass 2 did not finish)") && !has(line(r, 2), "CRC32"));
        CHECK(wrong(file(r, 2), 2, 0) == 0 && has(r.log, "Two reads: 2 the same, 0 different, 1 not verified / 3 total"));
    }
    g_case = "a drive with an offset";
    {
        Disc d; d.model = "- 40X CD-ROM";                    // +12 samples in the table
        auto r = go(d, RipMode::LocalVerify);
        CHECK(has(r.log, "offset +12"));
        for (int t = 1; t <= TRACKS; ++t) CHECK(has(line(r, t), "pass1 " + crcOf(t, 12)) && wrong(file(r, t), t, 12) == 0);
        // The 12 samples after the end of track 1 lie in the first sector of track 2.
        d.bad = { LEN };
        r = go(d, RipMode::LocalVerify);
        CHECK(has(line(r, 1), "NOT VERIFIED (some audio could not be read)") && has(line(r, 1), "pass1 1  pass2 1"));
        CHECK(wrong(file(r, 1), 1, 12, LEN) == 0);
    }
    g_case = "cancelled";
    {
        Disc d; d.slow_ms = 4;
        const auto r = go(d, RipMode::LocalVerify, true);
        CHECK(r.ran && !has(r.log, "passes identical") && has(line(r, 1), "NOT VERIFIED (cancelled)"));
        CHECK(!leftovers(r) && r.said.empty());
    }
    g_case = "the mode without a check";
    {
        const auto r = go({}, RipMode::Local);
        CHECK(r.ran && !has(r.log, "determinism: ") && !has(r.log, "Two reads") && has(r.said, "Rip complete!  AR: 0v2 + 0v1 / 3 tracks"));
        for (int t = 1; t <= TRACKS; ++t) CHECK(wrong(file(r, t), t, 0) == 0);
    }

    CHECK(g_requests == 0);
    std::printf("cd_rip_verify_test: %s, %d rips\n", g_fail ? "FAILED" : "ALL PASS", run);
    return g_fail ? 1 : 0;
}
