// The live row: the details never cost the title, the state or the volume a column.
#include "RadioRow.h"
#include <cstdio>
static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %d  %s\n", __LINE__, #c); } } while (0)
static RemoctStreamInfo info(int p, int f, int hz, int ch, int m, int a) { RemoctStreamInfo i{}; i.protocol = p; i.format = f; i.sample_rate = hz; i.channels = ch; i.kbps_measured = m; i.kbps_advertised = a; return i; }
static std::string line(const RemoctStreamInfo& i) { return layoutRadioRow(200, 10, streamDetails(i), 17).tech; }
int main() {
    const std::vector<std::vector<std::string>> sets = {{}, {"HLS", "AAC", "48 kHz", "Stereo", "64 kbps"}, {"HTTP", "HE-AACv2", "22.05 kHz", "Stereo", "~1411 kbps"}, {"ICY", "", "44.1 kHz", "", "128 kbps"}, {"", "", "", "", ""}, {"ICY", "MP3"}};
    long n = 0;
    for (int cols = 40; cols <= 240; ++cols) for (int title = 0; title <= 250; ++title) for (const auto& d : sets)
        for (int right : {(int)sizeof("[LIVE]  vol:0%") - 1, (int)sizeof("[LIVE]  vol:100%") - 1, (int)sizeof("[BUFFERING]  vol:100%") - 1}) {
            const RadioRow r = layoutRadioRow(cols, title, d, right), old = layoutRadioRow(cols, title, {}, right); ++n;
            const int cap = cols - right - 1 - 2, tech_end = r.tech_x + (int)r.tech.size();
            bool ok = r.right_x == cols - right - 1 && r.title == (title < cap ? title : cap) && r.title == old.title;   // as in 1.6.4
            if (r.scan_w) ok = ok && r.scan_w >= kScanMin && r.scan_x == 1 + r.title + 1 && r.scan_x + r.scan_w - 1 <= (r.tech.empty() ? r.right_x : r.tech_x) - 2;
            ok = ok && (old.scan_w > 0) == (r.scan_w > 0);                                                                 // the scanner is never lost to the details
            if (!r.tech.empty()) ok = ok && r.scan_w >= kScanKeep && tech_end == r.right_x - 2 && r.tech_x > r.scan_x;
            std::string all; for (const auto& x : d) if (!x.empty()) all += (all.empty() ? "" : " | ") + x;
            ok = ok && all.rfind(r.tech, 0) == 0 && (r.tech.size() == all.size() || all.compare(r.tech.size(), r.tech.empty() ? 0 : 3, r.tech.empty() ? "" : " | ") == 0);   // whole fields, from the front
            if (r.tech.size() < all.size()) { std::string more = all.substr(0, all.find(" | ", r.tech.size() + 3)); ok = ok && old.scan_w - (int)more.size() - 2 - 0 < kScanKeep + 1; }   // and only for want of room
            if (!ok) { if (++g_fail < 5) std::printf("FAIL cols=%d title=%d right=%d tech=\"%s\"\n", cols, title, right, r.tech.c_str()); }
        }
    for (int cols = 0; cols < 40; ++cols) for (int t : {0, 5, 80}) { const RadioRow r = layoutRadioRow(cols, t, sets[1], 21); CHECK(r.title >= 0 && r.scan_w >= 0); }
    CHECK(line(info(REMOCT_PROTO_HLS, REMOCT_FORMAT_AAC, 48000, 2, 64, 0)) == "HLS | AAC | 48 kHz | Stereo | ~64 kbps");
    CHECK(line(info(REMOCT_PROTO_ICY, REMOCT_FORMAT_HE_AAC, 44100, 2, 63, 64)) == "ICY | HE-AAC | 44.1 kHz | Stereo | 64 kbps");       // the server is right
    CHECK(line(info(REMOCT_PROTO_ICY, REMOCT_FORMAT_MP3, 22050, 1, 128, 64)) == "ICY | MP3 | 22.05 kHz | Mono | ~128 kbps");             // the server is wrong
    CHECK(line(info(REMOCT_PROTO_HTTP, REMOCT_FORMAT_MP2, 11025, 6, 0, 192)) == "HTTP | MP2 | 11.025 kHz | 6 ch | 192 kbps");
    CHECK(line(info(REMOCT_PROTO_HLS, REMOCT_FORMAT_HE_AAC_V2, 0, 0, 0, 0)) == "HLS | HE-AACv2"); CHECK(line({}).empty());               // unknown is left out
    CHECK(streamBitrate(info(0, 0, 0, 0, 0, 128000)).empty()); CHECK(streamBitrate(info(0, 0, 0, 0, 0, -5)).empty());                    // no nonsense from a header
    CHECK(streamBitrate(info(0, 0, 0, 0, 116, 100)) == "~116 kbps"); CHECK(streamBitrate(info(0, 0, 0, 0, 115, 100)) == "100 kbps"); CHECK(streamBitrate(info(0, 0, 0, 0, 84, 100)) == "~84 kbps");
    CHECK(line(info(REMOCT_PROTO_HLS, REMOCT_FORMAT_XHE_AAC, 48000, 1, 24, 0)) == "HLS | xHE-AAC | 48 kHz | Mono | ~24 kbps");
    { RemoctStreamInfo i{}; const std::string dir = "960761d5-0601-11e8-ae97-52543be04c81"; CHECK(stationIdText(i, "").empty()); CHECK(stationIdText(i, dir) == "Radio Browser " + dir);
      i.station_id = 4366; CHECK(stationIdText(i, "").empty());                                                                         // a number without its provider says nothing
      i.provider = REMOCT_PROVIDER_IHEART; CHECK(stationIdText(i, "") == "iHeartRadio 4366"); CHECK(stationIdText(i, dir) == "iHeartRadio 4366"); i.station_id = 0; CHECK(stationIdText(i, dir) == "Radio Browser " + dir); i.station_id = -4; CHECK(stationIdText(i, "").empty()); }
    if (g_fail) { std::printf("%d FAILED\n", g_fail); return 1; }
    std::printf("ok, %ld layouts\n", n); return 0;
}
