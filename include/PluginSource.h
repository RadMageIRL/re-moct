// PluginSource.h - the host-side driver for a source behind the plugin C ABI
// (Phase 4 slice b). A thin wrapper holding the RemoctPlugin op table + one
// instance, exposing the same method names StreamSource did so AudioManager's
// call sites change by rename only.
//
// Lifetime mirrors the by-value stream_source_ member it replaces: the instance
// is created ONCE in the ctor and destroyed ONCE in the dtor; open()/close()
// cycle the source's session inside that instance. `url()` and `paused()` are
// host-tracked (the ABI has no getter - they are host bookkeeping, not source
// state). Platform-free.
#pragma once
#include <atomic>
#include <string>

#include "core/remoct_plugin.h"

namespace core {

class PluginSource {
public:
    // Bind to a descriptor + host services and create the instance once. Both
    // pointers must outlive this object (the ABI service-lifetime contract).
    PluginSource(const RemoctPlugin* plugin, const RemoctHostServices* host);
    ~PluginSource();
    PluginSource(const PluginSource&)            = delete;
    PluginSource& operator=(const PluginSource&) = delete;

    bool valid() const { return self_ != nullptr; }

    // Blocking; true on success (mirrors StreamSource::open). Remembers the url.
    bool open(const std::string& url);
    void close();                              // instance kept; session torn down
    uint32_t readFrames(float* dst, uint32_t frame_count);  // AUDIO thread

    void pause(bool p);
    bool paused() const { return paused_.load(); }          // host-tracked
    bool buffering() const;
    // "" while healthy. Non-empty means the source hit a TERMINAL failure and
    // its producer has stopped - it will not recover on its own. Distinct from
    // buffering(), which is true both while retrying and after giving up and so
    // cannot tell a slow stream from a dead one.
    std::string lastError() const;
    std::string nowPlaying() const;
    std::string currentArtUrl() const;
    const std::string& url() const { return url_; }         // host-tracked
    double positionSec() const;
    void setPreferDigital(bool b);
    // Generic config passthrough to the plugin's set_config (slice c). Used for the
    // deep-log toggle ("deeplog","1"/"0") - see AudioManager::setDeepLog.
    void setConfig(const char* key, const char* value);

    // ── abi-cluster (appended-field consumers). The v1 fields above never
    // needed reach checks (every v1 descriptor carries them); the appended
    // fields DO: reading a pointer past an old plugin's struct_size is a read
    // off the end of its descriptor. supportsRecordActive() is the pure
    // capability probe (no call - drives the panel copy pre-start);
    // setRecordActive() returns the plugin's ack (false when absent/refused -
    // the pause-gap note stays honest). ──
    bool supportsRecordActive() const;
    bool setRecordActive(bool on);
    // Copy/remux tee (slice B). supportsEncodedCapture() is the pure
    // capability probe (reach + all three fns non-null - the panel greys the
    // Copy row on false); encodedCaps() feeds the quality column (0 when
    // unsupported/not flowing); the arm/pull pair is consumed by
    // AudioManager's beginRecording wiring, never the UI directly.
    bool    supportsEncodedCapture() const;
    int32_t encodedCaps() const;
    void    setEncodedCapture(bool on);
    uint32_t readEncoded(uint8_t* dst, uint32_t cap,
                         int32_t* codec_out, int32_t* discont_out);
    // What the decoder confirmed (1.6.5). All zero when nothing is known yet, and for a
    // plugin from before the field existed.
    RemoctStreamInfo streamInfo() const;

private:
    const RemoctPlugin* plugin_ = nullptr;
    void*               self_   = nullptr;     // created once in the ctor
    std::string         url_;
    std::atomic<bool>   paused_{false};
};

} // namespace core
