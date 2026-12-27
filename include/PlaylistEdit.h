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
#include "PlaylistGate.h"
#include "PlaylistManager.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>

class PlaylistEdit final : public PlaylistGate {
public:
    PlaylistEdit(PlaylistManager& playlist, PlaybackServices& services, AudioManager& audio)
        : pl_(playlist), services_(services), audio_(audio) {}

    // What each of these does for a client is said in PlaylistGate.h.
    std::size_t addTrack(const std::string& path) override                      { ++edits_; return pl_.addTrack(path); }
    std::size_t addIndexedTrack(const std::string& path, const std::string& artist,
                                const std::string& title, int duration_sec) override { ++edits_; return pl_.addIndexedTrack(path, artist, title, duration_sec); }
    std::size_t addStream(const std::string& url, const std::string& title) override { ++edits_; return pl_.addStream(url, title); }
    std::size_t addCDTrack(const std::string& fake_path, const std::string& title,
                           int duration_sec) override                           { ++edits_; return pl_.addCDTrack(fake_path, title, duration_sec); }
    std::size_t addCueAlbum(const std::string& container, int* added = nullptr) override { ++edits_; return pl_.addCueAlbum(container, added); }
    void        addDirectoryAsync(const std::string& dir_path) override         { ++edits_; pl_.addDirectoryAsync(dir_path); }
    void        addDirectory(const std::string& dir_path)                       { ++edits_; pl_.addDirectory(dir_path); }
    int         loadPlaylist(const std::string& path, int* missing = nullptr) override {
        ++edits_;
        const int n = pl_.loadPlaylist(path);
        if (missing) *missing = pl_.lastLoadMissing();
        return n;
    }

    // Whoever moves the current row for a reason that is no start says so to the
    // play-count trigger; that is done here and not left to the callers.
    void removeAt(std::size_t index) override { ++edits_; pl_.removeAt(index); services_.rowMoved(); }
    void clear() override                     { ++edits_; pl_.clear(); if (on_clear) on_clear(); }
    std::function<void()> on_clear;           // set by the engine
    // As before, that the current row may shift is not said to the trigger.
    void removeRows(const std::vector<std::size_t>& rows) override {
        ++edits_;
        std::size_t i = 0, k = 0;
        pl_.removeIf([&](const PlaylistEntry&) {
            const bool hit = k < rows.size() && rows[k] == i;
            if (hit) ++k;
            ++i;
            return hit;
        });
    }
    void moveUp(std::size_t index) override   { ++edits_; pl_.moveUp(index);   services_.rowMoved(); }
    void moveDown(std::size_t index) override { ++edits_; pl_.moveDown(index); services_.rowMoved(); }
    void cycleSort() override                 { ++edits_; pl_.cycleSort();     services_.rowMoved(); }
    void setDisplayTitle(std::size_t index, const std::string& title) override { ++edits_; pl_.setDisplayTitle(index, title); }

    bool replacePath(const std::string& path, const std::string& file) override {
        ++edits_;
        const bool done = pl_.replacePath(path, file);
        if (done) audio_.clearNext();         // what was armed may have been the old entry
        return done;
    }

    // Queued: whatever was armed behind the playing track is dropped, so that a
    // crossfade can not pass the queue by and play the wrong track.
    void queueAdd(const PlaylistEntry& e) override { ++edits_; pl_.queueAdd(e); audio_.clearNext(); }
    void queueRemoveAt(int index) override         { ++edits_; pl_.queueRemoveAt(index); }
    void queueClear() override                     { ++edits_; pl_.queueClear(); }
    void queueRemoveRows(const std::vector<std::size_t>& rows) override {
        ++edits_;
        for (std::size_t k = rows.size(); k-- > 0; ) pl_.queueRemoveAt(static_cast<int>(rows[k]));
    }

    // How many changes were asked for so far. For tests, and for a client that
    // wants to know whether anything moved since it last looked.
    std::uint64_t edits() const { return edits_; }

protected:
    const PlaylistManager& playlist() const override { return pl_; }
private:
    PlaylistManager&  pl_;
    PlaybackServices& services_;
    AudioManager&     audio_;
    std::uint64_t     edits_ = 0;
};
