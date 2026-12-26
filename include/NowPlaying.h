// NowPlaying.h - what is playing, as one record. Experimental (detachable engine).
//
// Until now this was put together inside the UI's services function and used
// there four times (OS media card, Discord, the exclusions before scrobbling,
// the scrobble rule). It is made once here, from plain facts, so that the engine
// can own it and every consumer reads the same thing.
//
// Pure: no audio manager, no playlist, no clock. The engine gathers the facts
// (nowplaying::Facts) and this header turns them into the record. The rules are
// the old ones, moved line for line; each is marked with where it came from.
#pragma once

#include "StringUtils.h"

#include <cstdint>
#include <cstdio>
#include <string>

namespace nowplaying {

inline constexpr int kNoDiscTrack = -1;

// What a client knows about one CD track after a MusicBrainz lookup.
struct DiscTrack {
    std::string title, artist, album;
};

// The facts, as the engine reads them in one moment.
struct Facts {
    bool          active = false;          // playing or paused
    bool          paused = false;
    std::uint64_t play   = 0;              // the audio manager's play instance number

    // A station: the title line as it arrives, "Artist - Title".
    bool          station = false;
    std::string   station_line;
    std::string   station_address;

    // A CD. disc_track is kNoDiscTrack while the drive plays no track; the file
    // facts apply then. Track 0 is a real track (audio hidden before track 1).
    bool             disc = false;
    int              disc_track = kNoDiscTrack;
    const DiscTrack* disc_identity = nullptr;   // null: no MusicBrainz match for this track
    bool             disc_assumed = false;      // the medium was assumed, not identified
    std::string      disc_row_title;            // what the playlist row of this track shows ("" when no row)
    int              disc_position = 0, disc_duration = 0;

    // A file (also a cue track, and a podcast episode).
    std::string   path, artist, title, album;
    int           position = 0, duration = 0;   // whole seconds
    bool          episode = false;              // the file is a podcast episode started as one
};

enum class Kind { Nothing, File, Station, Disc, Episode };

// Why the record must not reach a listening history, when it must not.
enum class Keep { No, Episode, DiscUnmatched, DiscAssumed };

struct Record {
    Kind          kind = Kind::Nothing;    // Nothing: stopped
    bool          paused = false;
    std::uint64_t play = 0;
    // False while there is nothing to show yet: a station that has sent no
    // "Artist - Title" line, a file with no title. Nobody acts on such a record.
    bool          named = false;
    std::string   artist, title, album;    // as they are shown and sent; "Shins, The" is turned around
    int           position = 0, duration = 0;
    bool          radio = false;           // no known length; the 90 second rule applies
    Keep          keep = Keep::No;
    int           disc_track = kNoDiscTrack;
    std::string   path;                    // the file, or the station's address
};

namespace detail {
inline void trim(std::string& x) {
    while (!x.empty() && (x.front() == ' ' || x.front() == '\t')) x.erase(x.begin());
    while (!x.empty() && (x.back()  == ' ' || x.back()  == '\t')) x.pop_back();
}
} // namespace detail

inline Record resolve(const Facts& f) {
    Record r;
    if (!f.active) return r;                       // stopped: Kind::Nothing
    r.paused = f.paused;
    r.play   = f.play;
    // An episode is a file: the marker means nothing while a station or a CD plays.
    const bool episode = f.episode && !f.station && !f.disc;
    if (f.disc) r.disc_track = f.disc_track;
    bool disc_unmatched = false;

    if (f.station) {
        r.kind  = Kind::Station;
        r.radio = true;
        r.path  = f.station_address;
        const auto dash = f.station_line.find(" - ");
        if (dash == std::string::npos) return r;   // no parseable now-playing yet
        r.artist = f.station_line.substr(0, dash);
        r.title  = f.station_line.substr(dash + 3);
    } else if (f.disc && f.disc_track != kNoDiscTrack) {
        r.kind = Kind::Disc;
        if (f.disc_identity && !f.disc_identity->title.empty()) {
            r.artist = f.disc_identity->artist;
            r.title  = f.disc_identity->title;
            r.album  = f.disc_identity->album;
        } else {
            // No MusicBrainz match: the card still gets what the row shows. The
            // artist stays empty; a track number is not a song and never scrobbles.
            disc_unmatched = true;
            r.title = f.disc_row_title;
            if (r.title.empty()) {                 // disc playing but rows absent (edge)
                char buf[16];
                std::snprintf(buf, sizeof buf, "CD Track %02d", f.disc_track);
                r.title = buf;
            }
        }
        r.position = f.disc_position;
        r.duration = f.disc_duration;
    } else {
        r.kind     = episode ? Kind::Episode : Kind::File;
        r.path     = f.path;
        r.artist   = f.artist; r.title = f.title; r.album = f.album;
        r.position = f.position;
        r.duration = f.duration;
    }
    detail::trim(r.artist); detail::trim(r.title);
    // An episode needs a title only (its files often carry no artist tag); an
    // unmatched CD track likewise. Music and radio need both: empty metadata is
    // an ad break or a stream that has not said anything yet.
    if (r.title.empty() || (r.artist.empty() && !episode && !disc_unmatched)) return r;
    r.artist = deinvertArtist(r.artist);
    r.named  = true;
    // The exclusions, in the order they were tested.
    if (episode)                                r.keep = Keep::Episode;
    else if (disc_unmatched)                    r.keep = Keep::DiscUnmatched;
    else if (f.disc && f.disc_assumed)          r.keep = Keep::DiscAssumed;
    return r;
}

} // namespace nowplaying
