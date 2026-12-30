#include "AppIdentity.h"   // the names of this (experimental) build
#include "Config.h"
#include "StringUtils.h"
#include "AwesomeThemes.h"   // kNumAwesomeThemes for clamping awesome_theme on load
#include "SettingsMerge.h"   // more than one process, one file
#include "SecretStore.h"     // secret-at-rest: protect()/unprotect() the sensitive fields
// libidx::detail::foldPathKey - THE path-identity rule, and its third user after the
// slice-10 play-stat join and the slice-11 root comparison. A third path-equality
// rule is the defect class BrowserPins.h and PaneScroll.h both exist to end.
//
// HEADER-ONLY AND DEPENDENCY-FREE, which is why this include is safe here. The
// secret-at-rest slice broke every test linking Config.cpp by giving this TU a new
// dependency with a .cpp behind it; LibraryIndex.h has no .cpp and no library, so it
// cannot repeat that. The test targets are built as part of the gate rather than
// assumed to be fine.
#include "LibraryIndex.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <thread>
#include <algorithm>
#include <filesystem>
#include <system_error>
#include <ctime>

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#else
#  include <cerrno>
#  include <fcntl.h>
#  include <sys/file.h>
#  include <unistd.h>
#endif

namespace fs = std::filesystem;

std::string DigiConfig::configPath() {
    std::string base;
#ifdef _WIN32
    char buf[MAX_PATH] = {};
    DWORD len = GetEnvironmentVariableA("APPDATA", buf, MAX_PATH);
    base = (len > 0 && len < MAX_PATH) ? std::string(buf) + "\\" REMOCT_APP_DIR : ".";
#else
    const char* home = getenv("HOME");
    base = home ? std::string(home) + "/.config/" REMOCT_APP_DIR : ".";
#endif
    try { fs::create_directories(base); } catch (...) {}
    return base + "/remoct.conf";
}

std::string DigiConfig::themePath() {
    // Same directory as remoct.conf; swap the filename. Mirrors the dir logic
    // in configPath() rather than refactoring it, to keep this a surgical add.
    std::string base;
#ifdef _WIN32
    char buf[MAX_PATH] = {};
    DWORD len = GetEnvironmentVariableA("APPDATA", buf, MAX_PATH);
    base = (len > 0 && len < MAX_PATH) ? std::string(buf) + "\\" REMOCT_APP_DIR : ".";
#else
    const char* home = getenv("HOME");
    base = home ? std::string(home) + "/.config/" REMOCT_APP_DIR : ".";
#endif
    try { fs::create_directories(base); } catch (...) {}
    return base + "/theme.conf";
}

void DigiConfig::addRecentTrack(const std::string& path) {
    // Never store CD audio tracks in recent list - hardware paths are volatile
    if (isCDTrackPath(path)) return;
    recent_tracks.erase(
        std::remove(recent_tracks.begin(), recent_tracks.end(), path),
        recent_tracks.end());
    recent_tracks.insert(recent_tracks.begin(), path);
    if ((int)recent_tracks.size() > RECENT_MAX)
        recent_tracks.resize((size_t)RECENT_MAX);
}

void DigiConfig::addFavTrack(const std::string& path) {
    // Audio files only - no CD paths, no dirs
    if (isCDTrackPath(path)) return;
    if (path.empty()) return;
    // Deduplicate - move to front if already present
    removeFavTrack(path);
    fav_tracks.insert(fav_tracks.begin(), path);
    // FIFO: drop oldest when over limit
    if ((int)fav_tracks.size() > FAV_MAX)
        fav_tracks.resize((size_t)FAV_MAX);
}

void DigiConfig::removeFavTrack(const std::string& path) {
    fav_tracks.erase(
        std::remove(fav_tracks.begin(), fav_tracks.end(), path),
        fav_tracks.end());
}

bool DigiConfig::isFav(const std::string& path) const {
    return std::find(fav_tracks.begin(), fav_tracks.end(), path) != fav_tracks.end();
}

void DigiConfig::addRadioStation(const std::string& url, const std::string& name) {
    // Preserve an existing stored name when re-added without one (e.g. replaying a
    // saved station), but let a non-empty name overwrite (rename). removeRadioStation
    // clears the map entry, so capture the name to keep before removing.
    std::string keep = name;
    if (keep.empty()) {
        auto it = radio_station_names.find(url);
        if (it != radio_station_names.end()) keep = it->second;
    }
    removeRadioStation(url);
    radio_stations.insert(radio_stations.begin(), url);
    if (!keep.empty()) radio_station_names[url] = keep;
    if ((int)radio_stations.size() > RADIO_MAX) {
        // Prune names for any URLs dropped off the FIFO tail.
        for (size_t i = (size_t)RADIO_MAX; i < radio_stations.size(); ++i)
            radio_station_names.erase(radio_stations[i]);
        radio_stations.resize((size_t)RADIO_MAX);
    }
}

void DigiConfig::removeRadioStation(const std::string& url) {
    radio_stations.erase(
        std::remove(radio_stations.begin(), radio_stations.end(), url),
        radio_stations.end());
    radio_station_names.erase(url);
}

bool DigiConfig::isRadioStation(const std::string& url) const {
    return std::find(radio_stations.begin(), radio_stations.end(), url) != radio_stations.end();
}

std::string DigiConfig::radioStationName(const std::string& url) const {
    auto it = radio_station_names.find(url);
    return it != radio_station_names.end() ? it->second : std::string();
}

void DigiConfig::addPodcastFeed(const std::string& url, const std::string& title,
                                const std::string& art) {
    if (url.empty()) return;
    std::string keep_title = title, keep_art = art;
    if (keep_title.empty()) {                     // preserve cached title on a nameless re-add
        auto it = podcast_feed_titles.find(url);
        if (it != podcast_feed_titles.end()) keep_title = it->second;
    }
    if (keep_art.empty()) {                        // preserve cached art likewise
        auto it = podcast_feed_art.find(url);
        if (it != podcast_feed_art.end()) keep_art = it->second;
    }
    removePodcastFeed(url);                         // dedup
    podcast_feeds.insert(podcast_feeds.begin(), url);   // most-recent-first
    if (!keep_title.empty()) podcast_feed_titles[url] = keep_title;
    if (!keep_art.empty())   podcast_feed_art[url]    = keep_art;
    if ((int)podcast_feeds.size() > PODCAST_MAX) {
        for (size_t i = (size_t)PODCAST_MAX; i < podcast_feeds.size(); ++i) {
            podcast_feed_titles.erase(podcast_feeds[i]);   // prune dropped side-map entries
            podcast_feed_art.erase(podcast_feeds[i]);
        }
        podcast_feeds.resize((size_t)PODCAST_MAX);         // FIFO-evict the tail
    }
}

void DigiConfig::removePodcastFeed(const std::string& url) {
    podcast_feeds.erase(
        std::remove(podcast_feeds.begin(), podcast_feeds.end(), url),
        podcast_feeds.end());
    podcast_feed_titles.erase(url);
    podcast_feed_art.erase(url);
}

bool DigiConfig::isPodcastFeed(const std::string& url) const {
    return std::find(podcast_feeds.begin(), podcast_feeds.end(), url) != podcast_feeds.end();
}

std::string DigiConfig::podcastFeedTitle(const std::string& url) const {
    auto it = podcast_feed_titles.find(url);
    return it != podcast_feed_titles.end() ? it->second : std::string();
}

std::string DigiConfig::podcastFeedArt(const std::string& url) const {
    auto it = podcast_feed_art.find(url);
    return it != podcast_feed_art.end() ? it->second : std::string();
}

double DigiConfig::podcastEpisodePos(const std::string& id) const {
    auto it = podcast_progress.find(id);
    return it != podcast_progress.end() ? it->second.pos : 0.0;
}

bool DigiConfig::podcastEpisodePlayed(const std::string& id) const {
    auto it = podcast_progress.find(id);
    return it != podcast_progress.end() ? it->second.played : false;
}

void DigiConfig::setPodcastEpisodePos(const std::string& id, double sec) {
    if (id.empty()) return;
    if (sec < 0) sec = 0;
    podcast_progress[id].pos = sec;
}

void DigiConfig::setPodcastEpisodePlayed(const std::string& id, bool played) {
    if (id.empty()) return;
    podcast_progress[id].played = played;
}

void DigiConfig::addAudiobook(const std::string& path) {
    if (path.empty() || isCDTrackPath(path)) return;
    double keep = bookPos(path);                 // preserve resume across re-add
    removeAudiobook(path);                        // dedup (also clears pos)
    audiobooks.insert(audiobooks.begin(), path);
    if (keep > 0) audiobook_pos[path] = keep;
    if ((int)audiobooks.size() > BOOKS_MAX) {
        for (size_t i = (size_t)BOOKS_MAX; i < audiobooks.size(); ++i)
            audiobook_pos.erase(audiobooks[i]);
        audiobooks.resize((size_t)BOOKS_MAX);
    }
}

void DigiConfig::removeAudiobook(const std::string& path) {
    audiobooks.erase(std::remove(audiobooks.begin(), audiobooks.end(), path),
                     audiobooks.end());
    audiobook_pos.erase(path);
}

bool DigiConfig::isSavedBook(const std::string& path) const {
    return std::find(audiobooks.begin(), audiobooks.end(), path) != audiobooks.end();
}

void DigiConfig::setBookPos(const std::string& path, double sec) {
    if (path.empty()) return;
    if (sec < 0) sec = 0;
    audiobook_pos[path] = sec;
}

double DigiConfig::bookPos(const std::string& path) const {
    auto it = audiobook_pos.find(path);
    return it != audiobook_pos.end() ? it->second : 0.0;
}

void DigiConfig::recordPlay(const std::string& path) {
    if (path.empty()) return;
    if (isCDTrackPath(path)) return;  // CD tracks are volatile - never record stats
    // NORMALISED (slice 13). Keying on the raw path is what split 17 files' counts
    // across two entries: the same file reached from the browser and from a loaded
    // .m3u produced differently-cased keys, and each accumulated separately.
    ++plays_counted;
    auto& s = track_stats[libidx::detail::foldPathKey(path)];
    ++s.play_count;
    s.last_played = std::time(nullptr);
}

// Merge stat entries whose keys name the same file. Returns how many entries merged
// away - 0 when there was nothing to do, which is also the Linux answer always.
//
// play_count SUMS: a merge that picked one entry would silently lose plays, and on
// the reference config the totals are 3901 before and 3901 after, measured.
// last_played takes the MAXIMUM, because it is not additive - the file was last
// played at the later of the two times.
//
// IDEMPOTENT. Folding an already-folded key returns it unchanged and a group of one
// sums to itself, so a second run is a no-op.
//
// NOTHING IS DROPPED. Not keys naming files that no longer exist, not keys outside
// any library root. This is a RENAME of the key, not a garbage collection: a stats
// file records what the user played, and deciding on their behalf that some of it no
// longer counts is not a thing they could undo.
std::size_t DigiConfig::mergeStatKeys() {
    stats_keys_rewritten = false;
    if (track_stats.empty()) return 0;

    std::unordered_map<std::string, TrackStats> merged;
    merged.reserve(track_stats.size());
    for (const auto& kv : track_stats) {
        const std::string key = libidx::detail::foldPathKey(kv.first);
        // MERGING AND RENAMING ARE DIFFERENT EVENTS. 54 uppercase keys folding to
        // lowercase with no collision merges nothing, but every one of them is
        // rewritten and the saved file changes - so the backup has to be keyed on
        // this, not on the merge count.
        if (key != kv.first) stats_keys_rewritten = true;
        TrackStats& t = merged[key];
        t.play_count += kv.second.play_count;
        if (kv.second.last_played > t.last_played) t.last_played = kv.second.last_played;
    }
    const std::size_t removed = track_stats.size() - merged.size();
    track_stats = std::move(merged);
    return removed;
}

namespace {
// Held while the settings file is read and written again, by every process of
// this user that does so. Never waited for longer than three seconds: a save
// that can not have the lock is made without it, as every save used to be.
class SettingsLock {
public:
    explicit SettingsLock(const std::string& file) {
#ifdef _WIN32
        unsigned long long h = 1469598103934665603ull;
        for (unsigned char ch : file) { h ^= static_cast<unsigned char>(std::tolower(ch)); h *= 1099511628211ull; }
        const std::wstring name = L"Local\\remoct-settings-" + std::to_wstring(h);
        m_ = CreateMutexW(nullptr, FALSE, name.c_str());
        if (m_) { const DWORD r = WaitForSingleObject(m_, 3000); held_ = r == WAIT_OBJECT_0 || r == WAIT_ABANDONED; }
#else
        // The folder itself is locked, so that no further file appears in it.
        fd_ = ::open(fs::path(file).parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        for (int i = 0; fd_ >= 0 && i < 300 && !held_; ++i) {
            if (::flock(fd_, LOCK_EX | LOCK_NB) == 0) held_ = true;
            else if (errno == EWOULDBLOCK || errno == EINTR) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            else break;
        }
#endif
    }
    ~SettingsLock() {
#ifdef _WIN32
        if (held_) ReleaseMutex(m_);
        if (m_) CloseHandle(m_);
#else
        if (fd_ >= 0) ::close(fd_);              // gives the lock up
#endif
    }
    SettingsLock(const SettingsLock&) = delete; SettingsLock& operator=(const SettingsLock&) = delete;
private:
#ifdef _WIN32
    HANDLE m_ = nullptr;
#else
    int fd_ = -1;
#endif
    bool held_ = false;
};

#ifdef _WIN32
// Somebody has the file open for a moment: another process, a virus scanner, a backup.
bool busyFile() {
    const DWORD e = GetLastError();
    return e == ERROR_SHARING_VIOLATION || e == ERROR_ACCESS_DENIED || e == ERROR_LOCK_VIOLATION;
}
constexpr int BUSY_TRIES = 100;                          // of 10 ms
#endif

bool readWhole(const std::string& file, std::string& out) {
#ifdef _WIN32
    // Opened so that it does not stand in the way of a process that replaces the file.
    HANDLE h = INVALID_HANDLE_VALUE;
    for (int i = 0; i < BUSY_TRIES; ++i) {
        h = CreateFileA(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE || !busyFile()) break;
        Sleep(10);
    }
    if (h == INVALID_HANDLE_VALUE) return false;
    out.clear();
    char  buf[16384];
    DWORD n = 0;
    while (ReadFile(h, buf, sizeof buf, &n, nullptr) && n > 0) out.append(buf, n);
    CloseHandle(h);
    return true;
#else
    std::ifstream f(file, std::ios::binary);
    if (!f) return false;
    std::ostringstream o; o << f.rdbuf();
    out = o.str();
    return true;
#endif
}
} // namespace
std::string DigiConfig::playlistSignature(const std::vector<std::string>& paths) {
    std::uint64_t h = 1469598103934665603ull;            // FNV-1a
    auto add = [&](unsigned char c) { h = (h ^ c) * 1099511628211ull; };
    for (const std::string& p : paths) {
        for (char c : p) add(c == '\r' || c == '\n' ? ' ' : (unsigned char)c);      // as save() writes it
        add('\n');
    }
    char hex[17]; std::snprintf(hex, sizeof hex, "%016llx", (unsigned long long)h);
    return hex;
}

void DigiConfig::load() {
    std::string text;
    if (!readWhole(configPath(), text)) return;
    std::istringstream in(text);
    parse(in);
    seen_ = std::move(text); base_ = serialize(); known_ = true; behind_ = false;
}

bool DigiConfig::adopt() {
    if (!poked_->exchange(false) && !behind_) return false;
    std::string theirs;
    if (!known_ || !readWhole(configPath(), theirs)) return false;
    if (theirs == seen_ && !behind_) return false;
    const std::string merged = settingsmerge::merge(base_, serialize(), theirs, attached_client);
    // Written only when they are set, so a line that is gone means "not set".
    rec_dir.clear(); wingui_cols = wingui_rows = 0;
    lastfm_key.clear(); lastfm_secret.clear(); lastfm_session.clear(); lastfm_user.clear(); lastfm_pending.clear();
    listenbrainz_token.clear(); listenbrainz_user.clear(); podcastindex_key.clear(); podcastindex_secret.clear();
    std::istringstream in(merged);
    parse(in);
    // What was changed here and not written yet is still to be written: the base
    // is the file's state, read the way this process reads it.
    DigiConfig as_file;
    std::istringstream file(theirs);
    as_file.parse(file);
    as_file.blobs_ = blobs_;
    base_ = as_file.serialize();
    seen_ = std::move(theirs); behind_ = false;
    return true;
}

// One line of a protected secret. An unchanged secret keeps the bytes it has.
std::string DigiConfig::protectedLine(const char* key, const std::string& plain) const {
    Blob& b = blobs_[key];
    if (b.blob.empty() || b.plain != plain) { b.plain = plain; b.blob = secret::protect(plain); }
    return std::string(key) + "=" + b.blob + "\n";
}

void DigiConfig::parse(std::istream& f) {
    playlist_paths.clear();
    playlist_sig.clear();
    cd_notes.clear();
    bookmarks.clear();
    fav_tracks.clear();
    radio_stations.clear();
    radio_station_names.clear();
    library_roots.clear();      // repeated key: appends on parse, so it must start empty
    podcast_feeds.clear();
    podcast_feed_titles.clear();
    podcast_feed_art.clear();
    podcast_progress.clear();
    recent_tracks.clear();
    track_stats.clear();
    audiobooks.clear();
    audiobook_pos.clear();

    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = line.substr(0, eq);
        std::string val = line.substr(eq + 1);
        if (!val.empty() && val.back() == '\r') val.pop_back();

        if      (key == "last_dir")         last_dir          = val;
        else if (key == "playlist_current") try { playlist_current = (std::size_t)std::stoul(val); } catch (...) {}
        else if (key == "volume")           try { volume          = std::stof(val); } catch (...) {}
        else if (key == "crossfade")        try { crossfade_secs  = std::stof(val); } catch (...) {}
        else if (key == "repeat_mode")      try { repeat_mode      = std::stoi(val); } catch (...) {}
        else if (key == "shuffle")          shuffle           = (val == "1");
        else if (key == "toast_enabled")    toast_enabled     = (val == "1");
        else if (key == "eq_enabled")       eq_enabled        = (val == "1");
        else if (key == "bit_perfect")      bit_perfect       = (val == "1");
        else if (key == "discord_presence") discord_presence  = (val == "1");
        else if (key == "os_media_control") os_media_control   = (val != "0");
        else if (key == "cue_hide_sources") cue_hide_sources   = (val == "1");
        else if (key == "cue_encoding")     cue_encoding       = val.empty() ? "auto" : val;
        else if (key == "awesome_mode")      awesome_mode       = (val == "1");
        else if (key == "viz_led")            viz_led            = (val == "1");
        else if (key == "awesome_theme")     try { awesome_theme = std::stoi(val); } catch (...) {}
        else if (key == "prefer_digital_stream") prefer_digital_stream = (val == "1");
        else if (key == "iheart_probe_minted")   iheart_probe_minted   = (val == "1");
        else if (key == "repin_mode2")           try { repin_mode = std::clamp(std::stoi(val), 0, 4); } catch (...) {}
        // Legacy key (pre-1.3.1 mode set): 0 off -> 0 off; 1 on and 2 smart both migrate
        // to 2 hybrid (the F6 modes were renamed by what makes them fire; nobody should
        // land on the near-inert ad-escape by accident). Saved back as repin_mode2 only,
        // so the migration is one-shot.
        else if (key == "repin_mode")            try { int v = std::clamp(std::stoi(val), 0, 2); repin_mode = (v == 0) ? 0 : 2; } catch (...) {}
        else if (key == "nerd_icons")         nerd_icons         = (val == "1");
        // Library slice 6. An ABSENT key leaves the default (on), so an existing
        // config gains the section; "library=0" is how a folder-player user opts out.
        else if (key == "library")            library            = (val == "1");
        // Repeated: each line APPENDS. An empty value is ignored rather than stored,
        // so a stray "library_root=" cannot become a root that resolves to nothing.
        else if (key == "library_root")     { if (!val.empty()) library_roots.push_back(val); }
        else if (key == "follow_playing")     follow_playing     = (val == "1");
        else if (key == "cd_preserve_playlist") cd_preserve_playlist = (val != "0");
        else if (key == "show_filetype")      show_filetype      = (val == "1");
        else if (key == "rip_formats")        rip_formats        = val;
        else if (key == "opus_bitrate")       try { opus_bitrate = std::clamp(std::stoi(val), 6000, 510000); } catch (...) {}
        else if (key == "wavpack_mode") {
            if (val == "fast" || val == "normal" || val == "high" || val == "very_high")
                wavpack_mode = val;
        }
        else if (key == "flac_level")         try { flac_level = std::clamp(std::stoi(val), 0, 8); } catch (...) {}
        else if (key == "mp3") {
            // Accept V0-V9 (case-insensitive); anything else keeps the default.
            if (val.size() == 2 && (val[0] == 'V' || val[0] == 'v') &&
                val[1] >= '0' && val[1] <= '9')
                mp3 = std::string("V") + val[1];
        }
        else if (key == "mp3_cbr")            mp3_cbr            = (val == "1");
        else if (key == "mp3_cbr_bitrate")    try { mp3_cbr_bitrate = std::clamp(std::stoi(val), 6000, 510000); } catch (...) {}
        else if (key == "opus_vbr")           opus_vbr           = (val != "0");
        else if (key == "aac_vbr")            aac_vbr            = (val != "0");
        else if (key == "aac_vbr_level")      try { aac_vbr_level = std::clamp(std::stoi(val), 1, 5); } catch (...) {}
        else if (key == "aac_cbr_bitrate")    try { aac_cbr_bitrate = std::clamp(std::stoi(val), 6000, 510000); } catch (...) {}
        else if (key == "rec_format") {
            // Lossy re-encode or the slice-B copy mode; anything else keeps opus.
            if (val == "opus" || val == "mp3" || val == "m4a" || val == "copy") rec_format = val;
        }
        else if (key == "rec_mp3") {
            if (val.size() == 2 && (val[0] == 'V' || val[0] == 'v') &&
                val[1] >= '0' && val[1] <= '9')
                rec_mp3 = std::string("V") + val[1];
        }
        else if (key == "rec_mp3_cbr")        rec_mp3_cbr        = (val == "1");
        else if (key == "rec_mp3_cbr_bitrate") try { rec_mp3_cbr_bitrate = std::clamp(std::stoi(val), 6000, 510000); } catch (...) {}
        else if (key == "rec_opus_bitrate")   try { rec_opus_bitrate = std::clamp(std::stoi(val), 6000, 510000); } catch (...) {}
        else if (key == "rec_opus_vbr")       rec_opus_vbr       = (val != "0");
        else if (key == "rec_aac_vbr")        rec_aac_vbr        = (val != "0");
        else if (key == "rec_aac_vbr_level")  try { rec_aac_vbr_level = std::clamp(std::stoi(val), 1, 5); } catch (...) {}
        else if (key == "rec_aac_cbr_bitrate") try { rec_aac_cbr_bitrate = std::clamp(std::stoi(val), 6000, 510000); } catch (...) {}
        else if (key == "rec_split")          rec_split          = (val == "1");
        else if (key == "rec_dir")            rec_dir            = val;
        else if (key == "split_offset_ms")    try { split_offset_ms = std::clamp(std::stoi(val), -5000, 5000); } catch (...) {}
        else if (key == "rec_ads") {
            if (val == "save" || val == "discard") rec_ads = val;
        }
        else if (key == "wingui_font")        wingui_font        = val;
        else if (key == "wingui_cols")        try { wingui_cols = std::stoi(val); } catch (...) {}
        else if (key == "wingui_rows")        try { wingui_rows = std::stoi(val); } catch (...) {}
        // secret-at-rest: the four sensitive fields are stored protected (DPAPI on
        // Windows, machine-salt obfuscation on Linux) with a self-describing prefix.
        // unprotect() passes legacy plaintext through unchanged and yields "" (empty
        // -> re-auth) on a foreign/corrupt value. lastfm-key and the *-user fields
        // stay plaintext (low value, keeps the conf debuggable).
        else if (key == "lastfm-key")       lastfm_key        = val;
        else if (key == "lastfm-secret")    { lastfm_secret     = secret::unprotect(val).value_or(""); if (secret::isProtected(val)) blobs_[key] = { lastfm_secret, val }; }
        else if (key == "lastfm-session")   { lastfm_session    = secret::unprotect(val).value_or(""); if (secret::isProtected(val)) blobs_[key] = { lastfm_session, val }; }
        else if (key == "lastfm-user")      lastfm_user       = val;
        else if (key == "lastfm-pending")   { lastfm_pending    = secret::unprotect(val).value_or(""); if (secret::isProtected(val)) blobs_[key] = { lastfm_pending, val }; }
        else if (key == "lb-token")          { listenbrainz_token = secret::unprotect(val).value_or(""); if (secret::isProtected(val)) blobs_[key] = { listenbrainz_token, val }; }
        else if (key == "lb-user")           listenbrainz_user  = val;
        else if (key == "podcastindex-key")    podcastindex_key    = val;
        else if (key == "podcastindex-secret") { podcastindex_secret = secret::unprotect(val).value_or(""); if (secret::isProtected(val)) blobs_[key] = { podcastindex_secret, val }; }
        else if (key.substr(0,3) == "eq_" && key.size() == 4) {
            int b = key[3] - '0';
            if (b >= 0 && b <= 9) try { eq_gains[b] = std::stof(val); } catch (...) {}
        }
        else if (key == "track")    playlist_paths.push_back(val);
        else if (key == "playlist_sig") playlist_sig = val;
        else if (key == "cdtrack") {
            // cdtrack=<path>\t<seconds>\t<assumed>\t<artist>\t<title>\t<album>
            std::vector<std::string> part(1);
            for (char c : val) { if (c == '\t' && part.size() < 6) part.emplace_back(); else part.back() += c; }
            if (part.size() == 6 && cdid::isPath(part[0])) {
                cdid::Note n;
                try { n.duration_sec = std::max(0, std::stoi(part[1])); } catch (...) {}
                n.assumed = part[2] != "0";
                n.artist = part[3]; n.title = part[4]; n.album = part[5];
                cd_notes[part[0]] = n;
            }
        }
        else if (key == "bookmark") bookmarks.push_back(val);
        else if (key == "fav") {
            if (!isCDTrackPath(val) && !val.empty())
                fav_tracks.push_back(val);
        }
        else if (key == "station") {
            if (!val.empty()) {
                // Optional friendly name after a tab: "station=<url>\t<name>".
                // Old name-less lines parse with tab==npos => name stays empty.
                std::string surl = val, sname;
                auto tab = val.find('\t');
                if (tab != std::string::npos) {
                    surl  = val.substr(0, tab);
                    sname = val.substr(tab + 1);
                }
                if (!surl.empty()) {
                    radio_stations.push_back(surl);
                    if (!sname.empty()) radio_station_names[surl] = sname;
                }
            }
        }
        else if (key == "podcast") {
            if (!val.empty()) {
                // "podcast=<url>\t<title>\t<art>". Missing trailing fields (older
                // or title-less lines) parse with tab==npos => stay empty.
                std::string purl = val, ptitle, part;
                auto t1 = val.find('\t');
                if (t1 != std::string::npos) {
                    purl = val.substr(0, t1);
                    std::string rest = val.substr(t1 + 1);
                    auto t2 = rest.find('\t');
                    if (t2 != std::string::npos) {
                        ptitle = rest.substr(0, t2);
                        part   = rest.substr(t2 + 1);
                    } else {
                        ptitle = rest;
                    }
                }
                if (!purl.empty()) {
                    podcast_feeds.push_back(purl);
                    if (!ptitle.empty()) podcast_feed_titles[purl] = ptitle;
                    if (!part.empty())   podcast_feed_art[purl]    = part;
                }
            }
        }
        else if (key == "pod_ep") {
            // "pod_ep=<id>\t<seconds>\t<played 0/1>". Older/shorter lines (missing
            // trailing fields) parse with those fields defaulted.
            if (!val.empty()) {
                std::string id = val; double pos = 0.0; bool played = false;
                auto t1 = val.find('\t');
                if (t1 != std::string::npos) {
                    id = val.substr(0, t1);
                    std::string rest = val.substr(t1 + 1);
                    auto t2 = rest.find('\t');
                    std::string ps = (t2 == std::string::npos) ? rest : rest.substr(0, t2);
                    try { pos = std::stod(ps); } catch (...) { pos = 0.0; }
                    if (t2 != std::string::npos) played = (rest.substr(t2 + 1) == "1");
                }
                if (!id.empty()) {
                    podcast_progress[id].pos    = pos;
                    podcast_progress[id].played = played;
                }
            }
        }
        else if (key == "recent") {
            // Silently drop any CD paths that leaked into a pre-fix config
            if (!isCDTrackPath(val)) recent_tracks.push_back(val);
        }
        else if (key == "book") {
            // Format: book=path|resume_seconds  (| is illegal in Windows paths)
            std::string bpath = val; double bpos = 0.0;
            auto bar = val.rfind('|');
            if (bar != std::string::npos) {
                bpath = val.substr(0, bar);
                try { bpos = std::stod(val.substr(bar + 1)); } catch (...) { bpos = 0.0; }
            }
            if (!bpath.empty() && !isCDTrackPath(bpath)) {
                audiobooks.push_back(bpath);
                if (bpos > 0) audiobook_pos[bpath] = bpos;
            }
        }
        else if (key == "stat") {
            // Format: stat=path|count|timestamp
            auto p1 = val.rfind('|');
            if (p1 == std::string::npos) continue;
            auto p2 = val.rfind('|', p1 - 1);
            if (p2 == std::string::npos) continue;
            std::string tpath = val.substr(0, p2);
            // Silently drop any CD stat entries from pre-fix configs
            if (isCDTrackPath(tpath)) continue;
            try {
                int count = std::stoi(val.substr(p2 + 1, p1 - p2 - 1));
                std::time_t ts = (std::time_t)std::stoll(val.substr(p1 + 1));
                track_stats[tpath] = { count, ts };
            } catch (...) {}
        }
    }

    volume      = std::max(0.0f, std::min(2.0f, volume));
    // 0 = off; a fade longer than 30s is a config typo, not a wish. (NaN from a
    // malformed value falls to 0 here: both comparisons are false against NaN.)
    crossfade_secs = std::max(0.0f, std::min(30.0f, crossfade_secs));
    repeat_mode = std::max(0, std::min(2, repeat_mode));
    if (awesome_theme < 0 || awesome_theme >= kNumAwesomeThemes) awesome_theme = 0;
    if (playlist_current >= playlist_paths.size() && !playlist_paths.empty())
        playlist_current = 0;
    if ((int)recent_tracks.size() > RECENT_MAX)
        recent_tracks.resize((size_t)RECENT_MAX);

    // ── Stat-key migration (slice 13), and its backup ────────────────────────
    //
    // Runs here, at the end of load(), for a reason that is the whole safety
    // argument: at this instant the file on disk is still ENTIRELY pre-migration -
    // it has been read and nothing has written - so the copy taken below is an exact
    // snapshot with no window in which a partial write could exist.
    stats_merged = mergeStatKeys();

    if (stats_keys_rewritten) {
        const std::string bak = configPath() + ".statbak";
        std::error_code ec;
        // SKIP IF IT ALREADY EXISTS - an EXPLICIT file-level test, not a consequence
        // of the migration being a no-op the second time. The two coincide today, but
        // they are different guarantees and the one that protects the user is this.
        //
        // The failure mode is a user running the new build, finding something wrong,
        // running it again, and having the good pre-migration backup overwritten with
        // the bad state. A backup that the thing it protects against can overwrite is
        // not a backup.
        if (!fs::exists(bak, ec))
            fs::copy_file(configPath(), bak, ec);   // best effort: a failed copy must
                                                    // not stop the program starting
    }
}

// The whole file, as this process would write it if it were the only one.
std::string DigiConfig::serialize() const {
    // Strip line-structure-breaking control chars from a persisted value. CR/LF
    // would split one logical value across config lines on reload. Tabs are left
    // intact here (they are legal in paths and only dangerous in the station
    // name, which is handled at that call site below).
    auto nl = [](std::string s) {
        for (char& c : s) if (c == '\r' || c == '\n') c = ' ';
        return s;
    };

    std::ostringstream f;
    {
        f << "# RE-MOCT configuration - auto-generated\n";
        f << "last_dir="         << nl(last_dir)     << "\n";
        f << "playlist_current=" << playlist_current << "\n";
        f << "volume="           << volume           << "\n";
        f << "crossfade="        << crossfade_secs   << "\n";
        f << "repeat_mode="      << repeat_mode      << "\n";
        f << "shuffle="          << (shuffle ? "1" : "0") << "\n";
        f << "toast_enabled="    << (toast_enabled ? "1" : "0") << "\n";
        f << "eq_enabled="       << (eq_enabled ? "1" : "0") << "\n";
        f << "bit_perfect="      << (bit_perfect ? "1" : "0") << "\n";
        f << "discord_presence=" << (discord_presence ? "1" : "0") << "\n";
        f << "os_media_control=" << (os_media_control ? "1" : "0") << "\n";
        f << "cue_hide_sources=" << (cue_hide_sources ? "1" : "0") << "\n";
        f << "cue_encoding="     << cue_encoding << "\n";
        f << "awesome_mode="      << (awesome_mode ? "1" : "0") << "\n";
        f << "viz_led="           << (viz_led ? "1" : "0") << "\n";
        f << "awesome_theme="     << awesome_theme << "\n";
        f << "prefer_digital_stream=" << (prefer_digital_stream ? "1" : "0") << "\n";
        f << "iheart_probe_minted="   << (iheart_probe_minted ? "1" : "0") << "\n";
        f << "repin_mode2="           << repin_mode << "\n";
        f << "nerd_icons="        << (nerd_icons ? "1" : "0") << "\n";
        f << "library="           << (library ? "1" : "0") << "\n";
        // Written only when set, so an unset root stays unset rather than being frozen
        // to whatever the OS music folder happened to be on the day it was saved. The
        // rec_dir convention.
        for (const std::string& r : library_roots)
            if (!r.empty()) f << "library_root=" << r << "\n";
        f << "follow_playing="    << (follow_playing ? "1" : "0") << "\n";
        f << "cd_preserve_playlist=" << (cd_preserve_playlist ? "1" : "0") << "\n";
        f << "show_filetype="     << (show_filetype ? "1" : "0") << "\n";
        f << "rip_formats="       << rip_formats << "\n";
        f << "flac_level="        << flac_level  << "\n";
        f << "mp3="               << mp3         << "\n";
        f << "mp3_cbr="           << (mp3_cbr ? "1" : "0") << "\n";
        f << "mp3_cbr_bitrate="   << mp3_cbr_bitrate << "\n";
        f << "opus_bitrate="      << opus_bitrate << "\n";
        f << "opus_vbr="          << (opus_vbr ? "1" : "0") << "\n";
        f << "wavpack_mode="      << wavpack_mode << "\n";
        f << "aac_vbr="           << (aac_vbr ? "1" : "0") << "\n";
        f << "aac_vbr_level="     << aac_vbr_level << "\n";
        f << "aac_cbr_bitrate="   << aac_cbr_bitrate << "\n";
        f << "rec_format="        << rec_format << "\n";
        f << "rec_mp3="           << rec_mp3 << "\n";
        f << "rec_mp3_cbr="       << (rec_mp3_cbr ? "1" : "0") << "\n";
        f << "rec_mp3_cbr_bitrate=" << rec_mp3_cbr_bitrate << "\n";
        f << "rec_opus_bitrate="  << rec_opus_bitrate << "\n";
        f << "rec_opus_vbr="      << (rec_opus_vbr ? "1" : "0") << "\n";
        f << "rec_aac_vbr="       << (rec_aac_vbr ? "1" : "0") << "\n";
        f << "rec_aac_vbr_level=" << rec_aac_vbr_level << "\n";
        f << "rec_aac_cbr_bitrate=" << rec_aac_cbr_bitrate << "\n";
        f << "rec_split="         << (rec_split ? "1" : "0") << "\n";
        if (!rec_dir.empty())     f << "rec_dir=" << rec_dir << "\n";
        f << "split_offset_ms="   << split_offset_ms << "\n";
        f << "rec_ads="           << rec_ads << "\n";
        // Always written (even empty) so users can discover it. Empty = the bundled
        // JetBrains Mono default (read path + initWinguiFont treat empty == absent).
        f << "# wingui_font: Windows only. Exact GDI face name, e.g. 3270 Nerd Font Mono. Empty = bundled default.\n";
        f << "wingui_font="       << wingui_font << "\n";
        if (wingui_cols > 0)      f << "wingui_cols="    << wingui_cols << "\n";
        if (wingui_rows > 0)      f << "wingui_rows="    << wingui_rows << "\n";
        // secret-at-rest: protect() the four sensitive fields (output is clean
        // base64, so nl() would be a no-op and is dropped); key + *-user stay plain.
        if (!lastfm_key.empty())     f << "lastfm-key="     << nl(lastfm_key)     << "\n";
        if (!lastfm_secret.empty())  f << protectedLine("lastfm-secret", lastfm_secret);
        if (!lastfm_session.empty()) f << protectedLine("lastfm-session", lastfm_session);
        if (!lastfm_user.empty())    f << "lastfm-user="    << nl(lastfm_user)    << "\n";
        if (!lastfm_pending.empty()) f << protectedLine("lastfm-pending", lastfm_pending);
        if (!listenbrainz_token.empty()) f << protectedLine("lb-token", listenbrainz_token);
        if (!listenbrainz_user.empty())  f << "lb-user="  << nl(listenbrainz_user)  << "\n";
        if (!podcastindex_key.empty())    f << "podcastindex-key="    << nl(podcastindex_key) << "\n";
        if (!podcastindex_secret.empty()) f << protectedLine("podcastindex-secret", podcastindex_secret);
        for (int b = 0; b < 10; ++b)
            f << "eq_" << b << "=" << eq_gains[b] << "\n";
        f << "playlist_sig=" << playlistSignature(playlist_paths) << "\n";
        for (const auto& p : playlist_paths)  f << "track="    << nl(p) << "\n";
        for (const auto& p : playlist_paths) {
            const auto it = cd_notes.find(p);
            if (it == cd_notes.end()) continue;
            auto word = [&](std::string w) { w = nl(w); for (char& c : w) if (c == '\t') c = ' '; return w; };
            const cdid::Note& n = it->second;
            f << "cdtrack=" << p << "\t" << n.duration_sec << "\t" << (n.assumed ? "1" : "0") << "\t"
              << word(n.artist) << "\t" << word(n.title) << "\t" << word(n.album) << "\n";
        }
        for (const auto& b : bookmarks)       f << "bookmark=" << nl(b) << "\n";
        for (const auto& fv : fav_tracks)
            if (!isCDTrackPath(fv))            f << "fav="     << nl(fv) << "\n";
        for (const auto& st : radio_stations) {
            std::string url = nl(st);
            auto it = radio_station_names.find(st);
            if (it != radio_station_names.end() && !it->second.empty()) {
                // The url\tname delimiter means a tab in the *name* would mis-split
                // on reload, so fold tabs (and CR/LF) in the name to spaces.
                std::string name = nl(it->second);
                for (char& c : name) if (c == '\t') c = ' ';
                f << "station="  << url << "\t" << name << "\n";
            } else {
                f << "station="  << url << "\n";
            }
        }
        for (const auto& pf : podcast_feeds) {
            std::string url = nl(pf);
            // Fold tabs (and CR/LF via nl) in title/art so the tab-delimited
            // "podcast=<url>\t<title>\t<art>" line never mis-splits on reload.
            auto fold = [](std::string s) {
                for (char& c : s) if (c == '\t') c = ' ';
                return s;
            };
            std::string title, art;
            auto ti = podcast_feed_titles.find(pf);
            if (ti != podcast_feed_titles.end()) title = fold(nl(ti->second));
            auto ai = podcast_feed_art.find(pf);
            if (ai != podcast_feed_art.end())    art   = fold(nl(ai->second));
            if (!art.empty())        f << "podcast=" << url << "\t" << title << "\t" << art << "\n";
            else if (!title.empty()) f << "podcast=" << url << "\t" << title << "\n";
            else                     f << "podcast=" << url << "\n";
        }
        for (const auto& kv : podcast_progress) {
            // Skip pure-default entries (never played, no resume) to keep the file lean.
            if (kv.second.pos <= 0.0 && !kv.second.played) continue;
            std::string id = nl(kv.first);
            for (char& c : id) if (c == '\t') c = ' ';   // fold tabs so the split is unambiguous
            f << "pod_ep=" << id << "\t" << kv.second.pos << "\t" << (kv.second.played ? 1 : 0) << "\n";
        }
        for (const auto& r : recent_tracks)
            if (!isCDTrackPath(r))
                f << "recent=" << nl(r) << "\n";
        for (const auto& bk : audiobooks)
            if (!isCDTrackPath(bk)) {
                auto it = audiobook_pos.find(bk);
                double pos = (it != audiobook_pos.end()) ? it->second : 0.0;
                f << "book=" << nl(bk) << "|" << pos << "\n";
            }
        // Write stats - cap at STATS_MAX, skip any CD paths
        int written = 0;
        for (const auto& kv : track_stats) {
            if (written >= STATS_MAX) break;
            if (isCDTrackPath(kv.first)) continue;  // should not exist but guard anyway
            f << "stat=" << nl(kv.first) << "|" << kv.second.play_count
              << "|" << (long long)kv.second.last_played << "\n";
            ++written;
        }
    }
    return f.str();
}

void DigiConfig::save() const {
    if (before_save) before_save();
    const std::string dest = configPath();
#ifdef _WIN32
    const std::string tmp  = dest + "." + std::to_string(GetCurrentProcessId()) + ".tmp";
#else
    const std::string tmp  = dest + "." + std::to_string(::getpid()) + ".tmp";
#endif
    SettingsLock lock(dest);

    // Did somebody else write since this process last read or wrote the file?
    const std::string mine = serialize();
    std::string out = mine, theirs;
    bool others = false;
    if (known_ && readWhole(dest, theirs) && (theirs != seen_ || behind_ || attached_client)) {
        out    = settingsmerge::merge(base_, mine, theirs, attached_client);
        others = theirs != seen_ || behind_;
    }

    // Write the full config to a sibling temp file first, then atomically swap it
    // over the real file. A crash, full disk, or power loss mid-write can only
    // damage the temp; the live config is replaced in one step or not at all.
    {
        std::ofstream f(tmp, std::ios::trunc);
        if (!f) return;
        f << out;
        f.flush();
        if (!f.good()) {                 // write failed - leave the live config untouched
            f.close();
            std::error_code rm; fs::remove(tmp, rm);
            return;
        }
    } // ofstream closed/flushed here, before the swap

    // Atomic replace. On Windows std::filesystem / _wrename won't overwrite an
    // existing target, so use MoveFileEx with REPLACE_EXISTING; WRITE_THROUGH
    // flushes the metadata to disk before returning. POSIX rename() already
    // replaces atomically.
#ifdef _WIN32
    // A file that is just being read can not be replaced; a moment later it can. Without
    // the wait the fallback below wrote over the live file piece by piece.
    bool ok = false;
    for (int i = 0; i < BUSY_TRIES && !ok; ++i) {
        ok = MoveFileExA(tmp.c_str(), dest.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
        if (!ok && !busyFile()) break;
        if (!ok) Sleep(10);
    }
#else
    std::error_code ec;
    fs::rename(tmp, dest, ec);
    bool ok = !ec;
#endif
    if (!ok) {
        // Swap failed (locked target, cross-volume temp, ...). Fall back to a
        // best-effort non-atomic overwrite so settings still persist this run.
        std::error_code ec2;
        fs::copy_file(tmp, dest, fs::copy_options::overwrite_existing, ec2);
        std::error_code ec3; fs::remove(tmp, ec3);
    }

    // What the file holds now, read back so that the line ends are the file's own.
    std::string now;
    if (readWhole(dest, now)) seen_ = std::move(now);
    base_ = mine; known_ = true; behind_ = others;   // others' changes are in the file and not in memory: adopt() takes them over
    if (others) poked_->store(true);
    saves_->fetch_add(1);
}
