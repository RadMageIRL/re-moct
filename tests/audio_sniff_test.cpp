// audio_sniff_test: the format of a stream from its first bytes, and from its type.
#include "AudioSniff.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>
using sniff::Kind; using Bytes = std::vector<uint8_t>;
static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %d  %s\n", __LINE__, #c); } } while (0)
static Bytes adts(int frames, size_t len) {
    Bytes b; for (int i = 0; i < frames; ++i) { Bytes f(len, 0x21); f[0] = 0xFF; f[1] = 0xF1; f[2] = 0x50; f[3] = (uint8_t)(0x80 | len >> 11); f[4] = (uint8_t)(len >> 3); f[5] = (uint8_t)(len << 5 | 0x1F); f[6] = 0xFC; b.insert(b.end(), f.begin(), f.end()); } return b;
}
static Bytes mpeg(int frames, uint8_t b1, uint8_t b2, size_t len) {
    Bytes b; for (int i = 0; i < frames; ++i) { Bytes f(len, 0x21); f[0] = 0xFF; f[1] = b1; f[2] = b2; f[3] = 0; b.insert(b.end(), f.begin(), f.end()); } return b;
}
static Kind of(const Bytes& b) { return sniff::frames(b.data(), b.size()).kind; }
static Kind box(std::string s, size_t n = 600) { s.resize(std::max(n, s.size()), ' '); return sniff::container((const uint8_t*)s.data(), s.size()); }
static Bytes cut(Bytes b, size_t n) { b.erase(b.begin(), b.begin() + (long)n); return b; }
int main() {
    CHECK(of(adts(6, 200)) == Kind::AAC);
    CHECK(of(cut(adts(6, 200), 137)) == Kind::AAC);                 // joined in the middle of a frame
    CHECK(of(adts(3, 200)) == Kind::Undecided);                     // three are not enough
    CHECK(of(mpeg(6, 0xFB, 0x90, 417)) == Kind::MPEG);              // MPEG-1 layer III, 128 kbps, 44.1 kHz
    CHECK(of(cut(mpeg(6, 0xFB, 0x90, 417), 400)) == Kind::MPEG);
    CHECK(of(mpeg(6, 0xF3, 0x40, 104)) == Kind::MPEG);              // MPEG-2 layer III, 32 kbps, 22.05 kHz
    CHECK(of(mpeg(6, 0xFD, 0xA4, 576)) == Kind::MPEG);              // layer II, 192 kbps, 48 kHz
    CHECK(of(mpeg(6, 0xFB, 0x90, 300)) == Kind::Undecided);         // headers that do not lead to each other
    Bytes tag = {'I','D','3',4,0,0,0,0,0,20}; tag.resize(30, 0xFF); const Bytes a = adts(6, 200); tag.insert(tag.end(), a.begin(), a.end());
    CHECK(of(tag) == Kind::AAC);                                    // a tag full of 0xFF in front
    { const Bytes x = adts(6, 200); const auto r = sniff::frames(x.data(), x.size()); CHECK(r.at == 0 && r.steady && r.last.sample_rate == 44100); CHECK((int)(r.bits / r.secs) == 193 * 8 * 44100 / 1024); }   // without the headers
    { const Bytes x = mpeg(6, 0xFD, 0xA4, 576); CHECK(sniff::frames(x.data(), x.size()).layer2); const Bytes y = cut(mpeg(6, 0xFB, 0x90, 417), 17); const auto r = sniff::frames(y.data(), y.size()); CHECK(!r.layer2 && r.at == 400 && (int)(r.bits / r.secs / 1000 + .5) == 128); }
    { Bytes x = mpeg(6, 0xFB, 0x90, 417); const Bytes y = mpeg(6, 0xFB, 0x94, 384); x.insert(x.end(), y.begin(), y.end()); CHECK(!sniff::frames(x.data(), x.size()).steady); }
    CHECK(box("OggS") == Kind::Ogg); CHECK(box("fLaC") == Kind::Flac); CHECK(box(std::string("\0\0\0 ftypM4A ", 12)) == Kind::Mp4); CHECK(box(std::string("\0\0\0 moof", 8)) == Kind::Mp4);
    CHECK(box("#EXTM3U\n#EXT-X-VERSION:3\n") == Kind::Hls); CHECK(box("\xEF\xBB\xBF#EXTM3U\r\n#EXT-X-STREAM-INF:X\n") == Kind::Hls); CHECK(box("#EXTM3U\nhttp://a/b.mp3\n") == Kind::Playlist); CHECK(box("[playlist]\nFile1=http://a\n") == Kind::Playlist);
    CHECK(box("\r\n <!DOCTYPE html><html>") == Kind::Web); CHECK(box("<html>") == Kind::Web); CHECK(box("<?xml ") == Kind::Web); CHECK(box("plain words") == Kind::Undecided); CHECK(box("") == Kind::Undecided);
    { Bytes t(600, 0); t[0] = t[188] = t[376] = 0x47; CHECK(sniff::container(t.data(), t.size()) == Kind::Ts); t[376] = 0; CHECK(sniff::container(t.data(), t.size()) == Kind::Undecided); }
    for (size_t n = 0; n < 12; ++n) for (const char* m : {"OggS", "fLaC", "\xEF\xBB\xBF"}) { const Bytes b(m, m + std::min(n, std::strlen(m))); (void)sniff::container(b.data(), b.size()); }
    for (Kind k : {Kind::Mp4, Kind::Ts, Kind::Playlist, Kind::Web}) CHECK(*sniff::unsupported(k)); for (Kind k : {Kind::Undecided, Kind::MPEG, Kind::AAC, Kind::Hls, Kind::Ogg, Kind::Flac}) CHECK(!*sniff::unsupported(k));
    CHECK(of({}) == Kind::Undecided); CHECK(of({0xFF}) == Kind::Undecided); CHECK(of(Bytes(4096, 0xFF)) == Kind::Undecided);
    std::mt19937 rng(7); int hit = 0;                               // noise must not look like audio
    for (int i = 0; i < 400; ++i) { Bytes b(16384); for (auto& x : b) x = (uint8_t)rng(); hit += of(b) != Kind::Undecided; }
    CHECK(hit == 0);
    for (const Bytes& f : {mpeg(4, 0xFB, 0x90, 417), adts(4, 200)})  // any cut is in bounds; needs the sanitizer build
        for (size_t n = 0; n <= f.size(); ++n) (void)of(Bytes(f.begin(), f.begin() + (long)n));
    Bytes both = mpeg(6, 0xFB, 0x90, 417);                          // MP3 whose bytes also give the right ADTS length
    for (size_t i = 0; i < both.size(); i += 417) { both[i + 3] = 417 >> 11; both[i + 4] = (uint8_t)(417 >> 3); both[i + 5] = (uint8_t)(417 << 5); }
    CHECK(of(both) == Kind::MPEG);
    CHECK(sniff::contentType("audio/aacp") == Kind::AAC); CHECK(sniff::contentType("Audio/AAC; x=1") == Kind::AAC);
    CHECK(sniff::contentType("audio/mpeg") == Kind::MPEG); for (const char* t : {"application/ogg", "audio/ogg; codecs=opus", "Audio/Vorbis", "audio/x-opus"}) CHECK(sniff::contentType(t) == Kind::Ogg);
    CHECK(sniff::contentType("audio/flac") == Kind::Flac && sniff::contentType("audio/x-flac") == Kind::Flac);
    CHECK(sniff::contentType("text/html") == Kind::Undecided); CHECK(sniff::contentType("") == Kind::Undecided);
    // A new Ogg or FLAC stream in the middle of other bytes: only a first page, only a real header.
    { Bytes b(300, 7); Kind k = Kind::Undecided; CHECK(sniff::findBox(b.data(), b.size(), k) == 300 && k == Kind::Undecided); const uint8_t og[6] = {'O','g','g','S',0,2}, fl[8] = {'f','L','a','C',0x80,0,0,34};
      std::copy(og, og + 6, b.begin() + 90); CHECK(sniff::findBox(b.data(), b.size(), k) == 90 && k == Kind::Ogg); b[95] = 0; CHECK(sniff::findBox(b.data(), b.size(), k) == 300); std::copy(fl, fl + 8, b.begin() + 200); CHECK(sniff::findBox(b.data(), b.size(), k) == 200 && k == Kind::Flac); const uint8_t in[5] = {0x7F,'F','L','A','C'}; std::copy(in, in + 5, b.begin() + 191); CHECK(sniff::findBox(b.data(), b.size(), k) == 300); b[191] = 0; CHECK(sniff::findBox(b.data(), b.size(), k) == 200); b[207] = 33; CHECK(sniff::findBox(b.data(), b.size(), k) == 300); for (size_t n = 0; n < 230; ++n) (void)sniff::findBox(b.data(), n, k); }
    // The mark of FLAC inside Ogg, when the read before it took its beginning. What follows tells the two apart.
    for (size_t cut = 0; cut <= 9; ++cut) { Bytes b(100, 7); const uint8_t in[17] = {0x7F,'F','L','A','C',1,0,0,1,'f','L','a','C',0,0,0,34}, og[6] = {'O','g','g','S',0,0}; std::copy(in, in + 17, b.begin()); std::copy(og, og + 6, b.begin() + 51); b.erase(b.begin(), b.begin() + (long)cut);
        Kind k = Kind::Undecided; CHECK(sniff::findBox(b.data(), b.size(), k) == b.size() && k == Kind::Undecided); b[51 - cut] = 0; k = Kind::Undecided; CHECK(sniff::findBox(b.data(), b.size(), k) == (cut ? 9 - cut : b.size())); }
    // Decrypted data is judged by all of it, not by how it begins.
    { Bytes b(700000, 0x55); CHECK(!sniff::segment(b.data(), b.size())); const Bytes a4 = adts(6, 200); std::copy(a4.begin(), a4.end(), b.begin() + 650000); CHECK(sniff::segment(b.data(), b.size())); }
    { Bytes b(188 * 12, 1); for (size_t i = 188; i < b.size(); i += 188) b[i] = 0x47; CHECK(sniff::segment(b.data(), b.size())); CHECK(!sniff::segment(b.data(), 188 * 8)); }          // the first packet is spoiled
    { Bytes b(200, 1); std::copy_n("moof", 4, b.begin() + 4); CHECK(sniff::segment(b.data(), b.size())); CHECK(!sniff::segment(b.data(), 0)); }
    { std::mt19937 r2(11); for (int i = 0; i < 40; ++i) { Bytes b(400000); for (auto& x : b) x = (uint8_t)r2(); CHECK(!sniff::segment(b.data(), b.size())); } }
    std::printf(g_fail ? "audio_sniff_test: %d FAILURE(S)\n" : "audio_sniff_test: ALL PASS\n", g_fail); return g_fail != 0;
}
