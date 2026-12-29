#pragma once
// PlaylistStart.h - the playlists at the start and at the end of the program.
//
// At the first start with several playlists, the one that remoct.conf holds becomes the
// first of them. A copy of remoct.conf as it was is made before, once. From then on the
// lists are in files of their own (PlaylistStore.h), and remoct.conf goes on holding the
// first one, for older versions.
#include <algorithm>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include "CdDeck.h"
#include "CdIdentity.h"
#include "Config.h"
#include "Log.h"
#include "Playlists.h"
#include "StringUtils.h"

namespace plstart {

inline std::string folder() {
    return (std::filesystem::path(DigiConfig::configPath()).parent_path() / "playlists").string();
}

// The rows that remoct.conf holds, at the end of `to`, as every version before did it.
inline void readRows(PlaylistManager& to, const DigiConfig& config, CdDeck& deck) {
    for (const std::string& path : config.playlist_paths) {
        if (cdid::isPath(path)) {            // a CD track; its disc may be anywhere
            const auto it = config.cd_notes.find(path);
            const cdid::Note n = it != config.cd_notes.end() ? it->second : cdid::Note{};
            std::string id; int track = 0;
            cdid::parse(path, id, track);
            deck.setNote(path, n);
            to.addCDTrack(path, CdDeck::titleOf(track, n), n.duration_sec);
        } else to.addTrack(path);
    }
}

// Stations get the name they have in [Radio]: "RADIO: <name>", as UIManager::stationLabel
// says it.
inline void nameStations(PlaylistManager& p, const DigiConfig& config) {
    for (std::size_t i = 0; i < p.size(); ++i) {
        if (!isStreamPath(p.at(i).path)) continue;
        const std::string nm = config.radioStationName(p.at(i).path);
        if (nm.empty()) continue;
        const std::string label = "RADIO: " + foldForDisplay(nm);
        if (label != p.at(i).display_title) p.setDisplayTitle(i, label);
    }
}

// What remoct.conf is to hold: the first list.
inline void firstList(const Playlists& lists, const CdDeck& deck, DigiConfig& config) {
    const PlaylistManager& first = lists.rows(lists.idAt(0));
    config.playlist_paths.clear();
    config.cd_notes.clear();
    for (const PlaylistEntry& e : first.entries()) {
        if (isLoadedCDPath(e.path)) continue;                      // a disc loaded the old way
        config.playlist_paths.push_back(e.path);
        if (const cdid::Note* n = deck.note(e.path)) config.cd_notes[e.path] = *n;
    }
    config.playlist_current = first.current() < config.playlist_paths.size() ? first.current() : 0;
}

struct Started {
    int         shown = 0;                   // the list to show
    std::string say;                         // something the listener has to know, or nothing
};

// config.load() comes before. Nothing plays yet.
inline Started open(Playlists& lists, DigiConfig& config, CdDeck& deck, const std::string& dir = folder()) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const std::string conf = DigiConfig::configPath();
    const bool had_conf = fs::exists(conf, ec);
    lists.setNotes([&deck](const std::string& p) { return deck.note(p); });
    deck.setEach([&lists](const std::function<void(PlaylistManager&)>& f) { lists.each(f); });

    Playlists::Opened o = lists.open(dir);
    for (const auto& n : o.notes) deck.setNote(n.first, n.second);
    Started out; out.shown = o.shown;

    if (o.fresh) {
        const std::string before = conf + ".before-playlists";
        if (had_conf && !fs::exists(before, ec)) fs::copy_file(conf, before, ec);
        PlaylistManager& first = lists.rows(lists.idAt(0));
        readRows(first, config, deck);
        if (!config.playlist_paths.empty()) first.selectAt(config.playlist_current);
        nameStations(first, config);
        lists.save();
        if (had_conf) config.save();                               // with the signature
    } else {
        lists.each([&](PlaylistManager& p) { nameStations(p, config); });
        // An older version has run since, or somebody has edited the file. If its list is not
        // one of these, it becomes one more: nothing here is replaced, nothing there is lost.
        if (had_conf && config.playlist_sig != DigiConfig::playlistSignature(config.playlist_paths)) {
            bool here = config.playlist_paths.empty();
            lists.each([&](PlaylistManager& p) {
                std::vector<std::string> paths;
                for (const PlaylistEntry& e : p.entries()) paths.push_back(e.path);
                here = here || paths == config.playlist_paths;
            });
            if (!here) {
                const int id = lists.add("From an older version");
                readRows(lists.rows(id), config, deck);
                lists.rows(id).selectAt(config.playlist_current);
                nameStations(lists.rows(id), config);
                out.say = "The playlist of an older version was added: # shows all playlists";
            }
            lists.save();
            firstList(lists, deck, config);
            config.save();
        }
    }
    if (!o.problems.empty()) out.say = "Some playlists could not be read completely, see the log";
    lists.shown(out.shown);
    return out;
}

} // namespace plstart
