#pragma once
// CdDeck.h - the audio CD beside the playlist, and the way from one to the other.
//
// WHAT THIS IS FOR. A loaded disc used to be written into the playlist, which had to
// be cleared for it: the listener's own list, stations included, was gone, and since
// CD rows are not saved, it was gone after the next start as well. Now a disc has a
// list of its own. The playlist is not touched by loading, playing, ripping or
// ejecting a disc.
//
// It knows the audio manager and the playlist and nothing of a screen, so the
// track-end callback, the interface and the tests all use the same code.
//
// WHOSE TURN IT IS. While the disc's own list plays (Context::Disc), next, previous
// and the end of a track move in that list. The playlist, its position and the play
// queue wait underneath. What played before is remembered (Session) and goes on only
// when the listener asks for it: nothing starts by itself after a disc has ended, was
// stopped or was ejected.
//
// CD TRACKS IN THE PLAYLIST carry the ID of their disc (CdIdentity.h) and are played
// from whichever drive that disc was seen in. A drive is looked into only when
// somebody asked for something, never in the background: a check on an idle drive
// spins it up audibly. A track is never taken from another disc.
//
// UI THREAD ONLY, like the playlist and the control side of the audio manager.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "AudioManager.h"
#include "CdIdentity.h"
#include "PlaylistManager.h"

class CdDeck {
public:
    // The disc ID from the table of contents: MBLookup::computeDiscId, handed in so
    // that this class (and its test) builds without the network behind MBLookup.
    using IdFn = std::function<std::string(int first, int last, const std::vector<std::uint32_t>& offsets)>;

    CdDeck(AudioManager& audio, PlaylistManager& playlist, IdFn id);

    // ── The loaded disc ──────────────────────────────────────────────────────────
    struct Disc {
        std::string                drive;     // "G" / "sr0"; empty = no disc is loaded
        std::string                id;
        std::vector<CDTrack>       tracks;    // the disc's own tracks, without the hidden one
        std::vector<std::uint32_t> offsets;   // as CDSource::tocOffsets
        int                        hidden_sec  = 0;   // length of the hidden track, 0 = none
        bool                       in_playlist = false;   // loaded the old way, see load()
        // What a rip needs to know of the drive and the disc, so that it can start
        // without opening the disc for playback, which would end what plays.
        std::string                model;
        int                        read_offset    = 0;
        std::uint32_t              leadout_frame  = 0;
        std::vector<std::uint32_t> data_frames;
        bool loaded() const { return !drive.empty(); }
    };
    enum class Open {
        Ready,       // there, and the one that was asked for
        Busy,        // the drive could not be opened. No proof that it is empty
        NoDisc,      // the drive answered: no audio disc
        OtherDisc    // the drive answered: another disc
    };

    // Read the disc in `drive` and make it the loaded one. What plays goes on playing.
    // into_playlist: the old way (cd_preserve_playlist = 0): the playlist is cleared and
    // filled with the disc, which then plays as part of the playlist.
    Open load(const std::string& drive, bool into_playlist);
    // Is the loaded disc still in its drive? Opens the drive for a moment, without a sound
    // device. For what the listener asks for: a lookup, a rip.
    Open check();
    // Forget the loaded disc. Its list is empty afterwards; a disc that was loaded into
    // the playlist takes its rows with it. Stops the disc if it is what plays.
    void unload();

    const Disc& disc() const { return disc_; }
    // The rows of the loaded disc: its own list, or the playlist if it was loaded there.
    PlaylistManager&       rows()       { return disc_.in_playlist ? playlist_ : list_; }
    const PlaylistManager& rows() const { return disc_.in_playlist ? playlist_ : list_; }
    // Is there a disc with a list of its own, that is: something for a CD view to show?
    bool hasOwnList() const { return disc_.loaded() && !disc_.in_playlist; }

    // Called when the loaded disc is another one than before (also when it is none).
    void setDiscChanged(std::function<void()> cb) { on_disc_changed_ = std::move(cb); }

    // ── Which disc is where ──────────────────────────────────────────────────────
    // The optical drives of the machine. Without it nothing is ever looked for by itself.
    void setDrives(std::function<std::vector<std::string>()> fn) { drives_ = std::move(fn); }
    // A drive that somebody else reads (a rip): not opened, answered with Busy.
    void setInUse(std::function<bool(const std::string&)> fn) { in_use_ = std::move(fn); }
    // Look into these drives (the listener opened or refreshed the list of drives, or
    // asked for a track whose disc is not known to be anywhere).
    void lookInto(const std::vector<std::string>& drives);
    void forgetDrive(const std::string& drive) { seen_.erase(drive); }
    // The drive this disc was last seen in, or "".
    std::string driveOf(const std::string& id) const;
    // Has anybody looked yet? Until then nothing is said about a disc not being there;
    // the first CD entry whose turn comes has the drives looked into, once.
    bool looked() const { return looked_; }
    void lookOnce() { if (!looked_ && drives_) lookInto(drives_()); }
    // May this path be played as far as discs go? True for everything that is no CD entry.
    bool available(const std::string& path) const;
    // It is known not to be there: somebody has looked, or its disc was in a drive before
    // and is not any more. What was never looked for is not called missing.
    bool missing(const std::string& path) const;

    // ── CD entries of the playlist ───────────────────────────────────────────────
    // Append tracks of the loaded disc (numbers; 0 = the hidden one) to the playlist.
    // A track that is in the playlist already is left where it is. Returns how many were
    // added. `note` gives the words for a number; without a title the row says
    // "CD Track NN".
    using NoteFn = std::function<cdid::Note(int track)>;
    int append(const std::vector<int>& tracks, const NoteFn& note) { return append(playlist_, tracks, note); }
    int append(PlaylistManager& to, const std::vector<int>& tracks, const NoteFn& note);
    // One such entry, for the play queue. Empty path: there is no such track.
    PlaylistEntry entryFor(int track, const NoteFn& note);
    std::vector<int> allTracks() const;       // hidden one first, if there is one
    // The words of a CD entry, for the title, the listening history and the settings
    // file. nullptr: nothing is known.
    const cdid::Note* note(const std::string& path) const;
    void setNote(const std::string& path, const cdid::Note& n) { notes_[path] = n; }
    // Put an entry back that was saved with the session.
    void restore(const std::string& path, const cdid::Note& n);
    // There are several playlists (Playlists.h): calls f for each of them. Without it there
    // is the one.
    using EachFn = std::function<void(const std::function<void(PlaylistManager&)>& f)>;
    void setEach(EachFn each) { each_ = std::move(each); }
    // The release of the loaded disc became known: rename its entries in the playlists.
    void renameEntries(const NoteFn& note);
    static std::string titleOf(int track, const cdid::Note& n);

    // ── Playing ──────────────────────────────────────────────────────────────────
    enum class Context { Playlist, Disc };
    Context context();
    bool    discPlays() { return context() == Context::Disc; }

    struct Session {
        bool        valid = false;
        std::string path;
        double      pos  = 0.0;
        bool        live = false;
    };
    const Session& session() const { return session_; }
    void dropSession() { session_ = {}; }

    enum class Start { Started, NoDisc, OtherDisc, Busy, Failed };

    // Play one path of the playlist or the queue, whatever it is: a file, a station, a
    // row of a loaded disc, a CD entry. The playlist's turn afterwards.
    Start startPath(const std::string& path);

    // Play a row of the disc's own list. The first time, what plays now is remembered;
    // keep_session = false: it is not (a podcast keeps its own place).
    Start playDiscRow(std::size_t row, bool keep_session = true);
    // The next / previous row of the disc's list. False: there is none (and nothing was
    // done).
    bool  discNext();
    bool  discPrevious();
    // A track of the disc's own list has ended.
    void  discTrackEnded();

    // The next row of the playlist that can be played; CD entries without their disc are
    // passed over. False: none left, the position is where it was.
    bool  playlistNext();
    bool  playlistPrevious();
    // The next entry of the queue that can be played. Entries without their disc are
    // dropped on the way, as entries that can not be played always were.
    bool  playQueue();

    // Go on with what the disc interrupted.
    bool  resumeSession();

    // Open the audio side on a drive, for a rip. expect: the disc ID it must have, or "".
    Open  ensureOpen(const std::string& drive, const std::string& expect);

    // A number that differs between any two things that can be "the current row": what a
    // coalesced seek is stamped with.
    int   rowStamp();

    // Pause between two attempts to open a drive that is busy. Tests set it to 0.
    int   retry_ms = 200;

private:
    AudioManager&    audio_;
    PlaylistManager& playlist_;
    PlaylistManager  list_;                       // the disc's own rows
    IdFn             id_;
    Disc             disc_;
    void saw(const std::string& drive, const std::string& id) { seen_[drive] = id; met_.insert(id); }
    std::map<std::string, std::string> seen_;     // drive -> disc ID
    std::set<std::string>              met_;      // every disc that was in a drive at some time
    std::map<std::string, cdid::Note>  notes_;    // CD entry -> its words
    Start            tryPath(const std::string& path);

    Context          context_ = Context::Playlist;
    Session          session_;
    std::function<void()> on_disc_changed_;
    std::function<std::vector<std::string>()> drives_;
    EachFn           each_;
    void each(const std::function<void(PlaylistManager&)>& f) { if (each_) each_(f); else f(playlist_); }
    std::function<bool(const std::string&)>   in_use_;
    bool             looked_ = false;

    bool        inUse(const std::string& drive) const { return in_use_ && in_use_(drive); }
    bool        openHere(const std::string& drive) const;
    Open        probe(const std::string& drive, Disc& out, int attempts);
    Disc        discFrom(const CDSource& cd) const;
    void        fillRows();
    void        dropRows(const Disc& d);
    void        adopt(Disc d);
    void        syncModes();
    void        remember();
    Start       startDiscTrack(int number);
    static bool isLoadedRowOf(const std::string& path, const std::string& drive);
};
