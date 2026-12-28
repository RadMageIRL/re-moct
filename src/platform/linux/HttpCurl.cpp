// HttpCurl.cpp - Linux/libcurl implementation of core::IHttp (Phase 3 slice 2).
//
// The platform::lnx sibling of src/platform/win/HttpWinInet.cpp, same TU
// layout: a file-static executeRequest() shared by the one-shot fetch() and
// session fetches; core::http()/setHttp() defined here with the exact
// g_override shape the Windows TU has (tests inject identically on both
// platforms). Parity is field-by-field per docs/phase3-slice2-design.md §2 -
// notable mappings and their reasoning:
//
//   Sessions - a held CURLSH share handle (CONNECT + DNS + SSL_SESSION
//                caches, mutex-locked) + one easy handle PER FETCH bound via
//                CURLOPT_SHARE. Keep-alive reuse across fetches AND the
//                contract's concurrent-fetch thread safety (a single shared
//                easy handle can't run two transfers - rejected in design).
//   Cancel - pre-check before perform (pre-cancelled = zero network),
//                then CURLOPT_XFERINFOFUNCTION polling the atomic; nonzero
//                return -> CURLE_ABORTED_BY_CALLBACK -> finalizeCancelled().
//                Accepted-better residual: the callback also fires during
//                CONNECT, so a stalled connect is cancellable here where
//                WinINet can't (documented cross-platform difference).
//   timeout_ms - WinINet's RECEIVE_TIMEOUT is a per-read STALL guard, not a
//                whole-transfer deadline: mapped to CONNECTTIMEOUT_MS +
//                LOW_SPEED_LIMIT=1/LOW_SPEED_TIME≈timeout. Deliberately NOT
//                CURLOPT_TIMEOUT_MS (that would kill a healthy slow cover-art
//                download mid-body - behavior WinINet never had).
//   Redirects - FollowAll -> FOLLOWLOCATION; FollowNone -> off (3xx is the
//                final response, as WinINet's NO_AUTO_REDIRECT); Follow-
//                SameScheme -> FOLLOWLOCATION + REDIR_PROTOCOLS_STR pinned to
//                the ORIGINAL scheme (cross-scheme redirect fails, the same
//                observable outcome as WinINet's IGNORE_REDIRECT_TO_* pair).
//   Cache flags - WinINet's RELOAD/NO_CACHE_WRITE bypass ITS client cache;
//                curl has none -> no-op. pragma_no_cache stays a real request
//                header ("Pragma: no-cache"), as the flag it mirrors.
//   Proxy - curl's env-var convention (http_proxy/https_proxy/no_proxy),
//                the Linux system convention (WinINet PRECONFIG = IE/system).
//   POST body - CURLOPT_POSTFIELDS raw bytes; UTF-8 is never widened (no
//                wide API exists on this path at all - the group-(b) rule).
//
// The ICY/continuous live audio read loop stays OUT of this seam permanently
// (its Linux twin is slice 3) - exactly as WinINet's header says.
#ifdef __linux__

#include "core/IHttp.h"
#include "TlsChain.h"       // finishes an incomplete certificate chain, never relaxes the check
#include "Version.h"        // REMOCT_VERSION (single source) for the canonical UA

#include <curl/curl.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

namespace {

// The app's canonical UA - byte-identical to HttpWinInet's kDefaultUA.
constexpr const char* kDefaultUA =
    "RE-MOCT/" REMOCT_VERSION " (https://github.com/RadMageIRL/re-moct)";

std::once_flag g_curl_init_once;
void ensureGlobalInit() {
    std::call_once(g_curl_init_once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

core::CertFault certFault(CURL* h, CURLcode rc, const tlschain::Report& chain) {
    if (rc != CURLE_PEER_FAILED_VERIFICATION) return core::CertFault::None;
    if (chain.verify) return core::certFaultFromVerify(chain.verify, true);     // found after the handshake
    long result = 0;
    curl_easy_getinfo(h, CURLINFO_SSL_VERIFYRESULT, &result);
    const curl_version_info_data* v = curl_version_info(CURLVERSION_NOW);
    return core::certFaultFromVerify(result, v && v->ssl_version && std::strstr(v->ssl_version, "OpenSSL"));
}

bool wasCancelled(const core::HttpRequest& req) {
    return core::httpCancelRequested(req.cancel);   // int32 flag via atomic_ref
}

// Per-transfer state threaded through the callbacks.
struct TransferCtx {
    const core::HttpRequest* req = nullptr;
    core::HttpResponse*      res = nullptr;
    bool cap_hit = false;   // write callback stopped the transfer at max_body
    CURL* h = nullptr;
    std::size_t handed = 0; // bytes given to on_data
};

// Body sink. Mirrors HttpWinInet::readBody's shape: append the whole incoming
// chunk FIRST, then check the cap - so a capped body may exceed max_body by up
// to one chunk, exactly like the Windows loop. Returning a short count aborts
// the transfer (CURLE_WRITE_ERROR), disambiguated from a real write error via
// ctx->cap_hit.
size_t writeBody(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* ctx = static_cast<TransferCtx*>(userdata);
    size_t n = size * nmemb;
    if (ctx->req->on_data) {
        long status = 0;
        curl_easy_getinfo(ctx->h, CURLINFO_RESPONSE_CODE, &status);
        if (status >= 200 && status < 300) {
            ctx->handed += n;
            if (ctx->req->max_body && ctx->handed > ctx->req->max_body) { ctx->res->truncated = true; ctx->cap_hit = true; return 0; }
            return ctx->req->on_data(ptr, n) ? n : 0;
        }
    }
    ctx->res->body.append(ptr, n);
    if (ctx->req->max_body && ctx->res->body.size() > ctx->req->max_body) {
        ctx->res->truncated = true;
        ctx->cap_hit = true;
        return 0;                        // abort - the Windows loop's `break`
    }
    return n;
}

// Cancel poll - libcurl calls this throughout the transfer (including the
// connect phase). Nonzero aborts with CURLE_ABORTED_BY_CALLBACK.
int xferInfo(void* userdata, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    auto* ctx = static_cast<TransferCtx*>(userdata);
    return wasCancelled(*ctx->req) ? 1 : 0;
}

// Extra request headers: Content-Type first when set, then the caller's pairs
// (the byte order buildHeaders() emits on Windows), plus Pragma: no-cache when
// the request asks (the INTERNET_FLAG_PRAGMA_NOCACHE twin).
curl_slist* buildHeaders(const core::HttpRequest& req) {
    curl_slist* h = nullptr;
    if (!req.content_type.empty())
        h = curl_slist_append(h, ("Content-Type: " + req.content_type).c_str());
    for (const auto& kv : req.headers)
        h = curl_slist_append(h, (kv.first + ": " + kv.second).c_str());
    if (req.pragma_no_cache)
        h = curl_slist_append(h, "Pragma: no-cache");
    return h;
}

// Execute one request on a fresh easy handle, optionally bound to a session's
// share handle (keep-alive pool). ua/timeout_ms are the EFFECTIVE values: the
// session's config for session fetches (per-request values ignored, per the
// IHttpSession contract), the request's own for one-shots.
core::HttpResponse executeRequest(CURLSH* share, const core::HttpRequest& req,
                                  const std::string& ua, int timeout_ms) {
    core::HttpResponse res;
    if (wasCancelled(req)) {             // cancelled before we even opened
        core::finalizeCancelled(res);
        return res;
    }

    CURL* h = curl_easy_init();
    if (!h) return res;                  // ok stays false

    TransferCtx ctx;
    ctx.req = &req;
    ctx.res = &res;
    ctx.h   = h;

    curl_easy_setopt(h, CURLOPT_URL, req.url.c_str());
    curl_easy_setopt(h, CURLOPT_USERAGENT, ua.empty() ? kDefaultUA : ua.c_str());
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, writeBody);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, xferInfo);
    curl_easy_setopt(h, CURLOPT_XFERINFODATA, &ctx);
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);   // threads + SIGPIPE safety
    if (share) curl_easy_setopt(h, CURLOPT_SHARE, share);

    // Stall-guard timeout mapping (design §2): connect deadline + low-speed
    // abort, NOT a whole-transfer deadline. 0 = impl default (no timeouts),
    // matching WinINet's "don't set the options" shape.
    if (timeout_ms > 0) {
        long secs = (long)((timeout_ms + 999) / 1000);
        curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT_MS, (long)timeout_ms);
        curl_easy_setopt(h, CURLOPT_LOW_SPEED_LIMIT, 1L);
        curl_easy_setopt(h, CURLOPT_LOW_SPEED_TIME, secs);
    }

    switch (req.redirect) {
        case core::RedirectPolicy::FollowAll:
            curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(h, CURLOPT_MAXREDIRS, 30L);
            break;
        case core::RedirectPolicy::FollowNone:
            curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 0L);
            break;
        case core::RedirectPolicy::FollowSameScheme:
            curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(h, CURLOPT_MAXREDIRS, 30L);
            curl_easy_setopt(h, CURLOPT_REDIR_PROTOCOLS_STR,
                             core::urlIsSecureScheme(req.url) ? "https" : "http");
            break;
    }

    const bool is_get = req.method.empty() || req.method == "GET";
    if (!is_get) {
        if (req.method == "POST") {
            // Raw bytes, never widened - nlohmann emits UTF-8 and it goes out
            // as-is (the "Björk" wire-fidelity rule from group (b)).
            curl_easy_setopt(h, CURLOPT_POSTFIELDS, req.body.data());
            curl_easy_setopt(h, CURLOPT_POSTFIELDSIZE, (long)req.body.size());
        } else {
            if (req.method == "HEAD") curl_easy_setopt(h, CURLOPT_NOBODY, 1L);   // an answer without a body: do not wait for one
            else curl_easy_setopt(h, CURLOPT_CUSTOMREQUEST, req.method.c_str());
            if (!req.body.empty()) {
                curl_easy_setopt(h, CURLOPT_POSTFIELDS, req.body.data());
                curl_easy_setopt(h, CURLOPT_POSTFIELDSIZE, (long)req.body.size());
            }
        }
    }

    curl_slist* hdrs = buildHeaders(req);
    if (hdrs) curl_easy_setopt(h, CURLOPT_HTTPHEADER, hdrs);

    // Repeated only while no server has the request yet, or if it changes nothing there.
    tlschain::Report chain;
    CURLcode rc = tlschain::perform(h, [&] { return wasCancelled(req); }, [&] {
        long hops = 0; curl_easy_getinfo(h, CURLINFO_REDIRECT_COUNT, &hops);
        res.body.clear(); return ctx.handed == 0 && (is_get || hops == 0); }, &chain);

    long status = 0;
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &status);
    // Refused after a redirect: the number belongs to the redirect. The server itself was never
    // asked, so this is a failed open, as on Windows, and no answer that broke off.
    if (rc == CURLE_PEER_FAILED_VERIFICATION) status = 0;
    res.status = status;

    auto grabFinalUrl = [&] {
        char* eu = nullptr;
        if (curl_easy_getinfo(h, CURLINFO_EFFECTIVE_URL, &eu) == CURLE_OK && eu)
            res.final_url = eu;
    };

    if (rc == CURLE_ABORTED_BY_CALLBACK) {
        // req.cancel fired mid-transfer (connect or body).
        core::finalizeCancelled(res);
    } else if (rc == CURLE_OK || (rc == CURLE_WRITE_ERROR && ctx.cap_hit)) {
        // Clean EOF, or the cap stopped us - the WinINet loop-break shape:
        // finalizeBody applies cap-and-keep vs reject_truncated+clear.
        grabFinalUrl();
        core::finalizeBody(res, req);
    } else if (status != 0) {
        // Transfer began (headers/status arrived) then died mid-body - the
        // InternetReadFile-failure shape: read_error flagged, partial body
        // KEPT, ok per finalizeBody (hls gates on the flag; the six one-shot
        // sites keep the partial, exactly as on Windows).
        res.read_error = true;
        grabFinalUrl();
        core::finalizeBody(res, req);
    }
    // else: connect-level failure (no status) -> ok stays false, like a
    // failed InternetOpenUrl.
    if (!res.ok && !res.cancelled) res.cert = certFault(h, rc, chain);

    if (hdrs) curl_slist_free_all(hdrs);
    curl_easy_cleanup(h);
    return res;
}

} // namespace

namespace platform::lnx {

// A persistent keep-alive session: one CURLSH share handle held for the
// object's lifetime - the connection/DNS/TLS-session caches live in the share,
// so consecutive fetches reuse pooled connections (proven live by
// http_cancel_test scenario B: two fetches, ONE observed TCP connection).
// Each fetch runs its own easy handle bound to the share, so concurrent
// fetch() calls from different threads are safe - the contract both audio-site
// baselines rely on. UA + timeout are session-level; per-request values are
// ignored, per the IHttpSession contract (same as WinInetSession).
struct CurlSession final : core::IHttpSession {
    CURLSH*                 share_ = nullptr;
    core::HttpSessionConfig cfg_;
    std::mutex              locks_[CURL_LOCK_DATA_LAST];
    std::mutex              use_;      // held by the fetch() that has share_

    static void lockCb(CURL*, curl_lock_data data, curl_lock_access, void* userp) {
        static_cast<CurlSession*>(userp)->locks_[data].lock();
    }
    static void unlockCb(CURL*, curl_lock_data data, void* userp) {
        static_cast<CurlSession*>(userp)->locks_[data].unlock();
    }

    explicit CurlSession(core::HttpSessionConfig cfg) : cfg_(std::move(cfg)) {
        share_ = curl_share_init();
        if (!share_) return;
        curl_share_setopt(share_, CURLSHOPT_LOCKFUNC,   lockCb);
        curl_share_setopt(share_, CURLSHOPT_UNLOCKFUNC, unlockCb);
        curl_share_setopt(share_, CURLSHOPT_USERDATA,   this);
        curl_share_setopt(share_, CURLSHOPT_SHARE, CURL_LOCK_DATA_CONNECT);
        curl_share_setopt(share_, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS);
        curl_share_setopt(share_, CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION);
    }
    ~CurlSession() override { if (share_) curl_share_cleanup(share_); }

    core::HttpResponse fetch(const core::HttpRequest& req) override {
        // libcurl: connections cannot be shared by threads that run at the same time, locks or
        // not (CURLSHOPT_SHARE). A second fetch() meanwhile makes a connection of its own.
        const std::unique_lock<std::mutex> mine(use_, std::try_to_lock);
        return executeRequest(mine ? share_ : nullptr, req, cfg_.user_agent, cfg_.timeout_ms);
    }
    bool streams() const override { return true; }
};

struct CurlHttp final : core::IHttp {
    // One-shot fetch: fresh easy handle per call, no share - no connection
    // reuse across one-shots, the same wire shape as WinINet's fresh
    // InternetOpen per call.
    core::HttpResponse fetch(const core::HttpRequest& req) override {
        ensureGlobalInit();
        return executeRequest(nullptr, req, req.user_agent, req.timeout_ms);
    }

    // Streaming GET to a file (podcast episodes): body goes straight to disk via the
    // write callback; XFERINFO gives progress AND polls req.cancel. Mirrors
    // HttpWinInet::fetchToFile's contract (partial removed on cancel/error).
    core::HttpResponse fetchToFile(const core::HttpRequest& req, const std::string& dest_path,
                                   const core::ProgressFn& progress) override {
        ensureGlobalInit();
        core::HttpResponse res;
        if (wasCancelled(req)) { core::finalizeCancelled(res); return res; }

        FILE* f = std::fopen(dest_path.c_str(), "wb");
        if (!f) return res;

        CURL* h = curl_easy_init();
        if (!h) { std::fclose(f); return res; }

        struct DlCtx {
            FILE* f; const core::HttpRequest* req; const core::ProgressFn* progress;
            std::uint64_t received; bool write_error; bool cap_hit;
        } ctx{ f, &req, &progress, 0, false, false };

        curl_easy_setopt(h, CURLOPT_URL, req.url.c_str());
        curl_easy_setopt(h, CURLOPT_USERAGENT,
                         req.user_agent.empty() ? kDefaultUA : req.user_agent.c_str());
        curl_easy_setopt(h, CURLOPT_WRITEFUNCTION,
            +[](char* ptr, size_t sz, size_t nm, void* ud) -> size_t {
                auto* c = static_cast<DlCtx*>(ud);
                size_t n = sz * nm;
                if (std::fwrite(ptr, 1, n, c->f) != n) { c->write_error = true; return 0; }
                c->received += n;
                if (c->req->max_body && c->received > c->req->max_body) { c->cap_hit = true; return 0; }
                return n;
            });
        curl_easy_setopt(h, CURLOPT_WRITEDATA, &ctx);
        curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION,
            +[](void* ud, curl_off_t dltotal, curl_off_t dlnow, curl_off_t, curl_off_t) -> int {
                auto* c = static_cast<DlCtx*>(ud);
                if (core::httpCancelRequested(c->req->cancel)) return 1;   // abort
                if (*c->progress) (*c->progress)((std::uint64_t)dlnow, (std::uint64_t)dltotal);
                return 0;
            });
        curl_easy_setopt(h, CURLOPT_XFERINFODATA, &ctx);
        curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(h, CURLOPT_MAXREDIRS, 30L);
        if (req.timeout_ms > 0) {
            curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT_MS, (long)req.timeout_ms);
            curl_easy_setopt(h, CURLOPT_LOW_SPEED_LIMIT, 1L);
            curl_easy_setopt(h, CURLOPT_LOW_SPEED_TIME, (long)((req.timeout_ms + 999) / 1000));
        }

        tlschain::Report chain;
        CURLcode rc = tlschain::perform(h, [&] { return wasCancelled(req); }, [&] { return ctx.received == 0; }, &chain);
        long status = 0; curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &status);
        res.status = status;
        res.cert = certFault(h, rc, chain);
        curl_easy_cleanup(h);
        std::fclose(f);

        if (rc == CURLE_ABORTED_BY_CALLBACK) {
            core::finalizeCancelled(res); std::remove(dest_path.c_str()); return res;
        }
        if (ctx.cap_hit) { res.truncated = true; res.ok = false; std::remove(dest_path.c_str()); return res; }
        if (rc != CURLE_OK || ctx.write_error) { res.ok = false; std::remove(dest_path.c_str()); return res; }
        res.ok = true;
        if (progress) progress(ctx.received, ctx.received);   // final 100%
        return res;
    }

    std::unique_ptr<core::IHttpSession>
    openSession(const core::HttpSessionConfig& cfg) override {
        ensureGlobalInit();
        auto s = std::make_unique<CurlSession>(cfg);
        if (!s->share_) return nullptr;   // caller retries, as baselines did
        return s;
    }
};

} // namespace platform::lnx

namespace core {

// Transitional injection pointer - the exact HttpWinInet.cpp shape, so tests
// that inject via setHttp() behave identically on both platforms.
static IHttp* g_override = nullptr;

void setHttp(IHttp* transport) { g_override = transport; }

IHttp& http() {
    if (g_override) return *g_override;
    static platform::lnx::CurlHttp instance;
    return instance;
}

} // namespace core

#endif // __linux__
