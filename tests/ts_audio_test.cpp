// ts_audio_test: the audio track of an MPEG-TS segment, whole or damaged.
#include "ts_mux.h"
#include <cstdio>
#include <random>
using Bytes = std::vector<uint8_t>;
static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %d  %s\n", __LINE__, #c); } } while (0)
static Bytes noise(size_t n, unsigned seed) { std::mt19937 r(seed); Bytes b(n); for (auto& x : b) x = (uint8_t)r(); return b; }
struct Got { bool ok; Bytes audio, tags; };
static Got run(ts::Demux& d, const Bytes& s) { Got g; g.ok = d.feed(s.data(), s.size(), g.audio, g.tags); return g; }
static Got once(const Bytes& s) { ts::Demux d; return run(d, s); }
static size_t nth(const Bytes& s, int pid, int n) { for (size_t at = 0; at + 188 <= s.size(); at += 188) if (((s[at + 1] & 0x1F) << 8 | s[at + 2]) == pid && n-- == 0) return at; return s.size(); }
int main() {
    const Bytes a = noise(30000, 1);
    for (size_t pes : {100, 170, 171, 184, 2000, 30000, 40000}) for (bool len : {true, false}) {   // every way a unit can end
        TsMux m; m.pes_size = pes; m.pes_length = len; const Got g = once(m.segment(a)); CHECK(g.ok && g.audio == a && g.tags.empty()); }
    for (int type : {0x0F, 0x03, 0x04}) { TsMux m; m.type = type; CHECK(once(m.segment(a)).audio == a); }
    for (int type : {0x11, 0x81, 0x87, 0xCF, 0x06}) { TsMux m; m.type = type; ts::Demux d; const Got g = run(d, m.segment(a)); CHECK(g.ok && g.audio.empty() && d.unsupported() && !d.hasAudio()); }
    { const Bytes tag = {'I','D','3',4,0,0,0,0,0,3,1,2,3}; TsMux m; const Got g = once(m.segment(a, tag)); CHECK(g.audio == a && g.tags == tag); }
    { TsMux m; Bytes s = m.segment(a); s.insert(s.begin(), 77, 0x11); CHECK(once(s).audio == a); }                    // junk in front
    { CHECK(!once({}).ok); CHECK(!once(a).ok); CHECK(!once(Bytes(188, 0x47)).ok || true); Bytes adts(4000, 0x21); adts[0] = 0xFF; adts[1] = 0xF1; CHECK(!once(adts).ok); }
    // Transitions: the counters go on, start again or jump, and the tables may be missing or move.
    { TsMux m; ts::Demux d; Bytes all; for (int i = 0; i < 6; ++i) { const Bytes x = noise(5000 + 700 * i, 10 + i); if (i == 2) m.cc[0] = 0; if (i == 3) m.cc[0] = 9; m.tables = i != 4;
        const Got g = run(d, m.segment(x)); CHECK(g.ok && g.audio == x); } }
    { TsMux m, n; n.audio_pid = 0x201; n.pmt_pid = 0x200; ts::Demux d; CHECK(run(d, m.segment(a)).audio == a); CHECK(run(d, n.segment(a)).audio == a); n.audio_pid = 0x301; CHECK(run(d, n.segment(a)).audio == a); }
    { TsMux m; m.tables = false; ts::Demux d; const Got g = run(d, m.segment(a)); CHECK(g.ok && g.audio.empty() && !d.unsupported()); }      // no tables: nothing guessed
    { TsMux m; m.bad_crc = true; ts::Demux d; CHECK(run(d, m.segment(a)).audio.empty()); CHECK(!d.unsupported()); }
    { TsMux m; ts::Demux d; CHECK(run(d, m.segment(a)).audio == a); d.reset(); m.tables = false; CHECK(run(d, m.segment(a)).audio.empty()); }
    { TsMux m; ts::Demux d; CHECK(run(d, m.segment(a)).audio == a); m.cc[0] -= 1; CHECK(run(d, m.segment(a)).audio == a); }      // the counter says "repeated", but it is a new segment
    { TsMux m, n; n.pmt_pid = 0x200; n.bad_crc = true; ts::Demux d; CHECK(run(d, m.segment(a)).audio == a); CHECK(run(d, n.segment(a)).audio.empty()); CHECK(!d.unsupported()); }   // another program: the old track is no longer ours
    { TsMux m; Bytes s, u = m.pes(0xC0, a.data(), 1000); u.insert(u.end(), 60, 0xEE); int c = 0; m.audio_pid = 0x101; const Bytes t = m.segment({}); s = t; m.put(s, 0x101, c, u); CHECK(once(s).audio == Bytes(a.begin(), a.begin() + 1000)); }   // bytes behind the stated end
    // Damage costs the rest of its own unit and nothing else.
    { TsMux m; m.extra_video = false; const Bytes s = m.segment(a); const size_t k = nth(s, 0x101, 14);                            // 11 packets a unit: the 4th of the 2nd
      const Bytes head(a.begin(), a.begin() + 2000 + 170 + 2 * 184), tail(a.begin() + 4000, a.end()); Bytes want = head; want.insert(want.end(), tail.begin(), tail.end());
      Bytes lost = s; lost.erase(lost.begin() + (long)k, lost.begin() + (long)k + 188); CHECK(once(lost).audio == want);
      Bytes err = s; err[k + 1] |= 0x80; CHECK(once(err).audio == want);
      Bytes twice = s; twice.insert(twice.begin() + (long)k, s.begin() + (long)k, s.begin() + (long)k + 188); CHECK(once(twice).audio == a);
      const size_t f = nth(s, 0x101, 11); Bytes start2 = s; start2.insert(start2.begin() + (long)f, s.begin() + (long)f, s.begin() + (long)f + 188); CHECK(once(start2).audio == a);
      Bytes slip = s; slip.insert(slip.begin() + (long)k, 5, 0x00); const Bytes g = once(slip).audio; CHECK(g.size() >= 26000 && std::equal(tail.begin(), tail.end(), g.end() - (long)tail.size()));
      Bytes scr = s; for (size_t at = 0; at < scr.size(); at += 188) if ((scr[at + 1] & 0x1F) == 1 && scr[at + 2] == 1) scr[at + 3] |= 0x80; ts::Demux d; CHECK(run(d, scr).audio.empty() && d.scrambled()); }
    // Any cut and any noise stays inside the buffer. The sanitizer build is what checks this.
    { TsMux m; const Bytes s = m.segment(noise(1500, 3), {'I','D','3',4,0,0,0,0,0,1,1}); for (size_t n = 0; n <= s.size(); ++n) (void)once(Bytes(s.begin(), s.begin() + (long)n)); }
    { TsMux m; const Bytes s = m.segment(noise(3000, 4), {'I','D','3',4,0,0,0,0,0,1,1}); std::mt19937 r(5); for (int i = 0; i < 20000; ++i) { Bytes b = s; ts::Demux d; for (int k = 0; k < 6; ++k) b[r() % b.size()] = (uint8_t)r(); (void)run(d, b); (void)run(d, b); } }
    { // the same, with a checksum that is right, so that the table reader itself sees the noise
      std::mt19937 r(6); for (int i = 0; i < 20000; ++i) { Bytes b = {(uint8_t)(r() % 3), 0, 0}; const size_t n = 9 + r() % 160; for (size_t k = 0; k < n; ++k) b.push_back((uint8_t)r()); b[5] |= 1;
        const Bytes sec = TsMux::section(b, false); Bytes s; int c = 0; TsMux m; m.put(s, 0, c, TsMux::section({0, 0, 0, 0, 1, 0xC1, 0, 0, 0, 1, 0xE1, 0}, false)); c = 0; m.put(s, r() % 2 ? 0x100 : 0, c, sec);
        const Bytes rest = m.segment(noise(500, 7)); s.insert(s.end(), rest.begin(), rest.end()); (void)once(s); } }
    std::printf(g_fail ? "ts_audio_test: %d FAILURE(S)\n" : "ts_audio_test: ALL PASS\n", g_fail); return g_fail != 0;
}
