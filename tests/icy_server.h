// icy_server.h: a scripted radio server on a local port. Each connection plays the next
// entry of the script; the last one repeats.
#pragma once
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using SockT = SOCKET; static void closeSock(SockT s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <csignal>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
using SockT = int; static void closeSock(SockT s) { ::shutdown(s, SHUT_RDWR); ::close(s); }
#endif
#include "PortUtil.h"
#include <algorithm>
#include <atomic>
#include <mutex>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>
using Bytes = std::vector<uint8_t>;
struct Conn {
    std::string type = "audio/mpeg"; Bytes audio;            // audio repeats for ever ...
    size_t skip = 0, total = 0;                              // ... or ends after total bytes
    Bytes then;                                              // and this follows, for ever, on the same connection
    int metaint = 0; std::string title, headers, status = "HTTP/1.0 200 OK";
    bool drop = false;                                       // close before the answer
    size_t chunk = 2048;                                     // bytes per step of 5 ms or a little more
    int step_ms = 5;                                         // the pause between two steps
    bool hold = false;                                       // audio and then once, then nothing, but the connection stays
};
struct Server {                                             // one connection at a time is all a player makes
    std::vector<Conn> script; std::atomic<int> connections{0}; bool redirect = false;
    std::string go = "/live"; std::mutex am; std::vector<std::string> asked;   // where /go leads, and every request line
    std::vector<std::string> lines() { std::lock_guard<std::mutex> l(am); return asked; }
    SockT ls{}; int port = 0; std::atomic<bool> quit{false}; std::thread th;
    Server() {
        ls = ::socket(AF_INET, SOCK_STREAM, 0); sockaddr_in a{}; a.sin_family = AF_INET; inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
        ::bind(ls, (sockaddr*)&a, sizeof a); ::listen(ls, 4); socklen_t n = sizeof a; getsockname(ls, (sockaddr*)&a, &n); port = ntohs(a.sin_port);
    }
    void start() { th = std::thread([this] { run(); }); }
    ~Server() { quit = true; closeSock(ls); if (th.joinable()) th.join(); }
    std::string url(const char* path) const { return "http://127.0.0.1:" + std::to_string(port) + path; }
    static bool put(SockT c, const void* p, size_t n) {
        const char* q = (const char*)p;
        while (n) { const int k = (int)::send(c, q, (int)n,
#ifdef _WIN32
            0
#else
            MSG_NOSIGNAL
#endif
            ); if (k <= 0) return false; q += k; n -= (size_t)k; }
        return true;
    }
    static bool gone(SockT c) {                              // the player hung up
        fd_set r; FD_ZERO(&r); FD_SET(c, &r); timeval t{0, 0}; char b;
        return ::select((int)c + 1, &r, nullptr, nullptr, &t) > 0 && ::recv(c, &b, 1, 0) <= 0;
    }
    void run() {
        while (!quit) {
            SockT c = ::accept(ls, nullptr, nullptr); if (quit || (long long)c < 0) break;
            std::string q; char b[1024]; int n;
            while (q.find("\r\n\r\n") == std::string::npos && (n = (int)::recv(c, b, sizeof b, 0)) > 0) q.append(b, (size_t)n);
            { std::lock_guard<std::mutex> l(am); asked.push_back(q.substr(0, q.find('\r'))); }
            if (redirect && q.rfind("GET /go", 0) == 0) { const std::string r = "HTTP/1.0 302 Found\r\nLocation: " + go + "\r\n\r\n"; put(c, r.data(), r.size()); closeSock(c); continue; }
            const Conn& s = script[std::min<size_t>((size_t)connections++, script.size() - 1)];
            if (s.drop) { closeSock(c); continue; }
            const std::string h = s.status + "\r\n" + (s.type.empty() ? "" : "Content-Type: " + s.type + "\r\n") + s.headers + (s.metaint ? "icy-metaint: " + std::to_string(s.metaint) + "\r\n" : "") + "\r\n";
            bool ok = put(c, h.data(), h.size()), told = false; size_t at = s.skip, sent = 0, next = 0;
            while (ok && !quit) {
                Bytes x; for (const size_t want = s.metaint ? (size_t)s.metaint : s.chunk; x.size() < want;) {
                    if (s.total == 0 || sent < s.total) { if (s.audio.empty()) break; x.push_back(s.audio[at]); at = (at + 1) % s.audio.size(); ++sent; }
                    else if (!s.then.empty() && !(s.hold && next + 1 == s.then.size())) { x.push_back(s.then[next]); next = (next + 1) % s.then.size(); }
                    else break; }
                if (x.empty()) { while (s.hold && !quit && !gone(c)) port::sleepMs(10); break; }
                ok = put(c, x.data(), x.size());
                if (ok && s.metaint && x.size() == (size_t)s.metaint) { std::string m = told ? "" : "StreamTitle='" + s.title + "';"; told = true; m.append((16 - m.size() % 16) % 16, '\0'); const uint8_t l = (uint8_t)(m.size() / 16); ok = put(c, &l, 1) && put(c, m.data(), m.size()); }
                port::sleepMs((uint32_t)s.step_ms);
            }
            closeSock(c);
        }
    }
};
// A silent but valid MPEG-1 layer III frame, 128 kbps at 44.1 kHz.
static Bytes mp3() { Bytes b; for (int i = 0; i < 80; ++i) { Bytes f(417, 0); f[0] = 0xFF; f[1] = 0xFB; f[2] = 0x90; b.insert(b.end(), f.begin(), f.end()); } return b; }
