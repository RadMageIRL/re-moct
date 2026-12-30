// wasapi_reroute_test - the sound device goes away and Windows can not open another one.
//
// miniaudio then went on with a device that had no client any more and called through a
// null pointer (upstream issue 1194, lib/MINIAUDIO.md). The real functions run here on
// an empty device. COM is replaced by a function that always refuses, so that no sound
// device is looked for, opened or heard.
#undef MA_ENABLE_NULL
#ifndef MA_ENABLE_ONLY_SPECIFIC_BACKENDS
#  define MA_ENABLE_ONLY_SPECIFIC_BACKENDS
#endif
#define MA_ENABLE_WASAPI
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MA_NO_GENERATION
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

#include <cstdio>
#include <memory>

static int g_fail = 0, g_asked = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static HRESULT WINAPI refuse(const IID&, void*, DWORD, const IID&, void** out) { ++g_asked; if (out) *out = nullptr; return E_FAIL; }
static HRESULT WINAPI comBegin(void*, DWORD) { return S_OK; }
static void    WINAPI comEnd() {}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    auto ctx = std::make_unique<ma_context>();
    auto dev = std::make_unique<ma_device>();
    ctx->win32.CoCreateInstance = (ma_proc)(void*)&refuse;
    ctx->win32.CoInitializeEx   = (ma_proc)(void*)&comBegin;
    ctx->win32.CoUninitialize   = (ma_proc)(void*)&comEnd;
    ctx->backend = ma_backend_wasapi;
    dev->pContext = ctx.get();
    CHECK(ma_mutex_init(&dev->wasapi.rerouteLock) == MA_SUCCESS);
    CHECK(ma_mutex_init(&dev->startStopLock) == MA_SUCCESS);
    dev->playback.internalSampleRate = 48000;

    float     samples[64] = {};
    ma_uint32 n = 77;
    for (const ma_device_type type : { ma_device_type_playback, ma_device_type_capture, ma_device_type_duplex }) {
        dev->type = type;
        CHECK(ma_device_start__wasapi_nolock(dev.get()) == MA_FAILED_TO_START_BACKEND_DEVICE);
        ma_atomic_bool32_set(&dev->wasapi.isStartedPlayback, MA_TRUE);
        ma_atomic_bool32_set(&dev->wasapi.isStartedCapture, MA_TRUE);
        CHECK(ma_device_stop__wasapi_nolock(dev.get()) == MA_SUCCESS);
        CHECK(!ma_atomic_bool32_get(&dev->wasapi.isStartedPlayback) && !ma_atomic_bool32_get(&dev->wasapi.isStartedCapture));
    }
    ma_device__set_state(dev.get(), ma_device_state_started);
    n = 77; CHECK(ma_device_write__wasapi(dev.get(), samples, 16, &n) == MA_DEVICE_NOT_INITIALIZED && n == 0);
    n = 77; CHECK(ma_device_read__wasapi(dev.get(), samples, 16, &n) == MA_DEVICE_NOT_INITIALIZED && n == 0);

    // The device comes back and can not be opened: it stays detached, and nothing starts it.
    ma_IMMNotificationClient client {};
    client.pDevice = dev.get();
    const WCHAR id[] = L"{no such device}";
    for (const ma_device_type type : { ma_device_type_playback, ma_device_type_capture }) {
        const bool play = type == ma_device_type_playback;
        dev->type = type;
        ma_device__set_state(dev.get(), ma_device_state_stopped);
        dev->wasapi.allowPlaybackAutoStreamRouting = dev->wasapi.allowCaptureAutoStreamRouting = MA_TRUE;
        ma_wcscpy_s(dev->playback.id.wasapi, ma_countof(dev->playback.id.wasapi), id);
        ma_wcscpy_s(dev->capture.id.wasapi, ma_countof(dev->capture.id.wasapi), id);
        dev->wasapi.isDetachedPlayback = play;
        dev->wasapi.isDetachedCapture  = !play;
        const int asked = g_asked;
        CHECK(ma_IMMNotificationClient_OnDeviceStateChanged(&client, id, MA_MM_DEVICE_STATE_ACTIVE) == S_OK);
        CHECK(g_asked > asked);                    // it was tried, by the function above
        CHECK((play ? dev->wasapi.isDetachedPlayback : dev->wasapi.isDetachedCapture) == MA_TRUE);
        CHECK(ma_device_get_state(dev.get()) == ma_device_state_stopped);
        CHECK(ma_IMMNotificationClient_OnDefaultDeviceChanged(&client, play ? ma_eRender : ma_eCapture, ma_eConsole, id) == S_OK);
        CHECK(g_asked > asked + 1);
        CHECK((play ? dev->wasapi.isDetachedPlayback : dev->wasapi.isDetachedCapture) == MA_TRUE);
        CHECK(ma_device_get_state(dev.get()) == ma_device_state_stopped);
        // And the lock was given back.
        CHECK(ma_device_stop__wasapi(dev.get()) == MA_SUCCESS);
    }
    std::printf(g_fail ? "wasapi_reroute_test: %d FAILURE(S)\n" : "wasapi_reroute_test: ALL PASS\n", g_fail);
    return g_fail ? 1 : 0;
}
