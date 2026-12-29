// The function keys as terminals send them, through curses itself: each arrives as one
// key, whatever TERM says, and Esc and typed characters stay what they were.

#include "FunctionKeys.h"
#include "TextInput.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <term.h>
#include <unistd.h>
#include <vector>

static int g_fail = 0;
static const char* g_term = "";

static std::string show(const std::vector<int>& k) {
    std::string s;
    for (int c : k) { const char* n = keyname(c); s += n ? n : "?"; s += ' '; }
    return s;
}
static void check(bool ok, const std::string& what, const std::vector<int>& got) {
    if (ok) return;
    ++g_fail;
    std::printf("FAIL TERM=%s %s: got %s\n", g_term, what.c_str(), show(got).c_str());
}

struct Term {
    int in[2]; FILE *r = nullptr, *w = nullptr; SCREEN* s = nullptr;
    explicit Term(const char* name) {
        g_term = name;
        // Asked first: newterm() leaks when there is no such definition.
        int err = 0;
        if (pipe(in) != 0 || setupterm(name, 1, &err) != OK) return;
        del_curterm(cur_term);
        r = fdopen(in[0], "r"); w = std::fopen("/dev/null", "w");
        s = newterm(name, w, r);
        if (!s) return;
        set_term(s); cbreak(); noecho(); keypad(stdscr, TRUE); timeout(1); set_escdelay(25);
    }
    ~Term() { if (s) { endwin(); delscreen(s); } if (r) std::fclose(r); if (w) std::fclose(w); close(in[1]); }
    std::vector<int> send(const std::string& b) {
        std::vector<int> k;
        if (write(in[1], b.data(), b.size()) != (ssize_t)b.size()) return k;
        for (int c; (c = getch()) != ERR; ) k.push_back(c);
        return k;
    }
};

static std::string esc(const std::string& s) { return "Esc " + s.substr(1); }

int main() {
    // Shift+F1 and Shift+F2 of PuTTY are F11 and F12, so F1 to F20 is all there is.
    std::vector<std::pair<std::string, int>> keys;
    fnkeys::each([&](const std::string& s, int f) { keys.push_back({s, f}); });
    if (keys.size() != 29) { ++g_fail; std::printf("FAIL %zu sequences\n", keys.size()); }

    int terms = 0;
    for (const char* name : {"xterm", "xterm-256color", "linux", "tmux-256color", "screen",
                             "screen-256color", "vt220", "rxvt", "putty", "putty-256color"}) {
        std::vector<std::vector<int>> before;                     // plain curses
        std::vector<std::string> own = {"\033[A", "\033OA", "\033[D", "\033OD", "\033OC", "\033OH",
            "\033[1~", "\033[3~", "\033[4~", "\033[5~", "\033[6~", "\033[Z", "\033[1;2Q", "\033[M", "\033[I", "\033[O"};
        {
            Term t(name);
            if (!t.s) { std::printf("no definition of %s here\n", name); continue; }
            for (const auto& k : own)  before.push_back(t.send(k));
            for (const auto& k : keys) before.push_back(t.send(k.first));
        }
        Term t(name);
        fnkeys::define();
        ++terms;
        size_t i = 0;
        for (const auto& k : own) { auto g = t.send(k); check(g == before[i++], esc(k) + " changed", g); }
        for (const auto& [seq, f] : keys) {
            const auto was = before[i++], g = t.send(seq);
            // One key; and where the terminal type defines the sequence, the key it says.
            check(g.size() == 1 && g[0] > 0xFF, esc(seq) + " is not one key", g);
            if (was.size() == 1) check(g == was, esc(seq) + " lost its own meaning", g);
            else check(g == std::vector<int>{KEY_F(f)}, esc(seq) + " is not F" + std::to_string(f), g);
            textin::Decoder d;                                    // in a text field: no text
            for (int c : g) if (!d.feed(c).empty()) check(false, esc(seq) + " types something", g);
        }

        // Esc alone comes at once, not after a second.
        const auto t0 = std::chrono::steady_clock::now();
        if (write(t.in[1], "\033", 1) == 1) {
            const int c = getch();
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            check(c == 27, "Esc", {c});
            if (ms > 500) { ++g_fail; std::printf("FAIL TERM=%s Esc took %lld ms\n", name, (long long)ms); }
        }
        // Esc and then a typed key are two keys, also for the characters of a sequence.
        for (char c : std::string("[O1~A")) {
            auto a = t.send("\033"), b = t.send(std::string(1, c));
            check(a == std::vector<int>{27} && b == std::vector<int>{c}, std::string("Esc, then ") + c, b);
        }
        // Typed text arrives character by character.
        const std::string text = "a(b)#c [11~ [[A OP ~";
        check(t.send(text) == std::vector<int>(text.begin(), text.end()), "typed text", {});
    }
    if (terms < 2) { ++g_fail; std::printf("FAIL only %d terminal types\n", terms); }
    std::printf("%d terminal types\n", terms);
    if (g_fail) { std::printf("%d failure(s)\n", g_fail); return 1; }
    std::puts("function_keys_test: all checks passed");
    return 0;
}
