// cue_export_test - a cue track written out as a file of its own.
//
// The SHIPPING converter (ConvertJob::convertOne) takes a virtual track as its
// source. The file it writes must hold exactly the samples the track plays, be
// named after the track, carry the sheet's words as tags, and must not carry
// what describes the whole album file (the embedded sheet itself). Generated
// audio whose samples are a counter makes "exactly" a comparison of numbers.
//
// Device-free, both systems, in a folder of its own.

#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

#include "ConvertJob.h"
#include "CueResolve.h"
#include "LocalFileSource.h"
#include "cue_fixture.h"

#include <taglib/fileref.h>
#include <taglib/flacfile.h>
#include <taglib/tpropertymap.h>
#include <taglib/xiphcomment.h>

#include <cstdio>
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

static const uint64_t kT[3]  = { 0, 150, 412 };     // cue frames
static const uint64_t kTotal = 300000;
static uint64_t S(int i) { return kT[i] * 588; }

static const std::string kSheet =
    "REM DATE 1999\r\nREM GENRE \"Test\"\r\nPERFORMER \"The Counters\"\r\nTITLE \"Counting: Up?\"\r\n"
    "FILE \"image.flac\" WAVE\r\n"
    "  TRACK 01 AUDIO\r\n    TITLE \"One\"\r\n    INDEX 01 " + cuefix::msf(kT[0]) + "\r\n"
    "  TRACK 02 AUDIO\r\n    TITLE \"Two / Deux: \"B\"\"\r\n    PERFORMER \"Guest\"\r\n    ISRC USABC9900002\r\n    INDEX 01 " + cuefix::msf(kT[1]) + "\r\n"
    "  TRACK 03 AUDIO\r\n    TITLE \"Three\"\r\n    INDEX 01 " + cuefix::msf(kT[2]) + "\r\n";

static std::string prop(const std::string& file, const char* key) {
#ifdef _WIN32
    TagLib::FileRef f(utf8_to_wide(file).c_str(), false);
#else
    TagLib::FileRef f(file.c_str(), false);
#endif
    if (f.isNull() || !f.file()) return "<unreadable>";
    const TagLib::PropertyMap p = f.file()->properties();
    const auto it = p.find(key);
    return (it == p.end() || it->second.isEmpty()) ? std::string() : it->second.front().to8Bit(true);
}

static std::vector<float> decode(const std::string& path) {
    std::vector<float> out, buf(4096 * 2);
    LocalFileSource s;
    if (!s.open(path)) return out;
    for (;;) {
        const uint32_t got = s.readFrames(buf.data(), 4096);
        out.insert(out.end(), buf.begin(), buf.begin() + (size_t)got * 2);
        if (got < 4096) break;
    }
    return out;
}

int main() {
    const std::string dir = cuefix::makeWorkDir("cue_export_test");
    const std::string img = join(dir, "image.flac"), sheet = join(dir, "image.cue");
    CHECK(cuefix::writeFlac(img, cuefix::counterPcm(kTotal), 44100), "fixture");
    {   // the album file carries its own sheet and an album-wide gain, as real ones do
#ifdef _WIN32
        TagLib::FLAC::File f(utf8_to_wide(img).c_str());
#else
        TagLib::FLAC::File f(img.c_str());
#endif
        f.xiphComment(true)->addField("CUESHEET", TagLib::String(kSheet, TagLib::String::UTF8));
        f.xiphComment(true)->addField("REPLAYGAIN_TRACK_GAIN", "-7.00 dB");
        f.xiphComment(true)->addField("REPLAYGAIN_ALBUM_GAIN", "-7.00 dB");
        f.xiphComment(true)->addField("DISCNUMBER", "2");
        f.xiphComment(true)->setArtist("Tagged Artist");
        CHECK(f.save(), "tags");
    }
    cuefix::writeText(sheet, kSheet);
    RipOptions opt;

    for (int i = 0; i < 3; ++i) {
        const std::string vp = cue::makePath(sheet, i + 1);
        CHECK(convertSupportedInput(vp), "track %d is a convert source", i + 1);
        for (RipFormat fmt : { RipFormat::Flac, RipFormat::Wav }) {
            const std::string dst = convertDstPath(vp, fmt);
            CHECK(!dst.empty() && cuefix::fromFs(cuefix::toFs(dst).parent_path()) == dir, "written beside the sheet: %s", dst.c_str());
            CHECK(ConvertJob::convertOne(vp, dst, fmt, opt) == ConvertJob::Result::Converted, "track %d converts", i + 1);
            const std::vector<float> pcm = decode(dst);
            const uint64_t stop = i < 2 ? S(i + 1) : kTotal;
            CHECK(pcm.size() / 2 == stop - S(i), "track %d: %zu frames, wanted %llu", i + 1, pcm.size() / 2,
                  (unsigned long long)(stop - S(i)));
            bool exact = pcm.size() / 2 == stop - S(i);
            for (uint64_t k = 0; exact && k < pcm.size() / 2; ++k)
                if (cuefix::frameIndex(&pcm[(size_t)k * 2]) != (uint32_t)(S(i) + k)) exact = false;
            CHECK(exact, "track %d: every sample is the album's own", i + 1);
            CHECK(ConvertJob::convertOne(vp, dst, fmt, opt) == ConvertJob::Result::SkippedExists, "a second run writes over nothing");
        }
    }
    // Names: the number and the title, with what a file name can not hold replaced.
    const std::string two = convertDstPath(cue::makePath(sheet, 2), RipFormat::Flac);
    CHECK(cuefix::fromFs(cuefix::toFs(two).filename()) == "02 - Two _ Deux_ _B_.flac", "%s",
          cuefix::fromFs(cuefix::toFs(two).filename()).c_str());
    // Tags: the sheet's words, the album file's other tags, nothing that is about the whole file.
    CHECK(prop(two, "TITLE") == "Two / Deux: \"B\"", "%s", prop(two, "TITLE").c_str());
    CHECK(prop(two, "ARTIST") == "Guest", "%s", prop(two, "ARTIST").c_str());
    CHECK(prop(two, "ALBUMARTIST") == "The Counters", "%s", prop(two, "ALBUMARTIST").c_str());
    CHECK(prop(two, "ALBUM") == "Counting: Up?", "%s", prop(two, "ALBUM").c_str());
    CHECK(prop(two, "TRACKNUMBER") == "2/3", "%s", prop(two, "TRACKNUMBER").c_str());
    CHECK(prop(two, "DATE") == "1999" && prop(two, "GENRE") == "Test", "date and genre");
    CHECK(prop(two, "ISRC") == "USABC9900002", "%s", prop(two, "ISRC").c_str());
    CHECK(prop(two, "DISCNUMBER") == "2", "the album file's disc number is kept");
    CHECK(prop(two, "REPLAYGAIN_ALBUM_GAIN") == "-7.00 dB", "and its album gain");
    CHECK(prop(two, "CUESHEET").empty(), "the embedded sheet is not copied into a track");
    CHECK(prop(two, "REPLAYGAIN_TRACK_GAIN").empty(), "nor the gain of the whole file");
    const std::string one = convertDstPath(cue::makePath(sheet, 1), RipFormat::Flac);
    CHECK(prop(one, "ARTIST") == "The Counters", "the album's performer where the track names none");
    // The exported file is an ordinary file: no sheet in it, plays whole.
    CHECK(!cue::load(two).ok, "an exported track is no album");

    // What can not be exported says so and writes nothing.
    const std::string none = cue::makePath(sheet, 9);
    CHECK(!convertSupportedInput(none) && convertDstPath(none, RipFormat::Flac).empty(), "no such track");
    CHECK(ConvertJob::convertOne(none, join(dir, "x.flac"), RipFormat::Flac, opt) == ConvertJob::Result::Error, "error");
    CHECK(!std::filesystem::exists(cuefix::toFs(join(dir, "x.flac"))), "nothing written");
    cuefix::writeText(join(dir, "gone.cue"), "FILE \"gone.wav\" WAVE\nTRACK 01 AUDIO\nTITLE \"G\"\nINDEX 01 00:00:00\n");
    CHECK(!convertSupportedInput(cue::makePath(join(dir, "gone.cue"), 1)), "missing audio is no source");
    // The album file is never the target: a track named like it is skipped.
    cuefix::writeText(join(dir, "same.cue"), "FILE \"image.flac\" WAVE\nTRACK 01 AUDIO\nTITLE \"x\"\nINDEX 01 00:00:00\n");
    CHECK(ConvertJob::convertOne(cue::makePath(join(dir, "same.cue"), 1), img, RipFormat::Flac, opt) == ConvertJob::Result::SkippedExists,
          "the album file is not written over");
    CHECK(decode(img).size() / 2 == kTotal, "and is still whole");
    // A plain file converts as before.
    CHECK(convertDstPath(img, RipFormat::Wav) == join(dir, "image.wav"), "plain target name");

    cue::clearCache();
    cuefix::removeWorkDir(dir);
    if (g_fail == 0)
        std::printf("cue_export_test: ALL PASS (%d checks)\n", g_checks);
    else
        std::printf("cue_export_test: %d FAILURE(S) of %d checks\n", g_fail, g_checks);
    return g_fail != 0 ? 1 : 0;
}
