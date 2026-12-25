#pragma once
// The audio inside fragmented MP4, as HLS sends it (ISO 14496-12, 14496-14, RFC 8216 3.3):
// an initialization section with the track, then segments of moof and mdat. AAC comes out
// as ADTS, xHE-AAC as LOAS, Opus as Ogg, MP3 as it is, FLAC with its header in front, so that everything behind this
// works as it does for any other station. Pure: no network, no threads, no logging. Every
// size and offset in the input is checked against the bytes that are there.

#include "FrameSync.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace mp4 {

class Demux {
public:
    using Bytes = std::vector<uint8_t>;
    void reset() { *this = Demux(); }
    void newTimeline() { next_ = -1; }                          // behind a discontinuity

    // An initialization section or a segment. Appends the audio to `audio` and ID3 tags from
    // event messages to `tags`.
    void feed(const uint8_t* p, size_t n, Bytes& audio, Bytes& tags) {
        // Every sample takes at least one byte, and none is there twice. The packing around them
        // is small. A file that says otherwise would make gigabytes out of a few bytes.
        left_ = n; most_ = audio.size() + n + (16u << 20);
        boxes(p, n, [&](uint32_t t, const uint8_t* b, size_t m, size_t at, size_t) {
            if (t == cc("moov")) moov(b, m, audio);
            else if (t == cc("moof")) moof(p, n, at, b, m, audio);
            else if (t == cc("emsg")) emsg(b, m, tags);
        });
    }
    bool ready() const { return track_.kind != None; }
    // A track list was found and nothing in it can be played: what it is. "" otherwise.
    const std::string& cannot() const { return cannot_; }
    bool encrypted() const { return encrypted_; }
    int  damaged() const { return damaged_; }                   // boxes or samples left out
    int  jumps()   const { return jumps_; }                     // the time in the segments did not run on
    int  repeats() const { return repeats_; }                   // samples that had already been there

private:
    enum Kind { None, Aac, Mpeg, Flac, Opus, Usac };
    struct Track {
        Kind kind = None; uint32_t id = 0, scale = 0;
        uint32_t dur = 0, size = 0;                             // defaults from trex
        uint8_t profile = 0, sr = 0, ch = 0;                    // AAC
        Bytes head;                                             // FLAC: its header. Opus: OpusHead. xHE-AAC: its configuration
    };
    uint32_t    serial_ = 0, page_ = 0;                         // Opus: the Ogg stream made here
    uint64_t    granule_ = 0;
    Track       track_;
    std::string cannot_;
    bool        encrypted_ = false, told_ = false;
    int         damaged_ = 0, jumps_ = 0, repeats_ = 0;
    size_t      left_ = 0, most_ = 0;                           // samples and audio that one feed() may still give
    int64_t     next_ = -1;                                     // where the next fragment should start
    uint64_t    last_len_ = 0;                                  // duration of the fragment before

    static constexpr uint32_t cc(const char (&s)[5]) {
        return (uint32_t)(uint8_t)s[0] << 24 | (uint32_t)(uint8_t)s[1] << 16 | (uint32_t)(uint8_t)s[2] << 8 | (uint8_t)s[3];
    }
    static uint32_t u16(const uint8_t* p) { return (uint32_t)p[0] << 8 | p[1]; }
    static uint32_t u32(const uint8_t* p) { return u16(p) << 16 | u16(p + 2); }
    static uint64_t u64(const uint8_t* p) { return (uint64_t)u32(p) << 32 | u32(p + 4); }

    // f(type, content, content size, offset of the box, whole size)
    template <class F> void boxes(const uint8_t* p, size_t n, F f) {
        for (size_t at = 0; n - at >= 8;) {
            uint64_t size = u32(p + at); size_t head = 8;
            if (size == 1) { if (n - at < 16) { ++damaged_; return; } size = u64(p + at + 8); head = 16; }
            if (size == 0) size = n - at;
            if (size < head || size > n - at) { ++damaged_; return; }
            f(u32(p + at + 4), p + at + head, (size_t)size - head, at, (size_t)size);
            at += (size_t)size;
        }
    }

    void moov(const uint8_t* p, size_t n, Bytes& audio) {
        std::vector<Track> found; std::string other;
        struct Ex { uint32_t id, dur, size; }; std::vector<Ex> ex;
        bool enc = false;
        boxes(p, n, [&](uint32_t t, const uint8_t* b, size_t m, size_t, size_t) {
            if (t == cc("mvex")) boxes(b, m, [&](uint32_t u, const uint8_t* c, size_t k, size_t, size_t) {
                if (u == cc("trex") && k >= 24) ex.push_back({ u32(c + 4), u32(c + 12), u32(c + 16) });
            });
            if (t == cc("trak")) { Track x; std::string why; if (trak(b, m, x, why, enc)) found.push_back(x); else if (!why.empty() && other.empty()) other = why; }
        });
        next_ = -1;
        if (found.empty()) { track_ = Track(); cannot_ = other.empty() ? "no audio track" : other; encrypted_ = enc; return; }
        Track x = found.front();
        for (const Ex& e : ex) if (e.id == x.id) { x.dur = e.dur; x.size = e.size; }
        if (x.kind == Flac && (!told_ || x.head != track_.head)) { audio.insert(audio.end(), x.head.begin(), x.head.end()); told_ = true; }
        if (x.kind == Opus && (!told_ || x.head != track_.head)) {
            static const char tags[] = "OpusTags\0\0\0\0\0\0\0";       // no vendor, no comments
            ++serial_; page_ = 0; granule_ = 0; told_ = true;
            ogg(x.head.data(), x.head.size(), 2, audio);
            ogg((const uint8_t*)tags, 16, 0, audio);
        }
        track_ = std::move(x); cannot_.clear(); encrypted_ = false;
    }

    bool trak(const uint8_t* p, size_t n, Track& x, std::string& why, bool& enc) {
        bool sound = false; std::string bad; bool locked = false;
        auto stsd = [&](const uint8_t* b, size_t m) {
            if (m < 16) return;
            const size_t size = std::min<size_t>(u32(b + 8), m - 8);
            if (size >= 8) entry(b + 8, size, x, bad, locked);
        };
        boxes(p, n, [&](uint32_t t, const uint8_t* b, size_t m, size_t, size_t) {
            if (t == cc("tkhd") && m >= 24) x.id = b[0] == 1 ? u32(b + 20) : u32(b + 12);
            if (t == cc("mdia")) boxes(b, m, [&](uint32_t u, const uint8_t* c, size_t k, size_t, size_t) {
                if (u == cc("mdhd") && k >= 24) x.scale = c[0] == 1 ? u32(c + 20) : u32(c + 12);
                if (u == cc("hdlr") && k >= 12) sound = u32(c + 8) == cc("soun");
                if (u == cc("minf")) boxes(c, k, [&](uint32_t v, const uint8_t* d, size_t l, size_t, size_t) {
                    if (v == cc("stbl")) boxes(d, l, [&](uint32_t w, const uint8_t* e, size_t q, size_t, size_t) { if (w == cc("stsd")) stsd(e, q); });
                });
            });
        });
        if (!sound) return false;
        if (locked) enc = true;
        if (x.kind == None) { why = bad.empty() ? "an unknown audio format" : bad; return false; }
        return true;
    }

    void entry(const uint8_t* b, size_t n, Track& x, std::string& bad, bool& locked) {
        const uint32_t t = u32(b + 4);
        if (t == cc("enca")) { locked = true; bad = "protected audio"; return; }
        const char* name = t == cc("ac-3") ? "Dolby Digital" : t == cc("ec-3") ? "Dolby Digital Plus"
                         : t == cc("ac-4") ? "Dolby AC-4" : t == cc("alac") ? "Apple Lossless" : t == cc("mhm1") ? "MPEG-H" : "";
        if (*name) { bad = name; return; }
        if (n < 36) return;
        const uint32_t v = u16(b + 16);                         // QuickTime puts more in front of the boxes
        const size_t from = 36 + (v == 1 ? 16 : v == 2 ? 36 : 0);
        if (from > n) return;
        auto each = [&](uint32_t u, const uint8_t* c, size_t k, size_t, size_t) {
            if (u == cc("esds") && k > 4 && t == cc("mp4a")) esds(c + 4, k - 4, x, bad);
            if (u == cc("dfLa") && k >= 42 && t == cc("fLaC") && (c[4] & 0x7F) == 0) {
                x.kind = Flac;
                x.head.assign({ 'f', 'L', 'a', 'C', 0x80 }); x.head.insert(x.head.end(), c + 5, c + 42);
            }
        };
        auto opus = [&](uint32_t u, const uint8_t* c, size_t k, size_t, size_t) {
            // Opus in ISO BMFF 4.3.2: the fields of OpusHead, big endian and without its name
            if (u != cc("dOps") || k < 11 || c[0] != 0 || (c[10] && k < 13u + c[1])) return;
            if (c[1] < 1 || c[1] > 8) { bad = std::to_string(c[1]) + "-channel Opus"; return; }
            if (c[10] > 1 || (c[10] == 0 && c[1] > 2)) { bad = "an unusual channel layout of Opus"; return; }
            x.kind = Opus; x.head.assign({ 'O','p','u','s','H','e','a','d', 1, c[1], c[3], c[2], c[7], c[6], c[5], c[4], c[9], c[8], c[10] });
            if (c[10]) x.head.insert(x.head.end(), c + 11, c + 13 + c[1]);
        };
        if (t == cc("Opus")) { boxes(b + from, n - from, opus); if (x.kind == None && bad.empty()) bad = "a damaged Opus header"; return; }
        boxes(b + from, n - from, [&](uint32_t u, const uint8_t* c, size_t k, size_t a, size_t w) {
            if (u == cc("wave")) boxes(c, k, each); else each(u, c, k, a, w);
        });
    }

    // One descriptor: its tag, and p/n moved to its content.
    static int descriptor(const uint8_t*& p, size_t& n) {
        if (n < 2) return -1;
        const int tag = p[0]; size_t len = 0, at = 1;
        for (int i = 0; i < 4; ++i) {
            if (at >= n) return -1;
            const uint8_t c = p[at++];
            len = len << 7 | (c & 0x7F);
            if (!(c & 0x80)) break;
        }
        p += at; n = std::min(len, n - at);
        return tag;
    }

    void esds(const uint8_t* p, size_t n, Track& x, std::string& bad) {
        if (descriptor(p, n) != 3 || n < 3) return;
        const uint8_t fl = p[2]; size_t at = 3;
        if (fl & 0x80) at += 2;
        if (fl & 0x40) { if (at >= n) return; at += 1u + p[at]; }
        if (fl & 0x20) at += 2;
        if (at >= n) return;
        p += at; n -= at;
        if (descriptor(p, n) != 4 || n < 13) return;
        const int type = p[0];
        if (type == 0x69 || type == 0x6B) { x.kind = Mpeg; return; }
        if (type != 0x40 && (type < 0x66 || type > 0x68)) { bad = "an unknown audio format"; return; }
        p += 13; n -= 13;
        if (descriptor(p, n) != 5) return;

        size_t bit = 0;
        auto get = [&](int k) { uint32_t r = 0; while (k--) { r = r << 1 | (bit < n * 8 ? p[bit / 8] >> (7 - bit % 8) & 1u : 0u); ++bit; } return r; };
        auto kind = [&] { const uint32_t a = get(5); return a == 31 ? 32 + get(6) : a; };
        auto rate = [&]() -> uint32_t {
            const uint32_t i = get(4);
            if (i != 15) return i;
            const uint32_t hz = get(24);
            for (uint32_t k = 0; k < 13; ++k) if (framesync::kAdtsSampleRates[k] == hz) return k;
            return 15;
        };
        uint32_t aot = kind();
        const uint32_t sr = rate(), ch = get(4);                // an odd rate of xHE-AAC is the library's business
        if (aot == 5 || aot == 29) { rate(); aot = kind(); }    // SBR on top: the core is what ADTS names
        if (aot == 42) {
            // The layout that counts stands in UsacConfig (ISO 23003-3, 5.2). The library decodes 1 and 2.
            if (get(5) == 31) get(24);
            get(3);
            const uint32_t layout = get(5);
            if (bit > n * 8) { bad = "a damaged xHE-AAC header"; return; }
            if (layout < 1 || layout > 2) {
                bad = layout >= 3 && layout <= 7 ? std::to_string(layout == 7 ? 8 : layout) + "-channel xHE-AAC" : "an unusual channel layout of xHE-AAC";
                return;
            }
            x.kind = Usac; x.head.assign(p, p + n);
            return;
        }
        const bool short_frames = get(1);                       // 960 samples: radio over the air, not here
        if (aot < 1 || aot > 4 || sr > 12 || ch < 1 || ch > 7 || short_frames) { bad = "an unusual kind of AAC"; return; }
        x.kind = Aac; x.profile = (uint8_t)(aot - 1); x.sr = (uint8_t)sr; x.ch = (uint8_t)ch;
    }

    void moof(const uint8_t* file, size_t size, size_t start, const uint8_t* p, size_t n, Bytes& audio) {
        if (track_.kind == None) return;
        size_t cursor = start;                                  // where a run without an offset goes on
        boxes(p, n, [&](uint32_t t, const uint8_t* b, size_t m, size_t, size_t) {
            if (t == cc("traf")) traf(file, size, start, cursor, b, m, audio);
        });
    }

    void traf(const uint8_t* file, size_t size, size_t start, size_t& cursor, const uint8_t* p, size_t n, Bytes& audio) {
        uint32_t id = 0, dur = track_.dur, len = track_.size; uint64_t base = start; bool mine = false;
        int64_t time = -1; uint64_t total = 0, drop = 0;
        boxes(p, n, [&](uint32_t t, const uint8_t* b, size_t m, size_t, size_t) {
            if (t == cc("tfhd") && m >= 8) {
                const uint32_t f = u32(b) & 0xFFFFFF; size_t at = 8;
                id = u32(b + 4); mine = id == track_.id;
                auto field = [&](uint32_t bit, size_t k) { const size_t was = at; if (f & bit) at += k; return (f & bit) && at <= m ? b + was : nullptr; };
                if (const uint8_t* q = field(1, 8)) { base = u64(q); cursor = base < size ? (size_t)base : size; }
                field(2, 4);
                if (const uint8_t* q = field(8, 4))  dur = u32(q);
                if (const uint8_t* q = field(16, 4)) len = u32(q);
            } else if (t == cc("tfdt") && m >= 8 && mine) {
                time = b[0] == 1 ? (m >= 12 ? (int64_t)u64(b + 4) : -1) : (int64_t)u32(b + 4);
                // A little back is a repeated piece. Far back or forward is a new timeline.
                if (time >= 0 && next_ >= 0 && time != next_) {
                    if (time < next_ && (uint64_t)(next_ - time) <= last_len_) drop = (uint64_t)(next_ - time);
                    else ++jumps_;
                }
            } else if (t == cc("trun") && m >= 8) run(file, size, base, cursor, b, m, mine, dur, len, total, drop, audio);
        });
        if (mine && total) { if (time >= 0) next_ = time + (int64_t)total; else if (next_ >= 0) next_ += (int64_t)total; last_len_ = total; }
    }

    void run(const uint8_t* file, size_t size, uint64_t base, size_t& cursor, const uint8_t* b, size_t m, bool mine,
             uint32_t dur, uint32_t len, uint64_t& total, uint64_t& drop, Bytes& audio) {
        const uint32_t f = u32(b) & 0xFFFFFF, count = u32(b + 4); size_t at = 8;
        if (f & 1) {
            if (m < at + 4) { ++damaged_; return; }
            const int64_t o = (int64_t)base + (int32_t)u32(b + at); at += 4;
            if (o < 0 || (uint64_t)o > size) { ++damaged_; return; }
            cursor = (size_t)o;
        }
        if (f & 4) at += 4;
        const size_t each = 4u * (size_t)(!!(f & 0x100) + !!(f & 0x200) + !!(f & 0x400) + !!(f & 0x800));
        if (at > m || (each && count > (m - at) / each) || (!each && (len == 0 || count > size / len)) || count > left_) { ++damaged_; return; }
        left_ -= count;
        for (uint32_t i = 0; i < count; ++i, at += each) {
            size_t q = at; uint32_t d = dur, k = len;
            if (f & 0x100) { d = u32(b + q); q += 4; }
            if (f & 0x200) k = u32(b + q);
            if (k > size - cursor) { ++damaged_; cursor = size; return; }
            if (audio.size() > most_) { ++damaged_; left_ = 0; return; }
            if (mine) {
                total += d;
                if (drop && d && d <= drop) { drop -= d; ++repeats_; }
                else { drop = 0; if (k) sample(file + cursor, k, d, audio); }
            }
            cursor += k;
        }
    }

    // One Ogg page with one packet (RFC 3533). The checksum is the one of the format.
    void ogg(const uint8_t* p, size_t n, uint8_t flags, Bytes& audio) {
        const size_t at = audio.size(), lace = n / 255 + 1;
        if (lace > 255) { ++damaged_; return; }
        const uint8_t h[27] = { 'O','g','g','S', 0, flags };
        audio.insert(audio.end(), h, h + 27);
        auto le = [&](size_t o, uint64_t v, int k) { for (int i = 0; i < k; ++i) audio[at + o + (size_t)i] = (uint8_t)(v >> (8 * i)); };
        le(6, granule_, 8); le(14, serial_, 4); le(18, page_++, 4); audio[at + 26] = (uint8_t)lace;
        audio.insert(audio.end(), lace - 1, 255); audio.push_back((uint8_t)(n % 255));
        audio.insert(audio.end(), p, p + n);
        uint32_t c = 0;
        for (size_t i = at; i < audio.size(); ++i) { c ^= (uint32_t)audio[i] << 24; for (int k = 0; k < 8; ++k) c = c & 0x80000000u ? c << 1 ^ 0x04C11DB7u : c << 1; }
        le(22, c, 4);
    }

    // One access unit as LOAS (ISO 14496-3, 1.7): it carries its configuration with it, so the decoder can start anywhere.
    void loas(const uint8_t* p, size_t n, Bytes& audio) {
        if (track_.head.size() + n > 0x1FFF) { ++damaged_; return; }
        Bytes o; size_t bit = 0;
        auto put = [&](uint32_t v, int k) { while (k--) { if (bit % 8 == 0) o.push_back(0); o.back() = (uint8_t)(o.back() | (v >> k & 1) << (7 - bit % 8)); ++bit; } };
        auto value = [&](uint32_t v) { const int b = v > 0xFFFF ? 2 : v > 0xFF ? 1 : 0; put((uint32_t)b, 2); put(v, 8 * (b + 1)); };
        put(0, 1); put(1, 1); put(0, 1); value(0xFF);           // a new configuration, version 1
        put(1, 1); put(0, 6); put(0, 4); put(0, 3);             // one frame, one program, one layer
        value((uint32_t)track_.head.size() * 8); for (uint8_t b : track_.head) put(b, 8);
        put(0, 3); put(0xFF, 8); put(0, 1); put(0, 1);
        size_t k = n; for (; k >= 255; k -= 255) put(255, 8);
        put((uint32_t)k, 8); for (size_t i = 0; i < n; ++i) put(p[i], 8);
        if (o.size() > 0x1FFF) { ++damaged_; return; }
        const uint8_t h[3] = { 0x56, (uint8_t)(0xE0 | o.size() >> 8), (uint8_t)o.size() };
        audio.insert(audio.end(), h, h + 3); audio.insert(audio.end(), o.begin(), o.end());
    }

    void sample(const uint8_t* p, size_t n, uint32_t dur, Bytes& audio) {
        if (track_.kind == Opus) { granule_ += track_.scale ? (uint64_t)dur * 48000 / track_.scale : 0; ogg(p, n, 0, audio); return; }
        if (track_.kind == Usac) { loas(p, n, audio); return; }
        if (track_.kind == Aac) {
            const size_t len = n + 7;
            if (len > 0x1FFF) { ++damaged_; return; }
            const uint8_t h[7] = { 0xFF, 0xF1, (uint8_t)(track_.profile << 6 | track_.sr << 2 | track_.ch >> 2),
                                   (uint8_t)((track_.ch & 3) << 6 | len >> 11), (uint8_t)(len >> 3), (uint8_t)((len & 7) << 5 | 0x1F), 0xFC };
            audio.insert(audio.end(), h, h + 7);
        }
        audio.insert(audio.end(), p, p + n);
    }

    static void emsg(const uint8_t* p, size_t n, Bytes& tags) {
        if (n < 4) return;
        const int v = p[0]; size_t at = v == 1 ? 4 + 20 : 4;
        auto text = [&] { const size_t a = at; while (at < n && p[at]) ++at; std::string s((const char*)p + std::min(a, n), at > a ? at - a : 0); ++at; return s; };
        const std::string scheme = text(); text();
        if (v == 0) at += 16;
        if (at < n && (scheme.find("ID3") != std::string::npos || scheme.find("id3") != std::string::npos) && framesync::id3v2Size(p + at, n - at))
            tags.insert(tags.end(), p + at, p + n);
    }
};

} // namespace mp4
