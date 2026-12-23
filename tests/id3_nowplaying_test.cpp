// id3_nowplaying_test - which ID3 tag names the song, and when a label may change.
//
// Pure: Id3NowPlaying.h only, no stream and no network. The rules under test are in
// that header's opening comment. hls_pipeline_test checks that the stream uses them.
#include "Id3NowPlaying.h"

#include <cstdio>
#include <initializer_list>

using namespace id3np;
using Bytes = std::vector<uint8_t>;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { const std::string x_ = (a), y_ = (b); if (x_ != y_) { ++g_fail; \
    std::printf("FAIL %s:%d  got \"%s\", want \"%s\"\n", __FILE__, __LINE__, x_.c_str(), y_.c_str()); } } while (0)

static void put32(Bytes& b, size_t v, bool safe) {
    for (int k = 3; k >= 0; --k) b.push_back((uint8_t)(safe ? (v >> (7 * k)) & 0x7f : (v >> (8 * k)) & 0xff));
}
static Bytes frame(const char* id, const Bytes& body, int ver = 4, uint8_t flags = 0) {
    Bytes f(id, id + 4);
    put32(f, body.size(), ver == 4);
    f.push_back(0); f.push_back(flags);
    f.insert(f.end(), body.begin(), body.end());
    return f;
}
static Bytes text(const std::string& s, uint8_t enc = 3) {
    Bytes b{ enc }; b.insert(b.end(), s.begin(), s.end()); return b;
}
static Bytes tag(std::initializer_list<Bytes> frames, int ver = 4, uint8_t flags = 0) {
    Bytes body; for (const Bytes& f : frames) body.insert(body.end(), f.begin(), f.end());
    Bytes t{ 'I', 'D', '3', (uint8_t)ver, 0, flags };
    put32(t, body.size(), true);
    t.insert(t.end(), body.begin(), body.end());
    return t;
}
static Fields parse(const Bytes& t) { return parseTag(t.data(), t.size()); }
static std::string chosen(const std::vector<Fields>& v) { return choose(v).label(); }
static Pick song(const char* a, const char* t) { return choose({ { t, a } }); }

int main() {
    // ── Reading one tag ──
    {
        const Fields f = parse(tag({ frame("TPE1", text("Bj\xC3\xB6rk")), frame("TIT2", text("J\xC3\xB3ga")) }));
        CHECK_EQ(f.artist, "Bj\xC3\xB6rk"); CHECK_EQ(f.title, "J\xC3\xB3ga");
        CHECK_EQ(parse(tag({ frame("TIT2", text("J\xF3ga", 0), 3) }, 3)).title, "J\xC3\xB3ga");        // latin-1, v2.3
        CHECK_EQ(parse(tag({ frame("PRIV", Bytes(200, 7)), frame("TIT2", text("After")) })).title, "After");
        // UTF-16 with BOM, holding kanji and a surrogate pair
        CHECK_EQ(parse(tag({ frame("TIT2", { 1, 0xFF, 0xFE, 0x34, 0x6C, 0x3D, 0xD8, 0xB5, 0xDC }) })).title, "\xE6\xB0\xB4\xF0\x9F\x92\xB5");
        CHECK_EQ(parse(tag({ frame("TIT2", { 2, 0xD8, 0x3D, 0x00, 0x41 }) })).title, "\xEF\xBF\xBD" "A"); // half a pair
        // Unsynchronised v2.3: the BOM is stored as FF 00 FE
        {   Bytes body = frame("TIT2", { 1, 0xFF, 0xFE, 'A', 0, 'B', 0 }, 3), un;
            for (uint8_t c : body) { un.push_back(c); if (c == 0xFF) un.push_back(0); }
            CHECK_EQ(parse(tag({ un }, 3, 0x80)).title, "AB"); }
        // v2.4: per-frame unsynchronisation and the data length field in front
        CHECK_EQ(parse(tag({ frame("TIT2", { 0, 0, 0, 7, 1, 0xFF, 0x00, 0xFE, 'O', 0, 'K', 0 }, 4, 0x03) })).title, "OK");
        CHECK_EQ(parse(tag({ frame("TIT2", text("zipped"), 4, 0x08), frame("TPE1", text("Plain")) })).title, "");
        // extended header, both conventions
        CHECK_EQ(parse(tag({ Bytes{ 0, 0, 0, 6, 1, 0 }, frame("TIT2", text("Ext4")) }, 4, 0x40)).title, "Ext4");
        CHECK_EQ(parse(tag({ Bytes{ 0, 0, 0, 6, 0, 0, 0, 0, 0, 0 }, frame("TIT2", text("Ext3"), 3) }, 3, 0x40)).title, "Ext3");
        // broken UTF-8 never comes out as it went in; control bytes are dropped
        CHECK_EQ(parse(tag({ frame("TIT2", text("a\xE6\xB0" "b\xFF")) })).title, "a\xEF\xBF\xBD\xEF\xBF\xBD" "b\xEF\xBF\xBD");
        CHECK_EQ(parse(tag({ frame("TIT2", text("a\x1b[31m\nb")) })).title, "a[31m b");
        // an empty frame does not end the tag
        CHECK_EQ(parse(tag({ frame("TPE1", {}), frame("TIT2", text("Still here")) })).title, "Still here");
        CHECK_EQ(parse(tag({ frame("TT2x", text("no")) }, 2)).title, "");                              // v2.2: not read
    }
    // ── Damaged tags: keep what was complete, never read past the end ──
    {
        Bytes t = tag({ frame("TPE1", text("Kept")), frame("TIT2", text("Lost in transit")) });
        t.resize(t.size() - 6);
        CHECK_EQ(parse(t).artist, "Kept"); CHECK_EQ(parse(t).title, "");
        for (size_t n = 0; n <= t.size(); ++n) { const Bytes cut(t.begin(), t.begin() + (std::ptrdiff_t)n); (void)parse(cut); }
        Bytes huge{ 'I', 'D', '3', 4, 0, 0, 0x5f, 0x7f, 0x7f, 0x7f, 'T', 'I', 'T', '2', 0x7f, 0x7f, 0x7f, 0x7f, 0, 0, 3, 'x' };
        CHECK(tagLength(huge.data(), huge.size()) > 100000000); CHECK_EQ(parse(huge).title, "");
        CHECK(tagLength(huge.data(), 9) == 0);
        const Bytes ext = tag({ Bytes{ 0x7f, 0x7f, 0x7f, 0x7f } }, 4, 0x40); (void)parse(ext);
        Bytes foot = tag({ frame("TIT2", text("F")) }, 4, 0x10);
        CHECK(tagLength(foot.data(), foot.size()) == foot.size() + 10);
    }
    // ── Choosing inside one segment ──
    const Fields time{}, abba{ "Waterloo", "ABBA" }, joga{ "Joga", "Bjork" }, live{ "LIVE", "" };
    CHECK_EQ(chosen({ time }), "");
    CHECK_EQ(chosen({ time, abba }), "ABBA - Waterloo");
    CHECK_EQ(chosen({ abba, time }), "ABBA - Waterloo");             // an empty later tag clears nothing
    CHECK_EQ(chosen({ time, abba, joga }), "Bjork - Joga");          // later song wins
    CHECK_EQ(chosen({ abba, live }), "ABBA - Waterloo");             // LAST would be wrong here
    CHECK_EQ(chosen({ live, abba }), "ABBA - Waterloo");
    CHECK_EQ(chosen({ abba, { "On Air", "Z100" } }), "ABBA - Waterloo");
    CHECK_EQ(chosen({ abba, { "Station promo", "" } }), "ABBA - Waterloo");  // bare title loses to a full song
    CHECK_EQ(chosen({ { "Waterloo", "" }, { "", "ABBA" } }), "ABBA - Waterloo");   // split, either order
    CHECK_EQ(chosen({ { "", "ABBA" }, { "Waterloo", "" } }), "ABBA - Waterloo");
    CHECK_EQ(chosen({ { "Waterloo", "Unknown Artist" } }), "Waterloo");
    CHECK_EQ(chosen({ { "Lightning Crashes", "Live" } }), "Live - Lightning Crashes");
    CHECK_EQ(chosen({ { "Live Forever", "Oasis" }, live }), "Oasis - Live Forever");
    CHECK_EQ(chosen({ { "  Waterloo ", "   " } }), "Waterloo");
    CHECK(choose({ live }).kind == Pick::Generic);
    CHECK(choose({ { "[Live]", "" } }).kind == Pick::Generic);
    CHECK(choose({ { "---", "" } }).kind == Pick::Generic);
    CHECK(choose({ { "Live", "Cardi B" } }).kind == Pick::Ambiguous);
    CHECK(choose({ { "", "ABBA" } }).kind == Pick::Ambiguous);
    CHECK(choose({ { "", "Unknown Artist" } }).kind == Pick::None);

    // ── Holding across segments ──
    const Pick none, gen = choose({ live }), s1 = song("ABBA", "Waterloo"), s2 = song("Bjork", "Joga");
    {
        LabelHold h;
        CHECK(!h.offer(none)); CHECK_EQ(h.label(), "");
        CHECK(h.offer(gen));   CHECK_EQ(h.label(), "LIVE");          // nothing better to lose
        CHECK(h.offer(s1));    CHECK_EQ(h.label(), "ABBA - Waterloo");
        CHECK(!h.offer(s1));                                         // repeated: no change reported
        CHECK(!h.offer(gen));  CHECK_EQ(h.label(), "ABBA - Waterloo");  // one stray LIVE does not blank it
        CHECK(!h.offer(s1));   CHECK(!h.offer(gen));                 // alternating never gets there
        CHECK_EQ(h.label(), "ABBA - Waterloo");
        CHECK(!h.offer(none)); CHECK_EQ(h.label(), "ABBA - Waterloo");  // silence confirms no plain LIVE
        CHECK(h.offer(gen));   CHECK_EQ(h.label(), "LIVE");          // the second one does end the track
        CHECK(h.offer(s1));    CHECK_EQ(h.label(), "ABBA - Waterloo");  // the same song returns
        CHECK(h.offer(s2));    CHECK_EQ(h.label(), "Bjork - Joga");
        CHECK(!h.offer(choose({ { "Joga", "" } }))); CHECK_EQ(h.label(), "Bjork - Joga");  // artist not stripped
        CHECK(h.offer(choose({ { "News", "" } })));  CHECK_EQ(h.label(), "News");
        h.reset(); CHECK_EQ(h.label(), "");
    }
    {   // A real song that happens to be called "Live", sent once only
        LabelHold h; h.offer(s1);
        CHECK(!h.offer(song("Cardi B", "Live"))); CHECK_EQ(h.label(), "ABBA - Waterloo");
        CHECK(h.offer(none));                     CHECK_EQ(h.label(), "Cardi B - Live");
        h.offer(s1); h.offer(song("Cardi B", "Live")); h.offer(s2);
        CHECK(!h.offer(none)); CHECK_EQ(h.label(), "Bjork - Joga");  // contradicted: dropped for good
    }
    if (!g_fail) std::printf("ALL PASS\n");
    return g_fail ? 1 : 0;
}
