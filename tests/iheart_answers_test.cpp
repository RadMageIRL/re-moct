// iheart_answers_test: no answer of the two song services may throw, and a bad entry
// must not cost the good one beside it. The poll runs on the producer thread, where an
// exception ends the whole program.
#include "core/IHttp.h"
#include "IHeartRadio.h"
#include "private_temp.h"
#include "iheart_answer_fixtures.h"
#include <cstdio>
#include <cstring>
static int g_fail = 0;
#define CHECK(c, n) do { if (!(c)) { ++g_fail; std::printf("FAIL %d  %s  [%s]\n", __LINE__, #c, n); } } while (0)
struct Http : core::IHttp { std::string th, ct; core::HttpResponse fetch(const core::HttpRequest& q) override { core::HttpResponse r; r.ok = true; r.status = 200; r.body = q.url.find("liveStations") != std::string::npos ? R"({"hits":[{"name":"Test FM"}]})" : q.url.find("trackHistory") != std::string::npos ? th : ct; return r; } };
int main() {
    PrivateTemp tmp; if (!tmp.holds(IHeartRadio::sidecarPath())) return 1;
    for (const bool cur : {false, true}) for (const Fx& f : cur ? kCurrent : kHistory) {
        Http h; IHeartRadio r(h); r.resolve("https://x.revma.ihrhls.com/zc999999991/hls.m3u8"); (cur ? h.ct : h.th) = fill(f.body); std::string s; bool threw = false;
        try { if (cur) { IHeartRadio::CurrentTrack c; if (r.pollCurrentTrackMeta(&c)) s = c.artist + " - " + c.title; } else { long e = 0; IHeartRadio::PollDiag d; s = r.pollNowPlaying(&e, &d); } } catch (...) { threw = true; }
        CHECK(!threw, f.name);
        if (!std::strcmp(f.name, "valid")) CHECK(s == "New Artist - New Title", f.name);
        if (!std::strncmp(f.name, "mixed-", 6) && !cur) CHECK(s == "Good Artist - Good Title", f.name);
    }
    std::printf(g_fail ? "iheart_answers_test: %d FAILURE(S)\n" : "iheart_answers_test: ALL PASS\n", g_fail); return g_fail != 0;
}
