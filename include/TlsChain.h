// TlsChain.h - finishes an incomplete certificate chain (Linux, libcurl on OpenSSL).
//
// Some servers forget their intermediate certificate. Windows then fetches it from the address
// that is written in the certificate, OpenSSL does not. This does the same, in this order:
//   1. OpenSSL checks as always. A chain counts as incomplete only if the check ends with "issuer
//      not found" (2, 20, 21) AND its last certificate is not self-signed AND that certificate names
//      an address for its issuer. An unknown root looks the same at first if the server does not send
//      it. Then the fetched root is self-signed, the check says so (19), and the chain is refused.
//   2. The missing issuer is fetched OUTSIDE the handshake and put among the UNTRUSTED
//      certificates, never into a trust store. OpenSSL then checks the whole chain up to a root
//      of the system again, with every rule. Only a chain that passes is kept for later.
//   3. The connection is opened once more. The host name is checked by libcurl, as always.
// A fetched certificate can therefore make a connection fail, but never make a wrong one pass.
// It is not accepting a bad certificate: what is expired, made out to another name or without a
// trusted root is refused as before. Withdrawn certificates are not noticed, with or without this.
//
// The address in a certificate is input from a stranger, see IssuerFetch.h.
#pragma once
#include <curl/curl.h>

#include <atomic>
#include <functional>
#include <mutex>
#include <set>
#include <string>

namespace tlschain {

// What became of the certificate of one request, for the log and for the message to the listener.
struct Report {
    enum class Chain { AsSent,       // nothing was missing, or nothing was found out about it
                       Completed,    // whole with certificates the server did not send
                       Unresolved,   // the issuer was not found: left out by the server or unknown here, nobody can tell
                       Refused };    // whole, or bad in itself, and refused for `verify`
    Chain       chain   = Chain::AsSent;
    int         verify  = 0;         // the reason in OpenSSL's numbers, 0 = nothing beyond what libcurl says
    int         fetched = 0;         // requests for issuers
    std::string host, note;
    std::string line() const {       // "" for an ordinary connection
        const std::string n = std::to_string(fetched) + (fetched == 1 ? " request" : " requests");
        switch (chain) {
        case Chain::Completed:  return host + ": the server sent an incomplete certificate chain, completed (" + n + ") and checked up to a trusted root";
        case Chain::Unresolved: return host + ": certificate refused, its issuer was not found (" + n + (note.empty() ? "" : ", " + note) + "). Left out by the server or unknown to this system";
        case Chain::Refused:    return host + ": certificate refused, " + note + " (" + n + ")";
        default:                return {};
        }
    }
};

// Where such a line goes, each one once: a station that is polled or tried again says the same every time.
using LogFn = void (*)(const std::string&);
inline std::atomic<LogFn>& logTo() { static std::atomic<LogFn> f{nullptr}; return f; }
inline void log(const Report& r) {
    const LogFn f = logTo().load(); const std::string s = r.line();
    if (!f || s.empty()) return;
    // Never destroyed, like kept(): a thread that is still busy may come here while the program ends.
    static std::mutex& m = *new std::mutex; static std::set<std::string>& said = *new std::set<std::string>;
    { std::lock_guard<std::mutex> l(m); if (said.size() >= 256) said.clear(); if (!said.insert(s).second) return; }
    f(s);
}

} // namespace tlschain

#ifndef REMOCT_TLS_CHAIN
// Built without the headers of OpenSSL: every check stays as it is, nothing is completed.
namespace tlschain {
inline CURLcode perform(CURL* h, const std::function<bool()>&, const std::function<bool()>& = nullptr, Report* = nullptr) { return curl_easy_perform(h); }
}
#else
#include "IssuerFetch.h"
#include <openssl/err.h>
#include <openssl/pkcs7.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include <chrono>
#include <condition_variable>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <map>
#include <memory>
#include <new>
#include <mutex>
#include <thread>
#include <vector>

namespace tlschain {

inline constexpr int    kMaxFetches  = 4;            // for one connection
inline constexpr int    kMaxUrls     = 2;            // of one certificate
inline constexpr size_t kMaxInFile   = 8;            // certificates in one PKCS#7 file
inline constexpr size_t kMaxKept     = 64;
inline constexpr size_t kMaxFailed   = 64;
inline constexpr long   kTotalMs     = 8000;         // for one request, with all servers on the way
inline constexpr long   kWaitMs      = 2000;         // for another connection that asks the same address
#ifdef REMOCT_TLS_CHAIN_TEST
inline long urlFailedMs()  { return hooks().url_failed_ms; }
inline long certFailedMs() { return hooks().cert_failed_ms; }
#else
inline long urlFailedMs()  { return 60 * 1000; }        // an address that gave nothing. It can be the one of a good CA
inline long certFailedMs() { return 10 * 60 * 1000; }   // an address that has nothing for this certificate
#endif

struct X509Free { void operator()(X509* p) const { X509_free(p); } };
using Cert = std::unique_ptr<X509, X509Free>;
inline Cert share(X509* p) { if (p) X509_up_ref(p); return Cert(p); }
using Clock = std::chrono::steady_clock;

// DER as RFC 5280 wants it, or a PKCS#7 bundle.
inline std::vector<Cert> parse(const std::string& s) {
    std::vector<Cert> r;
    const auto* p = reinterpret_cast<const unsigned char*>(s.data()); const auto* e = p + s.size();
    if (X509* x = d2i_X509(nullptr, &p, (long)s.size())) { Cert c(x); if (p == e) r.push_back(std::move(c)); }
    else {
        p = reinterpret_cast<const unsigned char*>(s.data());
        if (PKCS7* k = d2i_PKCS7(nullptr, &p, (long)s.size())) {
            STACK_OF(X509)* list = PKCS7_type_is_signed(k) && k->d.sign ? k->d.sign->cert : nullptr;
            for (int i = 0; i < sk_X509_num(list) && r.size() < kMaxInFile; ++i) r.push_back(share(sk_X509_value(list, i)));
            PKCS7_free(k);
        }
    }
    ERR_clear_error();
    return r;
}

// Is c a CA that really signed x? Before it may take part in anything.
inline bool signedBy(X509* x, X509* c) {
    const bool ok = X509_check_ca(c) == 1 && X509_check_issued(c, x) == X509_V_OK && X509_verify(x, X509_get0_pubkey(c)) == 1;
    ERR_clear_error();
    return ok;
}
inline std::string print(X509* c) { unsigned char d[32]; unsigned n = 0; return X509_digest(c, EVP_sha256(), d, &n) == 1 ? std::string(reinterpret_cast<char*>(d), n) : std::string(); }
inline bool inDate(X509* c) { return X509_cmp_current_time(X509_get0_notBefore(c)) < 0 && X509_cmp_current_time(X509_get0_notAfter(c)) > 0; }

// Intermediates that once completed a chain to a root of the system. Hints, not trust: each use is
// checked again. In memory only, gone when the program ends.
class Kept {
public:
    std::vector<Cert> all() { std::lock_guard<std::mutex> l(m_); std::vector<Cert> r; for (auto& c : c_) if (inDate(c.get())) r.push_back(share(c.get())); return r; }
    void add(X509* x) {
        std::lock_guard<std::mutex> l(m_);
        std::erase_if(c_, [](const Cert& c) { return !inDate(c.get()); });
        for (auto& c : c_) if (!X509_cmp(c.get(), x)) return;
        // The same CA with other limits or another issuer: the one that worked last stays.
        std::erase_if(c_, [&](const Cert& c) { return !X509_NAME_cmp(X509_get_subject_name(c.get()), X509_get_subject_name(x)) && EVP_PKEY_eq(X509_get0_pubkey(c.get()), X509_get0_pubkey(x)) == 1; });
        ERR_clear_error();
        if (c_.size() >= kMaxKept) c_.erase(c_.begin());
        c_.push_back(share(x));
    }
    bool failed(const std::string& u) { std::lock_guard<std::mutex> l(m_); auto i = bad_.find(u); return i != bad_.end() && Clock::now() < i->second; }
    void fail(const std::string& u, long ms) { std::lock_guard<std::mutex> l(m_); if (bad_.size() >= kMaxFailed) bad_.clear(); bad_[u] = Clock::now() + std::chrono::milliseconds(ms); }
    // Several connections that need the same address: the second waits a little and then finds what
    // the first brought. Another address is never waited for, or one slow server would stop all.
    enum class Turn { Mine, Look, Alone };
    Turn enter(const std::string& u, long ms, const std::function<bool()>& stopped) {
        std::unique_lock<std::mutex> l(m_);
        if (busy_.insert(u).second) return Turn::Mine;
        for (const auto end = Clock::now() + std::chrono::milliseconds(ms); Clock::now() < end;) {
            l.unlock(); const bool s = stopped(); l.lock();
            if (s) break;
            if (!busy_.count(u)) return Turn::Look;
            left_.wait_for(l, std::chrono::milliseconds(50));
        }
        return Turn::Alone;
    }
    void leave(const std::string& u) { { std::lock_guard<std::mutex> l(m_); busy_.erase(u); } left_.notify_all(); }
    size_t size() { std::lock_guard<std::mutex> l(m_); return c_.size(); }
    size_t failures() { std::lock_guard<std::mutex> l(m_); return bad_.size(); }        // tests
    void reset() { std::lock_guard<std::mutex> l(m_); c_.clear(); bad_.clear(); }      // tests
private:
    std::mutex m_; std::vector<Cert> c_; std::map<std::string, Clock::time_point> bad_;
    std::set<std::string> busy_; std::condition_variable left_;
};
inline Kept& kept() { static Kept& k = *new Kept; return k; }

inline bool missingIssuer(int e) { return e == X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT || e == X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT_LOCALLY || e == X509_V_ERR_UNABLE_TO_VERIFY_LEAF_SIGNATURE; }

// What a failed check left behind, for complete(). Connections of one request share it and can go on
// in libcurl's pool, with other threads. So only the thread of the request, and only during it, writes here.
class Peer {
public:
    Peer() = default;
    Peer(const Peer&) = delete; Peer& operator=(const Peer&) = delete;
    ~Peer() { clear(); }
    void clear() { if (store_) X509_STORE_free(store_); store_ = nullptr; if (param_) X509_VERIFY_PARAM_free(param_); param_ = nullptr; sent_.clear(); leaf_.reset(); }
    bool pending() const { return leaf_ != nullptr; }
    void begin() { owner_ = std::this_thread::get_id(); }
    void end()   { owner_ = std::thread::id(); }
    Report report;

    // The whole check of OpenSSL with these additional untrusted certificates. The rules (purpose,
    // depth, security level, time, flags) are the ones of the connection.
    static int check(X509_STORE* st, X509_VERIFY_PARAM* pm, X509* leaf, const std::vector<Cert>& sent, const std::vector<Cert>& more, STACK_OF(X509)** chain, Cert* top) {
        STACK_OF(X509)* un = sk_X509_new_null(); X509_STORE_CTX* c = X509_STORE_CTX_new(); int err = X509_V_ERR_OUT_OF_MEM;
        if (un && c) {
            for (auto* v : {&sent, &more}) for (auto& x : *v) sk_X509_push(un, x.get());
            if (X509_STORE_CTX_init(c, st, leaf, un) == 1 && X509_STORE_CTX_set_default(c, "ssl_server") == 1 &&
                X509_VERIFY_PARAM_set1(X509_STORE_CTX_get0_param(c), pm) == 1) {
                err = X509_verify_cert(c) == 1 ? X509_V_OK : X509_STORE_CTX_get_error(c);
                if (err == X509_V_OK && chain) *chain = X509_STORE_CTX_get1_chain(c);
                if (err != X509_V_OK && top) *top = share(X509_STORE_CTX_get_current_cert(c));
            }
        }
        X509_STORE_CTX_free(c); sk_X509_free(un); ERR_clear_error();
        return err;
    }
    // The same with what is kept. Only a certificate that really signed the end of the chain takes
    // part. By its name alone, one that its authority has replaced meanwhile would spoil a good chain.
    static int checkKept(X509_STORE* st, X509_VERIFY_PARAM* pm, X509* leaf, const std::vector<Cert>& sent, std::vector<Cert>& more, STACK_OF(X509)** chain, Cert* top) {
        const std::vector<Cert> k = kept().all();
        for (;;) {
            const int err = check(st, pm, leaf, sent, more, chain, top);
            if (!missingIssuer(err) || !*top) return err;
            bool got = false;
            for (auto& c : k) if (!has(more, c.get()) && signedBy(top->get(), c.get())) { more.push_back(share(c.get())); got = true; }
            if (!got) return err;
        }
    }

    // OpenSSL asks this instead of its own check, which it calls first and unchanged.
    static int verify(X509_STORE_CTX* ctx, void* arg) {
        const int ok = X509_verify_cert(ctx), err = X509_STORE_CTX_get_error(ctx);
        if (ok == 1 || !missingIssuer(err)) return ok;
        // Called by C code: no exception may leave.
        try { return static_cast<Peer*>(arg)->incomplete(ctx, ok); } catch (...) { X509_STORE_CTX_set_error(ctx, err); return ok; }
    }

    // After the failed connection. True: the chain is whole now and in kept(), open again.
    // ms: how long it may take, reduced by the time it took.
    bool complete(const std::string& host, const std::function<bool()>& stop, long& ms) {
        if (!leaf_) return false;
        report = Report(); report.host = host; report.chain = Report::Chain::Unresolved;
        auto refused = [&](int e) { report.chain = Report::Chain::Refused; report.verify = e; report.note = X509_verify_cert_error_string(e); return false; };
        // Not worth a request: out of date, or for another name. The connection would fail anyway.
        if (X509_cmp_current_time(X509_get0_notAfter(leaf_.get())) <= 0) return refused(X509_V_ERR_CERT_HAS_EXPIRED);
        if (!inDate(leaf_.get())) return refused(X509_V_ERR_CERT_NOT_YET_VALID);
        if (X509_check_host(leaf_.get(), host.c_str(), 0, 0, nullptr) != 1 && X509_check_ip_asc(leaf_.get(), host.c_str(), 0) != 1) { ERR_clear_error(); return refused(X509_V_ERR_HOSTNAME_MISMATCH); }
        const auto t0 = Clock::now(); const long all = ms;
        auto left = [&] { return all - (long)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count(); };
        const std::function<bool()> stopped = [&] { return stop && stop(); };
        struct Busy { std::vector<std::string> u; ~Busy() { for (auto& x : u) kept().leave(x); } } busy;
        struct Spent { long& ms; decltype(left)& l; ~Spent() { ms = l(); } } spent{ms, left};
        Kept& k = kept();
        std::vector<Cert> more, fetched; bool use_kept = true;
        for (;;) {
            STACK_OF(X509)* chain = nullptr; Cert top;
            const int err = use_kept ? checkKept(store_, param_, leaf_.get(), sent_, more, &chain, &top) : check(store_, param_, leaf_.get(), sent_, more, &chain, &top);
            if (err == X509_V_OK) {
                for (auto& m : more) for (int j = 1; j < sk_X509_num(chain) - 1; ++j)
                    if (!X509_cmp(sk_X509_value(chain, j), m.get())) k.add(m.get());         // used, and not the root
                sk_X509_pop_free(chain, X509_free);
                report.chain = Report::Chain::Completed; report.note.clear();
                return true;
            }
            // Wrong only because of what is kept? A CA can have several certificates with different limits.
            if (!missingIssuer(err) && use_kept && more.size() > fetched.size()) {
                use_kept = false; more.clear(); for (auto& c : fetched) more.push_back(share(c.get()));
                continue;
            }
            if (!missingIssuer(err) || !top) return refused(err);
            if (selfSigned(top.get())) return refused(X509_V_ERR_SELF_SIGNED_CERT_IN_CHAIN);
            if (proxySet()) { report.note = "not asked for, a proxy is set"; return false; }
            bool got = false, look = false; int tried = 0;
            AUTHORITY_INFO_ACCESS* aia = static_cast<AUTHORITY_INFO_ACCESS*>(X509_get_ext_d2i(top.get(), NID_info_access, nullptr, nullptr));
            for (int i = 0; i < sk_ACCESS_DESCRIPTION_num(aia) && !got && !look && tried < kMaxUrls && report.fetched < kMaxFetches && left() > 0 && !stopped(); ++i) {
                const ACCESS_DESCRIPTION* d = sk_ACCESS_DESCRIPTION_value(aia, i);
                if (OBJ_obj2nid(d->method) != NID_ad_ca_issuers || d->location->type != GEN_URI) continue;
                const ASN1_IA5STRING* v = d->location->d.uniformResourceIdentifier;
                std::string url(reinterpret_cast<const char*>(ASN1_STRING_get0_data(v)), (size_t)ASN1_STRING_length(v)), body;
                ++tried;
                if (url.find('\0') != std::string::npos || !allowedUrl(url)) { report.note = "its address is not allowed"; continue; }
                // What a server's certificate can cause is remembered for that certificate only. Otherwise a
                // bad one could name the address of a real CA and close it for everybody.
                const std::string mine = url + ' ' + print(top.get());
                if (k.failed(url) || k.failed(mine)) { report.note = "failed a moment ago"; continue; }
                // Whoever holds an address already does not wait for another one: two could wait for each other.
                const Kept::Turn turn = k.enter(url, busy.u.empty() ? std::min(kWaitMs, left()) : 0, stopped);
                if (stopped()) { if (turn == Kept::Turn::Mine) k.leave(url); break; }
                if (turn == Kept::Turn::Look && use_kept) { look = true; break; }
                ++report.fetched; const long t = left(); const bool here = fetch(url, t, stop, body);
                if (here) {
                    std::vector<Cert> fit;
                    for (auto& c : parse(body)) if (!has(more, c.get()) && inDate(c.get()) && signedBy(top.get(), c.get())) fit.push_back(std::move(c));
                    // A root that nobody trusts is a dead end if the same CA is also signed by another one.
                    if (std::any_of(fit.begin(), fit.end(), [](const Cert& c) { return !selfSigned(c.get()); })) std::erase_if(fit, [](const Cert& c) { return selfSigned(c.get()); });
                    for (auto& c : fit) { fetched.push_back(share(c.get())); more.push_back(std::move(c)); got = true; }
                }
                if (!got && !stopped()) {
                    if (here) k.fail(mine, certFailedMs()); else if (t >= kFetchMs) k.fail(url, urlFailedMs());
                    report.note = here ? "its address has no fitting certificate" : "its address gave none";
                }
                // Kept until this chain is done, so that the others find it. Without a result nobody has to wait.
                if (turn == Kept::Turn::Mine) { if (got) busy.u.push_back(url); else k.leave(url); }
            }
            if (!aia) report.note = "the certificate names no address for it";
            AUTHORITY_INFO_ACCESS_free(aia); ERR_clear_error();
            if (!got && !look) return false;
        }
    }
private:
    static bool selfSigned(X509* x) { return X509_check_issued(x, x) == X509_V_OK; }
    static bool has(const std::vector<Cert>& v, X509* x) { return std::any_of(v.begin(), v.end(), [&](const Cert& c) { return !X509_cmp(c.get(), x); }); }
    int incomplete(X509_STORE_CTX* ctx, int ok) {
        const bool mine = owner_.load() == std::this_thread::get_id();
        Report r;
        // The server of this handshake. After a redirect it need not be the last one of the request.
        if (auto* s = static_cast<SSL*>(X509_STORE_CTX_get_ex_data(ctx, SSL_get_ex_data_X509_STORE_CTX_idx())))
            if (const char* n = SSL_get_servername(s, TLSEXT_NAMETYPE_host_name)) r.host = n;
        std::vector<Cert> sent;
        STACK_OF(X509)* un = X509_STORE_CTX_get0_untrusted(ctx);
        for (int i = 0; i < sk_X509_num(un); ++i) sent.push_back(share(sk_X509_value(un, i)));
        X509_STORE* st = X509_STORE_CTX_get0_store(ctx); X509* leaf = X509_STORE_CTX_get0_cert(ctx);
        STACK_OF(X509)* chain = nullptr; std::vector<Cert> more; Cert top;
        const int e = checkKept(st, X509_STORE_CTX_get0_param(ctx), leaf, sent, more, &chain, &top);
        if (e == X509_V_OK) {
            X509_STORE_CTX_set0_verified_chain(ctx, chain); X509_STORE_CTX_set_error(ctx, X509_V_OK); ERR_clear_error();
            if (mine) { clear(); r.chain = Report::Chain::Completed; report = std::move(r); }
            return 1;
        }
        // The chain is whole and now shows what was wrong all along, for example an expired certificate.
        // Or a kept certificate is to blame: complete() looks into that.
        if (!missingIssuer(e)) {
            X509_STORE_CTX_set_error(ctx, e);
            r.chain = Report::Chain::Refused; r.verify = e; r.note = X509_verify_cert_error_string(e);
        } else { r.chain = Report::Chain::Unresolved; r.note = "not looked for"; }
        if (!mine) return ok;
        clear(); report = std::move(r);
        X509_VERIFY_PARAM* pm = X509_VERIFY_PARAM_new();
        if (!pm || X509_VERIFY_PARAM_set1(pm, X509_STORE_CTX_get0_param(ctx)) != 1) { X509_VERIFY_PARAM_free(pm); return ok; }
        X509_STORE_up_ref(st); store_ = st; param_ = pm; sent_ = std::move(sent); leaf_ = share(leaf);
        return ok;                                   // fails as before; complete() may do something about it
    }
    X509_STORE* store_ = nullptr; X509_VERIFY_PARAM* param_ = nullptr; std::vector<Cert> sent_; Cert leaf_;
    std::atomic<std::thread::id> owner_{};
};

// Only if libcurl uses the very OpenSSL that this program is linked with.
inline bool sameOpenSsl(const char* v) { return v && std::string(v) == std::string("OpenSSL/") + OpenSSL_version(OPENSSL_VERSION_STRING); }
inline bool usable() { static const bool ok = sameOpenSsl(curl_version_info(CURLVERSION_NOW)->ssl_version); return ok; }
// The connection can outlive the request (keep-alive, radio) and a server may ask for a second
// handshake much later, so the SSL_CTX keeps its own share of the Peer. p itself has to live
// until curl_easy_perform() is back.
using PeerPtr = std::shared_ptr<Peer>;
// The slot is given back at the end: OpenSSL calls the function below for every SSL_CTX of the
// process, and the plugin that holds it can be unloaded before the program.
struct Slot {
    const int i = SSL_CTX_get_ex_new_index(0, nullptr, nullptr, nullptr,
        +[](void*, void* p, CRYPTO_EX_DATA*, int, long, void*) { delete static_cast<PeerPtr*>(p); });
    ~Slot() { if (i >= 0) CRYPTO_free_ex_index(CRYPTO_EX_INDEX_SSL_CTX, i); }
};
inline int peerSlot() { static const Slot s; return s.i; }
inline void attach(CURL* h, PeerPtr& p) {
    if (!usable() || peerSlot() < 0) return;
    curl_easy_setopt(h, CURLOPT_SSL_CTX_DATA, &p);
    curl_easy_setopt(h, CURLOPT_SSL_CTX_FUNCTION, +[](CURL*, void* c, void* d) -> CURLcode {
        auto* ctx = static_cast<SSL_CTX*>(c); auto* mine = new (std::nothrow) PeerPtr(*static_cast<PeerPtr*>(d));
        if (!mine) return CURLE_OUT_OF_MEMORY;
        if (SSL_CTX_set_ex_data(ctx, peerSlot(), mine) != 1) { delete mine; return CURLE_OUT_OF_MEMORY; }
        newContext(ctx);
        SSL_CTX_set_cert_verify_callback(ctx, &Peer::verify, mine->get());
        return CURLE_OK; });
}
// The host of the last connection (after redirects). For addresses that are a number: those have no SNI.
inline std::string lastHost(CURL* h) {
    char* e = nullptr; if (curl_easy_getinfo(h, CURLINFO_EFFECTIVE_URL, &e) != CURLE_OK || !e) return {};
    CURLU* u = curl_url(); char* host = nullptr; std::string r;
    if (u && curl_url_set(u, CURLUPART_URL, e, 0) == CURLUE_OK && curl_url_get(u, CURLUPART_HOST, &host, 0) == CURLUE_OK) r = host;
    curl_free(host); curl_url_cleanup(u);
    if (r.size() > 2 && r.front() == '[') r = r.substr(1, r.size() - 2);
    return r;
}
// curl_easy_perform(), and once more for every host on the way whose chain could be completed.
// may_repeat is asked first: a POST that already reached a server must not be sent twice.
// stop ends the search as well, the result is then CURLE_ABORTED_BY_CALLBACK.
inline CURLcode perform(CURL* h, const std::function<bool()>& stop, const std::function<bool()>& may_repeat = nullptr, Report* out = nullptr) {
    PeerPtr p = std::make_shared<Peer>(); attach(h, p); p->begin();
    long ms = kTotalMs;
    CURLcode rc = curl_easy_perform(h);
    for (int i = 0; i < 3 && rc == CURLE_PEER_FAILED_VERIFICATION && p->pending(); ++i) {
        if (may_repeat && !may_repeat()) break;
        // The name libcurl asked for and checks. It can be written differently in the address.
        const std::string host = p->report.host.empty() ? lastHost(h) : p->report.host;
        if (!p->complete(host, stop, ms)) { if (stop && stop()) rc = CURLE_ABORTED_BY_CALLBACK; break; }
        const Report done = p->report;
        p->clear(); p->report = Report(); rc = curl_easy_perform(h);
        if (p->report.chain == Report::Chain::Completed) p->report = done;      // the same chain, now kept: say how many requests it took
        else log(done);
    }
    p->end();
    curl_easy_setopt(h, CURLOPT_SSL_CTX_FUNCTION, nullptr); curl_easy_setopt(h, CURLOPT_SSL_CTX_DATA, nullptr);
    if (p->report.host.empty()) p->report.host = lastHost(h);
    if (rc != CURLE_ABORTED_BY_CALLBACK) log(p->report);
    if (out) *out = p->report;
    return rc;
}
} // namespace tlschain
#endif // REMOCT_TLS_CHAIN
