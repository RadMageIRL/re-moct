#pragma once
#include <cstdint>
#include <memory>
#include <map>
#include <iosfwd>
#include <atomic>
#include "CdIdentity.h"
#include <functional>
#include <string>
#include <vector>
#include <unordered_map>
#include <cstddef>
#include <ctime>

struct TrackStats {
    int       play_count   = 0;
    std::time_t last_played = 0;  // unix timestamp, 0 = never
};

struct DigiConfig {
    std::string              last_dir;
    std::vector<std::string> playlist_paths;
    std::size_t              playlist_current = 0;
    // Since 1.7 the playlists are kept in files of their own (Playlists.h), and what stands
    // here is the first of them, so that an older version still finds it. The signature of
    // these rows is written with them. An older version drops it: rows without it, or with
    // one that does not fit, were written by an older version or by hand.
    std::string              playlist_sig;
    static std::string       playlistSignature(const std::vector<std::string>& paths);
    // The words of the CD tracks among playlist_paths (CdIdentity.h), by path. They
    // can not be read from anywhere while the disc is out of the drive.
    std::map<std::string, cdid::Note> cd_notes;

    // Last.fm scrobbling
    std::string              lastfm_key;       // API key (user-provided)
    std::string              lastfm_secret;    // shared secret (user-provided)
    std::string              lastfm_session;   // session key (obtained via auth)
    std::string              lastfm_user;      // username (from auth)
    std::string              lastfm_pending;   // in-flight auth token (survives restart)
    std::string              listenbrainz_token; // user token (listenbrainz.org/settings)
    std::string              listenbrainz_user;  // username (from validate-token)
    // Podcast Index search (slice 6) - user-supplied free credentials. Key stays
    // plaintext (not sensitive); secret goes through secret::protect like lastfm_secret.
    std::string              podcastindex_key;    // API key (user-provided)
    std::string              podcastindex_secret; // API secret (user-provided)
    float                    volume           = 1.0f;
    // Crossfade duration in seconds; 0 = off (the default - the MPD convention,
    // and the right one for gapless album listening). Clamped to [0, 30] on load.
    float                    crossfade_secs   = 0.0f;
    int                      repeat_mode      = 0;
    bool                     shuffle          = false;
    bool                     toast_enabled    = false;
    // EQ state
    bool  eq_enabled = false;
    // Bit-perfect playback: attempt an EXCLUSIVE output device at the file's own
    // format for LOSSLESS LOCAL FILES ONLY (.flac/.wv/.wav), and fall back to the
    // ordinary shared 44100/2 path on any mismatch. Config-only by design - no key
    // and no menu, set once like `library=`.
    //
    // Off by default, and on most hardware it will FALL BACK EVERY TIME: measured
    // 2026-08-12, all 11 WASAPI endpoints on the dev machine report native 48000
    // and none supports 44100, so a CD rip cannot reach the DAC at its own rate.
    // That is not a failure state - see docs/DESIGN-bit-perfect.md.
    bool  bit_perfect = false;
    float eq_gains[10] {};

    // Discord Rich Presence toggle (Ctrl+D)
    bool  discord_presence = false;

    // OS media control (osmedia-seam): publish now-playing to the OS media
    // surface (Windows SMTC / Linux MPRIS) and accept its transport keys /
    // scrubber. Default on; config-only toggle (no keybinding).
    bool  os_media_control = true;
    // CUE sheets. cue_hide_sources: a cue sheet stands for the audio it covers,
    // so the browser hides that audio and a folder add takes the sheet's tracks
    // instead. Off: folders are listed and added as before, the sheet is one
    // more row. cue_encoding: "auto", or the encoding of sheets that carry no
    // mark (utf-8, shift_jis, gbk, big5, euc-kr, windows-1251, windows-1252).
    bool        cue_hide_sources = false;
    std::string cue_encoding     = "auto";

    // ── Rip output (rip-format-select) ────────────────────────────────────
    // rip_formats is the DEFAULT selection only: it seeds the session's
    // format set once at startup; the modal's toggles are never written back.
    // Defaults must equal the pre-config literals (both formats, FLAC level
    // 5, LAME V0) so an absent/default config rips byte-identically.
    std::string rip_formats = "flac,mp3";  // comma-separated kRipFormats labels
    int         flac_level  = 5;           // FLAC compression 0-8
    std::string mp3         = "V0";        // LAME quality V0-V9 (VBR axis)
    bool        mp3_cbr     = false;       // MP3 mode: false = VBR (V-scale), true = CBR
    int         mp3_cbr_bitrate = 256000;  // MP3 CBR bitrate, snapped to {96,128,256,320}k
    int         opus_bitrate = 128000;     // Opus bitrate, 6000-510000 (= kOpusDefaultBitrate)
    bool        opus_vbr    = true;        // Opus mode: true = VBR (default), false = CBR
    std::string wavpack_mode = "normal";   // fast|normal|high|very_high (= kWavPackDefaultMode)
    bool        aac_vbr     = true;        // AAC/M4A mode: true = VBR ladder (default), false = CBR
    int         aac_vbr_level = 4;         // AAC VBR quality 1-5 (5 best; = kAacDefaultVbrLevel)
    int         aac_cbr_bitrate = 128000;  // AAC CBR bitrate, snapped to {96,128,256,320}k

    // ── Stream recording (stream-record R2 / encoder-bitrate-mode) ─────────
    // Session seeds only, like rip_formats - the [Rec] panel's toggles are
    // never written back. Recording carries its OWN quality set (rec_mp3 /
    // rec_opus_* below): the earlier "reuses the rip mp3 / opus_bitrate knobs"
    // invariant is intentionally retired so radio can be right-sized (Opus 96)
    // independently of a high-quality CD rip (V0).
    std::string rec_format = "opus";  // opus | mp3 | m4a | copy (single-select default;
                                      // copy = as-broadcast capture, slice B)
    std::string rec_mp3          = "V5";    // rec MP3 V-scale (right-sized default)
    bool        rec_mp3_cbr      = false;   // rec MP3 mode: false = VBR, true = CBR
    int         rec_mp3_cbr_bitrate = 256000; // rec MP3 CBR bitrate, snapped to ladder
    int         rec_opus_bitrate = 96000;   // rec Opus bitrate (right-sized default)
    bool        rec_opus_vbr     = true;    // rec Opus mode: true = VBR, false = CBR
    bool        rec_aac_vbr      = true;    // rec AAC/M4A mode: true = VBR, false = CBR
    int         rec_aac_vbr_level = 4;      // rec AAC VBR quality 1-5 (5 best)
    int         rec_aac_cbr_bitrate = 128000; // rec AAC CBR bitrate, snapped to ladder
    bool        rec_split  = true;    // split on metadata title change
    std::string rec_dir;              // "" = <music>/re-moct/recordings, resolved at record start
    // split-trim: hold acting on a title change by this many ms so the closing
    // cut keeps its outro. Signed by design; negative (lead) is RESERVED and
    // clamps to 0 until implemented (docs/split-trim-ad-aware-plan.md).
    int         split_offset_ms = 1200;
    // ad-aware: save (route non-song cuts to <Station>/ads/) | discard (do not
    // write them - trusts station metadata, the informed opt-in).
    std::string rec_ads = "save";

    // UI theme toggle (Ctrl+T): false = Classic, true = Awesome (rounded panels)
    bool  awesome_mode = false;
    int   awesome_theme = 0;   // index into kAwesomeThemes (Ctrl+T Awesome look; F8 cycles)
    // Spectrum style (F2): false = classic solid bars (default), true = 80s segmented
    // "LED" bars (stacked half-block segments, colour-by-height).
    bool  viz_led = false;
    bool  prefer_digital_stream = false;   // iHeart: try web-player (ad-reduced) rendition; raw broadcast otherwise
    bool  iheart_probe_minted   = false;   // probe: use a minted anonymous profileId on the digital handshake (deep-log A/B only)
    int   repin_mode            = 2;       // iHeart re-pin (F6): 0=off, 1=ad-escape (hard ad-evidence only), 2=hybrid (evidence or spot segments in the timed window; default), 3=timed (legacy duration-only - will thrash talk shows), 4=live-edge (browser-style: follow the live edge, drift-triggered, always current - twitchier on a laggy connection)

    // Nerd Font pane-title icons (Ctrl+N). Requires a Nerd Font terminal font.
    bool  nerd_icons = false;

    // ── [Library] (library slice 6) ──────────────────────────────────────────
    // The section itself. Default ON, which is the opposite of the crossfade key's
    // ruling and for a stated reason: crossfade defaulted off because it silently
    // changed how playback SOUNDS, whereas this changes nothing until the section is
    // opened. The scan trigger is first ENTRY, not startup, so a user who never opens
    // [Library] pays no scan, no index file and no worker thread - one extra browser
    // row is the entire cost. Off means the row is ABSENT, not present-and-inert: a
    // row that refuses to open is a dead end that then needs a message explaining a
    // feature the user turned off.
    bool        library = true;
    // The folder the library indexes. "" = CDRipper::musicRoot(), resolved at scan
    // start and never written back as a literal - the rec_dir convention exactly.
    // UNTRUSTED for path purposes: a user types this, so it is not guaranteed valid
    // UTF-8, and on Windows fs::path() throws on invalid UTF-8 (as does
    // fs::exists(s, ec), because the conversion runs before the code applies).
    // Slice 11: SEVERAL roots, persisted as repeated `library_root=` lines - the
    // idiom `podcast=` and `pod_ep=` already use for lists. Empty still means the OS
    // music folder, so an untouched config behaves exactly as it did, and a config
    // with one line yields a vector of one.
    std::vector<std::string> library_roots;

    // Follow the playing track: auto-move the playlist cursor to the playing row on
    // track change (F3). false = cursor stays where you left it (browse undisturbed).
    bool  follow_playing = true;

    // F9. true: a loaded audio CD is shown beside the playlist and leaves the playlist
    // alone. false: the old way, the disc replaces the playlist. Read when a disc is
    // loaded and at no other time, so changing it moves nothing. A missing key means
    // true, for those who upgrade as well.
    bool  cd_preserve_playlist = true;

    // Per-row filetype column in the playlist (F11): FLAC/MP3/... between title
    // and duration, MOC-style. Default off.
    bool  show_filetype = false;

    // Windows PDCursesMod wingui build ONLY: the GDI window owns its font (unlike
    // a terminal, where the font is the terminal's). This names the face used, so
    // box-drawing corners + viz blocks + Nerd icons render. Empty => the built-in
    // default ("JetBrainsMono NFM"). Any .ttf dropped in <exeDir>/fonts/ is loaded
    // process-privately at startup, so a bundled font need not be installed.
    std::string wingui_font;

    // Windows wingui build ONLY: the last GDI window size (grid rows x cols),
    // remembered across launches. We can't lean on PDCurses' own registry
    // persistence because we wipe that key each launch to keep our font choice
    // (see initWinguiFont), so we persist the size here instead. 0 => unset
    // (use the wingui default). Restored via resize_term() at startup.
    int wingui_cols = 0;
    int wingui_rows = 0;

    // Bookmarks: list of saved directory paths
    std::vector<std::string> bookmarks;

    // Recently played: list of track paths, most recent first, max 50
    std::vector<std::string> recent_tracks;
    static constexpr int     RECENT_MAX = 50;

    // Favourites: curated list of audio file paths, max 50, FIFO on overflow
    std::vector<std::string> fav_tracks;
    static constexpr int     FAV_MAX = 50;

    void addFavTrack(const std::string& path);
    void removeFavTrack(const std::string& path);
    bool isFav(const std::string& path) const;

    // Saved internet-radio stations (URLs), max 50, FIFO on overflow
    std::vector<std::string> radio_stations;
    // Optional friendly names keyed by station URL (parallel to radio_stations).
    // Absent entry => fall back to the URL-derived label. Persisted as a tab on
    // the station= line; backward-compatible with old name-less entries.
    std::unordered_map<std::string, std::string> radio_station_names;
    static constexpr int     RADIO_MAX = 50;
    void addRadioStation(const std::string& url, const std::string& name = "");
    void removeRadioStation(const std::string& url);
    bool isRadioStation(const std::string& url) const;
    std::string radioStationName(const std::string& url) const;   // "" if none

    // Subscribed podcast feeds (feed URLs, most-recent-first), max 50, FIFO on
    // overflow. Mirrors the radio storage shape. The side maps cache the show
    // title and feed-art URL so the [Podcasts] list renders without re-fetching;
    // both are refreshed on each successful feed fetch. Persisted plaintext as
    // "podcast=<url>\t<title>\t<art>" (podcast feeds are non-sensitive, same
    // category as radio/books; NOT routed through secret::protect).
    std::vector<std::string> podcast_feeds;
    std::unordered_map<std::string, std::string> podcast_feed_titles;
    std::unordered_map<std::string, std::string> podcast_feed_art;
    static constexpr int     PODCAST_MAX = 50;
    void addPodcastFeed(const std::string& url, const std::string& title = "",
                        const std::string& art = "");
    void removePodcastFeed(const std::string& url);
    bool isPodcastFeed(const std::string& url) const;
    std::string podcastFeedTitle(const std::string& url) const;   // "" if none
    std::string podcastFeedArt(const std::string& url) const;     // "" if none

    // Per-episode resume + played state (slice 3). Mirrors/extends audiobook_pos:
    // keyed by episode identity (guid/url/hash), value = resume seconds + a played
    // flag (audiobooks encode "finished" as pos 0; podcasts want an explicit flag so
    // "played" and "in-progress" are distinct states). Plaintext, non-sensitive,
    // stored one line each as "pod_ep=<id>\t<seconds>\t<played 0/1>". Uncapped (an
    // entry is tiny; slice 4+ may prune). "New" = the absence of a record.
    struct PodcastEpState { double pos = 0.0; bool played = false; };
    std::unordered_map<std::string, PodcastEpState> podcast_progress;
    double podcastEpisodePos(const std::string& id) const;      // 0 if none
    bool   podcastEpisodePlayed(const std::string& id) const;   // false if none
    void   setPodcastEpisodePos(const std::string& id, double sec);
    void   setPodcastEpisodePlayed(const std::string& id, bool played);

    // Audiobooks: curated book paths (most-recent-first) + per-book resume
    // position in seconds. Mirrors the radio storage shape (list + side map).
    std::vector<std::string> audiobooks;
    std::unordered_map<std::string, double> audiobook_pos;
    static constexpr int     BOOKS_MAX = 200;
    void   addAudiobook(const std::string& path);
    void   removeAudiobook(const std::string& path);
    bool   isSavedBook(const std::string& path) const;
    void   setBookPos(const std::string& path, double sec);
    double bookPos(const std::string& path) const;   // 0.0 if none

    // Per-track play statistics keyed by file path
    std::unordered_map<std::string, TrackStats> track_stats;
    static constexpr int STATS_MAX = 5000;  // cap to avoid unbounded growth

    void addRecentTrack(const std::string& path);
    void recordPlay(const std::string& path);   // increment count + timestamp
    std::uint64_t plays_counted = 0;            // since the start, not in the file: tells the engine that there is something to write

    // ── Stat-key normalisation (library slice 13) ────────────────────────────
    //
    // recordPlay used to key on whatever path the playlist entry happened to hold,
    // and those disagree on case depending on how the file was added - browser,
    // loaded .m3u, favourite, bookmark, [Recent]. MEASURED on the reference config:
    // 241 of 295 keys had a lowercase drive letter and 54 an uppercase one, and 17
    // files held TWO entries with their play counts split between them.
    //
    // recordPlay now normalises on write so new plays cannot re-split, and load()
    // merges what is already stored so the existing pairs are repaired. They are
    // different jobs and neither alone is sufficient - one prevents, one fixes.
    //
    // Returns the number of entries that merged away, so the caller can say so once.
    // ZERO on Linux by construction, not by an #ifdef: the fold is the identity
    // there, so it groups only byte-identical keys, and those cannot be duplicates
    // in a map. Two paths differing in case on Linux are two different files.
    std::size_t mergeStatKeys();
    // Set by load() when a merge actually changed something, so the UI can report it
    // once. Not persisted.
    std::size_t stats_merged = 0;
    // Whether ANY stat key changed shape, which is a broader condition than merging:
    // a key folding from uppercase to lowercase with no collision merges nothing and
    // still rewrites the file. The BACKUP is keyed on this.
    bool stats_keys_rewritten = false;

    static std::string configPath();
    static std::string themePath();
    void load();
    // Writes the file: what this process changed since it last agreed with the
    // file goes in, what another process of this user wrote meanwhile stays
    // (SettingsMerge.h). When nobody else wrote, the file is written whole, as it
    // always was. Under a lock that every process takes.
    // Copies what lives outside this struct (volume, playlist, ...) into it. Called before
    // each save, so that no save writes the values of the start over the present ones.
    std::function<void()> before_save;
    void save() const;

    // ── More than one process (experimental-detachengine, step F2c) ─────────
    // True for an interface that is attached to an engine in another process: it
    // never writes what the engine owns (rows, volume, equaliser, play counts).
    bool attached_client = false;
    // Somebody else changed the file: read it at the next adopt(). Any thread.
    void poke() { poked_->store(true); }
    // Take over what others wrote, keeping what was changed here and not saved
    // yet. True when anything was read. For a moment when nothing holds a
    // reference into these lists: the top of a loop.
    bool adopt();
    // Something was changed here and not saved. (The interface notes a recent
    // track or a book in memory and leaves the writing to the end of the run; in
    // the engine's own process the engine sees it there. An attached interface
    // has to write it, or the engine never learns of it.)
    bool unsaved() const { return known_ && serialize() != base_; }
    // How often this process wrote the file. Any thread.
    std::uint64_t saves() const { return saves_->load(); }

private:
    std::string serialize() const;                 // the whole file as this process would write it
    void        parse(std::istream& in);           // the reverse
    std::string protectedLine(const char* key, const std::string& plain) const;
    // The last text of the file that this process read or wrote, what it had
    // itself at that moment, and whether the file has moved on since.
    mutable std::string seen_, base_;
    mutable bool        known_ = false;            // it has read or written the file at all
    mutable bool        behind_ = false;           // the file holds changes of others that are not taken over yet
    // A protected secret as it stands in the file. Protecting the same secret
    // again gives other bytes (Windows); an unchanged one keeps the ones it has.
    struct Blob { std::string plain, blob; };
    mutable std::map<std::string, Blob> blobs_;
    std::shared_ptr<std::atomic<std::uint64_t>> saves_ = std::make_shared<std::atomic<std::uint64_t>>(0);
    std::shared_ptr<std::atomic<bool>> poked_ = std::make_shared<std::atomic<bool>>(false);   // (shared, so that the struct can be copied)
};
