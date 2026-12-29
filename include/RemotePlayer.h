#pragma once

// RemotePlayer.h - an engine in another process, as an interface sees it
// (PlayerPort.h). Experimental (detachable engine, step F3).
//
// ONE THREAD, the interface's. Nothing here runs by itself.
//   pump()     takes in what has arrived and asks for the next frame when the
//              last one is there. It never waits. So an interface that stands
//              still asks for nothing, and one that is slow gets fewer frames.
//   commands   and changes to the playlist wait for their answer (a few
//              milliseconds: the engine takes a command at its next tick), and
//              then for one frame, so that the next line of the interface reads
//              the new state, as it does in the engine's own process.
//
// THE COPY of the playlist is an ordinary PlaylistManager that nobody else
// changes. It is brought up to date by row numbers and revisions: only the rows
// that were added when rows were added, all of them otherwise.
//
// WHEN THE ENGINE IS GONE alive() is false and lostWhy() says it in a sentence.
// Every reader still answers, with the last state; every command is refused.

#include "EngineLink.h"
#include "PlayerPort.h"
#include "PlayerState.h"
#include "PlayerWire.h"

#include <chrono>
#include <functional>
#include <string>
#include <vector>

class RemotePlayer final : public PlayerPort, private PlaylistGate {
public:
    // Takes a connection that has said hello. ready() waits for the first frame
    // and the first copy of the playlist; false: `why`.
    explicit RemotePlayer(enginelink::Link link) : link_(std::move(link)) {}
    ~RemotePlayer() override;
    bool ready(std::string& why);
    // The engine writes what is unwritten, so that the settings file is whole
    // before this interface reads it.
    void settleSettings();
    // This interface wrote the settings file: the engine and the others read it.
    void settingsWritten();
    // The number of the settings file as the engine knows it. When it moves,
    // somebody wrote it.
    std::uint64_t settingsRevision() const { return s_.settings_rev; }
    // End the engine, in order. The connection is of no use afterwards.
    bool shutdownEngine() override;
    bool askedToEnd() const { return asked_to_end_; }      // shutdownEngine was called and answered
    // How many interfaces and command lines are connected, this one included.
    int clients() const { return s_.clients; }

    bool remote() const override { return true; }
    bool alive() const override { return !gone_; }
    std::string lostWhy() const override { return why_; }
    void pump() override;

    engineproto::Reply execute(const engineproto::Command& c) override;
    engineproto::Reply beginRecording(const RecOptions& o, const std::string& station, const std::string& dir) override;
    void setDiscTitles(std::map<int, nowplaying::DiscTrack> t, bool assumed) override;
    void clearDiscTitles() override { setDiscTitles({}, false); }
    void endOfPlayer() override {}                       // the player goes on

    const PlaylistManager& playlist() const override { return copy_; }
    PlaylistGate& edit(int list = 0) override { edit_list_ = list; return *this; }
    bool                  severalLists() const override { return several_; }
    std::vector<ListInfo> lists() const override { return dir_; }
    // The list whose rows are here: what the engine says about another one is of use when
    // its rows have come.
    int  playingList() const override { return play_.list; }
    int  shownList() const override { return several_ ? s_.list_shown : 1; }
    void showList(int id) override;
    const PlaylistManager& rows(int id) const override { return id == play_.list ? copy_ : id == view_.list ? view_copy_ : nothing_; }
    void eachList(const std::function<void(const PlaylistManager&)>& f) override;
    std::vector<services::Notice> takeNotices() override { std::vector<services::Notice> v; v.swap(notices_); return v; }

    PlaybackState    state() const override { return static_cast<PlaybackState>(s_.state); }
    const TrackInfo& currentTrack() const override { return s_.track; }
    double positionSec() const override;
    double durationSec() const override { return s_.duration; }
    int    bitrateKbps() const override { return s_.bitrate; }
    int    currentBpm() const override { return s_.bpm; }
    bool   isCrossfading() const override { return s_.crossfading; }
    float  volume() const override { return s_.volume; }
    bool   muted() const override { return s_.muted; }
    float  balance() const override { return s_.balance; }
    float  speed() const override { return s_.speed; }
    bool   replayGain() const override { return s_.replaygain; }
    bool   eqEnabled() const override { return s_.eq_on; }
    float  getEqGain(int b) const override { return b >= 0 && b < kEqBands ? s_.eq[static_cast<std::size_t>(b)] : 0.0f; }
    std::uint32_t endpointMixRate() const override { return s_.mix_rate; }
    bool   bitPerfectActive() const override { return s_.bp_active; }
    bool   bitPerfectRequested() const override { return s_.bp_wanted; }
    bool   dspActive() const override { return s_.dsp; }
    std::vector<std::string> devices() override;
    int    selectedDeviceIndex() const override { return s_.device; }
    int    copySamples(float* dst, int n) override;

    bool        streamMode() const override { return s_.stream; }
    bool        streamConnecting() const override { return s_.connecting; }
    bool        streamBuffering() const override { return s_.buffering; }
    std::string streamUrl() const override { return s_.url; }
    std::string streamNowPlaying() const override { return s_.now_playing; }
    std::string streamArtUrl() const override { return s_.art_url; }
    int         streamPositionSec() const override { return s_.stream_position; }
    RemoctStreamInfo streamInfo() const override { return s_.info; }
    std::int32_t     streamEncodedCaps() const override { return s_.caps; }
    bool        recordingDrainSupported() const override { return s_.can_drain; }
    bool        recordingCopySupported() const override { return s_.can_copy; }
    RecorderInfo recorder() const override { RecorderInfo r = s_.rec; r.elapsed = s_.rec_elapsed; r.bytes = s_.rec_bytes; r.dropped = s_.rec_dropped; return r; }

    bool   cdMode() const override { return s_.cd_mode; }
    int    cdPositionSec() const override { return s_.cd_position; }
    int    cdDurationSec() const override { return s_.cd_duration; }
    int    cdCurrentTrack() const override { return s_.cd_track; }
    CdInfo cdSource() const override { return s_.cd; }
    const CdSheet&         cdSheet() const override { return sheet_; }
    const PlaylistManager& cdRows() const override { return cd_copy_; }
    bool      cdPlays() const override { return s_.cd_plays; }
    CdSession cdSession() const override { return s_.cd_waits; }
    bool      cdMissing(const std::string& path) const override;

    StationCover stationCover() override;
    int  sleepMinutes() const override { return s_.sleep_minutes; }
    int  sleepRemaining() const override { return s_.sleep_left; }
    bool playingEpisode() const override { return s_.episode; }
    std::string episodeId() const override { return s_.episode_id; }
    std::string episodePath() const override { return s_.episode_path; }
    PlaybackServices::EpisodeExtras episodeExtras() const override { return s_.extras; }

    // For tests and the log.
    std::uint64_t frames() const { return frames_; }
    std::uint64_t rowsFetched() const { return rows_fetched_; }

private:
    // PlaylistGate: each is one request.
    const PlaylistManager& edited() const override { return edit_list_ == 0 ? copy_ : rows(edit_list_); }
    const PlaylistManager& queued() const override { return copy_; }
    std::size_t addTrack(const std::string& p) override { return added(ask("add_track", p)); }
    std::size_t addIndexedTrack(const std::string& p, const std::string& a, const std::string& t, int d) override { return added(ask("add_indexed", p, a, t, d)); }
    std::size_t addStream(const std::string& u, const std::string& t) override { return added(ask("add_stream", u, {}, t)); }
    std::size_t addCDTrack(const std::string& p, const std::string& t, int d) override { return added(ask("add_cd", p, {}, t, d)); }
    std::size_t addCueAlbum(const std::string& c, int* n) override { const auto r = ask("add_cue", c); if (n) *n = r.count; return added(r); }
    void        addDirectoryAsync(const std::string& d) override { ask("add_folder", d); }
    int         loadPlaylist(const std::string& p, int* missing) override { const auto r = ask("load", p); if (missing) *missing = r.missing; return r.count; }
    void removeAt(std::size_t i) override { ask("remove", {}, {}, {}, 0, static_cast<long long>(i)); }
    void clear() override { ask("clear"); }
    void removeRows(const std::vector<std::size_t>& rows) override { if (!rows.empty()) ask("remove_rows", {}, {}, {}, 0, -1, &rows); }
    void moveUp(std::size_t i) override { ask("up", {}, {}, {}, 0, static_cast<long long>(i)); }
    void moveDown(std::size_t i) override { ask("down", {}, {}, {}, 0, static_cast<long long>(i)); }
    void cycleSort() override { ask("sort"); }
    bool replacePath(const std::string& path, const std::string& file) override { return ask("replace", path, {}, file).ok; }
    void setDisplayTitle(std::size_t i, const std::string& t) override { ask("title", {}, {}, t, 0, static_cast<long long>(i)); }
    void queueAdd(const PlaylistEntry& e) override { ask("queue_add", e.path, {}, e.display_title, e.duration_sec); }
    void queueRemoveAt(int i) override { ask("queue_remove", {}, {}, {}, 0, i); }
    void queueClear() override { ask("queue_clear"); }
    int  newList(const std::string& n) override { return numberOf(ask("list_new", {}, {}, n)); }
    int  copyList(int id, const std::string& n) override { edit_list_ = id; return numberOf(ask("list_copy", {}, {}, n)); }
    bool renameList(int id, const std::string& n) override { edit_list_ = id; return ask("list_name", {}, {}, n).ok; }
    bool moveList(int id, int step) override { edit_list_ = id; return step != 0 && ask(step < 0 ? "list_up" : "list_down").ok; }
    bool removeList(int id) override { edit_list_ = id; return ask("list_remove").ok; }
    void retitle(const std::string& path, const std::string& title) override;
    static int numberOf(const playerwire::Answer& a) { return a.ok ? a.count : 0; }
    void queueRemoveRows(const std::vector<std::size_t>& rows) override { if (!rows.empty()) ask("queue_remove_rows", {}, {}, {}, 0, -1, &rows); }

    static std::size_t added(const playerwire::Answer& a) { return a.ok && a.row >= 0 ? static_cast<std::size_t>(a.row) : std::string::npos; }
    playerwire::Answer ask(const char* op, const std::string& path = {}, const std::string& artist = {}, const std::string& title = {},
                           int duration = 0, long long index = -1, const std::vector<std::size_t>* rows = nullptr);
    playerwire::Answer roundTrip(std::uint64_t id, const std::string& text, bool then_frame = true);
    // Reads until `done` or the time is up. Everything that arrives is taken in.
    bool waitFor(const std::function<bool()>& done, int ms);
    void takeIn(const std::string& text);
    void askFrame();
    void freshFrame();                                   // asks for one and waits for it
    void syncRows();
    bool fetch(const char* what, int list, std::uint64_t rev, std::size_t from, std::size_t total, std::vector<PlaylistEntry>& out);
    // Which list a copy is of, and how old it is.
    struct Copy { int list = 0; std::uint64_t rev = 0; bool made = false; };
    const ListInfo* info(int list) const { for (const ListInfo& l : dir_) if (l.id == list) return &l; return nullptr; }
    bool wantsRows(const Copy& c, int list) const { const ListInfo* l = info(list); return l && (!c.made || c.list != list || c.rev != l->rev); }
    bool bringRows(PlaylistManager& rows, Copy& c, int list);
    int  playsNow() const { return several_ ? s_.list_playing : 1; }
    void listsArrived();                                 // the state has a new directory
    void applyFacts();                                   // current row, sort and modes, into the copies
    void lose(const std::string& why);
    void ended();                                        // the connection broke or was closed

    enginelink::Link link_;
    bool             gone_ = false, asked_to_end_ = false;
    std::string      why_;

    PlayerState      s_;
    std::vector<services::Notice> notices_;
    std::chrono::steady_clock::time_point s_at_ {};      // when the last frame came
    std::uint64_t    frame_id_ = 0;                      // the one that is waited for (0: none)
    std::chrono::steady_clock::time_point asked_at_ {};
    std::uint64_t    frames_ = 0, rows_fetched_ = 0;

    // The playlists. dir_ is never empty: an engine that knows of one gives it by the fields
    // that were there before, and then it has the number 1.
    std::vector<ListInfo> dir_ { ListInfo{ 1, "Playlist 1" } };
    bool             several_ = false;
    PlaylistManager  copy_, view_copy_, nothing_;        // the one that plays (the queue too); the one this interface shows, if it is another
    Copy             play_, view_;
    int              shows_ = 0, edit_list_ = 0;
    std::uint64_t    copy_queue_rev_ = 0;
    bool             copied_ = false;
    CdSheet          sheet_;                             // the loaded disc, as it was when sheet_.rev was the number
    PlaylistManager  cd_copy_;                           // its rows
    std::uint64_t    sheet_id_ = 0;                      // the request whose answer is waited for (0: none)
    void syncSheet();

    std::vector<float> samples_;
    std::chrono::steady_clock::time_point samples_wanted_ {}, cover_wanted_ {};

    StationCover     cover_;                             // the bytes this interface has
    // Answers that somebody waits for.
    std::uint64_t        wait_id_ = 0; bool got_answer_ = false, got_reply_ = false;
    playerwire::Answer   answer_;
    engineproto::Reply   reply_;
    std::vector<enginewire::List> lists_;
};
