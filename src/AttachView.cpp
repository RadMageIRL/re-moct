// AttachView.cpp - see the header. Experimental (detachable engine).

#ifdef _WIN32
#include <windows.h>
#endif
#include "CursesSeam.h"

#include "AttachView.h"

#include "AppIdentity.h"
#include "EngineCli.h"
#include "EngineLink.h"
#include "StringUtils.h"

#ifndef _WIN32
#include <termios.h>    // IXON off, so that Ctrl+Q reaches the view (as in the full interface)
#include <unistd.h>
#endif

#include <chrono>
#include <clocale>
#include <cstdio>
#include <string>
#include <vector>

namespace attachview {

namespace {

using engineproto::Cmd; using engineproto::Command; using engineproto::Reply; using engineproto::Result; using engineproto::Status;
using enginelink::Link;
using Clock = std::chrono::steady_clock;

struct Model {
    Status                      st;
    int                         clients = -1;
    std::vector<enginewire::Row> rows;
    std::uint64_t               rows_rev = ~0ULL;       // the playlist revision the rows belong to
    int                         rows_wanted_from = -1;  // a piece of the list is on its way, starting here
    int                         cursor = 0, scroll = 0;
    std::string                 note;                   // what the engine last refused, for a few seconds
    Clock::time_point           note_at {};
    bool                        have_status = false;
    std::string                 gone;                   // why the engine is no longer there
};

std::string clockText(double seconds) {
    if (seconds < 0) seconds = 0;
    const long s = static_cast<long>(seconds);
    char b[32];
    if (s >= 3600) std::snprintf(b, sizeof b, "%ld:%02ld:%02ld", s / 3600, (s / 60) % 60, s % 60);
    else           std::snprintf(b, sizeof b, "%ld:%02ld", s / 60, s % 60);
    return b;
}

void put(int y, int x, const std::string& text, int width, int attr = 0) {
    if (width <= 0 || y < 0 || y >= LINES) return;
    const std::wstring w = utf8_to_wide(padToWidth(truncateToWidth(text, width), width));
    if (attr) attron(attr);
    mvaddnwstr(y, x, w.c_str(), -1);
    if (attr) attroff(attr);
}

void send(Link& l, Command c) { c.id = ++l.next_id; l.send(enginewire::encode(c)); }

void askRows(Link& l, Model& m, int from) {
    m.rows_wanted_from = from;
    l.send(enginewire::encodeRequest("rows", ++l.next_id, "", from));
}

// Everything the engine has said since the last look.
void take(Link& l, Model& m) {
    for (;;) {
        std::string t;
        if (!l.set_aside.empty()) { t = l.set_aside.front(); l.set_aside.erase(l.set_aside.begin()); }
        else t = l.next(0);
        if (t.empty()) break;
        const std::string kind = enginewire::kindOf(t);
        std::string why;
        if (kind == "status") {
            Status s; std::uint64_t id = 0; int clients = -1;
            enginewire::statusExtras(t, id, clients);
            if (enginewire::decodeStatus(t, s, why)) { m.st = s; m.have_status = true; if (clients >= 0) m.clients = clients; }
        } else if (kind == "list") {
            enginewire::List part;
            if (enginewire::decodeList(t, part, why) && part.what == "rows" && part.from == m.rows_wanted_from) {
                if (part.from == 0) m.rows.clear();
                for (auto& r : part.rows) m.rows.push_back(std::move(r));
                const int have = static_cast<int>(m.rows.size());
                if (!part.rows.empty() && have < part.total) askRows(l, m, have);       // the next piece
                else { m.rows_wanted_from = -1; m.rows_rev = m.st.playlist_revision; }
            }
        } else if (kind == "reply") {
            Reply r;
            if (enginewire::decodeReply(t, r, why) && r.result != Result::Ok && !r.message.empty()) { m.note = r.message; m.note_at = Clock::now(); }
        } else if (kind == "bye") {
            std::string left;
            enginewire::decodeBye(t, left, why);
            m.gone = left.empty() ? "the engine ended the connection" : left;
        }
    }
    if (l.ended && m.gone.empty()) m.gone = "the engine is gone";
}

void draw(const Model& m) {
    erase();
    const int W = COLS, H = LINES;
    const Status& s = m.st;
    std::string head = " RE-MOCT-X  attached to the engine (experimental view)";
    if (!s.version.empty()) head += "  " + s.version;
    put(0, 0, head, W, A_BOLD);
    if (m.clients > 0) { const std::string c = std::to_string(m.clients) + (m.clients == 1 ? " client " : " clients "); put(0, W - static_cast<int>(c.size()), c, static_cast<int>(c.size()), A_BOLD); }

    std::string name;
    if (s.state == "stopped" || !m.have_status) name = m.have_status ? "(stopped)" : "(waiting for the engine)";
    else name = s.artist.empty() ? (s.title.empty() ? s.path : s.title) : s.artist + " - " + s.title;
    put(1, 0, " > " + name, W - 12, A_BOLD);
    put(1, W - 12, "[" + s.state + "]", 12);

    // The position: a bar when the length is known.
    const int barw = W - 40 > 10 ? W - 40 : 10;
    std::string bar = " [";
    const int fill = (s.duration > 0) ? static_cast<int>(barw * (s.position / s.duration)) : 0;
    for (int i = 0; i < barw; ++i) bar += (i < fill ? '#' : '-');
    bar += "]  " + clockText(s.position) + (s.duration > 0 ? " / " + clockText(s.duration) : "");
    bar += "  vol " + std::to_string(s.volume);
    if (s.shuffle) bar += "  SH";
    if (s.repeat == "one") bar += "  R1"; else if (s.repeat == "all") bar += "  RA";
    if (s.queue_length) bar += "  next up " + std::to_string(s.queue_length);
    if (s.recording) bar += "  REC";
    put(2, 0, bar, W);
    put(3, 0, std::string(static_cast<std::size_t>(W), '-'), W);

    const int top = 4, rows_h = H - top - 2;
    for (int i = 0; i < rows_h; ++i) {
        const int row = m.scroll + i;
        if (row >= static_cast<int>(m.rows.size())) break;
        const enginewire::Row& r = m.rows[static_cast<std::size_t>(row)];
        char num[16]; std::snprintf(num, sizeof num, "%c%4d. ", (row == s.playlist_index && s.playlist_length > 0) ? '>' : ' ', row + 1);
        const std::string dur = r.duration > 0 ? clockText(r.duration) : "";
        const int attr = (row == m.cursor) ? A_REVERSE : 0;
        put(top + i, 0, std::string(num) + (r.title.empty() ? r.path : r.title), W - 9, attr);
        put(top + i, W - 9, dur, 9, attr);
    }
    if (m.rows.empty() && m.have_status) put(top, 0, "   (the playlist is empty: remoct-x queue add ...)", W);

    put(H - 2, 0, std::string(static_cast<std::size_t>(W), '-'), W);
    const bool fresh_note = !m.note.empty() && Clock::now() - m.note_at < std::chrono::seconds(5);
    put(H - 1, 0, fresh_note ? " " + m.note
                             : " SPC pause  s stop  n/p next/prev  [ ] seek  - = vol  r repeat  z shuffle  Enter play  Del remove  d detach  ^Q leave", W);
    refresh();
}

// The question at the way out. 'd': detach, 's': stop and end the engine, 0: cancel.
int askLeave() {
    const int bw = 52, bh = 7;
    const int y0 = (LINES - bh) / 2 > 0 ? (LINES - bh) / 2 : 0, x0 = (COLS - bw) / 2 > 0 ? (COLS - bw) / 2 : 0;
    const char* lines[] = {
        "+--------------------------------------------------+",
        "|  Leave                                           |",
        "|                                                  |",
        "|  [D] Detach and continue playback                |",
        "|  [S] Stop playback and exit (ends the engine)    |",
        "|  [C] Cancel                                      |",
        "+--------------------------------------------------+" };
    for (int i = 0; i < bh; ++i) put(y0 + i, x0, lines[i], bw, A_BOLD);
    refresh();
    timeout(-1);
    int answer = 0;
    for (;;) {
        const int ch = getch();
        if (ch == 'd' || ch == 'D') { answer = 'd'; break; }
        if (ch == 's' || ch == 'S') { answer = 's'; break; }
        if (ch == 'c' || ch == 'C' || ch == 27 || ch == 17) { answer = 0; break; }
        if (ch == ERR) { answer = 'd'; break; }             // the terminal went away while the question stood: the music goes on
    }
    timeout(100);
    return answer;
}

} // namespace

int run(const std::string& endpoint, const std::string& version) {
    Link l;
    std::string why;
    switch (enginelink::open(l, endpoint, version, "remoct-x attach", why)) {
        case enginelink::Open::Ok: break;
        case enginelink::Open::NoEngine:
        case enginelink::Open::NotReachable:  std::fprintf(stderr, "remoct-x: %s\n", why.c_str()); return enginecli::kNoEngine;
        case enginelink::Open::NoAnswer:      std::fprintf(stderr, "remoct-x: %s\n", why.c_str()); return enginecli::kTimeout;
        case enginelink::Open::NotAnEngine:
        case enginelink::Open::OtherProtocol: std::fprintf(stderr, "remoct-x: %s\n", why.c_str()); return enginecli::kProtocol;
    }
    l.send(enginewire::encodeRequest("subscribe", ++l.next_id));

    std::setlocale(LC_ALL, "");
    if (!initscr()) { std::fprintf(stderr, "remoct-x: no terminal to draw on\n"); return enginecli::kUsage; }
#ifdef REMOCT_PDCURSES
    PDC_set_title(REMOCT_WINDOW_TITLE " - attached");
#endif
    cbreak(); noecho(); keypad(stdscr, TRUE); curs_set(0); timeout(100);
#ifndef _WIN32
    {   // A Linux terminal keeps Ctrl+Q and Ctrl+S for itself (flow control)
        // unless it is told not to; cbreak() does not tell it.
        struct termios tio{};
        if (tcgetattr(STDIN_FILENO, &tio) == 0) {
            tio.c_iflag &= ~static_cast<tcflag_t>(IXON);
            tcsetattr(STDIN_FILENO, TCSANOW, &tio);
        }
    }
#endif

    Model m;
    auto last_poll = Clock::now() - std::chrono::seconds(1);
    int  code = enginecli::kOk;
    std::string parting;
    for (;;) {
        take(l, m);
        if (!m.gone.empty()) { parting = "the engine ended: " + m.gone; break; }
        // The position is asked for; everything else arrives by itself.
        if (Clock::now() - last_poll >= std::chrono::milliseconds(500)) { last_poll = Clock::now(); send(l, { Cmd::GetStatus, "" }); }
        // The rows are fetched again when the engine says the playlist changed.
        if (m.have_status && m.rows_wanted_from < 0 &&
            (m.rows_rev != m.st.playlist_revision || static_cast<int>(m.rows.size()) != m.st.playlist_length))
            askRows(l, m, 0);
        const int n = static_cast<int>(m.rows.size());
        if (m.cursor >= n) m.cursor = n > 0 ? n - 1 : 0;
        const int rows_h = LINES - 6 > 1 ? LINES - 6 : 1;
        if (m.cursor < m.scroll) m.scroll = m.cursor;
        if (m.cursor >= m.scroll + rows_h) m.scroll = m.cursor - rows_h + 1;
        draw(m);

        const int ch = getch();
        if (ch == ERR) continue;
        if (ch == 'd' || ch == 'D') { parting = "detached; the engine plays on (remoct-x attach brings the view back)"; break; }
        if (ch == 17) {                                         // Ctrl+Q
            const int a = askLeave();
            if (a == 'd') { parting = "detached; the engine plays on (remoct-x attach brings the view back)"; break; }
            if (a == 's') {
                send(l, { Cmd::Stop, "" });
                l.send(enginewire::encodeRequest("shutdown", ++l.next_id));
                parting = "playback stopped; the engine was told to end";
                break;
            }
            continue;
        }
        switch (ch) {
            case ' ':              send(l, { Cmd::Toggle, "" }); break;
            case 's': case 'S':    send(l, { Cmd::Stop, "" }); break;
            case 'n': case 'N':    send(l, { Cmd::Next, "" }); break;
            case 'p': case 'P':    send(l, { Cmd::Previous, "" }); break;
            case '[': { Command c{ Cmd::SeekBy, "" }; c.number = -5.0; send(l, c); break; }
            case ']': { Command c{ Cmd::SeekBy, "" }; c.number = +5.0; send(l, c); break; }
            case '-': case '_': { Command c{ Cmd::VolumeBy, "" }; c.number = -5.0; send(l, c); break; }
            case '=': case '+': { Command c{ Cmd::VolumeBy, "" }; c.number = +5.0; send(l, c); break; }
            case 'r': case 'R': { Command c{ Cmd::SetRepeat, "" }; c.index = m.st.repeat == "off" ? 1 : m.st.repeat == "one" ? 2 : 0; send(l, c); break; }
            case 'z': case 'Z': { Command c{ Cmd::SetShuffle, "" }; c.flag = !m.st.shuffle; send(l, c); break; }
            case KEY_UP:   case 'k': if (m.cursor > 0) --m.cursor; break;
            case KEY_DOWN: case 'j': if (m.cursor + 1 < n) ++m.cursor; break;
            case KEY_PPAGE: m.cursor = m.cursor > rows_h ? m.cursor - rows_h : 0; break;
            case KEY_NPAGE: m.cursor = m.cursor + rows_h < n ? m.cursor + rows_h : (n > 0 ? n - 1 : 0); break;
            case KEY_HOME:  m.cursor = 0; break;
            case KEY_END:   m.cursor = n > 0 ? n - 1 : 0; break;
            case '\n': case '\r': case KEY_ENTER:
                if (n > 0) { Command c{ Cmd::PlayRow, "" }; c.index = m.cursor; send(l, c); }
                break;
            case KEY_DC:
                if (n > 0) { Command c{ Cmd::PlaylistRemove, "" }; c.index = m.cursor; send(l, c); }
                break;
            case KEY_RESIZE: break;
            default: break;
        }
        last_poll = Clock::now() - std::chrono::seconds(1);     // look again at once after a key
    }
    if (m.gone.empty()) { l.send(enginewire::bye("the view was closed")); }
    endwin();
    if (!parting.empty()) std::printf("remoct-x: %s\n", parting.c_str());
    return code;
}

} // namespace attachview
