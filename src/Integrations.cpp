// Integrations.cpp - see Integrations.h. The rules are the interface's old ones
// (updateScrobbler, publishMedia, the loop's media part), moved; the comments
// that explain a rule moved with it.

#include "Integrations.h"

#include "ArtFetch.h"
#include "CoverArt.h"
#include "Log.h"
#include "PortUtil.h"
#include "StringUtils.h"

#include <ctime>

namespace {
// RE-MOCT's application id at Discord.
constexpr const char* kDiscordApp = "1519141025195491338";
constexpr int kPassMs = 40;

core::MediaStatus statusOf(PlaybackState s) {
    switch (s) {
        case PlaybackState::Playing: return core::MediaStatus::Playing;
        case PlaybackState::Paused:  return core::MediaStatus::Paused;
        default:                     return core::MediaStatus::Stopped;
    }
}
} // namespace

std::int64_t Integrations::nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

Integrations::Integrations(Ways w) : ways_(std::move(w)), discord_(kDiscordApp, ways_.discord_ipc) {
    if (!ways_.embedded)  ways_.embedded  = &artfetch::embeddedCover;
    if (!ways_.station)   ways_.station   = &artfetch::stationCover;
    if (!ways_.episode)   ways_.episode   = &artfetch::episodeCover;
    if (!ways_.song_url)  ways_.song_url  = &CoverArt::urlBySong;
    if (!ways_.album_url) ways_.album_url = &CoverArt::urlByText;
    if (!ways_.logo)      ways_.logo      = &artfetch::logo;
}

Integrations::~Integrations() { stop(); }

void Integrations::start() {
    if (run_.exchange(true)) return;
    thread_ = std::thread([this] { run(); });
}

void Integrations::stop() {
    if (!run_.exchange(false)) return;
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void Integrations::look(Facts f) {
    std::lock_guard<std::mutex> lk(mtx_);
    facts_ = std::move(f);
    have_  = true;
}

StationCover Integrations::stationCover() const {
    std::lock_guard<std::mutex> lk(cover_mtx_);
    return cover_;
}

void Integrations::setCover(const std::string& key, bool resolved, std::vector<std::uint8_t> bytes) {
    std::lock_guard<std::mutex> lk(cover_mtx_);
    cover_.key      = key;
    cover_.resolved = resolved;
    cover_.bytes    = bytes.empty() ? nullptr : std::make_shared<const std::vector<std::uint8_t>>(std::move(bytes));
    ++cover_.version;
}

void Integrations::post(engineproto::Cmd c, double number) {
    engineproto::Command k; k.cmd = c; k.number = number;
    if (ways_.post) ways_.post(k);
}

void Integrations::run() {
    MediaRouter::Sinks s;
    s.play        = [this] { post(engineproto::Cmd::Resume); };
    s.pause       = [this] { post(engineproto::Cmd::Pause); };
    s.togglePause = [this] { post(engineproto::Cmd::Toggle); };
    s.stop        = [this] { post(engineproto::Cmd::Stop); };
    s.next        = [this] { post(engineproto::Cmd::Next); };
    s.prev        = [this] { post(engineproto::Cmd::Previous); };
    // Seeks are gathered: dragging the card's slider sends many places in a row,
    // and only the last one counts (SeekCoalescer.h).
    s.seekAbs     = [this](double t) { std::lock_guard<std::mutex> lk(mtx_); seek_.setAbsolute(t, facts_.row); };
    s.seekRel     = [this](double d) { std::lock_guard<std::mutex> lk(mtx_); seek_.addRelative(d, facts_.row); };
    router_.setSinks(std::move(s));

    while (run_.load()) {
        Facts f; bool have;
        {
            std::unique_lock<std::mutex> lk(mtx_);
            cv_.wait_for(lk, std::chrono::milliseconds(kPassMs), [this] { return !run_.load(); });
            f = facts_; have = have_;
        }
        if (!run_.load()) break;
        if (have) step(f);
        passes_.fetch_add(1);
    }
    // Nothing of ours is left on the screen.
    if (media_) { media_->setCommandHandler(nullptr); media_->clear(); }
    if (discord_shown_) discord_.clearActivity();
    discord_.disconnect();
}

// The card is made on the thread that uses it, and not before it is wanted: to
// make it is to be in the system's list of players, where a media key can go to
// it. With os_media_control off there is none.
void Integrations::makeCard() {
    if (media_) return;
    media_ = ways_.media ? ways_.media : &core::mediaControl();
    media_->setCommandHandler([this](core::MediaEvent e) { router_.post(e); });
    media_->setDefaultArt(ways_.logo());
}

void Integrations::step(const Facts& f) {
    if (f.media_on) {
        makeCard();
        media_->pump();
        // The keys work whatever an interface is showing, and during a rip as well:
        // the deck refuses the drive that is being ripped, and everything else may play.
        router_.drain();
    }
    flushSeek(f);
    followStation(f);
    followCard(f);
    followDiscord(f);
}

void Integrations::flushSeek(const Facts& f) {
    if (std::chrono::steady_clock::now() - last_seek_ < std::chrono::milliseconds(100)) return;
    std::optional<double> d;
    { std::lock_guard<std::mutex> lk(mtx_); if (!seek_.pending()) return; d = seek_.resolve(f.row, f.live_position); }
    if (!d) return;                                       // the track changed meanwhile: it is dropped
    last_seek_ = std::chrono::steady_clock::now();
    post(engineproto::Cmd::SeekBy, *d);
}

// The cover of the song a station plays. One search for everybody who needs it:
// the card, the recorder, and an interface that shows it.
void Integrations::followStation(const Facts& f) {
    if (!f.stream) return;
    if (!(f.recording || f.media_on || nowMs() < want_until_.load())) return;
    std::string artist, title, key;
    if (const auto dash = f.station_line.find(" - "); dash != std::string::npos) {
        artist = f.station_line.substr(0, dash); title = f.station_line.substr(dash + 3);
        nowplaying::detail::trim(artist); nowplaying::detail::trim(title);
        if (!artist.empty() && !title.empty()) key = artist + "\t" + title;
    }
    std::string forkey; std::vector<std::uint8_t> bytes;
    if (station_lookup_.take(forkey, bytes) && forkey == key) {
        if (bytes.empty() && !station_fetch_was_own_) misses_.add(key, port::tickMs());
        setCover(key, true, std::move(bytes));
    }                                                     // else: the song moved on meanwhile; the next lines look for the new one
    const StationCover now = stationCover();
    if (key.empty()) {
        // No song is named (an advertisement, a pause): no cover, and the song's return looks again.
        if (now.key != key || now.version == 0) setCover(key, true, {});
    } else {
        const bool station_changed = !f.station_art.empty() && f.station_art != last_station_art_;
        if ((now.key != key || station_changed) && !station_lookup_.busy.load()) {
            last_station_art_ = f.station_art;
            if (f.station_art.empty() && misses_.hit(key, port::tickMs())) setCover(key, true, {});    // looked for not long ago
            else {
                setCover(key, false, {});
                station_fetch_was_own_ = !f.station_art.empty();
                station_lookup_.start(key, [look = ways_.station, artist, title, art = f.station_art] { return look(artist, title, art); });
            }
        }
    }
    // The recorder gets the cover of the song it is cutting, once, by the title
    // line as it came: that is what it compares with at the end of the cut.
    if (f.recording && ways_.recorder_art && !key.empty() && f.station_line != recorder_art_for_) {
        const StationCover c = stationCover();
        if (c.key == key && c.resolved && c.bytes) { recorder_art_for_ = f.station_line; ways_.recorder_art(f.station_line, *c.bytes); }
    }
}

void Integrations::followCard(const Facts& f) {
    auto clear = [&] {
        media_->clear();
        card_shown_ = card_active_ = false;
        card_artist_.clear(); card_title_.clear(); card_art_.clear();
    };
    auto over = [&] { if (card_shown_ || card_active_) clear(); };      // said once, also for a source that had no title to show
    if (!f.media_on) { over(); return; }
    const core::MediaStatus st = statusOf(f.state);
    if (st == core::MediaStatus::Stopped) { over(); return; }
    // Its place on the slider, every pass: cheap, the card sends its own signals sparingly.
    media_->updatePosition(f.card_position, f.card_duration, st);
    card_active_ = true;
    if (!f.rec.named) {
        // A station between two songs keeps the last one on the card. Another source that
        // says nothing of itself (a station after a track) does not: that title is not its own.
        if (card_shown_ && (f.stream != card_stream_ || f.row != card_row_ || f.file != card_file_)) clear();
        return;
    }

    // The picture: an episode has its feed's, a station the one searched above, a
    // file the one in its tags (read once per file).
    static const std::vector<std::uint8_t> none;
    const std::vector<std::uint8_t>* art = &none;
    StationCover cover;
    std::string url;
    if (f.rec.kind == nowplaying::Kind::Episode) {
        std::string forurl; std::vector<std::uint8_t> bytes;
        if (episode_lookup_.take(forurl, bytes) && forurl == f.episode_art) { episode_url_ = forurl; episode_cover_ = std::move(bytes); }
        if (!f.episode_art.empty() && episode_url_ != f.episode_art && !episode_lookup_.busy.load())
            episode_lookup_.start(f.episode_art, [look = ways_.episode, u = f.episode_art, feed = f.episode_art_is_feed, d = f.episode_art_disk] { return look(u, feed, d); });
        url = f.episode_art;
        if (episode_url_ == f.episode_art && !episode_cover_.empty()) art = &episode_cover_;
    } else if (f.stream) {
        cover = stationCover();
        if (cover.resolved && cover.bytes) art = cover.bytes.get();
    } else {
        if (f.file != file_) { file_ = f.file; file_cover_ = f.file.empty() ? std::vector<std::uint8_t>{} : ways_.embedded(f.file); }
        if (!file_cover_.empty()) art = &file_cover_;
    }
    // Found bytes first, then an address, then the logo.
    const std::string art_eff = art->empty() ? core::floorArt(url) : std::string();
    // The picture's size is part of what is compared: a cover that is found after
    // the title is published again, for the song that is still on.
    const std::string art_id = std::to_string(art->size()) + "|" + art_eff;
    card_row_ = f.row; card_stream_ = f.stream; card_file_ = f.file;
    if (card_shown_ && f.rec.artist == card_artist_ && f.rec.title == card_title_ && art_id == card_art_) return;
    card_artist_ = f.rec.artist; card_title_ = f.rec.title; card_art_ = art_id; card_shown_ = true;
    core::MediaMeta m;
    m.artist = f.rec.artist; m.title = f.rec.title; m.album = f.rec.album;
    m.art = art_eff; m.art_bytes = *art;
    media_->updateNowPlaying(m, st, (double)f.rec.position, (double)f.rec.duration);
}

void Integrations::followDiscord(const Facts& f) {
    if (!f.discord_on) {
        if (discord_was_on_) {
            discord_.clearActivity();
            discord_shown_ = false; discord_was_on_ = false;
            discord_id_.clear(); discord_artist_.clear(); discord_title_.clear();
        }
        return;
    }
    if (!discord_was_on_) { discord_was_on_ = true; discord_force_ = true; }      // switched on: show what plays
    if (f.rec.kind == nowplaying::Kind::Nothing) {
        if (discord_shown_) { discord_.clearActivity(); discord_shown_ = false; }
        // The same song after a stop is a new activity with a clock of its own.
        discord_id_.clear(); discord_artist_.clear(); discord_title_.clear();
        return;
    }
    // A new play instance, or repeat-one starting over: Discord's clock belongs to
    // the play before, even when the track is the same to the letter.
    if (f.rec.play != discord_play_ || f.replays != discord_replays_) {
        discord_play_ = f.rec.play; discord_replays_ = f.replays;
        discord_force_ = true;
    }
    if (!f.rec.named) return;
    const std::string &artist = f.rec.artist, &title = f.rec.title, &album = f.rec.album;
    const bool episode = f.rec.kind == nowplaying::Kind::Episode;
    const std::string station_art = f.stream ? f.station_art : std::string();
    // Compared by what the song is and not by how it is spelled: a station
    // relabels the song it is playing, and that is no new song.
    const std::string id = normTrackId(artist, title);
    const std::string key = artist + "\t" + title;
    auto look = [&](const std::string& a, const std::string& what, const std::string& k, bool song) {
        image_lookup_.start(k, [find = song ? ways_.song_url : ways_.album_url, a, what] { return find(a, what); });
    };
    if (id != discord_id_ || discord_force_ || station_art != discord_station_art_) {
        const bool song_changed = id != discord_id_;
        discord_station_art_ = station_art; discord_id_ = id;
        discord_artist_ = artist; discord_title_ = title; discord_album_ = album;
        // The clock starts again only for another song or another play. A picture
        // that arrives is a reason to send the activity again, not to say that the
        // song began now.
        if (song_changed || discord_force_) {
            const long t = (long)std::time(nullptr);
            discord_start_ = f.rec.position > 0 ? t - f.rec.position : t;
        }
        std::string image = "remoct_logo";
        if (episode) { if (!f.episode_art.empty()) image = f.episode_art; }
        else if (!station_art.empty()) image = station_art;
        else if (key == discord_image_key_ && !discord_image_url_.empty()) image = discord_image_url_;    // found before
        else if (!f.stream) { if (!album.empty()) look(artist, album, key, false); }    // the logo now, the cover when it is found
        else if (!misses_.hit(key, port::tickMs())) look(artist, title, key, true);
        discord_.setActivity(title, album.empty() ? artist : artist + " - " + album, discord_start_, image, "RE-MOCT");
        discord_shown_ = true; discord_force_ = false;
    }
    std::string forkey, url;
    if (image_lookup_.take(forkey, url)) {
        const std::string cur = discord_artist_ + "\t" + discord_title_;
        if (forkey == cur) {
            if (!url.empty()) {
                discord_image_key_ = forkey; discord_image_url_ = url;
                discord_.setActivity(discord_title_, discord_album_.empty() ? discord_artist_ : discord_artist_ + " - " + discord_album_, discord_start_, url, "RE-MOCT");
            } else if (f.stream) misses_.add(forkey, port::tickMs());
        } else if (!f.stream && !discord_album_.empty() && !episode && !(cur == discord_image_key_ && !discord_image_url_.empty()))
            look(discord_artist_, discord_album_, cur, false);        // it was for a track that was skipped: look for this one
    }
}
