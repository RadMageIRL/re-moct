// PlaybackServices.cpp - see the header. Experimental (detachable engine).
//
// The gathering of facts and the sending are the lines that stood in
// UIManager::updateScrobbler; what was a decision moved to ScrobbleRule.h and
// what was the assembly of the record to NowPlaying.h.

#include "PlaybackServices.h"

#include "AudioManager.h"
#include "CDSource.h"
#include "Log.h"
#include "PlaylistManager.h"
#include "StringUtils.h"

#include <utility>

PlaybackServices::PlaybackServices(AudioManager& audio, PlaylistManager& playlist)
    : audio_(audio), playlist_(playlist) {}

void PlaybackServices::setDiscTitles(std::map<int, nowplaying::DiscTrack> titles, bool assumed) {
    disc_titles_  = std::move(titles);
    disc_assumed_ = assumed;
    rule_.discChanged();
}

void PlaybackServices::clearDiscTitles() {
    disc_titles_.clear();
    disc_assumed_ = false;
    rule_.discChanged();
}

// An episode is playing iff one was started as an episode and it is still the
// file that plays. A station or a CD in between is neither.
bool PlaybackServices::playingEpisode() const {
    return !episode_path_.empty()
        && !audio_.streamMode() && !audio_.cdMode()
        && audio_.currentTrack().path == episode_path_;
}

nowplaying::Facts PlaybackServices::facts() const {
    nowplaying::Facts f;
    const PlaybackState st = audio_.state();
    f.active = (st == PlaybackState::Playing || st == PlaybackState::Paused);
    if (!f.active) return f;
    f.paused = (st == PlaybackState::Paused);
    f.play   = audio_.playGeneration();
    if (audio_.streamMode()) {
        f.station         = true;
        f.station_line    = audio_.streamNowPlaying();    // "Artist - Title"
        f.station_address = audio_.streamUrl();
        return f;
    }
    if (audio_.cdMode()) {
        f.disc         = true;
        f.disc_assumed = disc_assumed_;
        const int tnum = audio_.cdCurrentTrack();
        if (tnum != CDSource::kNoTrack) {
            f.disc_track = tnum;
            // The titles a client found for this disc. They are what the rows
            // on its screen were titled from, so the two can not drift apart.
            if (auto it = disc_titles_.find(tnum); it != disc_titles_.end()) f.disc_identity = &it->second;
            if (!f.disc_identity || f.disc_identity->title.empty()) {
                // No match: what the playlist row of this track shows.
                for (std::size_t k = 0; k < playlist_.size(); ++k) {
                    const auto& e = playlist_.at(k);
                    if (isCDTrackPath(e.path) && cdTrackNumber(e.path) == tnum) {
                        f.disc_row_title = e.display_title.empty()
                                             ? e.path.substr(e.path.find(':') + 1)  // "CD Track NN"
                                             : e.display_title;
                        break;
                    }
                }
            }
            f.disc_position = (int)audio_.cdPositionSec();
            f.disc_duration = (int)audio_.cdDurationSec();
            return f;
        }
    }
    const auto& t = audio_.currentTrack();
    f.path = t.path;
    f.artist = t.artist; f.title = t.title; f.album = t.album;
    f.position = (int)audio_.positionSec();
    f.duration = (int)audio_.durationSec();
    f.episode  = playingEpisode();
    return f;
}

void PlaybackServices::tick(long now) {
    if (!store_ || !store_->servicesWanted()) return;
    ++steps_;
    const nowplaying::Record rec = nowPlaying();
    for (const scrobble::Decision& d : rule_.step(rec, now)) {
        if (d.what == scrobble::Decision::What::AssumedDisc) {
            notices_.push_back({ services::Notice::Kind::AssumedDiscNotScrobbled, "" });
            continue;
        }
        if (!d.log.empty()) Log::write("scrob", d.log);
        if (d.what == scrobble::Decision::What::Log) continue;
        if (send) send(d);
    }
}

std::vector<services::Notice> PlaybackServices::takeNotices() {
    std::vector<services::Notice> out;
    out.swap(notices_);
    return out;
}
