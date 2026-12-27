// WavEncoder.cpp - see WavEncoder.h. Header fields are serialized explicitly
// little-endian byte-by-byte: both targets are LE (so this is moot today) but
// the file format is LE by spec and the code shouldn't rely on host order.
#include "WavEncoder.h"

#include "PortUtil.h"   // port::fopenUtf8 - same open call the sibling encoders use

#include <cstdint>
#include <cstring>

namespace {
constexpr uint32_t SAMPLE_RATE = 44100;
constexpr uint16_t CHANNELS    = 2;
constexpr uint16_t BITS        = 16;
constexpr uint16_t BLOCK_ALIGN = CHANNELS * (BITS / 8);          // 4
constexpr uint32_t BYTE_RATE   = SAMPLE_RATE * BLOCK_ALIGN;      // 176400

void put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
void put32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

void put64(uint8_t* p, uint64_t v) { put32(p, (uint32_t)v); put32(p + 4, (uint32_t)(v >> 32)); }

// What a RIFF header can state: its sizes have 32 bits.
constexpr uint64_t kMaxRiffFrames = (0xFFFFFFFEull - 36) / BLOCK_ALIGN;

void putFormat(uint8_t* h, uint32_t data_size) {
    std::memcpy(h, "fmt ", 4);
    put32(h + 4, 16);            // fmt chunk size
    put16(h + 8, 1);             // PCM
    put16(h + 10, CHANNELS);
    put32(h + 12, SAMPLE_RATE);
    put32(h + 16, BYTE_RATE);
    put16(h + 20, BLOCK_ALIGN);
    put16(h + 22, BITS);
    std::memcpy(h + 24, "data", 4);
    put32(h + 28, data_size);
}

// The canonical 44-byte header, or the 80-byte RF64 one (EBU Tech 3306), whose ds64 chunk
// has the sizes in 64 bits. Returns the length.
size_t buildHeader(uint8_t h[80], uint64_t frames, bool rf64) {
    const uint64_t bytes = frames * BLOCK_ALIGN;
    std::memcpy(h, rf64 ? "RF64" : "RIFF", 4);
    put32(h + 4, rf64 ? 0xFFFFFFFFu : (uint32_t)(36 + bytes));
    std::memcpy(h + 8, "WAVE", 4);
    if (!rf64) { putFormat(h + 12, (uint32_t)bytes); return 44; }
    std::memcpy(h + 12, "ds64", 4);
    put32(h + 16, 28);
    put64(h + 20, 72 + bytes);
    put64(h + 28, bytes);
    put64(h + 36, frames);
    put32(h + 44, 0);            // no table
    putFormat(h + 48, 0xFFFFFFFFu);
    return 80;
}
} // namespace

bool WavEncoder::open(const std::string& path, uint64_t total_frames) {
    f_ = port::fopenUtf8(path, "wb");
    if (!f_) return false;
    declared_frames_ = total_frames;
    written_frames_  = 0;
    // Decided here, since the audio follows the header. A length that comes from tags may be
    // a little short, so it is RF64 from 1 % below the limit on.
    rf64_ = total_frames > kMaxRiffFrames - kMaxRiffFrames / 100;
    uint8_t h[80];
    const size_t n = buildHeader(h, total_frames, rf64_);
    if (fwrite(h, 1, n, f_) != n) {
        fclose(f_); f_ = nullptr;
        return false;
    }
    return true;
}

bool WavEncoder::writeFrames(const int16_t* interleaved, size_t frames) {
    if (!f_) return false;
    // Longer than declared, and past what this header can state: no file is better than one
    // that ends too early.
    if (!rf64_ && written_frames_ + frames > kMaxRiffFrames) return false;
    // STRICT: a short write is a hard failure (see header comment) - the
    // track aborts and the caller removes the partial file.
    if (fwrite(interleaved, BLOCK_ALIGN, frames, f_) != frames) return false;
    written_frames_ += frames;
    return true;
}

bool WavEncoder::finalize(bool ok) {
    if (!f_) return true;
    bool patched = true;
    // Insurance for non-exact callers only: the CD path's frame count is
    // TOC-exact (kept files always match their header), and a short WRITE
    // already failed the track via the strict writeFrames above.
    if (ok && written_frames_ != declared_frames_) {
        uint8_t h[80];
        const size_t n = buildHeader(h, written_frames_, rf64_);
        if (fseek(f_, 0, SEEK_SET) != 0 || fwrite(h, 1, n, f_) != n) patched = false;
    }
    // Strict writeFrames guarantees fwrite accepted every byte - but a final
    // sub-buffer tail can still sit in stdio (the ENOSPC chain-test lesson
    // from the WavPack slice); flush and check before declaring completion.
    bool completed = !ok || (patched && fflush(f_) == 0);
    fclose(f_);
    f_ = nullptr;
    return completed;
}
