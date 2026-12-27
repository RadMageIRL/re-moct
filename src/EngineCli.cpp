// EngineCli.cpp - see the header. Experimental (detachable engine).

#include "EngineCli.h"

#include "CuePath.h"
#include "EngineLink.h"
#include "PlayerWire.h"
#include "StringUtils.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace enginecli {

namespace {

using engineproto::Cmd; using engineproto::Command; using engineproto::Reply; using engineproto::Result; using engineproto::Status;

const char* const kWords[] = { "status", "play", "pause", "resume", "toggle", "stop", "next", "prev", "previous",
                               "volume", "seek", "shuffle", "repeat", "queue", "sleep", "mute", "cd", "shutdown", "attach" };

void say(const std::string& s)  { std::fwrite(s.data(), 1, s.size(), stdout); std::fputc('\n', stdout); }
void fail(const std::string& s) { std::fprintf(stderr, "remoct-x: %s\n", s.c_str()); }

// A name from the command line, as the engine must be given it: the engine's
// working folder is not this one, so a path is made whole here. An address
// stays as it is. A cue track keeps its "#cue=NN".
std::string whole(const std::string& arg) {
    if (isStreamPath(arg) || cdid::isPath(arg)) return arg;
    std::string file = arg, tail;
    if (cue::isCuePath(arg)) {
        const auto at = arg.rfind("#cue=");
        file = arg.substr(0, at); tail = arg.substr(at);
    }
    std::error_code ec;
    const std::filesystem::path p = std::filesystem::absolute(std::filesystem::path(std::u8string(file.begin(), file.end())), ec);
    if (ec) return arg;
    const auto u8 = p.lexically_normal().u8string();
    return std::string(u8.begin(), u8.end()) + tail;
}

std::string clock(double seconds) {
    if (seconds < 0) seconds = 0;
    const long s = static_cast<long>(seconds);
    char b[32];
    if (s >= 3600) std::snprintf(b, sizeof b, "%ld:%02ld:%02ld", s / 3600, (s / 60) % 60, s % 60);
    else           std::snprintf(b, sizeof b, "%ld:%02ld", s / 60, s % 60);
    return b;
}

// "90", "1:30", "1:02:03" as seconds; false for anything else.
bool seconds(const std::string& t, double& out) {
    if (t.empty()) return false;
    double total = 0, part = 0; int colons = 0; bool digit = false, frac = false; double scale = 0.1;
    for (char c : t) {
        if (c >= '0' && c <= '9') { digit = true; if (frac) { part += (c - '0') * scale; scale /= 10; } else part = part * 10 + (c - '0'); }
        else if (c == ':' && !frac && digit && colons < 2) { total = (total + part) * 60; part = 0; ++colons; digit = false; }
        else if (c == '.' && !frac && colons == 0) frac = true;
        else return false;
    }
    if (!digit) return false;
    out = total + part;
    return true;
}

bool wholeNumber(const std::string& t, long& out) {
    if (t.empty() || t.size() > 9) return false;
    long v = 0;
    for (char c : t) { if (c < '0' || c > '9') return false; v = v * 10 + (c - '0'); }
    out = v;
    return true;
}

using enginelink::Link;

// True while a call is only being checked: nothing is sent, the engine's rules
// for values are applied, and what would need an answer stops there.
bool dry_run = false;

// 0: connected and greeted. Otherwise the exit code, with the reason said.
int open(Link& l, const std::string& endpoint, const std::string& version) {
    std::string why;
    switch (enginelink::open(l, endpoint, version, "remoct-x command line", why)) {
        case enginelink::Open::Ok:            return kOk;
        case enginelink::Open::NoEngine:
        case enginelink::Open::NotReachable:  fail(why); return kNoEngine;
        case enginelink::Open::NoAnswer:      fail(why); return kTimeout;
        case enginelink::Open::NotAnEngine:
        case enginelink::Open::OtherProtocol: fail(why); return kProtocol;
    }
    return kTimeout;
}

// One engine command and its reply. The exit code. A CD drive may have to wake up
// first: its commands get more time.
int ask(Link& l, Command c, Reply* out = nullptr, int wait_ms = 5000) {
    c.id = ++l.next_id;
    std::string why;
    if (!engineproto::validate(c, why)) { fail(why); return kUsage; }       // said here, before the engine has to
    if (dry_run) return kOk;                                                // only the rules were wanted
    if (!l.send(enginewire::encode(c))) { fail("the engine closed the connection"); return kTimeout; }
    for (;;) {
        const std::string t = l.next(wait_ms);
        if (t.empty()) { fail(l.ended ? "the engine closed the connection" : "the engine did not answer in time"); return kTimeout; }
        const std::string kind = enginewire::kindOf(t);
        if (kind == "bye") { std::string left; enginewire::decodeBye(t, left, why); fail("the engine ended the connection: " + left); return kRefused; }
        Reply r;
        if (kind != "reply" || !enginewire::decodeReply(t, r, why) || r.id != c.id) continue;
        if (out) *out = r;
        if (r.result == Result::Ok) return kOk;
        fail(r.message.empty() ? "refused" : r.message);
        return r.result == Result::BadArgument ? kUsage : kRefused;
    }
}

int getStatus(Link& l, Status& s, int& clients, std::string* raw = nullptr) {
    if (dry_run) return kNoEngine;                                          // nothing to check, and nothing to go on with
    Command c{ Cmd::GetStatus, "" }; c.id = ++l.next_id;
    if (!l.send(enginewire::encode(c))) { fail("the engine closed the connection"); return kTimeout; }
    for (;;) {
        const std::string t = l.next(5000);
        if (t.empty()) { fail(l.ended ? "the engine closed the connection" : "the engine did not answer in time"); return kTimeout; }
        std::uint64_t id = 0; std::string why;
        enginewire::statusExtras(t, id, clients);
        if (enginewire::kindOf(t) == "status" && id == c.id && enginewire::decodeStatus(t, s, why)) { if (raw) *raw = t; return kOk; }
    }
}

// A whole list, piece by piece.
int getList(Link& l, const char* what, std::vector<enginewire::Row>& rows) {
    rows.clear();
    if (dry_run) return kNoEngine;
    for (int from = 0;;) {
        const std::uint64_t id = ++l.next_id;
        if (!l.send(enginewire::encodeRequest(what, id, "", from))) { fail("the engine closed the connection"); return kTimeout; }
        enginewire::List part;
        for (;;) {
            const std::string t = l.next(5000);
            if (t.empty()) { fail(l.ended ? "the engine closed the connection" : "the engine did not answer in time"); return kTimeout; }
            std::string why;
            if (enginewire::kindOf(t) == "list" && enginewire::decodeList(t, part, why) && part.id == id) break;
        }
        for (auto& r : part.rows) rows.push_back(std::move(r));
        from += static_cast<int>(part.rows.size());
        if (part.rows.empty() || from >= part.total) return kOk;
    }
}

constexpr int kDriveMs = 30000;

// The CD beside the playlist, as the engine has it.
int getDisc(Link& l, CdSheet& out) {
    if (dry_run) return kNoEngine;
    const std::uint64_t id = ++l.next_id;
    if (!l.send(playerwire::askPlain("cd_sheet", id))) { fail("the engine closed the connection"); return kTimeout; }
    for (;;) {
        const std::string t = l.next(5000);
        if (t.empty()) { fail(l.ended ? "the engine closed the connection" : "the engine did not answer in time"); return kTimeout; }
        std::uint64_t got = 0; std::string why;
        if (enginewire::kindOf(t) == "cd" && playerwire::decodeSheet(t, out, got, why) && got == id) return kOk;
    }
}

// A request that only a connection understands, answered with a reply.
int request(Link& l, const char* name, const std::string& text = {}) {
    if (dry_run) return kNoEngine;
    const std::uint64_t id = ++l.next_id;
    if (!l.send(enginewire::encodeRequest(name, id, text))) { fail("the engine closed the connection"); return kTimeout; }
    for (;;) {
        const std::string t = l.next(5000);
        if (t.empty()) { fail(l.ended ? "the engine closed the connection" : "the engine did not answer in time"); return kTimeout; }
        Reply r; std::string why;
        if (enginewire::kindOf(t) != "reply" || !enginewire::decodeReply(t, r, why) || r.id != id) continue;
        if (r.result == Result::Ok) return kOk;
        fail(r.message.empty() ? "refused" : r.message);
        return r.result == Result::BadArgument ? kUsage : kRefused;
    }
}

int usageError(const std::string& what) {
    fail(what);
    std::fprintf(stderr, "%s", usage());
    return kUsage;
}

} // namespace

std::string endpointName(const char* built_in) {
    const char* e = std::getenv("REMOCT_X_ENDPOINT");
    if (e && core::localNameOk(e)) return e;
    return built_in;
}

bool isClientCommand(const std::string& word) {
    for (const char* w : kWords) if (word == w) return true;
    return false;
}

const char* usage() {
    return
        "Commands to a running engine (remoct-x --daemon starts one):\n"
        "  status [--json]              what is playing\n"
        "  play [SOURCE]                play a file, folder, playlist, cue sheet or address in place of the\n"
        "                               playlist; without SOURCE, go on with what is there\n"
        "  pause | resume | toggle | stop | next | prev\n"
        "  volume N | +N | -N           0 to 200\n"
        "  seek SECONDS | M:SS | +N | -N\n"
        "  shuffle on|off               repeat off|one|all\n"
        "  queue add SOURCE...          add to the end of the playlist\n"
        "  queue next SOURCE            play it after the current track, then go on with the playlist\n"
        "  queue list [--json]          the playlist; > marks the current row\n"
        "  queue remove N               the row numbered N in the list\n"
        "  queue clear                  queue save FILE (.m3u .m3u8 .pls .xspf)\n"
        "  cd load [DRIVE]              read the disc in a drive (D, sr0). It gets a list of its own; the\n"
        "                               playlist and what plays stay as they are\n"
        "  cd list [--json]             its tracks; > marks the one that plays from that list\n"
        "  cd play [N]                  play the disc, from its track N\n"
        "  cd add [N...]                add those tracks, or all, to the end of the playlist\n"
        "  cd resume                    go on with what the disc interrupted\n"
        "  cd unload                    let the disc go (nothing is ejected)\n"
        "  sleep MINUTES                stop after that long (0: no sleep timer)\n"
        "  mute                         sound off or on again\n"
        "  shutdown                     end the engine in order\n"
        "  attach                       the RE-MOCT interface on the running engine; Ctrl+Q then D leaves\n"
        "                               it and the music goes on\n"
        "Exit codes: 0 done, 1 refused, 2 wrong call, 3 no engine, 4 engine already running,\n"
        "            5 another protocol, 6 no answer.\n";
}

int connect(Link& l, const std::string& endpoint, const std::string& version) { return open(l, endpoint, version); }

int run(int argc, char** argv, const std::string& endpoint, const std::string& version) {
    std::vector<std::string> a;
    for (int i = 1; i < argc; ++i) a.emplace_back(argv[i]);
    if (a.empty()) return usageError("no command");
    const std::string word = a[0];
    const bool json = a.size() > 1 && a.back() == "--json";
    if (json) a.pop_back();
    auto arg = [&](std::size_t i) -> const std::string& { static const std::string none; return i < a.size() ? a[i] : none; };

    if (word == "attach") {
        if (a.size() != 1) return usageError("'attach' takes no value");
        return kIsAttach;                     // the interface itself: the program goes on with it (main.cpp)
    }

    // First the call is read, whole. What can be seen to be wrong in it is said
    // here, with exit code 2, whether or not an engine runs. Only a call that is
    // right is taken to the engine: `todo` is what will be done there.
    std::function<int(Link&)> todo;
    auto one = [&](Command c) { todo = [c](Link& l) { return ask(l, c); }; };
    if ((word == "pause" || word == "resume" || word == "toggle" || word == "stop" || word == "next" || word == "prev" ||
         word == "previous" || word == "shutdown" || word == "mute" || word == "status") && a.size() != 1)
        return usageError("'" + word + "' takes no value");
    if (json && word != "status" && !((word == "queue" || word == "cd") && arg(1) == "list")) return usageError("--json goes with status, queue list and cd list");

    if (word == "status") {
        todo = [json](Link& l) {
            Status s; int clients = -1; std::string raw;
            if (const int rc = getStatus(l, s, clients, &raw); rc != kOk) return rc;
            if (json) {
                nlohmann::json j = nlohmann::json::parse(raw, nullptr, false);
                if (j.is_object()) { j.erase("t"); j.erase("id"); say(j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)); }
                return static_cast<int>(kOk);
            }
            std::string line = s.state;
            if (s.state != "stopped") {
                const std::string name = s.artist.empty() ? s.title : s.artist + " - " + s.title;
                line += "  " + (name.empty() ? s.path : name);
                line += "  [" + clock(s.position) + (s.duration > 0 ? " / " + clock(s.duration) : "") + "]";
            }
            line += "  vol " + std::to_string(s.volume);
            line += std::string("  shuffle ") + (s.shuffle ? "on" : "off") + "  repeat " + s.repeat;
            line += "  playlist " + std::to_string(s.playlist_length ? s.playlist_index + 1 : 0) + "/" + std::to_string(s.playlist_length);
            if (s.queue_length) line += "  next up " + std::to_string(s.queue_length);
            if (s.recording) line += "  recording";
            if (!s.disc_drive.empty()) line += "  CD in " + s.disc_drive + (s.disc_plays ? " (plays from its own list)" : "");
            say(line);
            return static_cast<int>(kOk);
        };
    } else if (word == "play") {
        if (a.size() > 2) return usageError("play takes one source");
        if (a.size() == 2) { Command c{ Cmd::Play, whole(a[1]) }; c.flag = true; one(c); }
        else todo = [](Link& l) {                          // no source: go on with what is there
            Status s; int clients = -1;
            if (const int rc = getStatus(l, s, clients); rc != kOk) return rc;
            if (s.state == "paused")  return ask(l, { Cmd::Resume, "" });
            if (s.state == "playing") return static_cast<int>(kOk);
            if (!s.disc_waits.empty()) return ask(l, { Cmd::CdResume, "" }, nullptr, kDriveMs);      // what a CD interrupted
            if (s.playlist_length == 0) { fail("the playlist is empty"); return static_cast<int>(kRefused); }
            Command c{ Cmd::PlayRow, "" }; c.index = s.playlist_index;
            return ask(l, c);
        };
    }
    else if (word == "pause")    one({ Cmd::Pause, "" });
    else if (word == "resume")   one({ Cmd::Resume, "" });
    else if (word == "toggle")   one({ Cmd::Toggle, "" });
    else if (word == "stop")     one({ Cmd::Stop, "" });
    else if (word == "next")     one({ Cmd::Next, "" });
    else if (word == "prev" || word == "previous") one({ Cmd::Previous, "" });
    else if (word == "mute")     one({ Cmd::ToggleMute, "" });
    else if (word == "shutdown") todo = [](Link& l) { return request(l, "shutdown"); };
    else if (word == "volume") {
        if (a.size() != 2) return usageError("volume takes one value: N, +N or -N");
        const std::string& v = a[1];
        long n = 0;
        if ((v[0] == '+' || v[0] == '-') && wholeNumber(v.substr(1), n)) { Command c{ Cmd::VolumeBy, "" }; c.number = v[0] == '-' ? -static_cast<double>(n) : static_cast<double>(n); one(c); }
        else if (wholeNumber(v, n)) { Command c{ Cmd::SetVolume, "" }; c.number = static_cast<double>(n); one(c); }
        else return usageError("volume takes N, +N or -N");
    } else if (word == "seek") {
        if (a.size() != 2) return usageError("seek takes one value: seconds, M:SS, +N or -N");
        const std::string& v = a[1];
        double sec = 0;
        if ((v[0] == '+' || v[0] == '-') && seconds(v.substr(1), sec)) { Command c{ Cmd::SeekBy, "" }; c.number = v[0] == '-' ? -sec : sec; one(c); }
        else if (seconds(v, sec)) { Command c{ Cmd::SeekTo, "" }; c.number = sec; one(c); }
        else return usageError("seek takes seconds, M:SS, +N or -N");
    } else if (word == "shuffle") {
        if (a.size() != 2 || (a[1] != "on" && a[1] != "off")) return usageError("shuffle takes on or off");
        Command c{ Cmd::SetShuffle, "" }; c.flag = (a[1] == "on");
        one(c);
    } else if (word == "repeat") {
        const int m = arg(1) == "off" ? 0 : arg(1) == "one" ? 1 : arg(1) == "all" ? 2 : -1;
        if (a.size() != 2 || m < 0) return usageError("repeat takes off, one or all");
        Command c{ Cmd::SetRepeat, "" }; c.index = m;
        one(c);
    } else if (word == "sleep") {
        long n = 0;
        if (a.size() != 2 || !wholeNumber(a[1], n)) return usageError("sleep takes a number of minutes");
        Command c{ Cmd::SetSleep, "" }; c.index = static_cast<int>(n);
        one(c);
    } else if (word == "queue") {
        const std::string sub = arg(1);
        if (sub == "add") {
            if (a.size() < 3) return usageError("queue add takes at least one source");
            std::vector<std::string> names;
            for (std::size_t i = 2; i < a.size(); ++i) names.push_back(whole(a[i]));
            todo = [names](Link& l) {
                for (const std::string& n : names)
                    if (const int rc = ask(l, { Cmd::PlaylistAdd, n }); rc != kOk) return rc;
                return static_cast<int>(kOk);
            };
        } else if (sub == "next") {
            if (a.size() != 3) return usageError("queue next takes one source");
            one({ Cmd::QueueAdd, whole(a[2]) });
        } else if (sub == "list") {
            if (a.size() != 2) return usageError("queue list takes no value");
            todo = [json](Link& l) {
                std::vector<enginewire::Row> rows;
                if (const int rc = getList(l, "rows", rows); rc != kOk) return rc;
                Status s; int clients = -1;
                if (const int rc = getStatus(l, s, clients); rc != kOk) return rc;
                if (json) {
                    nlohmann::json out = nlohmann::json::array();
                    for (std::size_t i = 0; i < rows.size(); ++i)
                        out.push_back({ {"n", i + 1}, {"path", rows[i].path}, {"title", rows[i].title}, {"duration", rows[i].duration},
                                        {"current", s.playlist_length > 0 && static_cast<int>(i) == s.playlist_index} });
                    say(out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
                    return static_cast<int>(kOk);
                }
                for (std::size_t i = 0; i < rows.size(); ++i) {
                    const bool cur = static_cast<int>(i) == s.playlist_index;
                    char head[32]; std::snprintf(head, sizeof head, "%c%3zu. ", cur ? '>' : ' ', i + 1);
                    say(std::string(head) + (rows[i].title.empty() ? rows[i].path : rows[i].title)
                        + (rows[i].duration > 0 ? "  [" + clock(rows[i].duration) + "]" : ""));
                }
                return static_cast<int>(kOk);
            };
        } else if (sub == "remove") {
            long n = 0;
            if (a.size() != 3 || !wholeNumber(a[2], n) || n < 1) return usageError("queue remove takes the number of a row, as queue list shows it");
            Command c{ Cmd::PlaylistRemove, "" }; c.index = static_cast<int>(n - 1);
            one(c);
        } else if (sub == "clear") {
            if (a.size() != 2) return usageError("queue clear takes no value");
            one({ Cmd::PlaylistClear, "" });
        } else if (sub == "save") {
            if (a.size() != 3) return usageError("queue save takes one file");
            const std::string file = whole(a[2]);
            todo = [file](Link& l) { return request(l, "queue_save", file); };
        } else return usageError("queue takes add, next, list, remove, clear or save");
    } else if (word == "cd") {
        const std::string sub = arg(1);
        auto drive = [](std::string d) {                      // "D:", "D:\\" and "/dev/sr0" are drives too
            if (d.rfind("/dev/", 0) == 0) d.erase(0, 5);
            while (!d.empty() && (d.back() == '\\' || d.back() == '/' || d.back() == ':')) d.pop_back();
            if (d.size() == 1 && d[0] >= 'a' && d[0] <= 'z') d[0] = static_cast<char>(d[0] - 'a' + 'A');
            return d;
        };
        auto slow = [&](Command c) { todo = [c](Link& l) { return ask(l, c, nullptr, kDriveMs); }; };
        if (sub == "load") {
            if (a.size() > 3) return usageError("cd load takes one drive");
            const std::string d = drive(arg(2));
            if (a.size() == 3 && d.empty()) return usageError("cd load takes a drive: D, or sr0");
            const Command c{ Cmd::CdLoad, d };
            todo = [c](Link& l) {
                if (const int rc = ask(l, c, nullptr, kDriveMs); rc != kOk || dry_run) return rc;
                CdSheet s;
                if (const int rc = getDisc(l, s); rc != kOk) return rc;
                say("CD in " + s.disc.drive + ": " + std::to_string(s.disc.tracks.size()) + " tracks");
                return static_cast<int>(kOk);
            };
        } else if (sub == "list") {
            if (a.size() != 2) return usageError("cd list takes no value");
            todo = [json](Link& l) {
                CdSheet s; Status st; int clients = -1;
                if (const int rc = getDisc(l, s); rc != kOk) return rc;
                if (!s.disc.loaded()) { fail("no CD is loaded"); return static_cast<int>(kRefused); }
                if (const int rc = getStatus(l, st, clients); rc != kOk) return rc;
                nlohmann::json out = nlohmann::json::array();
                auto row = [&](int n, const std::string& title, int secs) {
                    const std::string path = cdid::make(s.disc.id, n);
                    const bool cur = st.disc_plays && st.state != "stopped" && st.path == path;
                    if (json) { out.push_back({ {"n", n}, {"path", path}, {"title", title}, {"duration", secs}, {"current", cur} }); return; }
                    char head[32]; std::snprintf(head, sizeof head, "%c%3d. ", cur ? '>' : ' ', n);
                    say(head + title + "  [" + clock(secs) + "]");
                };
                auto title = [&](int n) {
                    const auto it = s.titles.find(n);
                    if (it == s.titles.end() || it->second.title.empty()) { char b[24]; std::snprintf(b, sizeof b, "CD Track %02d", n); return std::string(b); }
                    return it->second.artist.empty() ? it->second.title : it->second.artist + " - " + it->second.title;
                };
                if (s.disc.hidden_sec > 0) row(0, title(0), s.disc.hidden_sec);
                for (const auto& t : s.disc.tracks) row(t.number, title(t.number), t.duration_sec);
                if (json) say(out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
                return static_cast<int>(kOk);
            };
        } else if (sub == "play") {
            long n = -1;
            if (a.size() > 3 || (a.size() == 3 && (!wholeNumber(a[2], n) || n > 99))) return usageError("cd play takes the number of a track, as cd list shows it");
            todo = [n](Link& l) {
                CdSheet s;
                if (const int rc = getDisc(l, s); rc != kOk) return rc;
                if (!s.disc.loaded()) { fail("no CD is loaded"); return static_cast<int>(kRefused); }
                Command c{ Cmd::CdPlayRow, "" };
                for (std::size_t i = 0; i < s.rows.size() && c.index < 0; ++i)
                    if (cdTrackNumber(s.rows[i].path) == (n < 0 ? s.disc.tracks.front().number : static_cast<int>(n))) c.index = static_cast<int>(i);
                if (c.index < 0) { fail(s.rows.empty() ? "this disc was loaded into the playlist; play its rows there" : "no such track on this disc"); return static_cast<int>(kRefused); }
                return ask(l, c, nullptr, kDriveMs);
            };
        } else if (sub == "add") {
            std::string t;
            for (std::size_t i = 2; i < a.size(); ++i) {
                long n = 0;
                if (!wholeNumber(a[i], n) || n > 99) return usageError("cd add takes numbers of tracks, as cd list shows them");
                t += (t.empty() ? "" : ",") + std::to_string(n);
            }
            const Command c{ Cmd::CdAppend, t };
            todo = [c](Link& l) {
                Reply r;
                if (const int rc = ask(l, c, &r); rc != kOk || dry_run) return rc;
                say(std::to_string(r.code) + (r.code == 1 ? " track added" : " tracks added"));
                return static_cast<int>(kOk);
            };
        } else if (sub == "resume") {
            if (a.size() != 2) return usageError("cd resume takes no value");
            slow({ Cmd::CdResume, "" });
        } else if (sub == "unload") {
            if (a.size() != 2) return usageError("cd unload takes no value");
            slow({ Cmd::CdForget, "" });
        } else return usageError("cd takes load, list, play, add, resume or unload");
    } else return usageError("unknown command '" + word + "'");

    // A value the engine's own rules refuse (a volume of 500) is a wrong call too,
    // and those rules are known here. They are applied once without a
    // connection, so that a wrong value is exit code 2 with or without an engine.
    Link l;
    if (!todo) return usageError("unknown command '" + word + "'");
    {
        Link dry;                                             // has no connection: nothing is sent
        dry_run = true;
        const int rc = todo(dry);
        dry_run = false;
        if (rc == kUsage) return rc;
    }
    if (const int rc = open(l, endpoint, version); rc != kOk) return rc;
    return todo(l);
}

} // namespace enginecli
