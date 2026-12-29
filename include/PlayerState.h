#pragma once

// PlayerState.h - everything an interface shows of a player, as one plain
// record. Experimental (detachable engine, step F3). The engine fills it
// (Engine::playerState), the wire carries it (PlayerWire.h), a remote
// interface reads it (RemotePlayer.h). No pointer into the player, no handle.
//
// Two parts, for one reason: the MOVING values change with every look, the
// SITUATION seldom does. A client is sent the situation only when it changed.

#include "PlayerPort.h"

#include <array>
#include <cstdint>
#include <string>

struct PlayerState {
    // ── moving ───────────────────────────────────────────────────────────────
    double        position = 0.0;                 // seconds in the file
    int           stream_position = 0;
    int           cd_position = 0;
    int           rec_elapsed = 0;
    std::uint64_t rec_bytes = 0, rec_dropped = 0;
    bool          crossfading = false;

    // ── situation ────────────────────────────────────────────────────────────
    int           state = 0;                      // PlaybackState
    TrackInfo     track;
    double        duration = 0.0;
    int           bitrate = 0, bpm = 0;
    float         volume = 1.0f, balance = 0.0f, speed = 1.0f;
    bool          muted = false, replaygain = false, eq_on = false;
    std::array<float, kEqBands> eq {};
    std::uint32_t mix_rate = 0;
    bool          bp_active = false, bp_wanted = false, dsp = false;
    int           device = -1;

    bool          stream = false, connecting = false, buffering = false;
    std::string   url, now_playing, art_url;
    RemoctStreamInfo info {};
    std::int32_t  caps = 0;
    bool          can_drain = false, can_copy = false;
    RecorderInfo  rec;                            // without the three that move

    bool          cd_mode = false;
    int           cd_track = CDSource::kNoTrack, cd_duration = 0;
    CdInfo        cd;
    // The CD beside the playlist (CdDeck.h). The disc and its rows are asked for when
    // cd_rev moved (CdSheet); this is what changes while it plays.
    std::uint64_t cd_rev = 0;
    bool          cd_plays = false, cd_looked = false;
    std::uint64_t cd_row = 0;
    CdSession     cd_waits;
    std::vector<std::string> cd_present, cd_gone;    // disc IDs: in a drive; were in one and are not now

    int           sleep_minutes = 0, sleep_left = 0;
    bool          episode = false;
    std::string   episode_id, episode_path;
    PlaybackServices::EpisodeExtras extras;

    std::string   cover_key;                      // the station's cover: whose, found, and its number
    bool          cover_done = false;
    std::uint64_t cover_version = 0, cover_size = 0;

    std::uint64_t rows_rev = 0, rows_base = 0, content_rev = 0, queue_rev = 0;
    std::uint64_t rows = 0, row = 0, queue = 0;
    bool          shuffle = false, loading = false;
    int           repeat = 0, sort = 0, pending = 0;

    // Several playlists (Playlists.h), in their order. An engine that knows of one only leaves
    // this empty. The numbers above are of the list that plays (or, if that was deleted, of
    // the one an edit without a list goes to).
    std::vector<ListInfo> lists;
    int           list_playing = 0, list_shown = 0;    // by number. 0: the one that played was deleted

    std::uint64_t settings_rev = 0;               // changes when the settings file was changed by somebody
    int           clients = 0;
};
