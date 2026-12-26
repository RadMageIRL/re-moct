// cue_sheet_test - include/CueSheet.h and include/CuePath.h in isolation.
//
// The parser is the trust boundary for a text file of unknown origin, so it is
// proven here with nothing but strings, before any file or audio code sees its
// output: every command the parser knows, the three line endings, the layouts
// real rippers write (one image, one file per track, hidden audio before track
// 1 in a file of its own), every encoding it recognises, and the hostile end:
// binary noise, oversized input, missing pieces, numbers that overflow.
//
// Pure, device-free, both systems. The legacy encodings go through the
// system's conversion tables; a table the system does not have is reported as
// a skip, never as a pass.

#include "CuePath.h"
#include "CueSheet.h"

#include <cstdio>
#include <string>

static int g_fail = 0;
static int g_checks = 0;
static int g_skips = 0;
#define CHECK(cond, ...) do {                                                 \
    ++g_checks;                                                               \
    if (!(cond)) {                                                            \
        ++g_fail;                                                             \
        std::printf("FAIL %s:%d  %s\n  ", __FILE__, __LINE__, #cond);         \
        std::printf(__VA_ARGS__);                                             \
        std::printf("\n");                                                    \
    }                                                                         \
} while (0)

using cue::Sheet;

static const char kImage[] =
    "REM GENRE \"Progressive Rock\"\r\n"
    "REM DATE 1973\r\n"
    "REM DISCID 9C0A2B0A\r\n"
    "REM COMMENT \"ExactAudioCopy v1.6\"\r\n"
    "CATALOG 0724382975229\r\n"
    "PERFORMER \"Test Band\"\r\n"
    "TITLE \"The Test Album\"\r\n"
    "FILE \"Test Band - The Test Album.flac\" WAVE\r\n"
    "  TRACK 01 AUDIO\r\n"
    "    TITLE \"Opening\"\r\n"
    "    PERFORMER \"Test Band\"\r\n"
    "    ISRC GBAYE7300001\r\n"
    "    INDEX 01 00:00:00\r\n"
    "  TRACK 02 AUDIO\r\n"
    "    TITLE \"Second \"Quoted\" Song\"\r\n"
    "    FLAGS DCP\r\n"
    "    INDEX 00 03:58:40\r\n"
    "    INDEX 01 04:00:00\r\n"
    "  TRACK 03 AUDIO\r\n"
    "    TITLE Unquoted Title\r\n"
    "    PERFORMER \"Guest\"\r\n"
    "    PREGAP 00:02:00\r\n"
    "    INDEX 01 07:30:74\r\n"
    "    INDEX 02 08:00:00\r\n"
    "    POSTGAP 00:01:00\r\n"
    "    REM REPLAYGAIN_TRACK_GAIN -6.50 dB\r\n";

static void test_single_image() {
    const Sheet s = cue::parse(kImage);
    CHECK(s.ok, "error: %s", s.error.c_str());
    CHECK(s.encoding == cue::Encoding::Utf8, "encoding %s", cue::encodingName(s.encoding));
    CHECK(s.title == "The Test Album", "%s", s.title.c_str());
    CHECK(s.performer == "Test Band", "%s", s.performer.c_str());
    CHECK(s.genre == "Progressive Rock", "%s", s.genre.c_str());
    CHECK(s.date == "1973" && s.year == 1973, "%s %d", s.date.c_str(), s.year);
    CHECK(s.discid == "9C0A2B0A", "%s", s.discid.c_str());
    CHECK(s.catalog == "0724382975229", "%s", s.catalog.c_str());
    CHECK(s.files.size() == 1, "%zu", s.files.size());
    CHECK(s.files[0].name == "Test Band - The Test Album.flac", "%s", s.files[0].name.c_str());
    CHECK(s.files[0].type == "WAVE", "%s", s.files[0].type.c_str());
    CHECK(s.tracks.size() == 3, "%zu", s.tracks.size());
    if (s.tracks.size() != 3) return;
    const cue::Track& a = s.tracks[0];
    const cue::Track& b = s.tracks[1];
    const cue::Track& c = s.tracks[2];
    CHECK(a.number == 1 && a.audio && a.index01 == 0 && a.file01 == 0, "track 1");
    CHECK(a.index00 == -1, "track 1 has no INDEX 00");
    CHECK(a.isrc == "GBAYE7300001", "%s", a.isrc.c_str());
    CHECK(b.title == "Second \"Quoted\" Song", "%s", b.title.c_str());
    CHECK(b.flags == "DCP", "%s", b.flags.c_str());
    CHECK(b.index00 == (3 * 60 + 58) * 75 + 40, "%lld", (long long)b.index00);
    CHECK(b.index01 == 4 * 60 * 75, "%lld", (long long)b.index01);
    CHECK(c.title == "Unquoted Title", "%s", c.title.c_str());
    CHECK(c.performer == "Guest", "%s", c.performer.c_str());
    CHECK(c.index01 == (7 * 60 + 30) * 75 + 74, "%lld", (long long)c.index01);
    CHECK(c.pregap == 150 && c.postgap == 75, "%lld %lld", (long long)c.pregap, (long long)c.postgap);
    CHECK(c.has_gain && c.gain_db < -6.49f && c.gain_db > -6.51f, "%f", c.gain_db);
    CHECK(!a.has_gain, "no gain on track 1");
    CHECK(s.warnings.empty(), "%zu warnings, first: %s", s.warnings.size(),
          s.warnings.empty() ? "" : s.warnings[0].c_str());
}

static void test_line_endings() {
    std::string lf(kImage), cr(kImage);
    for (std::size_t p; (p = lf.find("\r\n")) != std::string::npos; ) lf.erase(p, 1);
    for (std::size_t p; (p = cr.find("\r\n")) != std::string::npos; ) cr.erase(p + 1, 1);
    const Sheet a = cue::parse(lf), b = cue::parse(cr);
    CHECK(a.ok && a.tracks.size() == 3 && a.title == "The Test Album", "LF");
    CHECK(b.ok && b.tracks.size() == 3 && b.title == "The Test Album", "CR");
    CHECK(a.tracks.size() == 3 && a.tracks[2].index01 == (7 * 60 + 30) * 75 + 74, "LF last index");
    CHECK(b.tracks.size() == 3 && b.tracks[2].index01 == (7 * 60 + 30) * 75 + 74, "CR last index");
    // No newline at the end, tabs for indentation, lower case commands.
    const Sheet c = cue::parse("file \"a.wav\" wave\n\ttrack 01 audio\n\t\tindex 01 00:00:00");
    CHECK(c.ok && c.tracks.size() == 1 && c.files.size() == 1 && c.files[0].type == "WAVE", "lower case");
}

// What RE-MOCT's own ripper writes: one FILE per track, and with hidden audio
// before track 1, a TRACK 01 that spans two FILE lines.
static void test_file_per_track_and_hidden() {
    const char* txt =
        "PERFORMER \"Artist\"\r\nTITLE \"Album\"\r\nREM DATE 1995\r\n"
        "FILE \"00 - Hidden Track.flac\" WAVE\r\n"
        "  TRACK 01 AUDIO\r\n    TITLE \"One\"\r\n    PERFORMER \"Artist\"\r\n"
        "    REM ACCURATERIP [a377572a] CONFIDENCE 200\r\n"
        "    INDEX 00 00:00:00\r\n"
        "FILE \"01 - One.flac\" WAVE\r\n"
        "    INDEX 01 00:00:00\r\n"
        "FILE \"02 - Two.flac\" WAVE\r\n"
        "  TRACK 02 AUDIO\r\n    TITLE \"Two\"\r\n    INDEX 01 00:00:00\r\n";
    const Sheet s = cue::parse(txt);
    CHECK(s.ok && s.files.size() == 3 && s.tracks.size() == 2, "%zu files %zu tracks",
          s.files.size(), s.tracks.size());
    if (s.tracks.size() != 2) return;
    CHECK(s.tracks[0].file00 == 0 && s.tracks[0].index00 == 0, "INDEX 00 in the hidden file");
    CHECK(s.tracks[0].file01 == 1 && s.tracks[0].index01 == 0, "INDEX 01 in the track file");
    CHECK(s.tracks[1].file01 == 2, "track 2 file");
    CHECK(s.warnings.empty(), "no warnings, got %zu", s.warnings.size());
}

static void test_file_forms() {
    const Sheet a = cue::parse("FILE album.wav WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n");
    CHECK(a.ok && a.files[0].name == "album.wav" && a.files[0].type == "WAVE", "%s", a.files[0].name.c_str());
    const Sheet b = cue::parse("FILE my album.mp3 MP3\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n");
    CHECK(b.ok && b.files[0].name == "my album.mp3" && b.files[0].type == "MP3", "%s", b.files[0].name.c_str());
    const Sheet c = cue::parse("FILE \"name with \"quotes\".flac\" WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n");
    CHECK(c.ok && c.files[0].name == "name with \"quotes\".flac", "%s", c.files[0].name.c_str());
    const Sheet d = cue::parse("FILE \"no closing quote.wav\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n");
    CHECK(d.ok && d.files[0].name == "no closing quote.wav", "%s", d.files[0].name.c_str());
    const Sheet e = cue::parse("FILE \"\" WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n");
    CHECK(e.ok && e.files.empty() && e.tracks[0].file01 == -1, "empty name gives no file");
    // A data track is kept and never counted as playable.
    const Sheet f = cue::parse("FILE \"d.bin\" BINARY\nTRACK 01 MODE1/2352\nINDEX 01 00:00:00\n"
                               "TRACK 02 AUDIO\nINDEX 01 10:00:00\n");
    CHECK(f.ok && f.tracks.size() == 2 && !f.tracks[0].audio && f.tracks[1].audio, "data then audio");
    const Sheet g = cue::parse("FILE \"d.bin\" BINARY\nTRACK 01 MODE1/2352\nINDEX 01 00:00:00\n");
    CHECK(!g.ok && g.error == "no audio tracks in the cue sheet", "%s", g.error.c_str());
}

static void test_times() {
    int64_t f = -1;
    CHECK(cue::detail::parseTime("00:00:00", f) && f == 0, "zero");
    CHECK(cue::detail::parseTime("00:00:74", f) && f == 74, "74");
    CHECK(cue::detail::parseTime("00:59:74", f) && f == 59 * 75 + 74, "59:74");
    CHECK(cue::detail::parseTime("01:00:00", f) && f == 4500, "one minute");
    CHECK(cue::detail::parseTime("99:59:74", f) && f == (99 * 60 + 59) * 75 + 74, "CD limit");
    CHECK(cue::detail::parseTime("123:04:05", f) && f == (123 * 60 + 4) * 75 + 5, "three digit minutes");
    CHECK(cue::detail::parseTime(" 2:3:4 ", f) && f == (2 * 60 + 3) * 75 + 4, "short fields");
    CHECK(cue::detail::parseTime("05:10", f) && f == (5 * 60 + 10) * 75, "mm:ss");
    f = 777;
    CHECK(!cue::detail::parseTime("00:00:75", f) && f == 777, "frame 75");
    CHECK(!cue::detail::parseTime("00:60:00", f), "second 60");
    CHECK(!cue::detail::parseTime("", f), "empty");
    CHECK(!cue::detail::parseTime("12", f), "one field");
    CHECK(!cue::detail::parseTime("00:00:00:00", f), "four fields");
    CHECK(!cue::detail::parseTime("00:-1:00", f), "negative");
    CHECK(!cue::detail::parseTime("aa:bb:cc", f), "letters");
    CHECK(!cue::detail::parseTime("00:00:1x", f), "trailing letter");
    CHECK(!cue::detail::parseTime("99999999:00:00", f), "eight digit minutes");
    CHECK(!cue::detail::parseTime("100001:00:00", f), "over the minute cap");
    CHECK(cue::detail::parseTime("100000:00:00", f) && f == 100000LL * 60 * 75, "at the minute cap");
    // The exact conversion the playback side relies on.
    CHECK(cue::kOutputFramesPerCueFrame * cue::kCueFramesPerSecond == cue::kOutputRate, "588 * 75");
    CHECK(cue::detail::yearOf("1973") == 1973, "year");
    CHECK(cue::detail::yearOf("1973-03-01") == 1973, "iso date");
    CHECK(cue::detail::yearOf("01/03/1973") == 1973, "date with slashes");
    CHECK(cue::detail::yearOf("73") == 0 && cue::detail::yearOf("") == 0, "no year");
    CHECK(cue::detail::yearOf("19731") == 0, "five digits are no year");
}

static void test_malformed() {
    CHECK(!cue::parse("").ok, "empty");
    CHECK(cue::parse("").error == "no tracks in the cue sheet", "%s", cue::parse("").error.c_str());
    CHECK(!cue::parse("this is not a cue sheet\nat all\n").ok, "prose");
    CHECK(cue::parse("this is not a cue sheet\nat all\n").skipped_lines == 2, "skipped count");
    // Binary noise, NUL bytes included.
    std::string noise;
    unsigned x = 12345;
    for (int i = 0; i < 20000; ++i) { x = x * 1103515245u + 12345u; noise += static_cast<char>(x >> 16); }
    const Sheet n = cue::parse(noise);
    CHECK(!n.ok, "noise is not a sheet");
    CHECK(n.warnings.size() <= cue::kMaxWarnings, "warnings are capped: %zu", n.warnings.size());
    // Too large: refused before any work.
    const Sheet big = cue::parse(std::string(cue::kMaxSheetBytes + 1, 'A'));
    CHECK(!big.ok && big.error == "cue sheet is too large", "%s", big.error.c_str());
    // One very long line is cut, the rest is still read.
    std::string longline = "TITLE \"" + std::string(20000, 'x') + "\"\nFILE \"a.wav\" WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n";
    const Sheet l = cue::parse(longline);
    CHECK(l.ok && l.title.size() <= cue::kMaxFieldBytes, "title %zu bytes", l.title.size());
    auto warned = [](const Sheet& sh, const char* what) {
        for (const std::string& w : sh.warnings) if (w.find(what) != std::string::npos) return true;
        return false;
    };
    CHECK(warned(l, "longer than 4096"), "the cut of the line is reported");
    // What lies beyond the cut is not read: a mark at the far end of an over-long
    // line does not become a boundary, the next proper line does.
    const Sheet beyond = cue::parse("FILE \"a.wav\" WAVE\nTRACK 01 AUDIO\n" + std::string(4090, ' ') +
                                 "INDEX 01 00:05:00\nINDEX 01 00:07:00\n");
    CHECK(beyond.ok && beyond.tracks.size() == 1 && beyond.tracks[0].index01 == 525, "index01 %lld",
          beyond.ok ? (long long)beyond.tracks[0].index01 : -1LL);
    // Track without INDEX is left out; a track with only INDEX 00 starts there.
    const Sheet m = cue::parse("FILE \"a.wav\" WAVE\nTRACK 01 AUDIO\nTRACK 02 AUDIO\nINDEX 00 01:00:00\n"
                               "TRACK 03 AUDIO\nINDEX 01 02:00:00\n");
    CHECK(m.ok && m.tracks.size() == 2, "%zu tracks", m.tracks.size());
    CHECK(m.tracks.size() == 2 && m.tracks[0].number == 2 && m.tracks[0].index01 == 4500 &&
          m.tracks[0].index00 == -1, "INDEX 00 promoted");
    CHECK(m.warnings.size() == 2, "%zu warnings", m.warnings.size());
    // The same number twice: the first one counts.
    const Sheet d = cue::parse("FILE \"a.wav\" WAVE\nTRACK 01 AUDIO\nTITLE \"first\"\nINDEX 01 00:00:00\n"
                               "TRACK 01 AUDIO\nTITLE \"second\"\nINDEX 01 01:00:00\n");
    CHECK(d.ok && d.tracks.size() == 1 && d.tracks[0].title == "first", "duplicate number");
    // Bad numbers and bad times never become a track boundary.
    const Sheet b = cue::parse("FILE \"a.wav\" WAVE\nTRACK xx AUDIO\nINDEX 01 00:00:00\n"
                               "TRACK 1000 AUDIO\nINDEX 01 00:00:00\n"
                               "TRACK 02 AUDIO\nINDEX 01 00:00:99\nINDEX 01 00:05:00\n");
    CHECK(b.ok && b.tracks.size() == 1 && b.tracks[0].number == 2 && b.tracks[0].index01 == 375,
          "%zu tracks", b.tracks.size());
    // INDEX 01 twice: the first one is the start, as for every repeated mark.
    const Sheet tw = cue::parse("FILE \"a.wav\" WAVE\nTRACK 01 AUDIO\nINDEX 00 00:00:10\nINDEX 00 00:00:20\n"
                                "INDEX 01 00:01:00\nINDEX 01 00:02:00\n");
    CHECK(tw.ok && tw.tracks.size() == 1 && tw.tracks[0].index01 == 75 && tw.tracks[0].index00 == 10,
          "index01 %lld index00 %lld", tw.ok ? (long long)tw.tracks[0].index01 : -1LL, tw.ok ? (long long)tw.tracks[0].index00 : -1LL);
    // INDEX before any TRACK is ignored.
    const Sheet i0 = cue::parse("FILE \"a.wav\" WAVE\nINDEX 01 00:00:00\n");
    CHECK(!i0.ok && i0.tracks.empty(), "INDEX without TRACK");
    // More tracks than the cap: the first 999 are kept, the sheet still loads.
    std::string many = "FILE \"a.wav\" WAVE\n";
    for (int i = 1; i <= 999; ++i)
        many += "TRACK " + std::to_string(i) + " AUDIO\nINDEX 01 " + std::to_string(i) + ":00:00\n";
    many += "TRACK 999 AUDIO\nINDEX 01 00:00:00\nTRACK 5 AUDIO\nINDEX 01 00:00:00\n";
    const Sheet mm = cue::parse(many);
    CHECK(mm.ok && mm.tracks.size() == 999, "%zu tracks", mm.tracks.size());
    CHECK(warned(mm, "more than 999 tracks"), "tracks beyond the cap are refused while reading, not only as duplicates");
    // A NUL inside a line ends that line only.
    std::string nul = "FILE \"a.wav\" WAVE\nTRACK 01 AUDIO\nTITLE \"abc";
    nul += '\0';
    nul += "def\"\nINDEX 01 00:00:00\n";
    const Sheet z = cue::parse(nul);
    CHECK(z.ok && z.tracks.size() == 1 && z.tracks[0].title == "abc", "%s", z.ok ? z.tracks[0].title.c_str() : "?");
    // Control characters never reach a stored field.
    const Sheet cc = cue::parse("FILE \"a.wav\" WAVE\nTRACK 01 AUDIO\nTITLE \"a\x01\x1b[31mb\x7f\"\nINDEX 01 00:00:00\n");
    CHECK(cc.ok && cc.tracks[0].title == "a  [31mb", "%s", cc.tracks[0].title.c_str());
}

static void test_unicode() {
    // UTF-8 with and without the mark.
    const std::string body =
        "PERFORMER \"\xe5\xae\x87\xe5\xa4\x9a\xe7\x94\xb0\"\nTITLE \"\xe6\x9d\xb1\xe4\xba\xac\"\n"
        "FILE \"\xe6\x9d\xb1\xe4\xba\xac.flac\" WAVE\nTRACK 01 AUDIO\nTITLE \"\xe3\x81\x95\xe3\x81\x8f\xe3\x82\x89 \xf0\x9f\x8e\xb5\"\nINDEX 01 00:00:00\n";
    const Sheet a = cue::parse(body);
    CHECK(a.ok && a.encoding == cue::Encoding::Utf8, "plain UTF-8");
    CHECK(a.title == "\xe6\x9d\xb1\xe4\xba\xac" && a.files[0].name == "\xe6\x9d\xb1\xe4\xba\xac.flac", "names");
    CHECK(a.tracks[0].title == "\xe3\x81\x95\xe3\x81\x8f\xe3\x82\x89 \xf0\x9f\x8e\xb5", "four byte sequence kept");
    const Sheet b = cue::parse("\xef\xbb\xbf" + body);
    CHECK(b.ok && b.title == a.title && b.performer == a.performer, "UTF-8 with a mark");
    // The same text as UTF-16, both byte orders, with and without the mark.
    std::u16string w;
    for (uint32_t cp : cue::detail::codepoints(body)) {
        if (cp >= 0x10000) {
            cp -= 0x10000;
            w += static_cast<char16_t>(0xD800 + (cp >> 10));
            w += static_cast<char16_t>(0xDC00 + (cp & 0x3FF));
        } else w += static_cast<char16_t>(cp);
    }
    std::string le, be;
    for (char16_t u : w) {
        le += static_cast<char>(u & 0xFF); le += static_cast<char>(u >> 8);
        be += static_cast<char>(u >> 8);   be += static_cast<char>(u & 0xFF);
    }
    const Sheet c = cue::parse("\xff\xfe" + le);
    const Sheet d = cue::parse("\xfe\xff" + be);
    const Sheet e = cue::parse(le);
    const Sheet f = cue::parse(be);
    CHECK(c.ok && c.encoding == cue::Encoding::Utf16LE && c.tracks[0].title == a.tracks[0].title, "UTF-16LE mark");
    CHECK(d.ok && d.encoding == cue::Encoding::Utf16BE && d.tracks[0].title == a.tracks[0].title, "UTF-16BE mark");
    CHECK(e.ok && e.encoding == cue::Encoding::Utf16LE && e.title == a.title, "UTF-16LE bare");
    CHECK(f.ok && f.encoding == cue::Encoding::Utf16BE && f.title == a.title, "UTF-16BE bare");
    // Invalid UTF-8 is never passed through.
    CHECK(!cue::detail::validUtf8("\xc0\xaf"), "overlong");
    CHECK(!cue::detail::validUtf8("\xed\xa0\x80"), "surrogate");
    CHECK(!cue::detail::validUtf8("\xf4\x90\x80\x80"), "above U+10FFFF");
    CHECK(!cue::detail::validUtf8("\xe3\x81"), "cut sequence");
    CHECK(cue::detail::validUtf8("\xf0\x9f\x8e\xb5"), "four bytes");
}

struct Vec { const char* bytes; const char* utf8; };

static void legacy(cue::Encoding enc, const char* label, const Vec* v, int n) {
    std::string probe;
    if (enc != cue::Encoding::Windows1252 && !cue::detail::decodeSystem(enc, v[0].bytes, probe)) {
        ++g_skips;
        std::printf("SKIP %s: the system has no table for it\n", label);
        return;
    }
    // A whole sheet in that encoding: album title, performer and track titles.
    std::string sheet = std::string("PERFORMER \"") + v[0].bytes + "\"\r\nTITLE \"" + v[1].bytes + "\"\r\n"
                        "FILE \"album.flac\" WAVE\r\n";
    for (int i = 0; i < n; ++i) {
        sheet += "  TRACK 0" + std::to_string(i + 1) + " AUDIO\r\n    TITLE \"" + v[i].bytes + "\"\r\n"
                 "    INDEX 01 0" + std::to_string(i) + ":00:00\r\n";
    }
    const Sheet s = cue::parse(sheet);
    CHECK(s.ok, "%s: %s", label, s.error.c_str());
    CHECK(s.encoding == enc, "%s detected as %s", label, cue::encodingName(s.encoding));
    CHECK(s.performer == v[0].utf8, "%s performer", label);
    CHECK(s.title == v[1].utf8, "%s title", label);
    CHECK((int)s.tracks.size() == n, "%s tracks", label);
    for (int i = 0; i < n && i < (int)s.tracks.size(); ++i)
        CHECK(s.tracks[i].title == v[i].utf8, "%s track %d", label, i + 1);
    // Naming the encoding gives the same text without any guess.
    const Sheet f = cue::parse(sheet, &enc);
    CHECK(f.ok && f.encoding == enc && f.title == v[1].utf8, "%s forced", label);
    CHECK(cue::detail::validUtf8(s.title) && cue::detail::validUtf8(s.performer), "%s output is UTF-8", label);
}

static void test_legacy_encodings() {
    static const Vec sjis[] = {
        { "\x93\x8c\x8b\x9e\x82\xcc\x96\xe9", "\xe6\x9d\xb1\xe4\xba\xac\xe3\x81\xae\xe5\xa4\x9c" },
        { "\x82\xb3\x82\xad\x82\xe7", "\xe3\x81\x95\xe3\x81\x8f\xe3\x82\x89" },
        { "\x83J\x83^\x83J\x83i", "\xe3\x82\xab\xe3\x82\xbf\xe3\x82\xab\xe3\x83\x8a" },
        { "\x83\x5c\x83t\x83g\x82\xc8\x96\xb2", "\xe3\x82\xbd\xe3\x83\x95\xe3\x83\x88\xe3\x81\xaa\xe5\xa4\xa2" },
        { "\x8ft\x82\xcc\x89\xcc", "\xe6\x98\xa5\xe3\x81\xae\xe6\xad\x8c" },
    };
    static const Vec gbk[] = {
        { "\xce\xd2\xc3\xc7\xb5\xc4\xca\xb1\xb4\xfa", "\xe6\x88\x91\xe4\xbb\xac\xe7\x9a\x84\xe6\x97\xb6\xe4\xbb\xa3" },
        { "\xd5\xe2\xca\xc7\xd2\xbb\xb8\xf6\xb2\xe2\xca\xd4", "\xe8\xbf\x99\xe6\x98\xaf\xe4\xb8\x80\xe4\xb8\xaa\xe6\xb5\x8b\xe8\xaf\x95" },
        { "\xd4\xc2\xb9\xe2", "\xe6\x9c\x88\xe5\x85\x89" },
        { "\xb7\xe7\xd6\xd0\xb5\xc4\xbb\xa8", "\xe9\xa3\x8e\xe4\xb8\xad\xe7\x9a\x84\xe8\x8a\xb1" },
    };
    static const Vec big5[] = {
        { "\xa7\xda\xad\xcc\xaa\xba\xae\xc9\xa5N", "\xe6\x88\x91\xe5\x80\x91\xe7\x9a\x84\xe6\x99\x82\xe4\xbb\xa3" },
        { "\xb3o\xacO\xa4@\xad\xd3\xb4\xfa\xb8\xd5", "\xe9\x80\x99\xe6\x98\xaf\xe4\xb8\x80\xe5\x80\x8b\xe6\xb8\xac\xe8\xa9\xa6" },
        { "\xa4\xeb\xa5\xfa", "\xe6\x9c\x88\xe5\x85\x89" },
        { "\xad\xb7\xa4\xa4\xaa\xba\xb9\xda", "\xe9\xa2\xa8\xe4\xb8\xad\xe7\x9a\x84\xe5\xa4\xa2" },
    };
    static const Vec euckr[] = {
        { "\xc7\xd1\xb1\xb9\xbe\xee \xc5\xd7\xbd\xba\xc6\xae", "\xed\x95\x9c\xea\xb5\xad\xec\x96\xb4 \xed\x85\x8c\xec\x8a\xa4\xed\x8a\xb8" },
        { "\xbb\xe7\xb6\xfb\xc0\xc7 \xb3\xeb\xb7\xa1", "\xec\x82\xac\xeb\x9e\x91\xec\x9d\x98 \xeb\x85\xb8\xeb\x9e\x98" },
        { "\xba\xbd\xb3\xaf", "\xeb\xb4\x84\xeb\x82\xa0" },
    };
    static const Vec cp1251[] = {
        { "\xd0\xf3\xf1\xf1\xea\xe8\xe9 \xe0\xeb\xfc\xe1\xee\xec", "\xd0\xa0\xd1\x83\xd1\x81\xd1\x81\xd0\xba\xd0\xb8\xd0\xb9 \xd0\xb0\xd0\xbb\xd1\x8c\xd0\xb1\xd0\xbe\xd0\xbc" },
        { "\xd2\xe5\xf1\xf2\xee\xe2\xe0\xff \xe7\xe0\xef\xe8\xf1\xfc", "\xd0\xa2\xd0\xb5\xd1\x81\xd1\x82\xd0\xbe\xd0\xb2\xd0\xb0\xd1\x8f \xd0\xb7\xd0\xb0\xd0\xbf\xd0\xb8\xd1\x81\xd1\x8c" },
        { "\xcd\xee\xf7\xfc", "\xd0\x9d\xd0\xbe\xd1\x87\xd1\x8c" },
    };
    static const Vec cp1252[] = {
        { "Bj\xf6rk \x96 D\xe9""but", "Bj\xc3\xb6rk \xe2\x80\x93 D\xc3\xa9""but" },
        { "Caf\xe9 del Mar", "Caf\xc3\xa9 del Mar" },
        { "Sigur R\xf3s", "Sigur R\xc3\xb3s" },
    };
    legacy(cue::Encoding::ShiftJis,    "Shift_JIS",    sjis,   5);
    legacy(cue::Encoding::Gbk,         "GBK",          gbk,    4);
    legacy(cue::Encoding::Big5,        "Big5",         big5,   4);
    legacy(cue::Encoding::EucKr,       "EUC-KR",       euckr,  3);
    legacy(cue::Encoding::Windows1251, "Windows-1251", cp1251, 3);
    legacy(cue::Encoding::Windows1252, "Windows-1252", cp1252, 3);

    // Every byte value decodes to something in the last resort, and stays UTF-8.
    std::string all;
    for (int i = 1; i < 256; ++i) if (i != '\n' && i != '\r' && i != '"') all += static_cast<char>(i);
    cue::Encoding used = cue::Encoding::Utf8;
    const cue::Encoding w1252 = cue::Encoding::Windows1252;
    const std::string dec = cue::detail::decodeText(all, used, &w1252);
    CHECK(cue::detail::validUtf8(dec), "all bytes as Windows-1252");
    // A forced encoding that does not fit falls back instead of failing.
    const cue::Encoding sj = cue::Encoding::ShiftJis;
    const Sheet bad = cue::parse(std::string("TITLE \"\xff\xff\xff\"\nFILE \"a.wav\" WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n"), &sj);
    CHECK(bad.ok && cue::detail::validUtf8(bad.title), "forced encoding that does not fit");
    // A named encoding decides where the guess would say something else.
    const std::string west = "TITLE \"Caf\xe9\"\nFILE \"a.wav\" WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n";
    const cue::Encoding w1251 = cue::Encoding::Windows1251;
    std::string probe1251;
    if (cue::detail::decodeSystem(w1251, "x", probe1251)) {
        CHECK(cue::parse(west).title == "Caf\xc3\xa9", "guessed as Western");
        const Sheet named = cue::parse(west, &w1251);
        CHECK(named.title == "Caf\xd0\xb9" && named.encoding == w1251, "read as named: %s", named.title.c_str());
    }
    cue::Encoding e = cue::Encoding::Utf8;
    CHECK(cue::encodingFromName("Shift_JIS", e) && e == cue::Encoding::ShiftJis, "name");
    CHECK(cue::encodingFromName("cp1251", e) && e == cue::Encoding::Windows1251, "name");
    CHECK(cue::encodingFromName("UTF-8", e) && e == cue::Encoding::Utf8, "name");
    CHECK(!cue::encodingFromName("auto", e) && !cue::encodingFromName("", e), "auto is no encoding");
}

static void test_paths() {
    std::string c; int n = -1;
    CHECK(cue::makePath("D:\\Music\\a.cue", 3) == "D:\\Music\\a.cue#cue=03", "make");
    CHECK(cue::makePath("/m/a.flac", 12) == "/m/a.flac#cue=12", "make two digits");
    CHECK(cue::makePath("/m/a.cue", 0) == "/m/a.cue#cue=00", "make zero");
    CHECK(cue::makePath("/m/a.cue", 123) == "/m/a.cue#cue=123", "make three digits");
    CHECK(cue::splitPath("D:\\Music\\a.cue#cue=03", c, n) && c == "D:\\Music\\a.cue" && n == 3, "split");
    CHECK(cue::splitPath("/m/a.FLAC#cue=12", c, n) && c == "/m/a.FLAC" && n == 12, "audio container, any case");
    CHECK(cue::splitPath("/m/x#cue=1.cue#cue=07", c, n) && c == "/m/x#cue=1.cue" && n == 7, "last marker counts");
    CHECK(cue::isCuePath("/m/a.cue#cue=00") && cue::trackOf("/m/a.cue#cue=00") == 0, "track 0");
    CHECK(cue::containerOf("/m/a.wv#cue=5") == "/m/a.wv", "container");
    CHECK(!cue::isCuePath("/m/a.cue"), "the sheet itself");
    CHECK(!cue::isCuePath("/m/a.cue#cue="), "no digits");
    CHECK(!cue::isCuePath("/m/a.cue#cue=1234"), "four digits");
    CHECK(!cue::isCuePath("/m/a.cue#cue=1a"), "letter");
    CHECK(!cue::isCuePath("/m/a.cue#cue=-1"), "sign");
    CHECK(!cue::isCuePath("/m/a.txt#cue=01"), "container of another kind");
    CHECK(!cue::isCuePath("#cue=01"), "no container");
    CHECK(!cue::isCuePath("/m/a.cue#cue=01 "), "trailing space");
    CHECK(!cue::isCuePath("http://host/a.cue#cue=01x"), "url with junk");
    CHECK(!cue::isCuePath("D:CD Track 01"), "CD path");
    CHECK(cue::trackOf("/m/a.flac") == -1 && cue::containerOf("/m/a.flac").empty(), "plain file");
    CHECK(cue::isSheetFile("/m/A.CUE") && !cue::isSheetFile("/m/a.cue.bak") && !cue::isSheetFile("/m/cue"), "sheet file");
    // No extension gate takes a virtual path for an audio file.
    CHECK(!audioext::isSupportedAudio("/m/a.flac#cue=03"), "not a supported audio path");
    CHECK(!audioext::isLosslessPath("/m/a.flac#cue=03"), "not a lossless path by itself");
}

int main() {
    test_single_image();
    test_line_endings();
    test_file_per_track_and_hidden();
    test_file_forms();
    test_times();
    test_malformed();
    test_unicode();
    test_legacy_encodings();
    test_paths();
    if (g_fail == 0)
        std::printf("cue_sheet_test: ALL PASS (%d checks, %d skipped)\n", g_checks, g_skips);
    else
        std::printf("cue_sheet_test: %d FAILURE(S) of %d checks\n", g_fail, g_checks);
    return g_fail != 0 ? 1 : 0;
}
