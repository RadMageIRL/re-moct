#pragma once
// CdIdentity.h - which disc a CD track in the playlist belongs to.
//
// A row of the loaded disc is "<drive>:CD Track NN" (StringUtils.h): a place in a
// drive. Whatever disc is in that drive answers to it, so it is good for the disc
// that is loaded now and for nothing that lasts.
//
// A CD track in the PLAYLIST outlives the disc's stay in the drive. Its path is
//
//     cdda:<disc ID>#NN
//
// with the disc ID that MusicBrainz uses: a digest of the table of contents, 28
// characters of A-Z a-z 0-9 . _ -. The drive is found from the ID when the track is
// to be played (CdDeck.h). Another disc has another ID and can not stand in for it.
//
// Track 0 is the hidden track before track 1, as everywhere.
#include <cstddef>
#include <string>

namespace cdid {

inline constexpr const char* kScheme   = "cdda:";
inline constexpr std::size_t kSchemeLen = 5;
inline constexpr std::size_t kIdLen     = 28;

inline bool idChar(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
        || c == '.' || c == '_' || c == '-';
}

inline bool parse(const std::string& p, std::string& id, int& track) {
    // scheme, ID, '#', one or two digits, and nothing after them
    if (p.compare(0, kSchemeLen, kScheme) != 0) return false;
    const std::size_t hash = kSchemeLen + kIdLen;
    if (p.size() < hash + 2 || p.size() > hash + 3 || p[hash] != '#') return false;
    for (std::size_t i = kSchemeLen; i < hash; ++i)
        if (!idChar(p[i])) return false;
    int n = 0;
    for (std::size_t i = hash + 1; i < p.size(); ++i) {
        if (p[i] < '0' || p[i] > '9') return false;
        n = n * 10 + (p[i] - '0');
    }
    id = p.substr(kSchemeLen, kIdLen);
    track = n;
    return true;
}

inline bool isPath(const std::string& p) {
    std::string id; int n = 0;
    return parse(p, id, n);
}

inline std::string make(const std::string& id, int track) {
    return std::string(kScheme) + id + "#" + (track < 10 ? "0" : "") + std::to_string(track);
}

// What is known of a CD track in the playlist. The words are raw (what the release
// says, not what a screen can show), because they are also what a listening history
// gets. `assumed`: the disc of a set was assumed and not determined; such a track is
// shown and never scrobbled, here as on the loaded disc.
struct Note {
    std::string artist, title, album;
    int         duration_sec = 0;
    bool        assumed      = false;
};

} // namespace cdid
