// The ? pane against the code it describes. Reads the key tests out of
// UIManager.cpp: a key that does something must be explained, and the pane must not
// explain a key that does nothing.

#include "HelpKeys.h"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static std::string name(std::string t) {
    static const std::pair<const char*, const char*> named[] = {
        {"' '", "Space"}, {"'\\t'", "Tab"}, {"'\\n'", "Enter"}, {"'\\r'", "Enter"},
        {"KEY_ENTER", "Enter"}, {"27", "Esc"}, {"'\\\\'", "\\"}, {"KEY_DC", "Del"},
        {"KEY_UP", "Up"}, {"KEY_DOWN", "Down"}, {"KEY_LEFT", "Left"}, {"KEY_RIGHT", "Right"},
        {"KEY_NPAGE", "PgDn"}, {"KEY_PPAGE", "PgUp"}, {"KEY_HOME", "Home"}, {"KEY_END", "End"},
        {"ALT_ENTER", "Alt+Enter"}, {"ALT_PADENTER", "Alt+Enter"}, {"'''", "'"},
    };
    for (const auto& n : named) if (t == n.first) return n.second;
    if (t.rfind("KEY_F(", 0) == 0) return "F" + t.substr(6, t.size() - 7);
    if (t.size() == 3 && t[0] == '\'') return t.substr(1, 1);
    if (!t.empty() && isdigit((unsigned char)t[0])) return std::string("^") + (char)(64 + std::stoi(t));
    return "?? " + t;
}

int main() {
    std::ifstream f(UIMANAGER_CPP, std::ios::binary);
    std::stringstream ss; ss << f.rdbuf();
    std::string src = ss.str(), line;
    src.erase(std::remove(src.begin(), src.end(), '\r'), src.end());

    // From the first plain shortcut (everything above it belongs to dialogs and the
    // tag editor) to the end of the function.
    const size_t fn    = src.find("void UIManager::handleInput(int ch) {");
    const size_t start = src.find("handleTagEditInput(ch);", fn);
    const size_t end   = src.find("\n}\n", start);
    CHECK(fn != std::string::npos && start != std::string::npos && end != std::string::npos);

    std::set<std::string> used = {"^L"};        // handled in run(), before the dispatch
    CHECK(src.find("ch == 12)") != std::string::npos);
    const std::regex token(R"((?:case|ch ==) ('(?:\\.|[^'])'|KEY_F\(\d+\)|KEY_\w+|ALT_\w+|\d+))");
    std::istringstream in(src.substr(start, end - start));
    bool global = false;                        // inside the last switch of the function
    int  switches = 0;
    while (std::getline(in, line)) {
        if (line.rfind("    switch (ch) {", 0) == 0) { global = true; ++switches; }
        const bool pre = line.rfind("    if (ch == ", 0) == 0;
        if (!pre && !(global && line.rfind("        case ", 0) == 0)) continue;
        if (const size_t c = line.find("//"); c != std::string::npos && line.find("'/'") == std::string::npos)
            line.resize(c);
        for (std::sregex_iterator it(line.begin(), line.end(), token), e; it != e; ++it)
            used.insert(name((*it)[1]));
    }
    CHECK(switches == 1);
    CHECK(used.size() > 80);

    std::set<std::string> told;
    for (const helpkeys::Entry& e : helpkeys::kEntries) {
        std::istringstream c(e.codes);
        for (std::string k; c >> k; ) told.insert(k);
    }
    for (const auto& k : used) if (!told.count(k)) { ++g_fail; std::printf("FAIL no help for %s\n", k.c_str()); }
    for (const auto& k : told) if (!used.count(k)) { ++g_fail; std::printf("FAIL help for a dead key %s\n", k.c_str()); }

    // Every word is readable at every pane width; nothing touches the border.
    for (int cols = 20; cols <= 200; ++cols) {
        const auto lines = helpkeys::lines(cols, true);
        std::string shown, want;
        for (const auto& l : lines) {
            if (l.section) { want += l.key; shown += l.key; continue; }
            CHECK(4 + l.key.size() < (size_t)helpkeys::textColumn(cols));
            if (cols >= 30) CHECK(helpkeys::textColumn(cols) + (int)l.text.size() <= cols - 3);
            CHECK(l.text.empty() || l.text.back() != ' ');
        }
        // Rejoin the wrapped text without spaces and compare.
        shown.clear(); want.clear();
        for (const auto& l : lines) shown += l.section ? l.key : l.text;
        for (const auto& e : helpkeys::kEntries) want += e.text;
        auto squeeze = [](std::string& s) { s.erase(std::remove(s.begin(), s.end(), ' '), s.end()); };
        squeeze(shown); squeeze(want);
        CHECK(shown == want);
    }
    // The fullscreen key belongs to the Windows window only.
    for (const auto& l : helpkeys::lines(100, false)) CHECK(l.key != "Alt+Enter");
    // Ctrl+P is listed as a diagnostic, not as a feature.
    std::string section, where;
    for (const auto& e : helpkeys::kEntries) {
        if (!e.key) section = e.text;
        else if (std::string(e.key) == "Ctrl+P") where = section;
    }
    CHECK(where == "Diagnostics");

    if (g_fail) { std::printf("%d FAILED\n", g_fail); return 1; }
    std::printf("ok: %d keys\n", (int)used.size());
    return 0;
}
