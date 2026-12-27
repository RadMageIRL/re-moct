// VorbisDecoder.cpp - miniaudio custom decoding backend backed by
// libvorbisfile. See VorbisDecoder.h for the contract. Decodes Ogg Vorbis
// (.ogg). Output is interleaved 32-bit float PCM at the file's native rate.
//
// Design: the encoded file (FileBytes.h) is served to libvorbisfile through
// ov_open_callbacks. The callbacks read lazily for the life of the
// OggVorbis_File, so ov_clear runs BEFORE the backend struct, which holds the
// file, is deleted.
//
// ov_read_float is PLANAR (float** per channel, pointing into decoder-internal
// buffers), unlike op_read_float's interleaved output - the interleave loop
// below is the one place in the codec backends that needs it.
//
// The include keeps the explicit vorbis/ prefix: TagLib ships its own
// (unrelated C++) vorbisfile.h on this target's include path, and the CI
// grep gate forbids the bare form.

#include "VorbisDecoder.h"
#include "FileBytes.h"

#include <vorbis/vorbisfile.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

namespace {

// ── ov_callbacks over the file ────────────────────────────────────────────────
size_t vs_read(void* ptr, size_t size, size_t nmemb, void* ds) {
    return size == 0 ? 0 : ((FileCursor*)ds)->read(ptr, size * nmemb) / size;      // size is always 1
}
int vs_seek(void* ds, ogg_int64_t offset, int whence) { return ((FileCursor*)ds)->seek(offset, whence) ? 0 : -1; }
// libvorbisfile takes the position as a long, which has 32 bits on Windows and on 32-bit
// Linux. It asks for it only to learn the size of the file: see vorbis_construct.
long vs_tell(void* ds) { return (long)((FileCursor*)ds)->pos; }

const ov_callbacks g_callbacks = { vs_read, vs_seek, nullptr /* close: the backend's */, vs_tell };

// ── the backend data source ──────────────────────────────────────────────────
struct VorbisBackend {
    ma_data_source_base ds;        // MUST be first

    FileBytes  file;
    FileCursor at;
    OggVorbis_File vf {};
    bool opened = false;           // ov_clear only on a successful open

    uint32_t channels = 0, rate = 0;
    uint64_t cursor_frames = 0;
};

// ── ma_data_source vtable ─────────────────────────────────────────────────────
ma_result vorbis_ds_read(ma_data_source* pDS, void* out, ma_uint64 frameCount, ma_uint64* pRead) {
    VorbisBackend* b = (VorbisBackend*)pDS;
    float* dst = (float*)out;
    ma_uint64 served = 0;
    int bitstream = 0;
    while (served < frameCount) {
        int want = (int)std::min<ma_uint64>(frameCount - served, 4096);
        float** pcm = nullptr;
        long got = ov_read_float(&b->vf, &pcm, want, &bitstream);
        if (got == OV_HOLE) continue;          // corrupt page: skip it; vorbisfile resyncs
        if (got <= 0 || !pcm) break;           // 0 = EOF, negative = hard error
        // Planar -> interleaved: pcm[c] points into decoder-internal buffers
        // that are only valid until the next ov_read_float call. Chained
        // streams may switch channel count per link - clamp to the CURRENT
        // link's count so pcm[] is never indexed past its planar array.
        vorbis_info* vi = ov_info(&b->vf, bitstream);
        uint32_t src_ch = (vi && vi->channels > 0) ? (uint32_t)vi->channels : b->channels;
        for (long i = 0; i < got; ++i)
            for (uint32_t c = 0; c < b->channels; ++c)
                dst[((size_t)i * b->channels) + c] = pcm[std::min(c, src_ch - 1)][i];
        dst    += (size_t)got * b->channels;
        served += (ma_uint64)got;
    }
    b->cursor_frames += served;
    if (pRead) *pRead = served;
    return (served > 0) ? MA_SUCCESS : MA_AT_END;
}

ma_result vorbis_ds_seek(ma_data_source* pDS, ma_uint64 frameIndex) {
    VorbisBackend* b = (VorbisBackend*)pDS;
    if (ov_pcm_seek(&b->vf, (ogg_int64_t)frameIndex) != 0) return MA_ERROR;
    b->cursor_frames = frameIndex;
    return MA_SUCCESS;
}

ma_result vorbis_ds_get_format(ma_data_source* pDS, ma_format* fmt, ma_uint32* ch,
                               ma_uint32* sr, ma_channel* chMap, size_t chMapCap) {
    VorbisBackend* b = (VorbisBackend*)pDS;
    if (fmt) *fmt = ma_format_f32;
    if (ch)  *ch  = b->channels ? b->channels : 2;
    if (sr)  *sr  = b->rate ? b->rate : 44100;   // native rate; the converter resamples
    if (chMap && chMapCap > 0)
        ma_channel_map_init_standard(ma_standard_channel_map_default, chMap, chMapCap, b->channels ? b->channels : 2);
    return MA_SUCCESS;
}

ma_result vorbis_ds_get_cursor(ma_data_source* pDS, ma_uint64* pCursor) {
    VorbisBackend* b = (VorbisBackend*)pDS;
    if (pCursor) *pCursor = b->cursor_frames;
    return MA_SUCCESS;
}

ma_result vorbis_ds_get_length(ma_data_source* pDS, ma_uint64* pLength) {
    VorbisBackend* b = (VorbisBackend*)pDS;
    ogg_int64_t total = ov_pcm_total(&b->vf, -1);
    if (total < 0) return MA_NOT_IMPLEMENTED;    // unseekable/undetermined stream
    if (pLength) *pLength = (ma_uint64)total;
    return MA_SUCCESS;
}

ma_data_source_vtable g_vorbis_ds_vtable = {
    vorbis_ds_read, vorbis_ds_seek, vorbis_ds_get_format, vorbis_ds_get_cursor, vorbis_ds_get_length, nullptr, 0
};

// ── sniff + construct ─────────────────────────────────────────────────────────
bool looksOgg(const uint8_t* d, size_t n) { return n >= 4 && std::memcmp(d, "OggS", 4) == 0; }

ma_result vorbis_construct(VorbisBackend* b) {
    ma_data_source_config dsc = ma_data_source_config_init();
    dsc.vtable = &g_vorbis_ds_vtable;
    ma_result r = ma_data_source_init(&dsc, &b->ds);
    if (r != MA_SUCCESS) return r;

    // Refused rather than played up to some point before its end.
    if (b->file.size() > (uint64_t)std::numeric_limits<long>::max()) return MA_TOO_BIG;

    // libvorbisfile's own parser is the Vorbis-vs-Opus discriminator: an Opus
    // (or FLAC/Theora/...) Ogg fails here with OV_ENOTVORBIS -> MA_NO_BACKEND.
    // On failure vf must NOT be ov_clear'd (vorbisfile contract).
    b->at.file = &b->file;
    if (ov_open_callbacks(&b->at, &b->vf, nullptr, 0, g_callbacks) != 0) return MA_NO_BACKEND;
    b->opened = true;

    vorbis_info* vi = ov_info(&b->vf, -1);
    if (!vi || vi->channels <= 0 || vi->rate <= 0) return MA_NO_BACKEND;
    b->channels = (uint32_t)vi->channels;
    b->rate     = (uint32_t)vi->rate;
    return MA_SUCCESS;
}

void vorbis_dispose(VorbisBackend* b) {
    if (b->opened) ov_clear(&b->vf);
    ma_data_source_uninit(&b->ds);
}

using Open = BackendOpen<VorbisBackend, vorbis_construct, vorbis_dispose, looksOgg>;

} // namespace

extern "C" ma_decoding_backend_vtable* ma_vorbis_backend_vtable(void) {
    return Open::vtable();
}
