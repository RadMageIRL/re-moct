// player_wire_test - the messages of an attached interface (PlayerWire.h): what
// is written is what is read, and what is wrong is refused without a throw.
// Pure: no engine, no device. Experimental (detachable engine, step F3).

#include "PlayerWire.h"

#include <algorithm>
#include <cstdio>
#include <limits>
#include <random>
#include <string>

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace playerwire;

static PlayerState full() {
    PlayerState s;
    s.position = 12.345678901; s.stream_position = 7; s.cd_position = 9; s.rec_elapsed = 61; s.rec_bytes = 5000000000ull; s.rec_dropped = 3; s.crossfading = true;
    s.state = 1; s.track.path = "/m/\xe3\x81\x95.flac"; s.track.title = "T\"\\\n"; s.track.artist = "A"; s.track.album = "B"; s.track.duration_sec = 200; s.track.bitrate_kbps = 900;
    s.track.sample_rate = 44100; s.track.channels = 2; s.track.genre = "G"; s.track.comment = "C"; s.track.year = 1999; s.track.track_num = 4; s.track.bpm = 120;
    s.track.replaygain_db = -7.12f; s.track.file_size_bytes = 1ull << 40; s.track.source_path = "/m/all.flac";
    s.duration = 200.5; s.bitrate = 901; s.bpm = 121; s.volume = 0.35f; s.balance = -0.1f; s.speed = 1.02f; s.muted = true; s.replaygain = true; s.eq_on = true;
    for (int i = 0; i < kEqBands; ++i) s.eq[static_cast<std::size_t>(i)] = static_cast<float>(i) - 4.5f;
    s.mix_rate = 48000; s.bp_active = true; s.bp_wanted = true; s.dsp = true; s.device = 3;
    s.stream = true; s.connecting = true; s.buffering = true; s.url = "http://s/x"; s.now_playing = "A - B"; s.art_url = "http://a"; s.info.protocol = 3; s.info.format = 2; s.info.sample_rate = 48000;
    s.info.channels = 2; s.info.kbps_measured = 63; s.info.kbps_advertised = 64; s.info.provider = 1; s.info.station_id = 1ll << 40; s.caps = 2; s.can_drain = true; s.can_copy = true;
    s.rec.on = true; s.rec.cut_index = 5; s.rec.ads = 2; s.rec.finished = 4; s.rec.error = "e";
    s.cd_mode = true; s.cd_track = 0; s.cd_duration = 300; s.cd.drive_letter = "F"; s.cd.drive_model = "M"; s.cd.drive_offset = -30; s.cd.offset_known = true; s.cd.full_leadout = 300000;
    s.cd.data_frames = { 1, 4000000000u }; s.cd.is_paused = true; s.cd.media_removed = true; s.cd.open_fail = CDSource::OpenFail::TocRead;
    s.cd.track_list = { { 1, 182, 20000, 266 }, { 2, 20182, 10000, 133 } };
    s.sleep_minutes = 30; s.sleep_left = 29; s.episode = true; s.episode_id = "id"; s.episode_path = "/ep"; s.extras.art = "u"; s.extras.art_disk = "d"; s.extras.art_is_feed = true; s.extras.chapters = "c";
    s.cover_key = "A\tB"; s.cover_done = true; s.cover_version = 8; s.cover_size = 9999;
    s.rows_rev = 11; s.rows_base = 10; s.content_rev = 9; s.queue_rev = 8; s.rows = 100; s.row = 99; s.queue = 2; s.shuffle = true; s.loading = true; s.repeat = 2; s.sort = 4; s.pending = 12; s.settings_rev = 6; s.clients = 3;
    s.cd_rev = 21; s.cd_plays = true; s.cd_looked = true; s.cd_row = 3; s.cd_waits = { true, "/m/\xe3\x81\x95.flac", 73.25, true }; s.cd_present = { "one-", "two-" }; s.cd_gone = { "three-" };
    s.lists = { { 1, "Playlist 1", 100, 99, 11, 10, 9, 7300, 4, 12, true, true }, { 7, "Jazz \"\\ \xe3\x81\x95", 0, 0, 1, 1, 0, 0, 0, 0, false, false } }; s.list_playing = 1; s.list_shown = 7;
    return s;
}
static std::string all(const PlayerState& s) { Writer m; moving(m, s); return dump(m.j) + situationOf(s); }

// Field by field, and not through the code that is tested: a field that both writing and reading forget would look right there.
static bool same(const PlayerState& a, const PlayerState& b) {
    return a.position == b.position && a.stream_position == b.stream_position && a.cd_position == b.cd_position && a.rec_elapsed == b.rec_elapsed &&
            a.rec_bytes == b.rec_bytes && a.rec_dropped == b.rec_dropped && a.crossfading == b.crossfading && a.state == b.state &&
            a.duration == b.duration && a.bitrate == b.bitrate && a.bpm == b.bpm && a.volume == b.volume && a.balance == b.balance &&
            a.speed == b.speed && a.muted == b.muted && a.replaygain == b.replaygain && a.eq_on == b.eq_on && a.eq == b.eq &&
            a.mix_rate == b.mix_rate && a.bp_active == b.bp_active && a.bp_wanted == b.bp_wanted && a.dsp == b.dsp && a.device == b.device &&
            a.stream == b.stream && a.connecting == b.connecting && a.buffering == b.buffering && a.url == b.url && a.now_playing == b.now_playing &&
            a.art_url == b.art_url && a.caps == b.caps && a.can_drain == b.can_drain && a.can_copy == b.can_copy && a.cd_mode == b.cd_mode &&
            a.cd_track == b.cd_track && a.cd_duration == b.cd_duration && a.sleep_minutes == b.sleep_minutes && a.sleep_left == b.sleep_left &&
            a.episode == b.episode && a.episode_id == b.episode_id && a.episode_path == b.episode_path && a.extras.art == b.extras.art &&
            a.extras.art_disk == b.extras.art_disk && a.extras.art_is_feed == b.extras.art_is_feed && a.extras.chapters == b.extras.chapters &&
            a.cover_key == b.cover_key && a.cover_done == b.cover_done && a.cover_version == b.cover_version && a.cover_size == b.cover_size &&
            a.rows_rev == b.rows_rev && a.rows_base == b.rows_base && a.content_rev == b.content_rev && a.queue_rev == b.queue_rev &&
            a.rows == b.rows && a.row == b.row && a.queue == b.queue && a.shuffle == b.shuffle && a.loading == b.loading && a.repeat == b.repeat &&
            a.sort == b.sort && a.pending == b.pending && a.settings_rev == b.settings_rev && a.clients == b.clients &&
            a.track.path == b.track.path && a.track.title == b.track.title && a.track.artist == b.track.artist && a.track.album == b.track.album &&
            a.track.duration_sec == b.track.duration_sec && a.track.bitrate_kbps == b.track.bitrate_kbps &&
            a.track.sample_rate == b.track.sample_rate && a.track.channels == b.track.channels && a.track.genre == b.track.genre &&
            a.track.comment == b.track.comment && a.track.year == b.track.year && a.track.track_num == b.track.track_num &&
            a.track.bpm == b.track.bpm && a.track.replaygain_db == b.track.replaygain_db && a.track.file_size_bytes == b.track.file_size_bytes &&
            a.track.source_path == b.track.source_path && a.info.protocol == b.info.protocol && a.info.format == b.info.format &&
            a.info.sample_rate == b.info.sample_rate && a.info.channels == b.info.channels && a.info.kbps_measured == b.info.kbps_measured &&
            a.info.kbps_advertised == b.info.kbps_advertised && a.info.provider == b.info.provider && a.info.station_id == b.info.station_id &&
            a.rec.on == b.rec.on && a.rec.cut_index == b.rec.cut_index && a.rec.ads == b.rec.ads && a.rec.finished == b.rec.finished &&
            a.rec.error == b.rec.error && a.cd.drive_letter == b.cd.drive_letter && a.cd.drive_model == b.cd.drive_model &&
            a.cd.drive_offset == b.cd.drive_offset && a.cd.offset_known == b.cd.offset_known && a.cd.full_leadout == b.cd.full_leadout &&
            a.cd.data_frames == b.cd.data_frames && a.cd.is_paused == b.cd.is_paused && a.cd.media_removed == b.cd.media_removed &&
            a.cd_rev == b.cd_rev && a.cd_plays == b.cd_plays && a.cd_looked == b.cd_looked && a.cd_row == b.cd_row && a.cd_waits.valid == b.cd_waits.valid &&
            a.cd_waits.path == b.cd_waits.path && a.cd_waits.pos == b.cd_waits.pos && a.cd_waits.live == b.cd_waits.live && a.cd_present == b.cd_present &&
            a.cd_gone == b.cd_gone && a.list_playing == b.list_playing && a.list_shown == b.list_shown && a.lists.size() == b.lists.size() &&
            std::equal(a.lists.begin(), a.lists.end(), b.lists.begin(), [](const auto& x, const auto& y) {
                return x.id == y.id && x.name == y.name && x.rows == y.rows && x.row == y.row && x.rev == y.rev && x.base == y.base && x.content == y.content && x.seconds == y.seconds &&
                       x.sort == y.sort && x.pending == y.pending && x.loading == y.loading && x.discs == y.discs; }) && a.cd.open_fail == b.cd.open_fail && a.cd.track_list.size() == b.cd.track_list.size() &&
            std::equal(a.cd.track_list.begin(), a.cd.track_list.end(), b.cd.track_list.begin(), [](const auto& x, const auto& y) {
                return x.number == y.number && x.start_frame == y.start_frame && x.length_lba == y.length_lba && x.duration_sec == y.duration_sec; });
}

static void frames() {
    const PlayerState a = full(); PlayerState b; Frame f; std::string why;
    std::vector<services::Notice> n { { services::Notice::Kind::TrackCounted, "t", "a", "b" }, { services::Notice::Kind::SleepTimerFired, "", "", "" } };
    float x[4] = { 0.0f, 1.0f, -1.0f, 0.5f };
    CHECK(decodeFrame(encodeFrame(42, a, situationOf(a), n, packSamples(x, 4)), b, f, why));
    CHECK(same(a, b) && !same(a, PlayerState{}));
    CHECK(all(a) == all(b) && f.id == 42 && f.has_situation && f.has_samples && f.samples.size() == 4 && std::fabs(f.samples[3] - 0.5f) < 0.0001f && f.samples[1] == 1.0f && f.samples[2] == -1.0f);
    CHECK(f.notices.size() == 2 && f.notices[0].kind == services::Notice::Kind::TrackCounted && f.notices[0].text == "t" && f.notices[0].text2 == "a" && f.notices[0].text3 == "b" && f.notices[1].text.empty());
    CHECK(b.track.replaygain_db == a.track.replaygain_db && b.volume == a.volume && b.position == a.position);     // to the last bit
    // Without a situation only the moving values are new.
    PlayerState c = a; c.position = 13.0; c.volume = 0.9f; Frame g; PlayerState d = b;
    CHECK(decodeFrame(encodeFrame(43, c, "", {}, ""), d, g, why) && d.position == 13.0 && d.volume == a.volume && !g.has_situation && !g.has_samples && g.notices.empty());
    // A record that says nothing keeps what is there; other fields are not looked at.
    PlayerState e = a; CHECK(decodeFrame("{\"t\":\"frame\",\"id\":1,\"m\":{},\"s\":{\"new_thing\":[1]},\"more\":null}", e, g, why) && all(e) == all(a));
    // Wrong in one field: refused, and nothing of the message is taken.
    const char* bad[] = {
        "{\"t\":\"frame\",\"m\":{\"pos\":\"x\"}}", "{\"t\":\"frame\",\"m\":{\"pos\":1e300}}", "{\"t\":\"frame\",\"m\":[]}", "{\"t\":\"frame\",\"s\":1}", "{\"t\":\"frame\",\"s\":{\"st\":3}}", "{\"t\":\"frame\",\"s\":{\"st\":-1}}",
        "{\"t\":\"frame\",\"s\":{\"rep\":9}}", "{\"t\":\"frame\",\"s\":{\"vol\":true}}", "{\"t\":\"frame\",\"s\":{\"mute\":1}}", "{\"t\":\"frame\",\"s\":{\"eq\":[1,2]}}", "{\"t\":\"frame\",\"s\":{\"eq\":{}}}", "{\"t\":\"frame\",\"s\":{\"track\":[]}}",
        "{\"t\":\"frame\",\"s\":{\"track\":{\"path\":5}}}", "{\"t\":\"frame\",\"s\":{\"rows\":-1}}", "{\"t\":\"frame\",\"s\":{\"rows\":1.5}}", "{\"t\":\"frame\",\"s\":{\"br\":99999999999}}", "{\"t\":\"frame\",\"s\":{\"br\":-99999999999}}", "{\"t\":\"frame\",\"s\":{\"cd\":{\"tracks\":[1]}}}",
        "{\"t\":\"frame\",\"s\":{\"cd\":{\"tracks\":[{\"start\":-5}]}}}", "{\"t\":\"frame\",\"s\":{\"cd\":{\"fail\":99}}}", "{\"t\":\"frame\",\"s\":{\"cd\":{\"data\":[4294967296]}}}", "{\"t\":\"frame\",\"n\":{}}", "{\"t\":\"frame\",\"n\":[1]}", "{\"t\":\"frame\",\"n\":[{\"k\":\"x\"}]}",
        "{\"t\":\"frame\",\"viz\":1}", "{\"t\":\"frame\",\"viz\":\"***\"}", "{\"t\":\"frame\",\"viz\":\"QQ==\"}", "{\"t\":\"status\"}", "nonsense", "[]", "" };
    for (const char* t : bad) { PlayerState s = a; CHECK(!decodeFrame(t, s, g, why) && !why.empty() && all(s) == all(a)); why.clear(); }
    // A notice of a later engine is passed over.
    CHECK(decodeFrame("{\"t\":\"frame\",\"n\":[{\"k\":99,\"a\":\"x\"},{\"k\":0}]}", e, g, why) && g.notices.size() == 1);
    // Numbers that are none, and samples out of range.
    PlayerState q; q.position = std::numeric_limits<double>::quiet_NaN(); q.duration = std::numeric_limits<double>::infinity(); PlayerState r;
    CHECK(decodeFrame(encodeFrame(1, q, situationOf(q), {}, ""), r, g, why) && r.position == 0.0 && r.duration == 0.0);
    float w[3] = { 7.0f, -7.0f, std::numeric_limits<float>::quiet_NaN() }; std::vector<float> o; CHECK(unpackSamples(packSamples(w, 3), o) && o[0] == 1.0f && o[1] == -1.0f && o[2] == 0.0f);
    std::vector<float> many(static_cast<std::size_t>(kVizSamples)), more(static_cast<std::size_t>(kVizSamples) + 1);
    CHECK(unpackSamples(packSamples(many.data(), kVizSamples), o) && o.size() == many.size()); CHECK(!unpackSamples(packSamples(more.data(), kVizSamples + 1), o));
    CHECK(encodeFrame(1, a, situationOf(a), n, packSamples(many.data(), kVizSamples)).size() < 12000);        // what a frame costs at most, here
}

static void asks() {
    Ask a; std::string why;
    // Several playlists: a change may name one. One that names none, from an interface that knows of one only, is for the list that plays.
    auto change = [&](const char* rest) { why.clear(); a = {}; return decodeAsk(std::string("{\"t\":\"cmd\",\"cmd\":\"edit\",\"id\":3,") + rest + "}", a, why); };
    CHECK(change("\"op\":\"clear\"") && a.list == 0); CHECK(change("\"op\":\"add_track\",\"path\":\"/a\",\"list\":7") && a.list == 7 && a.path == "/a");
    CHECK(change("\"op\":\"list_new\",\"title\":\"Jazz\"") && a.title == "Jazz"); for (const char* op : { "list_copy", "list_name", "list_up", "list_down", "list_remove", "list_show" }) CHECK(change((std::string("\"op\":\"") + op + "\",\"list\":2").c_str()) && a.op == op && a.list == 2);
    CHECK(!change("\"op\":\"clear\",\"list\":-1") && why == "no such playlist"); CHECK(!change("\"op\":\"clear\",\"list\":\"1\"")); CHECK(!change("\"op\":\"list_none\"")); CHECK(!change("\"op\":\"retitle\",\"title\":\"x\""));
    CHECK(decodeAsk(askFrame(5, true, false), a, why) && a.kind == Ask::Kind::Frame && a.id == 5 && a.viz && !a.cover);
    CHECK(decodeAsk(askFrame(6, false, true), a, why) && !a.viz && a.cover);
    CHECK(decodeAsk(askCover(7, 262144), a, why) && a.kind == Ask::Kind::Cover && a.index == 262144);
    CHECK(decodeAsk(askPlain("devices", 8), a, why) && a.kind == Ask::Kind::Devices); CHECK(decodeAsk(askPlain("settings_changed", 8), a, why) && a.kind == Ask::Kind::SettingsChanged);
    CHECK(decodeAsk(askPlain("settings_write", 8), a, why) && a.kind == Ask::Kind::SettingsWrite);
    RecOptions o; o.formats = { RipFormat::Mp3, RipFormat::Opus }; o.mp3_vbr_q = 2; o.mp3_cbr = true; o.mp3_cbr_bitrate = 192000; o.opus_bitrate = 96000; o.opus_vbr = false; o.aac_vbr = false; o.aac_vbr_level = 3;
    o.aac_cbr_bitrate = 160000; o.split_on_meta = false; o.split_offset_ms = 700; o.ads_discard = true; o.copy_mode = true;
    CHECK(decodeAsk(askRecord(9, o, "Station", "/rec"), a, why) && a.kind == Ask::Kind::Record && a.title == "Station" && a.path == "/rec");
    { const RecOptions& p = a.record; CHECK(p.formats == o.formats && p.mp3_vbr_q == 2 && p.mp3_cbr && p.mp3_cbr_bitrate == 192000 && p.opus_bitrate == 96000 && !p.opus_vbr && !p.aac_vbr && p.aac_vbr_level == 3 && p.aac_cbr_bitrate == 160000 && !p.split_on_meta && p.split_offset_ms == 700 && p.ads_discard && p.copy_mode && !p.pull); }
    for (const char* t : { "{\"t\":\"cmd\",\"cmd\":\"disc_titles\",\"id\":1,\"assumed\":false,\"titles\":[{\"n\":201,\"title\":\"a\"}]}", "{\"t\":\"cmd\",\"cmd\":\"disc_titles\",\"id\":1,\"assumed\":false,\"titles\":[{\"n\":-1,\"title\":\"a\"}]}",
                           "{\"t\":\"cmd\",\"cmd\":\"disc_titles\",\"id\":1,\"assumed\":false,\"titles\":[7]}", "{\"t\":\"cmd\",\"cmd\":\"disc_titles\",\"id\":1}" }) { Ask w; why.clear(); CHECK(!decodeAsk(t, w, why) && why == "the titles are wrong"); }
    { Ask w; CHECK(decodeAsk("{\"t\":\"cmd\",\"cmd\":\"disc_titles\",\"id\":1,\"assumed\":false,\"titles\":[{\"n\":200,\"title\":\"a\"}]}", w, why)); }
    o.mp3_vbr_q = 99; o.opus_bitrate = 1; o.split_offset_ms = 99999; CHECK(decodeAsk(askRecord(9, o, "S", "/r"), a, why) && a.record.mp3_vbr_q == 9 && a.record.opus_bitrate == 6000 && a.record.split_offset_ms == 5000);
    CHECK(!decodeAsk(askRecord(9, o, "S", ""), a, why)); CHECK(!decodeAsk("{\"t\":\"cmd\",\"cmd\":\"record\",\"id\":1,\"path\":\"/r\"}", a, why) && a.id == 1);
    std::map<int, nowplaying::DiscTrack> t; t[0].title = "Hidden"; t[3].title = "Three"; t[3].artist = "X"; t[3].album = "Y";
    CHECK(decodeAsk(askDiscTitles(10, t, true), a, why) && a.titles.size() == 2 && a.titles[3].artist == "X" && a.titles[3].album == "Y" && a.titles[0].title == "Hidden" && a.assumed);
    auto edit = [&](const std::string& rest) { a = {}; why.clear(); return decodeAsk("{\"t\":\"cmd\",\"cmd\":\"edit\",\"id\":3," + rest + "}", a, why); };
    CHECK(edit("\"op\":\"remove_rows\",\"rows\":[1,2,9]") && a.rows.size() == 3 && a.rows[2] == 9 && a.kind == Ask::Kind::Edit);
    CHECK(edit("\"op\":\"add_indexed\",\"path\":\"/a\",\"artist\":\"x\",\"title\":\"y\",\"duration\":5") && a.duration == 5 && a.artist == "x");
    CHECK(edit("\"op\":\"clear\"") && edit("\"op\":\"sort\"") && edit("\"op\":\"title\",\"index\":0") && edit("\"op\":\"remove_rows\",\"rows\":[]"));
    for (const char* bad : { "\"op\":\"nothing\"", "\"op\":5", "\"x\":1", "\"op\":\"add_track\"", "\"op\":\"remove\"", "\"op\":\"remove\",\"index\":-1", "\"op\":\"remove\",\"index\":10000001", "\"op\":\"up\",\"index\":1.5",
                             "\"op\":\"remove_rows\",\"rows\":[2,1]", "\"op\":\"remove_rows\",\"rows\":[1,1]", "\"op\":\"remove_rows\",\"rows\":[-1]", "\"op\":\"remove_rows\",\"rows\":5", "\"op\":\"add_indexed\",\"path\":\"/a\",\"duration\":-1" })
        CHECK(!edit(bad) && a.kind == Ask::Kind::Edit && a.id == 3 && !why.empty());
    CHECK(!edit("\"op\":\"add_track\",\"path\":\"" + std::string(kMaxText + 1, 'a') + "\""));
    // What is none of these is left to the other reader.
    CHECK(decodeAsk("{\"t\":\"cmd\",\"cmd\":\"pause\"}", a, why) && a.kind == Ask::Kind::None); CHECK(decodeAsk("rubbish", a, why) && a.kind == Ask::Kind::None); CHECK(decodeAsk("{\"t\":\"cmd\"}", a, why) && a.kind == Ask::Kind::None);
}

static void answers() {
    Answer a; a.id = 4; a.ok = true; a.row = 0; a.count = 2; a.missing = 1; a.names = { "one", "two" }; a.bytes = std::string("\0\xff" "abc", 5); a.total = 900000; a.version = 3; a.message = "m";
    Answer b; std::string why; CHECK(decodeAnswer(encodeAnswer(a), b, why) && b.id == 4 && b.ok && b.row == 0 && b.count == 2 && b.missing == 1 && b.names == a.names && b.bytes == a.bytes && b.total == 900000 && b.version == 3 && b.message == "m");
    CHECK(!decodeAnswer("{\"t\":\"answer\",\"bytes\":\"*\"}", b, why)); CHECK(!decodeAnswer("{\"t\":\"answer\",\"names\":[1]}", b, why)); CHECK(!decodeAnswer("{\"t\":\"reply\"}", b, why));
    a = {}; a.bytes.assign(kCoverPiece, '\x7f'); CHECK(encodeAnswer(a).size() < enginewire::kMaxFrameBytes);
}

static CdSheet sheet() {
    CdSheet s; s.rev = 21; s.load = 4; s.assumed = true;
    s.disc.drive = "sr0"; s.disc.id = "kJpRfNEYuE8aWEAUnqIJ8KpRXjc-"; s.disc.offsets = { 150, 1650, 4000000000u }; s.disc.hidden_sec = 20; s.disc.in_playlist = true;
    s.disc.model = "M \"x\""; s.disc.read_offset = -30; s.disc.leadout_frame = 300000; s.disc.data_frames = { 9, 10 };
    s.disc.tracks = { { 1, 182, 20000, 266 }, { 2, 20182, 10000, 133 } };
    s.rows = { { "sr0:CD Track 00", "Hidden", 20 }, { "sr0:CD Track 01", "One \xe3\x81\x95", 266 } };
    s.titles[0].title = "Hidden"; s.titles[2].title = "Two"; s.titles[2].artist = "X"; s.titles[2].album = "Y";
    return s;
}

static void discs() {
    const CdSheet a = sheet(); CdSheet b; std::uint64_t id = 0; std::string why;
    CHECK(decodeSheet(encodeSheet(77, a), b, id, why) && id == 77);
    CHECK(b.rev == 21 && b.load == 4 && b.assumed && b.disc.drive == a.disc.drive && b.disc.id == a.disc.id && b.disc.offsets == a.disc.offsets && b.disc.hidden_sec == 20 &&
          b.disc.in_playlist && b.disc.model == a.disc.model && b.disc.read_offset == -30 && b.disc.leadout_frame == 300000 && b.disc.data_frames == a.disc.data_frames);
    CHECK(b.disc.tracks.size() == 2 && b.disc.tracks[1].number == 2 && b.disc.tracks[1].start_frame == 20182 && b.disc.tracks[1].length_lba == 10000 && b.disc.tracks[1].duration_sec == 133);
    CHECK(b.rows.size() == 2 && b.rows[1].path == a.rows[1].path && b.rows[1].display_title == a.rows[1].display_title && b.rows[1].duration_sec == 266);
    CHECK(b.titles.size() == 2 && b.titles[0].title == "Hidden" && b.titles[2].title == "Two" && b.titles[2].artist == "X" && b.titles[2].album == "Y");
    // None is loaded: that is said too, and nothing of the last one stays.
    CHECK(decodeSheet(encodeSheet(78, CdSheet{}), b, id, why) && id == 78 && !b.disc.loaded() && b.rows.empty() && b.titles.empty() && b.disc.tracks.empty() && b.disc.offsets.empty());
    // Whole or not at all.
    CHECK(decodeSheet(encodeSheet(79, a), b, id, why));
    for (const char* bad : { "rubbish", "{}", "{\"t\":\"frame\"}", "{\"t\":\"cd\",\"id\":1,\"rows\":5}", "{\"t\":\"cd\",\"id\":1,\"rows\":[7]}", "{\"t\":\"cd\",\"id\":1,\"drive\":[]}", "{\"t\":\"cd\",\"id\":1,\"offsets\":[\"a\"]}" })
        CHECK(!decodeSheet(bad, b, id, why) && b.rev == 21 && b.rows.size() == 2 && b.disc.drive == "sr0");
    Ask q; CHECK(decodeAsk("{\"t\":\"cmd\",\"cmd\":\"cd_sheet\",\"id\":5}", q, why) && q.kind == Ask::Kind::CdSheet && q.id == 5);
}

// Real messages with bytes changed at random: read or refused, never a throw, and
// a refused one changes nothing.
static void noise() {
    std::mt19937 rng(20261226); const PlayerState a = full(); float x[64] = {}; int read = 0;
    std::map<int, nowplaying::DiscTrack> t; t[1].title = "a"; RecOptions o;
    const std::vector<std::string> seeds { encodeSheet(1, sheet()), encodeFrame(1, a, situationOf(a), { { services::Notice::Kind::StationLost, "x", "", "" } }, packSamples(x, 64)), askRecord(1, o, "s", "/d"), askDiscTitles(1, t, false),
                                           "{\"t\":\"cmd\",\"cmd\":\"edit\",\"id\":1,\"op\":\"remove_rows\",\"rows\":[1,2,3]}", encodeAnswer([] { Answer z; z.names = { "a" }; z.bytes = "abc"; return z; }()) };
    for (int i = 0; i < 60000; ++i) {
        std::string s = seeds[static_cast<std::size_t>(i) % seeds.size()];
        for (int k = 1 + static_cast<int>(rng() % 3); k > 0 && !s.empty(); --k) {
            const std::size_t at = rng() % s.size();
            switch (rng() % 4) { case 0: s[at] = static_cast<char>(rng()); break; case 1: s.erase(at, 1 + rng() % 5); break; case 2: s.insert(at, 1, "0123456789-.eE\"[]{},:"[rng() % 21]); break; default: s.resize(at); }
        }
        PlayerState st = a; Frame f; Ask q; Answer z; std::string why;
        if (decodeFrame(s, st, f, why)) ++read; else CHECK(all(st) == all(a));
        decodeAsk(s, q, why); decodeAnswer(s, z, why);
        CdSheet c = sheet(); std::uint64_t cid = 0;
        if (!decodeSheet(s, c, cid, why)) CHECK(c.rev == 21 && c.rows.size() == 2);
    }
    std::printf("noise: 60000 changed messages, %d of them still a frame\n", read);
}

int main() {
    frames(); asks(); answers(); discs(); noise();
    if (g_fail == 0) std::printf("player_wire_test: ALL PASS (%d checks)\n", g_checks);
    else             std::printf("player_wire_test: %d FAILURE(S) of %d checks\n", g_fail, g_checks);
    return g_fail != 0;
}
