// Id3NowPlaying.h - now-playing text from the ID3 tags in front of an HLS segment.
//
// A packed-audio segment starts with one or more ID3v2 tags back to back. The
// first normally holds only the HLS timestamp, and the song sits in a later one.
// This header reads the tags, picks one label for the segment, and decides when
// that label may replace the one on screen. Pure: no network, threads or logging.
//
// WHICH TAG WINS, within one segment:
//   1. title and artist together. Between two of them the later wins: ID3v2.4
//      (structure, 3.2) lets a later tag override an earlier one, and in a stream
//      later also means newer.
//   2. a real title without an artist. An artist that came in a tag of its own is
//      joined to it.
//   3. a generic label ("LIVE", "On Air") or an artist alone.
//   Empty, damaged and timestamp-only tags take no part and clear nothing.
//
// WHEN IT REPLACES THE LABEL ON SCREEN:
//   Rules 1 and 2 at once, except that a bare title never strips the artist from
//   the same song already shown. Rule 3 is shown at once only when there is no
//   song to lose. Over a song it has to be confirmed by a second segment with no
//   song in it, so a stray LIVE cannot blank a track and a break can still end one.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace id3np {

inline constexpr int kMaxTags = 8;   // per segment; real streams send two

struct Fields { std::string title, artist; };

// Total length of the tag at p including its header, or 0 when there is none. The
// value is what the tag CLAIMS and can be larger than what is there.
inline size_t tagLength(const uint8_t* p, size_t left) {
    if (left < 10 || std::memcmp(p, "ID3", 3) != 0) return 0;
    const size_t body = ((size_t)(p[6] & 0x7f) << 21) | ((size_t)(p[7] & 0x7f) << 14) |
                        ((size_t)(p[8] & 0x7f) << 7)  |  (size_t)(p[9] & 0x7f);
    const bool footer = p[3] == 4 && (p[5] & 0x10) != 0;
    return 10 + body + (footer ? 10 : 0);
}

inline void putCodepoint(std::string& out, uint32_t u) {
    if (u < 0x20 || (u >= 0x7f && u < 0xa0)) { if (u == '\t' || u == '\n' || u == '\r') out += ' '; return; }
    if (u < 0x80) { out += (char)u; return; }
    if (u < 0x800) { out += (char)(0xC0 | (u >> 6)); }
    else {
        if (u < 0x10000) out += (char)(0xE0 | (u >> 12));
        else { out += (char)(0xF0 | (u >> 18)); out += (char)(0x80 | ((u >> 12) & 0x3F)); }
        out += (char)(0x80 | ((u >> 6) & 0x3F));
    }
    out += (char)(0x80 | (u & 0x3F));
}

// ID3v2 text frame body (encoding byte + text) to valid UTF-8, first value only.
// Bytes that are not valid in the declared encoding become U+FFFD: the label is
// scrobbled and names recorded files, so it must not carry broken UTF-8 onward.
inline std::string decodeText(const uint8_t* d, size_t n) {
    std::string out;
    if (n < 2) return out;
    const uint8_t enc = d[0], *s = d + 1;
    const size_t m = n - 1;
    if (enc == 1 || enc == 2) {                                   // UTF-16, BOM or BE
        size_t i = 0; bool le = false;
        if (m >= 2 && ((s[0] == 0xFF && s[1] == 0xFE) || (s[0] == 0xFE && s[1] == 0xFF))) { le = s[0] == 0xFF; i = 2; }
        auto unit = [&](size_t k) { return (uint32_t)(le ? s[k] | (s[k + 1] << 8) : (s[k] << 8) | s[k + 1]); };
        for (; i + 1 < m; i += 2) {
            uint32_t u = unit(i);
            if (u == 0) break;
            if (u >= 0xD800 && u <= 0xDFFF) {
                const uint32_t lo = (u < 0xDC00 && i + 3 < m) ? unit(i + 2) : 0;
                if (lo >= 0xDC00 && lo <= 0xDFFF) { u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00); i += 2; }
                else u = 0xFFFD;
            }
            putCodepoint(out, u);
        }
        return out;
    }
    if (enc != 3) {                                               // ISO-8859-1, or an unknown byte
        for (size_t i = 0; i < m && s[i]; ++i) putCodepoint(out, s[i]);
        return out;
    }
    for (size_t i = 0; i < m && s[i];) {                          // UTF-8, checked
        const uint8_t c = s[i];
        const int len = c < 0x80 ? 1 : (c >= 0xC2 && c < 0xE0) ? 2 : (c >= 0xE0 && c < 0xF0) ? 3 : (c >= 0xF0 && c < 0xF5) ? 4 : 0;
        uint32_t u = len == 1 ? c : len == 2 ? c & 0x1Fu : len == 3 ? c & 0x0Fu : c & 0x07u;
        bool ok = len > 0 && i + (size_t)len <= m;
        for (int k = 1; ok && k < len; ++k) { ok = (s[i + (size_t)k] & 0xC0) == 0x80; u = (u << 6) | (s[i + (size_t)k] & 0x3Fu); }
        ok = ok && !(len == 3 && u < 0x800) && !(len == 4 && (u < 0x10000 || u > 0x10FFFF)) && !(u >= 0xD800 && u <= 0xDFFF);
        putCodepoint(out, ok ? u : 0xFFFD);
        i += ok ? (size_t)len : 1;
    }
    return out;
}

// TIT2 and TPE1 of one tag. Stops at the first frame that does not fit, and keeps
// what was read before it.
inline Fields parseTag(const uint8_t* tag, size_t len) {
    Fields f;
    const size_t claimed = tagLength(tag, len);
    if (!claimed) return f;
    const int ver = tag[3];
    if (ver != 3 && ver != 4) return f;                           // 2.2 has another frame layout
    const bool footer = ver == 4 && (tag[5] & 0x10) != 0;
    const size_t whole = claimed - (footer ? 10 : 0);
    std::vector<uint8_t> b(tag + 10, tag + (whole < len ? whole : len));
    auto unsync = [](std::vector<uint8_t>& v) {                   // FF 00 -> FF
        size_t w = 0;
        for (size_t r = 0; r < v.size(); ++r) { v[w++] = v[r]; if (v[r] == 0xFF && r + 1 < v.size() && v[r + 1] == 0) ++r; }
        v.resize(w);
    };
    const bool tagUnsync = (tag[5] & 0x80) != 0;
    if (tagUnsync && ver == 3) unsync(b);
    auto be = [&](size_t p, bool safe) {
        uint32_t v = 0;
        for (size_t k = 0; k < 4; ++k) v = safe ? (v << 7) | (b[p + k] & 0x7fu) : (v << 8) | b[p + k];
        return (size_t)v;
    };
    size_t pos = 0;
    if (tag[5] & 0x40) {                                          // extended header
        if (b.size() < 4) return f;
        pos = be(0, ver == 4) + (ver == 4 ? 0 : 4);               // 2.4 counts its own four bytes
    }
    while (pos <= b.size() && b.size() - pos >= 10) {
        const uint8_t* h = b.data() + pos;
        if (h[0] == 0) break;                                     // padding
        const size_t size = be(pos + 4, ver == 4);
        pos += 10;
        if (size > b.size() - pos) break;
        const bool title = !std::memcmp(h, "TIT2", 4), artist = !std::memcmp(h, "TPE1", 4);
        const uint8_t fl = h[9];
        const bool opaque = ver == 4 ? (fl & 0x0C) != 0 : (fl & 0xC0) != 0;   // compressed or encrypted
        if ((title || artist) && !opaque) {
            size_t skip = ver == 4 ? ((fl & 0x40) ? 1u : 0u) + ((fl & 0x01) ? 4u : 0u) : ((fl & 0x20) ? 1u : 0u);
            if (skip > size) skip = size;
            std::vector<uint8_t> t(b.begin() + (std::ptrdiff_t)(pos + skip), b.begin() + (std::ptrdiff_t)(pos + size));
            if (ver == 4 && (tagUnsync || (fl & 0x02))) unsync(t);
            (title ? f.title : f.artist) = decodeText(t.data(), t.size());
        }
        pos += size;
    }
    return f;
}

inline std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(' ');
    return a == std::string::npos ? std::string() : s.substr(a, s.find_last_not_of(' ') - a + 1);
}

// Text that names no track. Compared whole, without case or surrounding marks, so
// "LIVE", "[Live]" and "On Air" match and "Live Forever" does not.
inline std::string plainWords(const std::string& s) {
    static const char* const marks = " ()[]{}<>*.-_~|/";
    const size_t a = s.find_first_not_of(marks);
    if (a == std::string::npos) return {};                        // nothing but marks
    std::string k = s.substr(a, s.find_last_not_of(marks) - a + 1);
    for (char& c : k) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
    return k;
}
inline bool isUnknownArtist(const std::string& s) {
    const std::string k = plainWords(s);
    return k.empty() || k == "unknown" || k == "unknown artist" || k == "no artist" || k == "n/a";
}
inline bool isGeneric(const std::string& s) {
    const std::string k = plainWords(s);
    for (std::string_view g : { "", "live", "live stream", "livestream", "live radio", "live broadcast", "on air",
                                "now playing", "unknown", "unknown title", "untitled", "no title", "n/a" })
        if (k == g) return true;
    return isUnknownArtist(s);
}

struct Pick {
    enum Kind { None, Generic, Ambiguous, Song } kind = None;
    std::string title, artist;
    std::string label() const {
        return artist.empty() ? title : title.empty() ? artist : artist + " - " + title;
    }
};

inline Pick choose(const std::vector<Fields>& tags) {
    Pick full, bare, weak;
    std::string loneArtist;
    for (const Fields& raw : tags) {
        Pick p;
        p.title = trim(raw.title); p.artist = trim(raw.artist);
        if (p.title.empty() && p.artist.empty()) continue;
        const bool realTitle  = !p.title.empty()  && !isGeneric(p.title);
        // Live is also a band, so as an artist it only counts as generic when the
        // title says nothing either.
        const bool realArtist = !p.artist.empty() && !isUnknownArtist(p.artist) && (realTitle || !isGeneric(p.artist));
        if (!realArtist) p.artist.clear();
        if (realTitle) { p.kind = Pick::Song; (p.artist.empty() ? bare : full) = p; }
        else if (p.title.empty() && realArtist) loneArtist = p.artist;
        // A real artist with a title like "Live" or "Unknown" may still be a song.
        else if (!p.title.empty()) { p.kind = realArtist ? Pick::Ambiguous : Pick::Generic; weak = p; }
    }
    if (full.kind == Pick::Song) return full;
    if (bare.kind == Pick::Song) { bare.artist = loneArtist; return bare; }
    if (weak.kind != Pick::None) return weak;
    if (!loneArtist.empty()) { weak.kind = Pick::Ambiguous; weak.artist = loneArtist; }
    return weak;
}

// Holds the shown label across segments. Call offer() once per segment, with an
// empty Pick when the segment had no text. Returns true when label() changed.
class LabelHold {
public:
    void reset() { *this = LabelHold(); }
    const std::string& label() const { return label_; }

    bool offer(const Pick& p) {
        if (p.kind == Pick::Song) {
            pending_ = Pick();
            if (song_ && p.artist.empty() && p.title == shown_.title) return false;   // same song, artist missing
            return show(p, true);
        }
        if (p.kind == Pick::None) {
            // A tag may be sent only once, when it changes. An ambiguous label that
            // nothing contradicts is therefore confirmed by the next segment.
            if (pending_.kind != Pick::Ambiguous) return false;
            const Pick q = pending_;
            return show(q, false);
        }
        if (song_ && pending_.kind == Pick::None) {
            pending_ = p;
            return false;
        }
        return show(p, false);
    }

private:
    bool show(const Pick& p, bool song) {
        shown_ = p; song_ = song; pending_ = Pick();
        if (p.label() == label_) return false;
        label_ = p.label();
        return true;
    }
    Pick shown_, pending_;
    bool song_ = false;
    std::string label_;
};

}  // namespace id3np
