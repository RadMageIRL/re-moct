#pragma once
// "Artist - Title" out of a Vorbis comment block, which is what Ogg Vorbis, Opus and FLAC
// all carry. Pure; every length is checked.

#include <cstddef>
#include <cstdint>
#include <string>

namespace oggc {

inline std::string title(const uint8_t* p, size_t n) {
    size_t at = 0;
    auto num = [&](uint32_t& v) {
        if (n - at < 4) return false;
        v = (uint32_t)p[at] | (uint32_t)p[at + 1] << 8 | (uint32_t)p[at + 2] << 16 | (uint32_t)p[at + 3] << 24;
        at += 4;
        return true;
    };
    uint32_t len = 0, count = 0;
    if (!num(len) || len > n - at) return {};
    at += len;                                                  // the encoder's name
    if (!num(count)) return {};
    std::string artist, name;
    while (count-- && num(len) && len <= n - at) {
        const std::string c((const char*)p + at, len < 4096 ? len : 4096);   // a cover image can be large
        at += len;
        const size_t eq = c.find('=');
        if (eq == std::string::npos) continue;
        std::string k = c.substr(0, eq);
        for (char& x : k) if (x >= 'a' && x <= 'z') x = (char)(x - 32);
        std::string* to = k == "ARTIST" ? &artist : k == "TITLE" ? &name : nullptr;
        if (to && to->empty()) *to = c.substr(eq + 1);
    }
    return artist.empty() ? name : name.empty() ? artist : artist + " - " + name;
}

} // namespace oggc
