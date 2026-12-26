#pragma once

// ArtFetch.h - where a cover comes from: a file's own picture, a podcast's
// address, a station's song. Experimental (detachable engine, step F4). The
// functions were the interface's (UIManager.cpp) and are moved here unchanged,
// so that the engine can find a cover with no interface there. Drawing one is
// not here: that is CoverArtRender.h, and the interface's.
//
// Each blocks (file or network) and gives an empty result for "none".

#include <cstdint>
#include <string>
#include <vector>

namespace artfetch {

using Bytes = std::vector<std::uint8_t>;

// The front cover in a file's tags, or the first picture. A cue track has the
// cover of the audio file it lies in. Local, no network.
Bytes embeddedCover(const std::string& path);

// A podcast's cover. The show's own (`is_feed`) is kept at `disk` and read from
// there first; an episode's picture is fetched each time.
Bytes episodeCover(const std::string& url, bool is_feed, const std::string& disk);

// The cover of the song a station plays: the station's own address, or a lookup
// by artist and title when it gives none.
Bytes stationCover(const std::string& artist, const std::string& title, const std::string& station_art);

// The logo that ships beside the program, for "no cover". Empty when it is not there.
Bytes logo();

} // namespace artfetch
