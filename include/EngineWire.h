#pragma once

// EngineWire.h - the engine's commands, replies and status on a byte stream.
// Experimental (detachable engine). The transport is somebody else's business
// (a named pipe, a Unix socket, a buffer in a test); this header is the format
// and nothing but the format.
//
// FRAMES. Four bytes of length, little endian, then that many bytes of UTF-8:
// one JSON object. A frame is at most kMaxFrameBytes long and never empty. A
// peer that announces more is not read any further: the connection is over.
//
// MESSAGES. Every object has a field "t" that says what it is.
//   hello    both ways, first:  {"t":"hello","protocol":1,"version":"..","app":".."}
//   cmd      client to engine:  {"t":"cmd","id":7,"cmd":"seek_by","number":-30}
//   reply    engine to client:  {"t":"reply","id":7,"result":"ok", ...}
//   status   engine to client:  {"t":"status", ...}    asked for (then with the "id"), or because the situation changed
//   list     engine to client:  {"t":"list","id":7,"what":"queue","from":0,"total":3,"items":[..]}
//   bye      either way:        {"t":"bye","why":".."} the sender is about to close
//
// A "cmd" is either one of the engine's commands (EngineProtocol.h) or one of
// a few requests that only make sense on a connection: "subscribe" (send me the
// status whenever the situation changes), "queue_list" and "rows" (what is in
// the queue, what is in the playlist), "queue_save" (write the queue to a
// playlist file), "shutdown" (end the engine in order).
//
// RULES. A field that is not known is ignored, so that a newer peer can say
// more. A field that is known and has the wrong type is an error, and so is a
// value out of range: every command passes engineproto::validate after it was
// read, exactly as a command from inside the process does. Fields are added,
// never renamed or re-typed, within one protocol number.
//
// Nothing here throws, whatever bytes arrive.

#include "EngineProtocol.h"

#include "json.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace enginewire {

inline constexpr std::size_t kMaxFrameBytes = 1u << 20;      // 1 MiB

// ── Frames ───────────────────────────────────────────────────────────────────
// The text with its four byte length in front. Empty when the text is empty or
// too long to be sent at all.
inline std::string frame(const std::string& text) {
    if (text.empty() || text.size() > kMaxFrameBytes) return {};
    const std::uint32_t n = static_cast<std::uint32_t>(text.size());
    std::string out;
    out.reserve(4 + text.size());
    out.push_back(static_cast<char>(n & 0xFF));
    out.push_back(static_cast<char>((n >> 8) & 0xFF));
    out.push_back(static_cast<char>((n >> 16) & 0xFF));
    out.push_back(static_cast<char>((n >> 24) & 0xFF));
    out += text;
    return out;
}

// Takes bytes as they arrive, in pieces of any size, and gives whole frames.
class FrameReader {
public:
    // Appends the frames that are complete now to `out`. False when the peer
    // broke the rules (a frame of length 0, or longer than the limit): nothing
    // more is read then, whatever is fed.
    bool feed(const char* data, std::size_t n, std::vector<std::string>& out) {
        if (dead_) return false;
        buf_.append(data, n);
        for (;;) {
            if (buf_.size() < 4) return true;
            const std::uint32_t len =  (std::uint32_t)(unsigned char)buf_[0]
                                    | ((std::uint32_t)(unsigned char)buf_[1] << 8)
                                    | ((std::uint32_t)(unsigned char)buf_[2] << 16)
                                    | ((std::uint32_t)(unsigned char)buf_[3] << 24);
            if (len == 0 || len > kMaxFrameBytes) { dead_ = true; buf_.clear(); return false; }
            if (buf_.size() < 4u + len) return true;
            out.emplace_back(buf_, 4, len);
            buf_.erase(0, 4u + len);
        }
    }
    bool        dead() const     { return dead_; }
    std::size_t buffered() const { return buf_.size(); }     // never more than one frame and its header
private:
    std::string buf_;
    bool        dead_ = false;
};

// ── Names ────────────────────────────────────────────────────────────────────
// On the wire a command has a name, not a number: a name can be read in a log
// and typed at a command line.
struct CmdName { engineproto::Cmd cmd; const char* name; };
inline constexpr CmdName kCmdNames[] = {
    { engineproto::Cmd::Play,        "play" },
    { engineproto::Cmd::Pause,       "pause" },
    { engineproto::Cmd::Resume,      "resume" },
    { engineproto::Cmd::Toggle,      "toggle" },
    { engineproto::Cmd::Stop,        "stop" },
    { engineproto::Cmd::Next,        "next" },
    { engineproto::Cmd::Previous,    "previous" },
    { engineproto::Cmd::SeekTo,      "seek_to" },
    { engineproto::Cmd::SeekBy,      "seek_by" },
    { engineproto::Cmd::SetVolume,   "volume" },
    { engineproto::Cmd::SetShuffle,  "shuffle" },
    { engineproto::Cmd::SetRepeat,   "repeat" },
    { engineproto::Cmd::QueueAdd,    "queue_add" },
    { engineproto::Cmd::QueueRemove, "queue_remove" },
    { engineproto::Cmd::QueueClear,  "queue_clear" },
    { engineproto::Cmd::GetStatus,   "status" },
    { engineproto::Cmd::VolumeBy,    "volume_by" },
    { engineproto::Cmd::PlayRow,     "play_row" },
    { engineproto::Cmd::PlayPath,    "play_path" },
    { engineproto::Cmd::PlayStream,  "play_stream" },
    { engineproto::Cmd::SetSleep,    "sleep" },
    { engineproto::Cmd::ToggleMute,  "mute_toggle" },
    { engineproto::Cmd::PlaylistAdd,    "add" },
    { engineproto::Cmd::PlaylistRemove, "remove" },
    { engineproto::Cmd::PlaylistClear,  "clear" },
    { engineproto::Cmd::SetBalance, "balance" },
    { engineproto::Cmd::SpeedBy, "speed_by" },
    { engineproto::Cmd::SetReplayGain, "replaygain" },
    { engineproto::Cmd::EqGain, "eq_gain" },
    { engineproto::Cmd::EqEnable, "eq_enable" },
    { engineproto::Cmd::EqReset, "eq_reset" },
    { engineproto::Cmd::SetDevice, "device" },
    { engineproto::Cmd::PreferDigital, "prefer_digital" },
    { engineproto::Cmd::ProbeMinted, "probe_minted" },
    { engineproto::Cmd::RepinMode, "repin_mode" },
    { engineproto::Cmd::DeepLog, "deep_log" },
    { engineproto::Cmd::RecordStop, "record_stop" },
    { engineproto::Cmd::CdOpen, "cd_open" },
    { engineproto::Cmd::CdClose, "cd_close" },
    { engineproto::Cmd::CdQuietReader, "cd_quiet_reader" },
    { engineproto::Cmd::EpisodeMark, "episode_mark" },
    { engineproto::Cmd::EpisodeChosen, "episode_chosen" },
    { engineproto::Cmd::BookChosen, "book_chosen" },
    { engineproto::Cmd::RowMoved, "row_moved" },
    { engineproto::Cmd::CdRipEnds, "cd_rip_ends" },
    { engineproto::Cmd::EpisodeArt, "episode_art" },
    { engineproto::Cmd::EpisodeChapters, "episode_chapters" },
    { engineproto::Cmd::CdOpenAgain, "cd_open_again" },
    { engineproto::Cmd::CdLoad, "cd_load" },
    { engineproto::Cmd::CdCheck, "cd_check" },
    { engineproto::Cmd::CdForget, "cd_forget" },
    { engineproto::Cmd::CdLook, "cd_look" },
    { engineproto::Cmd::CdPlayRow, "cd_play_row" },
    { engineproto::Cmd::CdResume, "cd_resume" },
    { engineproto::Cmd::CdAppend, "cd_append" },
};
inline const char* nameOf(engineproto::Cmd c) {
    for (const CmdName& n : kCmdNames) if (n.cmd == c) return n.name;
    return "";
}
inline bool cmdOf(const std::string& name, engineproto::Cmd& out) {
    for (const CmdName& n : kCmdNames) if (name == n.name) { out = n.cmd; return true; }
    return false;
}
inline const char* nameOf(engineproto::Result r) {
    switch (r) {
        case engineproto::Result::Ok:          return "ok";
        case engineproto::Result::Refused:     return "refused";
        case engineproto::Result::BadArgument: return "bad";
    }
    return "bad";
}

// ── Writing ──────────────────────────────────────────────────────────────────
namespace detail {
using json = nlohmann::json;
// Bytes that are no UTF-8 can sit in a file name or a tag. They are replaced on
// the way out and never make the writing fail.
inline std::string dump(const json& j) { return j.dump(-1, ' ', false, json::error_handler_t::replace); }
// A whole number that fits where it is going, or nothing.
inline bool wholeNumber(const json& j, long long lo, long long hi, long long& out) {
    if (j.is_number_unsigned()) {
        const auto u = j.get<std::uint64_t>();
        if (u > static_cast<std::uint64_t>(hi)) return false;
        out = static_cast<long long>(u);
        return out >= lo;
    }
    if (j.is_number_integer()) {
        const auto v = j.get<long long>();
        if (v < lo || v > hi) return false;
        out = v;
        return true;
    }
    return false;
}
inline bool parseObject(const std::string& text, json& out, std::string& why) {
    // A zero byte can not stand in JSON text. The parser would take it for the
    // end of the input and never look at what follows it, so it is refused here.
    if (text.find('\0') != std::string::npos) { why = "not JSON"; return false; }
    out = json::parse(text, nullptr, /*allow_exceptions=*/false);
    if (out.is_discarded()) { why = "not JSON"; return false; }
    if (!out.is_object())   { why = "not an object"; return false; }
    return true;
}
inline bool typeIs(const json& j, const char* t, std::string& why) {
    const auto it = j.find("t");
    if (it == j.end() || !it->is_string() || it->get_ref<const std::string&>() != t) { why = std::string("not a ") + t; return false; }
    return true;
}
} // namespace detail

inline std::string hello(const std::string& version, const std::string& app) {
    detail::json j{ {"t", "hello"}, {"protocol", engineproto::kProtocolVersion}, {"version", version}, {"app", app} };
    return detail::dump(j);
}

inline std::string bye(const std::string& why) {
    detail::json j{ {"t", "bye"}, {"why", why} };
    return detail::dump(j);
}

// Only what the command uses is written.
inline std::string encode(const engineproto::Command& c) {
    detail::json j{ {"t", "cmd"}, {"id", c.id}, {"cmd", nameOf(c.cmd)} };
    if (!c.text.empty()) j["text"]   = c.text;
    if (!c.text2.empty()) j["text2"] = c.text2;
    if (c.number != 0.0) j["number"] = c.number;
    if (c.index != -1)   j["index"]  = c.index;
    if (c.flag)          j["flag"]   = true;
    if (c.list != 0)     j["list"]   = c.list;
    return detail::dump(j);
}

inline std::string encode(const engineproto::Reply& r) {
    detail::json j{ {"t", "reply"}, {"id", r.id}, {"result", nameOf(r.result)},
                    {"row_changed", r.row_changed}, {"started", r.started} };
    if (!r.message.empty()) j["message"] = r.message;
    if (r.code != 0) j["code"] = r.code;
    return detail::dump(j);
}

// One row of the queue or of the playlist, as a client is shown it.
struct Row { std::string path, title; int duration = 0; };
// A list is sent in pieces of at most this many rows, so that no frame gets
// near the limit however long a playlist is.
inline constexpr int kMaxRowsPerList = 200;

// `id` > 0: the answer to the request with that id. `clients` >= 0: how many
// clients are connected (the server knows, the engine does not).
inline std::string encode(const engineproto::Status& s, std::uint64_t id = 0, int clients = -1) {
    detail::json j{
        {"t", "status"}, {"protocol", s.protocol}, {"version", s.version}, {"state", s.state},
        {"path", s.path}, {"title", s.title}, {"artist", s.artist}, {"album", s.album},
        {"position", s.position}, {"duration", s.duration}, {"volume", s.volume},
        {"shuffle", s.shuffle}, {"repeat", s.repeat},
        {"queue_length", s.queue_length}, {"playlist_length", s.playlist_length}, {"playlist_index", s.playlist_index},
        {"stream", s.stream}, {"recording", s.recording},
        {"playlist_revision", s.playlist_revision}, {"play_generation", s.play_generation},
    };
    if (!s.disc_id.empty() || !s.disc_drive.empty())
        j.update({ {"disc_drive", s.disc_drive}, {"disc_id", s.disc_id}, {"disc_tracks", s.disc_tracks}, {"disc_plays", s.disc_plays} });
    if (!s.disc_waits.empty()) j["disc_waits"] = s.disc_waits;
    if (id > 0)       j["id"] = id;
    if (clients >= 0) j["clients"] = clients;
    return detail::dump(j);
}

// `rev`: the number of the list this piece is of. Pieces with different numbers are not one list.
inline std::string encodeList(std::uint64_t id, const std::string& what, int from, int total, const std::vector<Row>& rows, std::uint64_t rev = 0) {
    detail::json items = detail::json::array();
    for (const Row& r : rows) items.push_back({ {"path", r.path}, {"title", r.title}, {"duration", r.duration} });
    detail::json j{ {"t", "list"}, {"id", id}, {"what", what}, {"from", from}, {"total", total}, {"items", std::move(items)}, {"rev", rev} };
    return detail::dump(j);
}

// ── Reading ──────────────────────────────────────────────────────────────────
// What kind of message this is ("hello", "cmd", "reply", "status", "bye"), or ""
// when it is none.
inline std::string kindOf(const std::string& text) {
    detail::json j; std::string why;
    if (!detail::parseObject(text, j, why)) return {};
    const auto it = j.find("t");
    if (it == j.end() || !it->is_string()) return {};
    return it->get<std::string>();
}

struct Hello { int protocol = 0; std::string version, app; };
inline bool decodeHello(const std::string& text, Hello& out, std::string& why) {
    detail::json j;
    if (!detail::parseObject(text, j, why) || !detail::typeIs(j, "hello", why)) return false;
    Hello h;
    long long p = 0;
    const auto ip = j.find("protocol");
    if (ip == j.end() || !detail::wholeNumber(*ip, 1, 1000000, p)) { why = "hello without a protocol number"; return false; }
    h.protocol = static_cast<int>(p);
    const auto iv = j.find("version");
    if (iv != j.end()) { if (!iv->is_string()) { why = "version is not text"; return false; } h.version = iv->get<std::string>(); }
    const auto ia = j.find("app");
    if (ia != j.end()) { if (!ia->is_string()) { why = "app is not text"; return false; } h.app = ia->get<std::string>(); }
    if (h.version.size() > 200 || h.app.size() > 200) { why = "hello is too long"; return false; }
    out = h;
    return true;
}

// The sentence for two sides that do not speak the same protocol. Empty when
// they do. `mine` is the reader's number.
inline std::string protocolMismatch(int mine, const Hello& theirs, const char* what_they_are) {
    if (theirs.protocol == mine) return {};
    const std::string they = std::string(what_they_are) + (theirs.version.empty() ? "" : " (" + theirs.version + ")");
    if (theirs.protocol < mine)
        return "the " + they + " is older: it speaks protocol " + std::to_string(theirs.protocol)
             + ", this side speaks " + std::to_string(mine);
    return "the " + they + " is newer: it speaks protocol " + std::to_string(theirs.protocol)
         + ", this side speaks " + std::to_string(mine);
}

// A command, checked twice: every field for its type and for fitting into what
// holds it here, then the whole command by engineproto::validate.
inline bool decodeCommand(const std::string& text, engineproto::Command& out, std::string& why) {
    detail::json j;
    if (!detail::parseObject(text, j, why) || !detail::typeIs(j, "cmd", why)) return false;
    engineproto::Command c;
    const auto in = j.find("cmd");
    if (in == j.end() || !in->is_string() || !cmdOf(in->get_ref<const std::string&>(), c.cmd)) { why = "unknown command"; return false; }
    long long v = 0;
    if (const auto it = j.find("id"); it != j.end()) {
        if (!detail::wholeNumber(*it, 0, (1LL << 53), v)) { why = "id is not a count"; return false; }
        c.id = static_cast<std::uint64_t>(v);
    }
    if (const auto it = j.find("text"); it != j.end()) {
        if (!it->is_string()) { why = "text is not text"; return false; }
        c.text = it->get<std::string>();
    }
    if (const auto it = j.find("text2"); it != j.end()) {
        if (!it->is_string()) { why = "text2 is not text"; return false; }
        c.text2 = it->get<std::string>();
    }
    if (const auto it = j.find("number"); it != j.end()) {
        if (!it->is_number()) { why = "number is not a number"; return false; }
        c.number = it->get<double>();
        if (!std::isfinite(c.number)) { why = "number is not a number"; return false; }
    }
    if (const auto it = j.find("index"); it != j.end()) {
        if (!detail::wholeNumber(*it, std::numeric_limits<int>::min(), std::numeric_limits<int>::max(), v)) { why = "index is not a whole number"; return false; }
        c.index = static_cast<int>(v);
    }
    if (const auto it = j.find("flag"); it != j.end()) {
        if (!it->is_boolean()) { why = "flag is not yes or no"; return false; }
        c.flag = it->get<bool>();
    }
    if (const auto it = j.find("list"); it != j.end()) {
        if (!detail::wholeNumber(*it, 0, std::numeric_limits<int>::max(), v)) { why = "list is not a playlist"; return false; }
        c.list = static_cast<int>(v);
    }
    if (!engineproto::validate(c, why)) return false;
    out = c;
    return true;
}

// What a client asked for on a connection.
struct Request {
    enum class Kind {
        Engine,       // one of the engine's commands: `cmd`
        Status,       // the status now, position included
        Subscribe,    // the status whenever the situation changes, from now on
        QueueList,    // the queue, from row `from`
        Rows,         // a playlist, from row `from`: the one that plays, or `list`
        QueueSave,    // write the queue to the playlist file `text`
        Shutdown,     // end the engine in order
    };
    Kind                kind = Kind::Engine;
    std::uint64_t       id = 0;
    engineproto::Command cmd;
    std::string         text;
    int                 from = 0;
    int                 list = 0;
};

inline bool decodeRequest(const std::string& text, Request& out, std::string& why) {
    detail::json j;
    if (!detail::parseObject(text, j, why) || !detail::typeIs(j, "cmd", why)) return false;
    const auto in = j.find("cmd");
    if (in == j.end() || !in->is_string()) { why = "unknown command"; return false; }
    const std::string& name = in->get_ref<const std::string&>();
    Request r;
    long long v = 0;
    if (const auto it = j.find("id"); it != j.end()) {
        if (!detail::wholeNumber(*it, 0, (1LL << 53), v)) { why = "id is not a count"; return false; }
        r.id = static_cast<std::uint64_t>(v);
    }
    if      (name == "subscribe")  r.kind = Request::Kind::Subscribe;
    else if (name == "shutdown")   r.kind = Request::Kind::Shutdown;
    else if (name == "queue_list") r.kind = Request::Kind::QueueList;
    else if (name == "rows")       r.kind = Request::Kind::Rows;
    else if (name == "queue_save") r.kind = Request::Kind::QueueSave;
    else {
        if (!decodeCommand(text, r.cmd, why)) return false;
        r.kind = (r.cmd.cmd == engineproto::Cmd::GetStatus) ? Request::Kind::Status : Request::Kind::Engine;
        out = r;
        return true;
    }
    if (r.kind == Request::Kind::QueueList || r.kind == Request::Kind::Rows) {
        if (const auto it = j.find("from"); it != j.end()) {
            if (!detail::wholeNumber(*it, 0, 10000000, v)) { why = "from is not a row"; return false; }
            r.from = static_cast<int>(v);
        }
        if (const auto it = j.find("list"); it != j.end()) {
            if (!detail::wholeNumber(*it, 0, std::numeric_limits<int>::max(), v)) { why = "list is not a playlist"; return false; }
            r.list = static_cast<int>(v);
        }
    }
    if (r.kind == Request::Kind::QueueSave) {
        // A name that is missing or is no text is an empty name, and the rules for
        // names (the same as for anything that is to be played) refuse that.
        if (const auto it = j.find("text"); it != j.end() && it->is_string()) r.text = it->get<std::string>();
        engineproto::Command probe; probe.cmd = engineproto::Cmd::Play; probe.text = r.text;
        if (!engineproto::validate(probe, why)) { if (why == "nothing to play was named") why = "no file was named"; return false; }
    }
    out = r;
    return true;
}

// The client's side of the same five.
inline std::string encodeRequest(const char* name, std::uint64_t id, const std::string& text = {}, int from = -1, int list = 0) {
    detail::json j{ {"t", "cmd"}, {"id", id}, {"cmd", name} };
    if (!text.empty()) j["text"] = text;
    if (from >= 0)     j["from"] = from;
    if (list > 0)      j["list"] = list;
    return detail::dump(j);
}

struct List { std::uint64_t id = 0; std::string what; int from = 0, total = 0; std::vector<Row> rows; std::uint64_t rev = 0; };
inline bool decodeList(const std::string& text, List& out, std::string& why) {
    detail::json j;
    if (!detail::parseObject(text, j, why) || !detail::typeIs(j, "list", why)) return false;
    List l;
    long long v = 0;
    if (const auto it = j.find("id"); it != j.end()) {
        if (!detail::wholeNumber(*it, 0, (1LL << 53), v)) { why = "id is not a count"; return false; }
        l.id = static_cast<std::uint64_t>(v);
    }
    if (const auto it = j.find("what"); it != j.end()) { if (!it->is_string()) { why = "what is not text"; return false; } l.what = it->get<std::string>(); }
    if (const auto it = j.find("from"); it != j.end()) { if (!detail::wholeNumber(*it, 0, 10000000, v)) { why = "from is not a row"; return false; } l.from = static_cast<int>(v); }
    if (const auto it = j.find("total"); it != j.end()) { if (!detail::wholeNumber(*it, 0, 10000000, v)) { why = "total is not a count"; return false; } l.total = static_cast<int>(v); }
    if (const auto it = j.find("rev"); it != j.end()) { if (!detail::wholeNumber(*it, 0, (1LL << 62), v)) { why = "rev is not a count"; return false; } l.rev = static_cast<std::uint64_t>(v); }
    const auto ii = j.find("items");
    if (ii == j.end() || !ii->is_array()) { why = "a list without items"; return false; }
    if (ii->size() > static_cast<std::size_t>(kMaxRowsPerList)) { why = "too many rows in one list"; return false; }
    for (const auto& e : *ii) {
        if (!e.is_object()) { why = "a row is not an object"; return false; }
        Row r;
        if (const auto it = e.find("path"); it != e.end())  { if (!it->is_string()) { why = "path is not text"; return false; }  r.path = it->get<std::string>(); }
        if (const auto it = e.find("title"); it != e.end()) { if (!it->is_string()) { why = "title is not text"; return false; } r.title = it->get<std::string>(); }
        if (const auto it = e.find("duration"); it != e.end()) { if (!detail::wholeNumber(*it, 0, 100000000, v)) { why = "duration is not a count"; return false; } r.duration = static_cast<int>(v); }
        l.rows.push_back(std::move(r));
    }
    out = std::move(l);
    return true;
}

// The id and the number of clients that a status may carry beside its fields.
inline void statusExtras(const std::string& text, std::uint64_t& id, int& clients) {
    id = 0; clients = -1;
    detail::json j; std::string why;
    if (!detail::parseObject(text, j, why)) return;
    long long v = 0;
    if (const auto it = j.find("id"); it != j.end() && detail::wholeNumber(*it, 0, (1LL << 53), v)) id = static_cast<std::uint64_t>(v);
    if (const auto it = j.find("clients"); it != j.end() && detail::wholeNumber(*it, 0, 100000, v)) clients = static_cast<int>(v);
}

inline bool decodeReply(const std::string& text, engineproto::Reply& out, std::string& why) {
    detail::json j;
    if (!detail::parseObject(text, j, why) || !detail::typeIs(j, "reply", why)) return false;
    engineproto::Reply r;
    long long v = 0;
    if (const auto it = j.find("id"); it != j.end()) {
        if (!detail::wholeNumber(*it, 0, (1LL << 53), v)) { why = "id is not a count"; return false; }
        r.id = static_cast<std::uint64_t>(v);
    }
    const auto ir = j.find("result");
    if (ir == j.end() || !ir->is_string()) { why = "reply without a result"; return false; }
    const std::string& res = ir->get_ref<const std::string&>();
    if      (res == "ok")      r.result = engineproto::Result::Ok;
    else if (res == "refused") r.result = engineproto::Result::Refused;
    else if (res == "bad")     r.result = engineproto::Result::BadArgument;
    else { why = "unknown result"; return false; }
    if (const auto it = j.find("message"); it != j.end()) {
        if (!it->is_string()) { why = "message is not text"; return false; }
        r.message = it->get<std::string>();
    }
    if (const auto it = j.find("row_changed"); it != j.end()) {
        if (!it->is_boolean()) { why = "row_changed is not yes or no"; return false; }
        r.row_changed = it->get<bool>();
    }
    if (const auto it = j.find("started"); it != j.end()) {
        if (!it->is_boolean()) { why = "started is not yes or no"; return false; }
        r.started = it->get<bool>();
    }
    if (const auto it = j.find("code"); it != j.end()) {
        if (!detail::wholeNumber(*it, -1000000, 1000000, v)) { why = "code is not a number"; return false; }
        r.code = static_cast<int>(v);
    }
    out = r;
    return true;
}

inline bool decodeStatus(const std::string& text, engineproto::Status& out, std::string& why) {
    detail::json j;
    if (!detail::parseObject(text, j, why) || !detail::typeIs(j, "status", why)) return false;
    engineproto::Status s;
    auto str = [&](const char* k, std::string& dst) {
        const auto it = j.find(k);
        if (it == j.end()) return true;
        if (!it->is_string()) { why = std::string(k) + " is not text"; return false; }
        dst = it->get<std::string>();
        return true;
    };
    auto num = [&](const char* k, double& dst) {
        const auto it = j.find(k);
        if (it == j.end()) return true;
        if (!it->is_number()) { why = std::string(k) + " is not a number"; return false; }
        dst = it->get<double>();
        if (!std::isfinite(dst)) { why = std::string(k) + " is not a number"; return false; }
        return true;
    };
    auto whole = [&](const char* k, long long lo, long long hi, long long& dst) {
        const auto it = j.find(k);
        if (it == j.end()) return true;
        if (!detail::wholeNumber(*it, lo, hi, dst)) { why = std::string(k) + " is not a whole number in range"; return false; }
        return true;
    };
    auto flag = [&](const char* k, bool& dst) {
        const auto it = j.find(k);
        if (it == j.end()) return true;
        if (!it->is_boolean()) { why = std::string(k) + " is not yes or no"; return false; }
        dst = it->get<bool>();
        return true;
    };
    long long protocol = s.protocol, volume = 0, ql = 0, pl = 0, pi = 0, prev = 0, pgen = 0, dt = 0;
    if (!whole("protocol", 1, 1000000, protocol) || !str("version", s.version) || !str("state", s.state)
        || !str("path", s.path) || !str("title", s.title) || !str("artist", s.artist) || !str("album", s.album)
        || !num("position", s.position) || !num("duration", s.duration)
        || !whole("volume", 0, 200, volume) || !flag("shuffle", s.shuffle) || !str("repeat", s.repeat)
        || !whole("queue_length", 0, 10000000, ql) || !whole("playlist_length", 0, 10000000, pl)
        || !whole("playlist_index", 0, 10000000, pi) || !flag("stream", s.stream) || !flag("recording", s.recording)
        || !whole("playlist_revision", 0, (1LL << 62), prev) || !whole("play_generation", 0, (1LL << 62), pgen)
        || !str("disc_drive", s.disc_drive) || !str("disc_id", s.disc_id) || !whole("disc_tracks", 0, 1000, dt)
        || !flag("disc_plays", s.disc_plays) || !str("disc_waits", s.disc_waits))
        return false;
    if (s.state != "playing" && s.state != "paused" && s.state != "stopped") { why = "unknown state"; return false; }
    s.protocol = static_cast<int>(protocol); s.volume = static_cast<int>(volume);
    s.queue_length = static_cast<int>(ql); s.playlist_length = static_cast<int>(pl); s.playlist_index = static_cast<int>(pi); s.disc_tracks = static_cast<int>(dt);
    s.playlist_revision = static_cast<std::uint64_t>(prev); s.play_generation = static_cast<std::uint64_t>(pgen);
    out = s;
    return true;
}

inline bool decodeBye(const std::string& text, std::string& why_they_left, std::string& why) {
    detail::json j;
    if (!detail::parseObject(text, j, why) || !detail::typeIs(j, "bye", why)) return false;
    const auto it = j.find("why");
    why_they_left = (it != j.end() && it->is_string()) ? it->get<std::string>() : std::string();
    if (why_they_left.size() > 1000) why_they_left.resize(1000);
    return true;
}

} // namespace enginewire
