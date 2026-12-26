#pragma once

// PlaybackServices.h - what a player does for its listener with nobody
// watching. Experimental (detachable engine); the plan and the boundary are in
// docs/detach-engine.md.
//
// These things hung off the terminal UI's loop and lived in the UI object. They
// are the engine's now:
//   - the record of what is playing (NowPlaying.h), made once for everybody,
//   - the scrobble rule (ScrobbleRule.h) and the sending to Last.fm and
//     ListenBrainz.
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
#include "ScrobbleRule.h"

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
};

// Something a client may want to tell the user. The engine does not decide how.
struct Notice {
    enum class Kind {
        AssumedDiscNotScrobbled,    // the CD's medium was assumed: this track is not scrobbled
    };
    Kind        kind;
    std::string text;               // free for the kind's own use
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
    // The file at `path` is a podcast episode (it was started as one). An empty
    // path takes the mark away.
    void markEpisode(const std::string& path) { episode_path_ = path; }
    bool playingEpisode() const;

    // ── What is playing, read now ───────────────────────────────────────────
    nowplaying::Facts  facts() const;
    nowplaying::Record nowPlaying() const { return nowplaying::resolve(facts()); }

    // One step: look at what is playing, let the rule decide, act on it.
    // `now` is the wall clock in whole seconds.
    void tick(long now);

    // Repeat-one is about to play the same track again: a new listen.
    void trackReplayed() { rule_.replayed(); }

    // What the rule decided to send goes here: the program sets the sender to
    // Last.fm and ListenBrainz (ScrobbleSender.h), a test sets one that counts.
    // Unset: decided and logged, sent nowhere.
    std::function<void(const scrobble::Decision&)> send;

    // Notices since the last call, oldest first.
    std::vector<services::Notice> takeNotices();

    // For tests.
    const scrobble::Rule& rule() const { return rule_; }
    unsigned long steps() const { return steps_; }

private:
    AudioManager&    audio_;
    PlaylistManager& playlist_;
    services::Store* store_ = nullptr;

    std::map<int, nowplaying::DiscTrack> disc_titles_;
    bool                                 disc_assumed_ = false;
    std::string                          episode_path_;

    scrobble::Rule                rule_;
    std::vector<services::Notice> notices_;
    unsigned long                 steps_ = 0;
};
