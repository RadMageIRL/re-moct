#pragma once

// CueResolve.h - from a cue sheet to the tracks that can be played.
//
// CueSheet.h turns text into a Sheet and opens nothing. This header does the
// part that touches the disk: it reads the sheet file (or the sheet embedded in
// an audio file), finds the audio each FILE line means, and turns INDEX times
// into regions of 44100 Hz output frames.
//
// ONE RESOLVER. cue::resolve(virtual path) is the only way from a path of the
// form <container>#cue=NN to a physical file and a region. The playlist, the
// decoder, the converter and the browser all ask here, so they can not
// disagree about where a track starts.
//
// WHAT A SHEET MAY MAKE THE PROGRAM OPEN. A sheet is untrusted text. A FILE
// line can only ever name an audio file with a supported extension inside the
// sheet's own folder tree:
//   - anything with "://" is refused, nothing is fetched,
//   - an absolute path, a drive, a UNC name or a ".." part is cut down to its
//     bare file name, which is then looked for beside the sheet,
//   - the result must be a regular file.
// CDTEXTFILE is never opened. Sizes are capped (CueSheet.h).
//
// Header-inline on purpose: PlaylistManager.cpp and LocalFileSource.cpp both
// ask the resolver, and both are linked into many tests. A header adds no
// source file to any of those link lines. Never called on the audio thread.

#include "AudioExts.h"
#include "CuePath.h"
#include "CueSheet.h"
#include "PortUtil.h"
#include "StringUtils.h"

#include <taglib/audioproperties.h>
#include <taglib/fileref.h>
#include <taglib/tpropertymap.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>

namespace cue {

enum class Origin {
    ExternalSheet,   // a .cue file beside the audio
    EmbeddedText,    // a CUESHEET tag inside the audio file: a whole sheet as text
    FlacNative       // FLAC's own CUESHEET metadata block: offsets only, no titles
};

inline const char* originName(Origin o) {
    switch (o) {
        case Origin::ExternalSheet: return "cue file";
        case Origin::EmbeddedText:  return "embedded cue sheet";
        case Origin::FlacNative:    return "FLAC cue sheet block";
    }
    return "?";
}

// Hidden audio before track 1 is offered as track 0 when it is longer than
// this. The same five seconds the ripper uses for a pregap worth keeping
// (HtoaSpan.h, kMinPregapSectors); below it a pregap is just a pause.
inline constexpr int64_t kMinHiddenCueFrames = 375;

struct VirtualTrack {
    int         number = 0;        // 0: hidden audio before track 1
    std::string path;              // <container>#cue=NN
    std::string title;
    std::string performer;         // track performer, else the album's
    std::string album;
    std::string album_performer;
    std::string genre;
    std::string isrc;
    int         year = 0;
    int         track_total = 0;   // highest track number of the album
    int         disc_number = 0;
    std::string source;            // absolute audio file, UTF-8. "" when not found
    bool        playable = false;
    std::string problem;           // why not, for a toast
    uint64_t    start_frame = 0;   // 44100 Hz output frames from the start of source
    uint64_t    end_frame   = 0;   // one past the last frame. 0: to the end of the file
    int         duration_sec = 0;
    bool        has_gain = false;
    float       gain_db  = 0.0f;
};

struct Album {
    std::string container;         // the .cue, or the audio file with the sheet inside
    Origin      origin = Origin::ExternalSheet;
    std::string title;
    std::string performer;
    std::string genre;
    int         year = 0;
    Encoding    encoding = Encoding::Utf8;
    std::vector<VirtualTrack> tracks;     // audio tracks in sheet order
    std::vector<std::string>  sources;    // the distinct audio files that exist
    std::vector<std::string>  warnings;
    bool        ok = false;               // at least one playable track
    std::string error;
    int64_t     mtime = 0;                // of the container when it was read
    uint64_t    size  = 0;
};

// The encoding the user named for sheets without a mark; -1 is "detect".
inline std::atomic<int>& forcedEncodingSetting() {
    static std::atomic<int> v { -1 };
    return v;
}

// "Sheets stand for their audio": when set, a folder that is added as a whole
// gives the tracks of its cue sheets and leaves out the audio files those
// sheets cover, and the browser hides those files. Off by default: a folder is
// then listed and added as it always was. Config key cue_hide_sources.
inline std::atomic<bool>& sheetsPreferredSetting() {
    static std::atomic<bool> v { false };
    return v;
}

namespace detail {

namespace fs = std::filesystem;

// Two spellings of one file compare equal: on Windows without regard to ASCII
// case or the kind of slash, elsewhere byte for byte.
inline std::string pathKey(std::string p) {
#ifdef _WIN32
    for (char& c : p) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        else if (c == '/') c = '\\';
    }
#endif
    return p;
}

inline fs::path toFsPath(const std::string& utf8) {
#ifdef _WIN32
    return fs::path(utf8_to_wide(utf8));     // no narrow conversion, can not throw on bad text
#else
    return fs::path(utf8);
#endif
}

inline std::string fromFsPath(const fs::path& p) {
#ifdef _WIN32
    const std::wstring w = p.native();
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                                      nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
#else
    return p.string();
#endif
}

inline bool isRegularFile(const std::string& utf8) {
    std::error_code ec;
    return fs::is_regular_file(toFsPath(utf8), ec) && !ec;
}

inline std::string lowerAscii(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

// Reads a whole file of at most `cap` bytes. False when it is missing, not a
// regular file, or larger.
inline bool readCapped(const std::string& path, std::size_t cap, std::string& out) {
    out.clear();
    if (!isRegularFile(path)) return false;
    int64_t mt = 0; uint64_t sz = 0;
    if (!port::statFile(path, mt, sz) || sz > cap) return false;
    FILE* f = port::fopenUtf8(path, "rb");
    if (!f) return false;
    out.resize(static_cast<std::size_t>(sz));
    const std::size_t got = sz ? std::fread(out.data(), 1, static_cast<std::size_t>(sz), f) : 0;
    std::fclose(f);
    out.resize(got);
    return true;
}

// Length of an audio file in 44100 Hz frames, 0 when it can not be read.
inline uint64_t audioLengthFrames(const std::string& path) {
#ifdef _WIN32
    TagLib::FileRef ref(utf8_to_wide(path).c_str(), true, TagLib::AudioProperties::Fast);
#else
    TagLib::FileRef ref(path.c_str(), true, TagLib::AudioProperties::Fast);
#endif
    if (ref.isNull() || !ref.audioProperties()) return 0;
    const long long ms = ref.audioProperties()->lengthInMilliseconds();
    if (ms <= 0) return 0;
    return static_cast<uint64_t>(ms) * 441u / 10u;
}

// The audio file a FILE line means, or "" when there is none. See the rules at
// the top of this header.
inline std::string findSource(const std::string& sheet_dir, std::string name,
                              std::vector<std::string>& warnings) {
    auto warn = [&](std::string m) { if (warnings.size() < kMaxWarnings) warnings.push_back(std::move(m)); };
    if (name.find("://") != std::string::npos) {
        warn("FILE names an address, not a file: left out");
        return {};
    }
    for (char& c : name) if (c == '\\') c = '/';
    bool unsafe = false;
    if (!name.empty() && name.front() == '/') unsafe = true;                    // rooted or UNC
    if (name.size() >= 2 && name[1] == ':') unsafe = true;                       // drive
    {
        std::size_t p = 0;
        while (p <= name.size()) {
            std::size_t q = name.find('/', p);
            if (q == std::string::npos) q = name.size();
            if (name.compare(p, q - p, "..") == 0) unsafe = true;
            p = q + 1;
        }
    }
    if (unsafe) {
        const std::size_t sl = name.find_last_of('/');
        name = (sl == std::string::npos) ? name.substr(name.find(':') == 1 ? 2 : 0) : name.substr(sl + 1);
        warn("FILE path outside the folder of the sheet: only the file name is used");
    }
    while (name.rfind("./", 0) == 0) name.erase(0, 2);
    if (name.empty() || name == "." || name == "..") return {};

    std::error_code ec;
    const fs::path dir  = toFsPath(sheet_dir);
    const fs::path want = dir / toFsPath(name);
    const std::string want_s = fromFsPath(want);
    if (audioext::isSupportedAudio(want_s) && fs::is_regular_file(want, ec) && !ec)
        return want_s;

    // Not there under that name. Rippers write "album.wav" and people encode it
    // to FLAC afterwards, and a sheet written on Windows does not care about
    // case. So: the same name without regard to case, then the same stem with
    // another audio extension, lossless first.
    const fs::path parent = want.parent_path();
    const std::string stem_l = lowerAscii(fromFsPath(want.stem()));
    const std::string file_l = lowerAscii(fromFsPath(want.filename()));
    if (stem_l.empty()) return {};
    std::string best; int best_rank = 1000;
    int seen = 0;
    for (fs::directory_iterator it(parent, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        if (++seen > 20000) break;                        // a huge folder is not searched to the end
        std::error_code e2;
        if (!it->is_regular_file(e2) || e2) continue;
        const std::string cand = fromFsPath(it->path());
        if (!audioext::isSupportedAudio(cand)) continue;
        const std::string cf = lowerAscii(fromFsPath(it->path().filename()));
        const std::string cs = lowerAscii(fromFsPath(it->path().stem()));
        int rank = 1000;
        if (cf == file_l) rank = 0;
        else if (cs == stem_l) {
            const std::string ext = audioext::extensionOf(cand);
            rank = (ext == ".flac") ? 1 : (ext == ".wv") ? 2 : (ext == ".wav") ? 3 : 4;
        }
        if (rank < best_rank) { best_rank = rank; best = cand; }
    }
    if (!best.empty() && best_rank > 0)
        warn("\"" + name + "\" not found, \"" + fromFsPath(toFsPath(best).filename()) + "\" used");
    return best;
}

// ── FLAC's native CUESHEET block ─────────────────────────────────────────────
struct FlacCueTrack { uint64_t offset = 0; int number = 0; bool audio = true; std::string isrc;
                      bool has01 = false; uint64_t index01 = 0; bool has00 = false; uint64_t index00 = 0; };
struct FlacCue { bool found = false; uint32_t rate = 0; uint64_t total = 0; std::vector<FlacCueTrack> tracks; };

inline FlacCue readFlacCueBlock(const std::string& path) {
    FlacCue out;
    FILE* f = port::fopenUtf8(path, "rb");
    if (!f) return out;
    auto rd = [&](unsigned char* b, std::size_t n) { return std::fread(b, 1, n, f) == n; };
    auto be = [](const unsigned char* b, int n) { uint64_t v = 0; for (int i = 0; i < n; ++i) v = (v << 8) | b[i]; return v; };
    unsigned char h[10];
    bool ok = rd(h, 4);
    if (ok && h[0] == 'I' && h[1] == 'D' && h[2] == '3') {              // an ID3v2 tag in front
        ok = rd(h + 4, 6);
        if (ok) {
            const long skip = (long)(((h[6] & 0x7Fu) << 21) | ((h[7] & 0x7Fu) << 14) |
                                     ((h[8] & 0x7Fu) << 7) | (h[9] & 0x7Fu));
            ok = std::fseek(f, skip, SEEK_CUR) == 0 && rd(h, 4);
        }
    }
    if (!ok || h[0] != 'f' || h[1] != 'L' || h[2] != 'a' || h[3] != 'C') { std::fclose(f); return out; }
    for (int block = 0; block < 256; ++block) {
        if (!rd(h, 4)) break;
        const bool last = (h[0] & 0x80) != 0;
        const int  type = h[0] & 0x7F;
        const uint32_t len = static_cast<uint32_t>(be(h + 1, 3));
        if (type == 0 && len >= 34) {                                    // STREAMINFO
            unsigned char si[34];
            if (!rd(si, 34)) break;
            out.rate  = static_cast<uint32_t>((si[10] << 12) | (si[11] << 4) | (si[12] >> 4));
            out.total = (static_cast<uint64_t>(si[13] & 0x0F) << 32) | be(si + 14, 4);
            if (len > 34 && std::fseek(f, (long)(len - 34), SEEK_CUR) != 0) break;
        } else if (type == 5 && len >= 396 && len <= kMaxSheetBytes) {  // CUESHEET
            std::vector<unsigned char> b(len);
            if (!rd(b.data(), len)) break;
            const int ntracks = b[395];
            std::size_t p = 396;
            for (int t = 0; t < ntracks && p + 36 <= b.size(); ++t) {
                FlacCueTrack ct;
                ct.offset = be(&b[p], 8);
                ct.number = b[p + 8];
                for (int k = 0; k < 12; ++k) { const char c = (char)b[p + 9 + k]; if (c > 0x20 && c < 0x7F) ct.isrc += c; }
                ct.audio  = (b[p + 21] & 0x80) == 0;
                const int nidx = b[p + 35];
                p += 36;
                for (int i = 0; i < nidx && p + 12 <= b.size(); ++i, p += 12) {
                    const uint64_t off = be(&b[p], 8);
                    const int num = b[p + 8];
                    if (num == 1 && !ct.has01) { ct.has01 = true; ct.index01 = off; }
                    if (num == 0 && !ct.has00) { ct.has00 = true; ct.index00 = off; }
                }
                out.tracks.push_back(std::move(ct));
            }
            out.found = !out.tracks.empty();
            break;
        } else if (len > 0 && std::fseek(f, (long)len, SEEK_CUR) != 0) break;
        if (last) break;
    }
    std::fclose(f);
    return out;
}

inline std::string twoDigits(int n) {
    std::string s = (n < 10) ? "0" : "";
    return s + std::to_string(n);
}

// Fills the fields every track of an album shares, and the totals.
inline void finishAlbum(Album& a) {
    int top = 0;
    for (const VirtualTrack& t : a.tracks) if (t.number > top) top = t.number;
    for (VirtualTrack& t : a.tracks) {
        t.track_total     = top;
        t.album           = a.title;
        t.album_performer = a.performer;
        t.genre           = a.genre;
        t.year            = a.year;
        if (t.performer.empty()) t.performer = a.performer;
        t.path = makePath(a.container, t.number);
        if (t.playable) a.ok = true;
    }
    if (!a.ok && a.error.empty())
        a.error = a.tracks.empty() ? "no tracks in the cue sheet" : "the audio file of the cue sheet was not found";
}

// Sets end and duration from the next boundary in the same file and the length
// of the file. `next_start` is 0 when the track runs to the end of its file.
inline void boundTrack(VirtualTrack& t, uint64_t next_start, uint64_t file_len) {
    if (!t.playable) return;
    if (file_len > 0 && t.start_frame >= file_len) {
        t.playable = false;
        t.problem  = "the track starts after the end of the audio file";
        return;
    }
    uint64_t end = next_start;
    if (end != 0 && end <= t.start_frame) end = 0;        // out of order: play to the end
    if (end != 0 && file_len > 0 && end >= file_len) end = 0;
    t.end_frame = end;
    const uint64_t stop = end ? end : file_len;
    t.duration_sec = (stop > t.start_frame) ? static_cast<int>((stop - t.start_frame) / kOutputRate) : 0;
}

struct SourceInfo { std::string path; uint64_t frames = 0; };

// Builds the album of a parsed sheet. `single_source` is the audio file itself
// for an embedded sheet (every FILE name is then ignored), or "" for a .cue.
inline void buildFromSheet(Album& a, const Sheet& s, const std::string& sheet_dir,
                           const std::string& single_source) {
    a.title     = s.title;
    a.performer = s.performer;
    a.genre     = s.genre;
    a.year      = s.year;
    a.encoding  = s.encoding;
    a.warnings  = s.warnings;

    // One lookup per FILE line, in sheet order. Index -1 is "no FILE at all":
    // then the audio is looked for under the name of the sheet.
    std::vector<SourceInfo> src(s.files.size() + 1);
    std::vector<bool> looked(s.files.size() + 1, false);
    auto source = [&](int file_index) -> const SourceInfo& {
        const std::size_t k = (file_index < 0) ? s.files.size() : static_cast<std::size_t>(file_index);
        if (!looked[k]) {
            looked[k] = true;
            std::string found;
            if (!single_source.empty()) found = single_source;
            else if (file_index >= 0)   found = findSource(sheet_dir, s.files[k].name, a.warnings);
            else {
                const std::string stem = fromFsPath(toFsPath(a.container).stem());
                found = findSource(sheet_dir, stem + ".wav", a.warnings);
            }
            if (!found.empty()) {
                src[k].path   = found;
                src[k].frames = audioLengthFrames(found);
                bool have = false;
                for (const std::string& x : a.sources) if (x == found) { have = true; break; }
                if (!have) a.sources.push_back(found);
            }
        }
        return src[k];
    };
    auto missing = [&](int file_index) {
        if (file_index >= 0 && static_cast<std::size_t>(file_index) < s.files.size())
            return "audio file not found: " + s.files[static_cast<std::size_t>(file_index)].name;
        return std::string("the cue sheet names no audio file");
    };

    bool first_audio = true;
    for (std::size_t i = 0; i < s.tracks.size(); ++i) {
        const Track& t = s.tracks[i];
        if (!t.audio) continue;
        const SourceInfo& si = source(t.file01);

        // Hidden audio before the first track: INDEX 00 in a file of its own
        // (what this program's ripper writes), or a long pregap inside the image.
        if (first_audio && t.number >= 1) {
            VirtualTrack h;
            h.number = 0;
            h.title  = "Hidden Track";
            bool have = false;
            if (t.index00 >= 0 && t.file00 != t.file01 && single_source.empty()) {
                const SourceInfo& hs = source(t.file00);
                h.source      = hs.path;
                h.playable    = !hs.path.empty();
                if (!h.playable) h.problem = missing(t.file00);
                h.start_frame = static_cast<uint64_t>(t.index00) * kOutputFramesPerCueFrame;
                boundTrack(h, 0, hs.frames);
                have = true;
            } else if (i == 0 || s.tracks[i - 1].file01 != t.file01) {
                const int64_t from = (t.index00 >= 0 && t.file00 == t.file01) ? t.index00 : 0;
                if (t.index01 - from > kMinHiddenCueFrames && !si.path.empty()) {
                    h.source      = si.path;
                    h.playable    = true;
                    h.start_frame = static_cast<uint64_t>(from) * kOutputFramesPerCueFrame;
                    boundTrack(h, static_cast<uint64_t>(t.index01) * kOutputFramesPerCueFrame, si.frames);
                    have = true;
                }
            }
            if (have) a.tracks.push_back(std::move(h));
        }
        first_audio = false;

        VirtualTrack v;
        v.number    = t.number;
        v.title     = t.title.empty() ? ("Track " + twoDigits(t.number)) : t.title;
        v.performer = t.performer;
        v.isrc      = t.isrc;
        v.has_gain  = t.has_gain;
        v.gain_db   = t.gain_db;
        v.disc_number = s.disc_number;
        v.source    = si.path;
        v.playable  = !si.path.empty();
        if (!v.playable) v.problem = missing(t.file01);
        v.start_frame = static_cast<uint64_t>(t.index01) * kOutputFramesPerCueFrame;
        // The track ends where the next one starts, if that is in the same
        // file. Its pregap (INDEX 00 of the next track) plays as the end of
        // this one, as the disc itself plays it.
        uint64_t next_start = 0;
        if (i + 1 < s.tracks.size() && s.tracks[i + 1].file01 == t.file01)
            next_start = static_cast<uint64_t>(s.tracks[i + 1].index01) * kOutputFramesPerCueFrame;
        boundTrack(v, next_start, si.frames);
        a.tracks.push_back(std::move(v));
    }
    finishAlbum(a);
}

inline void buildFromFlacBlock(Album& a, const FlacCue& c, const std::string& audio) {
    const uint64_t rate = c.rate ? c.rate : 44100;
    auto conv = [&](uint64_t samples) { return (samples * static_cast<uint64_t>(kOutputRate) + rate / 2) / rate; };
    const uint64_t file_len = c.total ? conv(c.total) : audioLengthFrames(audio);
    a.sources.push_back(audio);
    for (std::size_t i = 0; i < c.tracks.size(); ++i) {
        const FlacCueTrack& t = c.tracks[i];
        if (t.number == 170 || t.number == 255) continue;         // lead-out
        if (!t.audio || t.number < 1 || t.number > 99) continue;
        VirtualTrack v;
        v.number   = t.number;
        v.title    = "Track " + twoDigits(t.number);
        v.isrc     = t.isrc;
        v.source   = audio;
        v.playable = true;
        v.start_frame = conv(t.offset + (t.has01 ? t.index01 : 0));
        uint64_t next_start = 0;
        if (i + 1 < c.tracks.size()) {
            const FlacCueTrack& n = c.tracks[i + 1];
            next_start = conv(n.offset + (n.has01 ? n.index01 : 0));
        }
        boundTrack(v, next_start, file_len);
        bool dup = false;
        for (const VirtualTrack& k : a.tracks) if (k.number == v.number) { dup = true; break; }
        if (!dup && a.tracks.size() < kMaxTracks) a.tracks.push_back(std::move(v));
    }
    const std::string stem = fromFsPath(toFsPath(audio).stem());
    a.title = stem;
    finishAlbum(a);
}

// Tags of the audio file that make better album fields than a file name.
inline void albumFieldsFromTags(Album& a, const std::string& audio) {
#ifdef _WIN32
    TagLib::FileRef ref(utf8_to_wide(audio).c_str(), false);
#else
    TagLib::FileRef ref(audio.c_str(), false);
#endif
    if (ref.isNull() || !ref.tag()) return;
    const std::string album  = ref.tag()->album().to8Bit(true);
    const std::string artist = ref.tag()->artist().to8Bit(true);
    if (!album.empty())                        a.title = album;
    if (a.performer.empty() && !artist.empty()) a.performer = artist;
    if (a.genre.empty())                       a.genre = ref.tag()->genre().to8Bit(true);
    if (a.year == 0)                           a.year = static_cast<int>(ref.tag()->year());
}

inline std::string embeddedSheetText(const std::string& audio) {
#ifdef _WIN32
    TagLib::FileRef ref(utf8_to_wide(audio).c_str(), false);
#else
    TagLib::FileRef ref(audio.c_str(), false);
#endif
    if (ref.isNull() || !ref.file()) return {};
    const TagLib::PropertyMap props = ref.file()->properties();
    const auto it = props.find("CUESHEET");
    if (it == props.end() || it->second.isEmpty()) return {};
    return it->second.front().to8Bit(true);
}

} // namespace detail

// An embedded sheet is looked for in the formats that carry one in practice.
inline bool mayHoldEmbeddedSheet(const std::string& audio_path) {
    const std::string ext = audioext::extensionOf(audio_path);
    return ext == ".flac" || ext == ".wv";
}

// Reads and resolves one container. Never throws; a container that can not be
// used comes back with ok == false and a reason.
inline Album load(const std::string& container) {
    using namespace detail;
    Album a;
    a.container = container;
    try {
        port::statFile(container, a.mtime, a.size);
        const std::string dir = fromFsPath(toFsPath(container).parent_path());
        if (isSheetFile(container)) {
            a.origin = Origin::ExternalSheet;
            std::string bytes;
            if (!readCapped(container, kMaxSheetBytes, bytes)) {
                a.error = isRegularFile(container) ? "cue sheet is too large" : "cue sheet not found";
                return a;
            }
            Encoding forced = Encoding::Utf8;
            const int fe = forcedEncodingSetting().load();
            const Sheet s = parse(bytes, fe >= 0 ? &(forced = static_cast<Encoding>(fe)) : nullptr);
            if (!s.ok) { a.error = s.error; a.warnings = s.warnings; return a; }
            buildFromSheet(a, s, dir, {});
            return a;
        }
        if (!audioext::isSupportedAudio(container) || !isRegularFile(container)) {
            a.error = "not a cue sheet";
            return a;
        }
        if (mayHoldEmbeddedSheet(container)) {
            const std::string text = embeddedSheetText(container);
            if (!text.empty()) {
                a.origin = Origin::EmbeddedText;
                if (text.size() > kMaxSheetBytes) { a.error = "cue sheet is too large"; return a; }
                const Sheet s = parse(text);
                if (s.ok && s.files.size() <= 1) {
                    buildFromSheet(a, s, dir, container);
                    if (a.title.empty()) albumFieldsFromTags(a, container);
                    if (a.title.empty()) a.title = fromFsPath(toFsPath(container).stem());
                    finishAlbum(a);
                    return a;
                }
                a.warnings = s.warnings;
                a.warnings.push_back(s.ok ? "the embedded cue sheet names several files, not used"
                                          : "the embedded cue sheet can not be read: " + s.error);
            }
            if (audioext::extensionOf(container) == ".flac") {
                const FlacCue c = readFlacCueBlock(container);
                if (c.found) {
                    a.origin = Origin::FlacNative;
                    buildFromFlacBlock(a, c, container);
                    albumFieldsFromTags(a, container);
                    finishAlbum(a);
                    return a;
                }
            }
        }
        a.error = "no cue sheet in this file";
    } catch (...) {
        a.tracks.clear();
        a.ok = false;
        a.error = "the cue sheet can not be read";
    }
    return a;
}

namespace detail {
struct Cache {
    std::mutex mtx;
    std::vector<std::shared_ptr<const Album>> items;   // most recent first
};
inline Cache& cache() { static Cache c; return c; }
} // namespace detail

// The album of a container, read once and kept while the container's size and
// time do not change. Sixty-four albums: enough for a restored session of many
// albums to resolve each sheet once, small enough not to matter.
inline std::shared_ptr<const Album> get(const std::string& container) {
    detail::Cache& c = detail::cache();
    int64_t mt = 0; uint64_t sz = 0;
    const bool have_stat = port::statFile(container, mt, sz);
    {
        std::lock_guard<std::mutex> lock(c.mtx);
        for (std::size_t i = 0; i < c.items.size(); ++i) {
            if (c.items[i]->container != container) continue;
            if (have_stat && c.items[i]->mtime == mt && c.items[i]->size == sz) {
                auto hit = c.items[i];
                c.items.erase(c.items.begin() + static_cast<std::ptrdiff_t>(i));
                c.items.insert(c.items.begin(), hit);
                return hit;
            }
            c.items.erase(c.items.begin() + static_cast<std::ptrdiff_t>(i));
            break;
        }
    }
    auto fresh = std::make_shared<const Album>(load(container));
    std::lock_guard<std::mutex> lock(c.mtx);
    c.items.insert(c.items.begin(), fresh);
    if (c.items.size() > 64) c.items.pop_back();
    return fresh;
}

inline void clearCache() {
    detail::Cache& c = detail::cache();
    std::lock_guard<std::mutex> lock(c.mtx);
    c.items.clear();
}

// THE resolver. False when `virtual_path` is not a virtual path, its container
// can not be read, or the sheet has no such track. A track whose audio is
// missing resolves, with playable == false and the reason in `problem`.
inline bool resolve(const std::string& virtual_path, VirtualTrack& out) {
    std::string container; int number = -1;
    if (!splitPath(virtual_path, container, number)) return false;
    const std::shared_ptr<const Album> a = get(container);
    for (const VirtualTrack& t : a->tracks)
        if (t.number == number) { out = t; out.path = virtual_path; return true; }
    return false;
}

// For a folder scan: `audio` are the audio files found, `sheets` the cue files.
// Every sheet that resolves replaces the audio files it covers by its playable
// tracks. A sheet that does not resolve changes nothing, so its audio stays.
inline void replaceCoveredAudio(std::vector<std::string>& audio, const std::vector<std::string>& sheets) {
    std::vector<std::string> covered, tracks;
    for (const std::string& sheet : sheets) {
        const std::shared_ptr<const Album> a = get(sheet);
        if (!a->ok) continue;
        for (const std::string& src : a->sources) covered.push_back(detail::pathKey(src));
        for (const VirtualTrack& t : a->tracks) if (t.playable) tracks.push_back(t.path);
    }
    if (tracks.empty()) return;
    std::vector<std::string> kept;
    kept.reserve(audio.size() + tracks.size());
    for (std::string& f : audio) {
        const std::string k = detail::pathKey(f);
        bool hit = false;
        for (const std::string& c : covered) if (c == k) { hit = true; break; }
        if (!hit) kept.push_back(std::move(f));
    }
    for (std::string& t : tracks) kept.push_back(std::move(t));
    audio = std::move(kept);
}

// The physical audio file behind any track path: the source of a virtual
// track, the path itself for everything else. For the questions that are
// about the FILE (its extension, its cover, its size), never about the track.
inline std::string sourceOf(const std::string& path) {
    if (!isCuePath(path)) return path;
    VirtualTrack t;
    return resolve(path, t) ? t.source : std::string();
}

} // namespace cue
