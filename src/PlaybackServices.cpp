// PlaybackServices.cpp - see the header. Experimental (detachable engine).
//
// The gathering of facts and the sending are the lines that stood in
// UIManager::updateScrobbler; what was a decision moved to ScrobbleRule.h and
// what was the assembly of the record to NowPlaying.h.

#include "PlaybackServices.h"

#include "AudioManager.h"
#include "CDSource.h"
#include "Log.h"
#include "PlaylistManager.h"
#include "StringUtils.h"

#include <utility>

PlaybackServices::PlaybackServices(AudioManager& audio, PlaylistManager& playlist)
    : audio_(audio), playlist_(playlist) {}

void PlaybackServices::setDiscTitles(std::map<int, nowplaying::DiscTrack> titles, bool assumed) {
    disc_titles_  = std::move(titles);
    disc_assumed_ = assumed;
    rule_.discChanged();
}

void PlaybackServices::clearDiscTitles() {
    disc_titles_.clear();
    disc_assumed_ = false;
    rule_.discChanged();
}

// An episode is playing iff one was started as an episode and it is still the
// file that plays. A station or a CD in between is neither.
bool PlaybackServices::playingEpisode() const {
    return !episode_path_.empty()
        && !audio_.streamMode() && !audio_.cdMode()
        && audio_.currentTrack().path == episode_path_;
}

nowplaying::Facts PlaybackServices::facts() const {
    nowplaying::Facts f;
    const PlaybackState st = audio_.state();
    f.active = (st == PlaybackState::Playing || st == PlaybackState::Paused);
    if (!f.active) return f;
    f.paused = (st == PlaybackState::Paused);
    f.play   = audio_.playGeneration();
    if (audio_.streamMode()) {
        f.station         = true;
        f.station_line    = audio_.streamNowPlaying();    // "Artist - Title"
        f.station_address = audio_.streamUrl();
        return f;
    }
    if (audio_.cdMode()) {
        f.disc         = true;
        f.disc_assumed = disc_assumed_;
        const int tnum = audio_.cdCurrentTrack();
        if (tnum != CDSource::kNoTrack) {
            f.disc_track = tnum;
            // The titles a client found for this disc. They are what the rows
            // on its screen were titled from, so the two can not drift apart.
            if (auto it = disc_titles_.find(tnum); it != disc_titles_.end()) f.disc_identity = &it->second;
            if (!f.disc_identity || f.disc_identity->title.empty()) {
                // No match: what the row of this track shows.
                if (disc_row) f.disc_row_title = disc_row(tnum);
            }
            f.disc_position = (int)audio_.cdPositionSec();
            f.disc_duration = (int)audio_.cdDurationSec();
            return f;
        }
    }
    const auto& t = audio_.currentTrack();
    f.path = t.path;
    f.artist = t.artist; f.title = t.title; f.album = t.album;
    f.position = (int)audio_.positionSec();
    f.duration = (int)audio_.durationSec();
    f.episode  = playingEpisode();
    return f;
}

void PlaybackServices::playGoesOn(const std::string& path) { play_count_.goesOn(path, audio_.playGeneration(), (int)playlist_.current()); }

void PlaybackServices::notice(services::Notice n) {
    if (notices_.size() >= 64) notices_.erase(notices_.begin());    // nobody is listening: keep the newest
    notices_.push_back(std::move(n));
    ++notice_count_;
}

// The play count. These are the lines that stood at the end of the UI loop,
// with the toast that followed them turned into a notice.
void PlaybackServices::countRow() {
    // Files only: a station or a disc leaves the last file standing in currentTrack().
    const auto& track = audio_.currentTrack();
    const bool  file  = audio_.state() != PlaybackState::Stopped && !audio_.streamMode()
                      && !audio_.streamConnecting() && !audio_.cdMode() && !playingEpisode();
    if (!play_count_.begins(file, track.path, audio_.playGeneration(), (int)playlist_.current())) return;
    store_->recordPlay(track.path);
    notice({ services::Notice::Kind::TrackCounted, track.title, track.artist, track.album });
}

// The audiobook position. UIManager::updateBookProgress and flushBookProgress,
// moved with their state.
void PlaybackServices::flushBook() {
    if (!store_ || book_path_.empty()) return;
    const double pos = book_pos_;
    // Near the start -> treat as not-started; within 15s of the end -> finished,
    // so a replay begins fresh. Otherwise store the resume point.
    if (pos < 5.0 || (book_dur_ > 0.0 && pos > book_dur_ - 15.0))
        store_->setBookPosition(book_path_, 0.0);
    else
        store_->setBookPosition(book_path_, pos);
    store_->save();
}

void PlaybackServices::bookChosen(const std::string& path) {
    flushBook();
    book_path_           = path;
    book_dur_            = 0.0;
    book_resume_pending_ = false;
}

void PlaybackServices::followBook() {
    const auto& tr = audio_.currentTrack();
    const bool playing = (audio_.state() != PlaybackState::Stopped);
    // A .m4b PODCAST episode matches isAudiobook by extension, which would latch BOTH
    // the book resume (here) and the podcast resume - a double seek. The podcast resume
    // owns an episode, so exclude it here.
    const bool isBook = playing && !tr.path.empty() && PlaylistManager::isAudiobook(tr.path)
                     && !playingEpisode();
    const std::string active = isBook ? tr.path : std::string();

    if (active != book_path_) {                    // transition: flush old, latch new
        flushBook();
        book_path_           = active;
        book_dur_            = isBook ? (double)tr.duration_sec : 0.0;
        book_resume_pending_ = isBook;             // one-shot resume on the new book
    }
    if (isBook) {
        if (book_resume_pending_) {
            const double saved = store_->bookPosition(tr.path);
            const double pos   = audio_.positionSec();
            if (saved <= 1.0)      book_resume_pending_ = false;            // nothing saved
            else if (pos < 2.0)  { audio_.seekTo(saved); book_resume_pending_ = false; }
            else if (pos > 3.0)    book_resume_pending_ = false;            // already moved on
            // else 2..3s: wait a tick for the decoder to settle
        }
        book_pos_ = audio_.positionSec();
        if (tr.duration_sec > 0) book_dur_ = (double)tr.duration_sec;
    }
}

// A podcast episode. UIManager::playEpisodeFile set these five; the art and the
// chapters of the episode stay with the client.
void PlaybackServices::markEpisode(const std::string& path, const std::string& id) {
    // The episode before this one ends here: its place is kept under its own name.
    if (!episode_id_.empty() && episode_id_ != id) flushEpisode();
    extras_ = {};
    episode_id_   = id;
    episode_path_ = path;
    episode_pos_  = 0.0;
    episode_dur_  = 0.0;                     // refined from the track's duration each look
    episode_resume_pending_ = true;          // silent one-shot seek to the saved position
}

void PlaybackServices::forgetEpisode() {
    extras_ = {};
    episode_id_.clear();
    episode_path_.clear();
    episode_pos_ = 0.0;
    episode_dur_ = 0.0;
    episode_resume_pending_ = false;
}

// Persist the playing episode's resume position (mirrors flushBook). Near the
// start -> not-started (0). Within 15s of the end -> finished (played, 0).
// UIManager::flushPodcastProgress, moved.
void PlaybackServices::flushEpisode() {
    if (!store_ || episode_id_.empty()) return;
    const double pos = episode_pos_, dur = episode_dur_;
    if (pos < 5.0) {
        store_->setEpisodePosition(episode_id_, 0.0);
    } else if (dur > 0.0 && pos > dur - 15.0) {
        store_->setEpisodePosition(episode_id_, 0.0);
        store_->setEpisodePlayed(episode_id_, true);
    } else {
        store_->setEpisodePosition(episode_id_, pos);
    }
    store_->save();
}

// UIManager::updatePodcastProgress, moved with its state.
void PlaybackServices::followEpisode() {
    const bool playing = (audio_.state() != PlaybackState::Stopped);
    const auto& tr = audio_.currentTrack();
    const bool is_ep = playing && playingEpisode();   // identity via the one predicate; `playing` gates the transition/flush

    if (!is_ep) {
        if (!episode_id_.empty()) {          // transition: stopped or switched away
            flushEpisode();
            forgetEpisode();
            notice({ services::Notice::Kind::EpisodeLeft, "", "", "" });
        }
        return;
    }
    if (episode_resume_pending_) {
        const double saved = store_->episodePosition(episode_id_);
        const double pos   = audio_.positionSec();
        if (saved <= 1.0)      episode_resume_pending_ = false;        // nothing to resume
        else if (pos < 2.0)  { audio_.seekTo(saved); episode_resume_pending_ = false; }
        else if (pos > 3.0)    episode_resume_pending_ = false;        // already moved on
        // else 2..3s: wait a tick for the decoder to settle
    }
    episode_pos_ = audio_.positionSec();
    if (tr.duration_sec > 0) episode_dur_ = (double)tr.duration_sec;
}

// Track-end (called from the advance policy BEFORE any playlist advance): if the
// finished track is the podcast episode, mark it played and STOP - no
// auto-advance into the music queue. UIManager::onEpisodeTrackEnd, moved.
bool PlaybackServices::episodeTrackEnded() {
    const auto& tr = audio_.currentTrack();
    if (episode_path_.empty() || tr.path != episode_path_) return false;
    if (store_ && !episode_id_.empty()) {
        store_->setEpisodePosition(episode_id_, 0.0);
        store_->setEpisodePlayed(episode_id_, true);
        store_->save();
    }
    forgetEpisode();
    audio_.stop();
    notice({ services::Notice::Kind::EpisodeLeft, "ended", "", "" });
    return true;
}

void PlaybackServices::setSleep(int minutes) {
    sleep_minutes_ = minutes > 0 ? minutes : 0;
    if (sleep_minutes_ > 0) sleep_start_ = std::chrono::steady_clock::now();
}

int PlaybackServices::sleepRemaining() const {
    if (sleep_minutes_ <= 0) return 0;
    const auto elapsed = std::chrono::duration_cast<std::chrono::minutes>(
        std::chrono::steady_clock::now() - sleep_start_).count();
    return sleep_minutes_ - (int)elapsed;
}

// A station and its recording. These stood in the UI loop between the toasts.
void PlaybackServices::watchStation() {
    // How a connect in the background came out. Taken here once and told to every
    // client, where the one interface used to take it for itself.
    if (audio_.takeStreamConnected()) notice({ services::Notice::Kind::StationConnected, audio_.streamUrl(), "", "" });
    if (audio_.takeStreamFailed())    notice({ services::Notice::Kind::StationFailed, audio_.streamLastError(), "", "" });
    // A stream that was playing and has now died for good. The producer
    // exhausts its reconnect budget and returns; nothing else moved, so the
    // program sat in stream mode showing [BUFFERING] forever. stop() rather than
    // bespoke teardown, and the order matters: its first act is endRecording(),
    // so a stream that dies mid-recording finalizes the capture instead of
    // leaving the file open forever.
    if (audio_.streamLost()) {
        const std::string why = audio_.streamLastError();
        audio_.stop();                       // clears stream mode -> this cannot re-fire
        notice({ services::Notice::Kind::StationLost, why, "", "" });
    }
    // A recording that ended by itself (disk full, or a format that cannot be
    // copied) says so, also when nobody looks at its panel.
    if (audio_.streamRecorder().recording()) rec_was_on_ = true;
    else if (rec_was_on_) {
        rec_was_on_ = false;
        const std::string why = audio_.streamRecorder().lastError();
        if (!why.empty()) { audio_.endRecording(); notice({ services::Notice::Kind::RecordingStopped, why, "", "" }); }
    }
    // The recorder is told the title that is on: it cuts at a song change.
    // onTitle dedups internally (a repeat can never cut twice) and no-ops when
    // idle or when splitting is off, so the call at every look is safe.
    if (audio_.streamMode() && audio_.streamRecorder().recording())
        audio_.streamRecorder().onTitle(audio_.streamNowPlaying());
}

// Where the disc that plays could not be read there is silence. Written down as it grows.
void PlaybackServices::watchDisc() {
    const std::uint32_t n = audio_.cdMode() ? audio_.cdSource().unreadSectors() : 0;
    if (n < unread_seen_ || n == 0) unread_logged_ = 0;
    unread_seen_ = n;
    if (n == 0 || (unread_logged_ > 0 && n < 2 * unread_logged_ + 1)) return;
    Log::writef("cd", "track %d: %u unreadable sectors so far, silence instead", audio_.cdCurrentTrack(), (unsigned)n);
    unread_logged_ = n;
}

void PlaybackServices::tick(long now) {
    // What needs no settings: the sleep timer, a station that died, the
    // recorder's titles, rows a loader read.
    if (sleep_minutes_ > 0) {
        const auto elapsed = std::chrono::duration_cast<std::chrono::minutes>(
            std::chrono::steady_clock::now() - sleep_start_).count();
        if (elapsed >= sleep_minutes_) {
            audio_.stop();
            sleep_minutes_ = 0;
            notice({ services::Notice::Kind::SleepTimerFired, "", "", "" });
        }
    }
    watchStation();
    watchDisc();
    if (drain ? drain() : playlist_.drainPending()) notice({ services::Notice::Kind::PlaylistLoaded, "", "", "" });

    if (!store_) return;
    // The accounting runs whether or not an account is set up.
    countRow();
    followBook();
    followEpisode();
    if (!store_->servicesWanted()) return;
    ++steps_;
    const nowplaying::Record rec = nowPlaying();
    // Said once in the log: something plays that has no artist or no title (an ad
    // break, a file without tags). A station whose line can not be split is no news.
    if (!nameless_said_ && rec.kind != nowplaying::Kind::Nothing && !rec.named) {
        const std::string line = audio_.streamMode() ? audio_.streamNowPlaying() : std::string("(file)");
        if (!audio_.streamMode() || line.find(" - ") != std::string::npos) {
            nameless_said_ = true;
            Log::write("scrob", "skip: empty artist/track (radio=" + std::to_string(rec.radio ? 1 : 0) + ") np=\"" + line + "\"");
        }
    }
    for (const scrobble::Decision& d : rule_.step(rec, now)) {
        if (d.what == scrobble::Decision::What::AssumedDisc) {
            notice({ services::Notice::Kind::AssumedDiscNotScrobbled, "", "", "" });
            continue;
        }
        if (!d.log.empty()) Log::write("scrob", d.log);
        if (d.what == scrobble::Decision::What::Log) continue;
        if (send) send(d);
    }
}

std::vector<services::Notice> PlaybackServices::noticesSince(std::uint64_t& seen) const {
    std::vector<services::Notice> out;
    const std::uint64_t first = notice_count_ - notices_.size();       // the number before the oldest that is kept
    for (std::uint64_t n = seen < first ? first : seen; n < notice_count_; ++n)
        out.push_back(notices_[static_cast<std::size_t>(n - first)]);
    seen = notice_count_;
    return out;
}
