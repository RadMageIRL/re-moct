#pragma once

// ─── Waiting for a key, or for a word from another thread ─────────────────────
// The UI loop used to wait up to 80 ms in getch(). Whatever another thread had finished,
// a radio station that was connected above all, lay there until that time was over. On
// Windows PDCurses looks for keys only every 50 ms, so a key could lie that long as well.
//
// Here the loop waits for three things at once: input, wake(), and the end of its time. The
// caller reads keys with a getch() that does not wait, before and after.
//
// wake() makes a system call. It is for worker threads, never for the audio callback.

#include <chrono>
#include <thread>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#else
#  include <cerrno>
#  include <cstdint>
#  include <poll.h>
#  include <sys/eventfd.h>
#  include <unistd.h>
#endif

class InputWait {
public:
    enum class Why { Input, Woken, Time };

#ifdef _WIN32
    InputWait() : event_(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {}
    ~InputWait() { if (event_) CloseHandle(event_); }
    void wake() { if (event_) SetEvent(event_); }
    // Input: a message for this thread. Not every one is a key.
    Why wait(int ms) {
        const DWORD n = event_ ? 1 : 0;
        const DWORD r = MsgWaitForMultipleObjectsEx(n, &event_, (DWORD)(ms < 0 ? 0 : ms), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (n && r == WAIT_OBJECT_0) return Why::Woken;
        if (r == WAIT_OBJECT_0 + n)  return Why::Input;
        if (r == WAIT_FAILED) Sleep((DWORD)(ms < 0 ? 0 : ms));     // never a loop without a pause
        return Why::Time;
    }
#else
    explicit InputWait(int input = STDIN_FILENO) : input_(input), event_(::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)) {}
    ~InputWait() { if (event_ >= 0) ::close(event_); }
    void wake() { const uint64_t one = 1; if (event_ >= 0) { [[maybe_unused]] const ssize_t n = ::write(event_, &one, sizeof one); } }
    // Input: also a signal (a new terminal size), and a terminal that is gone.
    Why wait(int ms) {
        pollfd p[2] = { { input_, POLLIN, 0 }, { event_, POLLIN, 0 } };      // a negative number is left out
        const int r = ::poll(p, 2, ms < 0 ? 0 : ms);
        if (r < 0) return errno == EINTR ? Why::Input : Why::Time;
        if (r > 0 && !(p[0].revents & POLLIN) && !p[1].revents) {            // hung up: nothing to read, and poll() returns at once
            p[0].fd = -1;
            if (::poll(p, 2, ms < 0 ? 0 : ms) <= 0) return Why::Time;
        }
        if (p[1].revents & POLLIN) {
            uint64_t v; [[maybe_unused]] const ssize_t n = ::read(event_, &v, sizeof v);
            return Why::Woken;
        }
        return r > 0 ? Why::Input : Why::Time;
    }
#endif
    InputWait(const InputWait&) = delete;
    InputWait& operator=(const InputWait&) = delete;

private:
#ifdef _WIN32
    HANDLE event_ = nullptr;
#else
    int input_ = -1, event_ = -1;
#endif
};

// One turn of the UI loop: a key as soon as there is one, or `none` when `ms` are over or
// another thread has called wake(). `read` looks for a key without waiting.
template <class Read>
int keyOrWake(InputWait& w, int ms, int none, Read read) {
    using Clock = std::chrono::steady_clock;
    const auto end = Clock::now() + std::chrono::milliseconds(ms);
    for (;;) {
        if (const int ch = read(); ch != none) return ch;
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(end - Clock::now()).count();
        if (left <= 0) return none;
        const auto t0 = Clock::now();
        switch (w.wait((int)left)) {
        case InputWait::Why::Woken: return read();
        case InputWait::Why::Time:  return read();
        case InputWait::Why::Input:
            // Input without a key: half a sequence, a mouse move. If it stays, do not spin.
            if (const int ch = read(); ch != none) return ch;
            if (Clock::now() - t0 < std::chrono::milliseconds(1)) std::this_thread::sleep_for(std::chrono::milliseconds(2));
            break;
        }
    }
}
