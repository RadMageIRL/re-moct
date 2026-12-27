// icy_recovery_test: a stream that is not what it says, that changes, that breaks, or that
// is no audio at all. It plays with the right decoder or ends with a reason, in bounded time.
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#include "StreamSource.h"
#include "core/remoct_plugin.h"
#include "hls_fixture.h"
#include "private_temp.h"
#include "icy_server.h"
#include "ts_mux.h"
#include <cstdio>
#include <random>
static int g_fail = 0; static const char* g_case = "";
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %d  %s  [%s] error=\"%s\"\n", __LINE__, #c, g_case, g_p ? g_p->lastError().c_str() : ""); } } while (0)
static StreamSource* g_p = nullptr;
static Bytes mp3(int b2, int b3, size_t len, int frames = 80) { Bytes b; for (int i = 0; i < frames; ++i) { Bytes f(len, 0); f[0] = 0xFF; f[1] = 0xFB; f[2] = (uint8_t)b2; f[3] = (uint8_t)b3; b.insert(b.end(), f.begin(), f.end()); } return b; }
static Conn conn(std::string type, Bytes a, size_t total = 0, Bytes then = {}) { Conn c; c.type = std::move(type); c.audio = std::move(a); c.total = total; c.then = std::move(then); return c; }
struct Player {                                                    // a listener: takes the audio while the test looks on
    StreamSource s; std::atomic<bool> quit{false}; std::thread th; std::atomic<float> level{0};
    explicit Player(core::IHttp& h) : s(h) { g_p = &s; th = std::thread([this] { std::vector<float> v(1024 * 2); while (!quit) { s.readFrames(v.data(), 1024); level = (float)rmsOf(v); port::sleepMs(3); } }); }
    ~Player() { quit = true; th.join(); s.close(); g_p = nullptr; }
    bool plays(int format, int ms = 15000) { return waitFor(ms, [&] { return s.isPrebuffered() && s.streamInfo().codec == format; }); }
    bool sounds(int ms = 15000) { return waitFor(ms, [&] { return level > 0.15f; }); }
};
int main(int argc, char** argv) {
    PrivateTemp tmp;
#ifdef _WIN32
    WSADATA w; WSAStartup(MAKEWORD(2, 2), &w);
#else
    signal(SIGPIPE, SIG_IGN);
#endif
    const std::string only = argc > 1 ? argv[1] : "";
    auto on = [&](const char* n) { g_case = n; const bool y = only.empty() || std::string(n).find(only) != std::string::npos; if (y) std::printf("  %s\n", n); std::fflush(stdout); return y; };
    const Bytes aac = encodeAdtsSine(4.0, 440.0, 0.5), mpg = mp3(0x90, 0, 417), m48 = mp3(0x94, 0, 384), mono = mp3(0x90, 0xC0, 417);
    std::mt19937 rng(3); Bytes junk(200000); for (auto& x : junk) x = (uint8_t)(rng() % 255);     // no 0xFF, so no header by chance

    // ── The format changes ──
    if (on("change: AAC becomes MP3 on one connection")) { Server v; v.script = {conn("audio/aac", aac, 120000, mpg)}; v.start(); Player p(core::http()); CHECK(p.s.open(v.url("/x.aac"))); CHECK(p.plays(REMOCT_FORMAT_AAC)); CHECK(p.sounds()); CHECK(p.plays(REMOCT_FORMAT_MP3)); CHECK(p.s.encodedCaps() == 1); CHECK(v.connections == 1); CHECK(p.s.lastError().empty()); }
    if (on("change: MP3 becomes AAC on one connection")) { Server v; v.script = {conn("audio/mpeg", mpg, 120000, aac)}; v.start(); Player p(core::http()); CHECK(p.s.open(v.url("/live"))); CHECK(p.plays(REMOCT_FORMAT_MP3)); CHECK(p.plays(REMOCT_FORMAT_AAC)); CHECK(p.sounds()); CHECK(p.s.encodedCaps() == 2); CHECK(v.connections == 1); }
    if (on("change: MP3 goes from 44.1 to 48 kHz")) { Server v; v.script = {conn("audio/mpeg", mpg, 120000, m48)}; v.start(); Player p(core::http()); CHECK(p.s.open(v.url("/live"))); CHECK(p.plays(REMOCT_FORMAT_MP3)); CHECK(p.s.streamInfo().rate == 44100); CHECK(waitFor(15000, [&] { return p.s.streamInfo().rate == 48000; })); CHECK(p.plays(REMOCT_FORMAT_MP3)); CHECK(v.connections == 1); }
    if (on("change: MP3 goes from stereo to mono")) { Server v; v.script = {conn("audio/mpeg", mpg, 120000, mono)}; v.start(); Player p(core::http()); CHECK(p.s.open(v.url("/live"))); CHECK(waitFor(15000, [&] { return p.s.streamInfo().channels == 1; })); CHECK(p.plays(REMOCT_FORMAT_MP3)); }
    if (on("change: HLS segments go from AAC to MP3")) { FakeHls h; h.seg_audio = aac; Player p(h); CHECK(p.s.open(FakeHls::MASTER)); CHECK(p.plays(REMOCT_FORMAT_AAC)); { std::lock_guard<std::mutex> l(h.mtx); h.seg_audio = mpg; h.window_top += 3; }
        CHECK(waitFor(20000, [&] { std::lock_guard<std::mutex> l(h.mtx); ++h.window_top; return p.s.streamInfo().codec == REMOCT_FORMAT_MP3; })); }
    // ── Reconnects ──
    if (on("reconnect: AAC comes back as MP3 that says AAC")) { Server v; v.script = {conn("audio/aac", aac, 160000), conn("audio/aac", mpg)}; v.start(); Player p(core::http()); CHECK(p.s.open(v.url("/x.aac"))); CHECK(p.plays(REMOCT_FORMAT_AAC)); CHECK(p.plays(REMOCT_FORMAT_MP3)); CHECK(v.connections == 2); }
    if (on("reconnect: MP3 comes back as AAC that says MP3")) { Server v; v.script = {conn("audio/mpeg", mpg, 160000), conn("audio/mpeg", aac)}; v.start(); Player p(core::http()); CHECK(p.s.open(v.url("/live"))); CHECK(p.plays(REMOCT_FORMAT_MP3)); CHECK(p.plays(REMOCT_FORMAT_AAC)); CHECK(p.sounds()); }
    if (on("reconnect: MP3, and the server is away for a while")) { Conn away; away.drop = true; Server v; v.script = {conn("audio/mpeg", mpg, 160000), away, away, conn("audio/mpeg", mpg)}; v.start(); Player p(core::http()); CHECK(p.s.open(v.url("/live"))); CHECK(p.plays(REMOCT_FORMAT_MP3)); CHECK(waitFor(20000, [&] { return v.connections >= 4; })); CHECK(p.plays(REMOCT_FORMAT_MP3)); CHECK(p.s.lastError().empty()); }
    if (on("reconnect: an error page in between does not end it")) { Conn e = conn("text/html", Bytes(400, ' '), 400); const std::string t = "<html>restarting</html>"; std::copy(t.begin(), t.end(), e.audio.begin()); Conn busy = e; busy.status = "HTTP/1.0 503 Busy"; Server v; v.script = {conn("audio/aac", aac, 160000), e, busy, conn("audio/aac", aac)}; v.start(); Player p(core::http()); CHECK(p.s.open(v.url("/live"))); CHECK(p.plays(REMOCT_FORMAT_AAC)); CHECK(waitFor(20000, [&] { return v.connections >= 4; })); CHECK(p.plays(REMOCT_FORMAT_AAC)); CHECK(p.s.lastError().empty()); }
    if (on("noise in the middle, then the same format again")) { Bytes mix(junk.begin(), junk.begin() + 90000); const size_t n = mix.size(); for (int i = 0; i < 12; ++i) mix.insert(mix.end(), aac.begin(), aac.end()); (void)n; Server v; v.script = {conn("audio/aac", aac, 60000, mix)}; v.start(); Player p(core::http()); CHECK(p.s.open(v.url("/live"))); CHECK(p.sounds()); port::sleepMs(4000); CHECK(p.sounds()); CHECK(p.plays(REMOCT_FORMAT_AAC)); CHECK(v.connections == 1); }
    // The station sends too little for the decoder recovery to step in, so the detection has to be right by itself.
    auto held = [](std::string type, const Bytes& a, size_t n) { Conn c = conn(std::move(type), a, n); c.hold = true; return c; };
    if (on("reconnect: MP3 at once, not after a wait")) { Server v; v.script = {conn("audio/aac", aac, 160000), held("audio/aac", mpg, 60000)}; v.start(); Player p(core::http()); CHECK(p.s.open(v.url("/x.aac"))); CHECK(p.plays(REMOCT_FORMAT_AAC)); CHECK(waitFor(15000, [&] { return v.connections == 2; })); CHECK(waitFor(5000, [&] { return p.s.streamInfo().codec == REMOCT_FORMAT_MP3; })); }
    if (on("reconnect: AAC at once, not after a wait")) { Server v; v.script = {conn("audio/mpeg", mpg, 160000), held("audio/mpeg", aac, 20000)}; v.start(); Player p(core::http()); CHECK(p.s.open(v.url("/live"))); CHECK(p.plays(REMOCT_FORMAT_MP3)); CHECK(waitFor(15000, [&] { return v.connections == 2; })); CHECK(waitFor(5000, [&] { return p.s.streamInfo().codec == REMOCT_FORMAT_AAC; })); }
    if (on("reconnect: comes back as something unsupported")) { const std::string o = "OggS" + std::string(3000, '\1'); Server v; v.script = {conn("audio/aac", Bytes(1, 0), 1), conn("audio/aac", Bytes(o.begin(), o.end()), o.size())}; v.start(); Player p(core::http()); p.s.open(v.url("/live")); CHECK(waitFor(12000, [&] { return p.s.lastError() == "Ogg streams without Vorbis, Opus or FLAC are not supported"; })); }
    if (on("start: noise, so the declared type picks the decoder")) { Server v; v.script = {held("audio/aac", junk, 20000)}; v.start(); StreamSource s(core::http()); CHECK(s.open(v.url("/live"))); CHECK(s.encodedCaps() == 2); }
    // What the recorder gets: the bytes of one format, and how long they play.
    struct Took { Bytes b; double secs; }; auto take = [](StreamSource& s, int codec, int ms) { Took k; float x[2048]; uint8_t e[8192]; int32_t c = 0, d = 0; for (const uint32_t t = port::tickMs(); port::tickMs() - t < (uint32_t)ms; port::sleepMs(1)) { for (uint32_t got = 0; got < 4096; got += 1024) if (s.positionSec() < (port::tickMs() - t) / 250) s.readFrames(x, 1024); while (const uint32_t n = s.readEncoded(e, sizeof e, &c, &d)) if (c == codec) k.b.insert(k.b.end(), e, e + n); } k.secs = s.positionSec(); return k; };
    if (on("start: noise, and what the wrong decoder read is not lost")) { Bytes b(junk.begin(), junk.begin() + 17000); while (b.size() < 84000) b.insert(b.end(), aac.begin(), aac.end()); Server v; v.script = {held("audio/mpeg", b, 84000)}; v.start(); StreamSource s(core::http()); s.setEncodedCapture(true); CHECK(s.open(v.url("/live"))); const Took k = take(s, 2, 4000); CHECK(k.b.size() > 15000); CHECK(k.b.size() >= 2000 && std::search(b.begin() + 78000, b.end(), k.b.end() - 2000, k.b.end()) != b.end()); }
    if (on("start: MP3 behind a cover image larger than the decoder's patience")) { Bytes b = {'I','D','3',3,0,0,0,(uint8_t)(100000 >> 14),(uint8_t)(100000 >> 7 & 127),(uint8_t)(100000 & 127)}; b.insert(b.end(), junk.begin(), junk.begin() + 100000); while (b.size() < 190000) b.insert(b.end(), mpg.begin(), mpg.end()); Server v; v.script = {held("audio/aac", b, 190000)}; v.start(); Player p(core::http()); CHECK(p.s.open(v.url("/live"))); CHECK(p.plays(REMOCT_FORMAT_MP3, 6000)); }
    if (on("start: what was read ahead survives a change of decoder")) { Bytes b = {'I','D','3',3,0,0,0,(uint8_t)(100000 >> 14),(uint8_t)(100000 >> 7 & 127),(uint8_t)(100000 & 127)}; b.insert(b.end(), junk.begin(), junk.begin() + 117000); while (b.size() < 205000) b.insert(b.end(), mpg.begin(), mpg.end()); Server v; v.script = {held("audio/aac", b, 205000)}; v.start(); StreamSource s(core::http()); s.setEncodedCapture(true); CHECK(s.open(v.url("/live"))); const Took k = take(s, 1, 5000); CHECK(k.b.size() > 190000); }
    if (on("change: the new sample rate is the one it is played at")) {        // 1000 frames of 1152 samples are 24 s at 48 kHz, 26 s at 44.1 kHz
        Bytes b = mp3(0x90, 0, 417, 100), b48 = mp3(0x94, 0, 384, 1000); b.insert(b.end(), b48.begin(), b48.end()); Conn away; away.drop = true; Server v; v.script = {conn("audio/mpeg", b, b.size()), away}; v.start(); StreamSource s(core::http()); s.setEncodedCapture(true); CHECK(s.open(v.url("/live"))); const Took k = take(s, 1, 11000);
        CHECK(k.secs >= 24 && k.secs <= 27); CHECK(k.b.size() > 400000 && k.b.size() <= 417 * 100 + 384 * 1000); std::printf("    %.0f s, %zu bytes\n", k.secs, k.b.size()); }
    // ── What the first bytes look like ──
    if (on("start: a cover image in front of the audio")) { Bytes tag = {'I','D','3',3,0,0,0,(uint8_t)(100000 >> 14),(uint8_t)(100000 >> 7 & 127),(uint8_t)(100000 & 127)}; tag.insert(tag.end(), junk.begin(), junk.begin() + 100000); tag.insert(tag.end(), aac.begin(), aac.end()); for (int i = 0; i < 20; ++i) tag.insert(tag.end(), aac.begin(), aac.end());
        Server v; v.script = {conn("audio/mpeg", tag)}; v.start(); Player p(core::http()); CHECK(p.s.open(v.url("/live"))); CHECK(p.plays(REMOCT_FORMAT_AAC)); CHECK(p.sounds()); }
    if (on("start: 40 KB of noise, declared as the wrong format")) { Bytes b(junk.begin(), junk.begin() + 40000); for (int i = 0; i < 20; ++i) b.insert(b.end(), aac.begin(), aac.end()); Server v; v.script = {conn("audio/mpeg", b)}; v.start(); Player p(core::http()); CHECK(p.s.open(v.url("/live"))); CHECK(p.plays(REMOCT_FORMAT_AAC)); CHECK(p.sounds()); CHECK(v.connections == 1); }
    if (on("start: a manifest behind a plain address")) {
        struct Both final : core::IHttp { FakeHls in; std::string plain; core::HttpResponse fetch(const core::HttpRequest& q) override { core::HttpRequest r = q; if (q.url == plain) r.url = FakeHls::MASTER; return in.fetch(r); } } h; h.in.seg_audio = aac;
        const std::string m = "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-STREAM-INF:BANDWIDTH=64000\na.m3u8\n"; Server v; v.script = {conn("application/vnd.apple.mpegurl", Bytes(m.begin(), m.end()), m.size())}; v.start(); h.plain = v.url("/live"); Player p(h); CHECK(p.s.open(h.plain)); CHECK(p.plays(REMOCT_FORMAT_AAC)); CHECK(p.s.streamInfo().protocol == REMOCT_PROTO_HLS); }
    for (int meta : {0, 8192}) if (on(meta ? "start: a few bytes a second, with titles" : "start: a few bytes a second")) {
        Conn c = conn("audio/mpeg", junk); c.chunk = 1; c.step_ms = 100; c.metaint = meta; if (meta) { c.metaint = 0; c.headers = "icy-metaint: 8192\r\n"; } Server v; v.script = {c}; v.start(); StreamSource s(core::http());
        const uint32_t t0 = port::tickMs(); s.open(v.url("/live")); const uint32_t took = port::tickMs() - t0; std::printf("    %.1f s\n", took / 1000.0); CHECK(took < 14000); }
    // ── No audio: a reason, soon ──
    struct Bad { const char* name; const char* type; std::string body; const char* status; const char* says; };
    const Bad bad[] = {
        {"bad: web page",        "text/html",         "<!DOCTYPE html><html>no</html>",  "HTTP/1.0 200 OK",        "the address is a web page, not a stream"},
        {"bad: page as audio",   "audio/mpeg",        "\r\n<html>no</html>",             "HTTP/1.0 200 OK",        "the address is a web page, not a stream"},
        {"bad: playlist file",   "audio/x-mpegurl",   "#EXTM3U\nhttp://a/b\n",           "HTTP/1.0 200 OK",        "the address is a playlist file, not a stream"},
        {"bad: pls file",        "audio/x-scpls",     "[playlist]\nFile1=http://a/b\n",  "HTTP/1.0 200 OK",        "the address is a playlist file, not a stream"},
        {"bad: Ogg",             "audio/mpeg",        "OggS" + std::string(3000, '\1'),  "HTTP/1.0 200 OK",        "Ogg streams without Vorbis, Opus or FLAC are not supported"},
        {"bad: MP4",             "audio/mp4",         std::string("\0\0\0\x20""ftypM4A ", 12) + std::string(3000, '\1'), "HTTP/1.0 200 OK", "MP4 streams are not supported"},
        {"bad: 404",             "text/html",         "<html>gone</html>",               "HTTP/1.0 404 Not Found", "the station answered HTTP 404"},
        {"bad: 401",             "audio/aac",         "no",                              "HTTP/1.0 401 No",        "the station answered HTTP 401"},
    };
    for (const Bad& b : bad) if (on(b.name)) { Server v; Conn c = conn(b.type, Bytes(b.body.begin(), b.body.end()), b.body.size()); c.status = b.status; v.script = {c}; v.start(); Player p(core::http()); const uint32_t t = port::tickMs(); CHECK(!p.s.open(v.url("/live"))); CHECK(p.s.lastError() == b.says); CHECK(port::tickMs() - t < 5000); CHECK(p.s.streamInfo().codec == 0); }
    if (on("bad: nothing at all")) { Server v; v.script = {conn("audio/aac", Bytes(1, 0), 1)}; v.start(); Player p(core::http()); p.s.open(v.url("/live")); CHECK(waitFor(12000, [&] { return p.s.lastError() == "the station sent no audio"; })); CHECK(v.connections <= 5); }
    if (on("bad: noise for ever")) { Server v; v.script = {conn("audio/aac", junk)}; v.start(); Player p(core::http()); CHECK(p.s.open(v.url("/live"))); CHECK(waitFor(45000, [&] { return p.s.lastError() == "no playable audio in this stream (audio/aac)"; })); CHECK(v.connections == 1); CHECK(p.s.streamInfo().codec == 0); }
    if (on("stop is quick while noise comes in")) { Server v; v.script = {conn("audio/mpeg", junk)}; v.start(); StreamSource s(core::http()); CHECK(s.open(v.url("/live"))); port::sleepMs(500); const uint32_t t = port::tickMs(); s.close(); CHECK(port::tickMs() - t < 2000); }
    // ── HLS containers ──
    if (on("hls: AAC in MPEG-TS")) { TsMux m; FakeHls h; h.seg_audio = m.segment(aac, makeId3("Björk", "Jóga")); Player p(h); CHECK(p.s.open(FakeHls::MASTER)); CHECK(p.plays(REMOCT_FORMAT_AAC)); CHECK(p.sounds()); CHECK(p.s.streamInfo().protocol == REMOCT_PROTO_HLS); CHECK(!p.s.nowPlaying().empty()); }
    if (on("hls: MP3 in MPEG-TS")) { TsMux m; m.type = 3; FakeHls h; h.seg_audio = m.segment(mpg); Player p(h); CHECK(p.s.open(FakeHls::MASTER)); CHECK(p.plays(REMOCT_FORMAT_MP3)); }
    if (on("hls: AAC in MPEG-TS is the same audio as without it")) {
        std::vector<float> a, b; for (int k = 0; k < 2; ++k) { TsMux m; FakeHls h; h.seg_audio = k ? m.segment(aac) : aac; StreamSource s(h); CHECK(s.open(FakeHls::MASTER)); CHECK(waitFor(8000, [&] { return s.isPrebuffered(); })); port::sleepMs(500); std::vector<float>& v = k ? b : a; v.resize(44100 * 2 * 3); for (size_t i = 0; i < v.size(); i += 2048) s.readFrames(v.data() + i, (uint32_t)std::min<size_t>(1024, (v.size() - i) / 2)); s.close(); }
        CHECK(a == b); CHECK(rmsOf(a) > 0.3); }
    if (on("hls: a damaged TS segment does not stop the next ones")) { TsMux m; FakeHls h; h.seg_audio = m.segment(aac); { Bytes b = h.seg_audio; for (size_t i = 5000; i < b.size(); i += 911) b[i] ^= 0x5A; h.seg_audio = b; } Player p(h); CHECK(p.s.open(FakeHls::MASTER)); CHECK(waitFor(8000, [&] { return p.s.streamInfo().codec == REMOCT_FORMAT_AAC; }));
        { std::lock_guard<std::mutex> l(h.mtx); h.seg_audio = m.segment(aac); h.window_top += 4; } CHECK(p.sounds()); CHECK(p.s.lastError().empty()); }
    if (on("hls: TS with a codec we lack")) { TsMux m; m.type = 0x81; FakeHls h; h.seg_audio = m.segment(aac); Player p(h); CHECK(!p.s.open(FakeHls::MASTER)); CHECK(p.s.lastError() == "HLS without an AAC or MP3 track is not supported"); }
    if (on("hls: fMP4")) { FakeHls h; const std::string x("\0\0\0\x18""styp", 8); h.seg_audio.assign(x.begin(), x.end()); h.seg_audio.resize(5000, 1); Player p(h); CHECK(!p.s.open(FakeHls::MASTER)); CHECK(p.s.lastError() == "HLS with fMP4 segments, but without their initialization section"); }
    if (on("hls: a key tag that says NONE")) { FakeHls h; h.seg_audio = aac; h.extinf = "\n#EXT-X-KEY:METHOD=NONE"; Player p(h); CHECK(p.s.open(FakeHls::MASTER)); CHECK(p.plays(REMOCT_FORMAT_AAC)); }
    if (on("hls: the end of a recording plays out and says so")) { FakeHls h; h.seg_audio = aac; h.extinf = "\n#EXT-X-ENDLIST"; Player p(h); CHECK(p.s.open(FakeHls::MASTER)); CHECK(p.sounds()); CHECK(waitFor(20000, [&] { return p.s.lastError() == "the stream has ended"; })); CHECK(!p.s.isPrebuffered()); }
    if (on("hls: over when it says so, also if the last read took exactly the rest")) {
        // Once to count the reads, once to stop after the last one that was full. In one of 80
        // runs the case above came upon this moment by chance.
        int full = 0; for (int lap = 0; lap < 2; ++lap) { FakeHls h; h.seg_audio = aac; h.extinf = "\n#EXT-X-ENDLIST"; StreamSource s(h); CHECK(s.open(FakeHls::MASTER)); CHECK(waitFor(8000, [&] { return s.isPrebuffered(); })); port::sleepMs(500); std::vector<float> v(2048); int n = 0;
            for (; n < 20000 && (lap ? n < full : s.isPrebuffered()); ++n) { s.readFrames(v.data(), 1024); if (!lap && std::any_of(v.end() - 64, v.end(), [](float x) { return x != 0; })) full = n + 1; port::sleepMs(2); } CHECK(full > 100);
            CHECK(waitFor(5000, [&] { return s.lastError() == "the stream has ended"; })); CHECK(s.buffering()); s.close(); } }
    // ── Titles and details ──
    if (on("info: Latin-1 title, declared and measured bitrate, nothing left after a change")) {
        Conn c = conn("audio/aacp", aac); c.metaint = 3000; c.title = "Bj\xF6rk - J\xF3ga"; c.headers = "icy-name: x\r\nicy-br: 130\r\n"; Server v, u; v.script = {c}; v.start(); u.script = {conn("audio/mpeg", m48)}; u.start(); Player p(core::http()); CHECK(p.s.open(v.url("/live")));
        CHECK(waitFor(10000, [&] { return p.s.nowPlaying() == "Björk - Jóga"; })); CHECK(waitFor(30000, [&] { return p.s.streamInfo().kbps_measured > 0; })); auto i = p.s.streamInfo(); CHECK(i.kbps_advertised == 130); CHECK(i.kbps_measured > 115 && i.kbps_measured < 140); CHECK(i.protocol == REMOCT_PROTO_ICY);
        CHECK(p.s.open(u.url("/live"))); CHECK(p.plays(REMOCT_FORMAT_MP3)); i = p.s.streamInfo(); CHECK(i.kbps_advertised == 0 && i.rate == 48000 && i.protocol == REMOCT_PROTO_HTTP); CHECK(p.s.nowPlaying().empty()); CHECK(waitFor(20000, [&] { return p.s.streamInfo().kbps_measured == 128; })); p.s.close(); CHECK(p.s.streamInfo().codec == 0); }
    std::printf(g_fail ? "icy_recovery_test: %d FAILURE(S)\n" : "icy_recovery_test: ALL PASS\n", g_fail); return g_fail != 0;
}
