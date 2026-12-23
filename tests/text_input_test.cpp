// Typing, deleting and moving in a text field, as both platforms deliver keys, and
// writing the result into a file's tags.

#include "TextInput.h"
#include "TagWrite.h"
#include "private_temp.h"
#include <mpegfile.h>
#include <id3v2tag.h>
#include <textidentificationframe.h>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

using textin::Decoder;
using textin::Keys;

// U8 literals written out, so the file's own encoding plays no part.
static const std::string kKana  = "\xE3\x81\xB2";                  // hi
static const std::string kVoice = "\xE3\x82\x99";                  // combining voicing mark
static const std::string kHan   = "\xE4\xB8\xAD";
static const std::string kHang  = "\xED\x95\x9C";
static const std::string kCyr   = "\xD0\x96";
static const std::string kUml   = "\xC3\xBC";
static const std::string kAcute = "\xCC\x81";
static const std::string kNote  = "\xF0\x9F\x8E\xB5";

static std::string typeBytes(const std::string& s, Decoder& d) {
    std::string out;
    for (unsigned char c : s) out += d.feed(c);
    return out;
}
static std::string typeCodepoints(const std::string& s, Decoder& d) {
    std::string out; size_t i = 0;
    while (i < s.size()) out += d.feed((int)utf8_next(s, i));
    return out;
}

static void decoder() {
    const std::string all = "Aijkv ~" + kKana + kVoice + kHan + kHang + kCyr + kUml + "e" + kAcute + kNote;
    Decoder b(Keys::Bytes), c(Keys::Codepoint);
    CHECK(typeBytes(all, b) == all);
    CHECK(typeCodepoints(all, c) == all);

    // ncurses: key codes start at 256, broken sequences vanish, the next key works.
    CHECK(b.feed(258).empty());
    CHECK(b.feed(0xE3).empty() && b.feed(0x81).empty() && b.feed('x') == "x");
    CHECK(b.feed(0x81).empty() && b.feed('y') == "y");
    CHECK(b.feed(0xE3).empty() && b.feed(259).empty() && b.feed(0x81).empty() && b.feed(0xB2).empty());
    CHECK(typeBytes("\xC0\xAF", b).empty());                 // overlong
    CHECK(typeBytes("\xED\xA0\x80", b).empty());             // surrogate
    CHECK(typeBytes("\xC2\x85", b).empty());                 // control character
    CHECK(typeBytes(kUml, b) == kUml);
    // PDCursesMod: function keys live in the private use area.
    for (int k : {8, 27, 127, 0x85, 0xEC02, 0xEC07, 0xF8FF, 0xD83C, 0x110000, -1}) CHECK(c.feed(k).empty());
    CHECK(c.feed(0x104) == "\xC4\x84");                      // was a key code in the old range
    CHECK(Decoder(textin::kNativeKeys).feed('i') == "i");
}

static void editing() {
    std::string s; int cur = 0;
    for (const auto& ch : {kKana, kVoice, kHan, std::string("e"), kAcute, kNote}) textin::insert(s, cur, ch);
    CHECK(s == kKana + kVoice + kHan + "e" + kAcute + kNote && cur == (int)s.size());

    textin::left(s, cur); CHECK(cur == (int)(s.size() - kNote.size()));
    textin::left(s, cur); CHECK(s.substr((size_t)cur) == "e" + kAcute + kNote);   // over letter and mark
    textin::right(s, cur); CHECK(s.substr((size_t)cur) == kNote);
    textin::backspace(s, cur); CHECK(s == kKana + kVoice + kHan + "e" + kNote);   // the mark alone
    textin::backspace(s, cur); CHECK(s == kKana + kVoice + kHan + kNote);
    cur = 0; textin::del(s, cur); CHECK(s == kHan + kNote);                        // kana with its mark
    textin::insert(s, cur, "x"); CHECK(s == "x" + kHan + kNote && cur == 1);
    cur = 0; textin::backspace(s, cur); textin::left(s, cur); CHECK(cur == 0 && s.size() == 8);
    cur = 999; textin::del(s, cur); CHECK(cur == 8);
    cur = 2; textin::insert(s, cur, "y"); CHECK(s == "xy" + kHan + kNote);         // cursor inside a character

    std::string full(126, 'a'); cur = 126;
    CHECK(!textin::insert(full, cur, kHan, 128) && full.size() == 126);            // whole or not at all
    CHECK(textin::insert(full, cur, kUml, 128) && full.size() == 128);

    // Anything, in any order: valid after every step, cursor on a character.
    std::srand(7);
    const std::string bits[] = {"a", " ", kKana, kVoice, kHan, kHang, kCyr, kUml, kAcute, kNote};
    for (int run = 0; run < 400; ++run) {
        s = run % 2 ? kKana + kVoice + "abc" + kNote : ""; cur = (int)s.size();
        for (int i = 0; i < 200; ++i) {
            switch (std::rand() % 8) {
                case 0: textin::left(s, cur); break;
                case 1: textin::right(s, cur); break;
                case 2: textin::backspace(s, cur); break;
                case 3: textin::del(s, cur); break;
                default: textin::insert(s, cur, bits[std::rand() % 10], 128);
            }
            const bool ok = isValidUtf8(s) && cur >= 0 && cur <= (int)s.size()
                         && !textin::isTail(s, (size_t)cur) && s.size() <= 128;
            const int cols = 1 + std::rand() % 40;
            const textin::View v = textin::view(s, cur, cols);
            CHECK(ok);
            CHECK(isValidUtf8(v.text) && isValidUtf8(v.under) && dispWidth(v.text) == cols);
            CHECK(v.col >= 0 && v.col < cols);
            if (!ok) return;
        }
    }
    // A short field follows the cursor.
    s = "0123456789"; 
    CHECK(textin::view(s, 10, 5).text == "6789 " && textin::view(s, 10, 5).col == 4);
    CHECK(textin::view(s, 0, 5).text == "01234" && textin::view(s, 0, 5).col == 0);
    CHECK(textin::view(s, 3, 5).under == "3");
    s = "x" + kAcute + "ab";                                 // cursor between letter and mark
    CHECK(textin::view(s, 1, 5).col == 1 && textin::view(s, 1, 5).under == "a");
    CHECK(textin::view(s, 1, 1).col == 0 && textin::view(s, 1, 1).text == "a");
}

// The dialogs come first, then the tag editor, then the first shortcut. In 1.6.3
// two shortcuts stood before the editor and swallowed i and v.
static void order() {
    std::ifstream f(UIMANAGER_CPP, std::ios::binary);
    std::stringstream ss; ss << f.rdbuf();
    const std::string src = ss.str();
    const size_t fn = src.find("void UIManager::handleInput(int ch) {");
    const size_t ed = src.find("handleTagEditInput(ch);", fn);
    const size_t key = src.find("\n    if (ch == ", fn);
    CHECK(fn != std::string::npos && ed != std::string::npos && key != std::string::npos);
    CHECK(ed < key);
}

static std::string slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary); std::stringstream s; s << f.rdbuf(); return s.str();
}

static void saving(const std::string& dir) {
    namespace fs = std::filesystem;
    // International file name as well as content.
    const std::string path = dir + "/" + kKana + kVoice + ".mp3";
#ifdef _WIN32
    const std::wstring np = utf8_to_wide(path);
#else
    const std::string np = path;
#endif
    {
        std::ofstream f(fs::path(np), std::ios::binary);
        std::string frame("\xFF\xFB\x90\x64", 4); frame.resize(417, '\0');
        for (int i = 0; i < 20; ++i) f << frame;
    }
    using TagLib::String;
    auto u = [](const std::string& s) { return String(s, String::UTF8); };
    {   // two artists, a decomposed title, a foreign genre
        TagLib::MPEG::File f(np.c_str(), false);
        auto* t = f.ID3v2Tag(true);
        t->setTitle(u(kKana + kVoice));
        auto* a = new TagLib::ID3v2::TextIdentificationFrame("TPE1", String::UTF16);
        TagLib::StringList two; two.append(u(kHan)); two.append(u(kHang));
        a->setText(two);
        t->addFrame(a);
        t->setAlbum(u(kCyr + kUml));
        t->setGenre(u(kHan));
        t->setYear(1999);
        CHECK(f.save());
    }
    auto read = [&](std::string (&v)[5]) {
        TagLib::FileRef r(np.c_str(), false);
        auto* t = r.tag();
        v[0] = t->title().to8Bit(true); v[1] = t->artist().to8Bit(true);
        v[2] = t->album().to8Bit(true); v[3] = t->genre().to8Bit(true);
        v[4] = std::to_string(t->year());
    };
    auto artists = [&] {
        TagLib::MPEG::File f(np.c_str(), false);
        auto l = f.ID3v2Tag()->frameListMap()["TPE1"];
        return l.isEmpty() ? 0u : (unsigned)static_cast<TagLib::ID3v2::TextIdentificationFrame*>(l.front())->fieldList().size();
    };
    std::string v[5];
    read(v);
    CHECK(v[0] == kKana + kVoice);
    CHECK(artists() == 2);

    // Saving without a change leaves the file alone, byte for byte.
    const std::string before = slurp(path.empty() ? "" : fs::path(np).string());
    CHECK(tagwrite::save(path, v));
    CHECK(slurp(fs::path(np).string()) == before);

    // Editing the title keeps the two artists and everything else.
    int cur = (int)v[0].size();
    textin::insert(v[0], cur, "ijkv" + kNote);
    CHECK(tagwrite::save(path, v));
    std::string w[5]; read(w);
    for (int i = 0; i < 5; ++i) CHECK(w[i] == v[i]);
    CHECK(artists() == 2);

    // Invalid bytes cannot reach the file even if a caller hands them over.
    v[2] = "a\xE3\x81"; v[4] = "20x";
    CHECK(tagwrite::save(path, v));
    read(w);
    CHECK(isValidUtf8(w[2]) && w[4] == "20");
    v[4] = "-3"; CHECK(tagwrite::save(path, v)); read(w); CHECK(w[4] == "20");

    CHECK(!tagwrite::save(dir + "/missing.mp3", v));
}

int main() {
    PrivateTemp tmp;
    decoder();
    editing();
    order();
    saving(tmp.dir.string());
    if (g_fail) { std::printf("%d FAILED\n", g_fail); return 1; }
    std::printf("ok\n");
    return 0;
}
