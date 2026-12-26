// stand_in_test - StandIn: the work is done while the owner is held up, not
// before, not after, and never at the same time as the owner's own.
#include "StandIn.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

static int g_fail = 0;
#define CHECK(cond) do { \
    if (!(cond)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

using ms = std::chrono::milliseconds;
static void nap(int n) { std::this_thread::sleep_for(ms(n)); }

int main() {
    // `shared` is plain on purpose: with a thread sanitizer this is the proof
    // that owner and stand-in are ordered.
    long shared = 0; std::atomic<bool> working{false}; std::atomic<int> runs{0};
    {
        StandIn s([&] { working = true; ++shared; ++runs; nap(5); working = false; }, ms(200), ms(20));

        nap(400);                      CHECK(runs == 0);      // the owner is there
        for (int i = 0; i < 40; ++i) { StandIn::Away a(&s); nap(10); }
        CHECK(runs == 0);                                     // short waits, one after the other
        { StandIn::Away a(&s); nap(900); }
        CHECK(!working);                                      // back() has waited for it
        const int first = runs;        CHECK(first >= 5);
        shared += 1000;
        nap(400);                      CHECK(runs == first);  // and it has stopped
        { StandIn::Away a(&s); nap(500); }
        CHECK(runs > first);                                  // a second time as well
        CHECK(shared == 1000 + runs);

        // The owner comes back in the middle of the work, many times.
        for (int i = 0; i < 20; ++i) {
            { StandIn::Away a(&s); nap(205 + i); }
            CHECK(!working); ++shared;
        }
        CHECK(shared == 1020 + runs);
        s.away();                                             // ended while away: no hang
        nap(250);
    }
    { StandIn::Away none(nullptr); }                          // Windows: nobody stands in
    if (g_fail == 0) { std::printf("stand_in_test: ALL PASS\n"); return 0; }
    std::printf("stand_in_test: %d FAILURE(S)\n", g_fail);
    return 1;
}
