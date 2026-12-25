// ogg_flac_test: FLAC and Ogg (Vorbis, Opus, FLAC) from a stream: any cut of the bytes, a
// start in the middle, damage, lost pages, one stream behind another, and what cannot be played.
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#include "OggAudio.h"
#include "audio_fixtures.h"
#include <cstdio>
#include <random>
using fx::Bytes; using fx::Pcm;
static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %d  %s\n", __LINE__, #c); } } while (0)
struct Part { int rate, ch, format; Pcm pcm; size_t frames() const { return pcm.size() / (size_t)ch; } };
struct Sink {
    std::vector<Part> parts; std::vector<std::string> titles; Pcm b; int bad = 0;
    void pcm(const int16_t* p, uint32_t n, int r, int c, int f) { if (parts.empty() || parts.back().rate != r || parts.back().ch != c || parts.back().format != f) parts.push_back({r, c, f, {}}); parts.back().pcm.insert(parts.back().pcm.end(), p, p + (size_t)n * (size_t)c); }
    void frame(const uint8_t* p, size_t n, const flac::Head& h) { if (flac::decode(p, n, h, b)) pcm(b.data(), h.block, (int)h.rate, (int)h.channels, REMOCT_FORMAT_FLAC); else ++bad; }
    void title(const std::string& t) { titles.push_back(t); }
};
static Sink native(const Bytes& b, size_t step = 0, uint32_t seed = 1) { Sink s; flac::Splitter f; std::mt19937 r(seed); for (size_t at = 0; at < b.size();) { const size_t n = std::min(step ? step : 1 + r() % 5000, b.size() - at); f.feed(b.data() + at, n, s); at += n; } f.finish(s); return s; }
struct Ogged { Sink s; bool cannot; std::string found; };
static Ogged ogg(const Bytes& b, size_t step = 0, uint32_t seed = 1) { Ogged o; oggc::Player p; std::mt19937 r(seed); for (size_t at = 0; at < b.size();) { const size_t n = std::min(step ? step : 1 + r() % 5000, b.size() - at); p.feed(b.data() + at, n, o.s); at += n; } o.cannot = p.cannot(); o.found = p.found(); return o; }
static bool about(double a, double b, double by) { return std::fabs(a - b) <= by; }
static double tone(const Part& p, int c = 0, size_t from = 0) { return fx::pitch(p.pcm.data() + from * (size_t)p.ch + c, p.frames() - from, p.ch, p.rate); }
static double level(const Part& p, int c) { double a = 0; for (size_t i = (size_t)c; i < p.pcm.size(); i += (size_t)p.ch) a += (double)p.pcm[i] * p.pcm[i]; return std::sqrt(a / (double)p.frames()) / 32768; }
static Bytes page(const Bytes& packet, int serial, bool more = false) { fx::Ogg o(serial); o.put(packet.data(), packet.size(), 0); const Bytes x(200, 7); if (more) o.put(x.data(), x.size(), 100); return o.out; }   // the first page of a stream, and one behind it
int main() {
    const Pcm a = fx::sine(2, 44100, 2, 440), m = fx::sine(1, 22050, 1, 300), hi = fx::sine(1, 96000, 2, 1000);
    // ── FLAC ──
    { const Bytes f = fx::flac(a, 44100, 2, "Björk", "Jóga"); for (size_t step : {(size_t)0, (size_t)1, (size_t)16, (size_t)100000}) { const Sink s = native(f, step); CHECK(s.parts.size() == 1 && s.parts[0].pcm == a && s.parts[0].rate == 44100); CHECK(s.titles == std::vector<std::string>{"Björk - Jóga"}); CHECK(s.bad == 0); } }
    { const Sink s = native(fx::flac(m, 22050, 1)); CHECK(s.parts.size() == 1 && s.parts[0].pcm == m && s.parts[0].ch == 1 && s.parts[0].rate == 22050); }
    { const Sink s = native(fx::flac(hi, 96000, 2, "", "", {24, 4096})); CHECK(s.parts.size() == 1 && s.parts[0].pcm == hi && s.parts[0].rate == 96000); }        // 24 bit comes out as 16
    { const Pcm six = fx::sine(0.5, 48000, 6, 500, 0.4, 2); const Sink s = native(fx::flac(six, 48000, 6)); CHECK(s.parts.size() == 1 && s.parts[0].pcm == six && s.parts[0].ch == 6); }
    { const Pcm odd = fx::sine(0.5, 44056, 2, 500); const Sink s = native(fx::flac(odd, 44056, 2, "", "", {16, 1000, false})); CHECK(s.parts.size() == 1 && s.parts[0].pcm == odd && s.parts[0].rate == 44056); }   // sizes and rates that no code stands for
    { const Pcm quiet(44100 * 2, 0); const Sink s = native(fx::flac(quiet, 44100, 2)); CHECK(s.parts.size() == 1 && s.parts[0].pcm == quiet); }                    // very short frames
    { std::mt19937 r(2); Pcm n(44100 * 2); for (auto& x : n) x = (int16_t)r(); const Sink s = native(fx::flac(n, 44100, 2)); CHECK(s.parts.size() == 1 && s.parts[0].pcm == n); }   // noise is stored as it is, false headers included
    { // Joining a station: no "fLaC", a start inside a frame, and the frames still say all that is needed.
        const Bytes f = fx::flac(a, 44100, 2); const size_t at = fx::flacFrames(f); const Sink s = native(Bytes(f.begin() + (long)at + 1000, f.end())); CHECK(s.parts.size() == 1 && s.parts[0].rate == 44100); if (!s.parts.empty()) { const Pcm& p = s.parts[0].pcm; CHECK(p.size() > a.size() - 3 * 2304 && std::equal(p.rbegin(), p.rend(), a.rbegin())); } }
    { // Two files behind each other, at another rate, with a tag between them.
        Bytes f = fx::flac(a, 44100, 2, "A", "1"); const Bytes id3 = {'I','D','3',3,0,0,0,0,0,5,0xFF,0xF8,'f','L','a'}; fx::add(f, id3); fx::add(f, fx::flac(m, 22050, 1, "B", "2")); const Sink s = native(f); CHECK(s.parts.size() == 2); if (s.parts.size() == 2) { CHECK(s.parts[0].pcm == a); CHECK(s.parts[1].pcm == m && s.parts[1].rate == 22050 && s.parts[1].ch == 1); } CHECK((s.titles == std::vector<std::string>{"A - 1", "B - 2"})); }
    { // One damaged frame costs that frame.
        Bytes f = fx::flac(a, 44100, 2); f[f.size() / 2] ^= 0x10; const Sink s = native(f); CHECK(s.parts.size() == 1); if (!s.parts.empty()) { const size_t lost = a.size() - s.parts[0].pcm.size(); CHECK(lost == 1152 * 2); CHECK(std::equal(s.parts[0].pcm.rbegin(), s.parts[0].pcm.rbegin() + 40000, a.rbegin())); } }
    { Bytes f = fx::flac(a, 44100, 2); const size_t mid = f.size() / 2; f.erase(f.begin() + (long)mid, f.begin() + (long)mid + 3000); const Sink s = native(f); CHECK(s.parts.size() == 1 && s.parts[0].pcm.size() >= a.size() - 8 * 2304 && s.parts[0].pcm.size() < a.size()); }
    { Bytes f = fx::flac(a, 44100, 2); f.resize(f.size() - 40); const Sink s = native(f); CHECK(s.parts.size() == 1 && s.parts[0].pcm.size() >= a.size() - 2 * 2304 && std::equal(s.parts[0].pcm.begin(), s.parts[0].pcm.end(), a.begin())); }

    { // A header is believed only with its own checksum, and takes the rate from STREAMINFO when it names none.
        const Bytes f = fx::flac(a, 44100, 2); Bytes h(f.begin() + (long)fx::flacFrames(f), f.begin() + (long)fx::flacFrames(f) + 16); flac::Head k; const flac::Info none, info{32000, 16}; CHECK(flac::parse(h.data(), h.size(), none, k) == 1 && k.rate == 44100); const size_t last = k.len - 1;
        h[last] ^= 1; CHECK(flac::parse(h.data(), h.size(), none, k) == -1); h[2] &= 0xF0; h[last] = flac::crc8(h.data(), last); CHECK(flac::parse(h.data(), h.size(), none, k) == -1); CHECK(flac::parse(h.data(), h.size(), info, k) == 1 && k.rate == 32000); }
    { // What leaves the splitter as a frame is whole. The damaged one never does.
        struct Whole { int all = 0, bad = 0; void frame(const uint8_t* q, size_t n, const flac::Head&) { ++all; bad += !flac::intact(q, n); } void title(const std::string&) {} } x, y; Bytes f = fx::flac(a, 44100, 2); { flac::Splitter q; q.feed(f.data(), f.size(), x); q.finish(x); } f[f.size() / 2] ^= 0x10; { flac::Splitter q; q.feed(f.data(), f.size(), y); q.finish(y); } CHECK(x.bad == 0 && y.bad == 0 && y.all == x.all - 1); }

    // ── Ogg ──
    const Pcm w = fx::sine(2, 48000, 2, 440);
    { const Bytes v = fx::vorbis(a, 44100, 2, 1, "Björk", "Jóga"); for (size_t step : {(size_t)0, (size_t)1, (size_t)100000}) { const Ogged o = ogg(v, step); CHECK(!o.cannot && o.s.parts.size() == 1); CHECK(o.s.titles == std::vector<std::string>{"Björk - Jóga"}); if (o.s.parts.size() == 1) { const Part& p = o.s.parts[0]; CHECK(p.format == REMOCT_FORMAT_VORBIS && p.rate == 44100 && p.ch == 2 && p.pcm.size() == a.size()); CHECK(about(tone(p), 440, 0.5) && about(level(p, 0), 0.354, 0.01)); } } }
    { const Ogged o = ogg(fx::opus(w, 2, 2, "Björk", "Jóga")); CHECK(o.s.parts.size() == 1 && o.s.titles == std::vector<std::string>{"Björk - Jóga"}); if (o.s.parts.size() == 1) { const Part& p = o.s.parts[0]; CHECK(p.format == REMOCT_FORMAT_OPUS && p.rate == 48000 && p.pcm.size() == w.size()); CHECK(about(tone(p), 440, 0.5) && about(level(p, 0), 0.354, 0.01)); } }   // exactly as long: the encoder's delay in front and its padding behind are gone
    { const Ogged o = ogg(fx::opus(w, 2, 2, "", "", -1541)); CHECK(o.s.parts.size() == 1 && about(level(o.s.parts[0], 0), 0.177, 0.006)); }                         // the header's gain, -6.02 dB
    { const Ogged o = ogg(fx::opus(fx::sine(1, 48000, 1, 440), 1, 2)); CHECK(o.s.parts.size() == 1 && o.s.parts[0].ch == 1 && about(tone(o.s.parts[0]), 440, 0.5)); }
    for (int only : {1, 5}) { const Pcm six = fx::sine(1, 48000, 6, 80, 0.5, only); for (const Bytes& b : {fx::opus(six, 6, 2), fx::vorbis(six, 48000, 6, 2)}) { const Ogged o = ogg(b); CHECK(o.s.parts.size() == 1 && o.s.parts[0].ch == 6); if (o.s.parts.size() == 1) for (int c = 0; c < 6; ++c) CHECK(c == only ? level(o.s.parts[0], c) > 0.25 : level(o.s.parts[0], c) < 0.05); } }   // each channel where it belongs
    auto flacOgg = [](const Bytes& f, int serial) { struct S { fx::Ogg o; int64_t n = 0; explicit S(int k) : o(k) {} void frame(const uint8_t* p, size_t k, const flac::Head& h) { n += h.block; o.put(p, k, n); } void title(const std::string&) {} } s(serial);
        Bytes h = {0x7F,'F','L','A','C',1,0,0,1}; h.insert(h.end(), f.begin(), f.begin() + 42); s.o.put(h.data(), h.size(), 0); const size_t at = fx::flacFrames(f); s.o.put(f.data() + 42, at - 42, 0); flac::Splitter q; q.feed(f.data() + at, f.size() - at, s); q.finish(s); s.o.pages(true); return s.o.out; };
    const Bytes of = flacOgg(fx::flac(a, 44100, 2, "C", "3"), 3);
    { const Ogged o = ogg(of); CHECK(o.s.parts.size() == 1 && o.s.parts[0].pcm == a && o.s.parts[0].format == REMOCT_FORMAT_FLAC); CHECK(o.s.titles == std::vector<std::string>{"C - 3"}); }
    { // A station: song after song, each a stream of its own, here also with another codec and rate.
        Bytes c = fx::vorbis(a, 44100, 2, 1, "A", "1"); fx::add(c, fx::opus(w, 2, 2, "B", "2")); fx::add(c, of); fx::add(c, fx::vorbis(m, 22050, 1, 4)); for (size_t step : {(size_t)0, (size_t)7}) { const Ogged o = ogg(c, step); CHECK(!o.cannot && o.s.parts.size() == 4);
        if (o.s.parts.size() == 4) { CHECK(o.s.parts[0].pcm.size() == a.size()); CHECK(o.s.parts[1].pcm.size() == w.size()); CHECK(o.s.parts[2].pcm == a); CHECK(o.s.parts[3].pcm.size() == m.size() && about(tone(o.s.parts[3]), 300, 0.5)); } CHECK((o.s.titles == std::vector<std::string>{"A - 1", "B - 2", "C - 3", ""})); } }
    { // Joined in the middle: silent until the next song begins, and no reason to give up.
        Bytes c = fx::vorbis(a, 44100, 2, 1); c.erase(c.begin(), c.begin() + (long)c.size() / 2); const Ogged none = ogg(c); CHECK(none.s.parts.empty() && !none.cannot); fx::add(c, fx::opus(w, 2, 2)); const Ogged o = ogg(c); CHECK(o.s.parts.size() == 1 && o.s.parts[0].pcm.size() == w.size()); }
    for (const Bytes& full : {fx::vorbis(fx::sine(20, 44100, 2, 440), 44100, 2, 1), fx::opus(w, 2, 2), of}) { // Bytes lost in the middle: shorter, right before and after, nothing made up.
        Bytes c = full; const size_t mid = c.size() / 2; c.erase(c.begin() + (long)mid, c.begin() + (long)mid + 5000); const Ogged o = ogg(c); const Ogged all = ogg(full); CHECK(o.s.parts.size() == 1); if (o.s.parts.size() == 1) { CHECK(o.s.parts[0].pcm.size() < all.s.parts[0].pcm.size()); CHECK(o.s.parts[0].pcm.size() > all.s.parts[0].pcm.size() / 4); CHECK(about(tone(o.s.parts[0], 0, o.s.parts[0].frames() - 8000), 440, 3)); } }
    { // Two streams at once, picture first: the audio is found.
        Bytes th = {0x80,'t','h','e','o','r','a',3,2,1}; const Bytes v = fx::vorbis(a, 44100, 2, 1); Bytes c = page(th, 77); fx::add(c, v); const Ogged o = ogg(c); CHECK(!o.cannot && o.s.parts.size() == 1); std::string n; CHECK(oggc::look(c.data(), c.size(), n) == 1 && n == "Vorbis"); }
    { // Pages of another stream between those of the audio: not a sound of them is taken.
        const Bytes v = fx::vorbis(a, 44100, 2, 1), u = fx::vorbis(fx::sine(2, 44100, 2, 1000), 44100, 2, 9); auto pages = [](const Bytes& b) { std::vector<Bytes> l; for (size_t i = 0; i + 4 <= b.size(); ++i) if (!std::memcmp(&b[i], "OggS", 4)) l.emplace_back(); size_t k = 0; for (size_t i = 0; i < b.size(); ++i) { if (i + 4 <= b.size() && !std::memcmp(&b[i], "OggS", 4)) ++k; if (k) l[k - 1].push_back(b[i]); } return l; };
        const auto x = pages(v), y = pages(u); Bytes c = x[0]; fx::add(c, y[0]); for (size_t i = 1; i < std::max(x.size(), y.size()); ++i) { if (i < x.size()) fx::add(c, x[i]); if (i < y.size()) fx::add(c, y[i]); } const Ogged o = ogg(c), alone = ogg(v); CHECK(o.s.parts.size() == 1 && o.s.parts[0].pcm == alone.s.parts[0].pcm); }
    { // A damaged FLAC packet on a page that is right: that packet is missing, and nothing else.
        Bytes src = of, out; ogg_sync_state y; ogg_sync_init(&y); std::memcpy(ogg_sync_buffer(&y, (long)src.size()), src.data(), src.size()); ogg_sync_wrote(&y, (long)src.size()); ogg_page g; int k = 0; while (ogg_sync_pageout(&y, &g) == 1) { if (++k == 4) g.body[g.body_len / 2] ^= 0x10; ogg_page_checksum_set(&g); out.insert(out.end(), g.header, g.header + g.header_len); out.insert(out.end(), g.body, g.body + g.body_len); } ogg_sync_clear(&y);
        const Ogged o = ogg(out); CHECK(k > 4 && o.s.parts.size() == 1 && a.size() - o.s.parts[0].pcm.size() == 1152 * 2); }
    // The checksum covers the whole packet, and nothing that fails it reaches the decoder. Neither is seen by the decoder itself.
    auto repage = [](const Bytes& f, auto change) { Bytes src = f, out; ogg_sync_state y; ogg_sync_init(&y); std::memcpy(ogg_sync_buffer(&y, (long)src.size()), src.data(), src.size()); ogg_sync_wrote(&y, (long)src.size()); ogg_page g; ogg_stream_state in, to; ogg_stream_init(&in, 3); ogg_stream_init(&to, 3); int k = 0; auto put = [&] { while (ogg_stream_flush(&to, &g) != 0) { out.insert(out.end(), g.header, g.header + g.header_len); out.insert(out.end(), g.body, g.body + g.body_len); } };
        while (ogg_sync_pageout(&y, &g) == 1) { ogg_stream_pagein(&in, &g); ogg_packet p; while (ogg_stream_packetout(&in, &p) == 1) { Bytes b(p.packet, p.packet + p.bytes); change(k++, b); p.packet = b.data(); p.bytes = (long)b.size(); ogg_stream_packetin(&to, &p); put(); } } ogg_stream_clear(&in); ogg_stream_clear(&to); ogg_sync_clear(&y); return out; };
    { const Ogged same = ogg(repage(of, [](int, Bytes&) {})); CHECK(same.s.parts.size() == 1 && same.s.parts[0].pcm == a);
      const Ogged o = ogg(repage(of, [](int k, Bytes& b) { if (k == 20) b.insert(b.end(), 64, 0x55); })); CHECK(o.s.parts.size() == 1 && a.size() - o.s.parts[0].pcm.size() == 1152 * 2); }   // 64 bytes behind a good frame. Zeros would not do: they leave a checksum of 0 as it is
    { std::mt19937 r(5); const Pcm loud = [&] { Pcm n(44100); for (auto& x : n) x = (int16_t)r(); return n; }(); const Bytes lf = flacOgg(fx::flac(loud, 44100, 2), 3); size_t heard = 0; int hurt = 0; for (int i = 0; i < 300; ++i) { hurt = 0; const Ogged o = ogg(repage(lf, [&](int k, Bytes& b) { if (k > 2 && b.size() > 20 && r() % 4 == 0) { const size_t at = 8 + r() % (b.size() - 8); b[at] ^= (uint8_t)(1 + r() % 255); ++hurt; } })); size_t n = 0; for (const auto& p : o.s.parts) n += p.pcm.size(); heard += n; if (n + (size_t)hurt * 1152 * 2 < loud.size() || (hurt > 1 && n >= loud.size())) { CHECK(!"a damaged packet cost another one, or was played"); break; } } CHECK(heard > 0); }
    { // What cannot be played has a name.
        Bytes c = page({'S','p','e','e','x',' ',' ',' ','1'}, 5); std::string n; CHECK(oggc::look(c.data(), c.size(), n) == -1); c = page({'S','p','e','e','x',' ',' ',' ','1'}, 5, true); const Ogged o = ogg(c); CHECK(o.cannot && o.found == "Speex" && o.s.parts.empty()); CHECK(oggc::look(c.data(), c.size(), n) == 0 && n == "Speex");
        fx::add(c, fx::opus(w, 2, 2)); CHECK(!ogg(c).cannot && ogg(c).s.parts.size() == 1);                                                                      // and the next song may be one that can
        for (int fam : {2, 255}) { Bytes h = {'O','p','u','s','H','e','a','d',1,2,0,0,0,0,0,0,0,0,(uint8_t)fam,1,1,0,1}; const Bytes b = page(h, 6, true); CHECK(ogg(b).cannot); }
        Bytes h = {'O','p','u','s','H','e','a','d',1,0,0,0,0,0,0,0,0,0,0}; const Bytes b = page(h, 6, true); CHECK(ogg(b).cannot); }
    for (size_t n = 0; n < 40; ++n) { std::string name; const Bytes v = fx::vorbis(m, 22050, 1, 1); CHECK(oggc::look(v.data(), n, name) == -1); }

    // ── Titles ──
    { const Bytes c = fx::comments("A", "B"); CHECK(oggc::title(c.data(), c.size()) == "A - B"); for (size_t n = 0; n < c.size(); ++n) (void)oggc::title(c.data(), n); const Bytes only = fx::comments("", "B"); CHECK(oggc::title(only.data(), only.size()) == "B"); Bytes big = c; big[0] = big[1] = big[2] = big[3] = 0xFF; CHECK(oggc::title(big.data(), big.size()).empty()); }
    // ── Damage everywhere: it ends, stays in bounds (sanitizer build), and lets no wrong frame through ──
    std::mt19937 rng(9); const Pcm small = fx::sine(0.3, 48000, 2, 440); const Bytes seeds[] = {fx::flac(small, 48000, 2, "A", "B"), fx::vorbis(small, 48000, 2, 1, "A", "B"), fx::opus(small, 2, 2, "A", "B"), flacOgg(fx::flac(small, 48000, 2), 3)};
    for (int i = 0; i < 1200; ++i) { Bytes b = seeds[i % 4]; for (int k = 0; k < 1 + i % 9; ++k) { const size_t at = rng() % b.size(); switch (rng() % 3) { case 0: b[at] ^= (uint8_t)(1u << rng() % 8); break; case 1: b.erase(b.begin() + (long)at, b.begin() + (long)std::min(b.size(), at + rng() % 300)); break; default: b.insert(b.begin() + (long)at, rng() % 60, (uint8_t)rng()); } if (b.empty()) b.push_back(0); }
        if (i % 4 == 0) (void)native(b, 0, (uint32_t)i); else (void)ogg(b, 0, (uint32_t)i); }
    for (int i = 0; i < 300; ++i) { // Pages with a right checksum around packets that are wrong, so that the decoders see them.
        Bytes src = seeds[1 + i % 3], out; ogg_sync_state y; ogg_sync_init(&y); std::memcpy(ogg_sync_buffer(&y, (long)src.size()), src.data(), src.size()); ogg_sync_wrote(&y, (long)src.size()); ogg_page g; while (ogg_sync_pageout(&y, &g) == 1) { if (g.body_len && rng() % 4 == 0) for (int k = 0; k < 3; ++k) g.body[rng() % (size_t)g.body_len] = (uint8_t)rng(); ogg_page_checksum_set(&g); out.insert(out.end(), g.header, g.header + g.header_len); out.insert(out.end(), g.body, g.body + g.body_len); } ogg_sync_clear(&y); (void)ogg(out, 0, (uint32_t)i); }
    std::printf(g_fail ? "ogg_flac_test: %d FAILURE(S)\n" : "ogg_flac_test: ALL PASS\n", g_fail); return g_fail != 0;
}
