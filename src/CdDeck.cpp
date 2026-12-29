#include "CdDeck.h"

#include "HtoaSpan.h"
#include "Log.h"
#include "StringUtils.h"

#include <algorithm>
#include <chrono>
#include <thread>

namespace {
std::string rowTitle(int n) {
    return std::string("CD Track ") + (n < 10 ? "0" : "") + std::to_string(n);
}
const char* why(CDSource::OpenFail f) {
    return f == CDSource::OpenFail::DeviceOpen    ? "io.open (device handle)"
         : f == CDSource::OpenFail::TocRead       ? "readToc"
         : f == CDSource::OpenFail::NoAudioTracks ? "no audio tracks" : "unknown";
}
// The drive answered, and there is no audio disc in it. A drive that could not even be
// opened proves nothing.
bool confirmsEmpty(CDSource::OpenFail f) {
    return f == CDSource::OpenFail::TocRead || f == CDSource::OpenFail::NoAudioTracks;
}
}

CdDeck::CdDeck(AudioManager& audio, PlaylistManager& playlist, IdFn id)
    : audio_(audio), playlist_(playlist), id_(std::move(id)) {}

bool CdDeck::isLoadedRowOf(const std::string& path, const std::string& drive) {
    std::string d; int n = 0;
    return parseCDPath(path, d, n) && d == drive;
}

// ─── The loaded disc ─────────────────────────────────────────────────────────────

CdDeck::Disc CdDeck::discFrom(const CDSource& cd) const {
    Disc d;
    if (cd.tracks().empty()) return d;
    d.drive   = cd.driveLetter();
    d.tracks  = cd.tracks();
    d.offsets = cd.tocOffsets();
    d.id      = id_(d.tracks.front().number, d.tracks.back().number, d.offsets);
    // Detection is the table of contents and nothing else: no read, no wait. The cost is
    // a row that can turn out to be silence, which is accepted.
    if (const auto span = htoa::span(d.tracks.front().lba()))
        d.hidden_sec = std::max(1, (int)(span->sectors / htoa::kSectorsPerSecond));
    d.model         = cd.driveModel();
    d.read_offset   = cd.driveOffset();
    d.leadout_frame = cd.fullLeadoutFrame();
    d.data_frames   = cd.dataTrackFrames();
    return d;
}

// Is this drive open for playback, with its disc in it?
bool CdDeck::openHere(const std::string& drive) const {
    return audio_.cdMode() && audio_.cdSource().driveLetter() == drive && !audio_.cdSource().mediaRemoved();
}

// Which disc is in there? By a handle of its own, without a sound device: what plays
// goes on. A drive that is open for playback is asked there.
CdDeck::Open CdDeck::probe(const std::string& drive, Disc& out, int attempts) {
    if (drive.empty()) return Open::NoDisc;
    if (openHere(drive)) { out = discFrom(audio_.cdSource()); return Open::Ready; }
    if (inUse(drive)) return Open::Busy;
    CDSource::OpenFail fail = CDSource::OpenFail::None;
    for (int attempt = 1; attempt <= attempts; ++attempt) {
        if (attempt > 1 && retry_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(retry_ms));
        CDSource cd;
        if (cd.open(drive)) {
            out = discFrom(cd);
            saw(drive, out.id);
            return Open::Ready;
        }
        fail = cd.lastOpenFail();
        Log::writef("cd", "look into %s: attempt %d/%d failed at %s", drive.c_str(), attempt, attempts, why(fail));
    }
    if (!confirmsEmpty(fail)) return Open::Busy;
    seen_.erase(drive);
    return Open::NoDisc;
}

CdDeck::Open CdDeck::check() {
    if (!disc_.loaded()) return Open::NoDisc;
    Disc d;
    const Open o = probe(disc_.drive, d, 3);
    return o == Open::Ready && d.id != disc_.id ? Open::OtherDisc : o;
}

void CdDeck::fillRows() {
    PlaylistManager& to = rows();
    // The hidden track goes first, because it is first on the disc. Number 0, so that it
    // reads as none of the disc's numbered tracks.
    if (disc_.hidden_sec > 0) to.addCDTrack(disc_.drive + ":" + rowTitle(0), rowTitle(0), disc_.hidden_sec);
    for (const auto& t : disc_.tracks)
        to.addCDTrack(disc_.drive + ":" + rowTitle(t.number), rowTitle(t.number), t.duration_sec);
}

void CdDeck::dropRows(const Disc& d) {
    list_.clear();
    // Rows of a disc that was loaded the old way stand in the playlist and the queue.
    // Entries that carry a disc ID stay: they wait for their disc.
    if (d.drive.empty()) return;
    auto of = [&](const PlaylistEntry& e) { return isLoadedRowOf(e.path, d.drive); };
    each([&](PlaylistManager& l) { if (std::any_of(l.entries().begin(), l.entries().end(), of)) l.removeIf(of); });
    playlist_.queueRemoveIf(of);
}

void CdDeck::adopt(Disc d) {
    const bool same = d.id == disc_.id && d.drive == disc_.drive && d.in_playlist == disc_.in_playlist;
    if (same && disc_.loaded()) return;              // nothing a listener could see has changed
    dropRows(disc_);
    if (d.loaded() && d.drive != disc_.drive) dropRows(d);
    disc_ = std::move(d);
    if (disc_.loaded()) {
        if (disc_.in_playlist) playlist_.clear();    // the old way, and what it always did
        fillRows();
    }
    if (on_disc_changed_) on_disc_changed_();
}

CdDeck::Open CdDeck::load(const std::string& drive, bool into_playlist) {
    context();
    Disc d;
    if (const Open o = probe(drive, d, 1); o != Open::Ready) {
        if (o == Open::NoDisc && drive == disc_.drive) unload();     // it was there, and is not any more
        return o;
    }
    saw(drive, d.id);
    d.in_playlist = into_playlist;

    const bool disc_was_playing = context_ == Context::Disc && audio_.cdMode();
    if (disc_was_playing && (d.id != disc_.id || into_playlist)) {
        // The list that plays goes away.
        audio_.stop();
        context_ = Context::Playlist;
    }
    if (into_playlist) {
        // The old way ends what plays, and there is nothing left to go back to.
        audio_.stop();
        disc_.id.clear();                        // never "the same": it is loaded anew
        session_ = {};
        context_ = Context::Playlist;
    }
    adopt(std::move(d));
    return Open::Ready;
}

void CdDeck::unload() {
    if (!disc_.loaded()) return;
    if (audio_.cdMode() && audio_.cdSource().driveLetter() == disc_.drive) audio_.stop();
    seen_.erase(disc_.drive);
    if (context_ == Context::Disc) context_ = Context::Playlist;     // the session stays
    adopt(Disc{});
}

// ─── Which disc is where ─────────────────────────────────────────────────────────

void CdDeck::lookInto(const std::vector<std::string>& drives) {
    looked_ = true;
    Disc d;
    for (const std::string& drive : drives) probe(drive, d, 1);     // busy: what was known stays
}

std::string CdDeck::driveOf(const std::string& id) const {
    if (disc_.loaded() && disc_.id == id) {
        auto it = seen_.find(disc_.drive);
        if (it != seen_.end() && it->second == id) return disc_.drive;
    }
    for (const auto& kv : seen_) if (kv.second == id) return kv.first;
    return {};
}

bool CdDeck::available(const std::string& path) const {
    std::string id; int n = 0;
    return !cdid::parse(path, id, n) || !driveOf(id).empty();
}

bool CdDeck::missing(const std::string& path) const {
    std::string id; int n = 0;
    return cdid::parse(path, id, n) && driveOf(id).empty() && (looked_ || met_.count(id) > 0);
}

std::vector<std::string> CdDeck::present() const {
    std::set<std::string> ids;
    for (const auto& kv : seen_) ids.insert(kv.second);
    return { ids.begin(), ids.end() };
}

std::vector<std::string> CdDeck::gone() const {
    std::vector<std::string> out;
    for (const std::string& id : met_) if (driveOf(id).empty()) out.push_back(id);
    return out;
}

// ─── CD entries of the playlist ──────────────────────────────────────────────────

std::string CdDeck::titleOf(int track, const cdid::Note& n) {
    if (n.title.empty()) return rowTitle(track);
    return foldForDisplay(n.artist.empty() ? n.title : n.artist + " - " + n.title);
}

std::vector<int> CdDeck::allTracks() const {
    std::vector<int> out;
    if (!disc_.loaded()) return out;
    if (disc_.hidden_sec > 0) out.push_back(0);
    for (const auto& t : disc_.tracks) out.push_back(t.number);
    return out;
}

PlaylistEntry CdDeck::entryFor(int n, const NoteFn& note) {
    PlaylistEntry e;
    if (!disc_.loaded() || disc_.id.empty()) return e;
    int secs = -1;
    if (n == 0) { if (disc_.hidden_sec > 0) secs = disc_.hidden_sec; }
    else for (const auto& t : disc_.tracks) if (t.number == n) secs = t.duration_sec;
    if (secs < 0) return e;                                         // no such track on it
    cdid::Note w = note ? note(n) : cdid::Note{};
    w.duration_sec  = secs;
    e.path          = cdid::make(disc_.id, n);
    // Words that are known already are not given up for none.
    if (const auto it = notes_.find(e.path); it != notes_.end() && w.title.empty()) w = it->second;
    e.display_title = titleOf(n, w);
    e.duration_sec  = secs;
    notes_[e.path]  = w;
    return e;
}

int CdDeck::append(PlaylistManager& to, const std::vector<int>& tracks, const NoteFn& note) {
    int added = 0;
    for (int n : tracks) {
        const PlaylistEntry e = entryFor(n, note);
        if (e.path.empty()) continue;
        const auto& l = to.entries();
        if (std::any_of(l.begin(), l.end(), [&](const PlaylistEntry& x) { return x.path == e.path; })) continue;
        to.addCDTrack(e.path, e.display_title, e.duration_sec);
        ++added;
    }
    return added;
}

const cdid::Note* CdDeck::note(const std::string& path) const {
    auto it = notes_.find(path);
    return it == notes_.end() ? nullptr : &it->second;
}

void CdDeck::restore(const std::string& path, const cdid::Note& n) {
    std::string id; int track = 0;
    if (!cdid::parse(path, id, track)) return;
    notes_[path] = n;
    playlist_.addCDTrack(path, titleOf(track, n), n.duration_sec);
}

void CdDeck::renameEntries(const NoteFn& note) {
    if (!disc_.loaded() || !note) return;
    each([&](PlaylistManager& l) {
        for (std::size_t i = 0; i < l.size(); ++i) {
            std::string id; int n = 0;
            const std::string path = l.at(i).path;
            if (!cdid::parse(path, id, n) || id != disc_.id) continue;
            cdid::Note w = note(n);
            if (w.title.empty()) continue;                          // nothing better is known
            w.duration_sec = l.at(i).duration_sec;
            notes_[path] = w;
            l.setDisplayTitle(i, titleOf(n, w));
        }
    });
}

// ─── Whose turn it is ────────────────────────────────────────────────────────────

// Files and stations are started in a dozen places that know nothing of a disc. Whoever
// plays something else than the disc has ended the disc's turn, and with it the session
// that waited: that is read off the audio manager here instead of being said at each of
// those places.
CdDeck::Context CdDeck::context() {
    if (context_ == Context::Disc && elsewhere()) {
        context_ = Context::Playlist;
        session_ = {};
    }
    return context_;
}

int CdDeck::rowStamp() const {
    return discPlaysNow() ? 1000000 + (int)list_.current() : (int)playlist_.current();
}

// Repeat and shuffle are one setting, the playlist's. The disc's list follows it.
void CdDeck::syncModes() {
    if (list_.repeatMode() != playlist_.repeatMode()) list_.setRepeat(playlist_.repeatMode());
    if (list_.shuffle() != playlist_.shuffle())       list_.setShuffle(playlist_.shuffle());
}

void CdDeck::remember() {
    session_ = {};
    if (audio_.streamMode()) {
        session_ = { true, audio_.streamUrl(), 0.0, true };
        return;
    }
    if (audio_.state() == PlaybackState::Stopped) return;
    if (audio_.cdMode()) {
        // A CD entry of the playlist. The row it plays from is the current one.
        if (audio_.cdCurrentTrack() == CDSource::kNoTrack) return;
        if (auto p = playlist_.currentPath(); p && cdid::isPath(*p))
            session_ = { true, *p, (double)audio_.cdPositionSec(), false };
        return;
    }
    if (const std::string& p = audio_.currentTrack().path; !p.empty())
        session_ = { true, p, audio_.positionSec(), false };
}

// ─── Opening a drive to play from it ─────────────────────────────────────────────

// Three attempts, a pause between them: an open right after a file has played can fail
// for a moment while the sound device settles. Only inside something the listener asked
// for or at the change of a track. The last attempt decides, and only a drive that
// answered counts as empty.
CdDeck::Open CdDeck::ensureOpen(const std::string& drive, const std::string& expect) {
    if (drive.empty()) return Open::NoDisc;
    if (inUse(drive)) return Open::Busy;
    if (!openHere(drive) && (audio_.streamMode() || audio_.cdMode() || audio_.state() != PlaybackState::Stopped)) {
        // To open a drive for playback ends what plays. A disc that is not there is no
        // reason for that, so something that plays is only given up once the disc is seen.
        Disc d;
        if (const Open o = probe(drive, d, 3); o != Open::Ready) return o;
        if (!expect.empty() && d.id != expect) return Open::OtherDisc;
    }
    if (!openHere(drive)) {
        if (audio_.cdMode()) audio_.closeCD();
        CDSource::OpenFail fail = CDSource::OpenFail::None;
        bool ok = false;
        for (int attempt = 1; attempt <= 3 && !ok; ++attempt) {
            if (attempt > 1 && retry_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(retry_ms));
            ok = audio_.openCD(drive);
            if (ok) { if (attempt > 1) Log::writef("cd", "open %s: attempt %d/3 worked", drive.c_str(), attempt); break; }
            fail = audio_.cdSource().lastOpenFail();
            Log::writef("cd", "open %s: attempt %d/3 failed at %s", drive.c_str(), attempt, why(fail));
        }
        if (!ok) {
            if (!confirmsEmpty(fail)) return Open::Busy;
            seen_.erase(drive);
            return Open::NoDisc;
        }
    }
    const std::string id = discFrom(audio_.cdSource()).id;
    saw(drive, id);
    if (!expect.empty() && id != expect) {
        audio_.closeCD();
        return Open::OtherDisc;
    }
    return Open::Ready;
}

CdDeck::Start CdDeck::startDiscTrack(int number) {
    return audio_.playCDTrack(number) ? Start::Started : Start::Failed;
}

// A start that fails takes nothing away: neither the disc's turn nor what it interrupted.
CdDeck::Start CdDeck::startPath(const std::string& path) {
    const Context c = context();
    const Session s = session_;
    const Start   r = tryPath(path);
    if (r != Start::Started) { context_ = c; session_ = s; }
    return last_start_ = r;
}

CdDeck::Start CdDeck::tryPath(const std::string& path) {
    auto turn = [&] { context_ = Context::Playlist; session_ = {}; };

    std::string id, drive; int n = 0;
    if (cdid::parse(path, id, n)) {
        drive = driveOf(id);
        if (drive.empty()) { lookOnce(); drive = driveOf(id); }
        if (drive.empty()) return Start::NoDisc;       // no drive is touched for that
        turn();
        switch (ensureOpen(drive, id)) {
            case Open::Ready:     break;
            case Open::Busy:      return Start::Busy;
            case Open::NoDisc:    return Start::NoDisc;
            case Open::OtherDisc: return Start::OtherDisc;
        }
        // Its disc is the loaded one from now on, so that titles, the release and a rip
        // speak of the disc that is in the machine.
        if (disc_.id != id || disc_.drive != drive) adopt(discFrom(audio_.cdSource()));
        return startDiscTrack(n);
    }
    if (parseCDPath(path, drive, n)) {                 // a disc that was loaded the old way
        turn();
        switch (ensureOpen(drive, {})) {
            case Open::Ready: return startDiscTrack(n);
            case Open::Busy:  return Start::Busy;
            default:          return Start::NoDisc;
        }
    }
    turn();
    if (audio_.cdMode()) audio_.closeCD();
    return audio_.play(path) ? Start::Started : Start::Failed;
}

CdDeck::Start CdDeck::playDiscRow(std::size_t row, bool keep_session) {
    const auto end = [this](Start s) { return last_start_ = s; };
    if (!hasOwnList() || row >= list_.size()) return end(Start::Failed);
    std::string drive; int n = 0;
    if (!parseCDPath(list_.at(row).path, drive, n)) return end(Start::Failed);
    if (inUse(disc_.drive)) return end(Start::Busy);
    if (context() == Context::Playlist) {
        if (keep_session) remember(); else session_ = {};
        context_ = Context::Disc;
    }
    syncModes();
    switch (ensureOpen(disc_.drive, disc_.id)) {
        case Open::Ready:     break;
        case Open::Busy:      return end(Start::Busy);
        case Open::NoDisc:    return end(Start::NoDisc);
        case Open::OtherDisc: return end(Start::OtherDisc);
    }
    list_.selectAt(row);
    return end(startDiscTrack(n));
}

bool CdDeck::discNext() {
    if (!hasOwnList()) return false;
    syncModes();
    const std::size_t was = list_.current();
    if (!list_.next()) return false;
    if (playDiscRow(list_.current()) == Start::Started) return true;
    list_.selectAt(was);
    return false;
}

bool CdDeck::discPrevious() {
    if (!hasOwnList()) return false;
    syncModes();
    if (!list_.previous()) return false;
    return playDiscRow(list_.current()) == Start::Started;
}

void CdDeck::discTrackEnded() {
    syncModes();
    if (list_.repeatMode() == RepeatMode::One) {
        if (playDiscRow(list_.current()) != Start::Started) audio_.stop();
        return;
    }
    // The end of the disc is the end: what it interrupted waits until it is asked for.
    if (!discNext()) audio_.stop();
}

// ─── The playlist ────────────────────────────────────────────────────────────────

bool CdDeck::playlistNext() {
    const std::size_t was = playlist_.current();
    for (std::size_t tries = playlist_.size(); tries > 0; --tries) {
        const auto p = playlist_.next();
        if (!p) break;
        const Start s = startPath(*p);
        // A file that does not open is what it always was: the end of the road until the
        // listener does something. Only a CD entry without its disc is passed over.
        if (s == Start::Started || !cdid::isPath(*p)) return true;
        Log::writef("cd", "passed over, its disc is not there: %s", p->c_str());
    }
    playlist_.selectAt(was);
    return false;
}

bool CdDeck::playlistPrevious() {
    const std::size_t was = playlist_.current();
    for (std::size_t tries = playlist_.size(); tries > 0; --tries) {
        const std::size_t before = playlist_.current();
        const auto p = playlist_.previous();
        if (!p) break;
        const Start s = startPath(*p);
        if (s == Start::Started || !cdid::isPath(*p)) return true;
        if (playlist_.current() == before) break;                   // the first row
    }
    playlist_.selectAt(was);
    return false;
}

bool CdDeck::playQueue() {
    while (!playlist_.queueEmpty()) {
        const auto e = playlist_.queuePop();
        if (!e) break;
        audio_.clearNext();
        const Start s = startPath(e->path);
        if (s == Start::Started || !isCDTrackPath(e->path)) return true;
        Log::writef("cd", "queue: passed over, its disc is not there: %s", e->path.c_str());
    }
    return false;
}

bool CdDeck::resumeSession() {
    if (!session_.valid) return false;
    const Session s = session_;
    if (startPath(s.path) != Start::Started) return false;
    if (!s.live && s.pos > 1.0) audio_.seekTo(s.pos);
    return true;
}
