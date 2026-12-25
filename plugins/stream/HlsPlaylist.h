#pragma once
// The segments of an HLS media playlist (RFC 8216), each with the tags that apply to it: its
// key, its initialization section, its byte range. And the choice in a master playlist. Pure.

#include "Aes128.h"

#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace hls {

struct Range { uint64_t from = 0, len = 0; };                   // len 0: the whole resource
inline bool operator==(const Range& a, const Range& b) { return a.from == b.from && a.len == b.len; }

struct Key {
    bool        aes = false;                                    // METHOD=AES-128 with a plain key
    std::string locked;                                         // any other method: its name
    bool        licence = false;                                // and it belongs to a DRM system
    std::string uri;
    bool        has_iv = false, bad_iv = false;                 // bad_iv: there is one, but it is no number
    aes::Block  iv{};
};
struct Map { std::string uri; Range range; Key key; };
struct Segment {
    std::string uri;
    uint64_t    seq = 0;
    Range       range;
    Key         key;
    Map         map;
    bool        fresh = false;                                  // behind a discontinuity
    bool        gap = false;                                    // the station has no audio for it
};

// One attribute of a tag. Text in quotes may hold commas and equals signs.
inline std::string attr(const std::string& line, const std::string& name) {
    size_t i = line.find(':');
    i = i == std::string::npos ? 0 : i + 1;
    while (i < line.size()) {
        const size_t eq = line.find('=', i);
        if (eq == std::string::npos) break;
        std::string k = line.substr(i, eq - i);
        k.erase(0, k.find_first_not_of(" \t"));
        size_t from = eq + 1, to;
        if (from < line.size() && line[from] == '"') { ++from; to = line.find('"', from); }
        else to = line.find(',', from);
        if (to == std::string::npos) to = line.size();
        if (k == name) return line.substr(from, to - from);
        const size_t c = line.find(',', to);
        if (c == std::string::npos) break;
        i = c + 1;
    }
    return {};
}

inline bool parseIv(const std::string& s, aes::Block& out) {
    if (s.size() < 3 || s[0] != '0' || (s[1] | 32) != 'x' || s.size() > 34) return false;
    out = {};
    size_t n = 31;
    for (size_t i = s.size(); i-- > 2; --n) {
        const char c = s[i], l = (char)(c | 32);
        const int v = c >= '0' && c <= '9' ? c - '0' : l >= 'a' && l <= 'f' ? l - 'a' + 10 : -1;
        if (v < 0) return false;
        out[n / 2] |= (uint8_t)(n % 2 ? v : v << 4);
    }
    return true;
}

// Key formats that only a licence opens: FairPlay, Widevine, PlayReady. Others are just unknown.
inline bool licensed(std::string format) {
    for (char& c : format) c = (char)std::tolower((unsigned char)c);
    for (const char* k : {"streamingkeydelivery", "widevine", "playready", "edef8ba9-79d6-4ace-a3c8-27dcd51d21ed",
                          "9a04f079-9840-4286-ab92-e65be0885f95", "94ce86fb-07ff-4f43-adb8-93d2fa968ca2"})
        if (format.find(k) != std::string::npos) return true;
    return false;
}

// Without an IV of its own a segment uses its sequence number.
inline aes::Block ivFor(const Key& k, uint64_t seq) {
    if (k.has_iv) return k.iv;
    aes::Block b{};
    for (int i = 0; i < 8; ++i) b[(size_t)(15 - i)] = (uint8_t)(seq >> (8 * i));
    return b;
}

template <class Line> void lines(const std::string& body, Line f) {
    for (size_t i = 0; i < body.size();) {
        size_t e = body.find('\n', i);
        if (e == std::string::npos) e = body.size();
        size_t a = i, b = e;
        while (b > a && (body[b - 1] == '\r' || body[b - 1] == ' ' || body[b - 1] == '\t')) --b;
        while (a < b && (body[a] == ' ' || body[a] == '\t')) ++a;
        if (b > a) f(body.substr(a, b - a));
        i = e + 1;
    }
}

inline bool is(const std::string& line, const char* tag) { return line.rfind(tag, 0) == 0; }

// A list of more than this is no radio: every segment repeats the addresses of its key and map.
inline constexpr size_t kMaxList = 128u << 20;

inline size_t bytes(const Segment& s) {
    return 2 * sizeof s + s.uri.size() + s.key.uri.size() + s.key.locked.size() + s.map.uri.size() + s.map.key.uri.size() + s.map.key.locked.size();
}

// too_big: the list is longer than that, and nothing of it is used.
inline std::vector<Segment> segments(const std::string& body, uint64_t first_seq, bool* too_big = nullptr) {
    std::vector<Segment> out;
    size_t taken = 0;
    if (too_big) *too_big = false;
    Key plain, foreign;                                         // in force: one per key format
    Map map;
    Range next; bool has_range = false, has_from = false;
    std::string last_uri; uint64_t last_end = 0;
    bool fresh = false, gap = false;
    auto key = [&] { return plain.aes ? plain : foreign; };
    auto range = [](const std::string& s, Range& r) {           // true when it says where it starts
        char* e = nullptr;
        r.len = std::strtoull(s.c_str(), &e, 10);
        if (*e != '@') return false;
        r.from = std::strtoull(e + 1, nullptr, 10);
        return true;
    };
    lines(body, [&](const std::string& l) {
        if (taken > kMaxList) return;
        if (l[0] != '#') {
            Segment s;
            s.uri = l; s.seq = first_seq + out.size(); s.key = key(); s.map = map;
            if ((taken += bytes(s)) > kMaxList) return;
            s.fresh = fresh; s.gap = gap;
            if (has_range) {
                if (!has_from) next.from = l == last_uri ? last_end : 0;
                s.range = next;
                last_end = next.from + next.len; last_uri = l;
            }
            fresh = gap = has_range = false;
            out.push_back(std::move(s));
        } else if (is(l, "#EXT-X-KEY:")) {
            const std::string method = attr(l, "METHOD"), format = attr(l, "KEYFORMAT");
            const bool open = format.empty() || format == "identity";
            if (method == "NONE") { plain = Key(); foreign = Key(); }
            else if (open && method == "AES-128") {
                plain = Key(); plain.aes = true; plain.uri = attr(l, "URI");
                const std::string iv = attr(l, "IV");
                plain.has_iv = parseIv(iv, plain.iv);
                plain.bad_iv = !iv.empty() && !plain.has_iv;
            } else {
                if (open) plain = Key();
                foreign.locked = method.empty() ? "unknown" : method;
                foreign.licence = foreign.licence || licensed(format) || is(attr(l, "URI"), "skd:");
            }
        } else if (is(l, "#EXT-X-MAP:")) {
            map = Map(); map.uri = attr(l, "URI"); map.key = key();
            const std::string r = attr(l, "BYTERANGE");
            if (!r.empty()) range(r, map.range);
        } else if (is(l, "#EXT-X-BYTERANGE:")) { has_range = true; next = Range(); has_from = range(l.substr(17), next); }
        else if (l == "#EXT-X-DISCONTINUITY") fresh = true;
        else if (l == "#EXT-X-GAP") gap = true;
    });
    if (taken > kMaxList) { out = {}; if (too_big) *too_big = true; }
    return out;
}

// The address of the first variant, as always. If that variant keeps its audio in a rendition
// of its own, the address of the audio: the variant itself then holds only the picture.
inline std::string pickVariant(const std::string& body) {
    std::string uri, group; bool want = false;
    lines(body, [&](const std::string& l) {
        if (!uri.empty()) return;
        if (is(l, "#EXT-X-STREAM-INF:")) { want = true; group = attr(l, "AUDIO"); }
        else if (l[0] != '#') { uri = l; if (!want) group.clear(); }
    });
    std::string audio; bool chosen = false;
    if (!group.empty()) lines(body, [&](const std::string& l) {
        if (!is(l, "#EXT-X-MEDIA:") || attr(l, "TYPE") != "AUDIO" || attr(l, "GROUP-ID") != group || attr(l, "URI").empty()) return;
        const bool def = attr(l, "DEFAULT") == "YES";
        if (audio.empty() || (def && !chosen)) { audio = attr(l, "URI"); chosen = def; }
    });
    return audio.empty() ? uri : audio;
}

} // namespace hls
