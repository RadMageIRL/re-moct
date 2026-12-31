// cd_rip_verify_test - rip mode [B], "read twice and compare": are the two reads really
// compared, and does the log say what happened? The REAL CDRipper and AudioManager with an
// imitation drive (core::cdio() is defined here) that keeps a cache like a real one, counts
// what it reads from the disc itself, and can fail in the ways a drive fails.
//
// Until 1.6.6 [B] compared two AccurateRip checksums that are not computed in this mode.
// Both were zero, and the log said "passes identical" whatever the drive had delivered.
//
// And in every mode: what is said at the end of a rip is what became of it. Silence put in
// for sectors that could not be read, a track that was not saved, a disc that was taken
// out: named on the screen, in the log and in disc.json, and never beside "complete".
//
// Nothing goes out (core::http() is defined here and refuses) and nothing is heard (the
// silent backend only). HONEST LIMIT: an imitation. What a scratched disc in a real drive
// does is not shown here, and neither is a drive with a cache of more than 4 MB.
#include "AudioManager.h"
#include "CDRipper.h"
#include "PortUtil.h"
#include "private_temp.h"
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
#include "json.hpp"

static int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { ++g_fail; std::printf("FAIL %s:%d  [%s] %s\n", __FILE__, __LINE__, g_case, #cond); } } while (0)
static const char* g_case = "";

static int g_requests = 0;
static std::string g_accuraterip;                          // the answer of that database; empty = no answer
static bool g_ctdb = false;                                // the CUETools database says yes
namespace core {
IHttp& http() {
    struct None final : IHttp { HttpResponse fetch(const HttpRequest& q) override {
        ++g_requests; HttpResponse r;
        if (!g_accuraterip.empty() && q.url.find("/dbar-") != std::string::npos) { r.ok = true; r.status = 200; r.body = g_accuraterip; }
        if (g_ctdb && q.url.find("cuetools") != std::string::npos) { r.ok = true; r.status = 200; r.body = "<x status=\"ok\"/>"; }
        return r;
    } };
    static None n; return n;
}
}

// 1405 = 52 reads of 27 sectors and one of a single sector, which has a way of its own to
// be given up on.
static constexpr uint32_t LEN = 1405;
static constexpr int      TRACKS = 3;
static constexpr int64_t  SECTORS = (int64_t)LEN * TRACKS;
static constexpr int64_t  ALL = SECTORS + 1000;             // with room for a hidden track
static constexpr int64_t  SILENT = 200;                    // this sector of the disc is silence
static constexpr std::size_t CACHE = 4096 * 1024 / 2352;   // sectors a drive remembers

static int64_t audioEnd();                                  // the first sector behind the last track
static int16_t sampleAt(int64_t n, int ch) {
    if (n < 0 || n >= audioEnd() * 588 || n / 588 == SILENT) return 0;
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
    int     quiet = 0;              // this track is digital silence
    int     pregap = 0;             // sectors in front of track 1
    int64_t out_at = -1;            // when this sector is asked for, the disc is gone
    bool    gone = false;
    std::string model = "IMITATION DRIVE";
    // what happened
    std::vector<int> from_disc = std::vector<int>((std::size_t)ALL, 0), asked = from_disc;
    std::deque<int64_t> cache;
    std::vector<int> stamp = from_disc;
};
static Disc g_disc;
static int64_t audioEnd() { return SECTORS + g_disc.pregap; }

struct Device final : core::ICdDevice {
    static void msf(core::CdTocEntry& e, uint32_t f) {
        e.msf[0] = (uint8_t)(f / 4500); e.msf[1] = (uint8_t)((f % 4500) / 75); e.msf[2] = (uint8_t)(f % 75);
    }
    bool readToc(core::CdToc& t) override {
        t.first = 1; t.last = TRACKS;
        for (int i = 0; i <= TRACKS; ++i) {
            t.entries[(size_t)i].track = i < TRACKS ? (uint8_t)(i + 1) : (uint8_t)0xAA;
            msf(t.entries[(size_t)i], 150 + (uint32_t)g_disc.pregap + (uint32_t)i * LEN);
        }
        return true;
    }
    bool lastSessionFirstTrack(uint8_t& out) override { out = 1; return true; }
    bool readRaw(uint32_t lba, uint32_t n, bool c2, void* out, std::size_t size, std::size_t& got) override {
        Disc& d = g_disc; got = 0;
        if (c2) return false;                                   // a drive without C2
        if (d.slow_ms) port::sleepMs((uint32_t)d.slow_ms);
        for (int64_t s = lba; s < (int64_t)lba + n; ++s) {
            if (s >= SECTORS + d.pregap) return false;
            if (s == d.out_at) d.gone = true;
            if (d.gone) return false;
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
            for (int i = 0; i < 588; ++i) for (int ch = 0; ch < 2; ++ch) p[2 * i + ch] = d.quiet && s / LEN == d.quiet - 1 ? 0 : sampleAt(s * 588 + i, ch);
            if (s == d.shaky) p[0] = (int16_t)(100 + d.stamp[(std::size_t)s]);
            got += 2352;
        }
        return true;
    }
    void setSpeed(uint16_t) override {}
    bool mediaPresent() override { return !g_disc.gone; }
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

static CDRipper::Disc discIn(AudioManager& audio) {
    const CDSource& c = audio.cdSource();
    CDRipper::Disc d;
    d.drive = c.driveLetter(); d.model = c.driveModel(); d.read_offset = c.driveOffset(); d.leadout_frame = c.fullLeadoutFrame();
    return d;
}

int main() {
    PrivateTemp own;
    const fs::path dir = fs::temp_directory_path() / ("remoct_cd_verify_" + std::to_string(port::tickMs()));
    const MBRelease none;
    RipOptions wav; wav.formats = { RipFormat::Wav };
    AudioManager audio;
    CDRipper rip;
    int run = 0;

    struct Result { bool ran = false, problem = false; RipState end = RipState::Idle; std::string said, log, seen; fs::path dir; nlohmann::json disc; };
    std::string in_the_way;                                  // a folder with the name of a file
    bool hidden = false;
    // `break_off`: cancel in the middle of the second read of the first track.
    auto go = [&](const Disc& d, RipMode mode, bool break_off = false) {
        Result r; g_disc = d;
        r.dir = dir / std::to_string(++run);
        std::error_code ec; fs::create_directories(r.dir, ec);
        if (!in_the_way.empty()) fs::create_directories(r.dir / in_the_way, ec);
        if (!audio.openCD("F")) { std::printf("no drive, not even the imitation\n"); return r; }
        g_disc.cache.clear(); g_disc.from_disc.assign((std::size_t)ALL, 0); g_disc.asked = g_disc.from_disc;
        std::atomic<int> rounds { 0 }; int last = 0;
        if (!rip.start(discIn(audio), audio.cdTracks(), r.dir.string(), none, mode, wav, [&](const RipProgress& p) {
                if (p.state == RipState::Done || p.state == RipState::Error) { r.said = p.status_msg; r.problem = p.problem; r.end = p.state; }
                else r.seen += p.status_msg + "\n";
                if (p.pct < last) ++rounds;
                last = p.pct;
            }, {}, hidden)) return r;
        const uint32_t t0 = port::tickMs();
        while (rip.isActive() && port::tickMs() - t0 < 120000) {
            if (break_off && rounds.load() >= 1) { rip.cancel(); break; }
            port::sleepMs(2);
        }
        r.ran = !rip.isActive();
        for (const auto& e : fs::directory_iterator(r.dir / "logs", ec)) r.log += slurp(e.path());
        r.disc = nlohmann::json::parse(slurp(r.dir / "disc.json"), nullptr, false);
        audio.closeCD();
        return r;
    };
    auto silent = [](const Result& r, int t) {             // what disc.json says of a track: -1 = not saved
        if (!r.disc.contains("extraction")) return -2;
        for (const auto& e : r.disc["extraction"]["tracks"])
            if (e["n"] == t) return e["saved"] == true ? e["sectors_silent"].get<int>() : -1;
        return -3;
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
        for (int64_t s = 0; s < SECTORS; ++s) twice &= g_disc.from_disc[(std::size_t)s] >= 2;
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
        CHECK(has(r.said, "Rip finished with gaps: 1 of 3 tracks, 2 unreadable sectors, silence instead, see the log") && r.problem);
        CHECK(has(r.seen, "Track 2 ripped, NOT verified"));
        CHECK(silent(r, 1) == 0 && silent(r, 2) == 2 && silent(r, 3) == 0);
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
    g_case = "the last sector of a track, a read of its own";
    {
        // Silence like any other. Until 1.6.10 the whole track was given up for it.
        Disc d; d.bad = { 2 * LEN - 1 };
        auto r = go(d, RipMode::LocalVerify);
        CHECK(has(line(r, 2), "NOT VERIFIED (some audio could not be read)") && has(line(r, 2), "pass1 1  pass2 1"));
        CHECK(wrong(file(r, 2), 2, 0, 2 * LEN - 1) == 0 && silent(r, 2) == 1);
        CHECK(has(r.said, "Rip finished with gaps: 1 of 3 tracks, 1 unreadable sector, silence instead"));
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
    g_case = "an offset beyond the end of the disc";
    {
        // The last track ends one sector behind the disc and the first one may begin before it.
        // Silence is right there: no gap, and nothing to warn of.
        for (const char* model : { "MATSHITA DVD-RAM UJ", "BCD24XHM -  CD-ROM" }) {
            Disc d; d.model = model;
            const auto r = go(d, RipMode::Local);
            const auto at = r.log.find("offset ");
            const int off = at == std::string::npos ? 0 : std::atoi(r.log.c_str() + at + 7);
            CHECK(off > 588 || off < 0);
            CHECK(has(r.said, "Rip complete!") && !r.problem && silent(r, 1) == 0 && silent(r, 3) == 0);
        }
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

    for (const RipMode mode : { RipMode::Local, RipMode::AccurateRip, RipMode::CUETools }) {
        g_case = mode == RipMode::Local ? "Local" : mode == RipMode::AccurateRip ? "AccurateRip" : "CUETools";
        std::error_code ec;
        {   // whole: said so, in all three places
            const auto r = go({}, mode);
            CHECK(r.end == RipState::Done && !r.problem && has(r.said, "Rip complete!"));
            CHECK(has(r.log, "Extraction: 3 of 3 tracks saved, no sector replaced by silence") && !has(r.log, "INCOMPLETE"));
            CHECK(r.disc["schema_version"] == 5 && r.disc["extraction"]["complete"] == true && silent(r, 2) == 0);
        }
        {   // sectors that can not be read
            Disc d; d.bad = { LEN + 100, LEN + 700, 2 * LEN + 5 };
            const auto r = go(d, mode);
            CHECK(r.end == RipState::Done && r.problem && !has(r.said, "complete"));
            CHECK(has(r.said, "Rip finished with gaps: 2 of 3 tracks, 3 unreadable sectors, silence instead, see the log"));
            CHECK(has(r.seen, "Track 2 INCOMPLETE, 2 unreadable sectors, silence instead"));
            CHECK(has(r.seen, "Track 3 INCOMPLETE, 1 unreadable sector, silence instead"));
            CHECK(has(r.log, "Track 2 INCOMPLETE: 2 unreadable sectors") && has(r.log, "Extraction: 3 of 3 tracks saved, 2 INCOMPLETE (3 unreadable sectors"));
            CHECK(r.disc["extraction"]["complete"] == false && silent(r, 1) == 0 && silent(r, 2) == 2 && silent(r, 3) == 1);
        }
        {   // a track of silence is a track
            Disc d; d.quiet = 2;
            const auto r = go(d, mode);
            CHECK(r.end == RipState::Done && !r.problem && has(r.said, "Rip complete!"));
            CHECK(fs::exists(file(r, 2), ec) && fs::exists(file(r, 3), ec));
        }
        {   // a file that can not be written
            in_the_way = "02.wav";
            const auto r = go({}, mode);
            in_the_way.clear();
            CHECK(r.end == RipState::Error && r.problem && !has(r.said, "complete"));
            CHECK(has(r.said, mode == RipMode::Local ? "Rip failed: 2 of 3 tracks saved" : "Rip failed: 1 of 3 tracks saved"));
            CHECK(has(r.log, "Track 2 NOT SAVED: its file could not be written") && silent(r, 2) == -1);
            bool list = false, sheet = false;               // neither names a file that is not there
            for (const auto& e : fs::directory_iterator(r.dir, ec)) {
                if (e.path().extension() == ".m3u8") { list = true; const auto m = slurp(e.path()); CHECK(has(m, "01.wav") && !has(m, "02.wav")); }
                sheet |= e.path().extension() == ".cue";
            }
            CHECK(list && !sheet);
        }
        {   // the disc is taken out: the rip ends, and does not write silence to its end
            Disc d; d.out_at = LEN + 300;
            const auto r = go(d, mode);
            CHECK(r.end == RipState::Error && r.problem && has(r.said, "Rip failed, there is no disc in the drive any more: 1 of 3 tracks saved"));
            CHECK(!fs::exists(file(r, 2), ec) && !fs::exists(file(r, 3), ec) && fs::exists(file(r, 1), ec));
        }
    }
    // The databases know this disc. AccurateRip leaves out the first and the last five sectors
    // of a disc and CUETools ten, and silence in a silent place changes no checksum: they may
    // agree although something could not be read. Then nothing may say "verified".
    {
        std::error_code ec; wav.formats = { RipFormat::Wav, RipFormat::Flac, RipFormat::Mp3, RipFormat::Opus, RipFormat::WavPack, RipFormat::M4a };
        const char* const tagged[] = { ".flac", ".mp3", ".opus", ".wv", ".m4a" };
        auto verified = [&](const Result& r, int t) {       // in how many of the eight places: disc.json, five kinds of tags, the log, the cue sheet
            int n = 0;
            for (const auto& e : r.disc["accuraterip"]["tracks"]) if (e["n"] == t) n += e["status"] == "matched_v2" || e["status"] == "matched_v1" || e["confidence"] != 0;
            for (const char* x : tagged) n += has(slurp(r.dir / ("0" + std::to_string(t) + x)), "OK (conf");
            const auto a = r.log.find("  Track 0" + std::to_string(t) + ": ["); n += a != std::string::npos && has(r.log.substr(a, r.log.find('\n', a) - a), "OK]");
            for (const auto& e : fs::directory_iterator(r.dir, ec)) if (e.path().extension() == ".cue") {
                const auto c = slurp(e.path()); const auto b = c.find("  TRACK 0" + std::to_string(t)); n += has(c.substr(b, c.find("  TRACK 0", b + 5) - b), "ACCURATERIP");
            }
            return n;
        };
        g_case = "AccurateRip knows the disc";
        const auto first = go({}, RipMode::AccurateRip);
        std::string db(13, '\0'); db[0] = (char)TRACKS;
        for (const auto& e : first.disc["accuraterip"]["tracks"]) {
            const uint32_t crc = (uint32_t)std::stoul(e["crc_v2"].get<std::string>(), nullptr, 16); db += (char)77;
            for (int i = 0; i < 4; ++i) db += (char)(crc >> (8 * i));
            db += std::string(4, '\0');
        }
        g_accuraterip = db;
        const auto whole = go({}, RipMode::AccurateRip);
        CHECK(whole.end == RipState::Done && !whole.problem && has(whole.said, "Rip complete!  AR: 3v2 + 0v1 / 3 tracks"));
        for (int t = 1; t <= TRACKS; ++t) { CHECK(verified(whole, t) == 8); CHECK(verified(first, t) == 0); }
        struct { const char* what; int64_t at; int track; } const gaps[] = {
            { "a gap in the middle", LEN + 100, 2 }, { "a gap in a silent place", SILENT, 1 },
            { "a gap in the first five sectors", 2, 1 }, { "a gap in the last five sectors", SECTORS - 2, 3 } };
        for (const auto& g : gaps) {
            g_case = g.what; Disc d; d.bad = { g.at };
            const auto r = go(d, RipMode::AccurateRip);
            CHECK(r.end == RipState::Done && r.problem && has(r.said, "Rip finished with gaps: 1 of 3 tracks, 1 unreadable sector"));
            CHECK(has(r.seen, "Track " + std::to_string(g.track) + " INCOMPLETE") && silent(r, g.track) == 1 && r.disc["extraction"]["complete"] == false);
            for (int t = 1; t <= TRACKS; ++t) CHECK(verified(r, t) == (t == g.track ? 0 : 8));
            // And the reason is the same everywhere. In the middle of a track the checksum is another one, so the answer is "not found".
            const bool other = g.at == LEN + 100; const std::string name = "0" + std::to_string(g.track);
            CHECK(has(r.log, other ? "AR: 2 v2 + 0 v1 matched, 1 not found / 3 total" : "AR: 2 v2 + 0 v1 matched, 0 not found, 1 inconclusive / 3 total"));
            CHECK(has(r.log, "  Track " + name + (other ? ": [AR not found]" : ": [AR inconclusive: read err]")));
            for (const auto& e : r.disc["accuraterip"]["tracks"]) if (e["n"] == g.track) CHECK(e["status"] == (other ? "not_found" : "read_error"));
            for (const char* x : tagged) CHECK(has(slurp(r.dir / (name + x)), other ? "AR: not in database" : "AR: inconclusive (some audio could not be read)"));
        }
        g_accuraterip.clear();
        g_case = "the CUETools database"; g_ctdb = true;
        const char* const no = "Not verified, some audio could not be read";
        const auto good = go({}, RipMode::CUETools);
        CHECK(!good.problem && has(good.seen, "(whole disc): Correct"));
        for (const char* x : tagged) { const auto f = slurp(good.dir / (std::string("02") + x)); CHECK(has(f, "CTDBDISCSTATUS") && has(f, "Correct") && !has(f, no)); }
        for (const int64_t at : { (int64_t)2, SECTORS - 7 }) {
            Disc d; d.bad = { at };
            const auto r = go(d, RipMode::CUETools);
            CHECK(r.problem && !has(r.said, "complete") && has(r.seen, std::string("(whole disc): ") + no) && has(r.log, std::string("Verdict : ") + no));
            for (const char* x : tagged) { const auto f = slurp(r.dir / (std::string("02") + x)); CHECK(has(f, no) && !has(f, "Correct")); }
        }
        g_ctdb = false; wav.formats = { RipFormat::Wav };
    }
    g_case = "the hidden track";
    {
        std::error_code ec;
        Disc d; d.pregap = 900; hidden = true;
        auto file0 = [&](const Result& r) { for (const auto& e : fs::directory_iterator(r.dir, ec)) if (e.path().filename().string().rfind("00 - ", 0) == 0) return e.path().filename().string(); return std::string(); };
        auto r = go(d, RipMode::Local);
        const std::string name = file0(r);
        CHECK(r.end == RipState::Done && !r.problem && !name.empty() && r.disc["htoa"]["complete"] == true);
        d.bad = { 100 };
        r = go(d, RipMode::Local);
        CHECK(r.end == RipState::Done && r.problem && has(r.said, "Rip finished with gaps: hidden track: 1 unreadable sector"));
        d.bad.clear(); in_the_way = name;
        r = go(d, RipMode::Local);
        in_the_way.clear();
        CHECK(r.end == RipState::Error && has(r.said, "Rip failed: hidden track not saved") && !r.disc.contains("htoa"));
        CHECK(!has(r.seen, "Hidden track extracted"));
        hidden = false;
    }
    g_case = "a rip that is refused";
    {
        g_disc = {};
        CHECK(audio.openCD("F"));
        CHECK(!rip.start(discIn(audio), audio.cdTracks(), dir.string(), none, RipMode::CUETools, wav, nullptr, { 0 }));
        CHECK(!rip.isActive());                              // and the next one can begin
        audio.closeCD();
        CHECK(go({}, RipMode::Local).end == RipState::Done);
    }
    std::printf("cd_rip_verify_test: %s, %d rips\n", g_fail ? "FAILED" : "ALL PASS", run);
    return g_fail ? 1 : 0;
}
