// engine_protocol_test - include/EngineProtocol.h by itself.
//
// The validator is the one gate every command passes before the engine acts
// on it, whoever sent it. Pure data and one function, so it is proven with
// values alone, on both systems: every command with what it needs, and what
// must never get through (no text, too much text, bytes that are no text,
// control characters, numbers that are no numbers or out of range).

#include "EngineProtocol.h"

#include <cmath>
#include <cstdio>
#include <limits>
#include <string>

static int g_fail = 0, g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } } while (0)

using namespace engineproto;

static bool ok(Command c) { std::string why; return validate(c, why) && why.empty(); }
static std::string bad(Command c) { std::string why; return validate(c, why) ? std::string("<accepted>") : why; }

int main() {
    // Commands that carry nothing are always fine.
    for (Cmd c : { Cmd::Pause, Cmd::Resume, Cmd::Toggle, Cmd::Stop, Cmd::Next, Cmd::Previous,
                   Cmd::SetShuffle, Cmd::QueueClear, Cmd::GetStatus })
        CHECK(ok({ c }));

    // Text.
    CHECK(ok({ Cmd::Play, "/music/a.flac" }));
    CHECK(ok({ Cmd::Play, "D:\\Music\\\xe6\x9d\xb1\xe4\xba\xac\\a.cue#cue=03" }));
    CHECK(ok({ Cmd::QueueAdd, "https://example.invalid/stream" }));
    CHECK(bad({ Cmd::Play, "" }) == "nothing to play was named");
    CHECK(bad({ Cmd::QueueAdd, "" }) == "nothing to play was named");
    CHECK(ok({ Cmd::Play, std::string(kMaxTextBytes, 'a') }));
    CHECK(bad({ Cmd::Play, std::string(kMaxTextBytes + 1, 'a') }) == "the name is too long");
    CHECK(bad({ Cmd::Play, "a\xff" "b" }) == "the name is not valid UTF-8");
    CHECK(bad({ Cmd::Play, "\xc0\xaf" }) == "the name is not valid UTF-8");          // overlong
    CHECK(bad({ Cmd::Play, "\xed\xa0\x80" }) == "the name is not valid UTF-8");      // surrogate
    CHECK(bad({ Cmd::Play, "\xe6\x9d" }) == "the name is not valid UTF-8");          // cut
    CHECK(bad({ Cmd::Play, "a\nb" }) == "the name holds a control character");
    CHECK(bad({ Cmd::Play, std::string("a\0b", 3) }) == "the name holds a control character");
    CHECK(bad({ Cmd::Play, "a\x1b[31m" }) == "the name holds a control character");
    CHECK(bad({ Cmd::QueueAdd, "a\x7f" }) == "the name holds a control character");

    // Numbers.
    const double nan = std::numeric_limits<double>::quiet_NaN(), inf = std::numeric_limits<double>::infinity();
    CHECK(ok({ Cmd::SeekTo, "", 0.0 }) && ok({ Cmd::SeekTo, "", 12.5 }) && ok({ Cmd::SeekTo, "", kMaxSeekSeconds }));
    CHECK(bad({ Cmd::SeekTo, "", -0.001 }) == "the position is out of range");
    CHECK(bad({ Cmd::SeekTo, "", kMaxSeekSeconds + 1 }) == "the position is out of range");
    CHECK(bad({ Cmd::SeekTo, "", nan }) == "the position is out of range");
    CHECK(bad({ Cmd::SeekTo, "", inf }) == "the position is out of range");
    CHECK(ok({ Cmd::SeekBy, "", -30.0 }) && ok({ Cmd::SeekBy, "", 30.0 }) && ok({ Cmd::SeekBy, "", -kMaxSeekSeconds }));
    CHECK(bad({ Cmd::SeekBy, "", nan }) == "the distance is out of range");
    CHECK(bad({ Cmd::SeekBy, "", -inf }) == "the distance is out of range");
    CHECK(bad({ Cmd::SeekBy, "", kMaxSeekSeconds * 2 }) == "the distance is out of range");
    CHECK(ok({ Cmd::SetVolume, "", 0.0 }) && ok({ Cmd::SetVolume, "", 25.0 }) && ok({ Cmd::SetVolume, "", 200.0 }));
    CHECK(bad({ Cmd::SetVolume, "", -1.0 }) == "the volume is 0 to 200");
    CHECK(bad({ Cmd::SetVolume, "", 200.5 }) == "the volume is 0 to 200");
    CHECK(bad({ Cmd::SetVolume, "", nan }) == "the volume is 0 to 200");

    CHECK(ok({ Cmd::VolumeBy, "", 5.0 }) && ok({ Cmd::VolumeBy, "", -5.0 }) && ok({ Cmd::VolumeBy, "", -200.0 }));
    CHECK(bad({ Cmd::VolumeBy, "", 200.5 }) == "the volume step is out of range");
    CHECK(bad({ Cmd::VolumeBy, "", nan }) == "the volume step is out of range");
    // The numbers of the commands are the protocol: a later one is added at the end.
    CHECK(static_cast<int>(Cmd::Play) == 1 && static_cast<int>(Cmd::GetStatus) == 16 && static_cast<int>(Cmd::VolumeBy) == 17 && static_cast<int>(Cmd::PlayRow) == 18);
    CHECK(ok({ Cmd::PlayRow, "", 0, 0 }) && ok({ Cmd::PlayRow, "", 0, 41 }));
    CHECK(bad({ Cmd::PlayRow, "", 0, -1 }) == "no such row");
    CHECK(bad({ Cmd::PlayRow, "", 0, 2000000 }) == "no such row");
    CHECK(static_cast<int>(Cmd::PlayPath) == 19 && static_cast<int>(Cmd::PlayStream) == 20);
    CHECK(ok({ Cmd::PlayPath, "/pod/episode.mp3" }));
    CHECK(bad({ Cmd::PlayPath, "" }) == "nothing to play was named");
    CHECK(bad({ Cmd::PlayPath, "a\nb" }) == "the name holds a control character");
    CHECK(ok({ Cmd::PlayStream, "http://example.invalid/live" }) && ok({ Cmd::PlayStream, "http://example.invalid/live", 0, 7 }));
    CHECK(bad({ Cmd::PlayStream, "" }) == "nothing to play was named");
    CHECK(bad({ Cmd::PlayStream, "http://example.invalid/live", 0, -2 }) == "no such row");
    CHECK(bad({ Cmd::PlayStream, "http://example.invalid/live", 0, 2000000 }) == "no such row");
    CHECK(ok({ Cmd::Next, "", 0, -1, true }) && ok({ Cmd::Previous, "", 0, -1, true }));
    CHECK(static_cast<int>(Cmd::SetSleep) == 21 && static_cast<int>(Cmd::ToggleMute) == 22 && ok({ Cmd::ToggleMute }));
    CHECK(static_cast<int>(Cmd::PlaylistAdd) == 23 && static_cast<int>(Cmd::PlaylistRemove) == 24 && static_cast<int>(Cmd::PlaylistClear) == 25);
    CHECK(ok({ Cmd::PlaylistAdd, "/m/album" }) && bad({ Cmd::PlaylistAdd, "" }) == "nothing to play was named");
    CHECK(ok({ Cmd::PlaylistRemove, "", 0, 0 }) && bad({ Cmd::PlaylistRemove, "", 0, -1 }) == "no such row");
    CHECK(ok({ Cmd::PlaylistClear }));

    // The settings of the player (step F2b). Their numbers stand from now on too.
    CHECK(static_cast<int>(Cmd::SetBalance) == 26 && static_cast<int>(Cmd::SpeedBy) == 27 && static_cast<int>(Cmd::SetReplayGain) == 28);
    CHECK(static_cast<int>(Cmd::EqGain) == 29 && static_cast<int>(Cmd::EqEnable) == 30 && static_cast<int>(Cmd::EqReset) == 31);
    CHECK(static_cast<int>(Cmd::SetDevice) == 32 && static_cast<int>(Cmd::PreferDigital) == 33 && static_cast<int>(Cmd::ProbeMinted) == 34);
    CHECK(static_cast<int>(Cmd::RepinMode) == 35 && static_cast<int>(Cmd::DeepLog) == 36 && static_cast<int>(Cmd::RecordStop) == 37);
    CHECK(static_cast<int>(Cmd::CdOpen) == 38 && static_cast<int>(Cmd::CdClose) == 39 && static_cast<int>(Cmd::CdQuietReader) == 40);
    CHECK(static_cast<int>(Cmd::EpisodeMark) == 41 && static_cast<int>(Cmd::EpisodeChosen) == 42 && static_cast<int>(Cmd::BookChosen) == 43);
    CHECK(static_cast<int>(Cmd::RowMoved) == 44 && static_cast<int>(Cmd::CdRipEnds) == 45 && static_cast<int>(Cmd::EpisodeArt) == 46 && static_cast<int>(Cmd::EpisodeChapters) == 47 && static_cast<int>(Cmd::CdOpenAgain) == 48);
    for (const Cmd c : { Cmd::SetReplayGain, Cmd::EqEnable, Cmd::EqReset, Cmd::PreferDigital, Cmd::ProbeMinted, Cmd::DeepLog,
                         Cmd::RecordStop, Cmd::CdClose, Cmd::CdQuietReader, Cmd::EpisodeChosen, Cmd::CdRipEnds, Cmd::EpisodeArt, Cmd::EpisodeChapters }) CHECK(ok({ c }));
    CHECK(ok({ Cmd::SetBalance, "", -1.0 }) && ok({ Cmd::SetBalance, "", 1.0 }) && ok({ Cmd::SetBalance, "", 0.0 }));
    CHECK(!bad({ Cmd::SetBalance, "", 1.01 }).empty() && !bad({ Cmd::SetBalance, "", -1.01 }).empty() && !bad({ Cmd::SetBalance, "", std::nan("") }).empty());
    CHECK(ok({ Cmd::SpeedBy, "", 0.02 }) && ok({ Cmd::SpeedBy, "", -2.0 }) && !bad({ Cmd::SpeedBy, "", 2.1 }).empty() && !bad({ Cmd::SpeedBy, "", std::nan("") }).empty());
    CHECK(ok({ Cmd::EqGain, "", 12.0, 0 }) && ok({ Cmd::EqGain, "", -12.0, 9 }));
    CHECK(!bad({ Cmd::EqGain, "", 0.0, 10 }).empty() && !bad({ Cmd::EqGain, "", 0.0, -1 }).empty() && !bad({ Cmd::EqGain, "", 12.5, 0 }).empty() && !bad({ Cmd::EqGain, "", -12.5, 0 }).empty());
    CHECK(ok({ Cmd::SetDevice, "", 0.0, -1 }) && ok({ Cmd::SetDevice, "Speakers", 0.0, 0 }) && ok({ Cmd::SetDevice, "", 0.0, 3 }));
    CHECK(!bad({ Cmd::SetDevice, "", 0.0, -2 }).empty() && !bad({ Cmd::SetDevice, "", 0.0, 1001 }).empty() && !bad({ Cmd::SetDevice, "a\nb", 0.0, 0 }).empty());
    CHECK(ok({ Cmd::RepinMode, "", 0.0, 0 }) && ok({ Cmd::RepinMode, "", 0.0, 4 }) && !bad({ Cmd::RepinMode, "", 0.0, 5 }).empty() && !bad({ Cmd::RepinMode, "", 0.0, -1 }).empty());
    CHECK(ok({ Cmd::CdOpen, "F" }) && ok({ Cmd::CdOpen, "sr0" }));
    CHECK(!bad({ Cmd::CdOpen, "" }).empty() && !bad({ Cmd::CdOpen, "../sda" }).empty() && !bad({ Cmd::CdOpen, "F:" }).empty() && !bad({ Cmd::CdOpen, std::string(65, 'a') }).empty());
    // The CD beside the playlist.
    CHECK(ok({ Cmd::CdLoad, "F" }) && ok({ Cmd::CdLoad, "" }) && ok({ Cmd::CdForget, "sr0" }) && ok({ Cmd::CdForget, "" }) && ok({ Cmd::CdCheck }) && ok({ Cmd::CdResume }));
    CHECK(ok({ Cmd::CdQuietReader, "F" }) && !bad({ Cmd::CdQuietReader, "F:" }).empty() && !bad({ Cmd::CdLoad, "F,G" }).empty() && !bad({ Cmd::CdLoad, "../sda" }).empty() && !bad({ Cmd::CdForget, std::string(65, 'a') }).empty());
    CHECK(ok({ Cmd::CdLook, "" }) && ok({ Cmd::CdLook, "F,G" }) && ok({ Cmd::CdLook, "sr0,sr1" }) && !bad({ Cmd::CdLook, "F;G" }).empty() && !bad({ Cmd::CdLook, std::string(513, 'a') }).empty());
    CHECK(ok({ Cmd::CdPlayRow, "", 0.0, 0 }) && !bad({ Cmd::CdPlayRow }).empty() && !bad({ Cmd::CdPlayRow, "", 0.0, 1001 }).empty());
    CHECK(ok({ Cmd::CdAppend, "" }) && ok({ Cmd::CdAppend, "0,1,99" }) && ok({ Cmd::CdAppend, "07" }));
    for (const char* t : { "1,", ",1", "1,,2", "100", "-1", "1 2", "a", "," }) CHECK(!bad({ Cmd::CdAppend, t }).empty());
    CHECK(!bad({ Cmd::CdAppend, std::string("1") + [] { std::string s; for (int i = 0; i < 300; ++i) s += ",1"; return s; }() }).empty());
    CHECK(ok({ Cmd::BookChosen, "/m/b.m4b" }) && !bad({ Cmd::BookChosen, "" }).empty() && !bad({ Cmd::BookChosen, std::string(4097, 'a') }).empty());
    {
        Command e; e.cmd = Cmd::EpisodeMark; e.text = "/m/ep.mp3"; e.text2 = "id 1";
        CHECK(ok(e)); e.text2.clear(); CHECK(ok(e));               // a feed may give no id
        e.text2 = std::string(4097, 'i'); CHECK(!bad(e).empty());
        e.text2 = "id"; e.text.clear(); CHECK(!bad(e).empty());
    }
    CHECK(ok({ Cmd::RowMoved }) && ok({ Cmd::RowMoved, "", 0.0, 0 }) && !bad({ Cmd::RowMoved, "", 0.0, -2 }).empty() && !bad({ Cmd::RowMoved, "", 0.0, 1000001 }).empty());
    CHECK(ok({ Cmd::Play, "/m/a.flac", 0, -1, true }));
    CHECK(ok({ Cmd::SetSleep, "", 0, 0 }) && ok({ Cmd::SetSleep, "", 0, 15 }) && ok({ Cmd::SetSleep, "", 0, 1440 }));
    CHECK(bad({ Cmd::SetSleep, "", 0, -1 }) == "the sleep timer is 0 to 1440 minutes");
    CHECK(bad({ Cmd::SetSleep, "", 0, 1441 }) == "the sleep timer is 0 to 1440 minutes");

    // Indices.
    CHECK(ok({ Cmd::SetRepeat, "", 0, 0 }) && ok({ Cmd::SetRepeat, "", 0, 1 }) && ok({ Cmd::SetRepeat, "", 0, 2 }));
    CHECK(bad({ Cmd::SetRepeat, "", 0, 3 }) == "repeat is off, one or all");
    CHECK(bad({ Cmd::SetRepeat, "", 0, -1 }) == "repeat is off, one or all");
    CHECK(ok({ Cmd::QueueRemove, "", 0, 0 }));
    CHECK(bad({ Cmd::QueueRemove, "", 0, -1 }) == "no such entry");
    CHECK(bad({ Cmd::QueueRemove, "", 0, 2000000 }) == "no such entry");

    // A command number that is none.
    Command junk; junk.cmd = static_cast<Cmd>(9999);
    CHECK(bad(junk) == "unknown command");
    junk.cmd = static_cast<Cmd>(static_cast<int>(Cmd::CdAppend) + 1);
    CHECK(bad(junk) == "unknown command");
    junk.cmd = static_cast<Cmd>(0);
    CHECK(bad(junk) == "unknown command");

    // What counts as a change of situation, and what does not.
    Status a; a.state = "playing"; a.path = "/m/a.flac"; a.title = "A"; a.volume = 40; a.repeat = "off"; a.playlist_length = 3;
    Status b = a;
    CHECK(sameSituation(a, b));
    b.position = 99.0; b.duration = 200.0;
    CHECK(sameSituation(a, b));                    // the position is asked for, not announced
    b = a; b.state = "paused";           CHECK(!sameSituation(a, b));
    b = a; b.path = "/m/b.flac";         CHECK(!sameSituation(a, b));
    b = a; b.title = "B";                CHECK(!sameSituation(a, b));
    b = a; b.volume = 41;                CHECK(!sameSituation(a, b));
    b = a; b.shuffle = true;             CHECK(!sameSituation(a, b));
    b = a; b.repeat = "all";             CHECK(!sameSituation(a, b));
    b = a; b.queue_length = 1;           CHECK(!sameSituation(a, b));
    b = a; b.playlist_index = 1;         CHECK(!sameSituation(a, b));
    b = a; b.playlist_revision = 7;      CHECK(!sameSituation(a, b));
    b = a; b.play_generation = 2;        CHECK(!sameSituation(a, b));
    b = a; b.recording = true;           CHECK(!sameSituation(a, b));
    CHECK(Status().protocol == kProtocolVersion && kProtocolVersion == 2);

    if (g_fail == 0) std::printf("engine_protocol_test: ALL PASS (%d checks)\n", g_checks);
    else             std::printf("engine_protocol_test: %d FAILURE(S) of %d checks\n", g_fail, g_checks);
    return g_fail != 0;
}
