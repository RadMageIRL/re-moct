// engine_wire_test - include/EngineWire.h by itself.
//
// The format of the engine protocol on a byte stream: frames, and the six
// kinds of message in them. What comes off a pipe or a socket is somebody
// else's bytes, so the reading side is tested hardest: every wrong type, every
// value out of range, every broken frame must be refused with a reason and
// without a throw. Pure, both systems.

#include "EngineWire.h"

#include <cstdio>
#include <string>
#include <vector>

static int g_fail = 0, g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } } while (0)

using namespace enginewire;
using engineproto::Cmd; using engineproto::Command; using engineproto::Reply; using engineproto::Result; using engineproto::Status;

static std::string cmdErr(const std::string& text) { Command c; std::string why; return decodeCommand(text, c, why) ? std::string("<accepted>") : why; }
static bool cmdOk(const std::string& text, Command& c) { std::string why; return decodeCommand(text, c, why); }

static void test_frames() {
    // One frame: the length in front, little endian.
    const std::string f = frame("{\"t\":\"bye\"}");
    CHECK(f.size() == 4 + 11 && (unsigned char)f[0] == 11 && f[1] == 0 && f[2] == 0 && f[3] == 0);
    CHECK(frame("").empty());
    CHECK(frame(std::string(kMaxFrameBytes, 'a')).size() == kMaxFrameBytes + 4);
    CHECK(frame(std::string(kMaxFrameBytes + 1, 'a')).empty());
    {   // a length of 0x00010203 is written low byte first
        const std::string big = frame(std::string(0x010203, 'x'));
        CHECK((unsigned char)big[0] == 0x03 && (unsigned char)big[1] == 0x02 && (unsigned char)big[2] == 0x01 && big[3] == 0);
    }
    // Whole, in one piece.
    { FrameReader r; std::vector<std::string> out; CHECK(r.feed(f.data(), f.size(), out) && out.size() == 1 && out[0] == "{\"t\":\"bye\"}" && r.buffered() == 0); }
    // Byte by byte.
    { FrameReader r; std::vector<std::string> out;
      for (std::size_t i = 0; i < f.size(); ++i) { CHECK(r.feed(&f[i], 1, out)); CHECK(out.size() == (i + 1 == f.size() ? 1u : 0u)); }
      CHECK(out[0] == "{\"t\":\"bye\"}"); }
    // Three frames and the start of a fourth in one piece; the rest later.
    { FrameReader r; std::vector<std::string> out;
      const std::string a = frame("one"), b = frame("two!"), c = frame("3"), d = frame("fourth");
      std::string all = a + b + c + d.substr(0, 6);
      CHECK(r.feed(all.data(), all.size(), out) && out.size() == 3 && out[0] == "one" && out[1] == "two!" && out[2] == "3" && r.buffered() == 6);
      CHECK(r.feed(d.data() + 6, d.size() - 6, out) && out.size() == 4 && out[3] == "fourth" && r.buffered() == 0); }
    // The largest frame is taken; one byte more is not, and nothing is read after it.
    { FrameReader r; std::vector<std::string> out; const std::string big = frame(std::string(kMaxFrameBytes, 'z'));
      CHECK(r.feed(big.data(), big.size(), out) && out.size() == 1 && out[0].size() == kMaxFrameBytes); }
    { FrameReader r; std::vector<std::string> out;
      const unsigned char hdr[4] = { 0x01, 0x00, 0x10, 0x00 };                 // 1 MiB + 1
      CHECK(!r.feed((const char*)hdr, 4, out) && r.dead() && out.empty());
      CHECK(!r.feed(f.data(), f.size(), out) && out.empty() && r.buffered() == 0); }
    { FrameReader r; std::vector<std::string> out; const unsigned char hdr[4] = { 0xFF, 0xFF, 0xFF, 0xFF };
      CHECK(!r.feed((const char*)hdr, 4, out) && r.dead()); }
    { FrameReader r; std::vector<std::string> out; const unsigned char hdr[4] = { 0, 0, 0, 0 };       // an empty frame is none
      CHECK(!r.feed((const char*)hdr, 4, out) && r.dead()); }
    // A good frame before a bad one is still delivered.
    { FrameReader r; std::vector<std::string> out; std::string s = frame("ok"); s += std::string("\0\0\0\0", 4);
      CHECK(!r.feed(s.data(), s.size(), out) && out.size() == 1 && out[0] == "ok"); }
    // A length that needs its second and third byte is read as it was written.
    { FrameReader r; std::vector<std::string> out; const std::string big = frame(std::string(0x010203, 'y'));
      CHECK(r.feed(big.data(), big.size(), out) && out.size() == 1 && out[0].size() == 0x010203 && r.buffered() == 0); }
    { FrameReader r; std::vector<std::string> out; const std::string mid = frame(std::string(0x0300, 'm')) + frame("tail");
      CHECK(r.feed(mid.data(), mid.size(), out) && out.size() == 2 && out[0].size() == 0x0300 && out[1] == "tail"); }
    // The fourth byte counts too: one that makes the length sixteen megabytes and one is over the limit.
    { FrameReader r; std::vector<std::string> out; const unsigned char hdr[4] = { 0x01, 0x00, 0x00, 0x01 };
      CHECK(!r.feed((const char*)hdr, 4, out) && r.dead()); }
    // Three zero bytes are no verdict yet: the fourth may still make it a length.
    { FrameReader r; std::vector<std::string> out; CHECK(r.feed("\x00\x00\x00", 3, out) && !r.dead() && r.buffered() == 3);
      CHECK(!r.feed("\x00", 1, out) && r.dead()); }
    // Three bytes of a header are not a header yet.
    { FrameReader r; std::vector<std::string> out; CHECK(r.feed("\x05\x00\x00", 3, out) && out.empty() && r.buffered() == 3 && !r.dead()); }
}

static void test_commands() {
    // Every command has a name, each name is one command, and it comes back as it went.
    for (const CmdName& n : kCmdNames) {
        Cmd c; CHECK(cmdOf(n.name, c) && c == n.cmd && std::string(nameOf(n.cmd)) == n.name);
        for (const CmdName& m : kCmdNames) CHECK(&n == &m || std::string(n.name) != m.name);
    }
    CHECK(sizeof(kCmdNames) / sizeof(kCmdNames[0]) == static_cast<std::size_t>(Cmd::CdAppend));                     // one for every command of the protocol
    { Cmd c; CHECK(!cmdOf("", c) && !cmdOf("Play", c) && !cmdOf("play ", c) && !cmdOf("shutdown", c)); }
    CHECK(std::string(nameOf(static_cast<Cmd>(9999))).empty());

    Command c;
    CHECK(cmdOk(encode(Command{ Cmd::Pause, "" }), c) && c.cmd == Cmd::Pause && c.id == 0 && c.text.empty() && c.number == 0.0 && c.index == -1 && !c.flag);
    { Command k{ Cmd::Play, "/m/\xe6\x9d\xb1\xe4\xba\xac/a.cue#cue=03" }; k.id = 41;
      CHECK(cmdOk(encode(k), c) && c.cmd == Cmd::Play && c.text == k.text && c.id == 41); }
    { Command k{ Cmd::SeekBy, "", -30.5 }; k.id = 9007199254740992ULL;
      CHECK(cmdOk(encode(k), c) && c.cmd == Cmd::SeekBy && c.number == -30.5 && c.id == 9007199254740992ULL); }
    CHECK(cmdOk(encode(Command{ Cmd::SetRepeat, "", 0.0, 2 }), c) && c.index == 2);
    CHECK(cmdOk(encode(Command{ Cmd::SetShuffle, "", 0.0, -1, true }), c) && c.flag);
    CHECK(cmdOk(encode(Command{ Cmd::PlayStream, "http://example.invalid/live", 0.0, 7 }), c) && c.index == 7 && c.text == "http://example.invalid/live");
    CHECK(cmdOk(encode(Command{ Cmd::PlayRow, "", 0.0, 0 }), c) && c.index == 0);          // index 0 is written, although it looks like nothing
    // Written by hand, with a field nobody knows: taken.
    CHECK(cmdOk(R"({"t":"cmd","cmd":"volume","number":25,"colour":"blue","id":3})", c) && c.cmd == Cmd::SetVolume && c.number == 25.0 && c.id == 3);
    CHECK(cmdOk(R"({"t":"cmd","cmd":"seek_to","number":12})", c) && c.number == 12.0);     // a whole number where a number is wanted
    CHECK(cmdOk(R"({"cmd":"next","t":"cmd"})", c) && c.cmd == Cmd::Next);

    // Not a command at all.
    CHECK(cmdErr("") == "not JSON");
    CHECK(cmdErr("{") == "not JSON");
    CHECK(cmdErr("play") == "not JSON");
    CHECK(cmdErr(std::string("{\"t\":\"cmd\",\"cmd\":\"pause\"}") + "x") == "not JSON");   // something after the object
    CHECK(cmdErr(std::string("{\"t\":\"cmd\",\"cmd\":\"pause\"}") + std::string(1, '\0')) == "not JSON");   // even a zero byte
    CHECK(cmdErr(std::string("{\"t\":\"cmd\",\"cmd\":\"pause\"}{}")) == "not JSON");
    CHECK(cmdErr(std::string("{\"t\":\"cmd\",\"cmd\":\"pause\"}") + std::string(1, '\0') + "{\"t\":\"cmd\",\"cmd\":\"stop\"}") == "not JSON");   // nothing may hide behind one
    CHECK(kindOf(std::string("{\"t\":\"bye\"}") + std::string(1, '\0')).empty());
    CHECK(cmdErr("[1,2]") == "not an object");
    CHECK(cmdErr("\"cmd\"") == "not an object");
    CHECK(cmdErr("null") == "not an object");
    CHECK(cmdErr("{}") == "not a cmd");
    CHECK(cmdErr(R"({"t":"reply","cmd":"pause"})") == "not a cmd");
    CHECK(cmdErr(R"({"t":7,"cmd":"pause"})") == "not a cmd");
    CHECK(cmdErr(R"({"t":"cmd"})") == "unknown command");
    CHECK(cmdErr(R"({"t":"cmd","cmd":"explode"})") == "unknown command");
    CHECK(cmdErr(R"({"t":"cmd","cmd":4})") == "unknown command");
    CHECK(cmdErr(R"({"t":"cmd","cmd":"PAUSE"})") == "unknown command");
    // A known field of the wrong kind.
    CHECK(cmdErr(R"({"t":"cmd","cmd":"pause","id":-1})") == "id is not a count");
    CHECK(cmdErr(R"({"t":"cmd","cmd":"pause","id":1.5})") == "id is not a count");
    CHECK(cmdErr(R"({"t":"cmd","cmd":"pause","id":"7"})") == "id is not a count");
    CHECK(cmdErr(R"({"t":"cmd","cmd":"pause","id":9007199254740993})") == "id is not a count");
    CHECK(cmdErr(R"({"t":"cmd","cmd":"play","text":5})") == "text is not text");
    CHECK(cmdErr(R"({"t":"cmd","cmd":"play","text":["a"]})") == "text is not text");
    CHECK(cmdErr(R"({"t":"cmd","cmd":"seek_by","number":"30"})") == "number is not a number");
    CHECK(cmdErr(R"({"t":"cmd","cmd":"seek_by","number":true})") == "number is not a number");
    CHECK(cmdErr(R"({"t":"cmd","cmd":"seek_by","number":1e999})") != "<accepted>");        // no such number
    CHECK(cmdErr(R"({"t":"cmd","cmd":"repeat","index":1.5})") == "index is not a whole number");
    CHECK(cmdErr(R"({"t":"cmd","cmd":"repeat","index":"1"})") == "index is not a whole number");
    CHECK(cmdErr(R"({"t":"cmd","cmd":"repeat","index":2147483648})") == "index is not a whole number");
    CHECK(cmdErr(R"({"t":"cmd","cmd":"repeat","index":-2147483649})") == "index is not a whole number");
    CHECK(cmdErr(R"({"t":"cmd","cmd":"shuffle","flag":1})") == "flag is not yes or no");
    CHECK(cmdErr(R"({"t":"cmd","cmd":"shuffle","flag":"true"})") == "flag is not yes or no");
    // Right kinds, wrong values: the same gate as inside the process.
    CHECK(cmdErr(R"({"t":"cmd","cmd":"play"})") == "nothing to play was named");
    CHECK(cmdErr(R"({"t":"cmd","cmd":"play","text":"a\nb"})") == "the name holds a control character");
    CHECK(cmdErr(R"({"t":"cmd","cmd":"play","text":"a\u0000b"})") == "the name holds a control character");
    CHECK(cmdErr("{\"t\":\"cmd\",\"cmd\":\"play\",\"text\":\"" + std::string(engineproto::kMaxTextBytes + 1, 'a') + "\"}") == "the name is too long");
    CHECK(cmdErr(R"({"t":"cmd","cmd":"volume","number":201})") == "the volume is 0 to 200");
    CHECK(cmdErr(R"({"t":"cmd","cmd":"seek_to","number":-1})") == "the position is out of range");
    CHECK(cmdErr(R"({"t":"cmd","cmd":"repeat","index":3})") == "repeat is off, one or all");
    CHECK(cmdErr(R"({"t":"cmd","cmd":"repeat"})") == "repeat is off, one or all");       // the index was not given
    CHECK(cmdErr(R"({"t":"cmd","cmd":"sleep","index":1441})") == "the sleep timer is 0 to 1440 minutes");
    CHECK(cmdErr(R"({"t":"cmd","cmd":"play_row","index":-1})") == "no such row");
    // Text that is no UTF-8 does not parse as JSON at all.
    CHECK(cmdErr("{\"t\":\"cmd\",\"cmd\":\"play\",\"text\":\"a\xff" "b\"}") == "not JSON");
    // A refused command leaves the caller's command alone.
    { Command keep{ Cmd::Stop, "" }; std::string why; CHECK(!decodeCommand(R"({"t":"cmd","cmd":"volume","number":999})", keep, why) && keep.cmd == Cmd::Stop); }
    // Deep nesting and long junk are refused, not followed.
    CHECK(cmdErr(std::string(100000, '[')) == "not JSON");
    CHECK(cmdErr(std::string(200000, '[') + std::string(200000, ']')) == "not an object");
    CHECK(cmdErr("{\"t\":\"cmd\",\"cmd\":\"pause\",\"x\":" + std::string(50000, '[') + std::string(50000, ']') + "}") == "<accepted>");   // unknown, ignored
}

static void test_replies() {
    Reply r; r.id = 12; r.result = Result::Refused; r.message = "no such row"; r.row_changed = true; r.started = false;
    Reply b; std::string why;
    CHECK(decodeReply(encode(r), b, why) && b.id == 12 && b.result == Result::Refused && b.message == "no such row" && b.row_changed && !b.started);
    Reply ok; ok.id = 1;
    CHECK(decodeReply(encode(ok), b, why) && b.result == Result::Ok && b.message.empty() && !b.row_changed && b.started);
    Reply bad; bad.result = Result::BadArgument; bad.message = "the volume is 0 to 200";
    CHECK(decodeReply(encode(bad), b, why) && b.result == Result::BadArgument && b.message == "the volume is 0 to 200");
    CHECK(encode(ok).find("message") == std::string::npos);                   // nothing to say, nothing said
    CHECK(!decodeReply(R"({"t":"reply","id":1})", b, why) && why == "reply without a result");
    CHECK(!decodeReply(R"({"t":"reply","id":1,"result":"maybe"})", b, why) && why == "unknown result");
    CHECK(!decodeReply(R"({"t":"reply","id":-4,"result":"ok"})", b, why) && why == "id is not a count");
    CHECK(!decodeReply(R"({"t":"reply","result":"ok","message":7})", b, why) && why == "message is not text");
    CHECK(!decodeReply(R"({"t":"reply","result":"ok","row_changed":"yes"})", b, why) && why == "row_changed is not yes or no");
    CHECK(!decodeReply(R"({"t":"reply","result":"ok","started":0})", b, why) && why == "started is not yes or no");
    CHECK(!decodeReply(R"({"t":"cmd","cmd":"pause"})", b, why) && why == "not a reply");
    CHECK(!decodeReply("nonsense", b, why) && why == "not JSON");
    CHECK(decodeReply(R"({"t":"reply","result":"ok","later":[1,2,3]})", b, why) && b.started);
}

static void test_status() {
    Status s; s.version = "1.7.0-dev.1-x.detach.2"; s.state = "playing"; s.path = "/m/\xe6\x9d\xb1\xe4\xba\xac.flac";
    s.title = "\xe3\x81\x95\xe3\x81\x8f\xe3\x82\x89"; s.artist = "Guest"; s.album = "Nights"; s.position = 12.25; s.duration = 240.0;
    s.volume = 135; s.shuffle = true; s.repeat = "all"; s.queue_length = 2; s.playlist_length = 40; s.playlist_index = 7;
    s.stream = false; s.recording = true; s.playlist_revision = 99; s.play_generation = 1234567890123ULL;
    Status b; std::string why;
    CHECK(decodeStatus(encode(s), b, why));
    CHECK(b.protocol == engineproto::kProtocolVersion && b.version == s.version && b.state == "playing" && b.path == s.path && b.title == s.title && b.artist == "Guest" && b.album == "Nights");
    CHECK(b.position == 12.25 && b.duration == 240.0 && b.volume == 135 && b.shuffle && b.repeat == "all");
    CHECK(b.queue_length == 2 && b.playlist_length == 40 && b.playlist_index == 7 && !b.stream && b.recording);
    CHECK(b.playlist_revision == 99 && b.play_generation == 1234567890123ULL);
    CHECK(engineproto::sameSituation(s, b));
    // A tag with bytes that are no UTF-8 does not stop the status from being written.
    Status ugly = s; ugly.title = "caf\xe9"; ugly.artist = std::string("a\0b", 3);
    CHECK(decodeStatus(encode(ugly), b, why) && b.title == "caf\xef\xbf\xbd" && b.artist == std::string("a\0b", 3));
    // A stopped engine says so with empty fields.
    Status idle; idle.state = "stopped"; idle.repeat = "off";
    CHECK(decodeStatus(encode(idle), b, why) && b.state == "stopped" && b.path.empty() && b.position == 0.0);
    CHECK(!decodeStatus(R"({"t":"status","state":"dancing"})", b, why) && why == "unknown state");
    CHECK(!decodeStatus(R"({"t":"status","state":"playing","volume":201})", b, why) && why == "volume is not a whole number in range");
    CHECK(!decodeStatus(R"({"t":"status","state":"playing","volume":-1})", b, why));
    CHECK(!decodeStatus(R"({"t":"status","state":"playing","position":"3"})", b, why) && why == "position is not a number");
    CHECK(!decodeStatus(R"({"t":"status","state":"playing","title":3})", b, why) && why == "title is not text");
    CHECK(!decodeStatus(R"({"t":"status","state":"playing","shuffle":"on"})", b, why) && why == "shuffle is not yes or no");
    CHECK(!decodeStatus(R"({"t":"status","state":"playing","playlist_index":-1})", b, why));
    CHECK(!decodeStatus(R"({"t":"status","state":"playing","protocol":0})", b, why));
    CHECK(!decodeStatus(R"({"t":"status"})", b, why) && why == "unknown state");
    CHECK(!decodeStatus(R"({"t":"reply","result":"ok"})", b, why) && why == "not a status");
    CHECK(decodeStatus(R"({"t":"status","state":"paused","clients":3,"spectrum":[0.1,0.2]})", b, why) && b.state == "paused");   // a later engine says more
}

static void test_hello_and_bye() {
    Hello h; std::string why;
    CHECK(decodeHello(hello("1.7.0-dev.1-x.detach.2", "remoct-x"), h, why) && h.protocol == engineproto::kProtocolVersion && h.version == "1.7.0-dev.1-x.detach.2" && h.app == "remoct-x");
    CHECK(protocolMismatch(engineproto::kProtocolVersion, h, "engine").empty());
    { Hello old; old.protocol = 1; old.version = "1.7.0";
      CHECK(protocolMismatch(2, old, "engine") == "the engine (1.7.0) is older: it speaks protocol 1, this side speaks 2"); }
    { Hello young; young.protocol = 3;
      CHECK(protocolMismatch(2, young, "client") == "the client is newer: it speaks protocol 3, this side speaks 2"); }
    CHECK(!decodeHello(R"({"t":"hello"})", h, why) && why == "hello without a protocol number");
    CHECK(!decodeHello(R"({"t":"hello","protocol":"1"})", h, why));
    CHECK(!decodeHello(R"({"t":"hello","protocol":0})", h, why));
    CHECK(!decodeHello(R"({"t":"hello","protocol":1,"version":2})", h, why) && why == "version is not text");
    CHECK(!decodeHello(R"({"t":"hello","protocol":1,"app":[]})", h, why) && why == "app is not text");
    CHECK(!decodeHello("{\"t\":\"hello\",\"protocol\":1,\"version\":\"" + std::string(201, 'v') + "\"}", h, why) && why == "hello is too long");
    CHECK(!decodeHello(R"({"t":"cmd","cmd":"pause"})", h, why) && why == "not a hello");
    CHECK(decodeHello(R"({"t":"hello","protocol":7})", h, why) && h.protocol == 7 && h.version.empty());
    { Hello keep; keep.protocol = 5; keep.version = "kept";                    // a refused hello leaves the caller's alone
      CHECK(!decodeHello(R"({"t":"hello","protocol":1,"app":7})", keep, why) && keep.protocol == 5 && keep.version == "kept"); }
    std::string left;
    CHECK(decodeBye(bye("shutting down"), left, why) && left == "shutting down");
    CHECK(decodeBye(R"({"t":"bye"})", left, why) && left.empty());
    CHECK(decodeBye("{\"t\":\"bye\",\"why\":\"" + std::string(5000, 'w') + "\"}", left, why) && left.size() == 1000);
    CHECK(!decodeBye(R"({"t":"hello","protocol":1})", left, why));
    // What kind of message is this?
    CHECK(kindOf(hello("v", "a")) == "hello" && kindOf(bye("x")) == "bye" && kindOf(encode(Command{ Cmd::Stop, "" })) == "cmd");
    CHECK(kindOf(encode(Reply())) == "reply" && kindOf(encode(Status())) == "status");
    CHECK(kindOf("") .empty() && kindOf("[]").empty() && kindOf("{}").empty() && kindOf(R"({"t":5})").empty());
}

static void test_requests_and_lists() {
    Request r; std::string why;
    // An engine command is an engine command; "status" is asked of the server.
    CHECK(decodeRequest(encode(Command{ Cmd::Next, "" }), r, why) && r.kind == Request::Kind::Engine && r.cmd.cmd == Cmd::Next);
    { Command k{ Cmd::GetStatus, "" }; k.id = 9; CHECK(decodeRequest(encode(k), r, why) && r.kind == Request::Kind::Status && r.id == 9); }
    CHECK(!decodeRequest(R"({"t":"cmd","cmd":"volume","number":500})", r, why) && why == "the volume is 0 to 200");
    // The five that only a connection understands.
    // Several playlists: what names one says so, and what does not is written as before.
    { Command k{ Cmd::PlayRow, "", 0.0, 4 }; k.list = 7; CHECK(decodeRequest(encode(k), r, why) && r.cmd.list == 7 && r.cmd.index == 4); k.list = 0; CHECK(encode(k).find("list") == std::string::npos && decodeRequest(encode(k), r, why) && r.cmd.list == 0);
      CHECK(!decodeRequest(R"({"t":"cmd","cmd":"play_row","index":1,"list":-2})", r, why)); CHECK(!decodeRequest(R"({"t":"cmd","cmd":"play_row","index":1,"list":"2"})", r, why)); }
    CHECK(decodeRequest(encodeRequest("rows", 5, {}, 500, 3), r, why) && r.kind == Request::Kind::Rows && r.from == 500 && r.list == 3); CHECK(encodeRequest("rows", 5, {}, 500).find("list") == std::string::npos && decodeRequest(encodeRequest("rows", 5, {}, 500), r, why) && r.list == 0);
    CHECK(decodeRequest(encodeRequest("subscribe", 3), r, why) && r.kind == Request::Kind::Subscribe && r.id == 3);
    CHECK(decodeRequest(encodeRequest("shutdown", 4), r, why) && r.kind == Request::Kind::Shutdown && r.id == 4);
    CHECK(decodeRequest(encodeRequest("queue_list", 5), r, why) && r.kind == Request::Kind::QueueList && r.from == 0);
    CHECK(decodeRequest(encodeRequest("rows", 6, "", 400), r, why) && r.kind == Request::Kind::Rows && r.from == 400 && r.id == 6);
    CHECK(decodeRequest(encodeRequest("queue_save", 7, "/m/saved.m3u"), r, why) && r.kind == Request::Kind::QueueSave && r.text == "/m/saved.m3u");
    CHECK(!decodeRequest(encodeRequest("queue_save", 7), r, why) && why == "no file was named");
    CHECK(!decodeRequest(R"({"t":"cmd","cmd":"queue_save","text":""})", r, why) && why == "no file was named");
    CHECK(!decodeRequest(R"({"t":"cmd","cmd":"queue_save","text":7})", r, why) && why == "no file was named");
    CHECK(!decodeRequest(R"({"t":"cmd","cmd":"queue_save","text":"a\tb"})", r, why) && why == "the name holds a control character");
    CHECK(!decodeRequest(R"({"t":"cmd","cmd":"rows","from":-1})", r, why) && why == "from is not a row");
    CHECK(!decodeRequest(R"({"t":"cmd","cmd":"rows","from":"0"})", r, why) && why == "from is not a row");
    CHECK(!decodeRequest(R"({"t":"cmd","cmd":"subscribe","id":-2})", r, why) && why == "id is not a count");
    CHECK(!decodeRequest(R"({"t":"cmd","cmd":"selfdestruct"})", r, why) && why == "unknown command");
    CHECK(!decodeRequest(R"({"t":"cmd"})", r, why) && why == "unknown command");
    CHECK(!decodeRequest(R"({"t":"reply","result":"ok"})", r, why) && why == "not a cmd");
    { Request keep; keep.kind = Request::Kind::Shutdown; CHECK(!decodeRequest("junk", keep, why) && keep.kind == Request::Kind::Shutdown); }
    { Request keep; keep.id = 99; keep.kind = Request::Kind::Shutdown;            // refused late, after its id was read: still not the caller's
      CHECK(!decodeRequest(R"({"t":"cmd","cmd":"rows","id":5,"from":-1})", keep, why) && keep.id == 99 && keep.kind == Request::Kind::Shutdown);
      CHECK(!decodeRequest(R"({"t":"cmd","cmd":"queue_save","id":6,"text":""})", keep, why) && keep.id == 99 && keep.text.empty()); }
    // A list.
    std::vector<Row> rows = { { "/m/a.flac", "Artist - A", 201 }, { "/m/\xe6\x9d\xb1.cue#cue=02", "\xe3\x81\x95\xe3\x81\x8f\xe3\x82\x89", 0 } };
    List l;
    CHECK(decodeList(encodeList(11, "queue", 40, 42, rows), l, why) && l.id == 11 && l.what == "queue" && l.from == 40 && l.total == 42);
    CHECK(l.rows.size() == 2 && l.rows[0].path == "/m/a.flac" && l.rows[0].title == "Artist - A" && l.rows[0].duration == 201 && l.rows[1].path == rows[1].path && l.rows[1].title == rows[1].title);
    CHECK(decodeList(encodeList(1, "rows", 0, 0, {}), l, why) && l.rows.empty() && l.total == 0);
    CHECK(!decodeList(R"({"t":"list","id":1})", l, why) && why == "a list without items");
    CHECK(!decodeList(R"({"t":"list","items":{}})", l, why) && why == "a list without items");
    CHECK(!decodeList(R"({"t":"list","items":[7]})", l, why) && why == "a row is not an object");
    CHECK(!decodeList(R"({"t":"list","items":[{"path":1}]})", l, why) && why == "path is not text");
    CHECK(!decodeList(R"({"t":"list","items":[{"title":[]}]})", l, why) && why == "title is not text");
    CHECK(!decodeList(R"({"t":"list","items":[{"duration":-1}]})", l, why) && why == "duration is not a count");
    CHECK(!decodeList(R"({"t":"list","items":[],"total":-1})", l, why) && why == "total is not a count");
    CHECK(!decodeList(R"({"t":"list","items":[],"from":-1})", l, why) && why == "from is not a row");
    CHECK(!decodeList(R"({"t":"status","state":"stopped"})", l, why) && why == "not a list");
    { std::vector<Row> many((std::size_t)kMaxRowsPerList, Row{ "/m/x", "x", 1 });
      CHECK(decodeList(encodeList(1, "rows", 0, 5000, many), l, why) && (int)l.rows.size() == kMaxRowsPerList);
      many.push_back(Row{ "/m/y", "y", 1 });
      CHECK(!decodeList(encodeList(1, "rows", 0, 5000, many), l, why) && why == "too many rows in one list"); }
    // A full list of long rows still fits a frame with room to spare.
    { std::vector<Row> fat((std::size_t)kMaxRowsPerList, Row{ std::string(engineproto::kMaxTextBytes, 'p'), std::string(500, 't'), 1 });
      CHECK(!frame(encodeList(1, "rows", 0, 200, fat)).empty()); }
    // What a status may carry beside its fields.
    std::uint64_t id = 99; int clients = 99;
    statusExtras(encode(Status(), 12, 3), id, clients); CHECK(id == 12 && clients == 3);
    statusExtras(encode(Status()), id, clients);        CHECK(id == 0 && clients == -1);
    statusExtras("junk", id, clients);                  CHECK(id == 0 && clients == -1);
    { Status b; CHECK(decodeStatus(encode(Status(), 12, 3), b, why) == false); }      // a default status has no state
    { Status s2; s2.state = "stopped"; Status b; CHECK(decodeStatus(encode(s2, 12, 3), b, why) && b.state == "stopped"); }
}

int main() {
    test_requests_and_lists();
    test_frames();
    test_commands();
    test_replies();
    test_status();
    test_hello_and_bye();
    if (g_fail == 0) std::printf("engine_wire_test: ALL PASS (%d checks)\n", g_checks);
    else             std::printf("engine_wire_test: %d FAILURE(S) of %d checks\n", g_fail, g_checks);
    return g_fail != 0;
}
