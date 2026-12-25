// listenbrainz_text_test: a radio title is sent as the station wrote it, and an old
// station writes Latin-1. The call runs on a detached thread, so it must never throw.
#include "ListenBrainz.h"
#include "core/IHttp.h"
#include "json.hpp"
#include <cstdio>
struct Http : core::IHttp { std::string body; core::HttpResponse fetch(const core::HttpRequest& q) override { body = q.body; core::HttpResponse r; r.ok = true; r.status = 200; return r; } };
int main() {
    Http h; core::setHttp(&h); int fail = 0;
    for (const char* a : {"Bj\xF6rk", "Bj\xC3\xB6rk", "cut \xE2\x82", "\xFF\xFE"}) {
        h.body.clear();
        try { if (!ListenBrainz::playingNow("token", a, "Title", "")) ++fail; } catch (...) { ++fail; std::printf("FAIL threw\n"); continue; }
        const auto j = nlohmann::json::parse(h.body, nullptr, false); if (j.is_discarded()) { ++fail; std::printf("FAIL not JSON\n"); continue; }
        if (std::string(a) == "Bj\xC3\xB6rk" && j["payload"][0]["track_metadata"]["artist_name"] != a) { ++fail; std::printf("FAIL changed good text\n"); }
    }
    std::printf(fail ? "listenbrainz_text_test: %d FAILURE(S)\n" : "listenbrainz_text_test: ALL PASS\n", fail); return fail != 0;
}
