// cue_playback_test - a CUE virtual track from the sheet to the samples.
//
// Uses the SHIPPING resolver (CueResolve.h) and the SHIPPING file source
// (LocalFileSource), on audio this test generates: files whose samples are a
// counter, so "the track starts at the right sample" is checked as a number.
//
// What is proven:
//   - the resolver: titles, regions, durations, hidden audio, one file per
//     track, missing audio, and what a FILE line may and may not reach;
//   - a region: first and last sample exact, position and seek relative to
//     the track, a seek never leaves the track;
//   - one decoder for adjacent tracks: the frames across a boundary are
//     bit for bit the frames a plain decode of the whole file gives, for WAV,
//     FLAC, a 48 kHz source (resampled) and MP3;
//   - a sheet embedded as a tag, and FLAC's own CUESHEET block.
//
// Device-free: no audio device is opened, nothing is heard. Both systems.

// The one translation unit of this test that carries miniaudio itself;
// LocalFileSource.cpp holds declarations only.
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

#include "CueResolve.h"
#include "LocalFileSource.h"
#include "cue_fixture.h"

#include <taglib/flacfile.h>
#include <taglib/xiphcomment.h>

#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

static int g_fail = 0;
static int g_checks = 0;
#define CHECK(cond, ...) do {                                                 \
    ++g_checks;                                                               \
    if (!(cond)) {                                                            \
        ++g_fail;                                                             \
        std::printf("FAIL %s:%d  %s\n  ", __FILE__, __LINE__, #cond);         \
        std::printf(__VA_ARGS__);                                             \
        std::printf("\n");                                                    \
    }                                                                         \
} while (0)

using cuefix::join;
static std::string g_dir;

// Track starts in cue frames, and a length that is no multiple of anything.
static const uint64_t kT[4]      = { 0, 235, 525, 712 };
static const uint64_t kTotal     = 529323;                  // samples at 44100
static uint64_t S(int i) { return kT[i] * 588; }

static std::string imageSheet(const std::string& file_line) {
    return "REM DATE 2001\r\nREM GENRE \"Test\"\r\nPERFORMER \"The Counters\"\r\nTITLE \"Counting Up\"\r\n" +
           file_line + "\r\n"
           "  TRACK 01 AUDIO\r\n    TITLE \"One\"\r\n    INDEX 01 " + cuefix::msf(kT[0]) + "\r\n"
           "  TRACK 02 AUDIO\r\n    TITLE \"Two\"\r\n    PERFORMER \"Guest\"\r\n    INDEX 01 " + cuefix::msf(kT[1]) + "\r\n"
           "  TRACK 03 AUDIO\r\n    TITLE \"Three\"\r\n    INDEX 00 " + cuefix::msf(kT[2] - 20) + "\r\n    INDEX 01 " + cuefix::msf(kT[2]) + "\r\n"
           "  TRACK 04 AUDIO\r\n    TITLE \"Four\"\r\n    REM REPLAYGAIN_TRACK_GAIN -3.25 dB\r\n    INDEX 01 " + cuefix::msf(kT[3]) + "\r\n";
}

static std::vector<float> readAll(LocalFileSource& s, uint32_t chunk) {
    std::vector<float> out, buf((size_t)chunk * 2);
    for (;;) {
        const uint32_t got = s.readFrames(buf.data(), chunk);
        out.insert(out.end(), buf.begin(), buf.begin() + (size_t)got * 2);
        if (got < chunk) break;
    }
    return out;
}

static std::vector<float> decodeWhole(const std::string& path) {
    LocalFileSource s;
    if (!s.open(path)) return {};
    return readAll(s, 4096);
}

// ── The resolver ─────────────────────────────────────────────────────────────
static void test_resolver() {
    const std::string cue_path = join(g_dir, "image.cue");
    cuefix::writeText(cue_path, imageSheet("FILE \"image.wav\" WAVE"));
    const cue::Album a = cue::load(cue_path);
    CHECK(a.ok, "%s", a.error.c_str());
    CHECK(a.origin == cue::Origin::ExternalSheet, "origin");
    CHECK(a.title == "Counting Up" && a.performer == "The Counters" && a.year == 2001 && a.genre == "Test", "album fields");
    CHECK(a.tracks.size() == 4, "%zu tracks", a.tracks.size());
    CHECK(a.sources.size() == 1 && a.sources[0] == join(g_dir, "image.wav"), "sources");
    if (a.tracks.size() != 4) return;
    for (int i = 0; i < 4; ++i) {
        const cue::VirtualTrack& t = a.tracks[(size_t)i];
        CHECK(t.number == i + 1 && t.playable, "track %d", i + 1);
        CHECK(t.start_frame == S(i), "track %d start %llu", i + 1, (unsigned long long)t.start_frame);
        CHECK(t.end_frame == (i < 3 ? S(i + 1) : 0), "track %d end %llu", i + 1, (unsigned long long)t.end_frame);
        const uint64_t stop = i < 3 ? S(i + 1) : kTotal;
        CHECK(t.duration_sec == (int)((stop - S(i)) / 44100), "track %d duration %d", i + 1, t.duration_sec);
        CHECK(t.path == cue::makePath(cue_path, i + 1), "track %d path", i + 1);
        CHECK(t.album == "Counting Up" && t.album_performer == "The Counters" && t.year == 2001 && t.track_total == 4, "shared fields");
        CHECK(t.source == join(g_dir, "image.wav"), "source");
    }
    CHECK(a.tracks[0].title == "One" && a.tracks[0].performer == "The Counters", "performer falls back to the album's");
    CHECK(a.tracks[1].performer == "Guest", "track performer");
    CHECK(a.tracks[3].has_gain && a.tracks[3].gain_db < -3.2f, "gain");
    // INDEX 00 of track 3 does not end track 2: the pregap plays as its tail.
    CHECK(a.tracks[1].end_frame == S(2), "pregap belongs to the track before");

    cue::VirtualTrack v;
    CHECK(cue::resolve(cue::makePath(cue_path, 3), v) && v.title == "Three" && v.start_frame == S(2), "resolve");
    CHECK(!cue::resolve(cue::makePath(cue_path, 9), v), "no such track");
    CHECK(!cue::resolve(cue_path, v), "the sheet is no track");
    CHECK(!cue::resolve(cue::makePath(join(g_dir, "nothing.cue"), 1), v), "no such sheet");
    CHECK(cue::sourceOf(cue::makePath(cue_path, 2)) == join(g_dir, "image.wav"), "sourceOf");
    CHECK(cue::sourceOf(join(g_dir, "image.wav")) == join(g_dir, "image.wav"), "sourceOf a plain file");

    // The cache: the same album while the sheet is unchanged, a new one after.
    const auto p1 = cue::get(cue_path), p2 = cue::get(cue_path);
    CHECK(p1.get() == p2.get(), "cached");
    cuefix::writeText(cue_path, imageSheet("FILE \"image.wav\" WAVE") + "REM changed\r\n");
    const auto p3 = cue::get(cue_path);
    CHECK(p3.get() != p1.get() && p3->ok, "re-read after a change");
}

static void test_resolver_sources() {
    // The sheet says .wav, the audio is .flac with a name in Japanese.
    const std::string jp = "\xe6\x9d\xb1\xe4\xba\xac album";
    const std::string c1 = join(g_dir, jp + ".cue");
    cuefix::writeText(c1, imageSheet("FILE \"" + jp + ".wav\" WAVE"));
    const cue::Album a = cue::load(c1);
    CHECK(a.ok && a.tracks.size() == 4 && a.tracks[0].source == join(g_dir, jp + ".flac"),
          "extension fallback, got %s", a.tracks.empty() ? "?" : a.tracks[0].source.c_str());
    CHECK(!a.warnings.empty(), "the substitution is reported");

    // Another case of the name.
    const std::string c2 = join(g_dir, "case.cue");
    cuefix::writeText(c2, imageSheet("FILE \"IMAGE.WAV\" WAVE"));
    const cue::Album b = cue::load(c2);
    CHECK(b.ok && cue::detail::lowerAscii(b.tracks[0].source) == cue::detail::lowerAscii(join(g_dir, "image.wav")), "case");

    // An absolute path from another machine: only the name is used.
    const std::string c3 = join(g_dir, "abs.cue");
    cuefix::writeText(c3, imageSheet("FILE \"Q:\\rips\\somewhere\\image.wav\" WAVE"));
    const cue::Album c = cue::load(c3);
    CHECK(c.ok && c.tracks[0].source == join(g_dir, "image.wav"), "absolute path cut to the name");
    auto warned = [](const cue::Album& al, const char* what) {
        for (const std::string& w : al.warnings) if (w.find(what) != std::string::npos) return true;
        return false;
    };
    CHECK(warned(c, "outside the folder"), "and the cut is reported");

    // Up and out of the folder: the same. The file one level up is NOT reached.
    const std::string sub = join(g_dir, "sub");
    std::filesystem::create_directories(cuefix::toFs(sub));
    const std::string c4 = join(sub, "up.cue");
    cuefix::writeText(c4, imageSheet("FILE \"..\\image.wav\" WAVE"));
    const cue::Album d = cue::load(c4);
    CHECK(!d.ok && !d.tracks.empty() && !d.tracks[0].playable && d.tracks[0].source.empty(), "no reach out of the folder");
    CHECK(!d.tracks.empty() && d.tracks[0].problem.find("not found") != std::string::npos, "%s",
          d.tracks.empty() ? "?" : d.tracks[0].problem.c_str());
    const std::string c5 = join(sub, "unc.cue");
    cuefix::writeText(c5, imageSheet("FILE \"\\\\server\\share\\image.wav\" WAVE"));
    const cue::Album unc = cue::load(c5);
    CHECK(!unc.ok, "UNC name is not followed");
    CHECK(warned(unc, "outside the folder"), "it is recognised as a path that leads elsewhere");
    const std::string c6 = join(sub, "url.cue");
    cuefix::writeText(c6, imageSheet("FILE \"http://example.invalid/image.wav\" WAVE"));
    const cue::Album u = cue::load(c6);
    CHECK(!u.ok && u.sources.empty(), "an address is refused");
    CHECK(warned(u, "address"), "and refused as an address, before any file is looked for");
    // A file of another kind is never a source.
    cuefix::writeText(join(g_dir, "notes.txt"), "text");
    const std::string c7 = join(g_dir, "txt.cue");
    cuefix::writeText(c7, imageSheet("FILE \"notes.txt\" WAVE"));
    CHECK(!cue::load(c7).ok, "a text file is no audio");
    // A folder of that name is no file.
    std::filesystem::create_directories(cuefix::toFs(join(g_dir, "folder.wav")));
    const std::string c8 = join(g_dir, "dir.cue");
    cuefix::writeText(c8, imageSheet("FILE \"folder.wav\" WAVE"));
    CHECK(!cue::load(c8).ok, "a folder is no audio");
    // Subfolder below the sheet is fine.
    cuefix::writeWav(join(sub, "inner.wav"), cuefix::counterPcm(kTotal), 44100);
    const std::string c9 = join(g_dir, "inner.cue");
    cuefix::writeText(c9, imageSheet("FILE \"sub/inner.wav\" WAVE"));
    CHECK(cue::load(c9).ok, "a path below the sheet");
    // No FILE line: the audio named like the sheet.
    const std::string c10 = join(g_dir, "image2.cue");
    cuefix::writeWav(join(g_dir, "image2.wav"), cuefix::counterPcm(kTotal), 44100);
    cuefix::writeText(c10, "TRACK 01 AUDIO\nINDEX 01 00:00:00\nTRACK 02 AUDIO\nINDEX 01 00:02:00\n");
    const cue::Album n = cue::load(c10);
    CHECK(n.ok && n.tracks.size() == 2 && n.tracks[0].source == join(g_dir, "image2.wav"), "no FILE line");
    CHECK(n.tracks.size() == 2 && n.tracks[0].title == "Track 01", "a track without a title gets its number");
    // Too large, missing, not a sheet.
    cuefix::writeText(join(g_dir, "big.cue"), std::string(cue::kMaxSheetBytes + 10, ' '));
    CHECK(cue::load(join(g_dir, "big.cue")).error == "cue sheet is too large", "too large");
    CHECK(cue::load(join(g_dir, "absent.cue")).error == "cue sheet not found", "absent");
    CHECK(!cue::load(join(g_dir, "image.wav")).ok, "a wav holds no sheet");
    // A boundary after the end of the audio: that track and the ones behind it are refused.
    const std::string c11 = join(g_dir, "late.cue");
    cuefix::writeText(c11, "FILE \"image.wav\" WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n"
                           "TRACK 02 AUDIO\nINDEX 01 00:05:00\nTRACK 03 AUDIO\nINDEX 01 10:00:00\n");
    const cue::Album l = cue::load(c11);
    CHECK(l.ok && l.tracks.size() == 3 && l.tracks[0].playable && l.tracks[1].playable && !l.tracks[2].playable, "late track refused");
    CHECK(l.tracks.size() == 3 && l.tracks[1].end_frame == 0, "the track before it runs to the end of the file");
    // Boundaries out of order never make a negative region.
    const std::string c12 = join(g_dir, "order.cue");
    cuefix::writeText(c12, "FILE \"image.wav\" WAVE\nTRACK 01 AUDIO\nINDEX 01 00:05:00\n"
                           "TRACK 02 AUDIO\nINDEX 01 00:02:00\n");
    const cue::Album o = cue::load(c12);
    CHECK(o.ok && o.tracks.size() == 2 && o.tracks[0].end_frame == 0 && o.tracks[0].start_frame == 375 * 588, "out of order");
}

static void test_resolver_layouts() {
    // One file per track with hidden audio in a file of its own: what the
    // ripper of this program writes.
    cuefix::writeWav(join(g_dir, "00 - Hidden Track.wav"), cuefix::counterPcm(44100), 44100);
    cuefix::writeWav(join(g_dir, "01 - One.wav"), cuefix::counterPcm(88200, 1000000), 44100);
    cuefix::writeWav(join(g_dir, "02 - Two.wav"), cuefix::counterPcm(66150, 2000000), 44100);
    const std::string c = join(g_dir, "rip.cue");
    cuefix::writeText(c,
        "PERFORMER \"Artist\"\r\nTITLE \"Album\"\r\nREM DATE 1995\r\nREM DISCID 12345678\r\n"
        "FILE \"00 - Hidden Track.wav\" WAVE\r\n  TRACK 01 AUDIO\r\n    TITLE \"One\"\r\n    INDEX 00 00:00:00\r\n"
        "FILE \"01 - One.wav\" WAVE\r\n    INDEX 01 00:00:00\r\n"
        "FILE \"02 - Two.wav\" WAVE\r\n  TRACK 02 AUDIO\r\n    TITLE \"Two\"\r\n    INDEX 01 00:00:00\r\n"
        "FILE \"03 - Gone.wav\" WAVE\r\n  TRACK 03 AUDIO\r\n    TITLE \"Gone\"\r\n    INDEX 01 00:00:00\r\n");
    const cue::Album a = cue::load(c);
    CHECK(a.ok && a.tracks.size() == 4, "%zu tracks", a.tracks.size());
    if (a.tracks.size() != 4) return;
    CHECK(a.tracks[0].number == 0 && a.tracks[0].title == "Hidden Track" && a.tracks[0].playable &&
          a.tracks[0].source == join(g_dir, "00 - Hidden Track.wav") && a.tracks[0].end_frame == 0 &&
          a.tracks[0].duration_sec == 1, "hidden audio is track 0");
    CHECK(a.tracks[1].number == 1 && a.tracks[1].source == join(g_dir, "01 - One.wav") &&
          a.tracks[1].start_frame == 0 && a.tracks[1].end_frame == 0 && a.tracks[1].duration_sec == 2, "track 1 is its whole file");
    CHECK(a.tracks[2].number == 2 && a.tracks[2].duration_sec == 1, "track 2");
    CHECK(a.tracks[3].number == 3 && !a.tracks[3].playable && a.tracks[3].problem == "audio file not found: 03 - Gone.wav",
          "%s", a.tracks[3].problem.c_str());
    CHECK(a.sources.size() == 3, "%zu sources", a.sources.size());
    CHECK(a.tracks[0].path == cue::makePath(c, 0), "path of track 0");

    // A long pregap inside an image is offered as track 0, a short one is not.
    const std::string c2 = join(g_dir, "htoa.cue");
    cuefix::writeText(c2, "FILE \"image.wav\" WAVE\nTRACK 01 AUDIO\nINDEX 00 00:00:00\nINDEX 01 00:05:01\n"
                          "TRACK 02 AUDIO\nINDEX 01 00:08:00\n");
    const cue::Album h = cue::load(c2);
    CHECK(h.ok && h.tracks.size() == 3 && h.tracks[0].number == 0 && h.tracks[0].start_frame == 0 &&
          h.tracks[0].end_frame == 376 * 588 && h.tracks[1].start_frame == 376 * 588, "long pregap");
    const std::string c3 = join(g_dir, "nohtoa.cue");
    cuefix::writeText(c3, "FILE \"image.wav\" WAVE\nTRACK 01 AUDIO\nINDEX 00 00:00:00\nINDEX 01 00:05:00\n"
                          "TRACK 02 AUDIO\nINDEX 01 00:08:00\n");
    const cue::Album n = cue::load(c3);
    CHECK(n.ok && n.tracks.size() == 2 && n.tracks[0].number == 1, "five seconds exactly is a pause, not a track");
    // A data track in front is not played and does not become hidden audio.
    const std::string c4 = join(g_dir, "mixed.cue");
    cuefix::writeText(c4, "FILE \"image.wav\" WAVE\nTRACK 01 MODE1/2352\nINDEX 01 00:00:00\n"
                          "TRACK 02 AUDIO\nINDEX 01 00:06:00\nTRACK 03 AUDIO\nINDEX 01 00:09:00\n");
    const cue::Album m = cue::load(c4);
    CHECK(m.ok && m.tracks.size() == 2 && m.tracks[0].number == 2 && m.tracks[0].start_frame == 450 * 588, "data track skipped");
    cue::VirtualTrack none;
    CHECK(!cue::resolve(cue::makePath(c4, 1), none), "the data track's number resolves to nothing, not to the next track");
    CHECK(cue::resolve(cue::makePath(c4, 3), none) && none.number == 3, "track 3 resolves to track 3");
    // Two files, and the second track's pregap at the head of ITS file: track 1 is
    // its whole file, whatever time the next track starts at in another one.
    cuefix::writeWav(join(g_dir, "p1.wav"), cuefix::counterPcm(44100), 44100);
    cuefix::writeWav(join(g_dir, "p2.wav"), cuefix::counterPcm(88200), 44100);
    const std::string c5 = join(g_dir, "gaps.cue");
    cuefix::writeText(c5, "FILE \"p1.wav\" WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n"
                          "FILE \"p2.wav\" WAVE\nTRACK 02 AUDIO\nINDEX 00 00:00:00\nINDEX 01 00:00:30\n");
    const cue::Album g = cue::load(c5);
    CHECK(g.ok && g.tracks.size() == 2 && g.tracks[0].end_frame == 0 && g.tracks[0].duration_sec == 1,
          "track 1 ends with its file, got end %llu", g.tracks.empty() ? 0ULL : (unsigned long long)g.tracks[0].end_frame);
    CHECK(g.tracks.size() == 2 && g.tracks[1].start_frame == 30 * 588 && g.tracks[1].source == join(g_dir, "p2.wav"), "track 2 starts after its pregap");
}

// ── A region ─────────────────────────────────────────────────────────────────
static void checkRegions(const std::string& cue_path, const char* label) {
    for (int i = 0; i < 4; ++i) {
        LocalFileSource s;
        const std::string vp = cue::makePath(cue_path, i + 1);
        CHECK(s.open(vp), "%s: open track %d", label, i + 1);
        if (!s.isRegion()) { CHECK(false, "%s: track %d is no region", label, i + 1); continue; }
        CHECK(s.info().path == vp, "%s: the path stays the virtual one", label);
        CHECK(!s.info().source_path.empty() && s.info().filePath() == s.info().source_path, "%s: source path", label);
        CHECK(s.info().track_num == i + 1 && s.info().album == "Counting Up", "%s: sheet fields", label);
        CHECK(s.positionSec() == 0.0, "%s: starts at 0, got %f", label, s.positionSec());
        const uint64_t stop = i < 3 ? S(i + 1) : kTotal;
        const std::vector<float> pcm = readAll(s, 1000);          // a chunk that divides nothing
        CHECK(pcm.size() / 2 == stop - S(i), "%s: track %d has %zu frames, wanted %llu", label, i + 1,
              pcm.size() / 2, (unsigned long long)(stop - S(i)));
        bool exact = pcm.size() / 2 == stop - S(i);
        for (uint64_t k = 0; exact && k < pcm.size() / 2; ++k)
            if (cuefix::frameIndex(&pcm[(size_t)k * 2]) != (uint32_t)(S(i) + k)) {
                exact = false;
                CHECK(false, "%s: track %d frame %llu is sample %u", label, i + 1, (unsigned long long)k,
                      cuefix::frameIndex(&pcm[(size_t)k * 2]));
            }
        CHECK(exact, "%s: track %d samples", label, i + 1);
        CHECK(s.info().duration_sec == (int)((stop - S(i)) / 44100), "%s: duration", label);
        const double want_pos = (double)(stop - S(i)) / 44100.0;
        CHECK(s.positionSec() > want_pos - 1e-9 && s.positionSec() < want_pos + 1e-9, "%s: position at the end", label);
        float one[2];
        CHECK(s.readFrames(one, 1) == 0, "%s: nothing after the end", label);
    }
    // Seeking is relative to the track and never leaves it.
    LocalFileSource s;
    CHECK(s.open(cue::makePath(cue_path, 2)), "open");
    float f[2];
    CHECK(s.seekTo(1.0) && s.readFrames(f, 1) == 1 && cuefix::frameIndex(f) == S(1) + 44100, "%s: seek 1 s lands on %u", label, cuefix::frameIndex(f));
    CHECK(s.positionSec() > 1.0 && s.positionSec() < 1.0001, "%s: position after a seek %f", label, s.positionSec());
    CHECK(s.seekTo(0.0) && s.readFrames(f, 1) == 1 && cuefix::frameIndex(f) == S(1), "%s: seek 0 is the first frame of the track", label);
    s.seekToFrame(0);
    CHECK(s.readFrames(f, 1) == 1 && cuefix::frameIndex(f) == S(1), "%s: raw seek 0", label);
    s.seekToFrame(100);
    CHECK(s.readFrames(f, 1) == 1 && cuefix::frameIndex(f) == S(1) + 100, "%s: raw seek 100", label);
    CHECK(s.seekTo(100000.0) && s.readFrames(f, 1) == 0, "%s: a seek past the end stops at the end", label);
    const double len = (double)(S(2) - S(1)) / 44100.0;
    CHECK(s.positionSec() > len - 1e-9 && s.positionSec() < len + 1e-9, "%s: position clamped", label);
    s.seekToFrame(1u << 30);
    CHECK(s.readFrames(f, 1) == 0, "%s: a raw seek past the end too", label);
    CHECK(s.positionSec() > len - 1e-9 && s.positionSec() < len + 1e-9, "%s: and its position is the end of the track, got %f", label, s.positionSec());
    // The last frame of the track, and only it.
    const double last = (double)(S(2) - S(1) - 1) / 44100.0;
    CHECK(s.seekTo(last + 0.000001), "seek");
    const uint32_t got = s.readFrames(f, 1);
    CHECK(got == 1 && cuefix::frameIndex(f) == S(2) - 1, "%s: last frame is %u", label, cuefix::frameIndex(f));
    CHECK(s.readFrames(f, 1) == 0, "%s: and nothing more", label);
}

// The way AudioManager plays an album: the next source is made while the
// current one plays, and when a read comes back short the rest of the buffer
// is taken from the next source.
static std::vector<float> playChain(const std::string& cue_path, const std::vector<int>& numbers,
                                    bool continuing, uint32_t buf_frames, int* opened_shared = nullptr) {
    std::vector<float> out, buf((size_t)buf_frames * 2);
    auto cur = std::make_unique<LocalFileSource>();
    if (!cur->open(cue::makePath(cue_path, numbers[0]))) return out;
    size_t next_i = 1;
    std::unique_ptr<LocalFileSource> next;
    auto arm = [&]() {
        if (next_i >= numbers.size()) return;
        next = std::make_unique<LocalFileSource>();
        const std::string vp = cue::makePath(cue_path, numbers[next_i]);
        const bool shared = continuing && next->openContinuing(*cur, vp);
        if (shared && opened_shared) ++*opened_shared;
        if (!shared && !next->open(vp)) next.reset();
    };
    arm();
    for (;;) {
        uint32_t got = cur->readFrames(buf.data(), buf_frames);
        if (got < buf_frames) {
            if (!next) { out.insert(out.end(), buf.begin(), buf.begin() + (size_t)got * 2); break; }
            const uint32_t more = next->readFrames(buf.data() + (size_t)got * 2, buf_frames - got);
            std::unique_ptr<LocalFileSource> retired = std::move(cur);
            cur = std::move(next);
            ++next_i;
            retired.reset();               // the track that ended is freed while its decoder plays on
            out.insert(out.end(), buf.begin(), buf.begin() + (size_t)(got + more) * 2);
            arm();
            continue;
        }
        out.insert(out.end(), buf.begin(), buf.end());
    }
    return out;
}

static void checkChain(const std::string& cue_path, const std::string& audio, const char* label, bool lossless_exact) {
    const std::vector<float> whole = decodeWhole(audio);
    CHECK(!whole.empty(), "%s: whole file decodes", label);
    int shared = 0;
    const std::vector<float> chain = playChain(cue_path, {1, 2, 3, 4}, true, 1024, &shared);
    CHECK(shared == 3, "%s: three boundaries on one decoder, got %d", label, shared);
    CHECK(chain.size() == whole.size(), "%s: chain has %zu frames, whole file %zu", label, chain.size() / 2, whole.size() / 2);
    CHECK(chain.size() == whole.size() && std::memcmp(chain.data(), whole.data(), whole.size() * sizeof(float)) == 0,
          "%s: the album on one decoder is the whole file, bit for bit", label);
    // Other buffer sizes move the boundary to other places in the buffer.
    for (uint32_t bf : { 441u, 4096u, 588u }) {
        const std::vector<float> c2 = playChain(cue_path, {1, 2, 3, 4}, true, bf);
        CHECK(c2.size() == whole.size() && std::memcmp(c2.data(), whole.data(), whole.size() * sizeof(float)) == 0,
              "%s: buffer of %u frames", label, bf);
    }
    // Each track on a decoder of its own (what a crossfade setup or a jump
    // uses): the same number of frames always, the same samples for lossless.
    const std::vector<float> own = playChain(cue_path, {1, 2, 3, 4}, false, 1024);
    CHECK(own.size() == whole.size(), "%s: own decoders give %zu frames, whole file %zu", label, own.size() / 2, whole.size() / 2);
    if (lossless_exact)
        CHECK(own.size() == whole.size() && std::memcmp(own.data(), whole.data(), whole.size() * sizeof(float)) == 0,
              "%s: own decoders, bit for bit", label);
}

static void test_continuation_rules() {
    const std::string cue_path = join(g_dir, "image.cue");
    LocalFileSource a, b;
    CHECK(a.open(cue::makePath(cue_path, 1)), "open");
    CHECK(!b.openContinuing(a, cue::makePath(cue_path, 3)), "track 3 does not follow track 1");
    CHECK(!b.openContinuing(a, cue::makePath(cue_path, 1)), "a track does not follow itself");
    CHECK(!b.openContinuing(a, join(g_dir, "image.wav")), "a plain file is no continuation");
    CHECK(!b.openContinuing(a, cue::makePath(join(g_dir, "inner.cue"), 2)), "the same times in another file");
    LocalFileSource plain;
    CHECK(plain.open(join(g_dir, "image.wav")) && !plain.isRegion(), "plain file");
    CHECK(!b.openContinuing(plain, cue::makePath(cue_path, 2)), "nothing continues a plain file");
    LocalFileSource last;
    CHECK(last.open(cue::makePath(cue_path, 4)), "open last");
    CHECK(!b.openContinuing(last, cue::makePath(cue_path, 1)), "nothing follows the last track");
    LocalFileSource closed;
    CHECK(!b.openContinuing(closed, cue::makePath(cue_path, 2)), "nothing continues a closed source");
    CHECK(b.openContinuing(a, cue::makePath(cue_path, 2)) && b.sharesDecoder() && b.isRegion(), "track 2 follows track 1");
    CHECK(b.info().title == "Two" && b.info().artist == "Guest" && b.info().track_num == 2 &&
          b.info().path == cue::makePath(cue_path, 2), "the continuation has its own fields");
    CHECK(b.positionSec() == 0.0, "and starts at 0");

    // If the first track did NOT play to its end, the continuation still
    // starts on its own first frame.
    float f[2];
    CHECK(a.seekTo(0.5), "seek");
    CHECK(b.readFrames(f, 1) == 1 && cuefix::frameIndex(f) == S(1), "aligned itself, got %u", cuefix::frameIndex(f));
    // A missing source can not be opened, and says so by returning false. Two
    // things each refuse it alone: the track is marked as not playable, and its
    // source path is empty, which no decoder opens. The second is checked here by
    // itself, because a fault in the first can not be seen while it holds.
    LocalFileSource nothing;
    CHECK(!nothing.open(""), "an empty path does not open");
    cue::VirtualTrack missing;
    CHECK(cue::resolve(cue::makePath(join(g_dir, "rip.cue"), 3), missing) && !missing.playable && missing.source.empty(),
          "a track without its audio resolves as not playable, with no source path");
    LocalFileSource gone;
    CHECK(!gone.open(cue::makePath(join(g_dir, "rip.cue"), 3)), "missing audio does not open");
    CHECK(!gone.open(cue::makePath(cue_path, 77)), "no such track does not open");
    // A plain file is untouched by all of this.
    LocalFileSource p2;
    CHECK(p2.open(join(g_dir, "image.wav")) && p2.info().source_path.empty() &&
          p2.info().filePath() == join(g_dir, "image.wav"), "plain file has no source path");
    const std::vector<float> w = readAll(p2, 4096);
    CHECK(w.size() / 2 == kTotal, "plain file length %zu", w.size() / 2);
    p2.seekToFrame(0);
    CHECK(p2.readFrames(f, 1) == 1 && cuefix::frameIndex(f) == 0, "plain raw seek");
    CHECK(p2.seekTo(2.0) && p2.readFrames(f, 1) == 1 && cuefix::frameIndex(f) == 88200, "plain seek");
}

static void test_embedded() {
    // A whole sheet as a tag. Its FILE line names a file that is not there:
    // the audio is the file that carries the tag.
    const std::string fl = join(g_dir, "embedded.flac");
    cuefix::writeFlac(fl, cuefix::counterPcm(kTotal), 44100);
    {
#ifdef _WIN32
        TagLib::FLAC::File f(utf8_to_wide(fl).c_str());
#else
        TagLib::FLAC::File f(fl.c_str());
#endif
        const std::string text = imageSheet("FILE \"CDImage.wav\" WAVE");
        f.xiphComment(true)->addField("CUESHEET", TagLib::String(text, TagLib::String::UTF8));
        f.xiphComment(true)->setAlbum("Tag Album");
        CHECK(f.save(), "tag saved");
    }
    const cue::Album a = cue::load(fl);
    CHECK(a.ok && a.origin == cue::Origin::EmbeddedText && a.tracks.size() == 4, "%s", a.error.c_str());
    CHECK(a.title == "Counting Up", "the sheet's title wins over the tag: %s", a.title.c_str());
    if (a.ok && a.tracks.size() == 4) {
        CHECK(a.tracks[2].source == fl && a.tracks[2].start_frame == S(2) && a.tracks[2].title == "Three", "embedded track");
        CHECK(a.tracks[2].path == cue::makePath(fl, 3), "embedded path");
    }
    checkRegions(fl, "embedded sheet");

    // FLAC's own block: boundaries, no names.
    const std::string nat = join(g_dir, "native.flac");
    const std::vector<uint64_t> offs = { S(0), S(1), S(2), S(3) };
    CHECK(cuefix::writeFlac(nat, cuefix::counterPcm(kTotal), 44100, &offs), "fixture with a CUESHEET block");
    const cue::Album n = cue::load(nat);
    CHECK(n.ok && n.origin == cue::Origin::FlacNative && n.tracks.size() == 4, "%s", n.error.c_str());
    if (n.ok && n.tracks.size() == 4) {
        for (int i = 0; i < 4; ++i) {
            CHECK(n.tracks[(size_t)i].start_frame == S(i) && n.tracks[(size_t)i].number == i + 1, "native track %d", i + 1);
            CHECK(n.tracks[(size_t)i].end_frame == (i < 3 ? S(i + 1) : 0), "native end %d", i + 1);
        }
        CHECK(n.tracks[1].title == "Track 02", "%s", n.tracks[1].title.c_str());
        LocalFileSource s;
        float f[2];
        CHECK(s.open(cue::makePath(nat, 3)) && s.readFrames(f, 1) == 1 && cuefix::frameIndex(f) == S(2), "native region");
    }
    // A FLAC without either is no album, and a tag that is no sheet is ignored.
    const std::string plain = join(g_dir, "plain.flac");
    cuefix::writeFlac(plain, cuefix::counterPcm(44100), 44100);
    CHECK(cue::load(plain).error == "no cue sheet in this file", "%s", cue::load(plain).error.c_str());
    {
#ifdef _WIN32
        TagLib::FLAC::File f(utf8_to_wide(plain).c_str());
#else
        TagLib::FLAC::File f(plain.c_str());
#endif
        f.xiphComment(true)->addField("CUESHEET", TagLib::String("this is no cue sheet", TagLib::String::UTF8));
        f.save();
    }
    cue::clearCache();
    const cue::Album bad = cue::load(plain);
    CHECK(!bad.ok && bad.tracks.empty(), "a tag that is no sheet gives no tracks");
    LocalFileSource whole;
    CHECK(whole.open(plain) && !whole.isRegion(), "and the file still plays as a file");
}

static void test_other_rates_and_codecs() {
    // 48 kHz source: boundaries are in output frames, so every count is exact,
    // and on one decoder the resampler runs through the boundary untouched.
    const uint64_t n48 = 48000 * 12 + 777;
    const std::string hi = join(g_dir, "hi.wav"), hic = join(g_dir, "hi.cue");
    cuefix::writeWav(hi, cuefix::tonePcm(n48, 48000), 48000);
    cuefix::writeText(hic, imageSheet("FILE \"hi.wav\" WAVE"));
    checkChain(hic, hi, "48 kHz WAV", false);
    for (int i = 0; i < 3; ++i) {
        LocalFileSource s;
        CHECK(s.open(cue::makePath(hic, i + 1)), "open");
        const std::vector<float> pcm = readAll(s, 777);
        CHECK(pcm.size() / 2 == S(i + 1) - S(i), "48 kHz track %d has %zu frames", i + 1, pcm.size() / 2);
    }
    // MP3: nothing is sample exact against the source, but the regions still
    // count exactly and one decoder still gives the whole file's own decode.
    const std::string mp = join(g_dir, "lossy.mp3"), mpc = join(g_dir, "lossy.cue");
    CHECK(cuefix::writeMp3(mp, cuefix::tonePcm(kTotal, 44100), 44100), "mp3 written");
    cuefix::writeText(mpc, imageSheet("FILE \"lossy.mp3\" MP3"));
    checkChain(mpc, mp, "MP3", false);
    for (int i = 0; i < 3; ++i) {
        LocalFileSource s;
        CHECK(s.open(cue::makePath(mpc, i + 1)), "open");
        const std::vector<float> pcm = readAll(s, 1000);
        CHECK(pcm.size() / 2 == S(i + 1) - S(i), "MP3 track %d has %zu frames", i + 1, pcm.size() / 2);
    }
}

int main() {
    g_dir = cuefix::makeWorkDir("cue_playback_test");
    const std::string jp = "\xe6\x9d\xb1\xe4\xba\xac album";
    CHECK(cuefix::writeWav(join(g_dir, "image.wav"), cuefix::counterPcm(kTotal), 44100), "fixture");
    CHECK(cuefix::writeFlac(join(g_dir, jp + ".flac"), cuefix::counterPcm(kTotal), 44100), "fixture");

    test_resolver();
    test_resolver_sources();
    test_resolver_layouts();
    cuefix::writeText(join(g_dir, "image.cue"), imageSheet("FILE \"image.wav\" WAVE"));
    checkRegions(join(g_dir, "image.cue"), "WAV");
    checkRegions(join(g_dir, jp + ".cue"), "FLAC");
    checkChain(join(g_dir, "image.cue"), join(g_dir, "image.wav"), "WAV", true);
    checkChain(join(g_dir, jp + ".cue"), join(g_dir, jp + ".flac"), "FLAC", true);
    test_continuation_rules();
    test_embedded();
    test_other_rates_and_codecs();

    cue::clearCache();
    cuefix::removeWorkDir(g_dir);
    if (g_fail == 0)
        std::printf("cue_playback_test: ALL PASS (%d checks)\n", g_checks);
    else
        std::printf("cue_playback_test: %d FAILURE(S) of %d checks\n", g_fail, g_checks);
    return g_fail != 0 ? 1 : 0;
}
