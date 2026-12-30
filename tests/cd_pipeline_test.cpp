// cd_pipeline_test.cpp — Slice 0 (Phase 2 prep): thin replay net, CD half.
//
// FakeCdIo injected into the REAL CDSource (ctor injection; the CdIoWin.cpp TU is
// linked only to satisfy core::cdio(), never invoked) — but unlike cd_toc_test this
// drives the full PLAYBACK pipeline: playTrack -> readerWorker (producer thread) ->
// int16 SPSC ring -> readFrames (consumer), the exact producer/consumer machinery
// the Phase 2 Source-interface refactor must keep byte-identical.
//
// The fake serves a deterministic per-sample pattern keyed on the absolute disc
// position (pat(k) below, never zero), so the consumer can verify byte-exact PCM
// fidelity through the ring across the thread boundary: no dropped, duplicated, or
// reordered samples. Covered contracts (each is behavior AudioManager relies on):
//   1. full-track fidelity + the track-end predicate (currentTrack>0, !isPlaying,
//      !paused — AudioManager.cpp's CD-branch track_ended condition)
//   2. seekTo: ring flush + reader restart at the target LBA (75 sectors/sec)
//   3. pause: silence out, ring NOT consumed, exact continuity on resume
//   4. consumer stall: producer backpressure (no ring overwrite) — continuity after
//   5. read errors: asked again while there is time, so a passing one is not heard and
//      a bad sector costs itself and not its block; what stays unread is silence of
//      exactly its length, and it is counted
//   6. media removal: ring flushed, hard stop, media_removed latched, silence out
//   7. playTrack while playing: old reader joined, ring flushed, new track's data
//   8. stop()/stopReader()/close() teardown states
//   9. a jump (and a change of track) is heard at once and exactly, whatever the audio
//      callback is doing at that moment: nothing of the old place comes after it,
//      neither while the drive is slow nor from a race for the ring
//  10. a jump back from the tail never looks like the end of the track
//  11. a read that delivers less than asked: what is missing is asked for again
//
// HONEST LIMIT: the consumer here is a test thread pacing itself, not the real
// 44.1kHz audio callback — real-time cadence and device interplay stay covered by
// the live gates on 7of9. What this proves headlessly is the producer/consumer
// SEMANTICS: ordering, flush, throttle, silence-fill, teardown.
// Portable (slice 6): timing via PortUtil (port::tickMs/port::sleepMs — Windows
// expansions ::GetTickCount/::Sleep verbatim, so behavior is unchanged). Runs on
// Windows (WinCdIo) AND Linux (SgIoCdIo); the real impl is linked only for cdio().
#include "CDSource.h"
#include "core/ICdIo.h"
#include "PortUtil.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

static int g_fail = 0;
#define CHECK(cond) do { \
    if (!(cond)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

// Deterministic, never-zero sample for absolute int16-slot k on the disc
// (slot = lba * 1176 + index-within-sector; 1176 = 588 stereo frames * 2).
static int16_t pat(uint64_t k) { return (int16_t)(1 + (k % 32000)); }

static constexpr int SLOTS_PER_SECTOR = CDSource::SECTOR_SAMPLES * 2;   // 1176

// ─── Fake device / factory (pipeline flavor: readRaw serves the pattern) ───────

struct FakeState {                         // outlives any device CDSource discards
    core::CdToc toc{};
    std::atomic<bool>     media       { true };
    // Fail readRaw calls whose lba >= fail_at_lba, fail_budget times (reader thread
    // is the only readRaw caller, so plain load/sub ordering is fine).
    std::atomic<uint32_t> fail_at_lba { 0xFFFFFFFFu };
    std::atomic<int>      fail_budget { 0 };
    std::atomic<uint32_t> bad_sector  { 0xFFFFFFFFu };   // no read that holds this one works
    std::atomic<int>      raw_calls   { 0 };
    std::atomic<bool>     saw_want_c2 { false };   // playback path must never ask for C2
    std::atomic<bool>     say_lba     { false };   // every sample is the number of its sector
    std::atomic<int>      read_ms     { 0 };       // how long the drive takes for one read
    std::atomic<bool>     reading     { false };   // a read is under way
    std::atomic<uint32_t> short_at    { 0xFFFFFFFFu };   // the read that begins here delivers half
};

class FakeCdDevice final : public core::ICdDevice {
public:
    explicit FakeCdDevice(std::shared_ptr<FakeState> st) : st_(std::move(st)) {}
    bool readToc(core::CdToc& out) override { out = st_->toc; return true; }
    bool lastSessionFirstTrack(uint8_t& out) override { out = 1; return true; }
    bool readRaw(uint32_t lba, uint32_t sectors, bool want_c2,
                 void* out, std::size_t out_size, std::size_t& got) override {
        ++st_->raw_calls;
        if (want_c2) st_->saw_want_c2.store(true);
        if (lba >= st_->fail_at_lba.load() && st_->fail_budget.load() > 0) {
            st_->fail_budget.fetch_sub(1);
            return false;
        }
        if (const uint32_t b = st_->bad_sector.load(); b >= lba && b < lba + sectors) return false;
        st_->reading.store(true);
        if (const int ms = st_->read_ms.load()) port::sleepMs(ms);
        auto* p = static_cast<int16_t*>(out);
        const uint64_t base = (uint64_t)lba * SLOTS_PER_SECTOR;
        const bool     half = lba == st_->short_at.load();
        const size_t   n    = (size_t)sectors * SLOTS_PER_SECTOR / (half ? 2 : 1);
        const bool     num  = st_->say_lba.load();
        for (size_t i = 0; i < n; ++i)
            p[i] = num ? (int16_t)(lba + i / SLOTS_PER_SECTOR) : pat(base + i);
        got = half ? n * sizeof(int16_t) : out_size;
        st_->reading.store(false);
        return true;
    }
    void setSpeed(uint16_t) override {}
    bool mediaPresent() override { return st_->media.load(); }
    std::string model() override { return "FAKE DRIVE"; }
private:
    std::shared_ptr<FakeState> st_;
};

class FakeCdIo final : public core::ICdIo {
public:
    std::shared_ptr<FakeState> st = std::make_shared<FakeState>();
    std::unique_ptr<core::ICdDevice> open(const std::string&) override {
        return std::make_unique<FakeCdDevice>(st);
    }
};

// ─── TOC builder (drive shape: entries[i-1] = track i, entries[n] = lead-out) ──

static void setMsf(core::CdTocEntry& e, uint32_t lba) {
    e.msf[0] = (uint8_t)(lba / 4500);
    e.msf[1] = (uint8_t)((lba % 4500) / 75);
    e.msf[2] = (uint8_t)(lba % 75);
}

static void buildToc(core::CdToc& toc, const std::vector<uint32_t>& starts, uint32_t leadout) {
    toc.first = 1;
    toc.last  = (uint8_t)starts.size();
    for (size_t i = 0; i < starts.size(); ++i) {
        toc.entries[i].track   = (uint8_t)(i + 1);
        toc.entries[i].control = 0x00;
        setMsf(toc.entries[i], starts[i]);
    }
    toc.entries[starts.size()].track = 0xAA;
    setMsf(toc.entries[starts.size()], leadout);
}

// ─── Consumer helpers ──────────────────────────────────────────────────────────

// One paced consumer read: 512 frames -> 1024 int16 samples appended to out.
// float = int16/32768 is exact in a float, so the round-trip recovers the exact
// int16 the producer wrote. Reads through core::ISource — the slice-A contract
// — so every fidelity assertion below also proves the interface dispatch.
static void readChunk(core::ISource& src, std::vector<int16_t>& out) {
    float f[512 * 2];
    src.readFrames(f, 512);
    for (int i = 0; i < 512 * 2; ++i)
        out.push_back((int16_t)lrintf(f[i] * 32768.0f));
}

// Drain until the track has stopped AND the ring is provably empty, collecting
// every sample. The reader (fake-fast) finishes long before the paced consumer,
// and legitimate in-stream silence exists (the error silence-fill), so "a few
// quiet reads" is NOT an end signal — instead we require a consecutive zero-run
// longer than the whole ring: the ring can't hold that much, so it must be dry.
static void drainAll(CDSource& cd, std::vector<int16_t>& out, int max_ms = 20000) {
    const uint64_t RING_SAMPLES =
        (uint64_t)CDSource::SECTOR_SAMPLES * CDSource::RING_SECTORS * 2;
    uint32_t t0 = port::tickMs();
    uint64_t zero_run = 0;
    while ((long)(port::tickMs() - t0) < max_ms) {
        size_t before = out.size();
        readChunk(cd, out);
        bool all_zero = true;
        for (size_t i = before; i < out.size(); ++i)
            if (out[i] != 0) { all_zero = false; break; }
        zero_run = all_zero ? zero_run + (out.size() - before) : 0;
        if (all_zero && !cd.isPlaying() && zero_run > RING_SAMPLES + 4096) return;
        // Pace only while the reader is live (never outrun the producer); once it
        // has stopped the ring is a static buffer and can be drained flat out.
        if (cd.isPlaying()) port::sleepMs(1);
    }
    CHECK(!"drainAll timed out");
}

// Script matcher: after stripping leading zeros, the collected stream must be the
// given segments back-to-back (slot-keyed pattern data, or an exact run of zeros),
// followed by nothing but zeros.
struct Seg { bool zeros; uint64_t slot; uint64_t count; };

static void matchStream(const std::vector<int16_t>& v, const std::vector<Seg>& script,
                        const char* label) {
    size_t i = 0;
    while (i < v.size() && v[i] == 0) ++i;               // ring warm-up silence
    for (const auto& s : script) {
        for (uint64_t k = 0; k < s.count; ++k, ++i) {
            if (i >= v.size()) {
                ++g_fail;
                std::printf("FAIL [%s] stream ended early (segment slot=%llu k=%llu)\n",
                            label, (unsigned long long)s.slot, (unsigned long long)k);
                return;
            }
            int16_t want = s.zeros ? 0 : pat(s.slot + k);
            if (v[i] != want) {
                ++g_fail;
                std::printf("FAIL [%s] mismatch at stream idx %zu: got %d want %d "
                            "(segment slot=%llu k=%llu)\n",
                            label, i, (int)v[i], (int)want,
                            (unsigned long long)s.slot, (unsigned long long)k);
                return;
            }
        }
    }
    for (; i < v.size(); ++i) {
        if (v[i] != 0) {
            ++g_fail;
            std::printf("FAIL [%s] trailing non-silence at idx %zu (%d)\n", label, i, (int)v[i]);
            return;
        }
    }
}

// Incremental cursor verifier for the pause/stall blocks: verifies a chunk
// continues the expected slot sequence exactly (leading zeros allowed only until
// the first data sample ever seen).
struct Cursor { uint64_t slot; bool started = false; };

static void feed(Cursor& c, const std::vector<int16_t>& chunk, const char* label) {
    for (size_t i = 0; i < chunk.size(); ++i) {
        if (!c.started) {
            if (chunk[i] == 0) continue;                 // warm-up
            c.started = true;
        }
        int16_t want = pat(c.slot);
        if (chunk[i] != want) {
            ++g_fail;
            std::printf("FAIL [%s] cursor mismatch at slot %llu: got %d want %d\n",
                        label, (unsigned long long)c.slot, (int)chunk[i], (int)want);
            return;
        }
        ++c.slot;
    }
}

// The audio callback as AudioManager has it, on a thread of its own: it reads a block,
// then asks whether the track is over. On a disc that says its sector numbers (say_lba)
// every sample shows where it comes from. order() says what may be heard from now on:
// only [lo, hi), beginning at lo. During a jump (going = true) the old place may still
// be heard, but not once the new one has begun.
struct Audio {
    CDSource& cd;
    std::atomic<bool>     quit   { false };
    std::atomic<bool>     muteOk { true };
    std::atomic<uint64_t> span   { 0 };           // lo << 32 | hi, as one value
    std::atomic<int>      old    { 0 };           // blocks with sound from outside the span
    std::atomic<int>      late   { 0 };           // the first sound after an order was not lo
    std::atomic<int>      ended  { 0 };           // times the track looked over, its last sector not heard
    std::atomic<int>      over   { 0 };           // times it was over: the test had been held up
    std::atomic<uint32_t> heard  { 0 };           // orders whose first sound has come
    int                   pause_us;
    std::thread           th;
    Audio(CDSource& c, int us) : cd(c), pause_us(us), th([this] { run(); }) {}
    ~Audio() { quit.store(true); th.join(); }
    static constexpr uint64_t GOING = 1ull << 63;
    void order(uint32_t lo, uint32_t hi, bool going = false) {
        span.store((uint64_t)lo << 32 | hi | (going ? GOING : 0));
    }
    void run() {
        float f[128 * 2];
        uint64_t seen = 0;
        int      heard_to = 0;
        int      last = 0;                    // sector heard last, once the order is under way
        while (!quit.load()) {
            uint64_t now = span.load();           // before the block: this block belongs to it
            cd.readFrames(f, 128);
            // Unless this thread was held up in between, and the order is another one by now.
            if (const uint64_t then = span.load(); (then ^ now) & ~GOING) now = then | GOING;
            const uint64_t want = now & ~GOING;
            if (want) {
                const int lo = (int)(want >> 32), hi = (int)(want & 0xFFFFFFFFu);
                bool wrong = false;
                for (float x : f) {
                    const int v = (int)lrintf(x * 32768.0f);
                    if (v == 0) continue;
                    // What goes on without a break is no jump: past the span when the other thread is
                    // held up, and at the old place as long as the jump may not have begun.
                    if ((v == last || v == last + 1) && (seen == want || ((now & GOING) && v != lo))) { last = v; continue; }
                    if (v < lo || v >= hi) { wrong |= !(now & GOING) || seen == want; continue; }
                    if (seen != want) { seen = want; heard.fetch_add(1); if (v != lo) late.fetch_add(1); }
                    last = v;
                }
                if (wrong) old.fetch_add(1);
            }
            for (float x : f) if (const int v = (int)lrintf(x * 32768.0f)) heard_to = v;
            if (cd.currentTrack() != CDSource::kNoTrack && !cd.isPlaying() && !cd.paused())
                (heard_to == 3099 || heard_to == 6099 ? over : ended).fetch_add(1);     // the last sectors of the two tracks
            if (pause_us >= 100) std::this_thread::sleep_for(std::chrono::microseconds(pause_us));
            else for (const auto t0 = std::chrono::steady_clock::now();      // too short to sleep
                      std::chrono::steady_clock::now() - t0 < std::chrono::microseconds(pause_us); ) {}
        }
    }
};

static bool waitFor(int timeout_ms, bool (*pred)(CDSource&), CDSource& cd) {
    uint32_t t0 = port::tickMs();
    while ((long)(port::tickMs() - t0) < timeout_ms) {
        if (pred(cd)) return true;
        port::sleepMs(5);
    }
    return false;
}

int main() {
    // Disc: T1 @ ATIME 182 (Relish homage — non-standard pregap), 150 sectors (2s);
    // T2 @ 332, 150 sectors; lead-out 482.
    constexpr uint32_t T1 = 182, T2 = 332, LEN = 150;

    // F0-S1: the fake serves pat(lba * 1176 + i) keyed on the LBA it is HANDED,
    // so every expectation below must be in LBA space. Before the fix these read
    // `T1 * SLOTS_PER_SECTOR` and passed — because the read origin and the
    // expectation were both the ATIME, so the test agreed with itself while the
    // product read 150 sectors late. That is precisely why this suite never
    // caught the defect. Naming both spaces is the fix to the TEST.
    constexpr uint32_t T1_LBA = T1 - kMsfLeadIn;   // 32
    constexpr uint32_t T2_LBA = T2 - kMsfLeadIn;   // 182

    FakeCdIo io;
    buildToc(io.st->toc, {T1, T2}, T2 + LEN);
    CDSource cd(&io);
    CHECK(cd.open("F"));
    CHECK(cd.tracks().size() == 2);
    // F0-S1: was `start_lba == T1` — a round trip that passed whether or not the
    // Red Book lead-in was accounted for, because the fake TOC is built with
    // setMsf(e, T1). Both spaces are now named, so the relation is pinned.
    CHECK(cd.tracks()[0].start_frame == T1 && cd.tracks()[0].length_lba == LEN);
    CHECK(cd.tracks()[0].lba() == T1 - 150);   // MMC-3 Table 333

    // ── 0. The core::ISource contract surface (slice A) ──────────────────────
    core::ISource& s = cd;
    {
        auto sc = s.caps();
        CHECK(sc.seekable && sc.finite && !sc.live);      // declared, matching reality
        CHECK(!s.seekTo(1.0));                            // nothing playing -> false
        CHECK(s.positionSec() == 0.0);
        CHECK(s.durationSec() == 0.0);                    // no current track yet
    }

    // ── 1. Full-track PCM fidelity + track-end predicate ─────────────────────
    {
        CHECK(cd.playTrack(1));
        CHECK(cd.isPlaying());
        CHECK(s.durationSec() == 2.0);                    // 150 sectors / 75 via the interface
        port::sleepMs(100);                                       // let the reader prefill the ring
        std::vector<int16_t> v;
        drainAll(cd, v);
        matchStream(v, {{false, (uint64_t)T1_LBA * SLOTS_PER_SECTOR, (uint64_t)LEN * SLOTS_PER_SECTOR}},
                    "fidelity");
        // AudioManager's CD track-end predicate, exactly:
        CHECK(cd.currentTrack() == 1);
        CHECK(!cd.isPlaying());
        CHECK(!cd.paused());
        CHECK(!io.st->saw_want_c2.load());                // playback never requests C2
    }

    // ── 1b. The track is over when it is HEARD, not when it is read ──────────
    // The audio callback asks isPlaying() after every block and starts the next
    // track when it says no. So everything it has read by then is all that is
    // ever heard: it has to be the whole track. (drainAll above reads on past
    // that moment, which is how the cut of the last 1.3 s stayed unseen.)
    auto untilOver = [&](std::vector<int16_t>& v) {
        const uint32_t t0 = port::tickMs();
        do { readChunk(cd, v); port::sleepMs(1); }
        while (cd.isPlaying() && port::tickMs() - t0 < 20000);
    };
    {
        for (int again = 0; again < 2; ++again) {         // and again from the ended state
            CHECK(cd.playTrack(1));
            CHECK(cd.isPlaying());
            port::sleepMs(100);
            std::vector<int16_t> v;
            untilOver(v);
            CHECK(!cd.isPlaying());
            matchStream(v, {{false, (uint64_t)T1_LBA * SLOTS_PER_SECTOR,
                             (uint64_t)LEN * SLOTS_PER_SECTOR}}, "heard-to-the-end");
        }
        // A seek out of the part that is read but not yet heard: not over.
        CHECK(cd.playTrack(1));
        CHECK(s.seekTo(1.9));                             // eight sectors are left: read at once
        port::sleepMs(200);
        CHECK(cd.isPlaying());
        CHECK(s.seekTo(1.0));
        CHECK(cd.isPlaying());
        port::sleepMs(100);
        std::vector<int16_t> v;
        untilOver(v);
        matchStream(v, {{false, (uint64_t)(T1_LBA + 75) * SLOTS_PER_SECTOR,
                         (uint64_t)75 * SLOTS_PER_SECTOR}}, "seek-from-the-tail");
        cd.stop();
        CHECK(!cd.isPlaying());
    }

    // ── 2. Seek: flush + restart at target LBA (75 sectors/sec) ──────────────
    {
        CHECK(cd.playTrack(1));
        port::sleepMs(100);
        std::vector<int16_t> pre;
        readChunk(cd, pre);                               // consume a little, discard
        CHECK(s.seekTo(1.0));                             // via the interface -> LBA 182 + 75 = 257
        std::vector<int16_t> v;
        drainAll(cd, v);
        const uint32_t tgt = T1_LBA + 75;
        matchStream(v, {{false, (uint64_t)tgt * SLOTS_PER_SECTOR,
                         (uint64_t)(T1_LBA + LEN - tgt) * SLOTS_PER_SECTOR}}, "seek");
    }

    // ── 3+4. Pause continuity, then consumer-stall backpressure ──────────────
    {
        CHECK(cd.playTrack(2));
        port::sleepMs(100);
        Cursor cur{ (uint64_t)T2_LBA * SLOTS_PER_SECTOR };
        std::vector<int16_t> chunk;
        for (int i = 0; i < 20; ++i) {                    // steady consumption
            chunk.clear(); readChunk(cd, chunk); feed(cur, chunk, "pause-pre"); port::sleepMs(1);
        }
        CHECK(cur.started);

        cd.pause(true);                                   // silence out, ring untouched
        for (int i = 0; i < 3; ++i) {
            chunk.clear(); readChunk(cd, chunk);
            for (int16_t s : chunk) if (s != 0) { CHECK(!"paused readFrames not silent"); break; }
        }
        cd.pause(false);
        chunk.clear(); readChunk(cd, chunk);
        feed(cur, chunk, "pause-resume");                 // exact continuation

        port::sleepMs(300);                                       // consumer stall: producer must throttle,
        for (int i = 0; i < 20; ++i) {                    // NOT overwrite unread ring data
            chunk.clear(); readChunk(cd, chunk); feed(cur, chunk, "stall-resume"); port::sleepMs(1);
        }
        cd.stop();
        CHECK(!cd.isPlaying());
        CHECK(cd.currentTrack() == CDSource::kNoTrack);   // not 0: 0 is the hidden track
    }

    // ── 5. Read errors ───────────────────────────────────────────────────────
    {
        // Batches start at T1_LBA (32) and advance 20, so one begins at 132, with 1.3 s
        // still to be heard.
        const Seg whole { false, (uint64_t)T1_LBA * SLOTS_PER_SECTOR, (uint64_t)LEN * SLOTS_PER_SECTOR };
        auto play = [&](const std::vector<Seg>& want, const char* label) {
            CHECK(cd.playTrack(1));
            port::sleepMs(300);
            std::vector<int16_t> v;
            drainAll(cd, v);
            matchStream(v, want, label);
            CHECK(!cd.mediaRemoved());
        };
        // Once: asked again, and nothing is missing.
        io.st->fail_at_lba.store(132);
        io.st->fail_budget.store(1);
        play({ whole }, "passing-error");
        CHECK(cd.unreadSectors() == 0);
        // One sector for good: it alone is silence, and it is counted.
        io.st->bad_sector.store(140);
        play({
            {false, (uint64_t)T1_LBA * SLOTS_PER_SECTOR, (uint64_t)(140 - T1_LBA) * SLOTS_PER_SECTOR},
            {true,  0,                                   (uint64_t)SLOTS_PER_SECTOR},
            {false, (uint64_t)141 * SLOTS_PER_SECTOR, (uint64_t)(T1_LBA + LEN - 141) * SLOTS_PER_SECTOR},
        }, "bad-sector");
        CHECK(cd.unreadSectors() == 1);
        // The very first one: nobody hears the second attempt.
        io.st->bad_sector.store(T1_LBA + 1);
        play({
            {false, (uint64_t)T1_LBA * SLOTS_PER_SECTOR, (uint64_t)SLOTS_PER_SECTOR},
            {true,  0,                                   (uint64_t)SLOTS_PER_SECTOR},
            {false, (uint64_t)(T1_LBA + 2) * SLOTS_PER_SECTOR, (uint64_t)(LEN - 2) * SLOTS_PER_SECTOR},
        }, "bad-start");
        CHECK(cd.unreadSectors() == 1);
        // The count is that of the track.
        io.st->bad_sector.store(0xFFFFFFFFu);
        play({ whole }, "after-it");
        CHECK(cd.unreadSectors() == 0);
        // Half of a read delivered, and then the rest: not a sample is missing.
        io.st->short_at.store(132);
        play({ whole }, "short-read");
        CHECK(cd.unreadSectors() == 0);
        io.st->short_at.store(0xFFFFFFFFu);
        io.st->fail_at_lba.store(0xFFFFFFFFu);
        io.st->fail_budget.store(0);
    }

    // ── 6. Media removal: hard stop, flush, latch ─────────────────────────────
    {
        // F0-S1: was 282 — a batch position in the old ATIME-based read origin.
        // Reads now run 32..181, so 282 was never reached and the read never
        // failed, so removal was never detected. Must be an LBA inside track 1.
        io.st->fail_at_lba.store(132);
        io.st->fail_budget.store(1 << 20);
        io.st->media.store(false);
        CHECK(cd.playTrack(1));
        CHECK(waitFor(3000, [](CDSource& c){ return c.mediaRemoved(); }, cd));
        CHECK(!cd.isPlaying());
        CHECK(cd.currentTrack() == CDSource::kNoTrack);   // not 0: 0 is the hidden track
        {   // silence out after the hard stop
            std::vector<int16_t> chunk;
            readChunk(cd, chunk);
            bool silent = true;
            for (int16_t s : chunk) if (s != 0) { silent = false; break; }
            CHECK(silent);
        }
        io.st->media.store(true);
        io.st->fail_at_lba.store(0xFFFFFFFFu);
        io.st->fail_budget.store(0);
        cd.clearMediaRemoved();
        CHECK(!cd.mediaRemoved());
    }

    // ── 7. playTrack while playing: join, flush, new track's data ─────────────
    {
        CHECK(cd.playTrack(1));
        port::sleepMs(100);
        std::vector<int16_t> pre;
        readChunk(cd, pre);                               // consume a little of T1
        CHECK(cd.playTrack(2));                           // switch mid-play
        std::vector<int16_t> v;
        drainAll(cd, v);
        matchStream(v, {{false, (uint64_t)T2_LBA * SLOTS_PER_SECTOR,
                         (uint64_t)LEN * SLOTS_PER_SECTOR}}, "switch");
    }

    // ── 8. stopReader leaves the device open (the CDRipper handoff contract) ──
    {
        CHECK(cd.playTrack(1));
        port::sleepMs(50);
        cd.stopReader();
        CHECK(cd.isOpen());                               // device still open for ripping
        CHECK(!cd.isPlaying());
        CHECK(cd.currentTrack() == CDSource::kNoTrack);   // not 0: 0 is the hidden track
        cd.close();
        CHECK(!cd.isOpen());
    }

    // ── 9 to 11. Jumps with the audio callback running ───────────────────────
    // Two tracks of 40 s. Sector numbers as samples: track 1 is 100..3099, track 2
    // 3100..6099, so where a sound comes from can be read off it.
    {
        FakeCdIo io2;
        constexpr uint32_t A = 100, B = 3100, N = 3000;
        buildToc(io2.st->toc, {A + kMsfLeadIn, B + kMsfLeadIn}, B + N + kMsfLeadIn);
        io2.st->say_lba.store(true);
        CDSource d(&io2);
        CHECK(d.open("F"));
        auto next = [&](Audio& a, uint32_t n) {   // until the first sound of order n has come
            const uint32_t t0 = port::tickMs();
            while (a.heard.load() < n && port::tickMs() - t0 < 5000) std::this_thread::yield();
            return a.heard.load() >= n;
        };

        // 9a. A drive that takes its time. The jump has to wait for the read that is
        // under way; nobody has to listen to the old place meanwhile.
        {
            CHECK(d.playTrack(1));
            port::sleepMs(100);                   // the ring is well filled
            Audio a(d, 1000);
            io2.st->read_ms.store(400);
            const uint32_t t0 = port::tickMs();
            while (!io2.st->reading.load() && port::tickMs() - t0 < 5000) port::sleepMs(1);
            CHECK(io2.st->reading.load());
            // From the key press on, not from the end of the jump: 400 ms lie between them.
            std::atomic<bool> pressed { false };
            std::thread jump([&] { pressed.store(true); d.seekTo(20.0); });
            while (!pressed.load()) port::sleepMs(1);
            port::sleepMs(20);
            a.order(A + 1500, A + N);
            jump.join();
            CHECK(next(a, 1));
            CHECK(a.old.load() == 0);
            CHECK(a.late.load() == 0);
            // The same for a change of track.
            io2.st->reading.store(false);
            while (!io2.st->reading.load() && port::tickMs() - t0 < 15000) port::sleepMs(1);
            pressed.store(false);
            std::thread change([&] { pressed.store(true); d.playTrack(2); });
            while (!pressed.load()) port::sleepMs(1);
            port::sleepMs(20);
            a.order(B, B + N);
            change.join();
            CHECK(next(a, 2));
            std::printf("slow drive: %d blocks of old sound, %d wrong beginnings\n", a.old.load(), a.late.load());
            CHECK(a.old.load() == 0);
            CHECK(a.late.load() == 0);
            io2.st->read_ms.store(0);
        }

        // 9b. Many jumps and changes of track while the callback reads without a pause:
        // the two threads meet in the ring in every possible way.
        {
            CHECK(d.playTrack(1));
            Audio a(d, 0);
            uint32_t n = 0;
            bool all = true;
            for (int i = 0; i < 3000 && all; ++i) {
                const uint32_t to = A + 75u * (uint32_t)(1 + (i * 7) % 30);
                if (i % 10 == 9) {
                    a.order(B, B + 400, true); CHECK(d.playTrack(2)); a.order(B, B + 400); all = next(a, ++n);
                    a.order(A, A + 60, true);  CHECK(d.playTrack(1)); a.order(A, A + 60);  all = all && next(a, ++n);
                } else {
                    a.order(to, to + 400, true); CHECK(d.seekTo((to - A) / 75.0)); a.order(to, to + 400); all = next(a, ++n);
                }
            }
            CHECK(all);
            std::printf("many jumps: %u, %d blocks of old sound, %d wrong beginnings, %d false ends\n",
                        n, a.old.load(), a.late.load(), a.ended.load());
            CHECK(a.old.load() == 0);
            CHECK(a.late.load() == 0);
            CHECK(a.ended.load() == 0);
        }

        // 9c. A jump in the pause: nothing is heard, then the new place, exactly.
        {
            CHECK(d.playTrack(1));
            port::sleepMs(50);
            Audio a(d, 200);
            d.pause(true);
            port::sleepMs(5);
            CHECK(d.seekTo(10.0));
            a.order(1, 1);                        // no sound at all is right now
            port::sleepMs(50);
            CHECK(a.old.load() == 0);
            a.order(A + 750, A + N);
            d.pause(false);
            CHECK(next(a, 1));
            CHECK(a.old.load() == 0);
            CHECK(a.late.load() == 0);
        }

        // 9d. A callback that stands still during the jump (a device that is held up):
        // the reader may not write over what it has not taken yet, and nothing is lost.
        {
            float f[128 * 2];
            CHECK(d.playTrack(1));
            d.readFrames(f, 128);                 // lets go of all that was there before
            const int calls = io2.st->raw_calls.load();
            port::sleepMs(100);
            CHECK(d.seekTo(20.0));
            port::sleepMs(100);
            CHECK(d.seekTo(30.0));
            port::sleepMs(200);
            CHECK(io2.st->raw_calls.load() - calls <= CDSource::RING_SECTORS / CDSource::SECTORS_PER_READ);
            std::vector<int16_t> v;
            for (int i = 0; i < 300; ++i) { readChunk(d, v); port::sleepMs(1); }
            size_t i = 0;
            while (i < v.size() && v[i] == 0) ++i;
            CHECK(i < v.size() && v[i] == (int16_t)(A + 2250));
            long wrong = 0; uint64_t k = 0;
            for (; i < v.size(); ++i) {
                if (v[i] == 0) continue;          // the reader was waiting: a pause, not a loss
                if (v[i] != (int16_t)(A + 2250 + k / SLOTS_PER_SECTOR)) ++wrong;
                ++k;
            }
            CHECK(wrong == 0);
        }

        // 10. Out of the last second and back, the reader being done: the ring is empty
        // for a moment, and the track is not over.
        {
            CHECK(d.playTrack(1));
            Audio a(d, 20);                       // eighty sectors last 7 ms, not 1: no real end
            for (int i = 0; i < 2000; ++i) {
                CHECK(d.seekTo(38.9));            // eighty sectors: read at once, long to hear
                std::this_thread::sleep_for(std::chrono::microseconds(150 + i % 200));
                CHECK(d.seekTo(5.0));
                std::this_thread::sleep_for(std::chrono::microseconds(100));
            }
            std::printf("back from the tail: %d false ends, %d real ones\n", a.ended.load(), a.over.load());
            CHECK(a.ended.load() == 0);
        }
        d.stop();

        // 11. Half of what was asked for, with the audio callback's format of the disc.
        {
            io2.st->short_at.store(A + 20);       // the second read of the track
            CHECK(d.playTrack(1));
            port::sleepMs(100);
            std::vector<int16_t> v;
            for (int i = 0; i < 60; ++i) readChunk(d, v);
            size_t i = 0;
            while (i < v.size() && v[i] == 0) ++i;
            long wrong = 0;
            for (uint64_t k = 0; k < 60ull * SLOTS_PER_SECTOR && i < v.size(); ++k, ++i) {
                const uint64_t s = k / SLOTS_PER_SECTOR;
                if (v[i] != (int16_t)(A + s)) ++wrong;
            }
            std::printf("short read: %ld wrong samples\n", wrong);
            CHECK(wrong == 0);
            io2.st->short_at.store(0xFFFFFFFFu);
        }
        d.close();
    }

    if (g_fail == 0) { std::printf("cd_pipeline_test: ALL PASS\n"); return 0; }
    std::printf("cd_pipeline_test: %d FAILURE(S)\n", g_fail);
    return 1;
}
