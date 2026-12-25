#pragma once
// ─── The live row: title, scanner, stream details, state, volume ─────────────
//  Artist - Title ###........... HLS | HE-AAC | 44.1 kHz | Stereo | 64 kbps  [LIVE]  vol:80%
//
// State and volume are always complete and always in the same place, as in every version
// before. Then the title, then the scanner, and the details get what is left: the last
// one goes first. The same idea as ProgressRow.h, for a row that has no bar.
// Everything right of the title is ASCII, so bytes are columns.

#include "core/remoct_plugin.h"

#include <cstdio>
#include <string>
#include <vector>

struct RadioRow {
    int title  = 0;              // columns the title may use, from column 1
    int scan_x = 0, scan_w = 0;  // the scanner; 0 = none
    int tech_x = 0;              // the details; only valid when tech is not empty
    int right_x = 0;             // state and volume
    std::string tech;
};

inline constexpr int kScanMin  = 4;      // below this no scanner is drawn
inline constexpr int kScanKeep = 12;     // what the details leave it

inline RadioRow layoutRadioRow(int cols, int title_w, std::vector<std::string> details, int right_w) {
    RadioRow r;
    r.right_x = cols - right_w - 1;
    const int cap = r.right_x > 2 ? r.right_x - 2 : 0;     // one blank column before the state
    r.title  = title_w < cap ? title_w : cap;
    r.scan_x = 1 + r.title + 1;
    int last = r.right_x - 2;                              // last column the scanner may use
    auto join = [&] {
        std::string t;
        for (const std::string& d : details)
            if (!d.empty()) t += (t.empty() ? "" : " | ") + d;
        return t;
    };
    std::string t = join();
    while (!t.empty() && last - r.scan_x + 1 - (int)t.size() - 2 < kScanKeep) {
        details.pop_back();
        t = join();
    }
    if (!t.empty()) {
        r.tech   = t;
        r.tech_x = r.right_x - 2 - (int)t.size();
        last     = r.tech_x - 2;
    }
    r.scan_w = last - r.scan_x + 1;
    if (r.scan_w < kScanMin) r.scan_w = 0;
    return r;
}

inline std::string streamProtocolName(int p) {
    return p == REMOCT_PROTO_HLS ? "HLS" : p == REMOCT_PROTO_ICY ? "ICY" : p == REMOCT_PROTO_HTTP ? "HTTP" : "";
}
inline std::string streamFormatName(int f) {
    switch (f) {
    case REMOCT_FORMAT_MP3:       return "MP3";
    case REMOCT_FORMAT_MP2:       return "MP2";
    case REMOCT_FORMAT_AAC:       return "AAC";
    case REMOCT_FORMAT_HE_AAC:    return "HE-AAC";
    case REMOCT_FORMAT_HE_AAC_V2: return "HE-AACv2";
    case REMOCT_FORMAT_FLAC:      return "FLAC";
    case REMOCT_FORMAT_VORBIS:    return "Vorbis";
    case REMOCT_FORMAT_OPUS:      return "Opus";
    case REMOCT_FORMAT_XHE_AAC:   return "xHE-AAC";
    default:                      return "";
    }
}
inline std::string kiloHertz(int hz) {
    if (hz <= 0) return "";
    char b[32];
    std::snprintf(b, sizeof b, "%d.%03d", hz / 1000, hz % 1000);
    std::string s = b;
    while (s.back() == '0') s.pop_back();
    if (s.back() == '.') s.pop_back();
    return s + " kHz";
}

// The bitrate for the row. The server's own figure stands plain as long as the frames
// agree with it. A measured one has a "~" in front: it is an average of what was played.
inline std::string streamBitrate(const RemoctStreamInfo& i) {
    const int m = i.kbps_measured, a = i.kbps_advertised;
    if (a > 0 && a <= 4000 && (m <= 0 || (m >= a * 85 / 100 && m <= a * 115 / 100))) return std::to_string(a) + " kbps";
    return m > 0 ? "~" + std::to_string(m) + " kbps" : "";
}

// The station's number with the name of who gave it, as iHeartRadio and Radio Browser count
// differently. The station's own provider comes first. "" when there is none.
inline std::string stationIdText(const RemoctStreamInfo& i, const std::string& directory_id) {
    if (i.provider == REMOCT_PROVIDER_IHEART && i.station_id > 0) return "iHeartRadio " + std::to_string(i.station_id);
    return directory_id.empty() ? "" : "Radio Browser " + directory_id;
}

// Most important first. An unknown value is left out.
inline std::vector<std::string> streamDetails(const RemoctStreamInfo& i) {
    return { streamProtocolName(i.protocol), streamFormatName(i.format), kiloHertz(i.sample_rate),
             i.channels == 1 ? "Mono" : i.channels == 2 ? "Stereo" : i.channels > 2 ? std::to_string(i.channels) + " ch" : "",
             streamBitrate(i) };
}
