// hls_id3_label_test - several ID3 tags in front of an HLS segment, end to end.
//
// Part 1, plain HLS: the song is found behind the timestamp tag, a stray LIVE does
// not replace it, damaged and oversized tags cost nothing, and no byte of a complete
// tag reaches the decoder. Part 2, iHeart: the same tags must not touch the label,
// which goes song, blank manifest, next song. The tags name that next song while the
// manifest is still blank; publishing it from there leaves the label on LIVE for good.
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#include "hls_fixture.h"
#include "private_temp.h"
#include "StreamSource.h"

#include <cstdio>
#include <functional>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

using Bytes = std::vector<uint8_t>;
static Bytes operator+(Bytes a, const Bytes& b) { a.insert(a.end(), b.begin(), b.end()); return a; }

// The tag every packed-audio segment starts with: a PRIV frame, no text.
static Bytes timestampTag() {
    const std::string owner = "com.apple.streaming.transportStreamTimestamp";
    Bytes f = { 'P', 'R', 'I', 'V', 0, 0, 0, (uint8_t)(owner.size() + 9), 0, 0 };
    f.insert(f.end(), owner.begin(), owner.end());
    f.insert(f.end(), 9, 0);
    Bytes t = { 'I', 'D', '3', 4, 0, 0, 0, 0, 0, (uint8_t)f.size() };
    return t + f;
}

// iHeart addresses in front of the synthetic origin.
struct IHeartOrigin final : core::IHttp {
    FakeHls in;
    core::HttpResponse fetch(const core::HttpRequest& q) override {
        if (q.url.find("api.iheart.com") != std::string::npos) {
            core::HttpResponse x;
            x.ok = q.url.find("liveStations") != std::string::npos;
            x.status = x.ok ? 200 : 404;
            if (x.ok) x.body = R"({"hits":[{"name":"Fixture FM"}]})";
            return x;
        }
        core::HttpRequest r = q;
        if (q.url.find("/hls.m3u8") != std::string::npos) r.url = FakeHls::MASTER;
        return in.fetch(r);
    }
};

static void plainHls(const Bytes& audio) {
    const Bytes time = timestampTag(), live = makeId3("", "LIVE");
    FakeHls fake;
    fake.seg_audio = audio;
    fake.window_top = 100;
    Bytes manyTimes; for (int i = 0; i < 20; ++i) manyTimes = manyTimes + time;
    Bytes oversized = { 'I', 'D', '3', 4, 0, 0, 0x5f, 0x7f, 0x7f, 0x7f, 'T', 'I', 'T', '2' };

    struct Step { Bytes tags; const char* label; };
    const Step steps[] = {
        { time,                                                "" },
        { time + makeId3("ABBA", "Waterloo"),                  "ABBA - Waterloo" },
        { time + live,                                         "ABBA - Waterloo" },
        { time,                                                "ABBA - Waterloo" },
        { time + time + makeId3("Bjork", "Joga") + live,       "Bjork - Joga" },
        { time + live,                                         "Bjork - Joga" },
        { time + live,                                         "LIVE" },
        { manyTimes + makeId3("Beyond", "The limit"),          "LIVE" },
        { time + oversized,                                    "LIVE" },
        { time + makeId3("", "Title first") + makeId3("Then artist", ""), "Then artist - Title first" },
    };
    uint64_t seq = 100;
    for (const Step& s : steps) fake.tags[++seq] = s.tags;

    core::setHttp(&fake);
    StreamSource ss(core::http());
    CHECK(ss.open(FakeHls::MASTER));
    ss.setEncodedCapture(true);
    Bytes sent; bool discont = false;
    auto pump = [&](int ms, const std::function<bool()>& done) {
        return waitFor(ms, [&] {
            float pcm[1024]; uint8_t raw[8192]; int32_t codec = 0, disc = 0;
            for (int i = 0; i < 8; ++i) ss.readFrames(pcm, 512);
            for (uint32_t n; (n = ss.readEncoded(raw, sizeof raw, &codec, &disc)) > 0;) { sent.insert(sent.end(), raw, raw + n); discont |= disc != 0; }
            return done();
        });
    };
    // The two segments the open primed with, then one new segment at a time.
    CHECK(pump(8000, [&] { return fake.segment_gets >= 2; }));
    for (const Step& s : steps) {
        const int before = fake.segment_gets;
        { std::lock_guard<std::mutex> lk(fake.mtx); ++fake.window_top; }
        CHECK(pump(8000, [&] { return fake.segment_gets > before; }));
        pump(250, [] { return false; });
        if (ss.nowPlaying() != s.label) {
            ++g_fail;
            std::printf("FAIL segment %llu: got \"%s\", want \"%s\"\n", (unsigned long long)fake.window_top, ss.nowPlaying().c_str(), s.label);
        }
    }
    pump(3000, [&] { return false; });
    CHECK(!discont);
    CHECK(fake.segment_gets == 12);
    // Only what the reader leaves to the decoder on purpose may still say ID3: the
    // tags past the limit (13, one of them the song) and the oversized one.
    size_t inAudio = 0, inSent = 0;
    auto count = [](const Bytes& b) { size_t n = 0; for (size_t i = 0; i + 3 <= b.size(); ++i) n += !std::memcmp(&b[i], "ID3", 3); return n; };
    inAudio = count(audio); inSent = count(sent);
    CHECK(inAudio == 0);
    if (inSent != 14) { ++g_fail; std::printf("FAIL %zu ID3 marks reached the decoder, want 14\n", inSent); }
    CHECK(sent.size() > audio.size() * 9);
    ss.close();
    core::setHttp(nullptr);
}

static void iheart(const Bytes& audio) {
    const std::string song  = R"(title="Fixture Title",artist="Fixture Artist",url="song_spot=\"M\"")";
    const std::string next  = R"(title="Next Title",artist="Next Artist",url="song_spot=\"M\"")";
    const std::string blank = R"(title="Spot Block End",artist="",url="length=\"00:00:00\"")";
    IHeartOrigin o;
    o.in.seg_audio = timestampTag() + makeId3("Fixture Artist", "Fixture Title") + audio;
    o.in.extinf = song;
    core::setHttp(&o);
    StreamSource ss(core::http());
    CHECK(ss.open("http://stream.revma.ihrhls.com/zc999999991/hls.m3u8"));
    // Labels wait until their audio is heard, so this part plays in real time.
    const uint32_t t0 = port::tickMs(); uint64_t frames = 0;
    auto playUntil = [&](const std::string& want, int ms) {
        return waitFor(ms, [&] {
            const uint32_t t = port::tickMs() - t0;
            { std::lock_guard<std::mutex> lk(o.in.mtx); o.in.window_top = 103 + t / 2000; }
            float pcm[1024];
            while (frames < (uint64_t)t * 441 / 10) { ss.readFrames(pcm, 512); frames += 512; }
            return ss.nowPlaying() == want;
        });
    };
    auto manifest = [&](const std::string& s) { std::lock_guard<std::mutex> lk(o.in.mtx); o.in.extinf = s; };
    CHECK(playUntil("Fixture Artist - Fixture Title", 15000));
    playUntil("never", 8000);                           // past the start, where a label shows early
    CHECK(ss.nowPlaying() == "Fixture Artist - Fixture Title");
    manifest(blank);
    CHECK(playUntil("Fixture FM - LIVE", 25000));
    { std::lock_guard<std::mutex> lk(o.in.mtx); o.in.seg_audio = timestampTag() + makeId3("Next Artist", "Next Title") + audio; }
    playUntil("never", 6000);
    CHECK(ss.nowPlaying() == "Fixture FM - LIVE");      // the tags already name the next song, and are ignored
    const uint32_t t1 = port::tickMs();
    manifest(next);  CHECK(playUntil("Next Artist - Next Title", 25000));
    CHECK(port::tickMs() - t1 >= 1000);                 // the buffer in front of the listener is seconds long
    ss.close();
    core::setHttp(nullptr);
}

int main() {
    PrivateTemp tmp;                                    // an iHeart station writes the cache
    CHECK(tmp.holds(IHeartRadio::sidecarPath()));
    if (g_fail) return 1;
    const Bytes audio = encodeAdtsSine(2.0, 440.0, 0.5);
    CHECK(audio.size() > 10000);
    plainHls(audio);
    iheart(audio);
    if (!g_fail) std::printf("ALL PASS\n");
    return g_fail ? 1 : 0;
}
