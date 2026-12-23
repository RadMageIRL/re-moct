#pragma once
// ─── Typed text: from getch() values to an edited UTF-8 string ───────────────
// Every one-line field in the UI goes through here: the tag editor, the input bar
// (go to, playlist names, every search) and the MusicBrainz fields. The rule they
// share: the string is valid UTF-8 after every key, whatever was typed or deleted.
//
// Pure: no curses, so the tests can drive both platforms' key values anywhere.

#include "StringUtils.h"
#include <algorithm>
#include <cstdint>
#include <string>

namespace textin {

// How getch() delivers a typed character.
//   Bytes:     ncurses hands over UTF-8 one byte per call; 256 and up are key codes.
//   Codepoint: PDCursesMod hands over the whole character; its key codes sit in the
//              private use area.
enum class Keys { Bytes, Codepoint };
#if defined(REMOCT_PDCURSES)
inline constexpr Keys kNativeKeys = Keys::Codepoint;
#else
inline constexpr Keys kNativeKeys = Keys::Bytes;
#endif

class Decoder {
public:
    explicit Decoder(Keys k = kNativeKeys) : keys_(k) {}

    // The finished character as UTF-8, or empty: a control or function key, or a
    // character that is not complete yet. Broken byte sequences are dropped whole.
    std::string feed(int ch) {
        if (keys_ == Keys::Codepoint) {
            const bool priv = ch >= 0xE000 && ch <= 0xF8FF;       // function keys
            const bool surr = ch >= 0xD800 && ch <= 0xDFFF;
            if (ch < 32 || (ch >= 0x7F && ch < 0xA0) || priv || surr || ch > 0x10FFFF) return {};
            return encode((uint32_t)ch);
        }
        if (ch < 0x80 || ch > 0xFF) {
            pending_.clear();
            return ch >= 32 && ch < 0x7F ? std::string(1, (char)ch) : std::string();
        }
        if ((ch & 0xC0) != 0x80) {                                // a new first byte
            pending_.clear();
            need_ = ch >= 0xF0 ? 4 : ch >= 0xE0 ? 3 : 2;
        } else if (pending_.empty()) {
            return {};                                            // middle of a lost one
        }
        pending_ += (char)ch;
        if (pending_.size() < need_) return {};
        std::string whole;
        whole.swap(pending_);
        if (!isValidUtf8(whole)) return {};
        size_t i = 0;
        return utf8_next(whole, i) < 0xA0 ? std::string() : whole;   // C1 controls
    }

    void reset() { pending_.clear(); }

private:
    static std::string encode(uint32_t cp) {
        std::string s;
        if (cp < 0x80) return std::string(1, (char)cp);
        if (cp < 0x800) s += (char)(0xC0 | (cp >> 6));
        else {
            if (cp < 0x10000) s += (char)(0xE0 | (cp >> 12));
            else { s += (char)(0xF0 | (cp >> 18)); s += (char)(0x80 | ((cp >> 12) & 0x3F)); }
            s += (char)(0x80 | ((cp >> 6) & 0x3F));
        }
        s += (char)(0x80 | (cp & 0x3F));
        return s;
    }

    Keys        keys_;
    std::string pending_;
    size_t      need_ = 0;
};

// ── Editing ──────────────────────────────────────────────────────────────────
// `cur` is a byte offset into the string. These keep it on a character boundary and
// repair one that is not (the string may have been replaced from outside).

inline bool isTail(const std::string& s, size_t i) {
    return i < s.size() && ((unsigned char)s[i] & 0xC0) == 0x80;
}

inline size_t clampCursor(const std::string& s, int cur) {
    size_t c = cur < 0 ? 0 : (size_t)cur;
    if (c > s.size()) c = s.size();
    while (c > 0 && isTail(s, c)) --c;
    return c;
}

// One step right: the character and the combining marks that sit on it.
inline size_t nextChar(const std::string& s, size_t c) {
    if (c >= s.size()) return s.size();
    utf8_next(s, c);
    while (c < s.size()) {
        size_t n = c;
        if (cpWidth(utf8_next(s, n)) != 0) break;
        c = n;
    }
    return c;
}

// The start of the codepoint before c.
inline size_t prevCodepoint(const std::string& s, size_t c) {
    if (c == 0) return 0;
    do --c; while (c > 0 && isTail(s, c));
    return c;
}

// One step left, over the marks and the character they sit on.
inline size_t prevChar(const std::string& s, size_t c) {
    while (c > 0) {
        c = prevCodepoint(s, c);
        size_t n = c;
        if (cpWidth(utf8_next(s, n)) != 0) break;
    }
    return c;
}

// max_bytes keeps a field's size limit without ever storing half a character.
inline bool insert(std::string& s, int& cur, const std::string& what, size_t max_bytes = 0) {
    const size_t c = clampCursor(s, cur);
    cur = (int)c;
    if (what.empty() || (max_bytes && s.size() + what.size() > max_bytes)) return false;
    s.insert(c, what);
    cur = (int)(c + what.size());
    return true;
}

// Backspace takes back one typed codepoint, so a wrong accent can be corrected
// without retyping its letter. Delete removes the whole character: leaving its marks
// would move them onto the character before.
inline bool backspace(std::string& s, int& cur) {
    const size_t c = clampCursor(s, cur), p = prevCodepoint(s, c);
    s.erase(p, c - p);
    cur = (int)p;
    return p != c;
}
inline bool del(std::string& s, int& cur) {
    const size_t c = clampCursor(s, cur), n = nextChar(s, c);
    s.erase(c, n - c);
    cur = (int)c;
    return n != c;
}
inline void left (const std::string& s, int& cur) { cur = (int)prevChar(s, clampCursor(s, cur)); }
inline void right(const std::string& s, int& cur) { cur = (int)nextChar(s, clampCursor(s, cur)); }

// ── Drawing ──────────────────────────────────────────────────────────────────
struct View {
    std::string text;        // exactly `cols` columns
    std::string under;       // the character at the cursor, or a space at the end
    int         col = 0;     // the cursor's column within the field
};

// The part of s that keeps the cursor visible in a field `cols` columns wide.
inline View view(const std::string& s, int cur, int cols) {
    View v;
    v.under = " ";
    if (cols <= 0) return v;
    size_t c = clampCursor(s, cur);
    // A letter typed in front of loose marks takes them on: draw the cursor after them.
    for (size_t m = c; m < s.size() && cpWidth(utf8_next(s, m)) == 0; ) c = m;
    const size_t n = nextChar(s, c);
    const int under_w = n > c ? dispWidth(s.substr(c, n - c)) : 1;
    size_t from = 0;
    while (from < c && dispWidth(s.substr(from, c - from)) + under_w > cols) from = std::min(nextChar(s, from), c);
    v.col  = dispWidth(s.substr(from, c - from));
    v.text = padToWidth(s.substr(from), cols);
    if (n > c && v.col + under_w <= cols) v.under = s.substr(c, n - c);
    return v;
}

}  // namespace textin
