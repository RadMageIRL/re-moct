// input_wait_test: the UI loop waits for a key, a word from another thread, or the end of its time.
#include "InputWait.h"
#include <atomic>
#include <cstdio>
#ifndef _WIN32
#include <fcntl.h>
#endif
static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %d  %s\n", __LINE__, #c); } } while (0)
using Clock = std::chrono::steady_clock;
static double since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }
static void nap(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

int main() {
    constexpr int NONE = -1;
#ifdef _WIN32
    InputWait w; const DWORD me = GetCurrentThreadId(); MSG msg; PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
    auto type = [&](int c) { PostThreadMessageW(me, WM_APP, (WPARAM)c, 0); };
    auto read = [&] { MSG g; return PeekMessageW(&g, nullptr, WM_APP, WM_APP, PM_REMOVE) ? (int)g.wParam : NONE; };
#else
    int p[2]; if (::pipe2(p, O_NONBLOCK | O_CLOEXEC)) return 1;
    InputWait w(p[0]);
    auto type = [&](int c) { const char b = (char)c; CHECK(::write(p[1], &b, 1) == 1); };
    auto read = [&] { char b; return ::read(p[0], &b, 1) == 1 ? (int)b : NONE; };
#endif
    auto t = Clock::now(); CHECK(keyOrWake(w, 80, NONE, read) == NONE); CHECK(since(t) >= 78 && since(t) < 300);     // nobody: the whole time
    type('a'); t = Clock::now(); CHECK(keyOrWake(w, 5000, NONE, read) == 'a'); CHECK(since(t) < 1000);                // a key that is there
    { std::thread k([&] { nap(60); type('b'); }); t = Clock::now(); CHECK(keyOrWake(w, 5000, NONE, read) == 'b'); CHECK(since(t) > 30 && since(t) < 1500); k.join(); }
    { std::thread k([&] { nap(60); w.wake(); }); t = Clock::now(); CHECK(keyOrWake(w, 5000, NONE, read) == NONE); CHECK(since(t) > 30 && since(t) < 1500); k.join(); }
    w.wake(); w.wake(); t = Clock::now(); CHECK(keyOrWake(w, 5000, NONE, read) == NONE); CHECK(since(t) < 1000);      // called before: not lost
    t = Clock::now(); CHECK(keyOrWake(w, 60, NONE, read) == NONE); CHECK(since(t) >= 58);                            // and counted once
    type('c'); w.wake(); CHECK(keyOrWake(w, 5000, NONE, read) == 'c');                                               // a key is not lost beside it
    // Input that is no key and stays there: the loop does not spin.
    keyOrWake(w, 0, NONE, read); keyOrWake(w, 20, NONE, read);          // the word that came with that key
    int looks = 0; type('d'); t = Clock::now(); CHECK(keyOrWake(w, 200, NONE, [&] { ++looks; return NONE; }) == NONE); CHECK(since(t) >= 198 && looks < 400); while (read() != NONE) {}
#ifndef _WIN32
    ::close(p[1]); looks = 0; t = Clock::now(); CHECK(keyOrWake(w, 100, NONE, [&] { ++looks; return NONE; }) == NONE); CHECK(since(t) >= 98 && looks < 200);   // the terminal is gone
#endif
    // A thousand words, none of them missed: each one ends a wait of its own.
    std::atomic<int> said{ 0 }, seen{ 0 }; std::thread k([&] { for (int i = 1; i <= 1000; ++i) { said = i; w.wake(); while (seen < i) std::this_thread::yield(); } });
    t = Clock::now(); while (seen < 1000 && since(t) < 20000) { keyOrWake(w, 5000, NONE, [&] { return NONE; }); seen = said.load(); } seen = 1000; k.join(); CHECK(since(t) < 20000);
    if (g_fail) { std::printf("input_wait_test: %d FAILURE(S)\n", g_fail); return 1; }
    std::printf("input_wait_test: ALL PASS\n"); return 0;
}
