// Engine.cpp - see Engine.h.
//
// onPreloadNext and onTrackEnd are the auto-advance policy that lived in
// main.cpp as two lambdas until step B2a. They are MOVED, not rewritten: the
// code and its comments are the ones that were tested there, with `audio` and
// `playlist` now members and the two calls into the UI now optional hooks.
#include "Engine.h"
#include "LocalPlayer.h"      // cdInfo, recorderInfo

#include "AudioManager.h"
#include "Log.h"
#include "NextArm.h"
#include "PlaylistManager.h"
#include "StringUtils.h"
#include "AudioExts.h"
#include "CueResolve.h"
#include "Version.h"

#include <chrono>
#include <ctime>
#include <cmath>
#include <filesystem>

namespace { thread_local bool t_on_clock = false; }

bool Engine::onClockThread() { return t_on_clock; }

Engine::Engine(AudioManager& audio, PlaylistManager& playlist, CdDeck::IdFn disc_id)
    : audio_(audio), playlist_(playlist), lists_(playlist), services_(audio, playlist), edit_(playlist, lists_, services_, audio),
      deck_(audio, playlist, disc_id ? std::move(disc_id) : [](int, int, const std::vector<std::uint32_t>&) { return std::string(); }) {
    deck_.setDrives([this] { return drives ? drives() : std::vector<std::string>(); });
    deck_.setInUse([this](const std::string& d) { return rip_active_ && d == rip_drive_; });
    deck_.setDiscChanged([this] { onDiscChanged(); });
    edit_.on_clear = [this] { deck_.dropSession(); };       // what the disc interrupted went with the playlist
    deck_.setEach([this](const std::function<void(PlaylistManager&)>& f) { lists_.each(f); });
    services_.drain = [this] {
        const bool changed = lists_.tick();              // and what has changed goes to disk
        if (const std::string why = lists_.takeError(); !why.empty()) services_.tell({ services::Notice::Kind::PlaylistsNotSaved, why, "", "" });
        if (const std::string name = lists_.takeKept(); !name.empty()) services_.tell({ services::Notice::Kind::PlaylistKept, name, "", "" });
        return changed;
    };
    services_.disc_row = [this](int track) {
        for (const PlaylistManager* l : { &std::as_const(deck_).rows(), static_cast<const PlaylistManager*>(&playlist_) })
            for (std::size_t i = 0; i < l->size(); ++i)
                if (cdTrackNumber(l->at(i).path) == track) return l->at(i).display_title;
        return std::string();
    };
    // The first line a process writes to the log is slow: the logger looks through
    // its folder for old files to trim (1.8 s were measured in a full temporary
    // folder). That must not happen inside a tick, at a track boundary. So it
    // happens here, before anything plays.
    Log::write("engine", "engine created");
}

Engine::~Engine() { stopClock(); }

void Engine::installAdvancePolicy() {
    audio_.setPreloadNextCallback([this]() { onPreloadNext(); });
    audio_.setTrackEndCallback([this]() { onTrackEnd(); });
}

void Engine::tick() {
    const auto t0 = std::chrono::steady_clock::now();
    // Commands that were posted from other threads, in the order they came.
    bool commanded = false;
    {
        std::deque<engineproto::Command> todo;
        { std::lock_guard<std::mutex> lk(q_mtx_); todo.swap(q_); }
        commanded = !todo.empty();
        for (const engineproto::Command& c : todo) {
            const engineproto::Reply r = execute(c);
            if (on_reply) on_reply(r);
        }
    }
    // Order as in the UI loop this came from: the callbacks fired by pollEvents
    // advance the playlist index, and arming must see the index after that.
    if (rip_active_ && audio_.cdMode() && audio_.cdSource().driveLetter() == rip_drive_) audio_.clearTrackEnd();      // a callback that was under way: see Cmd::CdQuietReader
    audio_.pollEvents();
    // Arm only while a LOCAL FILE is actively sounding. CD and stream modes never
    // preload (their transitions are hard cuts by design), stopped has nothing to
    // follow, and a podcast episode is standalone (it must never run on into the music).
    // These guards were UIManager::reconcileNextArm's, moved with the call.
    if (audio_.state() != PlaybackState::Stopped && !audio_.streamMode() && !audio_.cdMode()
        && !services_.playingEpisode())
        ::reconcileNextArm(audio_, playlist_, armed_next_, failed_next_);
    ticks_.fetch_add(1, std::memory_order_relaxed);
    // The services look at what is playing 20 times a second: often enough for
    // rules that count in whole seconds, and after the advance above, as the
    // UI loop had it.
    if (t0 - last_services_at_ >= std::chrono::milliseconds(50)) {
        last_services_at_ = t0;
        services_.tick((long)std::time(nullptr));
        // The reader found the tray open while the disc played.
        if (audio_.cdMode() && audio_.cdSource().mediaRemoved()) {
            // Silence, and nothing starts by itself: not the playlist, and not what played
            // before the disc. Its tracks in the playlist stay and wait for it.
            const std::string drive = audio_.cdSource().driveLetter();
            audio_.stop();
            audio_.closeCD();
            audio_.clearTrackEnd();
            dropDisc(drive, true);
        }
        if (on_facts) on_facts(facts());
    }
    // Tell whoever listens when the situation changed: at once after a command
    // (so what a command did is never skipped over by the next one), otherwise
    // looked at 20 times a second at most. A status is a handful of strings.
    if (on_status && (commanded || t0 - last_status_at_ >= std::chrono::milliseconds(50))) {
        last_status_at_ = t0;
        engineproto::Status now = status();
        if (!engineproto::sameSituation(now, last_status_)) { last_status_ = now; on_status(last_status_); }
    }
    const auto ms = (std::uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - t0).count();
    if (ms > longest_tick_ms_.load(std::memory_order_relaxed)) longest_tick_ms_.store(ms, std::memory_order_relaxed);
}

void Engine::startClock(int period_ms) {
    if (clock_run_.exchange(true)) return;
    period_ms_ = period_ms > 0 ? period_ms : 10;
    audio_.setWake([this] { { std::lock_guard<std::mutex> lk(woken_mtx_); woken_ = true; } woken_cv_.notify_one(); });
    clock_ = std::thread([this]() {
        t_on_clock = true;
        while (clock_run_.load(std::memory_order_acquire)) {
            {
                Guard g(*this);
                // Asked again under the lock: stopClock() may have been called
                // by the thread that held it.
                if (clock_run_.load(std::memory_order_acquire)) {
                    tick();
                    clock_ticks_.fetch_add(1, std::memory_order_relaxed);
                }
            }
            // A station that is connected does not wait for the period to end.
            std::unique_lock<std::mutex> lk(woken_mtx_);
            woken_cv_.wait_for(lk, std::chrono::milliseconds(period_ms_), [this] { return woken_; });
            woken_ = false;
        }
    });
}

// MUST be called without the lock held: the clock thread may be waiting for it
// and could then never see the flag. The UI gives the lock up before it calls.
void Engine::stopClock() {
    if (!clock_run_.exchange(false)) return;
    if (clock_.joinable()) clock_.join();
    audio_.setWake({});
}

// ── Preload-only callback (after crossfade swap) ──────────────────
// Accounts for WHAT the swap consumed - the one job the reconcile poll
// (XF C3, UIManager::reconcileNextArm) cannot do, because only this
// callback fires exactly once per completed swap.
//
// Since C3 the armed track can be the QUEUE HEAD, and a completed
// crossfade consumes it WITHOUT passing through the track-end callback's
// queue-pop (a crossfade completion raises preload_next_flag_, never
// track_ended_flag_). The head must be popped HERE, or it stays queued,
// the poll re-arms the same entry on the next tick, and queue item 1
// replays forever - never advancing, never returning to the playlist_.
//
// The identity test is exact: installPendingSwap() ran at the top of
// THIS pollEvents pass (C1), so currentTrack() is already the swapped-in
// track, and its .path is the verbatim string the poll armed from
// queueAt(0) (LocalFileSource carries the open path unchanged). If the
// head does NOT match, the head was removed or replaced mid-fade while
// the committed fade played the old entry anyway - nothing to consume,
// leave the queue alone.
//
// Queue empty -> the swap consumed the playlist successor: advance the
// index past it, as always. The repeat-one check is real since XF item
// 4: next() NAVIGATES under repeat-one now (the old identity early
// return is gone), and a swap cannot happen under repeat-one anyway
// (R1a/b) - the guard keeps that invariant local. The pop deliberately
// does NOT advance the playlist index - a queued track is an override
// lane, and afterwards playback resumes from the playlist position it
// interrupted, exactly as the track-end pop path behaves.
void Engine::onPreloadNext() {
    if (!playlist_.queueEmpty() &&
        playlist_.queueAt(0).path == audio_.currentTrack().path) {
        playlist_.queuePop();
        return;
    }
    if (playlist_.queueEmpty() &&
        playlist_.repeatMode() != RepeatMode::One)
        playlist_.next();
    // Queue has items but the head was not what swapped in: leave the
    // playlist index where it is - on_track_end_ / the poll handle it.
}

// ── Auto-advance callback ─────────────────────────────────────────
void Engine::onTrackEnd() {
    advances_.fetch_add(1, std::memory_order_relaxed);
    if (t_on_clock) clock_advances_.fetch_add(1, std::memory_order_relaxed);
    Log::write("engine", t_on_clock ? "track end handled on the engine's own clock"
                                    : "track end handled from the UI loop");
    // Podcast episode finished: mark it played and STOP - no auto-advance
    // into the music queue. The hook is set once the UI exists.
    if (services_.episodeTrackEnded()) return;

    // ── Gapless-splice advance: account, never restart ────────────
    // When crossfade is inactive at a boundary (crossfade_secs 0, or a
    // varispeed track end - speed != 1 suppresses the fade trigger but
    // not arming), the audio thread's splice already swapped the armed
    // track in: it IS playing. This callback's only job then is the
    // same accounting the crossfade-completion callback does - pop the
    // consumed queue head, or advance the playlist index - and NOT the
    // restart-from-zero it used to do, which doubled the first ~10-90ms
    // of the track (audible on a quiet intro). Identity test exact as
    // in the preload callback: installPendingSwap ran at the top of
    // this pollEvents pass, and paths ride verbatim.
    if (audio_.takeTrackEndAdvanced()) {
        if (!playlist_.queueEmpty() &&
            playlist_.queueAt(0).path == audio_.currentTrack().path)
            playlist_.queuePop();
        else if (playlist_.queueEmpty() &&
                 playlist_.repeatMode() != RepeatMode::One)
            playlist_.next();
        return;
    }

    const auto started = [this] { if (deck_.lastStart() == CdDeck::Start::Started) restarts_.fetch_add(1, std::memory_order_relaxed); };

    // ── The disc's own list plays ─────────────────────────────────
    // It goes on in that list and stops at its end. The playlist and the
    // queue wait (CdDeck.h).
    if (deck_.discPlays()) {
        if (playlist_.repeatMode() == RepeatMode::One) services_.trackReplayed();
        deck_.discTrackEnded();
        if (audio_.state() != PlaybackState::Stopped) started();
        return;
    }

    // ── Queue priority ────────────────────────────────────────────
    // An entry whose disc is not there is dropped, and the next one tried.
    if (deck_.playQueue()) { started(); return; }

    // ── Repeat-one: replay the current row ────────────────────────
    // ABOVE the advance on purpose (XF item 4): next() navigates under
    // repeat-one, so that n and p work.
    if (playlist_.repeatMode() == RepeatMode::One) {
        if (auto p = playlist_.currentPath(); p.has_value()) {
            // Tell the scrobbler a NEW PASS of the same track is starting.
            // It identifies tracks by metadata, which does not change on a
            // loop, so without this the repeat is read as the play already
            // counted and never scrobbles again. Only the threshold decides
            // whether the new pass earns a scrobble; this just stops the
            // guard from suppressing it. Reachable by files and CD only -
            // a stream never fires this callback.
            services_.trackReplayed();
            if (deck_.startPath(p.value()) != CdDeck::Start::Started && isCDTrackPath(p.value()))
                audio_.stop();      // its disc is gone
            started();
        } else audio_.stop();       // the list was emptied or deleted while it played
        return;
    }

    // ── Normal playlist advance ───────────────────────────────────
    // Files, stations and CD tracks alike, on both systems. A CD track whose
    // disc is not there is passed over.
    if (deck_.playlistNext()) started();
    else {
        // End of playlist (repeat off, shuffle order exhausted or last
        // row done): STOP. Without this the callback returned having
        // done nothing while the engine stayed in Playing at EOF -
        // silence out, position pinned at full duration, and
        // track_ended re-firing every callback pass - so the UI showed
        // the finished track "playing" at 3:34/3:34 forever. stop()
        // from inside on_track_end_ is the podcast-finish path's
        // proven shape (UIManager::onEpisodeTrackEnd), and it also
        // clears track_ended_flag_, ending the re-fire loop. Matches
        // what n at the end of the playlist has always done.
        audio_.stop();
    }
}

// ── Commands and status ──────────────────────────────────────────────────────

bool Engine::post(engineproto::Command c) {
    std::lock_guard<std::mutex> lk(q_mtx_);
    if (q_.size() >= 64) return false;
    q_.push_back(std::move(c));
    return true;
}

engineproto::Status Engine::status() const {
    engineproto::Status s;
    s.version = REMOCT_VERSION;
    const PlaybackState st = audio_.state();
    s.state = st == PlaybackState::Playing ? "playing" : st == PlaybackState::Paused ? "paused" : "stopped";
    s.stream = audio_.streamMode();
    if (st != PlaybackState::Stopped) {
        if (s.stream) {
            s.path     = audio_.streamUrl();
            s.title    = audio_.streamNowPlaying();
            s.position = (double)audio_.streamPositionSec();
        } else {
            const TrackInfo& t = audio_.currentTrack();
            s.path = t.path; s.title = t.title; s.artist = t.artist; s.album = t.album;
            if (audio_.cdMode()) {
                s.position = (double)audio_.cdPositionSec(); s.duration = (double)audio_.cdDurationSec();
                // The file's facts are empty then. What the disc's own words are:
                const nowplaying::Record rec = services_.nowPlaying();
                if (rec.kind == nowplaying::Kind::Disc) { s.title = rec.title; s.artist = rec.artist; s.album = rec.album; }
                const int n = audio_.cdCurrentTrack();
                if (n != CDSource::kNoTrack && deck_.disc().loaded() && deck_.disc().drive == audio_.cdSource().driveLetter())
                    s.path = cdid::make(deck_.disc().id, n);
            }
            else                 { s.position = audio_.positionSec();           s.duration = audio_.durationSec(); }
        }
    }
    s.volume  = (int)std::lround(audio_.volume() * 100.0f);
    s.shuffle = playlist_.shuffle();
    s.repeat  = playlist_.repeatMode() == RepeatMode::One ? "one" : playlist_.repeatMode() == RepeatMode::All ? "all" : "off";
    s.queue_length      = playlist_.queueSize();
    s.playlist_length   = (int)playlist_.size();
    s.playlist_index    = (int)playlist_.current();
    s.recording         = audio_.streamRecorder().recording();
    s.playlist_revision = playlist_.contentRevision();
    s.play_generation   = audio_.playGeneration();
    const CdDisc& d = deck_.disc();
    s.disc_drive  = d.drive; s.disc_id = d.id;
    s.disc_tracks = (int)d.tracks.size();
    s.disc_plays  = std::as_const(deck_).discPlaysNow();
    s.disc_waits  = deck_.session().valid ? deck_.session().path : std::string();
    return s;
}

// ── The CD beside the playlist ───────────────────────────────────────────────

// The loaded disc is another one than before, or none. What was said about the old
// one goes; tracks of this one that are in the playlist brought their words along.
void Engine::onDiscChanged() {
    ++cd_rev_; ++cd_load_;
    std::map<int, nowplaying::DiscTrack> titles;
    bool assumed = false;
    if (deck_.disc().loaded())
        for (const int n : deck_.allTracks())
            if (const cdid::Note* w = deck_.note(cdid::make(deck_.disc().id, n)); w && !w->title.empty()) {
                titles[n] = { w->title, w->artist, w->album };
                assumed = assumed || w->assumed;
            }
    if (titles.empty()) services_.clearDiscTitles();
    else                setDiscTitles(std::move(titles), assumed);
}

void Engine::setDiscTitles(std::map<int, nowplaying::DiscTrack> titles, bool assumed) {
    if (deck_.disc().loaded()) {
        const auto note = [&](int n) {
            cdid::Note w;
            if (const auto it = titles.find(n); it != titles.end()) { w.title = it->second.title; w.artist = it->second.artist; w.album = it->second.album; w.assumed = assumed; }
            return w;
        };
        PlaylistManager& rows = deck_.rows();
        for (std::size_t i = 0; i < rows.size(); ++i) {
            std::string drive; int n = 0;
            if (!parseCDPath(rows.at(i).path, drive, n) || drive != deck_.disc().drive) continue;
            if (const cdid::Note w = note(n); !w.title.empty()) rows.setDisplayTitle(i, CdDeck::titleOf(n, w));
        }
        deck_.renameEntries(note);
    }
    if (titles.empty() && !assumed) services_.clearDiscTitles();
    else                            services_.setDiscTitles(std::move(titles), assumed);
    ++cd_rev_;
}

const CdSheet& Engine::cdSheet() {
    if (cd_sheet_.rev != cd_rev_) {
        cd_sheet_.rev     = cd_rev_;
        cd_sheet_.load    = cd_load_;
        cd_sheet_.disc    = deck_.disc();
        cd_sheet_.rows    = deck_.hasOwnList() ? deck_.rows().entries() : std::vector<PlaylistEntry>();
        cd_sheet_.titles  = services_.discTitles();
        cd_sheet_.assumed = services_.discAssumed();
    }
    return cd_sheet_;
}

void Engine::dropDisc(const std::string& drive, bool while_playing) {
    if (deck_.disc().drive == drive) deck_.unload();
    else if (!deck_.disc().loaded()) services_.clearDiscTitles();     // titles that were told for rows of an older interface
    deck_.forgetDrive(drive);
    // An interface that knows nothing of the deck wrote its rows into the playlist by
    // itself (Cmd::CdOpen). Entries that carry a disc ID stay: they wait for their disc.
    auto of_it = [&](const PlaylistEntry& e) { std::string d; int n = 0; return parseCDPath(e.path, d, n) && d == drive; };
    for (std::size_t i = 0; i < lists_.count(); ++i) edit(lists_.idAt(i)).removeIf(of_it);
    edit().queueRemoveIf(of_it);
    services_.tell({ services::Notice::Kind::CdGone, drive, while_playing ? "playing" : "", "" });
}

bool Engine::openAgain(const std::string& drive) {
    if (audio_.cdMode()) return true;            // open and active
    if (drive.empty())   return false;           // no disc known to open
    switch (deck_.ensureOpen(drive, {})) {
        case CdDeck::Open::Ready: services_.tell({ services::Notice::Kind::CdOpenedAgain, drive, "", "" }); return true;
        case CdDeck::Open::Busy:  services_.tell({ services::Notice::Kind::CdBusy, drive, "", "" });        return false;
        default:                  dropDisc(drive, false);                                                   return false;
    }
}

void Engine::sayCd(CdDeck::Start s, const std::string& path, engineproto::Reply& r) {
    using K = services::Notice::Kind;
    r.code = (int)s;
    std::string drive; int n = 0;
    const bool row_of_drive = parseCDPath(path, drive, n);
    switch (s) {
        case CdDeck::Start::Started: return;
        case CdDeck::Start::Failed:                      // a file that does not open is no refusal, as before
            r.started = false;
            if (isCDTrackPath(path)) { r.result = engineproto::Result::Refused; r.message = "the track can not be played"; }
            return;
        case CdDeck::Start::Busy:
            r.result = engineproto::Result::Refused;
            r.message = rip_active_ ? "the CD is being ripped" : "the CD drive is busy";
            services_.tell({ K::CdBusy, row_of_drive ? drive : deck_.disc().drive, "", "" });
            return;
        case CdDeck::Start::NoDisc:
        case CdDeck::Start::OtherDisc:
            r.result = engineproto::Result::Refused;
            if (row_of_drive) { r.message = "the disc is not in the drive any more"; dropDisc(drive, false); return; }
            const cdid::Note* w = deck_.note(path);
            const std::string album = w ? w->album : std::string();
            r.message = album.empty() ? "this CD is not in a drive" : "this CD is not in a drive: " + album;
            services_.tell({ K::CdMissing, album, path, "" });
            return;
    }
}

void Engine::start(const std::string& path, engineproto::Reply& r, bool by_name) {
    // Asked for by name: worth a look into the drives, even if one was taken before.
    if (by_name && drives && cdid::isPath(path) && !deck_.available(path)) deck_.lookInto(drives());
    const bool was_open = audio_.cdMode();
    const CdDeck::Start s = deck_.startPath(path);
    std::string drive; int n = 0;
    if (s == CdDeck::Start::Started && !was_open && parseCDPath(path, drive, n))
        services_.tell({ services::Notice::Kind::CdOpenedAgain, drive, "", "" });      // it may be another disc
    sayCd(s, path, r);
}

// The rows of another list come to where the playing ones are. Whatever its row is, it is
// another track than the one that was counted last.
void Engine::makePlaying(int list) {
    if (list == lists_.playing() || !lists_.play(list)) return;
    services_.rowMovedTo(-1);
}

// The playlists as an interface is told of them. How long a list is altogether is counted
// when its rows have changed, not at every look.
std::vector<ListInfo> Engine::listInfos() {
    std::vector<ListInfo> out;
    const std::size_t n = std::min<std::size_t>(lists_.count(), 1000);        // more than that no message takes
    out.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        ListInfo x;
        x.id = lists_.idAt(i); x.name = lists_.name(x.id);
        const PlaylistManager& l = std::as_const(lists_).rows(x.id);
        x.rows = l.size(); x.row = l.current(); x.rev = l.rowsRevision(); x.base = l.rowsBase(); x.content = l.contentRevision();
        x.sort = static_cast<int>(l.sortMode()); x.pending = l.pendingCount(); x.loading = l.isLoading();
        const auto [it, fresh] = list_sums_.try_emplace(x.id);
        ListSum& s = it->second;
        if (fresh || s.rev != x.rev) {
            s = {}; s.rev = x.rev;
            for (const PlaylistEntry& e : l.entries()) { if (e.duration_sec > 0) s.seconds += static_cast<std::uint64_t>(e.duration_sec); s.discs = s.discs || cdid::isPath(e.path); }
        }
        x.seconds = s.seconds; x.discs = s.discs;
        out.push_back(std::move(x));
    }
    if (list_sums_.size() > n) std::erase_if(list_sums_, [this](const auto& s) { return !lists_.has(s.first); });
    return out;
}

void Engine::startRow(std::size_t row, engineproto::Reply& r, int list) {
    list = which(list);
    const std::string path = lists_.rows(list).at(row).path;
    // A CD track whose disc is not there changes nothing: what plays goes on, from its own row.
    const bool cd = isCDTrackPath(path);
    if (cd) { start(path, r, /*by_name=*/true); if (r.result != engineproto::Result::Ok) return; }
    makePlaying(list);
    playlist_.selectAt(row);
    r.row_changed = true;
    if (!cd) start(path, r, /*by_name=*/true);
}

cdid::Note Engine::discNote(int track) const {
    cdid::Note w;
    const auto& titles = services_.discTitles();
    if (const auto it = titles.find(track); it != titles.end()) {
        w.title = it->second.title; w.artist = it->second.artist; w.album = it->second.album; w.assumed = services_.discAssumed();
    }
    return w;
}

// A row of the disc's own list was asked for. The disc itself may be gone, or be
// another one: then the deck shows what is there.
void Engine::afterDiscRow(CdDeck::Start s, engineproto::Reply& r) {
    const std::string drive = deck_.disc().drive;
    r.code = (int)s;
    if (s == CdDeck::Start::Started) return;
    if (s == CdDeck::Start::OtherDisc) {
        deck_.load(drive, false);
        r.result = engineproto::Result::Refused; r.message = "another disc is in the drive";
        services_.tell({ services::Notice::Kind::CdSwapped, drive, "", "" });
        return;
    }
    sayCd(s, drive + ":CD Track 00", r);         // any row of that drive says which drive it is
}

engineproto::Reply Engine::cd(const engineproto::Command& c) {
    using namespace engineproto;
    Reply r;
    auto refuse = [&](const std::string& why) { r.result = Result::Refused; r.message = why; };
    auto openSaid = [&](CdDeck::Open o) {
        r.code = (int)o;
        if      (o == CdDeck::Open::Busy)      refuse(rip_active_ ? "the CD is being ripped" : "the CD drive is busy");
        else if (o == CdDeck::Open::NoDisc)    refuse("no audio disc in that drive");
        else if (o == CdDeck::Open::OtherDisc) refuse("another disc is in the drive");
        return o == CdDeck::Open::Ready;
    };
    switch (c.cmd) {
        case Cmd::CdLoad: {
            // The old way takes the place of a playlist, and plays from it. If it comes to
            // nothing, the list that plays stays the one that did.
            const int was = lists_.playing();
            if (c.flag) lists_.play(which(c.list));
            const auto back = [&] { if (c.flag && was != 0 && !(deck_.disc().loaded() && deck_.disc().in_playlist)) lists_.play(was); };
            if (!c.text.empty()) { if (!openSaid(deck_.load(c.text, c.flag))) back(); break; }
            CdDeck::Open o = CdDeck::Open::NoDisc;               // no drive was named: the first with a disc in it
            for (const std::string& d : drives ? drives() : std::vector<std::string>()) {
                const CdDeck::Open x = deck_.load(d, c.flag);
                if (x == CdDeck::Open::Ready) { o = x; break; }
                if (x == CdDeck::Open::Busy) o = x;
            }
            if (!openSaid(o)) { back(); if (o == CdDeck::Open::NoDisc) r.message = "no audio disc in a drive"; }
            break;
        }
        case Cmd::CdCheck: {
            const std::string drive = deck_.disc().drive;
            if (drive.empty()) { r.code = (int)CdDeck::Open::NoDisc; refuse("no CD is loaded"); break; }
            const CdDeck::Open o = deck_.check();
            openSaid(o);
            if (o == CdDeck::Open::Busy)      services_.tell({ services::Notice::Kind::CdBusy, drive, "", "" });
            if (o == CdDeck::Open::NoDisc)    dropDisc(drive, false);
            if (o == CdDeck::Open::OtherDisc) {
                deck_.load(drive, deck_.disc().in_playlist);
                services_.tell({ services::Notice::Kind::CdSwapped, drive, "", "" });
            }
            break;
        }
        case Cmd::CdForget: {
            // It plays from there: strict drives want it stopped before anything else, and
            // the handle has to be closed (the media-removal unlock is in its destructor).
            const std::string drive = c.text.empty() ? deck_.disc().drive : c.text;
            if (drive.empty()) break;
            if (audio_.cdMode() && audio_.cdSource().driveLetter() == drive) { audio_.stop(); audio_.clearTrackEnd(); }
            if (deck_.disc().drive == drive) deck_.unload();
            deck_.forgetDrive(drive);
            break;
        }
        case Cmd::CdLook: {
            std::vector<std::string> which;
            if (c.text.empty()) { if (drives) which = drives(); }
            else for (std::size_t i = 0; i <= c.text.size(); ) {
                const std::size_t e = std::min(c.text.find(',', i), c.text.size());
                if (e > i) which.push_back(c.text.substr(i, e - i));
                i = e + 1;
            }
            deck_.lookInto(which);
            break;
        }
        case Cmd::CdPlayRow:
            if (!deck_.hasOwnList())                                 { refuse("no CD is loaded"); break; }
            if ((std::size_t)c.index >= deck_.rows().size())         { refuse("no such track"); break; }
            // An episode keeps its own place and is not gone back to from here.
            afterDiscRow(deck_.playDiscRow((std::size_t)c.index, !services_.playingEpisode()), r);
            break;
        case Cmd::CdResume: {
            if (!deck_.session().valid) { refuse("nothing waits"); break; }
            const std::string path = deck_.session().path;
            if (drives && cdid::isPath(path) && !deck_.available(path)) deck_.lookInto(drives());
            if (deck_.resumeSession()) { services_.playGoesOn(path); break; }
            sayCd(deck_.lastStart(), path, r);
            if (r.result == Result::Ok) refuse("that can not be played any more");
            break;
        }
        case Cmd::CdAppend: {
            if (!deck_.disc().loaded()) { refuse("no CD is loaded"); break; }
            const int list = which(c.list);
            if (c.flag) {
                // In the place of the playlist. A disc that was loaded the old way has its
                // rows in it, so it gets a list of its own first.
                if (deck_.disc().in_playlist && !openSaid(deck_.load(deck_.disc().drive, false))) break;
                // Another list than the one that plays: what plays has no part in this.
                const bool plays = list == lists_.playing();
                if (plays && audio_.state() != PlaybackState::Stopped && !deck_.discPlays()) audio_.stop();
                edit(list).clear();
                if (plays) audio_.clearNext();
            }
            std::vector<int> tracks;
            for (std::size_t i = 0; i < c.text.size(); ) {
                const std::size_t e = std::min(c.text.find(',', i), c.text.size());
                tracks.push_back(std::atoi(c.text.substr(i, e - i).c_str()));
                i = e + 1;
            }
            if (tracks.empty()) tracks = deck_.allTracks();
            r.code = deck_.append(lists_.rows(list), tracks, [this](int n) { return discNote(n); });
            break;
        }
        default: break;
    }
    return r;
}

// `start` false: the rows are added and nothing else happens (Cmd::PlaylistAdd).
void Engine::playNamed(const std::string& text, engineproto::Reply& r, bool start, int list) {
    namespace fs = std::filesystem;
    list = which(list);
    PlaylistEdit&          to   = edit(list);
    const PlaylistManager& rows = lists_.rows(list);
    using engineproto::Result;
    auto refuse = [&](const char* why) { r.result = Result::Refused; r.message = why; };
    auto startAt = [&](std::size_t row) {
        if (row == std::string::npos) { refuse("nothing to play"); return; }
        if (!start) return;                                       // added; that was all that was asked
        const std::string p = rows.at(row).path;
        startRow(row, r, list);
        if (r.result == Result::Ok && !r.started && !isStreamPath(p)) refuse("it can not be played");      // a station connects in the background
    };
    if (isStreamPath(text)) { startAt(to.addStream(text, PlaylistManager::streamLabel(text))); return; }
    if (cdid::isPath(text)) {                                     // a track of a disc, if it is known here
        std::size_t row = rows.indexOfPath(text);
        std::string id; int n = 0;
        if (row == std::string::npos && cdid::parse(text, id, n) && id == deck_.disc().id) {
            engineproto::Command k; k.cmd = engineproto::Cmd::CdAppend; k.text = std::to_string(n); k.list = list;
            cd(k);
            row = rows.indexOfPath(text);
        }
        if (row == std::string::npos) { refuse("that disc is not loaded"); return; }
        startAt(row);
        return;
    }
    if (isCDTrackPath(text)) { refuse("a CD track is played from the drive list"); return; }
    if (cue::isCuePath(text)) {
        cue::VirtualTrack vt;
        if (!cue::resolve(text, vt) || !vt.playable) { refuse("that cue track can not be played"); return; }
        startAt(to.addTrack(text));
        return;
    }
    std::error_code ec;
    const fs::path p = cue::detail::toFsPath(text);
    if (fs::is_directory(p, ec) && !ec) {
        const std::size_t before = rows.size();
        to.addDirectory(text);
        if (rows.size() == before) { refuse("nothing new to play in that folder"); return; }
        startAt(before);
        return;
    }
    if (!fs::is_regular_file(p, ec) || ec) { refuse("no such file"); return; }
    if (cue::isSheetFile(text)) {
        const std::size_t first = to.addCueAlbum(text);
        if (first == std::string::npos) { refuse("no playable track in that cue sheet"); return; }
        startAt(first);
        return;
    }
    const std::string ext = audioext::extensionOf(text);
    if (ext == ".m3u" || ext == ".m3u8" || ext == ".pls" || ext == ".xspf") {
        const std::size_t before = rows.size();
        to.loadPlaylist(text);
        if (rows.size() == before) { refuse("nothing new to play in that playlist"); return; }
        startAt(before);
        return;
    }
    if (!PlaylistManager::isSupportedAudio(text)) { refuse("not something that can be played"); return; }
    startAt(to.addTrack(text));
}

void Engine::queueNamed(const std::string& text, engineproto::Reply& r) {
    using engineproto::Result;
    PlaylistEntry e;
    int disc_track = 0;
    if (std::string id; cdid::parse(text, id, disc_track)) {
        // A track of the loaded disc, under the disc's name: the queue may come to it
        // when the disc is gone, and then no other disc may be played in its place.
        if (id == deck_.disc().id) e = deck_.entryFor(disc_track, [this](int n) { return discNote(n); });
        else if (const std::size_t row = playlist_.indexOfPath(text); row != std::string::npos) e = playlist_.at(row);
        if (e.path.empty()) { r.result = Result::Refused; r.message = "that disc is not loaded"; return; }
    } else if (isStreamPath(text)) {
        e.path = text; e.display_title = PlaylistManager::streamLabel(text);
    } else if (cue::isCuePath(text)) {
        cue::VirtualTrack vt;
        if (!cue::resolve(text, vt) || !vt.playable) { r.result = Result::Refused; r.message = "that cue track can not be played"; return; }
        e.path = text; e.display_title = PlaylistManager::displayTitleFor(text, vt.performer, vt.title); e.duration_sec = vt.duration_sec;
    } else {
        std::error_code ec;
        if (!PlaylistManager::isSupportedAudio(text) || !std::filesystem::is_regular_file(cue::detail::toFsPath(text), ec) || ec) {
            r.result = Result::Refused; r.message = "not a file that can be queued"; return;
        }
        // The file's name stands for its title here; the UI's own queue key reads the tags.
        e.path = text; e.display_title = PlaylistManager::displayTitleFor(text, "", "");
    }
    playlist_.queueAdd(e);
    audio_.clearNext();        // whatever was armed is no longer what plays next
}

Integrations::Facts Engine::facts() const {
    Integrations::Facts f;
    f.rec    = services_.nowPlaying();
    f.state  = audio_.state();
    f.stream = audio_.streamMode();
    if (f.stream) { f.station_line = audio_.streamNowPlaying(); f.station_art = audio_.streamArtUrl(); }
    f.file   = audio_.currentTrack().path;
    // A CD's place is the drive's. The file decoder's is that of the last file, or 0.
    f.live_position = audio_.cdMode() ? audio_.cdSource().positionSec() : audio_.positionSec();
    // The card's slider: a station has no length.
    if (f.stream)               f.card_position = (double)audio_.streamPositionSec();
    else if (audio_.cdMode()) { f.card_position = (double)audio_.cdPositionSec(); f.card_duration = (double)audio_.cdDurationSec(); }
    else                      { f.card_position = f.live_position; f.card_duration = audio_.durationSec(); }
    f.row        = deck_.rowStamp();
    f.recording  = f.stream && audio_.streamRecorder().recording();
    f.rip_active = rip_active_;
    f.media_on   = services_.mediaCardOn();
    f.discord_on = services_.discordOn();
    f.replays    = services_.replays();
    if (services_.playingEpisode()) {
        const auto& x = services_.episodeExtras();
        f.episode_art = x.art; f.episode_art_disk = x.art_disk; f.episode_art_is_feed = x.art_is_feed;
    }
    return f;
}

void Engine::recorderArt(const std::string& np, const std::vector<std::uint8_t>& bytes) {
    Guard g(*this);
    audio_.streamRecorder().onArt(np, bytes);
}

std::vector<std::string> Engine::devices() {
    devices_ = audio_.enumerateDevices();
    std::vector<std::string> names;
    for (const auto& d : devices_) names.push_back(d.name);
    return names;
}

engineproto::Reply Engine::beginRecording(const RecOptions& opt, const std::string& station, const std::string& out_dir) {
    engineproto::Reply r;
    if (!audio_.streamMode()) { r.result = engineproto::Result::Refused; r.message = "no station is playing"; r.started = false; return r; }
    if (audio_.beginRecording(opt, station, out_dir)) audio_.streamRecorder().onTitle(audio_.streamNowPlaying());   // seed the first label
    else { r.result = engineproto::Result::Refused; r.message = audio_.streamRecorder().lastError(); r.started = false; }
    return r;
}

engineproto::Reply Engine::execute(const engineproto::Command& c) {
    using namespace engineproto;
    Reply r;
    r.id = c.id;
    std::string why;
    if (!validate(c, why)) { r.result = Result::BadArgument; r.message = why; return r; }
    const PlaybackState st = audio_.state();
    switch (c.cmd) {
        case Cmd::Pause:  if (st == PlaybackState::Playing) audio_.togglePause(); break;
        case Cmd::Resume: if (st == PlaybackState::Paused)  audio_.togglePause(); break;
        case Cmd::Toggle:
            // An attached interface may still show as playing what has just ended: it is told that nothing was there to pause.
            if (st != PlaybackState::Stopped) audio_.togglePause(); else r.started = false;
            break;
        case Cmd::Stop:   audio_.stop(); break;
        case Cmd::Next:
        case Cmd::Previous: {
            // If the disc's own list plays, they move in that list, and the playlist and
            // the queue stay where they are. When nothing plays, what is on screen
            // decides, and the interface says so (index 1: the disc's list).
            const bool fwd  = c.cmd == Cmd::Next;
            const bool disc = st != PlaybackState::Stopped ? deck_.discPlays() : c.index == 1 && deck_.hasOwnList();
            if (disc) {
                const bool went = fwd ? deck_.discNext() : deck_.discPrevious();
                if (!went && deck_.lastStart() != CdDeck::Start::Started && audio_.state() == PlaybackState::Stopped) afterDiscRow(deck_.lastStart(), r);
                if (!went && fwd) audio_.stop();
                break;
            }
            if (c.flag) {
                // The side panes' own: no queue, no drive, the row as it is.
                if (auto p = fwd ? playlist_.next() : playlist_.previous(); p.has_value()) deck_.startPath(p.value());
                else if (fwd)                                                               audio_.stop();
                break;
            }
            if (fwd && !playlist_.queueEmpty() && deck_.playQueue()) break;      // a queued track has no row to move to
            // They belong to the list that plays. If nothing does, or if that list was
            // deleted, they belong to the one on screen.
            if (st == PlaybackState::Stopped || lists_.playing() == 0) makePlaying(which(c.list));
            if (fwd ? deck_.playlistNext() : deck_.playlistPrevious()) {
                r.row_changed = true;
                // A row of a disc that was loaded the old way: its disc may be gone.
                if (const std::string p = playlist_.currentPath().value_or(""); deck_.lastStart() != CdDeck::Start::Started) sayCd(deck_.lastStart(), p, r);
            } else { if (fwd) audio_.stop(); services_.rowMoved(); }
            break;
        }
        case Cmd::SeekTo:
            if (audio_.streamMode())     { r.result = Result::Refused; r.message = "a station can not be sought"; }
            else if (st == PlaybackState::Stopped) { r.result = Result::Refused; r.message = "nothing is playing"; }
            else if (audio_.cdMode())    audio_.seekBy(c.number - audio_.cdSource().positionSec());
            else                         audio_.seekTo(c.number);
            break;
        case Cmd::SeekBy:
            if (audio_.streamMode())     { r.result = Result::Refused; r.message = "a station can not be sought"; }
            else if (st == PlaybackState::Stopped) { r.result = Result::Refused; r.message = "nothing is playing"; }
            else                         audio_.seekBy(c.number);
            break;
        case Cmd::SetVolume:  audio_.setVolume((float)(c.number / 100.0)); break;
        case Cmd::VolumeBy:   audio_.adjustVolume((float)(c.number / 100.0)); break;
        case Cmd::SetShuffle: playlist_.setShuffle(c.flag); break;
        case Cmd::SetRepeat:  playlist_.setRepeat(c.index == 1 ? RepeatMode::One : c.index == 2 ? RepeatMode::All : RepeatMode::Off); break;
        case Cmd::Play: {
            std::string id; int n = 0;
            if (c.flag && cdid::parse(c.text, id, n) && id != deck_.disc().id) {
                r.result = Result::Refused; r.message = "that disc is not loaded"; break;       // before anything goes
            }
            if (c.flag) edit(c.list).clear();                     // "play this", not "play this as well"
            playNamed(c.text, r, /*start=*/true, c.list);
            // The play count goes by the number of the row, and after "play
            // this" the row is the first one again: the same number would look
            // like the same row, and the new play would not be counted. So a
            // source that started is a row nobody has seen yet. One that was
            // refused is no play, and the emptied list must not be read as a
            // move to another row either (it would count the file that was
            // loaded before).
            if (c.flag) {
                if (r.result == Result::Ok && r.row_changed) services_.rowMovedTo(-1);
                else                                         services_.rowMoved();
            }
            break;
        }
        case Cmd::PlaylistAdd:    playNamed(c.text, r, /*start=*/false, c.list); break;
        case Cmd::PlaylistRemove:
            if ((std::size_t)c.index >= lists_.rows(which(c.list)).size()) { r.result = Result::Refused; r.message = "no such row"; }
            else edit(c.list).removeAt((std::size_t)c.index);
            break;
        case Cmd::PlaylistClear:  edit(c.list).clear(); break;
        case Cmd::PlayRow:
            // Enter on a row, moved from the UI.
            if ((std::size_t)c.index >= lists_.rows(which(c.list)).size()) { r.result = Result::Refused; r.message = "no such row"; break; }
            startRow((std::size_t)c.index, r, c.list);
            break;
        case Cmd::PlayPath:
            // A file by itself (a downloaded episode): no row, nothing selected.
            r.started = audio_.play(c.text);
            break;
        case Cmd::PlayStream:
            // A station. Connecting happens on a worker; this returns at once.
            if (c.index >= 0) {
                if ((std::size_t)c.index >= lists_.rows(which(c.list)).size()) { r.result = Result::Refused; r.message = "no such row"; break; }
                makePlaying(which(c.list));
                playlist_.selectAt((std::size_t)c.index);
                r.row_changed = true;
            }
            audio_.beginStream(c.text);
            break;
        case Cmd::QueueAdd:   queueNamed(c.text, r); break;
        case Cmd::QueueRemove:
            if (c.index >= playlist_.queueSize()) { r.result = Result::Refused; r.message = "no such entry"; }
            else { playlist_.queueRemoveAt(c.index); audio_.clearNext(); }
            break;
        case Cmd::QueueClear: playlist_.queueClear(); audio_.clearNext(); break;
        case Cmd::SetSleep:   services_.setSleep(c.index); break;
        case Cmd::ToggleMute: audio_.toggleMute(); break;
        case Cmd::GetStatus:  break;

        // The settings of the player: what the interface used to set on the audio
        // manager by itself, moved here one for one.
        case Cmd::SetBalance:    audio_.setBalance((float)c.number); break;
        case Cmd::SpeedBy:       audio_.adjustSpeed((float)c.number); break;
        case Cmd::SetReplayGain: audio_.setReplayGain(c.flag); break;
        case Cmd::EqGain:        audio_.setEqGain(c.index, (float)c.number); break;
        case Cmd::EqEnable:      audio_.setEqEnabled(c.flag); break;
        case Cmd::EqReset:       audio_.resetEq(); break;
        case Cmd::SetDevice:
            if (c.index < 0) { audio_.setDevice(nullptr); break; }
            // By its row in the list that was given last. A device that came or
            // went since then moves the rows; the name catches that.
            if ((std::size_t)c.index >= devices_.size() || (!c.text.empty() && devices_[(std::size_t)c.index].name != c.text)) {
                r.result = Result::Refused; r.message = "that device is not in the list any more"; break;
            }
            audio_.setDevice(&devices_[(std::size_t)c.index].id);
            audio_.setSelectedDeviceIndex(c.index);
            break;
        case Cmd::PreferDigital: audio_.setPreferDigital(c.flag); break;
        case Cmd::ProbeMinted:   audio_.setProbeMinted(c.flag); break;
        case Cmd::RepinMode:     audio_.setRepinMode(c.index); break;
        case Cmd::DeepLog:       audio_.setDeepLog(c.flag); break;
        case Cmd::RecordStop:    audio_.endRecording(); break;
        case Cmd::CdOpen:
            if (!audio_.openCD(c.text)) { r.result = Result::Refused; r.message = "no audio disc in that drive"; }
            break;
        case Cmd::CdOpenAgain:
            if (!openAgain(c.text)) { r.result = Result::Refused; r.message = "the disc is not available"; }
            break;
        case Cmd::CdClose:       audio_.closeCD(); if (c.flag) audio_.clearTrackEnd(); break;
        case Cmd::CdQuietReader:
            // While the reader is being ended the audio callback can see a track
            // that plays no more and take it for the end of the track. Then the
            // next track would start and read the drive beside the ripper.
            // With the drive named (every interface since the CD has a list of its own) what
            // plays from it is stopped, and everything else goes on.
            if (!c.text.empty()) {
                if (audio_.cdMode() && audio_.cdSource().driveLetter() == c.text) { audio_.stop(); audio_.clearTrackEnd(); }
                rip_active_ = true; rip_drive_ = c.text;
                break;
            }
            rip_active_ = true; rip_drive_ = audio_.cdSource().driveLetter();
            audio_.cdSource().stopReader();
            if (audio_.cdMode()) audio_.clearTrackEnd();
            break;
        case Cmd::CdRipEnds:     rip_active_ = false; rip_drive_.clear(); break;
        case Cmd::CdLoad: case Cmd::CdCheck: case Cmd::CdForget: case Cmd::CdLook:
        case Cmd::CdPlayRow: case Cmd::CdResume: case Cmd::CdAppend:
            r = cd(c); r.id = c.id;
            services_.rowMoved();        // the playlist's row may have moved (a disc loaded the old way): no play
            break;
        case Cmd::EpisodeArt:    services_.setEpisodeArt(c.text, c.text2, c.flag); break;
        case Cmd::EpisodeChapters: services_.setEpisodeChapters(c.text); break;
        case Cmd::EpisodeMark:   services_.markEpisode(c.text, c.text2); break;
        case Cmd::EpisodeChosen: services_.episodeChosen(); break;
        case Cmd::BookChosen:    services_.bookChosen(c.text); break;
        case Cmd::RowMoved:      if (c.index < 0) services_.rowMoved(); else services_.rowMovedTo(c.index); break;
    }
    if (r.result != Result::Ok) r.started = false;
    return r;
}

// Everything an interface shows, in one record (PlayerState.h).
PlayerState Engine::playerState() {
    AudioManager& a = audio_;
    const PlaylistManager& p = playlist_;
    PlayerState s;
    s.position = a.positionSec();
    s.crossfading = a.isCrossfading();
    s.state = static_cast<int>(a.state());
    s.track = a.currentTrack();
    s.duration = a.durationSec();
    s.bitrate = a.bitrateKbps(); s.bpm = a.currentBpm();
    s.volume = a.volume(); s.balance = a.balance(); s.speed = a.speed();
    s.muted = a.muted(); s.replaygain = a.replayGain(); s.eq_on = a.eqEnabled();
    for (int b = 0; b < kEqBands; ++b) s.eq[static_cast<std::size_t>(b)] = a.getEqGain(b);
    s.mix_rate = a.endpointMixRate();
    s.bp_active = a.bitPerfectActive(); s.bp_wanted = a.bitPerfectRequested(); s.dsp = a.dspActive();
    s.device = a.selectedDeviceIndex();

    s.stream = a.streamMode(); s.connecting = a.streamConnecting(); s.buffering = a.streamBuffering();
    s.url = a.streamUrl(); s.now_playing = a.streamNowPlaying(); s.art_url = a.streamArtUrl();
    s.stream_position = a.streamPositionSec();
    s.info = a.streamInfo(); s.caps = a.streamEncodedCaps();
    s.can_drain = a.recordingDrainSupported(); s.can_copy = a.recordingCopySupported();
    s.rec = LocalPlayer::recorderInfo(a);
    s.rec_elapsed = s.rec.elapsed; s.rec_bytes = s.rec.bytes; s.rec_dropped = s.rec.dropped;
    s.rec.elapsed = 0; s.rec.bytes = s.rec.dropped = 0;        // they are among the moving ones

    s.cd_mode = a.cdMode(); s.cd_track = a.cdCurrentTrack();
    s.cd_position = a.cdPositionSec(); s.cd_duration = a.cdDurationSec();
    s.cd = LocalPlayer::cdInfo(a);
    s.cd_rev = cd_rev_; s.cd_plays = deck_.discPlays(); s.cd_row = deck_.hasOwnList() ? deck_.rows().current() : 0;
    s.cd_waits = deck_.session(); s.cd_looked = deck_.looked();
    s.cd_present = deck_.present(); s.cd_gone = deck_.gone();

    const PlaybackServices& v = services_;
    s.sleep_minutes = v.sleepMinutes(); s.sleep_left = v.sleepRemaining();
    s.episode = v.playingEpisode(); s.episode_id = v.episodeId(); s.episode_path = v.episodePath();
    s.extras = v.episodeExtras();
    if (cover_now) {
        const StationCover c = cover_now();
        s.cover_key = c.key; s.cover_done = c.resolved; s.cover_version = c.version; s.cover_size = c.bytes ? c.bytes->size() : 0;
    }

    s.queue_rev = p.queueRevision(); s.queue = static_cast<std::uint64_t>(p.queueSize());
    s.shuffle = p.shuffle(); s.repeat = static_cast<int>(p.repeatMode());
    const PlaylistManager& l = lists_.rows(which(0));          // the one that plays, for an interface that knows of one
    s.rows_rev = l.rowsRevision(); s.rows_base = l.rowsBase(); s.content_rev = l.contentRevision();
    s.rows = l.size(); s.row = l.current(); s.sort = static_cast<int>(l.sortMode());
    s.loading = l.isLoading(); s.pending = l.pendingCount();
    s.lists = listInfos(); s.list_playing = lists_.playing(); s.list_shown = lists_.shownId();
    s.settings_rev = settings_revision ? settings_revision() : 0;
    return s;
}
