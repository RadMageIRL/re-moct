#include "StreamSource.h"
#include "RadioText.h"
#include "Log.h"
#include "Version.h"     // REMOCT_VERSION (single source) for the raw ICY/HLS User-Agent
#include "StringUtils.h"
#include "HlsPrime.h"    // hlsFirstMusicBoundary - prime-to-music-boundary scan (clip fix)
#include "IHeartDeepLog.h"
#include "core/remoct_plugin.h"   // REMOCT_PROTO_*, REMOCT_FORMAT_*
#include "PortUtil.h"   // sleepMs/tickMs - expand to the baseline ::Sleep/::GetTickCount on Windows
#include <cstring>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include <system_error>
#ifndef _WIN32
// Phase 3 slice 3: the ICY twin's transport plumbing. Like WinINet on Windows,
// this is StreamSource-private raw transport - permanently outside the IHttp
// seam. curl CONNECT_ONLY gives TCP(+TLS); the ICY request/response and the
// byte stream are spoken by hand so the pull-read shape stays verbatim.
#include <curl/curl.h>
#include "TlsChain.h"
#include <poll.h>
#include <mutex>
#endif


// ── Tunables ─────────────────────────────────────────────────────────────────
// How long the now-playing reconciler may sit on the LIVE floor (digital mode)
// before we assume it has stalled (the dual-blind) and force a live-edge re-pin.
// Logs show healthy ad breaks clear the floor in ≤~30s; a real stall ran 7 min.
// 45s sits just above the healthy ceiling so normal breaks self-recover untouched
// while a genuine stall heals fast. Tune here.
// LIVE_STALL_MS moved to IHeartNowPlayingSM.h (used only by the now-playing SM).

// ─── Diagnostic log - routed through the shared operational logger (Log) ──────
static void slog(const char* fmt, ...) {
    char buf[2048];
    va_list ap; va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    Log::write("stream", buf);
}

// ─── Network timeouts: four bounds that used to be one number ─────────────────
// Every one of these was a bare 8000 in six places. The value was chosen once,
// for connect(), and its comment says what for: "so a dead or wedged station
// can't block the connect worker (and thus a queued station switch)
// indefinitely" - that is UI responsiveness during a station SWITCH. The other
// sites then mirrored it verbatim ("the WinINet CONNECT_TIMEOUT twin", "mirror
// connect() timeouts"). No site ever chose 8 s as a mid-stream loss threshold;
// they inherited it as a connect bound.
//
// Named separately because no single value can be right for all four, and while
// they shared one literal it was impossible to change any of them alone. On
// Windows the read-idle bound was not even separately expressible: one DWORD set
// CONNECT, RECEIVE and SEND together.
//
// ALL FOUR ARE DELIBERATELY STILL 8000. This split changes no behaviour; it only
// makes the next change possible. Lowering kIcyReadIdleMs is the promising one -
// a Shoutcast server sends continuously, so a multi-second gap is already
// abnormal, and detection currently costs more than the whole ring cushion.
// Lowering kHlsFetchMs is the dangerous one: it bounds a SEGMENT DOWNLOAD of
// roughly ten seconds of audio, so on a slow link a shorter bound manufactures
// stalls, and each one burns an attempt from a budget of ten. Measure real fetch
// durations before touching that one.
static constexpr int kConnectTimeoutMs = 8000;  // TCP + TLS connect only
static constexpr int kHandshakeIoMs    = 8000;  // ICY request send + response-header read
static constexpr int kIcyReadIdleMs    = 8000;  // mid-stream: dry socket -> treat as stream end
static constexpr int kHlsFetchMs       = 8000;  // manifest / segment GET

static const char* kindName(sniff::Kind k) {
    switch (k) {
    case sniff::Kind::AAC:  return "AAC";
    case sniff::Kind::MPEG: return "MP3";
    case sniff::Kind::Loas: return "AAC in LOAS";
    case sniff::Kind::Ogg:  return "Ogg";
    case sniff::Kind::Flac: return "FLAC";
    default:                return "?";
    }
}

sniff::Kind StreamSource::kindOf(Codec c) {
    return c == Codec::AAC ? sniff::Kind::AAC : c == Codec::Ogg ? sniff::Kind::Ogg
         : c == Codec::FLAC ? sniff::Kind::Flac : c == Codec::LOAS ? sniff::Kind::Loas : sniff::Kind::MPEG;
}
StreamSource::Codec StreamSource::codecOf(sniff::Kind k) {
    return k == sniff::Kind::AAC ? Codec::AAC : k == sniff::Kind::Ogg ? Codec::Ogg
         : k == sniff::Kind::Flac ? Codec::FLAC : k == sniff::Kind::Loas ? Codec::LOAS : Codec::MP3;
}

// ─── Lifecycle ────────────────────────────────────────────────────────────────

bool StreamSource::open(const std::string& url) {
    close();                       // ensure any prior session is fully torn down

    start_.begin();
    url_ = url;
    setLastError("");
    setStop(false);                // clears stop_ + the HTTP-cancel mirror
    if (cancel_open_.load()) { setStop(true); return false; }    // given up before it began
    paused_.store(false);
    prebuffered_.store(false);
    need_.store(PREBUFFER_SAMPLES);
    playing_.store(false);
    position_sec_.store(0);
    frames_drained_.store(0);
    ring_.drop();                  // nothing of the last station; the reader moves itself on
    { std::lock_guard<std::mutex> lk(now_playing_mtx_); now_playing_.clear(); np_pub_q_.clear(); np_published_.clear(); iheart_art_.clear(); }
    id3_hold_.reset();             // producer-thread state; the producer is joined here
    id3_logged_.clear();

    // iHeart gives every station two addresses, .../zc<id> and .../zc<id>/hls.m3u8. The
    // titles of the first are raw attribute lists, ads and promos included, and they
    // would be scrobbled. The second has the now-playing ladder behind it, so use that.
    if (IHeartRadio::isIHeartUrl(url_) && url_.find(".m3u8") == std::string::npos) {
        url_.erase(std::min(url_.find_first_of("?#"), url_.size()));
        while (!url_.empty() && url_.back() == '/') url_.pop_back();
        url_ += "/hls.m3u8";
    }
    std::string lower = url_;
    for (char& c : lower) c = (char)std::tolower((unsigned char)c);
    // The address is only a first guess, for a stream whose bytes and declared type both
    // say nothing. An .m3u8 is a manifest, so it goes through the segment pump; a manifest
    // behind any other address is found by its first bytes.
    mode_  = lower.find(".m3u8") != std::string::npos ? Mode::HLS : Mode::Continuous;
    codec_ = mode_ == Mode::HLS || lower.find("aac") != std::string::npos ? Codec::AAC : Codec::MP3;

    station_id_.store(0, std::memory_order_release);
    hls_first_ = true; hls_finite_ = hls_any_ = false; hls_denied_ = 0; hls_whole_ = false;
    fatal_.clear(); why_.clear();
    heard_ = tried_other_ = restart_ = quiet_over_ = false;
    recovers_ = reconnects_ = wrong_ = empty_segs_ = 0;
    setInfo({});

    if (!connectAndDetect()) {     // initial connection on the caller thread
        setLastError(!fatal_.empty() ? fatal_ : !why_.empty() ? why_ : "connection failed");
        slog("open: FAILED (%s) type=\"%s\" url=%s", lastError().c_str(), content_type_.c_str(), url.c_str());
        disconnect();
        return false;
    }
    slog("open: connect OK codec=%s url=%s", kindName(kindOf(codec_)), url.c_str());
    producer_thread_ = std::thread(&StreamSource::producerMain, this);
    return true;
}

// ─── What the stream really carries ───────────────────────────────────────────
// Over half of the AAC stations in the directory have no "aac" in the address, some MP3
// mounts do, and a few servers declare the wrong type. So:
//   1. every new connection is read until its frames or its container are certain, and
//      those bytes are played, not dropped;
//   2. where they stay unclear, the declared type and then the address pick the decoder;
//   3. the decoder has to confirm it. When it gives no frame for a while, or the bytes
//      keep saying something else, the other decoder takes over with the same bytes.
// All of it is bounded: a stream that cannot be played ends with a reason.

static constexpr size_t   kDetectBytes = 16 * 1024;   // enough for four frames of anything
static constexpr uint32_t kDetectMs    = 10000;
static constexpr size_t   kQuietAac    = 32 * 1024;   // about 2 s at 128 kbps
static constexpr size_t   kQuietMp3    = 80 * 1024;   // dr_mp3 may read 32 KB before its first frame
static constexpr size_t   kQuietBox    = 64 * 1024;   // Ogg, FLAC: look again this often ...
static constexpr size_t   kQuietBoxMax = 8u << 20;    // ... and give up here. A header can hold a cover image
static constexpr uint32_t kQuietMs     = 20000;       // a cover image between songs is no failure
static constexpr int      kMaxRecovers = 4;
static constexpr uint32_t kHlsStallMs  = 120000;      // a playlist that no longer moves

bool StreamSource::connectAndDetect() {
    why_.clear();
    if (!connect()) return false;
    // iHeart segments are always ADTS, so that path is left exactly as it was.
    if (mode_ == Mode::HLS && is_iheart_) return true;
    if (!detectFormat()) return false;
    if (mode_ == Mode::Continuous && sniff::container(peek_.data(), peek_.size()) == sniff::Kind::Hls) {
        slog("format: a manifest behind a plain address, switching to HLS");
        disconnect();
        mode_ = Mode::HLS; codec_ = Codec::AAC; is_iheart_ = false;
        return connect() && detectFormat();
    }
    return true;
}

static std::string oggProblem(const std::string& codec) {
    return codec.empty() ? "Ogg streams without Vorbis, Opus or FLAC are not supported" : "Ogg " + codec + " streams are not supported";
}

bool StreamSource::detectFormat() {
    using sniff::Kind;
    std::vector<uint8_t> got;
    Kind k = Kind::Undecided, box = Kind::Undecided;
    size_t limit = kDetectBytes;
    bool tagged = false;
    std::string inside;                                // the codec in an Ogg stream
    const uint32_t t0 = port::tickMs();
    detecting_ = true; detect_ms_ = t0;
    while (got.size() < limit && !stop_.load() && port::tickMs() - t0 < kDetectMs) {
        const size_t at = got.size();
        got.resize(at + 1024);
        const uint32_t n = readNet(got.data() + at, 1024);
        got.resize(at + n);
        if (n == 0) break;
        if (!tagged && got.size() >= 10) {             // a tag with a cover image can be long
            tagged = true;
            limit += std::min<size_t>(framesync::id3v2Size(got.data(), got.size()), 4u << 20);
        }
        if (limit > kDetectBytes && got.size() < limit - kDetectBytes + 1024) continue;
        box = sniff::container(got.data(), got.size());
        if (box == Kind::Playlist && got.size() < 4096) continue;   // it may still turn out to be HLS
        if (box == Kind::Ogg && got.size() < 8192 && oggc::look(got.data(), got.size(), inside) < 0) continue;
        if (box != Kind::Undecided) break;
        const size_t skip = std::min(limit - kDetectBytes, got.size());
        k = sniff::frames(got.data() + skip, got.size() - skip).kind;
        if (k != Kind::Undecided) break;
    }
    detecting_ = false;
    peek_ = std::move(got);
    peek_pos_ = 0;
    peek_tee_ = true;
    if (box == Kind::Ogg && oggc::look(peek_.data(), peek_.size(), inside) == 0) why_ = oggProblem(inside);
    else why_ = sniff::unsupported(box);
    if (!why_.empty()) {
        slog("format: %s, type=\"%s\"", why_.c_str(), content_type_.c_str());
        return false;
    }
    if (!fatal_.empty()) return false;

    const Kind said = sniff::contentType(content_type_);
    const Kind addr = kindOf(codec_);
    if (box == Kind::Ogg || box == Kind::Flac) k = box;
    const Kind use  = k != Kind::Undecided ? k : said != Kind::Undecided ? said : addr;
    if (k != Kind::Undecided && said != Kind::Undecided && said != k)
        slog("format: MISMATCH, declared \"%s\", the stream is %s; playing it as %s", content_type_.c_str(), kindName(k), kindName(k));
    slog("format: %s by %s, type=\"%s\", first guess %s", kindName(use),
         k != Kind::Undecided ? "bytes" : said != Kind::Undecided ? "type" : "address", content_type_.c_str(), kindName(addr));
    codec_ = codecOf(use);
    start_.formatKnown();
    return true;
}

// Run the producer again as k, starting with the bytes the current decoder made nothing of.
void StreamSource::useKind(sniff::Kind k, size_t from, const char* how) {
    const Codec to = codecOf(k);
    slog("format: %s (%s), decoding %zu bytes again as %s", to == codec_ ? "decoder restarted" : "CHANGED", how,
         quiet_.size() - from, kindName(k));
    std::vector<uint8_t> b(quiet_.begin() + (std::ptrdiff_t)from, quiet_.end());
    b.insert(b.end(), peek_.begin() + (std::ptrdiff_t)peek_pos_, peek_.end());
    peek_tee_ = to != codec_;                          // the recorder threw them away as the old format
    peek_ = std::move(b); peek_pos_ = 0;
    codec_ = to;
    quiet_.clear(); quiet_total_ = 0;
    wrong_ = 0;
    meas_bits_ = meas_secs_ = 0;
    setInfo({});
    tee_discont_.store(true, std::memory_order_relaxed);
    restart_ = true;
}

// Called when a whole kQuiet... of bytes brought no frame.
void StreamSource::judgeQuiet() {
    const bool boxed = codec_ == Codec::Ogg || codec_ == Codec::FLAC || codec_ == Codec::LOAS;
    const size_t tail = quiet_.size() > kDetectBytes ? quiet_.size() - kDetectBytes : 0;
    const sniff::Run r = sniff::frames(quiet_.data() + tail, quiet_.size() - tail);
    sniff::Kind box = sniff::Kind::Undecided;
    const size_t at = sniff::findBox(quiet_.data(), quiet_.size(), box);
    if (at < quiet_.size() && box != kindOf(codec_)) {
        if (++recovers_ <= kMaxRecovers) { useKind(box, at, "a new stream begins"); return; }
    } else if (r.kind != sniff::Kind::Undecided) {
        if (++recovers_ <= kMaxRecovers) { useKind(r.kind, tail + r.at, "no audio from the decoder"); return; }
    } else if (!boxed && !heard_ && !tried_other_) {
        tried_other_ = true;
        useKind(codec_ == Codec::AAC ? sniff::Kind::MPEG : sniff::Kind::AAC, 0, "trying the other decoder");
        return;
    } else if (port::tickMs() - quiet_ms_ < kQuietMs && (!boxed || quiet_total_ < kQuietBoxMax)) {
        quiet_.erase(quiet_.begin(), quiet_.begin() + (std::ptrdiff_t)tail);
        return;
    }
    slog("format: no frame in %zu bytes, giving up on this connection", quiet_total_);
    if (!heard_) {
        fatal_ = "no playable audio in this stream";
        if (!content_type_.empty()) fatal_ += " (" + radioText(content_type_) + ")";
    } else {
        reconnects_ += 3;                              // a reconnect may help, but not ten times
        why_ = "the stream carries no playable audio any more";
        restart_ = false;
    }
    quiet_.clear(); quiet_total_ = 0;
    quiet_over_ = true;
}

// The decoder gave a frame, so the format is right. format: REMOCT_FORMAT_*, 0 = not known.
void StreamSource::frameHeard(int format, int rate, int channels, double bits, double secs) {
    heard_ = true;
    start_.firstFrame();
    tried_other_ = false;
    reconnects_ = recovers_ = empty_segs_ = 0;
    if (codec_ == Codec::AAC || codec_ == Codec::MP3) {
        const sniff::Run r = sniff::frames(quiet_.data(), quiet_.size());
        if (r.kind != sniff::Kind::Undecided && r.kind != kindOf(codec_)) {
            // A decoder can make a stray frame out of the wrong format. Two reads in a row that
            // say so are no accident.
            if (++wrong_ >= 2) { useKind(r.kind, r.at, "the frames say so"); return; }
        } else if (r.kind != sniff::Kind::Undecided) {
            wrong_ = 0;
            if (secs == 0) { bits = r.bits; secs = r.secs; }
        }
    }
    StreamInfo i = streamInfo();
    meas_bits_ += bits; meas_secs_ += secs;
    if (secs > 0 && meas_secs_ >= 5) i.kbps_measured = (int)(meas_bits_ / meas_secs_ / 1000 + 0.5);
    if (meas_secs_ >= 60) { meas_bits_ /= 2; meas_secs_ /= 2; }         // follow a station that changes
    // The beginning of another kind of stream may have come with the last of this one. It is
    // needed to decode the new one, so it stays.
    sniff::Kind box = sniff::Kind::Undecided;
    const size_t at = sniff::findBox(quiet_.data(), quiet_.size(), box);
    quiet_.erase(quiet_.begin(), quiet_.begin() + (std::ptrdiff_t)(box == kindOf(codec_) ? quiet_.size() : at));
    quiet_total_ = quiet_.size();
    if (format)       i.codec = format;
    if (rate > 0)     i.rate = rate;
    if (channels > 0) i.channels = channels;
    if (!i.codec) return;                              // MPEG audio, and no header seen yet
    i.protocol = mode_ == Mode::HLS ? REMOCT_PROTO_HLS : icy_ ? REMOCT_PROTO_ICY : REMOCT_PROTO_HTTP;
    i.kbps_advertised = advertised_kbps_;
    setInfo(i);
}

bool StreamSource::nap(uint32_t ms) {
    for (const uint32_t t0 = port::tickMs(); port::tickMs() - t0 < ms;) {
        if (stop_.load()) return false;
        port::sleepMs(20);
    }
    return !stop_.load();
}

// The source gave no bytes. Either another decoder is wanted, or the connection is gone:
// then connect again, with a growing pause, and look at the format again, because the
// station may have come back as something else.
//
// prebuffered_ is deliberately NOT cleared here. It used to be, and that is what made
// every drop audible: it gated readFrames into silence the instant the producer decided
// to reconnect, so the ~6 s already in the ring was never played. readFrames drains the
// cushion and drops back to buffering by itself when the ring runs dry, which covers a
// short outage completely.
StreamSource::Then StreamSource::readEnded() {
    if (stop_.load()) return Then::Stop;
    quiet_over_ = false;
    if (restart_) { restart_ = false; return Then::Restart; }
    if (fatal_.empty()) {
        tee_discont_.store(true, std::memory_order_relaxed);   // copy tee resyncs
        const Codec was = codec_;
        std::string why = why_;
        for (;;) {
            disconnect();
            setInfo({});
            if (++reconnects_ > (heard_ ? 10 : 3)) {
                fatal_ = !why.empty() ? why : heard_ ? "stream lost (max reconnect attempts)" : "the station sent no audio";
                break;
            }
            slog("producer: read ended -> reconnect (attempt %d)", reconnects_);
            if (!nap(500u * (uint32_t)reconnects_)) return Then::Stop;             // linear backoff
            if (connectAndDetect()) {
                quiet_.clear(); quiet_total_ = 0;
                meas_bits_ = meas_secs_ = 0;
                // Reconnected: drop whatever the ring still holds from before the drop, so
                // live audio does not resume behind up to ~6 s of replayed history.
                //
                // AT RECONNECT, NOT AT TEARDOWN, and the difference is the whole point.
                // The ad re-pin path clears at teardown because it has no outage - it
                // chose to jump, and its buffered audio is the ad being skipped. A network
                // drop DOES have an outage, and its buffered audio is the last few seconds
                // of the programme, which the listener has not heard yet and has every
                // reason to want.
                //
                // ringFlush, NOT ringClear: the latter also snaps the now-playing label,
                // which is an HLS re-pin concern and freezes an ICY title permanently.
                if (!hls_finite_) ringFlush();                 // a recording goes on where it stopped
                return codec_ == was ? Then::Go : Then::Restart;
            }
            if (stop_.load()) return Then::Stop;
            if (!fatal_.empty()) break;
            why = why_;
        }
    }
    // Let the listener hear what is still buffered, also when that is less than it takes to
    // start: no more will come. readFrames clears prebuffered_ when dry.
    if (ringAvailable() > 0) prebuffered_.store(true);
    while (prebuffered_.load() && ringAvailable() > 0) if (!nap(50)) return Then::Stop;
    // A read that took exactly what was left does not know that it was the last one; only the
    // next read would find out. Whoever sees the message below must find it over.
    prebuffered_.store(false);
    slog("producer: stopped (%s)", fatal_.c_str());
    setLastError(fatal_);
    return Then::Stop;
}

void StreamSource::producerMain() {
    quiet_.clear(); quiet_total_ = 0;
    meas_bits_ = meas_secs_ = 0;
    while (codec_ == Codec::AAC || codec_ == Codec::LOAS ? producerWorkerAAC() : codec_ == Codec::MP3 ? producerWorker() : producerWorkerBox()) {}
    if (stop_.load()) hlsKeepSession();
    disconnect();
    setInfo({});
    playing_.store(false);
}

void StreamSource::close() {
    setStop(true);                 // sets stop_ + the HTTP-cancel mirror
    // The producer owns the decoder and tears down what it holds; it looks at stop_ after every
    // read. A read that waits for the network is ended here, or the next station would wait
    // for the last one: one block of it, and up to 8 s when it had gone silent.
    interrupt();
    if (producer_thread_.joinable()) producer_thread_.join();
    // A second session may still be opening on a thread of its own, and that thread uses this object.
    while (stg_opening_.load()) { staging_->setStop(true); port::sleepMs(5); }
    endWarms(false);
    station_id_.store(0, std::memory_order_release);
    playing_.store(false);
    prebuffered_.store(false);
}

void StreamSource::cancelOpen(bool on) {
    cancel_open_.store(on);
    if (on) { setStop(true); interrupt(); }
}

// Ends a network call of another thread. stop_ is set before, so nobody opens a new connection.
// WinINet returns from a call when its handle is closed. libcurl must not be touched from
// outside; there every wait looks at stop_ itself, ten times a second.
void StreamSource::interrupt() {
#ifdef _WIN32
    if (void* h = hConn_.exchange(nullptr)) InternetCloseHandle(h);
    if (void* h = hInet_.exchange(nullptr)) InternetCloseHandle(h);
#endif
}

// ─── Connection ───────────────────────────────────────────────────────────────

#ifndef _WIN32
// ── Slice 3: the Linux ICY transport twin (curl CONNECT_ONLY + easy_send/recv).
// Design + correctness argument: docs/phase3-slice3-design.md. Everything above
// rawRead() - de-interleave, ring feed, producers - is shared and unchanged;
// these helpers exist only to hand connect() a connected socket whose next
// byte is body offset 0 (THE alignment invariant) with icy-metaint parsed.
namespace {

// curl_global_init is process-wide; HttpCurl.cpp's guard is TU-private, so this
// TU carries its own (thread-safe since curl 7.84; a second init is refcounted).
std::once_flag g_icy_curl_init;
void icyEnsureCurlInit() {
    std::call_once(g_icy_curl_init, [] {
        curl_global_init(CURL_GLOBAL_DEFAULT);
        tlschain::logTo() = +[](const std::string& s) { slog("tls: %s", s.c_str()); };
    });
}

// Names already looked up, for all connections of this process: a station that redirects asked for
// the same name again at every step, and so did every return to it. libcurl forgets a name after
// 60 s. Never destroyed, because a connection can outlive every static object.
CURLSH* icyNames() {
    struct Names { CURLSH* s = curl_share_init(); std::mutex m; };
    static Names& n = *new Names;
    static const bool ready = [] {
        if (!n.s) return false;
        curl_share_setopt(n.s, CURLSHOPT_USERDATA, &n.m);
        curl_share_setopt(n.s, CURLSHOPT_LOCKFUNC, +[](CURL*, curl_lock_data, curl_lock_access, void* m) { static_cast<std::mutex*>(m)->lock(); });
        curl_share_setopt(n.s, CURLSHOPT_UNLOCKFUNC, +[](CURL*, curl_lock_data, void* m) { static_cast<std::mutex*>(m)->unlock(); });
        return curl_share_setopt(n.s, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS) == CURLSHE_OK;
    }();
    return ready ? n.s : nullptr;
}

// Wait one slice for the connection's socket. Timeout/EINTR both mean "try the
// recv/send again" - the caller's loop owns stop_/deadline policy.
void icyWaitSocket(CURL* h, short events, int slice_ms) {
    curl_socket_t s = CURL_SOCKET_BAD;
    if (curl_easy_getinfo(h, CURLINFO_ACTIVESOCKET, &s) != CURLE_OK || s == CURL_SOCKET_BAD)
        return;
    struct pollfd pfd { s, events, 0 };
    (void)poll(&pfd, 1, slice_ms);
}

// Send the whole request, bounded (the WinINet SEND_TIMEOUT twin), stop-aware.
bool icySendAll(CURL* h, const std::string& data, const std::atomic<bool>& stop) {
    size_t off = 0;
    uint32_t start = port::tickMs();
    while (off < data.size()) {
        size_t sent = 0;
        CURLcode rc = curl_easy_send(h, data.data() + off, data.size() - off, &sent);
        if (rc == CURLE_OK) { off += sent; continue; }
        if (rc != CURLE_AGAIN) return false;
        if (stop.load()) return false;
        if ((long)(port::tickMs() - start) >= kHandshakeIoMs) return false;
        icyWaitSocket(h, POLLOUT, 100);
    }
    return true;
}

// One connect+request+header hop of the ICY handshake.
struct IcyHop {
    double      name_ms = 0, connect_ms = 0, tls_ms = 0, answer_ms = 0;   // for StartClock
    CURL*       easy = nullptr;   // owned by the caller on ok
    int         metaint = 0;
    std::string content_type;
    int         kbps = 0;         // icy-br
    bool        icy = false;
    std::string why;              // what the listener reads when the hop fails
    std::string leftover;         // bytes received PAST the header terminator = body offset 0..n
    std::string redirect;         // raw Location value when the hop 3xx'd
    bool        ok = false;       // 200 reached, easy/metaint/leftover valid
};

bool icyHop(const std::string& url, const std::atomic<bool>& stop, IcyHop& out) {
    icyEnsureCurlInit();
    CURL* h = curl_easy_init();
    if (!h) return false;
    curl_easy_setopt(h, CURLOPT_URL, url.c_str());
    curl_easy_setopt(h, CURLOPT_CONNECT_ONLY, 1L);        // TCP + TLS (for https), no HTTP
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT_MS, (long)kConnectTimeoutMs);  // the WinINet CONNECT_TIMEOUT twin
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    if (CURLSH* names = icyNames()) curl_easy_setopt(h, CURLOPT_SHARE, names);
    // ALPN OFF: with it on, a CDN edge (cloudflare) negotiates HTTP/2 and the
    // hand-written HTTP/1.x request below is protocol garbage on that
    // connection - the server just closes. Without ALPN it must assume
    // HTTP/1.1. (Probe finding, 2026-07-03 - see the design doc.)
    curl_easy_setopt(h, CURLOPT_SSL_ENABLE_ALPN, 0L);
    // libcurl asks this while it connects: a station that does not answer can be left at once.
    curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(h, CURLOPT_XFERINFODATA, const_cast<std::atomic<bool>*>(&stop));
    curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, +[](void* s, curl_off_t, curl_off_t, curl_off_t, curl_off_t) -> int {
        return static_cast<const std::atomic<bool>*>(s)->load() ? 1 : 0; });
    tlschain::Report chain;
    CURLcode rc = tlschain::perform(h, [&] { return stop.load(); }, nullptr, &chain);
    if (rc != CURLE_OK) {
        slog("icy connect: %s (%s)", curl_easy_strerror(rc), url.c_str());
        if (rc == CURLE_PEER_FAILED_VERIFICATION) {
            long result = 0;
            curl_easy_getinfo(h, CURLINFO_SSL_VERIFYRESULT, &result);
            const curl_version_info_data* v = curl_version_info(CURLVERSION_NOW);
            out.why = core::certFaultText(chain.verify ? core::certFaultFromVerify(chain.verify, true)
                    : core::certFaultFromVerify(result, v && v->ssl_version && std::strstr(v->ssl_version, "OpenSSL")));
        }
        curl_easy_cleanup(h);
        return false;
    }

    curl_off_t at_name = 0, at_tcp = 0, at_tls = 0;       // microseconds from the beginning
    curl_easy_getinfo(h, CURLINFO_NAMELOOKUP_TIME_T, &at_name);
    curl_easy_getinfo(h, CURLINFO_CONNECT_TIME_T,    &at_tcp);
    curl_easy_getinfo(h, CURLINFO_APPCONNECT_TIME_T, &at_tls);       // 0 without TLS
    out.name_ms = at_name / 1000.0;
    out.connect_ms = std::max<curl_off_t>(0, at_tcp - at_name) / 1000.0;
    out.tls_ms = at_tls > at_tcp ? (at_tls - at_tcp) / 1000.0 : 0;
    const auto asked = StartClock::Clock::now();

    // Build the request off curl's own URL parser (CURLU - nothing hand-rolled).
    // HTTP/1.0 deliberately: a 1.0 request forbids Transfer-Encoding: chunked,
    // so the response body is guaranteed to be the raw interleaved byte stream.
    std::string req;
    {
        CURLU* u = curl_url();
        if (!u || curl_url_set(u, CURLUPART_URL, url.c_str(), 0) != CURLUE_OK) {
            if (u) curl_url_cleanup(u);
            curl_easy_cleanup(h);
            return false;
        }
        char *host = nullptr, *port_s = nullptr, *path = nullptr, *query = nullptr;
        curl_url_get(u, CURLUPART_HOST, &host, 0);
        curl_url_get(u, CURLUPART_PORT, &port_s, 0);      // null unless explicit in the URL
        curl_url_get(u, CURLUPART_PATH, &path, 0);
        curl_url_get(u, CURLUPART_QUERY, &query, 0);      // may be null
        req = std::string("GET ") + (path ? path : "/")
            + (query ? (std::string("?") + query) : std::string())
            + " HTTP/1.0\r\nHost: " + (host ? host : "")
            + (port_s ? (std::string(":") + port_s) : std::string())
            + "\r\nUser-Agent: RE-MOCT/" REMOCT_VERSION " (https://github.com/RadMageIRL/re-moct)\r\n"
              "Icy-MetaData: 1\r\n\r\n";
        if (host)   curl_free(host);
        if (port_s) curl_free(port_s);
        if (path)   curl_free(path);
        if (query)  curl_free(query);
        curl_url_cleanup(u);
    }
    if (!icySendAll(h, req, stop)) { curl_easy_cleanup(h); return false; }

    // Read the response headers OURSELVES (CONNECT_ONLY sends no HTTP, so no
    // library consumed them) - that ownership is what makes "ICY 200 OK"
    // tolerance ours. Bounded 16KB / 8s, stop-aware, tolerate bare \n\n.
    std::string hdr;
    size_t term = std::string::npos, tlen = 0;
    uint32_t start = port::tickMs();
    char buf[2048];
    while (hdr.size() < 16384) {
        size_t got = 0;
        rc = curl_easy_recv(h, buf, sizeof(buf), &got);
        if (rc == CURLE_AGAIN) {
            if (stop.load() || (long)(port::tickMs() - start) >= kHandshakeIoMs) {
                curl_easy_cleanup(h);
                return false;
            }
            icyWaitSocket(h, POLLIN, 100);
            continue;
        }
        if (rc != CURLE_OK || got == 0) {                 // error or closed pre-headers
            slog("icy connect: header read failed (%s)", curl_easy_strerror(rc));
            curl_easy_cleanup(h);
            return false;
        }
        hdr.append(buf, got);
        if ((term = hdr.find("\r\n\r\n")) != std::string::npos) { tlen = 4; break; }
        if ((term = hdr.find("\n\n"))     != std::string::npos) { tlen = 2; break; }
    }
    if (term == std::string::npos) { curl_easy_cleanup(h); return false; }
    out.answer_ms = std::chrono::duration<double, std::milli>(StartClock::Clock::now() - asked).count();

    std::string head = hdr.substr(0, term);
    std::string lh   = head;
    for (char& ch : lh) ch = (char)std::tolower((unsigned char)ch);
    auto hdrval = [&](const char* name) -> std::string {  // case-insensitive lookup
        std::string key = std::string("\n") + name + ":";
        size_t p = lh.find(key);
        if (p == std::string::npos) return {};
        p += key.size();
        size_t e = head.find_first_of("\r\n", p);
        std::string v = head.substr(p, e - p);
        size_t s = v.find_first_not_of(" \t");
        return s == std::string::npos ? std::string() : v.substr(s);
    };

    size_t eol = head.find_first_of("\r\n");
    std::string sl = head.substr(0, eol == std::string::npos ? head.size() : eol);
    bool ok200 = sl.rfind("ICY 200", 0) == 0 || sl.rfind("HTTP/1.0 200", 0) == 0
              || sl.rfind("HTTP/1.1 200", 0) == 0;
    bool redir = (sl.rfind("HTTP/1.0 3", 0) == 0 || sl.rfind("HTTP/1.1 3", 0) == 0);
    if (redir) {
        out.redirect = hdrval("location");
        curl_easy_cleanup(h);                             // leftover of a 3xx hop = its html body; discarded with the hop
        if (out.redirect.empty()) { slog("icy connect: 3xx without Location"); return false; }
        return true;
    }
    if (!ok200) {
        slog("icy connect: unexpected status \"%s\"", sl.c_str());
        const size_t sp = sl.find(' ');
        if (const int code = sp == std::string::npos ? 0 : std::atoi(sl.c_str() + sp + 1); code >= 400 && code < 600)
            out.why = "the station answered HTTP " + std::to_string(code);
        curl_easy_cleanup(h);
        return false;
    }
    // A conformant server cannot chunk an HTTP/1.0 response; one that does
    // anyway would break the metaint arithmetic - refuse loudly, never garble.
    std::string te = hdrval("transfer-encoding");
    if (te.find("chunked") != std::string::npos) {
        slog("icy connect: server sent Transfer-Encoding: chunked to an HTTP/1.0 request -> refusing");
        curl_easy_cleanup(h);
        return false;
    }

    out.easy     = h;
    out.metaint  = std::atoi(hdrval("icy-metaint").c_str());
    out.content_type = hdrval("content-type");
    out.kbps     = std::atoi(hdrval("icy-br").c_str());
    out.icy      = lh.find("\nicy-") != std::string::npos || lh.rfind("icy ", 0) == 0;
    out.leftover = hdr.substr(term + tlen);               // body offset 0..n - MUST be preserved
    out.ok       = true;
    return true;
}

} // namespace
#endif // !_WIN32

#ifdef _WIN32
// WinINet tells how far a request has come. In the synchronous mode it does so on the calling
// thread. The context is the clock, which lives longer than every handle that knows it.
static void CALLBACK tellStep(HINTERNET, DWORD_PTR ctx, DWORD what, LPVOID, DWORD) {
    auto* c = reinterpret_cast<StartClock*>(ctx);
    if (!c) return;
    switch (what) {
    case INTERNET_STATUS_RESOLVING_NAME: case INTERNET_STATUS_CONNECTING_TO_SERVER:
    case INTERNET_STATUS_REQUEST_SENT:        c->mark(); break;
    case INTERNET_STATUS_NAME_RESOLVED:       c->since(StartClock::Name); break;
    case INTERNET_STATUS_CONNECTED_TO_SERVER: c->since(StartClock::Connect); break;
    case INTERNET_STATUS_SENDING_REQUEST:     c->since(StartClock::Tls); break;       // nothing without TLS
    case INTERNET_STATUS_RESPONSE_RECEIVED:   c->since(StartClock::Answer); break;
    case INTERNET_STATUS_REDIRECT:            c->redirect(); break;
    default: break;
    }
}
#endif

bool StreamSource::connect() {
    if (mode_ == Mode::HLS) return hlsConnect();   // segment-pump setup (no persistent ICY conn)

#ifdef _WIN32
    // ── ICY/continuous transport: raw WinINet, permanently outside the IHttp
    //    seam by design. The block below is the baseline, verbatim. ──────────
    HINTERNET inet = InternetOpenA("RE-MOCT/" REMOCT_VERSION " (https://github.com/RadMageIRL/re-moct)",
                           INTERNET_OPEN_TYPE_PRECONFIG, nullptr, nullptr, 0);
    if (!inet) return false;
    // Stored before stop_ is read: interrupt() sets stop_ first and takes the handle then, so
    // one of the two sees the other.
    if (void* old = hInet_.exchange(inet)) InternetCloseHandle(old);
    if (stop_.load()) return false;      // disconnect() is the caller's, as for every failure

    // Bound the connect/receive so a dead or wedged station can't block the
    // connect worker (and thus a queued station switch) indefinitely. RECEIVE is
    // the mid-stream read-idle bound and is now named as such: one DWORD used to
    // set all three, so this bound could not be moved without moving connect too.
    DWORD to_conn = kConnectTimeoutMs, to_recv = kIcyReadIdleMs, to_send = kHandshakeIoMs;
    InternetSetOptionA(inet, INTERNET_OPTION_CONNECT_TIMEOUT, &to_conn, sizeof(to_conn));
    InternetSetOptionA(inet, INTERNET_OPTION_RECEIVE_TIMEOUT, &to_recv, sizeof(to_recv));
    InternetSetOptionA(inet, INTERNET_OPTION_SEND_TIMEOUT,    &to_send, sizeof(to_send));

    // InternetOpenUrlA parses the scheme; https is negotiated with TLS automatically
    // (same path the MusicBrainz/Discogs lookups already use).
    DWORD flags = INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE |
                  INTERNET_FLAG_PRAGMA_NOCACHE | INTERNET_FLAG_KEEP_CONNECTION;
    // Ask the server to interleave Shoutcast/Icecast now-playing metadata.
    const char* icy_hdr = "Icy-MetaData: 1\r\n";
    InternetSetStatusCallbackA(inet, &tellStep);
    start_.mark();
    HINTERNET conn = InternetOpenUrlA(inet, core::urlWithoutFragment(url_).c_str(), icy_hdr, (DWORD)-1L, flags, (DWORD_PTR)&start_);
    if (conn) InternetSetStatusCallbackA(conn, nullptr);      // the steps end here
    if (!conn) {
        const DWORD err = GetLastError();
        why_ = core::certFaultText(core::certFaultFromWinInet(err));
        slog("connect: failed, error %lu", (unsigned long)err);
        return false;
    }
    if (void* old = hConn_.exchange(conn)) InternetCloseHandle(old);
    if (stop_.load()) return false;

    // An error page is no audio. Shoutcast 1 answers "ICY 200 OK", which has no usable
    // status here, so only a clear error counts.
    DWORD status = 0, slen = sizeof(status), sidx = 0;
    if (HttpQueryInfoA(conn, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &slen, &sidx) &&
        status >= 400 && status < 600) {
        why_ = "the station answered HTTP " + std::to_string(status);
        slog("connect: HTTP %lu", (unsigned long)status);
        return false;
    }

    // icy-metaint = audio bytes between metadata blocks (absent/0 = no metadata).
    icy_metaint_ = 0;
    char  qbuf[64] = "icy-metaint";
    DWORD qlen = sizeof(qbuf), qidx = 0;
    if (HttpQueryInfoA(conn, HTTP_QUERY_CUSTOM, qbuf, &qlen, &qidx))
        icy_metaint_ = atoi(qbuf);
    icy_ = icy_metaint_ > 0;
    advertised_kbps_ = 0;
    for (const char* h : {"icy-br", "icy-name"}) {
        char  v[64] = "";
        std::snprintf(v, sizeof(v), "%s", h);
        DWORD vlen = sizeof(v) - 1, vidx = 0;
        if (!HttpQueryInfoA(conn, HTTP_QUERY_CUSTOM, v, &vlen, &vidx)) {
            if (GetLastError() == ERROR_INSUFFICIENT_BUFFER) icy_ = true;     // a long name is a name
            continue;
        }
        icy_ = true;
        if (h[4] == 'b') advertised_kbps_ = std::atoi(v);
    }
    char  tbuf[128] = "";
    DWORD tlen = sizeof(tbuf), tidx = 0;
    content_type_ = HttpQueryInfoA(conn, HTTP_QUERY_CONTENT_TYPE, tbuf, &tlen, &tidx) ? tbuf : "";
    peek_.clear(); peek_pos_ = 0;
    icy_counter_ = icy_metaint_;
    raw_buf_.clear();
    raw_pos_ = 0;
    slog("connect: icy_metaint=%d", icy_metaint_);
    return true;
#else
    // ── Slice 3: the ICY twin - curl CONNECT_ONLY, hand-spoken ICY request,
    // hand-parsed response headers (helpers above). Redirects followed by hand
    // (WinINet followed them internally), resolved via the portable
    // hlsResolveUrl twin, capped at 5 hops. ─────────────────────────────────
    std::string cur = url_;
    for (int hops = 0; ; ++hops) {
        IcyHop hop;
        const bool there = icyHop(cur, stop_, hop);
        start_.add(StartClock::Name, hop.name_ms); start_.add(StartClock::Connect, hop.connect_ms);
        start_.add(StartClock::Tls, hop.tls_ms);   start_.add(StartClock::Answer, hop.answer_ms);
        if (!there) { why_ = hop.why; return false; }
        if (!hop.redirect.empty()) {
            start_.redirect();
            if (hops >= 5) { slog("connect: redirect cap exceeded"); return false; }
            cur = hlsResolveUrl(cur, hop.redirect);       // absolute passes through
            slog("connect: redirect -> %s", cur.c_str());
            continue;
        }
        // Publish the connection in the slice-1 void* twin member - the shared
        // guards (rawRead's and onRead's hConn_ null checks) work unmodified.
        hConn_       = hop.easy;                          // hInet_ stays inert on Linux
        icy_metaint_ = hop.metaint;
        content_type_ = hop.content_type;
        advertised_kbps_ = hop.kbps;
        icy_ = hop.icy || hop.metaint > 0;
        peek_.clear(); peek_pos_ = 0;
        // Post-connect state init, same as the Windows block above - except
        // raw_buf_ is primed with the bytes the header reader received past the
        // terminator: THE offset-0 invariant. The first byte rawRead ever
        // serves is body offset 0, so readAudio()'s metaint arithmetic stays
        // exact. (Windows never sees leftover - WinINet consumes precisely the
        // headers.)
        icy_counter_ = icy_metaint_;
        raw_buf_.assign(hop.leftover.begin(), hop.leftover.end());
        raw_pos_ = 0;
        slog("connect: icy_metaint=%d", icy_metaint_);
        return true;
    }
#endif
}

void StreamSource::disconnect() {
#ifdef _WIN32
    interrupt();
#else
    // Slice 3: hConn_ holds the ICY twin's CURL easy handle (hInet_ is inert).
    if (void* h = hConn_.exchange(nullptr)) curl_easy_cleanup(static_cast<CURL*>(h));
#endif
    segDrop();
    hlsForgetKeys();
    hls_session_.reset();   // HLS: drop the keep-alive session (fresh one per
                            // re-handshake/re-pin - the lifetime the raw handle had)
    hls_origins_.clear();
    side_ = {};
    hls_reused_ = false;
}

// ─── HLS increment 1: resolve / poll / fetch (standalone, no audio path) ──────
// Walks the same chain VLC does: master -> variant (media playlist) -> .aac
// segments. Relative refs resolve against each response's post-redirect URL so
// the rj-tok / 50_<session> token propagates. All output goes to slog ([stream],
// %TEMP%\remoct-*.log). None of the continuous-stream path is touched.

// scheme://host[:port] of an address, or nothing.
static std::string originOf(const std::string& url) {
    const size_t at = url.find("://");
    if (at == std::string::npos) return {};
    std::string o = url.substr(0, std::min(url.find_first_of("/?#", at + 3), url.size()));
    if (o.size() <= at + 3 || o.find('@') != std::string::npos) return {};
    for (char& c : o) c = (char)std::tolower((unsigned char)c);
    return o;
}

// The listener has chosen something else. What connects to the servers of this station serves
// the next one as well, when it comes soon: a connection that has rested may be dead without
// anybody knowing. Both clocks, because one of them stands still while the computer sleeps.
static constexpr auto kKeepSession = std::chrono::seconds(30);

void StreamSource::hlsKeepSession() {
    if (mode_ != Mode::HLS || !hls_session_ || !heard_ || std::chrono::steady_clock::now() - hls_used_ > kKeepSession) return;
    segDrop();
    if (side_.warm && !(side_.warm->done.load() && side_.warm->ok)) side_ = {};
    hls_kept_ = { std::move(hls_session_), std::move(hls_origins_), std::move(side_), hls_used_, std::chrono::system_clock::now() };
    hls_session_.reset(); hls_origins_.clear(); side_ = {};
}

void StreamSource::hlsLearn(const std::string& segment_url) {
    const std::string from = originOf(url_), to = originOf(segment_url);
    if (from.empty() || to.empty()) return;
    if (hls_hosts_.size() >= 64 && !hls_hosts_.count(from)) hls_hosts_.clear();
    SegmentHost& h = hls_hosts_[from];
    if (h.origin == to) return;
    if (!h.origin.empty()) ++h.changed;
    h.origin = to;
}

// Beside the playlists: when it is late or fails, the segment makes its own connection as always.
// In a session of its own, because the connections of one must not be used by two threads at the
// same time (libcurl, CURLSHOPT_SHARE). The segments take it over when the request has ended.
void StreamSource::hlsWarm() {
    endWarms(false);
    const std::string from = originOf(url_);
    SegmentHost h;
    if (const auto it = hls_hosts_.find(from); it != hls_hosts_.end()) h = it->second;
    else if (is_iheart_) h.origin = "https://cloud-proxy-hls.revma.ihrhls.com";       // the same for all their stations
    if (h.origin.empty() || h.origin == from || h.changed >= 3 || hls_origins_.count(h.origin) || side_.origin == h.origin || warms_.size() >= 4) return;
    core::HttpSessionConfig cfg;
    cfg.timeout_ms = kHlsFetchMs;
    std::shared_ptr<core::IHttpSession> session = http_->openSession(cfg);
    if (!session) return;
    auto p = std::make_shared<Warm>();
    core::HttpRequest req;
    req.url = h.origin + "/"; req.method = "HEAD"; req.redirect = core::RedirectPolicy::FollowNone; req.max_body = 1024; req.cancel = &p->cancel;
    try {
        p->thread = std::thread([p = p.get(), session, req] {
            const auto t0 = std::chrono::steady_clock::now();
            long status = 0;
            try { status = session->fetch(req).status; } catch (...) {}
            slog("hls: %s reached after %d ms (HTTP %ld)", req.url.c_str(), (int)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count(), status);
            p->ok = status != 0;
            p->done.store(true);
        });
    } catch (const std::system_error&) { return; }
    side_ = { h.origin, std::move(session), p };
    warms_.push_back(std::move(p));
}

// They are told to end, and those that have are collected. Only the destructor waits for all.
void StreamSource::endWarms(bool all) {
    for (auto& w : warms_) std::atomic_ref<int32_t>(w->cancel).store(1, std::memory_order_release);
    std::erase_if(warms_, [all](std::shared_ptr<Warm>& w) {
        if (!all && !w->done.load()) return false;
        w->thread.join();
        return true;
    });
}

// The session with which this address is fetched. A warm-up that is nearly there is worth a
// moment; a new connection would need longer.
std::shared_ptr<core::IHttpSession> StreamSource::hlsSessionFor(const std::string& url) {
    if (!side_.session || originOf(url) != side_.origin) return hls_session_;
    if (const std::shared_ptr<Warm> w = side_.warm) {
        for (int i = 0; i < 100 && !w->done.load() && !stop_.load(); ++i) port::sleepMs(5);
        if (!w->done.load() || !w->ok) { side_ = {}; return hls_session_; }
        side_.warm.reset();
    }
    return side_.session;
}

bool StreamSource::hlsEnsureSession() {
    if (hls_session_) return true;
    Kept k = std::move(hls_kept_);
    hls_kept_ = {};
    if (k.session && hls_first_ && std::chrono::steady_clock::now() - k.used < kKeepSession && std::chrono::system_clock::now() - k.wall < kKeepSession) {
        hls_session_ = std::move(k.session); hls_origins_ = std::move(k.origins); side_ = std::move(k.side); hls_used_ = k.used;
        hls_reused_ = true;
        return true;
    }
    hls_reused_ = false;
    core::HttpSessionConfig cfg;
    cfg.user_agent = "";     // impl default == the exact UA the raw handle used
    cfg.timeout_ms = kHlsFetchMs;   // manifest/segment GET bound - see the constants above
    hls_session_ = http_->openSession(cfg);   // slice c: injected host services (was core::http())
    if (!hls_session_) { slog("hlsEnsureSession: openSession FAILED"); return false; }
    return true;
}

core::HttpRequest StreamSource::hlsRequest(const std::string& url) const {
    core::HttpRequest req;
    req.url             = url;
    req.pragma_no_cache = true;                 // baseline INTERNET_FLAG_PRAGMA_NOCACHE
    req.max_body        = (is_iheart_ ? 8u : 32u) * 1024u * 1024u;   // cap-and-keep; with pictures a segment can be large
    req.cancel          = &http_cancel_;         // plain int32 flag; ABI cancel type
    return req;
}

bool StreamSource::hlsJudge(const core::HttpResponse& res, const std::string& url) {
    hls_status_ = res.ok ? res.status : 0;
    if (res.cancelled) return false;            // our own stop, not a network failure
    if (!res.ok) {
        if (res.cert != core::CertFault::None) why_ = core::certFaultText(res.cert);
        slog("hlsGet: open FAILED%s%s url=%s", why_.empty() ? "" : ", ", why_.c_str(), url.c_str());
        return false;
    }
    if (res.read_error) {                       // baseline fails the call on a mid-body error
        slog("hlsGet: read err url=%s", url.c_str());
        return false;
    }
    if (res.status >= 400) {                    // non-2xx => session expiry/dead
        slog("hlsGet: HTTP %ld url=%s", res.status, url.c_str());
        return false;
    }
    if (res.truncated) slog("hlsGet: oversized body, abort");   // cap-and-keep, as baseline
    hls_used_ = std::chrono::steady_clock::now();
    for (const std::string& u : { url, res.final_url }) if (std::string o = originOf(u); !o.empty() && hls_origins_.size() < 32) hls_origins_.insert(std::move(o));
    return true;
}

// ─── A segment in pieces ──────────────────────────────────────────────────────
// A segment holds up to ten seconds of audio, and three are enough to begin. On a slow or
// distant connection the rest is what the listener would wait for. Only packed audio is played
// like this; MPEG-TS, fMP4 and encrypted segments are taken as a whole.
bool StreamSource::segStart(const std::string& url, std::vector<uint8_t>& out, bool& pieces) {
    auto f = std::make_unique<Coming>();
    Coming* p = f.get();
    p->url = url;
    core::HttpRequest req = hlsRequest(url);
    req.cancel  = &seg_cancel_;
    req.on_data = [p](const char* d, size_t n) {
        { std::lock_guard<std::mutex> lk(p->mtx); p->in.insert(p->in.end(), d, d + n); }
        p->cv.notify_one();
        return true;
    };
    try {
        p->thread = std::thread([p, session = hlsSessionFor(url), req = std::move(req)] {
            core::HttpResponse r;
            try { r = session->fetch(req); } catch (...) { r = {}; }
            { std::lock_guard<std::mutex> lk(p->mtx); p->res = std::move(r); p->done = true; }
            p->cv.notify_one();
        });
    } catch (const std::system_error&) { return hlsHttpGet(url, nullptr, &out, nullptr); }
    coming_ = std::move(f);

    size_t at = 0;                                     // behind the tags
    while (segTake(out)) {
        for (uint32_t tag; at < out.size() && (tag = framesync::id3v2Size(out.data() + at, out.size() - at)) != 0;) at += tag;
        if (at > (4u << 20)) break;
        if (out.size() < at + 16) continue;
        pieces = out[at] == 0xFF && (out[at + 1] & 0xE0) == 0xE0;
        if (pieces) return true;
        hls_whole_ = true;
        break;
    }
    while (segTake(out)) {}
    return segEnd();
}

bool StreamSource::segTake(std::vector<uint8_t>& out) {
    std::vector<uint8_t> got;
    const double asked = start_.now();
    {
        std::unique_lock<std::mutex> lk(coming_->mtx);
        coming_->cv.wait(lk, [&] { return !coming_->in.empty() || coming_->done; });
        got.swap(coming_->in);
    }
    start_.add(StartClock::Segment, start_.now() - asked);
    out.insert(out.end(), got.begin(), got.end());
    return !got.empty();
}

bool StreamSource::segEnd() {
    const std::unique_ptr<Coming> f = std::move(coming_);
    f->thread.join();
    return hlsJudge(f->res, f->url);
}

bool StreamSource::segRest() {
    const std::string url = coming_->url;
    if (segEnd()) { slog("hlsFetchSegment: %zu bytes, in pieces", hls_.seg.size()); return true; }
    if (stop_.load()) return false;
    slog("hls: a segment broke off after %zu bytes, asking for it again", hls_.seg.size());
    std::vector<uint8_t> again;
    if (!hlsHttpGet(url, nullptr, &again, nullptr) || again.size() < hls_.seg.size()
        || std::memcmp(again.data(), hls_.seg.data(), hls_.seg.size()) != 0) return false;
    hls_.seg = std::move(again);                       // seg_pos stays: the rest is behind it
    return true;
}

void StreamSource::segDrop() {
    if (!coming_) return;
    std::atomic_ref<int32_t>(seg_cancel_).store(1, std::memory_order_release);
    coming_->thread.join();
    coming_.reset();
    std::atomic_ref<int32_t>(seg_cancel_).store(0, std::memory_order_release);
    if (stop_.load()) std::atomic_ref<int32_t>(seg_cancel_).store(1, std::memory_order_release);
}

// Short-lived GET over the shared keep-alive session (via the core::IHttp seam).
// Captures body (text and/or bytes) and, optionally, the post-redirect URL.
// stop_ rides in as the request's cancel token - the transport polls it per chunk,
// preserving the baseline's prompt mid-segment abort on stop.
bool StreamSource::hlsHttpGet(const std::string& url, std::string* out_text,
                              std::vector<uint8_t>* out_bytes, std::string* out_final_url,
                              const hls::Range& range) {
    if (!hls_session_) return false;
    core::HttpRequest req = hlsRequest(url);
    if (range.len)
        req.headers.push_back({ "Range", "bytes=" + std::to_string(range.from) + "-" + std::to_string(range.from + range.len - 1) });
    const double asked = start_.now();
    core::HttpResponse res = hlsSessionFor(url)->fetch(req);
    start_.add(out_text ? StartClock::List : StartClock::Segment, start_.now() - asked);
    if (!hlsJudge(res, url)) return false;
    if (range.len && res.status != 206) {       // the server sent all of it
        if (range.from >= res.body.size()) { slog("hlsGet: no byte range from this server"); return false; }
        res.body = res.body.substr((size_t)range.from, (size_t)range.len);
    }

    if (out_final_url)                          // URL after redirects (token lives here)
        *out_final_url = res.final_url.empty() ? url : res.final_url;
    if (out_text)  *out_text = res.body;
    if (out_bytes) out_bytes->assign(res.body.begin(), res.body.end());
    return true;
}

// First non-comment, non-blank line of a playlist (a URI).
std::string StreamSource::hlsFirstUri(const std::string& body) {
    size_t i = 0;
    while (i < body.size()) {
        size_t e = body.find('\n', i);
        if (e == std::string::npos) e = body.size();
        std::string line = body.substr(i, e - i);
        while (!line.empty() && (line.back()=='\r'||line.back()==' '||line.back()=='\t')) line.pop_back();
        size_t s = line.find_first_not_of(" \t");
        if (s != std::string::npos) line = line.substr(s);
        if (!line.empty() && line[0] != '#') return line;
        i = e + 1;
    }
    return {};
}

std::string StreamSource::hlsResolveUrl(const std::string& base, const std::string& ref) {
    if (ref.rfind("http://", 0) == 0 || ref.rfind("https://", 0) == 0) return ref;  // absolute
#ifdef _WIN32
    char out[2048]; DWORD len = sizeof(out);
    if (InternetCombineUrlA(base.c_str(), ref.c_str(), out, &len, ICU_NO_ENCODE))
        return std::string(out, len);
    return ref;                                // fallback: hand back as-is
#else
    // Portable twin of InternetCombineUrlA for the manifest shapes this call
    // actually sees: scheme-relative ("//host/…"), host-relative ("/path"),
    // and directory-relative refs against the (query-stripped) base.
    size_t scheme_end = base.find("://");
    if (scheme_end == std::string::npos) return ref;
    if (ref.rfind("//", 0) == 0)                       // scheme-relative
        return base.substr(0, scheme_end + 1) + ref;
    size_t host_start = scheme_end + 3;
    if (!ref.empty() && ref[0] == '/') {               // host-relative
        size_t path_start = base.find('/', host_start);
        return (path_start == std::string::npos ? base : base.substr(0, path_start)) + ref;
    }
    std::string b = base;                              // directory-relative
    size_t q = b.find_first_of("?#", host_start);
    if (q != std::string::npos) b = b.substr(0, q);
    size_t last = b.rfind('/');
    if (last == std::string::npos || last < host_start) return b + "/" + ref;
    return b.substr(0, last + 1) + ref;
#endif
}

bool StreamSource::hlsResolveMaster() {
    std::string body, final_url;
    if (!hlsHttpGet(hls_.master_url, &body, nullptr, &final_url)) {
        slog("hlsResolveMaster: GET master FAILED"); return false;
    }
    if (body.find("#EXT-X-STREAM-INF") != std::string::npos) {        // master w/ variants
        std::string variant = is_iheart_ ? hlsFirstUri(body) : hls::pickVariant(body);
        if (variant.empty()) { slog("hlsResolveMaster: no variant URI"); return false; }
        hls_.variant_url = hlsResolveUrl(final_url, variant);
        slog("hlsResolveMaster: variant=%s", hls_.variant_url.c_str());
    } else if (body.find("#EXTINF") != std::string::npos) {           // already a media playlist
        hls_.variant_url = final_url;
        slog("hlsResolveMaster: media playlist direct url=%s", final_url.c_str());
    } else {
        slog("hlsResolveMaster: unrecognized body (%zu bytes)", body.size());
        return false;
    }
    hls_.last_seq = 0; hls_.any_seq = false;    // fresh session -> reset sequence baseline
    return true;
}

bool StreamSource::hlsPollMedia() {
    std::string body, final_url;
    if (!hlsHttpGet(hls_.variant_url, &body, nullptr, &final_url)) {
        slog("hlsPollMedia: GET variant FAILED (session likely expired)"); return false;
    }
    size_t p = body.find("#EXT-X-TARGETDURATION:");
    if (p != std::string::npos) { int td = atoi(body.c_str()+p+22); if (td > 0) hls_.target_dur_ms = td*1000; }

    bool have_seq = false; uint64_t media_seq = 0;
    p = body.find("#EXT-X-MEDIA-SEQUENCE:");
    if (p != std::string::npos) { media_seq = strtoull(body.c_str()+p+22, nullptr, 10); have_seq = true; }

    hls_.ended = body.find("#EXT-X-ENDLIST") != std::string::npos;
    bool disc = body.find("#EXT-X-DISCONTINUITY") != std::string::npos;

    // Live-edge re-pin (digital only). An iHeart ad pod begins with a
    // discontinuity. Because our digital session is independent (its own
    // listenerId / SSAI stitch), our ad pod can run longer than the broadcast
    // avail, so playing it through sequentially leaves us drifting behind the
    // shared live program - the web player seeks back to the live edge after the
    // pod, we don't. So on AD ONSET (first discontinuity of a break) we ask the
    // producer to re-handshake, which re-primes to the live edge and rejoins the
    // program in step with the web player. One-shot per break: fire on the first
    // discontinuity, then suppress for a cooldown (covers a whole pod, which
    // contains several discontinuities), then re-arm for the next break.
    if (digital_active_.load()) {
        // F6 re-pin mode gates the immediate ad-onset re-pin (f6-repin-finalize).
        // Ad-Escape (1) needs hard evidence (a PAID spot or cartcut churn); Hybrid (2)
        // also accepts the disc landing on a spot/ad segment, parsed FRESH here - at a
        // genuine ad onset the first ad segment arrives WITH the discontinuity, while a
        // talk-show disc lands on 'other' and must not fire (measured: 122 of 190 logged
        // discs sat on talk segments). Timed (3) keeps its legacy floor-only behaviour
        // (no disc fire); Off (0) never re-pins. Arm/cooldown bookkeeping is untouched
        // so a live mode switch stays coherent.
        const int rmode = repin_mode_.load();
        bool discFire = false;
        if (disc && hls_repin_armed_ && (rmode == 1 || rmode == 2)) {
            bool discSpot = false, discPaid = false;
            size_t dle = body.rfind("#EXTINF");
            if (dle != std::string::npos) {
                std::string dseg = body.substr(dle);
                char dsp = 0;
                size_t dp = dseg.find("song_spot=");
                if (dp != std::string::npos) {
                    size_t c = dp + 10;
                    while (c < dseg.size() && (dseg[c] == '\\' || dseg[c] == '"')) ++c;
                    if (c < dseg.size()) dsp = dseg[c];
                }
                bool dneg = dseg.find("spotInstanceId=\\\"-1\\\"") != std::string::npos ||
                            dseg.find("spotInstanceId=\"-1\"")     != std::string::npos;
                discSpot = (dsp == 'T');
                discPaid = (dsp == 'T' && !dneg);
            }
            const uint32_t dnow = port::tickMs();
            discFire = (rmode == 1) ? (discPaid || repinHardEvidence(dnow))
                                    : (discPaid || discSpot || repinHardEvidence(dnow));
        }
        if (discFire) {
            hls_repin_pending_.store(true);
            hls_repin_armed_ = false;
            hls_repin_cooldown_until_ = port::tickMs() + 90000;   // ~one ad pod
            slog("hlsPollMedia: AD-ONSET discontinuity -> requesting live-edge re-pin");
        } else if (!hls_repin_armed_ &&
                   (int32_t)(port::tickMs() - hls_repin_cooldown_until_) >= 0) {
            hls_repin_armed_ = true;
            slog("hlsPollMedia: live-edge re-pin re-armed (cooldown elapsed)");
        }
    }

    int new_count = 0;
    bool too_big = false;
    std::vector<hls::Segment> list = hls::segments(body, media_seq, &too_big);
    const int total = (int)list.size();
    size_t taken = 0;
    for (hls::Segment& g : list) {
        if (too_big) break;
        // Without a sequence number the first segment is number 0 (RFC 8216, 4.3.3.2).
        if (hls_.any_seq && g.seq <= hls_.last_seq) continue;
        hls_.any_seq = true;
        hls_.last_seq = g.seq;                  // advance high-water mark
        new_count++;
        for (std::string* u : {&g.uri, &g.key.uri, &g.map.uri, &g.map.key.uri})
            if (!u->empty()) *u = hlsResolveUrl(final_url, *u);
        too_big = (taken += hls::bytes(g)) > hls::kMaxList;
        hls_.pending.push_back(std::move(g));
    }
    if (too_big) { fatal_ = "the playlist of this station is too large"; return false; }
    hls_.last_poll = port::tickMs();
    if (new_count) hls_.last_new = hls_.last_poll;
    // Prime-to-music-boundary (clip fix): during a re-pin's connect poll only, record
    // where the first in-window ad->music boundary sits so hlsConnect can prime from
    // the song start. Gated on hls_priming_ so normal (non-connect) polls are untouched.
    if (hls_priming_)
        hls_prime_boundary_ = hlsFirstMusicBoundary(body);
    if (is_iheart_ && hls_priming_ && !heard_) iheart_wait_ = body;                      // the first one: after the first sound
    else if (is_iheart_) { iheart_wait_.clear(); updateIHeartNowPlaying(body); }         // reconcile manifest + trackHistory
    // Diagnostic: live-edge offset. newest = last seq advertised in the manifest;
    // next_play ≈ the segment we're about to play (front of pending). edgeLag is
    // how many segments behind the live edge our audio is - watch this across an
    // ad break to see the drift, and confirm the re-pin collapses it.
    uint64_t newest_seq = have_seq ? (media_seq + (uint64_t)(total > 0 ? total - 1 : 0)) : 0;
    long long next_play = (long long)hls_.last_seq - (long long)hls_.pending.size() + 1;
    long long edge_lag  = (long long)newest_seq - next_play;

    // --- drift instrumentation (logging only; no behavior change) --------------
    // Segment numbers are GLOBAL and clock-locked: the same number is the same
    // broadcast instant across every session, so newest=<n> vs the line timestamp
    // IS broadcast-now. nextPlay is the segment at the front of our queue; edgeLag
    // is how many segments our queue sits behind the live edge. ringSec is decoded
    // audio buffered ahead of the speaker (so true playback ≈ nextPlay minus
    // ringSec). cls is the NEWEST segment's content: music; spot-ad (song_spot=T
    // with a real spotInstanceId = a paid commercial); spot-id (song_spot=T,
    // spotInstanceId=-1 = station id / promo / voice-track); or other. pdt flips
    // to 1 only if iHeart ever starts emitting EXT-X-PROGRAM-DATE-TIME (it doesn't
    // today) - that would unlock the web player's continuous live-pin. Across hours
    // these let us see exactly when/how we drift and which content precedes it.
    bool pdt = body.find("#EXT-X-PROGRAM-DATE-TIME") != std::string::npos;
    const char* cls = "none";
    {
        size_t le = body.rfind("#EXTINF");           // newest segment is the last EXTINF
        if (le != std::string::npos) {
            std::string seg = body.substr(le);
            char spot = 0;
            size_t sp = seg.find("song_spot=");
            if (sp != std::string::npos) {
                size_t c = sp + 10;
                while (c < seg.size() && (seg[c] == '\\' || seg[c] == '"')) ++c;
                if (c < seg.size()) spot = seg[c];
            }
            bool idNeg = seg.find("spotInstanceId=\\\"-1\\\"") != std::string::npos ||
                         seg.find("spotInstanceId=\"-1\"")     != std::string::npos;
            if      (spot == 'M' || spot == 'F') cls = "music";
            else if (spot == 'T')                cls = idNeg ? "spot-id" : "spot-ad";
            else                                 cls = "other";
        }
    }
    // Publish newest-segment class for the staging lane's coordinator to poll
    // (edgeIsMusic()): 1 music, 2 ad (spot-ad/spot-id), 3 other, 0 none.
    last_cls_.store(cls[0]=='m' ? 1 : cls[0]=='s' ? 2 : cls[0]=='o' ? 3 : 0,
                    std::memory_order_relaxed);
    double ring_sec = (double)ringAvailable() / (double)(SAMPLE_RATE * CHANNELS);

    slog("hlsPollMedia: target=%dms mseq=%llu total=%d new=%d disc=%d pending=%zu "
         "newest=%llu nextPlay=%lld edgeLag=%lld(~%.0fs) ringSec=%.1f cls=%s pdt=%d digital=%d armed=%d",
         hls_.target_dur_ms, (unsigned long long)media_seq, total, new_count, disc?1:0, hls_.pending.size(),
         (unsigned long long)newest_seq, next_play, edge_lag, edge_lag * (hls_.target_dur_ms / 1000.0),
         ring_sec, cls, pdt?1:0, digital_active_.load()?1:0, hls_repin_armed_?1:0);

    // Live-Edge mode (f6-live-edge, F6 mode 4): follow the live edge the way a browser
    // HLS engine does - DRIFT itself is the trigger, no ad-evidence, no floor timer,
    // no disc logic. When playback falls >= EDGE_LAG_MAX segments behind the edge,
    // re-anchor via the same pending/arm/cooldown path the other triggers use, so a
    // burst of drift = one re-anchor then the 90s cooldown (cannot storm). A healthy
    // stream rides at <=2 segments (measured), well under the threshold, so a normal
    // show never fires. This is the mode that fixes the ad-free countdown drift: the
    // web player stays on the current song because it never leaves the edge; mode 4
    // reproduces that (including playing through ads at the edge - always-current is
    // the point; the escape modes 1-3 keep their event-triggered meaning and their
    // drift-tolerant stability).
    if (have_seq && repin_mode_.load() == 4 && hls_repin_armed_ &&
        edge_lag >= EDGE_LAG_MAX) {
        hls_repin_pending_.store(true);
        hls_repin_armed_ = false;
        hls_repin_cooldown_until_ = port::tickMs() + 90000;
        slog("hlsPollMedia: live-edge drift %lld segs behind -> re-anchor to edge", edge_lag);
    }
    return true;
}

void StreamSource::hlsForgetKeys() {
    for (KeptKey& k : hls_keys_) aes::wipe(k.key.data(), k.key.size());
    hls_keys_.clear();
}

// The key of an encrypted segment. Neither the key nor its address is ever logged.
bool StreamSource::hlsKey(const std::string& url, aes::Block& out) {
    for (const KeptKey& k : hls_keys_) if (k.url == url) { out = k.key; return true; }
    if (!hls_session_) return false;
    core::HttpRequest req;
    req.url = url; req.pragma_no_cache = true; req.max_body = 1024; req.cancel = &http_cancel_;
    core::HttpResponse res = hls_session_->fetch(req);
    if (res.cancelled) return false;
    const bool ok = res.ok && !res.read_error && res.status < 400 && res.body.size() == out.size();
    if (ok) {
        std::memcpy(out.data(), res.body.data(), out.size());
        if (hls_keys_.size() >= 4) { aes::wipe(hls_keys_.front().key.data(), out.size()); hls_keys_.erase(hls_keys_.begin()); }
        hls_keys_.push_back({ url, out });
    } else {
        why_ = res.status >= 400 ? "the station did not give out the key of this encrypted stream (HTTP " + std::to_string(res.status) + ")"
             : res.cert != core::CertFault::None ? core::certFaultText(res.cert)
                                 : "the key of this encrypted stream could not be read";
    }
    aes::wipe(res.body.data(), res.body.size());
    slog("hlsKey: %s, HTTP %ld", ok ? "new key" : "NO key", res.status);
    return ok;
}

bool StreamSource::hlsFetch(const std::string& url, const hls::Range& r, const hls::Key& k, const aes::Block& iv, std::vector<uint8_t>& out) {
    if (!k.aes && !k.locked.empty()) {
        const std::string how = " (" + radioText(k.locked).substr(0, 40) + ")";
        fatal_ = k.licence ? "this station is protected" + how + " and plays only in its own player"
                           : "this station uses an encryption that is not supported" + how;
        slog("hls: %s", fatal_.c_str());
        return false;
    }
    if (!hlsHttpGet(url, nullptr, &out, nullptr, r)) return false;
    if (!k.aes) return true;
    if (sniff::segment(out.data(), out.size())) { slog("hls: not encrypted, whatever the playlist says"); return true; }
    if (k.bad_iv) slog("hls: the IV in the playlist is damaged, using the number of the segment");
    aes::Block key{};
    if (!hlsKey(k.uri, key)) return false;
    // Padding that fits speaks for the key. Without it the data has to show that it is a segment:
    // it may only have been cut short. What is in the segment is for hlsUnwrap to judge.
    const bool fits = aes::cbcDecrypt(out, key, iv), ok = fits || sniff::segment(out.data(), out.size());
    aes::wipe(key.data(), key.size());
    if (ok && !fits) slog("hls: an encrypted segment without a proper end, %zu bytes used", out.size());
    if (!ok) {
        why_ = "this encrypted stream could not be decrypted with the station's key";
        slog("hls: %s", why_.c_str());
        hlsForgetKeys();                        // perhaps only out of date
    }
    return ok;
}

bool StreamSource::hlsFetchSegment(const hls::Segment& g, std::vector<uint8_t>& out, bool* pieces) {
    out.clear();
    if (g.fresh || hls_.jump) mp4_.newTimeline();
    hls_.jump = false;
    if (!g.map.uri.empty() && (g.map.uri != hls_.map_uri || !(g.map.range == hls_.map_range))) {
        std::vector<uint8_t> init, tags;
        if (!hlsFetch(g.map.uri, g.map.range, g.map.key, hls::ivFor(g.map.key, g.seq), init)) { slog("hlsFetchSegment: no initialization section"); return false; }
        if (sniff::isMp4(init.data(), init.size())) { mp4_lead_.clear(); mp4_.feed(init.data(), init.size(), mp4_lead_, tags); }
        else { std::vector<uint8_t> none; ts_.feed(init.data(), init.size(), none, tags); }
        hls_.map_uri = g.map.uri; hls_.map_range = g.map.range;
        slog("hlsFetchSegment: initialization section, %zu bytes", init.size());
    }
    // With enough in hand there is nothing to gain, and a segment that is there cannot break off.
    if (pieces && !hls_whole_ && hls_session_ && hls_session_->streams() && !g.key.aes && g.key.locked.empty() && !g.range.len && g.map.uri.empty()
        && ringAvailable() < 4 * SAMPLE_RATE * CHANNELS) {
        if (!segStart(g.uri, out, *pieces)) { slog("hlsFetchSegment: FAILED url=%s", g.uri.c_str()); return false; }
        if (*pieces) return true;
    }
    else if (!hlsFetch(g.uri, g.range, g.key, hls::ivFor(g.key, g.seq), out)) { slog("hlsFetchSegment: FAILED url=%s", g.uri.c_str()); return false; }
    slog("hlsFetchSegment: %zu bytes", out.size());
    return true;
}

// HLS branch of connect(): no persistent ICY connection - instead resolve the
// master, poll the first media playlist, and prime near the live edge so tune-in
// latency feels like a direct stream rather than a full window behind. Runs on
// the caller/connect-worker thread before the producer spawns (and again on the
// producer thread for reconnect, where re-resolving the master refreshes the
// session token). hls_ is owned by exactly one thread at a time, so no lock.
// Append the iHeart web-player param set to a raw zc####/hls.m3u8 base URL so the
// edge mints a token and serves the ad-reduced DIGITAL rendition. Uses the minimal
// anonymous param set (no profileId/skey - proven sufficient by StreamHandshakeProbe)
// with a fresh random listenerId per connect. Returns base unchanged if it isn't a
// bare iHeart URL we can parameterize.
std::string StreamSource::hlsBuildDigitalUrl(const std::string& base, const std::string& minted_profile) {
    if (base.find('?') != std::string::npos) return base;     // already parameterized
    std::string id;
    size_t p = base.find("/zc");
    if (p != std::string::npos) {
        p += 3;
        while (p < base.size() && std::isdigit((unsigned char)base[p])) id += base[p++];
    }
    if (id.empty()) return base;

    // Identity arm (probe, gated in hlsConnect). ANON (minted_profile empty, the default
    // and shipped behavior): fresh random listenerId, no profileId/skey. MINTED: a real
    // anonymous profileId (== skey), empty listenerId - mirroring the web player. Every
    // other param is identical between the two arms; the anon path stays byte-identical.
    std::string lid;
    if (minted_profile.empty()) {
        static bool seeded = false;
        if (!seeded) { std::srand(port::tickMs()); seeded = true; }
        static const char* H = "0123456789abcdef";
        lid.reserve(32);
        for (int i = 0; i < 32; ++i) lid += H[std::rand() & 15];
    }   // minted arm: lid stays empty (real profile, empty listenerId)

    std::string url = base + "?streamid=" + id +
        "&zip=&aw_0_1st.playerid=iHeartRadioWebPlayer&clientType=web&companionAds=false"
        "&deviceName=web-mobile&dist=iheart&host=webapp.US&listenerId=" + lid +
        "&playedFrom=157&pname=live_profile&stationid=" + id +
        "&terminalId=159&territory=US&us_privacy=1-N-";
    if (!minted_profile.empty())
        url += "&profileId=" + minted_profile + "&aw_0_1st.skey=" + minted_profile;
    return url;
}

bool StreamSource::hlsConnect() {
    if (!hlsEnsureSession()) { slog("hlsConnect: session FAILED"); return false; }
    std::string master = url_;          // the canonical zc####/hls.m3u8 the user pasted
    content_type_.clear(); peek_.clear(); peek_pos_ = 0;
    advertised_kbps_ = 0; icy_ = false;
    ts_.reset(); mp4_.reset(); mp4_lead_.clear();
    hls_ = HlsState{};
    hls_.last_new = port::tickMs();
    // Stream mode: try the digital (web-player, ad-reduced) rendition first when the
    // user prefers it on an iHeart URL; otherwise the raw broadcast. The actual
    // fallback decision is made after resolve+poll below.
    ++connect_seq_;
    digital_active_.store(false);
    bool want_digital = prefer_digital_.load() && IHeartRadio::isIHeartUrl(master);
    // Identity A/B arm (probe): use a minted anonymous profileId ONLY when the arm is
    // selected AND the deep log is enabled (probe context) - otherwise force anon, so
    // the shipped binary and every non-probe session are unchanged. Mint is lazy and
    // fail-closed: on any mint failure we keep id_variant_="anon" and build the anon URL.
    id_variant_ = "anon";
    id_profile_tail_.clear();
    id_mint_ok_ = false;
    std::string minted_profile;   // empty -> hlsBuildDigitalUrl takes the anon branch
    if (want_digital && probe_minted_.load() && IHeartDeepLog::enabled()) {
        iheart_identity_ = IHeartIdentity::mintOrLoad(*http_,
            [](const std::string& s){ slog("%s", s.c_str()); });
        if (iheart_identity_.ok) {
            id_variant_      = "minted";
            id_profile_tail_ = iheart_identity_.profileTail();
            id_mint_ok_      = true;
            minted_profile   = iheart_identity_.profileId;
            slog("hlsConnect: minted identity arm (profile ...%s)", id_profile_tail_.c_str());
        } else {
            slog("hlsConnect: mint FAILED -> anon handshake fallback");   // fail closed
        }
    }
    hls_.master_url = want_digital ? hlsBuildDigitalUrl(master, minted_profile) : master;
    // iHeart now-playing: primary source is the variant manifest's EXTINF tags
    // (freeze-proof), trackHistory module as fallback. Set this up BEFORE the initial
    // poll so hlsPollMedia parses the manifest on connect - otherwise the producer's
    // first trackHistory fallback can clobber the (not-yet-set) manifest result on a
    // station switch. resolve() is url-aware, so switching re-resolves cleanly.
    is_iheart_          = IHeartRadio::isIHeartUrl(url_);
    last_iheart_poll_   = 0;
    iheart_wait_.clear();
    iheart_th_cache_.clear();
    iheart_th_ended_    = -1;
    ih_sm_.reset();
    if (is_iheart_) {
        iheart_.setLogger([](const std::string& s){ slog("%s", s.c_str()); });
        // The number, and the name of a station heard before. Everything else comes with
        // updateIHeartNowPlaying(): up to three requests to other servers, and at a start the
        // listener waits for none of them.
        iheart_.begin(url_);
        station_id_.store(iheart_.stationId(), std::memory_order_release);
    }
    // Resolve + initial poll. If a requested DIGITAL attempt fails at any step, fall
    // back to the raw broadcast URL once, so a changed/blocked handshake degrades to
    // exactly today's behavior (never worse).
    hls_priming_        = true;    // arm the prime-to-boundary scan for the connect poll(s)
    hls_prime_boundary_ = -1;
    if (hls_first_) {
        if (hls_reused_) slog("hlsConnect: with the connections of the last station");
        hlsWarm();
    }
    hls_status_ = 0;
    bool resolved_ok = hlsResolveMaster() && hlsPollMedia();
    if (!resolved_ok && hls_reused_ && hls_status_ == 0 && !stop_.load() && fatal_.empty()) {
        slog("hlsConnect: they are no longer good, once more with new ones");
        why_.clear();
        hls_session_.reset(); hls_origins_.clear(); side_ = {}; hls_reused_ = false;
        hls_.variant_url.clear(); hls_.pending.clear(); hls_.last_seq = 0; hls_.any_seq = false;
        resolved_ok = hlsEnsureSession() && hlsResolveMaster() && hlsPollMedia();
    }
    if (want_digital && resolved_ok) {
        digital_active_.store(true);
        slog("hlsConnect: DIGITAL rendition active (seq=%d)", connect_seq_.load());
    } else if (want_digital && !resolved_ok) {
        slog("hlsConnect: digital attempt FAILED -> falling back to raw broadcast");
        hls_.master_url = master;
        hls_.variant_url.clear();
        hls_.pending.clear();
        hls_.last_seq = 0; hls_.any_seq = false;
        if (!hlsResolveMaster() || !hlsPollMedia()) {
            slog("hlsConnect: raw fallback also FAILED");
            return false;
        }
        slog("hlsConnect: raw fallback OK (seq=%d)", connect_seq_.load());
    } else if (!resolved_ok) {
        slog("hlsConnect: resolve/poll FAILED");
        return false;
    } else {
        slog("hlsConnect: raw rendition active (seq=%d)", connect_seq_.load());
    }
    // Prime near the live edge. On a re-pin (Section A clip fix), if the fresh manifest
    // showed a clean ad->music boundary in-window, prime from the song's first segment
    // so audio lands at the song start instead of ~2 segments behind live. Otherwise
    // (first tune-in, no clean boundary visible, or scan ambiguous) keep the last ~2
    // queued segments -- the unchanged, working live-edge prime. Fail toward current
    // behaviour whenever the boundary is not unambiguous (hls_prime_boundary_ <= 0).
    bool primed_boundary = false;
    if (hls_repin_active_ && digital_active_.load() &&
        hls_prime_boundary_ > 0 &&
        (size_t)hls_prime_boundary_ < hls_.pending.size()) {
        hls_.pending.erase(hls_.pending.begin(),
                           hls_.pending.begin() + hls_prime_boundary_);
        primed_boundary = true;
        slog("hlsConnect: re-pin primed to music boundary (idx=%d) pending=%zu",
             hls_prime_boundary_, hls_.pending.size());
    }
    // A recording has its end and its beginning. An end tag on a later piece of a station is only
    // what is left of a live window, and its older pieces are often gone.
    if (hls_first_) hls_finite_ = hls_.ended && !is_iheart_ && !hls_.pending.empty() && hls_.pending.front().seq <= 1;
    hls_first_ = false;
    if (hls_finite_) {
        if (hls_any_) std::erase_if(hls_.pending, [&](const hls::Segment& g) { return g.seq <= hls_got_; });
        slog("hlsConnect: a finished recording, %zu segments to play", hls_.pending.size());
    } else if (!primed_boundary && hls_.pending.size() > 2)   // unchanged live-edge fallback
        hls_.pending.erase(hls_.pending.begin(), hls_.pending.end() - 2);
    hls_priming_ = false;
    icy_metaint_ = 0;                   // HLS metadata isn't ICY - readAudio passes straight through
    icy_counter_ = 0;
    raw_buf_.clear(); raw_pos_ = 0;
    if (is_iheart_)
        slog("hlsConnect: iHeart station - manifest-primary now-playing (station=\"%s\")",
             iheart_.stationName().c_str());
    slog("hlsConnect: primed pending=%zu variant=%s",
         hls_.pending.size(), hls_.variant_url.c_str());
    return true;
}

// ── iHeart manifest-primary now-playing ──────────────────────────────────────
// iHeart embeds the live song (and ad markers) directly in the variant playlist's
// per-segment EXTINF tags, e.g.:
//   #EXTINF:10,title="Listen To Your Heart",artist="D.H.T.",url="song_spot=\"M\" ..."
// Unlike trackHistory (which freezes for minutes during long breaks), the manifest
// rides the audio - it can't go stale while music plays. We read the live-edge
// segment's tag, classify song vs ad, and drive now_playing_ from it.
//   song: real artist + title, not flagged spot -> "Artist - Title"
//   ad:   song_spot="T" / blank artist / Spot Block -> "<station> - Commercial break"
//         (the scrobbler's looksLikeRealTrack already drops "commercial break")
// Discriminator verified against zc4366 + zc1469 song and ad captures.

// Read a quoted EXTINF attribute, honoring iHeart's backslash-escaped inner quotes.
static std::string mfAttr(const std::string& line, const char* key) {
    size_t k = line.find(key);
    if (k == std::string::npos) return {};
    size_t start = k + std::strlen(key);
    size_t i = start;
    while (i < line.size()) {
        if (line[i] == '"' && line[i-1] != '\\') break;   // unescaped closing quote
        ++i;
    }
    std::string v = line.substr(start, i - start), out;
    for (size_t j = 0; j < v.size(); ++j) {               // unescape \" -> "
        if (v[j] == '\\' && j + 1 < v.size() && v[j+1] == '"') { out += '"'; ++j; }
        else out += v[j];
    }
    return out;
}
static std::string mfTrim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t");
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(" \t");
    return s.substr(a, b - a + 1);
}

// Classify the manifest's live-edge segment. iHeart embeds per-segment metadata in
// the EXTINF tag. Three outcomes, because a blank/boundary marker is NOT an ad:
//   Song : real artist + song_spot="M"/"F"            -> "Artist - Title"
//   Ad   : song_spot="T", or an active "Spot Block"   -> a commercial is playing now
//   None : "Spot Block End" / length="00:00:00" / blank with no ad flag
//          -> the manifest can't tell us; defer to trackHistory
// Verified: The Breeze songs are song_spot="M"; Breeze ads song_spot="T"; Z100 songs
// leave the manifest stuck on "Spot Block End" (None) while trackHistory has the song;
// Z100 active ads show "Spot Block" with a real length (Ad).
// (enum IHeartMfCls now lives in IHeartNowPlayingSM.h, included via StreamSource.h.)

static IHeartMfCls classifyIHeartManifest(const std::string& body,
                                          std::string& artistOut, std::string& titleOut) {
    std::string last;                                     // live-edge EXTINF with a title= attr
    size_t i = 0;
    while (i < body.size()) {
        size_t e = body.find('\n', i);
        if (e == std::string::npos) e = body.size();
        if (body.compare(i, 7, "#EXTINF") == 0) {
            std::string line = body.substr(i, e - i);
            if (line.find("title=\"") != std::string::npos) last = line;
        }
        i = e + 1;
    }
    if (last.empty()) return IHeartMfCls::None;

    std::string title  = mfTrim(mfAttr(last, "title=\""));
    std::string artist = mfTrim(mfAttr(last, "artist=\""));

    char spot = 0;                                        // song_spot letter (M/F=song, T=ad)
    size_t sp = last.find("song_spot=");
    if (sp != std::string::npos) {
        size_t c = sp + 10;
        while (c < last.size() && (last[c] == '\\' || last[c] == '"')) ++c;
        if (c < last.size()) spot = last[c];
    }

    bool spotBlock    = title.find("Spot Block") != std::string::npos;
    bool spotBlockEnd = title.find("Spot Block End") != std::string::npos;
    bool zeroLen      = last.find("length=\\\"00:00:00\\\"") != std::string::npos ||
                        last.find("length=\"00:00:00\"")     != std::string::npos;

    // Real song: a genuine artist, not flagged as a spot.
    if (!artist.empty() && spot != 'T' && !spotBlock) {
        artistOut = artist; titleOut = title;
        return IHeartMfCls::Song;
    }
    // Boundary / zero-length / "Spot Block End": the manifest is stuck or blank here.
    if (spotBlockEnd || zeroLen) return IHeartMfCls::None;
    // Confident active ad: explicit traffic flag, or a Spot Block that's actually running.
    if (spot == 'T' || spotBlock)  return IHeartMfCls::Ad;
    return IHeartMfCls::None;                             // blank/ambiguous -> defer
}

// Reconcile the two iHeart sources into a debounced now-playing state. Both the
// manifest and trackHistory lie in different ways (The Breeze: manifest reliable,
// trackHistory freezes; Z100: manifest stuck on "Spot Block End", trackHistory
// reliable; and The Breeze's manifest can even show a PHANTOM ad over a real song).
// So we trust confident songs instantly, make ads earn corroboration + persistence,
// and floor everything uncertain to an honest "<station> - LIVE".
//   Song : manifest song_spot="M"+artist, OR trackHistory song currently in-window
//          -> committed immediately (1 tick); songs are never phantoms.
//   Ad   : manifest says ad AND trackHistory corroborates (recently active, no
//          current song) -> committed only after holding 3 ticks.
//   Live : anything else - boundary, disagreement, or a manifest "ad" while
//          trackHistory is frozen (can't confirm) -> "<station> - LIVE" after 2 ticks.
// ── Ad-evidence tracker (f6-repin-finalize) ──────────────────────────────────
// Producer thread only. Ring-pruned to the evidence window; the (int32_t) diffs
// are the wrap-safe tick comparison (LP64: never (long)(u32-u32)).
void StreamSource::noteRepinEvidence(uint32_t now, bool isSpotSeg, bool paid, const std::string& cartcut) {
    repin_cls_hist_.emplace_back(now, isSpotSeg);
    while (!repin_cls_hist_.empty() &&
           (int32_t)(now - repin_cls_hist_.front().first) > (int32_t)kRepinEvidenceWindowMs)
        repin_cls_hist_.pop_front();
    if (!cartcut.empty()) {
        repin_cart_hist_.emplace_back(now, cartcut);
        while (!repin_cart_hist_.empty() &&
               (int32_t)(now - repin_cart_hist_.front().first) > (int32_t)kRepinEvidenceWindowMs)
            repin_cart_hist_.pop_front();
    }
    if (paid) repin_paid_tick_ = now;
}
bool StreamSource::repinHardEvidence(uint32_t now) const {
    if (repin_paid_tick_ && (int32_t)(now - repin_paid_tick_) <= (int32_t)kRepinEvidenceWindowMs)
        return true;
    // >=2 DISTINCT cartcutIds in the window = a real pod churning spots. Tiny deque,
    // quadratic scan is fine (and avoids a <set> include).
    for (size_t i = 0; i < repin_cart_hist_.size(); ++i)
        for (size_t j = i + 1; j < repin_cart_hist_.size(); ++j)
            if (repin_cart_hist_[i].second != repin_cart_hist_[j].second)
                return true;
    return false;
}
int StreamSource::repinSpotSegsInWindow(uint32_t now) const {
    int n = 0;
    for (const auto& p : repin_cls_hist_)
        if (p.second && (int32_t)(now - p.first) <= (int32_t)kRepinEvidenceWindowMs) ++n;
    return n;
}

void StreamSource::updateIHeartNowPlaying(const std::string& body) {
    std::string mfArtist, mfTitle;
    IHeartMfCls cls   = classifyIHeartManifest(body, mfArtist, mfTitle);
    std::string mfSong = (cls == IHeartMfCls::Song) ? (mfArtist + " - " + mfTitle) : std::string();

    // trackHistory snapshot (throttled ~9s; caches song + staleness between polls).
    uint32_t nowtick = port::tickMs();
    if (last_iheart_poll_ == 0 || nowtick - last_iheart_poll_ >= 9000) {
        last_iheart_poll_ = nowtick;
        long ended = -1;
        IHeartRadio::PollDiag thDiag;
        const bool known = iheart_.resolve(url_);      // sidecar first; gives stationName() for the ad label
        station_id_.store(iheart_.stationId(), std::memory_order_release);
        iheart_th_cache_ = known ? iheart_.pollNowPlaying(&ended, &thDiag) : std::string();
        iheart_th_ended_ = ended;
        iheart_th_diag_  = thDiag;   // cache beside th/thEnded so the Record reads a consistent snapshot every tick
        // currentTrackMeta: the web player's own now-playing source. Polled while the
        // deep log is on (probe), OR in digital mode -- there ctm rides the same timeline
        // as the audio and carries the album-art URL we surface to Discord.
        if (IHeartDeepLog::enabled() || digital_active_.load())
            iheart_.pollCurrentTrackMeta(&iheart_ctm_);
    }
    // Album art for Discord RP: in DIGITAL mode, currentTrackMeta rides the same
    // timeline as the audio. Publish only when a SONG is the committed state (read from
    // the SM = the previous tick's commit) AND ctm agrees (title match).
    {
        std::string art;
        if (digital_active_.load() && ih_sm_.state() == IHNow::Song &&
            iheart_ctm_.ok && !iheart_ctm_.imagePath.empty()) {
            auto squash = [](const std::string& s){
                std::string o; for (unsigned char c : s)
                    if (std::isalnum(c)) o += (char)std::tolower(c);
                return o;
            };
            std::string t = squash(iheart_ctm_.title);
            if (!t.empty() && squash(ih_sm_.stateDisp()).find(t) != std::string::npos) {
                art = iheart_ctm_.imagePath;
                if (art.rfind("http://", 0) == 0) art = "https://" + art.substr(7); // Discord media proxy prefers https
            }
        }
        std::lock_guard<std::mutex> lk(now_playing_mtx_);
        iheart_art_ = art;
    }

    // Dual-stream staging lane (coordinator only). Reads the committed state from the
    // PREVIOUS tick (ih_sm_.state()) -- kept ahead of ih_sm_.tick() so it still observes
    // pre-commit state, exactly as before (it used to run before the debounce commit).
    if (!is_lane_) serviceStaging();

    // ── Pure reconciliation tick (target ladder + debounce + LIVE-floor stall). ──
    IHeartTick tk;
    tk.nowMs           = nowtick;
    tk.mfCls           = cls;
    tk.mfSong          = mfSong;
    tk.thSong          = iheart_th_cache_;
    tk.thEnded         = iheart_th_ended_;
    tk.digitalActive   = digital_active_.load();
    tk.ctmOk           = iheart_ctm_.ok;
    tk.ctmStatus       = iheart_ctm_.httpStatus;
    tk.ctmArtist       = iheart_ctm_.artist;
    tk.ctmTitle        = iheart_ctm_.title;
    tk.ctmEndedSecsAgo = iheart_ctm_.endedSecsAgo;
    tk.stationName     = iheart_.stationName();
    tk.repinArmed      = hls_repin_armed_;
    tk.repinMode       = repin_mode_.load();   // F6: 0 off / 1 ad-escape / 2 hybrid / 3 timed
    IHeartDecision d   = ih_sm_.tick(tk);

    // ── Deep-analysis capture (opt-in, Ctrl+A; no-op unless enabled). Records the
    //    full tick's pre-commit state (from the decision snapshot), so a metadata
    //    freeze still emits ticks. ──
    {
        IHeartDeepLog::Record dr;
        dr.stationId = iheart_.stationId();
        dr.station   = tk.stationName;
        dr.audioSec  = (double)frames_drained_.load(std::memory_order_relaxed) / (double)SAMPLE_RATE;
        dr.posSec    = positionSec();
        dr.mfCls     = (cls == IHeartMfCls::Song) ? "Song" : (cls == IHeartMfCls::Ad ? "Ad" : "None");
        dr.mfArtist  = mfArtist;
        dr.mfTitle   = mfTitle;
        dr.mfSong    = mfSong;
        dr.mfSeq     = IHeartDeepLog::extractMediaSeq(body);
        dr.mfBodyLen = body.size();
        dr.pdt       = body.find("#EXT-X-PROGRAM-DATE-TIME") != std::string::npos;
        {   // newest segment paid-ad? (song_spot=T with a real, non -1 spotInstanceId)
            size_t le = body.rfind("#EXTINF");
            if (le != std::string::npos) {
                std::string seg = body.substr(le);
                char spot = 0; size_t sp = seg.find("song_spot=");
                if (sp != std::string::npos) {
                    size_t c = sp + 10;
                    while (c < seg.size() && (seg[c] == '\\' || seg[c] == '"')) ++c;
                    if (c < seg.size()) spot = seg[c];
                }
                bool idNeg = seg.find("spotInstanceId=\\\"-1\\\"") != std::string::npos ||
                             seg.find("spotInstanceId=\"-1\"")     != std::string::npos;
                dr.spotPaid = (spot == 'T' && !idNeg);
                // Ad identity: pull the quoted value of an EXTINF attribute, honoring
                // iHeart's backslash-escaped inner quotes (key=\"value\").
                auto attr = [&seg](const char* key) -> std::string {
                    size_t k = seg.find(key);
                    if (k == std::string::npos) return {};
                    k += std::strlen(key);
                    // KEY=\"value\" (escaped) or KEY="value". Consume EXACTLY the opening
                    // =, optional backslash, opening quote -- not the whole quote run, or an
                    // empty value (KEY=\"\") would swallow the next field's name.
                    if (k < seg.size() && seg[k] == '=')  ++k;
                    if (k < seg.size() && seg[k] == '\\') ++k;
                    if (k < seg.size() && seg[k] == '"')  ++k;
                    size_t e = k;
                    while (e < seg.size() && seg[e] != '\\' && seg[e] != '"') ++e;
                    return seg.substr(k, e - k);
                };
                dr.spotInstanceId = attr("spotInstanceId");
                dr.cartcutId      = attr("cartcutId");
                // f6-repin-finalize: feed the ad-evidence tracker from this same parse.
                // Runs every manifest tick regardless of the deep log being enabled -
                // the re-pin gates below depend on it.
                noteRepinEvidence(port::tickMs(), spot == 'T', dr.spotPaid, dr.cartcutId);
            }
        }
        dr.th        = iheart_th_cache_;
        dr.thEnded   = iheart_th_ended_;
        dr.thCurrent = d.thCurrent;
        dr.thAccMaxStart = iheart_th_diag_.acceptedMaxStart;
        dr.thNewestStart = iheart_th_diag_.newestAiredStart;
        dr.thEntryCount  = iheart_th_diag_.entryCount;
        dr.thChosenIdx   = iheart_th_diag_.chosenIdx;
        dr.thFutureSkip  = iheart_th_diag_.futureSkipped;
        dr.thHeldBy      = iheart_th_diag_.heldBy;
        dr.repinArmed    = hls_repin_armed_;
        dr.tgtKind   = ihNowName(d.tgtKind);
        dr.tgtDisp   = d.tgtDisp;
        dr.stState   = ihNowName(d.stKind);
        dr.stDisp    = d.stDisp;
        dr.pendKind  = ihNowName(d.pendKind);
        dr.pendDisp  = d.pendDisp;
        dr.streak    = d.streak;
        dr.ctmOk           = iheart_ctm_.ok;
        dr.ctmStatus       = iheart_ctm_.httpStatus;
        dr.ctmArtist       = iheart_ctm_.artist;
        dr.ctmTitle        = iheart_ctm_.title;
        dr.ctmAlbum        = iheart_ctm_.album;
        dr.ctmTrackId      = iheart_ctm_.trackId;
        dr.ctmStartSec     = iheart_ctm_.startSec;
        dr.ctmEndSec       = iheart_ctm_.endSec;
        dr.ctmDurationSec  = iheart_ctm_.durationSec;
        dr.ctmEndedSecsAgo = iheart_ctm_.endedSecsAgo;
        dr.ctmImage        = iheart_ctm_.imagePath;
        dr.ctmDataSource   = iheart_ctm_.dataSource;
        dr.streamMode      = digital_active_.load() ? "digital" : "raw";
        dr.digitalRequested = prefer_digital_.load();
        dr.digitalActive   = digital_active_.load();
        dr.connectSeq      = connect_seq_.load();
        // identity A/B probe: which digital-handshake identity this connect used, so the
        // ad-fill outcome (spotPaid/cartcutId/thEnded/streamMode) and the identity input
        // are self-correlated in one NDJSON stream. idProfileTail is TAIL-ONLY by design.
        dr.idVariant       = id_variant_;
        dr.idProfileTail   = id_profile_tail_;
        dr.idMintOk        = id_mint_ok_;
        if (!is_lane_) IHeartDeepLog::emit(dr);
    }

    // Live-floor stall -> live-edge re-pin. The SM owns the floor timer and reports the
    // expiry; the CALLER gates the actual fire on ad-evidence per the F6 mode
    // (f6-repin-finalize). Duration alone cannot tell a 30-min talk show from a stuck ad
    // pod - the old duration-only escape fired every ~170s through whole shows (87
    // spurious re-handshakes measured on one day's air), while real pods show spot/ad
    // segments in the timed window. Ad-Escape (1) = hard evidence only; Hybrid (2) =
    // hard evidence OR >=2 spot/ad segments in the window; Timed (3) = legacy
    // duration-only (documented: will thrash talk); Off (0) never fires (SM-side);
    // Live-Edge (4) never fires HERE - its trigger is drift, in hlsPollMedia.
    // The caller still owns the shared armed/cooldown/pending atomics (also driven by
    // the discontinuity path in hlsPollMedia), so both triggers share one owner.
    if (d.liveStallFired) {
        const int      rm    = repin_mode_.load();
        const uint32_t nowms = port::tickMs();
        const bool     hard  = repinHardEvidence(nowms);
        const int      spots = repinSpotSegsInWindow(nowms);
        const bool     fire  = (rm == 3) || (rm == 1 && hard) || (rm == 2 && (hard || spots >= 2));
        if (fire) {
            hls_repin_pending_.store(true);
            hls_repin_armed_ = false;
            hls_repin_cooldown_until_ = port::tickMs() + 90000;
            slog("updateIHeart: LIVE-floor stall %lus -> requesting live-edge re-pin (mode=%d hard=%d spots=%d)",
                 (unsigned long)(d.liveStallElapsedMs / 1000), rm, hard ? 1 : 0, spots);
        } else {
            slog("updateIHeart: LIVE-floor stall %lus suppressed - no ad evidence (mode=%d hard=%d spots=%d)",
                 (unsigned long)(d.liveStallElapsedMs / 1000), rm, hard ? 1 : 0, spots);
        }
    }

    // Commit publish (caller owns now_playing_ / np_pub_q_ / the mutex).
    //
    // RAW, not folded. now_playing_ is the station's identity: the host scrobbles
    // it, publishes it to the OS media card and Discord, keys the cover-art lookup
    // on it, and names recorded files from it. parseIcyMetadata has always stored
    // it raw; the iHeart and HLS-ID3 paths folded, so the same station scrobbled
    // differently depending on which transport carried the title. All three agree
    // now. The host folds at its draw sites (drawProgress, drawRecPanel).
    if (d.committed) {
        std::string disp = radioText(d.newDisp);
        std::lock_guard<std::mutex> lk(now_playing_mtx_);
        if (disp != now_playing_) {
            now_playing_ = disp;
            // Hold this label until its audio is heard: delay = buffer depth ahead of
            // the speaker = ring seconds + undecoded pending segments. Self-calibrating,
            // so it tracks rebuffers and collapses to ~0 right after a re-pin flush.
            long ring_ms = (long)(1000.0 * (double)ringAvailable() / (double)(SAMPLE_RATE * CHANNELS));
            long pend_ms = (long)hls_.pending.size() * (long)hls_.target_dur_ms;
            np_pub_q_.push_back({ port::tickMs() + (uint32_t)(ring_ms + pend_ms), disp });
            const char* via = (d.newKind==IHNow::Song) ? "song" : (d.newKind==IHNow::Ad ? "ad" : "live");
            slog("iheart [%s]: %s", via, disp.c_str());
        }
    }
}

// ─── Staging lane (dual-stream smooth re-pin) - Stage A: shadow observer ───────
// Coordinator-only (guarded by !is_lane_ at the call site). Spawns a parallel
// StreamSource on the SAME canonical URL with the digital rendition, prebuffers
// it on a detached thread (never blocking the primary producer), and waits for
// that lane's OWN live edge to clear to music. Stage A stops there: it logs that
// a clean blend point was reached and tears the lane down. The primary's audio
// and existing re-pin are untouched. Stage B replaces the teardown with a swap
// into the lane; Stage C with an equal-power crossfade.
//
// Teardown always happens on a detached thread: StreamSource::close() joins the
// lane's producer, which can take up to a read chunk - doing that inline would
// stall the primary producer (this runs on it) and underrun audio.
void StreamSource::serviceStaging() {
    uint32_t now = port::tickMs();

    auto teardown = [&](const char* why, uint32_t cooldown_ms) {
        slog("staging: %s -> teardown", why);
        if (staging_) {
            StreamSource* s = staging_.release();      // hand ownership to the reaper thread
            std::thread([s]{ s->close(); delete s; }).detach();
        }
        stg_cooldown_until_ = now + cooldown_ms;
        stg_state_ = Stg::Idle;
    };

    switch (stg_state_) {
    case Stg::Idle:
        // Arm while a commercial is airing on the primary (LIVE floor in digital
        // mode) and the cooldown has elapsed. One staging session per break.
        if (digital_active_.load() && ih_sm_.state() == IHNow::Live &&
            (int32_t)(now - stg_cooldown_until_) >= 0 &&
            !stg_opening_.load() && !staging_) {
            staging_ = std::make_unique<StreamSource>(true, *http_);  // is_lane_ = true; same injected transport
            staging_->setPreferDigital(true);
            stg_opening_.store(true);
            stg_state_ = Stg::Opening;
            stg_armed_tick_ = now;                              // for elapsed-since-arm peek logs
            std::string u = url_;
            slog("staging: arming parallel digital session");
            std::thread([this, u]{
                bool ok = staging_ && staging_->open(u);       // blocking handshake off the primary thread
                if (!ok) slog("staging: open FAILED");
                stg_opening_.store(false);
            }).detach();
        }
        break;

    case Stg::Opening:
        if (!stg_opening_.load()) {                             // detached open() finished
            if (staging_ && staging_->isOpen()) {
                stg_state_ = Stg::Arming;
                slog("staging: open OK, prebuffering parallel session");
            } else {
                teardown("open did not establish", 30000);
            }
        }
        break;

    case Stg::Arming:
        if (ih_sm_.state() != IHNow::Live) {                   // primary's break cleared on its own
            teardown("primary break cleared (no blend needed)", 15000);
        } else {
            // Step-1 visibility (logging only, no behavior change): record what the
            // fresh-handshake peek sees at its OWN live edge each poll, with seconds
            // since the peek armed. The primary's edge stays on slate during a
            // break, so this is the earliest place the returning song is visible.
            // Compare "peek cls=music +Ns" against the 40s LIVE-floor timer to size
            // how much sooner a peek-driven re-pin could land us in the song.
            unsigned el = (stg_armed_tick_ ? (now - stg_armed_tick_) / 1000 : 0);
            if (staging_)
                slog("staging: peek cls=%s prebuf=%d +%us",
                     staging_->edgeClsName(), staging_->isPrebuffered() ? 1 : 0, el);
            if (staging_ && staging_->isPrebuffered() && staging_->edgeIsMusic()) {
                slog("staging: READY at music edge +%us - clean blend point reached "
                     "(Stage A observer; B/C will swap/crossfade here)", el);
                teardown("Stage A: observed only", 60000);
            }
        }
        break;
    }
}

// HLS branch of rawRead(): serves bytes from the current segment, advancing to
// the next as it drains and re-polling the media playlist for new segments at the
// target-duration cadence. Recovers a stale token internally by re-resolving the
// master; returns 0 only on stop or genuine death (the producer's reconnect path
// is the backstop). Runs on the producer thread only.
// Read the ID3 tags in front of a segment and return the offset behind the last
// complete one, which is where the decoder starts. Tag selection and the rules for
// replacing the label are in Id3NowPlaying.h.
//
// iHeart streams only LOG what they carry. Their label comes from
// IHeartNowPlayingSM, which weighs the manifest, trackHistory and currentTrackMeta
// and holds a label back until its audio is heard. Writing now_playing_ here as well
// would do two kinds of harm: the SM's next commit finds the text already equal and
// never queues it, so the screen stays on LIVE (measured), and the station promos
// that iHeart also sends in these tags would be scrobbled as songs.
size_t StreamSource::hlsReadId3(const std::vector<uint8_t>& seg) {
    size_t at = 0;
    std::vector<id3np::Fields> found;
    int tags = 0;
    while (tags < id3np::kMaxTags) {
        const size_t left = seg.size() - at;
        const size_t len  = id3np::tagLength(seg.data() + at, left);
        if (len == 0) break;
        ++tags;
        found.push_back(id3np::parseTag(seg.data() + at, left));
        if (len >= left) break;               // claims more than there is: leave it to the decoder
        at += len;
    }
    const id3np::Pick pick = id3np::choose(found);
    if (is_iheart_) {
        const std::string label = pick.label();
        if (!label.empty() && label != id3_logged_) {
            slog("hls-id3 (iheart, not shown): %s", label.c_str());
            id3_logged_ = label;
        }
        return at;
    }
    if (id3_hold_.offer(pick)) {
        // Raw, matching parseIcyMetadata and the iHeart commit - see the note there.
        { std::lock_guard<std::mutex> lk(now_playing_mtx_); now_playing_ = id3_hold_.label(); }
        slog("hls-id3: %s (%d tags)", id3_hold_.label().c_str(), tags);
    }
    return at;
}

uint32_t StreamSource::hlsRawRead(void* dst, uint32_t want) {
    for (;;) {
        // The titles that the start did not wait for. By now five seconds are there to be played,
        // or everything that the start asked for has been, so these requests are not heard.
        if (!iheart_wait_.empty() && (ringAvailable() >= 5 * SAMPLE_RATE * CHANNELS || (prebuffered_.load() && hls_.seg_pos >= hls_.seg.size() && !coming_))) {
            const std::string body = std::move(iheart_wait_);
            iheart_wait_.clear();
            updateIHeartNowPlaying(body);
        }
        // 1. Serve from the current segment if bytes remain.
        if (hls_.seg_pos < hls_.seg.size()) {
            uint32_t avail = (uint32_t)(hls_.seg.size() - hls_.seg_pos);
            uint32_t n = (want < avail) ? want : avail;
            std::memcpy(dst, hls_.seg.data() + hls_.seg_pos, n);
            hls_.seg_pos += n;
            return n;
        }
        if (coming_) {                       // the rest of it is still on its way
            if (!segTake(hls_.seg) && !segRest()) return 0;
            continue;
        }
        // 2. Current segment drained - make sure we have a pending segment to fetch.
        int repoll_fail = 0;
        while (hls_.pending.empty()) {
            if (stop_.load()) return 0;
            if (hls_.ended) { fatal_ = "the stream has ended"; return 0; }
            // Opening a station must not wait for a playlist that stands still.
            if (detecting_ && port::tickMs() - detect_ms_ >= kDetectMs) return 0;
            uint32_t since = port::tickMs() - hls_.last_poll;
            if (since < (uint32_t)hls_.target_dur_ms) { port::sleepMs(50); continue; }   // pace polling
            if (!hlsPollMedia()) {
                // Variant GET failed - session token likely expired. Refresh via master.
                if (!fatal_.empty()) return 0;
                if (!hlsResolveMaster() || !hlsPollMedia()) {
                    if (++repoll_fail >= 3 || !fatal_.empty()) { slog("hlsRawRead: giving up after repoll failures"); return 0; }
                    if (stop_.load()) return 0;
                    port::sleepMs(300);
                }
            } else if (hls_.pending.empty() && port::tickMs() - hls_.last_new > kHlsStallMs) {
                fatal_ = "the station stopped sending new audio";
                return 0;
            }
            // If still empty, the live edge hasn't advanced yet - loop and wait.
        }
        // 3. Fetch the next pending segment.
        const hls::Segment next = std::move(hls_.pending.front());
        hls_.pending.erase(hls_.pending.begin());
        hls_.seg.clear(); hls_.seg_pos = 0;
        // Each segment has its key, its number and its map from the playlist, so leaving one out
        // changes nothing for the others.
        if (next.gap) { hls_.jump = true; continue; }     // the station says itself that nothing is there
        hls_status_ = 0;
        bool pieces = false;
        if (!hlsFetchSegment(next, hls_.seg, &pieces)) {
            // The server answered, but does not have it (yet). Ask once more, then go on without it.
            // Anything else, and three in a row, is for the reconnect.
            const bool absent = !is_iheart_ && hls_status_ >= 400 && fatal_.empty() && why_.empty();
            if (absent && !stop_.load() && nap(700) && !hlsFetchSegment(next, hls_.seg)) {
                if (hls_status_ < 400 || !why_.empty() || !fatal_.empty()) return 0;
                // For a recording: what is gone is not asked for again after a reconnect. A refusal may
                // only mean that the address is too old, and a new playlist brings a new one: once.
                if (hls_status_ == 404 || hls_status_ == 410 || (hls_status_ == 403 && hls_denied_ && next.seq <= hls_denied_)) { hls_any_ = true; hls_got_ = next.seq; }
                else if (hls_status_ == 403) hls_denied_ = std::max(hls_denied_, next.seq);
                if (++hls_.missed >= 3) return 0;
                slog("hls: segment %llu is missing (HTTP %ld), going on with the next", (unsigned long long)next.seq, hls_status_);
                hls_.seg.clear(); hls_.jump = true;
                tee_discont_.store(true, std::memory_order_relaxed);
                continue;
            }
            if (!absent || stop_.load()) return 0;
        }
        hls_.missed = 0;
        hls_any_ = true; hls_got_ = next.seq;
        hlsLearn(next.uri);

        // 4. Take the audio out of its container, if there is one. Then the leading ID3v2
        //    tags: read them for now-playing text and start the byte stream behind them,
        //    so that the decoder sees an audio frame first.
        if (!pieces && !hlsUnwrap()) return 0;
        hls_.seg_pos = hlsReadId3(hls_.seg);
        if (hls_.seg_pos >= hls_.seg.size() && ++empty_segs_ >= 5) {
            slog("hlsRawRead: %d segments without audio", empty_segs_);
            empty_segs_ = 0;
            return 0;
        }
    }
}

// Packed audio (ADTS, MP3) passes through. MPEG-TS and fMP4 give their audio track, with the
// station's ID3 tags in front, which is the shape of a packed segment.
bool StreamSource::hlsUnwrap() {
    std::vector<uint8_t>& s = hls_.seg;
    if (sniff::isMp4(s.data(), s.size())) {
        std::vector<uint8_t> audio = std::move(mp4_lead_), tags;
        mp4_lead_.clear();
        const int bad = mp4_.damaged(), jump = mp4_.jumps(), rep = mp4_.repeats();
        mp4_.feed(s.data(), s.size(), audio, tags);
        if (!mp4_.ready()) {
            fatal_ = mp4_.encrypted() ? "this station is protected and plays only in its own player"
                   : mp4_.cannot().empty() ? "HLS with fMP4 segments, but without their initialization section"
                                           : "HLS with " + mp4_.cannot() + " is not supported";
            slog("hlsUnwrap: %s", fatal_.c_str());
            return false;
        }
        slog("hlsUnwrap: fMP4 %zu bytes -> audio %zu, tags %zu, damaged %d, time jumps %d, repeats %d", s.size(), audio.size(),
             tags.size(), mp4_.damaged() - bad, mp4_.jumps() - jump, mp4_.repeats() - rep);
        if (framesync::id3v2Size(tags.data(), tags.size())) audio.insert(audio.begin(), tags.begin(), tags.end());
        s = std::move(audio);
        return true;
    }
    if (s.empty() || (s[0] != 0x47 && ts::findSync(s.data(), s.size()) >= s.size())) return true;
    std::vector<uint8_t> audio, tags;
    if (!ts_.feed(s.data(), s.size(), audio, tags)) return true;
    if (ts_.scrambled() || ts_.unsupported()) {
        fatal_ = ts_.scrambled() ? "this station is protected and plays only in its own player"
                                 : "HLS without an AAC or MP3 track is not supported";
        slog("hlsUnwrap: %s", fatal_.c_str());
        return false;
    }
    slog("hlsUnwrap: MPEG-TS %zu bytes -> audio %zu, tags %zu", s.size(), audio.size(), tags.size());
    if (framesync::id3v2Size(tags.data(), tags.size())) audio.insert(audio.begin(), tags.begin(), tags.end());
    s = std::move(audio);
    return true;
}

bool StreamSource::hlsProbeTest(const std::string& master_url) {
    hls_ = HlsState{};
    hls_.master_url = master_url;
    slog("hlsProbe: start url=%s", master_url.c_str());
    if (!hlsEnsureSession())                 { return false; }
    if (!hlsResolveMaster())                 { disconnect(); return false; }
    if (!hlsPollMedia())                     { disconnect(); return false; }
    if (hls_.pending.empty())                { slog("hlsProbe: no segments queued"); disconnect(); return false; }

    std::vector<uint8_t> seg;
    if (!hlsFetchSegment(hls_.pending.front(), seg)) { disconnect(); return false; }
    bool adts = seg.size() >= 2 && seg[0] == 0xFF && (seg[1] & 0xF6) == 0xF0;  // ADTS sync + layer==00
    slog("hlsProbe: OK first-seg=%zu bytes adts_sync=%d window=%zu",
         seg.size(), adts ? 1 : 0, hls_.pending.size());
    disconnect();
    return true;
}

// ─── ICY metadata de-interleaving ─────────────────────────────────────────────
// Both decoders pull audio through readAudio(); it transparently removes the
// periodic Shoutcast/Icecast metadata blocks and parses the StreamTitle out.

uint32_t StreamSource::rawRead(void* dst, uint32_t want) {
    if (mode_ == Mode::HLS) return hlsRawRead(dst, want);   // segment pump backs the byte stream
#ifdef _WIN32
    // ── THE live audio read loop: raw WinINet by design, permanently outside
    //    the IHttp seam. Baseline, verbatim. Linux twin = Phase 3 slice 3. ──
    if (raw_pos_ >= raw_buf_.size()) {
        if (stop_.load() || hConn_ == nullptr) return 0;
        // WinINet waits until the block is full, and at its time limit what came is lost. So it is
        // asked first how much there is, which waits for the first byte only.
        DWORD size = 8192, got = 0, there = 0;
        if (!InternetQueryDataAvailable(hConn_, &there, 0, 0) || there == 0) return 0;
        size = std::min(size, there);
        raw_buf_.assign(size, 0);
        if (!InternetReadFile(hConn_, raw_buf_.data(), (DWORD)raw_buf_.size(), &got) || got == 0) {
            raw_buf_.clear(); raw_pos_ = 0;
            return 0;
        }
        raw_buf_.resize(got);
        raw_pos_ = 0;
    }
    uint32_t avail = (uint32_t)(raw_buf_.size() - raw_pos_);
    uint32_t n = (want < avail) ? want : avail;
    std::memcpy(dst, raw_buf_.data() + raw_pos_, n);
    raw_pos_ += n;
    return n;
#else
    // ── Slice 3: curl_easy_recv in InternetReadFile's refill slot - the same
    // pull shape, buffered layer, and return-0 semantics. curl_easy_recv is
    // NON-blocking (CURLE_AGAIN when dry), so the wait is ours: recv FIRST
    // (TLS may hold decrypted bytes the raw socket doesn't show - polling
    // first would deadlock on data already in hand), then poll in 100 ms
    // slices with stop_ checked per slice. 8 s of dry socket returns 0,
    // mirroring the WinINet RECEIVE_TIMEOUT failure the producer treats as
    // stream-end (reconnect). Net: stop aborts a stalled read in ~100 ms here
    // vs <=8 s baseline - a named accepted-better delta. ────────────────────
    if (raw_pos_ >= raw_buf_.size()) {
        if (stop_.load() || hConn_ == nullptr) return 0;
        CURL* h = static_cast<CURL*>(hConn_.load());
        raw_buf_.assign(8192, 0);
        size_t got = 0;
        uint32_t start = port::tickMs();
        for (;;) {
            CURLcode rc = curl_easy_recv(h, raw_buf_.data(), raw_buf_.size(), &got);
            if (rc == CURLE_OK && got > 0) break;         // data in hand
            if (rc != CURLE_AGAIN) {                      // orderly close (got==0) or error
                raw_buf_.clear(); raw_pos_ = 0;
                return 0;
            }
            if (stop_.load() || (long)(port::tickMs() - start) >= kIcyReadIdleMs) {
                raw_buf_.clear(); raw_pos_ = 0;
                return 0;
            }
            icyWaitSocket(h, POLLIN, 100);
        }
        raw_buf_.resize(got);
        raw_pos_ = 0;
    }
    uint32_t avail = (uint32_t)(raw_buf_.size() - raw_pos_);
    uint32_t n = (want < avail) ? want : avail;
    std::memcpy(dst, raw_buf_.data() + raw_pos_, n);
    raw_pos_ += n;
    return n;
#endif
}

bool StreamSource::rawReadExact(void* dst, uint32_t n) {
    uint8_t* p = static_cast<uint8_t*>(dst);
    while (n > 0) {
        if (detecting_ && port::tickMs() - detect_ms_ >= 2 * kDetectMs) return false;
        uint32_t got = rawRead(p, n);
        if (got == 0) return false;   // stream ended mid-block
        p += got; n -= got;
    }
    return true;
}

uint32_t StreamSource::readAudio(void* out, uint32_t want) {
    if (restart_ || quiet_over_ || !fatal_.empty()) return 0;
    uint32_t got;
    if (peek_pos_ < peek_.size()) {
        got = (uint32_t)std::min<size_t>(want, peek_.size() - peek_pos_);
        std::memcpy(out, peek_.data() + peek_pos_, got);
        peek_pos_ += got;
        if (peek_tee_ && copyable()) teeWrite(out, got);
    } else {
        got = readNet(out, want);
        if (copyable()) teeWrite(out, got);   // copy/remux tee: post-transport bytes, metaint stripped
    }
    if (got == 0) return 0;
    if (quiet_total_ == 0) quiet_ms_ = port::tickMs();
    const uint8_t* b = static_cast<const uint8_t*>(out);
    quiet_.insert(quiet_.end(), b, b + got);
    quiet_total_ += got;
    if (quiet_.size() >= (codec_ == Codec::AAC ? kQuietAac : codec_ == Codec::MP3 ? kQuietMp3 : kQuietBox)) judgeQuiet();
    return restart_ || quiet_over_ || !fatal_.empty() ? 0 : got;   // those bytes come again
}

uint32_t StreamSource::readNet(void* out, uint32_t want) {
    if (icy_metaint_ <= 0) {
        // No inline metadata - straight passthrough. HLS also lands here
        // (metaint 0): hlsRawRead already served post-ID3-strip bytes, so the
        // tee sees pure elementary stream on every path.
        return rawRead(out, want);
    }

    uint8_t* dst = static_cast<uint8_t*>(out);
    uint32_t produced = 0;
    while (produced < want) {
        if (icy_counter_ <= 0) {
            // Metadata block: 1 length byte, then (len*16) bytes.
            uint8_t lenb = 0;
            if (!rawReadExact(&lenb, 1)) break;
            int mlen = (int)lenb * 16;
            if (mlen > 0) {
                std::string block((size_t)mlen, '\0');
                if (!rawReadExact(&block[0], (uint32_t)mlen)) break;
                parseIcyMetadata(block);
            }
            icy_counter_ = icy_metaint_;
        }
        uint32_t chunk = want - produced;
        if (chunk > (uint32_t)icy_counter_) chunk = (uint32_t)icy_counter_;
        // What is there is handed on at once. Waiting until all of it has come cost a station at
        // 32 kbit/s two seconds for every 8 KB, and more than one of those before the first sound.
        if (produced > 0 && raw_pos_ >= raw_buf_.size()) break;
        uint32_t got = rawRead(dst + produced, chunk);
        if (got == 0) break;
        produced     += got;
        icy_counter_ -= (int)got;
        if (detecting_ && port::tickMs() - detect_ms_ >= kDetectMs) break;
    }
    return produced;
}

// ─── copy/remux tee (abi-cluster slice B) ─────────────────────────────────────
// See the header's threading contract. The writer never stalls (drop-oldest);
// the reader detects being lapped and resyncs to the live tail.

void StreamSource::teeWrite(const void* src, uint32_t n) {
    if (n == 0 || !tee_armed_.load(std::memory_order_acquire)) return;   // pairs with setEncodedCapture
    const uint8_t* s = static_cast<const uint8_t*>(src);
    uint64_t w   = tee_w_.load(std::memory_order_relaxed);
    uint32_t off = (uint32_t)(w & (TEE_RING_BYTES - 1));
    uint32_t first = (n < TEE_RING_BYTES - off) ? n : TEE_RING_BYTES - off;
    std::memcpy(tee_.data() + off, s, first);
    if (n > first) std::memcpy(tee_.data(), s + first, n - first);
    tee_w_.store(w + n, std::memory_order_release);
}

void StreamSource::setEncodedCapture(bool on) {
    if (on) {
        if (tee_.empty()) tee_.resize(TEE_RING_BYTES);   // before arming: the
        // producer only touches tee_ once tee_armed_ is observed true.
        tee_r_ = tee_w_.load(std::memory_order_acquire); // fresh session: live tail
        tee_discont_.store(false, std::memory_order_relaxed);
        tee_armed_.store(true, std::memory_order_release);
    } else {
        tee_armed_.store(false, std::memory_order_release);
    }
}

uint32_t StreamSource::readEncoded(uint8_t* dst, uint32_t cap,
                                   int32_t* codec_out, int32_t* discont_out) {
    int32_t codec = encodedCaps();
    if (codec_out)   *codec_out = codec;
    bool disc = tee_discont_.exchange(false, std::memory_order_acq_rel);
    if (!tee_armed_.load(std::memory_order_acquire) || cap == 0 || !dst) {
        if (discont_out) *discont_out = disc ? 1 : 0;
        return 0;
    }
    uint64_t w = tee_w_.load(std::memory_order_acquire);
    if (w - tee_r_ > TEE_RING_BYTES) {           // writer lapped us while idle
        tee_r_ = w - TEE_RING_BYTES;             // drop-oldest: snap to live tail
        disc = true;
    }
    uint32_t n = (uint32_t)((w - tee_r_ < cap) ? (w - tee_r_) : cap);
    if (n > 0) {
        uint32_t off   = (uint32_t)(tee_r_ & (TEE_RING_BYTES - 1));
        uint32_t first = (n < TEE_RING_BYTES - off) ? n : TEE_RING_BYTES - off;
        std::memcpy(dst, tee_.data() + off, first);
        if (n > first) std::memcpy(dst + first, tee_.data(), n - first);
        // Validate AFTER the copy: if the writer advanced past our read span
        // while we copied, the bytes are torn - discard them, resync to the
        // live tail, and report the gap instead of emitting garbage.
        uint64_t w2 = tee_w_.load(std::memory_order_acquire);
        if (w2 - tee_r_ > TEE_RING_BYTES) {
            tee_r_ = w2 - TEE_RING_BYTES;
            if (discont_out) *discont_out = 1;
            if (disc) tee_discont_.store(true, std::memory_order_relaxed);
            return 0;
        }
        tee_r_ += n;
    }
    if (discont_out) *discont_out = disc ? 1 : 0;
    return n;
}

int32_t StreamSource::encodedCaps() const {
    if (!producer_thread_.joinable()) return 0;   // what connect decided, 0 before
    return codec_ == Codec::AAC ? REMOCT_CODEC_AAC_ADTS : codec_ == Codec::MP3 ? REMOCT_CODEC_MP3 : REMOCT_CODEC_OTHER;
}

void StreamSource::parseIcyMetadata(const std::string& block) {
    auto p = block.find("StreamTitle='");
    if (p == std::string::npos) return;
    p += 13;                                  // length of "StreamTitle='"
    auto e = block.find("';", p);
    if (e == std::string::npos) e = block.find('\'', p);
    if (e == std::string::npos) return;
    setTitle(block.substr(p, e - p), "icy");
}

void StreamSource::setTitle(const std::string& raw, const char* from) {
    const std::string title = radioText(raw);
    {
        std::lock_guard<std::mutex> lk(now_playing_mtx_);
        if (title == now_playing_) return;    // unchanged
        now_playing_ = title;
    }
    slog("%s: %s", from, title.c_str());
}

std::string StreamSource::nowPlaying() const {
    std::lock_guard<std::mutex> lk(now_playing_mtx_);
    uint32_t now = port::tickMs();
    while (!np_pub_q_.empty() && (int32_t)(now - np_pub_q_.front().releaseTick) >= 0) {
        np_published_ = np_pub_q_.front().disp;
        np_pub_q_.pop_front();
    }
    // Before the first label comes due (startup), show the freshest commit so the
    // UI is never blank.
    return np_published_.empty() ? now_playing_ : np_published_;
}

std::string StreamSource::currentArtUrl() const {
    std::lock_guard<std::mutex> lk(now_playing_mtx_);
    return iheart_art_;
}

// ─── Decoder ──────────────────────────────────────────────────────────────────

bool StreamSource::initDecoder() {
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_s16, CHANNELS, 0);      // the rate of the station: writePcm converts
    // Step 1: MP3 only. Forcing the backend skips format-sniffing, which would
    // otherwise try to seek a non-seekable network source.
    cfg.encodingFormat = ma_encoding_format_mp3;

    ma_result r = ma_decoder_init(&StreamSource::onRead, &StreamSource::onSeek,
                                  this, &cfg, &decoder_);
    if (r != MA_SUCCESS) {
        slog("initDecoder: ma_decoder_init rc=%d", (int)r);
        return false;
    }
    decoder_ready_ = true;
    return true;
}

void StreamSource::uninitDecoder() {
    if (decoder_ready_) { ma_decoder_uninit(&decoder_); decoder_ready_ = false; }
}

// ─── miniaudio callbacks (0.11.x signatures) ──────────────────────────────────
// NOTE: if the vendored miniaudio is 0.10.x, the read proc returns size_t (bytes)
// and the seek proc returns ma_bool32 - adjust these two signatures accordingly.

ma_result StreamSource::onRead(ma_decoder* dec, void* out, size_t toRead, size_t* bytesRead) {
    auto* self = static_cast<StreamSource*>(dec->pUserData);
    *bytesRead = 0;

    if (self->stop_.load() || (self->mode_ == Mode::Continuous && self->hConn_ == nullptr))
        return MA_AT_END;

    // The decoder asks for more before every frame as long as it has less than 16 KB. Waiting for
    // the network each time kept those 16 KB unplayed: one second at 128 kbit/s, four at 32. It
    // got whole frames only, so it can decode what it has, and is told that there is no more yet.
    // What it has follows from the room it offers. Asked again with the same, it does need more.
    constexpr size_t ROOM = 64 * 1024, KEEPS = 16 * 1024;    // MA_DR_MP3_DATA_CHUNK_SIZE, ..._MIN_...
    const size_t held = toRead < ROOM && toRead > ROOM - KEEPS ? ROOM - toRead : 0;
    if (self->mp3_ok_ == 0 && held && held != self->mp3_held_) { self->mp3_held_ = held; return MA_SUCCESS; }
    self->mp3_held_ = 0;

    while (self->mp3_ok_ == 0) {
        if (self->mp3_turn_) return MA_AT_END;               // play out what is there; see mp3Scan
        uint8_t in[8192];
        const uint32_t got = self->readAudio(in, sizeof in); // ICY metadata stripped here
        if (got == 0) return MA_AT_END;                      // server closed the stream - producer reconnects
        self->mp3_in_.insert(self->mp3_in_.end(), in, in + got);
        self->mp3Scan();
    }
    const size_t n = std::min(toRead, self->mp3_ok_);
    std::memcpy(out, self->mp3_in_.data(), n);
    self->mp3_in_.erase(self->mp3_in_.begin(), self->mp3_in_.begin() + (std::ptrdiff_t)n);
    self->mp3_ok_ -= n;
    *bytesRead = n;
    return MA_SUCCESS;
}

// Whole frames of one format go to the decoder, everything between them is left out. Where
// the sample rate, the channels or the layer change, the bytes stop for this decoder.
void StreamSource::mp3Scan() {
    auto sig = [](const framesync::FrameInfo& f, const uint8_t* p) {
        return f.sample_rate * 8 + f.channels * 2 + (((p[1] >> 1) & 3) == 2 ? 1 : 0);
    };
    std::vector<uint8_t>& b = mp3_in_;
    auto leave = [&](size_t n) { b.erase(b.begin() + (std::ptrdiff_t)mp3_ok_, b.begin() + (std::ptrdiff_t)(mp3_ok_ + n)); };
    while (!mp3_turn_) {
        if (!mp3_sig_ && mp3_junk_ >= kDetectBytes) { mp3_ok_ = b.size(); return; }   // a kind we cannot parse: let the decoder try
        const size_t left = b.size() - mp3_ok_;
        const uint8_t* p = b.data() + mp3_ok_;
        if (mp3_skip_) {
            const size_t n = (size_t)std::min<uint64_t>(mp3_skip_, left);
            leave(n); mp3_skip_ -= n;
            if (mp3_skip_ || n == left) return;
            continue;
        }
        if (left < 10) return;
        if (const uint32_t tag = framesync::id3v2Size(p, left)) { mp3_skip_ = tag; continue; }
        framesync::FrameInfo f, g;
        bool ok = framesync::mp3Parse(p, left, f);
        const uint32_t s = ok ? sig(f, p) : 0;
        if (ok && (s != mp3_sig_ || mp3_junk_)) {      // believe it when another one like it follows
            if (left < f.frame_len + 10) return;
            const uint8_t* q = p + f.frame_len;
            ok = framesync::id3v2Size(q, left - f.frame_len) || (framesync::mp3Parse(q, left - f.frame_len, g) && sig(g, q) == s);
        }
        if (!ok) {
            size_t n = 1;
            while (n < left && p[n] != 0xFF && p[n] != 'I') ++n;
            leave(n); mp3_junk_ += n;
            continue;
        }
        if (left < f.frame_len) return;
        if (mp3_sig_ && s != mp3_sig_) { mp3_turn_ = true; mp3_next_ = s; return; }
        mp3_sig_ = s; mp3_junk_ = 0;
        mp3_bits_ += 8.0 * f.frame_len; mp3_secs_ += (double)f.samples / f.sample_rate;
        mp3_ok_ += f.frame_len;
    }
}

ma_result StreamSource::onSeek(ma_decoder* /*dec*/, ma_int64 /*offset*/, ma_seek_origin /*origin*/) {
    // A live network stream is not truly seekable, but we only ever read forward.
    // ma_decoder_init performs an internal rewind-to-start during setup; reporting
    // success lets init complete. Any resulting byte offset is harmless because MP3
    // frames are self-synchronising - the decoder resyncs on the next frame header.
    return MA_SUCCESS;
}

// ─── Producer thread ──────────────────────────────────────────────────────────

bool StreamSource::producerWorker() {
    constexpr ma_uint32 CHUNK = 4096;                  // frames per decode call
    std::vector<int16_t> pcm(CHUNK * CHANNELS);
    bool again = false;
    mp3Reset();

    while (!stop_.load()) {
        // abi-cluster keep-draining: while a recording is active the network
        // keeps being consumed through a playback pause (the host mutes its
        // output post-tap instead). Inactive: the old freeze, byte-for-byte.
        if (paused_.load() && !record_active_.load()) { port::sleepMs(20); continue; }

        if (hls_repin_pending_.exchange(false)) {
            slog("producer: ad-onset live-edge re-pin -> re-handshake");
            tee_discont_.store(true, std::memory_order_relaxed);   // copy tee resyncs
            uninitDecoder();
            mp3Reset();
            disconnect();
            prebuffered_.store(false);
            ringClear();                      // drop stale buffered audio: jump to live + avoid backpressure deadlock
            if (stop_.load()) break;
            if (!connect()) port::sleepMs(500);
            continue;
        }

        if (ringFull()) { port::sleepMs(10); continue; }

        // The decoder exists only between a good connection and its end. Reading from one
        // that a failed reconnect had already freed was a use after free until 1.6.4.
        ma_uint64 framesRead = 0;
        if (decoder_ready_ || initDecoder())
            ma_decoder_read_pcm_frames(&decoder_, pcm.data(), CHUNK, &framesRead);

        if (framesRead > 0) {
            writePcm(pcm.data(), (uint32_t)framesRead, (int)decoder_.outputSampleRate, CHANNELS);
            playing_.store(true);
            const double bits = mp3_bits_, secs = mp3_secs_;
            mp3_bits_ = mp3_secs_ = 0;
            frameHeard(!mp3_sig_ ? 0 : mp3_sig_ & 1 ? REMOCT_FORMAT_MP2 : REMOCT_FORMAT_MP3,
                       (int)(mp3_sig_ / 8), (int)(mp3_sig_ >> 1 & 3), bits, secs);
            if (!restart_) continue;
        }

        uninitDecoder();
        if (mp3_turn_ && !restart_ && !quiet_over_ && fatal_.empty() && !stop_.load()) {
            slog("producer: the frames change from %u to %u Hz, %u to %u channels", mp3_sig_ / 8, mp3_next_ / 8, mp3_sig_ >> 1 & 3, mp3_next_ >> 1 & 3);
            mp3_turn_ = false; mp3_sig_ = mp3_next_;
            mp3Scan();
            continue;
        }
        const Then t = readEnded();
        if (t == Then::Go) { mp3Reset(); continue; }
        again = t == Then::Restart;
        break;
    }
    uninitDecoder();
    endConverter();
    return again;
}

// ─── AAC producer (FDK-AAC, ADTS transport) ───────────────────────────────────

bool StreamSource::producerWorkerAAC() {
    const bool loas = codec_ == Codec::LOAS;
    aac_dec_ = aacDecoder_Open(loas ? TT_MP4_LOAS : TT_MP4_ADTS, 1);
    if (!aac_dec_) {
        setLastError("aacDecoder_Open failed");
        slog("producerAAC: aacDecoder_Open FAILED");
        return false;
    }
    bool again = false;
    // xHE-AAC brings its loudness along, and the library would turn it down to the level of
    // television. The other stations are played as they come, so this one is, too.
    if (loas) aacDecoder_SetParam(aac_dec_, AAC_DRC_REFERENCE_LEVEL, -1);
    double bits = 0, secs = 0;                       // for LOAS, whose frames nobody else counts
    slog("producerAAC: decoder open OK");

    static constexpr int NETBUF  = 8192;
    static constexpr int OUT_MAX = 8 * 2048 * 2;     // >> one HE-AAC frame (2048) * 2ch
    std::vector<uint8_t> net(loas ? NETBUF + 3 : NETBUF);   // the longest unit has 8194 bytes
    std::vector<INT_PCM> out(OUT_MAX);
    UINT bytes_in_buf       = 0;
    bool logged_first       = false;

    while (!stop_.load()) {
        // abi-cluster keep-draining: see the producer loop above - same gate.
        if (paused_.load() && !record_active_.load()) { port::sleepMs(20); continue; }
        if (hls_repin_pending_.exchange(false)) {
            slog("producerAAC: ad-onset live-edge re-pin -> re-handshake");
            tee_discont_.store(true, std::memory_order_relaxed);   // copy tee resyncs
            disconnect();
            prebuffered_.store(false);
            ringClear();                      // drop stale buffered audio: jump to live + avoid backpressure deadlock
            if (stop_.load()) break;
            hls_repin_active_ = true;         // this connect() is a re-pin: allow prime-to-music-boundary
            const bool ok = connect();
            hls_repin_active_ = false;
            if (!ok) { port::sleepMs(500); continue; }
            bytes_in_buf = 0;                 // fresh session - drop stale partial frame
            continue;
        }
        if (ringFull()) { port::sleepMs(10); continue; }   // backpressure

        // LOAS goes to the library in whole units: it loses frames when a unit comes in pieces.
        UINT unit = 0;
        if (loas) {
            UINT skip = 0;
            while (skip < bytes_in_buf && (net[skip] != 0x56 || (skip + 1 < bytes_in_buf && (net[skip + 1] & 0xE0) != 0xE0))) ++skip;
            if (skip) { bytes_in_buf -= skip; std::memmove(net.data(), net.data() + skip, bytes_in_buf); }
            if (bytes_in_buf >= 3) unit = ((net[1] & 0x1Fu) << 8 | net[2]) + 3;
            if (unit > bytes_in_buf) unit = 0;
        }

        // Top up the network buffer (append after any carried-over leftover).
        if (bytes_in_buf < net.size() && !unit) {
            uint32_t got = readAudio(net.data() + bytes_in_buf, (uint32_t)net.size() - bytes_in_buf);
            if (got == 0) {
                const Then t = readEnded();
                if (t == Then::Go) { bytes_in_buf = 0; continue; }   // fresh connection - drop stale partial frame
                again = t == Then::Restart;
                break;
            }
            bytes_in_buf += (UINT)got; bits += 8.0 * got;
            if (loas) continue;
        }

        // Feed FDK; it copies what it can and reports the unconsumed remainder.
        UCHAR* p     = net.data();
        UINT   size  = loas ? unit : bytes_in_buf;
        UINT   valid = size;
        aacDecoder_Fill(aac_dec_, &p, &size, &valid);
        if (loas) valid = bytes_in_buf - unit;
        UINT consumed = bytes_in_buf - valid;
        if (consumed > 0 && valid > 0)
            std::memmove(net.data(), net.data() + consumed, valid);   // carry leftover
        bytes_in_buf = valid;

        // Decode every complete frame currently buffered.
        int profile = 0, rate = 0, chans = 0;
        for (;;) {
            AAC_DECODER_ERROR e = aacDecoder_DecodeFrame(aac_dec_, out.data(), OUT_MAX, 0);
            if (e == AAC_DEC_NOT_ENOUGH_BITS) break;          // need more network bytes
            if (e != AAC_DEC_OK) continue;                    // skip a bad frame; ADTS resyncs

            CStreamInfo* si = aacDecoder_GetStreamInfo(aac_dec_);
            if (!si || si->numChannels <= 0 || si->frameSize <= 0) continue;

            // From the decoder's flags: with implicit signalling, which is what radio uses,
            // the header still says LC and extAot stays 0.
            profile = si->aot == AOT_USAC          ? REMOCT_FORMAT_XHE_AAC
                    : (si->flags & AC_PS_PRESENT)  ? REMOCT_FORMAT_HE_AAC_V2
                    : (si->flags & AC_SBR_PRESENT) ? REMOCT_FORMAT_HE_AAC : REMOCT_FORMAT_AAC;
            rate = si->sampleRate; chans = si->numChannels; secs += (double)si->frameSize / si->sampleRate;

            if (!logged_first) {
                slog("producerAAC: first frame sr=%d ch=%d frameSize=%d",
                     si->sampleRate, si->numChannels, si->frameSize);
                logged_first = true;
            }

            writePcm(reinterpret_cast<int16_t*>(out.data()), (uint32_t)si->frameSize, si->sampleRate, si->numChannels);
            playing_.store(true);
        }
        if (profile && loas) { frameHeard(profile, rate, chans, bits, secs); bits = secs = 0; }
        else if (profile) frameHeard(profile, rate, chans);
    }

    endConverter();
    if (aac_dec_)    { aacDecoder_Close(aac_dec_); aac_dec_ = nullptr; }
    return again;
}

// ─── Ogg and FLAC producer ────────────────────────────────────────────────────

bool StreamSource::producerWorkerBox() {
    struct Sink {
        StreamSource& s;
        std::vector<int16_t> buf;
        int format = 0, rate = 0, channels = 0;
        double secs = 0;
        void pcm(const int16_t* p, uint32_t n, int r, int c, int f) {
            s.writePcm(p, n, r, c, f != REMOCT_FORMAT_FLAC);
            s.playing_.store(true);
            format = f; rate = r; channels = c; secs += (double)n / r;
        }
        void frame(const uint8_t* p, size_t n, const flac::Head& h) {
            if (flac::decode(p, n, h, buf)) pcm(buf.data(), h.block, (int)h.rate, (int)h.channels, REMOCT_FORMAT_FLAC);
        }
        void title(const std::string& t) { if (!t.empty() || (s.icy_metaint_ <= 0 && s.mode_ != Mode::HLS)) s.setTitle(t, "stream"); }
    } sink{ *this, {} };
    const bool is_ogg = codec_ == Codec::Ogg;
    auto ogg = std::make_unique<oggc::Player>();
    flac::Splitter split;
    std::vector<uint8_t> in(4096);
    double bits = 0;
    bool again = false;
    slog("producer: %s", is_ogg ? "Ogg" : "FLAC");

    while (!stop_.load()) {
        if (paused_.load() && !record_active_.load()) { port::sleepMs(20); continue; }   // as in the loops above
        if (ringFull()) { port::sleepMs(10); continue; }
        const uint32_t got = readAudio(in.data(), (uint32_t)in.size());
        if (got == 0) {
            if (!is_ogg && !restart_) split.finish(sink);
            const Then t = readEnded();
            if (t == Then::Go) { ogg = std::make_unique<oggc::Player>(); split = flac::Splitter(); bits = sink.secs = 0; continue; }
            again = t == Then::Restart;
            break;
        }
        bits += 8.0 * got;
        if (is_ogg) ogg->feed(in.data(), got, sink); else split.feed(in.data(), got, sink);
        if (sink.secs > 0) {
            frameHeard(sink.format, sink.rate, sink.channels, bits, sink.secs);
            bits = sink.secs = 0;
        }
        if (ogg->cannot()) fatal_ = oggProblem(ogg->found());
    }
    endConverter();
    return again;
}

// ─── Into the ring ────────────────────────────────────────────────────────────

void StreamSource::writePcm(const int16_t* pcm, uint32_t frames, int rate, int channels, bool vorbis_order) {
    if (rate <= 0 || channels <= 0) return;
    if (rate < 4000 || rate > 768000) { fatal_ = "an unusual sample rate"; return; }   // 1 Hz would become gigabytes
    if (conv_ready_ && (conv_in_rate_ != rate || conv_in_ch_ != channels || conv_in_order_ != (int)vorbis_order)) endConverter();
    if (rate == SAMPLE_RATE && channels == CHANNELS) { ringWrite(pcm, (int)frames * CHANNELS); return; }
    if (!conv_ready_) {                                // off-rate or mono: to 44100/stereo
        // miniaudio makes stereo of it, SincResampler the rate, unless nobody records at that rate.
        const bool own = rate != SAMPLE_RATE && conv_rs_.prepare((uint32_t)rate, (uint32_t)SAMPLE_RATE);
        ma_data_converter_config c = ma_data_converter_config_init(ma_format_s16, ma_format_f32, (ma_uint32)channels,
            (ma_uint32)CHANNELS, (ma_uint32)rate, (ma_uint32)(own ? rate : SAMPLE_RATE));
        ma_channel map[MA_MAX_CHANNELS];
        if (vorbis_order && channels > 2) {
            ma_channel_map_init_standard(ma_standard_channel_map_vorbis, map, MA_MAX_CHANNELS, (ma_uint32)channels);
            c.pChannelMapIn = map;
        }
        if (ma_data_converter_init(&c, nullptr, &conv_) != MA_SUCCESS) return;
        conv_ready_ = true; conv_own_ = own;
        conv_in_rate_ = rate; conv_in_ch_ = channels; conv_in_order_ = vorbis_order;
        slog("resampler %d/%dch -> %d/%dch", rate, channels, SAMPLE_RATE, CHANNELS);
    }
    while (frames > 0) {
        ma_uint64 in = frames, out = (ma_uint64)frames * SAMPLE_RATE / (ma_uint64)rate + frames + 32;
        conv_out_.resize((size_t)out * CHANNELS);
        if (ma_data_converter_process_pcm_frames(&conv_, pcm, &in, conv_out_.data(), &out) != MA_SUCCESS || in == 0) return;
        if (conv_own_) conv_rs_.push(conv_out_.data(), (size_t)out, [this](const float* p, uint32_t n) { ringWriteF(p, n); });
        else ringWriteF(conv_out_.data(), (uint32_t)out);
        pcm += in * (ma_uint64)channels; frames -= (uint32_t)in;
    }
}

void StreamSource::ringWriteF(const float* p, uint32_t frames) {
    int16_t s[512 * 2];
    while (frames) {
        const uint32_t n = std::min(frames, 512u);
        for (uint32_t i = 0; i < n * 2; ++i) s[i] = (int16_t)std::clamp(std::lrintf(p[i] * 32768.0f), -32768l, 32767l);
        ringWrite(s, (int)n * CHANNELS);
        p += n * 2; frames -= n;
    }
}

void StreamSource::endConverter() {
    if (!conv_ready_) return;
    // The last samples are still inside the filter.
    if (conv_own_) conv_rs_.finish([this](const float* p, uint32_t n) { ringWriteF(p, n); });
    ma_data_converter_uninit(&conv_, nullptr);
    conv_ready_ = false;
}

// ─── Audio-callback contract (identical shape to CDSource::readFrames) ─────────

uint32_t StreamSource::readFrames(float* dst, uint32_t frame_count) {
    int samples_needed = (int)frame_count * CHANNELS;

    ring_.settle();                    // let go of dropped audio, also while nothing plays

    // abi-cluster keep-draining: while a recording is active, a playback pause
    // does NOT silence this read - the ring drains REAL frames (the host mutes
    // its playback output AFTER the recorder tap; one truth, two views). The
    // !prebuffered_ arm is untouched - buffering still silence-pads.
    if ((paused_.load() && !record_active_.load()) || !prebuffered_.load()) {
        std::memset(dst, 0, samples_needed * sizeof(float));
        return frame_count;
    }

    // Underrun: ring couldn't satisfy the request. Drop back to buffering so we
    // refill instead of dribbling broken audio; the unfilled tail stays silent.
    const int got = (int)ring_.read(dst, (size_t)samples_needed);
    if (got < samples_needed) {
        std::memset(dst + got, 0, (size_t)(samples_needed - got) * sizeof(float));
        // This connection needs more in hand than it had. Without this, one that is a little too
        // uneven for three seconds was interrupted again and again.
        need_.store(std::min(need_.load(std::memory_order_relaxed) + MORE_SAMPLES, MOST_SAMPLES), std::memory_order_relaxed);
        prebuffered_.store(false);
    }

    uint64_t drained = frames_drained_.fetch_add(frame_count, std::memory_order_relaxed)
                       + frame_count;
    position_sec_.store((int)(drained / SAMPLE_RATE), std::memory_order_relaxed);
    return frame_count;
}

// ─── The ring's producer side (PcmRing.h has the ring) ─────────────────────────

// Over half full: let the listener drain it before decoding more.
bool StreamSource::ringFull() {
    const int have = ringAvailable();
    if (have >= need_.load(std::memory_order_relaxed) && !prebuffered_.exchange(true)) {
        slog("producer: prebuffered (ring=%d)", have);
        if (const std::string s = start_.buffered(mode_ == Mode::HLS ? "HLS" : icy_ ? "ICY" : "HTTP"); !s.empty()) slog("%s", s.c_str());
    }
    return have > RING_SIZE / 2;
}

void StreamSource::ringWrite(const int16_t* data, int samples) {
    while (samples > 0) {
        const int n = (int)std::min<size_t>((size_t)samples, ring_.room());
        if (n == 0) {                  // the listener has not let go of dropped audio yet
            if (stop_.load()) return;
            port::sleepMs(5);
            continue;
        }
        ring_.write(data, (size_t)n);
        data += n; samples -= n;
        ringFull();                    // enough to start playing?
    }
}

// Drops the audio that is buffered, and nothing else. The listener's callback may be reading
// it right now; it finishes that read and then goes on behind it.
void StreamSource::ringFlush() { ring_.drop(); }

void StreamSource::ringClear() {
    // Flush + the LABEL half. Used on a live-edge re-pin: the buffer jumped to the
    // live edge, so labels scheduled against the discarded buffer are wrong, and
    // the published label snaps to the current one instead of lagging ~a buffer.
    //
    // THE LABEL HALF IS HLS-ONLY, and that is why it is not in ringFlush(). np_pub_q_
    // is fed exclusively by the iHeart now-playing commit path; on ICY nothing ever
    // pushes to it, so np_published_ stays empty and nowPlaying() falls through to
    // now_playing_, which parseIcyMetadata keeps current. Setting np_published_ on an
    // ICY stream makes it permanently non-empty with nothing left to advance it - the
    // title would freeze at whatever was playing, forever. Measured: calling this from
    // the network-loss reconnect froze icy_pipeline_test's title at the pre-drop one.
    ringFlush();
    std::lock_guard<std::mutex> lk(now_playing_mtx_);
    np_pub_q_.clear();
    np_published_ = now_playing_;
}

