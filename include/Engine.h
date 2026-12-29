#pragma once

// Engine.h - the playback engine's own clock and its lock.
// (experimental-detachengine, step B2a. See docs/detach-engine.md.)
//
// WHAT THIS IS FOR. Until now everything that has to happen "while music
// plays" hung off the terminal UI's loop: it waits up to 80 ms for a key, then
// polls the audio manager, arms the next track, and so on. No key loop, no
// playback bookkeeping: a track would end and nothing would start the next.
// A playback engine that is to outlive its terminal needs a clock of its own.
//
// WHAT IT DOES TODAY. It owns the part of that work that needs nothing from a
// screen:
//   - AudioManager::pollEvents (installs track swaps, fires the callbacks),
//   - arming the next track (NextArm.h; the armed/failed mirrors live here),
//   - the auto-advance policy (what plays when a track ends; this was a pair
//     of lambdas in main.cpp and is moved here unchanged).
// tick() does these. The UI loop calls tick() where it used to do them itself,
// and a thread of the engine's own calls it every few milliseconds in between,
// whenever the UI is not working. So a playlist plays on whether or not anyone
// is waiting for a key.
//
// THE LOCK. AudioManager's control side and PlaylistManager were written for
// ONE control thread and are not synchronised. A second thread must not touch
// them concurrently. So there is one lock, held by whoever does control work:
//   - the UI thread holds it for all of its loop EXCEPT while it waits for a
//     key (and whenever a window callback runs UI code from inside that wait,
//     that callback takes it too);
//   - the clock thread takes it for the length of one tick.
// It is recursive because UI code re-enters (a draw pumps window messages,
// which can call back into UI code that locks again).
//
// The audio callback is NOT involved: it never took a lock and takes none now.
//
// SERVICES. What a player does for its listener with nobody watching is the
// engine's too (PlaybackServices.h): the record of what is playing and the
// scrobble rule so far. tick() steps them.
//
// WHAT STILL LIVES IN THE UI and is therefore still driven by the UI loop
// only: OS media control, the recorder's title feed, resume positions, the
// sleep timer, play counts. Moving those here, one at a time, goes on.

#include "AudioManager.h"
#include "CdDeck.h"
#include "EngineProtocol.h"
#include "Integrations.h"        // Facts and StationCover only: the engine calls it through the three functions below
#include "PlaybackServices.h"
#include "PlayerState.h"
#include "PlaylistEdit.h"
#include "Playlists.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

class PlaylistManager;

class Engine {
public:
    // disc_id: the disc ID of a table of contents (MBLookup::computeDiscId), handed in
    // so that a test needs no network code. Without it no disc has an identity.
    Engine(AudioManager& audio, PlaylistManager& playlist, CdDeck::IdFn disc_id = nullptr);
    ~Engine();                                   // stops the clock
    Engine(const Engine&)            = delete;
    Engine& operator=(const Engine&) = delete;

    // ── The engine lock ──────────────────────────────────────────────────────
    void lock()   { mtx_.lock(); if (depth_++ == 0) owner_.store(std::this_thread::get_id()); }
    void unlock() { if (--depth_ == 0) owner_.store(std::thread::id{}); mtx_.unlock(); }
    // Gives it up altogether, however often this thread holds it (not at all is
    // allowed too), and takes it back as often.
    int  letGo() {
        if (owner_.load() != std::this_thread::get_id()) return 0;
        const int n = depth_;
        for (int i = 0; i < n; ++i) unlock();
        return n;
    }
    void takeBack(int n) { for (int i = 0; i < n; ++i) lock(); }
    struct Guard {                               // holds it for a scope
        explicit Guard(Engine& e) : e_(e) { e_.lock(); }
        ~Guard() { e_.unlock(); }
        Guard(const Guard&) = delete; Guard& operator=(const Guard&) = delete;
    private: Engine& e_;
    };
    struct Release {                             // gives it up for a scope (the wait for a key, a write to the terminal)
        explicit Release(Engine& e) : e_(e), n_(e.letGo()) {}
        ~Release() { e_.takeBack(n_); }
        Release(const Release&) = delete; Release& operator=(const Release&) = delete;
    private: Engine& e_; int n_;
    };

    // ── The system around the engine (Integrations.h), set by the program ───
    // Given the facts at every look of the services; must copy and return.
    std::function<void(Integrations::Facts)> on_facts;
    // The cover of the song a station plays, and "somebody shows it".
    std::function<StationCover()>            cover_now;
    std::function<void()>                    cover_wanted;
    Integrations::Facts facts() const;                      // the caller holds the lock
    // From the integrations' thread: the cover for the recorder's current cut. Takes the lock.
    void recorderArt(const std::string& raw_now_playing, const std::vector<std::uint8_t>& bytes);
    // ── The CD beside the playlist (CdDeck.h) ───────────────────────────────
    // The deck is the engine's: the loaded disc, its list, whose turn it is and what
    // the disc interrupted are there whether or not an interface is. Interfaces see
    // it through PlayerPort and change it with the Cd commands.
    CdDeck&       deck()       { return deck_; }
    const CdDeck& deck() const { return deck_; }
    // The machine's optical drives (OpticalDrives.h). Unset: none is ever looked for.
    std::function<std::vector<std::string>()> drives;
    // The loaded disc as an interface shows it. Its number moves when any of it does.
    const CdSheet& cdSheet();
    std::uint64_t  cdRevision() const { return cd_rev_; }
    // The words of the loaded disc, found by whoever looked them up: for what is
    // scrobbled, for the rows of the disc and for its entries in the playlist.
    void setDiscTitles(std::map<int, nowplaying::DiscTrack> titles, bool assumed);
    // The disc of `drive` was closed by a stop: open it (Cmd::CdOpenAgain). On false
    // a notice says why, and when the tray is known to be empty the disc is gone.
    bool openAgain(const std::string& drive);
    // A rip owns the drive (Cmd::CdQuietReader to Cmd::CdRipEnds).
    bool ripActive() const { return rip_active_; }

    // ── Commands and status, version 1 (EngineProtocol.h), in this process ──
    // execute: the caller holds the lock. The command is checked by
    // engineproto::validate first, whoever sends it.
    engineproto::Reply  execute(const engineproto::Command& c);
    engineproto::Status status() const;
    // post: from ANY thread, no lock needed. The command waits in a short queue
    // and is executed by the next tick, on the thread that ticks; the reply
    // goes to on_reply there. False when the queue is full (64 commands).
    bool post(engineproto::Command c);
    std::function<void(const engineproto::Reply&)>  on_reply;
    // Called from a tick when the situation changed (EngineProtocol.h,
    // sameSituation): state, track, row, volume, modes, queue. Not for the
    // position, which is asked for.
    std::function<void(const engineproto::Status&)> on_status;

    // Everything an interface shows of the player, and the last samples for its
    // spectrum. The caller holds the lock.
    PlayerState playerState();
    int copySamples(float* dst, int n) { return audio_.copySamples(dst, n); }
    // Something from the start of an engine with no UI, for the first interface that comes.
    std::string say_at_start;

    // The settings file (set by the program): its number, which moves when anybody
    // wrote it; somebody else wrote it; write what is unwritten now.
    std::function<std::uint64_t()> settings_revision;
    std::function<void()>          settings_changed, settings_write;

    // The services of the engine: what is playing, the scrobble rule. One per
    // engine, none in a client. Used with the lock held.
    PlaybackServices&       services()       { return services_; }
    const PlaybackServices& services() const { return services_; }

    // The output devices the system has now, by name. Cmd::SetDevice chooses by
    // the row of the last list that was given. The caller holds the lock.
    std::vector<std::string> devices();
    // Record the station that plays. The caller holds the lock.
    engineproto::Reply beginRecording(const RecOptions& opt, const std::string& station, const std::string& out_dir);

    // Every change to the playlist and to the queue (PlaylistEdit.h). A client
    // has a const reference to the playlist and this, and nothing else.
    // `list`: which playlist (0: the one that plays). It holds until the next call.
    PlaylistEdit& edit(int list = 0) { return edit_.on(list); }

    // ── Several playlists (Playlists.h) ──────────────────────────────────────
    // The engine's, like everything that plays: they are there, are kept on disk and go on
    // whether or not an interface is there. The object this engine was made with is always
    // the list that plays. Playlists::open is the program's to call (PlaylistStart.h).
    Playlists&       lists()       { return lists_; }
    const Playlists& lists() const { return lists_; }
    std::vector<ListInfo> listInfos();

    // Wires AudioManager's track-end and preload callbacks to the advance
    // policy. Once, before anything plays.
    void installAdvancePolicy();

    // One step of engine work. The caller holds the lock.
    void tick();

    // The engine's own thread: lock, tick, unlock, wait `period_ms`.
    void startClock(int period_ms = 10);
    void stopClock();
    bool clockRunning() const { return clock_run_.load(std::memory_order_acquire); }
    // True on the engine's own thread. For the "nothing draws here" guard.
    static bool onClockThread();

    // ── Counters, for tests and the log ─────────────────────────────────────
    std::uint64_t ticks()      const { return ticks_.load(std::memory_order_relaxed); }       // all ticks
    std::uint64_t clockTicks() const { return clock_ticks_.load(std::memory_order_relaxed); } // by the clock thread
    std::uint64_t advances()   const { return advances_.load(std::memory_order_relaxed); }    // track ends handled
    std::uint64_t clockAdvances() const { return clock_advances_.load(std::memory_order_relaxed); }  // of them, on the clock thread
    // The longest single tick so far, in milliseconds. A tick is meant to take
    // well under one; anything long is control work that blocks.
    std::uint32_t longestTickMs() const { return longest_tick_ms_.load(std::memory_order_relaxed); }
    std::uint64_t restarts()   const { return restarts_.load(std::memory_order_relaxed); }      // tracks the policy had to START (no swap had happened)

private:
    void onPreloadNext();                        // after a crossfade swap: account for what it consumed
    void onTrackEnd();                           // a track ended: account, or start the next
    // Start what a row of the playlist or the queue names. by_name: somebody chose
    // just this one, so a CD track whose disc is not known to be anywhere is looked for.
    void start(const std::string& path, engineproto::Reply& r, bool by_name);
    void startRow(std::size_t row, engineproto::Reply& r, int list = 0);      // make its list the playing one, select it and start it
    int  which(int list) const { return PlaylistEdit::which(lists_, list); }
    void makePlaying(int list);                                      // starts nothing
    cdid::Note discNote(int track) const;                            // what is known of a track of the loaded disc
    // Why something from a CD does not play: into the reply, and to everybody as a notice.
    void sayCd(CdDeck::Start s, const std::string& path, engineproto::Reply& r);
    void afterDiscRow(CdDeck::Start s, engineproto::Reply& r);
    engineproto::Reply cd(const engineproto::Command& c);            // the Cd commands
    void onDiscChanged();
    void playNamed(const std::string& text, engineproto::Reply& r, bool start, int list = 0);
    void queueNamed(const std::string& text, engineproto::Reply& r);
    std::mutex                       q_mtx_;          // only for the command queue, never held with work
    std::deque<engineproto::Command> q_;
    engineproto::Status              last_status_;
    std::chrono::steady_clock::time_point last_status_at_ {};

    AudioManager&    audio_;
    PlaylistManager& playlist_;
    std::recursive_mutex mtx_;
    int                  depth_ = 0;              // how often the holder holds it; only the holder looks
    std::atomic<std::thread::id> owner_ {};
    Playlists        lists_;
    struct ListSum { std::uint64_t rev = 0, seconds = 0; bool discs = false; };
    std::map<int, ListSum> list_sums_;            // what is not counted anew at every look
    PlaybackServices services_;
    PlaylistEdit     edit_;
    std::vector<AudioManager::DeviceInfo> devices_;    // the last list given
    CdDeck           deck_;
    CdSheet          cd_sheet_;
    std::uint64_t    cd_load_ = 0;
    std::uint64_t    cd_rev_ = 1;                 // never 0: that is "nothing seen yet"
    bool             rip_active_ = false;
    std::string      rip_drive_;                  // the drive the rip reads: refused to everybody else
    void dropDisc(const std::string& drive, bool while_playing);       // it is gone: its list, the rows of a disc loaded the old way, and word of it
    std::chrono::steady_clock::time_point last_services_at_ {};

    // UI-thread mirrors no more: the engine owns what is armed (see NextArm.h
    // for why these are mirrors and never read back from AudioManager).
    std::string armed_next_;
    std::string failed_next_;

    std::thread       clock_;
    std::atomic<bool> clock_run_ { false };
    int               period_ms_ = 10;
    std::mutex              woken_mtx_;
    std::condition_variable woken_cv_;
    bool                    woken_ = false;       // guarded by woken_mtx_
    std::atomic<std::uint64_t> ticks_ { 0 }, clock_ticks_ { 0 }, advances_ { 0 }, clock_advances_ { 0 }, restarts_ { 0 };
    std::atomic<std::uint32_t> longest_tick_ms_ { 0 };
};
