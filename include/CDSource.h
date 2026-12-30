#pragma once

// Slice 8: device access goes through the core::ICdIo seam — this header is
// platform-clean (no <windows.h>/<ntddcdrm.h>; AudioManager/UIManager and friends
// no longer inherit Windows from this path).
#include "core/ICdIo.h"
#include "core/ISource.h"   // Phase 2 slice A: the internal Source interface
#include "HtoaSpan.h"       // hidden track one audio: TOC-only detection + span

#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include <mutex>

// ─── The MSF/LBA origin ───────────────────────────────────────────────────────
// MMC-3 Table 333 (p.282):  LBA = (M x 60 + S) x 75 + F - 150
// i.e. LBA 0 IS MSF 00:02:00. A drive's READ TOC (MSF=1) reports ATIME - the
// ABSOLUTE frame, which includes this 150-frame lead-in - while every read
// command (READ CD 0xBE Starting LBA, and Windows' RAW_READ DiskOffset/2048)
// addresses the disc in LBA. The two differ by exactly this constant, always.
//
// THIS IS NOT THE SAME 150 AS `AR_PREGAP` (CDRipper.cpp). That one is
// AccurateRip's disc-ID origin - AR offsets are LSNs - and is settled
// (HydrogenAudio 97603). Two different transforms that happen to share a
// number, and that coincidence is exactly what hid the read-addressing defect
// for the project's entire life. Say which one you mean at every site.
inline constexpr uint32_t kMsfLeadIn = 150;

// ─── CD Track info ────────────────────────────────────────────────────────────
struct CDTrack {
    int      number;       // 1-based track number
    // ATIME: the ABSOLUTE frame, straight from the drive's MSF TOC, INCLUDING
    // the 150-frame lead-in. This is what the CDDB and MusicBrainz disc IDs are
    // built from. It is NOT an address you can hand to a read command - use
    // lba(). The field was called `start_lba` while holding this value, which is
    // the one-value-two-meanings shape that produced a 2-second read offset on
    // every rip and every playback.
    uint32_t start_frame;
    uint32_t length_lba;   // length in sectors - a DIFFERENCE, identical in both spaces
    int      duration_sec; // approximate duration

    // The Red Book LBA: what every device read must address (MMC-3 Table 333).
    uint32_t lba() const { return start_frame - kMsfLeadIn; }
};

// ─── CDSource ─────────────────────────────────────────────────────────────────
// Reads Red Book audio sectors from an optical drive via the core::ICdIo seam,
// converts to float PCM, and feeds a ring buffer consumed by the audio callback.
// Completely isolated from the existing ma_decoder path.
//
// Implements core::ISource (the playback-feed facet). The CD-specific surface —
// open(drive)/playTrack (a disc is a CONTAINER of tracks), TOC, drive offset/
// model, stopReader, media checks — deliberately stays concrete beside the
// interface: CDRipper and UIManager consume it via AudioManager::cdSource().

class CDSource : public core::ISource {
public:
    static constexpr int    SECTOR_BYTES   = 2352;   // raw Red Book sector
    static constexpr int    SECTOR_SAMPLES = 588;    // 2352 / 4 (16-bit stereo)
    static constexpr int    SECTORS_PER_READ = 20;   // read chunk size
    static constexpr int    RING_SECTORS   = 200;    // ~3.4s buffer

    // Ctor injection (slice-6/7 pattern): tests pass a fake; nullptr = production
    // default core::cdio(), resolved at open() (link-time bridge, no setCdio()).
    explicit CDSource(core::ICdIo* io = nullptr) : io_(io) {}
    ~CDSource() { close(); }

    // Open drive (e.g. "D"). Returns false if no audio CD found.
    bool open(const std::string& drive_letter);
    void close() override;

    // Why the last open() failed (Slice 3 re-gate). Lets callers discriminate a
    // transient device blip from a confirmed no-disc condition:
    //   DeviceOpen    - the OS device handle couldn't be acquired (busy /
    //                   contention, e.g. right after WASAPI uninit->init). NOT
    //                   proof the tray is empty.
    //   TocRead       - handle opened but the TOC was unreadable/malformed: the
    //                   drive answered and there is no readable disc.
    //   NoAudioTracks - TOC read fine but held no audio tracks (data-only disc).
    // TocRead/NoAudioTracks = confirmed "no audio disc present".
    enum class OpenFail { None, DeviceOpen, TocRead, NoAudioTracks };
    OpenFail lastOpenFail() const { return last_open_fail_; }

    bool isOpen()  const { return dev_ != nullptr; }
    // A track is over when it has been HEARD, not when it has been read: the
    // reader is done about 1.3 s before the last sample leaves the ring. The
    // reader's flag is asked first - once it is set, nothing more is written, so
    // an empty ring after it is really the end and not a drive that is late. It is
    // asked again after the ring: a jump out of the tail takes the flag back before
    // it empties the ring, so an empty ring with the flag still up is the end.
    bool isPlaying() const {
        return playing_.load() &&
               !(read_to_end_.load() && ringAvailable() == 0 && read_to_end_.load());
    }

    // TOC
    const std::vector<CDTrack>& tracks() const { return tracks_; }
    std::string driveLetter()    const { return drive_letter_; }
    // ABSOLUTE frames (ATIME), like CDTrack::start_frame - not read addresses.
    uint32_t    fullLeadoutFrame() const { return full_leadout_frame_; }
    const std::vector<uint32_t>& dataTrackFrames() const { return data_track_frames_; }

    // Returns sector offsets suitable for DiscID computation:
    // [track1_start, track2_start, ..., trackN_start, lead_out]
    //
    // IDENTITY, NOT ADDRESSES: the MusicBrainz DiscID algorithm is defined over
    // ABSOLUTE frames (its "offset" is LBA + 150), so these stay start_frame and
    // must NOT become lba(). Changing them moves every MusicBrainz DiscID.
    std::vector<uint32_t> tocOffsets() const {
        std::vector<uint32_t> offs;
        offs.reserve(tracks_.size() + 1);
        for (const auto& t : tracks_) offs.push_back(t.start_frame);
        // Lead-out = last track start + length
        if (!tracks_.empty())
            offs.push_back(tracks_.back().start_frame + tracks_.back().length_lba);
        return offs;
    }

    // "Nothing is playing." It used to be 0, which was fine for exactly as long
    // as no track could BE 0 - and then the hidden track arrived, which is
    // track 0 by every convention there is (cdparanoia addresses it as track 0,
    // MusicBrainz gives it position 0, CUERipper names it "00"). One value was
    // carrying two meanings and they had only ever agreed by accident.
    //
    // -1 because a track number is never negative, so no disc can collide with
    // it, and because every comparison that used to read `== 0` or `> 0` fails
    // loudly rather than quietly doing the wrong thing if one is missed.
    static constexpr int kNoTrack = -1;

    // Start playing a track. 0 is the hidden track ahead of track 1, where a
    // disc has one; 1..n are the disc's own tracks. Stops current playback first.
    bool playTrack(int track_number);
    void stop();
    void stopReader() {
        // Stop reader thread only — leaves the device open for ripping
        reader_stop_.store(true);
        playing_.store(false);
        if (reader_thread_.joinable()) reader_thread_.join();
        current_track_.store(kNoTrack);
        dropRing();
    }
    void pause(bool p) { paused_.store(p); }
    bool paused() const { return paused_.load(); }
    // Seek within the current track (double per core::ISource; the LBA math
    // truncates to whole 1/75s sectors exactly as the old int form did).
    // Returns false when nothing is playing.
    bool seekTo(double seconds) override;
    // Sectors of this track that the drive could not deliver. There is silence in their place.
    uint32_t unreadSectors() const { return unread_.load(); }
    bool mediaRemoved() const { return media_removed_.load(); }
    void clearMediaRemoved()  { media_removed_.store(false); }
    bool checkMedia() {
        // Non-blocking check — returns false if disc is gone/tray open
        if (!dev_) return false;
        bool ok = dev_->mediaPresent();
        if (!ok) media_removed_.store(true);
        return ok;
    }

    // Drive read offset in samples (from AccurateRip offset database).
    // Populated on open(). 0 = unknown/uncorrected.
    int         driveOffset() const { return drive_offset_samples_; }
    std::string driveModel()  const { return drive_model_; }
    // True only if the drive model was actually found in the offset table
    // (including explicit zero-offset entries like "VIRTUAL"). False means
    // the model wasn't recognized and driveOffset() is an unverified
    // fallback of 0, NOT a confirmed zero-offset drive.
    bool        driveOffsetKnown() const { return offset_known_; }

    // Called from audio callback — fills dst with float PCM frames.
    uint32_t readFrames(float* dst, uint32_t frame_count) override;

    // ── core::ISource (Phase 2 slice A) ─────────────────────────────────────
    // Seekable, finite, device-backed. Position/duration are per current track. The
    // position is that of the last sample heard; the duration is in whole seconds.
    core::SourceCaps caps() const override {
        return { .seekable = true, .finite = true, .live = false };
    }

    int    currentTrack()   const { return current_track_.load(); }
    // Does this disc hide a track ahead of track 1? TOC-only, known at open().
    bool   hasHtoa()        const { return has_htoa_; }
    // The one place a track number becomes a track. Returns the synthetic
    // hidden-track entry for 0, the TOC entry for 1..n, nullptr for anything
    // else - including 0 on a disc that has no hidden track, which is what
    // stops a stale row playing the front of an ordinary disc.
    const CDTrack* trackByNumber(int n) const {
        if (n == 0) return has_htoa_ ? &htoa_track_ : nullptr;
        for (const auto& t : tracks_) if (t.number == n) return &t;
        return nullptr;
    }
    double positionSec()    const override;
    double durationSec()    const override;

private:
    core::ICdIo*                     io_  = nullptr;  // injected; nullptr = core::cdio()
    std::unique_ptr<core::ICdDevice> dev_;
    std::string             drive_letter_;
    std::string             drive_model_;
    int                     drive_offset_samples_ = 0;
    uint32_t                full_leadout_frame_     = 0;  // includes all sessions
    std::vector<uint32_t>   data_track_frames_;              // data tracks for CDDB
    bool                    offset_known_         = false;
    OpenFail                last_open_fail_       = OpenFail::None;
    std::vector<CDTrack>    tracks_;

    // Playback state
    std::atomic<bool>       playing_        { false };
    std::atomic<bool>       read_to_end_    { false };  // the reader has delivered the whole track
    std::atomic<bool>       paused_         { false };
    std::atomic<bool>       reader_stop_    { false };
    std::atomic<bool>       media_removed_  { false };
    std::atomic<uint32_t>   unread_         { 0 };
    std::atomic<int>        current_track_  { kNoTrack };
    // Synthetic, never in tracks_: the TOC does not describe this audio, and
    // tracks_ IS the TOC - everything that counts a disc's tracks reads it.
    CDTrack                 htoa_track_     {};
    bool                    has_htoa_       { false };
    std::atomic<uint32_t>   track_end_lba_  { 0 };
    std::atomic<uint32_t>   current_lba_    { 0 };

    // Ring buffer (raw 16-bit stereo samples, interleaved). The three positions count
    // samples and only ever grow; the place in the ring is the position modulo its
    // size. Each is written by one side only, so no side can undo the other's step:
    //   ring_write_  the reader thread
    //   ring_read_   the audio callback, after it has copied: what lies before it may
    //                be written over
    //   ring_drop_   whoever changes the place on the disc: what lies before it is not
    //                to be heard any more
    // A jump used to set both ends to 0 while the callback was copying. The callback
    // then stored its own old position, and up to 2.7 s of the old place were heard.
    static constexpr int RING_SIZE = SECTOR_SAMPLES * RING_SECTORS * 2;
    std::vector<int16_t>    ring_;
    std::atomic<uint64_t>   ring_write_     { 0 };
    std::atomic<uint64_t>   ring_read_      { 0 };
    std::atomic<uint64_t>   ring_drop_      { 0 };
    // Place on the disc (samples from LBA 0) minus position in the ring, since the last jump.
    std::atomic<int64_t>    heard_origin_   { 0 };
    // A jump or a change of track is under way. The callback is silent, also while the
    // jump waits for a read of the drive to come back.
    std::atomic<bool>       flushing_       { false };

    // Background reader thread
    std::thread             reader_thread_;

    void readerWorker();
    int  readSectors(uint32_t lba, int count, uint8_t* buf);   // whole sectors from the first one on

    static int  lookupDriveOffset(const std::string& model);

    int  ringAvailable() const;                 // still to be heard
    void heardFrom(uint32_t lba);               // after a jump: what the next sample in the ring is
    int  ringRoom() const;                      // may be written
    void dropRing();                            // only while no reader thread writes
    void ringWrite(const int16_t* data, int samples);
    int  ringRead(int16_t* dst, int samples);
};

