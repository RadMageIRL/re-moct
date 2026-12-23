#pragma once
// ─── The progress row under the panes: who gets the columns ──────────────────
//   [####------]  1:23 / 4:56   320 kbps  44.1 kHz -> 48  stereo  128 bpm  vol:80%
//
// The volume is the one reading on this row that nothing else on screen shows, so it
// is always complete and always one column in from the edge. When the row is short the
// details go, last one first; the bar takes whatever is left. ASCII only, so bytes are
// columns.

#include <string>
#include <vector>

struct ProgressRow {
    int         bar = 0;     // cells between the brackets; 0 = no bar at all
    std::string text;        // everything right of the bar
};

inline constexpr int kMinProgressBar = 8;

// details: in display order, most important first; empty ones are skipped.
inline ProgressRow layoutProgressRow(int cols, const std::string& time,
                                     std::vector<std::string> details,
                                     const std::string& volume) {
    const int width = cols - 1;                          // one blank column at the edge
    auto text = [&] {
        std::string t = "  " + time + "   ";
        for (const std::string& d : details)
            if (!d.empty()) t += d + "  ";
        return t + volume;
    };
    std::string t = text();
    while ((int)t.size() + 2 + kMinProgressBar > width && !details.empty()) {
        details.pop_back();
        t = text();
    }
    const int bar = width - 2 - (int)t.size();
    if (bar >= 1) return {bar, t};
    // No room for a bar. Below 40 columns the UI does not draw at all, so this is only
    // reached by times of a hundred hours and more.
    t = time + "  " + volume;
    if ((int)t.size() > width) t = volume;
    if ((int)t.size() < width) t.insert(0, (size_t)(width - (int)t.size()), ' ');
    return {0, t};
}
