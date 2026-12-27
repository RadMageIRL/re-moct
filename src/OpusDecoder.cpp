// OpusDecoder.cpp - miniaudio custom decoding backend backed by libopusfile.
// See OpusDecoder.h for the contract. Decodes Ogg Opus (.opus). Output is
// interleaved 32-bit float PCM at 48 kHz (native-float lossy decode, like
// the Vorbis backend - op_read_float, one hop, no s16 quantize round trip).
//
// Design: the encoded file (FileBytes.h) is served to libopusfile through
// callbacks, so libopusfile never sees a file path. It owns demux, seek, and
// decode; op_pcm_seek is sample-exact, so there is no AacDecoder-style
// sample-table machinery here.
//
// The include below MUST keep the explicit opus/ prefix: TagLib ships its own
// (unrelated C++) opusfile.h and its include directory is on this target's
// include path - a bare <opusfile.h> can resolve to the wrong header.

#include "OpusDecoder.h"
#include "FileBytes.h"

#include <opus/opusfile.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

// ── OpusFileCallbacks over the file ───────────────────────────────────────────
int os_read(void* ds, unsigned char* dst, int n) { return n <= 0 ? 0 : (int)((FileCursor*)ds)->read(dst, (size_t)n); }
int os_seek(void* ds, opus_int64 offset, int whence) { return ((FileCursor*)ds)->seek(offset, whence) ? 0 : -1; }
opus_int64 os_tell(void* ds) { return (opus_int64)((FileCursor*)ds)->pos; }

const OpusFileCallbacks g_callbacks = { os_read, os_seek, os_tell, nullptr /* close: the backend's */ };

// ── the backend data source ──────────────────────────────────────────────────
struct OpusBackend {
    ma_data_source_base ds;        // MUST be first

    FileBytes  file;
    FileCursor at;
    OggOpusFile* of = nullptr;

    uint32_t channels = 0;
    uint64_t cursor_frames = 0;
};

// ── ma_data_source vtable ─────────────────────────────────────────────────────
ma_result opus_ds_read(ma_data_source* pDS, void* out, ma_uint64 frameCount, ma_uint64* pRead) {
    OpusBackend* b = (OpusBackend*)pDS;
    float* dst = (float*)out;
    ma_uint64 served = 0;
    while (served < frameCount) {
        // op_read_float's buffer size is a value count (samples across channels)
        // in an int, INTERLEAVED output (unlike Vorbis's planar ov_read_float);
        // it copies out of its internal packet buffer, so small caps are fine.
        int cap = (int)std::min<ma_uint64>((frameCount - served) * b->channels, 1 << 20);
        int got = op_read_float(b->of, dst, cap, nullptr);
        if (got == OP_HOLE) continue;          // corrupt page: skip it; opusfile resyncs
        if (got <= 0) break;                   // 0 = EOF, negative = hard error
        dst    += (size_t)got * b->channels;
        served += (ma_uint64)got;
    }
    b->cursor_frames += served;
    if (pRead) *pRead = served;
    return (served > 0) ? MA_SUCCESS : MA_AT_END;
}

ma_result opus_ds_seek(ma_data_source* pDS, ma_uint64 frameIndex) {
    OpusBackend* b = (OpusBackend*)pDS;
    if (op_pcm_seek(b->of, (ogg_int64_t)frameIndex) != 0) return MA_ERROR;
    b->cursor_frames = frameIndex;
    return MA_SUCCESS;
}

ma_result opus_ds_get_format(ma_data_source* pDS, ma_format* fmt, ma_uint32* ch,
                             ma_uint32* sr, ma_channel* chMap, size_t chMapCap) {
    OpusBackend* b = (OpusBackend*)pDS;
    if (fmt) *fmt = ma_format_f32;
    if (ch)  *ch  = b->channels ? b->channels : 2;
    if (sr)  *sr  = 48000;                     // Opus is always 48 kHz internally
    if (chMap && chMapCap > 0)
        ma_channel_map_init_standard(ma_standard_channel_map_default, chMap, chMapCap, b->channels ? b->channels : 2);
    return MA_SUCCESS;
}

ma_result opus_ds_get_cursor(ma_data_source* pDS, ma_uint64* pCursor) {
    OpusBackend* b = (OpusBackend*)pDS;
    if (pCursor) *pCursor = b->cursor_frames;
    return MA_SUCCESS;
}

ma_result opus_ds_get_length(ma_data_source* pDS, ma_uint64* pLength) {
    OpusBackend* b = (OpusBackend*)pDS;
    ogg_int64_t total = op_pcm_total(b->of, -1);
    if (total < 0) return MA_NOT_IMPLEMENTED;  // unseekable/undetermined stream
    if (pLength) *pLength = (ma_uint64)total;
    return MA_SUCCESS;
}

ma_data_source_vtable g_opus_ds_vtable = {
    opus_ds_read, opus_ds_seek, opus_ds_get_format, opus_ds_get_cursor, opus_ds_get_length, nullptr, 0
};

// ── sniff + construct ─────────────────────────────────────────────────────────
bool looksOgg(const uint8_t* d, size_t n) { return n >= 4 && std::memcmp(d, "OggS", 4) == 0; }

ma_result opus_construct(OpusBackend* b) {
    ma_data_source_config dsc = ma_data_source_config_init();
    dsc.vtable = &g_opus_ds_vtable;
    ma_result r = ma_data_source_init(&dsc, &b->ds);
    if (r != MA_SUCCESS) return r;

    // libopusfile's own parser is the Opus-vs-Vorbis discriminator: a Vorbis
    // (or FLAC/Theora/...) Ogg fails here with OP_ENOTFORMAT → MA_NO_BACKEND.
    int err = 0;
    b->at.file = &b->file;
    b->of = op_open_callbacks(&b->at, &g_callbacks, nullptr, 0, &err);
    if (!b->of) return MA_NO_BACKEND;

    int ch = op_channel_count(b->of, -1);
    b->channels = (ch > 0) ? (uint32_t)ch : 2;
    return MA_SUCCESS;
}

void opus_dispose(OpusBackend* b) {
    if (b->of) op_free(b->of);
    ma_data_source_uninit(&b->ds);
}

using Open = BackendOpen<OpusBackend, opus_construct, opus_dispose, looksOgg>;

} // namespace

extern "C" ma_decoding_backend_vtable* ma_opus_backend_vtable(void) {
    return Open::vtable();
}
