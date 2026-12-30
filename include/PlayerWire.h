#pragma once

// PlayerWire.h - what an attached interface says and hears beyond the commands:
// frames (the state of the player), changes to the playlist, a recording's
// options, covers, devices. The framing, the names of commands and the rules for
// reading are EngineWire.h's; nothing here throws either. Experimental
// (detachable engine, step F3). Pure and header-only.
//
// EVERY FIELD IS NAMED ONCE. moving() and situation() below walk over the
// record's fields; writing and reading are the same walk with another visitor,
// so the two can not drift apart.

#include "Base64.h"
#include "EngineWire.h"
#include "PlayerState.h"
#include "StreamRecorder.h"        // RecOptions

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <type_traits>
#include <vector>

namespace playerwire {

using enginewire::detail::json;
using enginewire::detail::dump;

// ── The fields ───────────────────────────────────────────────────────────────
template <class V, class S> void moving(V& v, S& s) {
    v("pos", s.position); v("spos", s.stream_position); v("cpos", s.cd_position);
    v("rel", s.rec_elapsed); v("rby", s.rec_bytes); v("rdr", s.rec_dropped); v("xf", s.crossfading);
}
template <class V, class S> void track(V& v, S& t) {
    v("path", t.path); v("title", t.title); v("artist", t.artist); v("album", t.album); v("dur", t.duration_sec);
    v("br", t.bitrate_kbps); v("sr", t.sample_rate); v("ch", t.channels); v("genre", t.genre); v("comment", t.comment);
    v("year", t.year); v("num", t.track_num); v("bpm", t.bpm); v("rg", t.replaygain_db); v("size", t.file_size_bytes); v("source", t.source_path);
}
template <class V, class S> void streamInfo(V& v, S& i) {
    v("proto", i.protocol); v("format", i.format); v("sr", i.sample_rate); v("ch", i.channels);
    v("kbps", i.kbps_measured); v("adv", i.kbps_advertised); v("prov", i.provider); v("id", i.station_id);
}
template <class V, class S> void recorder(V& v, S& r) { v("on", r.on); v("cut", r.cut_index); v("ads", r.ads); v("done", r.finished); v("err", r.error); }
template <class V, class S> void cdTrack(V& v, S& t) { v("n", t.number); v("start", t.start_frame); v("len", t.length_lba); v("dur", t.duration_sec); }
template <class V, class S> void drive(V& v, S& c) {
    v("letter", c.drive_letter); v("model", c.drive_model); v("offset", c.drive_offset); v("known", c.offset_known); v("leadout", c.full_leadout); v("unread", c.unread);
    v("data", c.data_frames); v("paused", c.is_paused); v("removed", c.media_removed); v("fail", c.open_fail);
    v.list("tracks", c.track_list, [](auto& w, auto& t) { cdTrack(w, t); });
}
template <class V, class S> void listInfo(V& v, S& l) {
    v("id", l.id); v("name", l.name); v("rows", l.rows); v("row", l.row); v("rev", l.rev); v("base", l.base); v("crev", l.content);
    v("sec", l.seconds); v("sort", l.sort); v("pend", l.pending); v("load", l.loading); v("discs", l.discs);
}
template <class V, class S> void situation(V& v, S& s) {
    v("st", s.state); v.object("track", s.track, [](auto& w, auto& t) { track(w, t); });
    v("dur", s.duration); v("br", s.bitrate); v("bpm", s.bpm); v("vol", s.volume); v("bal", s.balance); v("speed", s.speed);
    v("mute", s.muted); v("rg", s.replaygain); v("eqon", s.eq_on); v("eq", s.eq); v("mix", s.mix_rate);
    v("bpa", s.bp_active); v("bpw", s.bp_wanted); v("dsp", s.dsp); v("dev", s.device);
    v("stream", s.stream); v("conn", s.connecting); v("buf", s.buffering); v("url", s.url); v("np", s.now_playing); v("art", s.art_url);
    v.object("info", s.info, [](auto& w, auto& i) { streamInfo(w, i); }); v("caps", s.caps); v("drain", s.can_drain); v("copy", s.can_copy);
    v.object("rec", s.rec, [](auto& w, auto& r) { recorder(w, r); });
    v("cdm", s.cd_mode); v("cdt", s.cd_track); v("cdd", s.cd_duration); v.object("cd", s.cd, [](auto& w, auto& c) { drive(w, c); });
    v("cdrev", s.cd_rev); v("cdplays", s.cd_plays); v("cdlook", s.cd_looked); v("cdrow", s.cd_row); v("cdin", s.cd_present); v("cdout", s.cd_gone);
    v.object("cdwait", s.cd_waits, [](auto& w, auto& x) { w("on", x.valid); w("path", x.path); w("pos", x.pos); w("live", x.live); });
    v("slm", s.sleep_minutes); v("sll", s.sleep_left);
    v("ep", s.episode); v("epid", s.episode_id); v("eppath", s.episode_path); v("epart", s.extras.art); v("epdisk", s.extras.art_disk);
    v("epfeed", s.extras.art_is_feed); v("epch", s.extras.chapters);
    v("cok", s.cover_key); v("cod", s.cover_done); v("cov", s.cover_version); v("cos", s.cover_size);
    v("rrev", s.rows_rev); v("rbase", s.rows_base); v("crev", s.content_rev); v("qrev", s.queue_rev); v("rows", s.rows); v("row", s.row); v("queue", s.queue);
    v("shuf", s.shuffle); v("load", s.loading); v("rep", s.repeat); v("sort", s.sort); v("pend", s.pending);
    v.list("lists", s.lists, [](auto& w, auto& l) { listInfo(w, l); }); v("lplay", s.list_playing); v("lshow", s.list_shown);
    v("srev", s.settings_rev); v("clients", s.clients);
}

// ── The two visitors ─────────────────────────────────────────────────────────
struct Writer {
    json j = json::object();
    template <class T> void operator()(const char* k, const T& x) {
        if constexpr (std::is_enum_v<T>) j[k] = static_cast<int>(x);
        else if constexpr (std::is_floating_point_v<T>) j[k] = std::isfinite(x) ? static_cast<double>(x) : 0.0;
        else j[k] = x;
    }
    template <class T, class F> void object(const char* k, const T& x, F f) { Writer w; f(w, x); j[k] = std::move(w.j); }
    template <class T, class F> void list(const char* k, const T& xs, F f) { json a = json::array(); for (const auto& x : xs) { Writer w; f(w, x); a.push_back(std::move(w.j)); } j[k] = std::move(a); }
};
// A field that is not there keeps its value; one of the wrong type, or a number
// that does not fit, makes the whole message wrong.
struct Reader {
    const json& j; std::string& why; bool ok = true;
    Reader(const json& x, std::string& w) : j(x), why(w) {}
    void bad(const char* k) { if (ok) { ok = false; why = std::string(k) + " is wrong"; } }
    template <class T> static bool one(const json& e, T& x) {
        if constexpr (std::is_same_v<T, bool>) { if (!e.is_boolean()) return false; x = e.get<bool>(); return true; }
        else if constexpr (std::is_same_v<T, std::string>) { if (!e.is_string()) return false; x = e.get<std::string>(); return true; }
        else if constexpr (std::is_floating_point_v<T>) { if (!e.is_number()) return false; const double d = e.get<double>(); if (!std::isfinite(d) || std::fabs(d) > 1e15) return false; x = static_cast<T>(d); return true; }
        else if constexpr (std::is_enum_v<T>) { int n = 0; if (!one(e, n) || n < 0 || n > 16) return false; x = static_cast<T>(n); return true; }
        else if constexpr (std::is_unsigned_v<T>) { if (!e.is_number_unsigned()) return false; const auto u = e.get<std::uint64_t>(); if (u > std::numeric_limits<T>::max()) return false; x = static_cast<T>(u); return true; }
        else { if (!e.is_number_integer()) return false; if (e.is_number_unsigned() && e.get<std::uint64_t>() > static_cast<std::uint64_t>(std::numeric_limits<T>::max())) return false;
               const auto n = e.get<std::int64_t>(); if (n < static_cast<std::int64_t>(std::numeric_limits<T>::min()) || n > static_cast<std::int64_t>(std::numeric_limits<T>::max())) return false; x = static_cast<T>(n); return true; }
    }
    template <class T> void operator()(const char* k, T& x) {
        if (!ok) return;
        const auto it = j.find(k);
        if (it != j.end() && !one(*it, x)) bad(k);
    }
    template <class T, std::size_t N> void operator()(const char* k, std::array<T, N>& xs) {
        if (!ok) return;
        const auto it = j.find(k);
        if (it == j.end()) return;
        if (!it->is_array() || it->size() != N) { bad(k); return; }
        for (std::size_t i = 0; i < N; ++i) if (!one((*it)[i], xs[i])) { bad(k); return; }
    }
    template <class T> void operator()(const char* k, std::vector<T>& xs) {
        if (!ok) return;
        const auto it = j.find(k);
        if (it == j.end()) return;
        if (!it->is_array() || it->size() > 1000) { bad(k); return; }
        std::vector<T> v(it->size());
        for (std::size_t i = 0; i < v.size(); ++i) if (!one((*it)[i], v[i])) { bad(k); return; }
        xs = std::move(v);
    }
    template <class T, class F> void object(const char* k, T& x, F f) {
        if (!ok) return;
        const auto it = j.find(k);
        if (it == j.end()) return;
        if (!it->is_object()) { bad(k); return; }
        Reader r(*it, why); f(r, x); ok = r.ok;
    }
    template <class T, class F> void list(const char* k, std::vector<T>& xs, F f) {
        if (!ok) return;
        const auto it = j.find(k);
        if (it == j.end()) return;
        if (!it->is_array() || it->size() > 1000) { bad(k); return; }
        std::vector<T> v;
        for (const auto& e : *it) { if (!e.is_object()) { bad(k); return; } T x {}; Reader r(e, why); f(r, x); if (!r.ok) { ok = false; return; } v.push_back(std::move(x)); }
        xs = std::move(v);
    }
};

// ── Samples ──────────────────────────────────────────────────────────────────
// 16 bits a sample, low byte first, as base64: 2048 samples are 5.5 KB.
inline std::string packSamples(const float* x, int n) {
    std::string b; b.reserve(static_cast<std::size_t>(n) * 2);
    for (int i = 0; i < n; ++i) {
        const float c = std::isfinite(x[i]) ? std::clamp(x[i], -1.0f, 1.0f) : 0.0f;
        const auto v = static_cast<std::int16_t>(std::lrint(c * 32767.0f));
        const auto u = static_cast<std::uint16_t>(v);
        b.push_back(static_cast<char>(u & 0xFF)); b.push_back(static_cast<char>(u >> 8));
    }
    return base64::encode(b);
}
inline bool unpackSamples(const std::string& text, std::vector<float>& out) {
    const auto b = base64::decode(text);
    if (!b || b->size() % 2 != 0 || b->size() > static_cast<std::size_t>(kVizSamples) * 2) return false;
    out.resize(b->size() / 2);
    for (std::size_t i = 0; i < out.size(); ++i) {
        const auto u = static_cast<std::uint16_t>(static_cast<unsigned char>((*b)[2 * i]) | (static_cast<unsigned char>((*b)[2 * i + 1]) << 8));
        out[i] = static_cast<float>(static_cast<std::int16_t>(u)) / 32767.0f;
    }
    return true;
}

// ── Frames ───────────────────────────────────────────────────────────────────
// Asked for with {"cmd":"frame","viz":yes/no,"cover":yes/no}. The answer:
//   m    the moving values
//   s    the situation, only when it changed since this client's last frame
//   n    the notices this client has not seen
//   viz  the samples, when they were asked for and there are any
inline std::string situationOf(const PlayerState& s) { Writer w; situation(w, s); return dump(w.j); }

// `situation_text` is what situationOf gave ("" : unchanged, left out).
inline std::string encodeFrame(std::uint64_t id, const PlayerState& s, const std::string& situation_text,
                               const std::vector<services::Notice>& notices, const std::string& samples) {
    Writer m; moving(m, s);
    std::string out = "{\"t\":\"frame\",\"id\":" + std::to_string(id) + ",\"m\":" + dump(m.j);
    if (!situation_text.empty()) out += ",\"s\":" + situation_text;
    if (!notices.empty()) {
        json a = json::array();
        for (const auto& n : notices) { json e{ {"k", static_cast<int>(n.kind)} }; if (!n.text.empty()) e["a"] = n.text; if (!n.text2.empty()) e["b"] = n.text2; if (!n.text3.empty()) e["c"] = n.text3; a.push_back(std::move(e)); }
        out += ",\"n\":" + dump(a);
    }
    if (!samples.empty()) out += ",\"viz\":\"" + samples + "\"";
    return out + "}";
}

struct Frame { std::uint64_t id = 0; bool has_situation = false; std::vector<services::Notice> notices; bool has_samples = false; std::vector<float> samples; };

// Into `s`, which keeps what the frame does not say. On false `s` is as it was.
inline bool decodeFrame(const std::string& text, PlayerState& s, Frame& out, std::string& why) {
    json j;
    if (!enginewire::detail::parseObject(text, j, why) || !enginewire::detail::typeIs(j, "frame", why)) return false;
    PlayerState n = s; Frame f;
    Reader top(j, why); top("id", f.id); top.object("m", n, [](auto& r, auto& x) { moving(r, x); });
    f.has_situation = j.contains("s");
    top.object("s", n, [](auto& r, auto& x) { situation(r, x); });
    if (!top.ok) return false;
    if (n.state < 0 || n.state > 2 || n.repeat < 0 || n.repeat > 2) { why = "the state is wrong"; return false; }
    if (const auto it = j.find("n"); it != j.end()) {
        if (!it->is_array() || it->size() > 64) { why = "the notices are wrong"; return false; }
        for (const auto& e : *it) {
            if (!e.is_object()) { why = "a notice is wrong"; return false; }
            services::Notice x {}; int k = -1; Reader r(e, why); r("k", k); r("a", x.text); r("b", x.text2); r("c", x.text3);
            if (!r.ok) return false;
            if (k < 0 || k > static_cast<int>(services::Notice::Kind::Last)) continue;        // of a later engine: not for this interface
            x.kind = static_cast<services::Notice::Kind>(k); f.notices.push_back(std::move(x));
        }
    }
    if (const auto it = j.find("viz"); it != j.end()) {
        if (!it->is_string() || !unpackSamples(it->get_ref<const std::string&>(), f.samples)) { why = "the samples are wrong"; return false; }
        f.has_samples = true;
    }
    s = std::move(n); out = std::move(f);
    return true;
}

// ── The loaded disc ──────────────────────────────────────────────────────────
// Asked for with {"cmd":"cd_sheet"} when the state's cdrev moved.
struct TitleRow { int n = 0; nowplaying::DiscTrack t; };
template <class V, class S> void discFacts(V& v, S& d) {
    v("drive", d.drive); v("disc", d.id); v("offsets", d.offsets); v("hidden", d.hidden_sec); v("inlist", d.in_playlist);
    v("model", d.model); v("offset", d.read_offset); v("leadout", d.leadout_frame); v("data", d.data_frames);
    v.list("tracks", d.tracks, [](auto& w, auto& t) { cdTrack(w, t); });
}
inline std::string encodeSheet(std::uint64_t id, const CdSheet& s) {
    Writer w; discFacts(w, s.disc);
    w("rev", s.rev); w("load", s.load); w("assumed", s.assumed);
    w.list("rows", s.rows, [](auto& x, auto& e) { x("path", e.path); x("title", e.display_title); x("dur", e.duration_sec); });
    std::vector<TitleRow> titles;
    for (const auto& [n, t] : s.titles) titles.push_back({ n, t });
    w.list("titles", titles, [](auto& x, auto& t) { x("n", t.n); x("title", t.t.title); x("artist", t.t.artist); x("album", t.t.album); });
    w.j["t"] = "cd"; w.j["id"] = id;
    return dump(w.j);
}
inline bool decodeSheet(const std::string& text, CdSheet& out, std::uint64_t& id, std::string& why) {
    json j;
    if (!enginewire::detail::parseObject(text, j, why) || !enginewire::detail::typeIs(j, "cd", why)) return false;
    CdSheet s; std::vector<TitleRow> titles;
    Reader r(j, why);
    r("id", id); discFacts(r, s.disc); r("rev", s.rev); r("load", s.load); r("assumed", s.assumed);
    r.list("rows", s.rows, [](auto& x, auto& e) { x("path", e.path); x("title", e.display_title); x("dur", e.duration_sec); });
    r.list("titles", titles, [](auto& x, auto& t) { x("n", t.n); x("title", t.t.title); x("artist", t.t.artist); x("album", t.t.album); });
    if (!r.ok) return false;
    for (auto& t : titles) s.titles[t.n] = std::move(t.t);
    out = std::move(s);
    return true;
}

// ── Requests of an attached interface ────────────────────────────────────────
struct Ask {
    enum class Kind { None, Frame, Edit, Cover, Devices, Record, DiscTitles, SettingsChanged, SettingsWrite, CdSheet };
    Kind          kind = Kind::None;
    std::uint64_t id = 0;
    bool          viz = false, cover = false;                  // Frame
    std::string   op, path, artist, title;                     // Edit; Record: station in title, folder in path
    int           duration = 0;
    long long     index = -1;                                  // Edit; Cover: the byte to begin with
    int           list = 0;                                    // Edit: which playlist (0: the one that plays)
    std::vector<std::uint64_t> rows;                           // Edit: the rows to take out
    RecOptions    record;
    std::map<int, nowplaying::DiscTrack> titles; bool assumed = false;
};

inline constexpr std::size_t kCoverPiece = 256u * 1024u;       // bytes of a cover in one message
inline constexpr std::size_t kMaxCover   = 32u * 1024u * 1024u;
inline constexpr std::size_t kMaxText    = 16384;              // a title or a path in an edit

// What the options of a recording are, without the byte source.
template <class V, class S> void recOptions(V& v, S& o) {
    v("mp3q", o.mp3_vbr_q); v("mp3cbr", o.mp3_cbr); v("mp3br", o.mp3_cbr_bitrate); v("opusbr", o.opus_bitrate); v("opusvbr", o.opus_vbr);
    v("aacvbr", o.aac_vbr); v("aaclvl", o.aac_vbr_level); v("aacbr", o.aac_cbr_bitrate); v("split", o.split_on_meta); v("trim", o.split_offset_ms);
    v("noads", o.ads_discard); v("copy", o.copy_mode);
}

inline json base(const char* cmd, std::uint64_t id) { return json{ {"t", "cmd"}, {"cmd", cmd}, {"id", id} }; }
inline std::string askFrame(std::uint64_t id, bool viz, bool cover) { json j = base("frame", id); if (viz) j["viz"] = true; if (cover) j["cover"] = true; return dump(j); }
inline std::string askCover(std::uint64_t id, std::size_t from) { json j = base("cover", id); j["index"] = from; return dump(j); }
inline std::string askPlain(const char* cmd, std::uint64_t id) { return dump(base(cmd, id)); }
inline std::string askRecord(std::uint64_t id, const RecOptions& o, const std::string& station, const std::string& dir) {
    json j = base("record", id); j["title"] = station; j["path"] = dir;
    Writer w; recOptions(w, o); json f = json::array(); for (const RipFormat x : o.formats) f.push_back(static_cast<int>(x)); w.j["formats"] = f; j["options"] = std::move(w.j);
    return dump(j);
}
inline std::string askDiscTitles(std::uint64_t id, const std::map<int, nowplaying::DiscTrack>& t, bool assumed) {
    json j = base("disc_titles", id); json a = json::array();
    for (const auto& [n, x] : t) a.push_back({ {"n", n}, {"title", x.title}, {"artist", x.artist}, {"album", x.album} });
    j["titles"] = std::move(a); j["assumed"] = assumed;
    return dump(j);
}

// Is this one of these requests? None: no, look elsewhere. On false it is one and
// it is wrong.
inline bool decodeAsk(const std::string& text, Ask& out, std::string& why) {
    out = {};
    json j;
    if (!enginewire::detail::parseObject(text, j, why) || !enginewire::detail::typeIs(j, "cmd", why)) return true;      // the other reader says what is wrong with it
    const auto in = j.find("cmd");
    if (in == j.end() || !in->is_string()) return true;
    const std::string& name = in->get_ref<const std::string&>();
    Ask a;
    if      (name == "frame")       a.kind = Ask::Kind::Frame;
    else if (name == "edit")        a.kind = Ask::Kind::Edit;
    else if (name == "cover")       a.kind = Ask::Kind::Cover;
    else if (name == "devices")     a.kind = Ask::Kind::Devices;
    else if (name == "record")      a.kind = Ask::Kind::Record;
    else if (name == "disc_titles") a.kind = Ask::Kind::DiscTitles;
    else if (name == "settings_changed") a.kind = Ask::Kind::SettingsChanged;
    else if (name == "settings_write")   a.kind = Ask::Kind::SettingsWrite;
    else if (name == "cd_sheet")         a.kind = Ask::Kind::CdSheet;
    else return true;
    out.kind = a.kind;                                                          // so that the caller knows whose mistake it is
    Reader r(j, why);
    r("id", a.id); out.id = a.id;
    r("viz", a.viz); r("cover", a.cover); r("op", a.op); r("path", a.path); r("artist", a.artist); r("title", a.title); r("duration", a.duration); r("index", a.index); r("list", a.list);
    if (!r.ok) return false;
    if (a.path.size() > kMaxText || a.artist.size() > kMaxText || a.title.size() > kMaxText) { why = "a text is too long"; return false; }
    if (a.kind == Ask::Kind::Edit) {
        static const char* const ops[] = { "add_track", "add_indexed", "add_stream", "add_cd", "add_cue", "add_folder", "load", "remove", "remove_rows", "clear",
                                           "up", "down", "sort", "title", "queue_add", "queue_remove", "queue_remove_rows", "queue_clear", "replace",
                                           "retitle", "list_new", "list_copy", "list_name", "list_up", "list_down", "list_remove", "list_show" };
        if (std::none_of(std::begin(ops), std::end(ops), [&](const char* o) { return a.op == o; })) { why = "unknown change"; return false; }
        if (a.duration < 0) { why = "duration is wrong"; return false; }
        if (a.list < 0) { why = "no such playlist"; return false; }
        if (const auto it = j.find("rows"); it != j.end()) {
            if (!it->is_array()) { why = "rows are wrong"; return false; }
            std::uint64_t last = 0; bool first = true;
            for (const auto& e : *it) { std::uint64_t n = 0; if (!Reader::one(e, n) || (!first && n <= last)) { why = "rows are wrong"; return false; } last = n; first = false; a.rows.push_back(n); }
        }
        const bool needs_path = a.op == "add_track" || a.op == "add_indexed" || a.op == "add_stream" || a.op == "add_cd" || a.op == "add_cue" || a.op == "add_folder" || a.op == "load" || a.op == "queue_add" || a.op == "replace" || a.op == "retitle";
        if (needs_path && a.path.empty()) { why = "nothing was named"; return false; }
        const bool needs_index = a.op == "remove" || a.op == "up" || a.op == "down" || a.op == "title" || a.op == "queue_remove";
        if (needs_index && (a.index < 0 || a.index > 10000000)) { why = "no such row"; return false; }
    }
    if (a.kind == Ask::Kind::Cover && (a.index < 0 || a.index > static_cast<long long>(kMaxCover))) { why = "no such place"; return false; }
    if (a.kind == Ask::Kind::Record) {
        if (a.path.empty()) { why = "no folder was named"; return false; }
        r.object("options", a.record, [](auto& w, auto& o) { recOptions(w, o); });
        if (!r.ok) return false;
        const auto io = j.find("options");
        if (io == j.end() || !io->is_object()) { why = "a recording without options"; return false; }
        const auto f = io->find("formats");
        if (f == io->end() || !f->is_array() || f->size() > 8) { why = "the formats are wrong"; return false; }
        a.record.formats.clear();
        for (const auto& e : *f) { int n = -1; if (!Reader::one(e, n) || n < 0 || n > 8) { why = "the formats are wrong"; return false; } a.record.formats.push_back(static_cast<RipFormat>(n)); }
        RecOptions& o = a.record;
        o.mp3_vbr_q = std::clamp(o.mp3_vbr_q, 0, 9); o.aac_vbr_level = std::clamp(o.aac_vbr_level, 1, 5); o.split_offset_ms = std::clamp(o.split_offset_ms, -5000, 5000);
        for (int* b : { &o.mp3_cbr_bitrate, &o.opus_bitrate, &o.aac_cbr_bitrate }) *b = std::clamp(*b, 6000, 510000);
    }
    if (a.kind == Ask::Kind::DiscTitles) {
        r("assumed", a.assumed);
        const auto it = j.find("titles");
        if (!r.ok || it == j.end() || !it->is_array() || it->size() > 200) { why = "the titles are wrong"; return false; }
        for (const auto& e : *it) { if (!e.is_object()) { why = "the titles are wrong"; return false; } int n = -1; nowplaying::DiscTrack t; Reader q(e, why); q("n", n); q("title", t.title); q("artist", t.artist); q("album", t.album); if (!q.ok) return false; if (n < 0 || n > 200) { why = "the titles are wrong"; return false; } a.titles[n] = std::move(t); }
    }
    out = std::move(a);
    return true;
}

// ── Answers ──────────────────────────────────────────────────────────────────
struct Answer { std::uint64_t id = 0; bool ok = false; std::string message; long long row = -1; int count = 0, missing = 0; std::vector<std::string> names; std::string bytes; std::uint64_t total = 0, version = 0; };
inline std::string encodeAnswer(const Answer& a) {
    json j{ {"t", "answer"}, {"id", a.id}, {"ok", a.ok} };
    if (!a.message.empty()) j["message"] = a.message;
    if (a.row != -1) j["row"] = a.row;
    if (a.count) j["count"] = a.count;
    if (a.missing) j["missing"] = a.missing;
    if (!a.names.empty()) j["names"] = a.names;
    if (!a.bytes.empty()) j["bytes"] = base64::encode(a.bytes);
    if (a.total) j["total"] = a.total;
    if (a.version) j["version"] = a.version;
    return dump(j);
}
inline bool decodeAnswer(const std::string& text, Answer& out, std::string& why) {
    json j;
    if (!enginewire::detail::parseObject(text, j, why) || !enginewire::detail::typeIs(j, "answer", why)) return false;
    Answer a; std::string b; Reader r(j, why);
    r("id", a.id); r("ok", a.ok); r("message", a.message); r("row", a.row); r("count", a.count); r("missing", a.missing); r("names", a.names); r("bytes", b); r("total", a.total); r("version", a.version);
    if (!r.ok) return false;
    if (!b.empty()) { auto d = base64::decode(b); if (!d) { why = "the bytes are wrong"; return false; } a.bytes = std::move(*d); }
    out = std::move(a);
    return true;
}

} // namespace playerwire
