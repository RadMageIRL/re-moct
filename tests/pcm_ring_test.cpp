// pcm_ring_test: the buffer between the producer and the audio callback. What the producer
// has dropped never comes back, whatever the callback is doing at that moment.
#include "PcmRing.h"
#include <cstdio>
#include <thread>
static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %d  %s\n", __LINE__, #c); } } while (0)
// The ring as it was until 1.6.4, to show that the stress test sees the fault.
struct OldRing {
    std::vector<int16_t> b; std::atomic<int> w{0}, r{0}; const int n; explicit OldRing(size_t s) : b(s, 0), n((int)s) {}
    size_t size() const { return (size_t)((w.load() - r.load() + n) % n); } size_t room() const { return (size_t)n - 1 - size(); }
    void write(const int16_t* p, size_t k) { int x = w.load(); for (size_t i = 0; i < k; ++i) { b[(size_t)x] = p[i]; x = (x + 1) % n; } w.store(x); }
    void drop() { r.store(w.load()); } void settle() {}
    size_t read(float* d, size_t k) { int x = r.load(); k = std::min(k, (size_t)((w.load() - x + n) % n)); for (size_t i = 0; i < k; ++i) { d[i] = (float)b[(size_t)x] / 32768.0f; x = (x + 1) % n; } r.store(x); return k; }
};
struct Result { long long old = 0, back = 0, reads = 0; };   // billions of reads: more than a long holds on Windows
// Every sample carries the number of its epoch; a drop starts the next epoch.
template <class Ring> static Result stress(int epochs) {
    Ring ring(4096); std::atomic<int> now{0}; std::atomic<bool> done{false}; Result res;
    std::thread reader([&] { float d[512]; int seen = 0; while (!done) { const int from = now.load(std::memory_order_acquire); ring.settle(); const size_t n = ring.read(d, 512); ++res.reads; for (size_t i = 0; i < n; ++i) { const int e = (int)(d[i] * 32768.0f); if (e < from) ++res.old; if (e < seen) ++res.back; seen = std::max(seen, e); } } });
    std::vector<int16_t> v(700); for (int e = 0; e < epochs; ++e) { std::fill(v.begin(), v.end(), (int16_t)e); for (int k = 0; k < 6; ++k) { size_t left = v.size(); while (left) { const size_t n = std::min(left, ring.room()); if (n) ring.write(v.data(), n); else std::this_thread::yield(); left -= n; } }
        ring.drop(); now.store(e + 1, std::memory_order_release); }
    done = true; reader.join(); return res;
}
int main() {
    PcmRing r(10); int16_t in[10]; for (int i = 0; i < 10; ++i) in[i] = (int16_t)(i * 100); float out[16];
    CHECK(r.size() == 0 && r.room() == 10 && r.read(out, 4) == 0);
    r.write(in, 10); CHECK(r.size() == 10 && r.room() == 0);                         // all of it can be used
    CHECK(r.read(out, 4) == 4 && out[3] == 300 / 32768.0f && r.size() == 6 && r.room() == 4);
    r.write(in, 4); CHECK(r.read(out, 16) == 10); CHECK(out[5] == 900 / 32768.0f && out[6] == 0 && out[9] == 300 / 32768.0f);   // around the end
    // A drop: gone at once for the producer, but the room comes back only when the reader has let go.
    r.write(in, 10); r.drop(); CHECK(r.size() == 0); CHECK(r.room() == 0); r.settle(); CHECK(r.room() == 10);
    r.write(in, 3); r.drop(); r.write(in + 5, 2); CHECK(r.size() == 2); CHECK(r.read(out, 16) == 2 && out[0] == 500 / 32768.0f && out[1] == 600 / 32768.0f);
    r.drop(); r.drop(); r.settle(); CHECK(r.size() == 0 && r.room() == 10 && r.read(out, 16) == 0);
    r.write(in, 2); r.settle(); CHECK(r.size() == 2);                                // an old drop does not take new audio
    const Result n = stress<PcmRing>(20000); std::printf("  new ring: %lld reads, %lld samples from before a drop, %lld out of order\n", n.reads, n.old, n.back); CHECK(n.old == 0 && n.back == 0 && n.reads > 0);
#ifndef __SANITIZE_THREAD__   // which reports the old ring, and rightly so
    // Whether the fault shows depends on the timing, so this is told and not checked.
    const Result o = stress<OldRing>(20000); std::printf("  old ring: %lld reads, %lld samples from before a drop, %lld out of order\n", o.reads, o.old, o.back);
#endif
    std::printf(g_fail ? "pcm_ring_test: %d FAILURE(S)\n" : "pcm_ring_test: ALL PASS\n", g_fail); return g_fail != 0;
}
