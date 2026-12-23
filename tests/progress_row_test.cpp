// The progress row: volume whole and one column from the edge at every width.
#include "ProgressRow.h"
#include <cstdio>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)
static bool has(const std::string& s, const std::string& x) { return s.find(x) != std::string::npos; }

int main() {
    const std::vector<std::vector<std::string>> sets = {
        {},
        {"320 kbps", "44.1 kHz", "stereo", "128 bpm"},
        {"4608 kbps", "192.0 kHz -> 48", "stereo", "bpm:..."},
        {"9216 kbps", "192.0 kHz -> dsp", "mono"},
        {"96 kbps", "22.0 kHz =", "mono", "98 bpm"},
        {"1411 kbps", "44.1 kHz", "stereo", "CD", "128 bpm"},
    };
    for (int cols = 40; cols <= 260; ++cols)
        for (const char* time : {"0:00 / 0:00", "3:04 / 12:34", "-12:34 / 1:12:34", "-1:12:34 / 11:12:34"})
            for (const auto& d : sets)
                for (int vol : {0, 9, 10, 20, 99, 100}) {
                    const std::string v = "vol:" + std::to_string(vol) + "%";
                    const ProgressRow r = layoutProgressRow(cols, time, d, v);
                    const int width = (r.bar ? r.bar + 2 : 0) + (int)r.text.size();
                    CHECK(width == cols - 1);                       // one blank column, no more, no less
                    CHECK(r.text.compare(r.text.size() - v.size(), v.size(), v) == 0);
                    CHECK(has(r.text, time));
                    CHECK(r.bar >= 1);
                    // Details disappear from the end only, and only for want of room.
                    size_t shown = 0;
                    while (shown < d.size() && has(r.text, d[shown])) ++shown;
                    for (size_t i = shown; i < d.size(); ++i) CHECK(!has(r.text, "  " + d[i] + "  "));
                    if (shown < d.size())
                        CHECK(r.bar - (int)d[shown].size() - 2 < kMinProgressBar);
                    if (shown) CHECK(r.bar >= kMinProgressBar);
                }
    // The rows people had in 1.6.3, now with their volume.
    ProgressRow r = layoutProgressRow(100, "0:12 / 3:45", sets[1], "vol:80%");
    CHECK(r.text == "  0:12 / 3:45   320 kbps  44.1 kHz  stereo  128 bpm  vol:80%");
    r = layoutProgressRow(50, "0:12 / 3:45", sets[1], "vol:100%");
    CHECK(r.text == "  0:12 / 3:45   320 kbps  vol:100%");
    // Silly widths still show the volume and never overflow.
    for (int cols = 2; cols < 40; ++cols) {
        r = layoutProgressRow(cols, "-100:12:34 / 200:12:34", sets[1], "vol:100%");
        CHECK(cols < 9 || (int)(r.bar ? r.bar + 2 : 0) + (int)r.text.size() == cols - 1);
        CHECK(has(r.text, "vol:100%"));
    }
    if (g_fail) { std::printf("%d FAILED\n", g_fail); return 1; }
    std::printf("ok\n");
    return 0;
}
