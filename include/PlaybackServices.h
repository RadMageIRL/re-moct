#pragma once

// PlaybackServices.h - what a player does for its listener with nobody
// watching. Experimental (detachable engine); the plan and the boundary are in
// docs/detach-engine.md.
//
// These things hung off the terminal UI's loop and lived in the UI object. They
// are the engine's now:
//   - the record of what is playing (NowPlaying.h), made once for everybody,
//   - the scrobble rule (ScrobbleRule.h) and the sending to Last.fm and
//     ListenBrainz,
//   - the accounting: play counts, and where an audiobook or a podcast episode
//     was left,
//   - what a podcast episode is: it plays by itself, never runs on into the
//     music, and is stopped at its end,
//   - the sleep timer; the stop after a station died for good; the recorder's
//     title feed (which cuts a recording at a song change) and the end of a
//     recording that stopped by itself; the rows a playlist loader read in the
//     background.
// The engine holds exactly one of these. A client holds none, so a client that
// comes or goes can neither run the rule a second time nor reset it.
//
// What a client still does: logins, cover art, the OS media card, Discord, and
// every message to the user. It reads the record here and is told what happened
// through notices.
//
// Two facts come from a client, because only a client has them:
//   - the titles of the CD in the drive (after a MusicBrainz lookup),
//   - which file is a podcast episode.
// They are pushed, not asked for, so that the same calls work across a process
// boundary later.
//
// Everything here is called with the engine's lock held.

#include "NowPlaying.h"
#include "PlayCount.h"
#include "ScrobbleRule.h"

#include <chrono>
#include <functional>
#include <map>
#include <string>
#include <vector>

class AudioManager;
class PlaylistManager;

namespace services {

// What the services need from the settings, and nothing else of them. The
// program gives an adapter over its settings (ConfigStore.h); a test gives a
// few lines of its own.
struct Accounts {
    std::string lastfm_key, lastfm_secret, lastfm_session;
    std::string listenbrainz_token;
};
class Store {
public:
    virtual ~Store() = default;
    // The gate of the old services function: an account or Discord is set up.
    // With neither it did nothing at all, and the log said nothing.
    virtual bool     servicesWanted() const = 0;
    virtual Accounts accounts() const = 0;
    // Whether the media card and Discord are switched on (Integrations.h).
    virtual bool     mediaCardOn() const { return false; }
    virtual bool     discordOn() const   { return false; }
    // Accounting. One play of a file; where an audiobook was left (seconds, 0:
    // nowhere); and "write the settings now".
    virtual void   recordPlay(const std::string& path) = 0;
    virtual double bookPosition(const std::string& path) const = 0;
    virtual void   setBookPosition(const std::string& path, double seconds) = 0;
    // The same for a podcast episode, by its id; and "this episode was heard".
    virtual double episodePosition(const std::string& id) const = 0;
    virtual void   setEpisodePosition(const std::string& id, double seconds) = 0;
    virtual void   setEpisodePlayed(const std::string& id, bool played) = 0;
    virtual void   save() = 0;
};

// Something a client may want to tell the user. The engine does not decide how.
struct Notice {
    enum class Kind {
        AssumedDiscNotScrobbled,    // the CD's medium was assumed: this track is not scrobbled
        TrackCounted,               // a play was counted for a file: title, artist, album
        SleepTimerFired,            // the sleep timer ran out and playback was stopped
        StationConnected,           // a station that was asked for plays now. text: its address
        StationFailed,              // it could not be reached. text: why
        StationLost,                // a station that was playing died for good; playback was stopped. text: why
        RecordingStopped,           // a recording ended by itself (disk full, a format that can not be copied). text: why
        PlaylistLoaded,             // rows that a loader read in the background were installed
        EpisodeLeft,                // the podcast episode is no longer what plays. text: "ended" when it
                                    // played to its end (playback was stopped), "" when something else took over
        CdOpenedAgain,              // a loaded disc that was closed is open again. text: the drive. It may be another disc
        CdBusy,                     // the drive could not be opened; the disc is not known to be gone. text: the drive
        CdGone,                     // the disc is gone; its rows were taken out. text: the drive. text2: "playing" when it was pulled out while it played
        CdMissing,                  // a CD track of the playlist was asked for and its disc is in no drive. text: the album, if it is known. text2: the entry
        CdSwapped,                  // another disc is in the drive than the loaded one; it is the loaded one now. text: the drive
        PlaylistsNotSaved,          // the playlists could not be written to disk; it is tried again. text: why
        AtStart,                    // from before anybody was attached; told once, to the first interface that comes. text
        PlaylistKept,               // two players changed the same playlist; the other version is one more list from the next start on. text: its name
        Last = PlaylistKept,   // (the highest number: a client knows none above it)
    };
    Kind        kind;
    std::string text;               // free for the kind's own use (TrackCounted: the title)
    std::string text2, text3;       // TrackCounted: artist, album
};

} // namespace services

class PlaybackServices {
public:
    PlaybackServices(AudioManager& audio, PlaylistManager& playlist);

    // Without a store the rule does not run and nothing is sent (an engine that
    // was given none). The store must outlive the last tick.
    void attachStore(services::Store* store) { store_ = store; }

    // ── Facts from a client ─────────────────────────────────────────────────
    // The CD's titles by track number (0: the audio hidden before track 1), and
    // whether the medium was only assumed. Replaces what was there.
    void setDiscTitles(std::map<int, nowplaying::DiscTrack> titles, bool assumed);
    void clearDiscTitles();
    const std::map<int, nowplaying::DiscTrack>& discTitles() const { return disc_titles_; }
    bool discAssumed() const { return disc_assumed_; }
    // What the row of a track of the loaded disc says, set by the engine.
    std::function<std::string(int track)> disc_row;
    // Takes in what was read in the background, for all playlists. True: rows have changed.
    std::function<bool()> drain;
    // The file at `path` is the podcast episode `id`, and it was just started
    // (Cmd::PlayPath). From here on the engine knows what an episode is: it does
    // not scrobble, the next track is not armed behind it, playback stops at its
    // end, and where it was left is remembered under its id.
    void markEpisode(const std::string& path, const std::string& id);
    bool playingEpisode() const;
    const std::string& episodeId() const   { return episode_id_; }
    const std::string& episodePath() const { return episode_path_; }
    // What belongs to the episode and a client that comes later wants too: its
    // picture (and where the show's own is kept), its chapters. Forgotten with it.
    struct EpisodeExtras { std::string art, art_disk, chapters; bool art_is_feed = false; };
    void setEpisodeArt(const std::string& url, const std::string& disk, bool is_feed) { extras_.art = url; extras_.art_disk = disk; extras_.art_is_feed = is_feed; }
    void setEpisodeChapters(const std::string& url) { extras_.chapters = url; }
    const EpisodeExtras& episodeExtras() const { return extras_; }
    // A place in the episode was chosen by hand: no seek to a remembered one.
    void tell(services::Notice n) { notice(std::move(n)); }        // the engine's own
    void episodeChosen() { episode_resume_pending_ = false; }
    void flushEpisode();                // write where it is now (at exit)
    // A track ended. True when it was the episode: it is marked as heard,
    // playback is stopped, and nothing else may advance.
    bool episodeTrackEnded();

    // ── What is playing, read now ───────────────────────────────────────────
    nowplaying::Facts  facts() const;
    nowplaying::Record nowPlaying() const { return nowplaying::resolve(facts()); }

    // One step: look at what is playing, let the rule decide, act on it.
    // `now` is the wall clock in whole seconds.
    void tick(long now);

    // Repeat-one is about to play the same track again: a new listen.
    void trackReplayed() { rule_.replayed(); ++replays_; }
    std::uint64_t replays() const { return replays_; }
    bool mediaCardOn() const { return store_ && store_->mediaCardOn(); }
    bool discordOn() const   { return store_ && store_->discordOn(); }

    // ── The sleep timer ─────────────────────────────────────────────────────
    // Stop playback after `minutes`, counted from now. 0 switches it off.
    void setSleep(int minutes);
    int  sleepMinutes() const { return sleep_minutes_; }     // what was set (0: off)
    int  sleepRemaining() const;                             // whole minutes left, as they are shown
    void backdateSleepForTest(std::chrono::seconds by) { sleep_start_ -= by; }

    // ── Accounting ──────────────────────────────────────────────────────────
    // A play is counted when the playlist's current row changes while a file is
    // loaded. That is the old trigger, quirks and all: a replay of the same row
    // is not counted, a track from the queue is not, and a row that only moved
    // (sorted, shifted by a removal) must not be. Whoever moves rows for a
    // reason that is no start says so here, at once after it.
    void rowMoved() {}                  // the current row is where it is now; no play (nothing to do since PlayCount.h)
    void rowMovedTo(int row) { if (row < 0) play_count_.otherList(); }
    void playGoesOn(const std::string& path);      // after the CD: no new listen
    // The audiobook position: remembered while a book plays, written when it
    // stops being the thing that plays, and sought to once when it plays again.
    void flushBook();                   // write it now (at exit)
    // A place in a book was chosen by hand: write the old position, and do not
    // seek to a remembered one over the choice.
    void bookChosen(const std::string& path);

    // What the rule decided to send goes here: the program sets the sender to
    // Last.fm and ListenBrainz (ScrobbleSender.h), a test sets one that counts.
    // Unset: decided and logged, sent nowhere.
    std::function<void(const scrobble::Decision&)> send;

    // Notices, oldest first. Each has a number; a client keeps the number of the
    // last one it was given in `seen` and gets what came after it. So every
    // client sees each notice once and none takes it from another. The newest 64
    // are kept.
    std::vector<services::Notice> noticesSince(std::uint64_t& seen) const;
    std::uint64_t noticeCount() const { return notice_count_; }     // the number of the newest
    // The same for the one place that asks for all of them (the tests).
    std::vector<services::Notice> takeNotices() { return noticesSince(taken_); }

    // For tests.
    const scrobble::Rule& rule() const { return rule_; }
    unsigned long steps() const { return steps_; }

private:
    AudioManager&    audio_;
    PlaylistManager& playlist_;
    services::Store* store_ = nullptr;

    std::map<int, nowplaying::DiscTrack> disc_titles_;
    bool                                 disc_assumed_ = false;
    std::string                          episode_path_, episode_id_;
    double                               episode_pos_ = 0.0, episode_dur_ = 0.0;
    bool                                 episode_resume_pending_ = false;
    EpisodeExtras                        extras_;
    std::uint64_t                        replays_ = 0;

    void watchStation();
    void watchDisc();
    void countRow();
    void followBook();
    void followEpisode();
    void forgetEpisode();
    void notice(services::Notice n);

    int         sleep_minutes_ = 0;     // 0 = disabled
    std::chrono::steady_clock::time_point sleep_start_ {};
    bool        rec_was_on_ = false;    // a recording was running at the last look

    PlayCount   play_count_;            // when a listen begins
    std::uint32_t unread_seen_ = 0, unread_logged_ = 0;      // sectors of the CD track that could not be read
    std::string book_path_;             // the audiobook that plays ("" when none)
    double      book_pos_ = 0.0, book_dur_ = 0.0;
    bool        book_resume_pending_ = false;

    scrobble::Rule                rule_;
    bool                          nameless_said_ = false;
    std::vector<services::Notice> notices_;        // the newest 64; the last has the number notice_count_
    std::uint64_t                 notice_count_ = 0, taken_ = 0;
    unsigned long                 steps_ = 0;
};
