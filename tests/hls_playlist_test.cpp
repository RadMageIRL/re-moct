// hls_playlist_test: the tags of a media playlist, the choice in a master playlist, and the
// decryption that METHOD=AES-128 needs, against the published vectors.
#include "HlsPlaylist.h"
#include <cstdio>
#include <random>
static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %d  %s\n", __LINE__, #c); } } while (0)
using Bytes = std::vector<uint8_t>;
static Bytes hex(const char* s) { Bytes b; for (; s[0] && s[1]; s += 2) { unsigned v = 0; std::sscanf(s, "%2x", &v); b.push_back((uint8_t)v); } return b; }
static aes::Block block(const char* s) { aes::Block b{}; const Bytes h = hex(s); std::copy(h.begin(), h.end(), b.begin()); return b; }
int main() {
    // SP 800-38A F.2.2, CBC-AES128: four blocks, and the padding block that OpenSSL puts behind them.
    const aes::Block key = block("2b7e151628aed2a6abf7158809cf4f3c"), iv = block("000102030405060708090a0b0c0d0e0f");
    const Bytes plain = hex("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e5130c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710");
    const Bytes cipher = hex("7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b273bed6b8e3c1743b7116e69e222295163ff1caa1681fac09120eca307586e1a7" "8cb82807230e1321d3fae00d18cc2012");
    { Bytes d = cipher; CHECK(aes::cbcDecrypt(d, key, iv)); CHECK(d == plain); }
    { Bytes d = hex("69c4e0d86a7b0430d8cdb78070b4c55a"); CHECK(!aes::cbcDecrypt(d, block("000102030405060708090a0b0c0d0e0f"), aes::Block{})); CHECK(d == hex("00112233445566778899aabbccddeeff")); }   // FIPS 197 C.1; its text has no padding
    { Bytes d = cipher; aes::Block k = key; k[7] ^= 1; CHECK(!aes::cbcDecrypt(d, k, iv)); }        // the wrong key
    { Bytes d(cipher.begin(), cipher.end() - 1); CHECK(!aes::cbcDecrypt(d, key, iv)); CHECK(d == plain); }     // cut short: what is there is still right
    { Bytes d(5, 1); CHECK(!aes::cbcDecrypt(d, key, iv)); CHECK(d.empty()); Bytes e; CHECK(!aes::cbcDecrypt(e, key, iv)); }
    { aes::Block k = key; aes::wipe(k.data(), k.size()); CHECK(k == aes::Block{}); }

    CHECK(hls::attr("#EXT-X-KEY:METHOD=AES-128,URI=\"http://a/k?x=1,2&METHOD=b\",IV=0x1", "IV") == "0x1");
    CHECK(hls::attr("#EXT-X-KEY:METHOD=AES-128,URI=\"http://a/k?x=1,2&METHOD=b\",IV=0x1", "URI") == "http://a/k?x=1,2&METHOD=b");
    CHECK(hls::attr("#EXT-X-KEY:URI=\"a\", METHOD=NONE", "METHOD") == "NONE"); CHECK(hls::attr("#X:AB=1", "B").empty()); CHECK(hls::attr("#X:", "B").empty()); CHECK(hls::attr("#X:B=\"open", "B") == "open");
    aes::Block b{}; CHECK(hls::parseIv("0x000102030405060708090a0B0c0d0e0f", b) && b == iv); CHECK(hls::parseIv("0X1f", b) && b[15] == 0x1f && b[14] == 0); CHECK(!hls::parseIv("1f", b)); CHECK(!hls::parseIv("0x", b)); CHECK(!hls::parseIv("0xg0", b)); CHECK(!hls::parseIv("0x000102030405060708090a0b0c0d0e0f00", b));
    { const aes::Block n = hls::ivFor(hls::Key{}, 0x0102030405ull); CHECK(n[15] == 5 && n[11] == 1 && n[10] == 0 && n[0] == 0); }

    // Keys: rotation, NONE, and each segment with what stands in front of it.
    const std::string m = "#EXTM3U\r\n#EXT-X-MEDIA-SEQUENCE:7\r\n#EXTINF:2,\r\na.ts\r\n"
        "#EXT-X-KEY:METHOD=AES-128,URI=\"k1\",IV=0x0000000000000000000000000000000A\r\n#EXTINF:2,\r\nb.ts\r\n"
        "#EXT-X-DISCONTINUITY\r\n#EXT-X-KEY:METHOD=AES-128,URI=\"k2\"\r\n#EXTINF:2,\r\nc.ts\r\n"
        "#EXT-X-GAP\r\n#EXTINF:2,\r\nd.ts\r\n#EXT-X-KEY:METHOD=NONE\r\ne.ts\r\n";
    auto s = hls::segments(m, 7); CHECK(s.size() == 5);
    if (s.size() == 5) {
        CHECK(!s[0].key.aes && s[0].key.locked.empty() && s[0].seq == 7 && !s[0].fresh);
        CHECK(s[1].key.aes && s[1].key.uri == "k1" && s[1].key.has_iv && hls::ivFor(s[1].key, s[1].seq)[15] == 10);
        CHECK(s[2].key.uri == "k2" && !s[2].key.has_iv && hls::ivFor(s[2].key, s[2].seq)[15] == 9 && s[2].fresh && !s[2].gap);
        CHECK(s[3].gap && !s[3].fresh && s[3].key.uri == "k2"); CHECK(!s[4].key.aes && s[4].key.locked.empty() && s[4].seq == 11 && !s[4].gap); }
    // Methods that need a licence. A key of another format beside an open one does not matter.
    s = hls::segments("#EXT-X-KEY:METHOD=SAMPLE-AES,URI=\"skd://x\",KEYFORMAT=\"com.apple.streamingkeydelivery\"\na\n", 0); CHECK(s.size() == 1 && !s[0].key.aes && s[0].key.locked == "SAMPLE-AES" && s[0].key.licence);
    s = hls::segments("#EXT-X-KEY:METHOD=SAMPLE-AES,URI=\"k\"\na\n#EXT-X-KEY:METHOD=SAMPLE-AES,URI=\"skd://k\"\nb\n", 0); CHECK(!s[0].key.aes && s[0].key.locked == "SAMPLE-AES" && !s[0].key.licence && s[1].key.licence);
    for (const char* f : {"com.apple.streamingkeydelivery", "urn:uuid:EDEF8BA9-79D6-4ACE-A3C8-27DCD51D21ED", "com.microsoft.playready", "com.widevine"}) CHECK(hls::segments(std::string("#EXT-X-KEY:METHOD=SAMPLE-AES-CTR,URI=\"k\",KEYFORMAT=\"") + f + "\"\na\n", 0)[0].key.licence);
    s = hls::segments("#EXT-X-KEY:METHOD=EXAMPLE-LOCK,URI=\"k\",KEYFORMAT=\"org.example.lock\"\na\n", 0); CHECK(s[0].key.locked == "EXAMPLE-LOCK" && !s[0].key.licence);   // a system nobody knows here
    s = hls::segments("#EXT-X-KEY:METHOD=AES-128,URI=\"k\",IV=0xNO\na\n#EXT-X-KEY:METHOD=AES-128,URI=\"k\"\nb\n", 4); CHECK(s[0].key.bad_iv && !s[0].key.has_iv && hls::ivFor(s[0].key, 4)[15] == 4 && !s[1].key.bad_iv);
    s = hls::segments("#EXT-X-KEY:METHOD=AES-128,URI=\"k\"\n#EXT-X-KEY:METHOD=SAMPLE-AES-CTR,URI=\"d\",KEYFORMAT=\"urn:uuid:x\"\na\n", 0); CHECK(s[0].key.aes && s[0].key.uri == "k" && s[0].key.locked.empty());
    s = hls::segments("#EXT-X-KEY:METHOD=AES-128,URI=\"k\",KEYFORMAT=\"identity\"\na\n", 0); CHECK(s[0].key.aes);
    s = hls::segments("#EXT-X-KEY:METHOD=AES-128,URI=\"k\",KEYFORMAT=\"com.x\"\na\n", 0); CHECK(!s[0].key.aes && !s[0].key.locked.empty());
    // Initialization sections and byte ranges.
    s = hls::segments("#EXT-X-MAP:URI=\"i.mp4\",BYTERANGE=\"700@0\"\n#EXT-X-BYTERANGE:1000@700\nf.mp4\n#EXT-X-BYTERANGE:500\nf.mp4\n#EXT-X-BYTERANGE:9\ng.mp4\nh.mp4\n#EXT-X-MAP:URI=\"j.mp4\"\nk.mp4\n", 0); CHECK(s.size() == 5);
    if (s.size() == 5) { CHECK(s[0].map.uri == "i.mp4" && s[0].map.range == (hls::Range{0, 700}) && s[0].range == (hls::Range{700, 1000})); CHECK(s[1].range == (hls::Range{1700, 500})); CHECK(s[2].range == (hls::Range{0, 9})); CHECK(s[3].range.len == 0 && s[3].map.uri == "i.mp4"); CHECK(s[4].map.uri == "j.mp4" && s[4].map.range.len == 0); }
    CHECK(hls::segments("", 0).empty()); CHECK(hls::segments("#EXTM3U\n", 0).empty()); CHECK(hls::segments("\n\r\n  \nx", 3).size() == 1);
    // A playlist that would fill the memory gives nothing and says so; a day of short segments is fine.
    { bool big = false; std::string day = "#EXT-X-KEY:METHOD=AES-128,URI=\"https://example.com/key?token=" + std::string(200, 'k') + "\"\n"; for (int i = 0; i < 43200; ++i) day += "#EXTINF:2,\nhttps://example.com/" + std::to_string(i) + ".aac?token=" + std::string(200, 't') + "\n";
      CHECK(hls::segments(day, 0, &big).size() == 43200 && !big);
      for (const std::string& head : {std::string("#EXT-X-MAP:URI=\"") + std::string(100000, 'm') + "\"\n", "#EXT-X-KEY:METHOD=AES-128,URI=\"" + std::string(100000, 'k') + "\"\n", "#EXT-X-KEY:METHOD=" + std::string(100000, 'X') + ",URI=\"k\"\n"}) {
          std::string b = head; for (int i = 0; i < 20000; ++i) b += "a\n"; big = false; CHECK(hls::segments(b, 0, &big).empty() && big); }
      std::string many; for (int i = 0; i < 1000000; ++i) many += "a\n"; big = false; CHECK(hls::segments(many, 0, &big).empty() && big); CHECK(hls::segments("a\n", 0, &big).size() == 1 && !big); }
    // The master playlist.
    CHECK(hls::pickVariant("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1\na.m3u8\n#EXT-X-STREAM-INF:BANDWIDTH=2\nb.m3u8\n") == "a.m3u8");
    CHECK(hls::pickVariant("#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"g\",NAME=\"x\",DEFAULT=NO,URI=\"n.m3u8\"\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"g\",NAME=\"y\",DEFAULT=YES,URI=\"d.m3u8\"\n#EXT-X-MEDIA:TYPE=SUBTITLES,GROUP-ID=\"g\",URI=\"s.m3u8\"\n#EXT-X-STREAM-INF:BANDWIDTH=1,AUDIO=\"g\"\nv.m3u8\n") == "d.m3u8");
    CHECK(hls::pickVariant("#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"g\",NAME=\"x\",DEFAULT=YES\n#EXT-X-STREAM-INF:BANDWIDTH=1,AUDIO=\"g\"\nv.m3u8\n") == "v.m3u8");   // the audio is inside the variant
    CHECK(hls::pickVariant("#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"h\",URI=\"n.m3u8\"\n#EXT-X-STREAM-INF:BANDWIDTH=1,AUDIO=\"g\"\nv.m3u8\n") == "v.m3u8"); CHECK(hls::pickVariant("").empty());
    std::mt19937 rng(5); for (int i = 0; i < 20000; ++i) { std::string x = m; for (int k = 0; k < 6; ++k) { const size_t at = rng() % x.size(); if (rng() % 2) x.erase(at, rng() % 9); else x[at] = (char)rng(); if (x.empty()) x = " "; } (void)hls::segments(x, 1); (void)hls::pickVariant(x); }
    std::printf(g_fail ? "hls_playlist_test: %d FAILURE(S)\n" : "hls_playlist_test: ALL PASS\n", g_fail); return g_fail != 0;
}
