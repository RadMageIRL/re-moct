// EngineServer.cpp - see the header. Experimental (detachable engine).

#include "EngineServer.h"

#include "EngineWire.h"
#include "Log.h"
#include "PlaylistManager.h"

#include <chrono>
#include <condition_variable>
#include <deque>

using enginewire::Request;

struct EngineServer::Client {
    std::unique_ptr<core::ILocalConn> conn;
    std::thread                       reader, writer;
    std::mutex                        mtx;                 // out, out_bytes
    std::condition_variable           cv;
    std::deque<std::string>           out;                 // framed, ready to send
    std::size_t                       out_bytes = 0;
    std::atomic<bool>                 dead { false };      // nothing more is read or queued
    // Leaving in order: nothing more is read, what waits is still sent, then the
    // connection is closed. Only the writer thread ever writes to a connection,
    // so a goodbye goes through the queue like everything else.
    std::atomic<bool>                 closing { false };
    std::atomic<bool>                 dropping { false };  // drop() ran: it runs once
    std::atomic<bool>                 said_hello { false };
    std::atomic<bool>                 subscribed { false };
    std::atomic<bool>                 reader_done { false }, writer_done { false };
    int                               number = 0;          // for the log
    // An attached interface: what it has been told (its reader thread's own).
    std::string        situation;                              // the last one it was sent
    std::uint64_t      notices = 0;                            // the last one it was sent
    bool               had_frame = false;
    std::atomic<bool>  rips { false };                         // it said that a rip of its own owns the drive
};

EngineServer::EngineServer(Engine& engine, const PlaylistManager& playlist, std::string version, std::string app)
    : engine_(engine), playlist_(playlist), version_(std::move(version)), app_(std::move(app)) {}

EngineServer::~EngineServer() { stop(); }

bool EngineServer::start(const std::string& name, core::ListenResult& result, std::string& why) {
    if (running_.load()) { result = core::ListenResult::Failed; why = "already started"; return false; }
    std::unique_ptr<core::ILocalListener> l = core::listenLocal(name, result, why);
    if (!l) return false;
    start(std::move(l), core::localEndpointPath(name));
    return true;
}

void EngineServer::start(std::unique_ptr<core::ILocalListener> listener, const std::string& where) {
    if (running_.load() || !listener) return;
    listener_ = std::move(listener);
    {
        Engine::Guard g(engine_);
        engine_.on_reply  = [this](const engineproto::Reply& r)  { onReply(r); };
        engine_.on_status = [this](const engineproto::Status& s) { onStatus(s); };
    }
    running_.store(true);
    accept_thread_ = std::thread([this] { acceptLoop(); });
    Log::write("engine", "listening at " + where);
}

void EngineServer::stop() {
    if (!running_.exchange(false)) return;
    if (listener_) listener_->close();
    if (accept_thread_.joinable()) accept_thread_.join();
    {
        Engine::Guard g(engine_);
        engine_.on_reply  = nullptr;
        engine_.on_status = nullptr;
    }
    std::vector<std::shared_ptr<Client>> all;
    { std::lock_guard<std::mutex> lk(mtx_); all.swap(clients_); pending_.clear(); }
    for (auto& c : all) {
        // A goodbye, if the client still takes it; its writer sends it and closes.
        enqueue(c, enginewire::bye("the engine is shutting down"));
        c->closing.store(true);
        c->cv.notify_all();
    }
    for (auto& c : all) {
        if (c->writer.joinable()) c->writer.join();
        c->dead.store(true);
        c->conn->close();
        if (c->reader.joinable()) c->reader.join();
    }
    listener_.reset();
    Log::write("engine", "no longer listening");
}

int EngineServer::clients() const {
    std::lock_guard<std::mutex> lk(mtx_);
    int n = 0;
    for (const auto& c : clients_) n += !c->dead.load();
    return n;
}

// Clients whose threads have both ended are let go of here, by the accept
// thread, which is the only one that ever joins them while the server runs.
void EngineServer::reap() {
    std::vector<std::shared_ptr<Client>> gone;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        for (auto it = clients_.begin(); it != clients_.end(); ) {
            if ((*it)->reader_done.load() && (*it)->writer_done.load()) { gone.push_back(*it); it = clients_.erase(it); }
            else ++it;
        }
    }
    for (auto& c : gone) {
        // An interface that ended in the middle of a rip: its ripper ended with it.
        if (c->rips.exchange(false)) { engineproto::Command k; k.cmd = engineproto::Cmd::CdRipEnds; engine_.post(k); }
        if (c->reader.joinable()) c->reader.join();
        if (c->writer.joinable()) c->writer.join();
    }
}

void EngineServer::acceptLoop() {
    int number = 0;
    while (running_.load()) {
        reap();
        std::unique_ptr<core::ILocalConn> conn = listener_->accept(200);
        if (!conn) continue;
        accepted_.fetch_add(1);
        auto c = std::make_shared<Client>();
        c->conn = std::move(conn);
        c->number = ++number;
        bool room;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            int live = 0;
            for (const auto& x : clients_) live += !x->dead.load();
            room = live < kMaxClients;
            if (room) clients_.push_back(c);
        }
        if (!room) {
            const std::string bye = enginewire::frame(enginewire::bye("too many clients"));
            c->conn->send(bye.data(), bye.size());                  // no writer thread exists for it yet: this is the only writer
            c->conn->close();
            dropped_.fetch_add(1);
            continue;
        }
        // The engine speaks first, so that a client knows at once what it has reached.
        enqueue(c, enginewire::hello(version_, app_));
        c->writer = std::thread([this, c] { writeLoop(c); });
        c->reader = std::thread([this, c] { readLoop(c); });
    }
}

void EngineServer::enqueue(const std::shared_ptr<Client>& c, const std::string& text) {
    if (c->dead.load()) return;
    std::string f = enginewire::frame(text);
    if (f.empty()) return;                                      // nothing of ours is that long; if it were, it is not sent
    bool full = false;
    {
        std::lock_guard<std::mutex> lk(c->mtx);
        if (c->out_bytes + f.size() > kMaxQueuedBytes) full = true;
        else { c->out_bytes += f.size(); c->out.push_back(std::move(f)); }
    }
    if (full) {
        // It does not read. It is let go; the engine does not wait for anybody.
        if (!c->dead.exchange(true)) { dropped_.fetch_add(1); Log::write("engine", "client " + std::to_string(c->number) + " dropped: it does not read"); }
        c->conn->close();
    }
    c->cv.notify_one();
}

void EngineServer::drop(const std::shared_ptr<Client>& c, const std::string& why) {
    if (c->dead.load() || c->dropping.exchange(true)) return;
    dropped_.fetch_add(1);
    Log::write("engine", "client " + std::to_string(c->number) + " dropped: " + why);
    // Told once; its writer sends that and then closes the connection. The
    // sentence is queued BEFORE the connection is marked as closing: a writer
    // that wakes in between would find nothing to send, see "closing" and close
    // without a word. (Seen once, under load, as a client that was let go with
    // no reason given.)
    enqueue(c, enginewire::bye(why));
    c->closing.store(true);
    c->cv.notify_all();
}

void EngineServer::writeLoop(std::shared_ptr<Client> c) {
    for (;;) {
        std::string f;
        {
            std::unique_lock<std::mutex> lk(c->mtx);
            c->cv.wait_for(lk, std::chrono::milliseconds(200), [&] { return !c->out.empty() || c->dead.load() || c->closing.load() || !running_.load(); });
            if (c->out.empty()) { if (c->dead.load() || c->closing.load() || !running_.load()) break; continue; }
            f = std::move(c->out.front());
            c->out.pop_front();
            c->out_bytes -= f.size();
        }
        if (c->dead.load()) break;
        if (!c->conn->send(f.data(), f.size())) break;
    }
    c->dead.store(true);
    c->conn->close();                                           // wakes the reader, if it still waits
    c->writer_done.store(true);
}

void EngineServer::readLoop(std::shared_ptr<Client> c) {
    enginewire::FrameReader frames;
    std::vector<std::string> ready;
    char buf[8192];
    const auto connected_at = std::chrono::steady_clock::now();
    while (running_.load() && !c->dead.load() && !c->closing.load()) {
        const int n = c->conn->recv(buf, sizeof buf, 200);
        if (n < 0) break;                                       // the client went away
        if (n == 0) {
            if (!c->said_hello.load() &&
                std::chrono::steady_clock::now() - connected_at > std::chrono::milliseconds(kHelloTimeoutMs)) {
                drop(c, "no hello");
                break;
            }
            continue;
        }
        ready.clear();
        const bool ok = frames.feed(buf, static_cast<std::size_t>(n), ready);
        for (const std::string& f : ready) { if (c->dead.load() || c->closing.load()) break; handle(c, f); }
        if (!ok) { drop(c, "a frame is empty or longer than the limit"); break; }
    }
    if (!c->closing.load()) c->dead.store(true);              // gone by itself: nothing is owed to it
    c->cv.notify_all();
    c->reader_done.store(true);
}

void EngineServer::handle(const std::shared_ptr<Client>& c, const std::string& text) {
    std::string why;
    if (!c->said_hello.load()) {
        enginewire::Hello h;
        if (!enginewire::decodeHello(text, h, why)) { drop(c, "the first message must be a hello (" + why + ")"); return; }
        const std::string mismatch = enginewire::protocolMismatch(engineproto::kProtocolVersion, h, "client");
        if (!mismatch.empty()) { drop(c, mismatch); return; }
        c->said_hello.store(true);
        return;
    }
    if (enginewire::kindOf(text) == "bye") { c->closing.store(true); c->cv.notify_all(); return; }   // it said it is leaving

    {
        playerwire::Ask a;
        const bool good = playerwire::decodeAsk(text, a, why);
        if (a.kind != playerwire::Ask::Kind::None) {
            if (good) ask(c, a);
            else { playerwire::Answer r; r.id = a.id; r.message = why; enqueue(c, playerwire::encodeAnswer(r)); }
            return;
        }
        why.clear();
    }

    Request rq;
    if (!enginewire::decodeRequest(text, rq, why)) {
        // A message that is no request at all ends the connection. A request
        // with a wrong value is answered: the client asked something, and gets told.
        const std::string kind = enginewire::kindOf(text);
        if (kind != "cmd") { drop(c, "not a request (" + why + ")"); return; }
        std::uint64_t id = 0; int ignore = 0;
        enginewire::statusExtras(text, id, ignore);
        engineproto::Reply r; r.id = id; r.result = engineproto::Result::BadArgument; r.message = why; r.started = false;
        enqueue(c, enginewire::encode(r));
        return;
    }

    auto reply = [&](engineproto::Result res, const std::string& msg) {
        engineproto::Reply r; r.id = rq.id; r.result = res; r.message = msg; r.started = (res == engineproto::Result::Ok);
        enqueue(c, enginewire::encode(r));
    };

    switch (rq.kind) {
        case Request::Kind::Engine: {
            // The command gets a number of the server's own on its way through the
            // engine's queue; the reply finds its way back by it.
            std::uint64_t sid;
            {
                std::lock_guard<std::mutex> lk(mtx_);
                sid = next_id_++;
                pending_[sid] = Pending{ c, rq.id };
            }
            engineproto::Command cmd = rq.cmd;
            cmd.id = sid;
            if (cmd.cmd == engineproto::Cmd::CdQuietReader) c->rips.store(true);
            if (cmd.cmd == engineproto::Cmd::CdRipEnds)     c->rips.store(false);
            if (!engine_.post(cmd)) {
                { std::lock_guard<std::mutex> lk(mtx_); pending_.erase(sid); }
                reply(engineproto::Result::Refused, "the engine is busy");
            } else commands_.fetch_add(1);
            break;
        }
        case Request::Kind::Status:
        case Request::Kind::Subscribe: {
            engineproto::Status st;
            { Engine::Guard g(engine_); st = engine_.status(); }
            if (rq.kind == Request::Kind::Subscribe) c->subscribed.store(true);
            enqueue(c, enginewire::encode(st, rq.id, clients()));
            break;
        }
        case Request::Kind::QueueList:
        case Request::Kind::Rows: {
            std::vector<enginewire::Row> rows;
            int total = 0;
            std::uint64_t rev = 0;
            {
                Engine::Guard g(engine_);
                const bool queue = rq.kind == Request::Kind::QueueList;
                const PlaylistManager& list = std::as_const(engine_).lists().rows(PlaylistEdit::which(engine_.lists(), rq.list));
                // One that was deleted meanwhile: no rows, and no number that anybody has.
                const bool gone = !queue && rq.list != 0 && !engine_.lists().has(rq.list);
                total = queue ? playlist_.queueSize() : gone ? 0 : static_cast<int>(list.size());
                rev   = queue ? playlist_.queueRevision() : gone ? 0 : list.rowsRevision();
                for (int i = rq.from; i < total && static_cast<int>(rows.size()) < enginewire::kMaxRowsPerList; ++i) {
                    const PlaylistEntry& e = queue ? playlist_.queueAt(i) : list.at(static_cast<std::size_t>(i));
                    rows.push_back({ e.path, e.display_title, e.duration_sec });
                }
            }
            enqueue(c, enginewire::encodeList(rq.id, rq.kind == Request::Kind::QueueList ? "queue" : "rows", rq.from, total, rows, rev));
            break;
        }
        case Request::Kind::QueueSave: {
            bool ok;
            { Engine::Guard g(engine_); ok = playlist_.savePlaylist(rq.text); }
            reply(ok ? engineproto::Result::Ok : engineproto::Result::Refused, ok ? "" : "the playlist could not be written there");
            break;
        }
        case Request::Kind::Shutdown:
            reply(engineproto::Result::Ok, "");
            Log::write("engine", "client " + std::to_string(c->number) + " asked the engine to end");
            shutdown_.store(true);
            break;
    }
}

// What an attached interface asks for. All of it is answered here, on the
// client's own reader thread, with the engine's lock held for as long as it
// takes to look or to change: the same lock an interface in the engine's process
// holds when it does the same thing.
void EngineServer::ask(const std::shared_ptr<Client>& c, playerwire::Ask& a) {
    using K = playerwire::Ask::Kind;
    if (a.kind == K::Frame) {
        PlayerState st; std::vector<services::Notice> notices; std::vector<float> x; int n = 0;
        if (a.viz) x.resize(static_cast<std::size_t>(kVizSamples));
        {
            Engine::Guard g(engine_);
            if (a.cover && engine_.cover_wanted) engine_.cover_wanted();
            st = engine_.playerState();
            // What happened before it came is not told to it, but for what nobody could be told at the start.
            if (!c->had_frame) {
                c->had_frame = true; c->notices = engine_.services().noticeCount();
                if (!engine_.say_at_start.empty()) { notices.push_back({ services::Notice::Kind::AtStart, engine_.say_at_start, "", "" }); engine_.say_at_start.clear(); }
            }
            else notices = engine_.services().noticesSince(c->notices);
            if (a.viz) n = engine_.copySamples(x.data(), kVizSamples);
        }
        st.clients = clients();
        // Written, compared and packed without the lock.
        std::string now = playerwire::situationOf(st);
        const bool changed = now != c->situation;
        enqueue(c, playerwire::encodeFrame(a.id, st, changed ? now : std::string(), notices, n > 0 ? playerwire::packSamples(x.data(), n) : std::string()));
        if (changed) c->situation = std::move(now);
        return;
    }
    if (a.kind == K::CdSheet) {
        CdSheet sheet;
        { Engine::Guard g(engine_); sheet = engine_.cdSheet(); }
        enqueue(c, playerwire::encodeSheet(a.id, sheet));
        return;
    }
    playerwire::Answer r; r.id = a.id; r.ok = true;
    switch (a.kind) {
        case K::Edit: { Engine::Guard g(engine_); edit(a, r); break; }
        case K::Cover: {
            StationCover v;
            { Engine::Guard g(engine_); if (engine_.cover_now) v = engine_.cover_now(); }
            r.version = v.version;
            if (!v.bytes || static_cast<std::size_t>(a.index) >= v.bytes->size()) { r.ok = false; r.message = "there is no cover"; break; }
            const auto from = static_cast<std::size_t>(a.index), n = std::min(playerwire::kCoverPiece, v.bytes->size() - from);
            r.total = v.bytes->size();
            r.bytes.assign(reinterpret_cast<const char*>(v.bytes->data()) + from, n);
            break;
        }
        case K::Devices: { Engine::Guard g(engine_); r.names = engine_.devices(); break; }
        case K::Record: {
            Engine::Guard g(engine_);
            const engineproto::Reply x = engine_.beginRecording(a.record, a.title, a.path);
            r.ok = x.result == engineproto::Result::Ok; r.message = x.message;
            break;
        }
        case K::DiscTitles: { Engine::Guard g(engine_); engine_.setDiscTitles(std::move(a.titles), a.assumed); break; }
        case K::SettingsChanged: { Engine::Guard g(engine_); if (engine_.settings_changed) engine_.settings_changed(); break; }
        case K::SettingsWrite:   { Engine::Guard g(engine_); if (engine_.settings_write) engine_.settings_write(); break; }
        default: r.ok = false; r.message = "unknown request"; break;
    }
    enqueue(c, playerwire::encodeAnswer(r));
}

// One change to the playlist, through the same gate an interface in this process
// uses. The engine's lock is held.
void EngineServer::edit(const playerwire::Ask& a, playerwire::Answer& r) {
    // For a list that was deleted meanwhile nothing is changed in another one. The queue and
    // what concerns all lists have none.
    const bool of_one = a.op.rfind("queue_", 0) != 0 && a.op != "list_new" && a.op != "retitle" && a.op != "replace";
    if (of_one && a.list != 0 && !engine_.lists().has(a.list)) { r.ok = false; r.message = "no such playlist"; return; }
    PlaylistEdit& e = engine_.edit(a.list);
    const PlaylistManager& list = std::as_const(engine_).lists().rows(PlaylistEdit::which(engine_.lists(), a.list));
    auto done = [&](bool ok, const char* why) { if (!ok) { r.ok = false; r.message = why; } };
    auto made = [&](int id) { r.count = id; done(id != 0, "the playlist was not made"); };
    const auto at = static_cast<std::size_t>(a.index < 0 ? 0 : a.index);
    auto row = [&](std::size_t n) { if (n == std::string::npos) { r.ok = false; r.message = "it can not be added"; } else r.row = static_cast<long long>(n); };
    auto rows = [&] { std::vector<std::size_t> v; v.reserve(a.rows.size()); for (const auto n : a.rows) v.push_back(static_cast<std::size_t>(n)); return v; };
    auto inside = [&](std::size_t n, std::size_t size) { if (n < size) return true; r.ok = false; r.message = "no such row"; return false; };
    if      (a.op == "add_track")    row(e.addTrack(a.path));
    else if (a.op == "add_indexed")  row(e.addIndexedTrack(a.path, a.artist, a.title, a.duration));
    else if (a.op == "add_stream")   row(e.addStream(a.path, a.title));
    else if (a.op == "add_cd")       row(e.addCDTrack(a.path, a.title, a.duration));
    else if (a.op == "add_cue")      { int n = 0; row(e.addCueAlbum(a.path, &n)); r.count = n; }
    else if (a.op == "add_folder")   e.addDirectoryAsync(a.path);
    else if (a.op == "load")         r.count = e.loadPlaylist(a.path, &r.missing);
    else if (a.op == "remove")       { if (inside(at, list.size())) e.removeAt(at); }
    else if (a.op == "remove_rows")  { if (a.rows.empty() || inside(static_cast<std::size_t>(a.rows.back()), list.size())) e.removeRows(rows()); }
    else if (a.op == "clear")        e.clear();
    else if (a.op == "up")           { if (inside(at, list.size())) e.moveUp(at); }
    else if (a.op == "down")         { if (inside(at, list.size())) e.moveDown(at); }
    else if (a.op == "sort")         e.cycleSort();
    else if (a.op == "title")        { if (inside(at, list.size())) e.setDisplayTitle(at, a.title); }
    else if (a.op == "queue_add")    { PlaylistEntry x; x.path = a.path; x.display_title = a.title; x.duration_sec = a.duration; e.queueAdd(x); }
    else if (a.op == "queue_remove") { if (inside(at, static_cast<std::size_t>(playlist_.queueSize()))) e.queueRemoveAt(static_cast<int>(at)); }
    else if (a.op == "queue_remove_rows") { if (a.rows.empty() || inside(static_cast<std::size_t>(a.rows.back()), static_cast<std::size_t>(playlist_.queueSize()))) e.queueRemoveRows(rows()); }
    else if (a.op == "queue_clear")  e.queueClear();
    else if (a.op == "retitle")      e.retitle(a.path, a.title);
    else if (a.op == "list_new")     made(e.newList(a.title));
    else if (a.op == "list_copy")    made(a.list == 0 ? 0 : e.copyList(a.list, a.title));
    else if (a.op == "list_name")    done(e.renameList(a.list, a.title), "it can not have that name");
    else if (a.op == "list_up")      done(e.moveList(a.list, -1), "it is the first one");
    else if (a.op == "list_down")    done(e.moveList(a.list, +1), "it is the last one");
    else if (a.op == "list_remove")  done(e.removeList(a.list), "the last playlist stays");
    else if (a.op == "list_show")    engine_.lists().shown(a.list);
    else if (a.op == "replace")      { if (!e.replacePath(a.path, a.title)) { r.ok = false; r.message = "it can not be replaced"; } }
}

// From the engine's tick, with the engine's lock held: find who asked, hand the
// reply to that client's queue, and return. Nothing here waits.
void EngineServer::onReply(const engineproto::Reply& r) {
    std::shared_ptr<Client> c;
    engineproto::Reply out = r;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        const auto it = pending_.find(r.id);
        if (it == pending_.end()) return;                       // not one of ours (posted by somebody else in this process)
        c = it->second.client.lock();
        out.id = it->second.client_id;
        pending_.erase(it);
    }
    if (c) enqueue(c, enginewire::encode(out));
}

void EngineServer::onStatus(const engineproto::Status& s) {
    std::vector<std::shared_ptr<Client>> to;
    int live = 0;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        for (const auto& c : clients_) { if (!c->dead.load()) { ++live; if (c->subscribed.load()) to.push_back(c); } }
    }
    if (to.empty()) return;
    const std::string text = enginewire::encode(s, 0, live);
    for (const auto& c : to) enqueue(c, text);
}
