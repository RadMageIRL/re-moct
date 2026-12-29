#pragma once

// ─── LocalFileSource ──────────────────────────────────────────────────────────
// Local-file playback source (Phase 2 slice B) - the third core::ISource
// implementation. Extracted from AudioManager, where the file path lived as
// inline state (ma_decoder decoder_/next_decoder_ + free functions): the
// decoder, the open/prime sequence, TagLib metadata, the seek-with-prime logic,
// and the cursor now live here. The decoder is opened at a fixed heap address
// for the object's whole life - the audio-thread track swap in AudioManager is
// a pointer move, no longer a by-value copy of a library struct.
//
// Threading contract (inherited from the baseline it was extracted from):
//   - open()/close()/seekTo()/seekToFrame() are main-thread calls, made only in
//     device-stopped windows (AudioManager's discipline; ma_device_stop/start
//     are the fences) - EXCEPT seekToFrame(0), which the audio thread calls on
//     the repeat-one path exactly as the baseline seeked decoder_ there.
//   - readFrames()/positionSec() are called from the audio callback;
//     positionSec() is also read from other threads: it takes a count that the
//     reading thread publishes, never the decoder's own. AudioManager's
//     retirement scheme keeps the object alive for it.
//
// File-specific surface (open/info/path/channels/sampleRate/seekToFrame) is
// deliberately NOT part of core::ISource - the approved open()/metadata
// exclusions; metadata is upfront TagLib and stays a concrete accessor.
//
// REGIONS (CUE virtual tracks). open() also takes a path of the form
// <container>#cue=NN (CuePath.h). The source then plays the region
// [start, end) of the physical file the cue sheet names, in 44100 Hz output
// frames, and every position this class reports or takes is relative to the
// start of the region: frame 0 is the first frame of the track, a short read
// is the end of the track. To AudioManager it is an ordinary file that happens
// to be short, so the callback, the gapless splice and the crossfade need to
// know nothing about it and were not changed for it.
//
// The region counts its own frames (cur_) instead of asking the decoder, so a
// boundary is exact whatever a backend's seek rounds to.
//
// ONE DECODER FOR ADJACENT TRACKS. openContinuing() makes the source of the
// track that follows `prev` in the same file WITHOUT opening the file again:
// it takes a second reference to prev's decoder and does not touch it. When
// prev has delivered its last frame the decoder stands exactly at this
// region's first frame, and the splice that AudioManager already performs
// (rest of the buffer from the next source) reads on from there. Nothing is
// reopened, reseeked or primed at the boundary, so the samples around it are
// the ones a plain decode of the whole file gives. The decoder lives until
// the last source that refers to it is freed, which is always the main thread.
// Never used while a crossfade is configured: a crossfade reads both sources
// in one callback, which one decoder can not serve.

#include "core/ISource.h"
#include "TrackInfo.h"
#include "SincResampler.h"
#include "miniaudio.h"   // declarations only - MINIAUDIO_IMPLEMENTATION lives in AudioManager.cpp

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

class LocalFileSource : public core::ISource {
public:
    LocalFileSource() = default;
    ~LocalFileSource() override { close(); }
    LocalFileSource(const LocalFileSource&)            = delete;
    LocalFileSource& operator=(const LocalFileSource&) = delete;

    // Open the file: decoder (forced f32/2ch/44100, FDK-AAC custom backend) +
    // bad-first-frame priming + TagLib metadata into info(). Returns false if
    // the decoder can't be opened or reports a zero format (the baseline
    // play()-path guard). Main thread, device stopped.
    // `path` may be a CUE virtual path: then the region is resolved through
    // cue::resolve, the decoder is opened on the physical file and positioned
    // at the first frame of the region. False as well when the sheet, the track
    // or its audio file is not there.
    bool open(const std::string& path);

    // The track that follows `prev` in the same physical file, on prev's
    // decoder (see the header comment). False, with nothing changed, unless
    // `path` is a virtual track whose region starts exactly where prev's ends.
    // Main thread; reads only what prev fixed when it was opened.
    bool openContinuing(const LocalFileSource& prev, const std::string& path);

    bool isRegion()      const { return region_; }
    bool sharesDecoder() const { return shared_; }   // made by openContinuing

    const TrackInfo&   info() const { return info_; }   // TagLib metadata, upfront
    const std::string& path() const { return path_; }
    uint32_t channels()   const { return core_ ? core_->dec.outputChannels   : 0; }  // always 2 (forced)
    uint32_t sampleRate() const { return core_ ? core_->rate : 0; }  // always 44100 (converted)

    // RAW seek, no reservoir priming - the baseline's repeat-one loop
    // (ma_decoder_seek_to_pcm_frame(0) on the audio thread) and the setDevice
    // playback-restart use exactly this shape. In a region `frame` counts from
    // the start of the region.
    void seekToFrame(uint64_t frame);

    // ── core::ISource ────────────────────────────────────────────────────────
    // Pull-decoded source: returns the frames actually produced; a short return
    // means end-of-source (the caller pads the remainder), per the contract.
    uint32_t readFrames(float* dst, uint32_t frame_count) override;
    core::SourceCaps caps() const override {
        return { .seekable = true, .finite = true, .live = false };
    }
    double positionSec() const override;   // decoder cursor / rate (baseline math)
    double durationSec() const override {  // TagLib duration - deliberately NOT the
        return (double)info_.duration_sec; // decoder length (no-Xing cursor race,
    }                                      // the baseline cached_duration_ decision)
    bool   seekTo(double seconds) override;  // seek + ~180ms decode-discard prime
    void   close() override;

private:
    // The decoder, at a fixed heap address for as long as any source refers to
    // it. Uninitialised by the last owner going away.
    struct Core {
        ma_decoder    dec {};                 // f32, stereo, at the rate of the file
        bool          ready = false;
        uint32_t      rate  = 0;              // what comes out of read()
        SincResampler rs;                     // only when the file has another rate
        std::atomic<uint64_t> at { 0 };       // next frame of read(), in frames of rate; written by whoever decodes

        uint64_t read(float* dst, uint64_t frames);
        // The next frame is `frame`. warm: so many seconds before it are decoded and thrown away.
        void     seek(uint64_t frame, double warm = 0);
        uint64_t cursor() const;
        bool     length(uint64_t& frames);
        ~Core() { if (ready) ma_decoder_uninit(&dec); }
        Core() = default;
        Core(const Core&)            = delete;
        Core& operator=(const Core&) = delete;
    };
    bool primedSeekAbs(uint64_t frame);   // absolute file frame, with the 180 ms prime

    std::shared_ptr<Core> core_;
    bool        ready_ = false;
    TrackInfo   info_;
    TrackInfo   file_info_;               // the tags of the physical file, before any sheet
    std::string path_;

    // Region state. Fixed by open(); only cur_ changes afterwards.
    bool        region_  = false;
    bool        shared_  = false;         // decoder taken from the previous track
    bool        align_pending_ = false;   // shared_: check the decoder stands at start_ on the first read
    uint64_t    start_   = 0;             // first frame of the region in the file
    uint64_t    end_     = 0;             // one past the last; 0 = to the end of the file
    std::atomic<uint64_t> cur_ { 0 };     // next frame to be read, absolute in the file
};
