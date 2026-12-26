// ScrobbleRule.h - when "now playing" and a scrobble are due. Experimental
// (detachable engine).
//
// The rule that stood at the end of the UI's services function, moved line for
// line, with its state. It decides; it sends nothing and writes no log. What it
// decided comes back as a list, and the engine acts on it. There is one Rule in
// an engine and none in a client, so a client that comes or goes can neither
// run it a second time nor reset it.
//
// Pure: the record and the wall clock in, decisions out.
#pragma once

#include "NowPlaying.h"
#include "StringUtils.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace scrobble {

struct Decision {
    enum class What {
        NowPlaying,     // tell the services that this is playing now
        Scrobble,       // one listen, to be recorded
        Log,            // a line for the log only (a skip, with its reason)
        AssumedDisc,    // say once per track that an assumed disc is not scrobbled
    };
    What        what = What::Log;
    std::string artist, title, album;
    long        started = 0;        // Scrobble: unix time the listen began
    bool        chosen  = true;     // Scrobble: false for a station (the listener did not pick the song)
    std::string log;                // the line for the log, worded as it always was
};

class Rule {
public:
    // One look at what is playing. `now` is the wall clock in whole seconds.
    std::vector<Decision> step(const nowplaying::Record& r, long now) {
        std::vector<Decision> out;
        if (r.kind == nowplaying::Kind::Nothing) {
            // Stopped -> reset. The identity goes too: it is what the same-track
            // guard compares, so leaving it set meant stopping a track and
            // playing the SAME one again was read as a continuation of the play
            // already scrobbled, and the replay was silently dropped.
            artist_.clear(); title_.clear(); normid_.clear();
            return out;
        }
        // A new play instance is a new listen, even of the same track.
        if (r.play != play_) { play_ = r.play; replayed(); }
        if (!r.named) return out;
        // Podcasts are not music; an unmatched CD track is a slot number, not a
        // song. Neither reaches the rule.
        if (r.keep == nowplaying::Keep::Episode || r.keep == nowplaying::Keep::DiscUnmatched) return out;
        // The medium was assumed, so nothing permanent leaves. Said once per track.
        if (r.keep == nowplaying::Keep::DiscAssumed) {
            if (r.disc_track != assumed_said_for_) {
                assumed_said_for_ = r.disc_track;
                Decision d; d.what = Decision::What::AssumedDisc;
                out.push_back(d);
            }
            return out;
        }

        const bool junk = !looksLikeRealTrack(r.artist, r.title)
                       || (r.radio && (hasDamagedText(r.artist) || hasDamagedText(r.title)));   // ad/station junk -> skip both services

        // New track? -> reset state + now-playing. Compare on canonical identity,
        // not the raw string: a station relabels the same song mid-play, which
        // would otherwise reset the timer, re-send now-playing, and risk a
        // duplicate scrobble. A relabel keeps the FIRST-seen strings and the
        // original timer.
        const std::string normid = normTrackId(r.artist, r.title);
        const bool same_track = !normid_.empty() && normid == normid_;
        if (!same_track && (r.artist != artist_ || r.title != title_)) {
            artist_ = r.artist; title_ = r.title; album_ = r.album;
            normid_ = normid;
            start_  = now;
            done_   = false;
            Decision d;
            d.artist = r.artist; d.title = r.title; d.album = r.album;
            if (junk) {
                d.what = Decision::What::Log;
                d.log  = "skip now-playing (junk): " + r.artist + " - " + r.title;
            } else {
                d.what = Decision::What::NowPlaying;
                d.log  = "now-playing: " + r.artist + " - " + r.title
                       + " (radio=" + std::to_string((int)r.radio) + " dur=" + std::to_string(r.duration) + ")";
            }
            out.push_back(d);
            return out;
        }

        if (done_) return out;

        // Scrobble threshold: >30s track, played >=50% or 4min (files);
        // radio has no known duration, so use a conservative 90s of listening.
        const long elapsed = now - start_;
        bool ready = false;
        if (r.radio) {
            ready = (elapsed >= 90);
        } else if (r.duration > 30) {
            int threshold = r.duration / 2;
            if (threshold > 240) threshold = 240;
            ready = (r.position >= threshold);
        }
        if (ready) {
            done_ = true;
            Decision d;
            d.artist = r.artist; d.title = r.title; d.album = r.album;
            if (junk) {
                d.what = Decision::What::Log;
                d.log  = "skip scrobble (junk): " + r.artist + " - " + r.title;
            } else {
                d.what    = Decision::What::Scrobble;
                d.started = start_;
                d.chosen  = !r.radio;          // radio: chosenByUser=0
                d.log     = "scrobble: " + r.artist + " - " + r.title
                          + " (elapsed=" + std::to_string(elapsed) + " pos=" + std::to_string(r.position)
                          + " dur=" + std::to_string(r.duration) + ")";
            }
            out.push_back(d);
        }
        return out;
    }

    // The same track is about to be played again (repeat one), or a new play
    // instance began: whatever the guard holds belongs to the previous listen.
    void replayed() { normid_.clear(); artist_.clear(); title_.clear(); }

    // The disc's titles were replaced or dropped: the next assumed track is said again.
    void discChanged() { assumed_said_for_ = nowplaying::kNoDiscTrack; }

    // For tests and for the status line of a client.
    bool done() const { return done_; }
    const std::string& identity() const { return normid_; }

private:
    std::string   artist_, title_, album_;
    std::string   normid_;               // canonical identity of the committed track (relabel dedup)
    long          start_ = 0;            // unix time the current track started
    bool          done_  = false;        // already scrobbled this track
    std::uint64_t play_  = 0;            // the play instance the state belongs to
    int           assumed_said_for_ = nowplaying::kNoDiscTrack;
};

} // namespace scrobble
