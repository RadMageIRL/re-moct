// PlayCount.h - when a new listen of a file begins.
//
// The play counts asked only whether the current row of the playlist had changed. The
// first track after the start and tracks from the queue were never counted, and a row
// that changed without anything being started (a row above it removed, a disc track, a
// station) counted the file before once more. What counts is that a file was started:
// another path than before (also when it followed without a break), or a new start in
// another row, which is the same file standing in the list twice.
#pragma once
#include <cstdint>
#include <string>

class PlayCount {
public:
    // Called on every tick. file: a file is playing or paused, not a disc, a station or
    // an episode; path: its path; starts: AudioManager::playGeneration(); row: the
    // current row of the playlist. True once for each listen.
    bool begins(bool file, const std::string& path, std::uint64_t starts, int row) {
        const bool file_now = file && !path.empty();
        const bool fresh    = file_now && (path != path_ || (starts != starts_ && row != row_));
        path_   = file_now ? path : std::string();
        row_    = row;
        starts_ = starts;
        return fresh;
    }
    // Another playlist takes over: the same row number is another row.
    void otherList() { row_ = -1; }
    // The CD is over and what played before it goes on: no new listen.
    void goesOn(const std::string& path, std::uint64_t starts, int row) { path_ = path; starts_ = starts; row_ = row; }

private:
    std::string   path_;
    std::uint64_t starts_ = 0;
    int           row_    = -1;
};
