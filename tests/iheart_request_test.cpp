// iheart_request_test - Windows-only end-to-end request test for HTTP site 8
// (slice 4): links the REAL IHeartRadio consumer + the WinINet impl, injects a
// FakeHttp via core::setHttp, and asserts the requests the consumer builds
// through its persistent session:
//   - session config folded in by the default openSession forwarder:
//     UA "Mozilla/5.0 (Windows NT 10.0; Win64; x64) RE-MOCT/1.0" + 5000 ms timeout
//   - per-request: Accept: application/json, Pragma no-cache, 4 MB cap-and-keep,
//     GET, FollowAll, and NO cancel token (parity: boundedness = the 5 s timeout)
//   - the three verified endpoints hit in order: liveStations (self-resolve),
//     trackHistory (pollNowPlaying), currentTrackMeta (pollCurrentTrackMeta)
// and that the parse paths still produce the right now-playing from canned bodies.
#include "core/IHttp.h"
#include "IHeartRadio.h"
#include "StationCache.h"
#include "json.hpp"
#include "private_temp.h"

#include <cstdio>
#include <ctime>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

static int g_fail = 0;
#define CHECK(c) do{ if(!(c)){ ++g_fail; \
    std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c);} }while(0)

// Test station: an id no real station uses.
static const char* kZc  = "zc999999991";
static const long long kId = 999999991;

static std::string slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return { std::istreambuf_iterator<char>(f), {} };
}

struct FakeHttp : core::IHttp {
    std::vector<core::HttpRequest> reqs;
    core::HttpResponse fetch(const core::HttpRequest& req) override {
        reqs.push_back(req);
        core::HttpResponse res; res.ok = true; res.status = 200;
        long long now = (long long)std::time(nullptr);
        if (req.url.find("liveStations") != std::string::npos) {
            res.body = R"({"hits":[{"id":999999991,"name":"Test FM"}]})";
        } else if (req.url.find("trackHistory") != std::string::npos) {
            // started 60s ago, 240s long -> currently playing
            res.body = "{\"data\":[{\"artist\":\"Bjork\",\"title\":\"Joga\","
                       "\"startTime\":" + std::to_string(now - 60) +
                       ",\"trackDuration\":240}]}";
        } else if (req.url.find("currentTrackMeta") != std::string::npos) {
            // epochs in MILLISECONDS here (the endpoint's quirk the consumer normalises)
            res.body = "{\"artist\":\"Bjork\",\"title\":\"Joga\",\"album\":\"Homogenic\","
                       "\"trackId\":7,\"startTime\":" + std::to_string((now - 60) * 1000) +
                       ",\"endTime\":" + std::to_string((now + 180) * 1000) +
                       ",\"trackDuration\":240,\"imagePath\":\"http://img/x.jpg\","
                       "\"dataSource\":\"test\"}";
        } else {
            res.ok = false; res.status = 404;
        }
        return res;
    }
};

// Every IHeart request must carry the same session + per-request shape.
static void checkRequestShape(const core::HttpRequest& r) {
    CHECK(r.method.empty() || r.method == "GET");
    CHECK(r.user_agent == "Mozilla/5.0 (Windows NT 10.0; Win64; x64) RE-MOCT/1.0");
    CHECK(r.timeout_ms == 5000);                    // folded from the session config
    CHECK(r.pragma_no_cache == true);               // baseline INTERNET_FLAG_PRAGMA_NOCACHE
    CHECK(r.max_body == 4u * 1024u * 1024u);        // baseline 4 MB cap-and-keep
    CHECK(r.reject_truncated == false);             // cap-and-KEEP
    CHECK(r.redirect == core::RedirectPolicy::FollowAll);
    CHECK(r.cancel == nullptr);                     // parity: bounded by timeout, not stop_
    bool accept_json = false;
    for (const auto& kv : r.headers)
        if (kv.first == "Accept" && kv.second == "application/json") accept_json = true;
    CHECK(accept_json);
}

int main() {
    PrivateTemp tmp;                                // never the user's real cache
    CHECK(tmp.holds(IHeartRadio::sidecarPath()));
    if (g_fail) return 1;                           // do not go on against the real one

    FakeHttp fake;
    core::setHttp(&fake);

    const std::string url = std::string("https://n1a.revma.ihrhls.com/") + kZc + "/hls.m3u8";
    CHECK(IHeartRadio::isIHeartUrl(url));

    IHeartRadio ih(core::http());   // slice c: HTTP injected; setHttp(&fake) above backs core::http()
    ih.setLogger([](const std::string& s){ std::printf("  [log] %s\n", s.c_str()); });

    // ── resolve: sidecar miss -> self-resolve via liveStations ──
    CHECK(ih.resolve(url));
    CHECK(ih.resolved());
    CHECK(ih.stationId() == kId);
    CHECK(ih.stationName() == "Test FM");
    CHECK(fake.reqs.size() == 1);
    CHECK(fake.reqs[0].url ==
          "https://api.iheart.com/api/v2/content/liveStations/999999991");

    // ── pollNowPlaying -> trackHistory ──
    long ended = -1;
    std::string np = ih.pollNowPlaying(&ended);
    CHECK(np == "Bjork - Joga");
    CHECK(ended <= 0);                              // currently playing
    CHECK(fake.reqs.size() == 2);
    CHECK(fake.reqs[1].url ==
          "https://api.iheart.com/api/v3/live-meta/stream/999999991/trackHistory");

    // ── pollCurrentTrackMeta -> currentTrackMeta (ms epochs normalised) ──
    IHeartRadio::CurrentTrack ct;
    CHECK(ih.pollCurrentTrackMeta(&ct));
    CHECK(ct.ok && ct.httpStatus == 200);
    CHECK(ct.artist == "Bjork" && ct.title == "Joga" && ct.album == "Homogenic");
    CHECK(ct.endedSecsAgo <= 0);                    // playing (endTime in the future)
    CHECK(ct.imagePath == "http://img/x.jpg");
    CHECK(fake.reqs.size() == 3);
    CHECK(fake.reqs[2].url ==
          "https://us.api.iheart.com/api/v3/live-meta/stream/999999991/currentTrackMeta?defaultMetadata=true");

    // ── the request shape holds for every call through the session ──
    for (const auto& r : fake.reqs) checkRequestShape(r);

    // ── the station cache ──
    const std::string cache = IHeartRadio::sidecarPath();
    const std::string history = "https://api.iheart.com/api/v3/live-meta/stream/999999991/trackHistory";
    using nlohmann::json;
    {   // written by the resolve above, in the shape SniffIHeartRadio reads
        const json e = json::parse(slurp(cache))[kZc];
        CHECK(e["station_id"] == kId && e["meta_url"] == history);
        CHECK(e["station_name"] == "Test FM" && e["name_source"] == "iheart");
        CHECK(e["resolved_at"].get<std::string>().size() == 19);
    }
    auto resolveWith = [&](const json& entry, std::string* name) {   // -> requests it took
        json root = { { "zc7", { { "station_name", "Another" } } } };
        root[kZc] = entry;
        std::ofstream(cache, std::ios::trunc) << root.dump();
        fake.reqs.clear();
        IHeartRadio r(core::http());
        CHECK(r.resolve(url));
        const size_t n = fake.reqs.size();
        r.pollNowPlaying();
        CHECK(!fake.reqs.empty() && fake.reqs.back().url == history);
        *name = r.stationName();
        return n;
    };
    std::string name;
    // an entry from an old SniffIHeartRadio points at an endpoint we cannot read
    CHECK(resolveWith({ { "station_id", kId }, { "station_name", "Old" },
                        { "meta_url", "https://us.api.iheart.com/api/v3/live-meta/stream/999999991/currentTrackMeta" } }, &name) == 0);
    CHECK(name == "Old");
    CHECK(resolveWith({ { "station_id", kId }, { "station_name", "No url" } }, &name) == 0);
    // fields of the wrong type: resolved again, no exception, the user's name kept
    CHECK(resolveWith({ { "station_id", "999999991" }, { "station_name", "My name" }, { "name_source", "user" }, { "note", 1 } }, &name) == 1);
    {   const json r = json::parse(slurp(cache));
        CHECK(r[kZc]["station_id"] == kId && r[kZc]["station_name"] == "My name" && r[kZc]["name_source"] == "user");
        CHECK(r[kZc]["note"] == 1 && r["zc7"]["station_name"] == "Another"); }
    CHECK(resolveWith({ { "station_id", 0 }, { "station_name", 5 }, { "name_source", 6 } }, &name) == 1);
    CHECK(json::parse(slurp(cache))[kZc]["station_name"] == "Test FM");
    {   // cache busy while resolving: playback goes on, and a later poll writes it
        std::remove(cache.c_str());
        IHeartRadio r(core::http());
        { station_cache::Lock other(cache); CHECK(other.held()); CHECK(r.resolve(url)); }
        CHECK(slurp(cache).empty());
        CHECK(r.resolve(url));
        CHECK(json::parse(slurp(cache)).contains(kZc));
    }

    core::setHttp(nullptr);

    if (!g_fail) std::printf("ALL PASS\n");
    return g_fail ? 1 : 0;
}
