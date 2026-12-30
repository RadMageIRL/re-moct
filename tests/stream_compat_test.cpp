// stream_compat_test: what 1.6.5 added, through the whole engine: addresses with a '#',
// finished HLS recordings, xHE-AAC and Opus in fragmented MP4, and the station's number.
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#include "StreamSource.h"
#include "core/remoct_plugin.h"
#include "hls_fixture.h"
#include "private_temp.h"
#include "icy_server.h"
#include "audio_fixtures.h"
#include "xhe_aac_fixture.h"
#include <cstdio>
#include <filesystem>
#include <functional>
static int g_fail = 0; static std::string g_case; static StreamSource* g_s = nullptr;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %d  %s  [%s] error=\"%s\"\n", __LINE__, #c, g_case.c_str(), g_s ? g_s->lastError().c_str() : ""); } } while (0)
static bool about(double a, double b, double by) { return std::fabs(a - b) <= by; }

// What a listener hears, up to three times as fast as real time, until nothing comes for a while.
struct Heard {
    std::vector<float> v; int gaps = 0;
    uint32_t late = 0;         // the longest a pause of 1 or 2 ms took: the computer had no time for this program
    double secs() const { return (double)v.size() / 2 / 44100; }
    double pitch(double from, double to, int c = 0) const { const size_t a = (size_t)(from * 44100), b = std::min((size_t)(to * 44100), v.size() / 2); return b > a ? fx::pitch(v.data() + a * 2 + c, b - a, 2, 44100) : 0; }
    double level(double from, double to, int c = 0) const { double s = 0; size_t n = 0; for (size_t i = (size_t)(from * 44100); i < (size_t)(to * 44100) && i * 2 < v.size(); ++i, ++n) s += (double)v[i * 2 + (size_t)c] * v[i * 2 + (size_t)c]; return n ? std::sqrt(s / (double)n) : 0; }
};
// The first sound may take longer than a pause: see stream_formats_test.cpp.
static Heard listen(StreamSource& s, double most = 1e9, int idle_ms = 2500) {
    Heard h; float x[512]; uint32_t last = port::tickMs(), t0 = last; double ahead = 0; bool was = false;
    auto pause = [&](int ms) { const uint32_t t = port::tickMs(); port::sleepMs(ms); h.late = std::max(h.late, port::tickMs() - t); };
    while (h.secs() < most && port::tickMs() - last < (uint32_t)(h.v.empty() ? std::max(idle_ms, 15000) : idle_ms)) {
        if (!s.isPrebuffered()) { if (was) ++h.gaps; was = false; s.readFrames(x, 0); pause(2); t0 = port::tickMs(); ahead = 0; continue; }
        was = true; s.readFrames(x, 256); if (!s.isPrebuffered()) { ++h.gaps; was = false; }
        h.v.insert(h.v.end(), x, x + 512); last = port::tickMs(); ahead += 256 / 44.1 / 3; while (ahead > port::tickMs() - t0) pause(1);
    }
    return h;
}

// Twelve pieces of 50 AAC frames. Piece i sounds at 300 + 50 i Hz, so the pitch says what is heard.
static constexpr int kPieces = 12; static constexpr double kPiece = 50 * 1024 / 44100.0;
static std::vector<Bytes> pieces() {
    fx::Pcm p; const size_t n = 50 * 1024; double ph = 0;
    for (size_t i = 0; i < n * (kPieces + 1); ++i) { ph += 2 * 3.14159265358979 * (300 + 50 * (double)(i / n)) / 44100; const int16_t s = (int16_t)(12000 * std::sin(ph)); p.push_back(s); p.push_back(s); }
    Bytes all; HANDLE_AACENCODER e = nullptr; aacEncOpen(&e, 0, 2); aacEncoder_SetParam(e, AACENC_AOT, 2); aacEncoder_SetParam(e, AACENC_SAMPLERATE, 44100); aacEncoder_SetParam(e, AACENC_CHANNELMODE, MODE_2); aacEncoder_SetParam(e, AACENC_BITRATE, 96000); aacEncoder_SetParam(e, AACENC_TRANSMUX, TT_MP4_ADTS); aacEncEncode(e, nullptr, nullptr, nullptr, nullptr);
    for (size_t at = 0; at + 2048 <= p.size(); at += 2048) { void* in = &p[at]; INT id = IN_AUDIO_DATA, size = 4096, el = 2; uint8_t o[8192]; void* op = o; INT oid = OUT_BITSTREAM_DATA, os = sizeof o, oe = 1; AACENC_BufDesc a{}, b{}; a.numBufs = b.numBufs = 1; a.bufs = &in; a.bufferIdentifiers = &id; a.bufSizes = &size; a.bufElSizes = &el; b.bufs = &op; b.bufferIdentifiers = &oid; b.bufSizes = &os; b.bufElSizes = &oe; AACENC_InArgs ia{}; ia.numInSamples = 2048; AACENC_OutArgs oa{}; if (aacEncEncode(e, &a, &b, &ia, &oa) != AACENC_OK) break; all.insert(all.end(), o, o + oa.numOutBytes); }
    aacEncClose(&e); std::vector<Bytes> out; size_t at = 0; for (int i = 0; i < kPieces; ++i) { const size_t from = at; framesync::FrameInfo f; for (int j = 0; j < 50; ++j) { framesync::adtsParse(&all[at], all.size() - at, f); at += f.frame_len; } out.emplace_back(all.begin() + (long)from, all.begin() + (long)at); } return out;
}
// A web server made of a function: (name with its query, how often it was asked before).
struct Site final : core::IHttp {
    struct Answer { int status = 404; Bytes body; };
    std::mutex m; std::map<std::string, int> gets; std::function<Answer(const std::string&, int)> f;
    core::HttpResponse fetch(const core::HttpRequest& q) override {
        std::lock_guard<std::mutex> l(m); const std::string n = q.url.substr(q.url.rfind('/', q.url.find('?')) + 1); const Answer a = f(n, gets[n]++);
        core::HttpResponse r; r.final_url = q.url; r.ok = a.status > 0; r.status = a.status; r.body.assign(a.body.begin(), a.body.end()); return r;
    }
    int count(const std::string& n) { std::lock_guard<std::mutex> l(m); return gets.count(n) ? gets[n] : 0; }
};
static Site::Answer ok(const std::string& t) { return {200, Bytes(t.begin(), t.end())}; }
static std::string list(int from, int to, bool end, long seq = -1, const std::string& tags = "", const std::string& query = "") {
    std::string t = "#EXTM3U\n#EXT-X-TARGETDURATION:1\n" + tags + (seq == -2 ? "" : "#EXT-X-MEDIA-SEQUENCE:" + std::to_string(seq < 0 ? from : seq) + "\n");
    for (int i = from; i < to; ++i) t += "#EXTINF:1.16,\np" + std::to_string(i) + query + "\n"; return t + (end ? "#EXT-X-ENDLIST\n" : "");
}
static const char* kUrl = "http://fake.local/x/i.m3u8";

int main(int argc, char** argv) {
    PrivateTemp tmp; std::setvbuf(stdout, nullptr, _IONBF, 0);
#ifdef _WIN32
    WSADATA wsa; WSAStartup(MAKEWORD(2, 2), &wsa);
#else
    signal(SIGPIPE, SIG_IGN);
#endif
    const std::string only = argc > 1 ? argv[1] : ""; auto on = [&](const std::string& n) { g_case = n; const bool y = only.empty() || n.find(only) != std::string::npos; if (y) std::printf("  %s\n", n.c_str()); return y; };

    // ── The part of an address behind '#' ──
    const std::string rest = "/live?a=%23x&b=1%2B2&c=d/e;f&token=q%3D%3D", tail = "#.mp3?not=sent", line = "GET " + rest + " HTTP/1.";
    if (on("#: a station gets its address without it, and everything else unchanged")) { Server v; v.redirect = true; v.go = rest + "#more"; Conn c; c.audio = mp3(); v.script = {c}; v.start();
        StreamSource s(core::http()); g_s = &s; CHECK(s.open(v.url((rest + tail).c_str()))); CHECK(waitFor(8000, [&] { return s.isPrebuffered(); })); s.close(); CHECK(s.open(v.url("/go#x"))); s.close(); g_s = nullptr;
        const auto a = v.lines(); CHECK(a.size() == 3 && a[0].rfind(line, 0) == 0 && a[1].rfind("GET /go HTTP/1.", 0) == 0); CHECK(a.size() == 3 && a[2].rfind(line, 0) == 0); if (a.size() == 3 && a[2].rfind(line, 0)) std::printf("    after the redirect: %s\n", a[2].c_str()); }
    if (on("#: the other requests as well")) { Server v; Conn c; c.type = "text/plain"; c.audio = {'h', 'i'}; c.total = 2; v.script = {c}; v.start(); core::HttpRequest q; q.url = v.url((rest + tail).c_str()); q.timeout_ms = 5000;
        CHECK(core::http().fetch(q).body == "hi"); core::HttpSessionConfig sc; sc.timeout_ms = 5000; CHECK(core::http().openSession(sc)->fetch(q).body == "hi"); const std::string to = (std::filesystem::temp_directory_path() / "compat.bin").string(); CHECK(core::http().fetchToFile(q, to, {}).ok); q.method = "POST"; q.body = "x"; q.content_type = "text/plain"; CHECK(core::http().fetch(q).body == "hi");
        const auto a = v.lines(); CHECK(a.size() == 4); for (size_t i = 0; i < a.size(); ++i) CHECK(a[i].rfind(i < 3 ? line : "POST " + line.substr(4), 0) == 0); }

    // ── Recordings that are complete ──
    const auto P = pieces(); auto piece = [&](const std::string& n) -> Site::Answer { const int i = n.size() > 1 && n[0] == 'p' ? std::atoi(n.c_str() + 1) : -1; return i >= 0 && i < kPieces ? Site::Answer{200, P[(size_t)i]} : Site::Answer{}; };
    // Which pieces were heard, in order, from the pitch in the middle of each.
    auto order = [&](const Heard& h) { std::string o; for (double t = 0.55; t + 0.3 < h.secs(); t += kPiece) { const int i = (int)std::lround((h.pitch(t, t + 0.3) - 300) / 50); o += (o.empty() ? "" : " ") + std::to_string(i); } return o; };
    auto play = [&](Site& o, const char* url = kUrl, int idle = 2500, double most = 1e9) { StreamSource s(o); g_s = &s; Heard h; if (s.open(url)) h = listen(s, most, idle); const std::string e = s.lastError(); s.close(); g_s = nullptr; std::printf("    %.2f s, %d gaps, pieces %s, \"%s\"\n", h.secs(), h.gaps, order(h).c_str(), e.c_str()); return std::make_pair(h, e); };
    const std::string all = "0 1 2 3 4 5 6 7 8 9 10 11"; const double whole = kPieces * kPiece;
    struct Whole { const char* name; long seq; const char* tags; }; for (const Whole& w : {Whole{"from number 0", 0, "#EXT-X-PLAYLIST-TYPE:VOD\n"}, Whole{"from number 1, and no type", 1, ""}, Whole{"no number at all", -2, ""}, Whole{"an event that is over", 0, "#EXT-X-PLAYLIST-TYPE:EVENT\n"}}) if (on(std::string("recording: played from its start, ") + w.name)) {
        Site o; o.f = [&](const std::string& n, int) { return n == "i.m3u8" ? ok(list(0, kPieces, true, w.seq, w.tags)) : piece(n); }; const auto [h, e] = play(o); CHECK(about(h.secs(), whole, 0.1) && order(h) == all); if (h.gaps > 1) { std::printf("    %d gaps, the longest pause took %u ms\n", h.gaps, (unsigned)h.late); CHECK(h.late > 200); } CHECK(e == "the stream has ended"); for (int i = 0; i < kPieces; ++i) CHECK(o.count("p" + std::to_string(i)) == 1); }
    if (on("recording: an end tag alone does not make one, the last window of a station")) { Site o; o.f = [&](const std::string& n, int) { return n == "i.m3u8" ? ok(list(0, kPieces, true, 2869011)) : n == "p11" ? piece(n) : n[0] == 'p' ? Site::Answer{403, {}} : Site::Answer{}; }; const auto [h, e] = play(o); CHECK(about(h.secs(), kPiece, 0.1) && order(h) == "11"); CHECK(o.count("p0") == 0 && o.count("p9") == 0); }
    if (on("recording: a station that ends while it plays is still a station")) { Site o; o.f = [&](const std::string& n, int k) { return n == "i.m3u8" ? ok(k < 2 ? list(0, 6, false) : list(0, 9, true)) : piece(n); }; const auto [h, e] = play(o, kUrl, 4000); CHECK(order(h) == "4 5 6 7 8" && o.count("p0") == 0); CHECK(e == "the stream has ended"); }
    if (on("recording: a live list and a growing one start near the end")) for (const char* tag : {"", "#EXT-X-PLAYLIST-TYPE:EVENT\n"}) { Site o; o.f = [&](const std::string& n, int k) { return n == "i.m3u8" ? ok(list(0, std::min(kPieces, 6 + k), false, 0, tag)) : piece(n); }; const auto [h, e] = play(o, kUrl, 3000, 4); CHECK(order(h).rfind("5 6 7", 0) == 0 || order(h).rfind("6 7 8", 0) == 0); CHECK(o.count("p0") == 0); }
    if (on("recording: one missing piece costs that piece")) { Site o; o.f = [&](const std::string& n, int) { return n == "i.m3u8" ? ok(list(0, kPieces, true)) : n == "p5" ? Site::Answer{404, {}} : piece(n); }; const auto [h, e] = play(o, kUrl, 6000); CHECK(about(h.secs(), whole - kPiece, 0.1) && order(h) == "0 1 2 3 4 6 7 8 9 10 11"); CHECK(o.count("p5") == 2); }
    for (int code : {404, 410, 403}) if (on("recording: five missing in a row, HTTP " + std::to_string(code))) { Site o; o.f = [&](const std::string& n, int) { return n == "i.m3u8" ? ok(list(0, kPieces, true)) : n >= "p4" && n <= "p8" ? Site::Answer{code, {}} : piece(n); }; const auto [h, e] = play(o, kUrl, 30000); CHECK(about(h.secs(), whole - 5 * kPiece, 0.1) && order(h) == "0 1 2 3 9 10 11"); CHECK(e == "the stream has ended"); for (int i = 0; i < 4; ++i) CHECK(o.count("p" + std::to_string(i)) == 1); for (int i = 4; i < 9; ++i) CHECK(o.count("p" + std::to_string(i)) <= (code == 403 ? 4 : 2)); }
    if (on("recording: addresses that grow old are fetched anew")) { Site o; std::atomic<int> age{0}; o.f = [&](const std::string& n, int k) -> Site::Answer { if (n == "i.m3u8") { age = k; return ok(list(0, kPieces, true, -1, "", "?t=" + std::to_string(k))); } const size_t q = n.find("?t="); if (q == std::string::npos) return {}; const int t = std::atoi(n.c_str() + q + 3); return std::atoi(n.c_str() + 1) >= 5 && t < 2 ? Site::Answer{403, {}} : piece(n); }; const auto [h, e] = play(o, kUrl, 15000); CHECK(about(h.secs(), whole, 0.1) && order(h) == all); }
    if (on("recording: a break of three seconds, then on from the same place")) { Site o; uint32_t t0 = 0; o.f = [&](const std::string& n, int) -> Site::Answer { if (n == "i.m3u8") return ok(list(0, kPieces, true)); if (n >= "p5" && n.size() == 2) { if (!t0) t0 = port::tickMs(); if (port::tickMs() - t0 < 3000) return {503, {}}; } return piece(n); }; const auto [h, e] = play(o, kUrl, 20000); CHECK(about(h.secs(), whole, 0.1) && order(h) == all); for (int i = 0; i < 5; ++i) CHECK(o.count("p" + std::to_string(i)) == 1); }
    if (on("recording: what was heard before a break is kept, also when the listener is behind")) { Site o; std::atomic<int> lists{0}; o.f = [&](const std::string& n, int k) -> Site::Answer { if (n == "i.m3u8") { lists = k + 1; return ok(list(0, kPieces, true)); } return lists < 3 && std::atoi(n.c_str() + 1) > 3 ? Site::Answer{503, {}} : piece(n); }; StreamSource s(o); g_s = &s; CHECK(s.open(kUrl));
        CHECK(waitFor(20000, [&] { return o.count("i.m3u8") >= 3 && o.count("p4") >= 3; })); const Heard h = listen(s, 1e9, 6000); std::printf("    %.2f s, %s\n", h.secs(), order(h).c_str()); CHECK(about(h.secs(), whole, 0.1) && order(h) == all); s.close(); g_s = nullptr; }
    if (on("recording: a station that ended during a break goes on near its end")) { Site o; uint32_t t0 = 0; o.f = [&](const std::string& n, int) -> Site::Answer { const bool over = t0 && port::tickMs() - t0 > 2500; if (n == "i.m3u8") return t0 && !over ? Site::Answer{503, {}} : ok(list(0, over ? kPieces : 4, over));
        if (n == "p3") { if (!t0) t0 = port::tickMs(); if (!over) return {503, {}}; } return piece(n); }; const auto [h, e] = play(o, kUrl, 9000); CHECK(o.count("p10") == 1 && o.count("p11") == 1); for (int i = 4; i < 10; ++i) CHECK(o.count("p" + std::to_string(i)) == 0); CHECK(e == "the stream has ended"); }
    if (on("recording: nothing of one is left for the next station")) { Site o; o.f = [&](const std::string& n, int k) { return n == "i.m3u8" ? ok(list(0, kPieces, true)) : n == "live.m3u8" ? ok(list(0, std::min(kPieces, 7 + k), false, 0)) : piece(n); }; StreamSource s(o); g_s = &s; CHECK(s.open(kUrl)); listen(s, 3); CHECK(s.open("http://fake.local/x/live.m3u8")); Heard h = listen(s, 2.5, 1500); std::printf("    then %s\n", order(h).c_str()); CHECK(order(h).rfind("6 7", 0) == 0 || order(h).rfind("5 6", 0) == 0); CHECK(s.open(kUrl)); h = listen(s, 3); CHECK(order(h).rfind("0 1", 0) == 0); s.close(); g_s = nullptr; }

    // ── The number of a station ──
    const char* ih = "https://stream.revma.ihrhls.com/zc4366/hls.m3u8"; auto radio = [&](const std::string& n, int) { return n == "hls.m3u8" || n == "i.m3u8" ? ok(list(0, kPieces, true)) : piece(n); };
    if (on("number: iHeart's own, from its address, and gone with the station")) { Site o; o.f = radio; StreamSource s(o); g_s = &s; s.setPreferDigital(false); CHECK(s.stationId() == 0); CHECK(s.open(ih)); CHECK(s.stationId() == 4366); const Heard h = listen(s, 1.5); CHECK(s.stationId() == 4366);
        CHECK(o.count("p0") == 0 && order(h).rfind("10", 0) == 0);                                    // iHeart's path is not touched by the rule for recordings
        CHECK(s.open(kUrl)); CHECK(s.stationId() == 0); CHECK(s.open("https://stream.revma.ihrhls.com/zc1469")); CHECK(s.stationId() == 1469); s.close(); CHECK(s.stationId() == 0); g_s = nullptr; }
    if (on("number: it stays while the station is reconnected, and a failed station leaves none")) { Site o; std::atomic<bool> down{false}; o.f = [&](const std::string& n, int k) -> Site::Answer { if (down) return {503, {}}; if (n == "hls.m3u8") return ok(list(0, std::min(kPieces, 6 + k), false, 0)); return piece(n); }; StreamSource s(o); g_s = &s; s.setPreferDigital(false); CHECK(s.open(ih)); listen(s, 1); down = true; for (int i = 0; i < 30; ++i) { listen(s, 0.2, 50); CHECK(s.stationId() == 4366); } s.close(); CHECK(!s.open("http://fake.local/x/none.m3u8")); CHECK(s.stationId() == 0); s.close(); g_s = nullptr; }

    // ── xHE-AAC and Opus in fragmented MP4 ──
    auto units = [](const uint8_t* q, const uint16_t* n, size_t k) { std::vector<Bytes> u; for (size_t i = 0; i < k; q += n[i++]) u.emplace_back(q, q + n[i]); return u; };
    const auto st = units(xhe::stereo_units, xhe::stereo_sizes, std::size(xhe::stereo_sizes)), mo = units(xhe::mono_units, xhe::mono_sizes, std::size(xhe::mono_sizes));
    fx::Mp4 xs, xm; xs.rate = xm.rate = 48000; xs.extra = Bytes(std::begin(xhe::stereo_config), std::end(xhe::stereo_config)); xm.extra = Bytes(std::begin(xhe::mono_config), std::end(xhe::mono_config)); xm.ch = 1;
    auto site = [&](Site& o, fx::Mp4& m, const std::vector<Bytes>& u, size_t per, uint32_t dur, std::function<bool(int, int)> refuse = {}) { std::string t = "#EXTM3U\n#EXT-X-TARGETDURATION:1\n#EXT-X-MAP:URI=\"init\"\n"; auto f = std::make_shared<std::map<std::string, Bytes>>(); (*f)["init"] = m.init(); int k = 0; for (size_t i = 0; i < u.size(); i += per, ++k) { (*f)["p" + std::to_string(k)] = m.fragment(std::vector<Bytes>(u.begin() + (long)i, u.begin() + (long)std::min(u.size(), i + per)), i * dur, dur); t += "#EXTINF:1,\np" + std::to_string(k) + "\n"; } (*f)["i.m3u8"] = Bytes(); t += "#EXT-X-ENDLIST\n"; (*f)["i.m3u8"].assign(t.begin(), t.end()); o.f = [f, refuse](const std::string& n, int c) -> Site::Answer { if (refuse && n[0] == 'p' && refuse(std::atoi(n.c_str() + 1), c)) return {503, {}}; const auto i = f->find(n); return i == f->end() ? Site::Answer{} : Site::Answer{200, i->second}; }; };
    // The tone rises by 100 Hz a second: a lost or repeated frame moves everything behind it.
    auto rising = [&](const Heard& h, double lag, int c = 0) { double worst = 0; for (double t = 0.3; t + 0.3 < std::min(h.secs(), 5.8); t += 0.1) worst = std::max(worst, std::fabs(h.pitch(t, t + 0.2, c) - (300 + 100 * (t + 0.1 - lag)))); return worst; };
    if (on("xHE-AAC: stereo, whole, at its own level")) { Site o; site(o, xs, st, 47, 1024); StreamSource s(o); g_s = &s; CHECK(s.open(kUrl)); const Heard h = listen(s); const auto i = s.streamInfo(); (void)i; std::printf("    %.3f s, off by %.2f Hz, levels %.3f %.3f\n", h.secs(), rising(h, 0), h.level(1, 5, 0), h.level(1, 5, 1)); CHECK(about(h.secs(), 282 * 1024 / 48000.0, 0.03)); CHECK(rising(h, 0) < 6 && rising(h, 0, 1) < 6); CHECK(about(h.level(1, 5, 0), 0.354, 0.01) && about(h.level(1, 5, 1), 0.177, 0.006)); s.close(); g_s = nullptr; }
    if (on("xHE-AAC: mono, and what the row says")) { Site o; site(o, xm, mo, 24, 1024); StreamSource s(o); g_s = &s; CHECK(s.open(kUrl)); CHECK(waitFor(5000, [&] { return s.streamInfo().codec != 0; })); const auto i = s.streamInfo(); CHECK(i.codec == REMOCT_FORMAT_XHE_AAC && i.rate == 48000 && i.channels == 1 && i.protocol == REMOCT_PROTO_HLS); CHECK(s.encodedCaps() == REMOCT_CODEC_OTHER); const Heard h = listen(s); CHECK(about(h.secs(), 141 * 1024 / 48000.0, 0.03)); CHECK(about(h.pitch(0.3, 2.6), 440, 0.5) && about(h.level(0.3, 2.6, 0), h.level(0.3, 2.6, 1), 1e-6)); s.close(); g_s = nullptr; }
    if (on("xHE-AAC: a break, and on without loss")) { Site o; uint32_t t0 = 0; site(o, xs, st, 47, 1024, [&](int i, int) { if (i < 3) return false; if (!t0) t0 = port::tickMs(); return port::tickMs() - t0 < 2500; }); StreamSource s(o); g_s = &s; CHECK(s.open(kUrl)); const Heard h = listen(s, 1e9, 15000); std::printf("    %.3f s\n", h.secs()); CHECK(about(h.secs(), 282 * 1024 / 48000.0, 0.15)); CHECK(about(h.pitch(h.secs() - 0.4, h.secs() - 0.2), 300 + 100 * (282 * 1024 / 48000.0 - 0.3), 15)); s.close(); g_s = nullptr; }
    for (int ch : {1, 2, 6}) if (on("Opus in fMP4: " + std::to_string(ch) + " channels, whole")) { const auto in = fx::oggPackets(fx::opus(fx::sine(6, 48000, ch, 440, 0.5, ch == 6 ? 1 : -1), ch, 2)); fx::Mp4 m; m.what = fx::Mp4::Opus; m.rate = 48000; m.extra = fx::dOps(in[0]); Site o; site(o, m, std::vector<Bytes>(in.begin() + 2, in.end()), 50, 960); StreamSource s(o); g_s = &s; CHECK(s.open(kUrl)); CHECK(waitFor(5000, [&] { return s.streamInfo().codec != 0; })); const auto i = s.streamInfo(); CHECK(i.codec == REMOCT_FORMAT_OPUS && i.rate == 48000 && i.channels == ch); const Heard h = listen(s); std::printf("    %.3f s\n", h.secs()); CHECK(h.secs() >= 5.99 && h.secs() < 6.06); CHECK(about(h.pitch(0.5, 5.5), 440, 0.5)); if (ch < 3) CHECK(about(h.level(0.5, 5.5), 0.354, 0.01)); else CHECK(h.level(0.5, 5.5) > 0.05); s.close(); g_s = nullptr; }
    if (on("Opus in fMP4: a break, and on")) { const auto in = fx::oggPackets(fx::opus(fx::sine(6, 48000, 2, 440), 2, 2)); fx::Mp4 m; m.what = fx::Mp4::Opus; m.rate = 48000; m.extra = fx::dOps(in[0]); Site o; uint32_t t0 = 0; site(o, m, std::vector<Bytes>(in.begin() + 2, in.end()), 50, 960, [&](int i, int) { if (i < 3) return false; if (!t0) t0 = port::tickMs(); return port::tickMs() - t0 < 2500; }); StreamSource s(o); g_s = &s; CHECK(s.open(kUrl)); const Heard h = listen(s, 1e9, 15000); std::printf("    %.3f s\n", h.secs()); CHECK(h.secs() > 5.95 && h.secs() < 6.06); CHECK(about(h.pitch(0.5, 5.5), 440, 0.5)); s.close(); g_s = nullptr; }
    if (on("xHE-AAC as LOAS over plain HTTP, in portions of every size")) { mp4::Demux d; Bytes loas, tags; const Bytes i = xs.init(), f = xs.fragment(st, 0); d.feed(i.data(), i.size(), loas, tags); d.feed(f.data(), f.size(), loas, tags); for (size_t cut : {(size_t)397, (size_t)512, (size_t)1500, (size_t)3000}) { Server v; Conn c; c.type = "audio/aac"; c.audio = loas; c.audio.erase(c.audio.begin(), c.audio.begin() + (cut == 1500 ? 100 : 0)); c.audio.insert(c.audio.end(), 16384, 0); c.total = c.audio.size(); c.hold = true; c.chunk = cut; v.script = {c}; v.start(); StreamSource s(core::http()); g_s = &s; CHECK(s.open(v.url("/live"))); const Heard h = listen(s, 1e9, 3000); std::printf("    portions of %zu: %.3f s, off by %.2f Hz\n", c.chunk, h.secs(), rising(h, 0)); if (cut == 1500) CHECK(h.secs() > 282 * 1024 / 48000.0 - 1.2 && h.secs() < 282 * 1024 / 48000.0 - 0.01);   // joined inside a unit
         else { CHECK(about(h.secs(), 282 * 1024 / 48000.0, 0.03)); CHECK(rising(h, 0) < 6); } s.close(); g_s = nullptr; } }
    // Bytes that belong to no unit, and the longest unit there can be with nothing useful in it: what follows is heard.
    for (bool longest : {false, true}) if (on(longest ? "xHE-AAC as LOAS: the longest unit fits" : "xHE-AAC as LOAS: bytes in between are passed over")) { mp4::Demux d; Bytes a, b, tags; const Bytes i = xs.init(), f = xs.fragment({st.begin(), st.begin() + 141}, 0), g = xs.fragment({st.begin() + 141, st.end()}, 141 * 1024);
        d.feed(i.data(), i.size(), a, tags); d.feed(f.data(), f.size(), a, tags); d.feed(g.data(), g.size(), b, tags); if (longest) { a.insert(a.end(), {0x56, 0xFF, 0xFF}); a.insert(a.end(), 0x1FFF, 0x11); } else a.insert(a.end(), 997, 0x11); a.insert(a.end(), b.begin(), b.end());
        Server v; Conn c; c.type = "audio/aac"; c.audio = a; c.audio.insert(c.audio.end(), 16384, 0); c.total = c.audio.size(); c.hold = true; c.chunk = 1500; v.script = {c}; v.start(); StreamSource s(core::http()); g_s = &s; CHECK(s.open(v.url("/live"))); const Heard h = listen(s, 1e9, 3000);
        std::printf("    %.3f s of %.3f\n", h.secs(), 282 * 1024 / 48000.0); CHECK(about(h.secs(), 282 * 1024 / 48000.0, longest ? 0.3 : 0.05)); s.close(); g_s = nullptr; }
    std::printf(g_fail ? "stream_compat_test: %d FAILURE(S)\n" : "stream_compat_test: ALL PASS\n", g_fail); return g_fail != 0;
}
