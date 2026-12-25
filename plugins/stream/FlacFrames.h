#pragma once
// FLAC from a stream that cannot be rewound (RFC 9639). A FLAC frame says in its own header
// how many channels, bits and samples it has, and depends on no other frame. So the stream
// is cut into whole frames, each one proven by its checksum, and each is decoded alone with
// the FLAC decoder that miniaudio already brings. A damaged frame costs itself, and a new
// sample rate or channel count needs nothing special.

#include "FrameSync.h"
#include "OggComments.h"
#include "miniaudio.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace flac {

struct Info { uint32_t rate = 0, bits = 0; };                   // from STREAMINFO, for frames that refer to it
struct Head { uint32_t block = 0, rate = 0, channels = 0, bits = 0; size_t len = 0; bool variable = false; };

inline uint8_t crc8(const uint8_t* p, size_t n) {
    uint8_t c = 0;
    while (n--) { c ^= *p++; for (int k = 0; k < 8; ++k) c = (uint8_t)(c << 1 ^ (c & 0x80 ? 7 : 0)); }
    return c;
}
inline uint16_t crc16(uint16_t c, uint8_t b) {
    struct T { uint16_t v[256]; T() { for (int i = 0; i < 256; ++i) { uint16_t x = (uint16_t)(i << 8); for (int k = 0; k < 8; ++k) x = (uint16_t)(x << 1 ^ (x & 0x8000 ? 0x8005 : 0)); v[i] = x; } } };
    static const T t;
    return (uint16_t)(c << 8 ^ t.v[(uint8_t)(c >> 8) ^ b]);
}

// 1: a valid header. 0: more bytes are needed. -1: no header.
inline int parse(const uint8_t* p, size_t n, const Info& info, Head& h) {
    if (n < 1) return 0;
    if (p[0] != 0xFF) return -1;
    if (n < 2) return 0;
    if ((p[1] & 0xFE) != 0xF8) return -1;
    if (n < 5) return 0;
    const int bs = p[2] >> 4, sr = p[2] & 15, ch = p[3] >> 4, bp = p[3] >> 1 & 7;
    if (bs == 0 || sr == 15 || ch > 10 || bp == 3 || (p[3] & 1)) return -1;
    size_t at = 4;
    int more = p[4] < 0x80 ? 0 : -1;                            // the frame number, coded like UTF-8
    for (int k = 1; more < 0 && k <= 6; ++k) if (p[4] >= (0xFF00 >> (k + 1) & 0xFF) && p[4] < (0xFF00 >> (k + 2) & 0xFF)) more = k;
    if (more < 0) return -1;
    const size_t whole = at + 1 + (size_t)more + (bs == 6 ? 1 : bs == 7 ? 2 : 0) + (sr == 12 ? 1 : sr > 12 ? 2 : 0) + 1;
    if (n < whole) return 0;
    for (int k = 0; k < more; ++k) if ((p[5 + k] & 0xC0) != 0x80) return -1;
    at += 1 + (size_t)more;
    h.block = bs == 1 ? 192u : bs < 6 ? 576u << (bs - 2) : bs >= 8 ? 256u << (bs - 8) : 0;
    if (bs == 6) { h.block = p[at] + 1u; at += 1; }
    if (bs == 7) { h.block = (uint32_t)(p[at] << 8 | p[at + 1]) + 1; at += 2; }
    static constexpr uint32_t kRate[12] = { 0, 88200, 176400, 192000, 8000, 16000, 22050, 24000, 32000, 44100, 48000, 96000 };
    h.rate = sr < 12 ? kRate[sr] : 0;
    if (sr == 12) { h.rate = p[at] * 1000u; at += 1; }
    if (sr == 13) { h.rate = (uint32_t)(p[at] << 8 | p[at + 1]); at += 2; }
    if (sr == 14) { h.rate = (uint32_t)(p[at] << 8 | p[at + 1]) * 10; at += 2; }
    if (sr == 0) h.rate = info.rate;
    static constexpr uint32_t kBits[8] = { 0, 8, 12, 0, 16, 20, 24, 32 };
    h.bits = bp ? kBits[bp] : info.bits;
    h.channels = ch < 8 ? (uint32_t)ch + 1 : 2;
    h.variable = p[1] & 1;
    h.len = whole;
    return crc8(p, whole - 1) == p[whole - 1] && h.rate && h.bits && h.block < 65536 ? 1 : -1;
}

// A whole frame ends with a checksum of everything before it.
inline bool intact(const uint8_t* p, size_t n) {
    uint16_t c = 0;
    for (size_t i = 0; i < n; ++i) c = crc16(c, p[i]);
    return n > 2 && c == 0;
}

inline Info streamInfo(const uint8_t* b) {                      // the 34 bytes of a STREAMINFO block
    Info i;
    i.rate = (uint32_t)b[10] << 12 | (uint32_t)b[11] << 4 | b[12] >> 4;
    i.bits = ((uint32_t)(b[12] & 1) << 4 | b[13] >> 4) + 1;
    return i;
}

// Decodes one whole frame to 16 bit. False when the frame is damaged.
inline bool decode(const uint8_t* p, size_t n, const Head& h, std::vector<int16_t>& out) {
    std::vector<uint8_t> f(42 + n, 0);
    std::memcpy(f.data(), "fLaC\x80\0\0\x22", 8);
    uint8_t* s = f.data() + 8;
    const uint32_t most = std::max(h.block, 16u);
    s[0] = s[2] = (uint8_t)(most >> 8); s[1] = s[3] = (uint8_t)most;
    s[10] = (uint8_t)(h.rate >> 12); s[11] = (uint8_t)(h.rate >> 4);
    s[12] = (uint8_t)(h.rate << 4 | (h.channels - 1) << 1 | (h.bits - 1) >> 4);
    s[13] = (uint8_t)((h.bits - 1) << 4);
    std::memcpy(f.data() + 42, p, n);
    ma_decoder_config c = ma_decoder_config_init(ma_format_s16, h.channels, h.rate);
    c.encodingFormat = ma_encoding_format_flac;
    ma_decoder d;
    if (ma_decoder_init_memory(f.data(), f.size(), &c, &d) != MA_SUCCESS) return false;
    out.resize((size_t)h.block * h.channels);
    ma_uint64 got = 0;
    ma_decoder_read_pcm_frames(&d, out.data(), h.block, &got);
    ma_decoder_uninit(&d);
    return got == h.block;
}

// Cuts a byte stream into frames. Sink: frame(p, n, head), title(text).
class Splitter {
public:
    template <class Sink> void feed(const uint8_t* p, size_t n, Sink& sink) {
        b_.insert(b_.end(), p, p + n);
        size_t at = 0;                                          // the frame, or what may become one, starts here
        while (step(at, sink)) {}
        b_.erase(b_.begin(), b_.begin() + (std::ptrdiff_t)at);
        scan_ -= at;
    }
    // The stream is over, so nothing more follows the last frame.
    template <class Sink> void finish(Sink& sink) {
        if (in_ && b_.size() > h_.len + 2 && intact(b_.data(), b_.size())) sink.frame(b_.data(), b_.size(), h_);
        *this = Splitter();
    }

private:
    std::vector<uint8_t> b_;
    size_t   scan_ = 0;                                         // up to here the search for the next frame is done
    uint16_t crc_ = 0;                                          // of the frame up to scan_
    uint64_t skip_ = 0;
    bool     in_ = false, meta_ = false;
    Head     h_;
    Info     info_;

    size_t longest() const { return h_.len + 2 + h_.channels * (8 + (size_t)h_.block * (h_.bits + 1) / 8 + 1); }
    void   leave(size_t to, size_t& at) { at = scan_ = to; crc_ = 0; in_ = false; }

    template <class Sink> bool step(size_t& at, Sink& sink) {
        const size_t left = b_.size() - at;
        if (skip_) {
            const size_t k = (size_t)std::min<uint64_t>(skip_, left);
            skip_ -= k; leave(at + k, at);
            return skip_ == 0 && left > k;
        }
        if (meta_) {                                            // metadata blocks behind "fLaC"
            if (left < 4) return false;
            const uint8_t* m = b_.data() + at;
            const int type = m[0] & 0x7F; const size_t len = (size_t)m[1] << 16 | (size_t)m[2] << 8 | m[3];
            if (m[0] == 0xFF) { meta_ = false; return true; }
            const bool want = (type == 0 && len == 34) || (type == 4 && len <= 1u << 20);
            if (want && left < 4 + len) return false;
            if (type == 0 && want) info_ = streamInfo(m + 4);
            if (type == 4 && want) sink.title(oggc::title(m + 4, len));
            if (m[0] & 0x80) meta_ = false;
            skip_ = 4 + len;
            return true;
        }
        if (!in_) {
            for (size_t i = at; i < b_.size(); ++i) {
                const uint8_t* q = b_.data() + i; const size_t m = b_.size() - i;
                if (q[0] == 'f') { if (m < 4 && !std::memcmp(q, "fLaC", m)) { leave(i, at); return false; }
                                   if (m >= 4 && !std::memcmp(q, "fLaC", 4)) { leave(i + 4, at); meta_ = true; return true; } }
                if (q[0] == 'I') { if (m < 10 && !std::memcmp(q, "ID3", std::min<size_t>(m, 3))) { leave(i, at); return false; }
                                   if (const uint32_t t = framesync::id3v2Size(q, m)) { leave(i, at); skip_ = t; return true; } }
                const int r = parse(q, m, info_, h_);
                if (r == 0) { leave(i, at); return false; }
                if (r == 1) { leave(i, at); in_ = true; return true; }
            }
            leave(b_.size(), at);
            return false;
        }
        // Inside a frame: it ends where the checksum fits and something that can follow a frame stands.
        for (; scan_ < b_.size(); crc_ = crc16(crc_, b_[scan_++])) {
            if (scan_ < at + h_.len + 2) continue;
            const uint8_t* q = b_.data() + scan_; const size_t m = b_.size() - scan_;
            if (q[0] != 0xFF && q[0] != 'f' && q[0] != 'I') { if (scan_ - at > longest()) break; continue; }
            if (m < 16) return false;
            Head nx;
            const bool head = parse(q, m, info_, nx) == 1;
            const bool next = head || !std::memcmp(q, "fLaC", 4) || framesync::id3v2Size(q, m);
            if (next && crc_ == 0) { sink.frame(b_.data() + at, scan_ - at, h_); leave(scan_, at); return true; }
            // The checksum does not fit, but this is plainly the next frame: the one before is damaged.
            if (head && nx.rate == h_.rate && nx.channels == h_.channels && nx.bits == h_.bits && nx.block == h_.block && nx.variable == h_.variable) {
                leave(scan_, at); return true;
            }
        }
        if (scan_ - at > longest()) { leave(at + 1, at); return true; }
        return false;
    }
};

} // namespace flac
