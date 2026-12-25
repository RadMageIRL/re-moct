// radio_text_test: titles without a declared encoding come out as clean UTF-8.
#include "RadioText.h"
#include <cstdio>
#include <random>
static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %d  %s\n", __LINE__, #c); } } while (0)
int main() {
    for (const char* s : {"", "Sia - Unstoppable", "Björk - Jóga", "Кино - Группа крови", "宇多田ヒカル - 花束を君に", "방탄소년단 - 봄날", "فيروز - نسّم علينا الهوى",
                          "Θεοδωράκης - Ζορμπάς", "Motörhead – Ace of Spades", "P!nk - Try 🎸", " Two  Spaces ", "ß", "a\xC2\xA0""b"})
        CHECK(radioText(s) == s);                                                   // valid text is not touched
    CHECK(radioText("Bj\xF6rk - J\xF3ga") == "Björk - Jóga");                       // Latin-1
    CHECK(radioText("Mot\xF6rhead \x96 Ace") == "Motörhead – Ace");                 // Windows-1252
    CHECK(radioText("Beyonc\xE9") == "Beyoncé"); CHECK(radioText("\xC9ric") == "Éric"); CHECK(radioText("\xE9") == "é");
    CHECK(radioText("Sigur R\xF3s - \xC1g\xE6tis byrjun") == "Sigur Rós - Ágætis byrjun");
    CHECK(radioText("Кино - Группа кров\xD0") == "Кино - Группа кров");              // cut inside a character
    CHECK(radioText("花束\xE3\x82") == "花束"); CHECK(radioText("Björk 🎸\xF0\x9F\x8E") == "Björk 🎸");
    CHECK(radioText("Кино \xFF Группа") == "Кино \xEF\xBF\xBD Группа");              // damage in UTF-8 does not turn the rest into Latin-1
    CHECK(radioText("\xED\xA0\x80") != "\xED\xA0\x80");                             // surrogates and overlong forms are not UTF-8
    CHECK(radioText("\xC0\x80") != "\xC0\x80");
    CHECK(radioText("A\x1B[2JB") == "A [2JB"); CHECK(radioText("A\r\nB") == "A B"); CHECK(radioText("Title\n") == "Title"); CHECK(radioText("A\xC2\x9B""2JB") == "A2JB"); CHECK(radioText("A\x7F""B") == "A B");
    std::mt19937 r(9);
    for (int i = 0; i < 200000; ++i) { std::string s(r() % 24, 0); for (char& c : s) c = (char)(i & 1 ? r() : (r() % 4 ? 'a' + r() % 26 : 0x80 + r() % 128)); const std::string t = radioText(s);
        if (!isValidUtf8(t) || radioText(t) != t) { CHECK(!"always valid, and stable"); break; } }
    CHECK(looksLikeRealTrack("Björk", "Jóga")); CHECK(looksLikeRealTrack("宇多田ヒカル", "花束を君に"));
    CHECK(!looksLikeRealTrack("title=\"X\",artist=\"Y\",url=\"song_spot=\\\"M\\\"", "text=\"X\"")); CHECK(!looksLikeRealTrack("Ad", "x spotInstanceId=\"-1\""));
    CHECK(looksLikeRealTrack("Context", "Subtext")); CHECK(!looksLikeRealTrack("Spot Block End", "x"));
    CHECK(hasDamagedText("Bj\xEF\xBF\xBDrk")); CHECK(!hasDamagedText("Björk"));
    std::printf(g_fail ? "radio_text_test: %d FAILURE(S)\n" : "radio_text_test: ALL PASS\n", g_fail); return g_fail != 0;
}
