// cpWidth against the renderer that will draw the text: PDCursesMod's own table on
// Windows, the C library's wcwidth on Linux. A difference of one column moves the
// rest of the line, so these must agree for every character the UI is likely to see.

#include "StringUtils.h"
#include <cstdio>

#ifdef _WIN32
extern "C" int PDC_wcwidth(const int32_t ucs);
static int theirs(uint32_t cp) { return PDC_wcwidth((int32_t)cp); }
#else
#include <clocale>
#include <cwchar>
static int theirs(uint32_t cp) { return wcwidth((wchar_t)cp); }
#endif

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

int main() {
#ifndef _WIN32
    if (!std::setlocale(LC_ALL, "C.UTF-8")) { std::printf("no C.UTF-8 locale\n"); return 1; }
#endif
    struct { uint32_t a, b; const char* what; } blocks[] = {
        {0x0020, 0x007E, "ASCII"},            {0x00A0, 0x00AC, "Latin-1"},
        {0x00AE, 0x02FF, "Latin"},            {0x0300, 0x036F, "combining accents"},
        {0x0370, 0x0377, "Greek"},            {0x0400, 0x052F, "Cyrillic"},
        {0x05D0, 0x05EA, "Hebrew"},           {0x064B, 0x065F, "Arabic marks"},
        {0x0E01, 0x0E3A, "Thai"},             {0x1100, 0x11FF, "Hangul jamo"},
        {0x2010, 0x2027, "punctuation"},      {0x2190, 0x21FF, "arrows"},
        {0x2500, 0x25FC, "box drawing"},      {0x2E80, 0x2E99, "CJK radicals"},
        {0x3000, 0x3029, "CJK punctuation"},  {0x3041, 0x3096, "hiragana"},
        {0x3099, 0x309A, "kana voicing"},     {0x309B, 0x30FF, "katakana"},
        {0x3400, 0x4DB5, "CJK A"},            {0x4E00, 0x9FD5, "CJK"},
        {0xAC00, 0xD7A3, "Hangul"},           {0xE000, 0xE0FF, "icons (private use)"},
        {0xF900, 0xFA6D, "CJK compatibility"},{0xFE00, 0xFE0F, "variation selectors"},
        {0xFF01, 0xFF60, "fullwidth"},        {0xFF61, 0xFF9F, "halfwidth katakana"},
        {0x1F300, 0x1F5FF, "pictographs"},    {0x1F600, 0x1F64F, "emoticons"},
        {0x20000, 0x2A6D6, "CJK B"},
    };
    for (const auto& b : blocks) {
        int bad = 0; uint32_t first = 0;
        for (uint32_t cp = b.a; cp <= b.b; ++cp) {
            const int t = theirs(cp);
            if (t < 0) continue;                       // not assigned over there
            if (cpWidth(cp) != t) { if (!bad++) first = cp; }
        }
        if (bad) { ++g_fail; std::printf("FAIL %s: %d differ, first U+%04X ours %d theirs %d\n",
                                         b.what, bad, first, cpWidth(first), theirs(first)); }
    }
    for (uint32_t cp : {0x2B50u, 0x2728u, 0x1F3B5u}) CHECK(cpWidth(cp) == 2);   // star, sparkles, note

    // U+30CF + U+309A (ha + voicing mark) is one glyph in two columns.
    CHECK(dispWidth("\xE3\x83\x8F\xE3\x82\x9A") == 2);
    CHECK(dispWidth("e\xCC\x81") == 1);

    // Cutting and scrolling keep a mark with its letter and the width exact.
    const std::string s = "\xE3\x83\x8F\xE3\x82\x9A" "ab" "\xE3\x83\x8F\xE3\x82\x9A" "e\xCC\x81z";
    for (int cols = 1; cols <= 12; ++cols) {
        CHECK(dispWidth(padToWidth(s, cols)) == cols);
        CHECK(isValidUtf8(padToWidth(s, cols)));
        for (int off = 0; off < 40; ++off) {
            const std::string v = scrollToWidth(s, cols, off);
            CHECK(dispWidth(v) == cols);
            CHECK(isValidUtf8(v));
            size_t i = 0;
            CHECK(cpWidth(utf8_next(v, i)) != 0);      // never starts with a loose mark
        }
    }
    CHECK(truncateToWidth("e\xCC\x81x", 1) == "e\xCC\x81");
    CHECK(scrollToWidth("abcde\xCC\x81" "fgh", 5, 0) == "abcde\xCC\x81");   // mark on the last cell kept

    if (g_fail) { std::printf("%d FAILED\n", g_fail); return 1; }
    std::printf("ok\n");
    return 0;
}
