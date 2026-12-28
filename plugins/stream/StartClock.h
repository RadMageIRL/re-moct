// StartClock.h: where the time between choosing a station and hearing it goes.
//
// One line in the log for every start:
//   start: buffered after 812 ms: name 11, connect 41, TLS 88, answer 47, format 3, first frame 4, buffer 618 (ICY, 1 redirect)
// The steps of the network are lengths, added up over all redirects. For HLS each request is
// one length: list (every playlist asked for) and segment. A reconnect is no start.
// Written by the thread that opens, then by the producer, which starts after it. No lock.
#pragma once
#include <chrono>
#include <cstdio>
#include <string>

class StartClock {
public:
    using Clock = std::chrono::steady_clock;
    enum Step { Name, Connect, Tls, Answer, List, Segment, STEPS };

    void begin() { *this = StartClock(); t0_ = Clock::now(); on_ = true; }
    void add(Step s, double ms) { if (on_ && ms > 0) len_[s] += ms; }
    void mark() { at_ = Clock::now(); }                                // a step begins ...
    void since(Step s) { const auto n = Clock::now(); add(s, std::chrono::duration<double, std::milli>(n - at_).count()); at_ = n; }   // ... and ends
    void redirect() { if (on_) ++redirects_; }
    void formatKnown() { if (on_ && format_ < 0) format_ = now(); }
    void firstFrame() { if (on_ && first_ < 0) first_ = now(); }
    // Enough audio to begin. The line, once; empty at every later call.
    std::string buffered(const char* kind) {
        if (!on_) return {};
        on_ = false;
        const double all = now();
        static const char* const names[STEPS] = {"name", "connect", "TLS", "answer", "playlists", "segments"};
        char b[64]; std::snprintf(b, sizeof b, "start: buffered after %.0f ms:", all);
        std::string s = b;
        for (int i = 0; i < STEPS; ++i) if (len_[i] >= 0.5) { std::snprintf(b, sizeof b, " %s %.0f,", names[i], len_[i]); s += b; }
        std::snprintf(b, sizeof b, " format known at %.0f, first frame at %.0f", format_, first_); s += b;
        s += std::string(" (") + kind;
        if (redirects_) s += ", " + std::to_string(redirects_) + (redirects_ == 1 ? " redirect" : " redirects");
        return s + ")";
    }
    double now() const { return std::chrono::duration<double, std::milli>(Clock::now() - t0_).count(); }

private:
    Clock::time_point t0_{}, at_{};
    bool   on_ = false;
    double len_[STEPS] = {};
    double format_ = -1, first_ = -1;
    int    redirects_ = 0;
};
