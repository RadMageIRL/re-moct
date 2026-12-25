// IssuerFetch.h - gets the file behind an issuer address, and nothing else. Needs libcurl only.
//
// The address comes from a certificate and is input from a stranger: plain http on port 80 to a
// public address only, no redirect, no proxy, no cookies or logins, 32 KB, 5 s. The destination is
// judged on the socket, after the name was resolved, so a second answer of the DNS gains nothing.
// Where a proxy is set nothing is asked: the request would go around it, and through it the address
// could not be judged.
#pragma once
#include <curl/curl.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>

namespace tlschain {

inline constexpr size_t kMaxBytes  = 32 * 1024;
inline constexpr long   kConnectMs = 3000, kFetchMs = 5000;

// May this address be asked at all? Everything that is not plainly public is refused.
inline bool isPublic4(uint32_t a) {                  // host byte order
    auto in = [&](uint32_t net, int bits) { return (a >> (32 - bits)) == (net >> (32 - bits)); };
    return !(in(0x00000000, 8) || in(0x0A000000, 8) || in(0x64400000, 10) || in(0x7F000000, 8) || in(0xA9FE0000, 16) ||
             in(0xAC100000, 12) || in(0xC0000000, 24) || in(0xC0000200, 24) || in(0xC0586300, 24) || in(0xC0A80000, 16) ||
             in(0xC6120000, 15) || in(0xC6336400, 24) || in(0xCB007100, 24) || in(0xE0000000, 3));
}
inline bool isPublic(const sockaddr* sa) {
    if (sa->sa_family == AF_INET) return isPublic4(ntohl(reinterpret_cast<const sockaddr_in*>(sa)->sin_addr.s_addr));
    if (sa->sa_family != AF_INET6) return false;
    const uint8_t* b = reinterpret_cast<const sockaddr_in6*>(sa)->sin6_addr.s6_addr;
    static const uint8_t nat64[12] = {0, 0x64, 0xff, 0x9b};
    if (!std::memcmp(b, nat64, 12)) return isPublic4((uint32_t)b[12] << 24 | (uint32_t)b[13] << 16 | (uint32_t)b[14] << 8 | b[15]);
    if ((b[0] & 0xE0) != 0x20) return false;                                       // global unicast only
    if (b[0] == 0x20 && b[1] == 0x01 && b[2] < 0x02) return false;                 // 2001::/23, Teredo and others
    if (b[0] == 0x20 && b[1] == 0x01 && b[2] == 0x0d && b[3] == 0xb8) return false; // documentation
    if (b[0] == 0x20 && b[1] == 0x02) return false;                                // 6to4 holds an IPv4 address
    if (b[0] == 0x3f && b[1] == 0xff && b[2] < 0x10) return false;                 // documentation
    return true;
}

// The program that is shipped has no switch for any of this. A test server lives on 127.0.0.1 and
// not on port 80, so tls_chain_test is built with REMOCT_TLS_CHAIN_TEST.
#ifdef REMOCT_TLS_CHAIN_TEST
struct TestHooks { bool allow_local = false; std::string port = "80"; long url_failed_ms = 60 * 1000, cert_failed_ms = 10 * 60 * 1000; std::function<void(void* ssl_ctx)> ctx; };
inline TestHooks& hooks() { static TestHooks h; return h; }
inline bool        allowLocal() { return hooks().allow_local; }
inline std::string onlyPort()   { return hooks().port; }
inline void        newContext(void* ssl_ctx) { if (hooks().ctx) hooks().ctx(ssl_ctx); }
#else
inline bool        allowLocal() { return false; }
inline std::string onlyPort()   { return "80"; }
inline void        newContext(void*) {}
#endif

// What libcurl looks at for the station itself.
inline bool proxySet() {
    for (const char* n : {"http_proxy", "https_proxy", "HTTPS_PROXY", "all_proxy", "ALL_PROXY"}) if (const char* v = std::getenv(n); v && *v) return true;
    return false;
}

inline bool allowedUrl(const std::string& url) {
    if (url.empty() || url.size() > 1024) return false;
    CURLU* u = curl_url(); if (!u) return false;
    char *scheme = nullptr, *user = nullptr, *pass = nullptr, *port = nullptr, *host = nullptr;
    bool ok = curl_url_set(u, CURLUPART_URL, url.c_str(), 0) == CURLUE_OK &&
              curl_url_get(u, CURLUPART_SCHEME, &scheme, 0) == CURLUE_OK && std::string(scheme) == "http" &&
              curl_url_get(u, CURLUPART_HOST, &host, 0) == CURLUE_OK && *host &&
              curl_url_get(u, CURLUPART_PORT, &port, CURLU_DEFAULT_PORT) == CURLUE_OK && onlyPort() == port &&
              curl_url_get(u, CURLUPART_USER, &user, 0) != CURLUE_OK && curl_url_get(u, CURLUPART_PASSWORD, &pass, 0) != CURLUE_OK;
    for (char* p : {scheme, user, pass, port, host}) curl_free(p);
    curl_url_cleanup(u);
    return ok;
}

struct Fetch { std::string body; const std::function<bool()>* stop; };
inline bool fetch(const std::string& url, long ms, const std::function<bool()>& stop, std::string& out) {
    if (ms <= 0) return false;                                    // for libcurl 0 means no limit
    CURL* h = curl_easy_init(); if (!h) return false;
    Fetch f{{}, &stop};
    curl_easy_setopt(h, CURLOPT_URL, url.c_str());
    curl_easy_setopt(h, CURLOPT_PROTOCOLS_STR, "http");
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(h, CURLOPT_PROXY, "");                       // see above
    curl_easy_setopt(h, CURLOPT_NETRC, (long)CURL_NETRC_IGNORED);
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_QUICK_EXIT, 1L);                  // no waiting for a DNS that hangs, or no limit holds
    curl_easy_setopt(h, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT_MS, std::min(kConnectMs, ms));
    curl_easy_setopt(h, CURLOPT_TIMEOUT_MS, std::min(kFetchMs, ms));
    curl_easy_setopt(h, CURLOPT_MAXFILESIZE, (long)kMaxBytes);
    // Asked with the address that will really be used, so a name that changes its mind gains nothing.
    curl_easy_setopt(h, CURLOPT_OPENSOCKETFUNCTION, +[](void*, curlsocktype, curl_sockaddr* a) -> curl_socket_t {
        if (!allowLocal() && !isPublic(&a->addr)) return CURL_SOCKET_BAD;
        return socket(a->family, a->socktype | SOCK_CLOEXEC, a->protocol); });
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, +[](char* p, size_t s, size_t n, void* d) -> size_t {
        auto& b = static_cast<Fetch*>(d)->body; if (b.size() + s * n > kMaxBytes) return 0;
        try { b.append(p, s * n); } catch (...) { return 0; }
        return s * n; });
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &f);
    curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, +[](void* d, curl_off_t, curl_off_t, curl_off_t, curl_off_t) -> int {
        const auto& s = *static_cast<Fetch*>(d)->stop; return s && s() ? 1 : 0; });
    curl_easy_setopt(h, CURLOPT_XFERINFODATA, &f);
    const bool ok = curl_easy_perform(h) == CURLE_OK;
    curl_easy_cleanup(h);
    out = std::move(f.body);
    return ok && !out.empty();
}

} // namespace tlschain
