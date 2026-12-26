// scrobble_rule_test - include/NowPlaying.h and include/ScrobbleRule.h by themselves.
//
// The record of what is playing and the rule that decides "now playing" and
// "scrobble" were lines of the UI's services function. They are plain headers
// now, and the engine runs them. This test holds them to what the function did:
// every threshold, every exclusion, and the guards against a second scrobble.
// No audio, no clock: the facts and the time are given.

#include "NowPlaying.h"
#include "ScrobbleRule.h"

#include <cstdio>
#include <string>
#include <vector>

static int g_fail = 0, g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } } while (0)

using nowplaying::Facts; using nowplaying::Record; using nowplaying::Kind; using nowplaying::Keep;
using scrobble::Decision; using scrobble::Rule;
using What = scrobble::Decision::What;

static Facts file(const std::string& artist, const std::string& title, int pos, int dur, std::uint64_t play = 1) {
    Facts f; f.active = true; f.play = play; f.path = "/m/" + title + ".flac";
    f.artist = artist; f.title = title; f.album = "Album"; f.position = pos; f.duration = dur;
    return f;
}
static Facts station(const std::string& line, std::uint64_t play = 0) {
    Facts f; f.active = true; f.play = play; f.station = true; f.station_line = line; f.station_address = "http://example.invalid/live";
    return f;
}
static int count(const std::vector<Decision>& v, What w) { int n = 0; for (const auto& d : v) n += d.what == w; return n; }

// Runs the rule over a file from position `from` to `to`, one look per second.
static std::vector<Decision> play(Rule& rule, Facts f, int from, int to, long& now) {
    std::vector<Decision> all;
    for (int p = from; p <= to; ++p, ++now) {
        f.position = p;
        for (auto& d : rule.step(nowplaying::resolve(f), now)) all.push_back(d);
    }
    return all;
}

static void test_record() {
    // Stopped.
    CHECK(nowplaying::resolve(Facts()).kind == Kind::Nothing && !nowplaying::resolve(Facts()).named);
    // A file.
    Record r = nowplaying::resolve(file("  Shins, The ", " New Slang\t", 12, 231, 7));
    CHECK(r.kind == Kind::File && r.named && r.artist == "The Shins" && r.title == "New Slang" && r.album == "Album");
    CHECK(r.position == 12 && r.duration == 231 && r.play == 7 && !r.radio && r.keep == Keep::No && r.path == "/m/ New Slang\t.flac");
    CHECK(!nowplaying::resolve(file("", "Title", 1, 100)).named);            // music needs both
    CHECK(!nowplaying::resolve(file("Artist", "   ", 1, 100)).named);
    CHECK(nowplaying::resolve(file("", "Title", 1, 100)).kind == Kind::File);   // playing, only not to be shown
    { Facts f = file("Artist", "T", 1, 100); f.paused = true; CHECK(nowplaying::resolve(f).paused && nowplaying::resolve(f).named); }
    // An episode needs a title only, and is marked.
    { Facts f = file("", "Episode 12", 30, 3000); f.episode = true;
      r = nowplaying::resolve(f); CHECK(r.kind == Kind::Episode && r.named && r.artist.empty() && r.keep == Keep::Episode); }
    { Facts f = file("Host", "Episode 12", 30, 3000); f.episode = true; CHECK(nowplaying::resolve(f).keep == Keep::Episode); }
    // A station.
    r = nowplaying::resolve(station("Sia  -  Unstoppable "));
    CHECK(r.kind == Kind::Station && r.named && r.radio && r.artist == "Sia" && r.title == "Unstoppable" && r.position == 0 && r.duration == 0);
    CHECK(r.path == "http://example.invalid/live");
    CHECK(!nowplaying::resolve(station("Station ident without a dash")).named);
    CHECK(nowplaying::resolve(station("Station ident without a dash")).kind == Kind::Station);
    CHECK(!nowplaying::resolve(station("")).named);
    CHECK(!nowplaying::resolve(station(" - Title only")).named);
    CHECK(nowplaying::resolve(station("A - B - C")).artist == "A" && nowplaying::resolve(station("A - B - C")).title == "B - C");
    CHECK(nowplaying::resolve(station("Beatles, The - Help!")).artist == "The Beatles");
    // A CD track with a MusicBrainz match.
    nowplaying::DiscTrack id{ "Tom Sawyer", "Rush", "Moving Pictures" };
    Facts d; d.active = true; d.disc = true; d.disc_track = 1; d.disc_identity = &id; d.disc_position = 61; d.disc_duration = 276; d.play = 3;
    d.artist = "stale"; d.title = "stale file facts"; d.position = 999;
    r = nowplaying::resolve(d);
    CHECK(r.kind == Kind::Disc && r.named && r.artist == "Rush" && r.title == "Tom Sawyer" && r.album == "Moving Pictures");
    CHECK(r.position == 61 && r.duration == 276 && r.keep == Keep::No && r.disc_track == 1);
    // ... whose medium was only assumed.
    d.disc_assumed = true; CHECK(nowplaying::resolve(d).keep == Keep::DiscAssumed && nowplaying::resolve(d).named); d.disc_assumed = false;
    // Track 0, the audio before track 1, is a track.
    d.disc_track = 0; CHECK(nowplaying::resolve(d).kind == Kind::Disc && nowplaying::resolve(d).title == "Tom Sawyer"); d.disc_track = 7;
    // No match: the row's text, else a made-up name; the artist stays empty; never to a history.
    d.disc_identity = nullptr; d.disc_row_title = "Seventh, as typed";
    r = nowplaying::resolve(d);
    CHECK(r.kind == Kind::Disc && r.named && r.artist.empty() && r.title == "Seventh, as typed" && r.keep == Keep::DiscUnmatched);
    d.disc_row_title.clear(); CHECK(nowplaying::resolve(d).title == "CD Track 07" && nowplaying::resolve(d).named);
    d.disc_track = 12; CHECK(nowplaying::resolve(d).title == "CD Track 12");
    d.disc_assumed = true; CHECK(nowplaying::resolve(d).keep == Keep::DiscUnmatched);       // unmatched is tested first
    nowplaying::DiscTrack blank{ "", "Rush", "X" };
    d.disc_identity = &blank; d.disc_assumed = false; CHECK(nowplaying::resolve(d).keep == Keep::DiscUnmatched);   // a match with no title is none
    // The drive is open but plays no track: the file facts apply.
    Facts n = file("Artist", "File Title", 5, 100); n.disc = true; n.disc_track = nowplaying::kNoDiscTrack;
    r = nowplaying::resolve(n);
    CHECK(r.kind == Kind::File && r.title == "File Title" && r.disc_track == nowplaying::kNoDiscTrack);
    n.disc_assumed = true; CHECK(nowplaying::resolve(n).keep == Keep::DiscAssumed);         // as the old test read it: CD mode and assumed
    // A station wins over everything else that may still be set.
    Facts s = station("A - B"); s.disc = true; s.disc_track = 2; s.episode = true; s.artist = "x"; s.title = "y";
    CHECK(nowplaying::resolve(s).kind == Kind::Station && nowplaying::resolve(s).keep == Keep::No && nowplaying::resolve(s).artist == "A");
    s = station("A - B"); s.episode = true;
    CHECK(nowplaying::resolve(s).keep == Keep::No);
    s = station(" - B"); s.episode = true;
    CHECK(!nowplaying::resolve(s).named);                     // and it does not excuse a missing artist there
    // The episode marker means nothing while the drive is open either.
    n = file("", "File Title", 5, 100); n.disc = true; n.episode = true;
    CHECK(!nowplaying::resolve(n).named && nowplaying::resolve(n).kind == Kind::File);
}

static void test_identity() {
    CHECK(normTrackId("Pink Pantheress / Zara Larsson", "Stateside") == normTrackId("PinkPantheress", "Stateside + Zara Larsson"));
    CHECK(normTrackId("A", "B") != normTrackId("A", "C"));
    CHECK(normTrackId("Sia", "Unstoppable") == normTrackId("SIA", "unstoppable"));
    CHECK(normTrackId("A feat. B", "Song") == normTrackId("A", "Song (feat. B)"));
    CHECK(!normTrackId("A", "B").empty());
}

static void test_rule_files() {
    long now = 1000000;
    {   // half the length
        Rule rule; Facts f = file("Artist", "Song", 0, 200);
        auto v = play(rule, f, 0, 99, now);
        CHECK(v.size() == 1 && v[0].what == What::NowPlaying && v[0].artist == "Artist" && v[0].title == "Song" && v[0].album == "Album");
        CHECK(v[0].log == "now-playing: Artist - Song (radio=0 dur=200)");
        CHECK(!rule.done());
        const long started = 1000000;
        v = play(rule, f, 100, 100, now);
        CHECK(v.size() == 1 && v[0].what == What::Scrobble && v[0].started == started && v[0].chosen);
        CHECK(v[0].log == "scrobble: Artist - Song (elapsed=100 pos=100 dur=200)");
        CHECK(rule.done());
        v = play(rule, f, 101, 200, now);
        CHECK(v.empty());                                   // once
    }
    {   // four minutes at most
        Rule rule; Facts f = file("Artist", "Long", 0, 1000);
        auto v = play(rule, f, 0, 239, now);
        CHECK(count(v, What::NowPlaying) == 1 && count(v, What::Scrobble) == 0);
        v = play(rule, f, 240, 240, now);
        CHECK(count(v, What::Scrobble) == 1);
    }
    {   // a track of 30 seconds is too short; 31 is not
        Rule rule; Facts f = file("Artist", "Short", 0, 30);
        auto v = play(rule, f, 0, 30, now);
        CHECK(count(v, What::NowPlaying) == 1 && count(v, What::Scrobble) == 0);
        Rule r2; f = file("Artist", "Short", 0, 31);
        v = play(r2, f, 0, 14, now); CHECK(count(v, What::Scrobble) == 0);
        v = play(r2, f, 15, 15, now); CHECK(count(v, What::Scrobble) == 1);
    }
    {   // a seek over the threshold counts: the rule reads the position, not the time
        Rule rule; Facts f = file("Artist", "Song", 0, 200);
        auto v = play(rule, f, 0, 3, now);
        v = play(rule, f, 150, 150, now);
        CHECK(count(v, What::Scrobble) == 1 && v[0].log.find("elapsed=4 pos=150") != std::string::npos);
    }
    {   // the next track; and the first one again later is a new identity
        Rule rule;
        auto v = play(rule, file("Artist", "One", 0, 200), 0, 120, now);
        CHECK(count(v, What::NowPlaying) == 1 && count(v, What::Scrobble) == 1);
        v = play(rule, file("Artist", "Two", 0, 200, 2), 0, 120, now);
        CHECK(count(v, What::NowPlaying) == 1 && count(v, What::Scrobble) == 1 && v[0].title == "Two");
        v = play(rule, file("Artist", "One", 0, 200, 3), 0, 120, now);
        CHECK(count(v, What::NowPlaying) == 1 && count(v, What::Scrobble) == 1);
    }
    {   // the same track played again is a new listen, by each of the three routes
        Rule rule; Facts f = file("Artist", "Song", 0, 200, 5);
        auto v = play(rule, f, 0, 150, now);
        CHECK(count(v, What::Scrobble) == 1);
        f.play = 6;                                          // a new play instance (Enter on the playing row)
        v = play(rule, f, 0, 150, now);
        CHECK(count(v, What::NowPlaying) == 1 && count(v, What::Scrobble) == 1);
        rule.replayed();                                     // repeat one
        v = play(rule, f, 0, 150, now);
        CHECK(count(v, What::NowPlaying) == 1 && count(v, What::Scrobble) == 1);
        CHECK(rule.step(nowplaying::resolve(Facts()), now).empty());   // stopped
        CHECK(rule.identity().empty());
        v = play(rule, f, 0, 150, now);
        CHECK(count(v, What::NowPlaying) == 1 && count(v, What::Scrobble) == 1);
    }
    {   // without any of the three, the same track is the same listen: nothing twice
        Rule rule; Facts f = file("Artist", "Song", 0, 200, 5);
        auto v = play(rule, f, 0, 150, now);
        v = play(rule, f, 0, 199, now);                      // sought back to the start, same play instance
        CHECK(v.empty());
        f.paused = true; v = play(rule, f, 150, 150, now); CHECK(v.empty());
    }
    {   // a file with no artist is not shown and not counted, and does not disturb the state
        Rule rule; Facts f = file("Artist", "Song", 0, 200);
        auto v = play(rule, f, 0, 50, now);
        Facts blank = file("", "Song", 51, 200);
        CHECK(rule.step(nowplaying::resolve(blank), now).empty());
        v = play(rule, f, 100, 100, now);
        CHECK(count(v, What::NowPlaying) == 0 && count(v, What::Scrobble) == 1);
    }
    {   // junk is skipped twice, and says so
        Rule rule; Facts f = file("Unknown Artist", "Song", 0, 200);
        auto v = play(rule, f, 0, 99, now);
        CHECK(v.size() == 1 && v[0].what == What::Log && v[0].log == "skip now-playing (junk): Unknown Artist - Song");
        v = play(rule, f, 100, 199, now);
        CHECK(v.size() == 1 && v[0].what == What::Log && v[0].log == "skip scrobble (junk): Unknown Artist - Song");
        // text that could not be read is good enough for a file's own tags
        Rule r2; f = file("Art\xEF\xBF\xBDist", "Song", 0, 200);
        v = play(r2, f, 0, 100, now);
        CHECK(count(v, What::NowPlaying) == 1 && count(v, What::Scrobble) == 1);
    }
}

static void test_rule_stations() {
    long now = 2000000;
    auto listen = [&](Rule& rule, const std::string& line, int seconds, std::uint64_t play = 0) {
        std::vector<Decision> all;
        for (int i = 0; i < seconds; ++i, ++now)
            for (auto& d : rule.step(nowplaying::resolve(station(line, play)), now)) all.push_back(d);
        return all;
    };
    {   // 90 seconds of one title
        Rule rule;
        auto v = listen(rule, "Sia - Unstoppable", 90);
        CHECK(v.size() == 1 && v[0].what == What::NowPlaying && v[0].log == "now-playing: Sia - Unstoppable (radio=1 dur=0)");
        v = listen(rule, "Sia - Unstoppable", 1);
        CHECK(v.size() == 1 && v[0].what == What::Scrobble && !v[0].chosen && v[0].started == 2000000);
        CHECK(v[0].log == "scrobble: Sia - Unstoppable (elapsed=90 pos=0 dur=0)");
        v = listen(rule, "Sia - Unstoppable", 300);
        CHECK(v.empty());
    }
    {   // a title that changes before 90 seconds is announced and not scrobbled
        Rule rule;
        auto v = listen(rule, "A - One", 60);
        auto w = listen(rule, "A - Two", 60);
        CHECK(count(v, What::NowPlaying) == 1 && count(w, What::NowPlaying) == 1 && count(v, What::Scrobble) + count(w, What::Scrobble) == 0);
    }
    {   // the station relabels the song it is playing: no second announcement, the clock runs on
        Rule rule;
        auto v = listen(rule, "Pink Pantheress / Zara Larsson - Stateside", 50);
        CHECK(count(v, What::NowPlaying) == 1);
        v = listen(rule, "PinkPantheress - Stateside + Zara Larsson", 39);
        CHECK(v.empty());
        v = listen(rule, "PinkPantheress - Stateside + Zara Larsson", 2);
        CHECK(v.size() == 1 && v[0].what == What::Scrobble && v[0].started == now - 91);
        v = listen(rule, "Pink Pantheress / Zara Larsson - Stateside", 200);
        CHECK(v.empty());                                    // and back again: still the same listen
    }
    {   // a gap in the titles (no line, or a line with no dash) neither announces nor resets
        Rule rule;
        auto v = listen(rule, "A - One", 40);
        v = listen(rule, "", 5);                 CHECK(v.empty());
        v = listen(rule, "Station ident", 5);    CHECK(v.empty());
        v = listen(rule, "A - One", 39);         CHECK(v.empty());
        v = listen(rule, "A - One", 2);          CHECK(count(v, What::Scrobble) == 1 && count(v, What::NowPlaying) == 0);
    }
    {   // an advertisement, and a title with unreadable bytes
        Rule rule;
        auto v = listen(rule, "Station - Commercial Break", 91);
        CHECK(v.size() == 2 && v[0].what == What::Log && v[1].what == What::Log);
        CHECK(v[0].log == "skip now-playing (junk): Station - Commercial Break" && v[1].log == "skip scrobble (junk): Station - Commercial Break");
        v = listen(rule, "Art\xEF\xBF\xBDist - Song", 91);
        CHECK(v.size() == 2 && v[0].what == What::Log && v[1].what == What::Log);
        v = listen(rule, "KEXP - LIVE", 91);
        CHECK(count(v, What::NowPlaying) == 0 && count(v, What::Scrobble) == 0);
    }
    {   // A, then B, then A again: three announcements
        Rule rule;
        int np = 0;
        for (const char* t : { "A - One", "A - Two", "A - One" }) np += count(listen(rule, t, 10), What::NowPlaying);
        CHECK(np == 3);
    }
}

static void test_rule_exclusions() {
    long now = 3000000;
    {   // an episode never reaches the rule
        Rule rule; Facts f = file("Host", "Episode", 0, 3000); f.episode = true;
        auto v = play(rule, f, 0, 2000, now);
        CHECK(v.empty() && rule.identity().empty());
    }
    nowplaying::DiscTrack id{ "Tom Sawyer", "Rush", "Moving Pictures" };
    auto disc = [&](int track, int pos, bool matched, bool assumed) {
        Facts d; d.active = true; d.disc = true; d.disc_track = track; d.play = (std::uint64_t)(100 + track);
        d.disc_identity = matched ? &id : nullptr; d.disc_assumed = assumed; d.disc_position = pos; d.disc_duration = 276;
        return nowplaying::resolve(d);
    };
    {   // a matched CD track is music
        Rule rule; std::vector<Decision> all;
        for (int p = 0; p <= 138; ++p, ++now) for (auto& d : rule.step(disc(1, p, true, false), now)) all.push_back(d);
        CHECK(count(all, What::NowPlaying) == 1 && count(all, What::Scrobble) == 1 && all[0].artist == "Rush" && all[0].album == "Moving Pictures");
        CHECK(all[1].chosen);
    }
    {   // an unmatched one is a slot number
        Rule rule; std::vector<Decision> all;
        for (int p = 0; p <= 270; ++p, ++now) for (auto& d : rule.step(disc(1, p, false, false), now)) all.push_back(d);
        CHECK(all.empty());
    }
    {   // an assumed medium: nothing permanent, said once per track, and again after the titles changed
        Rule rule; std::vector<Decision> all;
        for (int p = 0; p <= 270; ++p, ++now) for (auto& d : rule.step(disc(1, p, true, true), now)) all.push_back(d);
        CHECK(all.size() == 1 && all[0].what == What::AssumedDisc);
        all.clear();
        for (int p = 0; p <= 270; ++p, ++now) for (auto& d : rule.step(disc(2, p, true, true), now)) all.push_back(d);
        CHECK(all.size() == 1 && all[0].what == What::AssumedDisc);
        all = rule.step(disc(2, 5, true, true), now);
        CHECK(all.empty());
        rule.discChanged();
        all = rule.step(disc(2, 6, true, true), now);
        CHECK(all.size() == 1 && all[0].what == What::AssumedDisc);
        // the user chose the medium: from now on it is music
        all.clear();
        for (int p = 7; p <= 140; ++p, ++now) for (auto& d : rule.step(disc(2, p, true, false), now)) all.push_back(d);
        CHECK(count(all, What::NowPlaying) == 1 && count(all, What::Scrobble) == 1);
    }
}

int main() {
    test_record();
    test_identity();
    test_rule_files();
    test_rule_stations();
    test_rule_exclusions();
    if (g_fail == 0) std::printf("scrobble_rule_test: ALL PASS (%d checks)\n", g_checks);
    else             std::printf("scrobble_rule_test: %d FAILURE(S) of %d checks\n", g_fail, g_checks);
    return g_fail != 0;
}
