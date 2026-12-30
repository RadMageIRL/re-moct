// Leave.h - the program is asked to end from outside: the X of its window, Ctrl+C, a
// closed terminal, a shutdown. It used to end on the spot, without saving the settings, closing
// a recording or giving a rip the chance to clean up. Now the main loop sees the request
// and ends as with Ctrl+Q.
#pragma once
#include <atomic>
#include <csignal>
#include <initializer_list>

namespace leave {

inline std::atomic<bool>& asked() { static std::atomic<bool> a { false }; return a; }
static_assert(std::atomic<bool>::is_always_lock_free, "set in a signal handler");

// What the window hands to the keyboard queue for its X. No key has this number.
inline constexpr int WINDOW_CLOSED = 0x7ff0;

#ifndef _WIN32
// The first signal asks, a second one ends at once: also when the program hangs.
inline void onSignal(int sig) { std::signal(sig, SIG_DFL); asked().store(true); }
inline void listen() {
    asked();                                   // made here, not in the handler
    for (const int sig : { SIGTERM, SIGHUP, SIGINT }) {
        struct sigaction now {};
        if (sigaction(sig, nullptr, &now) != 0 || now.sa_handler == SIG_IGN) continue;   // nohup
        struct sigaction a {};
        a.sa_handler = onSignal;
        sigemptyset(&a.sa_mask);
        sigaction(sig, &a, nullptr);           // no SA_RESTART: a wait for a key ends
    }
}
#else
inline void listen() {}
#endif

} // namespace leave
