#include "CDSource.h"
#include "drive_offsets.h"   // full AccurateRip drive-offset DB (4885 drives)

// port::sleepMs ONLY for the reader-thread pacing (expands to the baseline
// ::Sleep on Windows) — ALL device access goes through the core::ICdIo seam
// (src/platform/win/CdIoWin.cpp; Linux SG_IO sibling at Phase 3 slice 6).
#include "PortUtil.h"

#include <cstring>
#include <cmath>
#include <algorithm>
#include <cctype>

// ─── Open / Close ─────────────────────────────────────────────────────────────

bool CDSource::open(const std::string& drive_letter) {
    close();
    drive_letter_ = drive_letter;
    last_open_fail_ = OpenFail::None;   // records WHY open fails (Slice 3 re-gate)

    // Open raw device via the seam (production default: core::cdio() — Windows
    // IOCTL transport; tests inject a fake through the ctor)
    core::ICdIo& io = io_ ? *io_ : core::cdio();
    dev_ = io.open(drive_letter);
    if (!dev_) { last_open_fail_ = OpenFail::DeviceOpen; return false; }

    // Query drive model and look up AccurateRip read offset
    drive_model_          = dev_->model();
    drive_offset_samples_ = lookupDriveOffset(drive_model_);

    // Read Table of Contents
    core::CdToc toc;
    if (!dev_->readToc(toc)) {
        dev_.reset();
        last_open_fail_ = OpenFail::TocRead;
        return false;
    }

    tracks_.clear();
    data_track_frames_.clear();
    full_leadout_frame_ = 0;
    int first = toc.first;
    int last  = toc.last;

    // Guard against a malformed TOC: entries has core::CdToc::SLOTS (100) slots,
    // and the lead-out for an N-track disc sits at index N, so N must be <= 99.
    // first/last are uint8_t from the drive, so a corrupt disc could report
    // values that would over-read the array below.
    if (first < 1)  first = 1;
    if (last  > 99) last  = 99;
    if (last < first) {
        dev_.reset();
        last_open_fail_ = OpenFail::TocRead;   // malformed TOC = no readable disc
        return false;
    }

    // Helper: convert MSF address to LBA (sectors from disc start)
    // CdTocEntry::msf = {minutes, seconds, frames}
    auto msf_to_lba = [](const uint8_t msf[3]) -> uint32_t {
        return (uint32_t)(msf[0]) * 60 * 75
             + (uint32_t)(msf[1]) * 75
             + (uint32_t)(msf[2]);
        // Note: do NOT subtract 150 here — Windows TOC addresses
        // are already absolute (include the 2s lead-in).
        // We subtract 150 when computing the read offset to get
        // the actual audio data start.
    };

    // ── Capture data tracks from TOC (for CDDB computation and disc ID) ──
    for (int t = first; t <= last; ++t) {
        auto& te = toc.entries[t - 1];
        if ((te.control & 0x04) != 0)
            data_track_frames_.push_back(msf_to_lba(te.msf));
    }

    for (int t = first; t <= last; ++t) {
        auto& te = toc.entries[t - 1];
        // Skip data tracks (control bit 4 set = data)
        if ((te.control & 0x04) != 0) continue;

        uint32_t start = msf_to_lba(te.msf);
        uint32_t end   = msf_to_lba(toc.entries[t].msf); // next track or leadout

        uint32_t len = (end > start) ? (end - start) : 0;

        CDTrack ct;
        ct.number       = t;
        ct.start_frame    = start;
        ct.length_lba   = len;
        ct.duration_sec = (int)(len / 75);
        tracks_.push_back(ct);
    }

    if (tracks_.empty()) {
        dev_.reset();
        last_open_fail_ = OpenFail::NoAudioTracks;
        return false;
    }

    // The hidden track, if this disc has one. Built here, once, from the TOC
    // alone - no read, no spin-up - and held as a synthetic entry so that
    // playTrack, seekTo, positionSec and durationSec all find it through the
    // same lookup they use for every other track, instead of each growing its
    // own "unless it is track 0" branch. Four special cases would be four
    // chances to disagree.
    has_htoa_ = false;
    if (const auto span = htoa::span(tracks_.front().lba())) {
        htoa_track_ = CDTrack{};
        htoa_track_.number       = 0;
        htoa_track_.start_frame  = kMsfLeadIn;      // lba() == 0: the disc's start
        htoa_track_.length_lba   = span->sectors;
        htoa_track_.duration_sec = (int)(span->sectors / htoa::kSectorsPerSecond);
        has_htoa_ = true;
    }



    // Standard TOC leadout = toc.entries[last] (first track after last)
    full_leadout_frame_ = msf_to_lba(toc.entries[last].msf);

    // For multi-session discs (Enhanced CD / CD Extra), get the last session
    // leadout via the seam's last-session query — more reliable than FULL_TOC.
    uint8_t last_sess_first = 0;
    if (dev_->lastSessionFirstTrack(last_sess_first) && last_sess_first > 1) {
        // There is a second session — read its TOC to get the real leadout
        core::CdToc toc2;
        if (dev_->readToc(toc2)) {
            // toc2 may return same as toc1 on some drives; take the larger leadout
            int last2 = toc2.last;
            uint32_t lo2 = msf_to_lba(toc2.entries[last2].msf);
            if (lo2 > full_leadout_frame_)
                full_leadout_frame_ = lo2;
            // Also capture any data tracks from session 2 not in session 1
            for (int t = toc2.first; t <= last2; ++t) {
                auto& te2 = toc2.entries[t - 1];
                uint32_t lba2 = msf_to_lba(te2.msf);
                if ((te2.control & 0x04) != 0) {
                    // Only add if not already in list
                    bool already = false;
                    for (uint32_t d : data_track_frames_) if (d == lba2) { already = true; break; }
                    if (!already) data_track_frames_.push_back(lba2);
                }
            }
        }
    }

    // Reset read speed to max (canonical CDROM_SET_SPEED via the seam) — a
    // RESURRECTED dead call, not a new one: the baseline attempted exactly this
    // here, but its hand-rolled 6-byte struct was rejected by cdrom.sys with
    // ERROR_BAD_LENGTH (probe-confirmed in slice 8) — a lifelong silent no-op,
    // dropped then for parity and adopted canonically now as its own decided
    // change. 0xFFFF = the baseline author's stated intent, CDRipper's own
    // restore convention, and most drives' unset default — so the common
    // fresh-open case sounds as it always has; what changes is determinism in
    // the pathological one (e.g. a rip aborted mid-Pass-2 no longer leaves the
    // drive at 10x). Fire-and-forget, as everywhere.
    dev_->setSpeed(0xFFFF);
    // Enhanced CD track length correction is done lazily in CDRipper at rip time.

    ring_.resize(RING_SIZE, 0);
    return true;
}

void CDSource::close() {
    data_track_frames_.clear();
    full_leadout_frame_ = 0;
    stop();
    dev_.reset();
    tracks_.clear();
    media_removed_.store(false);
    dropRing();
}

// ─── Playback ─────────────────────────────────────────────────────────────────

bool CDSource::playTrack(int track_number) {
    // 0 is the hidden track; 1..n are the disc's own. One lookup for both.
    const CDTrack* ct = trackByNumber(track_number);
    if (!ct) return false;

    // Signal reader to stop and wait for it. The drive may be in the middle of a read:
    // the old track is not heard on until it has finished.
    flushing_.store(true);
    reader_stop_.store(true);
    if (reader_thread_.joinable()) reader_thread_.join();

    // Now safe to reset everything — audio callback outputs silence
    // while current_track_ is kNoTrack (between stop and start)
    current_track_.store(kNoTrack);  // silence the callback across the switch
    read_to_end_.store(false);       // before the ring is emptied: empty is not over
    dropRing();
    heardFrom(ct->lba());

    // Set new track params
    current_track_.store(track_number);
    // READ ADDRESSES: current_lba_/track_end_lba_ feed readSectors, so they are
    // LBA, not ATIME. Storing start_frame here is what made CD playback begin
    // 2.00 s into every track (F0-S1).
    current_lba_.store(ct->lba());
    track_end_lba_.store(ct->lba() + ct->length_lba);

    // Start fresh
    playing_.store(true);
    paused_.store(false);
    reader_stop_.store(false);
    media_removed_.store(false);
    unread_.store(0);
    flushing_.store(false);

    reader_thread_ = std::thread(&CDSource::readerWorker, this);
    return true;
}

void CDSource::stop() {
    current_track_.store(kNoTrack);  // first, so the callback stops signalling track_ended
    reader_stop_.store(true);
    playing_.store(false);
    if (reader_thread_.joinable()) reader_thread_.join();
}

// ─── Background reader thread ─────────────────────────────────────────────────

void CDSource::readerWorker() {
    static constexpr int BUF_SECTORS = SECTORS_PER_READ;
    static constexpr int BUF_BYTES   = SECTOR_BYTES * BUF_SECTORS;
    // This much still to be heard, and there is time to ask the drive again.
    static constexpr int PATIENCE = 44100 * 2;
    std::vector<uint8_t> buf(BUF_BYTES);
    uint32_t dead    = 0;       // sectors given up on, one after the other
    uint32_t careful = 0;       // up to here one sector at a time: the block failed as a whole
    bool     begun   = false;   // the first block of this place is in the ring

    while (!reader_stop_.load()) {
        if (paused_.load()) { port::sleepMs(20); continue; }

        uint32_t lba = current_lba_.load();
        if (lba >= track_end_lba_.load()) {
            // Read, not yet heard: isPlaying() stays true until the ring is empty.
            read_to_end_.store(true);
            break;
        }

        uint32_t remaining = track_end_lba_.load() - lba;
        int      count     = lba < careful ? 1 : (int)std::min((uint32_t)BUF_SECTORS, remaining);
        if (count == 0) break;

        // Throttle if ring is more than half full, and never write over what the audio
        // callback has not let go of: after a jump that is more than there is to hear.
        if (ringAvailable() > RING_SIZE / 2 || ringRoom() < count * SECTOR_SAMPLES * 2) {
            port::sleepMs(10);
            continue;
        }

        const int got = readSectors(lba, count, buf.data());
        if (got > 0) {
            // A drive can answer with less than it was asked for. What came is heard, and
            // the next read asks for the rest.
            dead = 0;
            if (lba + (uint32_t)got >= careful) begun = true;      // a damaged start is read with care to the end of its block
            ringWrite(reinterpret_cast<const int16_t*>(buf.data()), got * SECTOR_SAMPLES * 2);
            current_lba_.store(lba + (uint32_t)got);
            continue;
        }

        const bool media_ok = dev_ && dev_->mediaPresent();
        // Again, sector by sector: one bad place does not cost the sectors around it. Only
        // while there is something to hear, or before anything is: a wait that nobody hears.
        const bool time = !begun || ringAvailable() >= PATIENCE;
        if (media_ok && lba >= careful && time) {
            careful = lba + (uint32_t)count;
            port::sleepMs(50);
            continue;
        }
        if (lba < careful && !time) count = (int)(careful - lba);   // no time for the rest of the block
        dead += (uint32_t)count;
        if (!media_ok || dead >= (uint32_t)BUF_SECTORS * 10) {
            // Drive ejected or unreadable - hard stop
            // Flush ring so callback outputs silence immediately
            dropRing();
            current_track_.store(kNoTrack);
            playing_.store(false);
            media_removed_.store(true);
            break;
        }

        // Given up on: silence, and it is counted (unreadSectors), so that it can be said.
        std::memset(buf.data(), 0, (size_t)count * SECTOR_BYTES);
        ringWrite(reinterpret_cast<const int16_t*>(buf.data()), count * SECTOR_SAMPLES * 2);
        unread_.fetch_add((uint32_t)count);
        current_lba_.store(lba + (uint32_t)count);
        port::sleepMs(50);
    }
}

bool CDSource::seekTo(double seconds) {
    if (current_track_.load() == kNoTrack) return false;
    // Find track start LBA
    // LBA: target_lba below becomes current_lba_, a read address (F0-S1).
    const CDTrack* cur = trackByNumber(current_track_.load());
    uint32_t track_start = cur ? cur->lba() : 0;

    // Calculate target LBA: 75 sectors per second (truncation == the old int form)
    uint32_t target_lba = track_start + (uint32_t)(seconds * 75);
    uint32_t track_end = track_end_lba_.load();
    if (track_end > 0 && target_lba >= track_end) target_lba = track_end - 1;

    // Stop reader, flush ring, seek, restart. Silence from here on: the reader may
    // have to wait for the drive, and the old place is not heard on meanwhile.
    flushing_.store(true);
    reader_stop_.store(true);
    if (reader_thread_.joinable()) reader_thread_.join();

    // A seek back out of the last second is allowed, so the track is not over because
    // the ring is empty now: the flag goes first (isPlaying).
    read_to_end_.store(false);
    dropRing();
    heardFrom(target_lba);

    current_lba_.store(target_lba);
    reader_stop_.store(false);
    flushing_.store(false);
    reader_thread_ = std::thread(&CDSource::readerWorker, this);
    return true;
}

int CDSource::readSectors(uint32_t lba, int count, uint8_t* buf) {
    // Plain CDDA read, no C2 (playback path). The RAW_READ_INFO shape — including
    // the Windows 2048-byte DiskOffset scale quirk — lives in the seam impl.
    const std::size_t want = (std::size_t)SECTOR_BYTES * count;
    std::size_t got = 0;
    if (!dev_ || !dev_->readRaw(lba, (uint32_t)count, false, buf, want, got)) return 0;
    return (int)(std::min(got, want) / SECTOR_BYTES);
}

// ─── Audio callback interface ─────────────────────────────────────────────────

uint32_t CDSource::readFrames(float* dst, uint32_t frame_count) {
    if (current_track_.load() == kNoTrack || paused_.load() || flushing_.load()) {
        std::memset(dst, 0, frame_count * 2 * sizeof(float));
        return frame_count;
    }

    int samples_needed = (int)frame_count * 2;
    std::vector<int16_t> tmp(samples_needed, 0);
    ringRead(tmp.data(), samples_needed);

    for (int i = 0; i < samples_needed; ++i)
        dst[i] = (float)tmp[i] / 32768.0f;

    return frame_count;
}

// ─── Position ─────────────────────────────────────────────────────────────────

double CDSource::positionSec() const {
    if (current_track_.load() == kNoTrack) return 0.0;
    if (const CDTrack* t = trackByNumber(current_track_.load())) {
        // What has been HEARD: how far the callback is in the ring. Not current_lba_: the
        // reader is up to 1.6 s ahead of it, and a jump counted from there went too far.
        // lba(), not start_frame, which would report a position 2.00 s too high.
        const uint64_t r = std::max(ring_read_.load(std::memory_order_acquire),
                                    ring_drop_.load(std::memory_order_acquire));
        const int64_t samples = heard_origin_.load(std::memory_order_acquire) + (int64_t)r
                              - (int64_t)t->lba() * SECTOR_SAMPLES * 2;
        return (double)std::max<int64_t>(samples, 0) / (44100.0 * 2);
    }
    return 0.0;
}

double CDSource::durationSec() const {
    if (const CDTrack* t = trackByNumber(current_track_.load()))
        return (double)t->duration_sec;
    return 0.0;
}

// ─── Ring buffer ──────────────────────────────────────────────────────────────

int CDSource::ringAvailable() const {
    // The two lower positions first: the write position only grows, so it is never
    // behind them.
    const uint64_t r = std::max(ring_read_.load(std::memory_order_acquire),
                                ring_drop_.load(std::memory_order_acquire));
    return (int)(ring_write_.load(std::memory_order_acquire) - r);
}

int CDSource::ringRoom() const {
    return RING_SIZE - (int)(ring_write_.load(std::memory_order_relaxed)
                             - ring_read_.load(std::memory_order_acquire));
}

void CDSource::dropRing() {
    ring_drop_.store(ring_write_.load(std::memory_order_acquire), std::memory_order_release);
}

void CDSource::heardFrom(uint32_t lba) {
    // The reader has stopped and the ring is empty: its next sample is the first of this
    // sector. Everything after it follows without a gap, unreadable sectors as silence,
    // so one number turns a position in the ring into a place on the disc.
    heard_origin_.store((int64_t)lba * SECTOR_SAMPLES * 2
                        - (int64_t)ring_write_.load(std::memory_order_acquire), std::memory_order_release);
}

void CDSource::ringWrite(const int16_t* data, int samples) {
    // Only called from reader thread — no concurrent writers
    const uint64_t w = ring_write_.load(std::memory_order_relaxed);
    int at = (int)(w % RING_SIZE);
    for (int i = 0; i < samples; ++i) {
        ring_[at] = data[i];
        if (++at == RING_SIZE) at = 0;
    }
    ring_write_.store(w + (uint64_t)samples, std::memory_order_release);
}

int CDSource::ringRead(int16_t* dst, int samples) {
    // Called from audio callback - no mutex, lock-free. It is the only one that writes
    // ring_read_, also after a jump: then it steps over what is not to be heard.
    const uint64_t r = std::max(ring_read_.load(std::memory_order_relaxed),
                                ring_drop_.load(std::memory_order_acquire));
    const uint64_t w = ring_write_.load(std::memory_order_acquire);
    const int n = (int)std::min<uint64_t>((uint64_t)samples, w - r);
    int at = (int)(r % RING_SIZE);
    for (int i = 0; i < n; ++i) {
        dst[i] = ring_[at];
        if (++at == RING_SIZE) at = 0;
    }
    ring_read_.store(r + (uint64_t)n, std::memory_order_release);
    return n;
}

// ─── Drive offset lookup ──────────────────────────────────────────────────────
// (Model query moved behind the seam — dev_->model(); the offset lookup below is
// pure logic and stays consumer-side.)

int CDSource::lookupDriveOffset(const std::string& model) {
    if (model.empty()) return 0;
    std::string m = model;
    std::transform(m.begin(), m.end(), m.begin(),
                   [](unsigned char c){ return (char)std::toupper(c); });

    static const struct { const char* key; int offset; } kTable[] = {
        { "ASUS BW-16D1HT",          +6   },
        { "ASUS BC-12D2HT",          +6   },
        { "ASUS DRW-24D5MT",         +6   },
        { "ASUS DRW-24F1ST",         +6   },
        { "ASUS DRW-24B1ST",         +6   },
        { "LG BH16NS55",             +6   },
        { "LG BH16NS40",             +6   },
        { "LG WH16NS60",             +6   },
        { "LG WH16NS40",             +6   },
        { "LG GH24NSB0",             +6   },
        { "LG GH24NSD1",             +6   },
        { "LG GH22NS",               +6   },
        { "LG GSA-H",                +6   },
        { "PIONEER BD-RW BDR-209",   +30  },
        { "PIONEER BD-RW BDR-212",   +30  },
        { "PIONEER DVD-RW DVR-",     +30  },
        { "PIONEER DVD-ROM DVD-",    +30  },
        { "PLDS DVD-RW DH-16ABS",    +667 },
        { "PLDS DVD-RW DU-8A5LH",   +48  },
        { "LITE-ON DVDRW",           +6   },
        { "LITE-ON DVD",             +6   },
        { "LITEON",                  +6   },
        { "TSSTcorp CDDVDW SH-",     +6   },
        { "TSSTcorp CDDVDW SN-",     +6   },
        { "SAMSUNG DVD",             +6   },
        { "PLEXTOR PX-B940SA",       +30  },
        { "PLEXTOR PX-",             +30  },
        { "SONY DVD RW DRU-",        +6   },
        { "SONY DVD RW DW-",         +6   },
        { "OPTIARC DVD RW AD-",      +6   },
        { "MATSHITA DVD-RAM UJ",     +667 },
        { "MATSHITA BD-MLT UJ",      +667 },
        { "HL-DT-ST DVDRW GHD3N",    +6   },  // your specific drive - AR DB offset
        { "HL-DT-ST DVDRAM GH24",    +6   },
        { "HL-DT-ST DVDRAM GH22",    +6   },
        { "HL-DT-ST DVD+-RW",        +6   },
        { "HL-DT-ST BD-RE",          +6   },
        { "HL-DT-ST",                +6   },  // catch-all for all LG/HLDS laptop drives
        { "VIRTUAL",                 +0   },
    };

    for (const auto& e : kTable) {
        std::string key = e.key;
        std::transform(key.begin(), key.end(), key.begin(),
                       [](unsigned char c){ return (char)std::toupper(c); });
        if (m.find(key) != std::string::npos)
            return e.offset;
    }

    // Not in the hand-tuned overrides above — fall back to the full AccurateRip
    // drive-offset database (4885 drives) in drive_offsets.h. The :: qualifier
    // calls the free function there, NOT this member (same name, different scope).
    return ::lookupDriveOffset(model);
}

