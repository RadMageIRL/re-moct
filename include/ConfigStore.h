#pragma once

// ConfigStore.h - the program's settings, as far as the engine's services may
// see them (PlaybackServices.h, services::Store). Experimental (detachable
// engine). The services depend on the small interface, not on the settings
// struct and not on the settings file.

#include "Config.h"
#include "PlaybackServices.h"

class ConfigStore final : public services::Store {
public:
    explicit ConfigStore(DigiConfig& c) : c_(c) {}
    bool servicesWanted() const override {
        return !c_.lastfm_session.empty() || !c_.listenbrainz_token.empty() || c_.discord_presence;
    }
    services::Accounts accounts() const override {
        return { c_.lastfm_key, c_.lastfm_secret, c_.lastfm_session, c_.listenbrainz_token };
    }
    bool mediaCardOn() const override { return c_.os_media_control; }
    bool discordOn() const override   { return c_.discord_presence; }
    void   recordPlay(const std::string& path) override { c_.recordPlay(path); }
    double bookPosition(const std::string& path) const override { return c_.bookPos(path); }
    void   setBookPosition(const std::string& path, double seconds) override { c_.setBookPos(path, seconds); }
    double episodePosition(const std::string& id) const override { return c_.podcastEpisodePos(id); }
    void   setEpisodePosition(const std::string& id, double seconds) override { c_.setPodcastEpisodePos(id, seconds); }
    void   setEpisodePlayed(const std::string& id, bool played) override { c_.setPodcastEpisodePlayed(id, played); }
    void   save() override { c_.save(); }
private:
    DigiConfig& c_;
};
