// ConfMerge.h - remoct.conf written by more than one player.
//
// Each player holds the settings as it read them at its start and used to write all of
// them back, so the last one to save undid what the others had saved. Now each record is
// decided by itself: what this player changed is written, everything else stays as the
// file has it. The tracks of the playlist are one record: two lists are never mixed.
//
// Text in, text out: no files and no program state, so the rule can be tested alone.
#pragma once
#include <cctype>
#include <cstddef>
#include <cstdlib>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace confmerge {

using Reveal = std::function<std::string(const std::string& key, const std::string& value)>;

struct Doc {
    std::vector<std::string>           order;    // record names, in the order of the file
    std::map<std::string, std::string> line;     // record name -> its line as written
    std::vector<std::string>           tracks;   // the playlist, whole lines
};

// Keys that stand in the file once for each entry, and the character that ends the
// entry's name (0: the whole value is the name).
inline bool repeated(const std::string& key, char& end) {
    static const std::map<std::string, char> k = {
        {"bookmark", 0}, {"fav", 0}, {"recent", 0}, {"library_root", 0},
        {"cdtrack", '\t'}, {"station", '\t'}, {"podcast", '\t'}, {"pod_ep", '\t'}, {"book", '|'}, {"stat", '|'} };
    const auto it = k.find(key);
    if (it == k.end()) return false;
    end = it->second;
    return true;
}

inline Doc parse(const std::string& text) {
    Doc d;
    for (std::size_t at = 0; at < text.size(); ) {
        std::size_t nl = text.find('\n', at);
        if (nl == std::string::npos) nl = text.size();
        std::string l = text.substr(at, nl - at);
        at = nl + 1;
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (l.empty()) continue;
        const std::size_t eq = l.find('=');
        std::string name = l;
        if (l[0] != '#' && eq != std::string::npos) {
            const std::string key = l.substr(0, eq);
            if (key == "track") { d.tracks.push_back(l); continue; }
            char end = 0;
            if (repeated(key, end)) {
                // The last separator for paths (a path may hold '|'), the first for tabs.
                std::size_t cut = std::string::npos;
                if (end == '\t') cut = l.find('\t', eq);
                else if (end == '|') {
                    cut = l.rfind('|');
                    if (key == "stat" && cut != std::string::npos && cut > eq) cut = l.rfind('|', cut - 1);
                }
                name = cut == std::string::npos || cut <= eq ? l : l.substr(0, cut);
            } else name = key;
        }
        if (d.line.emplace(name, l).second) d.order.push_back(name);
        else d.line[name] = l;                     // as in reading: the last one counts
    }
    return d;
}

struct Result {
    std::string              text;
    std::vector<std::string> kept;                 // tracks another player saved, displaced by ours
};

class Merger {
public:
    // After reading the file: its text, and the same settings as this player writes them.
    void begin(const std::string& disk, const std::string& mine) {
        disk0_ = parse(disk); mine0_ = parse(mine); foreign_.clear(); foreign_list_ = false; begun_ = true;
    }
    bool begun() const { return begun_; }
    // What this player holds is what it read, whatever its form: changes count from here.
    void settle(const std::string& mine) { if (begun_) mine0_ = parse(mine); }

    // What to write now. Nothing is remembered before wrote() says that it is in the file.
    Result merge(const std::string& disk_text, const std::string& mine_text, const Reveal& reveal) {
        const Doc disk = parse(disk_text), mine = parse(mine_text);
        next_foreign_.clear();
        Result r;
        const std::string* const none = nullptr;
        auto get = [&](const Doc& d, const std::string& n) { const auto it = d.line.find(n); return it == d.line.end() ? none : &it->second; };
        // An encrypted value reads differently each time it is written.
        auto same = [&](const std::string* a, const std::string* b) {
            if (!a || !b) return a == b;
            if (*a == *b) return true;
            const std::size_t ea = a->find('='), eb = b->find('=');
            if (!reveal || ea == std::string::npos || eb == std::string::npos || a->compare(0, ea, *b, 0, eb) != 0) return false;
            const std::string key = a->substr(0, ea);
            return reveal(key, a->substr(ea + 1)) == reveal(key, b->substr(eb + 1));
        };
        // The list first: the row that plays belongs to it.
        const bool list_mine   = mine.tracks != mine0_.tracks;
        const bool list_theirs = foreign_list_ || disk.tracks != disk0_.tracks;
        const bool take_theirs = list_theirs && !list_mine && disk.tracks != mine.tracks;
        next_foreign_list_     = take_theirs;
        if (list_theirs && list_mine && disk.tracks != mine.tracks) r.kept = disk.tracks;

        auto choose = [&](const std::string& n) -> std::string {
            const std::string *m = get(mine, n), *m0 = get(mine0_, n), *d = get(disk, n), *d0 = get(disk0_, n);
            const bool other = foreign_.count(n) || !same(d, d0);
            if (n == "playlist_sig" || n.rfind("cdtrack=", 0) == 0) {      // what is said about the tracks
                const std::string* l = take_theirs ? d : m;
                return l ? *l : std::string();
            }
            if (n == "playlist_current") {
                if (take_theirs && d) return *d;
                if (list_mine) return m ? *m : std::string();
            }
            if (!same(m, m0)) {
                if (other && m && d && n.rfind("stat=", 0) == 0) { next_foreign_.insert(n); return addPlays(*m, m0, *d); }
                return m ? *m : std::string();
            }
            if (other && (d || mayGo(n))) { next_foreign_.insert(n); return d ? *d : std::string(); }
            return m ? *m : std::string();
        };
        for (const auto& n : mine.order) if (const std::string l = choose(n); !l.empty()) r.text += l + "\n";
        for (const auto& n : disk.order)
            if (!mine.line.count(n)) if (const std::string l = choose(n); !l.empty()) r.text += l + "\n";
        for (const auto& t : take_theirs ? disk.tracks : mine.tracks) r.text += t + "\n";
        next_mine_ = mine;
        return r;
    }
    void wrote(const std::string& text) {
        disk0_ = parse(text); mine0_ = next_mine_; foreign_ = next_foreign_; foreign_list_ = next_foreign_list_;
    }

private:
    // Not in the file any more: an entry was removed, or somebody signed out. Any other
    // setting is only missing because an older version does not know it.
    static bool mayGo(const std::string& n) {
        return n.find('=') != std::string::npos || n.rfind("lastfm-", 0) == 0 || n.rfind("lb-", 0) == 0 || n.rfind("podcastindex-", 0) == 0;
    }

    // Both counted the same file: the plays of both, and the later date.
    static std::string addPlays(const std::string& m, const std::string* m0, const std::string& d) {
        auto split = [](const std::string& l, long long& n, long long& t) {
            const std::size_t b = l.rfind('|'), a = b == std::string::npos || b == 0 ? std::string::npos : l.rfind('|', b - 1);
            if (a == std::string::npos) return false;
            n = std::atoll(l.c_str() + a + 1); t = std::atoll(l.c_str() + b + 1);
            return true;
        };
        long long mn = 0, mt = 0, bn = 0, bt = 0, dn = 0, dt = 0;
        if (!split(m, mn, mt) || !split(d, dn, dt)) return m;
        if (m0) split(*m0, bn, bt);
        const std::size_t cut = m.rfind('|', m.rfind('|') - 1);
        return m.substr(0, cut) + "|" + std::to_string(dn + (mn > bn ? mn - bn : 0)) + "|" + std::to_string(mt > dt ? mt : dt);
    }

    Doc disk0_, mine0_, next_mine_;
    std::set<std::string> foreign_, next_foreign_;       // records the file has from another player
    bool foreign_list_ = false, next_foreign_list_ = false, begun_ = false;
};

} // namespace confmerge
