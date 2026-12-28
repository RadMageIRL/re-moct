// stream_start_test: from choosing a station to the first sound. The real engine, and a station
// on this machine that sends exactly the bytes the test gives it: what has arrived must be enough
// to begin, a silent station holds nobody up, and nothing that can wait is waited for.
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#include "StreamSource.h"
#include "private_temp.h"
#include "icy_server.h"
#include "audio_fixtures.h"
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
static int g_fail = 0; static std::string g_case;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %d  %s  [%s]\n", __LINE__, #c, g_case.c_str()); } } while (0)
static bool until(const std::function<bool()>& f, int ms = 10000) { const uint32_t t = port::tickMs(); while (port::tickMs() - t < (uint32_t)ms) { if (f()) return true; port::sleepMs(5); } return f(); }

// One connection after the other; the answer and every byte come from the test.
struct Hand {
    SockT ls{}; std::atomic<long long> c{ -1 }; int port = 0; std::atomic<int> accepted{ 0 }; std::atomic<bool> quit{ false }; std::string head; std::thread th;
    explicit Hand(std::string h) : head(std::move(h)) {
        ls = ::socket(AF_INET, SOCK_STREAM, 0); sockaddr_in a{}; a.sin_family = AF_INET; inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
        ::bind(ls, (sockaddr*)&a, sizeof a); ::listen(ls, 4); socklen_t n = sizeof a; getsockname(ls, (sockaddr*)&a, &n); port = ntohs(a.sin_port);
        th = std::thread([this] { while (!quit) { SockT s = ::accept(ls, nullptr, nullptr); if (quit || (long long)s < 0) break; ++accepted;
            std::string q; char b[1024]; int k; while (q.find("\r\n\r\n") == std::string::npos && (k = (int)::recv(s, b, sizeof b, 0)) > 0) q.append(b, (size_t)k);
            if (!head.empty()) Server::put(s, head.data(), head.size());
            const long long old = c.exchange((long long)s); if (old >= 0) closeSock((SockT)old); } });
    }
    ~Hand() { quit = true; closeSock(ls); if (th.joinable()) th.join(); if (c >= 0) closeSock((SockT)c.load()); }
    std::string url() const { return "http://127.0.0.1:" + std::to_string(port) + "/live"; }
    bool send(const Bytes& b) { return until([&] { return c >= 0; }) && Server::put((SockT)c.load(), b.data(), b.size()); }
};
static Bytes titled(const Bytes& a, size_t every) {             // as Shoutcast does it: a title block after every so many bytes
    Bytes o; for (size_t i = 0; i < a.size(); i += every) { const size_t n = std::min(every, a.size() - i); o.insert(o.end(), a.begin() + (std::ptrdiff_t)i, a.begin() + (std::ptrdiff_t)(i + n)); if (n == every) o.push_back(0); }
    return o;
}
static Bytes part(const Bytes& a, double from, double to, double secs) { auto at = [&](double t) { return a.begin() + (std::ptrdiff_t)(t / secs * (double)a.size()); }; return Bytes(at(from), at(to)); }

// The title service of iHeart, and a station of two segments. Titles need as long as the test says.
struct Heart final : core::IHttp {
    std::mutex m; std::vector<std::string> asked; Bytes seg; int slow_ms = 0;
    core::HttpResponse fetch(const core::HttpRequest& q) override {
        const bool api = q.url.find("api.iheart.com") != std::string::npos;
        { std::lock_guard<std::mutex> l(m); asked.push_back(api ? "titles" : q.url.substr(q.url.rfind('/') + 1)); }
        core::HttpResponse r; r.ok = true; r.status = 200; r.final_url = q.url;
        if (api) { port::sleepMs((uint32_t)slow_ms); r.body = "{\"hits\":[{\"name\":\"Test Station\"}],\"data\":[]}"; }
        else if (q.url.find("seg") != std::string::npos) r.body.assign(seg.begin(), seg.end());
        else { r.body = "#EXTM3U\n#EXT-X-TARGETDURATION:10\n#EXT-X-MEDIA-SEQUENCE:7\n"; for (int i = 7; i < 11; ++i) r.body += "#EXTINF:10,title=\"Title\",artist=\"Artist\",url=\"song_spot=\\\"M\\\"\"\nseg" + std::to_string(i) + ".aac\n"; }
        return r;
    }
    int count(const std::string& w) { std::lock_guard<std::mutex> l(m); return (int)std::count(asked.begin(), asked.end(), w); }
};

int main() {
    PrivateTemp tmp; std::setvbuf(stdout, nullptr, _IONBF, 0);
#ifdef _WIN32
    WSADATA wsa; WSAStartup(MAKEWORD(2, 2), &wsa);
#else
    signal(SIGPIPE, SIG_IGN);
#endif
    const Bytes m32 = fx::mp3(fx::sine(20, 22050, 2, 440), 22050, 2, 32), m128 = fx::mp3(fx::sine(20, 44100, 2, 440), 44100, 2, 128);

    // ── Three seconds have arrived, so it plays. The decoder kept up to four of them to itself ──
    struct One { const char* name; const Bytes* a; int every; };
    for (const One& o : { One{"MP3 32", &m32, 0}, One{"MP3 32 with titles", &m32, 8192}, One{"MP3 128", &m128, 0}, One{"MP3 128 with titles", &m128, 16000} }) {
        g_case = o.name; Hand v("HTTP/1.0 200 OK\r\nContent-Type: audio/mpeg\r\n" + (o.every ? "icy-metaint: " + std::to_string(o.every) + "\r\n\r\n" : std::string("\r\n"))); StreamSource s(core::http());
        std::thread t([&] { v.send(o.every ? titled(part(*o.a, 0, 3.4, 20), (size_t)o.every) : part(*o.a, 0, 3.4, 20)); }); CHECK(s.open(v.url())); t.join();
        CHECK(until([&] { return s.isPrebuffered(); }, 4000));
        // All of it is heard, and nothing twice: 3.4 s of a tone without a step in it. Read four times as
        // fast as it sounds, not faster: a slow machine is still decoding the last of it.
        std::vector<float> h; float x[512]; const uint32_t t0 = port::tickMs(); while (s.isPrebuffered() && port::tickMs() - t0 < 3000) { if (h.size() / 2 * 1000 / 44100 > (port::tickMs() - t0) * 4 + 50) { port::sleepMs(1); continue; } s.readFrames(x, 256); h.insert(h.end(), x, x + 512); }
        const double secs = (double)h.size() / 2 / 44100; if (secs <= 3.2 || secs >= 3.5) { ++g_fail; std::printf("FAIL %.3f s heard of 3.4  [%s]\n", secs, o.name); } if (secs > 3) CHECK(std::fabs(fx::pitch(h.data() + 44100, 88200, 2, 44100) - 440) < 1);
        // ── After an interruption more than three seconds are wanted, and with a new station three again ──
        CHECK(v.send(o.every ? Bytes{} : part(*o.a, 3.4, 7.2, 20))); if (!o.every) { port::sleepMs(700); CHECK(!s.isPrebuffered()); CHECK(v.send(part(*o.a, 7.2, 8.4, 20))); CHECK(until([&] { return s.isPrebuffered(); }, 4000)); }
        const uint32_t c0 = port::tickMs(); s.close(); CHECK(port::tickMs() - c0 < 1500);       // the station is silent now
    }

    // ── A station that takes the connection and says nothing ──
    { g_case = "given up"; Hand v(""), good("HTTP/1.0 200 OK\r\nContent-Type: audio/mpeg\r\n\r\n"); StreamSource s(core::http()); std::atomic<int> r{ -1 };
      std::thread t([&] { r = s.open(v.url()); }); CHECK(until([&] { return v.accepted == 1; })); port::sleepMs(100); CHECK(r == -1);
      const uint32_t c0 = port::tickMs(); s.cancelOpen(true); t.join(); CHECK(r == 0 && port::tickMs() - c0 < 1500);
      CHECK(!s.open(good.url()) && good.accepted == 0);                                          // it holds until it is taken back
      s.cancelOpen(false); std::thread u([&] { good.send(part(m128, 0, 3.4, 20)); }); CHECK(s.open(good.url())); u.join(); CHECK(until([&] { return s.isPrebuffered(); }, 4000)); s.close(); }

    // ── The titles of iHeart come from other servers, and the start does not wait for them ──
    { g_case = "iHeart"; Heart w; w.seg = fx::mp3(fx::sine(10, 44100, 2, 440), 44100, 2, 128); w.slow_ms = 600;
      StreamSource s(w); const uint32_t t0 = port::tickMs(); const bool on = s.open("https://stream.revma.ihrhls.com/zc99/hls.m3u8"); CHECK(on); CHECK(w.count("titles") == 0 || port::tickMs() - t0 > 600);
      CHECK(w.asked.size() >= 1 && w.asked[0] != "titles"); if (on) { CHECK(until([&] { return w.count("titles") > 0; })); std::lock_guard<std::mutex> l(w.m);
          const auto a = std::find(w.asked.begin(), w.asked.end(), "titles"), b = std::find_if(w.asked.begin(), w.asked.end(), [](const std::string& x) { return x.rfind("seg", 0) == 0; }); CHECK(b < a); }
      s.close(); }

    if (g_fail) { std::printf("stream_start_test: %d FAILURE(S)\n", g_fail); return 1; }
    std::printf("stream_start_test: ALL PASS\n"); return 0;
}
