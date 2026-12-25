// tls_chain_shipped_test: IssuerFetch.h as the player is built with it, without the switches of
// tls_chain_test. Nothing on this computer may be asked, whatever the address looks like.
#include "TlsChain.h"
#include <arpa/inet.h>
#include <atomic>
#include <cstdio>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#ifdef REMOCT_TLS_CHAIN_TEST
#error "this test is about the program without the switches"
#endif
int main() {
    int bad = 0; auto ok = [&](bool b, const std::string& s) { if (!b) { printf("FAIL %s\n", s.c_str()); ++bad; } };
    curl_global_init(CURL_GLOBAL_DEFAULT); const int fd = ::socket(AF_INET, SOCK_STREAM, 0); sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_ANY); ::bind(fd, (sockaddr*)&a, sizeof a); ::listen(fd, 8); socklen_t n = sizeof a; getsockname(fd, (sockaddr*)&a, &n);
    const std::string p = ":" + std::to_string(ntohs(a.sin_port)) + "/x"; std::atomic<int> seen{0}; std::thread t([&] { for (int c; (c = ::accept(fd, nullptr, nullptr)) >= 0;) { ++seen; ::close(c); } }); std::string b;
    { const int s = ::socket(AF_INET, SOCK_STREAM, 0); sockaddr_in l = a; l.sin_addr.s_addr = htonl(INADDR_LOOPBACK); ok(::connect(s, (sockaddr*)&l, sizeof l) == 0, "the listener works"); ::close(s); for (int i = 0; i < 100 && !seen; ++i) usleep(10000); ok(seen == 1, "and counts"); }
    for (const char* h : {"127.0.0.1", "localhost", "127.1", "2130706433", "0x7f000001", "0.0.0.0", "[::ffff:127.0.0.1]", "a.localhost"}) { const std::string u = std::string("http://") + h + p; ok(!tlschain::allowedUrl(u), "port of " + u); ok(!tlschain::fetch(u, 3000, nullptr, b), "fetched " + u); }
    ok(seen == 1, "somebody was asked: " + std::to_string(seen - 1)); ok(tlschain::onlyPort() == "80" && !tlschain::allowLocal(), "switches");
    ::shutdown(fd, SHUT_RDWR); ::close(fd); t.join(); printf("%s\n", bad ? "FAILED" : "PASSED"); return bad;
}
