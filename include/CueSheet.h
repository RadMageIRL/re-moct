#pragma once

// CueSheet.h - cue sheet bytes to a Sheet.
//
// PURE: no file is opened, no path is resolved, no tag library is touched.
// Bytes in, structure out. The file and region side is CueResolve.h. Keeping
// the two apart is what lets the parser be tested against hostile input with
// nothing but a string.
//
// A sheet is untrusted text. It comes from a download, a ripper of unknown
// age, or a tag inside an audio file. So every size is capped, a command the
// parser does not know is skipped and counted, and nothing here throws.
//
// Supported syntax and the limits are documented for users in docs/cue.md.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <iconv.h>
#endif

namespace cue {

// ── Limits ───────────────────────────────────────────────────────────────────
inline constexpr std::size_t kMaxSheetBytes = 1u << 20;   // a real sheet is a few KB
inline constexpr std::size_t kMaxLineBytes  = 4096;       // longer lines are cut
inline constexpr std::size_t kMaxFieldBytes = 1024;       // one title, one name
inline constexpr std::size_t kMaxTracks     = 999;
inline constexpr std::size_t kMaxFiles      = 999;
inline constexpr std::size_t kMaxWarnings   = 32;
inline constexpr int64_t     kMaxMinutes    = 100000;     // about 69 days

// A cue frame is 1/75 s. Playback runs at 44100 Hz, so one cue frame is exactly
// 588 output frames and every boundary is an integer. No rounding anywhere.
inline constexpr int64_t kCueFramesPerSecond     = 75;
inline constexpr int64_t kOutputRate             = 44100;
inline constexpr int64_t kOutputFramesPerCueFrame = 588;

enum class Encoding {
    Utf8, Utf16LE, Utf16BE, ShiftJis, Gbk, Big5, EucKr, Windows1251, Windows1252
};

inline const char* encodingName(Encoding e) {
    switch (e) {
        case Encoding::Utf8:        return "UTF-8";
        case Encoding::Utf16LE:     return "UTF-16LE";
        case Encoding::Utf16BE:     return "UTF-16BE";
        case Encoding::ShiftJis:    return "Shift_JIS";
        case Encoding::Gbk:         return "GBK";
        case Encoding::Big5:        return "Big5";
        case Encoding::EucKr:       return "EUC-KR";
        case Encoding::Windows1251: return "Windows-1251";
        case Encoding::Windows1252: return "Windows-1252";
    }
    return "?";
}

// "auto" and anything unknown give false: detection decides.
inline bool encodingFromName(std::string name, Encoding& out) {
    std::string n;
    for (char c : name)
        if (c != '-' && c != '_' && c != ' ')
            n += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (n == "utf8")                                   { out = Encoding::Utf8; return true; }
    if (n == "utf16le" || n == "utf16")                { out = Encoding::Utf16LE; return true; }
    if (n == "utf16be")                                { out = Encoding::Utf16BE; return true; }
    if (n == "shiftjis" || n == "sjis" || n == "cp932"){ out = Encoding::ShiftJis; return true; }
    if (n == "gbk" || n == "cp936" || n == "gb2312")   { out = Encoding::Gbk; return true; }
    if (n == "big5" || n == "cp950")                   { out = Encoding::Big5; return true; }
    if (n == "euckr" || n == "cp949")                  { out = Encoding::EucKr; return true; }
    if (n == "windows1251" || n == "cp1251")           { out = Encoding::Windows1251; return true; }
    if (n == "windows1252" || n == "cp1252" || n == "latin1" || n == "iso88591")
                                                       { out = Encoding::Windows1252; return true; }
    return false;
}

// ── The structure ────────────────────────────────────────────────────────────
struct File {
    std::string name;   // as written, UTF-8. NOT a resolved path.
    std::string type;   // WAVE, MP3, AIFF, BINARY, MOTOROLA, FLAC ... upper case
};

struct Track {
    int         number = 0;
    bool        audio  = true;     // TRACK nn AUDIO; data tracks are kept, never played
    std::string mode;              // the word after the number, upper case
    std::string title;
    std::string performer;
    std::string songwriter;
    std::string isrc;
    std::string flags;
    // INDEX 01 is where the track starts. INDEX 00 is the start of its pregap,
    // which is stored in the audio and, by the usual rule, plays as the end of
    // the previous track. Each carries the FILE it was written under, because a
    // track may have INDEX 00 in one file and INDEX 01 in the next.
    int     file01  = -1;
    int64_t index01 = -1;          // cue frames from the start of file01
    int     file00  = -1;
    int64_t index00 = -1;
    // PREGAP and POSTGAP name silence that is NOT in the audio file. Recorded,
    // never synthesised: they do not move any boundary.
    int64_t pregap  = 0;
    int64_t postgap = 0;
    bool    has_gain = false;      // REM REPLAYGAIN_TRACK_GAIN inside the track
    float   gain_db  = 0.0f;
};

struct Sheet {
    std::string title;
    std::string performer;
    std::string songwriter;
    std::string catalog;
    std::string date;              // REM DATE as written
    int         year = 0;          // first four digit run of the date
    std::string genre;
    std::string discid;
    std::string comment;
    int         disc_number = 0;
    int         total_discs = 0;
    std::vector<File>  files;
    std::vector<Track> tracks;     // sheet order; every one has index01 >= 0
    std::vector<std::string> warnings;
    int         skipped_lines = 0; // commands that were not understood
    Encoding    encoding = Encoding::Utf8;
    bool        ok = false;        // at least one audio track
    std::string error;             // why not, for a toast
};

namespace detail {

inline void warn(Sheet& s, std::string msg) {
    if (s.warnings.size() < kMaxWarnings) s.warnings.push_back(std::move(msg));
}

inline bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\v' || c == '\f'; }

inline std::string_view trim(std::string_view v) {
    while (!v.empty() && isSpace(v.front())) v.remove_prefix(1);
    while (!v.empty() && isSpace(v.back()))  v.remove_suffix(1);
    return v;
}

inline std::string upper(std::string_view v) {
    std::string s(v);
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

// Next whitespace-delimited word, removed from the front of v.
inline std::string_view takeWord(std::string_view& v) {
    v = trim(v);
    std::size_t n = 0;
    while (n < v.size() && !isSpace(v[n])) ++n;
    std::string_view w = v.substr(0, n);
    v.remove_prefix(n);
    return w;
}

// ── UTF-8 ────────────────────────────────────────────────────────────────────
// Strict: no overlongs, no surrogates, nothing above U+10FFFF.
inline bool validUtf8(std::string_view s) {
    std::size_t i = 0;
    const std::size_t n = s.size();
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) { ++i; continue; }
        int len = 0; uint32_t cp = 0;
        if      (c >= 0xC2 && c <= 0xDF) { len = 2; cp = c & 0x1Fu; }
        else if (c >= 0xE0 && c <= 0xEF) { len = 3; cp = c & 0x0Fu; }
        else if (c >= 0xF0 && c <= 0xF4) { len = 4; cp = c & 0x07u; }
        else return false;
        if (i + static_cast<std::size_t>(len) > n) return false;
        for (int k = 1; k < len; ++k) {
            const unsigned char cc = static_cast<unsigned char>(s[i + static_cast<std::size_t>(k)]);
            if ((cc & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (cc & 0x3Fu);
        }
        if (len == 3 && (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))) return false;
        if (len == 4 && (cp < 0x10000 || cp > 0x10FFFF)) return false;
        i += static_cast<std::size_t>(len);
    }
    return true;
}

inline void appendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) out += static_cast<char>(cp);
    else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

// Decodes valid UTF-8 into code points. Call only after validUtf8.
inline std::vector<uint32_t> codepoints(std::string_view s) {
    std::vector<uint32_t> v;
    v.reserve(s.size());
    std::size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        int len = 1; uint32_t cp = c;
        if      (c >= 0xF0) { len = 4; cp = c & 0x07u; }
        else if (c >= 0xE0) { len = 3; cp = c & 0x0Fu; }
        else if (c >= 0xC0) { len = 2; cp = c & 0x1Fu; }
        for (int k = 1; k < len && i + static_cast<std::size_t>(k) < s.size(); ++k)
            cp = (cp << 6) | (static_cast<unsigned char>(s[i + static_cast<std::size_t>(k)]) & 0x3Fu);
        v.push_back(cp);
        i += static_cast<std::size_t>(len);
    }
    return v;
}

inline std::string utf16ToUtf8(std::string_view bytes, bool big_endian) {
    std::string out;
    out.reserve(bytes.size());
    const std::size_t n = bytes.size() / 2;
    auto unit = [&](std::size_t i) -> uint32_t {
        const unsigned char a = static_cast<unsigned char>(bytes[2 * i]);
        const unsigned char b = static_cast<unsigned char>(bytes[2 * i + 1]);
        return big_endian ? (static_cast<uint32_t>(a) << 8 | b)
                          : (static_cast<uint32_t>(b) << 8 | a);
    };
    for (std::size_t i = 0; i < n; ++i) {
        uint32_t u = unit(i);
        if (u >= 0xD800 && u <= 0xDBFF && i + 1 < n) {
            const uint32_t lo = unit(i + 1);
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                ++i;
            } else u = 0xFFFD;
        } else if (u >= 0xD800 && u <= 0xDFFF) u = 0xFFFD;
        appendUtf8(out, u);
    }
    return out;
}

// Windows-1252 by table. Never fails, which is what makes it the last resort.
inline std::string cp1252ToUtf8(std::string_view in) {
    static const uint16_t hi[32] = {
        0x20AC, 0x003F, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
        0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x003F, 0x017D, 0x003F,
        0x003F, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x003F, 0x017E, 0x0178
    };
    std::string out;
    out.reserve(in.size() + in.size() / 4);
    for (char ch : in) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c < 0x80)       out += static_cast<char>(c);
        else if (c < 0xA0)  appendUtf8(out, hi[c - 0x80]);
        else                appendUtf8(out, c);
    }
    return out;
}

// Strict decode of a legacy multi-byte or Cyrillic code page through the
// system: false when the bytes are not valid in it, or the system has no such
// table. Nothing is opened but the conversion itself.
inline bool decodeSystem(Encoding e, std::string_view in, std::string& out) {
    out.clear();
    if (in.empty()) return true;
#ifdef _WIN32
    unsigned cp = 0;
    switch (e) {
        case Encoding::ShiftJis:    cp = 932;  break;
        case Encoding::Gbk:         cp = 936;  break;
        case Encoding::Big5:        cp = 950;  break;
        case Encoding::EucKr:       cp = 949;  break;
        case Encoding::Windows1251: cp = 1251; break;
        default: return false;
    }
    const int n = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, in.data(),
                                      static_cast<int>(in.size()), nullptr, 0);
    if (n <= 0) return false;
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    if (MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, in.data(),
                            static_cast<int>(in.size()), w.data(), n) != n) return false;
    const int m = WideCharToMultiByte(CP_UTF8, 0, w.data(), n, nullptr, 0, nullptr, nullptr);
    if (m <= 0) return false;
    out.resize(static_cast<std::size_t>(m));
    return WideCharToMultiByte(CP_UTF8, 0, w.data(), n, out.data(), m, nullptr, nullptr) == m;
#else
    const char* name = nullptr;
    switch (e) {
        case Encoding::ShiftJis:    name = "CP932";  break;
        case Encoding::Gbk:         name = "GBK";    break;
        case Encoding::Big5:        name = "BIG5";   break;
        case Encoding::EucKr:       name = "CP949";  break;
        case Encoding::Windows1251: name = "CP1251"; break;
        default: return false;
    }
    iconv_t cd = iconv_open("UTF-8", name);
    if (cd == reinterpret_cast<iconv_t>(-1)) return false;
    std::string buf(in.size() * 4 + 16, '\0');
    char*  src  = const_cast<char*>(in.data());
    size_t left = in.size();
    char*  dst  = buf.data();
    size_t room = buf.size();
    const size_t r = iconv(cd, &src, &left, &dst, &room);
    iconv_close(cd);
    if (r == static_cast<size_t>(-1) || left != 0) return false;
    buf.resize(buf.size() - room);
    out = std::move(buf);
    return true;
#endif
}

// How much a strict decode LOOKS like text of that language. A strict decode
// that succeeds proves little: most byte soup is valid GBK. So the result is
// scored by what a real title is made of.
inline int scoreDecoded(Encoding e, std::string_view utf8) {
    // The most frequent characters of simplified and traditional Chinese. A
    // title in one of them nearly always holds a few; the other reading of the
    // same bytes nearly never does.
    static const uint32_t simp[] = {
        0x7684,0x4E00,0x662F,0x4E0D,0x4E86,0x4EBA,0x6211,0x5728,0x6709,0x4ED6,
        0x8FD9,0x4E2D,0x5927,0x6765,0x4E0A,0x56FD,0x4E2A,0x5230,0x8BF4,0x4EEC,
        0x4E3A,0x5B50,0x548C,0x4F60,0x5730,0x51FA,0x9053,0x4E5F,0x65F6,0x5E74,
        0x7231,0x5FC3,0x5929,0x60C5,0x68A6,0x6B4C,0x98CE,0x82B1,0x6708,0x96E8 };
    static const uint32_t trad[] = {
        0x7684,0x4E00,0x662F,0x4E0D,0x4E86,0x4EBA,0x6211,0x5728,0x6709,0x4ED6,
        0x9019,0x4E2D,0x5927,0x4F86,0x4E0A,0x570B,0x500B,0x5230,0x8AAA,0x5011,
        0x70BA,0x5B50,0x548C,0x4F60,0x5730,0x51FA,0x9053,0x4E5F,0x6642,0x5E74,
        0x611B,0x5FC3,0x5929,0x60C5,0x5922,0x6B4C,0x98A8,0x82B1,0x6708,0x96E8 };
    auto common = [](const uint32_t* t, std::size_t n, uint32_t cp) {
        for (std::size_t i = 0; i < n; ++i) if (t[i] == cp) return true;
        return false;
    };
    int score = 0;
    for (uint32_t cp : codepoints(utf8)) {
        if (cp < 0x80) continue;
        if (cp == 0xFFFD || (cp >= 0xE000 && cp <= 0xF8FF)) { score -= 6; continue; } // not text
        if (cp >= 0x80 && cp < 0xA0) { score -= 6; continue; }                       // C1 controls
        const bool kana    = cp >= 0x3040 && cp <= 0x30FF;
        const bool hangul  = cp >= 0xAC00 && cp <= 0xD7AF;
        const bool han     = cp >= 0x4E00 && cp <= 0x9FFF;
        const bool cjkpunc = (cp >= 0x3000 && cp <= 0x303F) || (cp >= 0xFF01 && cp <= 0xFF60);
        const bool halfkana = cp >= 0xFF61 && cp <= 0xFF9F;
        switch (e) {
            case Encoding::ShiftJis:
                if (kana) score += 4; else if (han) score += 1; else if (cjkpunc) score += 1;
                else if (halfkana) score -= 3; else score -= 1;
                break;
            case Encoding::EucKr:
                if (hangul) score += 4; else if (han || cjkpunc) score += 1; else score -= 1;
                break;
            case Encoding::Gbk:
                if (han) score += common(simp, sizeof(simp) / sizeof(simp[0]), cp) ? 4 : 1;
                else if (cjkpunc) score += 1; else score -= 1;
                break;
            case Encoding::Big5:
                if (han) score += common(trad, sizeof(trad) / sizeof(trad[0]), cp) ? 4 : 1;
                else if (cjkpunc) score += 1; else score -= 1;
                break;
            default: break;
        }
    }
    return score;
}

// Bytes >= 0x80 that sit next to another such byte, against all of them.
// East Asian text is nearly all pairs. Western text has its accents alone
// between ASCII letters.
inline void highByteShape(std::string_view s, std::size_t& high, std::size_t& paired,
                          std::size_t& letters) {
    high = paired = letters = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c >= 0x80) {
            ++high; ++letters;
            const bool prev = i > 0 && static_cast<unsigned char>(s[i - 1]) >= 0x80;
            const bool next = i + 1 < s.size() && static_cast<unsigned char>(s[i + 1]) >= 0x80;
            if (prev || next) ++paired;
        } else if (std::isalpha(c)) ++letters;
    }
}

// Only the text that carries names matters for the guess: the quoted strings.
// Command words are ASCII in every encoding and would only dilute the score.
inline std::string quotedParts(std::string_view s) {
    std::string out;
    bool in = false;
    for (char c : s) {
        if (c == '"') { in = !in; out += ' '; continue; }
        if (c == '\n' || c == '\r') { in = false; out += ' '; continue; }
        if (in) out += c;
    }
    return out;
}

inline Encoding detectLegacy(std::string_view bytes) {
    std::string sample = quotedParts(bytes);
    bool any_high = false;
    for (char c : sample) if (static_cast<unsigned char>(c) >= 0x80) { any_high = true; break; }
    if (!any_high) sample.assign(bytes);            // unquoted titles: use it all

    std::size_t high = 0, paired = 0, letters = 0;
    highByteShape(sample, high, paired, letters);
    if (high == 0) return Encoding::Windows1252;

    const double pair_ratio = static_cast<double>(paired) / static_cast<double>(high);
    if (pair_ratio >= 0.5) {
        static const Encoding cand[] = { Encoding::ShiftJis, Encoding::Gbk,
                                         Encoding::Big5, Encoding::EucKr };
        int best = 0; bool found = false; Encoding pick = Encoding::Windows1252;
        for (Encoding e : cand) {
            std::string dec;
            if (!decodeSystem(e, sample, dec)) continue;
            const int sc = scoreDecoded(e, dec);
            if (sc > best) { best = sc; pick = e; found = true; }
        }
        if (found) return pick;
        // Runs of high bytes that are no East Asian text: Cyrillic is the usual
        // case. Its letters are 0xC0 to 0xFF in Windows-1251.
        std::size_t cyr = 0;
        for (char c : sample) if (static_cast<unsigned char>(c) >= 0xC0) ++cyr;
        std::string dec;
        if (cyr * 10 >= high * 8 && high * 4 >= letters && decodeSystem(Encoding::Windows1251, sample, dec))
            return Encoding::Windows1251;
    }
    return Encoding::Windows1252;
}

// Bytes to UTF-8. `forced` skips the guess. The result is always valid UTF-8.
inline std::string decodeText(std::string_view bytes, Encoding& used, const Encoding* forced) {
    auto has = [&](std::initializer_list<unsigned char> bom) {
        if (bytes.size() < bom.size()) return false;
        std::size_t i = 0;
        for (unsigned char b : bom)
            if (static_cast<unsigned char>(bytes[i++]) != b) return false;
        return true;
    };
    if (has({0xEF, 0xBB, 0xBF})) {
        bytes.remove_prefix(3);
        if (validUtf8(bytes)) { used = Encoding::Utf8; return std::string(bytes); }
    } else if (has({0xFF, 0xFE})) {
        used = Encoding::Utf16LE; return utf16ToUtf8(bytes.substr(2), false);
    } else if (has({0xFE, 0xFF})) {
        used = Encoding::Utf16BE; return utf16ToUtf8(bytes.substr(2), true);
    }
    if (forced) {
        used = *forced;
        switch (*forced) {
            case Encoding::Utf8:
                if (validUtf8(bytes)) return std::string(bytes);
                break;                                   // not UTF-8 after all: fall to the guess
            case Encoding::Utf16LE: return utf16ToUtf8(bytes, false);
            case Encoding::Utf16BE: return utf16ToUtf8(bytes, true);
            case Encoding::Windows1252: return cp1252ToUtf8(bytes);
            default: {
                std::string dec;
                if (decodeSystem(*forced, bytes, dec) && validUtf8(dec)) return dec;
                break;
            }
        }
    }
    // UTF-16 without a mark: a NUL in every second byte of ASCII text.
    if (bytes.size() >= 8) {
        std::size_t even0 = 0, odd0 = 0;
        const std::size_t probe = std::min<std::size_t>(bytes.size() & ~std::size_t(1), 512);
        for (std::size_t i = 0; i < probe; ++i)
            if (bytes[i] == '\0') { if (i & 1) ++odd0; else ++even0; }
        if (odd0 * 4 >= probe && even0 * 16 < probe) { used = Encoding::Utf16LE; return utf16ToUtf8(bytes, false); }
        if (even0 * 4 >= probe && odd0 * 16 < probe) { used = Encoding::Utf16BE; return utf16ToUtf8(bytes, true); }
    }
    if (validUtf8(bytes)) { used = Encoding::Utf8; return std::string(bytes); }
    const Encoding e = detectLegacy(bytes);
    if (e != Encoding::Windows1252) {
        std::string dec;
        if (decodeSystem(e, bytes, dec) && validUtf8(dec)) { used = e; return dec; }
    }
    used = Encoding::Windows1252;
    return cp1252ToUtf8(bytes);
}

// One value as it will be stored: no control characters, trimmed, capped on a
// code point boundary.
inline std::string cleanField(std::string_view v) {
    std::string s;
    s.reserve(std::min(v.size(), kMaxFieldBytes));
    for (char c : v) {
        const unsigned char u = static_cast<unsigned char>(c);
        s += (u < 0x20 || u == 0x7F) ? ' ' : c;
    }
    std::string_view t = trim(s);
    if (t.size() > kMaxFieldBytes) {
        std::size_t n = kMaxFieldBytes;
        while (n > 0 && (static_cast<unsigned char>(t[n]) & 0xC0) == 0x80) --n;
        t = t.substr(0, n);
    }
    return std::string(t);
}

// The argument of TITLE, PERFORMER and the like: the text between the first
// and the LAST quote of the line, so a title that itself holds quotes survives
// (they are not escaped in the wild), or the whole rest when unquoted.
inline std::string textArg(std::string_view rest) {
    rest = trim(rest);
    if (!rest.empty() && rest.front() == '"') {
        const std::size_t last = rest.rfind('"');
        if (last > 0) return cleanField(rest.substr(1, last - 1));
        return cleanField(rest.substr(1));               // no closing quote
    }
    return cleanField(rest);
}

// mm:ss:ff to cue frames. Minutes may have any number of digits (a long image
// passes 99), seconds are below 60 and frames below 75. "mm:ss" is accepted
// with ff = 0. False for anything else.
inline bool parseTime(std::string_view v, int64_t& frames) {
    v = trim(v);
    int64_t part[3] = {0, 0, 0};
    int np = 0; std::size_t i = 0;
    while (np < 3) {
        std::size_t digits = 0; int64_t val = 0;
        while (i < v.size() && v[i] >= '0' && v[i] <= '9') {
            if (digits >= 7) return false;
            val = val * 10 + (v[i] - '0'); ++i; ++digits;
        }
        if (digits == 0) return false;
        part[np++] = val;
        if (i < v.size() && v[i] == ':') { ++i; continue; }
        break;
    }
    if (i != v.size() || np < 2) return false;
    if (part[0] > kMaxMinutes || part[1] >= 60 || part[2] >= kCueFramesPerSecond) return false;
    frames = (part[0] * 60 + part[1]) * kCueFramesPerSecond + part[2];
    return true;
}

inline bool parseInt(std::string_view v, int& out, int max_value) {
    v = trim(v);
    if (v.empty() || v.size() > 6) return false;
    int n = 0;
    for (char c : v) {
        if (c < '0' || c > '9') return false;
        n = n * 10 + (c - '0');
    }
    if (n > max_value) return false;
    out = n;
    return true;
}

inline int yearOf(const std::string& date) {
    int run = 0, val = 0;
    for (std::size_t i = 0; i <= date.size(); ++i) {
        const bool d = i < date.size() && date[i] >= '0' && date[i] <= '9';
        if (d) { val = val * 10 + (date[i] - '0'); ++run; continue; }
        if (run == 4 && val >= 1000) return val;
        run = 0; val = 0;
    }
    return 0;
}

inline bool parseGain(std::string_view v, float& db) {
    v = trim(v);
    std::size_t i = 0;
    if (i < v.size() && (v[i] == '+' || v[i] == '-')) ++i;
    std::size_t digits = 0; bool dot = false;
    while (i < v.size() && ((v[i] >= '0' && v[i] <= '9') || (v[i] == '.' && !dot))) {
        if (v[i] == '.') dot = true; else ++digits;
        ++i;
    }
    if (digits == 0 || i > 12) return false;
    double val = 0.0, scale = 1.0; bool neg = false, frac = false;
    for (std::size_t k = 0; k < i; ++k) {
        const char c = v[k];
        if (c == '-') neg = true;
        else if (c == '+') {}
        else if (c == '.') frac = true;
        else if (frac) { scale /= 10.0; val += (c - '0') * scale; }
        else val = val * 10.0 + (c - '0');
    }
    if (val > 60.0) return false;
    db = static_cast<float>(neg ? -val : val);
    return true;
}

} // namespace detail

// ── The parser ───────────────────────────────────────────────────────────────
// `text` is UTF-8. Lines end in LF, CRLF or CR.
inline Sheet parseUtf8(std::string_view text) {
    using namespace detail;
    Sheet s;
    if (text.size() > kMaxSheetBytes) {
        s.error = "cue sheet is too large";
        return s;
    }
    int  cur_file  = -1;
    bool in_track  = false;
    bool track_cap = false;

    std::size_t pos = 0;
    while (pos <= text.size()) {
        std::size_t eol = pos;
        while (eol < text.size() && text[eol] != '\n' && text[eol] != '\r') ++eol;
        std::string_view line = text.substr(pos, eol - pos);
        pos = eol + 1;
        if (eol < text.size() && text[eol] == '\r' && pos < text.size() && text[pos] == '\n') ++pos;
        if (eol >= text.size()) pos = text.size() + 1;

        if (line.size() > kMaxLineBytes) {
            line = line.substr(0, kMaxLineBytes);
            warn(s, "a line longer than 4096 bytes was cut");
        }
        // A NUL has no place in a sheet; whatever follows it on the line is dropped.
        if (const std::size_t z = line.find('\0'); z != std::string_view::npos) line = line.substr(0, z);
        line = trim(line);
        if (line.empty()) continue;

        std::string_view rest = line;
        const std::string cmd = upper(takeWord(rest));
        Track* t = (in_track && !s.tracks.empty()) ? &s.tracks.back() : nullptr;

        if (cmd == "REM") {
            const std::string key = upper(takeWord(rest));
            const std::string val = textArg(rest);
            if (key == "DATE" || key == "YEAR") {
                if (!t) { s.date = val; s.year = yearOf(val); }
            } else if (key == "GENRE")   { if (!t) s.genre = val; }
            else if (key == "DISCID")    { if (!t) s.discid = val; }
            else if (key == "COMMENT")   { if (!t) s.comment = val; }
            else if (key == "DISCNUMBER") { int n = 0; if (parseInt(val, n, 999)) s.disc_number = n; }
            else if (key == "TOTALDISCS") { int n = 0; if (parseInt(val, n, 999)) s.total_discs = n; }
            else if (key == "REPLAYGAIN_TRACK_GAIN") {
                float db = 0.0f;
                if (t && parseGain(val, db)) { t->has_gain = true; t->gain_db = db; }
            }
            continue;                                   // every other REM is a comment
        }
        if (cmd == "FILE") {
            rest = trim(rest);
            std::string name, type;
            if (!rest.empty() && rest.front() == '"') {
                const std::size_t last = rest.rfind('"');
                if (last > 0) {
                    name = cleanField(rest.substr(1, last - 1));
                    type = upper(trim(rest.substr(last + 1)));
                } else name = cleanField(rest.substr(1));
            } else {
                // Unquoted: the last word is the type when it is a known one.
                const std::size_t sp = rest.find_last_of(" \t");
                if (sp != std::string_view::npos) {
                    const std::string w = upper(trim(rest.substr(sp + 1)));
                    if (w == "WAVE" || w == "MP3" || w == "AIFF" || w == "FLAC" ||
                        w == "BINARY" || w == "MOTOROLA") {
                        type = w;
                        name = cleanField(rest.substr(0, sp));
                    }
                }
                if (name.empty()) name = cleanField(rest);
            }
            if (name.empty()) { warn(s, "FILE without a name"); cur_file = -1; continue; }
            if (s.files.size() >= kMaxFiles) { warn(s, "more than 999 FILE lines"); cur_file = -1; continue; }
            s.files.push_back({ std::move(name), std::move(type) });
            cur_file = static_cast<int>(s.files.size()) - 1;
            continue;
        }
        if (cmd == "TRACK") {
            int num = 0;
            const std::string_view nw = takeWord(rest);
            const std::string mode = upper(takeWord(rest));
            if (!parseInt(nw, num, 999)) {
                warn(s, "TRACK without a usable number");
                in_track = false;
                continue;
            }
            if (s.tracks.size() >= kMaxTracks) {
                if (!track_cap) { warn(s, "more than 999 tracks"); track_cap = true; }
                in_track = false;
                continue;
            }
            Track nt;
            nt.number = num;
            nt.mode   = mode;
            nt.audio  = mode.empty() || mode == "AUDIO";
            s.tracks.push_back(std::move(nt));
            in_track = true;
            continue;
        }
        if (cmd == "INDEX") {
            int idx = 0; int64_t fr = 0;
            const std::string_view iw = takeWord(rest);
            if (!t) { ++s.skipped_lines; continue; }
            if (!parseInt(iw, idx, 99) || !parseTime(rest, fr)) {
                warn(s, "track " + std::to_string(t->number) + ": INDEX that can not be read");
                continue;
            }
            if (idx == 0) {
                if (t->index00 < 0) { t->index00 = fr; t->file00 = cur_file; }
            } else if (idx == 1) {
                if (t->index01 < 0) { t->index01 = fr; t->file01 = cur_file; }
            }
            // INDEX 02 and up divide a track; they are not track boundaries.
            continue;
        }
        if (cmd == "TITLE")      { (t ? t->title : s.title) = textArg(rest); continue; }
        if (cmd == "PERFORMER")  { (t ? t->performer : s.performer) = textArg(rest); continue; }
        if (cmd == "SONGWRITER") { (t ? t->songwriter : s.songwriter) = textArg(rest); continue; }
        if (cmd == "CATALOG")    { s.catalog = textArg(rest); continue; }
        if (cmd == "ISRC")       { if (t) t->isrc = textArg(rest); continue; }
        if (cmd == "FLAGS")      { if (t) t->flags = upper(textArg(rest)); continue; }
        if (cmd == "PREGAP" || cmd == "POSTGAP") {
            int64_t fr = 0;
            if (t && parseTime(rest, fr)) (cmd == "PREGAP" ? t->pregap : t->postgap) = fr;
            continue;
        }
        if (cmd == "CDTEXTFILE") continue;              // named, never opened
        ++s.skipped_lines;
    }

    // ── Settle what was read ────────────────────────────────────────────────
    std::vector<Track> kept;
    kept.reserve(s.tracks.size());
    for (Track& t : s.tracks) {
        if (t.index01 < 0 && t.index00 >= 0) {
            // No INDEX 01: the only mark there is has to be the start.
            t.index01 = t.index00; t.file01 = t.file00;
            t.index00 = -1;        t.file00 = -1;
            warn(s, "track " + std::to_string(t.number) + ": no INDEX 01, INDEX 00 used");
        }
        if (t.index01 < 0) {
            warn(s, "track " + std::to_string(t.number) + ": no INDEX, left out");
            continue;
        }
        bool dup = false;
        for (const Track& k : kept) if (k.number == t.number) { dup = true; break; }
        if (dup) {
            warn(s, "track number " + std::to_string(t.number) + " twice, second left out");
            continue;
        }
        kept.push_back(std::move(t));
    }
    s.tracks = std::move(kept);
    if (s.skipped_lines > 0)
        warn(s, std::to_string(s.skipped_lines) + " line(s) not understood");

    bool any_audio = false;
    for (const Track& t : s.tracks) if (t.audio) { any_audio = true; break; }
    if (!any_audio) {
        s.error = s.tracks.empty() ? "no tracks in the cue sheet" : "no audio tracks in the cue sheet";
        return s;
    }
    s.ok = true;
    return s;
}

// Bytes of unknown encoding. `forced` names the encoding when the user set one.
inline Sheet parse(std::string_view bytes, const Encoding* forced = nullptr) {
    if (bytes.size() > kMaxSheetBytes) {
        Sheet s;
        s.error = "cue sheet is too large";
        return s;
    }
    Encoding used = Encoding::Utf8;
    const std::string text = detail::decodeText(bytes, used, forced);
    Sheet s = parseUtf8(text);
    s.encoding = used;
    return s;
}

} // namespace cue
