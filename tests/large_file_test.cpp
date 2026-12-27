// large_file_test: files larger than 2 GB and 4 GB, and recordings longer than 27 hours. The
// large files are sparse: they have their size but take little room. The audio in them stands
// at a few places around the limits and is different at each, so a position that was cut to
// 32 bits is heard as a wrong sample. No sound device is used.
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#include "audio_fixtures.h"
#include "private_temp.h"
#include "ConvertJob.h"
#include "CueResolve.h"
#include "EncoderFactory.h"
#include "FileBytes.h"
#include "LocalFileSource.h"
#include "Mp4Mux.h"
#include "MuxWriter.h"
#include "TagFile.h"
#include "TagWrite.h"
#include "WavEncoder.h"

#include <fdk-aac/aacenc_lib.h>
#include <taglib/tfilestream.h>
#ifdef _WIN32
#  include <winioctl.h>
#endif

#include <chrono>
#include <cmath>
#include <functional>
#include <map>

using namespace std;
static int bad = 0, good = 0;
static void ok(bool b, const string& s) { if (b) ++good; else ++bad; if (!b || getenv("VERBOSE")) { printf("%s %s\n", b ? "ok  " : "FAIL", s.c_str()); fflush(stdout); } }
static string dir;
static constexpr uint64_t K2 = 1ull << 31, K4 = 1ull << 32;
using fx::Bytes;

// ── a file with holes ──
struct Sparse {
    FILE* f; bool good;
    explicit Sparse(const string& path) : f(port::fopenUtf8(path, "wb")), good(f) {
#ifdef _WIN32
        DWORD n = 0; good = good && DeviceIoControl((HANDLE)_get_osfhandle(_fileno(f)), FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &n, nullptr);
#endif
    }
    void put(uint64_t at, const void* p, size_t n) { good = good && FSEEK64(f, (long long)at, SEEK_SET) == 0 && fwrite(p, 1, n, f) == n; }
    void put(uint64_t at, const Bytes& b) { put(at, b.data(), b.size()); }
    bool done() { good = fclose(f) == 0 && good; f = nullptr; return good; }
};
static Bytes slurp(const string& p) { Bytes b; if (FILE* f = port::fopenUtf8(p, "rb")) { uint8_t x[65536]; for (size_t n; (n = fread(x, 1, sizeof x, f)) > 0;) b.insert(b.end(), x, x + n); fclose(f); } return b; }
static void spill(const string& p, const Bytes& b) { FILE* f = port::fopenUtf8(p, "wb"); fwrite(b.data(), 1, b.size(), f); fclose(f); }
static void le(Bytes& b, uint64_t v, int n) { while (n--) { b.push_back((uint8_t)v); v >>= 8; } }
static void be(Bytes& b, uint64_t v, int n) { while (n--) b.push_back((uint8_t)(v >> (8 * n))); }
static void text(Bytes& b, const char* s) { b.insert(b.end(), s, s + strlen(s)); }

// ── audio that says where it stands ──
static int16_t mark(uint64_t frame, int ch) { uint64_t x = (frame * 2 + (uint64_t)ch + 1) * 0x9E3779B97F4A7C15ull; x ^= x >> 29; x *= 0xBF58476D1CE4E5B9ull; return (int16_t)(x >> 48); }
static constexpr int kSome = 4096;
static bool same(LocalFileSource& s, uint64_t frame, const function<int(uint64_t, int)>& want, int frames = kSome) {
    vector<float> x((size_t)frames * 2); int got = 0;
    while (got < frames) { const uint32_t n = s.readFrames(x.data() + got * 2, (uint32_t)(frames - got)); if (!n) break; got += (int)n; }
    if (got != frames) { printf("     only %d frames at %llu\n", got, (unsigned long long)frame); return false; }
    for (int i = 0; i < frames; ++i) for (int c = 0; c < 2; ++c) { const int v = (int)lrintf(x[(size_t)(i * 2 + c)] * 32768), w = want(frame + (uint64_t)i, c); if (v != w) { printf("     frame %llu: %d, not %d\n", (unsigned long long)(frame + (uint64_t)i), v, w); return false; } }
    return true;
}
static uint64_t rest(LocalFileSource& s) { vector<float> x(8192); uint64_t n = 0; for (uint32_t g; (g = s.readFrames(x.data(), 4096)) > 0;) n += g; return n; }
static double secs(uint64_t frame) { return ((double)frame + 0.25) / 44100.0; }       // seekTo cuts to a whole frame

// ── WAV, and tracks of a cue sheet in it ──
static Bytes wavHead(uint64_t bytes, bool rf64) {
    Bytes b; text(b, rf64 ? "RF64" : "RIFF"); le(b, rf64 ? 0xFFFFFFFF : 36 + bytes, 4); text(b, "WAVE");
    if (rf64) { text(b, "ds64"); le(b, 28, 4); le(b, 72 + bytes, 8); le(b, bytes, 8); le(b, bytes / 4, 8); le(b, 0, 4); }
    text(b, "fmt "); le(b, 16, 4); le(b, 1, 2); le(b, 2, 2); le(b, 44100, 4); le(b, 176400, 4); le(b, 4, 2); le(b, 16, 2); text(b, "data"); le(b, rf64 ? 0xFFFFFFFF : bytes, 4); return b;
}
static void wav(const string& name, uint64_t frames, bool rf64) {
    const string p = dir + "/" + name; const Bytes h = wavHead(frames * 4, rf64);
    vector<uint64_t> at = { 0, 1000000, (K2 - h.size()) / 4 - 2000, (K2 - h.size()) / 4 + 50000 };
    if (rf64) for (uint64_t x : { (K4 - h.size()) / 4 - 2000, (K4 - h.size()) / 4 + 50000 }) at.push_back(x);
    const uint64_t t2 = 220ull * 60 * 44100, t3 = 235ull * 60 * 44100; at.push_back(t2); at.push_back(t3); at.push_back(frames - kSome);
    map<uint64_t, bool> audio; Sparse f(p); f.put(0, h);
    for (uint64_t a : at) { vector<int16_t> v; for (int i = 0; i < kSome; ++i) for (int c = 0; c < 2; ++c) v.push_back(mark(a + (uint64_t)i, c)); f.put(h.size() + a * 4, v.data(), v.size() * 2); audio[a] = true; }
    ok(f.done() && filesystem::file_size(p) == h.size() + frames * 4, name + ": made, " + to_string((h.size() + frames * 4) >> 20) + " MB");
    auto want = [&](uint64_t n, int c) { auto i = audio.upper_bound(n); return i != audio.begin() && n < prev(i)->first + kSome ? (int)mark(n, c) : 0; };
    LocalFileSource s; if (!s.open(p)) { ok(false, name + ": does not open"); return; }
    ok(s.info().duration_sec == (int)(frames / 44100) && s.info().sample_rate == 44100 && s.info().channels == 2 && s.info().bitrate_kbps == 1411, name + ": length " + to_string(s.info().duration_sec) + " of " + to_string(frames / 44100) + " s, " + to_string(s.info().bitrate_kbps) + " kbps");
    ok(cue::detail::audioLengthFrames(p) / 4410 == frames / 4410, name + ": length for a cue sheet");
    for (int pass = 0; pass < 2; ++pass) for (size_t i = 0; i < at.size(); ++i) { const uint64_t a = at[pass ? at.size() - 1 - i : i]; s.seekTo(secs(a)); ok(same(s, a, want) && fabs(s.positionSec() - (double)(a + kSome) / 44100) < 1e-3, name + ": heard at " + to_string(a / 44100) + " s"); }
    s.seekTo(secs(frames - 50000)); ok(rest(s) == 50000, name + ": plays to its end");
    s.close();
    spill(dir + "/" + name + ".cue", [&] { Bytes c; text(c, ("FILE \"" + name + "\" WAVE\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n  TRACK 02 AUDIO\n    INDEX 01 220:00:00\n  TRACK 03 AUDIO\n    TITLE \"Three\"\n    INDEX 01 235:00:00\n").c_str()); return c; }());
    const string sheet = dir + "/" + name + ".cue"; const string c2 = cue::makePath(sheet, 2), c3 = cue::makePath(sheet, 3);
    if (!s.open(c2)) { ok(false, name + ": cue track 2 does not open"); return; }
    ok(s.info().duration_sec == 900 && same(s, t2, want), name + ": cue track 2, " + to_string(s.info().duration_sec) + " s"); s.close();
    ok(s.open(c3) && s.info().duration_sec == (int)((frames - t3) / 44100) && same(s, t3, want), name + ": cue track 3, " + to_string(s.info().duration_sec) + " s"); s.close();
    if (rf64) return;                                                                        // hours long: one is enough
    for (RipFormat fmt : { RipFormat::Wav, RipFormat::Flac }) {
        const string out = convertDstPath(c3, fmt); ok(ConvertJob::convertOne(c3, out, fmt, {}) == ConvertJob::Result::Converted, name + ": converted to " + out.substr(out.size() - 4));
        ok(s.open(out) && same(s, t3, want), "  its start"); s.seekTo(secs(frames - t3 - kSome)); ok(same(s, frames - kSome, want) && rest(s) == 0, "  its end"); s.close();
    }
}

// ── writing a long WAV: the header only ──
static void wavWriter() {
    for (uint64_t declared : { 1000ull, 1063004000ull, 1073741816ull, 1073741817ull, 2000000000ull }) {
        const string p = dir + "/w" + to_string(declared) + ".wav"; WavEncoder e; vector<int16_t> v; for (int i = 0; i < 1000; ++i) for (int c = 0; c < 2; ++c) v.push_back(mark((uint64_t)i, c));
        const bool w = e.open(p, declared) && e.writeFrames(v.data(), 1000) && e.finalize(true); const Bytes b = slurp(p); const bool rf = b.size() > 4 && b[1] == 'F';
        LocalFileSource s; ok(w && rf == (declared > 1063004341) && b.size() == (rf ? 4080u : 4044u) && s.open(p) && same(s, 0, [](uint64_t n, int c) { return (int)mark(n, c); }, 1000) && rest(s) == 0, to_string(declared) + " frames: " + string(b.begin(), b.begin() + 4) + ", " + to_string(b.size()) + " bytes");
        s.close(); string t[5] = {"a", "b", "c", "d", "2000"}; const bool saved = tagwrite::save(p, t); ok(saved == !rf && (saved || slurp(p) == b), saved ? "  takes tags" : "  tags are refused, the file is as it was");
    }
}

// ── FLAC behind 2 GB of padding ──
static bool encode(RipFormat fmt, const string& p, const fx::Pcm& pcm) { auto e = makeEncoder(fmt, {}); return e && e->open(p, pcm.size() / 2) && e->writeFrames(pcm.data(), pcm.size() / 2) && e->finalize(true); }
static fx::Pcm marks(double s) { fx::Pcm p; for (uint64_t i = 0; i < (uint64_t)(s * 44100); ++i) for (int c = 0; c < 2; ++c) p.push_back(mark(i, c)); return p; }
static void flac(uint64_t behind) {
    const string p = dir + "/pad.flac"; { const string x[5] = {"Title", "Artist", "", "", ""}; ok(encode(RipFormat::Flac, p, marks(20)) && tagwrite::save(p, x), "FLAC made"); } const Bytes b = slurp(p); const size_t audio = fx::flacFrames(b); const auto want = [](uint64_t n, int c) { return (int)mark(n, c); };
    Bytes h(b.begin(), b.begin() + (long)audio); size_t last = 4; while (!(h[last] & 0x80)) last += 4 + ((size_t)h[last + 1] << 16 | (size_t)h[last + 2] << 8 | h[last + 3]);
    h[last] &= 0x7F; Sparse f(p); f.put(0, h); uint64_t at = h.size();
    while (at < behind) { const bool end = at + 4 + 0xFFFFFF >= behind; const uint8_t block[4] = { (uint8_t)(end ? 0x81 : 1), 0xFF, 0xFF, 0xFF }; f.put(at, block, 4); at += 4 + 0xFFFFFF; }
    f.put(at, b.data() + audio, b.size() - audio); ok(f.done(), "FLAC behind " + to_string(at >> 20) + " MB: made");
    auto check = [&](const string& what) { LocalFileSource s; ok(s.open(p) && s.info().duration_sec == 20 && s.info().artist == "Artist", what + ": length " + to_string(s.info().duration_sec) + " s, tags"); for (uint64_t x : { 0ull, 500000ull, 877000ull, 100000ull }) { s.seekTo(secs(x)); ok(same(s, x, want), what + ": heard at " + to_string(x / 44100) + " s"); } };
    check("FLAC"); string t[5] = {"New title", "Artist", "", "", ""}; ok(tagwrite::save(p, t), "a tag is written"); check("and after it"); LocalFileSource s; ok(s.open(p) && s.info().title == "New title", "the tag is there"); ok(s.seekTo(0) && rest(s) == 882000, "and all of the audio");
}

// ── MP4: the audio far into the file ──
static size_t find(const Bytes& b, const char* t) { for (size_t i = 4; i + 4 <= b.size(); ++i) if (!memcmp(&b[i], t, 4)) return i - 4; return 0; }
static uint32_t u32(const Bytes& b, size_t i) { return (uint32_t)b[i] << 24 | (uint32_t)b[i + 1] << 16 | (uint32_t)b[i + 2] << 8 | b[i + 3]; }
static vector<float> part(LocalFileSource& s, double t, size_t n = 4096) { s.seekTo(t); vector<float> x(n * 2); size_t g = 0; while (g < n) { const uint32_t k = s.readFrames(&x[g * 2], (uint32_t)(n - g)); if (!k) break; g += k; } x.resize(g * 2); return x; }
static fx::Pcm sweep(double s) { fx::Pcm p; for (int i = 0; i < (int)(s * 44100); ++i) for (int c = 0; c < 2; ++c) { const double t = i / 44100.0; p.push_back((int16_t)(9000 * sin(6.283185307 * ((c ? 300 : 200) + 60 * t) * t))); } return p; }
static void mp4(uint64_t gap, bool before) {
    const string a = dir + "/a.m4a", p = dir + (before ? "/gap" : "/mdat") + to_string(gap >> 30) + ".m4a", what = string(before ? "M4A behind a gap of " : "M4A with audio data of ") + to_string(gap >> 20) + " MB"; if (!filesystem::exists(a)) ok(encode(RipFormat::M4a, a, sweep(20)), "M4A made");
    Bytes b = slurp(a); const size_t moov = find(b, "moov"), mdat = find(b, "mdat"), old = u32(b, moov); Bytes head(b.begin(), b.begin() + (long)mdat);
    // stco becomes co64, which is four bytes longer, and so does everything around it.
    const size_t stco = find(head, "stco"); for (const char* t : { "moov", "trak", "mdia", "minf", "stbl", "stco" }) { const size_t i = find(head, t); const uint32_t n = u32(head, i) + 4; for (int k = 0; k < 4; ++k) head[i + (size_t)k] = (uint8_t)(n >> (24 - 8 * k)); }
    memcpy(&head[stco + 4], "co64", 4); head.insert(head.begin() + (long)stco + 16, 4, 0); Bytes box; uint64_t audio, end;
    if (before) { be(box, 1, 4); text(box, "free"); be(box, 16 + gap, 8); audio = head.size() + 16 + gap + 8; end = audio + b.size() - mdat - 8; }
    else { const uint64_t all = gap + b.size() - mdat; if (all < K4) { be(box, all, 4); text(box, "mdat"); } else { be(box, 1, 4); text(box, "mdat"); be(box, all + 8, 8); } audio = head.size() + box.size() + gap; end = audio + b.size() - mdat - 8; }
    for (int k = 0; k < 8; ++k) head[stco + 16 + (size_t)k] = (uint8_t)(audio >> (56 - 8 * k)); ok(old + 4 == u32(head, moov), "the boxes");
    Sparse f(p); f.put(0, head); f.put(head.size(), box); if (before) f.put(audio - 8, b.data() + mdat, 8); f.put(audio, b.data() + mdat + 8, b.size() - mdat - 8); ok(f.done() && filesystem::file_size(p) == end, what + ": made");
    LocalFileSource s, o; if (!s.open(p) || !o.open(a)) { ok(false, what + ": does not open"); return; }
    ok(s.info().duration_sec == 20 && s.info().channels == 2, what + ": length " + to_string(s.info().duration_sec) + " s"); { tagfile::Ref r(p, true); ok(tagfile::audio(r, p).seconds() == 20, what + ": length in the list " + to_string(tagfile::audio(r, p).seconds()) + " s"); }
    for (double t : { 0.0, 7.0, 19.0, 3.0 }) { const auto x = part(s, t), y = part(o, t); ok(x.size() == 8192 && x == y, what + ": heard at " + to_string((int)t) + " s"); }
}
// 28 hours in little more than 40 MB: silent access units, and a sweep at the end.
static Bytes adts(const fx::Pcm& p) {
    Bytes out; HANDLE_AACENCODER e = nullptr; aacEncOpen(&e, 0, 2); aacEncoder_SetParam(e, AACENC_AOT, 2); aacEncoder_SetParam(e, AACENC_SAMPLERATE, 44100); aacEncoder_SetParam(e, AACENC_CHANNELMODE, MODE_2); aacEncoder_SetParam(e, AACENC_BITRATE, 128000); aacEncoder_SetParam(e, AACENC_TRANSMUX, TT_MP4_ADTS); aacEncEncode(e, nullptr, nullptr, nullptr, nullptr);
    for (size_t at = 0; at + 2048 <= p.size(); at += 2048) { INT_PCM in[2048]; for (size_t i = 0; i < 2048; ++i) in[i] = p[at + i]; uint8_t o[8192]; void *ip = in, *op = o; INT ii = IN_AUDIO_DATA, is = sizeof in, ie = sizeof(INT_PCM), oi = OUT_BITSTREAM_DATA, os = sizeof o, oe = 1; AACENC_BufDesc i{}, u{}; i.numBufs = u.numBufs = 1; i.bufs = &ip; i.bufferIdentifiers = &ii; i.bufSizes = &is; i.bufElSizes = &ie; u.bufs = &op; u.bufferIdentifiers = &oi; u.bufSizes = &os; u.bufElSizes = &oe; AACENC_InArgs ia{}; ia.numInSamples = 2048; AACENC_OutArgs oa{}; if (aacEncEncode(e, &i, &u, &ia, &oa) != AACENC_OK) break; out.insert(out.end(), o, o + oa.numOutBytes); }
    aacEncClose(&e); return out;
}
static void longM4a() {
    const vector<Bytes> quiet = fx::adtsUnits(adts(fx::Pcm(44100 * 2, 0))), loud = fx::adtsUnits(adts(sweep(4))); const uint64_t n = 28ull * 3600 * 44100 / 1024; ok(quiet.size() > 20 && loud.size() > 100, "access units");
    if (quiet.size() < 20 || loud.size() < 100) return;
    const Bytes& q = quiet[15]; const string a = dir + "/rec.m4a", c = dir + "/conv.m4a"; const uint64_t frames = (n + loud.size()) * 1024ull; framesync::FrameInfo fi, fl;
    auto info = [](const Bytes& u, framesync::FrameInfo& f) { Bytes h = {0xFF, 0xF1, 0x50, 0x80, 0, 0, 0xFC}; const size_t k = u.size() + 7; h[3] |= (uint8_t)(k >> 11); h[4] = (uint8_t)(k >> 3); h[5] = (uint8_t)(k << 5 | 0x1F); h.insert(h.end(), u.begin(), u.end()); framesync::adtsParse(h.data(), h.size(), f); return h; };
    M4aMuxWriter w; bool all = w.open(a); const Bytes qf = info(q, fi); for (uint64_t i = 0; i < n; ++i) all = all && w.writeFrame(qf.data(), (uint32_t)qf.size(), fi); for (const Bytes& u : loud) { const Bytes h = info(u, fl); all = all && w.writeFrame(h.data(), (uint32_t)h.size(), fl); } ok(all && w.finalize(true), "a recording of 28 hours");
    mp4mux::Track t; t.asc = {0x12, 0x10}; t.sizes.assign((size_t)n, (uint32_t)q.size()); t.bytes = n * q.size(); for (const Bytes& u : loud) { t.sizes.push_back((uint32_t)u.size()); t.bytes += u.size(); }
    { const Bytes h = mp4mux::headM4a(t); FILE* f = port::fopenUtf8(c, "wb"); auto put = [&](const Bytes& b) { fwrite(b.data(), 1, b.size(), f); }; put(h); for (uint64_t i = 0; i < n; ++i) put(q); for (const Bytes& u : loud) put(u); fclose(f); ok(filesystem::file_size(c) == h.size() + t.bytes, to_string(h.size() + t.bytes) + " bytes"); }
    t.bytes = K4; ok(mp4mux::headM4a(t).empty(), "more than 4 GB is refused");
    vector<float> heard; for (const string& p : { a, c }) { LocalFileSource s; ok(s.open(p) && s.info().duration_sec == (int)(frames / 44100), p.substr(dir.size() + 1) + ": length " + to_string(s.info().duration_sec) + " of " + to_string(frames / 44100) + " s");
        { tagfile::Ref r(p, true); ok(tagfile::audio(r, p).seconds() == (int)(frames / 44100), "  in the list " + to_string(tagfile::audio(r, p).seconds()) + " s"); }
        const auto x = part(s, (double)(n * 1024) / 44100 + 2, 8820); const double hz = x.empty() ? 0 : fx::pitch(x.data(), x.size() / 2, 2, 44100); ok(hz > 380 && hz < 540, "  the end is heard: " + to_string(hz) + " Hz"); heard.insert(heard.end(), x.begin(), x.end()); ok(rest(s) > 44100, "  to its end"); }
    ok(heard.size() == 35280 && equal(heard.begin(), heard.begin() + 17640, heard.begin() + 17640), "both the same");
}

// ── each decoder, from memory and from the disk ──
static void decoders() {
    const fx::Pcm p = sweep(12); fx::Pcm w; for (int i = 0; i < 12 * 48000; ++i) for (int c = 0; c < 2; ++c) w.push_back((int16_t)(9000 * sin(6.283185307 * (200 + 50 * i / 48000.0) * i / 48000.0)));
    const string d = dir + "/"; spill(d + "v.ogg", fx::vorbis(p, 44100, 2, 1)); spill(d + "o.opus", fx::opus(w, 2, 2)); spill(d + "x.aac", adts(p)); ok(encode(RipFormat::M4a, d + "x.m4a", p) && encode(RipFormat::WavPack, d + "x.wv", p), "files made");
    for (const char* n : { "v.ogg", "o.opus", "x.aac", "x.m4a", "x.wv" }) {
        vector<float> got[2]; int len[2] = {}; const uint64_t keep = FileBytes::in_memory;
        for (int disk = 0; disk < 2; ++disk) { FileBytes::in_memory = disk ? 0 : keep; LocalFileSource s; if (!s.open(d + n)) { ok(false, string(n) + " does not open"); continue; } len[disk] = s.info().duration_sec; for (double t : { 0.0, 9.0, 2.5, 11.5, 0.01, 6.0 }) { const auto x = part(s, t, 20000); got[disk].insert(got[disk].end(), x.begin(), x.end()); } s.seekTo(0); vector<float> x(1 << 20); for (uint32_t k; (k = s.readFrames(x.data(), 1000)) > 0;) got[disk].insert(got[disk].end(), x.begin(), x.begin() + k * 2); }
        FileBytes::in_memory = keep; ok(len[0] >= 11 && len[0] <= 12 && len[0] == len[1] && got[0].size() > 1200000 && got[0] == got[1], string(n) + ": the same from the disk, " + to_string(got[0].size() / 2) + " frames, length " + to_string(len[0]) + " s");
    }
    // Not what they seem: refused at once, not searched to the end and not taken for MP3.
    { const Bytes v = slurp(d + "v.ogg"), x = slurp(d + "x.wv"); const auto t = chrono::steady_clock::now();
      auto big = [&](const string& n, const Bytes& b, size_t k, uint64_t size) { Sparse f(d + n); f.put(0, b.data(), k); f.put(size - 1, "", 1); f.done(); LocalFileSource s; return s.open(d + n); };
      if (sizeof(long) == 4) ok(!big("big.ogg", v, v.size(), K2 + 5000), "Ogg Vorbis over 2 GB is refused where its library can not state the size");
      ok(!big("big.wv", x, 4, K4 + 5000), "a WavPack file without audio"); ok(!big("none.m4a", Bytes{0, 0, 0, 16, 'f', 't', 'y', 'p', 'M', '4', 'A', ' '}, 12, K4 + 5000), "an MP4 file without audio"); ok(!big("none.opus", Bytes{'O', 'g', 'g', 'S'}, 4, 3000000), "an Ogg file without audio");
      const long ms = (long)chrono::duration_cast<chrono::milliseconds>(chrono::steady_clock::now() - t).count(); ok(ms < 20000, "in " + to_string(ms) + " ms"); }
    // A table that says it has 4 billion access units of one byte.
    { Bytes b = slurp(d + "x.m4a"); const size_t i = find(b, "stsz"); for (int k = 0; k < 8; ++k) b[i + 12 + (size_t)k] = k < 4 ? k == 3 : 0xFF; spill(d + "crafted.m4a", b); LocalFileSource s; const bool o = s.open(d + "crafted.m4a"); ok(true, string("a crafted table: ") + (o ? "opened" : "refused")); }
}

#if REMOCT_TAG_STREAM
// ── the stream that TagLib gets on 32-bit Linux ──
static void stream() {
    mt19937 g(5); const string a = dir + "/s1", b = dir + "/s2"; int wrong = 0;
    for (int round = 0; round < 60; ++round) {                                               // the same work as TagLib's own
        Bytes x(1 + g() % 200000); for (auto& c : x) c = (uint8_t)g(); spill(a, x); spill(b, x); TagLib::FileStream s(a.c_str()); tagfile::Stream t(b);
        for (int i = 0; i < 12; ++i) { TagLib::ByteVector d((unsigned)(g() % (i % 3 ? 300 : 9000)), (char)g()); const TagLib::offset_t n = s.length(), at = (TagLib::offset_t)(g() % (uint32_t)(n + 1)); const size_t k = std::min<size_t>(g() % 5000, (size_t)(n - at)); wrong += n != t.length();
            switch (g() % 5) { case 0: s.insert(d, at, k); t.insert(d, at, k); break; case 1: s.removeBlock(at, k); t.removeBlock(at, k); break; case 2: s.seek(at); t.seek(at); s.writeBlock(d); t.writeBlock(d); wrong += s.tell() != t.tell(); break; case 3: s.truncate(at); t.truncate(at); break; default: s.seek(-(n - at), TagLib::IOStream::End); t.seek(-(n - at), TagLib::IOStream::End); wrong += s.readBlock(k) != t.readBlock(k) || s.tell() != t.tell(); } }
        wrong += !t.written(); }
    ok(wrong == 0 && slurp(a) == slurp(b), "720 changes as TagLib makes them"); ok([&] { Bytes p = slurp(a), q = slurp(b); return p == q; }(), "the same file");
    const string p = dir + "/s3"; const TagLib::ByteVector A("before", 6), B("behind", 6), N(3000000, 'n'); { Sparse f(p); f.put(K2 + 100, A.data(), 6); f.put(K2 + 9000000, B.data(), 6); f.done(); }
    { tagfile::Stream s(p); ok(s.length() == (TagLib::offset_t)(K2 + 9000006), "a length over 2 GB: " + to_string(s.length())); s.insert(N, (TagLib::offset_t)K2 + 106, 10); s.seek((TagLib::offset_t)K2 + 100); ok(s.readBlock(7) == TagLib::ByteVector("beforen", 7) && s.length() == (TagLib::offset_t)(K2 + 9000006 + 2999990), "inserted behind 2 GB"); s.seek(-6, TagLib::IOStream::End); ok(s.readBlock(100) == B, "what lay behind has moved"); s.removeBlock((TagLib::offset_t)K2 + 106, 2999990); s.seek((TagLib::offset_t)K2 + 9000000); ok(s.readBlock(100) == B && s.length() == (TagLib::offset_t)K2 + 9000006 && s.written(), "and removed again"); }
    { Bytes z(50, 1); spill(p, z); filesystem::permissions(p, filesystem::perms::owner_read); tagfile::Stream s(p); if (s.readOnly()) { s.insert(A, 0, 0); s.truncate(1); } ok(slurp(p) == z && s.length() == 50, "a file that must not be written"); filesystem::permissions(p, filesystem::perms::owner_all); }
    { tagfile::Stream s(dir + "/nothing"); ok(!s.isOpen() && s.length() == 0 && s.readBlock(5).isEmpty() && !s.written(), "no file"); }
}
#endif

int main() {
    PrivateTemp tmp; { const auto u = tmp.dir.u8string(); dir.assign(u.begin(), u.end()); }
    { const string p = dir + "/probe"; Sparse f(p); f.put(K4 * 2, "x", 1); if (!f.done()) { printf("SKIPPED: no sparse files of 8 GB in %s\n", dir.c_str()); return 77; } }
    const vector<pair<const char*, function<void()>>> all = {
        {"wav", [] { wav("big.wav", 650000000, false); }}, {"rf64", [] { wav("big64.wav", 1300000000, true); }}, {"writer", wavWriter}, {"flac", [] { flac(K2 + (100 << 20)); }},
        {"mp4", [] { mp4(K2 + 5000000, true); mp4(K4 + 5000000, true); mp4(K2 + 5000000, false); mp4(K4 + 5000000, false); }}, {"long", longM4a}, {"decoders", decoders},
#if REMOCT_TAG_STREAM
        {"stream", stream},
#endif
    };
    for (auto& [n, f] : all) { const auto t = chrono::steady_clock::now(); const int b = bad; f(); printf("%-9s %s, %.1f s\n", n, bad == b ? "good" : "WRONG", chrono::duration<double>(chrono::steady_clock::now() - t).count()); fflush(stdout); }
    printf("%s, %d checks, %d wrong\n", bad ? "FAILED" : "PASSED", good + bad, bad); return bad != 0;
}
