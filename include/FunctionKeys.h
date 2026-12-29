#pragma once
// ─── Function keys whose bytes the terminal type does not describe ───────────
// A terminal sends an Esc sequence for a function key, and curses knows the sequences of
// the terminal type (TERM). PuTTY calls itself xterm, but by default its F1 to F4 send
// what a DEC terminal does. Curses then hands over each byte as a key of its own: Esc
// closes a pane, [ seeks back, and the digits and ~ are shortcuts too.
//
// These are the sequences of PuTTY's modes "ESC[n~", "Linux", "VT400", "Xterm R6" and
// "Xterm 216", and those of Shift+F3 to Shift+F10 in the first three (F13 to F20, which do
// nothing here). Left out: "SCO", whose F1 and F3 are what other terminals send for the
// mouse and for a lost focus, and F5 to F12 of "VT100+", where F9 is the = of a keypad.

#include "CursesSeam.h"
#include <string>

namespace fnkeys {

// Every sequence with its key: add("\033[12~", 2) and so on.
template <class Add>
void each(Add add) {
    const int dec[] = {11, 12, 13, 14, 15, 17, 18, 19, 20, 21, 23, 24,
                       25, 26, 28, 29, 31, 32, 33, 34};
    int f = 0;
    for (int n : dec) add("\033[" + std::to_string(n) + "~", ++f);
    for (f = 1; f <= 5; ++f) add(std::string("\033[[") + (char)('A' + f - 1), f);
    for (f = 1; f <= 4; ++f) add(std::string("\033O") + (char)('P' + f - 1), f);
}

#ifndef PDCURSES
// After keypad(). What the terminal type does define keeps its meaning.
inline void define() {
    each([](const std::string& seq, int f) {
        if (key_defined(seq.c_str()) == 0) define_key(seq.c_str(), KEY_F(f));
    });
}
#endif

}  // namespace fnkeys
