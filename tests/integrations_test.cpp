// integrations_test - the media card and Discord as the engine's (Integrations.h),
// with an imitation of the card, of Discord's pipe and of every search. No
// window, no bus, no network. Experimental (detachable engine, step F4).

#include "ArtFetch.h"
#include "CoverArt.h"
#include "Integrations.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

// The real ways are not linked here, and none may be reached.
static std::atomic<int> g_real { 0 };
namespace artfetch {
Bytes embeddedCover(const std::string&) { ++g_real; return {}; }
Bytes episodeCover(const std::string&, bool, const std::string&) { ++g_real; return {}; }
Bytes stationCover(const std::string&, const std::string&, const std::string&) { ++g_real; return {}; }
Bytes logo() { ++g_real; return {}; }
}
namespace CoverArt {
std::string urlByText(const std::string&, const std::string&) { ++g_real; return {}; }
std::string urlBySong(const std::string&, const std::string&) { ++g_real; return {}; }
}

using Bytes = std::vector<std::uint8_t>;

struct FakeCard : core::IMediaControl {
    std::mutex m;
    std::vector<core::MediaMeta> shown; std::vector<core::MediaStatus> status;
    int clears = 0; std::atomic<int> pumps { 0 }, positions { 0 }, slow_ms { 0 }; std::atomic<double> pos { 0 }, dur { 0 };
    std::atomic<core::MediaStatus> last { core::MediaStatus::Stopped };
    Bytes logo;
    std::function<void(core::MediaEvent)> handler;
    void updateNowPlaying(const core::MediaMeta& x, core::MediaStatus s, double, double) override { std::lock_guard<std::mutex> l(m); shown.push_back(x); status.push_back(s); }
    void updatePosition(double p, double d, core::MediaStatus s) override { if (slow_ms) std::this_thread::sleep_for(std::chrono::milliseconds(slow_ms)); std::lock_guard<std::mutex> l(m); pos = p; dur = d; last = s; ++positions; }
    void clear() override { std::lock_guard<std::mutex> l(m); ++clears; }
    void setDefaultArt(Bytes b) override { std::lock_guard<std::mutex> l(m); logo = std::move(b); }
    void setCommandHandler(std::function<void(core::MediaEvent)> h) override { std::lock_guard<std::mutex> l(m); handler = std::move(h); }
    void pump() override { std::lock_guard<std::mutex> l(m); ++pumps; }
    void press(core::MediaCommand c, double s = 0) { std::function<void(core::MediaEvent)> h; { std::lock_guard<std::mutex> l(m); h = handler; } if (h) h({ c, s }); }
    bool wired() { std::lock_guard<std::mutex> l(m); return static_cast<bool>(handler); }
    Bytes defaultArt() { std::lock_guard<std::mutex> l(m); return logo; }
    std::size_t count() { std::lock_guard<std::mutex> l(m); return shown.size(); }
    core::MediaMeta back() { std::lock_guard<std::mutex> l(m); return shown.empty() ? core::MediaMeta{} : shown.back(); }
    int cleared() { std::lock_guard<std::mutex> l(m); return clears; }
};

// Discord's side of the pipe: answers every frame, keeps what was said.
struct FakePipe : core::IIpc {
    std::mutex m; std::vector<std::string> said; int open = 0, opened = 0;
    struct Chan : core::IIpcChannel {
        FakePipe& p; std::string answer; explicit Chan(FakePipe& q) : p(q) { std::lock_guard<std::mutex> l(p.m); ++p.open; ++p.opened; }
        ~Chan() override { std::lock_guard<std::mutex> l(p.m); --p.open; }
        bool send(const void* d, std::size_t n) override { { std::lock_guard<std::mutex> l(p.m); p.said.emplace_back(static_cast<const char*>(d) + 8, n - 8); } const std::uint32_t op = 1, len = 2; answer.append(reinterpret_cast<const char*>(&op), 4); answer.append(reinterpret_cast<const char*>(&len), 4); answer += "{}"; return true; }
        bool waitReadable(std::size_t n, int) override { return answer.size() >= n; }
        bool recvSome(void* o, std::size_t n, std::size_t& got) override { got = std::min(n, answer.size()); std::memcpy(o, answer.data(), got); answer.erase(0, got); return got > 0; }
    };
    std::unique_ptr<core::IIpcChannel> connect(const std::string& e) override { if (e != "discord-ipc-0") return nullptr; return std::make_unique<Chan>(*this); }
    std::vector<std::string> activities() { std::lock_guard<std::mutex> l(m); std::vector<std::string> v; for (const auto& s : said) if (s.find("SET_ACTIVITY") != std::string::npos) v.push_back(s); return v; }
};
namespace core { IIpc& ipc() { static FakePipe never; ++g_real; return never; } IMediaControl& mediaControl() { static FakeCard never; ++g_real; return never; } }

static bool until(const std::function<bool()>& p, int ms = 3000) {
    for (int t = 0; t < ms; t += 5) { if (p()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    return p();
}
static bool has(const std::string& s, const std::string& w) { return s.find(w) != std::string::npos; }
static long startOf(const std::string& a) { const auto i = a.find("\"start\":"); return i == std::string::npos ? 0 : std::atol(a.c_str() + i + 8); }

struct Rig {
    FakeCard card; FakePipe pipe;
    std::mutex m; std::vector<engineproto::Command> posted; std::vector<std::string> embedded, station, episode, song, album;
    std::vector<std::pair<std::string, std::size_t>> recorder;
    Bytes station_answer { 9, 9, 9 }; std::string url_answer = "http://img/1"; std::atomic<int> look_ms { 0 };
    std::unique_ptr<Integrations> it;
    Integrations::Facts f;
    Rig() {
        Integrations::Ways w;
        w.media = &card; w.discord_ipc = &pipe;
        w.post = [this](const engineproto::Command& c) { std::lock_guard<std::mutex> l(m); posted.push_back(c); return true; };
        w.recorder_art = [this](const std::string& k, const Bytes& b) { std::lock_guard<std::mutex> l(m); recorder.emplace_back(k, b.size()); };
        w.embedded = [this](const std::string& p) { std::lock_guard<std::mutex> l(m); embedded.push_back(p); return p == "/plain.flac" ? Bytes{} : Bytes{ 1, 2, 3 }; };
        w.station = [this](const std::string& a, const std::string& t, const std::string& u) { if (look_ms) std::this_thread::sleep_for(std::chrono::milliseconds(look_ms)); std::lock_guard<std::mutex> l(m); station.push_back(a + "|" + t + "|" + u); return station_answer; };
        w.episode = [this](const std::string& u, bool feed, const std::string& d) { std::lock_guard<std::mutex> l(m); episode.push_back(u + (feed ? "|feed|" : "|own|") + d); return Bytes{ 7, 7 }; };
        w.song_url = [this](const std::string& a, const std::string& t) { std::lock_guard<std::mutex> l(m); song.push_back(a + "|" + t); return url_answer; };
        w.album_url = [this](const std::string& a, const std::string& t) { if (look_ms) std::this_thread::sleep_for(std::chrono::milliseconds(look_ms)); std::lock_guard<std::mutex> l(m); album.push_back(a + "|" + t); return url_answer; };
        w.logo = [] { return Bytes{ 4, 4, 4, 4 }; };
        it = std::make_unique<Integrations>(std::move(w));
        it->start();
    }
    void look() { it->look(f); }
    void passes(int n) { const auto p = it->passes(); until([&] { return it->passes() >= p + static_cast<std::uint64_t>(n); }); }
    void file(const std::string& path, const std::string& a, const std::string& t, const std::string& al, std::uint64_t play) {
        f.state = PlaybackState::Playing; f.stream = false; f.file = path;
        f.rec = {}; f.rec.kind = nowplaying::Kind::File; f.rec.named = true; f.rec.artist = a; f.rec.title = t; f.rec.album = al; f.rec.play = play; f.rec.duration = 200;
        f.card_duration = 200;
    }
    void stationOn(const std::string& line, const std::string& art = "") {
        f.state = PlaybackState::Playing; f.stream = true; f.station_line = line; f.station_art = art; f.file.clear();
        f.rec = {}; f.rec.kind = nowplaying::Kind::Station; f.rec.radio = true;
        const auto d = line.find(" - ");
        if (d != std::string::npos) { f.rec.named = true; f.rec.artist = line.substr(0, d); f.rec.title = line.substr(d + 3); }
        f.card_position = 12; f.card_duration = 0;
    }
    void stop() { f.state = PlaybackState::Stopped; f.rec = {}; f.stream = false; }
    std::size_t n(const std::vector<std::string>& v) { std::lock_guard<std::mutex> l(m); return v.size(); }
    std::vector<engineproto::Command> takePosted() { std::lock_guard<std::mutex> l(m); auto v = posted; posted.clear(); return v; }
};

static void theCard() {
    Rig r;
    r.file("/a.flac", "A", "One", "Al", 1);
    r.look(); r.passes(3);
    CHECK(r.card.count() == 0 && r.card.positions == 0);                       // switched off: nothing is shown, nothing is read
    CHECK(r.n(r.embedded) == 0);
    r.f.media_on = true; r.f.card_position = 3; r.look(); CHECK(until([&] { return !r.card.defaultArt().empty(); }) && r.card.defaultArt().size() == 4);
    CHECK(until([&] { return r.card.count() == 1; }));
    CHECK(r.card.back().artist == "A" && r.card.back().title == "One" && r.card.back().album == "Al" && r.card.back().art_bytes == Bytes({ 1, 2, 3 }) && r.card.back().art.empty());
    r.f.card_position = 4.5; r.look(); r.passes(5);
    CHECK(r.card.count() == 1 && r.n(r.embedded) == 1);                         // told once, the picture read once
    CHECK(r.card.pos == 4.5 && r.card.dur == 200 && r.card.last == core::MediaStatus::Playing && r.card.pumps > 0);
    r.f.state = PlaybackState::Paused; r.look(); CHECK(until([&] { return r.card.last == core::MediaStatus::Paused; }));
    CHECK(r.card.count() == 1 && r.card.cleared() == 0);
    r.file("/plain.flac", "A", "Two", "", 2); r.look();
    CHECK(until([&] { return r.card.count() == 2; }) && r.card.back().art == core::kMediaArtLogo && r.card.back().art_bytes.empty());   // no picture: the logo
    r.stop(); r.look(); CHECK(until([&] { return r.card.cleared() == 1; })); r.passes(3); CHECK(r.card.cleared() == 1);
    r.file("/plain.flac", "A", "Two", "", 3); r.look(); CHECK(until([&] { return r.card.count() == 3; }));      // the same song after a stop is shown again
    r.f.media_on = false; r.look(); CHECK(until([&] { return r.card.cleared() == 2; }));
    // An episode: its feed's picture, never the file's.
    r.f.media_on = true; r.file("/ep.mp3", "", "Episode", "", 4); r.f.rec.kind = nowplaying::Kind::Episode;
    r.f.episode_art = "http://feed/art"; r.f.episode_art_disk = "/cache/x"; r.f.episode_art_is_feed = true;
    const std::size_t read = r.n(r.embedded); r.look();
    CHECK(until([&] { return !r.card.back().art_bytes.empty() && r.card.back().title == "Episode"; }) && r.card.back().art_bytes == Bytes({ 7, 7 }));
    r.passes(3);
    CHECK(r.n(r.embedded) == read && r.n(r.episode) == 1); { std::lock_guard<std::mutex> l(r.m); CHECK(r.episode[0] == "http://feed/art|feed|/cache/x"); }
    // Stopped for good: nothing is left on the screen.
    const int c = r.card.cleared(); r.it->stop(); CHECK(r.card.cleared() == c + 1); CHECK(!r.card.handler);
}

static void theKeys() {
    using C = core::MediaCommand; using engineproto::Cmd;
    Rig r; r.f.media_on = true; r.file("/a.flac", "A", "One", "Al", 1); r.f.row = 4; r.f.live_position = 10; r.look(); r.passes(2);
    for (C c : { C::Play, C::Pause, C::TogglePause, C::Stop, C::Next, C::Previous }) r.card.press(c);
    CHECK(until([&] { std::lock_guard<std::mutex> l(r.m); return r.posted.size() == 6; }));
    auto p = r.takePosted();
    CHECK(p.size() == 6 && p[0].cmd == Cmd::Resume && p[1].cmd == Cmd::Pause && p[2].cmd == Cmd::Toggle && p[3].cmd == Cmd::Stop && p[4].cmd == Cmd::Next && p[5].cmd == Cmd::Previous);
    // Dragging the slider: many places at once, one seek, to the last.
    for (double t : { 30.0, 45.0, 60.0, 80.0 }) r.card.press(C::SeekToAbs, t);
    CHECK(until([&] { std::lock_guard<std::mutex> l(r.m); return !r.posted.empty(); })); r.passes(5);
    p = r.takePosted(); CHECK(p.size() == 1 && p[0].cmd == Cmd::SeekBy && p[0].number == 70.0);
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    r.card.press(C::SeekByRel, 5); r.card.press(C::SeekByRel, 5); CHECK(until([&] { std::lock_guard<std::mutex> l(r.m); return !r.posted.empty(); })); r.passes(5);
    double sum = 0; for (const auto& k : r.takePosted()) { CHECK(k.cmd == Cmd::SeekBy); sum += k.number; } CHECK(sum == 10.0);
    // A slider that is dragged for a while: ten seeks a second at the most, not one per move.
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    const auto drag = std::chrono::steady_clock::now(); int moves = 0;
    while (std::chrono::steady_clock::now() - drag < std::chrono::milliseconds(900)) { r.card.press(C::SeekToAbs, 20.0 + ++moves); r.look(); r.passes(1); }
    std::this_thread::sleep_for(std::chrono::milliseconds(120)); r.look(); r.passes(3);
    { const std::size_t n = r.takePosted().size(); std::printf("a slider dragged for 900 ms: %d moves, %d seeks\n", moves, (int)n); CHECK(n >= 1 && n <= 11 && (moves < 15 || (int)n < moves)); }
    // While a rip owns a drive the keys work: the engine refuses that drive alone.
    r.f.rip_active = true; r.look(); r.passes(2); r.card.press(C::Next); r.passes(3); { const auto p = r.takePosted(); CHECK(p.size() == 1 && p[0].cmd == Cmd::Next); }
    r.f.rip_active = false; r.look(); r.passes(3); CHECK(r.takePosted().empty());
    // Switched off: the keys do nothing.
    r.f.media_on = false; r.look(); r.passes(2); r.card.press(C::Next); r.passes(3); CHECK(r.takePosted().empty());
}

// A source without a title: the title of the one before it is not its own.
static void withoutATitle() {
    Rig r; r.f.media_on = true;
    r.file("/a.flac", "A", "One", "", 1); r.look(); CHECK(until([&] { return r.card.count() == 1; }));
    r.stationOn(""); r.f.row = 1; r.look(); CHECK(until([&] { return r.card.cleared() == 1; }));
    r.stationOn("B - Song"); r.look(); CHECK(until([&] { return r.card.count() == 2 && r.card.back().title == "Song"; }));
    r.stationOn("Advertisement"); r.look(); r.passes(4); CHECK(r.card.cleared() == 1 && r.card.count() == 2);      // between two songs the last one stays
    r.stationOn(""); r.f.row = 2; r.look(); CHECK(until([&] { return r.card.cleared() == 2; }));                       // another station
    r.passes(2); r.stop(); r.look();                                                                                  // (it was told again that something plays)
    CHECK(until([&] { return r.card.cleared() == 3; })); r.passes(3); CHECK(r.card.cleared() == 3);                    // it stopped: said once, though it had no title
    // Row 2 of another playlist: the number is the same, the file is not.
    r.file("/b.flac", "B", "Two", "", 2); r.look(); CHECK(until([&] { return r.card.count() == 3; }));
    r.file("/c.wav", "", "", "", 3); r.f.rec.named = false; r.look(); CHECK(until([&] { return r.card.cleared() == 4; })); r.passes(3); CHECK(r.card.cleared() == 4);
}

static void theStation() {
    Rig r;
    r.stationOn("Artist - Song"); r.look(); r.passes(4);
    CHECK(r.n(r.station) == 0 && r.it->stationCover().version == 0);           // nobody needs it: it is not looked for
    r.it->wantStationCover();
    CHECK(until([&] { return r.it->stationCover().resolved && r.it->stationCover().bytes; }));
    StationCover c = r.it->stationCover(); CHECK(c.key == "Artist\tSong" && c.bytes->size() == 3);
    { std::lock_guard<std::mutex> l(r.m); CHECK(r.station.size() == 1 && r.station[0] == "Artist|Song|"); }
    // The card shows it too, without another search, and the recorder gets it once per title line.
    r.f.media_on = true; r.f.recording = true; r.look();
    CHECK(until([&] { return r.card.count() >= 1 && r.card.back().art_bytes.size() == 3; })); r.passes(4);
    CHECK(r.n(r.station) == 1); { std::lock_guard<std::mutex> l(r.m); CHECK(r.recorder.size() == 1 && r.recorder[0].first == "Artist - Song" && r.recorder[0].second == 3); }
    // A song that has none: looked for once, not again when it comes back.
    { std::lock_guard<std::mutex> l(r.m); r.station_answer.clear(); }
    r.stationOn("Other - Tune"); r.look(); CHECK(until([&] { return r.it->stationCover().key == "Other\tTune" && r.it->stationCover().resolved; })); CHECK(!r.it->stationCover().bytes);
    CHECK(until([&] { return r.card.back().title == "Tune" && r.card.back().art == core::kMediaArtLogo; }));
    r.stationOn("Advertisement"); r.look(); CHECK(until([&] { return r.it->stationCover().key.empty(); }));
    r.stationOn("Other - Tune"); r.look(); CHECK(until([&] { return r.it->stationCover().key == "Other\tTune"; })); r.passes(3);
    CHECK(r.n(r.station) == 2);
    // The station names a picture itself: that one is taken, and a miss of it is no reason not to ask again.
    { std::lock_guard<std::mutex> l(r.m); r.station_answer = { 5 }; }
    r.stationOn("Other - Tune", "http://st/art.jpg"); r.look(); CHECK(until([&] { return r.it->stationCover().bytes && r.it->stationCover().bytes->size() == 1; }));
    { std::lock_guard<std::mutex> l(r.m); CHECK(r.station.size() == 3 && r.station[2] == "Other|Tune|http://st/art.jpg"); CHECK(r.recorder.size() == 2 && r.recorder[1].first == "Other - Tune"); }
    // The song moves on while a search runs: the late answer is not shown for the new song.
    r.look_ms = 150; r.stationOn("Slow - Search"); r.look(); r.passes(2); r.stationOn("Next - One"); r.look();
    CHECK(until([&] { return r.it->stationCover().key == "Next\tOne" && r.it->stationCover().resolved; }));
    { std::lock_guard<std::mutex> l(r.m); CHECK(r.station.back() == "Next|One|"); }
}

// The cover comes seconds after the song began: the song's clock is not started again by it.
static void discordClock() {
    Rig r; r.look_ms = 2300; r.f.discord_on = true; r.file("/a.flac", "Artist", "Song", "Album", 1); r.f.rec.position = 30; r.look();
    CHECK(until([&] { return r.pipe.activities().size() == 2; }));
    const auto a = r.pipe.activities(); CHECK(a.size() == 2 && has(a[1], "http://img/") && startOf(a[0]) > 0 && startOf(a[0]) == startOf(a[1]));
    // The same for a station that names its picture a little later.
    Rig q; q.f.discord_on = true; q.stationOn("Artist - Song"); q.look(); CHECK(until([&] { return !q.pipe.activities().empty(); }));
    const long began = startOf(q.pipe.activities()[0]); std::this_thread::sleep_for(std::chrono::milliseconds(1200));
    q.f.station_art = "http://st/late.jpg"; q.look();
    CHECK(until([&] { const auto v = q.pipe.activities(); return has(v.back(), "late.jpg"); })); CHECK(began > 0 && startOf(q.pipe.activities().back()) == began);
}

static void discord() {
    Rig r; r.file("/a.flac", "Artist", "Song", "Album", 1); r.f.rec.position = 30; r.look(); r.passes(3);
    // The media card is off: none is made, so no media key of the system can come here. Switched on, there it is.
    CHECK(!r.card.wired() && r.card.defaultArt().empty()); r.f.media_on = true; r.look(); r.passes(2); CHECK(r.card.wired() && !r.card.defaultArt().empty()); r.f.media_on = false; r.look(); r.passes(2);
    CHECK(r.pipe.opened == 0);                                                  // switched off: not even connected
    r.f.discord_on = true; r.look();
    CHECK(until([&] { return r.pipe.activities().size() == 2; }));              // the logo at once, the cover when it is found
    auto a = r.pipe.activities();
    CHECK(has(a[0], "\"details\":\"Song\"") && has(a[0], "\"state\":\"Artist - Album\"") && has(a[0], "remoct_logo") && has(a[1], "http://img/1"));
    CHECK(startOf(a[0]) > 0 && startOf(a[0]) == startOf(a[1]));
    { std::lock_guard<std::mutex> l(r.m); CHECK(r.album.size() == 1 && r.album[0] == "Artist|Album" && r.song.empty()); }
    r.f.rec.position = 31; r.look(); r.passes(5); CHECK(r.pipe.activities().size() == 2);           // nothing new: nothing sent
    // Repeat-one starts it over: a new clock. So does a new play of the same track.
    r.f.rec.position = 0; r.f.replays = 1; r.look(); CHECK(until([&] { return r.pipe.activities().size() == 3; })); CHECK(startOf(r.pipe.activities()[2]) > startOf(a[0]));
    CHECK(has(r.pipe.activities()[2], "http://img/1"));                         // its cover is known
    r.f.rec.play = 2; r.look(); CHECK(until([&] { return r.pipe.activities().size() == 4; }));
    // Stopped, then the same song: cleared, then shown again.
    r.stop(); r.look(); CHECK(until([&] { return r.pipe.activities().size() == 5; })); CHECK(has(r.pipe.activities()[4], "\"activity\":null"));
    r.passes(3); CHECK(r.pipe.activities().size() == 5);
    r.file("/a.flac", "Artist", "Song", "Album", 2); r.look(); CHECK(until([&] { return r.pipe.activities().size() == 6; }));
    // Switched off and on again.
    r.f.discord_on = false; r.look(); CHECK(until([&] { return r.pipe.activities().size() == 7; })); CHECK(has(r.pipe.activities()[6], "\"activity\":null"));
    r.f.discord_on = true; r.look(); CHECK(until([&] { return r.pipe.activities().size() == 8; }));
    // A station that spells the song it is playing another way: no new activity, no new clock.
    r.stationOn("Band - Hit"); r.f.discord_on = true; r.look(); CHECK(until([&] { return r.pipe.activities().size() == 10; }));
    { std::lock_guard<std::mutex> l(r.m); CHECK(r.song.size() == 1 && r.song[0] == "Band|Hit"); }
    r.stationOn("BAND - Hit"); r.look(); r.passes(5); CHECK(r.pipe.activities().size() == 10);
    // A song without a cover is not looked for again and again.
    { std::lock_guard<std::mutex> l(r.m); r.url_answer.clear(); }
    r.stationOn("No - Cover"); r.look(); CHECK(until([&] { return r.n(r.song) == 2; })); r.passes(4);
    r.stationOn("Band - Hit"); r.look(); r.passes(4); const std::size_t looks = r.n(r.song);
    r.stationOn("No - Cover"); r.look(); r.passes(4); CHECK(r.n(r.song) == looks);
    // An episode has its feed's address, and nothing is looked for.
    const std::size_t al = r.n(r.album); r.file("/ep.mp3", "", "Episode", "", 9); r.f.rec.kind = nowplaying::Kind::Episode; r.f.episode_art = "http://feed/art"; r.look();
    CHECK(until([&] { return has(r.pipe.activities().back(), "http://feed/art"); })); CHECK(r.n(r.album) == al);
    const std::size_t before = r.pipe.activities().size(); r.it->stop();
    CHECK(r.pipe.activities().size() == before + 1 && has(r.pipe.activities().back(), "\"activity\":null") && r.pipe.open == 0);
}

// Whatever the outside takes, the engine's tick does not wait for it.
static void neverWaits() {
    Rig r; r.card.slow_ms = 400; r.look_ms = 700; r.f.media_on = true; r.stationOn("A - B"); r.look(); r.passes(1);
    double worst = 0;
    for (int i = 0; i < 200; ++i) {
        const auto t = std::chrono::steady_clock::now(); r.look(); (void)r.it->stationCover();
        worst = std::max(worst, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count());
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(worst < 100.0);
    std::printf("the longest hand-over while the card took 400 ms a call and a search 700 ms: %.2f ms\n", worst);
}

int main() {
    theCard(); withoutATitle(); theKeys(); theStation(); discordClock(); discord(); neverWaits();
    { Integrations::Ways w; FakeCard c; FakePipe p; w.media = &c; w.discord_ipc = &p; w.logo = [] { return Bytes{}; }; Integrations i(std::move(w)); i.stop(); i.start(); i.start(); i.stop(); i.stop(); i.start(); }   // ends in any order
    CHECK(g_real.load() == 0);
    if (g_fail == 0) std::printf("integrations_test: ALL PASS (%d checks)\n", g_checks);
    else             std::printf("integrations_test: %d FAILURE(S) of %d checks\n", g_fail, g_checks);
    return g_fail != 0;
}
