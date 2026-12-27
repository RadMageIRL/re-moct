// WavLength.h - the length of a WAV file from its own header, for the files that TagLib
// measures wrongly: RF64 and BW64, whose sizes are 64-bit because the file is larger than
// 4 GB, and RIFF files whose data size was never filled in.
#pragma once

#include "PortUtil.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>

namespace wavlen {

struct Info {
    bool     riff = false;                  // RIFF: the form that TagLib can also write
    bool     plain = false;                 // RIFF with the size of its audio in the header
    uint64_t bytes = 0;                     // of audio
    uint32_t rate = 0, byte_rate = 0;
    int      channels = 0;
    long long ms() const { return byte_rate ? (long long)(bytes / byte_rate * 1000 + bytes % byte_rate * 1000 / byte_rate) : 0; }
};

// False when the file is not a WAV file or has no audio.
inline bool read(const std::string& path, Info& out) {
    out = {};
    FILE* f = port::fopenUtf8(path, "rb");
    if (!f) return false;
#ifdef _WIN32
    auto seek = [f](uint64_t to, int from) { return _fseeki64(f, (long long)to, from) == 0; };
    auto tell = [f] { return (long long)_ftelli64(f); };
#else
    auto seek = [f](uint64_t to, int from) { return fseeko(f, (off_t)to, from) == 0; };
    auto tell = [f] { return (long long)ftello(f); };
#endif
    auto le = [](const uint8_t* p, int n) { uint64_t v = 0; while (n--) v = (v << 8) | p[n]; return v; };
    uint8_t h[24];
    bool ok = false;
    const long long end = seek(0, SEEK_END) ? tell() : -1;
    if (end > 12 && seek(0, SEEK_SET) && std::fread(h, 1, 12, f) == 12 && std::memcmp(h + 8, "WAVE", 4) == 0 &&
        (std::memcmp(h, "RIFF", 4) == 0 || std::memcmp(h, "RF64", 4) == 0 || std::memcmp(h, "BW64", 4) == 0)) {
        out.riff = h[1] == 'I';
        const uint64_t size = (uint64_t)end;
        uint64_t long_data = 0;
        for (uint64_t at = 12; at + 8 <= size && seek(at, SEEK_SET) && std::fread(h, 1, 8, f) == 8;) {
            uint64_t len = le(h + 4, 4);
            const uint64_t body = at + 8;
            if (std::memcmp(h, "ds64", 4) == 0 && len >= 24) {
                if (std::fread(h, 1, 24, f) != 24) break;
                long_data = le(h + 8, 8);
            } else if (std::memcmp(h, "fmt ", 4) == 0 && len >= 16) {
                if (std::fread(h, 1, 16, f) != 16) break;
                out.channels = (int)le(h + 2, 2);
                out.rate = (uint32_t)le(h + 4, 4);
                const uint64_t rate = (uint64_t)out.rate * le(h + 12, 2);
                out.byte_rate = rate <= UINT32_MAX ? (uint32_t)rate : 0;
            } else if (std::memcmp(h, "data", 4) == 0) {
                out.plain = out.riff && len != 0xFFFFFFFFu;
                if (len == 0xFFFFFFFFu) len = long_data ? long_data : size - body;
                out.bytes = std::min(len, size - body);
                ok = out.byte_rate > 0 && out.bytes > 0;
                break;
            }
            at = body + len + (len & 1);
        }
    }
    std::fclose(f);
    return ok;
}

} // namespace wavlen
