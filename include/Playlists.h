#pragma once
// Playlists.h - several playlists that stay.
//
// One of them is the PLAYING one: the end of a track, next and previous, and the next track
// that is made ready belong to it. Its rows are in the PlaylistManager this class is made
// with, always in that one object, so everything that plays goes on speaking to a list at a
// fixed place and knows nothing of the others (NextArm.h, CdDeck.h, main.cpp). The rows of
// the others wait beside it. To make another one the playing one exchanges the rows.
//
// Which list is SHOWN is the business of whoever shows it: a number is kept here only to
// come back to it at the next start. Going through the lists touches neither the sound nor
// the playing list.
//
// The queue, repeat and shuffle are one for all lists; they are those of the fixed object.
//
// Every change is written to disk within a second (PlaylistStore.h). open() reads what is
// there; without it the lists live in memory only.
//
// One thread only, the one that owns the playlist. Files are written on another.
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "PlaylistManager.h"
#include "PlaylistStore.h"

class Playlists {
public:
    explicit Playlists(PlaylistManager& playing);
    ~Playlists();
    Playlists(const Playlists&) = delete;
    Playlists& operator=(const Playlists&) = delete;

    // ── What there is. A list has a number that never changes ────────────────────
    std::size_t        count() const { return slots_.size(); }
    int                idAt(std::size_t place) const { return slots_.at(place).id; }
    std::size_t        placeOf(int id) const;                 // npos: there is none
    bool               has(int id) const { return placeOf(id) != npos; }
    const std::string& name(int id) const;
    PlaylistManager&       rows(int id);                      // of the first list, if there is none with this number
    const PlaylistManager& rows(int id) const { return const_cast<Playlists*>(this)->rows(id); }
    int                playing() const { return playing_; }   // 0: the list that played was deleted
    // The list `step` places on, round and round.
    int                neighbour(int id, int step) const;
    static constexpr std::size_t npos = (std::size_t)-1;

    // ── Changes ──────────────────────────────────────────────────────────────────
    int  add(const std::string& name);                        // an empty one at the end; its number
    int  copy(int id, const std::string& name);               // behind the one it is a copy of; 0: there is no such list
    bool rename(int id, const std::string& name);
    bool move(int id, int step);
    // The last one stays. If it is the playing one, its rows go and nothing takes their
    // place: what sounds plays to its end, and then there is no next.
    bool remove(int id);
    bool play(int id);                                        // makes it the playing one; nothing starts by that
    int  shownId() const { return shown_; }
    void shown(int id);                                       // it is on screen: kept for the next start, and its tags are read again once
    std::string freeName() const;                             // "Playlist 3"
    // Counts every change of the lists themselves: number, order, names, which one plays.
    std::uint64_t revision() const { return rev_; }
    void each(const std::function<void(PlaylistManager&)>& f);

    // ── Kept on disk ─────────────────────────────────────────────────────────────
    using NoteFn = std::function<const cdid::Note*(const std::string& path)>;
    void setNotes(NoteFn f) { notes_ = std::move(f); }        // the words of the CD tracks (CdDeck::note)
    // Read them. False: there is nothing yet, the one empty list is the first of its kind.
    struct Opened {
        bool                     fresh = true;
        int                      shown = 0;                   // the one that was on screen, or the first
        std::vector<std::pair<std::string, cdid::Note>> notes;
        std::vector<std::string> problems;
    };
    Opened open(const std::string& dir);
    // Once in every turn of the loop: takes in what was read in the background and hands
    // over what has changed. True: rows have changed by themselves.
    bool tick();
    void save();                                              // everything, now; waits until it is on disk
    std::string takeError();                                  // once for each time that saving begins to fail
    // Another player had changed the same list: the name under which its version was kept.
    // It is among the lists from the next start on.
    std::string takeKept();

private:
    struct Slot {
        int         id = 0;
        std::string name;
        std::unique_ptr<PlaylistManager> parked;              // none: the playing one
        bool          named  = true;                          // name or list new since the last write
        bool          read   = false;                         // the tags were read in this session
        std::uint64_t saved  = 0;                             // rowsRevision() when it was last written
        std::chrono::steady_clock::time_point at {};          // when that was
    };
    Slot*       slot(int id);
    void        syncModes();
    void        write(bool all);
    std::string textOf(const Slot& s);
    std::string textOfIndex();

    PlaylistManager&  pl_;
    std::vector<Slot> slots_;
    int               playing_ = 1, shown_ = 1, last_id_ = 1;
    std::uint64_t     rev_ = 0;
    std::string       dir_, index_;                           // the index as it was last written
    std::chrono::steady_clock::time_point index_at_ {}, retry_at_ {};
    NoteFn            notes_;
    std::unique_ptr<plstore::Writer> writer_;
    std::set<std::string> undropped_;                         // files of deleted lists that could not be removed
    bool              failing_ = false;
    std::string       error_;
};
