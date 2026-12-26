#pragma once

// PlaylistEdit.h - every change to the playlist and to the play queue goes
// through here. Experimental (detachable engine).
//
// The engine owns the playlist and the queue. A client reads them through a
// const reference and can change nothing by itself: what it may ask for is the
// list below, and nothing else compiles. That is the whole point of this
// header: the set of changes the engine accepts is written down in one place,
// and the compiler holds everybody to it.
//
// Used with the engine's lock held, like everything of the engine's.
//
// What a change means beyond the row itself is decided here, once, and no
// longer at each place that makes it: a row that moves for a reason that is no
// start (a sort, a row moved up or down, a removal) is not a play, so the
// play-count trigger is told (PlaybackServices::rowMoved). The places in the UI
// that used to remember this themselves no longer have to.

#include "AudioManager.h"
#include "PlaybackServices.h"
#include "PlaylistManager.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

class PlaylistEdit {
public:
    PlaylistEdit(PlaylistManager& playlist, PlaybackServices& services, AudioManager& audio)
        : pl_(playlist), services_(services), audio_(audio) {}

    // ── Rows: adding ─────────────────────────────────────────────────────────
    // Each gives the row of what was added (an existing row when the path is
    // already there). Adding selects nothing and starts nothing.
    std::size_t addTrack(const std::string& path)                               { ++edits_; return pl_.addTrack(path); }
    std::size_t addIndexedTrack(const std::string& path, const std::string& artist,
                                const std::string& title, int duration_sec)     { ++edits_; return pl_.addIndexedTrack(path, artist, title, duration_sec); }
    std::size_t addStream(const std::string& url, const std::string& title)     { ++edits_; return pl_.addStream(url, title); }
    std::size_t addCDTrack(const std::string& fake_path, const std::string& title,
                           int duration_sec)                                    { ++edits_; return pl_.addCDTrack(fake_path, title, duration_sec); }
    std::size_t addCueAlbum(const std::string& container, int* added = nullptr) { ++edits_; return pl_.addCueAlbum(container, added); }
    void        addDirectoryAsync(const std::string& dir_path)                  { ++edits_; pl_.addDirectoryAsync(dir_path); }
    void        addDirectory(const std::string& dir_path)                       { ++edits_; pl_.addDirectory(dir_path); }
    int         loadPlaylist(const std::string& path)                           { ++edits_; return pl_.loadPlaylist(path); }

    // ── Rows: removing, moving, renaming ─────────────────────────────────────
    void removeAt(std::size_t index) { ++edits_; pl_.removeAt(index); services_.rowMoved(); }
    void clear()                     { ++edits_; pl_.clear(); }
    // Rows of a kind (the tracks of a CD that left its drive). The current row
    // may shift; as before, that is not said to the play-count trigger.
    template <class Pred> void removeIf(Pred pred) { ++edits_; pl_.removeIf(std::move(pred)); }
    void moveUp(std::size_t index)   { ++edits_; pl_.moveUp(index);   services_.rowMoved(); }
    void moveDown(std::size_t index) { ++edits_; pl_.moveDown(index); services_.rowMoved(); }
    void cycleSort()                 { ++edits_; pl_.cycleSort();     services_.rowMoved(); }
    void setDisplayTitle(std::size_t index, const std::string& title) { ++edits_; pl_.setDisplayTitle(index, title); }

    // ── The play queue ───────────────────────────────────────────────────────
    // Queued: whatever was armed behind the playing track is dropped, so that a
    // crossfade can not pass the queue by and play the wrong track.
    void queueAdd(const PlaylistEntry& e) { ++edits_; pl_.queueAdd(e); audio_.clearNext(); }
    void queueRemoveAt(int index)         { ++edits_; pl_.queueRemoveAt(index); }
    void queueClear()                     { ++edits_; pl_.queueClear(); }
    template <class Pred> void queueRemoveIf(Pred pred) { ++edits_; pl_.queueRemoveIf(std::move(pred)); }

    // How many changes were asked for so far. For tests, and for a client that
    // wants to know whether anything moved since it last looked.
    std::uint64_t edits() const { return edits_; }

private:
    PlaylistManager&  pl_;
    PlaybackServices& services_;
    AudioManager&     audio_;
    std::uint64_t     edits_ = 0;
};
