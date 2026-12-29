#pragma once
// ─── Keys as a terminal sends them ───────────────────────────────────────────
// A terminal sends one Esc sequence for a function key, an arrow or a key with Ctrl, and
// curses knows those of the terminal type (TERM). Of any other it hands over each byte as
// a key of its own, and here nearly every character is a shortcut: Ctrl+Right of PuTTY was
// Esc, [ and C, which closed a pane, sought back and cleared the playlist.
//
//   define()  names the sequences that terminals send although their type does not say so.
//   Reader    drops every other sequence whole.

#include "CursesSeam.h"
#include <string>

namespace termkeys {

// Every sequence with its key: add("\033[12~", KEY_F(2)) and so on.
//
// F1 to F20 as PuTTY sends them in its modes "ESC[n~", "Linux", "VT400" and "Xterm". Not
// "SCO", whose F1 and F3 are what other terminals send for the mouse and for a lost focus,
// and not F5 to F12 of "VT100+", where F9 is the = of a keypad.
// Arrows, Home and End in both of their forms. PuTTY sends the other form of the arrows
// with Ctrl, or always when "application cursor keys" is off.
template <class Add>
void each(Add add) {
    const int dec[] = {11, 12, 13, 14, 15, 17, 18, 19, 20, 21, 23, 24,
                       25, 26, 28, 29, 31, 32, 33, 34};
    int f = 0;
    for (int n : dec) { ++f; add("\033[" + std::to_string(n) + "~", KEY_F(f)); }
    for (f = 1; f <= 5; ++f) add(std::string("\033[[") + (char)('A' + f - 1), KEY_F(f));
    for (f = 1; f <= 4; ++f) add(std::string("\033O") + (char)('P' + f - 1), KEY_F(f));
    for (const char* form : {"\033[", "\033O"}) {
        const std::string s = form;
        add(s + "A", KEY_UP);   add(s + "B", KEY_DOWN);
        add(s + "C", KEY_RIGHT); add(s + "D", KEY_LEFT);
        add(s + "H", KEY_HOME); add(s + "F", KEY_END);
    }
    add("\033[1~", KEY_HOME); add("\033[4~", KEY_END);
    add("\033[7~", KEY_HOME); add("\033[8~", KEY_END);
}

#ifndef PDCURSES
// After keypad(). What the terminal type does define keeps its meaning.
inline void define() {
    each([](const std::string& seq, int key) {
        if (key_defined(seq.c_str()) == 0) define_key(seq.c_str(), key);
    });
}
#endif

// Reads keys through next(ms), which gives a key, or `none` when none comes in that time.
//
// Curses has waited its ESCDELAY after an Esc, so what is there at once came together with
// it: from the terminal, not from a finger. Esc itself always counts and is never held up.
class Reader {
public:
    template <class Next>
    int read(Next next, int none) {
        const int ch = take(next, 0);
        // The mouse is not used here, but a program before may have left it on. Curses
        // keeps the start of the report and hands over the rest.
        if (ch == KEY_MOUSE) { while (take(next, 0) != none) {} return none; }
        if (ch != kEsc) return ch;
        int c = take(next, 0);
        if (c == none) return kEsc;
        if (c == '[') {
            if ((c = take(next, kRestMs)) == none) return kEsc;           // Alt+[
            if (c == '[') { take(next, kRestMs); return none; }           // ESC [ [ A
            const bool mouse = c == 'M';                                  // three more
            finish(next, none, c);
            for (int i = 0; mouse && i < 3; ++i) if (take(next, 0) == none) break;
            return none;
        }
        if (c == 'O') {
            if ((c = take(next, kRestMs)) == none) return kEsc;           // Alt+O
            finish(next, none, c);
            return none;
        }
        if (c == ']' || c == 'P' || c == '_' || c == '^') {                   // an answer
            if ((c = take(next, 0)) == none) return kEsc;                 // Alt+]
            for (int n = 0; c != none && c != 7 && n < 4096; ++n) {
                if (c == kEsc) { take(next, kRestMs); break; }            // ESC backslash
                c = take(next, kRestMs);
            }
            return none;
        }
        // Alt+c is Esc and c. The c is not meant as the shortcut.
        if (c < ' ' || c > '~') held_ = c, holds_ = true;
        return kEsc;
    }

private:
    static constexpr int kEsc = 27;
    static constexpr int kRestMs = 50;       // for the rest of a sequence that has begun

    template <class Next>
    int take(Next& next, int ms) {
        if (!holds_) return next(ms);
        holds_ = false;
        return held_;
    }
    // c is the first byte after ESC [ or ESC O: parameters, and then the byte that ends it.
    template <class Next>
    void finish(Next& next, int none, int c) {
        while (c >= ' ' && c < '@') c = take(next, kRestMs);
        if (c != none && (c < '@' || c > '~')) held_ = c, holds_ = true;      // cut off
    }

    int  held_  = 0;
    bool holds_ = false;
};

}  // namespace termkeys
