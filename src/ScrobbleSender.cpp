// ScrobbleSender.cpp - see the header. The four calls are the ones that stood at
// the end of UIManager::updateScrobbler.

#include "ScrobbleSender.h"

#include "LastFm.h"
#include "ListenBrainz.h"

#include <string>
#include <thread>

namespace services {

std::function<void(const scrobble::Decision&)> accountSender(const Store& store) {
    return [&store](const scrobble::Decision& d) {
        const Accounts acc = store.accounts();
        const std::string k = acc.lastfm_key, s = acc.lastfm_secret, sk = acc.lastfm_session;
        const std::string lbtok = acc.listenbrainz_token;
        const std::string artist = d.artist, track = d.title, album = d.album;
        if (d.what == scrobble::Decision::What::NowPlaying) {
            if (!sk.empty())
                std::thread([=]{ LastFm::updateNowPlaying(k, s, sk, artist, track, album); }).detach();
            if (!lbtok.empty())
                std::thread([=]{ ListenBrainz::playingNow(lbtok, artist, track, album); }).detach();
        } else if (d.what == scrobble::Decision::What::Scrobble) {
            const long ts = d.started;
            const bool chosen = d.chosen;          // radio: chosenByUser=0
            if (!sk.empty())
                std::thread([=]{ LastFm::scrobble(k, s, sk, artist, track, ts, chosen, album); }).detach();
            if (!lbtok.empty())
                std::thread([=]{ ListenBrainz::submitSingle(lbtok, artist, track, ts, album); }).detach();
        }
    };
}

} // namespace services
