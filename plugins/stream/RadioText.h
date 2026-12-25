#pragma once
// A station title as clean UTF-8. ICY names no encoding, so titles arrive as UTF-8, as
// Latin-1 / Windows-1252, or cut off in the middle of a character. The title is shown,
// scrobbled and used for file names, so broken text must stop here.
//
// Valid UTF-8 comes out as it went in, whatever the script. Encodings that cannot be told
// apart from Windows-1252 (KOI8-R, Shift-JIS and others) come out as valid but wrong text.

#include "StringUtils.h"
#include <string>

inline std::string radioText(std::string s) {
    if (!isValidUtf8(s)) {
        // How much of it is well-formed UTF-8 beyond ASCII? One such character in Latin-1
        // text is a rare accident, so a majority means UTF-8 with damage.
        size_t good = 0, bad = 0;
        std::string fixed;
        for (size_t i = 0; i < s.size();) {
            const unsigned char c = (unsigned char)s[i];
            const size_t n = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
            if (n && i + n <= s.size() && isValidUtf8(s.substr(i, n))) {
                fixed.append(s, i, n);
                good += n > 1;
                i += n;
                continue;
            }
            ++bad;
            bool cut = n > 1 && i + n > s.size();              // the title ends inside a character
            for (size_t k = i + 1; cut && k < s.size(); ++k) cut = ((unsigned char)s[k] & 0xC0) == 0x80;
            if (cut) break;
            fixed += "\xEF\xBF\xBD";                            // U+FFFD
            ++i;
        }
        s = good >= bad ? fixed : cp1252_to_utf8(s);
    }
    std::string out;                                           // no control characters: they move the cursor
    for (size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c == 0x7F) { if (!out.empty() && out.back() != ' ') out += ' '; continue; }
        if (c == 0xC2 && i + 1 < s.size() && (unsigned char)s[i + 1] < 0xA0) { ++i; continue; }
        out += s[i];
    }
    while (!out.empty() && out.back() == ' ' && !s.empty() && s.back() != ' ') out.pop_back();
    return out;
}
