// hls_pieces_test: a segment is played while the rest of it still arrives, the connections of a
// station serve the next one, and the server of the segments is reached beside the playlists.
// The real engine on an imitated network. Not one sample may differ from what it plays when
// every segment is complete, and no session may ever be used by two threads at once.
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#include "hls_fixture.h"
#include "StreamSource.h"
#include <algorithm>
#include <cstdio>
#include <functional>
#include <memory>
static int g_fail = 0; static std::string g_case;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %d  %s  [%s]\n", __LINE__, #c, g_case.c_str()); } } while (0)

struct Asked { int session; std::string method, what; };
struct Net final : core::IHttp {
    std::mutex m; std::vector<Asked> asked; std::string seg[4], list_host = "http://list.test", seg_host = "http://seg.test";
    std::atomic<int> sessions{ 0 }, overlaps{ 0 }, dead_until{ -1 };     // sessions up to this number no longer reach anything
    std::atomic<bool> streams{ true }, open_gate{ true }, cut_once{ false }, other_after_cut{ false }, saw_cancel{ false };
    std::atomic<size_t> gate_at{ 0 }, piece{ 4096 };                     // bytes let through while the gate is closed
    std::atomic<int> head_ms{ 0 }, head_status{ 404 }, list_ms{ 0 };
    int count(const std::string& w) { std::lock_guard<std::mutex> l(m); return (int)std::count_if(asked.begin(), asked.end(), [&](const Asked& a) { return a.what == w || a.method == w; }); }
    int by(const std::string& w) { std::lock_guard<std::mutex> l(m); for (const Asked& a : asked) if (a.what == w || a.method == w) return a.session; return -1; }
    void clear() { std::lock_guard<std::mutex> l(m); asked.clear(); }

    core::HttpResponse answer(int id, const core::HttpRequest& q) {
        core::HttpResponse r; r.final_url = q.url;
        const std::string what = q.url.substr(q.url.rfind('/') + 1);
        { std::lock_guard<std::mutex> l(m); asked.push_back({ id, q.method, what }); }
        auto wait = [&](int ms) { for (int t = 0; t < ms; t += 5) { if (core::httpCancelRequested(q.cancel)) { saw_cancel = true; core::finalizeCancelled(r); return false; } port::sleepMs(5); } return true; };
        if (id <= dead_until && id > 0) return r;
        if (q.method == "HEAD") { if (!wait(head_ms)) return r; r.status = head_status; r.ok = head_status != 0; return r; }
        r.ok = true; r.status = 200;
        if (q.url.find("api.iheart.com") != std::string::npos) { r.body = "{\"hits\":[],\"data\":[]}"; return r; }
        if (what.find(".aac") == std::string::npos) {
            if (!wait(list_ms)) return r;
            r.body = what.find("master") != std::string::npos ? "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=128000\nmedia.m3u8\n" : "#EXTM3U\n#EXT-X-TARGETDURATION:6\n#EXT-X-MEDIA-SEQUENCE:0\n";
            if (what.find("master") == std::string::npos) for (int i = 0; i < 4; ++i) r.body += "#EXTINF:6,\n" + seg_host + "/" + std::to_string(i) + ".aac\n";
            return r;
        }
        const std::string& b = seg[what[0] - '0'];
        if (!q.on_data) { r.body = b; if (other_after_cut) r.body[100] ^= 0x55; return r; }
        const size_t end = cut_once.exchange(false) ? b.size() / 2 : b.size();
        for (size_t i = 0; i < end;) {
            if (!open_gate && i >= gate_at) { if (!wait(5)) return r; continue; }
            const size_t n = std::min(piece.load(), end - i);
            if (!q.on_data(b.data() + i, n)) { r.read_error = true; return r; }
            i += n;
        }
        r.read_error = end != b.size();
        return r;
    }
    struct Session final : core::IHttpSession {
        Net& n; int id; std::atomic<int> busy{ 0 };
        Session(Net& net, int i) : n(net), id(i) {}
        core::HttpResponse fetch(const core::HttpRequest& q) override { if (busy++) ++n.overlaps; auto r = n.answer(id, q); --busy; return r; }
        bool streams() const override { return n.streams; }
    };
    core::HttpResponse fetch(const core::HttpRequest& q) override { return answer(0, q); }
    std::unique_ptr<core::IHttpSession> openSession(const core::HttpSessionConfig&) override { return std::make_unique<Session>(*this, ++sessions); }
    std::string url(const char* station = "a") const { return list_host + "/" + station + "/master.m3u8"; }
};

// What is heard, `secs` of it from the first sample on. Read at four times the speed.
static std::vector<float> hear(StreamSource& s, double secs) {
    std::vector<float> h; float x[512]; const uint32_t t0 = port::tickMs();
    while (h.size() < (size_t)(secs * 88200) && port::tickMs() - t0 < 20000) {
        if (!s.isPrebuffered() || (double)h.size() / 88.2 > (port::tickMs() - t0) * 4.0 + 50) { port::sleepMs(1); continue; }
        s.readFrames(x, 256); h.insert(h.end(), x, x + 512);
    }
    return h;
}
static bool quick(const std::function<void()>& f, uint32_t ms = 1200) { const uint32_t t = port::tickMs(); f(); const uint32_t d = port::tickMs() - t; if (d >= ms) std::printf("     took %u ms\n", d); return d < ms; }

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    Net n; { const double hz[4] = { 311, 440, 523.7, 871 }; for (int i = 0; i < 4; ++i) { const auto a = encodeAdtsSine(6.0, hz[i], 0.5); const auto t = makeId3("Artist", "Title " + std::to_string(i)); n.seg[i].assign(t.begin(), t.end()); n.seg[i].append(a.begin(), a.end()); CHECK(a.size() > 40000); } }
    const std::string first = "2.aac";                                   // two segments before the end of the playlist
    std::vector<float> whole;
    { g_case = "whole"; n.streams = false; StreamSource s(n); CHECK(s.open(n.url())); whole = hear(s, 10); s.close(); CHECK(rmsOf(whole) > 0.2); CHECK(n.count(first) == 1); }
    n.streams = true;

    { g_case = "in pieces"; n.clear(); n.open_gate = false; n.gate_at = n.seg[2].size() * 7 / 10; StreamSource s(n); CHECK(s.open(n.url()));
      CHECK(waitFor(4000, [&] { return s.isPrebuffered(); }));           // 4.2 of 6 seconds have arrived, and it plays
      CHECK(waitFor(4000, [&] { return s.nowPlaying() == "Artist - Title 2"; }));
      n.open_gate = true; CHECK(hear(s, 10) == whole); CHECK(n.count(first) == 1); s.close(); }

    for (size_t p : { (size_t)1, (size_t)7, (size_t)1000000 }) { g_case = "pieces of " + std::to_string(p); n.piece = p; StreamSource s(n); CHECK(s.open(n.url())); CHECK(hear(s, 10) == whole); CHECK(s.nowPlaying().rfind("Artist - Title ", 0) == 0); }
    n.piece = 4096;

    { g_case = "broken off"; n.clear(); n.cut_once = true; StreamSource s(n); CHECK(s.open(n.url())); CHECK(hear(s, 10) == whole); CHECK(n.count(first) == 2); }
    { g_case = "broken off, then different"; n.clear(); n.cut_once = true; n.other_after_cut = true; StreamSource s(n); CHECK(s.open(n.url())); CHECK(waitFor(3000, [&] { return n.count(first) == 2; }));
      n.other_after_cut = false; CHECK(waitFor(15000, [&] { return s.isPrebuffered(); })); }      // not patched together: connected again

    { g_case = "left while it arrives"; n.open_gate = false; n.gate_at = 3000; n.saw_cancel = false; StreamSource s(n); CHECK(s.open(n.url())); port::sleepMs(100); CHECK(!s.isPrebuffered());
      CHECK(quick([&] { s.close(); })); CHECK(n.saw_cancel); n.open_gate = true; CHECK(s.open(n.url("b"))); CHECK(hear(s, 10) == whole); }

    { g_case = "the next station"; StreamSource s(n); CHECK(s.open(n.url())); hear(s, 1); s.close(); const int before = n.sessions; n.clear();
      CHECK(s.open(n.url("b"))); CHECK(hear(s, 10) == whole); CHECK(n.sessions == before && n.count("HEAD") == 0); s.close();
      n.dead_until = n.sessions.load(); n.clear();                       // meanwhile the connections have died
      CHECK(s.open(n.url("c"))); CHECK(hear(s, 10) == whole); CHECK(n.sessions >= before + 1); s.close(); n.dead_until = -1; }
    { g_case = "nothing was heard"; StreamSource s(n); n.open_gate = false; n.gate_at = 100; CHECK(s.open(n.url())); s.close(); const int before = n.sessions; n.open_gate = true; CHECK(s.open(n.url("b"))); CHECK(n.sessions > before); }

    // iHeart: the name of the segment server is known beforehand.
    n.list_host = "https://stream.revma.ihrhls.com"; n.seg_host = "https://cloud-proxy-hls.revma.ihrhls.com"; n.list_ms = 60;
    auto heart = [&](const char* what, int ms, int status, bool used) { g_case = what; n.clear(); n.head_ms = ms; n.head_status = status;
      auto s = std::make_unique<StreamSource>(n); CHECK(s->open(n.url("zc1"))); CHECK(waitFor(3000, [&] { return s->isPrebuffered(); })); CHECK(n.count("HEAD") == 1);
      CHECK((n.by(first) == n.by("HEAD")) == used); CHECK(n.by("master.m3u8") != n.by("HEAD")); CHECK(hear(*s, 10) == whole);
      CHECK(quick([&] { s->close(); })); n.clear(); CHECK(s->open(n.url("zc2"))); CHECK(hear(*s, 1).size() >= 88200); CHECK(n.count("HEAD") == (used ? 0 : 1) || !used); CHECK(quick([&] { s.reset(); })); };
    heart("reached beforehand", 20, 403, true); heart("still on its way", 250, 403, true); heart("not reached", 10, 0, false); heart("no answer", 30000, 200, false);

    CHECK(n.overlaps == 0);
    if (g_fail) { std::printf("hls_pieces_test: %d FAILURE(S)\n", g_fail); return 1; }
    std::printf("hls_pieces_test: ALL PASS\n"); return 0;
}
