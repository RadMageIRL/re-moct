#pragma once

// PlaylistGate.h - every change a client may make to the playlist and the
// queue. Experimental (detachable engine, step F2a).
//
// The engine in this process implements it over the playlist itself
// (PlaylistEdit.h). A client of an engine in another process implements it by
// asking that engine (RemotePlayer.h). The interface knows only this.

#include "PlaylistManager.h"

#include <cstddef>
#include <string>
#include <vector>

class PlaylistGate {
public:
    virtual ~PlaylistGate() = default;

    // ── Rows: adding ─────────────────────────────────────────────────────────
    // Each gives the row of what was added (an existing row when the path is
    // already there). Adding selects nothing and starts nothing.
    virtual std::size_t addTrack(const std::string& path) = 0;
    virtual std::size_t addIndexedTrack(const std::string& path, const std::string& artist,
                                        const std::string& title, int duration_sec) = 0;
    virtual std::size_t addStream(const std::string& url, const std::string& title) = 0;
    virtual std::size_t addCDTrack(const std::string& fake_path, const std::string& title, int duration_sec) = 0;
    virtual std::size_t addCueAlbum(const std::string& container, int* added = nullptr) = 0;
    virtual void        addDirectoryAsync(const std::string& dir_path) = 0;
    // The number of rows added; `missing` counts the entries whose file is gone.
    virtual int         loadPlaylist(const std::string& path, int* missing = nullptr) = 0;

    // ── Rows: removing, moving, renaming ─────────────────────────────────────
    virtual void removeAt(std::size_t index) = 0;
    virtual void clear() = 0;
    // Rows by number, ascending. The current row may shift; that is not said to
    // the play-count trigger.
    virtual void removeRows(const std::vector<std::size_t>& rows) = 0;
    virtual void moveUp(std::size_t index) = 0;
    virtual void moveDown(std::size_t index) = 0;
    virtual void cycleSort() = 0;
    virtual void setDisplayTitle(std::size_t index, const std::string& title) = 0;
    // The first row that has this path gets this file in its place (a CD track that was
    // ripped), in every playlist. False: no such row, or the file is none, or it is in the
    // list already.
    virtual bool replacePath(const std::string& path, const std::string& file) = 0;

    // ── The play queue ───────────────────────────────────────────────────────
    virtual void queueAdd(const PlaylistEntry& e) = 0;
    virtual void queueRemoveAt(int index) = 0;
    virtual void queueClear() = 0;
    virtual void queueRemoveRows(const std::vector<std::size_t>& rows) = 0;

    // Rows of a kind (the tracks of a CD that left its drive). Which rows those
    // are is decided on the side that asks, on the rows it sees.
    template <class Pred> void removeIf(Pred pred) {
        std::vector<std::size_t> rows;
        const auto& e = edited().entries();
        for (std::size_t i = 0; i < e.size(); ++i) if (pred(e[i])) rows.push_back(i);
        removeRows(rows);
    }
    template <class Pred> void queueRemoveIf(Pred pred) {
        std::vector<std::size_t> rows;
        const auto& p = queued();
        for (int i = 0; i < p.queueSize(); ++i) if (pred(p.queueAt(i))) rows.push_back(static_cast<std::size_t>(i));
        queueRemoveRows(rows);
    }

    // ── The playlists themselves (Playlists.h) ───────────────────────────────
    virtual int  newList(const std::string& name) = 0;               // an empty one at the end; its number, 0: it was not made
    virtual int  copyList(int id, const std::string& name) = 0;      // behind the one it is a copy of
    virtual bool renameList(int id, const std::string& name) = 0;
    virtual bool moveList(int id, int step) = 0;
    virtual bool removeList(int id) = 0;                             // the last one stays
    // This file has other words now: in every list that has it.
    virtual void retitle(const std::string& path, const std::string& title) = 0;

protected:
    virtual const PlaylistManager& edited() const = 0;               // the list the changes are for
    virtual const PlaylistManager& queued() const = 0;               // the one that holds the queue
};
