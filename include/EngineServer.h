#pragma once

// EngineServer.h - the engine, reachable by other processes of the same user.
// Experimental (detachable engine).
//
// It listens on the engine's local endpoint (core/ILocalEndpoint.h: current
// user only, one engine per name, nothing on a network) and speaks the format
// of EngineWire.h with every client that connects. A client sends commands and
// gets replies; it may ask for the status, for the rows of the playlist and of
// the queue, and to be told when the situation changes.
//
// WHAT A CLIENT CAN NOT DO TO THE ENGINE.
//   - Nothing a client sends reaches the engine unchecked: a frame is at most
//     1 MiB, a message must be a known kind with fields of the right type, and
//     a command passes engineproto::validate like one from inside the process.
//     A client that breaks the format is told so once and disconnected.
//   - A client can not make the engine wait. Commands go into the engine's own
//     queue and are executed by its tick; what goes back to a client waits in a
//     queue of that client's, sent by a thread of that client's. A client that
//     does not read is dropped when its queue is full. The engine's tick never
//     writes to a pipe or a socket.
//   - A client that comes or goes changes nothing in the engine. The scrobble
//     rule, the play counts and the positions are the engine's services; a
//     connection has no part in them.
//
// One server per engine: it takes the engine's on_reply and on_status hooks.

#include "Engine.h"
#include "core/ILocalEndpoint.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "PlayerWire.h"

class PlaylistManager;

class EngineServer {
public:
    // Limits. A client beyond them is refused or dropped, never served slowly.
    static constexpr int         kMaxClients       = 16;
    static constexpr std::size_t kMaxQueuedBytes   = 4u << 20;     // what may wait for one client
    static constexpr int         kHelloTimeoutMs   = 5000;         // a client says hello within this, or goes

    EngineServer(Engine& engine, const PlaylistManager& playlist, std::string version, std::string app);
    ~EngineServer();                                               // stop()
    EngineServer(const EngineServer&)            = delete;
    EngineServer& operator=(const EngineServer&) = delete;

    // Listen under `name`. False: `result` and `why` say what stood in the way
    // (AlreadyRunning: an engine of this user listens there).
    bool start(const std::string& name, core::ListenResult& result, std::string& why);
    // The same with a listener the host has opened already (it opens the
    // endpoint before anything else, to know at once whether an engine runs).
    void start(std::unique_ptr<core::ILocalListener> listener, const std::string& where);
    // Tell every client goodbye, close everything, wait for the threads. Not
    // from the engine's tick. The engine's lock must NOT be held.
    void stop();

    // A client asked the engine to end ("shutdown"). The host looks at this.
    bool shutdownRequested() const { return shutdown_.load(); }

    int           clients() const;
    std::uint64_t accepted() const { return accepted_.load(); }    // connections taken
    std::uint64_t dropped()  const { return dropped_.load(); }     // of them, ended by the server (format, hello, slow, too many)
    std::uint64_t commands() const { return commands_.load(); }    // engine commands handed to the engine

private:
    struct Client;
    void acceptLoop();
    void readLoop(std::shared_ptr<Client> c);
    void writeLoop(std::shared_ptr<Client> c);
    void handle(const std::shared_ptr<Client>& c, const std::string& frame_text);
    void enqueue(const std::shared_ptr<Client>& c, const std::string& text);
    void drop(const std::shared_ptr<Client>& c, const std::string& why);
    void reap();
    void onReply(const engineproto::Reply& r);                     // engine's tick, engine lock held
    void onStatus(const engineproto::Status& s);                   // the same
    // The requests of an attached interface (PlayerWire.h), on its reader thread.
    void ask(const std::shared_ptr<Client>& c, playerwire::Ask& a);
    void edit(const playerwire::Ask& a, playerwire::Answer& r);

    Engine&                engine_;
    const PlaylistManager& playlist_;
    std::string            version_, app_;

    std::unique_ptr<core::ILocalListener> listener_;
    std::thread                           accept_thread_;
    std::atomic<bool>                     running_ { false };
    std::atomic<bool>                     shutdown_ { false };

    mutable std::mutex                    mtx_;                    // clients_ and pending_; never held while the engine lock is taken
    std::vector<std::shared_ptr<Client>>  clients_;
    struct Pending { std::weak_ptr<Client> client; std::uint64_t client_id; };
    std::unordered_map<std::uint64_t, Pending> pending_;           // engine command id -> who asked, and under which id
    std::uint64_t                         next_id_ = 1;

    std::atomic<std::uint64_t> accepted_ { 0 }, dropped_ { 0 }, commands_ { 0 };
};
