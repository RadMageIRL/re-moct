// resampler_test: SincResampler, alone and behind LocalFileSource. What it adds to a tone, that a
// seek gives the samples that playing gives, that no frame is lost or added, and what it costs.
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#include "LocalFileSource.h"
#include "SincResampler.h"
#include "private_temp.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %d  %s\n", __LINE__, #c); } } while (0)
static constexpr double PI = 3.14159265358979323846;
using V = std::vector<float>;
static V tone(double hz, uint32_t rate, uint32_t frames, double amp = 0.5) { V v(frames * 2); for (uint32_t i = 0; i < frames; ++i) { v[i * 2] = (float)(amp * std::sin(2 * PI * hz * i / rate)); v[i * 2 + 1] = -v[i * 2]; } return v; }
struct Src { const V* v; size_t at = 0; uint32_t most = 1u << 30; uint32_t operator()(float* to, uint32_t n) { n = (uint32_t)std::min<size_t>({ n, most, v->size() / 2 - at }); std::copy_n(v->data() + at * 2, n * 2, to); at += n; return n; } };
static V all(SincResampler& r, Src s, uint64_t from = 0, uint32_t portion = 700) { s.at = std::min<size_t>(r.start(from), s.v->size() / 2); V o; V b(portion * 2); for (;;) { const uint32_t n = r.process(b.data(), portion, s); o.insert(o.end(), b.begin(), b.begin() + n * 2); if (n < portion) return o; } }
// The tone taken out: its level, and what is left, in dB.
static void fit(const V& b, double hz, double rate, double& level, double& rest) {
    const size_t n = b.size() / 2, t = n / 8; double ss = 0, cc = 0, sc = 0, ys = 0, yc = 0;
    for (size_t i = t; i < n - t; ++i) { const double a = 2 * PI * hz * (double)i / rate, s = std::sin(a), c = std::cos(a), y = b[i * 2]; ss += s * s; cc += c * c; sc += s * c; ys += y * s; yc += y * c; }
    const double D = ss * cc - sc * sc, A = (ys * cc - yc * sc) / D, B = (yc * ss - ys * sc) / D; double e = 0;
    for (size_t i = t; i < n - t; ++i) { const double a = 2 * PI * hz * (double)i / rate, y = b[i * 2] - A * std::sin(a) - B * std::cos(a); e += y * y; }
    level = 20 * std::log10(std::sqrt(A * A + B * B) / 0.5); rest = 20 * std::log10(std::sqrt(2 * e / (double)(n - 2 * t)) / 0.5 + 1e-12);
}
static std::string wav(const std::string& p, uint32_t rate, const V& v) {
    std::ofstream o(p, std::ios::binary); auto w = [&](uint32_t x, int n) { o.write((const char*)&x, n); }; const uint32_t bytes = (uint32_t)v.size() * 4;
    o << "RIFF"; w(36 + bytes, 4); o << "WAVEfmt "; w(16, 4); w(3, 2); w(2, 2); w(rate, 4); w(rate * 8, 4); w(8, 2); w(32, 2); o << "data"; w(bytes, 4); o.write((const char*)v.data(), bytes); return p;
}
static V drain(LocalFileSource& s, uint32_t portion = 512) { V o; V b(portion * 2); for (;;) { const uint32_t n = s.readFrames(b.data(), portion); o.insert(o.end(), b.begin(), b.begin() + n * 2); if (n < portion) return o; } }

int main() {
    PrivateTemp tmp; std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("%-18s%14s%14s%14s%14s\n", "rate", "1 kHz", "10 kHz", "15 kHz", "20 kHz");
    for (auto [in, out] : { std::pair{ 48000u, 44100u }, { 96000u, 44100u }, { 192000u, 44100u }, { 88200u, 44100u }, { 32000u, 44100u }, { 24000u, 44100u }, { 22050u, 44100u }, { 44100u, 48000u } }) {
        SincResampler r; CHECK(r.prepare(in, out)); std::printf("%6u to %6u ", in, out);
        for (double f : { 1000.0, 10000.0, 15000.0, 20000.0 }) { if (f > in * 0.455) continue; double l, e; const V x = tone(f, in, in); fit(all(r, Src{ &x }), f, out, l, e); std::printf("  %+5.2f/%6.1f", l, e); CHECK(std::fabs(l) < 0.05 && e < -115); }
        std::printf("  table %zu KB\n", r.bytes() / 1024);
        if (in > out) { V hi = tone(out * 0.53, in, in); double p = 0; const V o = all(r, Src{ &hi }); for (size_t i = o.size() / 4; i < o.size() * 3 / 4; ++i) p = std::max(p, (double)std::fabs(o[i])); CHECK(p < 1e-5); }   // above the new limit: gone, not folded back
        // The same samples in whatever portions, and from whatever place
        const uint32_t len = in * 2 + 123; const V v = tone(997, in, len); const V a = all(r, Src{ &v }); CHECK(a.size() / 2 == ((uint64_t)len * out + in - 1) / in && a.size() / 2 == r.outFrames(len));
        CHECK(all(r, Src{ &v }, 0, 1) == a); CHECK(all(r, Src{ &v, 0, 37 }, 0, 4096) == a);
        for (uint64_t from : { 1ull, 63ull, 64ull, 441ull, 5000ull, 44100ull, 80000ull }) { const V b = all(r, Src{ &v }, from); CHECK(b.size() == a.size() - from * 2 && std::equal(b.begin(), b.end(), a.begin() + (std::ptrdiff_t)from * 2)); }
        for (size_t portion : { (size_t)1, (size_t)700, (size_t)5000 }) { V b; auto put = [&](const float* p, uint32_t n) { b.insert(b.end(), p, p + n * 2); };                                       // pushed instead of pulled, twice
            r.start(0); for (int k = 0; k < 2; ++k) { b.clear(); for (size_t i = 0; i < len; i += portion) r.push(&v[i * 2], std::min<size_t>(portion, len - i), put); r.finish(put); CHECK(b == a); } }
        double w = 0; for (size_t i = 0; i < a.size() / 2; ++i) if (i > 200 && i + 200 < a.size() / 2) w = std::max(w, std::fabs(a[i * 2] - 0.5 * std::sin(2 * PI * 997 * (double)i / out))); CHECK(w < 1e-5);                        // no delay
        V none; CHECK(all(r, Src{ &none }).empty()); V five = tone(100, in, 5); CHECK(all(r, Src{ &five }).size() / 2 == r.outFrames(5));
    }
    { SincResampler r; CHECK(!r.prepare(44056, 44100)); CHECK(!r.prepare(0, 44100)); CHECK(!r.ready()); }

    // ── As the player reads files ──
    for (uint32_t rate : { 44100u, 48000u, 96000u, 24000u, 44056u }) {
        const V v = tone(997, rate, rate * 3); const std::string p = wav("r" + std::to_string(rate) + ".wav", rate, v);
        LocalFileSource s; CHECK(s.open(p)); CHECK(s.sampleRate() == 44100); const V a = drain(s);
        const long want = 3 * 44100, got = (long)a.size() / 2; if (rate != 44056) CHECK(got == want); else CHECK(std::labs(got - want) < 200);
        if (rate == 44100) CHECK(a == v);
        CHECK(std::fabs(s.positionSec() - 3) < 0.005);
        if (rate != 44056) for (double t : { 0.0, 0.1, 1.0, 2.5 }) { CHECK(s.seekTo(t)); CHECK(std::fabs(s.positionSec() - t) < 1e-4); const V b = drain(s); const size_t from = (size_t)(t * 44100); CHECK(b.size() == a.size() - from * 2 && std::equal(b.begin(), b.end(), a.begin() + (std::ptrdiff_t)from * 2)); }
        if (rate != 44056) { s.seekToFrame(0); CHECK(drain(s) == a); } }

    // ── What it costs ──
    for (auto [in, out] : { std::pair{ 48000u, 44100u }, { 96000u, 44100u }, { 192000u, 44100u } }) {
        const V v = tone(997, in, in * 10); SincResampler r; r.prepare(in, out); double ours, theirs;
        { const auto t = std::chrono::steady_clock::now(); all(r, Src{ &v }, 0, 512); ours = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count(); }
        { ma_data_converter_config c = ma_data_converter_config_init(ma_format_f32, ma_format_f32, 2, 2, in, out); ma_data_converter d; ma_data_converter_init(&c, nullptr, &d); V o(out * 2 * 11); ma_uint64 i = in * 10, n = out * 11; const auto t = std::chrono::steady_clock::now();
          ma_data_converter_process_pcm_frames(&d, v.data(), &i, o.data(), &n); theirs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count(); ma_data_converter_uninit(&d, nullptr); }
        std::printf("%6u to %u: %5.0f times real time (%.2f %% of one processor), miniaudio's converter %5.0f times\n", in, out, 10 / ours, ours * 10, 10 / theirs); CHECK(ours < 10); }   // faster than real time, in an emulator as well (5.5 s there, 0.2 s on a computer)
    if (g_fail) { std::printf("resampler_test: %d FAILURE(S)\n", g_fail); return 1; }
    std::printf("resampler_test: ALL PASS\n"); return 0;
}
