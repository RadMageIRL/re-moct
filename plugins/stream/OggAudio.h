#pragma once
// Radio in Ogg (RFC 3533): Vorbis, Opus (RFC 7845) and FLAC. libogg finds the pages, checks
// them and puts the packets together. This decides which logical stream is the audio,
// decodes it, and starts afresh whenever a new one begins: Icecast stations chain one
// logical stream per song, and the song's title stands in its header.
//
// Bytes go in as they arrive, nothing here reads or waits. Lost pages are left out, not
// papered over.

#include "FlacFrames.h"
#include "OggComments.h"
#include "core/remoct_plugin.h"   // REMOCT_FORMAT_*

#include <ogg/ogg.h>
#include <opus/opus_multistream.h>
#include <vorbis/codec.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace oggc {

// What the first packet of a logical stream says it is. "" when it is none we know.
inline std::string codecName(const uint8_t* p, size_t n) {
    static const struct { const char* magic; size_t len; const char* name; } k[] = {
        { "\x01vorbis", 7, "Vorbis" }, { "OpusHead", 8, "Opus" },     { "\x7f" "FLAC", 5, "FLAC" },
        { "Speex   ", 8, "Speex" },    { "\x80theora", 7, "Theora" }, { "CELT    ", 8, "CELT" },
        { "\x80kate", 5, "" },         { "fishead", 7, "" },          { "OVP80", 5, "VP8" } };
    for (const auto& e : k) if (n >= e.len && !std::memcmp(p, e.magic, e.len)) return e.name;
    return "";
}
inline bool playable(const std::string& name) { return name == "Vorbis" || name == "Opus" || name == "FLAC"; }

// Looks at the first pages without decoding. 1: there is a codec that plays. 0: there is
// none, name says what there is. -1: not enough bytes to say.
inline int look(const uint8_t* p, size_t n, std::string& name) {
    name.clear();
    for (size_t at = 0;;) {
        if (n - at < 27) return -1;
        if (std::memcmp(p + at, "OggS", 4)) return -1;
        const size_t seg = p[at + 26], body = at + 27 + seg;
        if (body > n) return -1;
        if (!(p[at + 5] & 2)) return 0;                         // the first pages are over
        size_t len = 0;
        for (size_t i = 0; i < seg; ++i) len += p[at + 27 + i];
        if (body + len > n) return -1;
        const std::string c = codecName(p + body, len);
        if (playable(c)) { name = c; return 1; }
        if (name.empty()) name = c;
        at = body + len;
    }
}

class Player {
public:
    Player()  { ogg_sync_init(&sync_); }
    ~Player() { stop(); ogg_sync_clear(&sync_); }
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    // Sink: pcm(samples, frames, rate, channels, format), title(text).
    template <class Sink> void feed(const uint8_t* p, size_t n, Sink& sink) {
        char* b = ogg_sync_buffer(&sync_, (long)n);
        if (!b) return;
        std::memcpy(b, p, n);
        ogg_sync_wrote(&sync_, (long)n);
        ogg_page g;
        for (int r; (r = ogg_sync_pageout(&sync_, &g)) != 0;) if (r > 0) page(g, sink);
    }
    // Streams have begun and none of them can be played. What the first of them is, or "".
    bool cannot() const { return cannot_; }
    const std::string& found() const { return seen_; }

private:
    enum class Kind { None, Vorbis, Opus, Flac };
    ogg_sync_state   sync_{};
    ogg_stream_state str_{};
    bool             open_ = false, heads_ = false, cannot_ = false;
    Kind             kind_ = Kind::None;
    int              serial_ = 0, headers_ = 0;
    std::string      seen_, title_;
    bool             told_ = false;
    std::vector<int16_t> out_;

    vorbis_info      vi_{}; vorbis_comment vc_{}; vorbis_dsp_state vd_{}; vorbis_block vb_{};
    bool             vinfo_ = false, vdsp_ = false;
    OpusMSDecoder*   opus_ = nullptr;
    int              ch_ = 0, skip_ = 0;
    int64_t          pos_ = -1;                                 // Opus: samples up to here, -1 = not known
    flac::Info       finfo_;

    void stop() {
        if (vdsp_)  { vorbis_block_clear(&vb_); vorbis_dsp_clear(&vd_); vdsp_ = false; }
        if (vinfo_) { vorbis_comment_clear(&vc_); vorbis_info_clear(&vi_); vinfo_ = false; }
        if (opus_)  { opus_multistream_decoder_destroy(opus_); opus_ = nullptr; }
        if (open_)  { ogg_stream_clear(&str_); open_ = false; }
        kind_ = Kind::None; headers_ = 0; pos_ = -1; skip_ = 0;
        finfo_ = {}; title_.clear(); told_ = false;
    }

    // The title goes out with the first audio of its stream, also when it is empty: the song
    // before is over then.
    template <class Sink> void out(Sink& sink, const int16_t* p, uint32_t n, int rate, int ch, int format) {
        if (!told_) { told_ = true; sink.title(title_); }
        sink.pcm(p, n, rate, ch, format);
    }

    template <class Sink> void page(ogg_page& g, Sink& sink) {
        const int serial = ogg_page_serialno(&g);
        if (ogg_page_bos(&g)) {
            // All first pages of a group stand together, so one behind other pages opens a new group.
            if (!heads_) { stop(); heads_ = true; seen_.clear(); cannot_ = false; }
            if (kind_ == Kind::None) begin(g, serial);
            return;
        }
        if (heads_) { heads_ = false; cannot_ = kind_ == Kind::None; }
        if (kind_ == Kind::None || serial != serial_) return;
        ogg_stream_pagein(&str_, &g);
        ogg_packet k;
        for (int r; (r = ogg_stream_packetout(&str_, &k)) != 0;) {
            if (r < 0) { pos_ = -1; continue; }                 // pages are missing
            packet(k, sink);
            if (kind_ == Kind::None) return;
        }
    }

    void begin(ogg_page& g, int serial) {
        ogg_packet k;
        if (ogg_stream_init(&str_, serial) != 0) return;
        open_ = true; serial_ = serial;
        const bool one = ogg_stream_pagein(&str_, &g) == 0 && ogg_stream_packetout(&str_, &k) == 1 && k.bytes > 0;
        const uint8_t* p = one ? k.packet : nullptr; const size_t n = one ? (size_t)k.bytes : 0;
        const std::string name = one ? codecName(p, n) : "";
        bool ok = false;
        if (name == "Opus")        ok = opusHead(p, n);
        else if (name == "FLAC" && n >= 51 && !std::memcmp(p + 9, "fLaC", 4)) {
            finfo_ = flac::streamInfo(p + 17); kind_ = Kind::Flac; ok = true;
        } else if (name == "Vorbis") {
            vorbis_info_init(&vi_); vorbis_comment_init(&vc_); vinfo_ = true;
            kind_ = Kind::Vorbis; headers_ = 1;
            ok = vorbis_synthesis_headerin(&vi_, &vc_, &k) == 0 && vi_.channels <= 8;
        }
        if (ok) return;
        if (!name.empty() && seen_.empty()) seen_ = name;
        stop();
    }

    bool opusHead(const uint8_t* p, size_t n) {
        if (n < 19 || (p[8] & 0xF0) != 0) return false;
        ch_ = p[9];
        const int family = p[18];
        uint8_t map[8] = { 0, 1 }; int streams = 1, coupled = ch_ - 1;
        if (ch_ < 1 || ch_ > 8 || family > 1 || (family == 0 && ch_ > 2)) return false;
        if (family == 1) {
            if (n < 21u + (size_t)ch_) return false;
            streams = p[19]; coupled = p[20];
            std::memcpy(map, p + 21, (size_t)ch_);
        }
        int err = 0;
        opus_ = opus_multistream_decoder_create(48000, ch_, streams, coupled, map, &err);
        if (!opus_ || err != OPUS_OK) return false;
        opus_multistream_decoder_ctl(opus_, OPUS_SET_GAIN((opus_int32)(int16_t)(p[16] | p[17] << 8)));
        skip_ = p[10] | p[11] << 8;
        kind_ = Kind::Opus; headers_ = 1;
        return true;
    }

    template <class Sink> void packet(ogg_packet& k, Sink& sink) {
        const uint8_t* p = k.packet; const size_t n = (size_t)std::max(k.bytes, 0L);
        if (kind_ == Kind::Flac) {
            if (n >= 4 && p[0] != 0xFF) { if ((p[0] & 0x7F) == 4) title_ = title(p + 4, n - 4); return; }
            flac::Head h;
            if (n && flac::parse(p, n, finfo_, h) == 1 && flac::intact(p, n) && flac::decode(p, n, h, out_))
                out(sink, out_.data(), h.block, (int)h.rate, (int)h.channels, REMOCT_FORMAT_FLAC);
            return;
        }
        if (kind_ == Kind::Opus) {
            if (headers_ == 1) {
                headers_ = 2;
                if (n >= 8 && !std::memcmp(p, "OpusTags", 8)) { title_ = title(p + 8, n - 8); return; }
            }
            out_.resize((size_t)5760 * (size_t)ch_);
            int got = n ? opus_multistream_decode(opus_, p, (opus_int32)n, out_.data(), 5760, 0) : -1;
            if (got <= 0) { pos_ = -1; return; }
            if (pos_ >= 0) pos_ += got;
            int from = std::min(skip_, got);
            skip_ -= from;
            if (k.granulepos >= 0) {                            // the last page may end within a packet
                if (k.e_o_s && pos_ > k.granulepos) got -= (int)std::min<int64_t>(pos_ - k.granulepos, got);
                pos_ = k.granulepos;
            }
            if (got > from) out(sink, out_.data() + (size_t)from * (size_t)ch_, (uint32_t)(got - from), 48000, ch_, REMOCT_FORMAT_OPUS);
            return;
        }
        if (headers_ < 3) {
            if (vorbis_synthesis_headerin(&vi_, &vc_, &k) != 0) { stop(); return; }
            if (++headers_ == 2 && n > 7) title_ = title(p + 7, n - 7);
            if (headers_ < 3) return;
            if (vorbis_synthesis_init(&vd_, &vi_) != 0) { stop(); return; }
            vorbis_block_init(&vd_, &vb_); vdsp_ = true;
            return;
        }
        if (vorbis_synthesis(&vb_, &k) == 0) vorbis_synthesis_blockin(&vd_, &vb_);
        float** v = nullptr;
        for (int got; (got = vorbis_synthesis_pcmout(&vd_, &v)) > 0; vorbis_synthesis_read(&vd_, got)) {
            const size_t c = (size_t)vi_.channels;
            out_.resize((size_t)got * c);
            for (size_t j = 0; j < c; ++j) for (size_t i = 0; i < (size_t)got; ++i)
                out_[i * c + j] = (int16_t)std::lrint(std::clamp(v[j][i] * 32767.0f, -32768.0f, 32767.0f));
            out(sink, out_.data(), (uint32_t)got, (int)vi_.rate, vi_.channels, REMOCT_FORMAT_VORBIS);
        }
    }
};

} // namespace oggc
