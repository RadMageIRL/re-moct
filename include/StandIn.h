#pragma once

// ─── One thread that does another one's work while that one is held up ────────
// The UI loop does everything: keys, drawing, what plays next, what is counted.
// On Linux a write to the terminal can wait for as long as nobody reads it - a
// remote session that hangs, a multiplexer whose reader has gone quiet - and
// then the next track did not start and plays were counted late or never.
//
// Asking first whether the terminal can be written (poll) is not enough: it says
// yes while ONE byte is free, and the frame that does not fit waits all the same.
//
// So the owner says when it may be held up (away) and when it is back. Only when
// it has been away for longer than `patience` does the thread here run `work`,
// again and again, until the owner is back. The two NEVER run at the same time:
// away() promises that the owner touches nothing that `work` uses, and back()
// returns only when `work` is not running. That is why `work` may use the
// owner's data without locks of its own.
//
// `work` must not draw and must not read keys: that is what the owner is doing.

#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

#ifndef _WIN32
#  include <csignal>
#endif

class StandIn {
public:
    using ms = std::chrono::milliseconds;

    StandIn(std::function<void()> work, ms patience, ms every)
        : work_(std::move(work)), patience_(patience), every_(every) {
#ifndef _WIN32
        // Signals stay with the threads that had them: a terminal's change of
        // size has to interrupt the read in the UI thread, not a sleep in here.
        sigset_t all, before;
        sigfillset(&all);
        for (int fault : { SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT }) sigdelset(&all, fault);
        pthread_sigmask(SIG_SETMASK, &all, &before);
#endif
        thread_ = std::thread([this] { run(); });
#ifndef _WIN32
        pthread_sigmask(SIG_SETMASK, &before, nullptr);
#endif
    }
    ~StandIn() {
        { std::lock_guard<std::mutex> lk(mtx_); stop_ = true; }
        cv_.notify_all();
        thread_.join();
    }
    StandIn(const StandIn&) = delete;
    StandIn& operator=(const StandIn&) = delete;

    void away() {
        std::lock_guard<std::mutex> lk(mtx_);
        away_ = true; since_ = std::chrono::steady_clock::now();
    }
    void back() {
        std::lock_guard<std::mutex> lk(mtx_);      // waits while `work` runs
        away_ = false;
    }

    // For the owner's own scope. A null stand-in means: nobody stands in.
    class Away {
    public:
        explicit Away(StandIn* s) : s_(s) { if (s_) s_->away(); }
        ~Away() { if (s_) s_->back(); }
        Away(const Away&) = delete;
        Away& operator=(const Away&) = delete;
    private:
        StandIn* s_;
    };

private:
    void run() {
        std::unique_lock<std::mutex> lk(mtx_);
        while (!stop_) {
            cv_.wait_for(lk, every_);
            if (!stop_ && away_ && std::chrono::steady_clock::now() - since_ >= patience_)
                work_();                             // under the lock, on purpose
        }
    }

    std::function<void()>   work_;
    const ms                patience_, every_;
    std::mutex              mtx_;
    std::condition_variable cv_;
    bool                    away_ = false, stop_ = false;
    std::chrono::steady_clock::time_point since_{};
    std::thread             thread_;
};
