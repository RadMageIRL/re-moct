#pragma once
#include "CdIdentity.h"
#include <string>
#include <vector>
#include <utility>
#include <cctype>    // deinvertArtist's tolower
#include <algorithm>
#include <cstdint>
#include <ctime>
#include "UnicodeWidth.h"
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

// ─── Thread-safe localtime ────────────────────────────────────────────────────
// std::localtime returns a pointer into a shared static buffer and is not
// thread-safe. This fills caller-owned storage instead. Returns false on failure.
inline bool localtimeSafe(std::time_t t, std::tm& out) {
#ifdef _WIN32
    return ::localtime_s(&out, &t) == 0;
#else
    return ::localtime_r(&t, &out) != nullptr;
#endif
}

// ─── Filesystem-safe path component ──────────────────────────────────────────
// One path COMPONENT (a file or directory name), never a full path: strips the
// characters Windows forbids (superset of POSIX) plus control bytes, and the
// trailing dots/spaces Windows silently drops. Empty in -> "Unknown" so a
// caller can never produce a nameless file. Moved verbatim from
// CDRipper::sanitizePath (stream-record R1) so StreamRecorder can share it
// without linking CDRipper's TU into tests; CDRipper::sanitizePath delegates.
inline std::string sanitizePathComponent(const std::string& s) {
    static const std::string ill = R"(\/:*?"<>|)";
    std::string o; o.reserve(s.size());
    for (unsigned char c : s)
        o += (c < 32 || ill.find((char)c) != std::string::npos) ? '_' : (char)c;
    while (!o.empty() && (o.back()=='.'||o.back()==' ')) o.pop_back();
    return o.empty() ? "Unknown" : o;
}

// ─── Article de-inversion ─────────────────────────────────────────────────────
// "Surname, The" -> "The Surname" for cleaner scrobble/tag metadata. Strict:
// only fires when the ENTIRE tail after the last comma is a bare article
// (the/a/an), so real comma-containing names ("Tyler, The Creator",
// "Earth, Wind & Fire") are left untouched. Deliberately does NOT transform
// "Lastname, Firstname" - too ambiguous to guess safely. Moved verbatim from
// the UIManager file-static (stream-record R2) so StreamRecorder's
// parseNowPlaying applies the same rule to filenames AND tags.
inline std::string deinvertArtist(const std::string& a) {
    auto pos = a.rfind(',');
    if (pos == std::string::npos || pos == 0) return a;
    std::string head = a.substr(0, pos);
    std::string tail = a.substr(pos + 1);
    size_t ts = tail.find_first_not_of(" \t");
    if (ts == std::string::npos) return a;             // nothing after the comma
    tail = tail.substr(ts);
    while (!head.empty() && (head.back() == ' ' || head.back() == '\t')) head.pop_back();
    if (head.empty()) return a;
    std::string low = tail;
    for (auto& c : low) c = (char)std::tolower((unsigned char)c);
    if (low == "the" || low == "a" || low == "an")
        return tail + " " + head;                      // preserve article casing
    return a;
}

// ─── Junk-metadata gate ───────────────────────────────────────────────────────
// Real radio tracks (e.g. "Sia - Unstoppable") pass; ad/station-break markers
// and empty/Unknown fields are dropped. Heuristic by nature - extend the
// marker list as new junk patterns turn up. Note the "live" check is an EXACT
// match on the whole title (the "<station> - LIVE" floor - which is also how
// iHeart's Song/Ad/Live state machine surfaces ad breaks host-side, so for
// iHeart this gate is structural, not heuristic), sparing songs like "Live and
// Let Die". Moved verbatim from the UIManager file-static (ad-aware slice) so
// the scrobbler and StreamRecorder's ad classification share one vocabulary.
inline bool looksLikeRealTrack(const std::string& artist, const std::string& track) {
    auto lower = [](std::string s) {
        for (auto& c : s) c = (char)std::tolower((unsigned char)c);
        return s;
    };
    std::string a = lower(artist), t = lower(track);
    if (a.empty() || t.empty()) return false;
    if (a == "unknown" || t == "unknown" ||
        a == "unknown artist" || a == "unknown_artist") return false;
    if (t == "live") return false;   // "<station> - LIVE" floor (exact match; spares songs like "Live and Let Die")
    static const char* junk[] = {
        "ad|", "ad |", "commercial break", "commercial-break",
        "advertisement", "station id", "station-id", "spot block", "spotblock",
        "song_spot=", "spotinstanceid=", "text=\""          // iHeart's raw attribute lists
    };
    for (const char* j : junk)
        if (a.find(j) != std::string::npos || t.find(j) != std::string::npos)
            return false;
    return true;
}

// Canonical track identity for scrobble dedup. iHeart sometimes relabels the SAME
// song mid-play with a different EXTINF string - moving the featured artist between
// the artist and title fields and/or changing spacing, e.g.:
//     "Pink Pantheress / Zara Larsson - Stateside"
//     "PinkPantheress - Stateside + Zara Larsson"
// Raw-string comparison reads those as two tracks and re-arms now-playing/scrobble.
// We collapse both to the same identity by: lowercasing the combined artist+title,
// splitting on featuring/separator markers into name-chunks, stripping every chunk
// to bare alphanumerics (so "pink pantheress" == "pinkpantheress"), then sorting the
// chunks (so field position doesn't matter) and joining. Identical sets -> same id.
inline std::string normTrackId(const std::string& artist, const std::string& track) {
    std::string blob = artist + " - " + track;
    for (auto& c : blob) c = (char)std::tolower((unsigned char)c);

    // Replace separator/featuring markers with a sentinel newline. Longest first so
    // multi-char markers win over their substrings.
    static const char* seps[] = {
        " featuring ", " feat. ", " feat ", " ft. ", " ft ", " with ",
        "(featuring ", "(feat. ", "(feat ", "(ft. ", "(ft ",
        " vs. ", " vs ", " x ", " - ", " / ", " + ", " & ",
        "/", "+", "&", ",", "(", ")", "[", "]"
    };
    for (const char* s : seps) {
        std::string from = s;
        size_t pos = 0;
        while ((pos = blob.find(from, pos)) != std::string::npos) {
            blob.replace(pos, from.size(), "\n");
            pos += 1;
        }
    }

    // Split on the sentinel; reduce each chunk to bare [a-z0-9].
    std::vector<std::string> chunks;
    size_t i = 0;
    while (i <= blob.size()) {
        size_t e = blob.find('\n', i);
        if (e == std::string::npos) e = blob.size();
        std::string c;
        for (size_t k = i; k < e; ++k)
            if (std::isalnum((unsigned char)blob[k])) c += blob[k];
        if (!c.empty()) chunks.push_back(c);
        i = e + 1;
    }
    std::sort(chunks.begin(), chunks.end());

    std::string id;
    for (const auto& c : chunks) { id += c; id += '|'; }
    return id;
}

// A title that arrived with bytes nobody could read carries U+FFFD. It is good enough to
// look at, not to be sent to a listening history.
inline bool hasDamagedText(const std::string& s) { return s.find("\xEF\xBF\xBD") != std::string::npos; }

// ─── Wide string conversion ───────────────────────────────────────────────────
// Windows: MultiByteToWideChar (UTF-16, the baseline - astral glyphs become
// surrogate pairs; the terminal folds them to '?', accepted in lessons.md).
// Linux: a straight codepoint decode further down (after utf8_next) - wchar_t
// is UTF-32 there, so the ncursesw wide-draw path gets one wchar_t per glyph.
#ifdef _WIN32
inline std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    if (!w.empty() && w.back() == 0) w.pop_back();
    return w;
}
#endif

// ─── CD track path detection ──────────────────────────────────────────────────
// Synthetic CD path format: "<spec>:CD Track NN" - "F:CD Track 01" on Windows
// (single drive letter), "sr0:CD Track 01" on Linux (SG_IO device, slice 6).
// <spec> is the drive key: 1+ chars, no ':'. The "CD Track " tag is anchored
// right after the first colon and the suffix must be digits only, so a real path
// that merely contains the substring - e.g. "D:\Music\Best CD Tracks\01.flac" -
// never matches. Generalizing from the old index-1 colon (colon-delimited spec)
// is behavior-identical for every Windows single-char drive.
//
// This is a place in a DRIVE, a row of the disc that is loaded. A CD track that was
// added to the playlist names its DISC instead (CdIdentity.h).
inline bool isLoadedCDPath(const std::string& p) {
    auto colon = p.find(':');
    if (colon == std::string::npos || colon == 0) return false;  // need a non-empty spec
    size_t tag = colon + 1;
    if (p.compare(tag, 9, "CD Track ") != 0) return false;       // tag right after ':'
    size_t digits = tag + 9;
    if (digits >= p.size()) return false;                        // need >= 1 digit
    for (size_t i = digits; i < p.size(); ++i)
        if (p[i] < '0' || p[i] > '9') return false;              // digits-only track number
    return true;
}

// Either kind of CD track. For everything that asks "is this no file?".
inline bool isCDTrackPath(const std::string& p) { return isLoadedCDPath(p) || cdid::isPath(p); }

// Internet-radio playlist entry: stored verbatim as an http(s):// URL (see
// PlaylistManager::addStream). Used to keep streams out of file-only machinery
// (the crossfade preloader) and out of saved playlists.
inline bool isStreamPath(const std::string& p) {
    return p.rfind("http://", 0) == 0 || p.rfind("https://", 0) == 0;
}

// Returns the 1-based track number encoded in a synthetic CD path
// ("<letter>:CD Track NN"), or -1 if `p` is not a row of a loaded disc. Never throws -
// isLoadedCDPath() guarantees a digits-only suffix, and the try/catch guards the
// pathological overflow case. Use this instead of a raw find("CD Track ")+stoi,
// which throws std::invalid_argument on real paths that merely contain the
// substring (and std::terminate when that happens on a worker thread).
inline int cdTrackNumber(const std::string& p) {
    if (!isLoadedCDPath(p)) return -1;
    auto pos = p.find("CD Track ");
    try { return std::stoi(p.substr(pos + 9)); }   // digits begin right after "CD Track "
    catch (...) { return -1; }
}

// Parse drive spec ("D" on Windows, "sr0" on Linux) and track number from a CD
// path. Returns false if not a valid CD path. (Colon-delimited spec - identical
// to the old single-char parse for every Windows drive letter.)
inline bool parseCDPath(const std::string& p, std::string& drive, int& track_num) {
    if (!isLoadedCDPath(p)) return false;
    drive = p.substr(0, p.find(':'));
    auto pos = p.find("CD Track ");
    try { track_num = std::stoi(p.substr(pos + 9)); }
    catch (...) { return false; }
    return true;
}

// ─── The display fold ────────────────────────────────────────────────────────
// THE CONTRACT. For each codepoint, in order:
//
//   1. REJECT    - bytes that are not a well-formed UTF-8 sequence become one
//                  '?', and scanning resumes at the NEXT BYTE.
//   2. NORMALIZE - a codepoint in the table below becomes its ASCII equivalent,
//                  which may be the empty string.
//   3. PASS      - everything else is emitted verbatim.
//
// BYTE LENGTH IS NEVER A CRITERION. That one sentence is the whole rule, and it
// is exactly what the previous version got wrong: it passed 2-byte sequences
// through and replaced every 3- and 4-byte sequence with '?', so 水田直志 drew
// as "????" on a line where Björk came through intact.
//
// It was right when it was written. The fold predates the wide draw path by one
// day (b17bc0f 2026-06-18 vs 6cb4544 2026-06-19) and the column-aware helpers by
// ten (341719f 2026-06-28); back then the narrow draw functions could not decode
// UTF-8 at all and '?' was the honest output. Both have been untrue for months.
//
// What it normalizes is TYPOGRAPHY - characters that exist to look right in
// print, mapped to the ASCII a terminal can always show, with no loss of
// linguistic content. "Don’t" -> "Don't" is the same word.
//
// What it no longer touches is LANGUAGE. Accented Latin letters used to be
// stripped by a hand-written list of seventeen (é->e, ü->u) that never covered
// ö, ñ, å or ř - so "Müller" lost its umlaut on a line where "Ångström" kept
// both of its. That list is gone. A letter keeps its diacritic, whatever the
// letter, on the same screen that now shows CJK, Cyrillic and Greek.
//
// DISPLAY ONLY, and that is load-bearing. Identity and outbound paths take the
// RAW string: the library index stores tags unfolded (LibraryIndex.h), the CD
// scrobble path reads the raw MBRelease (UIManager::updateScrobbler), and
// LocalFileSource / StreamSource keep raw text so the scrobblers, the OS media
// card, Discord and the tag editor get what the tag actually says. Folding on
// the way IN is lossy; this is the lossy end and nothing downstream of it is.
inline std::string foldForDisplay(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) { out += s[i++]; continue; }   // ASCII verbatim, controls included

        // Strict decode. Malformed input yields '?' and advances ONE byte, so a
        // bad sequence can never swallow the good text following it.
        uint32_t cp; size_t n; uint32_t min_cp;
        if      ((c & 0xE0) == 0xC0) { n = 2; cp = c & 0x1F; min_cp = 0x80;    }
        else if ((c & 0xF0) == 0xE0) { n = 3; cp = c & 0x0F; min_cp = 0x800;   }
        else if ((c & 0xF8) == 0xF0) { n = 4; cp = c & 0x07; min_cp = 0x10000; }
        else { out += '?'; ++i; continue; }                   // stray continuation / bad lead
        if (i + n > s.size()) { out += '?'; ++i; continue; }  // truncated tail
        bool ok = true;
        for (size_t j = 1; j < n; ++j) {
            unsigned char cc = (unsigned char)s[i + j];
            if ((cc & 0xC0) != 0x80) { ok = false; break; }   // bad continuation
            cp = (cp << 6) | (cc & 0x3F);
        }
        // Overlong forms, surrogate halves and out-of-range values are not
        // well-formed UTF-8 either. The old length rule rejected them only as a
        // side effect of their byte count; now that length decides nothing they
        // must be rejected ON PURPOSE, or invalid bytes reach the terminal - and,
        // since this text also feeds the scrobblers, the wire.
        if (!ok || cp < min_cp || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
            out += '?'; ++i; continue;
        }

        switch (cp) {
            // ── quotes and primes ─────────────────────────────────────────────
            case 0x2018: case 0x2019: case 0x201A: case 0x201B: out += '\''; break;
            case 0x2032:                                        out += '\''; break;  // prime
            case 0x201C: case 0x201D: case 0x201E: case 0x201F: out += '"';  break;
            case 0x2033:                                        out += '"';  break;  // double prime
            // ── dash / hyphen variants ────────────────────────────────────────
            // All of them, not just U+2013/U+2014: the look-alikes used to fall
            // through to the '?' catch-all (the "Prep-School" -> "Prep?School" bug).
            case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014:
            case 0x2015: case 0x2212: case 0x00AD:              out += '-'; break;
            case 0x2026: out += '.'; break;                                          // ellipsis
            case 0x2022: out += '*'; break;                                          // bullet
            // ── space variants -> plain space; zero-width forms are dropped ────
            // U+3000 is the ideographic space: punctuation, not a letter, so it
            // normalizes with the rest of them even now that CJK passes through.
            case 0x00A0: case 0x2002: case 0x2003: case 0x2009: case 0x200A:
            case 0x202F: case 0x205F: case 0x3000:              out += ' '; break;
            case 0x200B: case 0x200C: case 0x200D: case 0xFEFF: break;               // zero-width
            // ── ligatures ─────────────────────────────────────────────────────
            case 0x0153: out += "oe"; break;
            case 0x0152: out += "OE"; break;
            case 0x00E6: out += "ae"; break;
            case 0x00C6: out += "AE"; break;
            // ── everything else is language: verbatim ─────────────────────────
            default: out.append(s, i, n); break;
        }
        i += n;
    }
    return out;
}

// ─── Column-aware UTF-8 text measurement (terminal display width) ─────────────
// Self-contained: codepoint display columns independent of the platform wcwidth
// (UCRT's wchar_t is 16-bit and its wcwidth unreliable; this keeps the Linux port
// byte-identical too). Width is 0 for combining/zero-width marks, 2 for East-Asian
// wide glyphs and most emoji, 1 otherwise. These power column-correct truncation,
// padding and marquee scrolling feeding the wide ncurses API. They do NOT fold at
// all - foldForDisplay normalizes typography, these preserve every codepoint.

// Decode one UTF-8 codepoint at s[i], advancing i past it. Malformed bytes return
// the raw byte as a codepoint and advance by one, so callers always make progress.
inline uint32_t utf8_next(const std::string& s, size_t& i) {
    unsigned char c = (unsigned char)s[i];
    if (c < 0x80) { ++i; return c; }
    uint32_t cp; size_t n;
    if      ((c & 0xE0) == 0xC0) { cp = c & 0x1F; n = 2; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; n = 3; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; n = 4; }
    else { ++i; return c; }                          // stray continuation / invalid lead
    if (i + n > s.size()) { ++i; return c; }          // truncated tail → lead as raw byte
    for (size_t j = 1; j < n; ++j) {
        unsigned char cc = (unsigned char)s[i + j];
        if ((cc & 0xC0) != 0x80) { ++i; return c; }   // bad continuation → lead as raw byte
        cp = (cp << 6) | (cc & 0x3F);
    }
    i += n;
    return cp;
}

// ─── Legacy 8-bit text rescue ────────────────────────────────────────────────
// A .m3u or .pls written by an older tool on Windows is CP1252, not UTF-8, so an
// accented filename inside it is a raw high byte. That matters far beyond
// display: std::filesystem::path built from a narrow string is decoded as UTF-8
// on Windows, and INVALID UTF-8 makes it THROW ("Illegal byte sequence") - from
// the plain constructor and from fs::exists(s, ec) alike, because the conversion
// runs before the error code applies. A single legacy playlist line was enough
// to throw straight out of the loaders. Valid UTF-8 is never touched by these,
// so a modern playlist round-trips byte-for-byte.

// True when every byte participates in a well-formed UTF-8 sequence. Rejects
// overlong forms, surrogates and out-of-range codepoints as well as bad framing,
// because those are exactly what a mislabelled 8-bit file produces.
inline bool isValidUtf8(const std::string& s) {
    for (size_t i = 0; i < s.size(); ) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) { ++i; continue; }
        size_t n; uint32_t cp; uint32_t min_cp;
        if      ((c & 0xE0) == 0xC0) { n = 2; cp = c & 0x1F; min_cp = 0x80; }
        else if ((c & 0xF0) == 0xE0) { n = 3; cp = c & 0x0F; min_cp = 0x800; }
        else if ((c & 0xF8) == 0xF0) { n = 4; cp = c & 0x07; min_cp = 0x10000; }
        else return false;                                   // stray continuation / invalid lead
        if (i + n > s.size()) return false;                  // truncated
        for (size_t j = 1; j < n; ++j) {
            unsigned char cc = (unsigned char)s[i + j];
            if ((cc & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (cc & 0x3F);
        }
        if (cp < min_cp) return false;                       // overlong
        if (cp > 0x10FFFF) return false;                     // out of range
        if (cp >= 0xD800 && cp <= 0xDFFF) return false;      // surrogate half
        ++i; i += n - 1;
    }
    return true;
}

// CP1252 -> UTF-8. Bytes 0x00-0x7F and 0xA0-0xFF map to the same codepoint
// (the latter being Latin-1); 0x80-0x9F is the Windows-specific block that holds
// the smart quotes and dashes legacy files are full of. The five positions
// CP1252 leaves undefined map to U+FFFD rather than vanishing, so the result is
// always valid UTF-8 and never silently shortens a filename.
inline std::string cp1252_to_utf8(const std::string& s) {
    static const uint16_t k80_9F[32] = {
        0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
        0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD,
        0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178
    };
    std::string out;
    out.reserve(s.size() + s.size() / 4);
    for (unsigned char c : s) {
        uint32_t cp = (c < 0x80) ? c : (c < 0xA0 ? k80_9F[c - 0x80] : c);
        if (cp < 0x80) { out += (char)cp; }
        else if (cp < 0x800) {
            out += (char)(0xC0 | (cp >> 6));
            out += (char)(0x80 | (cp & 0x3F));
        } else {
            out += (char)(0xE0 | (cp >> 12));
            out += (char)(0x80 | ((cp >> 6) & 0x3F));
            out += (char)(0x80 | (cp & 0x3F));
        }
    }
    return out;
}

// The one call sites use: leave valid UTF-8 exactly as it is, rescue the rest.
// Deliberately not a guess between encodings - CP1252 is the ANSI codepage these
// files come from, and a wrong-but-valid glyph beats a crash or a dropped track.
inline std::string ensure_utf8(const std::string& s) {
    return isValidUtf8(s) ? s : cp1252_to_utf8(s);
}

// Linux twin of utf8_to_wide (see the Windows version above): wchar_t is
// UTF-32 here, so one decoded codepoint per wchar_t - the ncursesw wide-draw
// path gets whole glyphs with no surrogate handling needed.
#ifndef _WIN32
inline std::wstring utf8_to_wide(const std::string& s) {
    std::wstring w;
    w.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) w += (wchar_t)utf8_next(s, i);
    return w;
}
#endif

// Display columns for one codepoint. The table must agree with whatever draws the
// text: when it does not, every column after the character is off by one. Windows
// is PDCursesMod's PDC_wcwidth, Linux the terminal's wcwidth (width_table_test
// compares against both). Below U+0300 there are no marks and nothing is wide.
inline int cpWidth(uint32_t cp) {
    if (cp < 32 || (cp >= 0x7F && cp < 0xA0)) return 0;          // NUL and C0/C1 controls
    if (cp < 0x300) return 1;
    if (inWidthRanges(kZeroWidth, cp))   return 0;
    if (inWidthRanges(kDoubleWidth, cp)) return 2;
    return 1;                                                    // includes Nerd Font PUA (1 cell)
}

// Total display columns of a UTF-8 string.
inline int dispWidth(const std::string& s) {
    int w = 0; size_t i = 0;
    while (i < s.size()) w += cpWidth(utf8_next(s, i));
    return w;
}

// Number of UTF-8 codepoints in s (malformed bytes count as one each). Used to size
// a marquee cycle in codepoints when the caller drives its own scroll offset.
inline int cpCount(const std::string& s) {
    int n = 0; size_t i = 0;
    while (i < s.size()) { utf8_next(s, i); ++n; }
    return n;
}

// Truncate to at most `cols` display columns on a codepoint boundary. A wide glyph
// that would straddle the limit is dropped (result is then one column short).
inline std::string truncateToWidth(const std::string& s, int cols) {
    if (cols <= 0) return {};
    std::string out; int w = 0; size_t i = 0;
    while (i < s.size()) {
        size_t start = i;
        int cw = cpWidth(utf8_next(s, i));
        if (w + cw > cols) break;
        out.append(s, start, i - start);
        w += cw;
    }
    return out;
}

// Keep the RIGHTMOST `cols` display columns (codepoint-aligned). A wide glyph that
// would straddle the left cut is dropped (result is then one column short). Used by
// the tag editor's live edit field, which shows the tail of an overflowing value.
inline std::string truncateToWidthRight(const std::string& s, int cols) {
    if (cols <= 0) return {};
    if (dispWidth(s) <= cols) return s;
    std::vector<std::pair<size_t,size_t>> cps;   // (byte offset, byte length) per codepoint
    std::vector<int> w;
    { size_t i = 0; while (i < s.size()) { size_t a = i; int cw = cpWidth(utf8_next(s, i));
                                           cps.push_back({a, i - a}); w.push_back(cw); } }
    int acc = 0; size_t start = s.size();
    for (int k = (int)cps.size() - 1; k >= 0; --k) {
        if (acc + w[(size_t)k] > cols) break;
        acc += w[(size_t)k];
        start = cps[(size_t)k].first;
    }
    return s.substr(start);
}

// Truncate to `cols`, then pad with spaces to EXACTLY `cols` display columns.
inline std::string padToWidth(const std::string& s, int cols) {
    if (cols <= 0) return {};
    std::string out = truncateToWidth(s, cols);
    int w = dispWidth(out);
    if (w < cols) out.append((size_t)(cols - w), ' ');
    return out;
}

// Column-aware marquee: exactly `cols` display columns of `s` starting at codepoint
// scroll position `off`, wrapping past a 3-space gap, never splitting a codepoint.
// If `s` already fits in `cols`, it is simply padded. A wide glyph landing on the
// right edge is rendered as a space so the field width stays exact.
inline std::string scrollToWidth(const std::string& s, int cols, int off) {
    if (cols <= 0) return {};
    if (dispWidth(s) <= cols) return padToWidth(s, cols);
    const std::string ring = s + "   ";
    std::vector<std::pair<size_t,size_t>> cps;   // (byte offset, byte length) per codepoint
    std::vector<int> cw;
    { size_t i = 0; while (i < ring.size()) { size_t a = i; int w = cpWidth(utf8_next(ring, i));
                                              cps.push_back({a, i - a}); cw.push_back(w); } }
    const int ncp = (int)cps.size();
    if (ncp == 0) return std::string((size_t)cols, ' ');
    int start = ((off % ncp) + ncp) % ncp;
    // A combining mark belongs to the character before it. Starting on one would put
    // the accent on whatever is drawn to the left of this field.
    while (cw[(size_t)start] == 0 && start + 1 < ncp) ++start;
    std::string out; int w = 0, idx = start, stepped = 0;
    while ((w < cols || cw[(size_t)idx] == 0) && stepped < ncp) {
        if (w + cw[(size_t)idx] > cols) { out += ' '; ++w; break; }   // wide glyph on right edge
        else { out.append(ring, cps[(size_t)idx].first, cps[(size_t)idx].second); w += cw[(size_t)idx]; }
        idx = (idx + 1) % ncp; ++stepped;
    }
    if (w < cols) out.append((size_t)(cols - w), ' ');
    return out;
}
