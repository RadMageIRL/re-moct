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
private:
    DigiConfig& c_;
};
