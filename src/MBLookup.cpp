#include "MBLookup.h"
#include "StringUtils.h"
#include "core/IHttp.h"
#include "Log.h"


#include "json.hpp"

#include <sstream>
#include <iomanip>
#include <cstring>
#include <cstdint>
#include <algorithm>

// ─── Static members ───────────────────────────────────────────────────────────
std::chrono::steady_clock::time_point MBLookup::last_request_ =
    std::chrono::steady_clock::now() - std::chrono::seconds(10);
std::mutex MBLookup::rate_mutex_;

// ─── SHA-1 implementation (RFC 3174) ─────────────────────────────────────────
static uint32_t rol32(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }

void MBLookup::sha1(const uint8_t* data, size_t len, uint8_t out[20]) {
    uint32_t h[5] = {0x67452301,0xEFCDAB89,0x98BADCFE,0x10325476,0xC3D2E1F0};
    uint64_t bit_len = (uint64_t)len * 8;

    // Pad message
    std::vector<uint8_t> msg(data, data + len);
    msg.push_back(0x80);
    while (msg.size() % 64 != 56) msg.push_back(0);
    for (int i = 7; i >= 0; --i) msg.push_back((uint8_t)(bit_len >> (i * 8)));

    // Process blocks
    for (size_t i = 0; i < msg.size(); i += 64) {
        uint32_t w[80];
        for (int j = 0; j < 16; ++j)
            w[j] = ((uint32_t)msg[i+j*4]<<24)|((uint32_t)msg[i+j*4+1]<<16)|
                   ((uint32_t)msg[i+j*4+2]<<8)|(uint32_t)msg[i+j*4+3];
        for (int j = 16; j < 80; ++j)
            w[j] = rol32(w[j-3]^w[j-8]^w[j-14]^w[j-16], 1);
        uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4];
        for (int j = 0; j < 80; ++j) {
            uint32_t f, k;
            if      (j < 20) { f=(b&c)|(~b&d); k=0x5A827999; }
            else if (j < 40) { f=b^c^d;        k=0x6ED9EBA1; }
            else if (j < 60) { f=(b&c)|(b&d)|(c&d); k=0x8F1BBCDC; }
            else              { f=b^c^d;        k=0xCA62C1D6; }
            uint32_t t=rol32(a,5)+f+e+k+w[j]; e=d; d=c; c=rol32(b,30); b=a; a=t;
        }
        h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e;
    }
    for (int i = 0; i < 5; ++i) {
        out[i*4+0]=(h[i]>>24)&0xFF; out[i*4+1]=(h[i]>>16)&0xFF;
        out[i*4+2]=(h[i]>>8)&0xFF;  out[i*4+3]=h[i]&0xFF;
    }
}

// ─── MusicBrainz custom Base64 ────────────────────────────────────────────────
// Standard Base64 with + → . and / → _ and = → -
std::string MBLookup::mb_base64(const uint8_t* data, size_t len) {
    static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < len; i += 3) {
        uint32_t b = (uint32_t)data[i] << 16;
        if (i+1 < len) b |= (uint32_t)data[i+1] << 8;
        if (i+2 < len) b |= data[i+2];
        out += tbl[(b>>18)&0x3F];
        out += tbl[(b>>12)&0x3F];
        out += (i+1<len) ? tbl[(b>>6)&0x3F] : '=';
        out += (i+2<len) ? tbl[b&0x3F]      : '=';
    }
    // MB substitutions
    for (char& c : out) {
        if (c == '+') c = '.';
        else if (c == '/') c = '_';
        else if (c == '=') c = '-';
    }
    return out;
}

// ─── DiscID computation ───────────────────────────────────────────────────────
// MusicBrainz DiscID algorithm:
// 1. Build string: first_track + last_track + lead_out + 99 track offsets (hex, 8-char each)
// 2. SHA-1 the string
// 3. Custom Base64 the 20-byte digest → 28-char DiscID
std::string MBLookup::computeDiscId(int first_track, int last_track,
                                     const std::vector<uint32_t>& offsets) {
    // offsets[0..last_track-1] = track starts, offsets[last_track] = lead-out
    std::ostringstream ss;
    ss << std::hex << std::uppercase << std::setfill('0');
    ss << std::setw(2) << first_track;
    ss << std::setw(2) << last_track;
    // Lead-out is offsets[last_track]
    ss << std::setw(8) << (last_track < (int)offsets.size() ? offsets[last_track] : 0);
    // 99 track offsets (pad unused with 0)
    for (int i = 0; i < 99; ++i) {
        uint32_t off = (i < (int)offsets.size() - 1) ? offsets[i] : 0;
        ss << std::setw(8) << off;
    }
    std::string s = ss.str();
    uint8_t digest[20];
    sha1(reinterpret_cast<const uint8_t*>(s.data()), s.size(), digest);
    return mb_base64(digest, 20);
}

// ─── The requests, through core::http() ───────────────────────────────────────
bool MBLookup::nap(Job& job, int ms) {
    for (; ms > 0 && !job.stopped(); ms -= 50)
        std::this_thread::sleep_for(std::chrono::milliseconds(std::min(ms, 50)));
    return !job.stopped();
}

bool MBLookup::pace(Job& job) {
    using namespace std::chrono;
    for (;;) {
        if (job.stopped()) return false;
        int64_t wait;
        {
            std::lock_guard<std::mutex> lk(rate_mutex_);
            const auto now = steady_clock::now();
            wait = 1000 - duration_cast<milliseconds>(now - last_request_).count();
            if (wait <= 0) { last_request_ = now; return true; }
        }
        if (!nap(job, (int)wait)) return false;
    }
}

MBLookup::Answer MBLookup::get(Job& job, const char* what, const std::string& url, int attempts) {
    using namespace std::chrono;
    static constexpr const char* kName[] = { "answered", "unknown there", "busy", "no answer", "incomplete answer",
                                             "certificate refused", "request refused", "cancelled" };
    const auto begun = steady_clock::now();
    Answer a;
    for (a.tries = 1;; ++a.tries) {
        job.attempt.store(a.tries);
        if (!pace(job)) { a.fault = MBFault::Cancelled; return a; }
        core::HttpRequest req;
        req.url        = url;
        req.max_body   = 4u * 1024 * 1024;   // safety cap
        req.timeout_ms = kTimeoutMs;
        req.cancel     = &job.stop;
        const auto t0 = steady_clock::now();
        core::HttpResponse r = core::http().fetch(req);
        { std::lock_guard<std::mutex> lk(rate_mutex_); last_request_ = steady_clock::now(); }
        a.fault  = mbFault(r);
        a.status = r.status;
        a.body   = std::move(r.body);
        if (a.fault == MBFault::None && !nlohmann::json::accept(a.body)) a.fault = MBFault::Garbled;
        Log::writef("mb", "%s: attempt %d/%d: %s, HTTP %ld, %d bytes, %d ms", what, a.tries, attempts,
                    kName[(int)a.fault], a.status, (int)a.body.size(),
                    (int)duration_cast<milliseconds>(steady_clock::now() - t0).count());
        if (!mbTemporary(a.fault) || a.tries >= attempts) return a;
        // 1.5 s, then 3 s. MusicBrainz names no time; it asks for one request a second at most.
        const int wait = 1500 * a.tries;
        if (duration_cast<milliseconds>(steady_clock::now() - begun).count() + wait > kGiveUpMs) return a;
        if (!nap(job, wait)) { a.fault = MBFault::Cancelled; return a; }
    }
}

std::string MBLookup::faultText(const Answer& a, const std::string& missing) {
    const std::string tried = a.tries > 1 ? " (" + std::to_string(a.tries) + " attempts)" : "";
    switch (a.fault) {
    case MBFault::Missing:     return missing;
    case MBFault::Busy:        return "MusicBrainz is busy" + tried + ", try again shortly";
    case MBFault::Network:     return "No answer from MusicBrainz" + tried + ", try again shortly";
    case MBFault::Garbled:     return "Incomplete answer from MusicBrainz" + tried + ", try again shortly";
    case MBFault::Certificate: return "The certificate of MusicBrainz was not accepted";
    case MBFault::Refused:     return "MusicBrainz refused the request (HTTP " + std::to_string(a.status) + ")";
    default:                   return "";
    }
}

// ─── JSON parsing ─────────────────────────────────────────────────────────────
std::vector<MBRelease> MBLookup::parseDiscIdJson(const std::string& json_str,
                                                 std::size_t* truncated_out) {
    std::vector<MBRelease> out;
    if (truncated_out) *truncated_out = 0;
    try {
        auto j = nlohmann::json::parse(json_str);

        // EVERY release, not releases[0]. A disc ID names a piece of plastic and
        // several releases legitimately share one; which of them a user means is
        // a decision, not a lookup, and this parser used to make it silently.
        auto& releases = j.at("releases");
        if (releases.empty()) return out;
        if (releases.size() > kMaxDiscIdCandidates && truncated_out)
            *truncated_out = releases.size() - kMaxDiscIdCandidates;

        for (auto& rel : releases) {
        if (out.size() >= kMaxDiscIdCandidates) break;
        MBRelease result;

        result.mb_id          = rel.value("id", "");
        result.title          = rel.value("title", "");
        result.date           = rel.value("date", "");
        result.disambiguation = rel.value("disambiguation", "");

        // Artist credit
        if (rel.contains("artist-credit") && !rel["artist-credit"].empty())
            result.artist = rel["artist-credit"][0]["artist"].value("name", "");

        // Media → tracks. Parse ALL media (discs), tagging each track with its
        // 1-based disc number. The correct disc is selected at consumption time
        // via pickDiscForTrackCount() - see MBLookup.h. (Previously this read
        // only media[0], so every disc inherited disc 1's track titles.)
        if (rel.contains("media")) {
            int disc_no = 0;
            for (auto& media : rel["media"]) {
                ++disc_no;
                // The hidden track, if the release names one. MusicBrainz keeps
                // it in its OWN key beside "tracks", not inside it - a pregap
                // track is position 0 and is not part of the tracklist - so a
                // parser that only walks "tracks" drops it silently. Read here
                // and kept out of result.tracks: an extra element would make
                // pickDiscForTrackCount count a 13-track medium as 14.
                if (media.contains("pregap") && media["pregap"].is_object()) {
                    std::string pt = media["pregap"].value("title", "");
                    if (!pt.empty() && result.pregap_title.empty())
                        result.pregap_title = pt;
                }
                if (!media.contains("tracks")) continue;
                for (auto& t : media["tracks"]) {
                    MBTrack mt;
                    // "position" is the integer track index (1-based), always present.
                    // "number" is a display string that may be non-numeric (vinyl: "A1").
                    mt.number = t.value("position", 0);
                    mt.title  = t.value("title", "");
                    mt.disc   = disc_no;
                    // Artist from recording
                    if (t.contains("recording")) {
                        auto& rec = t["recording"];
                        if (rec.contains("artist-credit") && !rec["artist-credit"].empty())
                            mt.artist = rec["artist-credit"][0]["artist"].value("name", "");
                    }
                    result.tracks.push_back(std::move(mt));
                }
            }
        }
        out.push_back(std::move(result));
        }
    } catch (...) {}
    return out;
}

// ─── Disc ID ──────────────────────────────────────────────────────────────────
void MBLookup::discIdWorker(Job& job, const std::string& disc_id, const MBDiscIdCallback& cb) {
    const Answer a = get(job, ("disc " + disc_id).c_str(),
                         "https://musicbrainz.org/ws/2/discid/" + disc_id +
                         "?fmt=json&inc=recordings+artist-credits", kAttempts);
    const std::string missing = "This disc is not in MusicBrainz (Ctrl+F searches by name)";
    if (a.fault != MBFault::None) {
        job.deliver([&] { cb(false, {}, faultText(a, missing)); });
        return;
    }

    std::size_t dropped = 0;
    std::vector<MBRelease> releases = parseDiscIdJson(a.body, &dropped);
    if (releases.empty()) {
        // A disc that somebody has only sent in the track list of comes without releases.
        const auto j = nlohmann::json::parse(a.body, nullptr, false);
        const bool some = j.is_object() && j.contains("releases") && !j["releases"].empty();
        Log::writef("mb", "disc %s: no release in the answer%s", disc_id.c_str(), some ? " could be read" : "");
        job.deliver([&] { cb(false, {}, some ? "Could not read the MusicBrainz answer" : missing); });
        return;
    }
    Log::writef("mb", "disc %s: %d release(s)", disc_id.c_str(), (int)(releases.size() + dropped));

    // NO SILENT CAP. If the disc resolved to more releases than the list will
    // show, the list says so rather than looking complete.
    std::string note;
    if (dropped)
        note = "showing " + std::to_string(releases.size()) + " of "
             + std::to_string(releases.size() + dropped) + " matching releases";
    job.deliver([&] { cb(true, std::move(releases), note); });
}

// ─── One request at a time ────────────────────────────────────────────────────
void MBLookup::Job::deliver(const std::function<void()>& cb) {
    std::lock_guard<std::mutex> lk(m);
    if (cancelled) return;
    done.store(true);          // before the callback: who sees its result can ask again
    cb();
}

bool MBLookup::start(std::function<void(Job&)> work) {
    if (isActive()) return false;
    cancel();                  // the one before is answered: only its thread is put aside
    reap(false);
    job_    = std::make_shared<Job>();
    thread_ = std::thread([job = job_, work = std::move(work)] {
        work(*job);
        job->done.store(true);
        job->ended.store(true);
    });
    return true;
}

void MBLookup::cancel() {
    if (!job_) return;
    {
        std::lock_guard<std::mutex> lk(job_->m);   // a callback that is running is waited for
        job_->cancelled = true;
    }
    std::atomic_ref<int32_t>(job_->stop).store(1, std::memory_order_release);
    old_.emplace_back(std::move(job_), std::move(thread_));
    job_.reset();
}

void MBLookup::reap(bool wait) {
    for (std::size_t i = 0; i < old_.size();) {
        if (!wait && !old_[i].first->ended.load()) { ++i; continue; }
        if (old_[i].second.joinable()) old_[i].second.join();
        old_.erase(old_.begin() + (std::ptrdiff_t)i);
    }
}

// ─── Public API ──────────────────────────────────────────────────────────────
bool MBLookup::lookup(int first_track, int last_track,
                      const std::vector<uint32_t>& offsets, MBDiscIdCallback cb) {
    return start([id = computeDiscId(first_track, last_track, offsets), cb = std::move(cb)](Job& job) {
        discIdWorker(job, id, cb);
    });
}

std::string MBLookup::urlEncode(const std::string& s) {
    std::ostringstream out;
    out << std::hex << std::uppercase;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~')
            out << c;
        else
            out << '%' << std::setw(2) << std::setfill('0') << (int)c;
    }
    return out.str();
}

// ─── Parse MusicBrainz text-search JSON ──────────────────────────────────────
// Response: { "releases": [ { "id", "title", "date", "country",
//             "artist-credit": [...], "track-count", "label-info": [...] } ] }
std::vector<MBSearchResult> MBLookup::parseSearchJson(const std::string& json_str) {
    std::vector<MBSearchResult> results;
    try {
        auto j = nlohmann::json::parse(json_str);
        if (!j.contains("releases")) return results;
        for (auto& rel : j["releases"]) {
            MBSearchResult r;
            r.mbid        = rel.value("id", "");
            r.title       = rel.value("title", "");
            r.date        = rel.value("date", "");
            r.country     = rel.value("country", "");
            r.disambiguation = rel.value("disambiguation", "");
            r.track_count = rel.value("track-count", 0);
            if (rel.contains("artist-credit") && !rel["artist-credit"].empty())
                r.artist = rel["artist-credit"][0]["artist"].value("name", "");
            if (rel.contains("label-info") && !rel["label-info"].empty()) {
                auto& li = rel["label-info"][0];
                if (li.contains("label"))
                    r.label = li["label"].value("name", "");
            }
            if (!r.mbid.empty() && !r.title.empty())
                results.push_back(std::move(r));
            if (results.size() >= 12) break;  // cap at 12 for UI comfort
        }
    } catch (...) {}
    return results;
}

// ─── Parse Discogs search JSON (fallback) ────────────────────────────────────
// Search response: { "results": [ { "id", "title" (= "Artist - Album"),
//             "year", "country", "label": [...], "resource_url" } ] }
// NOTE: the search endpoint does NOT include a tracklist - only summary fields.
// Track titles come from the release-detail endpoint (see discogsReleaseWorker).
std::vector<MBSearchResult> MBLookup::parseDiscogsJson(const std::string& json_str) {
    std::vector<MBSearchResult> results;
    try {
        auto j = nlohmann::json::parse(json_str);
        if (!j.contains("results")) return results;
        for (auto& rel : j["results"]) {
            MBSearchResult r;
            r.from_discogs = true;
            // Discogs encodes "Artist - Title" in the title field
            std::string full = rel.value("title", "");
            auto dash = full.find(" - ");
            if (dash != std::string::npos) {
                r.artist = full.substr(0, dash);
                r.title  = full.substr(dash + 3);
            } else {
                r.title = full;
            }
            r.date    = rel.value("year", "");
            r.country = rel.value("country", "");
            // Discogs numeric ID - prefix so it's visually distinct from MBIDs
            r.mbid = "discogs:" + std::to_string(rel.value("id", 0));
            if (rel.contains("label") && rel["label"].is_array() && !rel["label"].empty())
                r.label = rel["label"][0].get<std::string>();
            if (!r.title.empty())
                results.push_back(std::move(r));
            if (results.size() >= 8) break;
        }
    } catch (...) {}
    return results;
}

// ─── Text search worker ───────────────────────────────────────────────────────
void MBLookup::searchWorker(Job& job, const std::string& artist, const std::string& album,
                             const MBSearchCallback& cb) {
    // Build MB search URL
    // Lucene query: artist:"<artist>" AND release:"<album>"
    std::string query = "artist:\"" + artist + "\" AND release:\"" + album + "\"";
    std::string url   = "https://musicbrainz.org/ws/2/release/?query="
                        + urlEncode(query)
                        + "&fmt=json&limit=12&inc=artist-credits+labels";

    std::vector<MBSearchResult> results;
    std::string source = "MusicBrainz";
    const Answer a = get(job, "search", url, kAttempts);
    if (a.fault == MBFault::Cancelled) return;
    if (a.fault == MBFault::None) results = parseSearchJson(a.body);

    // ── Discogs fallback if MB returned nothing ───────────────────────────────
    if (results.empty()) {
        std::string durl = "https://api.discogs.com/database/search?artist="
                         + urlEncode(artist)
                         + "&release_title=" + urlEncode(album)
                         + "&type=release&per_page=8";
        const Answer d = get(job, "search at Discogs", durl, 1);
        if (d.fault == MBFault::None) results = parseDiscogsJson(d.body);
        // "Discogs" alone says that MusicBrainz knows nothing. When it did not answer, that.
        source = mbTemporary(a.fault) ? faultText(a, "") : "Discogs";
    }

    if (results.empty()) {
        const std::string why = mbTemporary(a.fault) ? source : "No results found on MusicBrainz or Discogs";
        job.deliver([&] { cb(false, {}, why); });
    } else {
        job.deliver([&] { cb(true, std::move(results), source); });
    }
}

// ─── MBID direct-fetch worker ─────────────────────────────────────────────────
void MBLookup::mbidWorker(Job& job, const std::string& mbid, const MBCallback& cb) {
    const Answer a = get(job, ("release " + mbid).c_str(), "https://musicbrainz.org/ws/2/release/" + mbid
                         + "?fmt=json&inc=recordings+artist-credits", kAttempts);
    if (a.fault != MBFault::None) {
        job.deliver([&] { cb(false, {}, faultText(a, "This release is not in MusicBrainz any more")); });
        return;
    }
    const std::string& body = a.body;
    // Parse the single-release response directly (no wrapping needed)
    MBRelease release;
    try {
        auto j = nlohmann::json::parse(body);
        release.mb_id          = j.value("id", mbid);
        release.title          = j.value("title", "");
        release.date           = j.value("date", "");
        release.disambiguation = j.value("disambiguation", "");
        if (j.contains("artist-credit") && !j["artist-credit"].empty())
            release.artist = j["artist-credit"][0]["artist"].value("name", "");
        if (j.contains("media")) {
            int disc_no = 0;
            for (auto& media : j["media"]) {
                ++disc_no;
                // See the sibling site above: "pregap" is a key of its own,
                // never an entry in "tracks".
                if (media.contains("pregap") && media["pregap"].is_object()) {
                    std::string pt = media["pregap"].value("title", "");
                    if (!pt.empty() && release.pregap_title.empty())
                        release.pregap_title = pt;
                }
                if (!media.contains("tracks")) continue;
                for (auto& t : media["tracks"]) {
                    MBTrack mt;
                    // "position" is the integer track index (1-based), always present.
                    // "number" is a display string that may be non-numeric (vinyl: "A1").
                    mt.number = t.value("position", 0);
                    mt.title  = t.value("title", "");
                    mt.disc   = disc_no;
                    if (t.contains("recording")) {
                        auto& rec = t["recording"];
                        if (rec.contains("artist-credit") && !rec["artist-credit"].empty())
                            mt.artist = rec["artist-credit"][0]["artist"].value("name", "");
                    }
                    if (!mt.title.empty())
                        release.tracks.push_back(std::move(mt));
                }
            }
        }
    } catch (const std::exception& e) {
        job.deliver([&] { cb(false, {}, std::string("Parse error: ") + e.what()); });
        return;
    } catch (...) {
        job.deliver([&] { cb(false, {}, "Could not parse release data"); });
        return;
    }
    if (release.title.empty()) {
        job.deliver([&] { cb(false, {}, "Could not parse release data"); });
        return;
    }
    job.deliver([&] { cb(true, release, ""); });
}

// ─── Public: the other three ─────────────────────────────────────────────────
bool MBLookup::search(const std::string& artist, const std::string& album,
                      MBSearchCallback cb) {
    return start([artist, album, cb = std::move(cb)](Job& job) { searchWorker(job, artist, album, cb); });
}

bool MBLookup::lookupByMbid(const std::string& mbid, MBCallback cb) {
    return start([mbid, cb = std::move(cb)](Job& job) { mbidWorker(job, mbid, cb); });
}

bool MBLookup::lookupDiscogsRelease(const std::string& discogs_id, MBCallback cb) {
    return start([discogs_id, cb = std::move(cb)](Job& job) { discogsReleaseWorker(job, discogs_id, cb); });
}

// ─── Discogs release-detail worker ───────────────────────────────────────────
// The Discogs /database/search endpoint returns NO tracklist - only summary
// fields. The tracklist lives on the release-detail endpoint. This mirrors
// mbidWorker: GET /releases/{id}, parse the `tracklist` array, and feed the
// same MBCallback pipeline so a Discogs pick populates tracks like an MB pick.
//
// Discogs quirks handled here:
//   • positions are non-numeric on many releases ("A1", "1-2") - we renumber
//     sequentially so they line up with CD track numbers.
//   • tracklists contain "heading"/"index" rows (section titles, medley
//     containers) with no audio - filtered out by type_.
//   • the release-level artist name often carries a " (N)" disambiguator that
//     Discogs appends for duplicate names - stripped for display.
//   • per-track artists exist on compilations - captured when present.
void MBLookup::discogsReleaseWorker(Job& job, const std::string& discogs_id, const MBCallback& cb) {
    const Answer a = get(job, ("Discogs release " + discogs_id).c_str(),
                         "https://api.discogs.com/releases/" + discogs_id, 1);
    if (a.fault != MBFault::None) {
        const char* why = a.fault == MBFault::Missing ? "This release is not in Discogs any more"
                        : a.fault == MBFault::Busy    ? "Discogs is busy, try again shortly"
                        : a.fault == MBFault::Certificate ? "The certificate of Discogs was not accepted"
                        : a.fault == MBFault::Refused ? "Discogs refused the request" : "No answer from Discogs, try again shortly";
        job.deliver([&] { cb(false, {}, why); });
        return;
    }
    const std::string& body = a.body;

    MBRelease release;
    try {
        auto j = nlohmann::json::parse(body);

        // Discogs 404 / error payloads carry a "message" and no tracklist.
        if (!j.contains("tracklist") || !j["tracklist"].is_array()) {
            std::string msg = j.value("message", "Discogs release has no tracklist");
            job.deliver([&] { cb(false, {}, msg); });
            return;
        }

        release.mb_id = "";   // no Cover Art Archive ID for Discogs releases
        release.title = j.value("title", "");

        // "year" is an int in the release endpoint (sometimes a string).
        if (j.contains("year")) {
            if (j["year"].is_number_integer()) {
                int y = j["year"].get<int>();
                if (y > 0) release.date = std::to_string(y);
            } else if (j["year"].is_string()) {
                release.date = j["year"].get<std::string>();
            }
        }

        // Release-level artist, with Discogs " (N)" disambiguator stripped.
        if (j.contains("artists") && j["artists"].is_array() && !j["artists"].empty()) {
            std::string a = j["artists"][0].value("name", "");
            auto pos = a.rfind(" (");
            if (pos != std::string::npos && !a.empty() && a.back() == ')') {
                bool all_digits = (pos + 2 < a.size());
                for (size_t k = pos + 2; k + 1 < a.size(); ++k)
                    if (a[k] < '0' || a[k] > '9') { all_digits = false; break; }
                if (all_digits) a = a.substr(0, pos);
            }
            release.artist = a;
        }

        // Tracklist - real tracks only, renumbered sequentially.
        int seq = 0;
        for (auto& t : j["tracklist"]) {
            std::string type = t.value("type_", "track");
            if (type != "track") continue;   // skip heading / index rows
            // Discogs puts the hidden track INSIDE the tracklist, as an
            // ordinary row whose position is "0" - unlike MusicBrainz, which
            // gives it a key of its own. Renumbering sequentially would hand it
            // number 1 and shift every real track up by one, so a 13-track disc
            // would come back with 14 entries all misnamed. Take it out here,
            // before the counter sees it, and route it where MusicBrainz's
            // equivalent goes.
            if (t.value("position", std::string()) == "0") {
                std::string pt = t.value("title", "");
                if (!pt.empty() && release.pregap_title.empty())
                    release.pregap_title = pt;
                continue;
            }
            MBTrack mt;
            mt.number = ++seq;
            mt.title  = t.value("title", "");
            if (t.contains("artists") && t["artists"].is_array() && !t["artists"].empty())
                mt.artist = t["artists"][0].value("name", "");
            if (!mt.title.empty())
                release.tracks.push_back(std::move(mt));
        }
    } catch (const std::exception& e) {
        job.deliver([&] { cb(false, {}, std::string("Parse error: ") + e.what()); });
        return;
    } catch (...) {
        job.deliver([&] { cb(false, {}, "Could not parse Discogs release"); });
        return;
    }

    if (release.tracks.empty()) {
        job.deliver([&] { cb(false, {}, "Discogs release had no usable tracks"); });
        return;
    }

    job.deliver([&] { cb(true, release, ""); });
}

