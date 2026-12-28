#include "AppIdentity.h"   // the names of this (experimental) build
#include "IHeartRadio.h"
#include "core/IHttp.h"
#include "StationCache.h"
#include "json.hpp"

#include "PortUtil.h"     // tempDir (the GetTempPathA baseline on Windows) - no WinINet since slice 4
#include "StringUtils.h"  // localtimeSafe

#include <ctime>
#include <cstdlib>
#include <cstring>

using json = nlohmann::json;

// ── Construction ─────────────────────────────────────────────────────────────
IHeartRadio::IHeartRadio(core::IHttp& http) : http_(&http) {}
IHeartRadio::~IHeartRadio() = default;   // session_ closes itself

// ── Paths ────────────────────────────────────────────────────────────────────
std::string IHeartRadio::tempDir() {
    std::string d = port::tempDir();          // Windows: the GetTempPathA baseline
    return d.empty() ? std::string("./") : d;
}

std::string IHeartRadio::sidecarPath() {
    return tempDir() + REMOCT_STATION_LIST;
}

// ── URL parsing ──────────────────────────────────────────────────────────────
bool IHeartRadio::extractZc(const std::string& url, std::string& zc, long& num) {
    auto p = url.find("/zc");
    if (p == std::string::npos) return false;
    p += 1;                                   // point at 'z'
    size_t e = p;
    while (e < url.size() && url[e] != '/') ++e;
    zc = url.substr(p, e - p);                // "zc4366"
    std::string digits;
    for (char c : zc) if (c >= '0' && c <= '9') digits += c;
    if (digits.empty()) return false;
    num = std::strtol(digits.c_str(), nullptr, 10);
    return true;
}

bool IHeartRadio::isIHeartUrl(const std::string& url) {
    if (url.find("revma.ihrhls.com") == std::string::npos) return false;
    std::string zc; long n = 0;
    return extractZc(url, zc, n);
}

// ── HTTP (via the core::IHttp seam, slice 4) ─────────────────────────────────
bool IHeartRadio::ensureSession() {
    if (session_) return true;
    core::HttpSessionConfig cfg;
    cfg.user_agent = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) RE-MOCT/1.0";
    cfg.timeout_ms = 5000;   // shorter than a stream connect: this polls on the audio
                             // producer thread, so a hung iHeart connection mustn't
                             // stall playback for long - skip and retry next cycle.
    session_ = http_->openSession(cfg);   // slice c: injected host services (was core::http())
    if (!session_) { logmsg("iheart: openSession failed"); return false; }
    return true;
}

bool IHeartRadio::httpGet(const std::string& url, std::string& body, long& status) {
    body.clear(); status = 0;
    if (!ensureSession()) return false;
    core::HttpRequest req;
    req.url             = url;
    req.headers         = {{"Accept", "application/json"}};
    req.pragma_no_cache = true;                 // baseline INTERNET_FLAG_PRAGMA_NOCACHE
    req.max_body        = 4u * 1024u * 1024u;   // baseline 4 MB cap-and-keep
    // Deliberately NO cancel token: this poll's boundedness is the session's short
    // timeout, exactly as baseline. (Wiring stop_ in would be a behavior change -
    // parked as a separate decision.)
    core::HttpResponse res = session_->fetch(req);
    status = res.status;
    if (!res.ok) { logmsg("iheart: GET open failed " + url); return false; }
    body = std::move(res.body);   // partial body on a mid-read error is KEPT, as baseline
    return true;
}

// ── Sidecar identity cache ───────────────────────────────────────────────────
// The file is shared with SniffIHeartRadio; StationCache.h holds the rules.
static std::string historyUrl(long id) {
    return "https://api.iheart.com/api/v3/live-meta/stream/" + std::to_string(id) + "/trackHistory";
}

// A string field, or "" when it is absent or some other type. json::value()
// throws on a type mismatch, and this file is editable by hand.
static std::string strField(const json& e, const char* key) {
    const auto it = e.find(key);
    return it != e.end() && it->is_string() ? it->get<std::string>() : std::string();
}

// A whole number, or 0 when e is no object or the field is absent, some other type or out of any sane range.
// 0 is what every caller already treats as "not given".
static long long numField(const json& e, const char* key) {
    const auto it = e.find(key);
    if (it == e.end() || !it->is_number()) return 0;
    const double v = it->get<double>();
    return v > -1e15 && v < 1e15 ? (long long)v : 0;
}

bool IHeartRadio::readSidecar(const std::string& zc) {
    json root;
    if (station_cache::loadShared(sidecarPath(), root) != station_cache::Read::Ok) return false;
    const auto it = root.find(zc);
    if (it == root.end() || !it->is_object()) return false;
    const auto id = it->find("station_id");
    if (id == it->end() || !id->is_number_integer() || id->get<long>() <= 0) return false;
    station_id_   = id->get<long>();
    station_name_ = strField(*it, "station_name");
    // Built from the id, never taken from the file: entries written by an old
    // SniffIHeartRadio point at currentTrackMeta, which this parser cannot read.
    meta_url_     = historyUrl(station_id_);
    logmsg("iheart: sidecar hit " + zc + " id=" + std::to_string(station_id_) +
           " name=\"" + station_name_ + "\"");
    return true;
}

void IHeartRadio::writeSidecar() {
    std::string when;
    {
        std::time_t t = std::time(nullptr); std::tm tmv{};
        localtimeSafe(t, tmv);
        char b[32]; std::strftime(b, sizeof(b), "%Y-%m-%dT%H:%M:%S", &tmv);
        when = b;
    }
    const auto result = station_cache::update(sidecarPath(), [&](json& root) {
        // Start from the existing entry, so a field another program added stays.
        json entry = root.contains(zc_) && root[zc_].is_object() ? root[zc_] : json::object();
        entry["station_id"]  = station_id_;
        entry["meta_url"]    = meta_url_;
        entry["resolved_at"] = when;
        // Protect a user-supplied name: never overwrite name/name_source when the
        // existing entry was tagged "user". Otherwise store the iHeart-resolved name.
        const bool user = strField(entry, "name_source") == "user" &&
                          !strField(entry, "station_name").empty();
        if (!user && !station_name_.empty()) {
            entry["station_name"] = station_name_;
            entry["name_source"]  = "iheart";
        }
        root[zc_] = std::move(entry);
    });
    // Busy means another program holds the file. Nothing was written, so try again
    // on a later poll rather than wait here on the producer thread.
    sidecar_pending_ = result == station_cache::Write::Busy;
    switch (result) {
        case station_cache::Write::Ok:     logmsg("iheart: sidecar written " + zc_); break;
        case station_cache::Write::Busy:   logmsg("iheart: sidecar busy, will retry " + zc_); break;
        case station_cache::Write::Failed: logmsg("iheart: sidecar WRITE FAILED " + sidecarPath()); break;
    }
}

// ── Self-resolve (sidecar miss): confirm id + name via liveStations ──────────
bool IHeartRadio::selfResolve(const std::string& url) {
    long num = 0;
    if (!extractZc(url, zc_, num)) { logmsg("iheart: no zc#### in url"); return false; }
    station_id_ = num;                                 // zc number IS the station id
    std::string id = std::to_string(station_id_);

    // liveStations confirms the id is real and hands us the station name.
    std::string body; long st = 0;
    std::string ls = "https://api.iheart.com/api/v2/content/liveStations/" + id;
    if (httpGet(ls, body, st) && st == 200) {
        try {
            json j = json::parse(body);
            if (j.contains("hits") && j["hits"].is_array() && !j["hits"].empty()) {
                const json& h0 = j["hits"][0];
                station_name_ = h0.value("name", std::string());
            }
        } catch (...) { /* name is optional; keep going */ }
    } else {
        logmsg("iheart: liveStations HTTP " + std::to_string(st) + " (continuing; id from zc)");
    }

    // trackHistory is the verified now-playing source (currentTrackMeta 410s here).
    meta_url_ = historyUrl(station_id_);
    resolved_ = true;
    logmsg("iheart: self-resolved " + zc_ + " id=" + id + " name=\"" + station_name_ + "\"");
    writeSidecar();
    return true;
}

// ── Public: resolve ──────────────────────────────────────────────────────────
bool IHeartRadio::resolve(const std::string& url) {
    // Already resolved THIS url? Reuse it. (Idempotent + cheap to call every poll.)
    if (resolved_ && url == resolved_url_) {
        if (sidecar_pending_) writeSidecar();   // the cache was busy when we resolved
        return true;
    }
    if (begin(url)) return true;                       // sidecar first, else self-resolve
    if (zc_.empty()) return false;
    const bool ok = selfResolve(url);
    if (ok) resolved_url_ = url;
    return ok;
}

// What is known without asking anybody: the number, and the name when the sidecar has it.
bool IHeartRadio::begin(const std::string& url) {
    if (resolved_ && url == resolved_url_) return true;
    // Different url (station switch) or first call: re-resolve from scratch so we
    // never keep serving the previous station's meta_url/name.
    resolved_ = false;
    sidecar_pending_ = false;
    station_id_ = 0; meta_url_.clear(); station_name_.clear(); zc_.clear();
    accepted_max_start_ = 0;   // new station -> forget the previous schedule's max
    std::string zc; long num = 0;
    if (!extractZc(url, zc, num)) { logmsg("iheart: resolve - not an iHeart url"); return false; }
    zc_ = zc;
    if (readSidecar(zc)) { resolved_ = true; resolved_url_ = url; }
    else station_id_ = num;                            // zc number IS the station id
    return resolved_;
}

// ── Public: poll now-playing (timestamp-gated) ───────────────────────────────
std::string IHeartRadio::pollNowPlaying(long* endedSecsAgo, PollDiag* diag) {
    if (endedSecsAgo) *endedSecsAgo = -1;
    if (diag) { *diag = {}; diag->acceptedMaxStart = accepted_max_start_; }  // ceiling at ENTRY
    if (!resolved_ || meta_url_.empty()) { if (diag) diag->heldBy = "unresolved"; return {}; }
    std::string body; long st = 0;
    if (!httpGet(meta_url_, body, st) || st != 200) {
        logmsg("iheart: trackHistory HTTP " + std::to_string(st));
        if (diag) diag->heldBy = "poll-fail";
        return {};
    }
    json j;
    try { j = json::parse(body); } catch (...) { if (diag) diag->heldBy = "parse"; return {}; }
    if (!j.contains("data") || !j["data"].is_array() || j["data"].empty()) {
        if (diag) { diag->heldBy = "no-data"; diag->entryCount = 0; }
        return {};
    }

    const json& data = j["data"];
    if (diag) diag->entryCount = (int)data.size();
    long now = (long)std::time(nullptr);
    const long FUTURE_GRACE = 60;   // tolerate small clock skew; reject genuinely-future scheduled entries

    // Pick the genuinely newest entry by startTime that has actually aired.
    // data[] is *nominally* newest-first, but a jumbled Pnp feed (e.g. Z100) can
    // resurface an old entry at [0] above newer ones - so scan, don't trust [0].
    int  best = -1;
    long bestStart = 0;
    for (int i = 0; i < (int)data.size(); ++i) {
        const long long s = numField(data[i], "startTime");
        if (diag && s > now + FUTURE_GRACE) ++diag->futureSkipped;  // count only genuinely-future (s>0 implied)
        if (s <= 0 || s > now + FUTURE_GRACE) continue;          // skip undated / not-yet-aired
        if (best < 0 || s > bestStart) { best = i; bestStart = (long)s; }
    }
    if (best < 0) { if (diag) diag->heldBy = "none-aired"; return {}; }  // nothing has aired yet
    if (diag) { diag->chosenIdx = best; diag->newestAiredStart = bestStart; }  // accept path (best final)

    if (best != 0)
        logmsg("iheart: data[0] out-of-order (start=" + std::to_string(numField(data[0], "startTime"))
             + ") -> using newest idx=" + std::to_string(best) + " start=" + std::to_string(bestStart));

    // Monotonic guard: if even the newest available entry is older than the highest
    // startTime we've already served, the feed has regressed (resurfacing / freeze) -
    // hold rather than rewind to a stale song. Only ever SUPPRESSES a known-bad entry;
    // never invents one. Provable no-op on a clean (monotonic) station like Breeze.
    if (bestStart < accepted_max_start_) {
        logmsg("iheart: trackHistory regressed (newest start=" + std::to_string(bestStart)
             + " < accepted=" + std::to_string(accepted_max_start_) + ") -> hold");
        if (diag) diag->heldBy = "monotonic";   // (acceptedMaxStart, newestAiredStart) = ceiling vs offered
        return {};
    }
    accepted_max_start_ = bestStart;

    const json& t0 = data[best];   // the genuine newest aired track
    long startTime = bestStart;
    long long endTime   = numField(t0, "endTime");
    const long long dur = numField(t0, "trackDuration");
    if (endTime == 0 && startTime > 0 && dur > 0) endTime = startTime + dur;

    long ended = (endTime > 0) ? (long)(now - endTime) : -1;   // <=0 playing, >0 ended N ago, -1 unknown
    if (endedSecsAgo) *endedSecsAgo = ended;

    std::string artist = strField(t0, "artist");
    std::string title  = strField(t0, "title");
    if (artist.empty() && title.empty()) { if (diag) diag->heldBy = "empty-meta"; return {}; }
    std::string combined = artist.empty() ? title
                         : (title.empty() ? artist : artist + " - " + title);

    // Caller wants the staleness (the reconciliation state machine) -> return the
    // raw song and let it decide freshness. Legacy/probe path (no out-param) keeps
    // the strict 30s gate so -M still reports "(empty)" during a break.
    if (!endedSecsAgo) {
        const long GRACE = 30;
        if (endTime > 0 && ended > GRACE) {
            logmsg("iheart: data[" + std::to_string(best) + "] stale (ended " + std::to_string(ended) + "s ago) -> live stream");
            return {};
        }
    }
    return combined;
}

// ── currentTrackMeta - the iHeart web player's own now-playing source ─────────
// GET us.api.iheart.com/api/v3/live-meta/stream/<id>/currentTrackMeta?defaultMetadata=true
// Returns the CURRENT track (structured: artist/title/album/art + start/end epoch
// in MILLISECONDS). Normalised to epoch seconds; endedSecsAgo lets the caller gate
// freshness exactly like trackHistory. Unauthenticated + station-id-keyed, so it
// generalises across stations. Probe-only for now (caller polls it only while the
// deep-analysis log is enabled), to confirm whether it survives a trackHistory freeze.
bool IHeartRadio::pollCurrentTrackMeta(CurrentTrack* out) {
    if (out) *out = CurrentTrack{};
    if (!resolved_ || station_id_ == 0) return false;

    std::string id  = std::to_string(station_id_);
    std::string url = "https://us.api.iheart.com/api/v3/live-meta/stream/" + id +
                      "/currentTrackMeta?defaultMetadata=true";
    std::string body; long st = 0;
    bool got = httpGet(url, body, st);
    if (out) out->httpStatus = st;
    if (!got || st != 200) {
        logmsg("iheart: currentTrackMeta HTTP " + std::to_string(st));
        return false;
    }

    json j;
    try { j = json::parse(body); } catch (...) { return false; }

    // epoch may be ms (currentTrackMeta) or s - normalise to seconds.
    auto toSec = [](long long v) -> long long {
        return (v > 100000000000LL) ? (v / 1000) : v;
    };

    CurrentTrack c;
    c.httpStatus   = st;
    c.artist       = strField(j, "artist");
    c.title        = strField(j, "title");
    c.album        = strField(j, "album");
    c.trackId      = numField(j, "trackId");
    c.startSec     = toSec(numField(j, "startTime"));
    c.endSec       = toSec(numField(j, "endTime"));
    c.durationSec  = (long)numField(j, "trackDuration");
    c.imagePath    = strField(j, "imagePath");
    c.dataSource   = strField(j, "dataSource");
    if (c.endSec == 0 && c.startSec > 0 && c.durationSec > 0)
        c.endSec = c.startSec + c.durationSec;

    long long now  = (long long)std::time(nullptr);
    c.endedSecsAgo = (c.endSec > 0) ? (now - c.endSec) : -1;
    c.ok           = !(c.artist.empty() && c.title.empty());

    if (out) *out = c;
    return c.ok;
}


