#pragma once

// PlayerPort.h - what an interface knows of a player: its state, its commands
// and what it has to tell. Experimental (detachable engine, step F2a).
//
// THE ONE ABSTRACTION. The RE-MOCT interface (UIManager) holds a reference to
// this and to nothing else of the player: no AudioManager, no Engine. There are
// two implementations and ONE interface:
//   - LocalPlayer (LocalPlayer.h): the engine in this process. The program as
//     it always was.
//   - RemotePlayer (RemotePlayer.h): an engine in another process of the same
//     user, over the local endpoint.
//
// FOUR KINDS OF THINGS go through it:
//   state     the readers below. They have the names the interface always used.
//             In-process they read the audio manager; remote they read a mirror
//             of the engine's state record (PlayerState.h).
//   commands  execute() with the numbered commands (EngineProtocol.h), and the
//             few that carry more than a command can.
//   notices   things that happened once. Every client sees each one.
//   playlist  a read-only list and a gate for changes (PlaylistGate.h).
// Nothing here hands out a pointer into the player.
//
// The caller of anything here holds lock() (UIManager holds it for its whole
// loop except the wait for a key). Remote, the lock is nothing.

#include "CDSource.h"              // CDTrack, and OpenFail
#include "CdDisc.h"
#include "EngineProtocol.h"
#include "Integrations.h"          // StationCover
#include "PlaybackServices.h"      // services::Notice, nowplaying::Record
#include "PlaybackState.h"
#include "PlaylistGate.h"
#include "TrackInfo.h"
#include "core/remoct_plugin.h"    // RemoctStreamInfo: plain numbers

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

struct RecOptions;                 // StreamRecorder.h

// ── Plain records ────────────────────────────────────────────────────────────
inline constexpr int kEqBands    = 10;      // AudioManager::EQ_BANDS (LocalPlayer.cpp asserts it)
inline constexpr int kVizSamples = 2048;    // AudioManager::VIZ_BUF_SIZE (the same)

// The drive and the disc in it, as far as an interface shows them or a rip
// needs them. The names are CDSource's.
struct CdInfo {
    std::vector<CDTrack>  track_list;
    std::string           drive_letter, drive_model;
    int                   drive_offset = 0;
    bool                  offset_known = false;
    std::uint32_t         full_leadout = 0;
    std::vector<std::uint32_t> data_frames;
    bool                  is_paused = false, media_removed = false;
    CDSource::OpenFail    open_fail = CDSource::OpenFail::None;
    std::uint32_t         unread = 0;           // sectors of this track that could not be read: silence

    const std::vector<CDTrack>& tracks() const { return track_list; }
    const std::string& driveLetter() const     { return drive_letter; }
    const std::string& driveModel() const      { return drive_model; }
    int  driveOffset() const                   { return drive_offset; }
    bool paused() const                        { return is_paused; }
    bool mediaRemoved() const                  { return media_removed; }
    std::uint32_t unreadSectors() const        { return unread; }
    CDSource::OpenFail lastOpenFail() const    { return open_fail; }
    std::uint32_t fullLeadoutFrame() const     { return full_leadout; }
    const std::vector<std::uint32_t>& dataTrackFrames() const { return data_frames; }
    // CDSource::tocOffsets, the same rule on the same numbers: absolute frames.
    std::vector<std::uint32_t> tocOffsets() const {
        std::vector<std::uint32_t> offs;
        offs.reserve(track_list.size() + 1);
        for (const CDTrack& t : track_list) offs.push_back(t.start_frame);
        if (!track_list.empty()) offs.push_back(track_list.back().start_frame + track_list.back().length_lba);
        return offs;
    }
};

// The recorder as its panel shows it.
struct RecorderInfo {
    bool          on = false;
    int           elapsed = 0, cut_index = 0, ads = 0, finished = 0;
    std::uint64_t bytes = 0, dropped = 0;
    std::string   error;
    bool          recording() const     { return on; }
    int           elapsedSec() const    { return elapsed; }
    int           cutIndex() const      { return cut_index; }
    int           adsSkipped() const    { return ads; }
    int           finishedCuts() const  { return finished; }
    std::uint64_t bytesWritten() const  { return bytes; }
    std::uint64_t droppedFrames() const { return dropped; }
    const std::string& lastError() const { return error; }
};

// One of several playlists, without its rows (Playlists.h).
struct ListInfo {
    int           id = 0;                         // never changes and never comes again
    std::string   name;
    std::uint64_t rows = 0, row = 0;              // how many, and the current one
    std::uint64_t rev = 0, base = 0, content = 0; // PlaylistManager::rowsRevision, rowsBase, contentRevision
    std::uint64_t seconds = 0;                    // all of it together
    int           sort = 0, pending = 0;          // pending: files a loader has still to add
    bool          loading = false;
    bool          discs = false;                  // tracks of a CD are among the rows
};

class PlayerPort {
public:
    virtual ~PlayerPort() = default;

    // ── What kind of player this is ─────────────────────────────────────────
    virtual bool remote() const = 0;               // an engine in another process
    // False when the engine is gone; `why` in a sentence. In-process: always there.
    virtual bool alive() const { return true; }
    virtual std::string lostWhy() const { return {}; }
    // Remote only: end the engine too. In-process it ends with this program.
    virtual bool shutdownEngine() { return false; }

    // ── The engine's lock (in-process only) ─────────────────────────────────
    virtual void lock()   {}
    virtual void unlock() {}
    virtual int  letGo()       { return 0; }       // altogether; says how often it was held
    virtual void takeBack(int) {}
    struct Guard {
        explicit Guard(PlayerPort& p) : p_(p) { p_.lock(); }
        ~Guard() { p_.unlock(); }
        Guard(const Guard&) = delete; Guard& operator=(const Guard&) = delete;
    private: PlayerPort& p_;
    };
    struct Release {
        explicit Release(PlayerPort& p) : p_(p), n_(p.letGo()) {}
        ~Release() { p_.takeBack(n_); }
        Release(const Release&) = delete; Release& operator=(const Release&) = delete;
    private: PlayerPort& p_; int n_;
    };

    // True on a thread of the engine's own. For the "nothing draws here" guard.
    virtual bool onEngineThread() const { return false; }

    // One pass of the interface: in-process a step of the engine, remote the
    // latest state from the wire. Never waits.
    virtual void pump() = 0;

    // ── Commands ────────────────────────────────────────────────────────────
    virtual engineproto::Reply execute(const engineproto::Command& c) = 0;
    void command(engineproto::Cmd c, double number = 0.0, int index = -1, bool flag = false,
                 const std::string& text = {}, const std::string& text2 = {}) {
        engineproto::Command k;
        k.cmd = c; k.number = number; k.index = index; k.flag = flag; k.text = text; k.text2 = text2;
        execute(k);
    }
    // Those that carry more. Recording: the options' `pull` is not looked at.
    virtual engineproto::Reply beginRecording(const RecOptions& opt, const std::string& station, const std::string& out_dir) = 0;
    virtual void setDiscTitles(std::map<int, nowplaying::DiscTrack> titles, bool assumed) = 0;
    virtual void clearDiscTitles() = 0;
    // Where the book or episode that plays is, written now: this interface ends
    // and the player with it. Remote: nothing, the player goes on.
    virtual void endOfPlayer() = 0;

    // The old setters, said as commands. One line each, so that the interface's
    // code reads as it did.
    void setBalance(float b)          { command(engineproto::Cmd::SetBalance, b); }
    void adjustSpeed(float d)         { command(engineproto::Cmd::SpeedBy, d); }
    void setReplayGain(bool on)       { command(engineproto::Cmd::SetReplayGain, 0.0, -1, on); }
    void setEqGain(int band, float db){ command(engineproto::Cmd::EqGain, db < -12.0f ? -12.0 : db > 12.0f ? 12.0 : static_cast<double>(db), band); }
    void setEqEnabled(bool on)        { command(engineproto::Cmd::EqEnable, 0.0, -1, on); }
    void resetEq()                    { command(engineproto::Cmd::EqReset); }
    // The output device by its row in the last devices() list (-1: the
    // system's default). The name must still be the one shown there.
    void setDevice(int row, const std::string& name = {}) { command(engineproto::Cmd::SetDevice, 0.0, row, false, name); }
    void setPreferDigital(bool on)    { command(engineproto::Cmd::PreferDigital, 0.0, -1, on); }
    void setProbeMinted(bool on)      { command(engineproto::Cmd::ProbeMinted, 0.0, -1, on); }
    void setRepinMode(int mode)       { command(engineproto::Cmd::RepinMode, 0.0, mode); }
    void setDeepLog(bool on)          { command(engineproto::Cmd::DeepLog, 0.0, -1, on); }
    void endRecording()               { command(engineproto::Cmd::RecordStop); }
    // The drive. closeCD(true) also forgets a track end that is waiting.
    bool openCD(const std::string& drive) {
        engineproto::Command k; k.cmd = engineproto::Cmd::CdOpen; k.text = drive;
        return execute(k).result == engineproto::Result::Ok;
    }
    // The loaded disc, closed by a stop: open it again. False: a notice says why.
    bool openCDAgain(const std::string& drive) {
        engineproto::Command k; k.cmd = engineproto::Cmd::CdOpenAgain; k.text = drive;
        return execute(k).result == engineproto::Result::Ok;
    }
    void closeCD(bool forget_track_end = false) { command(engineproto::Cmd::CdClose, 0.0, -1, forget_track_end); }
    void quietReader(const std::string& drive = {}) { command(engineproto::Cmd::CdQuietReader, 0.0, -1, false, drive); }   // a rip begins
    void ripEnds()                    { command(engineproto::Cmd::CdRipEnds); }
    void markEpisode(const std::string& path, const std::string& id) { command(engineproto::Cmd::EpisodeMark, 0.0, -1, false, path, id); }
    void episodeArt(const std::string& url, const std::string& disk, bool is_feed) { command(engineproto::Cmd::EpisodeArt, 0.0, -1, is_feed, url, disk); }
    void episodeChapters(const std::string& url) { command(engineproto::Cmd::EpisodeChapters, 0.0, -1, false, url); }
    void episodeChosen()              { command(engineproto::Cmd::EpisodeChosen); }
    void bookChosen(const std::string& path) { command(engineproto::Cmd::BookChosen, 0.0, -1, false, path); }
    void rowMoved(int row = -1)       { command(engineproto::Cmd::RowMoved, 0.0, row); }   // -1: where it is now

    // ── The playlist and the queue ──────────────────────────────────────────
    // The list that plays, and the queue, repeat and shuffle.
    virtual const PlaylistManager& playlist() const = 0;
    // Changes. `list`: the number of the playlist they are for (0: the one that plays).
    // It holds until edit() is called again. The queue is one for all.
    virtual PlaylistGate&          edit(int list = 0) = 0;

    // ── Several playlists. An interface uses ListsClient.h ──────────────────
    // They are the engine's: what is in them, which one plays, and the files they are kept
    // in. Which one is on screen is each interface's own.
    virtual bool                   severalLists() const = 0;          // false: an older engine, with one
    virtual std::vector<ListInfo>  lists() const = 0;                 // never empty
    virtual int                    playingList() const = 0;           // 0: it was deleted
    virtual int                    shownList() const = 0;             // the one that was on screen last, anywhere
    // This interface shows that one from now on.
    virtual void                   showList(int id) = 0;
    // Its rows: of the list that plays or of the one this interface shows. Of any other: none.
    virtual const PlaylistManager& rows(int id) const = 0;
    // All rows of all lists. For something rare: an interface of an engine in another
    // process has to fetch those it does not have.
    virtual void                   eachList(const std::function<void(const PlaylistManager&)>& f) = 0;

    // ── What happened ───────────────────────────────────────────────────────
    // Notices this interface has not seen yet, oldest first.
    virtual std::vector<services::Notice> takeNotices() = 0;

    // ── State ───────────────────────────────────────────────────────────────
    virtual PlaybackState    state() const = 0;
    virtual const TrackInfo& currentTrack() const = 0;
    virtual double positionSec() const = 0;
    virtual double durationSec() const = 0;
    virtual int    bitrateKbps() const = 0;
    virtual int    currentBpm() const = 0;
    virtual bool   isCrossfading() const = 0;
    virtual float  volume() const = 0;
    virtual bool   muted() const = 0;
    virtual float  balance() const = 0;
    virtual float  speed() const = 0;
    virtual bool   replayGain() const = 0;
    virtual bool   eqEnabled() const = 0;
    virtual float  getEqGain(int band) const = 0;
    virtual std::uint32_t endpointMixRate() const = 0;
    virtual bool   bitPerfectActive() const = 0;
    virtual bool   bitPerfectRequested() const = 0;
    virtual bool   dspActive() const = 0;
    virtual std::vector<std::string> devices() = 0;            // asks the system each time
    virtual int    selectedDeviceIndex() const = 0;
    // The last samples that were played, for the spectrum: how many were given.
    virtual int    copySamples(float* dst, int n) = 0;

    virtual bool        streamMode() const = 0;
    virtual bool        streamConnecting() const = 0;
    virtual bool        streamBuffering() const = 0;
    virtual std::string streamUrl() const = 0;
    virtual std::string streamNowPlaying() const = 0;
    virtual std::string streamArtUrl() const = 0;
    virtual int         streamPositionSec() const = 0;
    virtual RemoctStreamInfo streamInfo() const = 0;
    virtual std::int32_t     streamEncodedCaps() const = 0;
    virtual bool        recordingDrainSupported() const = 0;
    virtual bool        recordingCopySupported() const = 0;
    virtual RecorderInfo recorder() const = 0;

    virtual bool   cdMode() const = 0;
    virtual int    cdPositionSec() const = 0;
    virtual int    cdDurationSec() const = 0;
    virtual int    cdCurrentTrack() const = 0;
    virtual CdInfo cdSource() const = 0;
    // The CD beside the playlist, the engine's CdDeck. An interface uses CdClient.h.
    virtual const CdSheet&         cdSheet() const = 0;
    virtual const PlaylistManager& cdRows() const = 0;       // the disc's own list
    virtual bool      cdPlays() const = 0;                   // and not the playlist
    virtual CdSession cdSession() const = 0;                 // what it interrupted
    virtual bool      cdMissing(const std::string& path) const = 0;
    std::vector<CDTrack> cdTracks() const { return cdSource().track_list; }

    // The cover of the song a station plays, found by the engine. Asking says that
    // somebody shows it, so it is looked for from then on.
    virtual StationCover stationCover() = 0;
    virtual int  sleepMinutes() const = 0;
    virtual int  sleepRemaining() const = 0;
    virtual bool playingEpisode() const = 0;
    virtual std::string episodeId() const = 0;
    virtual std::string episodePath() const = 0;
    virtual PlaybackServices::EpisodeExtras episodeExtras() const = 0;
};
