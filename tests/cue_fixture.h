// cue_fixture.h - generated audio for the CUE tests. Nothing here is a
// recording: every file is a counter. In the 16 bit files the left channel is
// the low half and the right channel the high half of the frame's own index,
// so a decoded frame says which frame of the file it is, and a boundary that
// is off by one sample is visible as a number, not as a listening impression.
//
// Every test process works in a folder of its own under the system's temporary
// folder and removes only that folder.
#pragma once

#include "PortUtil.h"
#include "StringUtils.h"

// CUEFIX_WAV_ONLY: only the WAV writer, for tests that link no encoder.
#ifndef CUEFIX_WAV_ONLY
#include <FLAC/metadata.h>
#include <FLAC/stream_encoder.h>
#include <lame/lame.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#ifdef _WIN32
#include <process.h>
#define CUEFIX_GETPID _getpid
#else
#include <unistd.h>
#define CUEFIX_GETPID getpid
#endif

namespace cuefix {

namespace fs = std::filesystem;

inline fs::path toFs(const std::string& utf8) {
#ifdef _WIN32
    return fs::path(utf8_to_wide(utf8));
#else
    return fs::path(utf8);
#endif
}

inline std::string fromFs(const fs::path& p) {
#ifdef _WIN32
    const std::wstring w = p.native();
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
#else
    return p.string();
#endif
}

// A new, empty folder that belongs to this process alone.
inline std::string makeWorkDir(const char* test_name) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path d = fs::temp_directory_path() /
        ("remoct_" + std::string(test_name) + "_" + std::to_string((long long)CUEFIX_GETPID()) +
         "_" + std::to_string((long long)(stamp % 1000000007LL)));
    std::error_code ec;
    fs::create_directories(d, ec);
    return fromFs(d);
}

inline void removeWorkDir(const std::string& dir) {
    if (dir.find("remoct_") == std::string::npos) return;   // only ever a folder made above
    std::error_code ec;
    fs::remove_all(toFs(dir), ec);
}

inline std::string join(const std::string& dir, const std::string& name) {
    return fromFs(toFs(dir) / toFs(name));
}

inline bool writeText(const std::string& path, const std::string& bytes) {
    FILE* f = port::fopenUtf8(path, "wb");
    if (!f) return false;
    const bool ok = std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
    std::fclose(f);
    return ok;
}

// Interleaved stereo 16 bit: frame i is (low half of i, high half of i).
inline std::vector<int16_t> counterPcm(uint64_t frames, uint64_t first = 0) {
    std::vector<int16_t> pcm((size_t)frames * 2);
    for (uint64_t i = 0; i < frames; ++i) {
        const uint32_t v = (uint32_t)(first + i);
        pcm[(size_t)i * 2]     = (int16_t)(uint16_t)(v & 0xFFFFu);
        pcm[(size_t)i * 2 + 1] = (int16_t)(uint16_t)(v >> 16);
    }
    return pcm;
}

// The index a decoded float frame carries (exact for 16 bit sources at 44100).
inline uint32_t frameIndex(const float* lr) {
    const int l = (int)(lr[0] * 32768.0f + (lr[0] >= 0 ? 0.5f : -0.5f));
    const int r = (int)(lr[1] * 32768.0f + (lr[1] >= 0 ? 0.5f : -0.5f));
    return (uint32_t)(uint16_t)(int16_t)l | ((uint32_t)(uint16_t)(int16_t)r << 16);
}

// A tone, for the formats that do not keep samples (MP3) or rates (48 kHz).
inline std::vector<int16_t> tonePcm(uint64_t frames, int rate) {
    std::vector<int16_t> pcm((size_t)frames * 2);
    double ph1 = 0.0, ph2 = 0.0;
    for (uint64_t i = 0; i < frames; ++i) {
        // Two slow sweeps, so no two stretches of the file sound alike.
        const double f1 = 220.0 + 660.0 * (double)i / (double)frames;
        const double f2 = 1760.0 - 880.0 * (double)i / (double)frames;
        ph1 += 6.283185307179586 * f1 / rate;
        ph2 += 6.283185307179586 * f2 / rate;
        pcm[(size_t)i * 2]     = (int16_t)(12000.0 * std::sin(ph1));
        pcm[(size_t)i * 2 + 1] = (int16_t)(9000.0 * std::sin(ph2));
    }
    return pcm;
}

inline bool writeWav(const std::string& path, const std::vector<int16_t>& pcm, uint32_t rate) {
    FILE* f = port::fopenUtf8(path, "wb");
    if (!f) return false;
    const uint32_t data = (uint32_t)(pcm.size() * 2);
    auto u32 = [&](uint32_t v) { unsigned char b[4] = { (unsigned char)v, (unsigned char)(v >> 8), (unsigned char)(v >> 16), (unsigned char)(v >> 24) }; std::fwrite(b, 1, 4, f); };
    auto u16 = [&](uint16_t v) { unsigned char b[2] = { (unsigned char)v, (unsigned char)(v >> 8) }; std::fwrite(b, 1, 2, f); };
    std::fwrite("RIFF", 1, 4, f); u32(36 + data); std::fwrite("WAVEfmt ", 1, 8, f);
    u32(16); u16(1); u16(2); u32(rate); u32(rate * 4); u16(4); u16(16);
    std::fwrite("data", 1, 4, f); u32(data);
    for (int16_t s : pcm) u16((uint16_t)s);
    std::fclose(f);
    return true;
}

#ifndef CUEFIX_WAV_ONLY
// FLAC, optionally with FLAC's own CUESHEET block: `cue_offsets` are the first
// samples of tracks 1..n.
inline bool writeFlac(const std::string& path, const std::vector<int16_t>& pcm, uint32_t rate,
                      const std::vector<uint64_t>* cue_offsets = nullptr) {
    FILE* f = port::fopenUtf8(path, "w+b");
    if (!f) return false;
    FLAC__StreamEncoder* enc = FLAC__stream_encoder_new();
    const uint64_t frames = pcm.size() / 2;
    FLAC__stream_encoder_set_channels(enc, 2);
    FLAC__stream_encoder_set_bits_per_sample(enc, 16);
    FLAC__stream_encoder_set_sample_rate(enc, rate);
    FLAC__stream_encoder_set_compression_level(enc, 0);
    FLAC__stream_encoder_set_total_samples_estimate(enc, frames);
    FLAC__StreamMetadata* cs = nullptr;
    if (cue_offsets) {
        cs = FLAC__metadata_object_new(FLAC__METADATA_TYPE_CUESHEET);
        // Not marked as a CD: the fixture's length is on purpose no multiple of
        // a CD frame, which the CD form of the block does not allow.
        cs->data.cue_sheet.is_cd   = false;
        cs->data.cue_sheet.lead_in = 0;
        for (size_t i = 0; i <= cue_offsets->size(); ++i) {
            FLAC__metadata_object_cuesheet_insert_blank_track(cs, (unsigned)i);
            FLAC__StreamMetadata_CueSheet_Track& t = cs->data.cue_sheet.tracks[i];
            const bool lead_out = i == cue_offsets->size();
            t.offset = lead_out ? frames : (*cue_offsets)[i];
            t.number = lead_out ? 255 : (FLAC__byte)(i + 1);
            t.type   = 0;
            if (!lead_out) {
                FLAC__metadata_object_cuesheet_track_insert_blank_index(cs, (unsigned)i, 0);
                cs->data.cue_sheet.tracks[i].indices[0].offset = 0;
                cs->data.cue_sheet.tracks[i].indices[0].number = 1;
            }
        }
        FLAC__stream_encoder_set_metadata(enc, &cs, 1);
    }
    bool ok = FLAC__stream_encoder_init_FILE(enc, f, nullptr, nullptr) == FLAC__STREAM_ENCODER_INIT_STATUS_OK;
    if (ok) {
        std::vector<FLAC__int32> buf(4096 * 2);
        for (uint64_t at = 0; ok && at < frames; ) {
            const uint64_t n = std::min<uint64_t>(4096, frames - at);
            for (uint64_t i = 0; i < n * 2; ++i) buf[(size_t)i] = pcm[(size_t)(at * 2 + i)];
            ok = FLAC__stream_encoder_process_interleaved(enc, buf.data(), (unsigned)n);
            at += n;
        }
        ok = FLAC__stream_encoder_finish(enc) && ok;       // closes f
    } else std::fclose(f);
    FLAC__stream_encoder_delete(enc);
    if (cs) FLAC__metadata_object_delete(cs);
    return ok;
}

inline bool writeMp3(const std::string& path, const std::vector<int16_t>& pcm, int rate) {
    FILE* f = port::fopenUtf8(path, "wb");
    if (!f) return false;
    lame_t g = lame_init();
    lame_set_in_samplerate(g, rate);
    lame_set_num_channels(g, 2);
    lame_set_brate(g, 128);
    lame_set_quality(g, 7);
    lame_set_bWriteVbrTag(g, 0);
    bool ok = lame_init_params(g) >= 0;
    std::vector<unsigned char> out(1152 * 8 + 7200);
    const uint64_t frames = pcm.size() / 2;
    for (uint64_t at = 0; ok && at < frames; at += 1152) {
        const int n = (int)std::min<uint64_t>(1152, frames - at);
        const int w = lame_encode_buffer_interleaved(g, const_cast<short*>(&pcm[(size_t)at * 2]), n,
                                                     out.data(), (int)out.size());
        if (w < 0) ok = false; else std::fwrite(out.data(), 1, (size_t)w, f);
    }
    const int w = lame_encode_flush(g, out.data(), (int)out.size());
    if (w > 0) std::fwrite(out.data(), 1, (size_t)w, f);
    lame_close(g);
    std::fclose(f);
    return ok;
}

#endif // CUEFIX_WAV_ONLY

// mm:ss:ff for a cue frame count.
inline std::string msf(uint64_t cue_frames) {
    char b[32];
    std::snprintf(b, sizeof(b), "%02u:%02u:%02u", (unsigned)(cue_frames / 4500),
                  (unsigned)((cue_frames / 75) % 60), (unsigned)(cue_frames % 75));
    return b;
}

} // namespace cuefix
