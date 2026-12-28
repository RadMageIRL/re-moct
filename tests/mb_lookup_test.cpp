// The MusicBrainz lookup with an imitation service: what is asked how often, what the
// caller is told, and that a late answer never reaches the one who asked something else.
// The real MBLookup.cpp; no network.
#include "MBLookup.h"
#include "core/IHttp.h"

#include <condition_variable>
#include <cstdio>
#include <deque>
#include <map>

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %d  %s\n", __LINE__, #c); } } while (0)

struct Step { long status = 200; std::string body; bool ok = true; int ms = 0; core::CertFault cert = core::CertFault::None; };

struct Service final : core::IHttp {
    std::mutex m;
    std::map<std::string, std::deque<Step>> plan;      // by a part of the address; the last step stays
    std::vector<std::pair<std::string, Clock::time_point>> asked;
    core::HttpResponse fetch(const core::HttpRequest& req) override {
        Step s; s.status = 404; s.body = R"({"error":"Not Found"})";
        {
            std::lock_guard<std::mutex> lk(m);
            asked.emplace_back(req.url, Clock::now());
            for (auto& [part, steps] : plan) if (req.url.find(part) != std::string::npos) {
                s = steps.front(); if (steps.size() > 1) steps.pop_front(); break;
            }
        }
        core::HttpResponse r;
        for (int t = 0; t < s.ms; t += 5) {
            if (core::httpCancelRequested(req.cancel)) { core::finalizeCancelled(r); return r; }
            std::this_thread::sleep_for(5ms);
        }
        r.ok = s.ok; r.status = s.ok ? s.status : 0; r.body = s.body; r.cert = s.cert;
        return r;
    }
    int count(const std::string& part) {
        std::lock_guard<std::mutex> lk(m); int n = 0;
        for (auto& a : asked) n += a.first.find(part) != std::string::npos;
        return n;
    }
};
static Service g_http;
namespace core { IHttp& http() { return g_http; } }

static std::vector<uint32_t> disc(uint32_t n) { return { 150, 15000 + n, 30000 + n, 45000 + n }; }
static std::string idOf(uint32_t n) { return MBLookup::computeDiscId(1, 3, disc(n)); }
static std::string release(const std::string& id, const std::string& title, const std::string& track = "One") {
    return R"({"id":")" + id + R"(","title":")" + title + R"(","artist-credit":[{"artist":{"name":"Someone"}}],"media":[{"tracks":[{"position":1,"title":")"
         + track + R"("},{"position":2,"title":"Two"},{"position":3,"title":"Three"}]}]})";
}
static std::string releases(const std::string& title, const std::string& track = "One") { return R"({"id":"x","releases":[)" + release("r-" + title, title, track) + "]}"; }
static const std::string kBusy = R"({"error":"The MusicBrainz web server is currently busy. Please try again later."})";
static bool has(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }

struct Result {
    std::mutex m; std::condition_variable cv; int calls = 0; bool ok = false; std::string note; std::vector<MBRelease> rels; std::vector<MBSearchResult> found;
    void put(bool o, const std::string& n) { ++calls; ok = o; note = n; cv.notify_all(); }
    MBDiscIdCallback cb() { return [this](bool o, std::vector<MBRelease> r, const std::string& n) { std::lock_guard<std::mutex> lk(m); rels = std::move(r); put(o, n); }; }
    MBCallback       one() { return [this](bool o, const MBRelease& r, const std::string& n) { std::lock_guard<std::mutex> lk(m); rels = { r }; put(o, n); }; }
    MBSearchCallback list() { return [this](bool o, std::vector<MBSearchResult> r, const std::string& n) { std::lock_guard<std::mutex> lk(m); found = std::move(r); put(o, n); }; }
    bool wait(int s = 25) { std::unique_lock<std::mutex> lk(m); return cv.wait_for(lk, std::chrono::seconds(s), [&] { return calls > 0; }); }
};
static void plan(const std::string& part, std::deque<Step> s) { std::lock_guard<std::mutex> lk(g_http.m); g_http.plan[part] = std::move(s); }
static int ms(Clock::time_point t) { return (int)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t).count(); }

int main() {
    MBLookup mb;
    auto ask = [&](uint32_t n, std::deque<Step> steps, Result& r) { plan(idOf(n), std::move(steps)); CHECK(mb.lookup(1, 3, disc(n), r.cb())); CHECK(r.wait()); };

    { Result r; ask(1, { { 503, kBusy }, { 200, releases("A") } }, r);                      // busy once: nobody has to press the key again
      CHECK(r.ok && r.rels.size() == 1 && r.rels[0].title == "A" && r.rels[0].tracks.size() == 3);
      CHECK(g_http.count(idOf(1)) == 2);
      CHECK(g_http.asked.back().second - g_http.asked.front().second >= 1s); }              // one request a second at most
    { Result r; ask(2, { { 0, "", false }, { 0, "", false }, { 200, releases("B") } }, r);  // no connection twice
      CHECK(r.ok && r.rels.size() == 1 && g_http.count(idOf(2)) == 3); }
    { Result r; ask(3, { { 503, kBusy } }, r);                                              // busy all the time: a bounded number, and it is not called missing
      CHECK(!r.ok && r.calls == 1 && has(r.note, "busy") && has(r.note, "try again") && g_http.count(idOf(3)) == 3); }
    { Result r; ask(4, { { 0, "", false } }, r);
      CHECK(!r.ok && has(r.note, "No answer") && has(r.note, "try again") && g_http.count(idOf(4)) == 3); }
    { Result r; ask(5, { { 404, R"({"error":"Not Found"})" } }, r);                         // unknown: asked once, and said so
      CHECK(!r.ok && has(r.note, "not in MusicBrainz") && !has(r.note, "try again") && g_http.count(idOf(5)) == 1); }
    { Result r; ask(6, { { 200, R"({"id":"x","title":"a stub","tracks":[]})" } }, r);        // only a stub
      CHECK(!r.ok && has(r.note, "not in MusicBrainz") && g_http.count(idOf(6)) == 1); }
    { Result r; ask(7, { { 200, releases("C").substr(0, 90) }, { 200, releases("C") } }, r); // cut off on the way
      CHECK(r.ok && r.rels.size() == 1 && g_http.count(idOf(7)) == 2); }
    { Result r; ask(8, { { 0, "", false, 0, core::CertFault::Untrusted } }, r);             // not a matter of time
      CHECK(!r.ok && has(r.note, "certificate") && g_http.count(idOf(8)) == 1); }
    { Result r; ask(9, { { 200, releases("D", "error") } }, r);                             // a track of that name is not an error
      CHECK(r.ok && r.rels.size() == 1 && r.rels[0].tracks[0].title == "error"); }
    { Result r; ask(10, { { 200, releases("E"), true, 1500 } }, r); CHECK(r.ok && r.calls == 1 && g_http.count(idOf(10)) == 1); }   // slow, and good

    { // A slow answer for one disc, and the next disc is asked for meanwhile
      Result a, b; plan(idOf(20), { { 200, releases("OLD"), true, 3000 } }); plan(idOf(21), { { 200, releases("NEW") } });
      CHECK(mb.lookup(1, 3, disc(20), a.cb()) && mb.isActive()); { Result no; CHECK(!mb.lookup(1, 3, disc(21), no.cb())); }
      std::this_thread::sleep_for(1300ms); auto t = Clock::now(); mb.cancel(); CHECK(ms(t) < 300); CHECK(!mb.isActive());
      CHECK(mb.lookup(1, 3, disc(21), b.cb())); CHECK(ms(t) < 300); CHECK(b.wait()); CHECK(b.ok && b.rels[0].title == "NEW");
      std::this_thread::sleep_for(2500ms); CHECK(a.calls == 0 && b.calls == 1); }
    { // Cancelled while it waits to ask again: it does not
      Result r; plan(idOf(22), { { 503, kBusy } }); CHECK(mb.lookup(1, 3, disc(22), r.cb()));
      for (int i = 0; i < 400 && g_http.count(idOf(22)) == 0; ++i) std::this_thread::sleep_for(5ms);
      std::this_thread::sleep_for(200ms); mb.cancel(); std::this_thread::sleep_for(3500ms);
      CHECK(r.calls == 0 && g_http.count(idOf(22)) == 1); }
    { // The callback may be followed by the next question at once
      Result a, b; plan(idOf(23), { { 200, releases("F") } }); CHECK(mb.lookup(1, 3, disc(23), a.cb()) && a.wait()); CHECK(mb.lookup(1, 3, disc(23), b.cb())); CHECK(b.wait() && b.ok); }

    { // Text search: Discogs steps in, and is not taken for MusicBrainz's "no"
      Result r; plan("/ws/2/release/?query", { { 503, kBusy } }); plan("discogs.com/database/search", { { 200, R"({"results":[{"id":5,"title":"Someone - G","year":"1999"}]})" } });
      CHECK(mb.search("Someone", "G", r.list()) && r.wait()); CHECK(r.ok && !r.found.empty() && r.found[0].from_discogs && has(r.note, "busy")); }
    { Result r; plan("discogs.com/database/search", { { 200, R"({"results":[]})" } }); CHECK(mb.search("Someone", "G", r.list()) && r.wait()); CHECK(!r.ok && has(r.note, "busy")); }
    { Result r; plan("/ws/2/release/?query", { { 200, R"({"releases":[]})" } }); CHECK(mb.search("Someone", "G", r.list()) && r.wait()); CHECK(!r.ok && has(r.note, "No results")); }
    { Result r; plan("/ws/2/release/pick", { { 503, kBusy }, { 200, release("pick", "H") } }); CHECK(mb.lookupByMbid("pick", r.one()) && r.wait()); CHECK(r.ok && r.rels[0].title == "H"); }
    { Result r; plan("/ws/2/release/gone", { { 404, R"({"error":"Not Found"})" } }); CHECK(mb.lookupByMbid("gone", r.one()) && r.wait()); CHECK(!r.ok && !has(r.note, "try again")); }

    { // The program ends while a request is on its way
      Result r; auto t = Clock::now(); { MBLookup x; plan(idOf(30), { { 200, releases("I"), true, 5000 } }); CHECK(x.lookup(1, 3, disc(30), r.cb())); std::this_thread::sleep_for(1200ms); t = Clock::now(); } CHECK(ms(t) < 1000 && r.calls == 0); }

    if (g_fail) { std::printf("mb_lookup_test: %d FAILURE(S)\n", g_fail); return 1; }
    std::printf("mb_lookup_test: ALL PASS, %d requests\n", (int)g_http.asked.size());
}
