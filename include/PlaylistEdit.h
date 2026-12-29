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
#include "LibraryIndex.h"       // foldPathKey
#include "PlaybackServices.h"
#include "PlaylistGate.h"
#include "PlaylistManager.h"
#include "Playlists.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>

class PlaylistEdit final : public PlaylistGate {
public:
    PlaylistEdit(PlaylistManager& playing, Playlists& lists, PlaybackServices& services, AudioManager& audio)
        : queue_(playing), lists_(lists), services_(services), audio_(audio) {}

    // Which playlist the changes below are for, by its number. 0, or one that is not there
    // any more: the one that plays, and if that was deleted, the one on screen.
    static int which(const Playlists& lists, int list) { return lists.has(list) ? list : lists.playing() != 0 ? lists.playing() : lists.shownId(); }
    PlaylistEdit& on(int list) { list_ = which(lists_, list); return *this; }

    // What each of these does for a client is said in PlaylistGate.h.
    std::size_t addTrack(const std::string& path) override                      { ++edits_; return pl().addTrack(path); }
    std::size_t addIndexedTrack(const std::string& path, const std::string& artist,
                                const std::string& title, int duration_sec) override { ++edits_; return pl().addIndexedTrack(path, artist, title, duration_sec); }
    std::size_t addStream(const std::string& url, const std::string& title) override { ++edits_; return pl().addStream(url, title); }
    std::size_t addCDTrack(const std::string& fake_path, const std::string& title,
                           int duration_sec) override                           { ++edits_; return pl().addCDTrack(fake_path, title, duration_sec); }
    std::size_t addCueAlbum(const std::string& container, int* added = nullptr) override { ++edits_; return pl().addCueAlbum(container, added); }
    void        addDirectoryAsync(const std::string& dir_path) override         { ++edits_; pl().addDirectoryAsync(dir_path); }
    void        addDirectory(const std::string& dir_path)                       { ++edits_; pl().addDirectory(dir_path); }
    int         loadPlaylist(const std::string& path, int* missing = nullptr) override {
        ++edits_;
        const int n = pl().loadPlaylist(path);
        if (missing) *missing = pl().lastLoadMissing();
        return n;
    }

    // Whoever moves the current row for a reason that is no start says so to the
    // play-count trigger; that is done here and not left to the callers. It looks at the
    // list that plays only.
    void removeAt(std::size_t index) override { ++edits_; pl().removeAt(index); moved(); }
    void clear() override                     { ++edits_; pl().clear(); if (plays() && on_clear) on_clear(); }
    std::function<void()> on_clear;           // set by the engine: the list that plays was emptied
    // As before, that the current row may shift is not said to the trigger.
    void removeRows(const std::vector<std::size_t>& rows) override {
        ++edits_;
        std::size_t i = 0, k = 0;
        pl().removeIf([&](const PlaylistEntry&) {
            const bool hit = k < rows.size() && rows[k] == i;
            if (hit) ++k;
            ++i;
            return hit;
        });
    }
    void moveUp(std::size_t index) override   { ++edits_; pl().moveUp(index);   moved(); }
    void moveDown(std::size_t index) override { ++edits_; pl().moveDown(index); moved(); }
    void cycleSort() override                 { ++edits_; pl().cycleSort();     moved(); }
    void setDisplayTitle(std::size_t index, const std::string& title) override { ++edits_; pl().setDisplayTitle(index, title); }

    bool replacePath(const std::string& path, const std::string& file) override {
        ++edits_;
        bool done = false;
        lists_.each([&](PlaylistManager& l) { done = l.replacePath(path, file) || done; });
        if (done) audio_.clearNext();         // what was armed may have been the old entry
        return done;
    }
    void retitle(const std::string& path, const std::string& title) override {
        ++edits_;
        const std::string key = libidx::detail::foldPathKey(path);
        lists_.each([&](PlaylistManager& l) {
            for (std::size_t i = 0; i < l.size(); ++i)
                if (libidx::detail::foldPathKey(l.at(i).path) == key) { l.setDisplayTitle(i, title); break; }
        });
    }

    // Queued: whatever was armed behind the playing track is dropped, so that a
    // crossfade can not pass the queue by and play the wrong track.
    void queueAdd(const PlaylistEntry& e) override { ++edits_; queue_.queueAdd(e); audio_.clearNext(); }
    void queueRemoveAt(int index) override         { ++edits_; queue_.queueRemoveAt(index); }
    void queueClear() override                     { ++edits_; queue_.queueClear(); }
    void queueRemoveRows(const std::vector<std::size_t>& rows) override {
        ++edits_;
        for (std::size_t k = rows.size(); k-- > 0; ) queue_.queueRemoveAt(static_cast<int>(rows[k]));
    }

    int  newList(const std::string& name) override            { ++edits_; return lists_.add(name); }
    int  copyList(int id, const std::string& name) override   { ++edits_; return lists_.copy(id, name); }
    bool renameList(int id, const std::string& name) override { ++edits_; return lists_.rename(id, name); }
    bool moveList(int id, int step) override                  { ++edits_; return lists_.move(id, step); }
    // The one that plays: its track plays to its end, and then there is no next.
    bool removeList(int id) override {
        ++edits_;
        const bool played = id == lists_.playing();
        if (!lists_.remove(id)) return false;
        if (played) { audio_.clearNext(); services_.rowMoved(); }
        return true;
    }

    // How many changes were asked for so far. For tests, and for a client that
    // wants to know whether anything moved since it last looked.
    std::uint64_t edits() const { return edits_; }

protected:
    const PlaylistManager& edited() const override { return std::as_const(lists_).rows(which(lists_, list_)); }
    const PlaylistManager& queued() const override { return queue_; }
private:
    PlaylistManager& pl()    { return lists_.rows(which(lists_, list_)); }
    bool             plays() { return which(lists_, list_) == lists_.playing(); }
    void             moved() { if (plays()) services_.rowMoved(); }
    PlaylistManager&  queue_;                 // the object that plays: it holds the queue
    Playlists&        lists_;
    PlaybackServices& services_;
    AudioManager&     audio_;
    int               list_  = 0;
    std::uint64_t     edits_ = 0;
};
