// play_count_test - when a file counts as listened to once more (PlayCount.h).
//
// The rule looked at the row of the playlist only. The first track after the start and
// tracks from the queue were not counted, and a file was counted once more when the row
// changed without it: a disc track or a station after it, a row above it removed.
#include "PlayCount.h"
#include <cstdio>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

int main() {
    PlayCount p;
    auto again = [&](bool file, const char* path, std::uint64_t starts, int row) {
        const bool b = p.begins(file, path, starts, row);
        for (int i = 0; i < 5; ++i) CHECK(!p.begins(file, path, starts, row));   // once, not on every tick
        return b;
    };
    CHECK(!again(false, "", 0, 0));
    CHECK(again(true, "/a", 1, 0));                    // the first one, in the row the program started with
    CHECK(again(true, "/b", 2, 1));                    // the next row
    CHECK(again(true, "/c", 2, 2));                    // without a break: nothing was started anew
    CHECK(again(true, "/q", 3, 2));                    // from the queue: the row stays
    CHECK(again(true, "/d", 4, 3));
    CHECK(!again(true, "/d", 4, 2));                   // a row above was removed
    CHECK(!again(true, "/d", 5, 2));                   // from the beginning again, repeat of one: as before
    CHECK(again(true, "/d", 6, 3));                    // the same file in the next row
    CHECK(!again(true, "/d", 6, 7));                   // moved in the list
    CHECK(!again(false, "/d", 7, 8));                  // a disc: the file stays in currentTrack()
    CHECK(!again(false, "/d", 8, 9));
    CHECK(again(true, "/d", 9, 7));                    // and after the disc it is a new listen
    CHECK(!again(false, "/d", 9, 7));                  // stopped
    CHECK(again(true, "/d", 10, 7));
    CHECK(!again(true, "", 11, 8));                    // nothing known of it
    CHECK(again(true, "/d", 12, 7));
    p.otherList();
    CHECK(again(true, "/d", 13, 7));                   // the same row number in another playlist
    CHECK(!again(false, "/d", 13, 7));                 // the disc plays, then the way back
    p.goesOn("/d", 14, 7);
    CHECK(!again(true, "/d", 14, 7));
    std::printf(g_fail ? "play_count_test: %d FAILURE(S)\n" : "play_count_test: ALL PASS\n", g_fail);
    return g_fail ? 1 : 0;
}
