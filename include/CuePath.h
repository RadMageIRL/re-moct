#pragma once

// CuePath.h - the path of a CUE virtual track.
//
// A virtual track is a bounded region of a physical audio file, named by a cue
// sheet. Everything in RE-MOCT that handles a track identifies it by its path
// string (playlist rows, the play queue, the armed next track, recents,
// favourites, the saved session), so a virtual track gets a path of its own:
//
//     <container>#cue=NN
//
// <container> is the absolute path of the cue sheet, or of an audio file that
// carries an embedded sheet. NN is the track number as the sheet gives it, at
// least two digits; 00 is hidden audio before track 1.
//
// The marker is anchored at the END of the string, the suffix is digits only,
// and the container must itself end in ".cue" or a supported audio extension.
// A real file can not collide with this: "x.flac#cue=03" has the extension
// ".flac#cue=03", which is not a supported one, so it is never listed or added.
// The same fact makes every extension gate in the program refuse a virtual
// path unless it asks for the container or the source on purpose.
//
// This header only takes the string apart. What the track IS (file, region,
// titles) comes from cue::resolve in CueResolve.h, the one place that reads a
// sheet. Never strip the suffix by hand to get "the file": the container of an
// external sheet is the .cue, not the audio.

#include "AudioExts.h"

#include <cstddef>
#include <string>

namespace cue {

inline constexpr const char kPathMarker[] = "#cue=";
inline constexpr std::size_t kPathMarkerLen = 5;
inline constexpr int kMaxTrackNumber = 999;

inline bool isSheetFile(const std::string& path) {
    return audioext::extensionOf(path) == ".cue";
}

// Splits a virtual path. Returns false, and leaves the outputs alone, for
// anything that is not one.
inline bool splitPath(const std::string& p, std::string& container, int& track) {
    const std::size_t m = p.rfind(kPathMarker);
    if (m == std::string::npos || m == 0) return false;
    const std::size_t d = m + kPathMarkerLen;
    if (d >= p.size() || p.size() - d > 3) return false;      // 1 to 3 digits
    int n = 0;
    for (std::size_t i = d; i < p.size(); ++i) {
        if (p[i] < '0' || p[i] > '9') return false;
        n = n * 10 + (p[i] - '0');
    }
    const std::string c = p.substr(0, m);
    if (!isSheetFile(c) && !audioext::isSupportedAudio(c)) return false;
    container = c;
    track     = n;
    return true;
}

inline bool isCuePath(const std::string& p) {
    std::string c; int n = 0;
    return splitPath(p, c, n);
}

// The container of a virtual path, or "" when p is not one.
inline std::string containerOf(const std::string& p) {
    std::string c; int n = 0;
    return splitPath(p, c, n) ? c : std::string();
}

// The track number of a virtual path, or -1.
inline int trackOf(const std::string& p) {
    std::string c; int n = 0;
    return splitPath(p, c, n) ? n : -1;
}

inline std::string makePath(const std::string& container, int track) {
    if (track < 0) track = 0;
    if (track > kMaxTrackNumber) track = kMaxTrackNumber;
    std::string s = container;
    s += kPathMarker;
    if (track < 10) s += '0';
    s += std::to_string(track);
    return s;
}

} // namespace cue
