#pragma once
// The audio inside an MPEG-TS segment (ISO 13818-1): ADTS or MPEG audio, plus the ID3
// tags that some stations send beside it. Nothing else is read. Pure: no network, no
// threads, no logging. Every length in the input is checked before it is used, and a
// damaged packet costs its own PES packet, not the segment.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace ts {

inline constexpr size_t kPacket = 188;

// Where the packets start, or n when this is no transport stream.
inline size_t findSync(const uint8_t* p, size_t n) {
    for (size_t o = 0; o < kPacket && o + kPacket <= n; ++o) {
        size_t at = o; int run = 0;
        while (at < n && p[at] == 0x47 && run < 5) { at += kPacket; ++run; }
        if (run == 5 || (run >= 2 && at >= n)) return o;
    }
    return n;
}

inline uint32_t crc32(const uint8_t* p, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        c ^= (uint32_t)p[i] << 24;
        for (int k = 0; k < 8; ++k) c = (c & 0x80000000u) ? (c << 1) ^ 0x04C11DB7u : c << 1;
    }
    return c;
}

// Keeps the program tables from one segment to the next, because not every packager
// repeats them. Everything else starts fresh with each segment.
class Demux {
public:
    using Bytes = std::vector<uint8_t>;
    void reset() { *this = Demux(); }

    // Appends the audio of one segment to `audio` and its ID3 tags to `tags`. False when the
    // segment is no transport stream.
    bool feed(const uint8_t* p, size_t n, Bytes& audio, Bytes& tags) {
        size_t at = findSync(p, n);
        if (at >= n) return false;
        pat_ = pmt_ = Section(); a_ = m_ = Pes(); scrambled_ = false;
        for (; at + kPacket <= n; at += kPacket) {
            if (p[at] != 0x47) {                              // lost the grid: find it again
                const size_t o = findSync(p + at, n - at);
                if (o >= n - at) break;
                at += o;
                a_.gap = m_.gap = true;
            }
            packet(p + at, audio, tags);
        }
        a_.flush(audio);
        m_.flush(tags);
        return true;
    }

    bool hasAudio()  const { return audio_pid_ >= 0; }
    bool scrambled() const { return scrambled_; }
    // A program was found, and none of its tracks is one the player can decode.
    bool unsupported() const { return seen_pmt_ && audio_pid_ < 0; }

private:
    struct Section { Bytes b; bool on = false; int cc = -1; };
    struct Pes {
        Bytes b; bool on = false, gap = false; int cc = -1;
        void flush(Bytes& out) {
            if (on && b.size() >= 9 && b[0] == 0 && b[1] == 0 && b[2] == 1 && (b[6] & 0xC0) == 0x80) {
                const size_t from = 9u + b[8], len = (size_t)b[4] << 8 | b[5];
                const size_t end = len && 6 + len < b.size() ? 6 + len : b.size();
                if (from < end) out.insert(out.end(), b.begin() + (std::ptrdiff_t)from, b.begin() + (std::ptrdiff_t)end);
            }
            b.clear(); on = false;
        }
    };

    void packet(const uint8_t* k, Bytes& audio, Bytes& tags) {
        const int pid = (k[1] & 0x1F) << 8 | k[2], cc = k[3] & 15, afc = k[3] >> 4 & 3;
        const bool start = k[1] & 0x40, bad = k[1] & 0x80;
        const bool es = pid == audio_pid_ || pid == id3_pid_;
        if (pid != 0 && pid != pmt_pid_ && !es) return;
        if (!(afc & 1)) return;                                // no payload
        if (es && (k[3] & 0xC0)) { scrambled_ = true; return; }
        size_t at = 4;
        if (afc & 2) at += 1u + k[4];
        if (at >= kPacket) return;
        const uint8_t* d = k + at; const size_t n = kPacket - at;
        if (!es) { section(pid == 0 ? pat_ : pmt_, pid == 0, d, n, start, cc, bad); return; }

        Pes& s = pid == audio_pid_ ? a_ : m_;
        Bytes& out = pid == audio_pid_ ? audio : tags;
        if (s.cc == cc && !bad) return;                        // a repeated packet
        if (bad || (s.cc >= 0 && cc != ((s.cc + 1) & 15))) s.gap = true;
        s.cc = cc;
        if (start) { s.flush(out); if (bad) return; s.on = true; s.gap = false; }
        else if (s.gap) { s.flush(out); return; }              // keep the part before the gap
        if (s.on && s.b.size() < 4u * 1024 * 1024) s.b.insert(s.b.end(), d, d + n);
    }

    void section(Section& s, bool pat, const uint8_t* d, size_t n, bool start, int cc, bool bad) {
        if (bad) { s.on = false; return; }
        if (start) {
            if (1u + d[0] >= n) { s.on = false; return; }
            const size_t skip = 1u + d[0];                     // pointer_field
            d += skip; n -= skip;
            s.b.clear(); s.on = true;
        } else if (!s.on || cc != ((s.cc + 1) & 15)) { if (cc != s.cc) s.on = false; return; }
        s.cc = cc;
        s.b.insert(s.b.end(), d, d + n);
        if (s.b.size() < 3) return;
        const size_t whole = 3u + ((size_t)(s.b[1] & 15) << 8 | s.b[2]);
        if (s.b.size() < whole) return;
        s.on = false;
        if (whole < 12 || !(s.b[5] & 1) || crc32(s.b.data(), whole) != 0) return;   // not current, or damaged
        const uint8_t* b = s.b.data(); const size_t end = whole - 4;
        if (pat && b[0] == 0x00) {
            for (size_t i = 8; i + 4 <= end; i += 4)
                if (b[i] | b[i + 1]) {                         // program 0 is the network table
                    const int pid = (b[i + 2] & 0x1F) << 8 | b[i + 3];
                    if (pid != pmt_pid_) { pmt_pid_ = pid; audio_pid_ = id3_pid_ = -1; seen_pmt_ = false; pmt_ = Section(); }
                    break;
                }
        } else if (!pat && b[0] == 0x02) {
            int audio = -1, id3 = -1;
            for (size_t i = 12u + ((size_t)(b[10] & 15) << 8 | b[11]); i + 5 <= end;
                 i += 5u + ((size_t)(b[i + 3] & 15) << 8 | b[i + 4])) {
                const int type = b[i], pid = (b[i + 1] & 0x1F) << 8 | b[i + 2];
                if (audio < 0 && (type == 0x0F || type == 0x03 || type == 0x04)) audio = pid;
                if (id3 < 0 && type == 0x15) id3 = pid;
            }
            if (audio != audio_pid_) a_ = Pes();
            if (id3 != id3_pid_)     m_ = Pes();
            audio_pid_ = audio; id3_pid_ = id3; seen_pmt_ = true;
        }
    }

    Section pat_, pmt_;
    Pes     a_, m_;
    int     pmt_pid_ = -1, audio_pid_ = -1, id3_pid_ = -1;
    bool    seen_pmt_ = false, scrambled_ = false;
};

} // namespace ts
