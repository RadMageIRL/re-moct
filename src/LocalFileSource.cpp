// LocalFileSource.cpp - Phase 2 slice B. The three file-path helpers below
// (populate_track_info / open_decoder / prime_decoder) are the AudioManager.cpp
// baselines MOVED VERBATIM (file-static, original indentation - the slice-7
// auditable-move discipline); the class methods are thin adapters over them plus
// the seek-prime and cursor logic moved from AudioManager::seekTo/positionSec.
#include "LocalFileSource.h"
#include "PortUtil.h"
#include "StringUtils.h"
#include "CustomBackends.h" // the shared AAC/Opus/WavPack backend array
#include "R128Gain.h"       // dbFromR128 - the one home for the R128<->RG dialect
#include "Mp4Chapters.h"    // mp4AacChannelCount: true ASC channel count
#include "CueResolve.h"     // cue::resolve: a virtual track path to its file and region

#include "TagFile.h"
#include <taglib/tag.h>
#include <taglib/audioproperties.h>
#include <taglib/tpropertymap.h>
// mp3-rg-read: the MP3 TXXX fallback walks ID3v2 frames directly (the
// PropertyMap can't see the legacy blob shape - see the RG block below).
#include <taglib/mpegfile.h>
#include <taglib/id3v2tag.h>
#include <taglib/textidentificationframe.h>

#include <algorithm>
#include <climits>
#include <cstring>
#include <filesystem>

namespace fs = std::filesystem;

// ─── helpers (moved verbatim from AudioManager.cpp) ──────────────────────────
static void populate_track_info(TrackInfo& info, const std::string& path) {
    info = {};
    info.path  = path;
    info.title = fs::path(path).stem().string();
    tagfile::Ref ref(path, true, TagLib::AudioProperties::Fast);
    const tagfile::Audio audio = tagfile::audio(ref, path);
    info.duration_sec = audio.seconds();
    info.bitrate_kbps = audio.kbps;
    info.sample_rate  = audio.rate;
    info.channels     = audio.channels;
    if (ref.isNull()) return;

    // TagLib string -> UTF-8 via to8Bit(true), stored RAW.
    //
    // THE FOLD DOES NOT RUN HERE, and that is the point. TrackInfo is the
    // identity of the playing track: the scrobblers, the OS media card, Discord
    // Rich Presence and the tag editor all read these fields, and every one of
    // them wants what the tag actually says. Folding on the way in sent "????"
    // to Last.fm for a Japanese-tagged file and wrote it back into the file if
    // the tag editor then saved. The CD scrobble path already reads the raw
    // MBRelease for exactly this reason (UIManager::updateScrobbler) - this is
    // the same rule applied to the other two sources.
    //
    // foldForDisplay runs at the DRAW sites instead (drawTitleBar, drawTrackInfo,
    // drawLyrics, the toast bar), which is where a terminal-shaped string is
    // actually wanted. Same split the library index has always used.
    if (auto* tag = ref.tag(); tag) {
        std::string title  = tag->title().to8Bit(true);
        std::string artist = tag->artist().to8Bit(true);
        if (!title.empty())  info.title  = title;
        if (!artist.empty()) info.artist = artist;
        if (!tag->album().isEmpty())   info.album   = tag->album().to8Bit(true);
        if (!tag->genre().isEmpty())   info.genre   = tag->genre().to8Bit(true);
        if (!tag->comment().isEmpty()) {
            std::string c = tag->comment().to8Bit(true);
            // Byte cap, cut on a codepoint boundary: raw tag text is multi-byte
            // now, and slicing mid-sequence would hand the draw path a broken
            // glyph (and the '?' reject, once foldForDisplay saw it).
            if (c.size() > 80) {
                size_t n = 77;
                while (n > 0 && ((unsigned char)c[n] & 0xC0) == 0x80) --n;
                c = c.substr(0, n) + "...";
            }
            info.comment = c;
        }
        info.year      = (int)tag->year();
        info.track_num = (int)tag->track();

        // Read ReplayGain track gain tag (try common tag names)
        // Returns dB value, e.g. "-6.5 dB" or "+1.2 dB"
        auto tryRG = [&](const char* key) -> float {
            auto s = tag->properties()[key].toString().to8Bit(true);
            if (s.empty()) return 0.0f;
            try { return std::stof(s); } catch (...) { return 0.0f; }
        };
        float rg_db = 0.0f;
        std::string rg_ext = fs::path(path).extension().string();
        std::transform(rg_ext.begin(), rg_ext.end(), rg_ext.begin(), ::tolower);
        if (rg_ext == ".opus") {
            // Opus (RFC 7845) carries gain as R128_TRACK_GAIN: an INTEGER in
            // Q7.8 fixed-point dB. Reading it as plain dB (the old fallback)
            // turned an ordinary tag into hundreds of negative dB and muted
            // the track. The conversion (and its -23 -> -18 LUFS rebase) lives
            // in R128Gain.h, SHARED with the rip encoder's tag-write direction
            // so the dialect cannot drift. The tag is relative to the OpusHead
            // output gain, which libopusfile already applies (OP_HEADER_GAIN
            // default), so there is no header-gain term here.
            if (float q78 = tryRG("R128_TRACK_GAIN"); q78 != 0.0f)
                rg_db = dbFromR128((int)q78);
        }
        if (rg_db == 0.0f) {
            rg_db = tryRG("REPLAYGAIN_TRACK_GAIN");
            if (rg_db == 0.0f) rg_db = tryRG("replaygain_track_gain");
        }
        // MP3 fallback (mp3-rg-read): RE-MOCT's own rips/recordings wrote the
        // TXXX frame as ONE "KEY=value" text blob, which re-parses with the
        // whole blob in the frame's DESCRIPTION and an empty value - so the
        // PropertyMap above keys it as 'REPLAYGAIN_TRACK_GAIN=-6.92 DB' -> ''
        // and the lookups miss (probe-proven on the rip baseline; plan doc
        // docs/mp3-rg-read-plan.md). Walk the TXXX frames directly: match the
        // TRACK_GAIN description prefix case-insensitively, prefer the VALUE
        // field when non-empty (standard third-party files stay standard),
        // else parse the description's "=..." tail (our legacy blob). Track
        // gain only - mode parity with the FLAC/Opus reads above. The write
        // shape is fixed in its own follow-up slice; this read handles both
        // shapes so that change can land without breaking read-back.
        if (rg_db == 0.0f && rg_ext == ".mp3") {
            if (auto* mp3 = dynamic_cast<TagLib::MPEG::File*>(ref.file())) {
                if (auto* id3 = mp3->ID3v2Tag(false)) {
                    static const std::string kKey = "REPLAYGAIN_TRACK_GAIN";
                    for (auto* fr : id3->frameList("TXXX")) {
                        auto* u = dynamic_cast<TagLib::ID3v2::UserTextIdentificationFrame*>(fr);
                        if (!u) continue;
                        std::string desc = u->description().to8Bit(true);
                        std::string up   = desc;
                        std::transform(up.begin(), up.end(), up.begin(), ::toupper);
                        if (up.rfind(kKey, 0) != 0) continue;
                        std::string val;
                        // fieldList()[0] repeats the description; the VALUE is
                        // the first non-empty field after it.
                        const auto& fl = u->fieldList();
                        for (unsigned int i = 1; i < fl.size(); ++i)
                            if (!fl[i].isEmpty()) { val = fl[i].to8Bit(true); break; }
                        if (val.empty()) {                      // legacy blob
                            if (auto eq = desc.find('='); eq != std::string::npos)
                                val = desc.substr(eq + 1);
                        }
                        if (!val.empty()) {
                            try { rg_db = std::stof(val); } catch (...) {}
                            if (rg_db != 0.0f) break;
                        }
                    }
                }
            }
        }
        info.replaygain_db = rg_db;
    }
    // TagLib reports the legacy stsd channelcount for AAC (often hardcoded to 2
    // even for mono); prefer the true count from the AudioSpecificConfig.
    if (int real = mp4AacChannelCount(path); real > 0)
        info.channels = real;
    // File size for live VBR bitrate calculation
    try { info.file_size_bytes = fs::file_size(path); } catch (...) {}
}

// Ogg, MP4 or WavPack by its first bytes. When no decoder for these takes such a file,
// miniaudio would look for MP3 frames in all of it and may play noise. (Ogg can hold FLAC,
// which miniaudio decodes itself.)
static bool own_container(const std::string& path) {
    char h[8] = {};
    if (FILE* f = port::fopenUtf8(path, "rb")) { (void)!std::fread(h, 1, sizeof(h), f); std::fclose(f); }
    return !std::memcmp(h, "OggS", 4) || !std::memcmp(h, "wvpk", 4) || !std::memcmp(h + 4, "ftyp", 4);
}

static bool open_decoder(const std::string& path, ma_decoder& dec, ma_uint32 rate = 0) {
    // Stereo f32 at the rate of the file; Core turns it into the rate of the output, exactly like
    // the stream and CD paths. The playback device is ALWAYS 44100/2, and a file's odd native
    // format (e.g. a 24000 Hz mono audiobook) never becomes the device format. Opening the device
    // at a file's quirky native rate/channels was the cause of the chirp-then-silence on a cold
    // first play of such a file. rate: another than the file's, only where Core cannot convert.
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 2, rate);
    // Plug in the custom backends (FDK-AAC, Opus, WavPack - CustomBackends.cpp)
    // so .aac/.m4a/.mp4/.opus/.wv decode through the same pipeline. Each fails
    // fast for non-matching input, so flac/mp3/wav still use miniaudio's built-ins.
    size_t nbackends = 0;
    cfg.ppCustomBackendVTables = remoct_custom_backends(&nbackends);
    cfg.customBackendCount     = (ma_uint32)nbackends;
    cfg.pCustomBackendUserData = nullptr;
    // A named format is tried first, then the custom backends, and nothing after them.
    if (own_container(path)) cfg.encodingFormat = ma_encoding_format_flac;
#ifdef _WIN32
    auto wpath = utf8_to_wide(path);
    return ma_decoder_init_file_w(wpath.c_str(), &cfg, &dec) == MA_SUCCESS;
#else
    return ma_decoder_init_file(path.c_str(), &cfg, &dec) == MA_SUCCESS;
#endif
}

// Prime the decoder - attempt a small read to flush any bad initial frame.
// Some dual-tag MP3s (ID3v2.3+ID3v1.1) have a zero-byte first frame that
// causes the decoder to stall. A seek back to 0 after the probe resets it.
static void prime_decoder(ma_decoder& dec) {
    // Read a small chunk to warm up the decoder's bit reservoir
    float tmp[256 * 2];
    ma_uint64 frames_read = 0;
    ma_decoder_read_pcm_frames(&dec, tmp, 256, &frames_read);
    ma_decoder_seek_to_pcm_frame(&dec, 0);
}

// ─── LocalFileSource ──────────────────────────────────────────────────────────

uint64_t LocalFileSource::Core::read(float* dst, uint64_t frames) {
    ma_uint64 got = 0;
    if (!rs.ready()) ma_decoder_read_pcm_frames(&dec, dst, frames, &got);
    else got = rs.process(dst, (uint32_t)frames, [this](float* to, uint32_t n) {
        ma_uint64 g = 0; ma_decoder_read_pcm_frames(&dec, to, n, &g); return (uint32_t)g; });
    at.fetch_add(got, std::memory_order_relaxed);
    return got;
}

void LocalFileSource::Core::seek(uint64_t frame, double warm) {
    ma_uint64 to = rs.ready() ? rs.start(frame) : frame;        // in frames of the file
    ma_uint64 skip = std::min<ma_uint64>(to, (ma_uint64)(warm * (double)dec.outputSampleRate));
    ma_decoder_seek_to_pcm_frame(&dec, to - skip);
    float scratch[2048];
    while (skip > 0) {
        ma_uint64 got = 0;
        if (ma_decoder_read_pcm_frames(&dec, scratch, std::min<ma_uint64>(skip, 1024), &got) != MA_SUCCESS || got == 0) break;
        skip -= got;
    }
    // Without a converter the decoder knows best, for it may have stopped short of the seek.
    if (!rs.ready()) { ma_uint64 c = 0; if (ma_decoder_get_cursor_in_pcm_frames(&dec, &c) == MA_SUCCESS) frame = c; }
    at.store(frame, std::memory_order_relaxed);
}

// For any thread. Never the decoder's own count: the thread that decodes writes it.
uint64_t LocalFileSource::Core::cursor() const { return at.load(std::memory_order_relaxed); }

bool LocalFileSource::Core::length(uint64_t& frames) {
    ma_uint64 n = 0;
    if (ma_decoder_get_length_in_pcm_frames(&dec, &n) != MA_SUCCESS) return false;
    frames = rs.ready() ? rs.outFrames(n) : n;
    return true;
}

// A virtual track shows the sheet's words over the file's own tags: the tags
// describe the album image, the sheet describes the track. What the sheet does
// not say (bitrate, channels, an artist when it names none) stays as tagged.
static void apply_virtual(TrackInfo& info, const TrackInfo& file_info,
                          const cue::VirtualTrack& vt, const std::string& virtual_path) {
    info             = file_info;
    info.path        = virtual_path;
    info.source_path = vt.source;
    info.title       = vt.title;
    if (!vt.performer.empty()) info.artist = vt.performer;
    if (!vt.album.empty())     info.album  = vt.album;
    if (!vt.genre.empty())     info.genre  = vt.genre;
    if (vt.year > 0)           info.year   = vt.year;
    info.track_num   = vt.number;
    info.bpm         = 0;
    if (vt.has_gain) info.replaygain_db = vt.gain_db;
    int dur = vt.duration_sec;
    if (dur <= 0 && vt.end_frame == 0) {
        // The length of the file was not known to the resolver: the tag
        // reader's whole-file length less what lies before the track.
        const int before = (int)(vt.start_frame / 44100u);
        dur = file_info.duration_sec > before ? file_info.duration_sec - before : 0;
    }
    info.duration_sec = dur;
}

bool LocalFileSource::open(const std::string& path) {
    close();
    cue::VirtualTrack vt;
    const bool virt = cue::isCuePath(path);
    if (virt && (!cue::resolve(path, vt) || !vt.playable)) return false;
    const std::string& phys = virt ? vt.source : path;

    auto core = std::make_shared<Core>();
    if (!open_decoder(phys, core->dec)) return false;
    core->ready = true;                 // from here ~Core uninitialises it
    core->rate  = 44100;
    if (core->dec.outputSampleRate != core->rate && !core->rs.prepare(core->dec.outputSampleRate, core->rate)) {
        ma_decoder_uninit(&core->dec); core->ready = false;          // a rate nobody records at: miniaudio converts
        if (!open_decoder(phys, core->dec, core->rate)) return false;
        core->ready = true;
    }
    if (core->dec.outputChannels == 0 || core->dec.outputSampleRate == 0) return false;
    prime_decoder(core->dec);
    core->seek(0);
    populate_track_info(info_, phys);
    // A length the tag reader does not know, the decoder may. Not of an MP3 file: it would be
    // decoded to its end for that.
    if (info_.duration_sec == 0 && fs::path(phys).extension() != ".mp3") {
        uint64_t frames = 0;
        if (core->length(frames)) info_.duration_sec = (int)std::min<uint64_t>(frames / core->rate, INT_MAX);
    }
    file_info_ = info_;
    core_  = std::move(core);
    path_  = path;
    ready_ = true;
    if (virt) {
        apply_virtual(info_, file_info_, vt, path);
        region_ = true;
        start_  = vt.start_frame;
        end_    = vt.end_frame;
        cur_.store(start_, std::memory_order_relaxed);
        if (start_ > 0) primedSeekAbs(start_);
    }
    return true;
}

bool LocalFileSource::openContinuing(const LocalFileSource& prev, const std::string& path) {
    if (!prev.ready_ || !prev.region_ || prev.end_ == 0 || !prev.core_) return false;
    cue::VirtualTrack vt;
    if (!cue::isCuePath(path) || !cue::resolve(path, vt) || !vt.playable) return false;
    if (vt.source != prev.info_.source_path) return false;     // another file
    if (vt.start_frame != prev.end_) return false;             // not the very next frame
    close();
    core_      = prev.core_;            // a second owner; the decoder itself is not touched
    file_info_ = prev.file_info_;
    apply_virtual(info_, file_info_, vt, path);
    path_      = path;
    region_    = true;
    shared_    = true;
    align_pending_ = true;
    start_     = vt.start_frame;
    end_       = vt.end_frame;
    cur_.store(start_, std::memory_order_relaxed);
    ready_     = true;
    return true;
}

void LocalFileSource::close() {
    if (ready_) {
        core_.reset();                  // the decoder goes with its last owner
        ready_ = false;
    }
    region_ = false; shared_ = false; align_pending_ = false;
    start_ = 0; end_ = 0;
    cur_.store(0, std::memory_order_relaxed);
}

uint32_t LocalFileSource::readFrames(float* dst, uint32_t frame_count) {
    if (!ready_) return 0;
    uint64_t got = 0;
    if (!region_) return (uint32_t)core_->read(dst, frame_count);
    // A region: never read past its end. A counter and a compare, nothing that
    // can block; a short return is the end of the track, per the contract.
    if (align_pending_) {
        // First read of a track that took over its predecessor's decoder. The
        // decoder stands at start_ whenever the predecessor played to its end,
        // which is the only way this source becomes the current one. If it
        // does not (a path nobody foresaw), put it there with the same raw
        // seek the repeat-one loop makes on this thread, rather than play the
        // wrong part of the file.
        align_pending_ = false;
        if (core_->cursor() != start_) core_->seek(start_);
    }
    const uint64_t cur = cur_.load(std::memory_order_relaxed);
    uint64_t want = frame_count;
    if (end_ != 0) {
        if (cur >= end_) return 0;
        if (end_ - cur < want) want = end_ - cur;
    }
    got = core_->read(dst, want);
    cur_.store(cur + got, std::memory_order_relaxed);
    return (uint32_t)got;
}

double LocalFileSource::positionSec() const {
    if (!ready_ || core_->rate == 0) return 0.0;
    if (region_) {
        const uint64_t cur = cur_.load(std::memory_order_relaxed);
        return cur > start_ ? (double)(cur - start_) / (double)core_->rate : 0.0;
    }
    return (double)core_->cursor() / (double)core_->rate;
}

void LocalFileSource::seekToFrame(uint64_t frame) {
    if (!ready_) return;
    if (region_) {
        uint64_t abs = start_ + frame;
        if (end_ != 0 && abs > end_) abs = end_;
        align_pending_ = false;
        core_->seek(abs);
        cur_.store(abs, std::memory_order_relaxed);
        return;
    }
    core_->seek(frame);
}

// Seek to an absolute frame of the file, landing a little before it and
// decode-discarding up to it, so a lossy codec's inter-frame state (the MP3 bit
// reservoir) is warm before audio resumes. Without this the first ~50-150ms
// after a seek decode without their reservoir context and come out garbled.
// Harmless for FLAC (it just discards a few already-clean frames). Runs while
// the device is stopped, so the few-ms extra decode is inaudible.
bool LocalFileSource::primedSeekAbs(uint64_t target) {
    core_->seek(target, 0.18);          // ~180 ms of context
    if (region_) {
        align_pending_ = false;
        cur_.store(target, std::memory_order_relaxed);
    }
    return true;
}

bool LocalFileSource::seekTo(double seconds) {
    if (!ready_ || core_->rate == 0) return false;
    const ma_uint32 rate = core_->rate;
    if (seconds < 0.0) seconds = 0.0;
    ma_uint64 frame = (ma_uint64)(seconds * (double)rate);
    if (region_) {
        // Seconds count from the start of the track, and a seek never leaves it.
        uint64_t abs = start_ + (uint64_t)frame;
        if (end_ != 0 && abs > end_) abs = end_;
        return primedSeekAbs(abs);
    }
    return primedSeekAbs((uint64_t)frame);
}
