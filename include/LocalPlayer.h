#pragma once

// LocalPlayer.h - the engine in this process, as an interface sees it
// (PlayerPort.h). Experimental (detachable engine, step F2a).
//
// A thin adapter: every reader reads the audio manager directly, so an
// interface in the engine's own process sees what it always saw, at the moment
// it looks; every command goes through Engine::execute.

#include "AudioManager.h"
#include "Engine.h"
#include "PlayerPort.h"

class LocalPlayer final : public PlayerPort {
public:
    LocalPlayer(Engine& engine, AudioManager& audio, PlaylistManager& playlist)
        : engine_(engine), audio_(audio), playlist_(playlist) {}

    // The facts of the drive, from the CD source. Also for the state record.
    static CdInfo       cdInfo(const AudioManager& a);
    static RecorderInfo recorderInfo(AudioManager& a);

    bool remote() const override { return false; }
    void lock() override   { engine_.lock(); }
    void unlock() override { engine_.unlock(); }
    int  letGo() override  { return engine_.letGo(); }
    void takeBack(int n) override { engine_.takeBack(n); }
    void pump() override   { engine_.tick(); }
    bool onEngineThread() const override { return Engine::onClockThread(); }

    engineproto::Reply execute(const engineproto::Command& c) override { return engine_.execute(c); }
    engineproto::Reply beginRecording(const RecOptions& o, const std::string& station, const std::string& dir) override { return engine_.beginRecording(o, station, dir); }
    void setDiscTitles(std::map<int, nowplaying::DiscTrack> t, bool assumed) override { engine_.setDiscTitles(std::move(t), assumed); }
    void clearDiscTitles() override { engine_.setDiscTitles({}, false); }
    void endOfPlayer() override { engine_.services().flushBook(); engine_.services().flushEpisode(); }
    const PlaylistManager& playlist() const override { return playlist_; }
    PlaylistGate& edit(int list = 0) override        { return engine_.edit(list); }
    bool                  severalLists() const override { return true; }
    std::vector<ListInfo> lists() const override     { return engine_.listInfos(); }
    int  playingList() const override                { return engine_.lists().playing(); }
    int  shownList() const override                  { return engine_.lists().shownId(); }
    void showList(int id) override                   { engine_.lists().shown(id); }
    const PlaylistManager& rows(int id) const override { return std::as_const(engine_).lists().rows(id); }
    void eachList(const std::function<void(const PlaylistManager&)>& f) override { engine_.lists().each([&](PlaylistManager& l) { f(l); }); }

    std::vector<services::Notice> takeNotices() override { return engine_.services().noticesSince(seen_); }

    PlaybackState    state() const override         { return audio_.state(); }
    const TrackInfo& currentTrack() const override  { return audio_.currentTrack(); }
    double positionSec() const override   { return audio_.positionSec(); }
    double durationSec() const override   { return audio_.durationSec(); }
    int    bitrateKbps() const override   { return audio_.bitrateKbps(); }
    int    currentBpm() const override    { return audio_.currentBpm(); }
    bool   isCrossfading() const override { return audio_.isCrossfading(); }
    float  volume() const override        { return audio_.volume(); }
    bool   muted() const override         { return audio_.muted(); }
    float  balance() const override       { return audio_.balance(); }
    float  speed() const override         { return audio_.speed(); }
    bool   replayGain() const override    { return audio_.replayGain(); }
    bool   eqEnabled() const override     { return audio_.eqEnabled(); }
    float  getEqGain(int b) const override { return audio_.getEqGain(b); }
    std::uint32_t endpointMixRate() const override { return audio_.endpointMixRate(); }
    bool   bitPerfectActive() const override    { return audio_.bitPerfectActive(); }
    bool   bitPerfectRequested() const override { return audio_.bitPerfectRequested(); }
    bool   dspActive() const override           { return audio_.dspActive(); }
    std::vector<std::string> devices() override { return engine_.devices(); }
    int    selectedDeviceIndex() const override { return audio_.selectedDeviceIndex(); }
    int    copySamples(float* dst, int n) override { return audio_.copySamples(dst, n); }

    bool        streamMode() const override        { return audio_.streamMode(); }
    bool        streamConnecting() const override  { return audio_.streamConnecting(); }
    bool        streamBuffering() const override   { return audio_.streamBuffering(); }
    std::string streamUrl() const override         { return audio_.streamUrl(); }
    std::string streamNowPlaying() const override  { return audio_.streamNowPlaying(); }
    std::string streamArtUrl() const override      { return audio_.streamArtUrl(); }
    int         streamPositionSec() const override { return audio_.streamPositionSec(); }
    RemoctStreamInfo streamInfo() const override   { return audio_.streamInfo(); }
    std::int32_t     streamEncodedCaps() const override { return audio_.streamEncodedCaps(); }
    bool        recordingDrainSupported() const override { return audio_.recordingDrainSupported(); }
    bool        recordingCopySupported() const override  { return audio_.recordingCopySupported(); }
    RecorderInfo recorder() const override         { return recorderInfo(audio_); }

    bool   cdMode() const override         { return audio_.cdMode(); }
    int    cdPositionSec() const override  { return audio_.cdPositionSec(); }
    int    cdDurationSec() const override  { return audio_.cdDurationSec(); }
    int    cdCurrentTrack() const override { return audio_.cdCurrentTrack(); }
    CdInfo cdSource() const override       { return cdInfo(audio_); }
    const CdSheet&         cdSheet() const override { return engine_.cdSheet(); }
    const PlaylistManager& cdRows() const override  { return engine_.deck().ownRows(); }
    bool      cdPlays() const override     { return engine_.deck().discPlays(); }
    CdSession cdSession() const override   { return engine_.deck().session(); }
    bool      cdMissing(const std::string& path) const override { return engine_.deck().missing(path); }

    StationCover stationCover() override {
        if (engine_.cover_wanted) engine_.cover_wanted();
        return engine_.cover_now ? engine_.cover_now() : StationCover{};
    }
    int  sleepMinutes() const override     { return engine_.services().sleepMinutes(); }
    int  sleepRemaining() const override   { return engine_.services().sleepRemaining(); }
    bool playingEpisode() const override   { return engine_.services().playingEpisode(); }
    std::string episodeId() const override   { return engine_.services().episodeId(); }
    std::string episodePath() const override { return engine_.services().episodePath(); }
    PlaybackServices::EpisodeExtras episodeExtras() const override { return engine_.services().episodeExtras(); }

private:
    Engine&          engine_;
    AudioManager&    audio_;
    PlaylistManager& playlist_;
    std::uint64_t    seen_ = 0;        // the last notice this interface was given
};

static_assert(kEqBands == AudioManager::EQ_BANDS && kVizSamples == AudioManager::VIZ_BUF_SIZE,
              "PlayerPort.h names the audio manager's sizes");

inline CdInfo LocalPlayer::cdInfo(const AudioManager& a) {
    const CDSource& s = a.cdSource();
    CdInfo i;
    i.track_list = s.tracks();          i.drive_letter = s.driveLetter();
    i.drive_model = s.driveModel();     i.drive_offset = s.driveOffset();
    i.offset_known = s.driveOffsetKnown();
    i.full_leadout = s.fullLeadoutFrame(); i.data_frames = s.dataTrackFrames(); i.unread = s.unreadSectors();
    i.is_paused = s.paused();           i.media_removed = s.mediaRemoved();
    i.open_fail = s.lastOpenFail();
    return i;
}

inline RecorderInfo LocalPlayer::recorderInfo(AudioManager& a) {
    const StreamRecorder& r = a.streamRecorder();
    RecorderInfo i;
    i.on = r.recording();           i.elapsed = r.elapsedSec();   i.cut_index = r.cutIndex();
    i.ads = r.adsSkipped();         i.bytes = r.bytesWritten();   i.dropped = r.droppedFrames();
    i.finished = static_cast<int>(r.cuts().size());
    i.error = r.lastError();
    return i;
}
