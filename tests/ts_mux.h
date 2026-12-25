// ts_mux.h: a small MPEG-TS writer for the tests. One audio track, optionally an ID3 track.
#pragma once
#include "TsAudio.h"
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>
struct TsMux {
    using Bytes = std::vector<uint8_t>;
    int type = 0x0F, audio_pid = 0x101, id3_pid = 0x102, pmt_pid = 0x100;
    size_t pes_size = 2000;
    bool tables = true, bad_crc = false, pes_length = true, extra_video = true;
    int cc[3] = {0, 0, 0};
    static void crc(Bytes& s) { const uint32_t c = ts::crc32(s.data(), s.size()); for (int k = 24; k >= 0; k -= 8) s.push_back((uint8_t)(c >> k)); }
    static Bytes packet(int pid, bool start, int cc, const uint8_t* d, size_t& n) {      // takes what fits, pads with an adaptation field
        Bytes p = {0x47, (uint8_t)((start ? 0x40 : 0) | pid >> 8), (uint8_t)pid, 0};
        const size_t take = std::min<size_t>(n, 184), pad = 184 - take;
        p[3] = (uint8_t)((pad ? 0x30 : 0x10) | (cc & 15));
        if (pad) { p.push_back((uint8_t)(pad - 1)); if (pad > 1) { p.push_back(0); p.insert(p.end(), pad - 2, 0xFF); } }
        p.insert(p.end(), d, d + take); n = take; return p;
    }
    void put(Bytes& out, int pid, int& c, const Bytes& unit) {
        for (size_t at = 0; at < unit.size();) { size_t n = unit.size() - at; const Bytes p = packet(pid, at == 0, c++, unit.data() + at, n); out.insert(out.end(), p.begin(), p.end()); at += n; }
    }
    static Bytes section(Bytes body, bool bad) {                                          // body: table id, two length bytes, rest
        const size_t len = body.size() - 3 + 4; body[1] = (uint8_t)(0xB0 | len >> 8); body[2] = (uint8_t)len; crc(body); if (bad) body.back() ^= 1;
        body.insert(body.begin(), 0); while (body.size() < 184) body.push_back(0xFF); return body;
    }
    Bytes pes(int id, const uint8_t* d, size_t n) const {
        const size_t len = n + 8; Bytes p = {0, 0, 1, (uint8_t)id, (uint8_t)(pes_length ? len >> 8 : 0), (uint8_t)(pes_length ? len : 0), 0x80, 0x80, 5, 0x21, 0, 1, 0, 1};
        p.insert(p.end(), d, d + n); return p;
    }
    Bytes segment(const Bytes& audio, const Bytes& id3 = {}) {
        Bytes out; int t = 0;
        if (tables) {
            put(out, 0, t, section({0x00, 0, 0, 0, 1, 0xC1, 0, 0, 0, 1, (uint8_t)(0xE0 | pmt_pid >> 8), (uint8_t)pmt_pid}, false)); t = 0;
            Bytes m = {0x02, 0, 0, 0, 1, 0xC1, 0, 0, 0xE1, 0x01, 0xF0, 0};
            auto es = [&](int ty, int pid) { for (int x : {ty, 0xE0 | pid >> 8, pid & 255, 0xF0, 0}) m.push_back((uint8_t)x); };
            if (extra_video) es(0x1B, 0x1FF);
            es(type, audio_pid); if (!id3.empty()) es(0x15, id3_pid);
            put(out, pmt_pid, t, section(m, bad_crc));
        }
        if (!id3.empty()) put(out, id3_pid, cc[1], pes(0xBD, id3.data(), id3.size()));
        for (size_t at = 0; at < audio.size(); at += pes_size) {
            put(out, audio_pid, cc[0], pes(0xC0, audio.data() + at, std::min(pes_size, audio.size() - at)));
            if (extra_video) { const Bytes v(150, 0x55); put(out, 0x1FF, cc[2], pes(0xE0, v.data(), v.size())); }
        }
        return out;
    }
};
