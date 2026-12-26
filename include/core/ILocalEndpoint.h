// ILocalEndpoint.h - the engine's own local endpoint: listen, accept, connect.
// Experimental (detachable engine).
//
// A seam of its own beside core::IIpc, which is "connect to somebody else's
// endpoint" and was shaped by its one user (Discord). This one is the other
// half and has other duties:
//   - ONE listener per name. A second engine is told that one is running; it
//     does not take the name over and does not break the first.
//   - THE CURRENT USER ONLY, on both sides. The listener refuses every other
//     user's client; a client refuses a listener that is not its own user's
//     (somebody else who got to the name first).
//   - NOTHING ON A NETWORK. Windows: a named pipe that rejects remote clients.
//     Linux: a Unix socket in a folder only its owner can enter.
//   - A STALE NAME IS NOT A RUNNING ENGINE. Windows: a pipe dies with its
//     process, so there is none. Linux: a lock file says whether the socket in
//     the folder belongs to a living engine; one that does not is removed.
//
// Windows: \\.\pipe\<name>-<a number made from the user's SID>
// Linux:   $XDG_RUNTIME_DIR/<name>/engine.sock, else /tmp/<name>-<uid>/engine.sock
//
// This header includes no platform header.
#pragma once

#include <cstddef>
#include <memory>
#include <string>

namespace core {

// One connection, seen from either end. Bytes, nothing more.
class ILocalConn {
public:
    virtual ~ILocalConn() = default;
    // The whole buffer, or false: the connection is of no use any more.
    virtual bool send(const void* data, std::size_t len) = 0;
    // Up to `max` bytes, waiting at most `timeout_ms`. More than 0: that many
    // bytes. 0: nothing came in time. -1: the other side is gone, or close()
    // was called.
    virtual int  recv(void* out, std::size_t max, int timeout_ms) = 0;
    // From any thread. A recv or send that waits in another thread returns.
    virtual void close() = 0;
};

class ILocalListener {
public:
    virtual ~ILocalListener() = default;
    // The next client of the current user, waiting at most `timeout_ms`.
    // nullptr: nobody came in time, or close() was called.
    virtual std::unique_ptr<ILocalConn> accept(int timeout_ms) = 0;
    virtual void close() = 0;
    virtual bool closed() const = 0;
};

enum class ListenResult {
    Ok,
    AlreadyRunning,     // somebody listens under this name
    Failed,             // the place for the endpoint is not ours, or the system refused: see `why`
};

// `name`: a short plain name ("remoct-x"); letters, digits, '-' and '_' only.
std::unique_ptr<ILocalListener> listenLocal(const std::string& name, ListenResult& result, std::string& why);
// nullptr when nobody listens (why is empty then) or when what listens is not
// ours to talk to (why says so).
std::unique_ptr<ILocalConn>     connectLocal(const std::string& name, std::string& why);
// Where the endpoint of that name is on this system, for a message to the user.
std::string                     localEndpointPath(const std::string& name);

// True for a name that listenLocal and connectLocal accept.
inline bool localNameOk(const std::string& name) {
    if (name.empty() || name.size() > 40) return false;
    for (char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok) return false;
    }
    return true;
}

} // namespace core
