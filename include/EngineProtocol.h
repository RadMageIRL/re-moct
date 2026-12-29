#pragma once

// EngineProtocol.h - version 1 of the playback engine's commands and status.
// (experimental-detachengine, step B2c.)
//
// PLAIN DATA and one validator. No audio, no playlist, no I/O: this header is
// what a client and the engine have in common, and it is used in the same
// process today. A local transport comes later and carries exactly these
// values; nothing here assumes how they travel or what kind of client sends
// them (a terminal, a command line, some day something else).
//
// RULES FOR CHANGING IT
//   - kProtocolVersion goes up when a command changes its meaning or is
//     removed. Adding a command or a status field does not change it.
//   - A field is added, never renamed or reused.
//   - validate() is the ONE gate. Everything a command carries is checked
//     there before the engine acts on it, also for a client in the same
//     process, so that the check is not something a transport has to remember.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>

namespace engineproto {

// 1: commands, status, rows. 2: what an attached interface needs (PlayerWire.h).
inline constexpr int kProtocolVersion = 2;

// Limits. A path or address longer than this is not one.
inline constexpr std::size_t kMaxTextBytes = 4096;
inline constexpr double      kMaxSeekSeconds = 7.0 * 24 * 3600;   // a week

enum class Cmd : int {
    Play = 1,      // text: a file, folder, playlist file, cue sheet or address. Added to the playlist and played. flag: the playlist is emptied first
    Pause,
    Resume,
    Toggle,
    Stop,
    Next,          // flag: as the two side panes do it (the queue is skipped). index 1: when nothing plays, the loaded disc's own list is meant
    Previous,      // the same
    SeekTo,        // number: seconds from the start of the track
    SeekBy,        // number: seconds, signed
    SetVolume,     // number: 0 to 200 (percent; above 100 is the program's boost)
    SetShuffle,    // flag
    SetRepeat,     // index: 0 off, 1 one, 2 all
    QueueAdd,      // text: a file, a cue track or an address
    QueueRemove,   // index: position in the queue, from 0
    QueueClear,
    GetStatus,
    VolumeBy,      // number: percent points, signed (added after the first sixteen; their numbers stand)
    PlayRow,       // index: a row of the playlist, from 0. Selected and started
    PlayPath,      // text: a file. Played by itself: no row is added and none is selected
    PlayStream,    // text: the address of a station. index: its row, selected first (-1: no row)
    SetSleep,      // index: stop playback after this many minutes, counted from now (0: no sleep timer)
    ToggleMute,
    PlaylistAdd,    // text: as for Play. Added to the end of the playlist; nothing is started
    PlaylistRemove, // index: a row of the playlist, from 0
    PlaylistClear,  // every row goes; what plays goes on until its end
    // Settings of the player (step F2b)
    SetBalance,    // number: -1 (left) to 1 (right)
    SpeedBy,       // number: signed; the speed itself stays within 0.5 and 2
    SetReplayGain, // flag
    EqGain,        // index: band 0 to 9. number: decibels, -12 to 12
    EqEnable,      // flag
    EqReset,       // every band to 0
    SetDevice,     // index: a row of the last list of devices (-1: the system's default). text: its name, which must still be there
    PreferDigital, // flag. The iHeart web rendition at the next connect
    ProbeMinted,   // flag. Diagnostic
    RepinMode,     // index: 0 to 4
    DeepLog,       // flag. Diagnostic
    RecordStop,
    CdOpen,        // text: the drive ("F", "sr0"). Refused when there is no audio disc
    CdClose,       // flag: a track end that is waiting is forgotten too
    CdQuietReader, // a rip is about to read the drive. text: the drive; what plays from it is stopped, everything else goes on. Without it: the open drive, playback from it ends and nothing is closed
    EpisodeMark,   // text: the file that was just started. text2: the episode's id
    EpisodeChosen, // a place in the episode was chosen by hand: no jump to a remembered one
    BookChosen,    // text: the book. The same for an audiobook
    RowMoved,      // the current row's number changed and nothing was started. index: the row (-1: where it is now)
    CdRipEnds,     // the rip that CdQuietReader announced is over
    EpisodeArt,    // text: the address of the episode's picture. text2: where the show's own is kept. flag: it is the show's own
    EpisodeChapters, // text: the address of the episode's chapters
    CdOpenAgain,   // text: the drive of the loaded disc. Open it if it is not; refused when it is busy or empty (a notice says which)
    // The CD beside the playlist (CdDeck.h). reply.code: how it went, CdOpen or CdStart in CdDisc.h
    CdLoad,        // text: the drive (empty: the first with a disc in it). Its disc becomes the loaded one, with a list of its own; what plays goes on. flag: the old way, in the place of the playlist. code: CdOpen
    CdCheck,       // is the loaded disc still in its drive? If not, what is there is taken over and a notice says so. code: CdOpen
    CdForget,      // text: the drive (empty: the loaded disc's). What plays from it stops, its disc is no longer loaded. Before an eject
    CdLook,        // text: drives with commas between them (empty: all). Which discs are in them, for the CD tracks of the playlist
    CdPlayRow,     // index: a row of the disc's own list, from 0. What plays now is remembered (CdResume). code: CdStart
    CdResume,      // go on with what the disc interrupted. code: CdStart
    CdAppend,      // text: track numbers with commas between them (empty: the whole disc), to the end of the playlist. flag: in the place of the playlist. code: how many were added
};

struct Command {
    Cmd           cmd    = Cmd::GetStatus;
    std::string   text;
    double        number = 0.0;
    int           index  = -1;
    bool          flag   = false;
    std::uint64_t id     = 0;        // chosen by the sender, returned in the reply
    std::string   text2 {};          // only where the command says so (last, so that the short forms stay as they are)
    // Which playlist, by its number (Playlists.h). 0: the one that plays. PlayRow, PlayStream,
    // Next, Previous and CdLoad make it the one that plays; PlaylistAdd, PlaylistRemove,
    // PlaylistClear and CdAppend are for its rows. An older engine has one and does not look.
    int           list = 0;
};

enum class Result : int {
    Ok = 0,
    Refused,        // understood, and the engine will not or can not (says why)
    BadArgument,    // the command itself is wrong (says what)
};

struct Reply {
    std::uint64_t id     = 0;
    Result        result = Result::Ok;
    std::string   message;           // empty when Ok
    bool          row_changed = false;   // Next/Previous/Play: the playlist's current row moved
    bool          started = true;        // PlayRow/PlayPath: false when the file could not be opened
    int           code    = 0;           // what the command says about it (the Cd commands)
};

struct Status {
    int           protocol = kProtocolVersion;
    std::string   version;           // the program's version string
    std::string   state;             // "playing", "paused", "stopped"
    std::string   path;              // identity of the playing track ("" when stopped)
    std::string   title, artist, album;
    double        position = 0.0;    // seconds within the track
    double        duration = 0.0;
    int           volume   = 0;      // 0 to 200
    bool          shuffle  = false;
    std::string   repeat;            // "off", "one", "all"
    int           queue_length    = 0;
    int           playlist_length = 0;
    int           playlist_index  = 0;
    bool          stream    = false;
    bool          recording = false;
    std::uint64_t playlist_revision = 0;   // changes when rows are added or removed
    std::uint64_t play_generation   = 0;   // changes when a play instance begins
    // The CD beside the playlist. A playing CD track has the path cdda:<disc ID>#NN.
    std::string   disc_drive, disc_id;     // the loaded disc ("": none)
    int           disc_tracks = 0;         // without a hidden one
    bool          disc_plays  = false;     // its own list plays, and not the playlist
    std::string   disc_waits;              // what it interrupted, and CdResume goes on with
};

// What changes between two statuses that a client has to hear about at once.
// Position is left out on purpose: it changes all the time and is asked for.
inline bool sameSituation(const Status& a, const Status& b) {
    return a.state == b.state && a.path == b.path && a.title == b.title && a.artist == b.artist
        && a.volume == b.volume && a.shuffle == b.shuffle && a.repeat == b.repeat
        && a.queue_length == b.queue_length && a.playlist_length == b.playlist_length
        && a.playlist_index == b.playlist_index && a.stream == b.stream && a.recording == b.recording
        && a.playlist_revision == b.playlist_revision && a.play_generation == b.play_generation
        && a.disc_drive == b.disc_drive && a.disc_id == b.disc_id && a.disc_plays == b.disc_plays && a.disc_waits == b.disc_waits;
}

namespace detail {
inline bool validUtf8(const std::string& s) {
    std::size_t i = 0; const std::size_t n = s.size();
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) { ++i; continue; }
        int len = 0; std::uint32_t cp = 0;
        if      (c >= 0xC2 && c <= 0xDF) { len = 2; cp = c & 0x1Fu; }
        else if (c >= 0xE0 && c <= 0xEF) { len = 3; cp = c & 0x0Fu; }
        else if (c >= 0xF0 && c <= 0xF4) { len = 4; cp = c & 0x07u; }
        else return false;
        if (i + static_cast<std::size_t>(len) > n) return false;
        for (int k = 1; k < len; ++k) {
            const unsigned char cc = static_cast<unsigned char>(s[i + static_cast<std::size_t>(k)]);
            if ((cc & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (cc & 0x3Fu);
        }
        if (len == 3 && (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))) return false;
        if (len == 4 && (cp < 0x10000 || cp > 0x10FFFF)) return false;
        i += static_cast<std::size_t>(len);
    }
    return true;
}
inline bool textOk(const std::string& t, std::string& why) {
    if (t.empty())                 { why = "nothing to play was named"; return false; }
    if (t.size() > kMaxTextBytes)  { why = "the name is too long"; return false; }
    if (!validUtf8(t))             { why = "the name is not valid UTF-8"; return false; }
    for (char c : t) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x20 || u == 0x7F) { why = "the name holds a control character"; return false; }
    }
    return true;
}
// Drives by name ("F", "sr0"), or numbers of tracks: letters and digits, and commas
// between them where more than one is allowed.
inline bool drivesOk(const std::string& t, bool several, std::string& why) {
    if (t.size() > (several ? 512u : 64u)) { why = "that is no drive"; return false; }
    for (const char ch : t)
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || (several && ch == ','))) { why = "that is no drive"; return false; }
    return true;
}
inline bool tracksOk(const std::string& t, std::string& why) {
    why = "tracks are numbers from 0 to 99 with commas between them";
    int digits = 0;
    for (const char ch : t) {
        if (ch >= '0' && ch <= '9') { if (++digits > 2) return false; }
        else if (ch == ',' && digits > 0) digits = 0;
        else return false;
    }
    if ((!t.empty() && digits == 0) || t.size() > 600) return false;
    why.clear();
    return true;
}
} // namespace detail

// True when the command may reach the engine. `why` says what is wrong otherwise.
inline bool validate(const Command& c, std::string& why) {
    why.clear();
    if (c.list < 0) { why = "no such playlist"; return false; }
    switch (c.cmd) {
        case Cmd::Play:
        case Cmd::QueueAdd:
        case Cmd::PlayPath:
        case Cmd::PlaylistAdd:
            return detail::textOk(c.text, why);
        case Cmd::PlayStream:
            if (!detail::textOk(c.text, why)) return false;
            if (c.index < -1 || c.index > 1000000) { why = "no such row"; return false; }
            return true;
        case Cmd::SeekTo:
            if (!std::isfinite(c.number) || c.number < 0.0 || c.number > kMaxSeekSeconds) { why = "the position is out of range"; return false; }
            return true;
        case Cmd::SeekBy:
            if (!std::isfinite(c.number) || std::fabs(c.number) > kMaxSeekSeconds) { why = "the distance is out of range"; return false; }
            return true;
        case Cmd::SetVolume:
            if (!std::isfinite(c.number) || c.number < 0.0 || c.number > 200.0) { why = "the volume is 0 to 200"; return false; }
            return true;
        case Cmd::VolumeBy:
            if (!std::isfinite(c.number) || std::fabs(c.number) > 200.0) { why = "the volume step is out of range"; return false; }
            return true;
        case Cmd::SetRepeat:
            if (c.index < 0 || c.index > 2) { why = "repeat is off, one or all"; return false; }
            return true;
        case Cmd::QueueRemove:
            if (c.index < 0 || c.index > 1000000) { why = "no such entry"; return false; }
            return true;
        case Cmd::PlayRow:
        case Cmd::PlaylistRemove:
            if (c.index < 0 || c.index > 1000000) { why = "no such row"; return false; }
            return true;
        case Cmd::SetSleep:
            if (c.index < 0 || c.index > 1440) { why = "the sleep timer is 0 to 1440 minutes"; return false; }
            return true;
        case Cmd::SetBalance:
            if (!std::isfinite(c.number) || std::fabs(c.number) > 1.0) { why = "the balance is -1 to 1"; return false; }
            return true;
        case Cmd::SpeedBy:
            if (!std::isfinite(c.number) || std::fabs(c.number) > 2.0) { why = "the speed step is out of range"; return false; }
            return true;
        case Cmd::EqGain:
            if (c.index < 0 || c.index > 9) { why = "the equaliser has bands 0 to 9"; return false; }
            if (!std::isfinite(c.number) || std::fabs(c.number) > 12.0) { why = "a band is -12 to 12 dB"; return false; }
            return true;
        case Cmd::SetDevice:
            if (c.index < -1 || c.index > 1000) { why = "no such device"; return false; }
            return c.text.empty() || detail::textOk(c.text, why);
        case Cmd::RepinMode:
            if (c.index < 0 || c.index > 4) { why = "the mode is 0 to 4"; return false; }
            return true;
        case Cmd::CdOpen: case Cmd::CdOpenAgain:
            return detail::textOk(c.text, why) && detail::drivesOk(c.text, false, why);
        case Cmd::CdLoad: case Cmd::CdForget: case Cmd::CdQuietReader:
            return detail::drivesOk(c.text, false, why);
        case Cmd::CdLook:
            return detail::drivesOk(c.text, true, why);
        case Cmd::CdAppend:
            return detail::tracksOk(c.text, why);
        case Cmd::CdPlayRow:
            if (c.index < 0 || c.index > 1000) { why = "no such track"; return false; }
            return true;
        // A file that already plays, and an id out of a feed: they are compared and
        // kept, never opened, so only their length is a rule.
        case Cmd::BookChosen:
        case Cmd::EpisodeMark:
            if (c.text.empty()) { why = "no file was named"; return false; }
            if (c.text.size() > kMaxTextBytes || c.text2.size() > kMaxTextBytes) { why = "the name is too long"; return false; }
            return true;
        case Cmd::EpisodeArt: case Cmd::EpisodeChapters:                  // both may be empty: there is none
            if (c.text.size() > kMaxTextBytes || c.text2.size() > kMaxTextBytes) { why = "the name is too long"; return false; }
            return true;
        case Cmd::RowMoved:
            if (c.index < -1 || c.index > 1000000) { why = "no such row"; return false; }
            return true;
        case Cmd::SetReplayGain: case Cmd::EqEnable: case Cmd::EqReset: case Cmd::PreferDigital: case Cmd::ProbeMinted:
        case Cmd::DeepLog: case Cmd::RecordStop: case Cmd::CdClose: case Cmd::EpisodeChosen: case Cmd::CdRipEnds: case Cmd::CdCheck: case Cmd::CdResume:
        case Cmd::Pause: case Cmd::Resume: case Cmd::Toggle: case Cmd::Stop:
        case Cmd::Next: case Cmd::Previous: case Cmd::SetShuffle: case Cmd::ToggleMute: case Cmd::PlaylistClear:
        case Cmd::QueueClear: case Cmd::GetStatus:
            return true;
    }
    why = "unknown command";
    return false;
}

} // namespace engineproto
