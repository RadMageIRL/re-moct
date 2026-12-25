// icy_codec_test: the player finds the codec in the stream, not in its address. A
// real local server, the real transport of the platform and the real pipeline.
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#include "StreamSource.h"
#include "core/remoct_plugin.h"
#include "hls_fixture.h"
#include "private_temp.h"
#include "icy_server.h"
#include <cstdio>
static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s  [%s]\n", __FILE__, __LINE__, #c, g_case); } } while (0)
static const char* g_case = "";
static std::vector<float> pull(StreamSource& s, int frames) { std::vector<float> v((size_t)frames * 2); for (int i = 0; i < frames; i += 512) { s.readFrames(v.data() + i * 2, (uint32_t)std::min(512, frames - i)); port::sleepMs(1); } return v; }
int main() {
    PrivateTemp tmp;
#ifdef _WIN32
    WSADATA w; WSAStartup(MAKEWORD(2, 2), &w);
#else
    signal(SIGPIPE, SIG_IGN);
#endif
    const Bytes aac = encodeAdtsSine(4.0, 440.0, 0.5), mpg = mp3();
    struct Case { const char* name; const char* path; const char* type; const Bytes* audio; size_t skip; int metaint; bool redirect; int codec; };
    const Case cases[] = {
        {"AAC, no hint in the address", "/live", "audio/aac",  &aac, 0,    0,    false, 2},
        {"AAC, joined mid-frame",       "/live", "audio/aacp", &aac, 1000, 0,    false, 2},
        {"AAC with ICY titles",         "/live", "audio/aacp", &aac, 0,    700,  false, 2},
        {"AAC without a type",          "/live", "",           &aac, 500,  0,    false, 2},
        {"AAC declared as MP3",         "/live", "audio/mpeg", &aac, 500,  0,    false, 2},
        {"AAC behind a redirect",       "/go",   "audio/aac",  &aac, 0,    0,    true,  2},
        {"AAC, .aac address",           "/x.aac","audio/aac",  &aac, 0,    0,    false, 2},
        {"MP3, no hint",                "/live", "audio/mpeg", &mpg, 0,    0,    false, 1},
        {"MP3, joined mid-frame",       "/live", "",           &mpg, 200,  0,    false, 1},
        {"MP3, \"aac\" in the address", "/isaacs-mount", "audio/mpeg", &mpg, 0, 0, false, 1},
        {"MP3 declared as AAC",         "/live", "audio/aacp", &mpg, 300,  0,    false, 1},
    };
    for (const Case& c : cases) {
        g_case = c.name; Server s; Conn k; k.type = c.type; k.audio = *c.audio; k.skip = c.skip; k.metaint = c.metaint; k.title = "First Artist - First Title"; s.script = {k}; s.redirect = c.redirect; s.start();
        StreamSource p(core::http()); CHECK(p.open(s.url(c.path))); CHECK(p.encodedCaps() == c.codec);
        CHECK(waitFor(8000, [&] { return p.isPrebuffered(); }));
        if (c.codec == 2) { const auto v = pull(p, 44100); CHECK(rmsOf(v) > 0.15);
            int up = 0; for (size_t i = 22050; i + 2 < v.size(); i += 2) up += v[i] <= 0 && v[i + 2] > 0; const double hz = up / ((v.size() - 22050) / 2 / 44100.0); CHECK(hz > 425 && hz < 455); }   // nothing lost or repeated
        { const auto i = p.streamInfo(); CHECK(i.codec == (c.codec == 2 ? REMOCT_FORMAT_AAC : REMOCT_FORMAT_MP3)); CHECK(i.rate == 44100 && i.channels == 2); CHECK(i.protocol == (c.metaint ? REMOCT_PROTO_ICY : REMOCT_PROTO_HTTP)); }
        if (c.metaint) CHECK(waitFor(5000, [&] { return p.nowPlaying() == "First Artist - First Title"; }));   // the bytes read ahead keep the titles in place
        p.close(); CHECK(p.streamInfo().codec == 0 && p.streamInfo().protocol == 0);
    }
    g_case = "packed MP3 in HLS";
    { FakeHls h; h.seg_audio = mpg; StreamSource p(h); CHECK(p.open(FakeHls::MASTER)); CHECK(p.encodedCaps() == 1); CHECK(waitFor(8000, [&] { return p.isPrebuffered(); })); }
    g_case = "iHeart HLS, then AAC by ICY on the same player";
    { struct Both final : core::IHttp { FakeHls in; core::HttpResponse fetch(const core::HttpRequest& q) override { core::HttpRequest r = q; if (q.url.find("ihrhls") != std::string::npos) r.url = FakeHls::MASTER; return in.fetch(r); } } h;
      h.in.seg_audio = aac; Server s; Conn k; k.type = "audio/aac"; k.audio = aac; s.script = {k}; s.start(); StreamSource p(h);
      CHECK(p.open("https://stream.revma.ihrhls.com/zc999999991/hls.m3u8")); CHECK(p.encodedCaps() == 2); CHECK(p.open(s.url("/live"))); CHECK(p.encodedCaps() == 2); CHECK(waitFor(8000, [&] { return p.isPrebuffered(); })); }
    g_case = "a plain iHeart address opens the HLS one";
    for (const char* u : {"https://stream.revma.ihrhls.com/zc999999991", "https://stream.revma.ihrhls.com/zc999999991/", "http://stream.revma.ihrhls.com/zc999999991?x=1", "https://stream.revma.ihrhls.com/zc999999991/hls.m3u8"}) {
        struct Seen final : core::IHttp { FakeHls in; std::string first; std::mutex m; core::HttpResponse fetch(const core::HttpRequest& q) override { core::HttpRequest r = q; if (q.url.find("stream.revma") != std::string::npos) { std::lock_guard<std::mutex> l(m); if (first.empty()) first = q.url; r.url = FakeHls::MASTER; } return in.fetch(r); } } h;
        h.in.seg_audio = aac; StreamSource p(h); CHECK(p.open(u)); CHECK(h.first.ends_with("ihrhls.com/zc999999991/hls.m3u8")); CHECK(waitFor(8000, [&] { return p.isPrebuffered(); })); }
    g_case = "the copy tee gets the first bytes, once";
    { Server s; Conn k; k.type = "audio/aac"; k.audio = aac; s.script = {k}; s.start(); StreamSource p(core::http()); p.setEncodedCapture(true); CHECK(p.open(s.url("/live")));
      Bytes got; uint8_t x[4096]; int32_t c = 0, d = 0; for (int i = 0; i < 400 && got.size() < 20000; ++i) { const uint32_t n = p.readEncoded(x, sizeof x, &c, &d); got.insert(got.end(), x, x + n); port::sleepMs(5); }
      CHECK(got.size() >= 20000 && c == 2); CHECK(got.size() >= 20000 && std::equal(got.begin(), got.begin() + 20000, aac.begin())); }
    g_case = "the copy tee gets them once when the decoder starts again";
    { std::vector<uint8_t> b(aac.begin(), aac.end()); const size_t whole = b.size(); b.insert(b.end(), aac.begin(), aac.end()); size_t bad = 0; framesync::FrameInfo f; uint32_t r = 1;   // right headers, and nothing a decoder can use behind them
      for (size_t at = whole; at + 7 < b.size() && bad < 200000 && framesync::adtsParse(b.data() + at, b.size() - at, f); at += f.frame_len) { for (size_t i = 7; i < f.frame_len && at + i < b.size(); ++i) b[at + i] = (uint8_t)((r = r * 1103515245u + 12345u) >> 16); bad += f.frame_len; }
      b.insert(b.end(), aac.begin(), aac.end()); Server s; Conn k; k.type = "audio/aac"; k.audio = b; k.total = b.size(); k.hold = true; s.script = {k}; s.start(); StreamSource p(core::http()); p.setEncodedCapture(true); CHECK(p.open(s.url("/live")));
      std::vector<uint8_t> got; uint8_t x[4096]; float pcm[2048]; int32_t c = 0, d = 0; uint32_t last = port::tickMs(); while (port::tickMs() - last < 2500 && got.size() <= b.size()) { p.readFrames(pcm, 1024); const uint32_t n = p.readEncoded(x, sizeof x, &c, &d); if (n) last = port::tickMs(); got.insert(got.end(), x, x + n); port::sleepMs(2); }
      std::printf("  sent %zu, tee %zu\n", b.size(), got.size()); CHECK(got.size() > b.size() - 20000 && got.size() <= b.size() && std::equal(got.begin(), got.end(), b.begin())); }
    std::printf(g_fail ? "icy_codec_test: %d FAILURE(S)\n" : "icy_codec_test: ALL PASS\n", g_fail); return g_fail != 0;
}
