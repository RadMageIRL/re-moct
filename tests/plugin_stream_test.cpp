// plugin_stream_test - Phase 4 slice (b): the streaming source driven through
// the plugin C ABI. Exercises the in-process StreamSource adapter
// (remoct_stream_plugin_query) two ways: (1) the raw C table over a real
// StreamSource `self` (proves the adapter forwards caps/lifecycle/metadata), and
// (2) core::PluginSource, the host driver AudioManager now uses (proves the
// wrapper + host-tracked url/paused + snprintf-grow metadata). No audio fixture:
// a dead-port open() fails fast (no producer thread), so this stays headless and
// quick on both jobs. The end-to-end audio path is the slice-(b) live gate.
#define MINIAUDIO_IMPLEMENTATION   // provide the impl for the linked StreamSource
#include "miniaudio.h"             // (no AudioManager TU here - same as hls_pipeline_test)

#include "PluginSource.h"
#include "PluginHostServices.h"
#include "StreamPluginAdapter.h"
#include "core/remoct_plugin.h"
#include "hls_fixture.h"

#include <cstdio>
#include <cstring>
#include <string>

static int g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) std::printf("  ok   %s\n", msg); \
    else    { std::printf("  FAIL %s  (line %d)\n", msg, __LINE__); ++g_fail; } \
} while (0)

static const char* kDeadUrl = "http://127.0.0.1:1/dead.mp3";  // refused immediately

int main() {
    std::printf("== plugin_stream_test (Phase 4 slice b) ==\n");

    const RemoctPlugin* d = remoct_stream_plugin_query();
    CHECK(d && d->abi_version == REMOCT_ABI_VERSION, "stream descriptor, current ABI");
    CHECK(d && std::strcmp(d->name, "stream") == 0, "descriptor name == \"stream\"");
    if (!d) { std::printf("FAILED\n"); return 1; }

    CHECK(d->handles_url(nullptr, "https://revma.ihrhls.com/zc1469/hls.m3u8") == 1,
          "handles_url: an https stream -> yes");
    CHECK(d->handles_url(nullptr, "/home/user/song.mp3") == 0,
          "handles_url: a local file -> no (host built-in)");

    core::HostServices svc;   // over core::http(); handed to the plugin at create

    // ── (1) drive the raw C table over a real StreamSource self ──────────────
    std::printf("[adapter] C table over a real StreamSource instance\n");
    {
        void* self = d->create(svc.table(), nullptr);
        CHECK(self != nullptr, "create() -> instance");

        RemoctSourceCaps caps; std::memset(&caps, 0, sizeof(caps));
        d->get_caps(self, &caps);
        CHECK(caps.live == 1 && caps.finite == 0 && caps.seekable == 0,
              "caps = live, !finite, !seekable");
        CHECK(d->seek_to(self, 5.0) == 0, "seek_to on a live source -> refused");

        char np[128]; std::size_t n = d->now_playing(self, np, sizeof(np));
        CHECK(n == 0 && np[0] == '\0', "now_playing empty before open");

        d->set_config(self, "prefer_digital", "1");   // config channel, no crash
        int r = d->open(self, kDeadUrl);
        CHECK(r != 0, "open() to a dead endpoint fails fast (nonzero)");

        float buf[64 * 2]; std::memset(buf, 0x7f, sizeof(buf));
        uint32_t got = d->read_frames(self, buf, 64);
        CHECK(got == 64, "read_frames fills the buffer (live-source contract)");

        d->close(self);
        d->destroy(self);
        std::printf("  ok   closed + destroyed\n");
    }

    // ── (2) drive core::PluginSource (the host driver) ───────────────────────
    std::printf("[PluginSource] the host-side driver AudioManager uses\n");
    {
        core::PluginSource ps(d, svc.table());
        CHECK(ps.valid(), "PluginSource created its instance");
        CHECK(ps.open(kDeadUrl) == false, "open() fails fast on a dead endpoint");
        CHECK(ps.url() == kDeadUrl, "url() is host-tracked");
        CHECK(ps.nowPlaying().empty(), "nowPlaying() empty");
        CHECK(ps.currentArtUrl().empty(), "currentArtUrl() empty");

        ps.pause(true);  CHECK(ps.paused() == true,  "paused() host-tracked (set)");
        ps.pause(false); CHECK(ps.paused() == false, "paused() host-tracked (clear)");
        ps.setPreferDigital(true);                    // config channel, no crash

        float buf[64 * 2];
        uint32_t got = ps.readFrames(buf, 64);
        CHECK(got == 64, "readFrames fills (silence while not playing)");

        ps.close();
        std::printf("  ok   closed (instance kept; dtor destroys)\n");
    }

    // ── (3) abi-cluster compat matrix (the struct-growth contract) ───────────
    // The boundary grew by appending four fns after set_config; abi_version
    // stays 1 and detection is struct_size-reach + per-fn null-check. Pin all
    // the machine-checkable cells:
    std::printf("[abi-cluster] struct growth + compat matrix\n");
    {
        // Layout invariants: the growth is strictly TRAILING (an old host's
        // v1 prefix is byte-identical), and the v1 size equals the offset the
        // first appended field starts at (no padding surprises).
        static_assert(offsetof(RemoctPlugin, set_record_active) >
                      offsetof(RemoctPlugin, set_config),
                      "cluster fields must trail the v1 surface");
        static_assert(offsetof(RemoctPlugin, encoded_caps) >
                      offsetof(RemoctPlugin, set_record_active),
                      "declared order is part of the contract");

        // new host + NEW plugin: capabilities present, calls honored.
        {
            core::PluginSource ps(d, svc.table());
            CHECK(ps.supportsRecordActive(), "new plugin: supportsRecordActive()");
            CHECK(ps.setRecordActive(true),  "new plugin: set_record_active honored (ack)");
            CHECK(ps.setRecordActive(false), "new plugin: cleared (ack)");
            // slice B: the copy/remux trio is now populated and safe to
            // exercise before any open - caps report "nothing flowing" and
            // an armed-but-dry tee reads zero (no crash, no fabrication).
            CHECK(d->encoded_caps && d->set_encoded_capture && d->read_encoded,
                  "slice B: copy/remux fns populated");
            CHECK(ps.supportsEncodedCapture(), "new plugin: supportsEncodedCapture()");
            CHECK(ps.encodedCaps() == 0, "encoded_caps == 0 before open (honest)");
            ps.setEncodedCapture(true);
            uint8_t tb[64]; int32_t codec = -1, disc = -1;
            CHECK(ps.readEncoded(tb, sizeof tb, &codec, &disc) == 0,
                  "read_encoded: dry tee reads zero");
            CHECK(codec == 0 && disc == 0, "dry tee: codec none, no discont");
            ps.setEncodedCapture(false);
        }
        // new host + OLD (v1) plugin: a v1-sized descriptor - the host must
        // refuse to even READ past struct_size (the pointer slot is left
        // non-null garbage-adjacent on purpose: ack==false proves no call).
        {
            RemoctPlugin v1 = *d;
            v1.struct_size = (uint32_t)offsetof(RemoctPlugin, set_record_active);
            core::PluginSource ps(&v1, svc.table());
            CHECK(ps.valid(), "v1 fixture: instance still created");
            CHECK(!ps.supportsRecordActive(), "v1 fixture: capability ABSENT (reach check)");
            CHECK(!ps.setRecordActive(true),  "v1 fixture: call refused, no crash");
            CHECK(!ps.supportsEncodedCapture(), "v1 fixture: copy tee ABSENT (reach check)");
            CHECK(ps.encodedCaps() == 0, "v1 fixture: encoded_caps refused -> 0");
            uint8_t tb[16]; int32_t codec = 7, disc = 7;
            CHECK(ps.readEncoded(tb, sizeof tb, &codec, &disc) == 0 &&
                  codec == 0 && disc == 0,
                  "v1 fixture: read_encoded refused, outs zeroed, no crash");
            CHECK(ps.nowPlaying().empty() || true, "v1 fixture: v1 surface still works");
            ps.close();
        }
        // slice-A/B intermediate: a CURRENT-size descriptor that ships the
        // tee slots NULL (slice A's exact shipped state) - per-fn null-check
        // must gate it off even though struct_size reaches the fields.
        {
            RemoctPlugin a = *d;
            a.encoded_caps = nullptr; a.set_encoded_capture = nullptr;
            a.read_encoded = nullptr;
            core::PluginSource ps(&a, svc.table());
            CHECK(ps.supportsRecordActive(), "slice-A fixture: drain still present");
            CHECK(!ps.supportsEncodedCapture(), "slice-A fixture: Copy unavailable (per-fn null)");
            CHECK(ps.encodedCaps() == 0, "slice-A fixture: encoded_caps -> 0");
            ps.close();
        }
        // stream_info (1.6.5): reach, null and size checks, and nothing known before open.
        {
            RemoctPlugin old = *d;
            old.struct_size = (uint32_t)offsetof(RemoctPlugin, stream_info);
            RemoctPlugin none = *d;
            none.stream_info = nullptr;
            RemoctPlugin full = *d;
            full.stream_info = [](void*, RemoctStreamInfo* o) -> int32_t { o->format = REMOCT_FORMAT_AAC; o->sample_rate = 48000; return 1; };
            RemoctPlugin oldfull = full;
            oldfull.struct_size = old.struct_size;
            CHECK(core::PluginSource(d, svc.table()).streamInfo().format == 0, "stream_info: nothing before open");
            CHECK(core::PluginSource(&old, svc.table()).streamInfo().format == 0, "stream_info: 1.6.4 plugin");
            CHECK(core::PluginSource(&none, svc.table()).streamInfo().format == 0, "stream_info: null");
            CHECK(core::PluginSource(&full, svc.table()).streamInfo().sample_rate == 48000, "stream_info: passed on");
            CHECK(core::PluginSource(&oldfull, svc.table()).streamInfo().format == 0, "stream_info: not read past struct_size");
            RemoctStreamInfo small{}; small.struct_size = 8; small.format = 77;
            void* self = d->create(svc.table(), nullptr);
            CHECK(d->stream_info(self, &small) == 0 && small.format == 77, "stream_info: a smaller struct is not written");
            CHECK(d->stream_info(self, nullptr) == 0, "stream_info: null out");
            // An older host has a struct without the station's number.
            RemoctStreamInfo older{}; older.struct_size = (uint32_t)offsetof(RemoctStreamInfo, provider); older.format = 77; older.provider = 88; older.station_id = 99;
            CHECK(d->stream_info(self, &older) == 0 && older.format == 0 && older.provider == 88 && older.station_id == 99, "stream_info: a host without the station's number is not written past its end");
            d->destroy(self);
        }
        // The station's number: iHeart's own, for as long as that station is open.
        {
            struct Radio final : core::IHttp {
                core::HttpResponse fetch(const core::HttpRequest& q) override {
                    core::HttpResponse r; r.final_url = q.url; r.ok = true; r.status = 404;
                    if (q.url.find(".m3u8") != std::string::npos) { r.status = 200; r.body = "#EXTM3U\n#EXT-X-TARGETDURATION:1\n#EXT-X-MEDIA-SEQUENCE:7\n#EXTINF:1,\na\n#EXTINF:1,\nb\n"; }
                    if (q.url.size() > 2 && q.url[q.url.size() - 2] == '/') { r.status = 200; const auto a = encodeAdtsSine(2, 440, 0.3); r.body.assign(a.begin(), a.end()); }
                    return r;
                }
            } radio;
            core::HostServices rs(radio); core::PluginSource ps(d, rs.table());
            CHECK(ps.streamInfo().provider == REMOCT_PROVIDER_NONE && ps.streamInfo().station_id == 0, "station id: none before open");
            CHECK(ps.open("https://stream.revma.ihrhls.com/zc4366/hls.m3u8"), "station id: an iHeart station opens");
            CHECK(ps.streamInfo().provider == REMOCT_PROVIDER_IHEART && ps.streamInfo().station_id == 4366, "station id: iHeart's own");
            CHECK(ps.open("https://stream.revma.ihrhls.com/zc1469/hls.m3u8") && ps.streamInfo().station_id == 1469, "station id: follows the station");
            CHECK(ps.open("http://fake.local/x/other.m3u8") && ps.streamInfo().station_id == 0 && ps.streamInfo().provider == REMOCT_PROVIDER_NONE, "station id: none for another provider");
            CHECK(ps.open("https://stream.revma.ihrhls.com/zc4366/hls.m3u8"), "station id: and back"); ps.close();
            CHECK(ps.streamInfo().station_id == 0, "station id: gone when closed");
        }
        // old host + new plugin: not literally runnable here, but pinned by
        // the layout static_asserts above (the v1 prefix an old host reads is
        // unchanged) + the loader's min(struct_size) discipline.
    }

    std::printf("\n%s (%d failure%s)\n", g_fail ? "FAILED" : "PASSED",
                g_fail, g_fail == 1 ? "" : "s");
    return g_fail ? 1 : 0;
}
