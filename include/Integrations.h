#pragma once

// Integrations.h - what the engine shows the system around it: the operating
// system's media card (with its keys) and Discord. Experimental (detachable
// engine, step F4).
//
// ONE OWNER. An engine has one of these and an interface has none, so an
// interface that comes or goes can neither double a card nor take it away, and
// the media keys work with no interface at all. It was part of the interface's
// loop (updateScrobbler and its neighbours); the rules are those, moved.
//
// A THREAD OF ITS OWN. Talking to the session bus, to Discord's pipe, to a
// cover service, or reading a picture out of a file can take time. The engine's
// tick only hands over a small record of facts (look(), under the engine's
// lock) and never waits for any of it. What the media keys ask for goes the
// other way as commands (Engine::post).
//
// Nothing is published that the user has not switched on: the card follows
// os_media_control, Discord follows discord_presence, as before.

#include "ArtMissCache.h"
#include "DiscordRP.h"
#include "EngineProtocol.h"
#include "MediaRouter.h"
#include "NowPlaying.h"
#include "PlaybackState.h"
#include "SeekCoalescer.h"
#include "core/IMediaControl.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// The cover of the song a station plays, as far as it is known.
struct StationCover {
    std::string   key;                  // "artist\ttitle" it belongs to ("" : no song named)
    bool          resolved = false;     // the search is over; empty bytes then mean "none"
    std::shared_ptr<const std::vector<std::uint8_t>> bytes;
    std::uint64_t version = 0;          // changes with every change of the above
};

class Integrations {
public:
    // What the engine's tick hands over. Plain copies.
    struct Facts {
        nowplaying::Record rec;
        PlaybackState state = PlaybackState::Stopped;
        bool          stream = false;
        std::string   station_line, station_art;
        std::string   file;                              // the playing file
        double        card_position = 0.0, card_duration = 0.0;
        double        live_position = 0.0;               // for an absolute seek
        int           row = 0;
        bool          recording = false;
        bool          rip_active = false;                // a rip owns a drive. The media keys work: the engine refuses only that drive
        bool          media_on = false, discord_on = false;
        std::uint64_t replays = 0;                       // repeat-one started the same track again this often
        std::string   episode_art, episode_art_disk;     // of the podcast episode that plays
        bool          episode_art_is_feed = false;
    };
    // Where it gets and puts things. Every member has a default that is the real
    // one; a test gives its own.
    struct Ways {
        core::IMediaControl* media = nullptr;                                 // null: core::mediaControl(), made on the thread when media_on is first true
        core::IIpc*          discord_ipc = nullptr;                           // null: the real one
        std::function<bool(const engineproto::Command&)> post;                // to the engine
        std::function<void(const std::string& raw_now_playing, const std::vector<std::uint8_t>&)> recorder_art;
        std::function<std::vector<std::uint8_t>(const std::string&)> embedded;
        std::function<std::vector<std::uint8_t>(const std::string&, const std::string&, const std::string&)> station;
        std::function<std::vector<std::uint8_t>(const std::string&, bool, const std::string&)> episode;
        std::function<std::string(const std::string& artist, const std::string& title)> song_url, album_url;
        std::function<std::vector<std::uint8_t>()> logo;
    };

    explicit Integrations(Ways ways);
    ~Integrations();                                     // stop()
    Integrations(const Integrations&)            = delete;
    Integrations& operator=(const Integrations&) = delete;

    void start();
    void stop();                                         // clears the card and Discord. Not with the engine's lock held
    // From the engine's tick: a new look at the facts. Copies and returns.
    void look(Facts f);
    // An interface shows the station's cover, so it is to be looked for even when
    // neither the card nor a recording needs it. Holds for two seconds.
    void wantStationCover() { want_until_.store(nowMs() + 2000); }
    StationCover stationCover() const;

    // For tests: how many passes the thread has made.
    std::uint64_t passes() const { return passes_.load(); }

private:
    static std::int64_t nowMs();
    void run();
    void makeCard();
    void step(const Facts& f);
    void followStation(const Facts& f);
    void followCard(const Facts& f);
    void followDiscord(const Facts& f);
    void flushSeek(const Facts& f);
    void setCover(const std::string& key, bool resolved, std::vector<std::uint8_t> bytes);
    void post(engineproto::Cmd c, double number = 0.0);

    // One lookup at a time on a thread of its own; its result is taken at a later pass.
    template <class T> struct Lookup {
        std::thread       th;
        std::atomic<bool> busy { false }, done { false };
        std::mutex        mtx;
        std::string       key;
        T                 result;
        ~Lookup() { if (th.joinable()) th.join(); }
        template <class F> bool start(const std::string& k, F work) {
            if (busy.load()) return false;
            busy.store(true); done.store(false);
            if (th.joinable()) th.join();
            { std::lock_guard<std::mutex> lk(mtx); key = k; result = T(); }
            th = std::thread([this, work] { T r = work(); { std::lock_guard<std::mutex> lk(mtx); result = std::move(r); } done.store(true); });
            return true;
        }
        bool take(std::string& k, T& r) {
            if (!done.exchange(false)) return false;
            { std::lock_guard<std::mutex> lk(mtx); k = key; r = std::move(result); }
            if (th.joinable()) th.join();
            busy.store(false);
            return true;
        }
    };

    Ways ways_;
    std::thread             thread_;
    std::mutex              mtx_;                        // facts_, fresh_
    std::condition_variable cv_;
    Facts                   facts_;
    bool                    have_ = false;
    std::atomic<bool>       run_ { false };
    std::atomic<std::uint64_t> passes_ { 0 };
    std::atomic<std::int64_t>  want_until_ { 0 };

    // The thread's own from here on.
    core::IMediaControl* media_ = nullptr;
    MediaRouter          router_;
    SeekCoalescer        seek_;
    std::chrono::steady_clock::time_point last_seek_ {};
    bool        card_shown_ = false;
    bool        card_active_ = false;                          // it was told that something plays or is paused
    std::string card_artist_, card_title_, card_art_;
    int         card_row_ = 0; bool card_stream_ = false; std::string card_file_;      // what the title belongs to
    std::string file_;                                   // whose picture is in file_cover_
    std::vector<std::uint8_t> file_cover_;
    std::string episode_url_;                            // whose picture is in episode_cover_
    std::vector<std::uint8_t> episode_cover_;

    mutable std::mutex cover_mtx_;
    StationCover       cover_;
    std::string        last_station_art_, recorder_art_for_;
    bool               station_fetch_was_own_ = false;   // the fetch in flight is for the station's own address
    ArtMissCache       misses_;                          // songs whose cover was not found, for both lookups

    DiscordRP   discord_;
    bool        discord_shown_ = false, discord_force_ = false, discord_was_on_ = false;
    std::string discord_id_, discord_artist_, discord_title_, discord_album_, discord_station_art_;
    long        discord_start_ = 0;
    std::uint64_t discord_play_ = 0, discord_replays_ = 0;
    std::string discord_image_key_, discord_image_url_;

    // Last, so that they end first: their threads touch nothing else of this.
    Lookup<std::vector<std::uint8_t>> station_lookup_, episode_lookup_;
    Lookup<std::string>               image_lookup_;
};
