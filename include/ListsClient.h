#pragma once
// ListsClient.h - several playlists, as an interface sees them. They are the engine's
// (Playlists.h); this is the way to them through PlayerPort, the same for an interface in
// the engine's process and for one that is attached to it. It keeps nothing: what it says
// is read, what it does is a change the engine makes. The names are those of Playlists.
#include "PlayerPort.h"

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

class ListsClient {
public:
    explicit ListsClient(PlayerPort& p) : p_(p) {}
    static constexpr std::size_t npos = static_cast<std::size_t>(-1);

    // ── What there is ────────────────────────────────────────────────────────
    bool                  several() const { return p_.severalLists(); }      // false: an older engine, which has one
    std::vector<ListInfo> all() const     { return p_.lists(); }
    std::size_t           count() const   { return all().size(); }
    ListInfo              info(int id) const {
        for (ListInfo& l : all()) if (l.id == id) return std::move(l);
        return {};
    }
    int         idAt(std::size_t place) const { return all().at(place).id; }
    std::size_t placeOf(int id) const {
        const auto v = all();
        for (std::size_t i = 0; i < v.size(); ++i) if (v[i].id == id) return i;
        return npos;
    }
    bool        has(int id) const  { return placeOf(id) != npos; }
    std::string name(int id) const { return info(id).name; }
    int         playing() const    { return p_.playingList(); }              // 0: the list that played was deleted
    int         shownId() const    { return p_.shownList(); }
    int         neighbour(int id, int step) const {
        const auto v = all();
        const int  n = static_cast<int>(v.size());
        for (int i = 0; i < n; ++i) if (v[static_cast<std::size_t>(i)].id == id) return v[static_cast<std::size_t>(((i + step) % n + n) % n)].id;
        return v.front().id;
    }
    std::string freeName() const {
        const auto v = all();
        for (int n = 1;; ++n) {
            const std::string s = "Playlist " + std::to_string(n);
            if (std::none_of(v.begin(), v.end(), [&](const ListInfo& l) { return l.name == s; })) return s;
        }
    }
    // The rows of the list that plays, or of the one this interface shows.
    const PlaylistManager& rows(int id) const { return p_.rows(id); }
    // The rows of all of them, for something rare (PlayerPort::eachList).
    void each(const std::function<void(const PlaylistManager&)>& f) const { p_.eachList(f); }

    // ── Changes ──────────────────────────────────────────────────────────────
    void shown(int id)                              { p_.showList(id); }
    int  add(const std::string& name)               { return p_.edit().newList(name); }
    int  copy(int id, const std::string& name)      { return p_.edit().copyList(id, name); }
    bool rename(int id, const std::string& name)    { return p_.edit().renameList(id, name); }
    bool move(int id, int step)                     { return p_.edit().moveList(id, step); }
    bool remove(int id)                             { return p_.edit().removeList(id); }

private:
    PlayerPort& p_;
};
