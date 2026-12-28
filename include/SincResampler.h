#pragma once
// ─── SincResampler: one sample rate into another, stereo, 32-bit float ────────
// A polyphase filter: 128 points at the lower of the two rates, Kaiser window. What it leaves
// besides the tone is below -120 dB; the linear converter of miniaudio leaves -24 dB at
// 10 kHz (48 to 44.1 kHz). tests/resampler_test.cpp holds the numbers.
//
// Exact by construction: the ratio is a fraction of whole numbers, L / M. Output frame n lies
// at input position n * M / L, whatever was read before and in what portions. So a seek gives
// the same samples as playing up to there, and N input frames give ceil(N * L / M) output
// frames, the end of the filter included: joins without a gap stay exact.
//
// No allocation after prepare(), no lock: process() may run in the audio callback.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <numeric>
#include <vector>

class SincResampler {
public:
    static constexpr int kHalf      = 64;           // points on each side, at the lower rate
    static constexpr int kMaxPhases = 2048;         // more only at rates nobody records at, like 44,056
    static constexpr int kBlock     = 1024;         // input frames taken at once

    // False when the ratio needs too large a table; the caller then keeps what it had.
    bool prepare(uint32_t in_rate, uint32_t out_rate) {
        L_ = 0;
        if (!in_rate || !out_rate) return false;
        const uint32_t g = std::gcd(in_rate, out_rate);
        const uint32_t L = out_rate / g, M = in_rate / g;
        const double down = out_rate < in_rate ? (double)out_rate / in_rate : 1.0;
        const int half = ((int)std::ceil(kHalf / down) + 3) / 4 * 4;      // whole groups of eight in dot()
        if (L > (uint32_t)kMaxPhases || half > 1024) return false;
        n_ = 2 * half;
        h_.assign((size_t)L * (size_t)n_, 0.0f);
        const double cut = down * 0.96, beta = 12.0, pi = 3.14159265358979323846;
        const double i0b = bessel(beta);
        for (uint32_t p = 0; p < L; ++p) {
            float* h = &h_[(size_t)p * (size_t)n_]; double sum = 0;
            for (int k = 0; k < n_; ++k) {
                const double x = (k - half + 1) - (double)p / L, w = x / half;
                const double v = std::fabs(w) >= 1 ? 0.0
                    : bessel(beta * std::sqrt(1 - w * w)) / i0b * (std::fabs(x) < 1e-12 ? cut : std::sin(pi * cut * x) / (pi * x));
                h[k] = (float)v; sum += v;
            }
            for (int k = 0; k < n_; ++k) h[k] = (float)(h[k] / sum);      // no level of its own, at any phase
        }
        half_ = half; L_ = L; M_ = M;
        buf_.assign((size_t)(n_ + kBlock) * 2, 0.0f);
        start(0);
        return true;
    }
    bool   ready()  const { return L_ != 0; }
    size_t bytes()  const { return h_.capacity() * sizeof(float) + buf_.capacity() * sizeof(float); }

    uint64_t outFrames(uint64_t in) const { return (in * L_ + M_ - 1) / M_; }          // of so many input frames
    uint64_t inFrame(uint64_t out)  const { return out / L_ * M_ + out % L_ * M_ / L_; }   // no overflow
    // The next output is frame `out`. Returns the input frame that has to come first.
    uint64_t start(uint64_t out) {
        const uint64_t at = inFrame(out);
        phase_ = (uint32_t)(out % L_ * M_ % L_);
        // buf_ begins with input frame at - half + 1. Before the first frame of the file is silence.
        const uint64_t before = (uint64_t)half_ - 1;
        have_  = at < before ? (size_t)(before - at) : 0;
        skip_  = 0;
        std::memset(buf_.data(), 0, have_ * 2 * sizeof(float));
        ended_ = false; left_ = 0;
        return at < before ? 0 : at - before;
    }

    // read(float* to, uint32_t frames) gives input frames, fewer only at the end.
    template <class Read> uint32_t process(float* out, uint32_t want, Read&& read) {
        uint32_t made = 0;
        while (!done() && (made += run(out + (size_t)made * 2, want - made)) < want && !done()) fill(read);
        return made;
    }

    // The other way round, for input that comes when it comes: put(const float*, uint32_t frames)
    // gets what it makes. finish() gives the end of the filter, and the next push() starts anew.
    template <class Put> void push(const float* in, size_t frames, Put&& put) {
        float out[512 * 2];
        while (frames) {
            while (const uint32_t n = run(out, 512)) put((const float*)out, n);
            const size_t drop = std::min(skip_, frames); skip_ -= drop; in += drop * 2; frames -= drop;
            const size_t n = std::min(frames, buf_.size() / 2 - have_);
            std::memcpy(&buf_[have_ * 2], in, n * 2 * sizeof(float));
            have_ += n; in += n * 2; frames -= n;
        }
        while (const uint32_t n = run(out, 512)) put((const float*)out, n);
    }
    template <class Put> void finish(Put&& put) {
        float out[512 * 2];
        while (const uint32_t n = process(out, 512, [](float*, uint32_t) { return 0u; })) put((const float*)out, n);
        start(0);
    }

private:
    static double bessel(double x) { double s = 1, t = 1; for (int k = 1; k < 60; ++k) { t *= (x / 2 / k) * (x / 2 / k); s += t; } return s; }

    bool done() const { return ended_ && left_ == 0; }

    // As many outputs as the input that is here allows.
    uint32_t run(float* out, uint32_t want) {
        uint32_t made = 0; size_t pos = 0;                        // first frame of buf_ that is still needed
        while (made < want && pos + (size_t)n_ <= have_ && !done()) {
            dot(&buf_[pos * 2], &h_[(size_t)phase_ * (size_t)n_], out + (size_t)made * 2);
            ++made;
            if (ended_) --left_;
            phase_ += M_;
            pos    += phase_ / L_;
            phase_ %= L_;
        }
        if (pos > have_) { skip_ += pos - have_; pos = have_; }
        if (pos) { std::memmove(buf_.data(), &buf_[pos * 2], (have_ - pos) * 2 * sizeof(float)); have_ -= pos; }
        return made;
    }

    // Eight sums side by side, so that every compiler can use the vector registers of its
    // machine without being allowed to reorder sums elsewhere.
    void dot(const float* x, const float* h, float* out) const {
        float a[8] = {}, b = 0, c = 0;
        for (int k = 0; k < n_; k += 4)
            for (int j = 0; j < 4; ++j) { a[j * 2] += h[k + j] * x[(k + j) * 2]; a[j * 2 + 1] += h[k + j] * x[(k + j) * 2 + 1]; }
        for (int j = 0; j < 8; j += 2) { b += a[j]; c += a[j + 1]; }
        out[0] = b; out[1] = c;
    }

    template <class Read> void fill(Read&& read) {
        const size_t room = buf_.size() / 2 - have_;
        uint32_t got = 0;
        if (!ended_) {
            while (skip_ > 0) {                                   // a large step over frames that no output needs
                const uint32_t n = read(&buf_[have_ * 2], (uint32_t)std::min<size_t>(skip_, room));
                if (!n) break;
                skip_ -= n;
            }
            got = skip_ ? 0 : read(&buf_[have_ * 2], (uint32_t)std::min<size_t>(room, kBlock));
            if (got == 0) {
                // The input is over. What lies before its last frame is still to come: every output
                // whose place is before the end. buf_[half - 1] is where the next output lies.
                const size_t real = have_ > (size_t)half_ - 1 ? have_ - ((size_t)half_ - 1) : 0;
                left_  = real ? ((uint64_t)real * L_ - phase_ + M_ - 1) / M_ : 0;
                ended_ = true;
            }
        }
        if (ended_) { got = (uint32_t)room; std::memset(&buf_[have_ * 2], 0, room * 2 * sizeof(float)); }
        have_ += got;
    }

    uint32_t L_ = 0, M_ = 0, phase_ = 0;
    int      n_ = 0, half_ = 0;
    size_t   have_ = 0, skip_ = 0;
    bool     ended_ = false;
    uint64_t left_ = 0;                               // outputs that are still to come after the end of the input
    std::vector<float> h_, buf_;
};
