// The keys as terminals send them, through curses itself. Whatever TERM says: a sequence
// is one key or none, never the characters it is made of, because those are shortcuts.
// Esc and typed characters stay what they were.

#include "TerminalKeys.h"
#include "TextInput.h"
#include <chrono>
#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <term.h>
#include <unistd.h>
#include <vector>

using Keys = std::vector<int>;
static int g_fail = 0;
static const char* g_term = "";

static std::string show(const Keys& k) {
    std::string s;
    for (int c : k) { const char* n = keyname(c); s += n ? n : "?"; s += ' '; }
    return s;
}
static std::string esc(const std::string& s) {
    std::string o;
    for (char c : s) o += c == 27 ? std::string("Esc ") : std::string(1, c);
    return o;
}
static void check(bool ok, const std::string& what, const Keys& got) {
    if (ok) return;
    ++g_fail;
    std::printf("FAIL TERM=%s %s: got %s\n", g_term, what.c_str(), show(got).c_str());
}

struct Term {
    int in[2] = {-1, -1}; FILE *r = nullptr, *w = nullptr; SCREEN* s = nullptr;
    bool plain;                                                   // curses alone
    termkeys::Reader reader;
    Term(const char* name, bool p) : plain(p) {
        g_term = name;
        // Asked first: newterm() leaks when there is no such definition.
        int err = 0;
        if (setupterm(name, 1, &err) != OK || pipe(in) != 0) return;
        del_curterm(cur_term);
        r = fdopen(in[0], "r"); w = std::fopen("/dev/null", "w");
        s = newterm(name, w, r);
        if (!s) return;
        set_term(s); cbreak(); noecho(); keypad(stdscr, TRUE); meta(stdscr, TRUE); timeout(0); set_escdelay(25);
        if (!plain) termkeys::define();
    }
    ~Term() { if (s) { endwin(); delscreen(s); } if (r) std::fclose(r); if (w) std::fclose(w); if (in[1] >= 0) close(in[1]); }
    int key() {
        const auto next = [](int ms) { timeout(ms); const int c = getch(); timeout(0); return c; };
        return plain ? getch() : reader.read(next, ERR);
    }
    void put(const std::string& b) { if (write(in[1], b.data(), b.size()) != (ssize_t)b.size()) std::abort(); }
    Keys send(const std::string& b) {
        put(b);
        Keys k;
        // ERR can also be a sequence that was dropped, with more behind it.
        for (int none = 0; none < 2; ) { const int c = key(); if (c == ERR) ++none; else { k.push_back(c); none = 0; } }
        return k;
    }
};

int main() {
    if (!std::setlocale(LC_ALL, "C.UTF-8")) std::puts("no UTF-8 locale here");
    std::vector<std::pair<std::string, int>> named;
    termkeys::each([&](const std::string& s, int key) { named.push_back({s, key}); });

    // What else the supported terminals send: keys with Shift, Alt and Ctrl, the keypad,
    // rxvt's own forms, the modes of PuTTY that are left out, and answers to questions.
    const std::string E = "\033";
    std::vector<std::string> other;
    for (char m = '2'; m <= '8'; ++m) {
        for (char c : std::string("ABCDFHPQRS")) other.push_back(E + "[1;" + m + c);
        for (const char* n : {"2", "3", "5", "6", "15", "17", "18", "19", "20", "21", "23", "24"}) other.push_back(E + "[" + n + ";" + m + "~");
    }
    for (char c : std::string("jklmnopqrstuvwxyMXEabcd")) other.push_back(E + "O" + c);
    for (char c = 'A'; c <= '['; ++c) other.push_back(E + "O" + c);
    for (char c = 'E'; c <= 'Z'; ++c) if (c != 'M') other.push_back(E + "[" + c);
    for (const char* s : {"[a", "[b", "[c", "[d", "[7$", "[7^", "[8@", "[3^", "[2~", "[3~", "[5~", "[6~", "[Z", "[I", "[O", "[M #!", "[<0;10;5M", "[<0;10;5m",
                          "[?1;2c", "[>0;276;0c", "[24;80R", "[200~", "[201~", "[99;5u", "[27;5;99~", "[0n",
                          "]11;rgb:0000/0000/0000\033\\", "]11;rgb:cccc/ssss/zzzz\007", "P1+r436f=323536\033\\"}) other.push_back(E + s);
    std::erase_if(other, [&](const std::string& s) { for (const auto& n : named) if (n.first == s) return true; return false; });

    int terms = 0;
    size_t sent = 0, pieces = 0;
    for (const char* name : {"xterm", "xterm-256color", "linux", "tmux-256color", "screen",
                             "screen-256color", "vt220", "rxvt", "putty", "putty-256color"}) {
        std::vector<Keys> was_named, was_other;
        {
            Term t(name, true);
            if (!t.s) { std::printf("no definition of %s here\n", name); continue; }
            for (const auto& k : named) was_named.push_back(t.send(k.first));
            for (const auto& k : other) was_other.push_back(t.send(k));
        }
        Term t(name, false);
        ++terms;
        auto noText = [&](const std::string& seq, const Keys& g) {
            textin::Decoder d;
            for (int c : g) if (!d.feed(c).empty()) check(false, esc(seq) + " types something", g);
        };
        for (size_t i = 0; i < named.size(); ++i) {
            const auto& [seq, key] = named[i];
            const Keys g = t.send(seq);
            // The key it is; and where the terminal type defines the sequence, what it says.
            check(g == (was_named[i].size() == 1 ? was_named[i] : Keys{key}), esc(seq), g);
            noText(seq, g);
        }
        for (size_t i = 0; i < other.size(); ++i) {
            const Keys g = t.send(other[i]);
            ++sent;
            if (was_other[i].size() == 1) check(g == was_other[i], esc(other[i]) + " lost its own meaning", g);
            else { ++pieces; check(g.empty(), esc(other[i]) + " is not dropped", g); }
            noText(other[i], g);
            check(t.send("x") == Keys{'x'}, "x after " + esc(other[i]), {});
        }

        // Esc alone comes at once, not after a second.
        const auto t0 = std::chrono::steady_clock::now();
        t.put(E);
        const int c = t.key();
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        check(c == 27, "Esc", {c});
        if (ms > 300) { ++g_fail; std::printf("FAIL TERM=%s Esc took %lld ms\n", name, (long long)ms); }
        // Esc and then a typed key are two keys, also for the characters of a sequence.
        for (char k : std::string("[O1~Ac]")) {
            const Keys a = t.send(E), b = t.send(std::string(1, k));
            check(a == Keys{27} && b == Keys{k}, std::string("Esc, then ") + k, b);
        }
        // Esc is never lost: twice, with a key that came with it, and with Alt.
        check(t.send(E + E) == Keys{27, 27}, "Esc Esc", {});
        check(t.send(E + "\n") == Keys{27, '\n'}, "Esc Enter", t.send(E + "\n"));
        for (char k : std::string("acnqs[]OP1~")) check(t.send(E + k) == Keys{27}, std::string("Alt+") + k, t.send(E + k));
        { const Keys g = t.send(E + E + "[C"); check(g.size() == 2 && g[0] == 27 && g[1] > 0xFF, "Alt+Right of PuTTY", g); }
        // Typed text arrives character by character, and in pieces of UTF-8.
        const std::string text = "a(b)#c [11~ [[A [C OP ~";
        check(t.send(text) == Keys(text.begin(), text.end()), "typed text", {});
        { textin::Decoder d; std::string o; for (int k : t.send("\xC3\xA9#")) o += d.feed(k); check(o == "\xC3\xA9#", "typed UTF-8", t.send("\xC3\xA9")); }
        // A sequence that ends late is still not text.
        t.put(E + "[1;5");
        const Keys cut = {t.key()};
        check(cut == Keys{ERR}, "a sequence cut off", cut);
    }
    if (terms < 2) { ++g_fail; std::printf("FAIL only %d terminal types\n", terms); }
    std::printf("%d terminal types, %zu named and %zu other sequences, %zu of these unknown to curses\n",
                terms, named.size(), sent / (terms ? terms : 1), pieces);
    if (g_fail) { std::printf("%d failure(s)\n", g_fail); return 1; }
    std::puts("terminal_keys_test: all checks passed");
    return 0;
}
