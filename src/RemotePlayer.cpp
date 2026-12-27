// RemotePlayer.cpp - see RemotePlayer.h.

#include "RemotePlayer.h"

#include "Log.h"

#include <algorithm>
#include <cstring>

using std::chrono::milliseconds;
using std::chrono::steady_clock;

namespace {
// How long an answer is waited for. Opening a CD or reading a long playlist can
// take seconds, and the engine is not gone because it is busy.
constexpr int kAnswerMs = 30000;
// A frame is answered by the engine's own threads as soon as its lock is free.
constexpr int kFrameMs  = 5000;
constexpr int kSilentMs = 45000;      // no frame for this long although one was asked for: it does not answer any more
constexpr int kPieces   = 8;          // pieces of a list that are asked for at once
}

RemotePlayer::~RemotePlayer() {
    if (!gone_ && link_.conn) link_.send(enginewire::bye("detached"));
}

void RemotePlayer::lose(const std::string& why) {
    if (gone_) return;
    gone_ = true; why_ = why;
    // What plays, plays no more for all this side knows; it is shown as stopped.
    s_.state = static_cast<int>(PlaybackState::Stopped);
    Log::write("engine", "the engine is gone: " + why);
}

// The connection is no more. An engine that ends in order has said why: that
// sentence may still lie unread on this side of the pipe.
void RemotePlayer::ended() {
    link_.ended = false;
    for (int i = 0; i < 20 && !gone_ && !link_.ended; ++i) {
        const std::string t = link_.next(25);
        if (!t.empty()) takeIn(t);
    }
    lose("the engine has ended");
}

void RemotePlayer::takeIn(const std::string& text) {
    const std::string kind = enginewire::kindOf(text);
    std::string why;
    if (kind == "frame") {
        playerwire::Frame f;
        if (!playerwire::decodeFrame(text, s_, f, why)) { lose("the engine sent something that is not understood (" + why + ")"); return; }
        s_at_ = steady_clock::now(); ++frames_;
        if (f.id == frame_id_) frame_id_ = 0;
        for (auto& n : f.notices) notices_.push_back(std::move(n));
        if (f.has_samples) samples_ = std::move(f.samples);
        PlaylistManager::CopyFacts c;
        c.current = static_cast<std::size_t>(s_.row); c.shuffle = s_.shuffle; c.repeat = static_cast<RepeatMode>(s_.repeat); c.sort = s_.sort; c.content_rev = s_.content_rev;
        copy_.copyFacts(c);
        c.current = static_cast<std::size_t>(s_.cd_row); c.sort = 0;
        cd_copy_.copyFacts(c);
    } else if (kind == "answer") {
        playerwire::Answer a;
        if (!playerwire::decodeAnswer(text, a, why)) { lose("the engine sent something that is not understood (" + why + ")"); return; }
        if (a.id == wait_id_) { answer_ = std::move(a); got_answer_ = true; }
    } else if (kind == "reply") {
        engineproto::Reply r;
        if (!enginewire::decodeReply(text, r, why)) { lose("the engine sent something that is not understood (" + why + ")"); return; }
        if (r.id == wait_id_) { reply_ = std::move(r); got_reply_ = true; }
    } else if (kind == "list") {
        enginewire::List l;
        if (!enginewire::decodeList(text, l, why)) { lose("the engine sent something that is not understood (" + why + ")"); return; }
        lists_.push_back(std::move(l));
    } else if (kind == "cd") {
        CdSheet x; std::uint64_t id = 0;
        if (!playerwire::decodeSheet(text, x, id, why)) { lose("the engine sent something that is not understood (" + why + ")"); return; }
        if (id == sheet_id_) sheet_id_ = 0;
        sheet_ = std::move(x);
        cd_copy_.copyRows(0, sheet_.rows);
    } else if (kind == "bye") {
        std::string said; enginewire::decodeBye(text, said, why);
        lose(said.empty() ? "the engine has ended" : said);
    }
    // Anything else is of a later engine and not for this interface.
}

bool RemotePlayer::waitFor(const std::function<bool()>& done, int ms) {
    const auto until = steady_clock::now() + milliseconds(ms);
    while (!done()) {
        if (gone_) return false;
        const auto left = std::chrono::duration_cast<milliseconds>(until - steady_clock::now()).count();
        if (left <= 0) return false;
        const std::string t = link_.next(static_cast<int>(std::min<long long>(left, 200)));
        if (!t.empty()) takeIn(t);
        else if (link_.ended) { ended(); return false; }
    }
    return true;
}

void RemotePlayer::askFrame() {
    const auto now = steady_clock::now();
    frame_id_ = ++link_.next_id; asked_at_ = now;
    const bool viz   = now - samples_wanted_ < milliseconds(1000) && s_.state != static_cast<int>(PlaybackState::Stopped);
    const bool cover = now - cover_wanted_ < milliseconds(1000);
    if (!link_.send(playerwire::askFrame(frame_id_, viz, cover))) ended();
}

void RemotePlayer::freshFrame() {
    // One that is already on its way may be older than what was just changed.
    if (frame_id_ != 0) waitFor([&] { return frame_id_ == 0; }, kFrameMs);
    if (gone_) return;
    askFrame();
    waitFor([&] { return frame_id_ == 0; }, kFrameMs);
    syncRows();
}

void RemotePlayer::pump() {
    if (gone_) return;
    for (std::string t = link_.next(0); !t.empty() && !gone_; t = link_.next(0)) takeIn(t);
    if (link_.ended) { ended(); return; }
    if (frame_id_ != 0) {
        if (steady_clock::now() - asked_at_ > milliseconds(kSilentMs)) lose("the engine does not answer any more");
        return;
    }
    syncRows();
    if (!gone_) askFrame();
}

bool RemotePlayer::ready(std::string& why) {
    freshFrame();
    if (frames_ == 0 && !gone_) lose("the engine did not answer");
    why = why_;
    return !gone_ && copied_;
}

// ── The copy of the playlist ─────────────────────────────────────────────────

bool RemotePlayer::fetch(const char* what, std::uint64_t rev, std::size_t from, std::size_t total, std::vector<PlaylistEntry>& out) {
    out.clear(); lists_.clear();
    std::size_t next = from, asked = 0;
    std::uint64_t first_id = link_.next_id + 1;
    while (out.size() < total - from) {
        while (next < total && asked < static_cast<std::size_t>(kPieces)) {
            if (!link_.send(enginewire::encodeRequest(what, ++link_.next_id, {}, static_cast<int>(next)))) { ended(); return false; }
            next += enginewire::kMaxRowsPerList; ++asked;
        }
        if (!waitFor([&] { return !lists_.empty(); }, kAnswerMs)) return false;
        enginewire::List l = std::move(lists_.front()); lists_.erase(lists_.begin());
        if (l.id < first_id) continue;                                      // of an earlier, given up fetch
        --asked;
        // The list changed under way: these pieces are not of one list.
        if (l.rev != rev || static_cast<std::size_t>(l.total) != total || static_cast<std::size_t>(l.from) != from + out.size() || l.rows.empty()) {
            waitFor([&] { return lists_.size() >= asked; }, kAnswerMs);      // the rest of what was asked
            return false;
        }
        for (auto& r : l.rows) { PlaylistEntry e; e.path = std::move(r.path); e.display_title = std::move(r.title); e.duration_sec = r.duration; out.push_back(std::move(e)); }
        rows_fetched_ += l.rows.size();
    }
    return true;
}

// The disc is one message, so it is whole or it is not there. When it changed again
// under way, the state that comes next says so.
void RemotePlayer::syncSheet() {
    for (int tries = 0; tries < 4 && !gone_ && s_.cd_rev != sheet_.rev; ++tries) {
        const std::uint64_t want = s_.cd_rev;
        sheet_id_ = ++link_.next_id;
        if (!link_.send(playerwire::askPlain("cd_sheet", sheet_id_))) { ended(); return; }
        if (!waitFor([&] { return sheet_id_ == 0; }, kAnswerMs)) return;
        if (sheet_.rev >= want) return;
    }
}

bool RemotePlayer::cdMissing(const std::string& path) const {
    std::string id; int n = 0;
    auto in = [&](const std::vector<std::string>& v) { return std::find(v.begin(), v.end(), id) != v.end(); };
    return cdid::parse(path, id, n) && !in(s_.cd_present) && (s_.cd_looked || in(s_.cd_gone));
}

void RemotePlayer::syncRows() {
    syncSheet();
    // The list may change while its pieces are fetched; then the state is asked
    // for again and the fetch begins again. A list that changes all the time (a
    // folder being read) is taken up at the next pass.
    for (int tries = 0; tries < 4 && !gone_; ++tries) {
        const bool rows  = !copied_ || copy_rows_rev_ != s_.rows_rev;
        const bool queue = !copied_ || copy_queue_rev_ != s_.queue_rev;
        if (!rows && !queue) return;
        bool good = true; std::vector<PlaylistEntry> got;
        if (rows) {
            // Rows were only added at the end since this copy was made: only those.
            const bool tail = copied_ && copy_rows_rev_ >= s_.rows_base && copy_.size() <= s_.rows;
            const std::size_t from = tail ? copy_.size() : 0;
            const std::uint64_t rev = s_.rows_rev;
            good = fetch("rows", rev, from, static_cast<std::size_t>(s_.rows), got);
            if (good) { copy_.copyRows(from, std::move(got)); copy_rows_rev_ = rev; }
        }
        if (good && queue) {
            const std::uint64_t rev = s_.queue_rev;
            good = fetch("queue_list", rev, 0, static_cast<std::size_t>(s_.queue), got);
            if (good) { copy_.copyQueue(std::move(got)); copy_queue_rev_ = rev; }
        }
        if (good) { copied_ = true; return; }
        if (gone_) return;
        if (frame_id_ == 0) askFrame();
        waitFor([&] { return frame_id_ == 0; }, kFrameMs);
    }
}

// ── Commands and requests ────────────────────────────────────────────────────

engineproto::Reply RemotePlayer::execute(const engineproto::Command& c) {
    engineproto::Reply r; r.started = false;
    auto refuse = [&](engineproto::Result how, const std::string& why) { r.result = how; r.message = why; return r; };
    std::string why;
    if (gone_) return refuse(engineproto::Result::Refused, why_);
    if (!engineproto::validate(c, why)) return refuse(engineproto::Result::BadArgument, why);
    engineproto::Command k = c; k.id = ++link_.next_id;
    wait_id_ = k.id; got_reply_ = false;
    if (!link_.send(enginewire::encode(k))) { ended(); return refuse(engineproto::Result::Refused, why_); }
    if (!waitFor([&] { return got_reply_; }, kAnswerMs)) return refuse(engineproto::Result::Refused, gone_ ? why_ : "the engine did not answer");
    r = reply_;
    freshFrame();
    return r;
}

playerwire::Answer RemotePlayer::roundTrip(std::uint64_t id, const std::string& text, bool then_frame) {
    playerwire::Answer none; none.message = "the engine did not answer";
    if (gone_) { none.message = why_; return none; }
    wait_id_ = id; got_answer_ = false;
    if (!link_.send(text)) { ended(); none.message = why_; return none; }
    if (!waitFor([&] { return got_answer_; }, kAnswerMs)) return none;
    playerwire::Answer a = std::move(answer_);
    if (then_frame) freshFrame();
    return a;
}

playerwire::Answer RemotePlayer::ask(const char* op, const std::string& path, const std::string& artist, const std::string& title,
                                     int duration, long long index, const std::vector<std::size_t>* rows) {
    const std::uint64_t id = ++link_.next_id;
    playerwire::json j = playerwire::base("edit", id);
    j["op"] = op;
    if (!path.empty())   j["path"] = path;
    if (!artist.empty()) j["artist"] = artist;
    if (!title.empty())  j["title"] = title;
    if (duration > 0)    j["duration"] = duration;
    if (index >= 0)      j["index"] = index;
    if (rows)            j["rows"] = *rows;
    return roundTrip(id, playerwire::dump(j));
}

engineproto::Reply RemotePlayer::beginRecording(const RecOptions& o, const std::string& station, const std::string& dir) {
    const std::uint64_t id = ++link_.next_id;
    const playerwire::Answer a = roundTrip(id, playerwire::askRecord(id, o, station, dir));
    engineproto::Reply r; r.result = a.ok ? engineproto::Result::Ok : engineproto::Result::Refused; r.message = a.message; r.started = a.ok;
    return r;
}

void RemotePlayer::setDiscTitles(std::map<int, nowplaying::DiscTrack> t, bool assumed) {
    const std::uint64_t id = ++link_.next_id;
    roundTrip(id, playerwire::askDiscTitles(id, t, assumed), false);
}

std::vector<std::string> RemotePlayer::devices() { const std::uint64_t id = ++link_.next_id; return roundTrip(id, playerwire::askPlain("devices", id), false).names; }
void RemotePlayer::settleSettings()  { const std::uint64_t id = ++link_.next_id; roundTrip(id, playerwire::askPlain("settings_write", id)); }
void RemotePlayer::settingsWritten() { const std::uint64_t id = ++link_.next_id; roundTrip(id, playerwire::askPlain("settings_changed", id)); }

bool RemotePlayer::shutdownEngine() {
    if (gone_) return false;
    const std::uint64_t id = ++link_.next_id;
    wait_id_ = id; got_reply_ = false;
    if (!link_.send(enginewire::encodeRequest("shutdown", id))) return false;
    asked_to_end_ = waitFor([&] { return got_reply_; }, kAnswerMs) && reply_.result == engineproto::Result::Ok;
    return asked_to_end_;
}

// ── Readers that are more than a field ───────────────────────────────────────

// Between two frames the clock goes on: at normal speed the place is the last
// one plus the time since, so that a line of lyrics does not wait for a frame.
double RemotePlayer::positionSec() const {
    if (s_.state != static_cast<int>(PlaybackState::Playing) || s_.stream || gone_) return s_.position;
    const double since = std::chrono::duration<double>(steady_clock::now() - s_at_).count();
    const double p = s_.position + std::clamp(since, 0.0, 0.5) * static_cast<double>(s_.speed);
    return s_.duration > 0.0 ? std::min(p, std::max(s_.position, s_.duration)) : p;
}

int RemotePlayer::copySamples(float* dst, int n) {
    samples_wanted_ = steady_clock::now();               // the next frames bring them
    if (samples_.empty() || n <= 0 || s_.state != static_cast<int>(PlaybackState::Playing)) return 0;
    // The newest ones, as the audio manager gives them; silence in front when there are fewer.
    const int have = std::min(n, static_cast<int>(samples_.size()));
    std::fill(dst, dst + (n - have), 0.0f);
    std::copy(samples_.end() - have, samples_.end(), dst + (n - have));
    return n;
}

StationCover RemotePlayer::stationCover() {
    cover_wanted_ = steady_clock::now();
    if (cover_.version == s_.cover_version) return cover_;
    StationCover c; c.key = s_.cover_key; c.resolved = s_.cover_done; c.version = s_.cover_version;
    if (s_.cover_size > 0 && s_.cover_size <= playerwire::kMaxCover) {
        auto bytes = std::make_shared<std::vector<std::uint8_t>>();
        while (bytes->size() < s_.cover_size) {
            const std::uint64_t id = ++link_.next_id;
            const playerwire::Answer a = roundTrip(id, playerwire::askCover(id, bytes->size()), false);
            if (!a.ok || a.version != c.version || a.bytes.empty()) return cover_;      // it changed under way: the next pass sees the new one
            bytes->insert(bytes->end(), a.bytes.begin(), a.bytes.end());
        }
        c.bytes = std::move(bytes);
    }
    cover_ = std::move(c);
    return cover_;
}
