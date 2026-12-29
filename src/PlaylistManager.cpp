#include "PlaylistManager.h"
#include "StringUtils.h"
#include "AudioExts.h"    // the canonical audio-extension list, shared with the library scanner
#include "LibraryIndex.h" // slice 15: foldPathKey, THE path-identity rule (pure, std-only header)
#include "CueResolve.h"   // cue::resolve: what a CUE virtual track path means

#include "TagFile.h"
#include <taglib/tag.h>
#include <taglib/audioproperties.h>

#include <fstream>
#include <map>

#include <filesystem>
#include <system_error>
#include <algorithm>
#include <random>
#include <numeric>

#ifdef _WIN32
#  include <windows.h>
#endif

namespace fs = std::filesystem;

// Genuinely non-throwing existence check.
//
// The error_code overload is NOT sufficient on its own, which this comment used
// to claim: on Windows a narrow path is decoded as UTF-8, and for invalid UTF-8
// the conversion throws BEFORE the error code can be set, so fs::exists(p, ec)
// raises filesystem_error just like the throwing overload. Measured on UCRT64.
// Every caller here is fed paths that came out of a playlist file, so the catch
// is the part that actually holds. Loaders now also run their lines through
// ensure_utf8, which removes the usual cause rather than only surviving it.
static bool path_exists(const std::string& p) {
    try {
        std::error_code ec;
        return fs::exists(p, ec);
    } catch (...) {
        return false;
    }
}

// fs::path::stem() on a path that is not valid UTF-8 throws on Windows for the
// same reason, and entries can arrive from places that never saw a playlist
// file. Pure string form, no filesystem involved: last component, minus a final
// extension, with a leading dot not counting as one (fs::path's own rule).
static std::string path_stem(const std::string& p) {
    const size_t sep = p.find_last_of("/\\");
    std::string name = (sep == std::string::npos) ? p : p.substr(sep + 1);
    if (name == "." || name == "..") return name;
    const size_t dot = name.find_last_of('.');
    if (dot != std::string::npos && dot != 0) name.resize(dot);
    return name;
}

// The list itself now lives in AudioExts.h so the library scanner reads the SAME
// one. This is a pure delegation - audioext::isSupportedAudio matches
// fs::path::extension semantics and lowercases identically, so behaviour here is
// unchanged. It is also strictly safer: the old body built an fs::path from the
// argument, which throws on Windows for a path that is not valid UTF-8, and this
// function is reachable from playlist files.
bool PlaylistManager::isSupportedAudio(const std::string& path) {
    return audioext::isSupportedAudio(path);
}

bool PlaylistManager::isAudiobook(const std::string& path) {
    return audioext::extensionOf(path) == ".m4b";
}

// The one display-title rule. Both the tag-reading path (populateMetadata, just below)
// and the index path (addIndexedTrack) come through here, so a row added from the
// library and the same file added from the folder browser are formatted by the same
// code rather than by two copies of it that have to agree.
//
// foldForDisplay is applied HERE, which is why the library can pass raw index text:
// the index deliberately stores tag text unsanitised, because folding on the way in
// would be lossy.
std::string PlaylistManager::displayTitleFor(const std::string& path,
                                            const std::string& artist,
                                            const std::string& title) {
    const std::string t = foldForDisplay(title);
    const std::string a = foldForDisplay(artist);
    if (!a.empty() && !t.empty()) return a + " - " + t;
    if (!t.empty())               return t;
    return path_stem(path);
}

bool PlaylistManager::populateMetadata(PlaylistEntry& entry) {
    // A CUE virtual track: its words come from the sheet, not from the tags of
    // the album file it lies in. A sheet that is gone leaves a row that says
    // which track of which sheet it was; playing it fails like any missing file.
    if (cue::isCuePath(entry.path)) {
        cue::VirtualTrack vt;
        const bool there = cue::resolve(entry.path, vt);
        if (there) {
            entry.display_title = displayTitleFor(entry.path, vt.performer, vt.title);
            entry.duration_sec  = vt.duration_sec;
        } else {
            entry.display_title = foldForDisplay(path_stem(cue::containerOf(entry.path)))
                                  + " [" + std::to_string(cue::trackOf(entry.path)) + "]";
        }
        return there;
    }
    entry.display_title = path_stem(entry.path);
    tagfile::Ref ref(entry.path, true, TagLib::AudioProperties::Fast);
    if (ref.isNull()) return false;
    if (auto* tag = ref.tag(); tag)
        entry.display_title = displayTitleFor(entry.path,
                                              tag->artist().to8Bit(true),
                                              tag->title().to8Bit(true));
    entry.duration_sec = tagfile::audio(ref, entry.path).seconds();
    return true;
}

// THE membership test. See the header for why it folds and why it must never split a
// path into stem and extension.
//
// The incoming path is folded ONCE, outside the loop; each entry is folded as it is
// compared. Every caller but the two batch paths runs this against a playlist of a few
// dozen rows, where that is free. The batch paths are measured rather than assumed -
// see the debrief.
std::size_t PlaylistManager::indexOfPath(const std::string& path) const {
    const std::string key = libidx::detail::foldPathKey(path);
    for (std::size_t i = 0; i < entries_.size(); ++i)
        if (libidx::detail::foldPathKey(entries_[i].path) == key) return i;
    return std::string::npos;
}

// addTrack without the tag read. Mirrors it line for line otherwise, deliberately: the
// http and CD rejections, the dedup-by-path scan, and the shuffle rebuild are all
// behaviour the callers already depend on.
std::size_t PlaylistManager::addIndexedTrack(const std::string& path,
                                            const std::string& artist,
                                            const std::string& title,
                                            int duration_sec) {
    if (path.rfind("http://", 0) == 0 || path.rfind("https://", 0) == 0)
        return addStream(path, streamLabel(path));
    if (isCDTrackPath(path)) return std::string::npos;
    if (std::size_t at = indexOfPath(path); at != std::string::npos) return at;
    PlaylistEntry entry;
    entry.path          = path;
    entry.display_title = displayTitleFor(path, artist, title);
    entry.duration_sec  = duration_sec;
    entries_.push_back(std::move(entry));
    ++content_rev_;                 // membership changed; see contentRevision()
    touched(true);
    rebuildShuffleOrder();
    return entries_.size() - 1;
}

void PlaylistManager::rebuildShuffleOrder() {
    shuffle_order_.resize(entries_.size());
    std::iota(shuffle_order_.begin(), shuffle_order_.end(), 0);
    if (shuffle_ && !shuffle_order_.empty()) {
        std::mt19937 rng(std::random_device{}());
        std::shuffle(shuffle_order_.begin(), shuffle_order_.end(), rng);
        // Put current track at the front so it stays playing
        auto it = std::find(shuffle_order_.begin(), shuffle_order_.end(), current_);
        if (it != shuffle_order_.end())
            std::iter_swap(shuffle_order_.begin(), it);
        shuffle_pos_ = 0;
    } else {
        // Not shuffling - reset pos to match current_ in linear order
        shuffle_pos_ = current_;
    }
}

std::size_t PlaylistManager::addStream(const std::string& url, const std::string& title) {
    // Internet-radio entry: store the URL verbatim with an explicit label.
    // No populateMetadata() - there is no local file to read tags from.
    for (std::size_t i = 0; i < entries_.size(); ++i)
        if (entries_[i].path == url) {                 // dedup by URL
            if (!title.empty() && entries_[i].display_title != title) { entries_[i].display_title = title; touched(); }  // refresh label on re-add (rename)
            return i;
        }
    PlaylistEntry entry;
    entry.path          = url;
    entry.display_title = title;
    entry.duration_sec  = 0;                        // live stream - continuous
    entries_.push_back(std::move(entry));
    ++content_rev_;                 // membership changed; see contentRevision()
    touched(true);
    rebuildShuffleOrder();
    return entries_.size() - 1;
}

std::string PlaylistManager::streamLabel(const std::string& url) {
    std::string rest = url;
    auto s = rest.find("://");
    if (s != std::string::npos) rest = rest.substr(s + 3);
    std::string host = rest.substr(0, rest.find('/'));
    std::string seg  = rest.substr(rest.rfind('/') + 1);
    return "RADIO: " + (seg.empty() ? host : seg);
}

std::size_t PlaylistManager::addTrack(const std::string& path) {
    // HTTP(S) URLs are radio streams - store with a derived label, never file I/O.
    // (This is also how session restore re-creates the RADIO: label, since only the
    //  URL is persisted.)
    if (path.rfind("http://", 0) == 0 || path.rfind("https://", 0) == 0)
        return addStream(path, streamLabel(path));
    // Reject volatile CD track paths - they can't be stored persistently
    if (isCDTrackPath(path)) return std::string::npos;
    if (std::size_t at = indexOfPath(path); at != std::string::npos) return at;
    PlaylistEntry entry;
    entry.path = path;
    populateMetadata(entry);
    entries_.push_back(std::move(entry));
    ++content_rev_;                 // membership changed; see contentRevision()
    touched(true);
    rebuildShuffleOrder();
    return entries_.size() - 1;
}

std::size_t PlaylistManager::addCDTrack(const std::string& fake_path,
                                        const std::string& title,
                                        int duration_sec) {
    PlaylistEntry e;
    e.path          = fake_path;
    e.display_title = title;
    e.duration_sec  = duration_sec;
    entries_.push_back(e);
    ++content_rev_;                 // membership changed; see contentRevision()
    touched(true);
    rebuildShuffleOrder();
    return entries_.size() - 1;
}

bool PlaylistManager::replacePath(const std::string& path, const std::string& file) {
    if (!path_exists(file) || !isSupportedAudio(file) || indexOfPath(file) != std::string::npos) return false;
    for (auto& e : entries_) {
        if (e.path != path) continue;
        e.path = file;
        populateMetadata(e);
        ++content_rev_;             // membership changed; see contentRevision()
        touched();
        return true;
    }
    return false;
}

std::size_t PlaylistManager::addCueAlbum(const std::string& container, int* added) {
    if (added) *added = 0;
    std::size_t first = std::string::npos;
    const std::shared_ptr<const cue::Album> album = cue::get(container);
    for (const cue::VirtualTrack& t : album->tracks) {
        if (!t.playable) continue;
        const std::size_t before = entries_.size();
        const std::size_t at = addTrack(t.path);
        if (at == std::string::npos) continue;
        if (first == std::string::npos) first = at;
        if (added && entries_.size() > before) ++*added;
    }
    return first;
}

int PlaylistManager::addLoadedPath(const std::string& abs) {
    if (cue::isSheetFile(abs)) {
        if (!path_exists(abs)) { ++last_load_missing_; return 0; }
        int n = 0;
        addCueAlbum(abs, &n);
        return n;
    }
    if (cue::isCuePath(abs)) {
        // Its sheet must be there and must still have that track.
        cue::VirtualTrack vt;
        if (!path_exists(cue::containerOf(abs)) || !cue::resolve(abs, vt)) { ++last_load_missing_; return 0; }
        return addTrack(abs) != std::string::npos ? 1 : 0;
    }
    if (path_exists(abs) && isSupportedAudio(abs)) {
        addTrack(abs);
        return 1;
    }
    if (isSupportedAudio(abs)) ++last_load_missing_;   // audio entry whose file is not on disk
    return 0;
}

// The audio files below a folder, in path order. With "sheets stand for their
// audio" set (cue::sheetsPreferredSetting), a cue sheet that resolves gives its
// tracks in place of the files it covers.
static std::vector<std::string> collectDirectory(const std::string& dir_path) {
    std::vector<std::string> found, sheets;
    const bool prefer_sheets = cue::sheetsPreferredSetting().load();
    // skip_permission_denied so we don't crash on protected subdirs
    fs::directory_options opts = fs::directory_options::skip_permission_denied;
    for (const auto& de : fs::recursive_directory_iterator(dir_path, opts)) {
        if (!de.is_regular_file()) continue;
        const std::string p = de.path().string();
        if (PlaylistManager::isSupportedAudio(p)) found.push_back(p);
        else if (prefer_sheets && cue::isSheetFile(p)) sheets.push_back(p);
    }
    if (!sheets.empty()) {
        std::sort(sheets.begin(), sheets.end());
        cue::replaceCoveredAudio(found, sheets);
    }
    std::sort(found.begin(), found.end());
    return found;
}

void PlaylistManager::addDirectory(const std::string& dir_path) {
    try {
        const std::vector<std::string> found = collectDirectory(dir_path);
        for (const auto& f : found) addTrack(f);
    } catch (...) {}
}

void PlaylistManager::removeAt(std::size_t index) {
    if (index >= entries_.size()) return;
    entries_.erase(entries_.begin() + (std::ptrdiff_t)index);
    ++content_rev_;                 // membership changed; see contentRevision()
    touched();
    if (current_ > index) --current_;              // deleted above playing -> shift its index down
    if (current_ >= entries_.size() && !entries_.empty())
        current_ = entries_.size() - 1;            // clamp if playing was last (or was deleted)
    rebuildShuffleOrder();
}

void PlaylistManager::clear() {
    entries_.clear();
    ++content_rev_;                 // membership changed; see contentRevision()
    touched();
    current_ = 0;
    shuffle_order_.clear();
}

void PlaylistManager::moveUp(std::size_t index) {
    if (index == 0 || index >= entries_.size()) return;
    std::swap(entries_[index], entries_[index - 1]);
    touched();
    // Keep current_ tracking the same track
    if (current_ == index)          current_ = index - 1;
    else if (current_ == index - 1) current_ = index;
    rebuildShuffleOrder();
}

void PlaylistManager::moveDown(std::size_t index) {
    if (index + 1 >= entries_.size()) return;
    std::swap(entries_[index], entries_[index + 1]);
    touched();
    if (current_ == index)          current_ = index + 1;
    else if (current_ == index + 1) current_ = index;
    rebuildShuffleOrder();
}

std::optional<std::string> PlaylistManager::currentPath() const {
    if (entries_.empty()) return std::nullopt;
    return entries_[current_].path;
}

std::optional<std::string> PlaylistManager::next() {
    if (entries_.empty()) return std::nullopt;

    // No repeat-one branch (XF item 4): next() NAVIGATES, matching previous(),
    // which never had one - so n and p behave identically under repeat-one and
    // whatever ends up playing becomes the track that repeats. Auto-advance
    // never reaches here under repeat-one: the track-end callback's repeat-one
    // branch returns first (now ABOVE its CD block - the one auto path that
    // used to lean on the old early return), and the preload callback checks
    // the mode before advancing.

    if (shuffle_) {
        std::size_t next_pos = shuffle_pos_ + 1;
        if (next_pos >= shuffle_order_.size()) {
            if (repeat_ == RepeatMode::All) {
                // Reshuffle and wrap
                rebuildShuffleOrder();
                next_pos = 0;
            } else {
                return std::nullopt;
            }
        }
        shuffle_pos_ = next_pos;
        current_ = shuffle_order_[shuffle_pos_];
        return entries_[current_].path;
    }

    if (repeat_ == RepeatMode::All) {
        current_ = (current_ + 1) % entries_.size();
        return entries_[current_].path;
    }

    if (current_ + 1 < entries_.size()) {
        ++current_;
        return entries_[current_].path;
    }
    return std::nullopt;
}

std::optional<std::string> PlaylistManager::previous() {
    if (entries_.empty()) return std::nullopt;

    if (shuffle_) {
        if (shuffle_pos_ > 0) --shuffle_pos_;
        current_ = shuffle_order_[shuffle_pos_];
        return entries_[current_].path;
    }

    if (current_ > 0) --current_;
    return entries_[current_].path;
}

std::optional<std::string> PlaylistManager::peekNext() const {
    if (entries_.empty()) return std::nullopt;
    if (repeat_ == RepeatMode::One) return entries_[current_].path;
    if (shuffle_) {
        std::size_t next_pos = shuffle_pos_ + 1;
        if (next_pos >= shuffle_order_.size()) {
            if (repeat_ == RepeatMode::All) next_pos = 0;
            else return std::nullopt;
        }
        return entries_[shuffle_order_[next_pos]].path;
    }
    if (repeat_ == RepeatMode::All)
        return entries_[(current_ + 1) % entries_.size()].path;
    if (current_ + 1 < entries_.size())
        return entries_[current_ + 1].path;
    return std::nullopt;
}

bool PlaylistManager::selectAt(std::size_t index) {
    if (index >= entries_.size()) return false;
    current_ = index;
    if (shuffle_) {
        // Find this index in shuffle order
        auto it = std::find(shuffle_order_.begin(), shuffle_order_.end(), index);
        if (it != shuffle_order_.end())
            shuffle_pos_ = (std::size_t)(it - shuffle_order_.begin());
    }
    return true;
}
// ─── Play Queue ───────────────────────────────────────────────────────────────

void PlaylistManager::queueAdd(const PlaylistEntry& e) {
    play_queue_.push_back(e);
    ++queue_rev_;
}

std::optional<PlaylistEntry> PlaylistManager::queuePop() {
    if (play_queue_.empty()) return std::nullopt;
    PlaylistEntry e = play_queue_.front();
    play_queue_.pop_front();
    ++queue_rev_;
    return e;
}

void PlaylistManager::queueRemoveAt(int i) {
    if (i < 0 || i >= (int)play_queue_.size()) return;
    play_queue_.erase(play_queue_.begin() + i);
    ++queue_rev_;
}

// Strip line breaks (and other C0 controls) from a single field before it is
// written to a playlist. A stray CR/LF in a title or path otherwise splits a line
// in the line-oriented M3U/PLS formats (corrupting every entry after it, and
// mis-parsing on reload); in XSPF it smuggles raw whitespace into the markup. Tabs
// fold to a space; other C0 controls are dropped. Legitimate Windows paths can't
// contain these characters, so this is a no-op for real data.
static std::string strip_breaks(const std::string& s) {
    std::string o; o.reserve(s.size());
    for (unsigned char c : s) {
        if (c == '\t') { o += ' '; continue; }
        if (c == '\r' || c == '\n' || c < 0x20) continue;
        o += (char)c;
    }
    return o;
}

bool PlaylistManager::saveM3U(const std::string& path) const {
    std::ofstream f(path, std::ios::trunc);
    if (!f) return false;
    f << "#EXTM3U\n";
    for (const auto& e : entries_) {
        // Skip CD audio tracks (hardware paths) and live radio streams - neither
        // belongs in a saved playlist.
        if (isCDTrackPath(e.path) || isStreamPath(e.path)) continue;
        f << "#EXTINF:" << e.duration_sec << "," << strip_breaks(e.display_title) << "\n";
        f << strip_breaks(e.path) << "\n";
    }
    return f.good();
}

int PlaylistManager::loadM3U(const std::string& path) {
    std::ifstream f(path);
    if (!f) return 0;
    int added = 0;
    std::string line;
    while (std::getline(f, line)) {
        // Strip CR
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        // Radio URL - keep as a stream entry (don't filter by file existence).
        if (line.rfind("http://", 0) == 0 || line.rfind("https://", 0) == 0) {
            addTrack(line);   // delegates to addStream with a derived label
            ++added;
            continue;
        }
        // A .m3u from an older tool is CP1252, so an accented filename arrives as
        // raw high bytes. Rescue it to UTF-8 BEFORE it reaches fs::path, which
        // decodes narrow strings as UTF-8 on Windows and throws on anything else.
        // Valid UTF-8 (a .m3u8, or anything modern) passes through untouched.
        line = ensure_utf8(line);

        // Belt and braces: ensure_utf8 removes the known cause, and this makes a
        // malformed entry skip rather than abandon the rest of the playlist,
        // whatever the cause turns out to be next time.
        try {
            // Could be absolute or relative path
            fs::path p(line);
            if (p.is_relative())
                p = fs::path(path).parent_path() / p;
            std::string abs = p.string();
            added += addLoadedPath(abs);
        } catch (...) { ++last_load_missing_; }
    }
    return added;
}

// ─── PLS ─────────────────────────────────────────────────────────────────────

bool PlaylistManager::savePLS(const std::string& path) const {
    std::ofstream f(path, std::ios::trunc);
    if (!f) return false;
    f << "[playlist]\n";
    int n = 0;
    for (const auto& e : entries_) {
        if (isCDTrackPath(e.path) || isStreamPath(e.path)) continue;  // no CD/radio in saved playlists
        ++n;
        f << "File" << n << "=" << strip_breaks(e.path) << "\n";
        f << "Title" << n << "=" << strip_breaks(e.display_title) << "\n";
        f << "Length" << n << "=" << e.duration_sec << "\n";
    }
    f << "NumberOfEntries=" << n << "\n";
    f << "Version=2\n";
    return f.good();
}

int PlaylistManager::loadPLS(const std::string& path) {
    std::ifstream f(path);
    if (!f) return 0;
    // Read all key=value pairs
    std::map<std::string, std::string> kv;
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '[' || line[0] == ';') continue;
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        kv[line.substr(0, eq)] = line.substr(eq + 1);
    }
    int added = 0;
    int count = 0;
    try { count = std::stoi(kv.count("NumberOfEntries") ? kv["NumberOfEntries"] : "0"); }
    catch (...) {}
    for (int i = 1; i <= count; ++i) {
        std::string file_key  = "File"  + std::to_string(i);
        std::string title_key = "Title" + std::to_string(i);
        if (!kv.count(file_key)) continue;
        std::string p = ensure_utf8(kv[file_key]);   // legacy CP1252 .pls, see loadM3U
        try {
            fs::path fp(p);
            if (fp.is_relative()) fp = fs::path(path).parent_path() / fp;
            std::string abs = fp.string();
            added += addLoadedPath(abs);
        } catch (...) { ++last_load_missing_; }
    }
    return added;
}

// ─── XSPF ────────────────────────────────────────────────────────────────────

// Minimal XML escape for XSPF
static std::string xml_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '&':  out += "&amp;";  break;
            case '<':  out += "&lt;";   break;
            case '>':  out += "&gt;";   break;
            case '"':  out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default:   out += c;        break;
        }
    }
    return out;
}

// Minimal XML unescape
static std::string xml_unescape(const std::string& s) {
    std::string out = s;
    auto replace_all = [&](const std::string& from, const std::string& to) {
        size_t pos = 0;
        while ((pos = out.find(from, pos)) != std::string::npos) {
            out.replace(pos, from.size(), to);
            pos += to.size();
        }
    };
    // &amp; must be unescaped LAST: unescaping it first would turn an escaped
    // entity such as "&amp;lt;" into "&lt;" and then into "<" - a double-unescape.
    replace_all("&lt;",   "<");
    replace_all("&gt;",   ">");
    replace_all("&quot;", "\"");
    replace_all("&apos;", "'");
    replace_all("&amp;",  "&");
    return out;
}

bool PlaylistManager::saveXSPF(const std::string& path) const {
    std::ofstream f(path, std::ios::trunc);
    if (!f) return false;
    f << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    f << "<playlist version=\"1\" xmlns=\"http://xspf.org/ns/0/\">\n";
    f << "  <trackList>\n";
    for (const auto& e : entries_) {
        if (isCDTrackPath(e.path) || isStreamPath(e.path)) continue;  // no CD/radio in saved playlists
        // Convert path to file URI
        std::string uri = e.path;
        // Replace backslashes and prepend file:///
        for (char& c : uri) if (c == '\\') c = '/';
        uri = "file:///" + uri;
        f << "    <track>\n";
        f << "      <location>" << xml_escape(strip_breaks(uri)) << "</location>\n";
        if (!e.display_title.empty())
            f << "      <title>" << xml_escape(strip_breaks(e.display_title)) << "</title>\n";
        if (e.duration_sec > 0)
            f << "      <duration>" << (e.duration_sec * 1000) << "</duration>\n";
        f << "    </track>\n";
    }
    f << "  </trackList>\n";
    f << "</playlist>\n";
    return f.good();
}

int PlaylistManager::loadXSPF(const std::string& path) {
    std::ifstream f(path);
    if (!f) return 0;
    int added = 0;
    std::string content((std::istreambuf_iterator<char>(f)),
                         std::istreambuf_iterator<char>());

    // Simple tag extraction - no full XML parser needed for our use case
    auto extract_tags = [&](const std::string& tag, const std::string& src,
                            std::vector<std::string>& out) {
        std::string open  = "<" + tag + ">";
        std::string close = "</" + tag + ">";
        size_t pos = 0;
        while ((pos = src.find(open, pos)) != std::string::npos) {
            pos += open.size();
            size_t end = src.find(close, pos);
            if (end == std::string::npos) break;
            out.push_back(src.substr(pos, end - pos));
            pos = end + close.size();
        }
    };

    // Extract <track> blocks
    std::vector<std::string> tracks;
    extract_tags("track", content, tracks);

    for (const auto& track_block : tracks) {
        std::vector<std::string> locations;
        extract_tags("location", track_block, locations);
        if (locations.empty()) continue;

        // XSPF is nominally UTF-8, but a file written by a tool that ignored that
        // still has to load rather than throw. See loadM3U.
        std::string uri = ensure_utf8(xml_unescape(locations[0]));
        // Strip file:/// prefix
        if (uri.substr(0, 8) == "file:///") uri = uri.substr(8);
        // Convert forward slashes back to backslashes on Windows
#ifdef _WIN32
        for (char& c : uri) if (c == '/') c = '\\';
#endif
        try {
            fs::path fp(uri);
            if (fp.is_relative()) fp = fs::path(path).parent_path() / fp;
            std::string abs = fp.string();
            added += addLoadedPath(abs);
        } catch (...) { ++last_load_missing_; }
    }
    return added;
}

// ─── Unified save/load ────────────────────────────────────────────────────────

static std::string playlist_ext(const std::string& path) {
    return audioext::extensionOf(path);   // pure, lowercased, and cannot throw
}

bool PlaylistManager::savePlaylist(const std::string& path) const {
    std::string ext = playlist_ext(path);
    if (ext == ".pls")               return savePLS(path);
    if (ext == ".xspf")              return saveXSPF(path);
    return saveM3U(path);  // .m3u, .m3u8, or default
}

int PlaylistManager::loadPlaylist(const std::string& path) {
    last_load_missing_ = 0;
    std::string ext = playlist_ext(path);
    if (ext == ".pls")               return loadPLS(path);
    if (ext == ".xspf")              return loadXSPF(path);
    return loadM3U(path);
}

void PlaylistManager::sortBy(SortMode mode) {
    if (entries_.empty()) return;
    sort_mode_ = mode;
    if (mode != SortMode::None) touched();
    // Remember which track is current so we can restore it after sort
    std::string current_path = entries_[current_].path;

    switch (mode) {
        case SortMode::None:
            break; // no-op - original add order is gone, just leave as-is
        case SortMode::Title:
            std::stable_sort(entries_.begin(), entries_.end(),
                [](const PlaylistEntry& a, const PlaylistEntry& b) {
                    return a.display_title < b.display_title;
                });
            break;
        case SortMode::Artist: {
            // display_title is "Artist - Title" for tagged files
            auto artist_of = [](const PlaylistEntry& e) {
                auto dash = e.display_title.find(" - ");
                return (dash != std::string::npos)
                    ? e.display_title.substr(0, dash)
                    : e.display_title;
            };
            std::stable_sort(entries_.begin(), entries_.end(),
                [&](const PlaylistEntry& a, const PlaylistEntry& b) {
                    return artist_of(a) < artist_of(b);
                });
            break;
        }
        case SortMode::Duration:
            std::stable_sort(entries_.begin(), entries_.end(),
                [](const PlaylistEntry& a, const PlaylistEntry& b) {
                    return a.duration_sec < b.duration_sec;
                });
            break;
        case SortMode::Filename:
            std::stable_sort(entries_.begin(), entries_.end(),
                [](const PlaylistEntry& a, const PlaylistEntry& b) {
                    return std::filesystem::path(a.path).filename().string()
                         < std::filesystem::path(b.path).filename().string();
                });
            break;
    }

    // Restore current_ to same track
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].path == current_path) { current_ = i; break; }
    }
    rebuildShuffleOrder();
}

// ── Async background loader ───────────────────────────────────────────────────

void PlaylistManager::addDirectoryAsync(const std::string& dir_path) {
    // Collect all audio file paths (fast - no TagLib yet)
    std::vector<std::string> found;
    try {
        found = collectDirectory(dir_path);
    } catch (...) {}

    if (found.empty()) return;

    // Push paths onto the work queue - skip any already in playlist
    Loader& l = loader();
    {
        std::lock_guard<std::mutex> lk(l.work_mutex);
        for (auto& p : found) {
            // Check against existing entries (UI thread owns entries_ but
            // we're on UI thread here so this is safe). Slice 15: through
            // indexOfPath, so a directory add obeys the same equality rule as
            // every other add rather than its own byte compare.
            if (indexOfPath(p) == std::string::npos) {
                l.work.push(std::move(p));
                l.pending.fetch_add(1);
                l.adding.store(true);
            }
        }
    }
    l.start();
}

void PlaylistManager::refreshAsync() {
    Loader& l = loader();
    {
        std::lock_guard<std::mutex> lk(l.work_mutex);
        for (std::size_t i = 0; i < entries_.size(); ++i) {
            const PlaylistEntry& e = entries_[i];
            if (isCDTrackPath(e.path) || isStreamPath(e.path)) continue;
            l.again.push({ e.path, i, e.display_title });
        }
    }
    l.start();
}

void PlaylistManager::Loader::start() {
    if (running.load()) return;
    if (thread.joinable()) thread.join();
    running.store(true);
    thread = std::thread(&Loader::run, this);
}

void PlaylistManager::Loader::run() {
    while (true) {
        Refresh job; bool refresh = false;
        {
            std::lock_guard<std::mutex> lk(work_mutex);
            if (stop.load() || (work.empty() && again.empty())) { running.store(false); break; }
            if (!work.empty()) { job.path = std::move(work.front()); work.pop(); }
            else { job = std::move(again.front()); again.pop(); refresh = true; }
        }
        Done d;
        d.entry.path = job.path;
        d.entry.display_title = path_stem(job.path);
        d.refresh = refresh; d.row = job.row; d.title = std::move(job.title);
        const bool read = populateMetadata(d.entry);
        if (refresh && !read) continue;          // gone or unreadable: the row keeps its words
        {
            std::lock_guard<std::mutex> lk(done_mutex);
            done.push(std::move(d));
        }
        if (refresh) continue;
        std::lock_guard<std::mutex> lk(work_mutex);
        if (pending.fetch_sub(1) == 1) adding.store(false);
    }
}

bool PlaylistManager::drainPending() {
    if (!loader_) return false;
    std::queue<Loader::Done> local;
    {
        std::lock_guard<std::mutex> lk(loader_->done_mutex);
        std::swap(local, loader_->done);
    }
    if (local.empty()) return false;
    bool added = false, changed = false;
    while (!local.empty()) {
        Loader::Done d = std::move(local.front());
        local.pop();
        PlaylistEntry& e = d.entry;
        if (d.refresh) {
            // The row may have moved, gone or been renamed since it was asked about.
            std::size_t at = d.row;
            if (at >= entries_.size() || entries_[at].path != e.path)
                for (at = 0; at < entries_.size() && entries_[at].path != e.path; ++at) {}
            if (at >= entries_.size() || entries_[at].display_title != d.title) continue;
            if (entries_[at].display_title == e.display_title && entries_[at].duration_sec == e.duration_sec) continue;
            entries_[at] = std::move(e);
            touched(); changed = true;
            continue;
        }
        // Dedup check - skip if path already in playlist. Slice 15: the same rule
        // as every other add. This one matters twice over, because the worker
        // cannot check entries_ and a batch can contain its own duplicates.
        if (indexOfPath(e.path) == std::string::npos) {
            entries_.push_back(std::move(e));
            ++content_rev_;         // membership changed; see contentRevision()
            touched(true);
        }
        added = true;
    }
    if (added) rebuildShuffleOrder();
    return added || changed;
}

// ─── One of several playlists ───────────────────────────────────────────────────

void PlaylistManager::swapRows(PlaylistManager& o) {
    std::swap(entries_, o.entries_);
    std::swap(content_rev_, o.content_rev_);
    std::swap(rows_rev_, o.rows_rev_);
    std::swap(rows_base_, o.rows_base_);
    std::swap(current_, o.current_);
    std::swap(shuffle_order_, o.shuffle_order_);
    std::swap(shuffle_pos_, o.shuffle_pos_);
    std::swap(sort_mode_, o.sort_mode_);
    std::swap(last_load_missing_, o.last_load_missing_);
    std::swap(loader_, o.loader_);
    // The order of shuffle was made for the setting it had there.
    if (shuffle_ != o.shuffle_) { rebuildShuffleOrder(); o.rebuildShuffleOrder(); }
}

void PlaylistManager::restoreRows(std::vector<PlaylistEntry> rows, std::size_t current) {
    entries_ = std::move(rows);
    current_ = current < entries_.size() ? current : 0;
    sort_mode_ = SortMode::None;
    ++content_rev_; touched();
    rebuildShuffleOrder();
}
