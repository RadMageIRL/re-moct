#pragma once

// ─── StreamSource ─────────────────────────────────────────────────────────────
// Plays an HTTP/HTTPS audio stream (internet radio) completely isolated from the
// existing ma_decoder file path and from CDSource. A single producer thread pulls
// encoded bytes over WinINet, decodes them via a callback-driven ma_decoder, and
// feeds an int16 SPSC ring buffer that the audio callback drains as float PCM -
// the exact shape CDSource uses, so AudioManager can later branch on it the same way.
//
// Step 1 scope: headless. No UI, no ICY metadata, MP3 only (forced backend).
// Resamples whatever the station sends to a fixed 44100/stereo output.

// The ICY/continuous raw read loop is StreamSource-private transport,
// permanently outside the IHttp seam by design: raw WinINet on Windows
// (byte-verbatim baseline), and since Phase 3 slice 3 a curl CONNECT_ONLY +
// curl_easy_recv twin on Linux (StreamSource.cpp; design + correctness
// argument in docs/phase3-slice3-design.md). The HLS path is fully seam-routed
// and portable.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wininet.h>
#endif
#include <string>
#include <thread>
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <chrono>
#include <map>
#include <set>
#include <vector>
#include <memory>
#include <deque>

#include "SincResampler.h"
#include "miniaudio.h"   // declarations only - MINIAUDIO_IMPLEMENTATION lives in AudioManager.cpp
#include <fdk-aac/aacdecoder_lib.h>
#include "AudioSniff.h"   // what the bytes are
#include "TsAudio.h"      // audio out of MPEG-TS segments
#include "Mp4Audio.h"     // audio out of fragmented MP4 segments
#include "HlsPlaylist.h"  // the segments of a playlist, with their keys and maps
#include "OggAudio.h"     // Ogg: Vorbis, Opus, FLAC
#include "FlacFrames.h"
#include "PcmRing.h"
#include "StartClock.h"
#include "IHeartRadio.h"  // isolated iHeart now-playing service (HLS streams only)
#include "IHeartIdentity.h"  // probe-only minted anonymous profileId (A/B handshake identity)
#include "Id3NowPlaying.h"       // pure ID3 tag selection for plain HLS now-playing
#include "IHeartNowPlayingSM.h"  // pure now-playing reconciliation state machine
#include "core/IHttp.h"   // HLS manifest/segment one-shots go through the seam (slice 4)
#include "core/ISource.h" // Phase 2 slice A: the internal Source interface

class StreamSource : public core::ISource {
public:
    std::string nowPlaying() const;   // current ICY StreamTitle (empty if none)
    std::string currentArtUrl() const; // album-art URL for the committed song (digital iHeart only; "" otherwise)

    // ── HLS increment 1 (dev probe) ──────────────────────────────────────────
    // Standalone, no audio path: resolve master -> poll media playlist -> fetch
    // first segment, logging sizes + ADTS sync to %TEMP%\remoct-*.log ([stream]).
    // Call with the canonical zc####/hls.m3u8 URL. Remove once increment 2 wires
    // the pump into rawRead(). Returns true if the full chain resolved.
    bool hlsProbeTest(const std::string& master_url);
    // Fixed output format - matches the CD playback device so AudioManager's
    // streaming branch can mirror its CD branch (44100 Hz, stereo, float out).
    static constexpr int SAMPLE_RATE   = 44100;
    static constexpr int CHANNELS      = 2;
    static constexpr int RING_SECONDS  = 12;                                 // jitter buffer depth (effective cushion ~half this; producer backpressures at RING_SIZE/2)
    static constexpr int PREBUFFER_SEC = 3;                                  // fill before audio flows (per-tune-in latency; keep modest)
    static constexpr int RING_SIZE     = SAMPLE_RATE * CHANNELS * RING_SECONDS;
    static constexpr int PREBUFFER_SAMPLES = SAMPLE_RATE * CHANNELS * PREBUFFER_SEC;
    static constexpr int MORE_SAMPLES      = SAMPLE_RATE * CHANNELS * 3 / 4;  // so much more after every interruption ...
    static constexpr int MOST_SAMPLES      = SAMPLE_RATE * CHANNELS * 11 / 2; // ... up to this, which is below where the producer pauses
    static constexpr int FADE_IN_FRAMES    = SAMPLE_RATE / 2;                 // re-pin fade-in (~0.5s); ramps the new song in instead of a hard cut

    // The HTTP transport is INJECTED (Phase 4 slice c): in the plugin it is a
    // plugin::HostServiceHttp over the injected host services (the core::http()
    // global is unreachable from a loaded .so); in-tree host callers pass
    // core::http(). No default arg - an explicit ref keeps `grep core::http()
    // plugins/stream/ = 0`. iheart_ + the staging lane get the same transport.
    explicit StreamSource(core::IHttp& http)
        : http_(&http), iheart_(http) {}
    // Staging-lane constructor: a second instance the coordinator owns to prebuffer
    // a parallel session. is_lane_ stops it recursing (no staging-of-staging) and
    // suppresses the one global side-effect it would otherwise touch (the deep log).
    StreamSource(bool lane, core::IHttp& http)
        : http_(&http), iheart_(http) { is_lane_ = lane; }
    ~StreamSource() { close(); endWarms(true); }

    StreamSource(const StreamSource&)            = delete;
    StreamSource& operator=(const StreamSource&) = delete;

    // Begin streaming the given URL. Returns false if the initial connection
    // can't be opened. Audio does not flow until PREBUFFER_SEC has accumulated.
    // (Deliberately NOT part of core::ISource - the async-connect orchestration
    // around this slow call belongs to AudioManager.)
    // Another station was chosen, or none: an open() that is running comes back at once and fails.
    // Holds until it is taken back, which the host does before the next open().
    void cancelOpen(bool on);
    bool open(const std::string& url);

    // Prefer the iHeart web-player (ad-reduced "digital") rendition on the next
    // connect; falls back to the raw broadcast if the handshake fails. Set before
    // open()/reconnect. Thread-safe.
    void setPreferDigital(bool b) { prefer_digital_.store(b); }
    // A/B probe (deep-log only): use a minted anonymous profileId on the digital
    // handshake instead of today's minimal-anonymous param set. Read at hlsConnect
    // time so it can be flipped between reconnects; forced OFF unless the deep log is
    // enabled (probe context). Default false == shipped behavior. Thread-safe.
    void setProbeMinted(bool b) { probe_minted_.store(b); }
    // iHeart re-pin behaviour (F6): 0 = off (play through ads, no re-pin), 1 = on
    // (re-pin on every long break, the original behaviour), 2 = smart (ride out
    // short breaks, re-pin only long pods). Read live by the producer/SM, so a
    // change takes effect without a reconnect. Default smart. Thread-safe.
    void setRepinMode(int m) { repin_mode_.store(m); }
    void close() override;

    bool isOpen()     const { return producer_thread_.joinable(); }
    bool isPlaying()  const { return playing_.load(); }
    bool buffering()  const { return !prebuffered_.load(); }  // true while (re)filling
    bool isPrebuffered() const { return prebuffered_.load(); }   // staging-lane readiness probe
    bool edgeIsMusic()   const { return last_cls_.load() == 1; } // newest manifest seg is music (not ad)
    const char* edgeClsName() const {                            // human-readable edge class (for staging peek logs)
        switch (last_cls_.load(std::memory_order_relaxed)) {
            case 1: return "music"; case 2: return "ad"; case 3: return "other"; default: return "none";
        }
    }
    const std::string& url() const { return url_; }  // stream URL currently open ("" if none)
    void pause(bool p)      { paused_.store(p); }
    bool paused()     const { return paused_.load(); }
    // abi-cluster keep-draining: while a host recording is active, a playback
    // pause must not interrupt the broadcast pipeline - the three paused_
    // gates (readFrames silence short-circuit + both producers' network
    // freeze) are bypassed and the HOST mutes its output post-tap instead.
    // Off (the default, and for every pre-cluster host): pause behavior is
    // byte-for-byte the old contract.
    void setRecordActive(bool on) { record_active_.store(on); }

    // ── copy/remux tee (abi-cluster slice B) ─────────────────────────────────
    // A 2 MiB byte ring the producers memcpy the POST-TRANSPORT compressed
    // stream into when armed (ICY metaint stripped, HLS segment ID3 stripped -
    // the one tap sits in readAudio(), where every codec/mode converges before
    // any decoder). Disarmed cost is one relaxed atomic load; the producers
    // are network threads, never the audio callback. Overflow = drop-oldest:
    // the writer never stalls, the reader detects the lap, snaps to the live
    // tail, and reports a discontinuity (the muxer resyncs on the next frame
    // header - the same machinery the reconnect/re-pin discont uses).
    //
    // Threading: arm/disarm on the host/UI thread, readEncoded on the host's
    // recorder WORKER thread, teeWrite on the producer thread. tee_r_ is
    // reader-owned; setEncodedCapture(true) may reset it only because the
    // host contract arms BEFORE the worker starts pulling and disarms after
    // it stops (the beginRecording wrapper enforces that lifecycle).
    void setEncodedCapture(bool on);
    // Pull tee'd bytes. codec_out = REMOCT_CODEC_* value (what connect
    // decided); discont_out = 1 when a reconnect/re-pin/overflow boundary
    // occurred since the last read. Returns bytes copied (0 = nothing new or
    // disarmed). Never blocks.
    uint32_t readEncoded(uint8_t* dst, uint32_t cap,
                         int32_t* codec_out, int32_t* discont_out);
    // REMOCT_CODEC_* of the stream currently flowing (OTHER: Ogg and FLAC, which
    // cannot be copied frame by frame into a file); 0 before open()/after
    // close() (the fn reports what connect decided).
    int32_t encodedCaps() const;

    // What is being decoded right now. Everything is 0 until the decoder has given its
    // first frame, and again after a stop, a drop or a station change.
    struct StreamInfo {
        int protocol = 0;          // REMOCT_PROTO_*
        int codec    = 0;          // REMOCT_FORMAT_*
        int rate     = 0;          // Hz, as the codec delivers it, before our resampling
        int channels = 0;
        int kbps_measured = 0;     // from the frames
        int kbps_advertised = 0;   // from the server
    };
    // iHeart's number for the open station, 0 for every other. Any thread.
    long stationId() const { return station_id_.load(std::memory_order_acquire); }
    StreamInfo streamInfo() const { std::lock_guard<std::mutex> lk(info_mtx_); return info_; }

    // Seconds of wall-clock playback since the first sample left the ring.
    // (double per core::ISource; the stored value is whole seconds.)
    double positionSec() const override { return (double)position_sec_.load(); }
    // Last error string (set on hard failure). Empty == none.
    // "" while healthy; non-empty ONLY after a terminal failure (connect refused,
    // decoder init, or the reconnect budget exhausted). open() clears it, so
    // non-empty while the host is in stream mode means the stream is DEAD - not
    // slow, not retrying. That distinction is the one buffering() cannot make,
    // and it is why this is the signal the host polls for a lost stream.
    //
    // Guarded: written by the producer thread, read by the UI thread. It was an
    // unsynchronised std::string until the host started reading it - the kind of
    // race that survives every test and shows up as a corrupt toast once a month.
    std::string lastError() const {
        std::lock_guard<std::mutex> lk(error_mtx_);
        return last_error_;
    }

    // ── core::ISource (Phase 2 slice A) ─────────────────────────────────────
    // A live stream: not seekable, no known end/duration. Declared, not faked.
    core::SourceCaps caps() const override {
        return { .seekable = false, .finite = false, .live = true };
    }
    double durationSec() const override { return 0.0; }
    bool   seekTo(double) override { return false; }   // live edge only

    // Audio-callback contract - identical to CDSource::readFrames.
    // Fills dst with frame_count stereo float frames; outputs silence while
    // paused, buffering, or on underrun.
    uint32_t readFrames(float* dst, uint32_t frame_count) override;

private:
    enum class Codec { MP3, AAC, FLAC, Ogg, LOAS };         // LOAS: AAC that brings its configuration along
    static sniff::Kind kindOf(Codec c);
    static Codec       codecOf(sniff::Kind k);
    bool               copyable() const { return codec_ == Codec::MP3 || codec_ == Codec::AAC; }
    // The decoder in use. Written by the thread that owns the connection, read by the
    // recorder. The bytes decide; the declared type and the address are only hints.
    std::atomic<Codec>      codec_{ Codec::MP3 };

    // ── What the stream really carries ───────────────────────────────────────
    // All of this belongs to the thread that owns the connection: open() until the
    // producer starts, the producer after that.
    std::string             content_type_;         // as the server declared it
    std::string             why_;                  // why the last connect or detection failed
    std::string             fatal_;                // set: stop, and say this
    std::vector<uint8_t>    peek_;                 // read to find the format, played first
    size_t                  peek_pos_ = 0;
    bool                    peek_tee_ = true;      // the recorder has not had these bytes yet
    std::vector<uint8_t>    quiet_;                // read since the decoder last gave a frame
    size_t                  quiet_total_ = 0;
    uint32_t                quiet_ms_  = 0;
    bool                    quiet_over_ = false;   // this connection is given up
    bool                    heard_ = false;        // at least one frame since open()
    bool                    tried_other_ = false;
    bool                    restart_ = false;      // run the producer again with codec_
    int                     recovers_ = 0, reconnects_ = 0, wrong_ = 0, empty_segs_ = 0;
    int                     advertised_kbps_ = 0;
    bool                    icy_ = false;          // the server speaks ICY, not just HTTP
    double                  meas_bits_ = 0, meas_secs_ = 0;
    ts::Demux               ts_;
    mp4::Demux              mp4_;
    std::vector<uint8_t>    mp4_lead_;             // from the initialization section, goes in front of the first segment

    enum class Then { Go, Restart, Stop };
    bool connectAndDetect();
    bool detectFormat();
    void useKind(sniff::Kind k, size_t from, const char* how);  // decode quiet_ from there again, as k
    void judgeQuiet();
    // The decoder confirmed the format. bits and secs: what the frames held, 0 = count them.
    void frameHeard(int format, int rate, int channels, double bits = 0, double secs = 0);
    Then readEnded();
    void producerMain();
    bool nap(uint32_t ms);                         // false when stopped

    mutable std::mutex      info_mtx_;
    StreamInfo              info_;                 // what the UI shows; guarded
    std::atomic<long>       station_id_{0};
    void setInfo(const StreamInfo& i) { std::lock_guard<std::mutex> lk(info_mtx_); info_ = i; }

    // ── HLS state (increment 1: populated only by the probe; increment 2 wires
    //    it into the live producer via a rawRead() branch). Additive - none of
    //    the continuous-stream members above are affected. ───────────────────
    enum class Mode { Continuous, HLS };
    Mode                    mode_ = Mode::Continuous;   // set in open() (increment 2)

    struct HlsState {
        std::string master_url;               // canonical zc####/hls.m3u8 (persisted)
        std::string variant_url;              // tokenized media-playlist URL (session token lives here)
        bool        any_seq       = false;
        uint64_t    last_seq      = 0;        // highest EXT-X-MEDIA-SEQUENCE consumed
        int         target_dur_ms = 10000;    // from EXT-X-TARGETDURATION
        std::vector<hls::Segment> pending;    // not yet fetched; addresses resolved
        std::vector<uint8_t>     seg;         // current segment bytes (increment 2)
        size_t                   seg_pos = 0;
        uint32_t                 last_poll = 0;// port::tickMs of last media poll
        uint32_t                 last_new  = 0;// port::tickMs of the last poll that brought a segment
        bool                     ended     = false;  // #EXT-X-ENDLIST: nothing more will come
        std::string              map_uri;     // the initialization section the demuxer has
        hls::Range               map_range;
        bool                     jump     = false;  // segments were left out: the next one starts a new time line
        int                      missed   = 0;      // in a row, that the server did not have
    };
    HlsState                hls_;
    // A finished recording (an end tag when the station was opened) plays from its start, and
    // after a break in the connection it goes on behind the last segment that arrived.
    bool                    hls_first_   = true;   // no connection yet since open()
    bool                    hls_finite_  = false;
    bool                    hls_any_     = false;
    uint64_t                hls_got_     = 0;      // number of the last segment that arrived
    uint64_t                hls_denied_  = 0;      // highest one that was refused with HTTP 403

    bool hlsEnsureSession();                  // open hls_session_ (UA + timeouts) if needed
    bool hlsHttpGet(const std::string& url, std::string* out_text,
                    std::vector<uint8_t>* out_bytes, std::string* out_final_url,
                    const hls::Range& range = {});
    bool hlsResolveMaster();                  // GET master -> variant_url
    std::string hlsBuildDigitalUrl(const std::string& base, const std::string& minted_profile = "");  // append web-player params -> digital rendition URL (minted_profile "" == anon arm, byte-identical to shipped)
    bool hlsPollMedia();                      // GET variant -> append new segments to pending
    // With `pieces` it may return when the beginning is there; *pieces says so.
    bool hlsFetchSegment(const hls::Segment& s, std::vector<uint8_t>& out, bool* pieces = nullptr);
    core::HttpRequest hlsRequest(const std::string& url) const;
    bool hlsJudge(const core::HttpResponse& res, const std::string& url);   // sets hls_status_ and why_
    // One resource, or a part of one, decrypted. False: why_ or fatal_ may say more.
    bool hlsFetch(const std::string& url, const hls::Range& r, const hls::Key& k, const aes::Block& iv, std::vector<uint8_t>& out);
    bool hlsKey(const std::string& url, aes::Block& out);
    struct KeptKey { std::string url; aes::Block key{}; };
    std::vector<KeptKey> hls_keys_;           // the last few; wiped in disconnect(), never logged
    void hlsForgetKeys();
    bool     detecting_ = false;              // detectFormat is reading, since detect_ms_
    uint32_t detect_ms_ = 0;
    long hls_status_ = 0;                     // HTTP status of the last answer, 0 = none came
    bool hlsConnect();                        // HLS branch of connect(): resolve + prime near live edge
    uint32_t hlsRawRead(void* dst, uint32_t want);  // HLS branch of rawRead(): the segment pump
    bool hlsUnwrap();                         // MPEG-TS or fMP4 -> audio; false: a format we cannot play
    size_t hlsReadId3(const std::vector<uint8_t>& seg);  // leading ID3 tags -> now_playing_; returns the audio offset
    id3np::LabelHold id3_hold_;               // producer thread; reset in open()
    std::string      id3_logged_;             // last iHeart ID3 label written to the log

    // ── iHeart now-playing (HLS only) ────────────────────────────────────────
    // The label comes from their JSON, polled via the isolated IHeartRadio module on
    // the producer thread's existing ~10s cadence, and from the manifest. iHeart does
    // also send the song in-band, in a second ID3 tag behind the timestamp, but the
    // same tag carries station promos, so hlsReadId3 only logs it for these streams.
    // Injected HTTP transport (Phase 4 slice c) - plugin::HostServiceHttp over the
    // host services in production; core::http() for in-tree callers. Backs the HLS
    // one-shots (hls_session_) and IHeartRadio's session. Non-owning; outlives us
    // (host services live as long as AudioManager per the ABI lifetime contract).
    // Declared before iheart_ so the ctor init list stays in declaration order.
    core::IHttp* http_ = nullptr;
    IHeartRadio iheart_;
    bool        is_iheart_        = false;  // set in hlsConnect by URL sniff
    std::atomic<bool> prefer_digital_{ false };  // user pref: try web-player (digital) rendition
    std::atomic<bool> digital_active_{ false };  // current connection is the digital rendition (vs raw)
    std::atomic<int>  connect_seq_{ 0 };         // bumped per (re)connect; delimits modes in the deep log
    // ── Identity A/B probe (deep-log only; see IHeartIdentity.h) ──────────────
    std::atomic<bool> probe_minted_{ false };    // A/B arm: use a minted anonymous profileId (probe toggle, Part D)
    IHeartIdentity::Identity iheart_identity_;   // cached minted identity (empty until first minted connect)
    // Identity the CURRENT connection was opened with, set in hlsConnect, copied into
    // the deep-log record each tick. Producer-thread-owned (like hls_), no lock needed.
    std::string id_variant_ = "anon";            // "anon" | "minted"
    std::string id_profile_tail_;                // minted profileId tail ("" for anon) - TAIL ONLY
    bool        id_mint_ok_ = false;             // a minted session was available for this connect
    // Live-edge re-pin (digital only): on an ad-onset discontinuity, request a
    // re-handshake so we rejoin the live program in step with the web player
    // instead of drifting behind across our (independent, longer) SSAI ad pod.
    std::atomic<bool> hls_repin_pending_{ false };  // producer should re-handshake at next safe point
    bool              hls_repin_armed_ = true;      // one-shot: fire once per ad break, then re-arm
    uint32_t          hls_repin_cooldown_until_ = 0;// re-arm only after this tick (suppress mid-pod)
    std::atomic<int>  repin_mode_{ 2 };             // F6 re-pin mode: 0 off / 1 ad-escape / 2 hybrid (default) / 3 timed
    // Ad-evidence tracker (f6-repin-finalize): gates BOTH re-pin triggers (floor stall +
    // ad-onset disc) on evidence that the timed LIVE window is actually an ad break, not
    // a talk show. Measured on real air: a long show floors LIVE with ZERO spot segments
    // and the old duration-only escape fired every ~170s through it (87 spurious
    // re-handshakes in one corpus); a real pod shows spot/ad segments in the window
    // (and rarely also paid spotInstanceIds / cartcutId churn - blank slate is the norm
    // mid-break, so the segment CLASS is the load-bearing signal). Producer thread only.
    static constexpr uint32_t kRepinEvidenceWindowMs = 160000;    // ~ floor span + slack
    // Live-Edge mode drift threshold (f6-live-edge): in mode 4 the trigger is DRIFT
    // itself - when playback falls this many segments behind the live edge, re-anchor
    // (what a browser HLS engine does by default: stay glued to the edge, snap forward
    // on drift; no ad logic, no floor timer). Steady-state lag is <=2 segments on a
    // healthy stream (measured over 5800 polls); 5 (~50s at 10s segments) sits clear of
    // that so a normal show never fires. Tune on-air (conservative start).
    static constexpr long long EDGE_LAG_MAX = 5;
    std::deque<std::pair<uint32_t,bool>>        repin_cls_hist_;  // (tickMs, newest seg is spot/ad)
    std::deque<std::pair<uint32_t,std::string>> repin_cart_hist_; // (tickMs, cartcutId) non-empty only
    uint32_t          repin_paid_tick_ = 0;         // last tick the newest seg was a PAID spot (0 = never)
    void noteRepinEvidence(uint32_t now, bool isSpotSeg, bool paid, const std::string& cartcut);
    bool repinHardEvidence(uint32_t now) const;     // paid spot seen OR >=2 distinct cartcutIds in window
    int  repinSpotSegsInWindow(uint32_t now) const; // spot/ad newest-seg polls in window
    // Prime-to-music-boundary (clip fix): on a re-pin, if the fresh manifest shows a
    // clean ad->music boundary in-window, prime from the song's first segment so
    // audio lands at the song start instead of ~2 segments behind live. All three are
    // producer/connect-thread-owned (like hls_), so no lock. hls_repin_active_ marks
    // the current connect() as a re-pin (vs first tune-in); hls_priming_ gates the
    // boundary scan to the connect poll only; hls_prime_boundary_ is that scan's
    // result (segment index of the first in-window music boundary, or -1 = none ->
    // keep the unchanged live-edge-minus-2 prime).
    bool              hls_repin_active_  = false;
    bool              hls_priming_       = false;
    int               hls_prime_boundary_ = -1;

    // ── Staging lane (dual-stream smooth re-pin) ─────────────────────────────
    // The coordinator (a normal is_lane_=false instance) owns ONE staging
    // StreamSource (is_lane_=true) and prebuffers it in parallel during an ad, so
    // we can blend into a session whose OWN live edge has already cleared to music
    // - instead of hard-cutting the primary to wherever its edge happens to sit
    // (the once-an-hour mid-song clobber). Stage A: shadow observer only - arm,
    // watch for the lane's music edge, log, tear down. No audio-path change yet;
    // the existing re-pin still drives playback. B swaps into the lane, C blends.
    bool                is_lane_ = false;
    std::atomic<int>    last_cls_{ 0 };              // newest manifest seg: 0 none,1 music,2 ad,3 other
    std::unique_ptr<StreamSource> staging_;          // parallel session (coordinator only)
    enum class Stg { Idle, Opening, Arming };
    Stg                 stg_state_ = Stg::Idle;
    std::atomic<bool>   stg_opening_{ false };        // staging open() in flight on a detached thread
    uint32_t            stg_cooldown_until_ = 0;       // suppress re-arm until this tick
    uint32_t            stg_armed_tick_ = 0;            // tick the staging peek armed (for elapsed-since-arm logging)
    void serviceStaging();                             // coordinator-only: arm/watch/tear down the lane
    uint32_t    last_iheart_poll_ = 0;      // trackHistory poll throttle (port::tickMs)
    std::string             iheart_wait_;      // the playlist of the start, until its titles are read
    std::string iheart_th_cache_;           // cached trackHistory result between throttled polls
    long        iheart_th_ended_  = -1;     // cached trackHistory staleness (now - endTime)
    IHeartRadio::PollDiag iheart_th_diag_;  // cached poll guard-diag between throttled polls (scope iheart-deeplog-guarddiag)
    IHeartRadio::CurrentTrack iheart_ctm_;  // cached currentTrackMeta (polled while deep log is on, or in digital mode for album art)
    // Debounced reconciliation state machine (pure unit; see IHeartNowPlayingSM.h).
    IHeartNowPlayingSM ih_sm_;
    void        updateIHeartNowPlaying(const std::string& body);
    static std::string hlsFirstUri(const std::string& body);
    static std::string hlsResolveUrl(const std::string& base, const std::string& ref);

    std::string             url_;
    mutable std::mutex      error_mtx_;        // guards last_error_ (producer writes, UI reads)
    std::string             last_error_;
    void setLastError(const std::string& e) {  // the ONLY writer; every site goes through it
        std::lock_guard<std::mutex> lk(error_mtx_);
        last_error_ = e;
    }

    // ICY de-interleaving state (producer thread)
    int                     icy_metaint_ = 0;   // bytes between metadata blocks (0 = none)
    uint32_t readNet(void* out, uint32_t want);  // readAudio without the peeked bytes
    int                     icy_counter_ = 0;   // audio bytes until next metadata block
    std::vector<uint8_t>    raw_buf_;           // buffered raw network bytes
    size_t                  raw_pos_     = 0;
    mutable std::mutex      now_playing_mtx_;
    std::string             now_playing_;
    // ── Audio-aligned label publish ──────────────────────────────────────────
    // now_playing_ commits off the manifest live edge, which sits ~one buffer
    // depth (ring + undecoded pending) AHEAD of the speaker - so the label flips
    // to the next song / "Commercial break" while the current song's tail is still
    // audible. We hold each committed label until the audio it describes is heard:
    // on commit, enqueue it with a release tick = now + measured buffer depth; the
    // getter publishes entries as they come due. Display-only - reconciliation,
    // debounce, scrobble, and decode are untouched. Reset on ringClear() (re-pin),
    // where the buffer is flushed and the label must snap to the live jump.
    struct NpPub { uint32_t releaseTick; std::string disp; };
    mutable std::deque<NpPub> np_pub_q_;
    mutable std::string       np_published_;
    std::string             iheart_art_;       // album-art URL for the committed song (digital mode; "" otherwise). Guarded by now_playing_mtx_.

    // Raw ICY-transport handles (owned by producer thread once open() returns).
    // ICY/continuous path ONLY - the live audio read loop (rawRead -> one raw
    // network read -> ring) is per-platform private transport, permanently
    // outside the IHttp seam. Windows: WinINet, byte-verbatim baseline
    // (hInet_/hConn_ are HINTERNET). Linux (slice 3): hConn_ holds the curl
    // CONNECT_ONLY easy handle (CURL*) so the shared null-guards in rawRead()
    // and onRead() work unmodified; hInet_ stays inert nullptr.
    // Atomic, because on Windows interrupt() closes them from another thread. Whoever takes a
    // handle out closes it.
    std::atomic<void*>      hInet_{ nullptr };
    std::atomic<void*>      hConn_{ nullptr };
    void                    interrupt();
    // HLS keep-alive session (slice 4): backs the hlsHttpGet manifest/segment
    // one-shots via the core::IHttp seam. Created in hlsEnsureSession, dropped in
    // disconnect(), so every reconnect and re-pin gets a fresh one. Only when the listener
    // changes the station is it kept: the next one of the same provider needs the same servers.
    std::shared_ptr<core::IHttpSession> hls_session_;
    std::set<std::string>   hls_origins_;          // scheme://host that this session has reached
    std::chrono::steady_clock::time_point hls_used_{};   // its last good answer
    // The segments of many providers lie on a server of their own, and its name is only known
    // when two playlists have been read. Where it is the same as the last time, its connection
    // is made meanwhile, with a HEAD request. That thread has the session of side_ for itself
    // until `done`; after that the segments of this origin are fetched with it.
    struct Warm { int32_t cancel = 0; bool ok = false; std::atomic<bool> done{ false }; std::thread thread; };
    struct Side { std::string origin; std::shared_ptr<core::IHttpSession> session; std::shared_ptr<Warm> warm; };
    Side                    side_;
    std::vector<std::shared_ptr<Warm>> warms_;     // every thread that has not been collected
    std::shared_ptr<core::IHttpSession> hlsSessionFor(const std::string& url);
    struct Kept { std::shared_ptr<core::IHttpSession> session; std::set<std::string> origins; Side side; std::chrono::steady_clock::time_point used{}; std::chrono::system_clock::time_point wall{}; };
    Kept                    hls_kept_;
    bool                    hls_reused_ = false;   // hls_session_ comes from the last station
    void hlsKeepSession();

    struct SegmentHost { std::string origin; int changed = 0; };
    std::map<std::string, SegmentHost> hls_hosts_; // by the origin of the station's address
    void hlsWarm();
    void hlsLearn(const std::string& segment_url);
    void endWarms(bool all);

    // A segment that is played while the rest of it still arrives. The thread only fetches;
    // everything else stays with the thread that owns the connection.
    struct Coming { std::string url; std::thread thread; std::mutex mtx; std::condition_variable cv; std::vector<uint8_t> in; bool done = false; core::HttpResponse res; };
    std::unique_ptr<Coming> coming_;               // hls_.seg is not complete yet
    bool                    hls_whole_ = false;    // this station's segments have to be there completely
    int32_t                 seg_cancel_ = 0;       // like http_cancel_, and also set to give up one segment
    bool segStart(const std::string& url, std::vector<uint8_t>& out, bool& pieces);
    bool segTake(std::vector<uint8_t>& out);       // waits for more; false: nothing more will come
    bool segEnd();                                 // after that: was it complete?
    bool segRest();                                // the same, and fetches again what is missing
    void segDrop();

    // MP3 decoder (driven on the producer thread only)
    ma_decoder              decoder_{};
    bool                    decoder_ready_ = false;
    // What the MP3 decoder gets: whole frames of one format. miniaudio fixes the rate and the
    // channels with its first frame, so the bytes stop where they change (mp3_turn_), the
    // decoder plays out what it has, and the next one starts with the next byte.
    std::vector<uint8_t>    mp3_in_;
    size_t                  mp3_ok_   = 0;         // this much of mp3_in_ is ready for the decoder
    size_t                  mp3_held_ = 0;         // what the decoder had when it was told that there is no more yet
    uint32_t                mp3_sig_  = 0;         // rate, channels and layer; 0 = none yet
    uint32_t                mp3_next_ = 0;         // the same, behind the turn
    bool                    mp3_turn_ = false;
    uint64_t                mp3_skip_ = 0;         // rest of a tag
    size_t                  mp3_junk_ = 0;         // bytes without a frame
    double                  mp3_bits_ = 0, mp3_secs_ = 0;
    void                    mp3Scan();
    void                    mp3Reset() { mp3_in_.clear(); mp3_ok_ = 0; mp3_held_ = 0; mp3_sig_ = mp3_next_ = 0; mp3_turn_ = false; mp3_skip_ = 0; mp3_junk_ = 0; mp3_bits_ = mp3_secs_ = 0; }

    // AAC (FDK) decoder + optional resampler - driven on the AAC producer thread only
    HANDLE_AACDECODER       aac_dec_   = nullptr;
    ma_data_converter       conv_{};
    bool                    conv_ready_   = false;
    int                     conv_in_rate_ = 0;
    int                     conv_in_ch_   = 0;
    int                     conv_in_order_ = 0;
    std::vector<float>      conv_out_;
    SincResampler           conv_rs_;              // when conv_own_
    bool                    conv_own_     = false;
    void ringWriteF(const float* data, uint32_t frames);
    // Any rate and channel count into the ring. vorbis_order: how more than two channels lie.
    void writePcm(const int16_t* pcm, uint32_t frames, int rate, int channels, bool vorbis_order = false);
    void endConverter();     // plays out what the resampler still holds

    // State
    std::atomic<bool>       playing_     { false };
    std::atomic<bool>       paused_      { false };
    std::atomic<bool>       record_active_ { false };  // abi-cluster: drain through pause
    std::atomic<bool>       stop_        { false };
    // ABI-typed (plain int32) mirror of stop_'s cancel signal, for the HTTP cancel
    // token (Phase 4 slice b). A plain int32 - NOT std::atomic - so it crosses the
    // plugin C ABI as `const int32_t*` (remoct_plugin.h) with no reinterpret, and is
    // accessed atomically via std::atomic_ref on both sides (owner writes it in
    // setStop; the transport reads it via core::httpCancelRequested), never mixing a
    // std::atomic over the same bytes (which would be non-conforming). Written only
    // through setStop() so it can never drift from stop_.
    int32_t                 http_cancel_ = 0;
    // Set/clear the stop signal + its ABI-typed HTTP-cancel mirror as one operation.
    void setStop(bool s) {
        stop_.store(s);
        std::atomic_ref<int32_t>(http_cancel_).store(s ? 1 : 0, std::memory_order_release);
        std::atomic_ref<int32_t>(seg_cancel_).store(s ? 1 : 0, std::memory_order_release);
    }
    std::atomic<bool>       cancel_open_ { false };
    std::atomic<bool>       prebuffered_ { false };
    std::atomic<int>        need_{ PREBUFFER_SAMPLES };   // this much, then it plays; grows with interruptions, a new station starts anew
    std::atomic<int>        position_sec_{ 0 };
    std::atomic<uint64_t>   frames_drained_{ 0 };  // for position; advanced by readFrames
    std::atomic<uint32_t>   fade_in_remaining_{ 0 };// frames of re-pin fade-in left (set by ringClear, consumed by readFrames)

    // Single producer thread, single audio-callback consumer; see PcmRing.h.
    PcmRing                 ring_{ (size_t)RING_SIZE };
    StartClock              start_;                  // the opening thread, then the producer

    // ── copy/remux tee state (slice B; see the public section's contract) ────
    // Monotonic uint64 cursors (the recorder-ring discipline applied to bytes)
    // - no wrap arithmetic exists to fall into the LP64 (long)(u32diff) trap.
    // The writer only ever advances tee_w_; the reader owns tee_r_ and
    // validates AFTER copying that the writer didn't lap it mid-copy
    // (drop-oldest without a second writer on the read cursor).
    static constexpr uint32_t TEE_RING_BYTES = 2u * 1024 * 1024;  // power of two
    std::vector<uint8_t>    tee_;                  // allocated at first arm
    std::atomic<bool>       tee_armed_   { false };
    std::atomic<uint64_t>   tee_w_       { 0 };    // bytes, monotonic (producer)
    uint64_t                tee_r_       = 0;      // bytes, monotonic (reader-owned)
    std::atomic<bool>       tee_discont_ { false };// reconnect/re-pin/overflow latch
    void teeWrite(const void* src, uint32_t n);    // producer thread; no-op disarmed

    std::thread             producer_thread_;

    // ── producer / connection ──
    bool producerWorker();      // both: true = run again, codec_ has changed      // MP3 path (miniaudio)
    bool producerWorkerAAC();   // AAC path (FDK-AAC + optional resample)
    bool producerWorkerBox();   // Ogg (Vorbis, Opus, FLAC) and FLAC
    bool ringFull();            // over half full: let the listener drain it first

    // ── ICY (Shoutcast/Icecast) inline metadata ──
    uint32_t readAudio(void* out, uint32_t want); // ICY-aware read both decoders pull from
    uint32_t rawRead(void* dst, uint32_t want);   // buffered raw network bytes
    bool  rawReadExact(void* dst, uint32_t n);
    void  parseIcyMetadata(const std::string& block);
    void  setTitle(const std::string& raw, const char* from);
    bool connect();          // (re)open WinINet handles for url_
    void disconnect();       // close WinINet handles
    bool initDecoder();      // ma_decoder_init over the read/seek callbacks
    void uninitDecoder();

    // ── miniaudio callbacks (0.11.x signatures) ──
    static ma_result onRead(ma_decoder* dec, void* out, size_t toRead, size_t* bytesRead);
    static ma_result onSeek(ma_decoder* dec, ma_int64 offset, ma_seek_origin origin);

    // ── ring helpers ──
    int  ringAvailable() const { return (int)ring_.size(); }
    void ringWrite(const int16_t* data, int samples);   // waits for room, but not when stopped
    void ringFlush();   // producer-side: drop buffered audio ONLY. Safe on any transport
    void ringClear();   // ringFlush + the HLS-only label snap (re-pin). NOT for ICY - see impl
};
