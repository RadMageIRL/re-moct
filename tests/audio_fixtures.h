// audio_fixtures.h: real FLAC, Vorbis, Opus and MP3 made by the encoders themselves, and a
// small fragmented MP4 writer. For the tests of the radio formats.
#pragma once
#include "FrameSync.h"
#include <FLAC/stream_encoder.h>
#include <FLAC/metadata.h>
#include <lame/lame.h>
#include <ogg/ogg.h>
#include <opus/opus_multistream.h>
#include <vorbis/vorbisenc.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
// libvorbisenc keeps a few kilobytes of a 5.1 encoder. Only the tests link it.
extern "C" __attribute__((weak, used)) const char* __lsan_default_suppressions() { return "leak:vorbis_encode_setup_init\n"; }

namespace fx {
using Bytes = std::vector<uint8_t>; using Pcm = std::vector<int16_t>;
inline void add(Bytes& a, const Bytes& b) { a.insert(a.end(), b.begin(), b.end()); }
// The same tone in every channel, unless only >= 0 names the one that has it.
inline Pcm sine(double secs, int rate, int ch, double hz, double amp = 0.5, int only = -1) {
    const size_t n = (size_t)(secs * rate + 0.5); Pcm p(n * (size_t)ch, 0);
    for (size_t i = 0; i < n; ++i) for (int c = 0; c < ch; ++c) if (only < 0 || c == only) p[i * (size_t)ch + (size_t)c] = (int16_t)std::lrint(amp * 32767 * std::sin(2 * 3.14159265358979 * hz * (double)i / rate));
    return p;
}
// Frequency of a tone, from its rising zero crossings.
template <class T> double pitch(const T* p, size_t frames, int ch, int rate) {
    double first = -1, last = 0; int n = 0;
    for (size_t i = 1; i < frames; ++i) { const double a = (double)p[(i - 1) * (size_t)ch], b = (double)p[i * (size_t)ch]; if (a < 0 && b >= 0) { const double t = (double)i - b / (b - a); if (first < 0) first = t; else { last = t; ++n; } } }
    return n ? n * (double)rate / (last - first) : 0;
}
inline Bytes comments(const std::string& artist, const std::string& title) {
    auto num = [](Bytes& b, size_t v) { for (int k = 0; k < 32; k += 8) b.push_back((uint8_t)(v >> k)); }; auto text = [&](Bytes& b, const std::string& s) { num(b, s.size()); b.insert(b.end(), s.begin(), s.end()); };
    Bytes b; text(b, "test"); num(b, 2); text(b, "ARTIST=" + artist); text(b, "title=" + title); return b;
}
struct FlacOpt { int bits = 16; unsigned block = 1152; bool subset = true; };
inline Bytes flac(const Pcm& p, int rate, int ch, const std::string& artist = "", const std::string& title = "", FlacOpt o = {}) {
    Bytes out; FLAC__StreamEncoder* e = FLAC__stream_encoder_new();
    FLAC__stream_encoder_set_channels(e, (unsigned)ch); FLAC__stream_encoder_set_bits_per_sample(e, (unsigned)o.bits); FLAC__stream_encoder_set_sample_rate(e, (unsigned)rate);
    FLAC__stream_encoder_set_streamable_subset(e, o.subset); FLAC__stream_encoder_set_compression_level(e, 5); FLAC__stream_encoder_set_blocksize(e, o.block);
    FLAC__stream_encoder_init_stream(e, [](const FLAC__StreamEncoder*, const FLAC__byte* b, size_t n, unsigned, unsigned, void* u) { static_cast<Bytes*>(u)->insert(static_cast<Bytes*>(u)->end(), b, b + n); return FLAC__STREAM_ENCODER_WRITE_STATUS_OK; }, nullptr, nullptr, nullptr, &out);
    std::vector<FLAC__int32> w(p.size()); for (size_t i = 0; i < p.size(); ++i) w[i] = o.bits > 16 ? (FLAC__int32)p[i] * (1 << (o.bits - 16)) : p[i] >> (16 - o.bits);
    FLAC__stream_encoder_process_interleaved(e, w.data(), (unsigned)(p.size() / (size_t)ch)); FLAC__stream_encoder_finish(e); FLAC__stream_encoder_delete(e);
    if (artist.empty() && title.empty()) return out;
    // libFLAC writes a comment block of its own behind STREAMINFO (offset 42); ours takes its place.
    const Bytes c = comments(artist, title); const size_t old = 4 + ((size_t)out[43] << 16 | (size_t)out[44] << 8 | out[45]);
    Bytes b = {(uint8_t)(out[42]), (uint8_t)(c.size() >> 16), (uint8_t)(c.size() >> 8), (uint8_t)c.size()}; add(b, c);
    out.erase(out.begin() + 42, out.begin() + 42 + (long)old); out.insert(out.begin() + 42, b.begin(), b.end()); return out;
}
inline size_t flacFrames(const Bytes& f) { size_t at = 4; for (bool last = false; !last;) { last = f[at] & 0x80; at += 4 + ((size_t)f[at + 1] << 16 | (size_t)f[at + 2] << 8 | f[at + 3]); } return at; }   // where the audio starts
struct Ogg {                                                       // one logical stream
    ogg_stream_state s; Bytes out; int64_t n = 0;
    explicit Ogg(int serial) { ogg_stream_init(&s, serial); } ~Ogg() { ogg_stream_clear(&s); }
    void put(const uint8_t* p, size_t len, int64_t gran, bool end = false) { ogg_packet k{}; k.packet = const_cast<uint8_t*>(p); k.bytes = (long)len; k.b_o_s = n == 0; k.e_o_s = end; k.granulepos = gran; k.packetno = n++; ogg_stream_packetin(&s, &k); pages(end || n <= 2); }
    void pages(bool flush) { ogg_page g; while (flush ? ogg_stream_flush(&s, &g) : ogg_stream_pageout(&s, &g)) { out.insert(out.end(), g.header, g.header + g.header_len); out.insert(out.end(), g.body, g.body + g.body_len); } }
};
inline Bytes vorbis(const Pcm& p, int rate, int ch, int serial, const std::string& artist = "", const std::string& title = "") {
    Ogg o(serial); vorbis_info vi; vorbis_info_init(&vi); vorbis_encode_init_vbr(&vi, ch, rate, 0.4f); vorbis_comment vc; vorbis_comment_init(&vc);
    if (!artist.empty()) vorbis_comment_add_tag(&vc, "ARTIST", artist.c_str());
    if (!title.empty()) vorbis_comment_add_tag(&vc, "TITLE", title.c_str());
    vorbis_dsp_state vd; vorbis_analysis_init(&vd, &vi); vorbis_block vb; vorbis_block_init(&vd, &vb); ogg_packet a, b, c; vorbis_analysis_headerout(&vd, &vc, &a, &b, &c);
    o.put(a.packet, (size_t)a.bytes, 0); o.put(b.packet, (size_t)b.bytes, 0); o.put(c.packet, (size_t)c.bytes, 0); o.pages(true);
    const size_t frames = p.size() / (size_t)ch; for (size_t at = 0; at <= frames;) {
        const size_t n = std::min<size_t>(1024, frames - at); if (n) { float** v = vorbis_analysis_buffer(&vd, (int)n); for (size_t i = 0; i < n; ++i) for (int k = 0; k < ch; ++k) v[k][i] = p[(at + i) * (size_t)ch + (size_t)k] / 32768.0f; }
        vorbis_analysis_wrote(&vd, (int)n); while (vorbis_analysis_blockout(&vd, &vb) == 1) { vorbis_analysis(&vb, nullptr); vorbis_bitrate_addblock(&vb); ogg_packet k; while (vorbis_bitrate_flushpacket(&vd, &k)) o.put(k.packet, (size_t)k.bytes, k.granulepos, k.e_o_s); }
        at += n; if (!n) break; }
    vorbis_block_clear(&vb); vorbis_dsp_clear(&vd); vorbis_comment_clear(&vc); vorbis_info_clear(&vi); return o.out;
}
inline Bytes opus(Pcm p, int ch, int serial, const std::string& artist = "", const std::string& title = "", int gain = 0) {   // 48 kHz
    Ogg o(serial); int streams = 0, coupled = 0, err = 0; uint8_t map[8] = {}; const int family = ch > 2; OpusMSEncoder* e = opus_multistream_surround_encoder_create(48000, ch, family, &streams, &coupled, map, OPUS_APPLICATION_AUDIO, &err); if (!e) return {};
    opus_int32 pre = 0; opus_multistream_encoder_ctl(e, OPUS_GET_LOOKAHEAD(&pre)); Bytes h = {'O','p','u','s','H','e','a','d',1,(uint8_t)ch,(uint8_t)pre,(uint8_t)(pre >> 8),0x80,0xBB,0,0,(uint8_t)gain,(uint8_t)(gain >> 8),(uint8_t)family}; if (family) { h.push_back((uint8_t)streams); h.push_back((uint8_t)coupled); h.insert(h.end(), map, map + ch); }
    o.put(h.data(), h.size(), 0); Bytes t = {'O','p','u','s','T','a','g','s'}; add(t, comments(artist, title)); o.put(t.data(), t.size(), 0);
    const size_t want = p.size() / (size_t)ch + (size_t)pre, blocks = (want + 959) / 960; p.resize(blocks * 960 * (size_t)ch, 0); Bytes k(4000 * (size_t)streams);
    for (size_t i = 0; i < blocks; ++i) { const int n = opus_multistream_encode(e, p.data() + i * 960 * (size_t)ch, 960, k.data(), (opus_int32)k.size()); const bool last = i + 1 == blocks; o.put(k.data(), (size_t)std::max(n, 0), last ? (int64_t)want : (int64_t)(i + 1) * 960, last); }
    opus_multistream_encoder_destroy(e); return o.out;
}
inline Bytes mp3(const Pcm& p, int rate, int ch, int kbps = 128) {
    lame_t l = lame_init(); lame_set_in_samplerate(l, rate); lame_set_out_samplerate(l, rate); lame_set_num_channels(l, ch); lame_set_mode(l, ch == 1 ? MONO : JOINT_STEREO); lame_set_brate(l, kbps); lame_set_bWriteVbrTag(l, 0); lame_set_disable_reservoir(l, 0); lame_init_params(l);
    const int n = (int)(p.size() / (size_t)ch); Bytes b((size_t)(1.25 * n) + 7200 + 7200); Pcm q = p; int k = ch == 1 ? lame_encode_buffer(l, q.data(), nullptr, n, b.data(), (int)b.size()) : lame_encode_buffer_interleaved(l, q.data(), n, b.data(), (int)b.size());
    k += lame_encode_flush(l, b.data() + k, (int)b.size() - k); lame_close(l); b.resize((size_t)k); return b;
}
struct Mp4 {                                                       // one audio track
    enum What { Aac, Flac, Mpeg, Opus }; What what = Aac; uint32_t rate = 44100, id = 1; Bytes extra; std::string entry; int sr = 4, ch = 2, version = 0, aot = 2; const char* handler = "soun";
    bool offset = true, defaults = false, base_offset = false, video = false; uint32_t seq = 0;
    static void n(Bytes& b, uint64_t v, int k) { while (k--) b.push_back((uint8_t)(v >> (8 * k))); }
    static Bytes box(const char* t, const Bytes& c) { Bytes b; n(b, c.size() + 8, 4); b.insert(b.end(), t, t + 4); add(b, c); return b; }
    static Bytes many(std::initializer_list<Bytes> l) { Bytes b; for (const Bytes& x : l) add(b, x); return b; }
    static Bytes desc(int tag, const Bytes& c) { Bytes b = {(uint8_t)tag, 0x80, 0x80, 0x80, (uint8_t)c.size()}; add(b, c); return b; }
    Bytes sound() const {
        Bytes e(28, 0); e[7] = 1; e[17] = (uint8_t)ch; e[19] = 16; e[24] = (uint8_t)(rate >> 8); e[25] = (uint8_t)rate;
        if (what == Flac) { Bytes d(4, 0); add(d, extra); add(e, box("dfLa", d)); return box(entry.empty() ? "fLaC" : entry.c_str(), e); }
        if (what == Opus) { add(e, box("dOps", extra)); return box("Opus", e); }
        Bytes dc = {(uint8_t)(what == Mpeg ? 0x6B : 0x40), 0x15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        if (what == Aac && !extra.empty()) add(dc, desc(5, extra));                                                      // a configuration as it is
        else if (what == Aac && aot == 5) add(dc, desc(5, {(uint8_t)(5 << 3 | sr >> 1), (uint8_t)(sr << 7 | ch << 3 | (sr - 3) >> 1), (uint8_t)((sr - 3) << 7 | 2 << 2), 0}));
        else if (what == Aac) add(dc, desc(5, aot > 30 ? Bytes{(uint8_t)(0xF8 | (aot - 32) >> 3), (uint8_t)((aot - 32) << 5 | sr << 1), 0, 0} : Bytes{(uint8_t)(aot << 3 | sr >> 1), (uint8_t)(sr << 7 | ch << 3)}));
        Bytes es = {0, 0, 0, 0}, in = {0, 1, 0}; add(in, desc(4, dc)); add(in, desc(6, {2})); add(es, desc(3, in)); add(e, box("esds", es)); return box(entry.empty() ? "mp4a" : entry.c_str(), e);
    }
    Bytes trak(uint32_t tid, const char* kind, const Bytes& e) const {
        Bytes tk(4, 0), md(4, 0), hd(8, 0), sd(4, 0); tk[0] = md[0] = (uint8_t)version; tk.resize(version ? 20 : 12, 0); n(tk, tid, 4); tk.resize(version ? 96 : 84, 0); md.resize(version ? 20 : 12, 0); n(md, rate, 4); md.resize(version ? 36 : 24, 0);
        hd.insert(hd.end(), kind, kind + 4); hd.resize(25, 0); n(sd, 1, 4); add(sd, e); return box("trak", many({box("tkhd", tk), box("mdia", many({box("mdhd", md), box("hdlr", hd), box("minf", box("stbl", box("stsd", sd)))}))}));
    }
    Bytes init() const {
        Bytes ft; for (const char* t : {"iso5", "\0\0\2\0", "iso5"}) ft.insert(ft.end(), t, t + 4); Bytes ex; n(ex, 0, 4); n(ex, id, 4); n(ex, 1, 4); n(ex, defaults ? 1024 : 0, 4); n(ex, 0, 4); n(ex, 0, 4);
        Bytes in; if (video) add(in, trak(9, "vide", box("avc1", Bytes(78, 0)))); add(in, trak(id, handler, sound())); add(in, box("mvex", box("trex", ex))); return many({box("ftyp", ft), box("moov", in)});
    }
    Bytes fragment(const std::vector<Bytes>& s, uint64_t time, uint32_t dur = 1024) {
        auto make = [&](uint32_t where) {
            Bytes hd, mf, dt, r; n(mf, 0, 4); n(mf, ++seq, 4); n(hd, (base_offset ? 1 : 0x020000) | (defaults ? 0 : 8), 4); n(hd, id, 4); if (base_offset) n(hd, 0, 8); if (!defaults) n(hd, dur, 4);
            n(dt, version ? 0x01000000 : 0, 4); n(dt, time, version ? 8 : 4); n(r, 0x200 | (offset ? 1 : 0), 4); n(r, s.size(), 4); if (offset) n(r, where, 4); for (const Bytes& x : s) n(r, x.size(), 4);
            Bytes t = box("traf", many({box("tfhd", hd), box("tfdt", dt), box("trun", r)})); if (video) { Bytes vh; n(vh, 0x020000 | 8, 4); n(vh, 9, 4); n(vh, 1, 4); Bytes vr; n(vr, 0x201, 4); n(vr, 1, 4); n(vr, where + (uint32_t)size(s), 4); n(vr, 100, 4); add(t, box("traf", many({box("tfhd", vh), box("trun", vr)}))); }
            return box("moof", many({box("mfhd", mf), t})); };
        const uint32_t was = seq; const size_t m = make(0).size(); seq = was; Bytes all; for (const Bytes& x : s) add(all, x); if (video) all.resize(all.size() + 100, 0xEE); return many({box("styp", Bytes(8, 'i')), make((uint32_t)m + 8), box("mdat", all)});
    }
    static size_t size(const std::vector<Bytes>& s) { size_t k = 0; for (const Bytes& x : s) k += x.size(); return k; }
};
// The packets of an Ogg stream of one logical stream whose packets fit on a page, headers included.
inline std::vector<Bytes> oggPackets(const Bytes& b) { std::vector<Bytes> u; Bytes open; for (size_t at = 0; at + 27 <= b.size();) { const size_t n = b[at + 26]; size_t p = at + 27 + n; for (size_t i = 0; i < n; ++i) { const size_t k = b[at + 27 + i]; open.insert(open.end(), b.begin() + (long)p, b.begin() + (long)(p + k)); p += k; if (k < 255) { u.push_back(open); open.clear(); } } at = p; } return u; }
// OpusHead as the box of ISO BMFF: big endian, without the name.
inline Bytes dOps(const Bytes& h) { Bytes d = {0, h[9], h[11], h[10], h[15], h[14], h[13], h[12], h[17], h[16], h[18]}; d.insert(d.end(), h.begin() + 19, h.end()); return d; }
inline std::vector<Bytes> adtsUnits(const Bytes& b) { std::vector<Bytes> u; framesync::FrameInfo f; for (size_t at = 0; at + 7 <= b.size() && framesync::adtsParse(b.data() + at, b.size() - at, f); at += f.frame_len) u.emplace_back(b.begin() + (long)(at + f.header_len), b.begin() + (long)(at + f.frame_len)); return u; }
// AES-128 CBC, encryption, for the tests only.
struct Aes {
    uint8_t s[256], k[176];
    static uint8_t x2(uint8_t a) { return (uint8_t)(a << 1 ^ (a & 0x80 ? 0x1B : 0)); }
    static uint8_t mul(uint8_t a, uint8_t b) { uint8_t r = 0; for (; b; b >>= 1, a = x2(a)) if (b & 1) r ^= a; return r; }
    explicit Aes(const uint8_t* key) {
        for (int i = 0; i < 256; ++i) { uint8_t v = 0; if (i) for (int j = 1; j < 256; ++j) if (mul((uint8_t)i, (uint8_t)j) == 1) v = (uint8_t)j; uint8_t r = 0x63; for (int b = 0; b < 5; ++b) r ^= (uint8_t)(v << b | v >> (8 - b)); s[i] = r; }
        std::memcpy(k, key, 16); uint8_t rc = 1; for (int i = 16; i < 176; i += 4) { uint8_t w[4]; std::memcpy(w, k + i - 4, 4); if (i % 16 == 0) { const uint8_t f = w[0]; w[0] = s[w[1]] ^ rc; w[1] = s[w[2]]; w[2] = s[w[3]]; w[3] = s[f]; rc = x2(rc); } for (int j = 0; j < 4; ++j) k[i + j] = k[i + j - 16] ^ w[j]; }
    }
    Bytes cbc(Bytes d, const uint8_t* iv, bool pad = true) const {
        if (pad) { const uint8_t n = (uint8_t)(16 - d.size() % 16); d.insert(d.end(), n, n); } uint8_t c[16]; std::memcpy(c, iv, 16);
        for (size_t at = 0; at + 16 <= d.size(); at += 16) { uint8_t t[16]; for (int i = 0; i < 16; ++i) c[i] ^= d[at + (size_t)i] ^ k[i];
            for (int r = 1; r <= 10; ++r) { for (int i = 0; i < 16; ++i) t[i] = s[c[(i + 4 * (i % 4)) % 16]]; for (int q = 0; q < 16; q += 4) for (int i = 0; i < 4; ++i) c[q + i] = r == 10 ? t[q + i] : (uint8_t)(mul(t[q + i], 2) ^ mul(t[q + (i + 1) % 4], 3) ^ t[q + (i + 2) % 4] ^ t[q + (i + 3) % 4]); for (int i = 0; i < 16; ++i) c[i] ^= k[16 * r + i]; }
            std::memcpy(d.data() + at, c, 16); }
        return d;
    }
};
} // namespace fx
