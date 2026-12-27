#pragma once
// CdDisc.h - what is said about the audio CD beside the playlist: plain records, shared
// by the deck that owns them (CdDeck.h, in the engine) and by everybody who only shows
// them (CdClient.h, an interface; the wire). No audio, no drive.
#include "CDSource.h"          // CDTrack
#include "CdIdentity.h"
#include "NowPlaying.h"        // nowplaying::DiscTrack
#include "PlaylistManager.h"   // PlaylistEntry

#include <cstdint>
#include <map>
#include <string>
#include <vector>

// The loaded disc.
struct CdDisc {
    std::string                drive;     // "G" / "sr0"; empty = no disc is loaded
    std::string                id;
    std::vector<CDTrack>       tracks;    // the disc's own tracks, without the hidden one
    std::vector<std::uint32_t> offsets;   // as CDSource::tocOffsets
    int                        hidden_sec  = 0;   // length of the hidden track, 0 = none
    bool                       in_playlist = false;   // loaded the old way, see CdDeck::load()
    // What a rip needs to know of the drive and the disc, so that it can start
    // without opening the disc for playback, which would end what plays.
    std::string                model;
    int                        read_offset    = 0;
    std::uint32_t              leadout_frame  = 0;
    std::vector<std::uint32_t> data_frames;
    bool loaded() const { return !drive.empty(); }
};

enum class CdOpen {
    Ready,       // there, and the one that was asked for
    Busy,        // the drive could not be opened. No proof that it is empty
    NoDisc,      // the drive answered: no audio disc
    OtherDisc    // the drive answered: another disc
};

enum class CdStart { Started, NoDisc, OtherDisc, Busy, Failed };

// What the disc interrupted.
struct CdSession {
    bool        valid = false;
    std::string path;
    double      pos  = 0.0;
    bool        live = false;
};

// The loaded disc as an interface shows it. It changes seldom; `rev` says when.
struct CdSheet {
    std::uint64_t rev = 0;
    std::uint64_t load = 0;                            // how many times a disc came or went: another number, another disc (or the same one, loaded again)
    CdDisc        disc;
    std::vector<PlaylistEntry>           rows;      // the disc's own list (none when it was loaded into the playlist)
    std::map<int, nowplaying::DiscTrack> titles;    // the raw words by track number, as far as they are known
    bool                                 assumed = false;
};
