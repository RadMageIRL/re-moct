// The vendored miniaudio, as RE-MOCT uses it: our patch is present, and the decoders
// give every frame, in the right place, on files made here. No audio device is used
// except miniaudio's own silent one.
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#include "FlacEncoder.h"
#include "Mp3Encoder.h"
#include "WavEncoder.h"
#include "private_temp.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static std::string slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary); std::stringstream s; s << f.rdbuf(); return s.str();
}
static void spill(const std::string& p, const std::string& b) {
    std::ofstream(p, std::ios::binary).write(b.data(), (std::streamsize)b.size());
}

// A slow sweep: no two places sound the same, so a wrong seek shows.
static std::vector<int16_t> signal(size_t frames) {
    std::vector<int16_t> v(frames * 2);
    for (size_t i = 0; i < frames; ++i) {
        const double t = (double)i / 44100.0;
        v[i * 2]     = (int16_t)(9000 * std::sin(6.283185307 * (200 + 150 * t) * t));
        v[i * 2 + 1] = (int16_t)(7000 * std::sin(6.283185307 * (300 + 90 * t) * t));
    }
    return v;
}

static bool write(IEncoder& e, const std::string& path, const std::vector<int16_t>& pcm) {
    const size_t n = pcm.size() / 2;
    if (!e.open(path, n)) return false;
    for (size_t i = 0; i < n; i += 588)
        if (!e.writeFrames(pcm.data() + i * 2, n - i < 588 ? n - i : 588)) return false;
    return e.finalize(true);
}

struct Decoded { bool open = false; ma_uint64 told = 0; std::vector<float> pcm; };

static bool openDecoder(const std::string& path, ma_decoder& d) {
    ma_decoder_config c = ma_decoder_config_init(ma_format_f32, 2, 44100);
    return ma_decoder_init_file(path.c_str(), &c, &d) == MA_SUCCESS;
}
static Decoded decode(const std::string& path) {
    Decoded r; ma_decoder d;
    if (!openDecoder(path, d)) return r;
    r.open = true;
    ma_decoder_get_length_in_pcm_frames(&d, &r.told);
    std::vector<float> b(4096 * 2);
    for (;;) {
        ma_uint64 got = 0;
        const ma_result res = ma_decoder_read_pcm_frames(&d, b.data(), 4096, &got);
        r.pcm.insert(r.pcm.end(), b.begin(), b.begin() + (long)got * 2);
        if (res != MA_SUCCESS || !got) break;
    }
    ma_decoder_uninit(&d);
    return r;
}

// Every seek lands where straight playback would be.
static void seeks(const std::string& path, const Decoded& whole, float tolerance) {
    ma_decoder d;
    if (!openDecoder(path, d)) { CHECK(!"open"); return; }
    const size_t n = whole.pcm.size() / 2;
    std::srand(3);
    std::vector<size_t> at = {0, 1, 1151, 1152, 1153, n / 2, n - 2000, 5, n - 1500};
    for (int i = 0; i < 40; ++i) at.push_back((size_t)((double)std::rand() / RAND_MAX * (double)(n - 1200)));
    int bad = 0;
    for (size_t t : at) {
        float b[1000 * 2]; ma_uint64 got = 0;
        if (ma_decoder_seek_to_pcm_frame(&d, t) != MA_SUCCESS) { ++bad; continue; }
        ma_decoder_read_pcm_frames(&d, b, 1000, &got);
        bool ok = got == 1000;
        for (size_t i = 0; ok && i < got * 2; ++i) ok = std::fabs(b[i] - whole.pcm[t * 2 + i]) <= tolerance;
        if (!ok) { if (!bad++) std::printf("  %s: seek to %zu is off\n", path.c_str(), t); }
    }
    CHECK(bad == 0);
    ma_decoder_uninit(&d);
}

static std::string id3v2() {
    std::string body("TIT2\0\0\0\6\0\0\0Title", 16);
    body.resize(600, '\0');
    std::string h("ID3\3\0\0\0\0", 8);
    h += (char)(body.size() >> 7); h += (char)(body.size() & 0x7F);
    return h + body;
}
static std::string id3v1() { std::string t("TAGTitle"); t.resize(128, '\0'); return t; }

static std::atomic<int> g_played{0};
static void onData(ma_device* dev, void* out, const void*, ma_uint32 frames) {
    ma_uint64 got = 0;
    ma_decoder_read_pcm_frames((ma_decoder*)dev->pUserData, out, frames, &got);
    g_played += (int)got;
}

int main() {
    PrivateTemp tmp;
    const std::string dir = tmp.dir.string() + "/";

    CHECK(std::string(ma_version_string()) == "0.11.26");
    {   // lib/MINIAUDIO.md
        const std::string h = slurp(MINIAUDIO_H);
        const size_t g = h.find("if (firstFrameInfo.frame_bytes <= MA_DR_MP3_HDR_SIZE) goto skip_xing_detection;");
        CHECK(g != std::string::npos);
        CHECK(g < h.find("firstFrameInfo.frame_bytes - MA_DR_MP3_HDR_SIZE"));
    }

    // Lossless: the very samples that went in, and exact seeking.
    for (size_t frames : {(size_t)3000, (size_t)44100 * 7 + 13}) {
        const auto pcm = signal(frames);
        for (int f = 0; f < 2; ++f) {
            const std::string p = dir + "a" + std::to_string(frames) + (f ? ".wav" : ".flac");
            std::unique_ptr<IEncoder> e;
            if (f) e.reset(new WavEncoder); else e.reset(new FlacEncoder);
            CHECK(write(*e, p, pcm));
            const Decoded d = decode(p);
            CHECK(d.open && d.told == frames && d.pcm.size() == pcm.size());
            size_t bad = 0;
            for (size_t i = 0; i < d.pcm.size() && i < pcm.size(); ++i) bad += d.pcm[i] * 32768.0f != (float)pcm[i];
            CHECK(bad == 0);
            seeks(p, d, 0);
        }
    }

    // MP3, with and without the encoder's Info header, and with tags at both ends.
    for (int cbr = 0; cbr < 2; ++cbr) {
        const size_t frames = 44100 * 6 + 321;
        const std::string p = dir + (cbr ? "c.mp3" : "v.mp3");
        Mp3Encoder e(0, cbr != 0, 128000);
        CHECK(write(e, p, signal(frames)));
        const Decoded d = decode(p);
        CHECK(d.open && d.pcm.size() / 2 >= frames && d.pcm.size() / 2 <= frames + 3 * 1152);
        CHECK(d.told == d.pcm.size() / 2);
        seeks(p, d, 1e-4f);

        const std::string raw = slurp(p);
        spill(dir + "t.mp3", id3v2() + raw + id3v1());
        const Decoded t = decode(dir + "t.mp3");
        CHECK(t.open && t.pcm == d.pcm);

        // Cut off anywhere in the first frames, or damaged there: no crash, no hang.
        for (size_t n = 0; n < 1500; n += 7) { spill(dir + "x.mp3", id3v2() + raw.substr(0, n) + id3v1()); decode(dir + "x.mp3"); }
        std::srand(11);
        for (int i = 0; i < 150; ++i) {
            std::string b = raw.substr(0, 6000);
            for (int k = 0; k < 6; ++k) b[(size_t)std::rand() % 1200] = (char)std::rand();
            spill(dir + "x.mp3", b); decode(dir + "x.mp3");
        }
    }

    // A device from start to the end of the track, twice, as when switching outputs.
    {
        const std::string p = dir + "a3000.flac";
        const ma_backend nul = ma_backend_null;
        ma_context ctx;
        CHECK(ma_context_init(&nul, 1, nullptr, &ctx) == MA_SUCCESS);
        for (int round = 0; round < 2; ++round) {
            ma_decoder d; CHECK(openDecoder(p, d));
            ma_device_config c = ma_device_config_init(ma_device_type_playback);
            c.playback.format = ma_format_f32; c.playback.channels = 2; c.sampleRate = 44100;
            c.dataCallback = onData; c.pUserData = &d;
            ma_device dev;
            CHECK(ma_device_init(&ctx, &c, &dev) == MA_SUCCESS);
            g_played = 0;
            CHECK(ma_device_start(&dev) == MA_SUCCESS);
            for (int i = 0; i < 300 && g_played < 3000; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            CHECK(g_played == 3000);
            CHECK(ma_device_stop(&dev) == MA_SUCCESS);
            ma_device_uninit(&dev);
            ma_decoder_uninit(&d);
        }
        ma_context_uninit(&ctx);
    }

    if (g_fail) { std::printf("%d FAILED\n", g_fail); return 1; }
    std::printf("ok\n");
    return 0;
}
