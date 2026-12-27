// WavPackDecoder.cpp - miniaudio custom decoding backend backed by libwavpack.
// See WavPackDecoder.h for the contract. Decodes plain .wv (16/24/32-bit int
// and float, lossless or hybrid-lossy without the .wvc sidecar). Output is
// interleaved 32-bit float PCM at the file's native rate.
//
// Design: the encoded file (FileBytes.h) is served to libwavpack through a
// WavpackStreamReader64, so libwavpack never sees a file path (Windows wide
// paths need nothing more), and passing a null wvc_id defers .wvc correction
// files structurally: the reader has no filename to derive the sidecar from.
// libwavpack owns block parsing, seek (WavpackSeekSample64 is sample-exact),
// and unpacking.
//
// WavpackUnpackSamples always yields int32 slots whatever the source depth:
// integer samples are left-justified to their native bit depth (scaled here by
// 1/2^(bps-1)), and MODE_FLOAT files carry IEEE float bit patterns in the same
// slots (OPEN_NORMALIZE pins them to ±1.0), copied out bit-for-bit.

#include "WavPackDecoder.h"
#include "FileBytes.h"

#include <wavpack/wavpack.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

// ── WavpackStreamReader64 over the file ───────────────────────────────────────
int32_t ws_read(void* id, void* dst, int32_t bcount) {
    return bcount <= 0 ? 0 : (int32_t)((FileCursor*)id)->read(dst, (size_t)bcount);
}
int32_t ws_write(void* id, void* dst, int32_t bcount) {   // decode-only: never edits tags
    (void)id; (void)dst; (void)bcount;
    return 0;
}
int64_t ws_get_pos(void* id) { return (int64_t)((FileCursor*)id)->pos; }
int ws_set_pos_abs(void* id, int64_t pos) { return ((FileCursor*)id)->seek(pos, SEEK_SET) ? 0 : -1; }
int ws_set_pos_rel(void* id, int64_t delta, int mode) { return ((FileCursor*)id)->seek(delta, mode) ? 0 : -1; }
int ws_push_back_byte(void* id, int c) {                  // the file still has the byte
    return ((FileCursor*)id)->seek(-1, SEEK_CUR) ? c : EOF;
}
int64_t ws_get_length(void* id) { return (int64_t)((FileCursor*)id)->file->size(); }
int ws_can_seek(void* id) { (void)id; return 1; }
int ws_truncate_here(void* id) { (void)id; return -1; }   // decode-only
int ws_close(void* id) { (void)id; return 0; }            // buffer owned by the backend

WavpackStreamReader64 g_reader = {
    ws_read, ws_write, ws_get_pos, ws_set_pos_abs, ws_set_pos_rel,
    ws_push_back_byte, ws_get_length, ws_can_seek, ws_truncate_here, ws_close
};

// ── the backend data source ──────────────────────────────────────────────────
struct WvBackend {
    ma_data_source_base ds;        // MUST be first

    FileBytes  file;
    FileCursor at;
    WavpackContext* ctx = nullptr;

    uint32_t channels = 0, rate = 0;
    bool  is_float = false;
    float scale = 1.0f / 32768.0f;   // int → f32 factor; 1.0 (unused) for float mode

    std::vector<int32_t> tmp;        // WavpackUnpackSamples staging
    uint64_t cursor_frames = 0;
};

// ── ma_data_source vtable ─────────────────────────────────────────────────────
ma_result wv_ds_read(ma_data_source* pDS, void* out, ma_uint64 frameCount, ma_uint64* pRead) {
    WvBackend* b = (WvBackend*)pDS;
    float* dst = (float*)out;
    ma_uint64 served = 0;
    while (served < frameCount) {
        uint32_t want = (uint32_t)std::min<ma_uint64>(frameCount - served, 4096);
        b->tmp.resize((size_t)want * b->channels);
        uint32_t got = WavpackUnpackSamples(b->ctx, b->tmp.data(), want);
        if (got == 0) break;                             // EOF or decode error
        size_t n = (size_t)got * b->channels;
        if (b->is_float) {
            std::memcpy(dst, b->tmp.data(), n * sizeof(float));
        } else {
            for (size_t i = 0; i < n; ++i)
                dst[i] = (float)b->tmp[i] * b->scale;
        }
        dst    += n;
        served += got;
    }
    b->cursor_frames += served;
    if (pRead) *pRead = served;
    return (served > 0) ? MA_SUCCESS : MA_AT_END;
}

ma_result wv_ds_seek(ma_data_source* pDS, ma_uint64 frameIndex) {
    WvBackend* b = (WvBackend*)pDS;
    if (!WavpackSeekSample64(b->ctx, (int64_t)frameIndex)) return MA_ERROR;
    b->cursor_frames = frameIndex;
    return MA_SUCCESS;
}

ma_result wv_ds_get_format(ma_data_source* pDS, ma_format* fmt, ma_uint32* ch,
                           ma_uint32* sr, ma_channel* chMap, size_t chMapCap) {
    WvBackend* b = (WvBackend*)pDS;
    if (fmt) *fmt = ma_format_f32;
    if (ch)  *ch  = b->channels ? b->channels : 2;
    if (sr)  *sr  = b->rate ? b->rate : 44100;
    if (chMap && chMapCap > 0)
        ma_channel_map_init_standard(ma_standard_channel_map_default, chMap, chMapCap, b->channels ? b->channels : 2);
    return MA_SUCCESS;
}

ma_result wv_ds_get_cursor(ma_data_source* pDS, ma_uint64* pCursor) {
    WvBackend* b = (WvBackend*)pDS;
    if (pCursor) *pCursor = b->cursor_frames;
    return MA_SUCCESS;
}

ma_result wv_ds_get_length(ma_data_source* pDS, ma_uint64* pLength) {
    WvBackend* b = (WvBackend*)pDS;
    int64_t total = WavpackGetNumSamples64(b->ctx);
    if (total < 0) return MA_NOT_IMPLEMENTED;            // unknown length
    if (pLength) *pLength = (ma_uint64)total;
    return MA_SUCCESS;
}

ma_data_source_vtable g_wv_ds_vtable = {
    wv_ds_read, wv_ds_seek, wv_ds_get_format, wv_ds_get_cursor, wv_ds_get_length, nullptr, 0
};

// ── sniff + construct ─────────────────────────────────────────────────────────
bool looksWv(const uint8_t* d, size_t n) { return n >= 4 && std::memcmp(d, "wvpk", 4) == 0; }

ma_result wv_construct(WvBackend* b) {
    ma_data_source_config dsc = ma_data_source_config_init();
    dsc.vtable = &g_wv_ds_vtable;
    ma_result r = ma_data_source_init(&dsc, &b->ds);
    if (r != MA_SUCCESS) return r;

    b->at.file = &b->file;
    char err[80] = {};
    // wvc_id null = no correction stream (hybrid plays lossy). OPEN_NORMALIZE
    // pins MODE_FLOAT data to ±1.0 so the bit-copy below needs no scaling.
    b->ctx = WavpackOpenFileInputEx64(&g_reader, &b->at, nullptr, err, OPEN_NORMALIZE, 0);
    if (!b->ctx) return MA_NO_BACKEND;

    b->channels = (uint32_t)WavpackGetNumChannels(b->ctx);
    b->rate     = WavpackGetSampleRate(b->ctx);
    int bps     = WavpackGetBitsPerSample(b->ctx);
    b->is_float = (WavpackGetMode(b->ctx) & MODE_FLOAT) != 0;
    if (b->channels == 0 || b->rate == 0 || bps < 1 || bps > 32) return MA_NO_BACKEND;
    b->scale = b->is_float ? 1.0f : 1.0f / (float)(1u << (bps - 1));
    return MA_SUCCESS;
}

void wv_dispose(WvBackend* b) {
    if (b->ctx) WavpackCloseFile(b->ctx);
    ma_data_source_uninit(&b->ds);
}

using Open = BackendOpen<WvBackend, wv_construct, wv_dispose, looksWv>;

} // namespace

extern "C" ma_decoding_backend_vtable* ma_wavpack_backend_vtable(void) {
    return Open::vtable();
}
