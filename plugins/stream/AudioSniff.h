#pragma once
// What a stream really carries, read from its bytes. The address, the directory and the
// declared type are only hints: all three are wrong on real stations.
//
// A live connection can start in the middle of a frame, and two bytes that look like a
// frame header turn up by chance in any compressed audio. So only a run of headers that
// lead to each other counts. ADTS and MPEG audio cannot be confused: ADTS has layer bits
// 00, which MPEG audio reserves.

#include "FrameSync.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace sniff {

enum class Kind { Undecided, MPEG, AAC, Loas, Ogg, Flac, Mp4, Ts, Hls, Playlist, Web };

// A run of frames: where it starts, what its last frame says, and how much it holds.
struct Run {
    Kind   kind = Kind::Undecided;
    size_t at = 0;
    bool   layer2 = false, steady = true;       // steady: one rate and channel count throughout
    double bits = 0, secs = 0;                  // audio only, without the ADTS headers
    framesync::FrameInfo last;
};

inline constexpr int kRun = 4;

inline Run frames(const uint8_t* p, size_t n) {
    for (size_t i = 0; i + 4 <= n; ++i) {
        if (p[i] == 0x56 && (p[i + 1] & 0xE0) == 0xE0) {        // LOAS: a sync word of 11 bits and a length
            int run = 0; size_t at = i;
            while (run < kRun && at + 3 <= n && p[at] == 0x56 && (p[at + 1] & 0xE0) == 0xE0) { at += 3u + ((size_t)(p[at + 1] & 0x1F) << 8 | p[at + 2]); ++run; }
            if (run >= kRun) { Run r; r.kind = Kind::Loas; r.at = i; return r; }
        }
        if (p[i] != 0xFF) continue;
        for (const Kind k : {Kind::AAC, Kind::MPEG}) {
            Run r; r.kind = k; r.at = i;
            size_t at = i; int run = 0;
            framesync::FrameInfo f;
            while (at < n && (k == Kind::AAC ? framesync::adtsParse(p + at, n - at, f) && f.frame_len > f.header_len
                                             : framesync::mp3Parse(p + at, n - at, f))) {
                if (run && (f.sample_rate != r.last.sample_rate || f.channels != r.last.channels)) r.steady = false;
                r.last = f;
                r.layer2 = k == Kind::MPEG && ((p[at + 1] >> 1) & 3) == 2;
                r.bits += 8.0 * (f.frame_len - (k == Kind::AAC ? f.header_len : 0));
                r.secs += (double)f.samples / f.sample_rate;
                at += f.frame_len; ++run;
            }
            if (run >= kRun) return r;
        }
    }
    return {};
}

inline bool isMp4(const uint8_t* p, size_t n) {
    if (n < 8) return false;
    for (const char* t : {"ftyp", "styp", "moof", "moov", "sidx", "emsg", "prft"})
        if (!std::memcmp(p + 4, t, 4)) return true;
    return false;
}

// Containers and answers that are no audio at all. Only valid for the start of a body.
inline Kind container(const uint8_t* p, size_t n) {
    if (n >= 4 && !std::memcmp(p, "OggS", 4)) return Kind::Ogg;
    if (n >= 4 && !std::memcmp(p, "fLaC", 4)) return Kind::Flac;
    if (isMp4(p, n)) return Kind::Mp4;
    if (n > 376 && p[0] == 0x47 && p[188] == 0x47 && p[376] == 0x47) return Kind::Ts;
    std::string s((const char*)p, n < 2048 ? n : 2048);
    if (s.rfind("\xEF\xBB\xBF", 0) == 0) s.erase(0, 3);
    s.erase(0, s.find_first_not_of(" \t\r\n"));
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
    if (s.rfind("#extm3u", 0) == 0) return s.find("#ext-x-") != std::string::npos ? Kind::Hls : Kind::Playlist;
    if (s.rfind("[playlist]", 0) == 0) return Kind::Playlist;
    for (const char* t : {"<!doctype", "<html", "<head", "<?xml", "<body"})
        if (s.rfind(t, 0) == 0) return Kind::Web;
    return Kind::Undecided;
}

// A hint: from the declared type, for a stream whose bytes did not settle it.
// "aac" comes first: a type may well be "application/ogg", but never both.
inline Kind contentType(std::string t) {
    for (char& c : t) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
    if (t.find("aac") != std::string::npos) return Kind::AAC;
    if (t.find("audio/mpeg") != std::string::npos || t.find("mp3") != std::string::npos) return Kind::MPEG;
    if (t.find("flac") != std::string::npos) return Kind::Flac;
    for (const char* o : {"ogg", "opus", "vorbis"}) if (t.find(o) != std::string::npos) return Kind::Ogg;
    return Kind::Undecided;
}

// Is this anything a segment can be? Looks at all of it, because the audio may stand far
// behind pictures or a cover, and the first bytes may be damaged.
inline bool segment(const uint8_t* p, size_t n) {
    if (isMp4(p, n) || framesync::id3v2Size(p, n) || frames(p, n).kind != Kind::Undecided) return true;
    for (size_t from = 0; from < 188 && from < n; ++from) {    // MPEG-TS: eight packets in a row
        int run = 0;
        for (size_t i = from; i < n; i += 188) if ((run = p[i] == 0x47 ? run + 1 : 0) == 8) return true;
    }
    return false;
}

// Where an Ogg or FLAC stream begins in the middle of other bytes, for a station that changes
// its format without a new connection. n when there is none.
inline size_t findBox(const uint8_t* p, size_t n, Kind& k) {
    for (size_t i = 0; i + 27 <= n; ++i) {
        if (p[i] == 'O' && !std::memcmp(p + i, "OggS", 4) && p[i + 4] == 0 && (p[i + 5] & 0xF8) == 0 && (p[i + 5] & 2)) { k = Kind::Ogg; return i; }
        if (p[i] == 'f' && !std::memcmp(p + i, "fLaC", 4) && (p[i + 4] & 0x7F) == 0 && !p[i + 5] && !p[i + 6] && p[i + 7] == 34 &&
            // Not the one inside Ogg: that one has a mark in front, and behind it the packet and the page end.
            !(i >= 9 && p[i - 9] == 0x7F && !std::memcmp(p + i - 8, "FLAC", 4)) &&
            !(i + 46 <= n && !std::memcmp(p + i + 42, "OggS", 4))) { k = Kind::Flac; return i; }
    }
    return n;
}

// What the listener reads. Only for formats the player cannot play as a stream.
inline const char* unsupported(Kind k) {
    switch (k) {
    case Kind::Mp4:      return "MP4 streams are not supported";
    case Kind::Ts:       return "MPEG-TS outside HLS is not supported";
    case Kind::Playlist: return "the address is a playlist file, not a stream";
    case Kind::Web:      return "the address is a web page, not a stream";
    default:             return "";
    }
}

} // namespace sniff
