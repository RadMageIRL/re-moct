#pragma once
// The buffer between the producer thread and the audio callback. One writer, one reader,
// no locks, and nothing in it waits.
//
// Each side only ever writes its own position. That is what went wrong before: after a
// reconnect the producer moved the READ position to drop old audio, and a callback that
// was reading at that instant wrote its own value back afterwards, so up to six seconds of
// audio from before the drop came back. Now the producer only says from where on the audio
// counts (cut_), and the reader moves itself there. Positions count up for ever and never
// wrap, so an old one cannot be mistaken for a new one.

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

class PcmRing {
public:
    explicit PcmRing(size_t samples) : buf_(samples, 0) {}
    size_t capacity() const { return buf_.size(); }

    // ── Producer ─────────────────────────────────────────────────────────────
    // Samples that will still be heard.
    size_t size() const {
        const uint64_t from = std::max(r_.load(std::memory_order_acquire), cut_.load(std::memory_order_acquire));
        const uint64_t w = w_.load(std::memory_order_acquire);
        return w > from ? (size_t)(w - from) : 0;
    }
    // What can be written now. Counts dropped audio as occupied until the reader has let
    // go of it, because the reader may be copying it at this moment.
    size_t room() const {
        return buf_.size() - (size_t)(w_.load(std::memory_order_relaxed) - r_.load(std::memory_order_acquire));
    }
    void write(const int16_t* p, size_t n) {                    // n <= room()
        const uint64_t w = w_.load(std::memory_order_relaxed);
        const size_t at = (size_t)(w % buf_.size()), first = std::min(n, buf_.size() - at);
        std::copy(p, p + first, buf_.begin() + (std::ptrdiff_t)at);
        std::copy(p + first, p + n, buf_.begin());
        w_.store(w + n, std::memory_order_release);
    }
    void drop() { cut_.store(w_.load(std::memory_order_relaxed), std::memory_order_release); }

    // ── Reader ───────────────────────────────────────────────────────────────
    // Lets go of dropped audio. Called on every callback, also when nothing is played,
    // because the producer may be waiting for the room.
    void settle() {
        const uint64_t c = cut_.load(std::memory_order_acquire);
        if (c > r_.load(std::memory_order_relaxed)) r_.store(c, std::memory_order_release);
    }
    size_t read(float* dst, size_t n) {
        settle();
        const uint64_t r = r_.load(std::memory_order_relaxed);
        n = std::min(n, (size_t)(w_.load(std::memory_order_acquire) - r));
        size_t at = (size_t)(r % buf_.size());
        for (size_t i = 0; i < n; ++i) {
            dst[i] = (float)buf_[at] / 32768.0f;
            if (++at == buf_.size()) at = 0;
        }
        r_.store(r + n, std::memory_order_release);
        return n;
    }

private:
    std::vector<int16_t>  buf_;
    std::atomic<uint64_t> w_{0};      // producer
    std::atomic<uint64_t> cut_{0};    // producer: older audio is not wanted any more
    std::atomic<uint64_t> r_{0};      // reader
};
