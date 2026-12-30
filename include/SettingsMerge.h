#pragma once

// SettingsMerge.h - one settings file, more than one process. Experimental
// (detachable engine, step F2c). Pure: text in, text out.
//
// The program used to be the only writer of its settings file: it read it once
// and wrote it whole. With an engine and the interfaces attached to it, the last
// one to write would undo what the others wrote. So a save is a merge:
//   base    what this process had when it last agreed with the file,
//   mine    what it has now,
//   theirs  what the file holds.
// What I changed (mine differs from base) goes in; what I did not change stays
// as the file has it. By key, and for lists by entry (a favourite, a station, a
// book, a play count), so that two processes that each add a station both keep it.

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <string>
#include <unordered_map>
#include <vector>

namespace settingsmerge {

// The lines of a file, gathered by key, keys in the order of their first line.
struct Doc {
    std::vector<std::string>                                  order;
    std::unordered_map<std::string, std::vector<std::string>> lines;   // key -> whole lines
    const std::vector<std::string>& of(const std::string& k) const {
        static const std::vector<std::string> none;
        const auto it = lines.find(k);
        return it == lines.end() ? none : it->second;
    }
};

inline Doc parse(const std::string& text) {
    Doc d;
    std::size_t i = 0;
    while (i < text.size()) {
        std::size_t e = text.find('\n', i);
        if (e == std::string::npos) e = text.size();
        std::string line = text.substr(i, e - i);
        i = e + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        // A comment is a key of its own: ours are written by the program and come out as it writes them.
        const std::size_t eq = line.find('=');
        const std::string key = line[0] == '#' || eq == std::string::npos ? line : line.substr(0, eq);
        auto& v = d.lines[key];
        if (v.empty()) d.order.push_back(key);
        v.push_back(std::move(line));
    }
    return d;
}

// Keys that may stand more than once.
inline bool isList(const std::string& key) {
    static const char* const lists[] = { "track", "bookmark", "fav", "station", "podcast", "pod_ep", "recent", "book", "stat", "library_root", "cdtrack" };
    return std::any_of(std::begin(lists), std::end(lists), [&](const char* l) { return key == l; });
}

// What names an entry of a list: the address without its title, the file
// without its position or its count. The whole line for the others.
inline std::string entryId(const std::string& key, const std::string& line) {
    if (key == "station" || key == "podcast" || key == "pod_ep" || key == "cdtrack") return line.substr(0, line.find('\t'));
    if (key == "book") return line.substr(0, line.rfind('|'));
    if (key == "stat") {
        const std::size_t a = line.rfind('|');
        if (a == std::string::npos || a == 0) return line;
        return line.substr(0, line.rfind('|', a - 1));
    }
    return line;
}

// What an engine owns: an interface that is attached to one never writes these.
inline bool engineOwned(const std::string& key) {
    if (key == "track" || key == "cdtrack" || key == "stat" || key == "playlist_current" || key == "playlist_sig" || key == "volume" || key == "repeat_mode" || key == "shuffle"
        || key == "eq_enabled") return true;
    return key.size() == 4 && key.compare(0, 3, "eq_") == 0;       // eq_0 to eq_9
}

// Both counted the same file: the plays of both, and the later date.
inline std::string addPlays(const std::string* base, const std::string& mine, const std::string& theirs) {
    auto split = [](const std::string& l, long long& n, long long& t) {
        const std::size_t b = l.rfind('|'), a = b == std::string::npos || b == 0 ? std::string::npos : l.rfind('|', b - 1);
        if (a == std::string::npos) return false;
        n = std::atoll(l.c_str() + a + 1); t = std::atoll(l.c_str() + b + 1);
        return true;
    };
    long long mn = 0, mt = 0, bn = 0, bt = 0, tn = 0, tt = 0;
    if (!split(mine, mn, mt) || !split(theirs, tn, tt)) return mine;
    if (base) split(*base, bn, bt);
    return mine.substr(0, mine.rfind('|', mine.rfind('|') - 1)) + "|" + std::to_string(tn + (mn > bn ? mn - bn : 0)) + "|" + std::to_string(mt > tt ? mt : tt);
}

inline std::vector<std::string> mergeList(const std::string& key, const std::vector<std::string>& base,
                                          const std::vector<std::string>& mine, const std::vector<std::string>& theirs) {
    std::unordered_map<std::string, const std::string*> b, m, t;
    for (const auto& l : base)   b.emplace(entryId(key, l), &l);
    for (const auto& l : mine)   m.emplace(entryId(key, l), &l);
    for (const auto& l : theirs) t.emplace(entryId(key, l), &l);
    std::vector<std::string> out, added;
    for (const auto& l : mine) {
        const std::string id = entryId(key, l);
        const auto ib = b.find(id), it = t.find(id);
        const bool changed = ib == b.end() || *ib->second != l;      // new here, or another value here
        const bool theirs_too = it != t.end() && (ib == b.end() || *ib->second != *it->second);
        if (changed && theirs_too && key == "stat") out.push_back(addPlays(ib == b.end() ? nullptr : ib->second, l, *it->second));
        else if (it != t.end()) out.push_back(changed ? l : *it->second);
        else if (changed)    out.push_back(l);                        // they do not have it (or took it away), and it is mine
        // else: they took it away and I did not touch it
    }
    for (const auto& l : theirs) {
        const std::string id = entryId(key, l);
        if (!m.count(id) && !b.count(id)) added.push_back(l);         // theirs is new. (In base and not in mine: I took it away.)
    }
    // The newest recent track stands first; every other list grows at its end.
    if (key == "recent") out.insert(out.begin(), added.begin(), added.end());
    else                 out.insert(out.end(), added.begin(), added.end());
    return out;
}

inline std::string merge(const std::string& base_text, const std::string& mine_text, const std::string& theirs_text, bool attached_client) {
    const Doc base = parse(base_text), mine = parse(mine_text), theirs = parse(theirs_text);
    std::string out;
    auto put = [&](const std::vector<std::string>& v) { for (const auto& l : v) { out += l; out += '\n'; } };
    auto one = [&](const std::string& k) {
        const auto &b = base.of(k), &m = mine.of(k), &t = theirs.of(k);
        if (attached_client && engineOwned(k)) { put(t); return; }
        if (m == b)              put(t);                              // I did not touch it
        else if (t == b || t == m) put(m);                            // only I did, or both came to the same
        else if (isList(k))      put(mergeList(k, b, m, t));
        else                     put(m);                              // both did: the one who writes now
    };
    for (const auto& k : mine.order) one(k);
    for (const auto& k : theirs.order) if (!mine.lines.count(k)) one(k);
    return out;
}

} // namespace settingsmerge
