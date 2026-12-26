#pragma once

// EngineLink.h - a client's connection to a running engine: connect, greet,
// say something, read what comes back. Experimental (detachable engine).
// Shared by the command line (EngineCli.cpp) and the attached view
// (AttachView.cpp). Header-only.

#include "EngineWire.h"
#include "core/ILocalEndpoint.h"

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace enginelink {

struct Link {
    std::unique_ptr<core::ILocalConn> conn;
    enginewire::FrameReader           frames;
    std::vector<std::string>          ready;       // read from the wire, not looked at yet
    std::vector<std::string>          set_aside;   // looked at while waiting for something else; still to be handled
    std::uint64_t                     next_id = 0;
    bool                              ended = false;   // the engine closed, or broke the format

    bool send(const std::string& text) {
        const std::string f = enginewire::frame(text);
        if (!conn || f.empty() || !conn->send(f.data(), f.size())) { ended = true; return false; }
        return true;
    }
    // The next message off the wire, or "" when none came in `ms` or the engine is gone.
    std::string next(int ms) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        for (;;) {
            if (!ready.empty()) { std::string t = ready.front(); ready.erase(ready.begin()); return t; }
            if (ended || !conn) return {};
            char buf[8192];
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now()).count();
            const int n = conn->recv(buf, sizeof buf, left <= 0 ? 0 : (left > 50 ? 50 : static_cast<int>(left)));
            if (n < 0) { ended = true; continue; }
            if (n > 0 && !frames.feed(buf, static_cast<std::size_t>(n), ready)) ended = true;
            if (n == 0 && left <= 0) return {};
        }
    }
};

enum class Open { Ok, NoEngine, NotReachable, NoAnswer, NotAnEngine, OtherProtocol };

// Connect and say hello both ways. `why` is a sentence for the user when it is not Ok.
inline Open open(Link& l, const std::string& endpoint, const std::string& version, const std::string& app, std::string& why) {
    l.conn = core::connectLocal(endpoint, why);
    if (!l.conn) {
        if (why.empty()) { why = "no engine is running (start one with: remoct-x --daemon)"; return Open::NoEngine; }
        why = "the engine can not be reached: " + why;
        return Open::NotReachable;
    }
    const std::string first = l.next(3000);
    if (first.empty()) { why = "the engine did not answer"; return Open::NoAnswer; }
    enginewire::Hello h; std::string w;
    if (!enginewire::decodeHello(first, h, w)) { why = "what answered is not an engine (" + w + ")"; return Open::NotAnEngine; }
    const std::string mismatch = enginewire::protocolMismatch(engineproto::kProtocolVersion, h, "engine");
    if (!mismatch.empty()) { why = mismatch; return Open::OtherProtocol; }
    if (!l.send(enginewire::hello(version, app))) { why = "the engine closed the connection"; return Open::NoAnswer; }
    return Open::Ok;
}

} // namespace enginelink
