// UIManager.cpp

// windows.h must precede the curses seam (PDCurses/windows.h symbol-order rule);
// it is also used directly by the Windows-only code below (ShellExecute etc.).
#ifdef _WIN32
#  include <windows.h>
#endif
#include "CursesSeam.h"

#include "UIManager.h"
#include "CoverArt.h"
#include "PortUtil.h"   // port::exeDir - locate a bundled wingui font beside the exe
#include "BrowserPins.h" // the one pinned-row order, shared by refreshDir and the sort
#include "BrowserSections.h" // slice 17: the one virtual-section flag set
#include "ProgressRow.h"
#include "RadioRow.h"
#include "HelpKeys.h"
#include "PaneScroll.h"  // the one cursor/scroll rule, shared by both list panes
#ifdef _WIN32
#include <shellapi.h>   // ShellExecuteA for Last.fm browser auth
#else
#include <termios.h>    // IXON off so ^Q/^S reach curses (ctor block below)
#include <unistd.h>
#endif
#include "TagWrite.h"
#include "StringUtils.h"
#include "NextArm.h"   // XF C3: queue-aware preload (resolver + reconcile core)
#include "CdTrackSelect.h"  // CD-S3: marked synthetic rows -> TOC indices (the one mapping)
#include "HtoaSpan.h"       // hidden track one audio: TOC-only detection + span
#include "EncoderQuality.h"
#include "AudioManager.h"
#include "PlaylistManager.h"
#include "Mp4Chapters.h"
#include "PodcastChapters.h"   // feed-published chapter documents (the sidecar's parser)
#include "Config.h"
#include "CueResolve.h"     // cue sheets: the album a .cue row opens, and what a virtual track path means
#include "LrcData.h"
#include "Leave.h"
#include "Toast.h"
// IHeartDeepLog moved into the streaming plugin (slice c) - the host no longer
// includes it. Ctrl+A toggles it across the ABI via audio_.setDeepLog().

#include <filesystem>
#include <algorithm>
#include <sstream>
#include <iomanip>
#include <fstream>
#include <stdexcept>
#include <vector>
#include <string>
#include <cmath>
#include <array>
#include <numeric>
#include <cwchar>
#include <clocale>
#include <cstdint>
#include <climits>   // INT_MAX (help-pane End: draw-time clamp pins it to max_scroll)
#include <ctime>
#include <thread>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cctype>
#include <cstdlib>
#include "Log.h"
#include "Version.h"
// Version tag shown in the status line and About panel, single-sourced in Version.h.
static const char* const kVersionTag = REMOCT_VERSION_TAG;

// [THEME:name] cwd-line tag lifetime, in ~80ms loop ticks (kTickMs):
// bold up to the fade point, dimmed after it, removed at the end (~10s).
static constexpr int kThemeTagFadeTick = 106;   // ~8.5s: bold -> dim
static constexpr int kThemeTagGoneTick = 125;   // ~10s : removed

// Awesome-mode full-width Spectrum strip: height incl. frame, and the minimum
// pane height below which the strip is dropped (small-terminal guard).
static constexpr int kVizStripRows = 7;         // 2 frame + ~5 bar rows
static constexpr int kMinPaneRows  = 3;         // panes need at least this many
// Minimum spectrum bar height (in cells) so a low-activity band still shows a
// small nub instead of vanishing. Classic's tall pane uses ~1/3 cell; the short
// Awesome strip uses a taller floor (it only has ~5 rows to work with).
static constexpr float kVizFloorCells      = 0.35f;   // Classic overlay
static constexpr float kVizStripFloorCells = 1.19f;   // Awesome strip (~24% of ~5 rows; +15% floor)

static void sclog(const char* fmt, ...) {
    char buf[2048];
    va_list ap; va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    Log::write("scrob", buf);
}
#include <cstdio>
#include <chrono>

#include "TagFile.h"
#include <taglib/tag.h>
#include <taglib/audioproperties.h>
#include <taglib/tvariant.h>      // complexProperties("PICTURE") -> embedded cover
#include <taglib/tbytevector.h>

namespace fs = std::filesystem;

namespace {
// ── The one place a release becomes the label a user reads ──────────────────
// P4. This used to be built at THREE callback sites in TWO formats: the ^R disc
// lookup produced "Title (Year)" with no artist at all, while both ^F paths
// produced "Artist - Title (Year)" - so the same indicator said different things
// depending on which key had fetched the metadata.
//
// Composed AT THE DRAW rather than stored. The string it replaced (`mb_album_`)
// was folded display text held in member state, which is exactly the shape
// 1.6.1's "raw in, fold at the draw" rule exists to prevent: the fold belongs
// here, at the point of display, and `mb_release_` stays raw for the scrobblers
// and the tag writers that read it.
//
// The disc part appears only for a real multi-disc set. A default-constructed
// DiscPick has total == 1, so a caller with no disc resolved simply omits it.
//
// DELIBERATELY OUTSIDE the #ifdef PDCURSES block below. The anonymous namespace
// down there holds the wingui trampolines and is Windows-only; putting this in
// it compiled cleanly on Windows and deleted it on Linux. Nothing here is
// platform-specific and every caller is common.
std::string releaseLabel(const MBRelease& rel, const DiscPick& pick = DiscPick{}) {
    if (rel.title.empty()) return {};
    std::string s;
    if (!rel.artist.empty()) s = foldForDisplay(rel.artist) + " - ";
    s += foldForDisplay(rel.title);
    if (rel.date.size() >= 4) s += " (" + rel.date.substr(0, 4) + ")";
    if (pick.total > 1)
        s += " - Disc " + std::to_string(pick.disc) + "/" + std::to_string(pick.total);
    return s;
}
}  // namespace

#ifdef PDCURSES
#include <dwmapi.h>   // DwmSetWindowAttribute - OS-matching (dark) title bar
// wingui global (pdcdisp.c), UNICODE build => wchar_t[128]. Declared at global
// scope: an extern "C" inside an anonymous namespace is a linkage contradiction.
extern "C" TCHAR PDC_font_name[];
// wingui (pdcscrn.c): registers a callback invoked on every WM_SIZE, including
// inside Windows' modal resize-drag loop where our getch() loop is blocked.
extern "C" void PDC_set_window_resized_callback(void (*)(void));
extern "C" HWND PDC_hWnd;   // wingui's GDI window handle (pdcscrn.c)
extern "C" int PDC_cxChar, PDC_cyChar;   // wingui glyph cell size in px (pdcscrn.c)
extern "C" int PDC_skip_size_snap;       // wingui: suppress the WM_SIZE cell-snap (pdcscrn.c)
// wingui (pdcscrn.c): a callback pumped by a timer INSIDE Windows' modal move/size
// loop, so the TUI animates during a title-bar move (WM_MOVE, which never fires the
// resize callback above). Sibling of the resize callback.
extern "C" void PDC_set_paint_tick_callback(void (*)(void));

namespace {
// Trampoline for the C resize callback -> the live UIManager (single UI instance).
UIManager* g_wingui_ui = nullptr;
void winguiResizeTrampoline() { if (g_wingui_ui) g_wingui_ui->onWinguiLiveResize(); }
void winguiPaintTickTrampoline() { if (g_wingui_ui) g_wingui_ui->onWinguiPaintTick(); }

// ── Move-drag repaint: WM_MOVING, via an app-side subclass ───────────────────
// The modal paint timer (PDC_set_paint_tick_callback, 33 ms) cannot carry a MOVE
// on its own. WM_TIMER is synthesised only when the message queue drains, and a
// held drag never lets it drain: measured inside ONE modal loop, a 344 ms burst
// of motion produced ZERO WM_TIMER against 44 in the idle window immediately
// before it, and 235 WM_MOVING in that same starved interval. So the screen
// froze for the whole time the button was held and moving, then caught up the
// instant motion paused. WM_MOVING is the move's equivalent of the WM_SIZE that
// already drives a resize: it arrives per motion step, exactly when the timer
// cannot.
//
// A SUBCLASS rather than a third PDC_set_*_callback in pdcscrn.c, on Dos's call:
// every vendored line is carried through every future merge, and this one comes
// straight back out if upstream ever grows a real hook. Nothing vendored changes.
// The previous proc is always called - this observes, it does not intercept.
WNDPROC g_prev_wndproc = nullptr;
LRESULT CALLBACK remoctWndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    // Ctrl+C: the port calls exit() on the spot. As the X instead, see Leave.h.
    if (msg == WM_CHAR && wp == 3) { msg = WM_CLOSE; wp = 0; lp = 0; }
    // RAISE A FLAG ONLY. Drawing from inside a window handler is what aborted the
    // process on the resize path - see onWinguiLiveResize for the full account.
    if (msg == WM_MOVING && g_wingui_ui) g_wingui_ui->onWinguiLiveMove();
    // Windows shuts down: the process may be gone as soon as this returns, so the main
    // loop does not get to end. On the thread of the interface, inside its wait for a key.
    if (msg == WM_ENDSESSION && wp && g_wingui_ui) g_wingui_ui->onWindowsEnds();
    return CallWindowProc(g_prev_wndproc, h, msg, wp, lp);
}

// Make the wingui GDI window's title bar / border follow the OS light/dark theme
// (Windows 10 20H1+). Reads HKCU AppsUseLightTheme (0 = dark) and applies
// DWMWA_USE_IMMERSIVE_DARK_MODE - attribute 20 on current builds, 19 on older
// Win10; setting both is harmless where one is ignored. Without this the window
// keeps the default light chrome even when the OS is in dark mode.
void applyOsTitleBarTheme() {
    if (!PDC_hWnd) return;
    BOOL dark = TRUE;   // default to dark; flip to light only if the OS says so
    HKEY hk;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            0, KEY_READ, &hk) == ERROR_SUCCESS) {
        DWORD v = 1, sz = sizeof(v), ty = 0;
        if (RegQueryValueExW(hk, L"AppsUseLightTheme", nullptr, &ty,
                             reinterpret_cast<LPBYTE>(&v), &sz) == ERROR_SUCCESS)
            dark = (v == 0) ? TRUE : FALSE;
        RegCloseKey(hk);
    }
    DwmSetWindowAttribute(PDC_hWnd, 20, &dark, sizeof(dark));
    DwmSetWindowAttribute(PDC_hWnd, 19, &dark, sizeof(dark));
}

// PDCursesMod wingui owns its GDI font (unlike a terminal, where the font is the
// terminal's). Point it at a glyph-complete face so box-drawing corners (rounded
// ╭╮╰╯), viz blocks ▁▂▇█ and Nerd icons render instead of tofu. MUST run BEFORE
// initscr() - wingui measures the font while opening the screen. Any .ttf/.otf in
// <exeDir>/fonts/ is added PROCESS-PRIVATE (FR_PRIVATE), so a bundled font need
// not be installed system-wide ("runs anywhere"). The face is config-overridable
// (config_.wingui_font); default is a Mono Nerd Font.
void initWinguiFont(const std::string& configured_face) {
    // PDCursesMod wingui persists the last font+window-size to
    // HKCU\SOFTWARE\PDCurses\<exeBaseName> and RESTORES it inside initscr(),
    // which overrides the face we set here (e.g. a stale "Courier New" saved by a
    // pre-font-fix run stays sticky forever). Clear our value so OUR choice wins
    // every launch - the wingui_font config key is the persistence layer, not the
    // registry. Cost: the wingui window's size/position is not remembered across
    // launches (a deterministic default is fine; RE-MOCT reflows).
    {
        wchar_t mod[MAX_PATH] = {0};
        if (GetModuleFileNameW(nullptr, mod, MAX_PATH)) {
            std::wstring name = mod;                 // basename sans extension ==
            size_t slash = name.find_last_of(L"\\/"); // PDCurses' get_app_name()
            if (slash != std::wstring::npos) name.erase(0, slash + 1);
            size_t dot = name.find_last_of(L'.');
            if (dot != std::wstring::npos) name.erase(dot);
            RegDeleteKeyValueW(HKEY_CURRENT_USER, L"SOFTWARE\\PDCurses", name.c_str());
        }
    }
    std::error_code ec;
    fs::path fdir = fs::path(port::exeDir()) / "fonts";
    if (fs::is_directory(fdir, ec)) {
        for (const auto& e : fs::directory_iterator(fdir, ec)) {
            const auto ext = e.path().extension();
            if (ext == ".ttf" || ext == ".otf" || ext == ".TTF" || ext == ".OTF")
                AddFontResourceExW(e.path().wstring().c_str(), FR_PRIVATE, nullptr);
        }
    }
    std::wstring face;
    if (!configured_face.empty()) {
        int n = MultiByteToWideChar(CP_UTF8, 0, configured_face.c_str(), -1, nullptr, 0);
        if (n > 1) { face.resize(n - 1);
            MultiByteToWideChar(CP_UTF8, 0, configured_face.c_str(), -1, face.data(), n); }
    }
    if (face.empty()) face = L"JetBrainsMono NFM";   // Mono Nerd Font: single-cell glyphs
    if (face.size() < 128) wcscpy(PDC_font_name, face.c_str());
}
} // namespace
#endif

// ─────────────────────────────────────────────────────────────────────────────
// Construction
// ─────────────────────────────────────────────────────────────────────────────
// ── rip-format-select helpers ────────────────────────────────────────────────
// config_.rip_formats ("flac,mp3") -> ordered selection. Case-insensitive
// label match against kRipFormats, unknown tokens ignored (a future format
// name degrades gracefully on an older build), duplicates dropped, empty
// result -> the full default set (absent config = pre-slice behavior).
static std::vector<RipFormat> parseRipFormats(const std::string& s) {
    std::vector<RipFormat> sel;
    std::string tok;
    auto flush = [&] {
        if (tok.empty()) return;
        for (const auto& r : kRipFormats) {
            if (tok.size() == strlen(r.label) &&
                std::equal(tok.begin(), tok.end(), r.label,
                           [](char a, char b) { return std::toupper((unsigned char)a) == b; }) &&
                std::find(sel.begin(), sel.end(), r.id) == sel.end())
                sel.push_back(r.id);
        }
        tok.clear();
    };
    for (char c : s) {
        if (c == ',') flush();
        else if (!std::isspace((unsigned char)c)) tok += c;
    }
    flush();
    if (sel.empty())
        for (const auto& r : kRipFormats) sel.push_back(r.id);
    return sel;
}

// config_.mp3 "V0".."V9" -> LAME VBR_q int; anything unexpected -> 0 (V0,
// the pre-config literal). Config::load already validates, this is defense.
static int parseMp3VbrQ(const std::string& s) {
    if (s.size() == 2 && (s[0] == 'V' || s[0] == 'v') && s[1] >= '0' && s[1] <= '9')
        return s[1] - '0';
    return 0;
}

UIManager::UIManager(PlaylistManager& playlist, Playlists& lists, AudioManager& audio, CdDeck& deck,
                     DigiConfig& config, const std::string& initial_dir,
                     core::INotify* notify, core::IMediaControl* media)
    : notify_(notify ? notify : &core::notifier()),
      media_(media),   // default resolved AFTER initscr (SMTC needs a live HWND)
      playlist_(playlist), lists_(lists), audio_(audio), config_(config), deck_(deck), viewed_(lists.shownId())
{
    deck_.setDrives([this] { return opticalDrives(); });
    deck_.setInUse([this](const std::string& d) { return cd_ripper_.isActive() && d == rip_drive_; });
    deck_.setDiscChanged([this] { onDiscChanged(); });

    // ── THE ONE ENUMERATION of the virtual-section flags (slice 17) ─────────
    //
    // In the exact order refreshDir() and enterDriveList() used to write out by
    // hand, so the consolidation is a substitution and not a rewrite. Both of
    // those functions now call clearSectionFlags() instead, and the main loop's
    // directory poll asks inVirtualSection() instead of testing one flag of ten.
    //
    // Adding an eleventh section means adding it HERE, and only here.
    section_flags_[0] = &in_drive_list_;
    section_flags_[1] = &in_recent_;
    section_flags_[2] = &in_favs_;
    section_flags_[3] = &in_radio_;
    section_flags_[4] = &in_books_;
    section_flags_[5] = &in_podcasts_;
    section_flags_[6] = &in_podcast_feed_;
    section_flags_[7] = &in_library_;
    section_flags_[8] = &in_radio_search_;
    section_flags_[9] = &in_podcastindex_search_;
    section_flags_[10] = &in_cue_;

    // Seed the session rip-format selection from the config default (config
    // is load-once; the modal toggles rip_sel_ and never writes it back).
    rip_sel_ = parseRipFormats(config_.rip_formats);
    // Stream-record R2: seed the [Rec] panel settings the same way (config is
    // load-once; the panel mutates session state and never writes back).
    rec_fmt_      = config_.rec_format == "mp3" ? RipFormat::Mp3
                  : config_.rec_format == "m4a" ? RipFormat::M4a : RipFormat::Opus;
    rec_copy_     = (config_.rec_format == "copy");   // 4th radio (slice B); falls
                                                      // back live if the plugin lacks it
    rec_split_on_ = config_.rec_split;
    rec_dir_      = config_.rec_dir;
    rec_offset_ms_ = std::clamp(config_.split_offset_ms, 0, 5000);  // lead reserved: negative -> 0
    rec_ads_discard_ = (config_.rec_ads == "discard");
#ifdef PDCURSES
    // wingui measures its font during initscr(), so choose the face FIRST.
    initWinguiFont(config_.wingui_font);
#endif
    if (!initscr()) throw std::runtime_error("initscr() failed");
#ifdef PDCURSES
    // PDCursesMod wingui (Option C): the GDI port opens its own window - give it
    // the RE-MOCT caption. Colour / transparent-bg parity (PDC_ORIGINAL_COLORS
    // vs use_default_colors) is tuned on the Task-4 visual re-probe, not here.
    PDC_set_title("RE-MOCT");
    // The X of the window comes as this key, which no keyboard sends (Leave.h). It has to be
    // one of the library's own: getch() takes any other number apart into the bytes of a character.
    PDC_set_function_key(FUNCTION_KEY_SHUT_DOWN, KEY_EXIT);
    applyOsTitleBarTheme();   // dark/light window chrome to match the OS
    // Hide wingui's "Font" menu bar (a light Win32 menu that ignores the dark
    // title bar; the font is config-driven now) via wingui's OWN toggle rather
    // than a raw SetMenu: WM_TOGGLE_MENU keeps the curses grid unchanged and just
    // shrinks the window to match, so there's no size desync (raw SetMenu grew the
    // client area and mis-sized/relocated the window). SendMessage is synchronous;
    // menu_shown starts at 1 (initWinguiFont cleared the registry), so one toggle
    // hides it. WM_USER+4 is wingui's private WM_TOGGLE_MENU command id, dispatched
    // under WM_COMMAND. The grid doesn't change, so this can't re-enter our
    // resize callback (it only fires on a row/col change).
    if (PDC_hWnd) SendMessageW(PDC_hWnd, WM_COMMAND, WM_USER + 4, 0);
    // Restore the last window size (persisted in OUR config since we wipe the
    // PDCurses registry to keep our font - see initWinguiFont). Do it BEFORE
    // registering the resize callback so this programmatic resize_term can't
    // re-enter it while the pane windows don't exist yet. getmaxyx below then
    // reflects the restored grid, so createWindows lays out at the right size.
    if (config_.wingui_cols >= 40 && config_.wingui_rows >= 9)
        resize_term(config_.wingui_rows, config_.wingui_cols);
    // Repaint live during the modal resize-drag (see onWinguiLiveResize).
    g_wingui_ui = this;
    PDC_set_window_resized_callback(&winguiResizeTrampoline);
    // Repaint live during a title-bar MOVE too (WM_MOVE fires no resize callback);
    // a modal-loop timer drives this (see onWinguiPaintTick).
    PDC_set_paint_tick_callback(&winguiPaintTickTrampoline);
    // WM_MOVING has no callback in the vendored port, so observe it by subclassing
    // the window (see remoctWndProc). Installed once; the window outlives it and is
    // destroyed at endwin, so there is nothing to unhook.
    if (PDC_hWnd && !g_prev_wndproc)
        g_prev_wndproc = (WNDPROC)SetWindowLongPtrW(PDC_hWnd, GWLP_WNDPROC,
                                                    (LONG_PTR)&remoctWndProc);
#endif
    setlocale(LC_ALL, "");
    cbreak();
    noecho();
#ifndef _WIN32
    // Linux ttys ship with XON/XOFF flow control (IXON): the driver consumes
    // ^Q (XON) and ^S (XOFF) before curses ever sees them - so Ctrl+Q (quit,
    // key 17) never arrived and ^S would freeze output. cbreak() doesn't turn
    // this off (raw() would, but it also takes ISIG - too big a hammer).
    // Windows consoles have no tty flow control, which is why the baseline
    // never needed this. (Slice-1 follow-up, Dos-found on the Debian VM.)
    // NOTE: this is the ONLY control char the Linux tty steals in cbreak
    // mode - a minimal-curses key probe confirmed ^B/^G/^U/^N/^T (2/7/21/
    // 14/20) all reach getch() with just this. The slice-2 "dead keys" were
    // an #ifdef _WIN32 span in handleInput's key switch, not the terminal.
    {
        struct termios tio{};
        if (tcgetattr(STDIN_FILENO, &tio) == 0) {
            tio.c_iflag &= ~static_cast<tcflag_t>(IXON);
            tcsetattr(STDIN_FILENO, TCSANOW, &tio);
        }
    }
#endif
    keypad(stdscr, TRUE);
    curs_set(0);
    timeout(0);              // readKey() does the waiting
#ifndef PDCURSES
    // ncurses waits ESCDELAY ms (default 1000!) after a lone ESC to disambiguate
    // it from an escape sequence (arrows / function keys are ESC-prefixed). That
    // made every Esc-to-close-a-pane feel like a ~1s freeze on Linux. keypad(TRUE)
    // already decodes the real sequences, so a short window is plenty; 25ms is
    // imperceptible yet still catches a multibyte sequence on a slow link. PDCurses
    // reads discrete key events (no ESC ambiguity), so this is ncurses-only.
    set_escdelay(25);
    termkeys::define();      // F1 to F4, Home, End and arrows as PuTTY sends them
#endif
    initColours();
    getmaxyx(stdscr, screen_rows_, screen_cols_);
    createWindows();

    // Use saved dir if valid, else cwd
    namespace fs = std::filesystem;
    if (!initial_dir.empty() && fs::exists(initial_dir))
        current_dir_ = initial_dir;
    else
        current_dir_ = fs::current_path().string();

    refreshDir();
    audio_.setPreferDigital(config_.prefer_digital_stream);   // apply saved stream-mode pref
    audio_.setProbeMinted(config_.iheart_probe_minted);       // apply saved identity A/B arm (probe)
    audio_.setRepinMode(config_.repin_mode);                  // apply saved iHeart re-pin mode (F6)

    // OS media control (osmedia-seam): resolve the production default HERE, at the
    // END of the ctor - after initscr() so the SMTC impl has the live wingui HWND
    // (PDC_hWnd), which does not exist until the screen is open. Tests inject a
    // fake, so mediaControl() (SMTC/MPRIS) is never constructed under test. Then
    // register the inbound sinks + handler; outbound publish rides updateScrobbler
    // and the loop pumps+drains. Only when the switch is on: making the card is
    // what enters a program in the system's list of players, so with the switch
    // off an entry without a title stood there, with keys that did nothing. Every
    // other use of media_ asks the same switch, which only remoct.conf changes.
    if (config_.os_media_control) {
        if (!media_) media_ = &core::mediaControl();
        wireMediaControl();
    }

    // Slice 13: say ONCE that play counts were merged, and where the backup is.
    // A migration the user did not ask for should say so and get out of the way -
    // so the bottom-left yellow line, which is the mechanism for reporting without
    // taking a pane, and not a toast or a popup.
    if (config_.stats_merged > 0) {
        status_msg_ = "Merged " + std::to_string(config_.stats_merged) +
                      " duplicate play counts - backup in remoct.conf.statbak";
        status_msg_ticks_  = 0;
        status_msg_yellow_ = true;
    }

    running_ = true;
}

// All toast call sites land here (member hides the 4-arg Toast.h adapter);
// content mapping stays in Toast.h, delivery behind the injected notifier.
void UIManager::showTrackToast(const std::string& title, const std::string& artist,
                               const std::string& album) {
    ::showTrackToast(title, artist, album, *notify_);
#ifndef _WIN32
    // Cmdline echo (KEPT past slice 5 - see UIManager.h): a real notify-send
    // toast now lands on a Linux desktop with a daemon, but headless/no-daemon
    // Linux (WSL2, CI, SSH) renders nothing - so mirror the adapter's title
    // mapping (artist prepends) into the cmdline bar as the always-visible
    // graceful-degradation surface. Sanitized: the bar draws via the narrow API
    // and metadata can carry non-ASCII.
    status_msg_ = foldForDisplay(artist.empty() ? title
                                                    : artist + " - " + title);
    status_msg_ticks_ = 0;
    status_msg_yellow_ = false;
    redraw_needed_.store(true);
#endif
}

UIManager::~UIManager() {
    if (media_) media_->clear();   // drop the OS now-playing surface on exit
    flushBookProgress();       // persist resume position if quitting mid-book
    running_ = false;
    lf_poll_active_.store(false);
    if (lf_poll_thread_.joinable()) lf_poll_thread_.join();
    lb_validate_active_.store(false);
    if (lb_validate_thread_.joinable()) lb_validate_thread_.join();
    if (discord_art_thread_.joinable()) discord_art_thread_.join();
    if (radio_art_thread_.joinable())   radio_art_thread_.join();
    if (info_art_thread_.joinable())    info_art_thread_.join();
    if (podcast_fetch_thread_.joinable()) podcast_fetch_thread_.join();  // podcasts: never terminate on a joinable thread
    library_scanner_.cancel();   // library: a 15.8 s scan must not hold up a quit
                                 // (the scanner destructor also cancels+joins)
    if (pi_search_thread_.joinable())   pi_search_thread_.join();        // slice 6: byterm search worker
    std::atomic_ref<std::int32_t>(podcast_dl_cancel_).store(1);          // abort a mid-download fast
    if (podcast_dl_thread_.joinable()) podcast_dl_thread_.join();
    if (podcast_art_thread_.joinable()) podcast_art_thread_.join();      // art fetch is bounded by bytesByUrl's timeout
    if (podcast_chap_thread_.joinable()) podcast_chap_thread_.join();    // chapters fetch is bounded by its 15s timeout
    // The cover picker's list and preview, and the cover chosen for a rip.
    if (rip_art_thread_.joinable())   rip_art_thread_.join();
    if (art_index_thread_.joinable()) art_index_thread_.join();
    if (art_thumb_thread_.joinable()) art_thumb_thread_.join();
    flushPodcastProgress();   // persist the resume position if quitting mid-episode
    if (mb_search_win_) { delwin(mb_search_win_); mb_search_win_ = nullptr; }
    if (mb_pick_win_)   { delwin(mb_pick_win_);   mb_pick_win_   = nullptr; }
#ifdef PDCURSES
    // Remember the wingui window size for next launch (screen_rows_/cols_ track the
    // live size via resizeWindows). Only rewrite config when it actually changed.
    if (screen_cols_ >= 40 && screen_rows_ >= 9 &&
        (screen_cols_ != config_.wingui_cols || screen_rows_ != config_.wingui_rows)) {
        config_.wingui_cols = screen_cols_;
        config_.wingui_rows = screen_rows_;
        config_.save();
    }
#endif
    // Before the parts of the interface go that a lookup or a rip still reports to.
    mb_lookup_.cancel();
    cd_ripper_.cancel();
    destroyWindows();
    endwin();
}

void UIManager::onWinguiLiveResize() {
    // Fires from wingui's WM_SIZE handler during the modal resize-drag, on the UI
    // thread while getch() is blocked in the drag loop. Rebuild + repaint so the
    // window shows live content instead of blanking until the drag is released.
    // Reentrancy guard: a nested WM_SIZE (should not happen mid-drag, but be safe)
    // must not recurse into a second rebuild. Same-thread, so a plain bool suffices.
    //
    // SYNCHRONOUS ON PURPOSE, and briefly was not. 1.6.1 deferred this to a flag
    // serviced from the paint tick, on the principle that drawing from inside a
    // WM_SIZE handler is wrong. The principle holds; it was not what aborted, and
    // it cost a visible regression:
    //
    // HandleSize sets PDC_n_rows/cols to the NEW size before calling us, but COLS,
    // LINES, curscr, stdscr and every win_* only change when resize_term() runs -
    // in here. Deferred, the client area is the new size while the whole curses
    // state is still the old one, so every WM_PAINT in the gap repaints the OLD
    // grid into the NEW window: unpainted margin growing, clipped shrinking, until
    // the tick catches up. Stale frame, correct frame, stale frame = the flicker
    // 1.6.0 never had. Worse, the servicer is WM_TIMER, which a held drag starves
    // (measured: zero timer messages across 344 ms of continuous motion), so the
    // stale window is not bounded by the 33 ms interval at all.
    //
    // resizeWindows()'s own comment already recorded the standard this build was
    // tuned to - an intermediate frame during a live resize-drag is visible flicker
    // on wingui, and one full repaint per tick is flicker-free. The deferral broke
    // both halves of that.
    //
    // What actually aborted was a PDCursesMod defect - a fullwidth glyph's two
    // cells split across a MAX_PACKET_LEN chunk boundary - fixed at source in
    // lib/pdcursesmod/pdcurses/refresh.c and filed upstream as #386. THAT patch is
    // the only thing preventing the abort. Scheduling never was.
    static bool in_live_resize = false;
    if (in_live_resize) return;
    in_live_resize = true;
    resizeWindows();
    in_live_resize = false;
}

// In the order of the end of the program: run(), ~UIManager(), main().
void UIManager::onWindowsEnds() {
    audio_.stop();                     // closes a recording as well
    flushBookProgress();
    flushPodcastProgress();
    lists_.save();
    config_.save();
    leave::asked().store(true);
}

// Raised from the WM_MOVING subclass. Flag only - see remoctWndProc.
void UIManager::onWinguiLiveMove() {
    live_move_pending_.store(true);
}

// The move twin of onWinguiLiveResize, and deliberately NOT the same work.
//
// NO resizeWindows() ON THIS PATH, STRUCTURALLY. A move changes no geometry, so
// the teardown/rebuild has nothing to do and every reason not to run: it is the
// path that aborted the process once already. This function cannot reach it, and
// that is a property of the code rather than of what messages happen to arrive -
// a synthetic drag in recon produced 73 stray WM_SIZE during a MOVE, and whatever
// caused that must not be able to turn a move into a relayout.
//
// THROTTLED, because WM_MOVING is not a frame clock. It arrives once per motion
// step - measured ~680/s under a fast drag - and painting on every one would cost
// several times what the starvation it fixes ever did. Rate-limited to the
// cadence the modal timer would have delivered anyway.
//
// ANIMATED SUBSET, not drawAll(). Browser and playlist are ~56% of a frame under
// playback and cannot change while a window is being dragged. The visible cost is
// that their ROW marquees freeze for the duration of the drag while the title bar
// and progress keep scrolling, and a track change mid-drag will not repaint the
// now-playing highlight. Both resolve the moment the drag ends. Accepted trade.
void UIManager::servicePendingMove() {
    if (!live_move_pending_.exchange(false)) return;
    // Small-terminal guard, matching tickFrame: resizeWindows() leaves the pane
    // windows null below the minimum size and these draws dereference them.
    if (!win_title_ || !win_cwd_ || !win_progress_ || !win_cmdline_) return;

    static std::chrono::steady_clock::time_point last_move_paint{};
    const auto now = std::chrono::steady_clock::now();
    if (now - last_move_paint < std::chrono::milliseconds(33)) return;
    last_move_paint = now;

    // Keep the spectrum alive during the drag - drawAnimatedPanes renders
    // viz_smoothed_, which only advances if the bins are recomputed.
    if (right_pane_ == RightPane::Visualizer || vizStripShown())
        computeVizBins();
    drawAnimatedPanes();   // stages; the single flush is ours
    show();
}

#ifdef PDCURSES
// Alt+Enter: toggle a borderless window that fills the current monitor, and back.
// Stripping WS_OVERLAPPEDWINDOW + covering the monitor is the standard Raymond-Chen
// borderless-fullscreen; wingui's WM_SIZE then reflows the curses grid through the
// resize callback, exactly like a drag. State is a single-window latch, so file-
// local statics are enough.
void UIManager::toggleWinguiFullscreen() {
    if (!PDC_hWnd) return;
    static bool             fs = false;
    static LONG_PTR         saved_style = 0;
    static LONG_PTR         saved_exstyle = 0;
    static WINDOWPLACEMENT  saved_wp = { sizeof(WINDOWPLACEMENT) };
    HWND h = PDC_hWnd;
    if (!fs) {
        MONITORINFO mi = { sizeof(MONITORINFO) };
        if (!GetWindowPlacement(h, &saved_wp) ||
            !GetMonitorInfo(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi))
            return;
        saved_style   = GetWindowLongPtr(h, GWL_STYLE);
        saved_exstyle = GetWindowLongPtr(h, GWL_EXSTYLE);
        // Use the EXACT monitor rect - not rounded to a cell multiple. wingui would
        // normally snap a non-multiple window down to a multiple (shrinking it under
        // the monitor: taskbar re-exposed / an edge clipped, worst on 4K where the
        // remainder is biggest), so suppress that snap for the duration. The curses
        // grid just uses the whole cells that fit; the <1-cell strip at the far edge
        // is harmless window background, and NOTHING is clipped off-screen.
        PDC_skip_size_snap = 1;
        // Strip BOTH the frame (WS_OVERLAPPEDWINDOW) AND the extended client edge that
        // wingui creates the window with (WS_EX_CLIENTEDGE). Leaving the client edge on
        // kept the client area inset from the window, so the window never read as a true
        // fullscreen app - which is what makes Windows auto-hide the taskbar.
        SetWindowLongPtr(h, GWL_STYLE,   saved_style   & ~(LONG_PTR)WS_OVERLAPPEDWINDOW);
        SetWindowLongPtr(h, GWL_EXSTYLE, saved_exstyle & ~(LONG_PTR)WS_EX_CLIENTEDGE);
        SetWindowPos(h, HWND_TOPMOST, mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        BringWindowToTop(h);
        SetForegroundWindow(h);   // ensure we're the active fullscreen window over the taskbar
        fs = true;
    } else {
        PDC_skip_size_snap = 0;   // restore stock drag-resize snapping
        SetWindowLongPtr(h, GWL_STYLE,   saved_style);
        SetWindowLongPtr(h, GWL_EXSTYLE, saved_exstyle);
        // Drop topmost, then restore the saved framed placement.
        SetWindowPos(h, HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        SetWindowPlacement(h, &saved_wp);
        fs = false;
    }
    // The style change can drop the dark chrome; re-apply so windowed mode matches
    // the OS theme again (harmless while borderless).
    applyOsTitleBarTheme();
}
#endif

void UIManager::resizeWindows() {
#if defined(REMOCT_PDCURSES)
    // PDCursesMod wingui draws its OWN GDI window - there is NO console, so the
    // GetConsoleWindow/CONOUT$ measuring used by the ncursesw-on-console build
    // (below) reports the wrong geometry here and would drive resize_term to a
    // size that mismatches the actual window: no reflow, plus an intermittent
    // crash from drawing into a stale-sized cell buffer. wingui has already
    // stored the new window size (PDC_n_rows/cols) and queued KEY_RESIZE;
    // resize_term(0, 0) adopts that pending size and refreshes LINES/COLS/stdscr
    // in one call (the canonical PDCurses idiom - its own getch.c does the same).
    resize_term(0, 0);
    getmaxyx(stdscr, screen_rows_, screen_cols_);
#elif defined(_WIN32)
    {
        int new_cols = screen_cols_, new_rows = screen_rows_;
        // Try GetConsoleWindow pixel method first
        HWND hwnd = GetConsoleWindow();
        if (hwnd) {
            RECT rect {};
            GetClientRect(hwnd, &rect);
            CONSOLE_FONT_INFOEX fi {}; fi.cbSize = sizeof(fi);
            HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
            if (GetCurrentConsoleFontEx(h, FALSE, &fi) &&
                fi.dwFontSize.X > 0 && fi.dwFontSize.Y > 0 &&
                rect.right > 0 && rect.bottom > 0) {
                new_cols = (rect.right - rect.left) / fi.dwFontSize.X;
                new_rows = (rect.bottom - rect.top) / fi.dwFontSize.Y;
            }
        }
        // Fallback: CONOUT$
        if (new_cols == screen_cols_ && new_rows == screen_rows_) {
            HANDLE hc = CreateFileA("CONOUT$", GENERIC_READ|GENERIC_WRITE,
                FILE_SHARE_READ|FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
            if (hc != INVALID_HANDLE_VALUE) {
                CONSOLE_SCREEN_BUFFER_INFO csbi {};
                if (GetConsoleScreenBufferInfo(hc, &csbi)) {
                    new_cols = csbi.srWindow.Right  - csbi.srWindow.Left + 1;
                    new_rows = csbi.srWindow.Bottom - csbi.srWindow.Top  + 1;
                }
                CloseHandle(hc);
            }
        }
        if (new_cols > 0) screen_cols_ = new_cols;
        if (new_rows > 0) screen_rows_ = new_rows;
    }
    resize_term(screen_rows_, screen_cols_);
#else
    getmaxyx(stdscr, screen_rows_, screen_cols_);
    resize_term(screen_rows_, screen_cols_);
#endif
    destroyWindows();

    // Blank stdscr so stale content outside the new bounds is wiped; clearok
    // forces a full (non-diffed) repaint on the next doupdate.
    clearok(stdscr, TRUE);
    werase(stdscr);
#if !defined(REMOCT_PDCURSES)
    // Console/ncurses: paint + FLUSH a blank frame first (belt-and-suspenders on
    // shrink). On wingui this intermediate doupdate() shows a blank frame on
    // every WM_SIZE during a live resize-drag = visible flicker; there we skip it
    // and let the single composed doupdate() below repaint cleanly (wingui
    // double-buffers its WM_PAINT, so one full repaint per tick is flicker-free).
    for (int r = 0; r < screen_rows_; ++r)
        for (int c = 0; c < screen_cols_; ++c)
            mvaddch(r, c, ' ');
    wnoutrefresh(stdscr);
    show();
#endif

    if (screen_rows_ < 9 || screen_cols_ < 40) {
        wnoutrefresh(stdscr);
        show();
        redraw_needed_.store(true);
        return;
    }

    createWindows();
    redraw_needed_.store(false);
    drawAll();
    show();  // extra flush to guarantee frame hits the terminal
}

#ifdef REMOCT_PROBE
// Slice-1 Probe A1: dump the curses colour budget once colour init completes, on
// BOTH the Awesome and Classic paths. Temporary; removed when the slice closes.
static void probeLogCaps(const char* mode) {
#ifdef _WIN32
    const char* term = "(wingui/n-a)";
#else
    const char* term = std::getenv("TERM") ? std::getenv("TERM") : "(null)";
#endif
    Log::writef("probe",
        "A1 caps mode=%s COLORS=%d COLOR_PAIRS=%d has_colors=%d can_change_color=%d TERM=%s",
        mode, COLORS, COLOR_PAIRS, (int)has_colors(), (int)can_change_color(), term);
}
#endif

void UIManager::initColours() {
    if (!has_colors()) return;
    start_color();
    use_default_colors();

    // start_color()/use_default_colors() reset the whole palette, art slots 64+ and
    // pairs 20+ included. Any pair indices we handed out are now stale, so disown the
    // art pair table; the next blit reallocates. One line here covers every caller
    // (startup, Ctrl+T, ~ reload, and whatever site is added next).
    art_pairs_key_.clear();

    // Split by mode (design spec section 6.5): theme.conf governs Classic; the named
    // truecolor palettes fully own Awesome. No layering, no 8-colour degradation of a
    // truecolor palette. Awesome sets its own pairs (incl. solid base bg) and returns.
    if (config_.awesome_mode) {
        applyAwesomeTheme();
#ifdef REMOCT_PROBE
        probeLogCaps("awesome");
#endif
        return;
    }

    // Built-in defaults (index 0 unused; slots 1..13 map to CP_*). These reproduce
    // the previous hard-coded pairs exactly, so a missing theme.conf changes nothing.
    short fg[14] = { 0,
        COLOR_CYAN,   COLOR_WHITE,  COLOR_WHITE,  COLOR_WHITE,   // title focused selected progress
        COLOR_GREEN,  COLOR_RED,    COLOR_CYAN,   COLOR_WHITE,   // status_ok status_err border dim
        COLOR_GREEN,  COLOR_YELLOW, COLOR_CYAN,   COLOR_WHITE,   // viz_low viz_mid viz_high viz_peak
        COLOR_BLACK };                                           // selected_unfocused
    short bg[14] = { 0,
        -1,           COLOR_BLUE,   COLOR_BLUE,   COLOR_BLUE,
        -1,           -1,           -1,           -1,
        COLOR_GREEN,  COLOR_YELLOW, COLOR_CYAN,   COLOR_WHITE,
        COLOR_WHITE };

    loadTheme(fg, bg);   // override in place from theme.conf (emits default on first run)

    for (short s = 1; s <= 13; ++s)
        init_pair(s, fg[s], bg[s]);

    // Visualizer fractional-tip pair: peak colour on the DEFAULT background. The
    // themed viz pairs are fg==bg solid fills (a partial block would be invisible),
    // so the sub-cell lower-block glyphs (▁..▇) need a real bg to show their height.
    init_pair(CP_VIZ_TIP, fg[CP_VIZ_PEAK], -1);
    // Segmented-LED band colours on the default bg (see header). Same fg as the
    // solid viz pairs, but a real bg so the half-block glyph shows its gap.
    init_pair(CP_VIZ_LOW_B,  fg[CP_VIZ_LOW],  -1);
    init_pair(CP_VIZ_MID_B,  fg[CP_VIZ_MID],  -1);
    init_pair(CP_VIZ_HIGH_B, fg[CP_VIZ_HIGH], -1);
    // iHeart feed/re-pin mode indicator: fixed basic yellow on the default bg, theme
    // independent, so the status tag reads the same in Classic and Awesome.
    init_pair(CP_MODE, COLOR_YELLOW, -1);
#ifdef REMOCT_PROBE
    probeLogCaps("classic");
#endif

    // Reset the root screen to transparent so Classic re-inherits the terminal bg
    // (undoes the Awesome stdscr base fill above). Pair 0 = terminal default under
    // use_default_colors().
    bkgd(COLOR_PAIR(0));
}

void UIManager::applyAwesomeTheme() {
    if (!has_colors()) return;
    // start_color()/use_default_colors() are guaranteed by the callers (initColours
    // routes here; the F8 handler re-applies after they have already run). We only
    // re-init pairs - no window rebuild - so a live cycle is just a recolour.
    const AwesomeTheme& t = kAwesomeThemes[config_.awesome_theme];

    // Semantic -> colour-pair mapping (design spec section 4.2). Every otherwise
    // transparent role takes bg = base so glyphs never sit on terminal-bg patches
    // inside a base-filled pane. The four viz pairs stay fg==bg solid fills; the
    // derived viz tip keeps a base bg so its fractional lower-block glyph shows.
    struct PairDef { short pair; unsigned fg; unsigned bg; };
    const PairDef defs[] = {
        { CP_TITLE,              t.title,    t.base     },
        { CP_FOCUSED,            t.selfg,    t.focus    },
        { CP_SELECTED,           t.selfg,    t.accent   },
        { CP_PROGRESS,           t.prog,     t.base     },
        { CP_STATUS_OK,          t.ok,       t.base     },
        { CP_STATUS_ERR,         t.err,      t.base     },
        { CP_BORDER,             t.border,   t.base     },
        { CP_DIM,                t.dim,      t.base     },
        { CP_VIZ_LOW,            t.viz_low,  t.viz_low  },
        { CP_VIZ_MID,            t.viz_mid,  t.viz_mid  },
        { CP_VIZ_HIGH,           t.viz_high, t.viz_high },
        { CP_VIZ_PEAK,           t.viz_peak, t.viz_peak },
        { CP_SELECTED_UNFOCUSED, t.text,     t.border   },
        { CP_VIZ_TIP,            t.viz_peak, t.base     },
        { CP_VIZ_LOW_B,          t.viz_low,  t.base     },   // segmented-LED band colours
        { CP_VIZ_MID_B,          t.viz_mid,  t.base     },   // on the base bg (gap above
        { CP_VIZ_HIGH_B,         t.viz_high, t.base     },   // each half-block segment)
    };

    if (COLORS >= 256 && can_change_color()) {
        // Truecolor path: dedupe the palette's unique hex values, assign custom slot
        // ids starting at 16 (0..15 reserved for base ANSI), init_color() each, then
        // reference them by slot id. Re-applying a theme re-init_colors the same slot
        // pool with new values - no leak, no window rebuild.
        std::vector<std::pair<unsigned, short>> slots;   // hex -> assigned slot id
        short next = 16;
        auto slotFor = [&](unsigned hex) -> short {
            for (const auto& s : slots) if (s.first == hex) return s.second;
            const short id = next++;
            const int r = (int)((hex >> 16) & 0xff);
            const int g = (int)((hex >> 8)  & 0xff);
            const int b = (int)( hex        & 0xff);
            auto sc = [](int c) -> short { return (short)((c * 1000 + 127) / 255); };  // 0..255 -> 0..1000
            init_color(id, sc(r), sc(g), sc(b));
            slots.push_back({ hex, id });
            return id;
        };
        for (const auto& d : defs)
            init_pair(d.pair, slotFor(d.fg), slotFor(d.bg));
    } else {
        // Fallback: map each hex to the nearest of the first min(COLORS,16) basic
        // colours by weighted RGB distance (2dr^2 + 4dg^2 + 3db^2). Graceful path for
        // TERM=xterm / terminals without can_change_color().
        struct RGB { int r, g, b; };
        static const RGB kBasic16[16] = {
            {0x00,0x00,0x00},{0x80,0x00,0x00},{0x00,0x80,0x00},{0x80,0x80,0x00},
            {0x00,0x00,0x80},{0x80,0x00,0x80},{0x00,0x80,0x80},{0xc0,0xc0,0xc0},
            {0x80,0x80,0x80},{0xff,0x00,0x00},{0x00,0xff,0x00},{0xff,0xff,0x00},
            {0x00,0x00,0xff},{0xff,0x00,0xff},{0x00,0xff,0xff},{0xff,0xff,0xff},
        };
        const int limit = (COLORS >= 16) ? 16 : (COLORS >= 8 ? 8 : (COLORS > 0 ? COLORS : 8));
        auto nearest = [&](unsigned hex) -> short {
            const int r = (int)((hex >> 16) & 0xff);
            const int g = (int)((hex >> 8)  & 0xff);
            const int b = (int)( hex        & 0xff);
            long best = -1; short bi = 0;
            for (int i = 0; i < limit; ++i) {
                const long dr = r - kBasic16[i].r, dg = g - kBasic16[i].g, db = b - kBasic16[i].b;
                const long d  = 2*dr*dr + 4*dg*dg + 3*db*db;
                if (best < 0 || d < best) { best = d; bi = (short)i; }
            }
            return bi;
        };
        for (const auto& d : defs)
            init_pair(d.pair, nearest(d.fg), nearest(d.bg));
    }

    // iHeart feed/re-pin mode indicator: fixed basic yellow on the default bg (theme
    // independent, matching the Classic path), so the status tag reads the same in both.
    init_pair(CP_MODE, COLOR_YELLOW, -1);

    // stdscr base fill: the pane/title/cwd/cmdline subwindows get a base bg via
    // wbkgd(CP_DIM) in createWindows(), but the inter-pane gutter, outer insets, and
    // any cell no subwindow covers are stdscr itself - still at the default -1, which
    // renders black. Fill the root with the same base-bg pair so no black seam shows
    // through on non-near-black bases (Zero Cool, Nord, Gruvbox). CP_DIM.bg == base in
    // Awesome; F8 re-runs applyAwesomeTheme(), so the fill tracks each theme.
    bkgd(COLOR_PAIR(CP_DIM));
}

void UIManager::loadTheme(short* fg, short* bg) {
    const std::string path = DigiConfig::themePath();

    // element name -> colour-pair slot
    struct Row { const char* name; short slot; };
    static const Row rows[] = {
        { "title",      CP_TITLE      }, { "focused",    CP_FOCUSED    },
        { "selected",   CP_SELECTED   }, { "progress",   CP_PROGRESS   },
        { "status_ok",  CP_STATUS_OK  }, { "status_err", CP_STATUS_ERR },
        { "border",     CP_BORDER     }, { "dim",        CP_DIM        },
        { "viz_low",    CP_VIZ_LOW    }, { "viz_mid",    CP_VIZ_MID    },
        { "viz_high",   CP_VIZ_HIGH   }, { "viz_peak",   CP_VIZ_PEAK   },
        { "selected_unfocused", CP_SELECTED_UNFOCUSED },
    };

    auto colourFromName = [](std::string s, short fallback) -> short {
        for (auto& c : s) c = (char)std::tolower((unsigned char)c);
        if (s == "default") return -1;
        if (s == "black")   return COLOR_BLACK;
        if (s == "red")     return COLOR_RED;
        if (s == "green")   return COLOR_GREEN;
        if (s == "yellow")  return COLOR_YELLOW;
        if (s == "blue")    return COLOR_BLUE;
        if (s == "magenta") return COLOR_MAGENTA;
        if (s == "cyan")    return COLOR_CYAN;
        if (s == "white")   return COLOR_WHITE;
        return fallback;    // unknown token -> keep current value
    };

    std::ifstream f(path);
    if (!f) {
        // First run (or user deleted it): emit a commented default built from the
        // defaults already in fg[]/bg[], so the file always matches the program.
        auto nameOf = [](short c) -> const char* {
            switch (c) {
                case COLOR_BLACK:   return "black";
                case COLOR_RED:     return "red";
                case COLOR_GREEN:   return "green";
                case COLOR_YELLOW:  return "yellow";
                case COLOR_BLUE:    return "blue";
                case COLOR_MAGENTA: return "magenta";
                case COLOR_CYAN:    return "cyan";
                case COLOR_WHITE:   return "white";
                default:            return "default";   // -1 and anything else
            }
        };
        std::ofstream o(path, std::ios::trunc);
        if (o) {
            o << "# RE-MOCT theme - colour-pair assignments (auto-generated default)\n"
                 "#\n"
                 "# Format:  element   fg   bg\n"
                 "# Colours: black red green yellow blue magenta cyan white default\n"
                 "#          'default' = the terminal's own foreground/background.\n"
                 "#\n"
                 "# NOTE: ncursesw on this build exposes only the 8 ANSI colours through\n"
                 "#       the API - no hex / RGB / 256-colour. Bold/dim/reverse are applied\n"
                 "#       by the program per-context and are not configurable here.\n"
                 "#\n"
                 "# NOTE: the viz_* rows intentionally use fg == bg. That paints a solid\n"
                 "#       filled cell for the visualizer bars - it is not a mistake.\n"
                 "#\n"
                 "# Reload live with '~' after editing.\n\n";
            for (const auto& r : rows)
                o << std::left << std::setw(20) << r.name
                  << std::setw(9) << nameOf(fg[r.slot])
                  << nameOf(bg[r.slot]) << '\n';
        }
        return;   // defaults already populated in fg[]/bg[]
    }

    auto slotFor = [&](const std::string& n) -> short {
        for (const auto& r : rows) if (n == r.name) return r.slot;
        return -1;
    };

    std::string line;
    while (std::getline(f, line)) {
        if (auto h = line.find('#'); h != std::string::npos) line.erase(h);
        std::istringstream iss(line);
        std::string elem, fgs, bgs;
        if (!(iss >> elem >> fgs >> bgs)) continue;   // need all three tokens
        short slot = slotFor(elem);
        if (slot < 0) {
            Log::write("theme", "unknown element '" + elem + "' ignored");
            continue;
        }
        fg[slot] = colourFromName(fgs, fg[slot]);
        bg[slot] = colourFromName(bgs, bg[slot]);
    }
}

bool UIManager::vizStripShown() const {
    // The Awesome full-width Spectrum strip is on screen iff we're in Awesome mode
    // and win_viz_ was created as the strip (createWindows leaves it null in Awesome
    // when the strip is toggled off or the terminal is too short). In Classic,
    // win_viz_ is the right-pane overlay, not a strip, so this is false there.
    return config_.awesome_mode && win_viz_ != nullptr;
}

void UIManager::createWindows() {
    // Awesome theme insets the two panes: a 1-col gutter on each outer edge and
    // a 1-col gap between them, giving the padded "floating panel" look. Classic
    // keeps the panes flush (gut = 0), so its geometry is byte-identical to before.
    const bool aw  = config_.awesome_mode;
    const int  gut = aw ? 1 : 0;

    // Awesome mode: a full-width Spectrum strip lives below the two panes (toggle
    // 'v', default on), shortening them by kVizStripRows. Classic keeps its
    // right-pane visualizer overlay instead - no strip. Small-terminal guard:
    // if the panes would be crushed, drop the strip and give the rows back.
    bool strip = aw && awesome_viz_strip_;
    int  viz_h = strip ? kVizStripRows : 0;
    int  pane_rows = screen_rows_ - 4 - viz_h;
    if (strip && pane_rows < kMinPaneRows) {
        strip = false; viz_h = 0; pane_rows = screen_rows_ - 4;
    }

    const int  avail_cols = screen_cols_ - (aw ? 3 : 0);   // left + mid + right gutters
    const int  left_cols  = avail_cols / 2;
    const int  right_cols = avail_cols - left_cols;
    const int  dir_x      = gut;                    // 0 classic, 1 awesome
    const int  right_x    = gut + left_cols + gut;  // == left_cols when gut == 0
    win_title_    = newwin(1,         screen_cols_, 0,              0);
    win_cwd_      = newwin(1,         screen_cols_, 1,              0);
    win_dir_      = newwin(pane_rows, left_cols,    2,              dir_x);
    win_playlist_ = newwin(pane_rows, right_cols,   2,              right_x);
    if (strip)
        // Awesome Spectrum strip, below the panes and aligned to the pane block:
        // left edge == dir's left border (dir_x), width == left pane + gutter + right
        // pane, so the right edge lands on the playlist's right border (screen_cols_-2).
        // The middle gutter is spanned so the bar field is one continuous strip.
        win_viz_ = newwin(viz_h, left_cols + gut + right_cols, 2 + pane_rows, dir_x);
    else if (!aw)
        // Classic right-pane visualizer overlay (same geometry as the queue).
        win_viz_ = newwin(pane_rows, right_cols, 2, right_x);
    else
        // Awesome with the strip hidden: no viz window this layout.
        win_viz_ = nullptr;
    win_progress_ = newwin(1,         screen_cols_, screen_rows_-2, 0);
    win_cmdline_  = newwin(1,         screen_cols_, screen_rows_-1, 0);
    // Set black background on all windows so colors render correctly
    for (WINDOW* w : {win_title_, win_cwd_, win_dir_, win_playlist_,
                      win_viz_, win_progress_, win_cmdline_}) {
        if (w) wbkgd(w, COLOR_PAIR(CP_DIM));
    }
}

void UIManager::destroyWindows() {
    auto del = [](WINDOW*& w){ if (w) { delwin(w); w = nullptr; } };
    del(win_title_); del(win_cwd_); del(win_dir_); del(win_playlist_);
    del(win_viz_);   del(win_progress_); del(win_cmdline_);
}

// Theme-aware panel border.
//  • Classic theme: behaves exactly like the previous box(w,0,0) call - the
//    caller's current attributes apply, so no migrated pane changes look.
//  • Awesome theme: draws the straight edges, then rounds the four corners with
//    ╭ ╮ ╰ ╯ in an accent colour (bright cyan when focused, dim when not). The
//    corners are drawn with the wide-char API (setcchar/add_wch) so they render
//    as single cells; the bottom-right uses ins_wch so writing the last cell can
//    never advance the cursor off-window (which would scroll/ERR). An optional
//    title is laid into the top edge, inset two cells.
void UIManager::panelFrame(WINDOW* w, const std::string& title, bool focused,
                           wchar_t icon) {
    if (!w) return;
    int rows, cols;
    getmaxyx(w, rows, cols);
    if (rows < 2 || cols < 2) return;

    if (!config_.awesome_mode) {
        box(w, 0, 0);                 // classic - identical to prior behaviour
        return;
    }

    const short  pair = focused ? CP_TITLE : CP_BORDER;  // both cyan
    const attr_t at   = focused ? A_BOLD  : A_NORMAL;     // bold vs plain (no grey dim)

    wattron(w, COLOR_PAIR(pair) | at);
    box(w, 0, 0);                                          // straight edges (ACS)
    // Corners as true wide chars - single cells, no UTF-8 byte mojibake. The
    // bottom-right uses ins_wch (insert, not add) so writing the final cell can
    // never advance the cursor off-window (which would scroll/ERR, dropping it).
    auto corner = [&](int y, int x, wchar_t glyph, bool insert) {
        cchar_t cc;
        wchar_t s[2] = { glyph, 0 };
        setcchar(&cc, s, at, pair, nullptr);
        if (insert) mvwins_wch(w, y, x, &cc);
        else        mvwadd_wch(w, y, x, &cc);
    };
    corner(0,        0,        L'\u256d', false);          // ╭ top-left
    corner(0,        cols - 1, L'\u256e', false);          // ╮ top-right
    corner(rows - 1, 0,        L'\u2570', false);          // ╰ bottom-left
    corner(rows - 1, cols - 1, L'\u256f', true);           // ╯ bottom-right
    wattroff(w, COLOR_PAIR(pair) | at);

    // Title sits in the top edge. Trim surrounding padding so callers may pass an
    // already space-padded header string and still get a clean inset label.
    if (cols > 6) {
        int tx = 2;
        // Optional Nerd Font icon - drawn via the wide API (the narrow path on
        // this build doesn't decode UTF-8, so a glyph in a char string mojibakes).
        if (config_.nerd_icons && icon) {
            cchar_t cc;
            wchar_t s[2] = { icon, 0 };
            setcchar(&cc, s, A_BOLD, pair, nullptr);
            mvwadd_wch(w, 0, 2, &cc);
            tx = 4;   // glyph + one space
        }
        size_t b = title.find_first_not_of(' ');
        size_t e = title.find_last_not_of(' ');
        if (b != std::string::npos && tx < cols - 2) {
            std::string t = " " + title.substr(b, e - b + 1) + " ";
            if ((int)t.size() > cols - tx - 2) t = t.substr(0, (size_t)(cols - tx - 2));
            wattron(w, COLOR_PAIR(pair) | A_BOLD);
            mvwaddnstr(w, 0, tx, t.c_str(), (int)t.size());
            wattroff(w, COLOR_PAIR(pair) | A_BOLD);
        }
    }
}

int UIManager::paneVisibleRows(WINDOW* w) const {
    int r, c;
    getmaxyx(w, r, c);
    (void)c;
    return config_.awesome_mode ? r - 2 : r - 1;
}

// ─────────────────────────────────────────────────────────────────────────────
// Main loop
// ─────────────────────────────────────────────────────────────────────────────
void UIManager::reconcileNextArm() {
    // Arm only while a LOCAL FILE is actively sounding. CD and stream modes never
    // preload (their transitions are hard cuts by design), stopped has nothing to
    // follow, and a podcast episode is STANDALONE - arming a music row under it
    // would let the gapless splice auto-advance an episode into the music
    // playlist, which podcasts never do (see isPlayingPodcast, cb14936).
    if (audio_.state() == PlaybackState::Stopped) return;
    if (audio_.streamMode() || audio_.cdMode()) return;
    if (isPlayingPodcast()) return;
    ::reconcileNextArm(audio_, playlist_, armed_next_, failed_next_);
}

void UIManager::flushPendingSeek() {
    if (!seek_.pending()) return;
    // The coalescer resolves to a DELTA (absolute target - live position, or the
    // accumulated relative delta) and drops it if the track changed since the seek
    // was requested (n/p or auto-advance inside the window) so it can't leak onto
    // a new track. Absolute is resolved HERE against the live position - never
    // folded at receive time (a drag stream would accumulate against a stale pos).
    // A CD's place is the drive's. The file decoder's is that of the last file, or 0.
    auto d = seek_.resolve(deck_.rowStamp(), audio_.cdMode() ? audio_.cdSource().positionSec() : audio_.positionSec());
    if (!d) return;
    last_seek_apply_ = std::chrono::steady_clock::now();
    audio_.seekBy(*d);              // the one seekBy home (the MP3 bit-reservoir fix)
    redraw_needed_.store(true);
}

void UIManager::requestSeek(double delta) {
    seek_.addRelative(delta, deck_.rowStamp());
    // Apply immediately when outside the cooldown (so a single tap is instant);
    // otherwise accumulate and let the run loop flush once the window elapses.
    using namespace std::chrono;
    if (steady_clock::now() - last_seek_apply_ >= milliseconds(100))
        flushPendingSeek();
}

void UIManager::requestSeekAbs(double target) {
    // OS scrubber SetPosition. Last-write-wins absolute lane; NOT folded to a
    // delta now (a drag emits many SetPositions in one window). Same immediate/
    // coalesce timing as the relative path.
    seek_.setAbsolute(target, deck_.rowStamp());
    using namespace std::chrono;
    if (steady_clock::now() - last_seek_apply_ >= milliseconds(100))
        flushPendingSeek();
}

// ─── OS media control (osmedia-seam) ──────────────────────────────────────────
core::MediaStatus UIManager::mediaStatus() const {
    switch (audio_.state()) {
        case PlaybackState::Playing: return core::MediaStatus::Playing;
        case PlaybackState::Paused:  return core::MediaStatus::Paused;
        default:                     return core::MediaStatus::Stopped;
    }
}

// Register the inbound split sink + the command handler. Each sink routes to the
// EXACT function the keyboard uses (no parallel transport); seek goes through the
// coalescer, never a raw seekTo. The handler only enqueues (the marshal).
void UIManager::wireMediaControl() {
    MediaRouter::Sinks s;
    s.play        = [this]{ if (audio_.state() == PlaybackState::Paused) audio_.togglePause(); };
    s.pause       = [this]{ if (audio_.state() == PlaybackState::Playing) audio_.togglePause(); };
    s.togglePause = [this]{ if (audio_.state() != PlaybackState::Stopped) audio_.togglePause(); };
    s.stop        = [this]{ audio_.stop(); };
    s.next        = [this]{ manualNext(); };
    s.prev        = [this]{ manualPrevious(); };
    s.seekAbs     = [this](double t){ requestSeekAbs(t); };
    s.seekRel     = [this](double d){ requestSeek(d); };
    media_router_.setSinks(std::move(s));
    media_->setCommandHandler([this](core::MediaEvent e){ media_router_.post(e); });
    // Hand the impl the bundled logo bytes ONCE for the empty-art floor
    // (osmedia-art-floor). logoBytes() lazy-loads remoct_logo.jpg here.
    media_->setDefaultArt(logoBytes());
}

// Nothing plays, or the title on the card is not that of what plays now.
void UIManager::forgetMedia() {
    media_->clear();
    media_last_valid_ = media_active_ = false;
    media_last_artist_.clear(); media_last_track_.clear(); media_last_art_.clear();
}

// Publish now-playing to the OS on a real change. Called from updateScrobbler's
// tail with the SAME resolved values Discord uses (no second assembler). The
// change-trigger is independent of the Discord toggle.
void UIManager::publishMedia(const std::string& artist, const std::string& track,
                             const std::string& album, const std::string& art_url,
                             const std::vector<uint8_t>& art_bytes, int pos, int dur) {
    if (!config_.os_media_control) return;
    media_last_radio_ = audio_.streamMode(); media_last_row_ = deck_.rowStamp(); media_last_file_ = audio_.currentTrack().path;      // what the title belongs to
    // Art precedence (osmedia-art-floor): resolved cover BYTES first (a local
    // file's embedded picture, or radio's resolved cover from the shared
    // radio-art machinery), then a URL, then the RE-MOCT logo floor. The
    // DECISION lives once, consumer-side.
    std::string art_eff = art_bytes.empty() ? core::floorArt(art_url) : std::string();
    // The art size joins the change trigger so a cover that RESOLVES a tick after
    // the title (the radio song-entity lookup) re-publishes on the still-current
    // song - the Discord path's deferred-art-commit, expressed via the trigger.
    std::string art_id = std::to_string(art_bytes.size()) + "|" + art_eff;
    if (artist != media_last_artist_ || track != media_last_track_ || art_id != media_last_art_) {
        media_last_artist_ = artist; media_last_track_ = track; media_last_art_ = art_id;
        media_last_valid_  = true;
        core::MediaMeta m;
        m.artist = artist; m.title = track; m.album = album;
        m.art = art_eff; m.art_bytes = art_bytes;
        media_->updateNowPlaying(m, mediaStatus(), (double)pos, (double)dur);
    }
}

// Manual next and previous. The keyboard and a Next/Previous command of the operating
// system both come here. If the disc's own list plays, they move in that list, and the
// playlist and the queue stay where they are.
bool UIManager::transportIsDisc() {
    if (audio_.state() != PlaybackState::Stopped) return deck_.discPlays();
    return cd_view_;                             // nothing plays: what is on screen decides
}

// Next and previous belong to the list that plays. If nothing does, or if that list was
// deleted, they belong to the one on screen.
void UIManager::transportList() {
    if (audio_.state() == PlaybackState::Stopped || lists_.playing() == 0) playViewed();
}

void UIManager::manualNext() {
    if (transportIsDisc()) {
        if (!deck_.discNext()) audio_.stop();
        return;
    }
    if (!playlist_.queueEmpty()) {
        if (deck_.playQueue()) return;           // a queued track has no row to move to
    }
    transportList();
    if (deck_.playlistNext()) {
        if (config_.follow_playing) setPlaylistCursor((int)playlist_.current());
    } else audio_.stop();
}

void UIManager::manualPrevious() {
    if (transportIsDisc()) { deck_.discPrevious(); return; }
    transportList();
    if (deck_.playlistPrevious() && config_.follow_playing) setPlaylistCursor((int)playlist_.current());
}

// Shift+E in [Drives]: eject the highlighted CD drive. See UIManager.h for the
// contract. drive_entry is the dir_entries_ value ("F:\" / "/dev/sr0").
void UIManager::ejectDrive(const std::string& drive_entry) {
    const std::string spec = opticalSpec(drive_entry);
    if (spec.empty()) return;

    // A rip owns the disc - ejecting mid-rip would yank the platter out from
    // under CDRipper's reads. Refuse; the user cancels the rip first (Ctrl+Y).
    if (cd_ripper_.isActive() && rip_drive_ == spec) {
        showTrackToast("Rip in progress", "Cancel it first (Ctrl+Y)", "");
        redraw_needed_.store(true);
        return;
    }

    // Stop first, if it plays from this drive: strict drives like the HL-DT require it,
    // and the handle has to be closed (the media-removal unlock runs in the device
    // destructor). Music from elsewhere goes on. Then the disc is forgotten: its list,
    // the release, the marks. CD tracks in the playlist stay and wait for it.
    if (audio_.cdMode() && audio_.cdSource().driveLetter() == spec) {
        audio_.stop();
        audio_.clearTrackEnd();
    }
    if (cdDrive() == spec) deck_.unload();
    deck_.forgetDrive(spec);
    // Send the physical eject on a fresh seam handle - for a drive RE-MOCT never
    // loaded this is the only device access (no TOC parse, open + eject + close).
    bool ok = false;
    if (auto dev = core::cdio().open(spec)) ok = dev->eject();
    // On failure, do NOTHING but toast. A "wedge-breaker" that re-read the
    // platter on the failure path was tried and REVERTED (hardware-tested): on
    // the HL-DT family raw reads RE-ASSERT the soft media-removal lock - the
    // very lock a failed eject leaves stuck - so the recovery deepened the
    // wedge and poisoned the play->stop release too. The honest state: on this
    // firmware a failed software eject leaves the button dead until the next
    // real play->stop cycle (its settle-time is what actually releases the
    // drive; reads alone reproduce the lock, not the release).

    // Clear the hint immediately - the disc is gone (or the user is about to take
    // it via the button after a failed command); F12 re-scans either way.
    cd_drives_with_media_.erase(
        std::remove(cd_drives_with_media_.begin(), cd_drives_with_media_.end(),
                    drive_entry),
        cd_drives_with_media_.end());
    showTrackToast(ok ? ("Ejected " + drive_entry)
                      : "This drive won't eject by software - stop playback and use the drive button", "", "");
    redraw_needed_.store(true);
}

// ─── The CD beside the playlist ──────────────────────────────────────────────

// "F:\\" -> "F", "/dev/sr0" -> "sr0", anything that is no optical drive -> "".
std::string UIManager::opticalSpec(const std::string& e) {
#ifdef _WIN32
    if (e.size() >= 2 && e[1] == ':') {
        const std::wstring w = { (wchar_t)(unsigned char)e[0], L':', L'\\' };
        if (GetDriveTypeW(w.c_str()) == DRIVE_CDROM) return e.substr(0, 1);
    }
#else
    if (e.rfind("/dev/sr", 0) == 0) return e.substr(5);
#endif
    return {};
}

std::vector<std::string> UIManager::opticalDrives() const {
    std::vector<std::string> out;
#ifdef _WIN32
    const DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i)
        if (mask & (1u << i))
            if (std::string d = opticalSpec(std::string(1, (char)('A' + i)) + ":\\"); !d.empty()) out.push_back(d);
#else
    std::error_code ec;
    for (fs::directory_iterator it("/dev", ec), end; !ec && it != end; it.increment(ec)) {
        const std::string nm = it->path().filename().string();
        if (nm.size() > 2 && nm.compare(0, 2, "sr") == 0
            && std::all_of(nm.begin() + 2, nm.end(), [](unsigned char c) { return c >= '0' && c <= '9'; }))
            out.push_back(nm);
    }
    std::sort(out.begin(), out.end());
#endif
    return out;
}

void UIManager::setCdView(bool on) {
    if (on && !deck_.hasOwnList()) {
        showTrackToast(cdDrive().empty() ? "No CD is loaded" : "This CD is in the playlist",
                       cdDrive().empty() ? "Load one from [Drives]" : "Load it again to see it apart", "");
        return;
    }
    right_pane_ = RightPane::Playlist;
    redraw_needed_.store(true);
    if (on == cd_view_) return;
    cd_view_ = on;
    std::swap(pl_cursor_, parked_cursor_);
    std::swap(pl_scroll_, parked_scroll_);
    // The follow-sync (F3) must not take the change of view for a change of track.
    const auto now = nowPlayingRow();
    last_now_playing_row_ = now ? (int)*now : -1;
}

// ─── Several playlists (Playlists.h) ─────────────────────────────────────────

// Show this list in the playlist area. What plays goes on, and so does its list.
void UIManager::showList(int id) {
    if (cd_view_) setCdView(false);
    right_pane_ = RightPane::Playlist;
    redraw_needed_.store(true);
    if (!lists_.has(id)) id = lists_.idAt(0);
    if (id == viewed_) return;
    if (lists_.has(viewed_)) places_[viewed_] = { pl_cursor_, pl_scroll_ };
    viewed_ = id;
    lists_.shown(id);
    const auto at = places_.find(id);
    // Not seen yet: on the track that played last.
    pl_cursor_ = at != places_.end() ? at->second.first  : (int)viewed().current();
    pl_scroll_ = at != places_.end() ? at->second.second : 0;
    pl_cursor_ = std::clamp(pl_cursor_, 0, std::max(0, (int)viewed().size() - 1));
    // The follow-sync (F3) must not take the change of view for a change of track.
    const auto now = nowPlayingRow();
    last_now_playing_row_ = now ? (int)*now : -1;
}

// Another pane in the place of the playlist, or the CD: the first press brings the
// playlist back, as F4 does.
void UIManager::cycleList(int step) {
    if (cd_view_ || right_pane_ != RightPane::Playlist) { showList(viewed_); return; }
    if (lists_.count() < 2) {
        status_msg_        = "One playlist. # shows the list of playlists";
        status_msg_ticks_  = 0;
        status_msg_yellow_ = false;
        redraw_needed_.store(true);
        return;
    }
    showList(lists_.neighbour(viewed_, step));
}

// Something on screen is being played: the list it is in is the playing one from now on.
void UIManager::playViewed() {
    if (lists_.playing() == viewed_) return;
    lists_.play(viewed_);
    play_count_.otherList();                     // whichever row it is, it is another track
}

void UIManager::setPlaylistCursor(int row) {
    if (lists_.playing() != viewed_) {
        if (const int id = lists_.playing(); id != 0) places_[id] = { row, row };      // the scroll follows when it is drawn
        return;
    }
    (cd_view_ ? parked_cursor_ : pl_cursor_) = row;
}

bool UIManager::refuseInCdView() {
    if (!cd_view_) return false;
    showTrackToast("This is the CD, not the playlist", "F4 shows the playlist", "");
    redraw_needed_.store(true);
    return true;
}

// The loaded disc is another one now, or none. Everything that was said about the old
// one goes: the synthetic paths of its rows are the same for every disc, so a mark or a
// title that stayed would be found on a disc it was never meant for.
void UIManager::onDiscChanged() {
    cd_sel_.clear();
    clearCdIdentity();
    bool other;
    {
        std::lock_guard<std::mutex> lk(mb_mutex_);
        other = mb_disc_id_ != deck_.disc().id;
        // Releases to choose from were found for the disc before.
        if (other) { mb_pick_.cands.clear(); mb_error_.clear(); }
        mb_disc_id_ = deck_.disc().id;
        mb_titles_pending_.store(false);
        mb_pick_open_pending_.store(false);
    }
    // So was an answer that is still on its way. Cancelled, so that this disc can be asked for at once.
    if (other && mb_fetching_.exchange(false)) mb_lookup_.cancel();
    if (!deck_.disc().loaded()) forgetRelease(); else dropReleaseIfDiscChanged();
    {
        // The same disc in new rows: they get its titles again.
        std::lock_guard<std::mutex> lk(mb_mutex_);
        if (!mb_release_.title.empty()) mb_titles_pending_.store(true);
    }
    if (cd_view_ && !deck_.hasOwnList()) setCdView(false);
    if (cd_view_) { pl_cursor_ = 0; pl_scroll_ = 0; }
    else          { parked_cursor_ = 0; parked_scroll_ = 0; }
    pl_cursor_ = std::clamp(pl_cursor_, 0, std::max(0, (int)shown().size() - 1));
    // Tracks of this disc that are in the playlist brought their words along.
    PlaylistManager& rows = deck_.rows();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const int n = cdTrackNumber(rows.at(i).path);
        if (n < 0) continue;
        const cdid::Note* w = deck_.note(cdid::make(deck_.disc().id, n));
        if (!w || w->title.empty()) continue;
        rows.setDisplayTitle(i, CdDeck::titleOf(n, *w));
        cd_identity_[n] = { w->title, w->artist, w->album };
        cd_identity_assumed_ = cd_identity_assumed_ || w->assumed;
    }
    if (ui_overlay_ == UIOverlay::CdAdd || ui_overlay_ == UIOverlay::RipConfirm) ui_overlay_ = UIOverlay::None;
    redraw_needed_.store(true);
}

void UIManager::forgetRelease() {
    mb_lookup_.cancel();
    mb_fetching_.store(false);
    std::lock_guard<std::mutex> lk(mb_mutex_);
    mb_error_.clear();
    mb_release_ = {};
    mb_release_disc_id_.clear();   // the stamp describes the release; it goes too
    // Disc-scoped: a medium chosen for THIS disc says nothing about the next one, and a
    // stale override would silently mislabel it.
    mb_disc_override_ = 0;
    mb_pick_.cands.clear();
}

cdid::Note UIManager::cdNoteFor(int track) const {
    cdid::Note n;
    if (auto it = cd_identity_.find(track); it != cd_identity_.end()) {
        n.artist = it->second.artist; n.title = it->second.title; n.album = it->second.album;
        n.assumed = cd_identity_assumed_;
    }
    return n;
}

std::string UIManager::cdRowTitle(int track) const {
    const PlaylistManager& rows = std::as_const(deck_).rows();
    for (std::size_t i = 0; i < rows.size(); ++i)
        if (cdTrackNumber(rows.at(i).path) == track) return rows.at(i).display_title;
    return {};
}

std::string UIManager::cdLabel() const {
    std::string s = "CD " + cdDrive();
#ifdef _WIN32
    s += ":";
#endif
    if (auto it = cd_identity_.empty() ? cd_identity_.end() : cd_identity_.begin();
        it != cd_identity_.end() && !it->second.album.empty())
        s += " " + foldForDisplay(it->second.album);
    return s;
}

// Why something from a CD does not play. True if it does.
bool UIManager::sayCdStart(CdDeck::Start st, const std::string& path) {
    redraw_needed_.store(true);
    switch (st) {
        case CdDeck::Start::Started: return true;
        case CdDeck::Start::Busy:
            if (cd_ripper_.isActive()) showTrackToast("The CD is being ripped", "Ctrl+Y cancels the rip", "");
            else                       showTrackToast("CD drive busy", "Try again", "");
            return false;
        case CdDeck::Start::NoDisc:
        case CdDeck::Start::OtherDisc: {
            const cdid::Note* w = deck_.note(path);
            showTrackToast("This CD is not in a drive", w && !w->album.empty() ? foldForDisplay(w->album)
                                                                             : "Insert it and press Enter again", "");
            return false;
        }
        case CdDeck::Start::Failed:  return false;   // as before: a file that does not open says nothing
    }
    return false;
}

bool UIManager::playPath(const std::string& path) {
    // Asked for by name: worth a look into the drives, even if one was taken before.
    if (cdid::isPath(path) && !deck_.available(path)) deck_.lookInto(opticalDrives());
    const CdDeck::Start st = deck_.startPath(path);
    if (isLoadedCDPath(path) && (st == CdDeck::Start::NoDisc || st == CdDeck::Start::OtherDisc)) {
        deck_.unload();
        showTrackToast("CD ejected", "Disc removed", "");
        return false;
    }
    return isCDTrackPath(path) ? sayCdStart(st, path) : st == CdDeck::Start::Started;
}

bool UIManager::playDiscRow(std::size_t row) {
    // A podcast episode keeps its own place and is not gone back to from here.
    const CdDeck::Start st = deck_.playDiscRow(row, !isPlayingPodcast());
    if (st == CdDeck::Start::NoDisc) {
        deck_.unload();
        showTrackToast("CD ejected", "Disc removed", "");
        return false;
    }
    if (st == CdDeck::Start::OtherDisc) {
        deck_.load(cdDrive(), false);
        showTrackToast("Another disc is in the drive", "Its tracks are shown now", "");
        return false;
    }
    return sayCdStart(st, {});
}

void UIManager::resumeSession() {
    const std::string path = deck_.session().path;
    if (cdid::isPath(path) && !deck_.available(path)) deck_.lookInto(opticalDrives());
    if (!deck_.resumeSession()) {
        if (cdid::isPath(path)) sayCdStart(CdDeck::Start::NoDisc, path);
        else                    showTrackToast("That can not be played any more", "", "");
    }
    play_count_.goesOn(path, audio_.playGeneration(), (int)playlist_.current());
    redraw_needed_.store(true);
}

// For a lookup or a rip. A drive that is busy proves nothing, so nothing is dropped for
// it; an empty one means the disc was taken out while nothing played.
bool UIManager::discThere() {
    switch (deck_.check()) {
        case CdDeck::Open::Ready: return true;
        case CdDeck::Open::Busy:
            showTrackToast("CD drive busy", "Try again", "");
            break;
        case CdDeck::Open::NoDisc:
            deck_.unload();
            showTrackToast("CD ejected", "Disc removed", "");
            break;
        case CdDeck::Open::OtherDisc:
            deck_.load(cdDrive(), deck_.disc().in_playlist);
            showTrackToast("Another disc is in the drive", "Its tracks are shown now", "");
            break;
    }
    redraw_needed_.store(true);
    return false;
}

// ─── `a`: from the CD into the playlist ──────────────────────────────────────
int UIManager::cdCursorTrack() const {
    if (pl_cursor_ < 0 || pl_cursor_ >= (int)shown().size()) return -1;
    return cdTrackNumber(shown().at((size_t)pl_cursor_).path);
}

std::vector<int> UIManager::cdMarkedTracks() const {
    std::vector<int> out;
    for (const std::string& p : cd_sel_.list())
        if (const int n = cdTrackNumber(p); n >= 0) out.push_back(n);
    std::sort(out.begin(), out.end());
    return out;
}

void UIManager::openCdAdd() {
    if (cdDrive().empty()) return;
    cd_add_sure_ = false;
    ui_overlay_  = UIOverlay::CdAdd;
    redraw_needed_.store(true);
}

void UIManager::addCdTracks(const std::vector<int>& tracks) {
    const int added = deck_.append(viewed(), tracks, [this](int n) { return cdNoteFor(n); });
    const int there = (int)tracks.size() - added;
    showTrackToast(added == 1 ? "1 CD track added to the playlist"
                              : std::to_string(added) + " CD tracks added to the playlist",
                   there > 0 ? std::to_string(there) + " there already" : "", "");
    redraw_needed_.store(true);
}

void UIManager::drawCdAdd() {
    const int BOX_W = 60, BOX_H = 12;
    WINDOW* w = newwin(BOX_H, BOX_W, std::max(0, (screen_rows_ - BOX_H) / 2), std::max(0, (screen_cols_ - BOX_W) / 2));
    if (!w) return;
    wbkgd(w, config_.awesome_mode ? COLOR_PAIR(CP_DIM) : COLOR_PAIR(0));
    werase(w);
    const char* title = " CD TO PLAYLIST ";
    panelFrame(w, title, true);
    if (!config_.awesome_mode) mvwaddstr(w, 0, (BOX_W - (int)strlen(title)) / 2, title);
    auto row = [&](int y, bool on, const std::string& t) {
        if (!on) wattron(w, A_DIM);
        const std::wstring wt = utf8_to_wide(padToWidth(t, BOX_W - 6));
        mvwaddnwstr(w, y, 3, wt.c_str(), (int)wt.size());
        if (!on) wattroff(w, A_DIM);
    };
    row(2, true, cdLabel());
    if (cd_add_sure_) {
        row(4, true, "Replace the playlist with this CD?");
        row(5, true, viewed().size() == 1 ? "1 entry will be removed from the playlist."
                                           : std::to_string(viewed().size()) + " entries will be removed from the playlist.");
        row(6, true, "Files on disk stay as they are.");
        row(9, true, "[y] replace   [Esc] back");
    } else {
        const int  n      = cdCursorTrack();
        const auto marked = cdMarkedTracks();
        row(4, n >= 0, n >= 0 ? "[1] This track: " + cdRowTitle(n) : "[1] This track: (none under the cursor)");
        row(5, !marked.empty(), marked.empty() ? "[2] Selected tracks: (none - press u to select)"
                                               : "[2] Selected tracks: " + std::to_string(marked.size()));
        row(6, true, "[3] The whole CD: " + std::to_string(deck_.allTracks().size()) + " tracks");
        row(7, true, "[4] Replace the playlist with this CD ...");
        row(9, true, "[1-4] pick   [Esc] cancel");
    }
    show(w); delwin(w);
}

void UIManager::handleCdAddInput(int ch) {
    redraw_needed_.store(true);
    if (cd_add_sure_) {
        if (ch == 'y' || ch == 'Y') {
            ui_overlay_ = UIOverlay::None;
            // The tracks are gathered before the list goes: a disc that was loaded the old
            // way has its rows in it.
            const std::string drive = cdDrive();
            if (deck_.disc().in_playlist && deck_.load(drive, false) != CdDeck::Open::Ready) {
                showTrackToast("CD drive busy", "The playlist was not changed", "");
                return;
            }
            // Another list than the playing one: what plays has no part in this.
            if (viewed_ == lists_.playing()) {
                const bool stop = audio_.state() != PlaybackState::Stopped && !deck_.discPlays();
                if (stop) audio_.stop();
                deck_.dropSession();
                playlist_.clear();
                audio_.clearNext();
            } else viewed().clear();
            addCdTracks(deck_.allTracks());
            setCdView(false);
            pl_cursor_ = 0; pl_scroll_ = 0;
        } else if (ch == 27 || ch == 'n' || ch == 'N') cd_add_sure_ = false;
        return;
    }
    if (ch == 27) { ui_overlay_ = UIOverlay::None; return; }
    if (ch == '1' && cdCursorTrack() >= 0) { ui_overlay_ = UIOverlay::None; addCdTracks({ cdCursorTrack() }); }
    else if (ch == '2' && !cd_sel_.empty()) {
        ui_overlay_ = UIOverlay::None;
        addCdTracks(cdMarkedTracks());
        cd_sel_.clear();
    }
    else if (ch == '3') { ui_overlay_ = UIOverlay::None; addCdTracks(deck_.allTracks()); }
    else if (ch == '4') cd_add_sure_ = true;
}

// ─── After a rip: the files in the place of the CD tracks ────────────────────
// Asked only if the playlist holds tracks of the disc that was ripped. Nothing is
// chosen beforehand. A file stands in the list only if the ripper read its track to the
// end, the file opens, and it is as long as the track; what fails that is counted and
// said, and its entry stays what it is.
void UIManager::offerRippedFiles() {
    cd_swap_.clear(); cd_swap_note_.clear();
    if (cd_ripper_.state() == RipState::Cancelled || rip_disc_id_.empty()) return;
    int left_out = 0;
    const auto done = cd_ripper_.ripped();
    std::vector<PlaylistEntry> ours;                          // its tracks in all playlists, each once
    lists_.each([&](PlaylistManager& l) {
        for (const PlaylistEntry& e : l.entries()) {
            std::string id; int n = 0;
            if (cdid::parse(e.path, id, n) && id == rip_disc_id_
                && std::none_of(ours.begin(), ours.end(), [&](const PlaylistEntry& x) { return x.path == e.path; })) ours.push_back(e);
        }
    });
    for (const PlaylistEntry& e : ours) {
        std::string id; int n = 0;
        cdid::parse(e.path, id, n);
        const auto it = std::find_if(done.begin(), done.end(), [&](const CDRipper::Ripped& r) { return r.track == n; });
        if (it == done.end()) continue;                       // was not asked for
        int want = n == 0 ? rip_hidden_sec_ : 0;
        for (const auto& t : rip_tracks_) if (t.number == n) want = t.duration_sec;
        std::string file;
        if (it->clean && !it->files.empty()) {
            // Several formats were written: the first in the order of the rip screen.
            file = it->files.front().path;
            std::error_code ec;
            PlaylistManager probe;                            // reads the length as the playlist does
            const bool there = fs::is_regular_file(file, ec) && fs::file_size(file, ec) > 0 && !ec
                               && probe.addTrack(file) != std::string::npos;
            if (!there || std::abs(probe.at(0).duration_sec - want) > 2) file.clear();
        }
        if (file.empty()) { ++left_out; continue; }
        cd_swap_.push_back({ e.path, file, e.display_title, false });
    }
    if (left_out > 0)
        cd_swap_note_ = std::to_string(left_out) + (left_out == 1 ? " track" : " tracks")
                      + " not offered: not read cleanly, or the file does not fit";
    if (cd_swap_.empty()) return;
    cd_swap_cursor_ = cd_swap_scroll_ = 0;
    ui_overlay_ = UIOverlay::CdReplace;
    redraw_needed_.store(true);
}

void UIManager::drawCdReplace() {
    const int BOX_W = std::min(72, std::max(40, screen_cols_));
    const int rows  = std::min((int)cd_swap_.size(), std::max(1, std::min(14, screen_rows_ - 9)));
    const int BOX_H = rows + 8;
    WINDOW* w = newwin(BOX_H, BOX_W, std::max(0, (screen_rows_ - BOX_H) / 2), std::max(0, (screen_cols_ - BOX_W) / 2));
    if (!w) return;
    wbkgd(w, config_.awesome_mode ? COLOR_PAIR(CP_DIM) : COLOR_PAIR(0));
    werase(w);
    const char* title = " RIPPED FILES INTO THE PLAYLIST ";
    panelFrame(w, title, true);
    if (!config_.awesome_mode) mvwaddstr(w, 0, (BOX_W - (int)strlen(title)) / 2, title);
    auto line = [&](int y, const std::string& t, attr_t a = A_NORMAL) {
        wattron(w, a);
        const std::wstring wt = utf8_to_wide(padToWidth(t, BOX_W - 6));
        mvwaddnwstr(w, y, 3, wt.c_str(), (int)wt.size());
        wattroff(w, a);
    };
    line(1, "The playlist has these tracks of the CD. Play the file instead?");
    panescroll::ensureVisible(cd_swap_cursor_, cd_swap_scroll_, (int)cd_swap_.size(), rows);
    for (int i = 0; i < rows; ++i) {
        const int k = cd_swap_scroll_ + i;
        if (k >= (int)cd_swap_.size()) break;
        const CdSwap& c = cd_swap_[(size_t)k];
        line(3 + i, std::string(c.chosen ? "[x] " : "[ ] ") + c.title + "  ->  "
                    + foldForDisplay(fs::path(c.file).filename().string()), k == cd_swap_cursor_ ? A_REVERSE : A_NORMAL);
    }
    if (!cd_swap_note_.empty()) line(BOX_H - 4, cd_swap_note_, A_DIM);
    const auto n = std::count_if(cd_swap_.begin(), cd_swap_.end(), [](const CdSwap& c) { return c.chosen; });
    line(BOX_H - 2, "[Space] choose  [a] all  [Enter] replace " + std::to_string(n) + "  [Esc] leave as is");
    show(w); delwin(w);
}

void UIManager::handleCdReplaceInput(int ch) {
    redraw_needed_.store(true);
    const int n = (int)cd_swap_.size();
    switch (ch) {
        case 27: case 'n': case 'N': ui_overlay_ = UIOverlay::None; cd_swap_.clear(); return;
        case KEY_UP:   case 'k': cd_swap_cursor_ = std::max(0, cd_swap_cursor_ - 1); return;
        case KEY_DOWN: case 'j': cd_swap_cursor_ = std::min(n - 1, cd_swap_cursor_ + 1); return;
        case ' ':
            if (cd_swap_cursor_ < n) {
                cd_swap_[(size_t)cd_swap_cursor_].chosen = !cd_swap_[(size_t)cd_swap_cursor_].chosen;
                if (cd_swap_cursor_ + 1 < n) ++cd_swap_cursor_;
            }
            return;
        case 'a': case 'A': {
            const bool all = std::all_of(cd_swap_.begin(), cd_swap_.end(), [](const CdSwap& c) { return c.chosen; });
            for (CdSwap& c : cd_swap_) c.chosen = !all;
            return;
        }
        case '\n': case '\r': case KEY_ENTER: {
            int done = 0;
            for (const CdSwap& c : cd_swap_) {
                if (!c.chosen) continue;
                bool some = false;
                lists_.each([&](PlaylistManager& l) { some = l.replacePath(c.entry, c.file) || some; });
                if (some) ++done;
            }
            ui_overlay_ = UIOverlay::None;
            cd_swap_.clear();
            if (done > 0) audio_.clearNext();
            showTrackToast(done == 0 ? "The playlist was not changed"
                         : done == 1 ? "1 CD track replaced by its file"
                                     : std::to_string(done) + " CD tracks replaced by their files", "", "");
            return;
        }
        default: return;
    }
}

// The parts of the loop that go on while the screen waits. Each is called from the
// loop at the place where it always stood; playbackHeldUp() is the other caller.
void UIManager::pumpMedia() {
    if (config_.os_media_control) {
        media_->pump();
        // Transport applies regardless of any open modal and during a rip as well: the
        // deck refuses the drive that is being ripped, and everything else may play.
        media_router_.drain();
    }
}

void UIManager::flushDueSeek() {
    if (seek_.pending() &&
        std::chrono::steady_clock::now() - last_seek_apply_ >= std::chrono::milliseconds(100))
        flushPendingSeek();
}

void UIManager::publishMediaPosition() {
    if (config_.os_media_control) {
        core::MediaStatus st = mediaStatus();
        if (st == core::MediaStatus::Stopped) {
            // Said once, also for a source that had no title to show.
            if (media_last_valid_ || media_active_) forgetMedia();
        } else {
            double pos = audio_.streamMode() ? (double)audio_.streamPositionSec()
                                             : audio_.positionSec();
            double dur = audio_.streamMode() ? 0.0 : audio_.durationSec();
            // CD override, mirroring drawProgress: durationSec() reads the
            // file-decoder duration, which is 0 in CD mode - without this
            // the OS card showed duration 0 for a playing CD. (Streams
            // stay 0 above: live, no meaningful duration.)
            if (audio_.cdMode()) {
                pos = (double)audio_.cdPositionSec();
                dur = (double)audio_.cdDurationSec();
            }
            media_->updatePosition(pos, dur, st);
            media_active_ = true;
        }
    }
}

void UIManager::checkSleepTimer() {
    if (sleep_minutes_ > 0) {
        auto elapsed = std::chrono::duration_cast<std::chrono::minutes>(
            std::chrono::steady_clock::now() - sleep_start_).count();
        if (elapsed >= sleep_minutes_) {
            audio_.stop();
            sleep_minutes_ = 0;
            redraw_needed_.store(true);
        }
    }
}

void UIManager::noteTrackChange() {
    // Files only: a stream or a disc leaves the last file standing in currentTrack(),
    // and the radio path (beginStream -> "Negotiating/Streaming") owns stream toasts.
    const auto& track = audio_.currentTrack();
    const bool  file  = audio_.state() != PlaybackState::Stopped && !audio_.streamMode()
                      && !audio_.streamConnecting() && !audio_.cdMode() && !isPlayingPodcast();
    if (!play_count_.begins(file, track.path, audio_.playGeneration(), (int)playlist_.current())) return;
    config_.recordPlay(track.path);
    invalidatePlayStats();   // the one thing that changes the source
    if (config_.toast_enabled)
        showTrackToast(track.title, track.artist, track.album);
}

// Run by the stand-in (StandIn.h), and only while the UI thread is held up in a
// write to the terminal or in getch(): what plays next, what is counted, the media
// keys, the sleep timer. In the loop's order. Nothing here may draw, and no caller
// of show() may hold a lock: the UI thread cannot give it back until the write ends.
void UIManager::playbackHeldUp() {
    audio_.pollEvents();
    reconcileNextArm();
    pumpMedia();
    flushDueSeek();
    updateScrobbler();
    publishMediaPosition();
    updateBookProgress();
    updatePodcastProgress();
    checkSleepTimer();
    noteTrackChange();
}

// Every write to the terminal, and the read of a key, which can write as well.
void UIManager::show()          { StandIn::Away a(stand_in_.get()); doupdate(); }
void UIManager::show(WINDOW* w) { StandIn::Away a(stand_in_.get()); wrefresh(w); }
int  UIManager::readKey() {
    StandIn::Away a(stand_in_.get());
#ifdef PDCURSES
    int ch = keyOrWake(input_wait_, kTickMs, ERR, [] { return getch(); });
    if (ch == KEY_EXIT) { leave::asked().store(true); ch = ERR; }   // the X of the window. Whatever is open: no dialog gets to see it
#else
    const auto next = [](int ms) { timeout(ms); const int c = getch(); timeout(0); return c; };
    const int ch = keyOrWake(input_wait_, kTickMs, ERR, [&] { return term_keys_.read(next, ERR); });
#endif
#ifdef _WIN32
    if (ch == ERR) napms(1);     // what blinks is only drawn in here (PDC_napms)
#endif
    return ch;
}

void UIManager::run() {
    // Directory watch - poll every ~2s for changes
    constexpr int DIR_POLL_INTERVAL = 25;
    audio_.setWake([this] { input_wait_.wake(); });
    try { dir_mtime_ = fs::last_write_time(current_dir_); } catch (...) {}

#ifndef _WIN32
    // Longer than readKey()'s own 80 ms by far, so in ordinary use it never runs.
    // Not on Windows: the program paints its own window there and is not held up.
    stand_in_ = std::make_unique<StandIn>([this] { playbackHeldUp(); },
                                          StandIn::ms(400), StandIn::ms(80));
#endif

    while (running_) {
        if (leave::asked().load()) { audio_.stop(); break; }   // as Ctrl+Q does, from anywhere
        servicePendingMove();     // WM_MOVING repaint; never touches geometry
        // Catches a live-resize raised while the drag was in progress (or after it
        // ended, when the modal paint timer has already stopped). Cheap no-op when
        // nothing is pending; guarantees the window ends up drawn at the final size.
        audio_.pollEvents();
        // XF C3: converge the armed next decoder on the resolver every tick,
        // AFTER pollEvents - its callbacks advance the playlist index, and the
        // resolver must see the post-advance state. This one poll replaces the
        // fifteen per-call-site arming sites that predated it.
        reconcileNextArm();
        // OS media control (osmedia-seam): service the transport (Linux MPRIS bus;
        // Windows no-op) then drain queued transport commands on THIS (UI) thread,
        // beside the seek flush. Commands from an OS callback are applied here, not
        // inline in the callback - the marshal. pump()/drain() are cheap no-ops when
        // media is disabled or idle.
        pumpMedia();
        // Flush a coalesced seek once the user stops hammering [/] (the cooldown
        // makes single taps instant and turns held repeats into a few seeks, not many).
        flushDueSeek();
        updateScrobbler();   // publishes now-playing to the OS on change (publishMedia)
        pollPodcastFetch();  // podcasts: install a finished feed fetch off the worker thread
        pollLibraryScan();   // library: install a finished scan off the worker thread
        pollPodcastIndexSearch(); // podcasts slice 6: install finished byterm search results
        pollPodcastDownload(); // podcasts: refresh download %, play the episode when it lands
        pollPodcastChapters(); // podcasts: open the chapter pane when a fetched document lands
        // OS media control: per-tick position refresh (cheap; the impl throttles
        // its own signal emission) + clear on the transition to stopped so the OS
        // surface does not keep a dead track. Metadata itself is pushed on change
        // by publishMedia from updateScrobbler.
        publishMediaPosition();
        // Stream-record R2: hand the polled now-playing to the recorder -
        // onTitle dedups internally (a repeat can never cut twice) and
        // no-ops when idle/split-off, so the unconditional per-tick call is
        // safe; the fetch is one the scrobbler/art paths already make. The
        // panel refreshes its live state at ~2 Hz (80 ms ticks x 6).
        if (audio_.streamMode()) {
            const bool recording = audio_.streamRecorder().recording();
            // Drive the SAME radio-art machinery the Info pane uses (single-
            // in-flight guard, negative cache, provider order: station cover
            // then an iTunes/Deezer song-entity lookup) whenever radio art is
            // WANTED - for the recorder OR the OS media card - so radio_bytes_
            // resolves even with the pane closed and nothing recording. This is
            // the same resolution the Discord path does; radio_bytes_ is the one
            // home, reused here instead of a second lookup.
            if (recording || config_.os_media_control) {
                std::string np = audio_.streamNowPlaying();
                std::string artist, title;
                std::string key = radioSongIdentity(np, artist, title);
                radioArtPickup(key);
                if (!key.empty()) radioArtKick(artist, title, key);
                else radioArtFloor(key);   // metadata dip: reset so the song's
                                           // return re-kicks (radio-art-refresh-fix)
                if (recording) {
                    audio_.streamRecorder().onTitle(np);
                    // Hand the resolved image to the recorder keyed by the RAW
                    // now-playing (matches cut_raw_ at tag time). Once per title.
                    if (!key.empty() && radio_bytes_key_ == key && radio_bytes_resolved_ &&
                        !radio_bytes_.empty() && np != rec_art_pushed_key_) {
                        rec_art_pushed_key_ = np;
                        audio_.streamRecorder().onArt(np, radio_bytes_);
                    }
                }
            }
            if (recording && ui_overlay_ == UIOverlay::RecPanel && (++rec_panel_tick_ % 6) == 0)
                redraw_needed_.store(true);
        }
        // [REC] pulse driver: a redraw every ~0.64s while recording so the
        // badge breathes (one atomic read per tick when idle).
        if (audio_.streamRecorder().recording() && (++rec_pulse_tick_ % 8) == 0) {
            ++rec_pulse_;
            redraw_needed_.store(true);
        }
        // batch-r128: scan progress on the status line (~1 Hz) + the summary
        // toast when the worker finishes. All reads are cheap atomics.
        if (gain_scan_.running()) {
            static int rg_tick = 0;
            if ((++rg_tick % 12) == 0) {
                rip_status_ = "ReplayGain " + std::to_string(gain_scan_.index()) + "/" +
                              std::to_string(gain_scan_.total()) + "  " +
                              foldForDisplay(gain_scan_.currentFile());
                rip_msg_ticks_ = 0;
                redraw_needed_.store(true);
            }
        }
        if (gain_scan_.takeFinished()) {
            std::string sum = std::to_string(gain_scan_.tagged()) + " tagged, " +
                              std::to_string(gain_scan_.skipped()) + " already had gain, " +
                              std::to_string(gain_scan_.errors()) + " error(s)";
            if (gain_scan_.wavNoted() > 0)
                sum += ", " + std::to_string(gain_scan_.wavNoted()) + " wav skipped";
            showTrackToast(gain_scan_.cancelled() ? "ReplayGain scan cancelled"
                                                  : "ReplayGain scan done", sum, "");
            rip_status_.clear();
            redraw_needed_.store(true);
        }
        // convert-core: the same status-line/toast shape as the RG scan.
        if (convert_job_.running()) {
            static int cv_tick = 0;
            if ((++cv_tick % 12) == 0) {
                rip_status_ = "Converting " + std::to_string(convert_job_.index()) + "/" +
                              std::to_string(convert_job_.total()) + "  " +
                              foldForDisplay(convert_job_.currentFile());
                rip_msg_ticks_ = 0;
                redraw_needed_.store(true);
            }
        }
        if (convert_job_.takeFinished()) {
            std::string sum = std::to_string(convert_job_.converted()) + " converted, " +
                              std::to_string(convert_job_.skipped()) + " skipped, " +
                              std::to_string(convert_job_.errors()) + " error(s)";
            showTrackToast(convert_job_.cancelled() ? "Convert cancelled"
                                                    : "Convert done", sum, "");
            rip_status_.clear();
            redraw_needed_.store(true);
        }
        updateBookProgress();
        updatePodcastProgress();   // podcasts: episode resume latch + progress persist
        // Async stream connect/fail confirmation toasts. Un-gated at slice 5:
        // this was #ifdef _WIN32 slice-1 scaffolding from when notify was a
        // Linux no-op. Streams are ported (slices 2/3) and every dep here is
        // portable - takeStreamConnected/Failed are plain atomics, stationLabel/
        // streamUrl already run on Linux via drawProgress. Windows is a
        // preprocessed non-event (the block already compiled under _WIN32); this
        // only ADDS the toasts to the Linux build. The file-track toast below
        // deliberately skips streams (curIsStream), so these own stream toasts -
        // no double toast. (Dos-found closing slice 5: "Streaming"/"FAILED"
        // toasts were dead on Linux - same class as 4f0b240 / 91caf7a.)
        if (audio_.takeStreamConnected()) {
            // Label from the URL actually streaming, not playlist_.current(): a
            // station launched from the override queue has no playlist row, so
            // current() is stale (the prior file) and would mislabel the toast.
            std::string t = stationLabel(audio_.streamUrl());
            showTrackToast("Streaming", t, "");
        }
        // The reason also goes to the message line: a notification may be turned off.
        auto radioProblem = [&](const char* what, const std::string& why) {
            showTrackToast(what, why, "");
            status_msg_ = foldForDisplay(why.empty() ? std::string(what) : what + (": " + why));
            status_msg_ticks_ = 0;
            status_msg_yellow_ = true;
            redraw_needed_.store(true);
        };
        if (audio_.takeStreamFailed())
            radioProblem("Radio stream connect FAILED", audio_.streamLastError());

        // A stream that was playing and has now died for good. The producer
        // exhausts its reconnect budget and returns; nothing else moved, so the
        // app sat in stream mode showing [BUFFERING] forever - indistinguishable
        // from a stream that is merely slow, which is the one thing that marker
        // must never be able to mean. Poll here rather than latch: takeStreamFailed
        // is the CONNECT worker's latch and giving it a second meaning would make
        // its name untrue.
        //
        // stop() rather than bespoke teardown, and the order matters: its first
        // act is endRecording(), so a stream that dies mid-recording finalizes the
        // capture instead of leaving the file open forever.
        if (audio_.streamLost()) {
            const std::string why = audio_.streamLastError();
            audio_.stop();                       // clears stream mode -> this cannot re-fire
            // A recording that was played to its end is not a loss.
            radioProblem(why == "the stream has ended" ? "Radio" : "Stream lost", why);
        }

        // A recording that ended by itself (disk full, or a format that cannot be copied)
        // says so, also when its panel is closed.
        if (audio_.streamRecorder().recording()) rec_was_on_ = true;
        else if (rec_was_on_) {
            rec_was_on_ = false;
            const std::string why = audio_.streamRecorder().lastError();
            if (!why.empty()) { audio_.endRecording(); radioProblem("Recording stopped", why); }
        }

        // Windows-console size poll + forced ~80ms repaint. This whole heartbeat is
        // a Windows-ONLY workaround: ConPTY (Windows Terminal/conhost) doesn't
        // deliver KEY_RESIZE reliably, so we poll the window rect and force a full
        // repaint. wingui (REMOCT_PDCURSES) repaints its own GDI window and Linux
        // ncursesw gets real KEY_RESIZE via SIGWINCH - neither needs this, and the
        // unconditional redraw_needed_ every tick just churns the panes (flicker /
        // input-timing glitches). So gate it to the Windows console build only;
        // everywhere else, KEY_RESIZE + the per-change redraw triggers + the
        // lightweight per-tick draw (title/cwd/progress/viz) cover everything.
#if !defined(REMOCT_PDCURSES) && defined(_WIN32)
        static int resize_poll = 0;
        if (++resize_poll >= 1) {
            resize_poll = 0;
            int new_cols = screen_cols_, new_rows = screen_rows_;

            // Windows Terminal ConPTY workaround:
            // GetConsoleScreenBufferInfo returns stale data.
            // Use the actual Win32 window rect + font metrics instead.
            HWND hwnd = GetConsoleWindow();
            if (hwnd) {
                RECT rect {};
                GetClientRect(hwnd, &rect);
                int px_w = rect.right  - rect.left;
                int px_h = rect.bottom - rect.top;
                if (px_w > 0 && px_h > 0) {
                    // Get font size from current console font
                    CONSOLE_FONT_INFOEX fi {};
                    fi.cbSize = sizeof(fi);
                    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
                    if (GetCurrentConsoleFontEx(h, FALSE, &fi) &&
                        fi.dwFontSize.X > 0 && fi.dwFontSize.Y > 0) {
                        new_cols = px_w / fi.dwFontSize.X;
                        new_rows = px_h / fi.dwFontSize.Y;
                    }
                }
            }

            // Fallback: try CONOUT$
            if (new_cols == screen_cols_ && new_rows == screen_rows_) {
                HANDLE hc = CreateFileA("CONOUT$", GENERIC_READ|GENERIC_WRITE,
                    FILE_SHARE_READ|FILE_SHARE_WRITE, nullptr,
                    OPEN_EXISTING, 0, nullptr);
                if (hc != INVALID_HANDLE_VALUE) {
                    CONSOLE_SCREEN_BUFFER_INFO csbi {};
                    if (GetConsoleScreenBufferInfo(hc, &csbi)) {
                        new_cols = csbi.srWindow.Right  - csbi.srWindow.Left + 1;
                        new_rows = csbi.srWindow.Bottom - csbi.srWindow.Top  + 1;
                    }
                    CloseHandle(hc);
                }
            }

            if (new_cols > 0 && new_rows > 0 &&
                (new_cols != screen_cols_ || new_rows != screen_rows_)) {
                screen_cols_ = new_cols;
                screen_rows_ = new_rows;
                resizeWindows();
            }
            redraw_needed_.store(true);
        }
#endif

        // Force redraw when lyrics active (sync with playback position)
        if (right_pane_ == RightPane::Lyrics)
            redraw_needed_.store(true);

        // Sleep timer check
        checkSleepTimer();

        // Slice 3: the old stopped-state media poll here was removed. Slice 1
        // proved it never checked real media - stop() closes the handle, so it
        // only ever ran checkMedia() on a null handle (always false) and became a
        // 6-second timer that purged the CD rows + MB metadata of a stopped-but-
        // loaded disc. A stopped-but-loaded disc is now a normal, persistent state
        // (rows survive; the [CD] tag and the album follow the deck's disc). We cannot
        // poll an open idle drive either (probe B2: it spins the drive up audibly,
        // and the syscall returns before the motor is at speed so latency can't
        // see it). Eject-while-stopped is instead noticed at the next thing somebody
        // asks of the disc (CdDeck::check, CdDeck::ensureOpen).

        // When CD is playing, use the reader thread's media_removed_ flag
        if (audio_.cdMode() && audio_.cdSource().mediaRemoved()) {
            // Silence, and nothing starts by itself: not the playlist, and not what played
            // before the disc. Its tracks in the playlist stay and wait for it.
            const std::string drive = audio_.cdSource().driveLetter();
            if (cd_ripper_.isActive() && rip_drive_ == drive) cd_ripper_.cancel();
            audio_.stop();
            audio_.clearTrackEnd();
            if (drive == cdDrive()) deck_.unload();
            deck_.forgetDrive(drive);
            showTrackToast("CD ejected", "Disc removed", "");
            ui_overlay_ = UIOverlay::None;
            redraw_needed_.store(true);   // scroll: invariant reveals the clamped cursor
        }
        if (lists_.tick())
            redraw_needed_.store(true);
        if (const std::string why = lists_.takeError(); !why.empty())
            showTrackToast("The playlists could not be saved", why, "");
        if (const std::string name = lists_.takeKept(); !name.empty()) {
            status_msg_        = foldForDisplay("Playlist changed by two players, the other version is there from the next start: " + name);
            status_msg_ticks_  = 0;
            status_msg_yellow_ = true;
            redraw_needed_.store(true);
        }
        // A lookup that asks again shows it in the header.
        if (const int n = mb_lookup_.attempt(); n != mb_attempt_shown_) { mb_attempt_shown_ = n; redraw_needed_.store(true); }
        // Clear MB error message after ~5 seconds (62 ticks * 80ms)
        static int mb_err_ticks = 0;
        {
            std::lock_guard<std::mutex> lk(mb_mutex_);   // mb_error_ written by worker threads
            if (!mb_error_.empty()) {
                if (++mb_err_ticks > 62) {
                    mb_error_.clear(); mb_err_ticks = 0; redraw_needed_.store(true);
                }
            } else mb_err_ticks = 0;
        }
        if (mb_titles_pending_.exchange(false)) {
            // A worker cached a release; apply its titles to playlist_ here on the
            // UI thread. Snapshot under the lock so a concurrent worker write to
            // mb_release_ can't tear the copy.
            MBRelease rel_snapshot;
            { std::lock_guard<std::mutex> lk(mb_mutex_); rel_snapshot = mb_release_; }
            const DiscPick applied = applyReleaseTitles(rel_snapshot);
            // ONE place decides that the medium stage is needed, so every route
            // into a release - ^R with one candidate, ^R with several, ^F - gets
            // the same treatment without each remembering to ask.
            //
            // ARM A FLAG, do not open here. Opening on the spot required the
            // screen to be free on this exact tick, and after a ^F pick it is
            // not: that callback raises mb_titles_pending_ AND
            // mb_search_close_pending_ together, this block runs first, and the
            // search modal is still up - so the guard failed, the flag was
            // already consumed, and the stage never opened at all. A ^F pick
            // that landed on an ambiguous release silently kept disc 1, which is
            // the exact defect this feature exists to remove, reintroduced by a
            // drain order. The flag survives ticks; it does not care what is on
            // screen or in what order the modals close.
            //
            // Not armed while the picker itself is up, or escaping stage 1 would
            // re-arm and reopen it forever.
            mb_medium_pending_ = applied.ambiguous()
                              && ui_overlay_ != UIOverlay::MBPick;
            redraw_needed_.store(true);
        }
        // A disc-ID lookup came back with more than one release: open the picker
        // here, on the UI thread. Overlays are UI-thread state (the reason
        // mb_search_close_pending_ exists), so the worker only raises a flag.
        if (mb_pick_open_pending_.exchange(false)) {
            std::size_t n = 0;
            { std::lock_guard<std::mutex> lk(mb_mutex_); n = mb_pick_.cands.size(); }
            if (n >= 2 && ui_overlay_ == UIOverlay::None) {
                mb_pick_return_ = UIOverlay::None;   // opened from the main view
                mb_pick_.stage  = 0;
                mb_pick_.cursor = 0;
                ui_overlay_     = UIOverlay::MBPick;
                redraw_needed_.store(true);
            }
        }
        if (mb_search_close_pending_.load()) {
            mb_search_close_pending_.store(false);
            mb_search_ = {};
            if (mb_search_win_) { delwin(mb_search_win_); mb_search_win_ = nullptr; }
            ui_overlay_ = UIOverlay::None;
            redraw_needed_.store(true);
        }
        // The medium stage opens as soon as the screen is free, whatever freed
        // it. Deliberately AFTER the search-modal close above, so a ^F pick that
        // resolves to an ambiguous release gets asked on the very next pass
        // rather than never.
        serviceArtPicker();   // art index + preview thumbnails, both async
        if (mb_medium_pending_ && ui_overlay_ == UIOverlay::None) {
            mb_medium_pending_ = false;
            mb_pick_return_    = UIOverlay::None;   // opened from the main view
            MBRelease r;
            { std::lock_guard<std::mutex> lk(mb_mutex_); r = mb_release_; }
            openMediumStage(r, cdTrackCount());
        }
        {
            std::lock_guard<std::mutex> lk(mb_mutex_);   // mb_status_ written by worker threads
            if (!mb_status_.empty()) {
                if (++mb_status_ticks_ > MB_STATUS_LIFETIME) {
                    mb_status_.clear();
                    mb_status_ticks_ = 0;
                    redraw_needed_.store(true);
                }
            }
        }
        takeRipWords();
        tellUnreadSectors();
        tellDisplacedPlaylist();
        if (!rip_status_.empty() && !rip_hold_ && !cd_ripper_.isActive()) {
            // Post-completion linger only (this branch runs after !isActive; per-track
            // statuses during an active rip are held by the else-if below and never
            // expire here). ~5s to match podcast-download completion. This line is
            // shared by rip / ReplayGain-scan / convert completion, so all three
            // finished-operation messages now linger the same ~5s.
            if (++rip_msg_ticks_ > 60) {
                rip_status_.clear();
                rip_msg_ticks_ = 0;
                redraw_needed_.store(true);
            }
        } else if (cd_ripper_.isActive()) {
            rip_msg_ticks_ = 0;
        }
        // Podcast download status: pinned while downloading, then lingers ~5s after
        // it finishes (>60 ticks * ~80ms), matching the rip-line pattern.
        if (!podcast_dl_status_.empty() && !podcast_dl_active_.load()) {
            if (++podcast_dl_ticks_ > 60) {
                podcast_dl_status_.clear();
                podcast_dl_ticks_ = 0;
                redraw_needed_.store(true);
            }
        } else if (podcast_dl_active_.load()) {
            podcast_dl_ticks_ = 0;
        }
        // Feed-fetch working state: keep the "Loading ..." status alive for the whole
        // fetch, but ONLY while status_msg_ still holds that exact text - so an
        // unrelated status set mid-fetch expires on its own instead of being pinned.
        if (podcast_fetch_active_.load() && !podcast_fetch_pin_.empty()
            && status_msg_ == podcast_fetch_pin_) {
            status_msg_ticks_ = 0;
        }
        // Age the [THEME:name] cwd tag (~10s). Repaint only at the fade point
        // (bold -> dim) and when it is removed - the tag is static in between, so
        // no per-tick repaint (stays flash-free on wingui).
        if (theme_tag_ticks_ < kThemeTagGoneTick) {
            ++theme_tag_ticks_;
            if (theme_tag_ticks_ == kThemeTagFadeTick ||
                theme_tag_ticks_ == kThemeTagGoneTick)
                redraw_needed_.store(true);
        }
        // Expire the transient cmdline warning after ~5s (63 ticks * 80ms).
        if (!warn_msg_.empty() && ++warn_msg_ticks_ > 62) {
            warn_msg_.clear();
            warn_msg_ticks_ = 0;
            redraw_needed_.store(true);
        }
        // Expire the cmdline status line (same cadence as rip_status_).
        // CD-S3: ~2s for a message that pinned itself as short-lived, ~5s for
        // everything else. The pin is compared by TEXT, so the short life cannot
        // outlive its own message and land on the next one.
        {
            const int ttl = (!status_short_pin_.empty() && status_msg_ == status_short_pin_)
                          ? 25    // ~2s at the 80ms loop tick
                          : 60;   // ~5s, unchanged for every existing caller
            if (!status_msg_.empty() && ++status_msg_ticks_ > ttl) {
                status_msg_.clear();
                status_msg_ticks_ = 0;
                status_short_pin_.clear();
                redraw_needed_.store(true);
            }
        }
        noteTrackChange();

        // The rip has ended: are there CD tracks in the playlist it made files of?
        // Asked when the screen is free, so the flag stays until then.
        if (cd_ripper_.isActive()) rip_was_active_ = true;
        else if (rip_was_active_ && ui_overlay_ == UIOverlay::None && !goto_active_) {
            rip_was_active_ = false;
            offerRippedFiles();
        }
        // Something else was started while the disc's list played: what is on screen
        // follows what is heard.
        if (audio_.state() != PlaybackState::Stopped) session_told_ = false;
        else if (deck_.session().valid && !session_told_) {      // the way back, said once
            session_told_ = true;
            status_msg_ = "Space goes on with what played before the CD";
            status_msg_ticks_ = 0; status_msg_yellow_ = true;
        }
        if (const bool cd = deck_.discPlays(); cd != cd_was_playing_) {
            cd_was_playing_ = cd;
            if (!cd && cd_view_ && audio_.state() != PlaybackState::Stopped) setCdView(false);
        }

        // Follow-the-playing-row (F3): snap the cursor on ANY now-playing change
        // (file, CD, stream), not just playlist_.current() changes - starting a
        // stream never moves current(), so a song->radio or CD->radio transition
        // was invisible to the cur-gated block above (launch sites set pl_cursor_
        // directly, which is why launching a station worked). Keyed off
        // nowPlayingRow() as before: nullopt (queue-launched station, nothing
        // playing) resets the marker and leaves the cursor put. Runs every tick;
        // nowPlayingRow() is one playlist scan. The cursor snap has exactly one
        // owner - this block; scroll follows via the draw-time invariant (slice 5).
        if (config_.follow_playing) {
            if (auto row = nowPlayingRow(); row) {
                if ((int)*row != last_now_playing_row_) {
                    last_now_playing_row_ = (int)*row;
                    if (pl_cursor_ != (int)*row) {
                        pl_cursor_ = (int)*row;
                        redraw_needed_.store(true);
                    }
                }
            } else {
                last_now_playing_row_ = -1;
            }
        }

        // ── 2. GRAB INPUT after geometry is confirmed valid ──
        int ch = readKey();

        // KEY_RESIZE or Ctrl+L: force layout recalculation and redraw
        if (ch == KEY_RESIZE || ch == 12) {
            resizeWindows();
            continue;
        }

        // ── 3. HANDLE INPUT before drawing ──
        // Draw AFTER the key is applied, so a keypress takes effect in this SAME
        // iteration. (Previously the draw ran first and a keypress only showed on
        // the next loop - and the next getch() blocks up to ~80ms first, so every
        // pane switch / action carried up to ~80ms latency. Very sluggish on Linux
        // where nothing else was forcing an interim repaint.) Modal-open handlers
        // set redraw_needed_ themselves, so the draw block below paints them too.
        if (ch != ERR) {
            if (goto_active_)
                handleGotoInput(ch);
            else if (ui_overlay_ == UIOverlay::MBSearch)
                handleMBSearchInput(ch);
            else if (ui_overlay_ == UIOverlay::MBPick)
                handleMBPickInput(ch);
            else if (ui_overlay_ == UIOverlay::ArtPick)
                handleArtPickInput(ch);
            else
                handleInput(ch);
            if (ui_overlay_ == UIOverlay::None)
                redraw_needed_.store(true);
        }

        // Periodically check if the current directory changed on disk.
        //
        // SLICE 17: the guard was `!in_drive_list_` - one flag out of ten, six
        // sections out of date. In [Library], [Radio], [Podcasts], [FAVs],
        // [Recent] or [Books] the poll still ran, still stat'd current_dir_ (which
        // holds wherever the FOLDER BROWSER was, not what is on screen), and on any
        // difference called refreshDir() - the function that tears every section
        // down. The section evicted itself and the pane reverted to the last
        // browsed folder. Reported on Linux under /mnt/hgfs, where the mtime moves
        // unprompted; measured to fire on Windows NTFS too, as soon as anything
        // writes into that folder.
        //
        // The precondition is "the browser is showing current_dir_", and
        // inVirtualSection() is how that is known - not a list of sections that
        // happens to be equivalent today.
        if (!inVirtualSection() && ++dir_poll_ticks_ >= DIR_POLL_INTERVAL) {
            dir_poll_ticks_ = 0;
            try {
                auto mtime = fs::last_write_time(current_dir_);
                if (mtime != dir_mtime_) {
                    dir_mtime_ = mtime;
                    int saved_cursor = dir_cursor_;
                    int saved_scroll = dir_scroll_;
                    refreshDir();
                    // Restore cursor position if still valid
                    dir_cursor_ = std::min(saved_cursor, (int)dir_entries_.size() - 1);
                    dir_scroll_ = std::min(saved_scroll, std::max(0, (int)dir_entries_.size() - 1));
                    redraw_needed_.store(true);
                }
            } catch (...) {}
        }

        tickFrame();
    }
    stand_in_.reset();
    audio_.setWake({});
}

// wingui-move-repaint: one frame of the main loop's post-input body - advance the
// per-tick animation (marquee scroll, viz bins, Awesome progress breath) and run the
// draw block. Extracted from run() so the modal-move paint tick (onWinguiPaintTick)
// renders identically to a normal loop tick - overlay compositing and the input-bar
// cursor re-home included, no divergence.
void UIManager::tickFrame() {
    // Force redraw when marquee is scrolling so title updates every tick
    {
        const auto& track = audio_.currentTrack();
        std::string np = track.artist.empty() ? track.title : track.artist + " - " + track.title;
        std::string right_approx = "  RE-MOCT " REMOCT_VERSION_TAG " ";
        int max_np = screen_cols_ - (int)right_approx.size() - 4;
        // Measured the way drawTitleBar actually renders it: folded, in COLUMNS.
        // Raw TrackInfo makes byte length a bad proxy - a CJK title is three bytes
        // per column and would trip this marquee test while still fitting the bar.
        if (!np.empty() && max_np > 0 && dispWidth(foldForDisplay(np)) > max_np)
            redraw_needed_.store(true);
    }

    // Advance shared text scroll offset on wall-clock timer (~300ms per step)
    // Using clock time instead of tick count so keypress rate doesn't affect speed
    {
        static auto last_scroll = std::chrono::steady_clock::now();
        auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::milliseconds>(
                now - last_scroll).count() >= 300) {
            last_scroll = now;
            ++text_scroll_offset_;
            redraw_needed_.store(true);
        }
    }

    // Always recompute viz bins so bars animate smoothly (Classic right-pane
    // overlay OR the Awesome full-width strip).
    if (right_pane_ == RightPane::Visualizer || vizStripShown())
        computeVizBins();

    // Animate the breathing progress head - only in Awesome mode while playing,
    // so Classic mode keeps its repaint-on-change cadence (no extra cost).
    if (config_.awesome_mode && audio_.state() == PlaybackState::Playing)
        redraw_needed_.store(true);

    // Terminal too small: resizeWindows() destroyed the pane windows and
    // returned without recreating them (see its size guard). Both draw paths
    // below dereference those windows (getmaxyx / wnoutrefresh), which crashes
    // on a null WINDOW*. Paint a safe notice straight onto stdscr and skip all
    // pane drawing until the terminal grows back to a usable size.
    if (!win_dir_ || !win_title_ || !win_playlist_ ||
        !win_progress_ || !win_cmdline_) {
        werase(stdscr);
        if (screen_rows_ > 0 && screen_cols_ > 0) {
            const char* m1 = "Terminal too small";
            const char* m2 = "(min 40 x 9)";
            int y  = screen_rows_ / 2;
            int x1 = (screen_cols_ - (int)strlen(m1)) / 2; if (x1 < 0) x1 = 0;
            int x2 = (screen_cols_ - (int)strlen(m2)) / 2; if (x2 < 0) x2 = 0;
            mvaddnstr(y, x1, m1, screen_cols_);
            if (y + 1 < screen_rows_) mvaddnstr(y + 1, x2, m2, screen_cols_);
        }
        wnoutrefresh(stdscr);
        show();
        redraw_needed_.store(false);
    } else
    if (redraw_needed_.load()) {
        // slice 6: overlay dispatch is common - RipConfirm is live on Linux
        // (^Y rip). MBSearch draw/input handlers are portable too; the overlay
        // just never opens on Linux because ^F (case 6) stays gated.
        if (ui_overlay_ != UIOverlay::None) {
            // viz-live-under-overlay: composite the animated panes UNDER the
            // popup so the marquee/spectrum keep moving behind it, then redraw
            // the overlay last (its wrefresh flushes with the popup written
            // last -> stays on top, one doupdate, no flicker).
            drawAnimatedPanes();
            drawOverlay();
            overlay_drawn_ = ui_overlay_;   // remember what's on screen for the dismiss repaint
            redraw_needed_.store(false);
        } else {
        // popup-artifact-repaint: any overlay -> None transition (all 5 types, all
        // 13 dismiss sites) lands here; restore the cells the popup clobbered before
        // the full redraw. Cheap no-op when no overlay was up.
        if (overlay_drawn_ != UIOverlay::None) { repaintAfterOverlay(); overlay_drawn_ = UIOverlay::None; }
        drawAll();
        redraw_needed_.store(false);
        }
    } else {
        if (ui_overlay_ != UIOverlay::None) {
            // Quiet tick with a popup up: keep the animated panes alive under it
            // (same composite as above). doupdate diffing makes this a no-op when
            // nothing actually changed, so idle playback never busy-repaints.
            drawAnimatedPanes();
            drawOverlay();
        } else {
        drawAnimatedPanes();
        show();
        }
    }
}

// wingui-move-repaint: fires from a timer inside Windows' modal move/size loop
// (WM_ENTERSIZEMOVE -> SetTimer), on the UI thread while getch() is blocked. Render
// one frame so the marquee/spectrum keep animating while the title bar is held.
// Unlike onWinguiLiveResize this must NOT resizeWindows() - a move has no size
// change. Reentrancy-guarded (same-thread bool) exactly like onWinguiLiveResize.
void UIManager::onWinguiPaintTick() {
    static bool in_paint_tick = false;
    if (in_paint_tick) return;
    in_paint_tick = true;
    // Covers the case WM_MOVING does not: a held but STATIONARY drag, where no
    // motion messages arrive and the timer is free to fire. Measured: 44 timer
    // ticks in an idle window inside the same modal loop, zero WM_MOVING.
    servicePendingMove();
    tickFrame();
    in_paint_tick = false;
}

// viz-live-under-overlay: the animated background pane set - staged (wnoutrefresh)
// but NOT flushed here, so the caller controls the single doupdate (either its own,
// or an overlay draw fn's wrefresh compositing the popup on top). This is the exact
// set the no-overlay light path used to inline; kept in one place so "what animates"
// has one definition. Dir/playlist panes are deliberately excluded (they don't
// animate; repaintAfterOverlay restores them on dismiss).
void UIManager::drawAnimatedPanes() {
    drawTitleBar();
    drawCwd();
    drawProgress();
    // Animate the spectrum: Classic right-pane overlay OR the Awesome strip.
    if (right_pane_ == RightPane::Visualizer || vizStripShown()) {
        drawVisualizer();
        wnoutrefresh(win_viz_);
    }
    wnoutrefresh(win_title_);
    wnoutrefresh(win_cwd_);
    wnoutrefresh(win_progress_);
    // Input bar open: the pane refreshes above leave the hardware cursor parked in
    // the progress/spectrum window, so with curs_set(1) it blinks in the panes
    // instead of the text field. Re-stage the cmdline LAST to re-home it. drawAll()
    // already does this; this patches the quiet-tick path (reproduces as "straight
    // to Shift+S at startup, no signal"). No-op under a popup (goto_active_ is false
    // then, so the overlay-composite callers are unaffected).
    if (goto_active_) drawCmdLine();   // -> drawGotoBar() re-wmoves + wnoutrefresh(win_cmdline_)
}

void UIManager::drawOverlay() {
    if (ui_overlay_ == UIOverlay::RipConfirm) drawRipConfirm();
    else if (ui_overlay_ == UIOverlay::MBSearch) drawMBSearch();
    else if (ui_overlay_ == UIOverlay::MBPick)   drawMBPick();
    else if (ui_overlay_ == UIOverlay::ArtPick)  drawArtPick();
    else if (ui_overlay_ == UIOverlay::RecPanel) drawRecPanel();
    else if (ui_overlay_ == UIOverlay::ConvertScope) drawConvertScope();
    else if (ui_overlay_ == UIOverlay::CdAdd) drawCdAdd();
    else if (ui_overlay_ == UIOverlay::CdReplace) drawCdReplace();
    else if (ui_overlay_ == UIOverlay::ConvertConfirm) drawConvertConfirm();
    else if (ui_overlay_ == UIOverlay::PlaylistFormat) drawPlaylistFormat();
    else if (ui_overlay_ == UIOverlay::PodcastPlayConflict) drawPodcastPlayConflict();
    else if (ui_overlay_ == UIOverlay::LibraryRoot)         drawLibraryRootConfirm();
    else if (ui_overlay_ == UIOverlay::PodcastIndexCreds)   drawPodcastIndexCreds();
}

// ─────────────────────────────────────────────────────────────────────────────
// Visualizer DSP – FFT magnitude integrated into log-spaced frequency bins
// ─────────────────────────────────────────────────────────────────────────────
void UIManager::computeVizBins() {
    static constexpr int N = AudioManager::VIZ_BUF_SIZE;
    static float samples[N];

    // ── viz-normalize tunables (dial on hardware, no rebuild-per-guess) ──────
    // Deliberately MODE-AGNOSTIC: this is shared DSP feeding viz_smoothed_[],
    // which Classic, Awesome, and both F2 styles all consume. If the fixed
    // output makes Classic feel too busy, dial THESE to a house setting that
    // serves both modes - do NOT add an awesome_mode branch here (decided with
    // Dos; a mode gate would knowingly leave the bug live in one consumer).
    static constexpr float VIZ_TILT          = 0.75f;   // treble lift exponent (0=off, ~1 = +6 dB/oct)
    static constexpr float VIZ_TILT_PIVOT_HZ = 500.0f;  // freq that stays put under tilt
                                                        // (was 1000: everything below the
                                                        // pivot is ATTENUATED by the tilt,
                                                        // which dipped the low-mids; at 500
                                                        // only true sub-bass sits below)
    static constexpr float VIZ_PEAK_COUPLE   = 0.15f;   // per-band peak floor, fraction of global peak
                                                        // (was 0.20. NOTE the direction: quiet bands
                                                        // display mag/(COUPLE*global), so LOWERING the
                                                        // couple LIFTS them; raising it deadens them
                                                        // and also suppresses silence-pump. Dial DOWN
                                                        // for livelier quiet bands, UP if silence pumps)

    int got = audio_.copySamples(samples, N);
    if (got == 0) {
        viz_smoothed_.fill(0.0f);
        return;
    }

    // Apply Hann window
    for (int i = 0; i < N; ++i) {
        float w = 0.5f * (1.0f - std::cos(2.0f * 3.14159265f * i / (N - 1)));
        samples[i] *= w;
    }

    // Slice C: ONE real FFT per frame -> honest, alias-free magnitudes for
    // k in [0, N/2). The stride-4 DFT this replaced was only coherent up to
    // ~sr/8 (~5.5 kHz @ 44.1k) - the top ~10 bars were aliased noise, which
    // no amount of A+B tuning could restore. Also ~30x cheaper (measured in
    // viz_fft_test: N log N once vs N^2-ish per band).
    viz_fft_.magnitude(samples, viz_fft_mag_.data());

    // Log-spaced frequency bin edges (20 Hz – 18 kHz mapped across VIZ_BINS)
    // For each band integrate the FFT magnitude over that freq range
    const float sr     = (audio_.currentTrack().sample_rate > 0)
                       ? (float)audio_.currentTrack().sample_rate
                       : 44100.0f;
    const float f_min  = 20.0f;
    const float f_max  = 18000.0f;
    const float log_min = std::log(f_min);
    const float log_max = std::log(f_max);

    for (int b = 0; b < VIZ_BINS; ++b) {
        float f_lo = std::exp(log_min + (log_max - log_min) *  b      / VIZ_BINS);
        float f_hi = std::exp(log_min + (log_max - log_min) * (b + 1) / VIZ_BINS);

        int k_lo = (int)(f_lo / sr * N);
        int k_hi = (int)(f_hi / sr * N);
        k_lo = std::clamp(k_lo, 1, N/2);
        k_hi = std::clamp(k_hi, 1, N/2);
        if (k_hi <= k_lo) {
            if (k_lo < N/2) {
                // A LOW band whose log-spaced range collapsed onto a single FFT
                // bin (many fine bins pack into the coarse low-k region). Use that
                // one bin instead of decaying to nothing - otherwise low bands drop
                // out entirely (worse with more VIZ_BINS).
                k_hi = k_lo + 1;
            } else {
                // Genuinely at/above Nyquist (low-sample-rate source): nothing maps
                // here; decay and skip so the divisor below can't be zero (NaN).
                viz_smoothed_[b] *= 0.5f;
                continue;
            }
        }

        // Band magnitude = AVERAGE of the FFT bins in [k_lo, k_hi). Average,
        // not sum: log bands widen with frequency, and summing would bake a
        // second width-proportional tilt on top of VIZ_TILT (the dialed house
        // tilt would silently stop meaning what it says). Not max: peak-biased
        // and jumpy under smoothing. Average also preserves the old code's
        // semantics (it, too, divided by the k-count), so A+B consumes this
        // exactly as before - only the magnitude source changed.
        float mag = 0.0f;
        for (int k = k_lo; k < k_hi; ++k)
            mag += viz_fft_mag_[k];
        mag /= (float)(k_hi - k_lo);

        // Perceptual tilt (B): lift treble toward realistic display balance while
        // preserving relative dynamics. Applied BEFORE peak tracking so the
        // per-band peak tracks the tilted magnitude (tilting after normalization
        // would double-count).
        const float f_center = std::sqrt(f_lo * f_hi);   // geometric band centre
        mag *= std::pow(f_center / VIZ_TILT_PIVOT_HZ, VIZ_TILT);

        // Coupled per-band peak normalization (A). The old code was a loop-scope
        // `static float peak_mag` - ONE global AGC shared by all 64 bands, so
        // every band divided by the (bass-dominated) loudest band's peak and the
        // top pinned low. Now each band self-scales against its own rolling peak,
        // but that peak is floored to a fraction of the GLOBAL rolling peak so a
        // near-silent band cannot normalize its own noise up to full height.
        // Both peaks are members (persist across calls, slow 0.9995 decay - the
        // old scalar's rule); the global one is updated per band visit exactly as
        // the old scalar was, converging on the loudest band's magnitude.
        if (mag > viz_global_peak_) viz_global_peak_ = mag;
        else                        viz_global_peak_ *= 0.9995f;

        float& pk = viz_peak_[b];
        if (mag > pk) pk = mag;
        else          pk *= 0.9995f;

        float eff_peak = std::fmax(pk, VIZ_PEAK_COUPLE * viz_global_peak_);
        float val = (eff_peak > 0.0f) ? (mag / eff_peak) : 0.0f;
        // Power curve: raises quiet parts, keeps peaks near top
        val = std::pow(val, 0.6f);
        val = std::clamp(val, 0.0f, 0.95f);

        // Exponential smoothing: very fast attack, moderate decay. Slow the
        // fall-off a touch more in Awesome (only one viz mode is on screen at a
        // time, so Classic's locked feel is unchanged).
        float prev  = viz_smoothed_[b];
        float decay = config_.awesome_mode ? 0.178f : 0.25f;   // Awesome: +10% falloff
        float alpha = (val > prev) ? 0.85f : decay;
        viz_smoothed_[b] = prev + alpha * (val - prev);
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// Drawing
// ─────────────────────────────────────────────────────────────────────────────
// popup-artifact-repaint: an overlay window physically overwrites stdscr's on-screen
// cells - the inter-pane gutter, outer insets, and any cell no pane covers ARE stdscr
// (Awesome fills it with CP_DIM; Classic with pair 0). But ncurses's stdscr BUFFER is
// unchanged by the popup, so a plain wnoutrefresh(stdscr) does not re-push those cells
// and the popup's leftovers persist in the gutter (Ctrl+L clears them, but via
// clearok+werase = a full-screen flash). On dismiss, mark stdscr AND every pane dirty
// so the drawAll() that follows re-pushes exactly the clobbered region in z-order
// (stdscr background first, panes over) with drawAll's single wnoutrefresh+doupdate -
// no clearok, no flash. Panes also self-heal via their per-frame redraw; stdscr is the
// layer that otherwise never repaints, so touchwin(stdscr) is the load-bearing call.
void UIManager::repaintAfterOverlay() {
    if (stdscr) touchwin(stdscr);
    for (WINDOW* w : { win_title_, win_cwd_, win_dir_, win_playlist_,
                       win_viz_, win_progress_, win_cmdline_ })
        if (w) touchwin(w);
}

void UIManager::drawAll() {
    // Backdrop: refresh stdscr first so the inter-pane gutter, outer insets, and any
    // cell no subwindow covers show the themed base (Awesome) or terminal default
    // (Classic) set on stdscr by applyAwesomeTheme()/initColours(). The subwindow
    // refreshes below overlay it in the virtual screen; doupdate flushes once, no
    // flicker. Without this, the Awesome stdscr base fill would not repaint on an F8
    // cycle (no resize runs there to push stdscr).
    wnoutrefresh(stdscr);
    drawTitleBar();
    drawCwd();
    drawDirBrowser();
    if      (right_pane_ == RightPane::Playlist)   drawPlaylist();
    else if (right_pane_ == RightPane::Visualizer)  drawVisualizer();
    else if (right_pane_ == RightPane::TrackInfo)   drawTrackInfo();
    else if (right_pane_ == RightPane::Bookmarks)   drawBookmarks();
    else if (right_pane_ == RightPane::Playlists)   drawPlaylists();
    else if (right_pane_ == RightPane::SearchResults) drawSearchResults();
    else if (right_pane_ == RightPane::Lyrics)      drawLyrics();
    else if (right_pane_ == RightPane::About)       drawAbout();
    else if (right_pane_ == RightPane::Devices)     drawDevices();
    else if (right_pane_ == RightPane::EQ)          drawEq();
    else if (right_pane_ == RightPane::Queue)        drawQueue();
    else if (right_pane_ == RightPane::Chapters)     drawChapters();
    else                                             drawHelp();
    // Awesome full-width Spectrum strip: its own region below the panes; the right
    // pane keeps whatever mode it's in. (Classic uses the RightPane::Visualizer
    // overlay handled by the dispatch above instead.)
    if (vizStripShown())
        drawVisualizer();
    drawProgress();
    drawCmdLine();
    wnoutrefresh(win_title_);
    wnoutrefresh(win_cwd_);
    wnoutrefresh(win_dir_);
    // Classic can swap the right pane for the visualizer overlay; Awesome always
    // shows the list pane there and the strip (below) separately.
    if (!config_.awesome_mode && right_pane_ == RightPane::Visualizer)
        wnoutrefresh(win_viz_);
    else
        wnoutrefresh(win_playlist_);
    if (vizStripShown())
        wnoutrefresh(win_viz_);
    wnoutrefresh(win_progress_);
    wnoutrefresh(win_cmdline_);
    show();
}

void UIManager::drawRipConfirm() {   // slice 6: common (ncurses + portable CDSource)
    const int kRipConfirmBaseW = 68;
    // rip-format-select: the format block is data-driven, so the box and
    // everything below it grow with the table (2 rows -> 19, 3 -> 20, ...).
    // CD-S3: one extra row for the selection summary, and ONLY when the
    // selection is partial - with nothing marked the modal is exactly the size
    // and shape it has always been. The modal is already 23 rows in an app that
    // runs to a 9-row terminal, which is why this is one line and not a list.
    const bool cd_partial = cdSelectionIsPartial();
    // The hidden track gets its own line because it is its own output. It is
    // never folded into the track count above it - two things marked means two
    // things produced, and one number cannot say that.
    const bool cd_htoa    = cdHtoaMarked();
    const int BOX_H = 17 + kRipFormatCount + (cd_partial ? 1 : 0) + (cd_htoa ? 1 : 0);
    // ART COLUMN: width is the cheap axis. Beside the text costs ~26 columns and
    // wants a ~98-column terminal; below it would cost 11 ROWS on a modal already
    // 23-25 tall, in an app that runs to a 9-row terminal. So it grows sideways
    // or not at all - and never past the screen, because newwin() FAILS when the
    // box does not fit and the caller returns, which means the confirm modal
    // silently does not appear at all. That is pre-existing below 68x23 and this
    // must not widen it.
    const int  ART_W = 22, ART_H = 11;
    const bool art_col = screen_cols_ >= kRipConfirmBaseW + ART_W + 8;
    const int  BOX_W   = art_col ? kRipConfirmBaseW + ART_W + 4 : kRipConfirmBaseW;
    int y0 = (screen_rows_ - BOX_H) / 2;
    int x0 = (screen_cols_ - BOX_W) / 2;
    if (y0 < 0) y0 = 0;
    if (x0 < 0) x0 = 0;

    WINDOW* w = newwin(BOX_H, BOX_W, y0, x0);
    if (!w) return;
    // Match the panes' background so Awesome's frame colours and the wide-char
    // rounded corners actually render on this newwin - wingui needs the window bkgd
    // set for COLOR_PAIR() to take on a fresh window, and CP_DIM carries the themed
    // base fill (same wbkgd the panes get in createWindows). Classic: plain default.
    wbkgd(w, config_.awesome_mode ? COLOR_PAIR(CP_DIM) : COLOR_PAIR(0));
    werase(w);

    // Frame + title. Route the title through panelFrame so Awesome themes it (rounded
    // cyan frame + inset label); panelFrame draws no title in Classic, so keep the
    // manual centered one there.
    const char* title = " SECURE AUDIO EXTRACTION ";
    panelFrame(w, title, true);
    if (!config_.awesome_mode)
        mvwaddstr(w, 0, (BOX_W - (int)strlen(title)) / 2, title);

    // Drive / disc info
    const CdDeck::Disc& cd = deck_.disc();
    int ntracks    = (int)cd.tracks.size();
    std::string out_dir;
    std::string album_str;
    std::string drive_model;
    int drive_offset = 0;
    DiscPick    disc_pick;
    bool        have_release = false;
    {
        std::lock_guard<std::mutex> lk(mb_mutex_);
        // P4: the pick drives BOTH the path shown below and the disc line, off
        // the same track count the rip will use (cd.tracks), so this modal
        // cannot promise a folder the worker then disagrees with.
        disc_pick    = resolvedPick(mb_release_, ntracks);
        have_release = !mb_release_.title.empty();
        out_dir      = CDRipper::buildOutputDir(mb_release_, disc_pick.disc);
        album_str    = mb_release_.artist.empty() ? mb_release_.title
                     : mb_release_.artist + " - " + mb_release_.title;
        if (mb_release_.date.size() >= 4)
            album_str += " (" + mb_release_.date.substr(0, 4) + ")";
    }
    album_str = foldForDisplay(album_str);
    drive_model  = cd.model;
    drive_offset = cd.read_offset;

    const int MAX_DIR = BOX_W - 8;
    std::string disp_dir = out_dir;
    if ((int)disp_dir.size() > MAX_DIR)
        disp_dir = "..." + disp_dir.substr(disp_dir.size() - (MAX_DIR - 3));

    mvwprintw(w, 2, 3, "Drive  %s\\   offset %+d samples",
              cd.drive.c_str(), drive_offset);
    // RELABELLED from "Disc %d tracks". That is a TRACK COUNT, and with a real
    // disc number now sitting on the same row it read as one number about discs.
    mvwprintw(w, 3, 3, "Tracks %d", ntracks);

    // ── Which disc, and whether we actually know ──────────────────────────
    // The last screen before bytes are written, so this is where an assumed
    // medium has to be visible. Right-aligned on the track-count row when the
    // set has more than one disc; the reason goes on row 5, which is otherwise
    // a spacer, so nothing below moves and the box does not change height.
    if (have_release && disc_pick.total > 1) {
        char dbuf[64];
        std::snprintf(dbuf, sizeof(dbuf), "Disc %d of %d%s",
                      disc_pick.disc, disc_pick.total,
                      disc_pick.ambiguous() ? "  ASSUMED" : "");
        const int dx = BOX_W - (int)std::strlen(dbuf) - 3;
        if (disc_pick.ambiguous()) wattron(w, COLOR_PAIR(CP_STATUS_ERR) | A_BOLD);
        mvwaddstr(w, 3, dx, dbuf);
        if (disc_pick.ambiguous()) wattroff(w, COLOR_PAIR(CP_STATUS_ERR) | A_BOLD);
    }
    if (have_release && disc_pick.ambiguous()) {
        const std::string note = discAmbiguityNote(disc_pick, ntracks);
        wattron(w, COLOR_PAIR(CP_STATUS_ERR) | A_BOLD);
        mvwaddnstr(w, 5, 3, note.c_str(), BOX_W - 6);
        wattroff(w, COLOR_PAIR(CP_STATUS_ERR) | A_BOLD);
    }

    // Album line + the live selection summary (or the deselect-all hint)
    // right-aligned on the same row. The album truncates to keep the
    // right-hand text intact (the MAX_DIR idiom above).
    const bool none_selected = rip_sel_.empty();
    std::string summary;
    if (none_selected) {
        summary = "select at least one format to rip";
    } else {
        summary = "Out: ";
        bool first = true;
        for (const auto& r : kRipFormats) {
            if (std::find(rip_sel_.begin(), rip_sel_.end(), r.id) == rip_sel_.end()) continue;
            if (!first) summary += " + ";
            summary += r.label;
            first = false;
        }
    }
    {
        int sum_x = BOX_W - (int)summary.size() - 3;
        int max_album = sum_x - 5;
        std::string a = album_str;
        if ((int)a.size() > max_album && max_album > 3)
            a = a.substr(0, (size_t)max_album - 3) + "...";
        if (!a.empty()) mvwprintw(w, 4, 3, "%s", a.c_str());
        if (none_selected) wattron(w, COLOR_PAIR(CP_STATUS_ERR) | A_BOLD);
        mvwaddstr(w, 4, sum_x, summary.c_str());
        if (none_selected) wattroff(w, COLOR_PAIR(CP_STATUS_ERR) | A_BOLD);
    }

    // ── Output formats (digit-toggled; data-driven from kRipFormats) ──────
    mvwaddstr(w, 6, 3, "Output formats");
    {
        char hint[24];
        snprintf(hint, sizeof(hint), "(1-%d toggle)", kRipFormatCount);
        mvwaddstr(w, 6, BOX_W - (int)strlen(hint) - 3, hint);
    }
    for (int i = 0; i < kRipFormatCount; ++i) {
        const auto& r = kRipFormats[i];
        bool on = std::find(rip_sel_.begin(), rip_sel_.end(), r.id) != rip_sel_.end();
        // encoder-bitrate-mode: the ONE label home, fed the RIP config fields.
        // alt_mode = "is CBR" (MP3 mp3_cbr; Opus !opus_vbr; M4A !aac_vbr).
        bool alt = r.id == RipFormat::Mp3  ? config_.mp3_cbr
                 : r.id == RipFormat::Opus ? !config_.opus_vbr
                 : r.id == RipFormat::M4a  ? !config_.aac_vbr : false;
        std::string quality = encoderQualityLabel(
            r.id, alt, config_.mp3,
            r.id == RipFormat::Mp3 ? config_.mp3_cbr_bitrate
            : r.id == RipFormat::M4a ? config_.aac_cbr_bitrate : config_.opus_bitrate,
            config_.flac_level, config_.wavpack_mode, config_.aac_vbr_level);
        // Focus cursor (>) marks the row Left/Right/[M] edit. Marker and note are
        // two separate signals (lossless master; format limitation).
        const char* cur = (i == rip_focus_) ? "> " : "  ";
        mvwprintw(w, 7 + i, 3, "%s[%c] %d  %-8s %-14s %-3s%s",
                  cur, on ? 'x' : ' ', i + 1, r.label, quality.c_str(),
                  r.lossless ? "*" : "", r.note);
    }
    // Axis hint for the focused row (the blank line above the mode block); only
    // lossy rows have an editable axis, so FLAC/WAV/WavPack focus shows nothing.
    if (rip_focus_ >= 0 && rip_focus_ < kRipFormatCount) {
        const auto& fr = kRipFormats[rip_focus_];
        bool alt = fr.id == RipFormat::Mp3  ? config_.mp3_cbr
                 : fr.id == RipFormat::Opus ? !config_.opus_vbr
                 : fr.id == RipFormat::M4a  ? !config_.aac_vbr : false;
        if (const char* hint = encoderAxisHint(fr.id, alt))
            mvwaddstr(w, 7 + kRipFormatCount, 5, hint);
    }

    // Mode options - plain text; dimmed while nothing is selected (commit
    // keys are inert then; N stays live). Cancel row never dims. Rows below
    // the format block are table-size-relative.
    int mode_y = 8 + kRipFormatCount;
    // CD-S3: the summary line, hidden when the whole disc is going to be ripped.
    // Everything below shifts by the same row, so the block keeps its shape.
    if (cd_partial) {
        wattron(w, A_BOLD);
        // NUMBERED tracks only - the hidden track has its own line below and
        // must not inflate either side of this ratio.
        mvwprintw(w, mode_y, 3, "Ripping %d of %d tracks  (u marks, U clears)",
                  (int)cdNumberedMarkCount(), (int)cdRowCount());
        wattroff(w, A_BOLD);
        ++mode_y;
    }
    if (cd_htoa) {
        wattron(w, A_BOLD);
        mvwaddstr(w, mode_y, 3,
                  cd_partial ? "Plus the hidden track, as its own file"
                             : "Plus the hidden track, as its own file (whole disc otherwise)");
        wattroff(w, A_BOLD);
        ++mode_y;
    }
    mvwaddstr(w, mode_y, 3, "Select ripping mode");
    struct { const char* key; const char* label; const char* desc; } opts[] = {
        { "[A]", "AccurateRip ", "Network CRC verify + offset correction" },
        { "[C]", "CUETools    ", "Online CRC32 check, one verdict per disc" },
        { "[Y]", "Local       ", "Best-effort rip, fast, no verification" },
        { "[B]", "Local 2-pass", "Best-effort + read-twice determinism check" },
        { "[N]", "Cancel      ", "Go back" },
    };
    for (int i = 0; i < 5; ++i) {
        bool dim = none_selected && i < 4;
        // CD-S3, CD-S2's deferred debt: [C] (i == 1) is unavailable while the
        // selection is partial, and the line says why. CTDB is one CRC32 over the
        // whole disc's audio; there is no partial form of it. The key is inert to
        // match, so start()'s refusal is a backstop nobody meets.
        const bool c_blocked = cd_partial && i == 1;
        if (dim || c_blocked) wattron(w, A_DIM);
        mvwprintw(w, mode_y + 1 + i, 3, "%s %-12s  %s",
                  opts[i].key, opts[i].label,
                  c_blocked ? "Unavailable - whole disc only" : opts[i].desc);
        if (dim || c_blocked) wattroff(w, A_DIM);
    }

    // Footer divider + output path
    // ── Cover art: the picture, not a filename ───────────────────────────
    // "Is this the right cover" is not a question a path answers. Fetched from
    // /front-250 (~10 KB) on first draw, async - the box is briefly empty and
    // then fills in, the same contract the Info pane's art already has.
    {
        std::string mbid;
        { std::lock_guard<std::mutex> lk(mb_mutex_); mbid = mb_release_.mb_id; }
        if (art_col) {
            const int ax = kRipConfirmBaseW + 1, ay = 2;
            if (!mbid.empty()) refreshRipArt(mbid, ART_W, ART_H);
            if (rip_art_render_.ok)
                drawArtGrid(w, rip_art_render_, ay, ax, "ripconfirm|" + mbid);
            else
                mvwaddstr(w, ay, ax, mbid.empty() ? "(no art source)" : "...");
            std::string lbl = rip_art_label_.empty() ? std::string("cover art")
                                                     : rip_art_label_;
            if ((int)lbl.size() > ART_W) lbl.resize((std::size_t)ART_W);
            mvwaddnstr(w, ay + ART_H + 1, ax, lbl.c_str(), ART_W);
            // Both actions live in the art column, so neither costs a row from
            // the mode list. "change release" sits UNDER the picture on purpose:
            // the picture is what tells you the release is wrong, so that is the
            // order the problem is actually met in.
            mvwaddnstr(w, ay + ART_H + 2, ax, "[P]  change art",     ART_W);
            mvwaddnstr(w, ay + ART_H + 3, ax, "[F5] change release", ART_W);
        } else {
            // Degrades to nothing, and SAYS SO rather than leaving a user
            // wondering where the picture went.
            // No art column: one line, both keys still named, and it says why
            // there is no picture rather than leaving a gap.
            mvwaddnstr(w, mode_y + 5, 3,
                       "[P] art   [F5] release   (widen the window to preview)",
                       kRipConfirmBaseW - 6);
        }
    }
    mvwhline(w, mode_y + 6, 1, ACS_HLINE, BOX_W - 2);
    mvwprintw(w, mode_y + 7, 3, "Out  %s", disp_dir.c_str());

    show(w);
    delwin(w);
}

// Stream-record R2: the [Rec] panel (^E). The rip modal's window mechanics
// cloned (centered newwin, themed bkgd, panelFrame + Classic manual title,
// MAX_DIR truncation); rip-specific rows dropped. Two views on one overlay:
// SETTINGS while idle, live STATE while recording (^E reopens to it). Every
// lifecycle datum is read from the recorder's atomic accessors per render -
// no UI-side copy exists to drift.
void UIManager::drawRecPanel() {
    const int BOX_W = 68;
    const int BOX_H = 23;   // split-trim [T] + ad-aware [A] + the M4A and Copy rows
                            // (slice B) and its no-RG note
    int y0 = (screen_rows_ - BOX_H) / 2;
    int x0 = (screen_cols_ - BOX_W) / 2;
    if (y0 < 0) y0 = 0;
    if (x0 < 0) x0 = 0;

    WINDOW* w = newwin(BOX_H, BOX_W, y0, x0);
    if (!w) return;
    wbkgd(w, config_.awesome_mode ? COLOR_PAIR(CP_DIM) : COLOR_PAIR(0));
    werase(w);

    const char* title = " STREAM RECORDING ";
    panelFrame(w, title, true);
    if (!config_.awesome_mode)
        mvwaddstr(w, 0, (BOX_W - (int)strlen(title)) / 2, title);

    auto& rec = audio_.streamRecorder();

    // Station display name (the "RADIO: " prefix is a pane affordance, not a name)
    std::string st = stationLabel(audio_.streamUrl());
    if (st.rfind("RADIO: ", 0) == 0) st = st.substr(7);

    // Effective output dir: the recorder appends <Station>/ itself, so show
    // the resolved station dir the cuts will actually land in.
    const std::string base = rec_dir_.empty() ? CDRipper::recordingsDir() : rec_dir_;
#ifdef _WIN32
    const std::string dir  = base + "\\" + sanitizePathComponent(st);
#else
    const std::string dir  = base + "/" + sanitizePathComponent(st);
#endif
    // Both fields' content starts at column 12 (col 3 + the 9-char prefix); the
    // last interior column is BOX_W - 2, so the budget from col 12 is BOX_W - 12 - 1.
    const int FIELD_W = BOX_W - 12 - 1;
    std::string disp_dir = dir;
    if ((int)disp_dir.size() > FIELD_W)
        disp_dir = "..." + disp_dir.substr(disp_dir.size() - (FIELD_W - 3));

    // Station marquees through the shared scrollToWidth tick (pads if it fits,
    // scrolls if it does not) so a long station name stays inside the border. Out
    // keeps the head-truncation idiom (the meaningful tail of a path) at the
    // corrected budget - a scrolling path in a settings modal is noise.
    mvwprintw(w, 2, 3, "Station  %s", scrollToWidth(st, FIELD_W, text_scroll_offset_).c_str());
    mvwprintw(w, 3, 3, "Out      %s", disp_dir.c_str());

    if (!rec.recording()) {
        // ── SETTINGS view ────────────────────────────────────────────────
        mvwaddstr(w, 5, 3, "Format");
        mvwaddstr(w, 5, BOX_W - 15, "(1-4 select)");
        // encoder-bitrate-mode: the shared label home, fed the REC fields
        // (rec_*), independent of the rip knobs. alt_mode = "is CBR".
        struct { RipFormat id; const char* label; std::string quality; } rows[] = {
            { RipFormat::Opus, "Opus",
              encoderQualityLabel(RipFormat::Opus, !config_.rec_opus_vbr,
                                  config_.rec_mp3, config_.rec_opus_bitrate) },
            { RipFormat::Mp3,  "MP3",
              encoderQualityLabel(RipFormat::Mp3, config_.rec_mp3_cbr,
                                  config_.rec_mp3, config_.rec_mp3_cbr_bitrate) },
            { RipFormat::M4a,  "M4A",
              encoderQualityLabel(RipFormat::M4a, !config_.rec_aac_vbr,
                                  config_.rec_mp3, config_.rec_aac_cbr_bitrate,
                                  5, "normal", config_.rec_aac_vbr_level) },
        };
        for (int i = 0; i < 3; ++i) {
            const char* cur = (i == rec_focus_) ? "> " : "  ";
            mvwprintw(w, 6 + i, 3, "%s(%c) %d  %-6s %s",
                      cur, (!rec_copy_ && rec_fmt_ == rows[i].id) ? '*' : ' ', i + 1,
                      rows[i].label, rows[i].quality.c_str());
        }
        // Copy row (abi-cluster slice B): as-broadcast capture. Quality
        // column = the LIVE codec from the plugin's encoded_caps; greyed
        // with a dim reason when the plugin lacks the tee (old plugin).
        {
            const bool copy_ok = audio_.recordingCopySupported();
            std::string q;
            if (!copy_ok) {
                q = "unavailable (plugin lacks copy)";
            } else {
                int32_t caps = audio_.streamEncodedCaps();
                q = caps == REMOCT_CODEC_OTHER ? "not possible with this station's format"
                  : caps == 2 ? "AAC as broadcast (no re-encode)"
                  : caps == 1 ? "MP3 as broadcast (no re-encode)"
                              : "as broadcast (no re-encode)";
            }
            if (!copy_ok) wattron(w, A_DIM);
            mvwprintw(w, 9, 3, "%s(%c) 4  %-6s %s",
                      (rec_focus_ == 3) ? "> " : "  ",
                      rec_copy_ ? '*' : ' ', "Copy", q.c_str());
            if (!copy_ok) wattroff(w, A_DIM);
        }
        // Axis hint for the focused rec row (encoder-bitrate-mode); the Copy row
        // has no quality axis, so it shows nothing (like FLAC/WAV in the rip modal).
        {
            RipFormat ff = rec_focus_ == 1 ? RipFormat::Mp3
                         : rec_focus_ == 0 ? RipFormat::Opus
                         : rec_focus_ == 2 ? RipFormat::M4a : RipFormat::Wav;
            bool alt = ff == RipFormat::Mp3  ? config_.rec_mp3_cbr
                     : ff == RipFormat::Opus ? !config_.rec_opus_vbr
                     : ff == RipFormat::M4a  ? !config_.rec_aac_vbr : false;
            if (const char* hint = encoderAxisHint(ff, alt))
                mvwaddstr(w, 14, 5, hint);
        }
        mvwprintw(w, 10, 3, "[S] Split on track change : %s",
                  rec_split_on_ ? "ON" : "OFF (one continuous file)");
        mvwprintw(w, 11, 3, "[T] Split hold : %d ms", rec_offset_ms_);
        mvwprintw(w, 12, 3, "[A] Ad segments : %s",
                  rec_ads_discard_ ? "DISCARD (not written)" : "Save (to ads/ folder)");
        mvwaddstr(w, 13, 3, "[D] Output dir (edit)");

        // The pause note - driven by the plugin's keep-draining capability
        // (abi-cluster slice A): with a capable plugin, pausing mutes playback
        // while the recording continues gaplessly; with an old plugin the R1
        // pause-gap truth stays. Plus the Discard cost AT THE TOGGLE and the
        // copy trade AT THE SELECTION.
        wattron(w, A_DIM);
        if (audio_.recordingDrainSupported()) {
            mvwaddstr(w, 15, 3, "Note: pausing mutes playback - the recording");
            mvwaddstr(w, 16, 3, "continues (you rejoin the live broadcast on resume).");
        } else {
            mvwaddstr(w, 15, 3, "Note: pausing playback while recording leaves a");
            mvwaddstr(w, 16, 3, "silence gap - the paused-over airtime is not captured.");
        }
        mvwaddstr(w, 17, 3, "Cuts split on station metadata (boundaries are +/-1-2s).");
        if (rec_copy_)
            mvwaddstr(w, 18, 3, "Copy keeps the broadcast bytes exactly - no ReplayGain tags.");
        if (rec_ads_discard_)
            mvwaddstr(w, 19, 3, "Discard trusts station metadata - a mislabeled song can be lost.");
        wattroff(w, A_DIM);

        mvwhline(w, BOX_H - 3, 1, ACS_HLINE, BOX_W - 2);
        mvwaddstr(w, BOX_H - 2, 3, "[R] Record        [N/Esc] Close");
    } else {
        // ── RECORDING view (live state, all atomic reads) ───────────────
        // nowPlaying is raw station metadata, so it folds here and is cut in
        // COLUMNS through the wide path - the old byte substr would have split a
        // multi-byte title, and mvwprintw does not decode UTF-8 on ncursesw.
        std::string np = foldForDisplay(audio_.streamNowPlaying());
        if (dispWidth(np) > BOX_W - 14) np = truncateToWidth(np, BOX_W - 17) + "...";
        wattron(w, COLOR_PAIR(CP_STATUS_ERR) | A_BOLD);
        mvwaddstr(w, 5, 3, "* REC");
        wattroff(w, COLOR_PAIR(CP_STATUS_ERR) | A_BOLD);
        std::wstring wnp = utf8_to_wide(np);
        mvwaddnwstr(w, 5, 10, wnp.c_str(), (int)wnp.size());

        int es = rec.elapsedSec();
        mvwprintw(w, 7, 3, "elapsed %d:%02d    cuts %d    written %.1f MB",
                  es / 60, es % 60, rec.cutIndex(),
                  (double)rec.bytesWritten() / (1024.0 * 1024.0));
        // ad-aware: the skip counter is the trust surface for Discard - the
        // only evidence the mode is working, and the tell when it over-fires.
        if (int skipped = rec.adsSkipped(); skipped > 0)
            mvwprintw(w, 6, 3, "ads skipped: %d (Discard is on)", skipped);
        uint64_t dropped = rec.droppedFrames();
        if (dropped > 0) {
            wattron(w, COLOR_PAIR(CP_STATUS_ERR) | A_BOLD);
            mvwprintw(w, 8, 3, "dropped frames: %llu", (unsigned long long)dropped);
            wattroff(w, COLOR_PAIR(CP_STATUS_ERR) | A_BOLD);
        }
        std::string err = rec.lastError();
        if (!err.empty()) {
            wattron(w, COLOR_PAIR(CP_STATUS_ERR) | A_BOLD);
            mvwprintw(w, 9, 3, "error: %s", err.c_str());
            wattroff(w, COLOR_PAIR(CP_STATUS_ERR) | A_BOLD);
        }

        mvwhline(w, BOX_H - 3, 1, ACS_HLINE, BOX_W - 2);
        mvwaddstr(w, BOX_H - 2, 3, "[X] Stop          [N/Esc] Close (keeps recording)");
    }

    show(w);
    delwin(w);
}


// Apply MusicBrainz/Discogs track titles to the current CD playlist. UI THREAD
// ONLY: this reads and mutates playlist_ (its entries_ vector and the std::strings
// inside it), which has no internal locking, so it must never run on a worker
// thread. Worker callbacks cache the release and raise mb_titles_pending_; the run
// loop drains that flag and calls this with a snapshot taken under mb_mutex_.
// The one pick every consumer uses. Caller must hold mb_mutex_ (it reads
// mb_disc_override_). Track counts decide unless a person has said otherwise.
DiscPick UIManager::resolvedPick(const MBRelease& rel, int n_physical) const {
    DiscPick p = pickDisc(rel, n_physical);
    if (mb_disc_override_ >= 1) p = withUserDisc(p, mb_disc_override_);
    return p;
}

// A medium chosen for a DIFFERENT release means nothing about this one - but a
// medium chosen for THIS one must survive being handed the same release again,
// which a repeat ^R does. An empty mb_id never counts as a match: Discogs
// releases all carry one, so comparing them would make every Discogs release
// look like every other.
void UIManager::adoptReleaseLocked(const MBRelease& rel) {
    const bool same_release = !rel.mb_id.empty() && rel.mb_id == mb_release_.mb_id;
    if (!same_release) mb_disc_override_ = 0;
    mb_release_ = rel;
    // STAMP IT WITH THE DISC IT IS BEING ADOPTED FOR. Every route in comes
    // through here - ^R auto-apply, the picker, both ^F fetches - so there is
    // one place the stamp can be forgotten, and it is this one.
    //
    // The deck computes the ID once, when the disc is loaded, with the arguments the
    // ^R lookup passes; mb_disc_id_ is the copy that a worker may read.
    mb_release_disc_id_ = mb_disc_id_;
}

// ─── Is the loaded disc the one the release was adopted for? ─────────────────
// Called whenever the loaded disc is another one than before (onDiscChanged). A disc
// swapped while nothing played once kept the release of the disc before it - the cause
// behind the wrong-medium scrobbles.
//
// The disc ID is a pure function of the TOC, so re-opening the same disc yields
// the same string and nothing is dropped: MEASURED, four opens of one disc and
// two of another, byte-identical each time and distinct between them. That
// property is what makes this safe to run on every open - a spurious drop would
// cost a choice the user made.
//
// No debounce is needed and none is used. The drop empties the release, and the
// drop only happens when there IS a release, so it can fire at most once per
// adoption however many times the disc is opened afterwards.
void UIManager::dropReleaseIfDiscChanged() {
    const std::string loaded = deck_.disc().id;
    if (loaded.empty()) return;                   // nothing identifiable yet
    bool dropped = false;
    {
        std::lock_guard<std::mutex> lk(mb_mutex_);
        const bool have_release = !mb_release_.title.empty() || !mb_release_.mb_id.empty();
        if (!have_release || mb_release_disc_id_ == loaded) return;
        mb_release_       = {};
        mb_release_disc_id_.clear();
        mb_disc_override_ = 0;
        mb_pick_.cands.clear();
        mb_status_        = "MB: different disc - previous metadata dropped "
                            "(Ctrl+R to look this one up)";
        mb_status_ticks_  = 0;
        dropped = true;
    }
    if (dropped) {
        // The row identities described the OLD disc's medium. They go with it.
        clearCdIdentity();
        redraw_needed_.store(true);
    }
}

// Adopt a release and ask the run loop to re-title the playlist. UI thread only.
void UIManager::applyChosenRelease(const MBRelease& rel) {
    {
        std::lock_guard<std::mutex> lk(mb_mutex_);
        adoptReleaseLocked(rel);
        mb_error_.clear();
    }
    mb_titles_pending_.store(true);
    redraw_needed_.store(true);
}

DiscPick UIManager::applyReleaseTitles(const MBRelease& rel) {
    // Multi-disc: scope titles to the disc currently in the drive.
    //
    // COUNT NUMBERED TRACKS ONLY. pickDiscForTrackCount identifies the medium by
    // matching this count against each disc's track count, and the hidden track
    // is not a track - counting its row would make a 13-track disc look like a
    // 14-track one and select the wrong medium on a multi-disc release, giving
    // every row the wrong title.
    const int n_phys_md = cdTrackCount();
    PlaylistManager& rows = deck_.rows();
    DiscPick pick;
    { std::lock_guard<std::mutex> lk(mb_mutex_); pick = resolvedPick(rel, n_phys_md); }
    const int cur_disc = pick.disc;

    // THIS is the moment the wrong titles appear on screen. When the medium was
    // assumed rather than determined, every row below is about to be filled from
    // some other disc's tracklist, and until now nothing said so - the rip that
    // exposed this wrote a whole disc of wrong titles in silence.
    //
    // Said here rather than at the rip: by then the titles have been on screen
    // for a while and are already in the files. mb_status_ and its tick counter
    // are written by worker threads under mb_mutex_; this runs on the UI thread,
    // holding no lock, so take it.
    if (const std::string note = discAmbiguityNote(pick, n_phys_md); !note.empty()) {
        std::lock_guard<std::mutex> lk(mb_mutex_);
        mb_status_       = note;
        mb_status_ticks_ = 0;
    }
    // Rebuilt from scratch every pass: this describes THIS release on THIS
    // medium, and a leftover entry from the previous answer is exactly the kind
    // of stale identity that reached ListenBrainz.
    clearCdIdentity();
    // The SAME pick that is about to title the rows decides whether anything
    // built from it may be sent outbound. One source, so the suppression and the
    // red warning on screen can never disagree about whether this disc is known.
    cd_identity_assumed_ = pick.ambiguous();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        int tnum = cdTrackNumber(rows.at(i).path);
        if (tnum < 0) continue;
        // Track 0 is the hidden track. Its title comes from the release's
        // pregap, which is a field of its own precisely because it is not in
        // the tracklist - so the loop below would never find it. When neither
        // source named one the row keeps saying "CD Track 00", which is honest:
        // no title was found, and inventing one here would put a guess on
        // screen and then into the file's tags.
        if (tnum == 0) {
            if (!rel.pregap_title.empty()) {
                std::string dt = rel.artist.empty()
                    ? rel.pregap_title : rel.artist + " - " + rel.pregap_title;
                rows.setDisplayTitle(i, foldForDisplay(dt));
                cd_identity_[0] = { rel.pregap_title, rel.artist, rel.title };
            }
            continue;
        }
        for (const auto& mt : rel.tracks) {
            if (mt.number == tnum && mt.disc == cur_disc && !mt.title.empty()) {
                std::string dt = mt.artist.empty()
                    ? mt.title : mt.artist + " - " + mt.title;
                rows.setDisplayTitle(i, foldForDisplay(dt));
                // RAW, and from the same MBTrack the row was titled from. The
                // artist falls back to the release where the track names none -
                // the display can omit a redundant artist, an outbound scrobble
                // cannot.
                cd_identity_[tnum] = { mt.title,
                                       mt.artist.empty() ? rel.artist : mt.artist,
                                       rel.title };
                break;
            }
        }
    }
    // The same tracks in the playlist get the same words.
    deck_.renameEntries([this](int n) { return cdNoteFor(n); });
    return pick;
}

// ─── The picker's medium stage ───────────────────────────────────────────────
// Opened whenever the RESOLVED release cannot name a medium by track count -
// after a multi-candidate pick, after a single-candidate auto-apply, and after a
// ^F search. It is not a sub-step of the release stage: Mellon Collie's release
// can be perfectly correct and still leave the medium undecided, which is the
// case a release picker alone would not have helped with.
void UIManager::openMediumStage(const MBRelease& rel, int n_physical, int cursor_disc) {
    std::lock_guard<std::mutex> lk(mb_mutex_);
    mb_pick_.stage      = 1;
    mb_pick_.chosen     = rel;
    mb_pick_.n_physical = n_physical;
    mb_pick_.note.clear();
    // Preselected on disc 1 - today's silent fallback - so Enter reproduces the
    // old behaviour in one keystroke. The default is PRESELECTED, not preapplied.
    // A RE-OPEN passes the disc already in force instead, because showing you
    // where you are is the whole difference between reopening and starting over.
    mb_pick_.cursor     = cursor_disc >= 1 ? cursor_disc - 1 : 0;
    ui_overlay_         = UIOverlay::MBPick;
    redraw_needed_.store(true);
}

// ─── F5: reopen the picker, without going back to the network ───────────────
// The candidates are already in memory, so this is a re-entry path rather than
// new data. It asks THE SAME QUESTION the forward flow would ask now - the skip
// rules run in reverse - so what happens is predictable from what happened the
// first time.
//
// ^R is deliberately untouched and still re-queries. Overloading it would have
// meant an existing key quietly changing meaning, and this needed no explanation
// on a key that already means refresh-or-reopen elsewhere in the app.
void UIManager::reopenPicker(UIOverlay return_to) {
    // Never stack pickers - but the confirm modal is a legitimate origin, and
    // only that one. Anything else still refuses.
    if (ui_overlay_ != UIOverlay::None && ui_overlay_ != return_to) return;
    if (ui_overlay_ != UIOverlay::None && ui_overlay_ != UIOverlay::RipConfirm) return;
    mb_pick_return_ = return_to;
    if (mb_fetching_.load()) {
        showTrackToast("MB: lookup still running", "", "");
        return;
    }

    MBRelease applied;
    std::vector<MBRelease> cands;
    int n_phys = 0, override_disc = 0;
    {
        std::lock_guard<std::mutex> lk(mb_mutex_);
        applied       = mb_release_;
        cands         = mb_pick_.cands;
        n_phys        = mb_pick_.n_physical;
        override_disc = mb_disc_override_;
    }
    if (applied.title.empty() && cands.empty()) {
        showTrackToast("MB: no metadata yet - Ctrl+R looks this disc up", "", "");
        return;
    }
    // The count the candidate list was BUILT against, so the disc column reads
    // the same as it did the first time. Only derived when nothing cached it.
    if (n_phys <= 0) n_phys = cdTrackCount();

    if (cands.size() >= 2) {
        // Cursor on the release ALREADY IN FORCE, matched by id. Row 1 would be
        // the server's first answer, which is exactly the arbitrary pick this
        // whole feature removed.
        int cur = 0;
        for (std::size_t i = 0; i < cands.size(); ++i)
            if (!applied.mb_id.empty() && cands[i].mb_id == applied.mb_id) {
                cur = (int)i; break;
            }
        std::lock_guard<std::mutex> lk(mb_mutex_);
        mb_pick_.stage      = 0;
        mb_pick_.cursor     = cur;
        mb_pick_.n_physical = n_phys;
        ui_overlay_         = UIOverlay::MBPick;
        redraw_needed_.store(true);
        return;
    }

    int total = 1;
    for (const auto& t : applied.tracks) if (t.disc > total) total = t.disc;
    if (total > 1) {
        // Right release, wrong disc is the common reason to come back here, so
        // a one-row upstream question would be friction for nothing.
        openMediumStage(applied, n_phys,
                        override_disc >= 1 ? override_disc
                                           : pickDisc(applied, n_phys).disc);
        return;
    }

    // Nothing to reconsider. Said on the cmdline rather than opened as an empty
    // modal - a dialog with one row and no alternative is a worse answer than a
    // sentence.
    std::lock_guard<std::mutex> lk(mb_mutex_);
    mb_status_       = cands.size() == 1
                     ? "Only one release matched this disc"
                     : "Nothing to choose - one release, one disc";
    mb_status_ticks_ = 0;
    redraw_needed_.store(true);
}


// ─── Feed-published chapters: the sidecar beside the episode ─────────────────
// <episode cache file>.chapters.json holds the RAW document and .chapters.src the
// one URL that produced it. PLAIN STRING APPEND, never fs::path composition: the
// episode cache path is already pathSafeAscii, and appending keeps it that way
// instead of routing a title-derived name back through the locale conversion that
// std::terminate'd the episode list once already (see pathSafeAscii above).
//
// The pair may exist WITHOUT the audio - ; on an episode you never downloaded
// caches its chapters - which is harmless: it is a couple of kilobytes of derived,
// refetchable data.
//
// These are free functions, not members, because the download worker calls them
// off the UI thread; they touch nothing but their arguments and the filesystem.
static std::string chaptersSidecarPath(const std::string& cache_file) {
    return cache_file + ".chapters.json";
}
static std::string chaptersSrcPath(const std::string& cache_file) {
    return cache_file + ".chapters.src";
}

// Matches PodcastClient::fetchChapters' body cap. A sidecar is only ever written
// from a capped fetch, so a file over the cap did not come from us - read it no
// more willingly than we would have accepted it off the wire.
static constexpr std::uintmax_t kChaptersMaxBytes = 1u * 1024 * 1024;

// How long a cached document is trusted before it is refetched. The .src check
// below only catches a publisher who MOVES the document; the shows this feature
// exists for publish at a stable per-episode URL and correct the document in
// place, so a URL check alone would pin an edited document as stale forever.
// A week is far longer than a chapter list stays wrong and far shorter than
// forever, and it costs one KB-scale GET per episode per week, only for episodes
// whose chapters someone actually opens.
static constexpr std::chrono::hours kChaptersMaxAge{24 * 7};

// THE point-of-use freshness check, and the only place freshness is evaluated.
// Deliberately NOT run on feed entry: probing the filesystem per episode there is
// exactly the load-path regression slice 5 had to revert. Two O(1) tests - the
// recorded source URL still matches the feed's current one, and the document is
// inside the revalidation window - and an unusable pair is DELETED so the caller's
// next step refetches it.
static bool chaptersSidecarUsable(const std::string& cache_file, const std::string& url) {
    std::error_code ec;
    const std::string doc = chaptersSidecarPath(cache_file);
    const std::string src = chaptersSrcPath(cache_file);
    if (!fs::exists(doc, ec) || fs::file_size(doc, ec) == 0) return false;

    std::string recorded;
    { std::ifstream f(src); std::getline(f, recorded); }
    while (!recorded.empty() && (recorded.back() == '\r' || recorded.back() == '\n'))
        recorded.pop_back();

    bool usable = (!recorded.empty() && recorded == url);
    if (usable) {
        auto mt = fs::last_write_time(doc, ec);
        if (ec) {
            usable = false;
        } else {
            // A future-dated file (clock skew, a copied tree) would otherwise never
            // age out, so the window is checked in both directions.
            const auto age = fs::file_time_type::clock::now() - mt;
            if (age > kChaptersMaxAge || age < -kChaptersMaxAge) usable = false;
        }
    }
    if (!usable) { fs::remove(doc, ec); fs::remove(src, ec); }
    return usable;
}

// Write the pair. Creates the feed directory: a browse-time fetch can be the first
// thing that ever touches a feed nothing has been downloaded from.
static void writeChaptersSidecar(const std::string& cache_file, const std::string& url,
                                 const std::string& body) {
    std::error_code ec;
    fs::create_directories(fs::path(cache_file).parent_path(), ec);
    { std::ofstream f(chaptersSidecarPath(cache_file), std::ios::binary);
      f.write(body.data(), (std::streamsize)body.size()); }
    { std::ofstream f(chaptersSrcPath(cache_file)); f << url << "\n"; }
}

// Read the cached document back, given the sidecar's own path. Returns "" for
// anything we would not have accepted from the network in the first place; the
// parser re-validates whatever does come back.
static std::string readChaptersSidecar(const std::string& doc) {
    std::error_code ec;
    const auto sz = fs::file_size(doc, ec);
    if (ec || sz == 0 || sz > kChaptersMaxBytes) return {};
    std::ifstream f(doc, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)),
                       std::istreambuf_iterator<char>());
}

// Fetch and cache one episode's chapters. Worker-thread safe (free function, no UI
// state). Best-effort by contract: every caller treats failure as "no sidecar", and
// a failure is logged and dropped rather than reported - see the download worker.
static bool fetchChaptersSidecar(const std::string& cache_file, const std::string& url) {
    PodcastClient::ChaptersResult cr = PodcastClient::fetchChapters(url);
    if (!cr.fetched) { Log::write("podcast", "chapters fetch failed: " + url); return false; }
    writeChaptersSidecar(cache_file, url, cr.body);
    return true;
}

void UIManager::refreshChaptersIfNeeded(const std::string& path, const std::string& sidecar) {
    if (path == chapters_for_path_) return;        // already reflects this path
    chapters_for_path_ = path;
    current_chapters_.clear();
    if (path.empty()) return;
    // Any MP4-family container can carry chapters: .m4b books and chaptered
    // .m4a/.mp4 podcasts. parseMp4Chapters returns empty for everything else,
    // so non-chaptered files simply show no chapter.
    std::string ext = fs::path(path).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    if (ext == ".m4b" || ext == ".m4a" || ext == ".mp4" || ext == ".m4v")
        current_chapters_ = parseMp4Chapters(path);
    // The file had nothing to say and the caller knows of a cached chapters
    // document for it: read that instead. Only the episode branch of ; ever
    // passes one, so this step is unreachable for books and plain files - they
    // do not so much as stat anything new. An .m4a episode that carries its own
    // chapters therefore keeps them; the feed document fills in only a gap.
    // (Podcasting 2.0 suggests the feed document SUPERSEDE embedded chapters.
    // Not adopted in v1: it would mean changing what a chaptered MP4 shows
    // today, on no evidence that any show ships both and disagrees.)
    if (current_chapters_.empty() && !sidecar.empty()) {
        std::string doc = readChaptersSidecar(sidecar);
        if (!doc.empty()) current_chapters_ = parsePodcastChaptersJson(doc);
    }
}

int UIManager::currentChapterIndex() const {
    if (current_chapters_.empty()) return -1;
    double pos = audio_.positionSec();
    int idx = 0;
    for (size_t i = 0; i < current_chapters_.size(); ++i) {
        if (current_chapters_[i].start_sec <= pos + 0.05) idx = (int)i;
        else break;
    }
    return idx;
}

void UIManager::jumpChapter(int dir) {
    // ,/. jump by the PLAYING track's chapters. current_chapters_ may hold a
    // browsed (not playing) book's list while the Chapters pane is open; foreign
    // chapter boundaries must not seek the playing file, so treat that - and a
    // genuinely unchaptered file - as a plain +/-5s seek.
    if (current_chapters_.empty() ||
        chapters_for_path_ != audio_.currentTrack().path) {
        audio_.seekBy(dir < 0 ? -5.0 : 5.0);
        redraw_needed_.store(true);
        return;
    }
    int ci = currentChapterIndex();
    if (ci < 0) ci = 0;
    if (dir > 0) {
        if (ci + 1 < (int)current_chapters_.size())
            audio_.seekTo(current_chapters_[(size_t)ci + 1].start_sec);
        // else already in the last chapter -> stay put
    } else {
        double curStart = current_chapters_[(size_t)ci].start_sec;
        double pos      = audio_.positionSec();
        if (ci == 0 || pos - curStart > 3.0)
            audio_.seekTo(curStart);                                       // restart current
        else
            audio_.seekTo(current_chapters_[(size_t)ci - 1].start_sec);    // previous
    }
    redraw_needed_.store(true);
}

void UIManager::flushBookProgress() {
    if (book_progress_path_.empty()) return;
    double pos = book_progress_pos_;
    // Near the start -> treat as not-started; within 15s of the end -> finished,
    // so a replay begins fresh. Otherwise store the resume point.
    if (pos < 5.0 || (book_progress_dur_ > 0.0 && pos > book_progress_dur_ - 15.0))
        config_.setBookPos(book_progress_path_, 0.0);
    else
        config_.setBookPos(book_progress_path_, pos);
    config_.save();
}

void UIManager::updateBookProgress() {
    const auto& tr = audio_.currentTrack();
    bool playing = (audio_.state() != PlaybackState::Stopped);
    // A .m4b PODCAST episode matches isAudiobook by extension, which would latch BOTH
    // the book resume (here) and the podcast resume - a double seek. The podcast resume
    // owns an episode, so exclude it here (ruling F).
    bool isBook  = playing && !tr.path.empty() && PlaylistManager::isAudiobook(tr.path)
                 && !isPlayingPodcast();
    std::string active = isBook ? tr.path : std::string();

    if (active != book_progress_path_) {           // transition: flush old, latch new
        flushBookProgress();
        book_progress_path_  = active;
        book_progress_dur_   = isBook ? (double)tr.duration_sec : 0.0;
        book_resume_pending_ = isBook;             // one-shot resume on the new book
    }
    if (isBook) {
        if (book_resume_pending_) {
            double saved = config_.bookPos(tr.path);
            double pos   = audio_.positionSec();
            if (saved <= 1.0)      book_resume_pending_ = false;            // nothing saved
            else if (pos < 2.0)  { audio_.seekTo(saved); book_resume_pending_ = false; }
            else if (pos > 3.0)    book_resume_pending_ = false;            // already moved on
            // else 2..3s: wait a tick for the decoder to settle
        }
        book_progress_pos_ = audio_.positionSec();
        if (tr.duration_sec > 0) book_progress_dur_ = (double)tr.duration_sec;
    }
}

void UIManager::drawTitleBar() {
    werase(win_title_);
    wattron(win_title_, COLOR_PAIR(CP_TITLE) | A_BOLD);
    const auto& track = audio_.currentTrack();
    std::string np;
    if (audio_.cdMode() && audio_.cdCurrentTrack() != CDSource::kNoTrack) {
        int t = audio_.cdCurrentTrack();
        // Check if MB has populated the track name in the playlist
        const std::string cd_title = cdRowTitle(t);
        // Fall back to generic "CD Track 02 [F:]" if no MB title yet
        if (cd_title.empty() || isCDTrackPath(cd_title))
            np = "CD Track " + (t < 10 ? std::string("0") : "") + std::to_string(t)
               + " [" + cdDrive() + ":]";
        else
            np = cd_title + " [" + cdDrive() + ":]";
    } else
    if (audio_.streamMode()) {
        // Live stream: show the station identity (its RADIO: label) so the top
        // line reflects the playing station, not the stale last-file track held
        // in currentTrack(). The song itself (ICY/HLS now-playing) stays on the
        // bottom progress row. Derive the label from the URL actually streaming
        // (stationLabel -> config name or derived), NOT playlist_.current(): a
        // station launched from the play queue never moves the playlist cursor
        // (queue items have no playlist row), so current() still points at the
        // previous song and would paint its stale title here. URL-based labeling
        // is cursor-independent and still upgrades when a user-supplied station
        // name lands in config. (Common since the top-bar radio gate came off -
        // stationLabel/streamUrl are portable.)
        std::string label = stationLabel(audio_.streamUrl());
        np = label.empty() ? "(live stream)" : label;
    } else
    if (audio_.state() != PlaybackState::Stopped && !track.path.empty()) {
        // TrackInfo is raw (LocalFileSource stores what the tag says, for the
        // scrobblers and the tag editor); the fold belongs here, at the draw.
        np = track.artist.empty() ? track.title : track.artist + " - " + track.title;
        if (np.empty()) np = fs::path(track.path).filename().string();
        np = foldForDisplay(np);
        // Don't clobber a manually-browsed chapter list (a highlighted, not-playing
        // book) while the Chapters pane is open - this draw runs every tick, so an
        // ungated refresh would replace the browsed list on the next frame. Re-syncs
        // to the playing track the moment the pane closes; when the pane shows the
        // playing book anyway, the same-path refresh is a no-op.
        if (right_pane_ != RightPane::Chapters || chapters_for_path_ == track.path) {
            // A playing episode passes its (pure-string) sidecar path so feed
            // chapters show without opening the list first. This adds no per-tick
            // filesystem work: refreshChaptersIfNeeded early-returns on an unchanged
            // path, so the sidecar is read once per episode transition, exactly like
            // the embedded-chapter parse already is. Books and plain files take the
            // one-arg path unchanged (isPlayingPodcast() gates on episode identity).
            if (isPlayingPodcast())
                refreshChaptersIfNeeded(track.path, chaptersSidecarPath(track.path));
            else
                refreshChaptersIfNeeded(track.path);
        }
        // The chapter suffix trusts current_chapters_ only when it belongs to the
        // playing track (it may hold a browsed book's list while the pane is open).
        if (chapters_for_path_ == track.path) {
            int ci = currentChapterIndex();
            if (ci >= 0) np += "  |  " + current_chapters_[(size_t)ci].title;
        }
    }
    std::string badge;
    if (audio_.cdMode()) {
        badge = audio_.cdSource().paused() ? "| "
              : (audio_.cdCurrentTrack() != CDSource::kNoTrack ? "> " : "  ");
    } else
    switch (audio_.state()) {
        case PlaybackState::Playing: badge = "> "; break;
        case PlaybackState::Paused:  badge = "| "; break;
        case PlaybackState::Stopped: badge = "  "; break;
    }
    // Build MOC-style mode indicators - only show active modes
    std::string modes;
    switch (playlist_.repeatMode()) {
        case RepeatMode::One: modes += " [REPEAT ONE]"; break;
        case RepeatMode::All: modes += " [REPEAT ALL]"; break;
        default: break;
    }
    if (playlist_.shuffle()) modes += " [SHUFFLE]";
    // Stream-record R2: DERIVED from the recorder's own state (one relaxed
    // atomic) - no stored UI flag exists, so a stale badge is impossible:
    // every engine teardown path (stop/station switch/file/CD/quit) already
    // clears recording() via the R1 hooks.
    if (audio_.streamRecorder().recording()) modes += " [REC]";
    if (!playlist_.queueEmpty())
        modes += " [Q:" + std::to_string(playlist_.queueSize()) + "]";
    if (config_.toast_enabled) modes += " [TOAST]";
    float spd = audio_.speed();
    if (std::abs(spd - 1.0f) > 0.005f) {
        char spdbuf[16];
        int pct = (int)std::round((spd - 1.0f) * 100.0f);
        std::snprintf(spdbuf, sizeof(spdbuf), " [%+d%%]", pct);
        modes += spdbuf;
    }
    if (audio_.muted())      modes += " [MUTE]";
    // Slice 3: the [CD] tag and MB album track "a disc is loaded" (cdDrive()),
    // not "CD is the active source" (cdMode). A stopped-but-loaded disc keeps its
    // tag + album so stop() no longer visibly forgets the disc.
    if (!cdDrive().empty()) modes += " [CD]";
    if (mb_fetching_.load()) {
        const int n = mb_lookup_.attempt();
        modes += n > 1 ? " [MB " + std::to_string(n) + "/" + std::to_string(MBLookup::kAttempts) + "...]" : " [MB...]";
    }
    else if (!cdDrive().empty()) {
        // P4: composed here, from the raw release plus the resolved disc, so
        // every path that can load metadata produces the SAME text. Track count
        // read before the lock - the deck is not mb_mutex_'s to guard.
        const int ntr = cdTrackCount();
        std::lock_guard<std::mutex> lk(mb_mutex_);
        const std::string lbl = releaseLabel(mb_release_, resolvedPick(mb_release_, ntr));
        if (!lbl.empty()) modes += " [" + lbl + "]";
    }
    if (sleep_minutes_ > 0) {
        auto elapsed = std::chrono::duration_cast<std::chrono::minutes>(
            std::chrono::steady_clock::now() - sleep_start_).count();
        int remaining = sleep_minutes_ - (int)elapsed;
        char sstr[24];
        std::snprintf(sstr, sizeof(sstr), " [SLEEP %dm]", remaining);
        modes += sstr;
    }
    float bal = audio_.balance();
    if (std::abs(bal) > 0.05f) {
        char bstr[16];
        std::snprintf(bstr, sizeof(bstr), " [BAL %+.0f%%]", bal * 100.0f);
        modes += bstr;
    }
    if (audio_.replayGain()) modes += " [RG]";
    if (audio_.eqEnabled())  modes += " [EQ]";
    // Wall clock
    if (show_clock_) {
        std::time_t now = std::time(nullptr);
        std::tm tmbuf{}; localtimeSafe(now, tmbuf); std::tm* tm = &tmbuf;
        char clk[12];
        std::strftime(clk, sizeof(clk), " %H:%M:%S", tm);
        modes += clk;
    }
    std::string right = modes + " RE-MOCT " + kVersionTag + " ";

    int max_np = screen_cols_ - (int)right.size() - (int)badge.size() - 2;
    std::string line = " " + badge;

    if (!np.empty() && max_np > 0) {
        if (dispWidth(np) <= max_np) {
            // Fits - no scroll needed, reset state
            if (marquee_last_path_ != track.path) {
                marquee_offset_ = 0;
                marquee_ticks_  = 0;
                marquee_last_path_ = track.path;
            }
            line += np;
        } else {
            // Doesn't fit - marquee scroll
            // Reset on track change
            if (marquee_last_path_ != track.path) {
                marquee_offset_ = 0;
                marquee_ticks_  = 0;
                marquee_last_path_ = track.path;
            }

            // Build scrollable string with padding at each end
            // Column-aware: marquee_offset_ counts codepoints, the visible window is
            // measured in display columns (scrollToWidth uses the same np + 3-space
            // gap), and the line is drawn via the wide API below. The pause/speed
            // timing state machine is unchanged.
            const int cyc = cpCount(np) + 3;   // np + 3-space gap, in codepoints
            if (marquee_offset_ > cyc) marquee_offset_ = 0;

            line += scrollToWidth(np, max_np, marquee_offset_);

            // Advance scroll offset on timer
            ++marquee_ticks_;
            int pause = (marquee_offset_ == 0) ? MARQUEE_PAUSE * 2 : MARQUEE_PAUSE;
            if (marquee_ticks_ >= pause + MARQUEE_SPEED) {
                marquee_ticks_ = MARQUEE_PAUSE;
                ++marquee_offset_;
                if (marquee_offset_ >= cyc) marquee_offset_ = 0;
            }
        }
    } else {
        if (marquee_last_path_ != track.path) {
            marquee_offset_ = 0; marquee_ticks_ = 0;
            marquee_last_path_ = track.path;
        }
        line += "RE-MOCT - Music On Console Terminal";
    }
    // Pad in display columns so the right-aligned status sits at the true edge
    // regardless of any multibyte glyphs in the title.
    {
        int target = screen_cols_ - dispWidth(right);
        int cur    = dispWidth(line);
        if (cur < target) line.append((size_t)(target - cur), ' ');
    }
    line += right;
    std::wstring wtitle = utf8_to_wide(padToWidth(line, screen_cols_));
    mvwaddnwstr(win_title_, 0, 0, wtitle.c_str(), (int)wtitle.size());
    wattroff(win_title_, COLOR_PAIR(CP_TITLE) | A_BOLD);

    // [REC] pulse: overpaint the badge in slow-pulsing red (phase advanced by
    // the tick loop ~every 0.64s while recording). Column math: `right` is
    // right-aligned at the true edge, and everything BEFORE [REC] in it is
    // ASCII (repeat/shuffle tags), so byte offset == columns for the prefix;
    // dispWidth handles any UTF-8 (MB album) that follows. ASCII overpaint,
    // both curses builds, both themes (CP_STATUS_ERR is the red pair).
    if (audio_.streamRecorder().recording()) {
        size_t p = right.find(" [REC]");
        if (p != std::string::npos) {
            int col = screen_cols_ - dispWidth(right) + (int)p + 1;
            if (col >= 0 && col + 5 <= screen_cols_) {
                static const attr_t kPulse[4] = { A_BOLD, A_NORMAL, A_DIM, A_NORMAL };
                attr_t a = COLOR_PAIR(CP_STATUS_ERR) | kPulse[rec_pulse_ & 3];
                wattron(win_title_, a);
                mvwaddstr(win_title_, 0, col, "[REC]");
                wattroff(win_title_, a);
            }
        }
    }
}

void UIManager::drawCwd() {
    werase(win_cwd_);

    // Show full path, right-aligned truncation if too long
    // Format: " >> /full/path/to/current/directory "
    std::string path = in_drive_list_ ? "[Drives]" : current_dir_;

    // On a theme switch (Ctrl+T / F8) show a [THEME:<name>] tag right-aligned here,
    // directly below the RE-MOCT version in the title bar - then fade it out after
    // ~10s (bold, then dim, then gone). Replaces the transient theme toast.
    std::string theme_tag;
    bool        theme_tag_dim = false;
    if (theme_tag_ticks_ < kThemeTagGoneTick) {
        theme_tag = config_.awesome_mode
            ? std::string(" [THEME:") + kAwesomeThemes[config_.awesome_theme].name + "] "
            : std::string(" [THEME:Classic] ");
        theme_tag_dim = (theme_tag_ticks_ >= kThemeTagFadeTick);
    }
    const int tag_w = (int)dispWidth(theme_tag);

    const int cwx   = config_.awesome_mode ? 1 : 0;   // align with inset pane frames
    const int avail = screen_cols_ - cwx - tag_w;     // width left for the path line

    // If path is wider than the available width, show only the tail
    // Keep a leading "<<" indicator to show it's truncated
    const int maxw = avail - 4;  // 4 = " >> " prefix
    std::string display = path;
    std::string prefix  = " >> ";
    if (dispWidth(display) > maxw) {
        display = truncateToWidthRight(display, maxw);   // column-aware tail
        prefix  = " << ";  // indicate left side is cut
    }

    std::string line = prefix + display;
    std::wstring wcwd = utf8_to_wide(padToWidth(line, avail));

    wattron(win_cwd_, COLOR_PAIR(CP_DIM));
    mvwaddnwstr(win_cwd_, 0, cwx, wcwd.c_str(), (int)wcwd.size());
    wattroff(win_cwd_, COLOR_PAIR(CP_DIM));

    if (tag_w > 0) {
        std::wstring wtag = utf8_to_wide(theme_tag);
        const attr_t a = COLOR_PAIR(CP_TITLE) | (theme_tag_dim ? A_DIM : A_BOLD);
        wattron(win_cwd_, a);
        mvwaddnwstr(win_cwd_, 0, screen_cols_ - tag_w, wtag.c_str(), (int)wtag.size());
        wattroff(win_cwd_, a);
    }
}

void UIManager::drawDirBrowser() {
    werase(win_dir_);
    // The invariant, mirroring drawPlaylist(): every path that leaves the cursor
    // off-pane self-heals here. Before this the browser clamped per-handler, so a
    // repopulate, a delete, a resize or a by-name cursor restore could each leave
    // the pane drawing rows the cursor was not among. See PaneScroll.h.
    ensureDirCursorVisible();
    int rows, cols;
    getmaxyx(win_dir_, rows, cols);
    (void)rows;
    bool focused = (focus_ == Pane::DirBrowser);
    const bool aw = config_.awesome_mode;
    const int  cx = aw ? 1 : 0;             // content left column (inside frame)
    const int  cw = aw ? cols - 2 : cols;   // content width
    std::string hdr;
    // Every section now states how to get OUT, and states it the same way, because
    // [Back] and Left now do the same thing in all of them. Four of these advertised
    // no way out at all, which was survivable only while Left happened to exit as a
    // side effect of walking the browser up a directory.
    if (in_drive_list_)   hdr = " [Drives] (Enter:open  F12:refresh  E:eject  [Back]/Left:back) ";
    else if (in_recent_)  hdr = " [Recently Played] (Enter:play  [Back]/Left:leave) ";
    // "*:fav/unfav", not "f". This said f for as long as it has existed, but f is the
    // ReplayGain toggle (case 'f') and the favourite toggle is case '*' - so the one
    // section whose whole purpose is favourites named the wrong key for managing them.
    else if (in_favs_)    hdr = " [FAVs] (*:fav/unfav  Enter:play  Del:remove  [Back]/Left:leave) ";
    else if (in_radio_) {
        // Level-aware, so the search sub-mode says where Left actually goes - it
        // returns to the saved stations, it does not leave the section.
        if (in_radio_search_) hdr = " [Radio] search results (Enter:play  [Back]/Left:stations) ";
        else                  hdr = " [Radio] (Enter:play  d/Del:remove  [Back]/Left:leave) ";
    }
    else if (in_podcasts_) {
        if (in_podcastindex_search_) hdr = " [Podcasts] search results (Enter:subscribe  [Back]/Left:feeds) ";
        else if (in_podcast_feed_)   hdr = " [Podcasts] (Enter:play  D:download  d/Del:delete dl  y:played  [Back]/Left:feeds) ";
        else                         hdr = " [Podcasts] (Enter:open  /:search  a:add feed  d/Del:remove  [Back]/Left:leave) ";
    }
    else if (in_books_)   hdr = " [Books] (Enter:play  Del:remove  [Back]/Left:leave) ";
    else if (in_library_) {
        // Level-aware, extending the nested-if [Podcasts] uses just above. The
        // artist and album names are ELIDED to a budget rather than allowed to push
        // the hint text off the pane: the header is one fixed-width row, and a long
        // album title would otherwise hide the only stated way out.
        // Column-aware and codepoint-aligned, via the shared helpers. A byte-wise
        // substr would cut a multi-byte name mid-sequence and render as a broken
        // glyph - and artist and album names are exactly where the non-ASCII is.
        auto clip = [](const std::string& s, int cols) {
            const std::string d = foldForDisplay(s.empty() ? std::string("(none)") : s);
            if (dispWidth(d) <= cols) return d;
            return truncateToWidth(d, cols - 1) + "\xE2\x80\xA6";   // U+2026, one column
        };
        switch (lib_nav_.level) {
            case libnav::Level::Genres:
                // Slice 16: "back", not "leave" - because that is what it now does.
                // The header stating where Left goes is the thing LIB-S4 fixed in
                // four sections at once, so it has to keep pace when the answer
                // changes.
                hdr = " [Library] genres (Enter:artists  g:back  %:stats  [Back]/Left:back) ";
                break;
            case libnav::Level::Stats:
                // Says WHICH view and how many, for the same reason Results does: both
                // are capped, and a capped list that does not say so reads as complete.
                // It also names itself so nobody reads it as [Recent].
                hdr = std::string(" [Library] ") +
                      (lib_nav_.stat_view == libnav::StatView::MostPlayed
                           ? "most played " : "never played ") +
                      lib_result_count_ + " (Enter:play  a:add  %:next/out  [Back]/Left:back) ";
                break;
            case libnav::Level::Artists:
                // Inside a genre the header says so, and says Left goes back to the
                // genre list rather than out of the section - because that is what it
                // now does, and a header that lied about the way out was the thing
                // slice 4 fixed in four sections at once.
                hdr = lib_nav_.genre.empty()
                    ? " [Library] (Enter:albums  g:genres  %:stats  F12:rescan  [Back]/Left:leave) "
                    : " [Library] " + clip(lib_nav_.genre, 20) +
                      " (Enter:albums  [Back]/Left:genres) ";
                break;
            case libnav::Level::Albums:
                hdr = " [Library] " + clip(lib_nav_.artist, 24) +
                      " (Enter:tracks  a:add album  [Back]/Left:artists) ";
                break;
            case libnav::Level::Tracks:
                // Enter gained a verb in slice 5. The name budgets shrink to pay for
                // it, because the keys are the part a user cannot guess.
                hdr = " [Library] " + clip(lib_nav_.artist, 16) + " - " +
                      clip(lib_nav_.album, 16) +
                      " (Enter:play  a:add  q:queue  [Back]/Left:albums) ";
                break;
            case libnav::Level::Results:
                // The COUNT is part of the header, not decoration: results are capped,
                // and a capped list that does not say so reads as a complete answer.
                hdr = " [Library] search \"" + clip(lib_nav_.query, 18) + "\" " +
                      lib_result_count_ + " (Enter:play  a:add  [Back]/Left:back) ";
                break;
        }
    }
    else if (in_cue_ && cue_album_) {
        // The album's title, or the sheet's name when it has none. Clipped by
        // display width, never by bytes: titles are any script.
        std::string t = foldForDisplay(cue_album_->title);
        if (t.empty()) t = foldForDisplay(fs::path(cue_container_).stem().string());
        hdr = " CUE: " + truncateToWidth(t, 40) + " (Enter:play  a:add  q:queue  ../Left:back) ";
    }
    else {
        std::string leaf = fs::path(current_dir_).filename().string();
        if (leaf.empty()) leaf = current_dir_;
        const char* sortname = (browser_sort_ == BrowserSort::Modified) ? " modified"
                             : (browser_sort_ == BrowserSort::Size)     ? " size"
                             : "";
        hdr = " Dir: " + leaf + sortname + (show_hidden_ ? " [.hidden]" : "") + " ";
    }
    // convert-core: a visible marked count (any browser mode).
    if (!marked_.empty())
        hdr += "[" + std::to_string((int)marked_.size()) + " marked] ";
    if (!aw) {   // Classic: full-width coloured header bar on row 0
        wattron(win_dir_, focused ? (COLOR_PAIR(CP_FOCUSED)|A_BOLD)
                                  : (COLOR_PAIR(CP_BORDER)|A_BOLD));
        // Through the wide API, cut and padded by display columns: the header
        // names a folder or an album, which may be in any script. The narrow call
        // that stood here drew "Dir: <a Japanese folder name>" as stray bytes.
        const std::wstring wbar = utf8_to_wide(padToWidth(truncateToWidth(hdr, cols), cols));
        mvwaddnwstr(win_dir_, 0, 0, wbar.c_str(), (int)wbar.size());
        wattroff(win_dir_, A_BOLD|COLOR_PAIR(CP_FOCUSED)|COLOR_PAIR(CP_BORDER));
    }
    int visible = paneVisibleRows(win_dir_);
    for (int i = 0; i < visible; ++i) {
        int idx = dir_scroll_ + i;
        if (idx >= (int)dir_entries_.size()) break;
        const auto& name    = dir_entries_[(size_t)idx];
        std::string display = (idx < (int)dir_display_.size())
                            ? dir_display_[(size_t)idx] : name;
        bool cursor = (idx == dir_cursor_);
        // Episode-row pins (empty for every other row). The Slice 3 state glyph is
        // pinned at the left and the resume time at the right, so a long title
        // marquees only BETWEEN them and the state never scrolls out of view.
        std::string ep_glyph, ep_extra;
        bool        is_episode_row = false;
        // Inline eject hint: highlighted row only, only for a CD drive with media
        // (cached at enumeration - see enterDriveList). Rows go through the wide
        // path (utf8_to_wide -> mvwaddnwstr), so the eject glyph renders for real.
        if (in_drive_list_ && cursor && driveHasMedia(name))
            display += "  ⏏ Shift+E";
        // Podcast episode state glyph (slice 3 + 4): download state (active % /
        // queued / downloaded) combined with play state (playing / played /
        // in-progress with resume time / new). Prepended into the display string so it
        // shows in both icon and text modes. A few stats per visible row.
        if (in_podcasts_ && in_podcast_feed_ && idx >= 1 && name != "[Back]"
            && (size_t)(idx - 1) < podcast_episodes_.size()) {
            const PodcastEpisode& ep = podcast_episodes_[(size_t)(idx - 1)];
            std::string epid    = podcastEpisodeId(ep);
            bool   pl           = config_.podcastEpisodePlayed(epid);
            double pp           = config_.podcastEpisodePos(epid);
            bool   playing      = !podcast_playing_id_.empty() && epid == podcast_playing_id_;
            bool   active_dl    = podcast_dl_active_.load() && podcast_dl_item_.id == epid;
            bool   queued       = episodeQueued(epid);
            bool   downloaded   = false;
            { std::error_code ec; std::string f = episodeCacheFile(podcast_feed_url_, ep);
              downloaded = fs::exists(f, ec) && fs::file_size(f, ec) > 0; }

            std::string glyph, extra;
            if (active_dl) {                       // currently transferring -> live %
                std::uint64_t recv = podcast_dl_received_.load(), tot = podcast_dl_total_.load();
                int pct = tot > 0 ? (int)(100.0 * (double)recv / (double)tot) : 0;
                glyph = std::to_string(pct) + "% ";
            } else if (queued) {                   // waiting in the download queue
                glyph = "… ";
            } else {
                std::string dlmark = downloaded ? "⤓" : "";   // downloaded marker
                const char* pg = playing ? "♪" : pl ? "✓" : (pp > 0.0 ? "▸" : "·");
                glyph = dlmark + std::string(pg) + " ";
                if (!pl && pp > 0.0) {             // in-progress: show where it will resume
                    long s = (long)pp, h = s / 3600, m = (s % 3600) / 60, se = s % 60;
                    auto p2 = [](long v){ std::string x = std::to_string(v); return x.size() < 2 ? "0"+x : x; };
                    extra = h > 0 ? ("  ▸" + std::to_string(h) + ":" + p2(m) + ":" + p2(se))
                                  : ("  ▸" + std::to_string(m) + ":" + p2(se));
                }
            }
            ep_glyph       = glyph;   // pinned left, not marqueed
            ep_extra       = extra;   // pinned right (resume time)
            is_episode_row = true;    // composition below pins these; display stays the bare title
        }
        // A cue track: its length pinned at the right, the same way an episode's
        // resume time is, so a long title marquees beside it and not over it.
        const cue::VirtualTrack* cue_row = nullptr;
        if (in_cue_ && cue_album_ && idx >= 1 && (size_t)(idx - 1) < cue_album_->tracks.size()) {
            cue_row = &cue_album_->tracks[(size_t)(idx - 1)];
            ep_extra       = "  " + formatTime((double)cue_row->duration_sec);
            is_episode_row = true;
        }
        bool is_dir = in_drive_list_
                    || name == ".." || name == "[Drives]" || name == "[Recent]"
                    || name == "[FAVs]" || name == "[Bookmarks]" || name == "[Back]"
                    || name == "[Radio]" || name == "[Books]" || name == "[Podcasts]"
                    || name == "[Library]"
                    // !in_library_ is LOAD-BEARING, not tidiness: a library row is
                    // an artist string from a tag, which may be raw Latin-1, and
                    // fs::path from invalid UTF-8 THROWS on Windows. Without the
                    // guard this line throws every frame - the slice-5 crash.
                    || (!in_recent_ && !in_favs_ && !in_radio_ && !in_podcasts_ && !in_books_ && !in_library_ && !in_cue_ && fs::is_directory(fs::path(current_dir_) / name));

        // Dead path check for FAVs - grey out missing files
        bool dead_path = false;
        if ((in_favs_ || in_books_) && name != "[Back]" && !name.empty()) {
            // A favourite that is a cue track is there while its sheet is.
            dead_path = !fs::exists(cue::isCuePath(name) ? cue::containerOf(name) : name);
        }
        if (cue_row && !cue_row->playable) dead_path = true;   // its audio file is missing

        short  rpair = CP_DIM; attr_t rattr = A_BOLD;
        if      (cursor && focused) { rpair = CP_SELECTED; rattr = A_BOLD; }
        else if (cursor)            { rpair = CP_SELECTED_UNFOCUSED; rattr = A_BOLD; }
        else if (dead_path)         { rpair = CP_DIM;      rattr = 0; }
        else if (is_dir)            { rpair = CP_TITLE;    rattr = A_BOLD; }
        else                        { rpair = CP_DIM;      rattr = A_BOLD; }
        wattron(win_dir_, COLOR_PAIR(rpair) | rattr);

        // convert-core: is this row a marked file? (path-keyed; skip the lookup
        // entirely when nothing is marked - the common case).
        bool marked = false;
        if (!marked_.empty() && !is_dir) {
            std::string ep = browserEntryPath(idx);
            marked = !ep.empty() && marked_.contains(ep);
        }
        const bool ico = config_.nerd_icons;
        // With icons on, reserve the prefix cell (the glyph replaces the "+"/space).
        // A marked file shows "* " (non-icon) or a star glyph (icon mode).
        std::string prefix = ico ? "  " : (is_dir ? "+ " : (marked ? "* " : "  "));
        int avail = cw - 1;
        std::string d;
        if (is_episode_row) {
            // Pin the state glyph (after the prefix) and the resume time (right); marquee
            // ONLY the title between them, so the Slice 3 state is readable at every
            // scroll offset. Widths are per-row via dispWidth because the glyph varies
            // (a "NN% " is wider than "· ", and the marks are non-ASCII) - never a
            // hardcoded column count. Mirrors the playlist's pin-then-marquee shape; in
            // icon mode the filetype-cell overlay below still fires (two pinned prefixes).
            int head_w  = dispWidth(ep_glyph);
            int tail_w  = dispWidth(ep_extra);
            int title_w = avail - (int)prefix.size() - head_w - tail_w;
            std::string t = (title_w > 0) ? scrollToWidth(display, title_w, text_scroll_offset_) : "";
            d = prefix + ep_glyph + t + ep_extra;
        } else if (ico) {
            // Keep the icon cell fixed: marquee only the name, not the prefix, so
            // a long scrolling filename never slides under the overlaid glyph.
            int name_w = avail - (int)prefix.size();
            std::string nm = (name_w > 0) ? scrollToWidth(display, name_w, text_scroll_offset_) : "";
            d = prefix + nm;
        } else {
            d = scrollToWidth(prefix + display, avail, text_scroll_offset_);
        }
        std::wstring wd = utf8_to_wide(padToWidth(d, cw));
        mvwaddnwstr(win_dir_, i+1, cx, wd.c_str(), (int)wd.size());
        if (ico) {   // overlay glyph on the reserved cell (wide API → real glyph)
            cchar_t cc;
            wchar_t s[2] = { is_dir ? L'\uf07b' : (marked ? L'\uf005' : L'\uf001'), 0 };  // folder / star / music
            setcchar(&cc, s, rattr, rpair, nullptr);
            mvwadd_wch(win_dir_, i+1, cx, &cc);
        }

        wattroff(win_dir_, A_BOLD|A_REVERSE|COLOR_PAIR(CP_SELECTED)
                         |COLOR_PAIR(CP_SELECTED_UNFOCUSED)
                         |COLOR_PAIR(CP_TITLE)|COLOR_PAIR(CP_DIM));
    }
    if (aw) {
        panelFrame(win_dir_, hdr, focused, L'\uf07b');
    } else if (!focused) {
        wattron(win_dir_, COLOR_PAIR(CP_BORDER));
        box(win_dir_, 0, 0);
        wattroff(win_dir_, COLOR_PAIR(CP_BORDER));
    }
}

std::optional<std::size_t> UIManager::nowPlayingRow() const {
    if (audio_.state() == PlaybackState::Stopped) return std::nullopt;
    // A list that does not play has no such row, even if it holds the same track.
    if (!cd_view_ && viewed_ != lists_.playing()) return std::nullopt;
    // CD mode: currentTrack() carries no CD identity (openCD clears it), so map
    // the playing track number to its playlist row directly - the same
    // cdTrackNumber(path) match drawTitleBar uses for the CD title. This is what
    // lets the lit row and the F3 follow-sync track CD playback (including CD
    // auto-advance and file->CD returns) like every other source.
    if (audio_.cdMode()) {
        int t = audio_.cdCurrentTrack();
        // != kNoTrack, not > 0: track 0 is the hidden track and has a row like
        // any other, so `<= 0` would leave it unlit while it played.
        if (t == CDSource::kNoTrack) return std::nullopt;
        const std::string drive = audio_.cdSource().driveLetter();
        // The playlist's own row: the entry of this disc, or a row of a disc loaded the
        // old way. Not while the disc's own list plays: that is another turn, even if
        // the playlist holds the same track.
        if (!cd_view_ && deck_.discPlays()) return std::nullopt;
        const std::string entry = cdid::make(deck_.disc().id, t);
        for (std::size_t i = 0; i < shown().size(); ++i) {
            const std::string& p = shown().at(i).path;
            std::string d; int n = 0;
            if (p == entry || (parseCDPath(p, d, n) && n == t && d == drive)) return i;
        }
        return std::nullopt;   // queue-launched CD track: no row, lights nothing
    }
    const bool stream = audio_.streamMode();
    const std::string want = stream ? audio_.streamUrl()
                                    : audio_.currentTrack().path;
    if (want.empty()) return std::nullopt;
    for (std::size_t i = 0; i < shown().size(); ++i)
        if (shown().at(i).path == want) return i;
    return std::nullopt;   // queue-launched station: no row, lights nothing
}

const TrackInfo* UIManager::nowPlayingTrack() const {
    if (audio_.streamMode()) return nullptr;
    if (audio_.state() == PlaybackState::Stopped) return nullptr;
    return &audio_.currentTrack();
}

// Both panes' cursor/scroll reconciliation is panescroll::ensureVisible - the same
// three steps in the same order, so the two panes cannot land on different rules.
// The math moved to PaneScroll.h unchanged when the browser pane got the same
// invariant (slice 9); this body is a wrapper over what it always did.
void UIManager::ensurePlaylistCursorVisible() {
    panescroll::ensureVisible(pl_cursor_, pl_scroll_, (int)shown().size(),
                              win_playlist_ ? paneVisibleRows(win_playlist_) : 0);
}

// Short uppercase type tag for the optional F11 filetype column (MOC parity).
// "" for non-files (CD tracks, streams) and unrecognised extensions - a blank
// tag also zeroes the column width for that row, so the title reclaims the
// space (see the ftw math in drawPlaylist).
// Is this the path of something that can be played from disk right now: an
// audio file that exists, or a cue track whose sheet exists?
static bool trackPathPlayable(const std::string& path) {
    if (cue::isCuePath(path)) return fs::exists(cue::containerOf(path));
    return fs::exists(path) && PlaylistManager::isSupportedAudio(path);
}

// What a row of [Recent] or [FAVs] says: the file name, or for a cue track
// "Artist - Title" from its sheet (its path ends in "#cue=NN", which says nothing).
static std::string browserFileLabel(const std::string& path) {
    if (cue::isCuePath(path)) {
        cue::VirtualTrack vt;
        if (cue::resolve(path, vt)) return PlaylistManager::displayTitleFor(path, vt.performer, vt.title);
    }
    return fs::path(path).filename().string();
}

static std::string fileTypeTag(const std::string& path_in) {
    if (cdid::isPath(path_in)) return "CD";        // among files it says something
    if (isCDTrackPath(path_in) || isStreamPath(path_in)) return "";
    // A cue track shows the type of the audio file it lies in. The draw loop asks
    // for every visible row, and an album's rows share one sheet, so the answer
    // for the last sheet is kept instead of asked again (UI thread only).
    std::string path = path_in;
    if (cue::isCuePath(path_in)) {
        static std::string last_container, last_source;
        const std::string container = cue::containerOf(path_in);
        if (container != last_container) {
            last_container = container;
            last_source    = cue::sourceOf(path_in);
        }
        path = last_source;
        if (path.empty()) return "";
    }
    std::string ext = fs::path(path).extension().string();
    if (ext.size() < 2) return "";
    ext.erase(0, 1);                                     // drop the dot
    for (char& c : ext) c = (char)std::toupper((unsigned char)c);
    if (ext == "AIF") ext = "AIFF";
    if (ext == "MP4") ext = "M4A";
    static const char* known[] = { "FLAC", "MP3", "OGG", "OPUS", "WAV",
                                   "AIFF", "M4A", "M4B", "AAC", "WV" };
    for (const char* k : known)
        if (ext == k) return ext;
    return "";   // unknown extension: no tag (safer than guessing)
}

// ─── Per-character sparkle phase (Awesome) ──────────────────────────────────
//
// A STABLE pseudo-random offset per (playlist row, character), so neighbouring
// characters sit at unrelated points in the twinkle cycle.
//
// Why not `+1` per column: a straight ramp makes the cycle TRAVEL along the row -
// a wave, which reads as one effect moving rather than many characters twinkling
// independently. Scrambling the index is what turns it into glitter.
//
// STABLE is the other half, and it matters as much: the offset must depend only on
// where the character IS, never on the frame. A hash that changed per frame would
// re-roll every cell every step and read as static/noise, not as light catching a
// surface. Only the shared beat moves; the pattern underneath is fixed.
//
// Keyed on the PLAYLIST INDEX rather than the screen row, so two sparkling rows
// decorrelate from each other and neither pattern crawls when the pane scrolls.
//
// Bit-mix is the usual xorshift-multiply; the constants are arbitrary odd values.
// This is decoration, so the only requirement is that it looks unpatterned.
static inline unsigned sparkleCellPhase(std::size_t row, std::size_t col) {
    unsigned h = (unsigned)row * 2654435761u ^ (unsigned)col * 2246822519u;
    h ^= h >> 13; h *= 3266489917u; h ^= h >> 16;
    return h;
}

void UIManager::drawPlaylist() {
    werase(win_playlist_);
    int rows, cols;
    getmaxyx(win_playlist_, rows, cols);
    (void)rows;
    bool focused = (focus_ == Pane::Playlist);
    const PlaylistManager& list = shown();       // the playlist, or the CD in its place (F4)
    // Total duration
    int total_secs = 0;
    for (std::size_t ii = 0; ii < list.size(); ++ii)
        total_secs += list.at(ii).duration_sec;
    std::string total_str;
    if (total_secs > 0) {
        int th = total_secs / 3600;
        int tm = (total_secs % 3600) / 60;
        int ts = total_secs % 60;
        if (th > 0)
            total_str = std::to_string(th) + "h " + std::to_string(tm) + "m";
        else
            total_str = std::to_string(tm) + "m " + std::to_string(ts) + "s";
    }

    const bool aw = config_.awesome_mode;
    const int  cx = aw ? 1 : 0;
    const int  cw = aw ? cols - 2 : cols;
    // [cursor/total], 1-based - "where am I" on a long list. [0] when empty
    // (never [1/0]); cursor clamped so a stale value can't print past the size.
    // The hidden track is a row in this list but it is not one of the disc's
    // tracks, so it is subtracted from the total and reported separately. A
    // thirteen-track disc reads 13 whether or not it hides a fourteenth thing at
    // the front, because 13 is what the disc says. The "+1" beside it is the
    // literal one - a disc has at most one pregap and it is always first - and
    // the two numbers are never added.
    //
    // Every other playlist, and every CD without a hidden track, takes the
    // else-branch of a single bool and is byte-for-byte what it was.
    const bool   htoa_row  = cdHasHtoaRow();   // in the list on screen
    const size_t pl_tracks = list.size() - (htoa_row ? 1u : 0u);

    // One playlist: " Playlist [3/12]", as it always was. Several: " Road trip 2/4 [3/12]".
    const bool several = !cd_view_ && lists_.count() > 1;
    std::string hdr = cd_view_ ? " " + cdLabel() + " ["
                    : !several ? std::string(" Playlist [")
                    : " " + truncateToWidth(foldForDisplay(lists_.name(viewed_)), std::max(8, cols / 3))
                      + " " + std::to_string(lists_.placeOf(viewed_) + 1) + "/" + std::to_string(lists_.count()) + " [";
    if (list.size() == 0) {
        hdr += "0]";
    } else if (htoa_row && pl_cursor_ >= 0 && pl_cursor_ < (int)list.size()
               && [&]{ std::string d; int n = 0;
                       return parseCDPath(list.at((size_t)pl_cursor_).path, d, n)
                              && n == 0; }()) {
        // Sitting on the hidden track: no numbered track is current, and "0"
        // would claim the disc has a track numbered zero. It does not.
        hdr += "-/" + std::to_string(pl_tracks) + "]";
    } else {
        // Position counts rows the user can be on, minus the hidden one when it
        // sits above the cursor - so the number still matches the track.
        int pos = std::min(pl_cursor_ + 1, (int)list.size());
        if (htoa_row && pos > 0) --pos;
        hdr += std::to_string(std::max(pos, 1)) + "/" + std::to_string(pl_tracks) + "]";
    }
    if (htoa_row) hdr += "  +1 HTOA";
    if (!cd_view_ && viewed().isLoading()) {
        hdr += "  [loading " + std::to_string(viewed().pendingCount()) + "...]";
    } else if (!total_str.empty()) {
        hdr += "  " + total_str;
    }
    // Which list this is has to be plain at any width, so the way to the other one
    // stands here only while there is one.
    if (cd_view_) hdr += "  F4:playlist";
    else if (deck_.hasOwnList()) hdr += "  F4:CD";
    const char* slbl = cd_view_ ? "" : viewed().sortLabel();
    // Another list plays: which one. Its name is what gives way when there is no room.
    if (several && lists_.playing() != 0 && lists_.playing() != viewed_
        && audio_.state() != PlaybackState::Stopped && !deck_.discPlays()) {
        const int room = cols - dispWidth(hdr) - 14 - (slbl && slbl[0] ? 7 + (int)std::strlen(slbl) : 0);
        if (room >= 4) hdr += "  playing: " + truncateToWidth(foldForDisplay(lists_.name(lists_.playing())), room);
    }
    if (slbl && slbl[0]) hdr += std::string("  sort:") + slbl;
    hdr += " ";
    if (!aw) {
        wattron(win_playlist_, focused ? (COLOR_PAIR(CP_FOCUSED)|A_BOLD)
                                       : (COLOR_PAIR(CP_BORDER)|A_BOLD));
        const std::wstring bar = utf8_to_wide(padToWidth(hdr, cols));      // a name may be anything
        mvwaddnwstr(win_playlist_, 0, 0, bar.c_str(), (int)bar.size());
        wattroff(win_playlist_, A_BOLD|COLOR_PAIR(CP_FOCUSED)|COLOR_PAIR(CP_BORDER));
    }
    int visible = paneVisibleRows(win_playlist_);
    // Guard against a stale scroll offset left past the end of the list (e.g.
    // a load where every track was a duplicate) - otherwise the bounds check
    // below fires on the first row and the pane draws blank.
    if (pl_scroll_ >= (int)list.size())
        pl_scroll_ = std::max(0, (int)list.size() - 1);
    if (pl_scroll_ < 0) pl_scroll_ = 0;
    ensurePlaylistCursorVisible();   // the invariant: every offscreen-cursor path self-heals here
    // Lit row = nowPlayingRow(); see the accessor for why current() can't be used
    // here (stale in stream mode; queue-launched stations light no row). Computed
    // once before the loop - the accessor scans the playlist, so a per-row call
    // would be O(n^2) on the draw path.
    const std::optional<std::size_t> now_row = nowPlayingRow();
    // Most-played sparkle. The winner set is cached (see sparkleWinners()); empty is
    // the common answer and costs a bool test per row.
    //
    // THE BEAT IS ALREADY RUNNING. text_scroll_offset_ advances every ~300ms and sets
    // redraw_needed_ unconditionally (tickFrame), which drives a full drawAll() - so
    // this pane already repaints ~3.3 times a second in both modes, playing or idle,
    // and the shimmer costs NO new frames. drawAnimatedPanes deliberately excludes
    // this pane, so the 80ms marquee tick is not what animates it and forcing redraws
    // there to go faster would buy a strobe, not a shimmer.
    const std::unordered_set<std::string>& sparkle = sparkleWinners();
    // HALF the text-scroll rate, same source: the offset steps every ~300ms, the
    // sparkle advances every OTHER step (~600ms). Both modes take the halving -
    // Classic's whole-row pulse read as a flash at 1.7Hz and reads as a breath at
    // 0.83Hz, which is what a pulse should do.
    const unsigned sparkle_phase = (unsigned)(text_scroll_offset_ / 2);
    for (int i = 0; i < visible; ++i) {
        size_t idx = (size_t)(pl_scroll_ + i);
        if (idx >= list.size()) break;
        const auto& e  = list.at(idx);
        bool cursor  = ((int)idx == pl_cursor_);
        bool playing = now_row && *now_row == idx;
        short rpair = CP_DIM; attr_t rattr = A_BOLD;
        if      (cursor && focused) { rpair = CP_SELECTED;  rattr = A_BOLD; }
        else if (cursor)            { rpair = CP_SELECTED_UNFOCUSED; rattr = A_BOLD; }
        else if (playing)           { rpair = CP_STATUS_OK; rattr = A_BOLD; }
        else                        { rpair = CP_DIM;       rattr = A_BOLD; }
        // Sparkle rides ON TOP of the pair the precedence chain just chose, and never
        // competes for the mark cell (already contended by "> ", the CD "* " and the
        // Nerd play glyph). Vanishing exactly when the row is under the cursor or
        // playing - when someone is most likely to be looking at it - is the worst
        // behaviour available, so the cursor/playing rows shimmer by ATTRIBUTE while
        // keeping their colour.
        bool twinkle = false;
        if (!sparkle.empty() && sparkle.count(libidx::detail::foldPathKey(e.path))) {
            if (aw && !cursor && !playing) {
                // Awesome: PER CHARACTER, drawn in the twinkle loop below - the row
                // does not change colour as a unit, each character rides its own
                // phase. That is what makes the two modes read as different idioms
                // rather than one effect tinted twice.
                twinkle = true;
            } else {
                // Classic, and any cursor/playing row: a whole-row intensity pulse,
                // which is what a CGA program would do and which composes with any
                // pair. NOT A_BLINK - depending on PDCursesMod wingui's handling of
                // it is not something to build a feature on.
                rattr = (sparkle_phase % 2) ? A_NORMAL : A_BOLD;
            }
        }
        wattron(win_playlist_, COLOR_PAIR(rpair) | rattr);
        const bool ico = config_.nerd_icons;
        std::string mark = (playing && !ico) ? "> " : "  ";
        // CD-S3: a CD row marked for ripping shows the SAME "* " the browser uses
        // for convert marks - one visual language for one concept, rather than a
        // second CD-specific glyph. The playing marker still wins the cell, and
        // the lookup is skipped entirely when nothing is marked (the common case),
        // mirroring the browser's guard.
        if (!cd_sel_.empty() && mark != "> " && cd_sel_.contains(e.path))
            mark = "* ";
        // Optional filetype column (F11): a fixed 4-char field + 1 space between
        // title and duration. Blank tag (CD/stream/unknown) = zero width for
        // that row, title reclaims the space.
        std::string ftype;
        int ftw = 0;
        if (config_.show_filetype) {
            ftype = fileTypeTag(e.path);
            ftw = ftype.empty() ? 0 : 5;
        }
        std::string dur  = formatTime(e.duration_sec);
        // THE marquee-width constraint: nw is computed ONCE, with ftw already
        // subtracted, and this single value feeds BOTH the scroll decision and
        // the render (scrollToWidth marquees iff dispWidth > nw). A second
        // width calc anywhere makes long titles scroll against the wrong width.
        int nw = cw - (int)mark.size() - (int)dur.size() - 3 - ftw;
        const bool gone = deck_.missing(e.path);     // a track of a CD that is in no drive
        std::string name = (nw > 0) ? scrollToWidth(gone ? "[no disc] " + e.display_title : e.display_title, nw, text_scroll_offset_) : "";
        std::string ftcol = ftw ? (padToWidth(ftype, 4) + " ") : "";
        std::string line = " " + mark + name + " " + ftcol + dur + " ";
        std::wstring wline = utf8_to_wide(padToWidth(line, cw));
        if (twinkle) {
            // Awesome per-character sparkle. The ramp rests at the ROW'S OWN pair for
            // three beats (-1), then rises through the theme's viz hues and falls back
            // - so at any instant most characters sit at the row colour and a scatter
            // of them are lit. A cycle with no rest would put every character on some
            // viz hue at once, which is confetti rather than glitter, and it would
            // cost the title its readability.
            //
            // _B variants and CP_VIZ_TIP ONLY. The solid CP_VIZ_* pairs are fg==bg and
            // would paint the row out; these are the same hues on the base bg.
            static const short kTwinkle[8] = {
                -1, -1, -1, CP_VIZ_LOW_B, CP_VIZ_MID_B, CP_VIZ_HIGH_B,
                CP_VIZ_TIP, CP_VIZ_MID_B };
            // wmove ONCE, then wadd_wch sequentially: curses advances the cursor by
            // each glyph's OWN width, so this stays correct for fullwidth CJK.
            // Indexing columns by codepoint would not - the two diverge the moment a
            // title holds a wide glyph, and that is the column-vs-byte trap this
            // codebase already paid for once.
            //
            // The padding spaces take a pair too and are unaffected by it: every pair
            // here shares CP_DIM's base bg in Awesome, and a space paints bg only. So
            // the twinkle shows on glyphs and nowhere else, which is what "per
            // character" should mean.
            wmove(win_playlist_, i+1, cx);
            for (std::size_t k = 0; k < wline.size(); ++k) {
                const unsigned ph = (sparkle_phase + sparkleCellPhase(idx, k)) % 8u;
                const short    tp = kTwinkle[ph];
                cchar_t cc; wchar_t s[2] = { wline[k], 0 };
                setcchar(&cc, s, rattr, (tp < 0) ? rpair : tp, nullptr);
                if (wadd_wch(win_playlist_, &cc) == ERR) break;   // ran out of row
            }
        } else {
            mvwaddnwstr(win_playlist_, i+1, cx, wline.c_str(), (int)wline.size());
        }
        if (ico && playing) {   // play glyph on the reserved mark cell
            cchar_t cc;
            wchar_t s[2] = { L'\uf04b', 0 };  // play
            setcchar(&cc, s, rattr, rpair, nullptr);
            mvwadd_wch(win_playlist_, i+1, cx + 1, &cc);
        }
        wattroff(win_playlist_, A_BOLD|A_REVERSE|COLOR_PAIR(CP_SELECTED)
                              |COLOR_PAIR(CP_SELECTED_UNFOCUSED)
                              |COLOR_PAIR(CP_STATUS_OK)|COLOR_PAIR(CP_DIM));
    }
    if (aw) {
        panelFrame(win_playlist_, hdr, focused, cd_view_ ? L'\uf192' : L'\uf03a');
    } else if (!focused) {
        wattron(win_playlist_, COLOR_PAIR(CP_BORDER));
        box(win_playlist_, 0, 0);
        // Without the focus the frame takes the place of the header. While a CD is loaded
        // there are two lists this can be, so then it says which, on the frame. So it does
        // with several playlists.
        if (deck_.hasOwnList() || several) {
            const std::wstring wh = utf8_to_wide(truncateToWidth(hdr, std::max(0, cols - 4)));
            mvwaddnwstr(win_playlist_, 0, 2, wh.c_str(), (int)wh.size());
        }
        wattroff(win_playlist_, COLOR_PAIR(CP_BORDER));
    }
}

// ── Visualizer ────────────────────────────────────────────────────────────────
void UIManager::drawVisualizer() {
    werase(win_viz_);
    int rows, cols;
    getmaxyx(win_viz_, rows, cols);

    const bool aw = config_.awesome_mode;
    // Header (Classic: full-width bar on row 0; Awesome: title lives in the frame)
    if (!aw) {
        wattron(win_viz_, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
        std::string hdr = " Visualizer ";
        hdr.resize((size_t)cols, ' ');
        mvwaddnstr(win_viz_, 0, 0, hdr.c_str(), cols);
        wattroff(win_viz_, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
    }

    if (audio_.state() == PlaybackState::Stopped) {
        wattron(win_viz_, COLOR_PAIR(CP_DIM) | A_DIM);
        const char* msg = "  no signal  ";
        int mx = (cols - (int)strlen(msg)) / 2;
        int my = rows / 2;
        if (mx > 0) mvwaddstr(win_viz_, my, mx, msg);
        wattroff(win_viz_, COLOR_PAIR(CP_DIM) | A_DIM);
        if (aw) panelFrame(win_viz_, " Spectrum ", false, L'\uf001');
        return;
    }

    // Draw bars
    const int bar_area_rows = rows - 2;  // -1 header, -1 bottom border row
    const int bar_area_cols = cols - 2;  // -1 each side border
    if (bar_area_rows < 2 || bar_area_cols < 4) return;

    // Thin, uniform bars that fill the width. Each bar is a SINGLE column with a
    // SINGLE-column gap (slot 2); the count grows to fill the strip rather than the
    // bars getting wider. A 1-col bar can't show a seam down its middle (a 2-col one
    // does, on many fonts) and 1-on/1-off never clumps. Since that's usually MORE
    // than the 64 DSP bins, each bar's level is linearly INTERPOLATED across the bins,
    // so every bar is distinct; the sub-slot remainder is a tiny centred margin.
    const int bar_w = 1, gap = 1, slot = bar_w + gap;
    // Count the last bar with no trailing gap (drawn width == 2*n_bars - 1); the
    // old n_bars*slot counted a phantom trailing gap that fell off the right edge,
    // leaving an empty slot pinned there at even widths. Center on the real drawn
    // width and push any single leftover column LEFT so the rightmost bar stays
    // flush at the right border.
    const int n_bars  = std::clamp((bar_area_cols + gap) / slot, 1, 4 * VIZ_BINS);
    const int used    = n_bars * slot - gap;                              // = 2*n_bars - 1
    const int x_start = 1 + std::max(0, (bar_area_cols - used + 1) / 2);   // slack -> left, right flush

    for (int b = 0; b < n_bars; ++b) {
        const int x0 = x_start + b * slot;

        float val;
        if (n_bars <= 1) {
            val = viz_smoothed_[0];
        } else {
            const double fb  = (double)b * (VIZ_BINS - 1) / (n_bars - 1);  // bin position
            const int    i0  = (int)fb;
            const int    i1  = std::min(i0 + 1, VIZ_BINS - 1);
            const float  frac = (float)(fb - i0);
            val = viz_smoothed_[i0] * (1.0f - frac) + viz_smoothed_[i1] * frac;
        }
        // Short Awesome strip crushes dynamics -> lift with a gamma + gain and a
        // taller floor so bars fill the strip; Classic's tall pane keeps the raw
        // response.
        float floor = kVizFloorCells;
        if (aw) { val = std::pow(val, 0.65f) * 1.10f; floor = kVizStripFloorCells; }
        // Lift the resting floor per spectrum style: 80s LED +20%, classic bars +10%.
        floor *= config_.viz_led ? 1.20f : 1.10f;
        float exact = std::clamp(val, 0.0f, 1.0f) * bar_area_rows;
        if (exact < floor) exact = floor;

        if (config_.viz_led) {
            // 80s graphic-EQ (F2 on): stacked LED segments, colour by HEIGHT in FIXED
            // zones - base band at the bottom rising to the peak colour at the top
            // (idle bars sit green; only loud ones reach red). Each lit cell is a lower
            // half-block on the base bg, so a dark gap sits above it => discrete LEDs.
            // >=1 keeps a lit baseline LED while playing (EQ resting row).
            const int full = std::clamp((int)(exact + 0.5f), 1, bar_area_rows);
            for (int r = 0; r < full; ++r) {
                const int   screen_row = rows - 1 - r;
                const float fr = (bar_area_rows > 1) ? (float)r / (bar_area_rows - 1) : 1.0f;
                const short pair = (fr < 0.50f) ? CP_VIZ_LOW_B
                                 : (fr < 0.78f) ? CP_VIZ_MID_B
                                 : (fr < 0.92f) ? CP_VIZ_HIGH_B : CP_VIZ_TIP;
                cchar_t cc; wchar_t s[2] = { (wchar_t)0x2584, 0 };   // ▄ LOWER HALF BLOCK
                setcchar(&cc, s, A_NORMAL, pair, nullptr);
                for (int c = 0; c < bar_w && x0 + c < cols - 1; ++c)
                    mvwadd_wch(win_viz_, screen_row, x0 + c, &cc);
            }
        } else {
            // Classic solid bars (default): colour by FREQUENCY position, peak-tipped,
            // with an 8x sub-cell fractional top (▁..▇) for smooth motion.
            int full    = (int)exact;
            int eighths = (int)((exact - full) * 8.0f + 0.5f);
            if (eighths >= 8) { ++full; eighths = 0; }
            full = std::clamp(full, 0, bar_area_rows);
            const float pos  = (float)b / n_bars;
            const short pair = (pos < 0.33f) ? CP_VIZ_LOW
                             : (pos < 0.66f) ? CP_VIZ_MID : CP_VIZ_HIGH;
            for (int r = 0; r < bar_area_rows; ++r) {
                const int screen_row = rows - 1 - r;
                if (r < full) {
                    const short dp = (r == full - 1 && eighths == 0) ? CP_VIZ_PEAK : pair;
                    wattron(win_viz_, COLOR_PAIR(dp));
                    for (int c = 0; c < bar_w && x0 + c < cols - 1; ++c)
                        mvwaddch(win_viz_, screen_row, x0 + c, ' ');
                    wattroff(win_viz_, COLOR_PAIR(dp));
                } else if (r == full && eighths > 0) {
                    cchar_t cc; wchar_t s[2] = { (wchar_t)(0x2580 + eighths), 0 };
                    setcchar(&cc, s, A_NORMAL, CP_VIZ_TIP, nullptr);
                    for (int c = 0; c < bar_w && x0 + c < cols - 1; ++c)
                        mvwadd_wch(win_viz_, screen_row, x0 + c, &cc);
                }
            }
        }
    }

    if (aw) {
        panelFrame(win_viz_, " Spectrum ", false, L'\uf001');
    } else {
        // Border
        wattron(win_viz_, COLOR_PAIR(CP_BORDER));
        box(win_viz_, 0, 0);
        wattroff(win_viz_, COLOR_PAIR(CP_BORDER));

        // Redraw header over border top
        wattron(win_viz_, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
        std::string hdr2 = " Visualizer [v:back] ";
        mvwaddnstr(win_viz_, 0, 0, hdr2.c_str(), cols);
        wattroff(win_viz_, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
    }
}

// ── Help screen ───────────────────────────────────────────────────────────────
void UIManager::drawHelp() {
    WINDOW* w = win_playlist_;
    werase(w);
    int rows, cols;
    getmaxyx(w, rows, cols);

#ifdef PDCURSES
    const bool wingui = true;
#else
    const bool wingui = false;
#endif
    const std::vector<helpkeys::Line> lines = helpkeys::lines(cols, wingui);   // HelpKeys.h
    const int text_x = helpkeys::textColumn(cols);

    int total_lines  = (int)lines.size();
    int visible_rows = rows - 2;  // -1 header -1 border bottom

    // Clamp scroll
    int max_scroll = std::max(0, total_lines - visible_rows);
    help_scroll_ = std::clamp(help_scroll_, 0, max_scroll);

    // Header
    std::string hdr = cols >= 48 ? " RE-MOCT keybindings  [? close  j/k scroll] "
                                 : " Keys  [? close  j/k scroll] ";
    hdr.resize((size_t)cols, ' ');
    wattron(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
    mvwaddnstr(w, 0, 0, hdr.c_str(), cols);
    wattroff(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);

    // Render visible lines
    for (int r = 0; r < visible_rows; ++r) {
        int li = help_scroll_ + r;
        if (li >= total_lines) break;
        int screen_row = r + 1;

        const helpkeys::Line& l = lines[(size_t)li];
        if (l.section) {
            // Section header - cyan bold, full width
            wattron(w, COLOR_PAIR(CP_TITLE) | A_BOLD);
            std::string sh = "  " + l.key;
            sh.resize((size_t)cols, ' ');
            mvwaddnstr(w, screen_row, 0, sh.c_str(), cols);
            wattroff(w, COLOR_PAIR(CP_TITLE) | A_BOLD);
        } else {
            wattron(w, COLOR_PAIR(CP_STATUS_OK));
            std::string k = "    " + l.key;
            k.resize((size_t)text_x, ' ');
            mvwaddnstr(w, screen_row, 0, k.c_str(), text_x);
            wattroff(w, COLOR_PAIR(CP_STATUS_OK));
            wattron(w, COLOR_PAIR(CP_DIM));
            mvwaddnstr(w, screen_row, text_x, l.text.c_str(), std::max(0, cols - text_x - 1));
            wattroff(w, COLOR_PAIR(CP_DIM));
        }
    }

    // Scroll indicator on right border
    if (total_lines > visible_rows) {
        wattron(w, COLOR_PAIR(CP_DIM));
        if (help_scroll_ > 0)
            mvwaddstr(w, 1, cols - 2, "^");
        if (help_scroll_ < max_scroll)
            mvwaddstr(w, rows - 2, cols - 2, "v");
        wattroff(w, COLOR_PAIR(CP_DIM));
    }

    if (config_.awesome_mode) {
        panelFrame(w, hdr, focus_ == Pane::Playlist, L'\uf059');
    } else {
        // Border
        wattron(w, COLOR_PAIR(CP_BORDER));
        box(w, 0, 0);
        wattroff(w, COLOR_PAIR(CP_BORDER));
        // Redraw header over border top
        wattron(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
        mvwaddnstr(w, 0, 0, hdr.c_str(), cols);
        wattroff(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
    }
}

// ── Bookmarks popup ───────────────────────────────────────────────────────────
void UIManager::drawBookmarks() {
    WINDOW* w = win_playlist_;
    werase(w);
    int rows, cols;
    getmaxyx(w, rows, cols);

    std::string hdr = " Bookmarks  [Enter:jump  x:del  B:close] ";
    hdr.resize((size_t)cols, ' ');
    wattron(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
    mvwaddnstr(w, 0, 0, hdr.c_str(), cols);
    wattroff(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);

    const auto& bm = config_.bookmarks;
    if (bm.empty()) {
        wattron(w, COLOR_PAIR(CP_DIM));
        mvwaddstr(w, rows/2, 2, "No bookmarks yet.  Press b to add current dir.");
        wattroff(w, COLOR_PAIR(CP_DIM));
    } else {
        // Clamp cursor
        bookmark_cursor_ = std::clamp(bookmark_cursor_, 0, (int)bm.size()-1);
        int visible = rows - 2;
        int scroll  = std::max(0, bookmark_cursor_ - visible/2);
        scroll      = std::min(scroll, std::max(0, (int)bm.size() - visible));

        for (int i = 0; i < visible; ++i) {
            int bi = scroll + i;
            if (bi >= (int)bm.size()) break;
            bool cursor = (bi == bookmark_cursor_);
            if (cursor) wattron(w, COLOR_PAIR(CP_SELECTED)|A_BOLD);
            else        wattron(w, COLOR_PAIR(CP_DIM)|A_BOLD);

            // Column-aware UTF-8: marquee + pad in DISPLAY columns (not bytes), then
            // draw via the wide API so multibyte titles render and align correctly.
            std::string body = " " + scrollToWidth(bm[(size_t)bi], cols - 2, text_scroll_offset_);
            std::wstring wline = utf8_to_wide(padToWidth(body, cols));
            mvwaddnwstr(w, i+1, 0, wline.c_str(), (int)wline.size());

            if (cursor) wattroff(w, COLOR_PAIR(CP_SELECTED)|A_BOLD);
            else        wattroff(w, COLOR_PAIR(CP_DIM)|A_BOLD);
        }
    }

    if (config_.awesome_mode) {
        panelFrame(w, hdr, focus_ == Pane::Playlist, L'\uf02e');
    } else {
        wattron(w, COLOR_PAIR(CP_BORDER));
        box(w, 0, 0);
        wattroff(w, COLOR_PAIR(CP_BORDER));
        wattron(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
        mvwaddnstr(w, 0, 0, hdr.c_str(), cols);
        wattroff(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
    }
}

// ── The playlists ────────────────────────────────────────────────────────────
void UIManager::openPlaylists() {
    right_pane_  = RightPane::Playlists;
    lists_cursor_ = (int)lists_.placeOf(viewed_);
    lists_delete_ = 0;
    redraw_needed_.store(true);
}

void UIManager::drawPlaylists() {
    WINDOW* w = win_playlist_;
    werase(w);
    int rows, cols;
    getmaxyx(w, rows, cols);

    std::string hdr = cols >= 66 ? " Playlists  [Enter:show n:new r:name c:copy d:del K/J:move #:close] "
                    : cols >= 44 ? " Playlists  [Enter n r c d K/J  #:close] " : " Playlists  [#:close] ";
    auto line = [&](int y, const std::string& s) {
        const std::wstring wl = utf8_to_wide(padToWidth(s, cols));
        mvwaddnwstr(w, y, 0, wl.c_str(), (int)wl.size());
    };
    const int n = (int)lists_.count();
    lists_cursor_ = std::clamp(lists_cursor_, 0, n - 1);
    const int visible = std::max(1, rows - 3);           // the last line is for the question
    int scroll = std::max(0, lists_cursor_ - visible / 2);
    scroll     = std::min(scroll, std::max(0, n - visible));
    const bool sounds = audio_.state() != PlaybackState::Stopped && !deck_.discPlays();

    for (int i = 0; i < visible && scroll + i < n; ++i) {
        const int  id     = lists_.idAt((std::size_t)(scroll + i));
        const bool cursor = scroll + i == lists_cursor_;
        const bool plays  = sounds && id == lists_.playing();
        const PlaylistManager& l = lists_.rows(id);
        long long secs = 0;
        for (const PlaylistEntry& e : l.entries()) secs += e.duration_sec;
        std::string right = std::to_string(l.size()) + (l.size() == 1 ? " track" : " tracks");
        if (secs > 0) right += secs >= 3600 ? "  " + std::to_string(secs / 3600) + "h " + std::to_string(secs % 3600 / 60) + "m"
                                            : "  " + std::to_string(secs / 60) + "m " + std::to_string(secs % 60) + "s";
        if (id == viewed_) right = "shown  " + right;
        if (plays)         right = "playing  " + right;
        const int room = std::max(4, cols - 6 - (int)right.size());
        const std::string name = foldForDisplay(lists_.name(id));
        const attr_t at = COLOR_PAIR(cursor ? CP_SELECTED : plays ? CP_STATUS_OK : CP_DIM) | A_BOLD;
        wattron(w, at);
        line(i + 1, "  " + padToWidth(cursor ? scrollToWidth(name, room, text_scroll_offset_) : truncateToWidth(name, room), room) + "  " + right);
        wattroff(w, at);
    }
    if (lists_delete_ != 0 && lists_.has(lists_delete_)) {
        const PlaylistManager& l = lists_.rows(lists_delete_);
        const std::string tail = "\" (" + std::to_string(l.size()) + (l.size() == 1 ? " track" : " tracks") + ")?  y / n";
        wattron(w, COLOR_PAIR(CP_STATUS_ERR) | A_BOLD);
        line(rows - 2, "  Delete \"" + truncateToWidth(foldForDisplay(lists_.name(lists_delete_)), std::max(4, cols - 12 - (int)tail.size())) + tail);
        wattroff(w, COLOR_PAIR(CP_STATUS_ERR) | A_BOLD);
    }

    if (config_.awesome_mode) {
        panelFrame(w, hdr, focus_ == Pane::Playlist, L'\uf0ca');
    } else {
        wattron(w, COLOR_PAIR(CP_BORDER));
        box(w, 0, 0);
        wattroff(w, COLOR_PAIR(CP_BORDER));
        wattron(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
        line(0, hdr);
        wattroff(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
    }
}

// Every key of the pane. Names are typed in the input bar, like everything that is typed.
void UIManager::handlePlaylistsInput(int ch) {
    redraw_needed_.store(true);
    const int n  = (int)lists_.count();
    lists_cursor_ = std::clamp(lists_cursor_, 0, n - 1);
    const int id = lists_.idAt((std::size_t)lists_cursor_);
    if (lists_delete_ != 0) {
        const int gone = lists_delete_;
        if (ch == ERR) return;
        lists_delete_ = 0;
        if (ch != 'y' && ch != 'Y') return;
        // The playing one: its track plays to its end, and then there is no next (Playlists.h).
        if (!lists_.remove(gone)) return;
        places_.erase(gone);
        armed_next_.clear();
        if (viewed_ == gone) {
            const int keep = lists_cursor_;
            showList(lists_.shownId());
            openPlaylists();
            lists_cursor_ = keep;
        }
        lists_cursor_ = std::clamp(lists_cursor_, 0, (int)lists_.count() - 1);
        return;
    }
    switch (ch) {
        case 17: audio_.stop(); running_ = false; return;
        case '#': case 27: right_pane_ = RightPane::Playlist; return;
        case 'j': case KEY_DOWN: lists_cursor_ = std::min(n - 1, lists_cursor_ + 1); return;
        case 'k': case KEY_UP:   lists_cursor_ = std::max(0, lists_cursor_ - 1); return;
        case KEY_HOME: lists_cursor_ = 0; return;
        case KEY_END:  lists_cursor_ = n - 1; return;
        case '\n': case '\r': case KEY_ENTER:
            focus_ = Pane::Playlist;
            showList(id);
            return;
        case 'n': lists_name_for_ = NameFor::New;    lists_name_id_ = 0;  openInputBar(InputMode::PlaylistName, ""); return;
        case 'r': lists_name_for_ = NameFor::Rename; lists_name_id_ = id; openInputBar(InputMode::PlaylistName, lists_.name(id)); return;
        case 'c': lists_name_for_ = NameFor::Copy;   lists_name_id_ = id; openInputBar(InputMode::PlaylistName, lists_.name(id) + " copy"); return;
        case 'K': if (lists_.move(id, -1)) --lists_cursor_; return;
        case 'J': if (lists_.move(id, +1)) ++lists_cursor_; return;
        case 'd':
            if (n < 2) {
                status_msg_        = "The last playlist stays. c in the playlist empties it";
                status_msg_ticks_  = 0;
                status_msg_yellow_ = true;
            } else lists_delete_ = id;
            return;
        case ' ': audio_.togglePause(); return;
        case 's': audio_.stop(); return;
        default: return;
    }
}

// ── Playlist-search results pane ─────────────────────────────────────────────
// Pick-to-jump results for \ (mirrors drawBookmarks). Lists matches by their
// display_title; Enter jumps pl_cursor_ to the match's REAL playlist index.
// The playlist itself is never filtered - see the UIManager.h contract.
void UIManager::drawSearchResults() {
    WINDOW* w = win_playlist_;
    werase(w);
    int rows, cols;
    getmaxyx(w, rows, cols);

    // Active source (set at \-time): playlist rows, or the browser's dir_display_.
    const bool browse = (search_source_ == SearchSource::Browser);
    const std::size_t src_n = browse ? dir_display_.size() : shown().size();
    auto src_row = [&](std::size_t pi) -> const std::string& {
        return browse ? dir_display_[pi] : shown().at(pi).display_title;
    };

    std::string hdr = " Search: " + search_query_ + "  ["
                    + std::to_string(search_results_.size())
                    + " matches  Enter:jump  Esc:close] ";
    hdr.resize((size_t)cols, ' ');
    wattron(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
    mvwaddnstr(w, 0, 0, hdr.c_str(), cols);
    wattroff(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);

    if (search_results_.empty()) {
        wattron(w, COLOR_PAIR(CP_DIM));
        mvwaddstr(w, rows/2, 2, "No matches.");
        wattroff(w, COLOR_PAIR(CP_DIM));
    } else {
        search_cursor_ = std::clamp(search_cursor_, 0, (int)search_results_.size()-1);
        int visible = rows - 2;
        int scroll  = std::max(0, search_cursor_ - visible/2);
        scroll      = std::min(scroll, std::max(0, (int)search_results_.size() - visible));

        // Validate-on-use (browser): if a visible row's live text no longer matches
        // the snapshot taken at search time, the list was rebuilt underneath us (dir
        // poll, async feed load, Back, anything) - the stored indices now point at
        // other rows. Close rather than render/jump into a stale list. Immune to how
        // or where the rebuild happened; no invalidate-on-change wiring required.
        if (browse) {
            for (int i = 0; i < visible; ++i) {
                int ri = scroll + i;
                if (ri >= (int)search_results_.size()) break;
                std::size_t pi = search_results_[(size_t)ri];
                if (pi >= src_n || src_row(pi) != search_labels_[(size_t)ri]) {
                    right_pane_ = RightPane::Playlist;
                    search_results_.clear();
                    search_labels_.clear();
                    redraw_needed_.store(true);
                    return;
                }
            }
        }

        for (int i = 0; i < visible; ++i) {
            int ri = scroll + i;
            if (ri >= (int)search_results_.size()) break;
            std::size_t pi = search_results_[(size_t)ri];
            if (pi >= src_n) continue;   // list shrank since search
            bool cursor = (ri == search_cursor_);
            if (cursor) wattron(w, COLOR_PAIR(CP_SELECTED)|A_BOLD);
            else        wattron(w, COLOR_PAIR(CP_DIM)|A_BOLD);

            // Column-aware UTF-8 (the drawBookmarks shape): marquee + pad in
            // display columns, draw via the wide API.
            std::string body = " " + scrollToWidth(src_row(pi),
                                                   cols - 2, text_scroll_offset_);
            std::wstring wline = utf8_to_wide(padToWidth(body, cols));
            mvwaddnwstr(w, i+1, 0, wline.c_str(), (int)wline.size());

            if (cursor) wattroff(w, COLOR_PAIR(CP_SELECTED)|A_BOLD);
            else        wattroff(w, COLOR_PAIR(CP_DIM)|A_BOLD);
        }
    }

    if (config_.awesome_mode) {
        panelFrame(w, hdr, focus_ == Pane::Playlist, L'\uf002');   // search glyph
    } else {
        wattron(w, COLOR_PAIR(CP_BORDER));
        box(w, 0, 0);
        wattroff(w, COLOR_PAIR(CP_BORDER));
        wattron(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
        mvwaddnstr(w, 0, 0, hdr.c_str(), cols);
        wattroff(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
    }
}

// Jump the playlist cursor to a real playlist index and return to the playlist
// view. One pl_cursor_ assignment is the whole jump: scroll-to-visible is the
// slice-5 draw-time invariant's job (never touch pl_scroll_ here), and the
// slice-6 follow-sync is unaffected (nothing about what's PLAYING changes).
void UIManager::jumpToPlaylistIndex(std::size_t idx) {
    if (idx >= shown().size()) return;
    pl_cursor_ = (int)idx;
    focus_ = Pane::Playlist;      // put the user's eyes where the cursor landed
    right_pane_ = RightPane::Playlist;
    redraw_needed_.store(true);
}

// Browser twin of jumpToPlaylistIndex. Unlike the playlist jump, focus STAYS on the
// browser (the user searched the left pane and wants to land there). Closing the
// results overlay (right_pane_ -> Playlist) returns the right pane to its normal view.
//
// One cursor assignment is the whole jump, exactly as in jumpToPlaylistIndex:
// scroll-to-visible is drawDirBrowser's invariant since slice 9.
void UIManager::jumpToBrowserIndex(std::size_t idx) {
    if (idx >= dir_entries_.size()) return;
    dir_cursor_ = (int)idx;
    focus_ = Pane::DirBrowser;
    right_pane_ = RightPane::Playlist;
    redraw_needed_.store(true);
}

// The browser twin, and as of slice 9 it is the SAME function as the playlist's -
// panescroll::ensureVisible, not a second implementation of the same idea.
//
// It used to be step 2 of three: it pulled the view to cover dir_cursor_ but never
// clamped the cursor into range and never clamped the scroll off the tail, and it
// ran only where a handler remembered to call it. It is now enforced at the top of
// drawDirBrowser(), so the four surviving handler calls are redundant rather than
// load-bearing - they are left in place because the function is idempotent and
// deleting working call sites buys nothing.
//
// win_dir_ is null-checked here where the old body was not. Not reachable today
// (every caller runs after the windows exist), but the draw-time call makes this
// the pane's one reconciliation point and it should not depend on that staying true.
void UIManager::ensureDirCursorVisible() {
    panescroll::ensureVisible(dir_cursor_, dir_scroll_, (int)dir_entries_.size(),
                              win_dir_ ? paneVisibleRows(win_dir_) : 0);
}

// Display-only: names the browser list the user is looking at, for the \-search
// not-found message ("... in browser: <label>"). Reads the in_* sub-mode flags, but
// purely to LABEL - search routing/jumping stays keyed on focus_/search_source_.
// Mirrors the sections drawDirBrowser's header names (minus the key hints).
std::string UIManager::browserSectionLabel() const {
    if (in_drive_list_) return "Drives";
    if (in_recent_)     return "Recent";
    if (in_favs_)       return "FAVs";
    if (in_radio_)      return "Radio";
    if (in_books_)      return "Books";
    if (in_library_)    return "Library";
    if (in_cue_ && cue_album_) {
        const std::string t = foldForDisplay(cue_album_->title);
        return t.empty() ? std::string("CUE") : t;
    }
    if (in_podcasts_) {
        if (in_podcast_feed_) {
            std::string t = config_.podcastFeedTitle(podcast_feed_url_);
            if (!t.empty()) return foldForDisplay(t);
        }
        return "Podcasts";
    }
    std::string leaf = fs::path(current_dir_).filename().string();
    return leaf.empty() ? current_dir_ : leaf;
}

// ── Lyrics pane ───────────────────────────────────────────────────────────────
void UIManager::drawChapters() {
    WINDOW* w = win_playlist_;
    werase(w);
    int rows, cols;
    getmaxyx(w, rows, cols);

    std::string hdr = " Chapters  [Enter:jump  ,/.:prev/next  ;:close] ";
    hdr.resize((size_t)cols, ' ');
    wattron(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
    mvwaddnstr(w, 0, 0, hdr.c_str(), cols);
    wattroff(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);

    if (current_chapters_.empty()) {
        wattron(w, COLOR_PAIR(CP_DIM));
        mvwaddstr(w, rows/2, 2, "No chapters in this track.");
        wattroff(w, COLOR_PAIR(CP_DIM));
    } else {
        int playing = currentChapterIndex();
        chapter_cursor_ = std::clamp(chapter_cursor_, 0, (int)current_chapters_.size()-1);
        int visible = rows - 2;
        int scroll  = std::max(0, chapter_cursor_ - visible/2);
        scroll      = std::min(scroll, std::max(0, (int)current_chapters_.size() - visible));

        for (int i = 0; i < visible; ++i) {
            int ci = scroll + i;
            if (ci >= (int)current_chapters_.size()) break;
            bool cursor = (ci == chapter_cursor_);
            bool nowpl  = (ci == playing);
            if (cursor) wattron(w, COLOR_PAIR(CP_SELECTED)|A_BOLD);
            else        wattron(w, COLOR_PAIR(CP_DIM)|A_BOLD);

            double s = current_chapters_[(size_t)ci].start_sec;
            int hh = (int)(s/3600), mm = ((int)s%3600)/60, ss = (int)s%60;
            char ts[16];
            std::snprintf(ts, sizeof(ts), "%02d:%02d:%02d", hh, mm, ss);
            std::string mark  = nowpl ? ">" : " ";
            std::string title = scrollToWidth(current_chapters_[(size_t)ci].title, cols - 14, text_scroll_offset_);
            std::string line  = " " + mark + " " + ts + "  " + title;
            // Column-aware pad + wide-API draw (ts/mark are ASCII; title may be UTF-8).
            std::wstring wline = utf8_to_wide(padToWidth(line, cols));
            mvwaddnwstr(w, i+1, 0, wline.c_str(), (int)wline.size());

            if (cursor) wattroff(w, COLOR_PAIR(CP_SELECTED)|A_BOLD);
            else        wattroff(w, COLOR_PAIR(CP_DIM)|A_BOLD);
        }
    }

    if (config_.awesome_mode) {
        panelFrame(w, hdr, focus_ == Pane::Playlist, L'\uf0ca');
    } else {
        wattron(w, COLOR_PAIR(CP_BORDER));
        box(w, 0, 0);
        wattroff(w, COLOR_PAIR(CP_BORDER));
        wattron(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
        mvwaddnstr(w, 0, 0, hdr.c_str(), cols);
        wattroff(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
    }
}

void UIManager::drawLyrics() {
    WINDOW* w = win_playlist_;
    werase(w);
    int rows, cols;
    getmaxyx(w, rows, cols);

    // Auto-load LRC when track changes
    const auto& track = audio_.currentTrack();
    if (track.path != lrc_loaded_path_) {
        lrc_loaded_path_ = track.path;
        lrc_.clear();
        if (!track.path.empty()) {
            std::string lrc_path = LrcData::findLrc(track.path);
            if (!lrc_path.empty()) lrc_.loadFile(lrc_path);
        }
    }

    // Header. The title is raw TrackInfo, so it folds here and is cut in COLUMNS,
    // then drawn through the wide path: a byte-wise resize() would split a
    // multi-byte title mid-sequence, and the narrow API does not decode UTF-8 on
    // the ncursesw build at all.
    std::string hdr = " Lyrics  [L:close] ";
    if (lrc_.loaded)
        hdr = " Lyrics: " + foldForDisplay(track.title.empty() ? std::string("unknown")
                                                              : track.title)
            + "  [L:close] ";
    std::wstring whdr = utf8_to_wide(padToWidth(hdr, cols));
    wattron(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
    mvwaddnwstr(w, 0, 0, whdr.c_str(), (int)whdr.size());
    wattroff(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);

    int visible = rows - 2;  // -1 header -1 border

    if (!lrc_.loaded || lrc_.lines.empty()) {
        wattron(w, COLOR_PAIR(CP_DIM));
        std::string msg = track.path.empty() ? "  No track playing"
                        : "  No .lrc file found for this track";
        mvwaddstr(w, rows/2, 0, msg.c_str());
        wattroff(w, COLOR_PAIR(CP_DIM));
    } else {
        double pos   = audio_.positionSec();
        int cur_line = lrc_.currentLine(pos);
        int n_lines  = (int)lrc_.lines.size();

        // Build display lines: word-wrap each LRC line to cols-2 chars
        // Each display entry knows which LRC index it came from
        struct DisplayLine { int lrc_idx; std::string text; };
        std::vector<DisplayLine> display_lines;
        const int wrap_w = cols - 2;

        for (int li = 0; li < n_lines; ++li) {
            const std::string& txt = lrc_.lines[(size_t)li].text;
            if (txt.empty()) {
                display_lines.push_back({li, ""});
                continue;
            }
            if ((int)txt.size() <= wrap_w) {
                display_lines.push_back({li, txt});
            } else {
                // Word-wrap
                int pos2 = 0;
                while (pos2 < (int)txt.size()) {
                    // Find break point
                    int end = std::min(pos2 + wrap_w, (int)txt.size());
                    if (end < (int)txt.size()) {
                        // Try to break at last space
                        int sp = (int)txt.rfind(' ', (size_t)end);
                        if (sp > pos2) end = sp;
                    }
                    std::string chunk = txt.substr((size_t)pos2, (size_t)(end - pos2));
                    // Trim leading space on continuation lines
                    if (pos2 > 0 && !chunk.empty() && chunk[0] == ' ')
                        chunk = chunk.substr(1);
                    display_lines.push_back({li, chunk});
                    pos2 = end;
                    if (pos2 < (int)txt.size() && txt[pos2] == ' ') ++pos2;
                }
            }
        }

        // Find display line index for current LRC line
        int cur_display = 0;
        for (int i = 0; i < (int)display_lines.size(); ++i) {
            if (display_lines[(size_t)i].lrc_idx == cur_line) {
                cur_display = i; break;
            }
        }

        int total_display = (int)display_lines.size();
        int half    = visible / 2;
        int scroll  = std::clamp(cur_display - half, 0, std::max(0, total_display - visible));

        for (int r = 0; r < visible; ++r) {
            int di = scroll + r;
            if (di >= total_display) break;
            int screen_row  = r + 1;
            int this_lrc    = display_lines[(size_t)di].lrc_idx;
            bool is_current = (this_lrc == cur_line);
            bool is_near    = (std::abs(this_lrc - cur_line) <= 1);

            if      (is_current) wattron(w, COLOR_PAIR(CP_TITLE) | A_BOLD);
            else if (is_near)    wattron(w, COLOR_PAIR(CP_DIM)   | A_BOLD);
            else                 wattron(w, COLOR_PAIR(CP_DIM));

            const std::string& text = display_lines[(size_t)di].text;
            int tw  = (int)text.size();
            int pad = std::max(0, (cols - tw) / 2);
            std::string line(cols, ' ');
            if (pad < cols && tw > 0) {
                int copy_len = std::min(tw, cols - pad);
                line.replace((size_t)pad, (size_t)copy_len,
                              text.substr(0, (size_t)copy_len));
            }
            mvwaddnstr(w, screen_row, 0, line.c_str(), cols);

            if      (is_current) wattroff(w, COLOR_PAIR(CP_TITLE) | A_BOLD);
            else if (is_near)    wattroff(w, COLOR_PAIR(CP_DIM)   | A_BOLD);
            else                 wattroff(w, COLOR_PAIR(CP_DIM));
        }
    }

    if (config_.awesome_mode) {
        panelFrame(w, hdr, focus_ == Pane::Playlist, L'\uf001');
    } else {
        wattron(w, COLOR_PAIR(CP_BORDER));
        box(w, 0, 0);
        wattroff(w, COLOR_PAIR(CP_BORDER));
        wattron(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
        mvwaddnstr(w, 0, 0, hdr.c_str(), cols);
        wattroff(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
    }
}

// ── About pane ────────────────────────────────────────────────────────────────
UIManager::TagEditability UIManager::tagEditability(const std::string& path) const {
    if (path.empty())            return TagEditability::Empty;
    if (isCDTrackPath(path))     return TagEditability::NotAFile;   // CD track
    if (isStreamPath(path))      return TagEditability::NotAFile;   // radio URL
    // A cue track is a region of an album file. Its title is a line of the cue
    // sheet; the tags of that file describe the whole album. Writing a track's
    // fields into them would retitle the album image, so there is nothing to edit.
    if (cue::isCuePath(path))    return TagEditability::NotAFile;
    // Locked iff this exact file is the one actively playing.
    if (!audio_.streamMode() && !audio_.cdMode() &&
        path == audio_.currentTrack().path &&
        audio_.state() != PlaybackState::Stopped)
        return TagEditability::PlayingLocked;
    return TagEditability::Editable;
}

// Write the edited tags to disk. Returns true ONLY if the file was actually written:
// TagLib::FileRef::save() returns bool and on Windows a locked (playing) file fails
// with false, no throw. On failure we touch NOTHING in the UI - the pane and playlist
// must reflect the unchanged disk, not the attempted edit.
bool UIManager::saveTagEdits() {
    if (tag_edit_path_.empty()) return false;
    if (!tagwrite::save(tag_edit_path_, tag_edit_values_))
        return false;                           // disk unchanged: do NOT lie to the UI

    info_cached_path_.clear();  // invalidate so drawTrackInfo re-reads on next open

    // Update playlist display title so it reflects immediately (only on a real write).
    //
    // FOLDED, not byte-exact (slice 14). Slice 13 measured that the same file reaches
    // the playlist under different spellings depending on how it was added, so an
    // exact compare misses a row that IS this file and leaves it showing the old
    // title. Fourth use of the one path-identity helper rather than a fifth rule.
    const std::string edited_key = libidx::detail::foldPathKey(tag_edit_path_);
    // Rebuild display title as "Artist - Title", in every playlist that has the file
    std::string dt;
    if (!tag_edit_values_[1].empty())
        dt = foldForDisplay(tag_edit_values_[1]) + " - ";
    dt += foldForDisplay(tag_edit_values_[0]);
    lists_.each([&](PlaylistManager& l) {
        for (std::size_t i = 0; i < l.size(); ++i)
            if (libidx::detail::foldPathKey(l.at(i).path) == edited_key) { l.setDisplayTitle(i, dt); break; }
    });

    // ── The library index holds a COPY of these tags (slice 14) ──────────────
    //
    // Without this the library would keep browsing and searching the OLD values until
    // a rescan - silently wrong, which is the one outcome not acceptable here.
    //
    // mtime and size are DELIBERATELY NOT REFRESHED. The write changed them on disk,
    // so this record now looks stale to the scanner, and the next rescan re-reads this
    // one file and confirms what was just written. Leaving the revalidation key stale
    // is what makes this a fast path rather than a second source of truth.
    //
    // The index file is not rewritten: the in-memory index is what the pane reads, and
    // a rescan persists it. Rewriting a whole index after one tag edit is out of
    // proportion to the edit.
    bool touched_index = false;
    for (libidx::LibraryTrack& t : library_index_.tracks) {
        if (libidx::detail::foldPathKey(t.path) != edited_key) continue;
        t.title  = tag_edit_values_[0];
        t.artist = tag_edit_values_[1];
        t.album  = tag_edit_values_[2];
        t.genre  = tag_edit_values_[3];
        if (!tag_edit_values_[4].empty()) {
            try { t.year = (int32_t)std::stoi(tag_edit_values_[4]); } catch (...) {}
        }
        touched_index = true;
        break;
    }
    if (touched_index) {
        // artist and album_artist feed groupingArtist, so an edit can change whether
        // an album is a compilation. 0.55 ms on the real index (slice 8) - not a cost
        // worth avoiding to leave the browse tree wrong.
        libidx::rebuildCompilations(library_index_);
        if (in_library_) populateLevel();   // the open level re-queries from the strings
                                            // it holds, so the new tags show at once
    }
    return true;
}

void UIManager::drawQueue() {
    WINDOW* w = win_playlist_;
    werase(w);
    int rows, cols;
    getmaxyx(w, rows, cols);
    (void)rows;

    const bool aw = config_.awesome_mode;
    const int  cx = aw ? 1 : 0;
    const int  cw = aw ? cols - 2 : cols;
    int qsize = playlist_.queueSize();
    std::string hdr = " Queue [" + std::to_string(qsize) + "]  d:remove  Q:close  Ctrl+Q:quit ";
    if (!aw) {
        std::string bar = hdr; bar.resize((size_t)cols, ' ');
        wattron(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
        mvwaddnstr(w, 0, 0, bar.c_str(), cols);
        wattroff(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
    }

    if (qsize == 0) {
        wattron(w, COLOR_PAIR(CP_DIM) | A_BOLD);
        mvwaddnstr(w, 2, cx + 1, "Queue is empty.", cw - 1);
        mvwaddnstr(w, 3, cx + 1, "Press q on a track to add it.", cw - 1);
        wattroff(w, COLOR_PAIR(CP_DIM) | A_BOLD);
        if (aw) panelFrame(w, hdr, focus_ == Pane::Playlist, L'\uf03a');
        return;
    }

    // Clamp cursor
    if (q_cursor_ >= qsize) q_cursor_ = qsize - 1;
    if (q_cursor_ < 0)      q_cursor_ = 0;

    int visible = paneVisibleRows(w);
    int scroll  = 0;
    if (q_cursor_ >= scroll + visible) scroll = q_cursor_ - visible + 1;

    for (int i = 0; i < visible; ++i) {
        int qi = scroll + i;
        if (qi >= qsize) break;

        const auto& e = playlist_.queueAt(qi);
        bool is_cursor = (qi == q_cursor_);

        if (is_cursor) wattron(w, COLOR_PAIR(CP_SELECTED) | A_BOLD);
        else           wattron(w, COLOR_PAIR(CP_DIM) | A_BOLD);

        std::string time_str = e.duration_sec > 0 ? formatTime(e.duration_sec) : "--:--";
        const int time_w = (int)time_str.size();          // ASCII → bytes == columns
        int title_width = cw - time_w - 4;
        // Left part (" " + title) padded in COLUMNS, then time + trailing space.
        // padToWidth guards width<=0, so a very narrow pane no longer overflows the
        // old byte resize (which cast a negative length to a huge size_t).
        std::string left = " " + scrollToWidth(e.display_title, title_width, text_scroll_offset_);
        left = padToWidth(left, cw - time_w - 1);
        std::wstring wline = utf8_to_wide(padToWidth(left + time_str + " ", cw));
        mvwaddnwstr(w, i + 1, cx, wline.c_str(), (int)wline.size());

        if (is_cursor) wattroff(w, COLOR_PAIR(CP_SELECTED) | A_BOLD);
        else           wattroff(w, COLOR_PAIR(CP_DIM) | A_BOLD);
    }
    if (aw) panelFrame(w, hdr, focus_ == Pane::Playlist, L'\uf03a');
}

void UIManager::drawAbout() {
    WINDOW* w = win_playlist_;
    werase(w);
    int rows, cols;
    getmaxyx(w, rows, cols);

    // Header
    std::string hdr = " About RE-MOCT  [A:close] ";
    hdr.resize((size_t)cols, ' ');
    wattron(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
    mvwaddnstr(w, 0, 0, hdr.c_str(), cols);
    wattroff(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);

    // ASCII logo
    static const char* logo[] = {
        " ######  #######         ##   ##  #######  #######  ########",
        " ##  ##  ##              ### ###  ##   ##  ##          ##   ",
        " ######  #####   ####    ## # ##  ##   ##  ##          ##   ",
        " ## ##   ##              ##   ##  ##   ##  ##          ##   ",
        " ##  ##  #######         ##   ##  #######  #######     ##   ",
    };
    const int logo_w = 62;
    const int logo_rows = 5;
    int logo_x = std::max(1, (cols - logo_w) / 2);

    // Render the logo as solid shade-block letters with a soft drop-shadow for
    // depth. '#' in the art becomes █ (or ▒ for the offset shadow); spaces blank.
    auto blockRow = [](const char* s, wchar_t fill) {
        std::wstring o;
        for (const char* p = s; *p; ++p) o += (*p == '#') ? fill : L' ';
        return o;
    };
    // Shadow pass first (offset +1,+1, dim) so the solid letters overlay it.
    wattron(w, COLOR_PAIR(CP_DIM));
    for (int i = 0; i < logo_rows && i + 3 < rows; ++i) {
        std::wstring sh = blockRow(logo[i], L'\u2592');   // ▒ soft shadow
        mvwaddnwstr(w, i + 3, logo_x + 1, sh.c_str(), (int)sh.size());
    }
    wattroff(w, COLOR_PAIR(CP_DIM));
    // Solid block letters on top.
    wattron(w, COLOR_PAIR(CP_TITLE) | A_BOLD);
    for (int i = 0; i < logo_rows && i + 2 < rows; ++i) {
        std::wstring ln = blockRow(logo[i], L'\u2588');   // █ solid
        mvwaddnwstr(w, i + 2, logo_x, ln.c_str(), (int)ln.size());
    }
    wattroff(w, COLOR_PAIR(CP_TITLE) | A_BOLD);

    // Info lines
    struct Line { const char* text; bool bold; };
    static const Line info[] = {
        { "Music On Console Terminal",      true  },
        { "",                               false },
        // The curses library named here is the one actually LINKED. It said
        // "ncurses" on both platforms, which was false for every shipped Windows
        // build: that is PDCursesMod wingui, vendored, and REMOCT_PDCURSES is the
        // same switch CMake gates the link on. Naming it is also the whole of the
        // PDCursesMod credit - RE-MOCT vendors it, patches it (refresh.c, the
        // fullwidth-glyph abort) and has one fix upstream as #386, which earns a
        // mention; a separate credit line would cost a row to say something this
        // line can say by being correct. The other dozen dependencies stay
        // unnamed, as they already were.
#if defined(_WIN32) && defined(REMOCT_PDCURSES)
        { "Version " REMOCT_VERSION_TAG "  |  C++20  |  PDCursesMod  |  miniaudio  |  TagLib", false },
#else
        { "Version " REMOCT_VERSION_TAG "  |  C++20  |  ncurses  |  miniaudio  |  TagLib", false },
#endif
        { "",                               false },
        { "A terminal music player inspired by MOC (Music On Console).", false },
        { "Plays MP3, FLAC, OGG, WAV and more.  Gapless playback,",     false },
        { "crossfade, visualizer, lyrics, BPM detection and bookmarks.", false },
        { "goto path navigation with tab complete", false },
        { "",                               false },
        // ABOVE "Press ?" ON PURPOSE. The loop below stops at the pane's last row,
        // so whatever sits lowest is what a short terminal drops first - and the
        // repo link is the thing this screen was missing, while the keybinding
        // hint is discoverable by pressing the key it names.
        //
        // No "https://" on either: it costs 8 columns for no information, the
        // pane is only HALF the screen wide, and it would make these two
        // inconsistent since re-moct.app has no scheme. Both are here to be read
        // and typed, and both work typed as they stand.
        { "github.com/RadMageIRL/re-moct",  false },
        { "re-moct.app  |  MIT licensed",   false },
        { "",                               false },
        { "Press ? for keybindings",        false },
    };

    int row = logo_rows + 3;
    for (const auto& line : info) {
        if (row >= rows - 1) break;
        // Centre by DISPLAY COLUMNS, not bytes. Every line here is ASCII today so
        // the two agree, but this pane shares its width machinery with the rest of
        // the UI and byte length is the trap that produced the 1.6.1 fold work.
        int tx = std::max(1, (cols - dispWidth(line.text)) / 2);
        // BOUNDED. mvwaddstr wraps at the right margin rather than stopping, so a
        // line wider than the pane spilled onto the row below and pushed the
        // layout apart. That is reachable today and not new: the pane is HALF the
        // screen, so the version line needs a ~134-column terminal to fit and the
        // logo ~128. Bounding turns a wrap into a clean cut at the border.
        const int room = cols - tx - 1;
        if (room <= 0) { ++row; continue; }
        if (line.bold) {
            wattron(w, COLOR_PAIR(CP_TITLE) | A_BOLD);
            mvwaddnstr(w, row, tx, line.text, room);
            wattroff(w, COLOR_PAIR(CP_TITLE) | A_BOLD);
        } else if (line.text[0]) {
            wattron(w, COLOR_PAIR(CP_DIM) | A_BOLD);
            mvwaddnstr(w, row, tx, line.text, room);
            wattroff(w, COLOR_PAIR(CP_DIM) | A_BOLD);
        }
        ++row;
    }

    if (config_.awesome_mode) {
        panelFrame(w, hdr, focus_ == Pane::Playlist, L'\uf05a');
    } else {
        wattron(w, COLOR_PAIR(CP_BORDER));
        box(w, 0, 0);
        wattroff(w, COLOR_PAIR(CP_BORDER));
        wattron(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
        mvwaddnstr(w, 0, 0, hdr.c_str(), cols);
        wattroff(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
    }
}
// ── EQ pane ───────────────────────────────────────────────────────────────────
void UIManager::drawEq() {
    WINDOW* w = win_playlist_;
    werase(w);
    int rows, cols;
    getmaxyx(w, rows, cols);

    bool enabled = audio_.eqEnabled();
    std::string hdr = std::string(" EQ") +
                      (enabled ? " [ON]" : " [OFF]");
    if (!eq_preset_name_.empty()) hdr += " [" + eq_preset_name_ + "]";
    hdr += "  [h/l:band  k/j:gain  f:toggle  0:flat  1:Rock  2:Bass  3:Vocal  4:Ref  5:Night  e:close] ";
    hdr.resize((size_t)cols, ' ');
    wattron(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
    mvwaddnstr(w, 0, 0, hdr.c_str(), cols);
    wattroff(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);

    static const char* band_labels[] = {
        "31", "62", "125", "250", "500", "1k", "2k", "4k", "8k", "16k"
    };

    // Layout: 10 bands, each band gets equal width
    int bar_area_rows = rows - 4;  // header + top label + bottom label + border
    if (bar_area_rows < 4) return;

    int scale_w  = 5;  // space for "+12 |" on left edge
    int band_w   = std::max(3, (cols - 2 - scale_w) / AudioManager::EQ_BANDS);
    float max_db = 12.0f;
    int   half   = bar_area_rows / 2;

    // Draw dB scale labels and centre line
    wattron(w, COLOR_PAIR(CP_DIM));
    mvwaddstr(w, 1,          1, "+12");
    mvwaddstr(w, 1+half,     1, "  0");
    mvwaddstr(w, 1+half*2,   1, "-12");
    // Vertical scale bar
    for (int r = 1; r <= half*2; ++r)
        mvwaddch(w, r + 1, scale_w - 1, '|');
    // Centre line
    for (int x = scale_w; x < cols-1; ++x)
        mvwaddch(w, 1 + half, x, '-');
    wattroff(w, COLOR_PAIR(CP_DIM));

    for (int b = 0; b < AudioManager::EQ_BANDS; ++b) {
        float db  = audio_.getEqGain(b);
        int   col = scale_w + b * band_w;
        bool  sel = (b == eq_cursor_);

        // Draw bar
        int bar_h = (int)std::round(std::abs(db) / max_db * half);
        bar_h = std::clamp(bar_h, 0, half);
        bool positive = (db >= 0.0f);

        for (int r = 0; r < half; ++r) {
            int screen_row_up   = half - r;        // r=0 → row just above centre
            int screen_row_down = half + r + 2;    // r=0 → row just below centre (+1 hdr, +1 centre)

            if (positive && r < bar_h && screen_row_up > 1) {
                // Use solid block: sel=cyan-on-cyan, boost=green-on-green, disabled=white-on-white
                short pair = sel ? CP_VIZ_HIGH
                           : (enabled ? CP_VIZ_LOW : CP_VIZ_PEAK);
                wattron(w, COLOR_PAIR(pair));
                for (int x = 0; x < band_w-1 && col+x < cols-1; ++x)
                    mvwaddch(w, screen_row_up, col+x, ' ');
                wattroff(w, COLOR_PAIR(pair));
            } else if (!positive && r < bar_h && screen_row_down < rows-3) {
                // cut = yellow-on-yellow, sel = cyan-on-cyan
                short pair = sel ? CP_VIZ_HIGH
                           : (enabled ? CP_VIZ_MID : CP_VIZ_PEAK);
                wattron(w, COLOR_PAIR(pair));
                for (int x = 0; x < band_w-1 && col+x < cols-1; ++x)
                    mvwaddch(w, screen_row_down, col+x, ' ');
                wattroff(w, COLOR_PAIR(pair));
            }
        }

        // Gain value - show "0" for flat, "+N" or "-N" otherwise
        char dbstr[8];
        if (std::abs(db) < 0.5f)
            std::snprintf(dbstr, sizeof(dbstr), "0");
        else
            std::snprintf(dbstr, sizeof(dbstr), "%+.0f", db);

        wattron(w, sel ? (COLOR_PAIR(CP_TITLE)|A_BOLD) : COLOR_PAIR(CP_DIM));
        mvwaddstr(w, rows-3, col, dbstr);
        mvwaddstr(w, rows-2, col, band_labels[b]);
        wattroff(w, sel ? (COLOR_PAIR(CP_TITLE)|A_BOLD) : COLOR_PAIR(CP_DIM));

        if (sel) {
            wattron(w, COLOR_PAIR(CP_TITLE) | A_BOLD);
            mvwaddch(w, rows-4, col + (band_w-1)/2, '^');
            wattroff(w, COLOR_PAIR(CP_TITLE) | A_BOLD);
        }
    }

    if (config_.awesome_mode) {
        panelFrame(w, hdr, focus_ == Pane::Playlist, L'\uf1de');
    } else {
        wattron(w, COLOR_PAIR(CP_BORDER));
        box(w, 0, 0);
        wattroff(w, COLOR_PAIR(CP_BORDER));
        wattron(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
        mvwaddnstr(w, 0, 0, hdr.c_str(), cols);
        wattroff(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
    }
}

// ── Device picker pane ────────────────────────────────────────────────────────
void UIManager::drawDevices() {
    WINDOW* w = win_playlist_;
    werase(w);
    int rows, cols;
    getmaxyx(w, rows, cols);

    std::string hdr = " Output Device  [Enter:select  d:default  X:close] ";
    hdr.resize((size_t)cols, ' ');
    wattron(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
    mvwaddnstr(w, 0, 0, hdr.c_str(), cols);
    wattroff(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);

    if (device_list_.empty()) {
        wattron(w, COLOR_PAIR(CP_DIM));
        mvwaddstr(w, rows/2, 2, "No audio devices found.");
        wattroff(w, COLOR_PAIR(CP_DIM));
    } else {
        int visible = rows - 3;
        int scroll  = std::max(0, device_cursor_ - visible/2);
        scroll      = std::min(scroll, std::max(0, (int)device_list_.size() - visible));
        int sel     = audio_.selectedDeviceIndex();

        for (int i = 0; i < visible; ++i) {
            int di = scroll + i;
            if (di >= (int)device_list_.size()) break;
            bool is_cursor  = (di == device_cursor_);
            bool is_current = (di == sel);

            if      (is_cursor)  wattron(w, COLOR_PAIR(CP_SELECTED) | A_BOLD);
            else if (is_current) wattron(w, COLOR_PAIR(CP_STATUS_OK) | A_BOLD);
            else                 wattron(w, COLOR_PAIR(CP_DIM) | A_BOLD);

            const bool ico = config_.nerd_icons;
            std::string mark = (is_current && !ico) ? "> " : "  ";
            std::string body = " " + mark + scrollToWidth(device_list_[(size_t)di].name, cols - 4, text_scroll_offset_);
            std::wstring wline = utf8_to_wide(padToWidth(body, cols));
            mvwaddnwstr(w, i + 1, 0, wline.c_str(), (int)wline.size());
            if (ico && is_current) {   // active-device glyph on the reserved mark cell
                cchar_t cc;
                wchar_t s[2] = { L'\uf028', 0 };  // speaker (volume-up)
                short pair = is_cursor ? CP_SELECTED : CP_STATUS_OK;
                setcchar(&cc, s, A_BOLD, pair, nullptr);
                mvwadd_wch(w, i + 1, 1, &cc);
            }

            if      (is_cursor)  wattroff(w, COLOR_PAIR(CP_SELECTED) | A_BOLD);
            else if (is_current) wattroff(w, COLOR_PAIR(CP_STATUS_OK) | A_BOLD);
            else                 wattroff(w, COLOR_PAIR(CP_DIM) | A_BOLD);
        }

        // Footer hint
        wattron(w, COLOR_PAIR(CP_DIM));
        std::string foot = " Default device: press d to reset ";
        foot.resize((size_t)cols, ' ');
        mvwaddnstr(w, rows-1, 0, foot.c_str(), cols);
        wattroff(w, COLOR_PAIR(CP_DIM));
    }

    if (config_.awesome_mode) {
        panelFrame(w, hdr, focus_ == Pane::Playlist, L'\uf025');
    } else {
        wattron(w, COLOR_PAIR(CP_BORDER));
        box(w, 0, 0);
        wattroff(w, COLOR_PAIR(CP_BORDER));
        wattron(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
        mvwaddnstr(w, 0, 0, hdr.c_str(), cols);
        wattroff(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
    }
}

// Pull the embedded front-cover (or first picture) bytes from a file's tags via
// TagLib's generic complexProperties("PICTURE"). Empty vector = no art / any
// failure. Local + synchronous (fast); no network. (Radio/streams have no file -
// they degrade to metadata-only, matching the isCDTrackPath skip.)
static std::vector<uint8_t> extractEmbeddedArt(const std::string& path_in) {
    // A cue track has the cover of the audio file it lies in.
    const std::string path = cue::sourceOf(path_in);
    if (path.empty()) return {};
    try {
        tagfile::Ref ref(path);
        if (ref.isNull()) return {};
        const auto pics = ref.complexProperties("PICTURE");
        TagLib::ByteVector first, front;
        for (const auto& pic : pics) {
            auto d = pic.find("data");
            if (d == pic.end()) continue;
            TagLib::ByteVector bv = d->second.value<TagLib::ByteVector>();
            if (bv.isEmpty()) continue;
            if (first.isEmpty()) first = bv;
            auto t = pic.find("pictureType");
            if (t != pic.end() && t->second.value<TagLib::String>() == "Front Cover") {
                front = bv; break;
            }
        }
        const TagLib::ByteVector& use = front.isEmpty() ? first : front;
        if (!use.isEmpty())
            return std::vector<uint8_t>(use.data(), use.data() + use.size());
    } catch (...) {}
    return {};
}

// Allocate curses colours + pairs for a rendered cover, filling out_pairs (one
// pair index per cell). Uses a DEDICATED slot/pair range so it never disturbs the
// theme (colours 16..~30, pairs 1..14): art colours start at 64, pairs at 20,
// both capped at index 255 so plain init_color/init_pair (short) work on ncursesw
// (256) and PDCurses alike - no extended-colour API needed. Greedy-quantises to
// the budget (exact match -> reuse; else allocate; else nearest already-allocated).
// Truecolor tier when COLORS>=256 && can_change_color(); else nearest-of-16 (the
// same fidelity ladder the themes use). Returns false only if colour is unusable.
bool UIManager::allocArtColorPairs(const cover::Rendered& art,
                                   std::vector<short>& out_pairs) {
    out_pairs.assign(art.cells.size(), 0);
    if (!has_colors() || art.cells.empty()) return false;

    const bool truecolor = (COLORS >= 256 && can_change_color());
    const short C0 = kArtColourBase;
    const int   c_budget = truecolor ? std::min((int)COLORS, 256) - C0 : 0;   // art colour slots
    const short P0 = kArtPairBase;
    const int   p_budget = std::min(COLOR_PAIRS, 256) - P0;                    // art pair slots
    if (p_budget < 1) return false;
#ifdef REMOCT_PROBE
    // Slice-1 Probe A2 counters (instrumentation only; allocation logic unchanged).
    int probe_colour_fallback = 0;   // times the colour budget was spent (nearest-existing)
    int probe_pair_fallback   = 0;   // times the PAIR budget was spent (nearest-existing)
#endif

    static const int kBasic16[16][3] = {
        {0,0,0},{128,0,0},{0,128,0},{128,128,0},{0,0,128},{128,0,128},{0,128,128},{192,192,192},
        {128,128,128},{255,0,0},{0,255,0},{255,255,0},{0,0,255},{255,0,255},{0,255,255},{255,255,255},
    };
    auto dist = [](int r,int g,int b,int R,int G,int B) -> long {
        long dr=r-R, dg=g-G, db=b-B; return 2*dr*dr + 4*dg*dg + 3*db*db;
    };

    std::vector<std::array<int,3>> pal;   // slot index i -> rgb (truecolor path)
    auto colorFor = [&](int r,int g,int b) -> short {
        if (!truecolor) {                 // nearest-of-16
            long best=-1; short bi=0;
            for (short i=0;i<16;++i){ long d=dist(r,g,b,kBasic16[i][0],kBasic16[i][1],kBasic16[i][2]);
                                      if(best<0||d<best){best=d;bi=i;} }
            return bi;
        }
        for (size_t i=0;i<pal.size();++i)
            if (pal[i][0]==r && pal[i][1]==g && pal[i][2]==b) return (short)(C0+i);
        if ((int)pal.size() < c_budget) {
            const short id = (short)(C0 + pal.size());
            auto sc=[](int c)->short{ return (short)((c*1000+127)/255); };  // 0..255 -> 0..1000
            init_color(id, sc(r), sc(g), sc(b));
            pal.push_back({r,g,b});
            return id;
        }
        long best=-1; short bi=C0;        // budget spent: nearest existing
#ifdef REMOCT_PROBE
        ++probe_colour_fallback;
#endif
        for (size_t i=0;i<pal.size();++i){ long d=dist(r,g,b,pal[i][0],pal[i][1],pal[i][2]);
                                           if(best<0||d<best){best=d;bi=(short)(C0+i);} }
        return bi;
    };

    std::vector<std::pair<short,short>> pairs;   // pair index j -> (fg,bg)
    auto pairFor = [&](short fg, short bg) -> short {
        for (size_t j=0;j<pairs.size();++j)
            if (pairs[j].first==fg && pairs[j].second==bg) return (short)(P0+j);
        if ((int)pairs.size() < p_budget) {
            const short id = (short)(P0 + pairs.size());
            init_pair(id, fg, bg);
            pairs.push_back({fg,bg});
            return id;
        }
        // Budget spent: reuse the existing pair nearest in colour to the wanted fg/bg
        // (the pair analogue of colorFor's nearest-existing fallback). The 22x11 art box
        // is 242 cells vs a 236-pair budget, so a busy cover reaches this on real art -
        // Probe A2 measured it on 6 of 116 covers. P0 is only the seed for the search.
        // fg/bg are slot IDs, not RGB: map back via pal (truecolor, slot = C0+i) or
        // kBasic16 (non-truecolor, slot = 0..15), then score by summed fg+bg distance.
        auto slotRGB = [&](short slot, int& r, int& g, int& b) {
            if (truecolor) {
                const int i = slot - C0;
                if (i >= 0 && i < (int)pal.size()) { r=pal[i][0]; g=pal[i][1]; b=pal[i][2]; return; }
            }
            if (slot >= 0 && slot < 16) { r=kBasic16[slot][0]; g=kBasic16[slot][1]; b=kBasic16[slot][2]; return; }
            r=g=b=0;
        };
        int wfr,wfg,wfb, wbr,wbg,wbb;
        slotRGB(fg,wfr,wfg,wfb); slotRGB(bg,wbr,wbg,wbb);
        long best=-1; short bi=(short)P0;
        for (size_t j=0;j<pairs.size();++j) {
            int pfr,pfg,pfb, pbr,pbg,pbb;
            slotRGB(pairs[j].first,  pfr,pfg,pfb);
            slotRGB(pairs[j].second, pbr,pbg,pbb);
            long d = dist(wfr,wfg,wfb, pfr,pfg,pfb) + dist(wbr,wbg,wbb, pbr,pbg,pbb);
            if (best<0 || d<best) { best=d; bi=(short)(P0+j); }
        }
#ifdef REMOCT_PROBE
        ++probe_pair_fallback;
#endif
        return bi;
    };

    for (size_t i=0;i<art.cells.size();++i) {
        const auto& c = art.cells[i];
        out_pairs[i] = pairFor(colorFor(c.r_top,c.g_top,c.b_top),
                               colorFor(c.r_bot,c.g_bot,c.b_bot));
    }
#ifdef REMOCT_PROBE
    Log::writef("probe",
        "A2 alloc grid=%dx%d cells=%zu truecolor=%d colours=%zu pairs=%zu "
        "c_budget=%d p_budget=%d colour_fallback=%d pair_fallback=%d ret=1",
        art.cols, art.rows, art.cells.size(), (int)truecolor, pal.size(), pairs.size(),
        c_budget, p_budget, probe_colour_fallback, probe_pair_fallback);
#endif
    return true;
}

// Small MRU cache of decoded covers, keyed on "path|box". Look-up never reorders
// (so the returned pointer stays valid until the next put); FIFO eviction at cap.
const cover::Rendered* UIManager::artCacheGet(const std::string& key) {
    for (auto& e : info_art_cache_) if (e.key == key) return &e.art;
    return nullptr;
}
void UIManager::artCachePut(const std::string& key, const cover::Rendered& r) {
    for (auto& e : info_art_cache_) if (e.key == key) { e.art = r; return; }
    info_art_cache_.push_back({ key, r });
    if (info_art_cache_.size() > kInfoArtCacheMax) info_art_cache_.erase(info_art_cache_.begin());
}

// Commit a decoded grid as the shown art: store the grid and mark its key. Colour
// pairs are allocated later, at the blit. r.ok==false is a valid "no art" verdict.
void UIManager::commitInfoArt(const std::string& key, const cover::Rendered& r) {
    info_art_key_ = key;
    info_art_ = r;
    // Colour-pair allocation happens at the blit (drawTrackInfo), when we know
    // which art source owns the shared global pair table. See art_pairs_key_.
}

// Spawn the one-shot decode worker (file read + stb decode, both curses-free).
// Single in-flight (guarded by info_art_active_); the result is picked up by
// refreshInfoArt on the UI thread, which does the colour allocation.
void UIManager::startInfoArtDecode(const std::string& path, const std::string& key,
                                   int box_cols, int box_rows) {
    if (info_art_active_.load()) return;
    info_art_active_.store(true);
    info_art_done_.store(false);
    { std::lock_guard<std::mutex> lk(info_art_mtx_);
      info_art_want_key_ = key; info_art_result_ = cover::Rendered{}; }
    if (info_art_thread_.joinable()) info_art_thread_.join();   // prior worker already done
    std::string p = path; int bc = box_cols, br = box_rows;
    info_art_thread_ = std::thread([this, p, bc, br]() {
        std::vector<uint8_t> bytes = extractEmbeddedArt(p);
        cover::Rendered r;
        if (!bytes.empty()) r = cover::render(bytes, bc, br);   // r.ok stays false if no art
        { std::lock_guard<std::mutex> lk(info_art_mtx_); info_art_result_ = std::move(r); }
        info_art_done_.store(true);
    });
}

// Ensure the shown cover matches (path, box). Same key -> already committed, no
// work. Cached decode -> commit instantly (colour-alloc only). Otherwise decode
// off the UI thread and fill it in when it lands, so the pane never blocks. Never
// throws. First open / track-change briefly shows no art, then the cover fills in.
void UIManager::refreshInfoArt(const std::string& path, int box_cols, int box_rows) {
    const std::string key = path + "|" + std::to_string(box_cols) + "x" + std::to_string(box_rows);

    // Pick up a finished background decode: cache it, and show it if still current.
    if (info_art_done_.exchange(false)) {
        cover::Rendered r; std::string forkey;
        { std::lock_guard<std::mutex> lk(info_art_mtx_);
          r = std::move(info_art_result_); forkey = info_art_want_key_; }
        if (info_art_thread_.joinable()) info_art_thread_.join();
        info_art_active_.store(false);
        artCachePut(forkey, r);
        if (forkey == key) { commitInfoArt(forkey, r); requestRedraw(); }
    }

    if (key == info_art_key_) return;                 // already committed & drawn

    if (const cover::Rendered* c = artCacheGet(key)) { commitInfoArt(key, *c); return; }

    // Not decoded yet: clear the stale cover (don't show the wrong one) and kick
    // off the decode. Leave info_art_key_ on the old key so we keep retrying the
    // spawn until this key's decode lands and commits it.
    if (!info_art_.cells.empty()) {
        info_art_ = cover::Rendered{};
    }
    if (path.empty() || isCDTrackPath(path) || box_cols < 4 || box_rows < 2) {
        artCachePut(key, cover::Rendered{});          // cache the "no art" verdict
        commitInfoArt(key, cover::Rendered{});
        return;
    }
    startInfoArtDecode(path, key, box_cols, box_rows);
}

// Lazy-load the bundled RE-MOCT logo (the radio-art floor). Tried once; if the
// asset isn't found the floor is simply blank (metadata reflows full width, same
// as a local file with no embedded cover). Copied beside the exe at build time
// (remoct_logo.jpg); a couple of source-tree relatives cover in-place dev runs.
const std::vector<uint8_t>& UIManager::logoBytes() {
    if (logo_load_tried_) return logo_bytes_;
    logo_load_tried_ = true;
    const fs::path exe = fs::path(port::exeDir());
    for (const fs::path& p : { exe / "remoct_logo.jpg",
                               exe / "icon" / "remoct_logo.jpg",
                               exe / ".." / "icon" / "remoct_logo.jpg",
                               exe / ".." / ".." / "icon" / "remoct_logo.jpg" }) {
        std::error_code ec;
        if (!fs::exists(p, ec)) continue;
        std::ifstream f(p, std::ios::binary | std::ios::ate);
        if (!f) continue;
        std::streamoff n = f.tellg();
        if (n <= 0) continue;
        logo_bytes_.resize((size_t)n);
        f.seekg(0);
        if (f.read((char*)logo_bytes_.data(), n)) break;
        logo_bytes_.clear();   // short read -> treat as absent
    }
    return logo_bytes_;
}

// Spawn the one-shot radio-art fetch worker: resolve the cover URL (station-
// supplied iHeart cover if given, else a song-entity urlBySong lookup) and GET
// the bytes, all off the UI thread. Single in-flight (guarded by radio_art_active_).
void UIManager::startRadioArtFetch(const std::string& artist, const std::string& title,
                                   const std::string& station_art) {
    if (radio_art_active_.load()) return;
    radio_art_active_.store(true);
    radio_art_done_.store(false);
    radio_fetch_station_ = !station_art.empty();
    { std::lock_guard<std::mutex> lk(radio_art_mtx_);
      radio_art_want_key_ = artist + "\t" + title; radio_art_result_.clear(); }
    if (radio_art_thread_.joinable()) radio_art_thread_.join();   // prior worker already done
    std::string a = artist, t = title, sa = station_art;
    radio_art_thread_ = std::thread([this, a, t, sa]() {
        std::string url = sa.empty() ? CoverArt::urlBySong(a, t) : sa;
        std::vector<uint8_t> bytes = CoverArt::bytesByUrl(url);   // {} when url empty or not an image
        { std::lock_guard<std::mutex> lk(radio_art_mtx_); radio_art_result_ = std::move(bytes); }
        radio_art_done_.store(true);
    });
}

// Resolve + decode the cover for the currently-committed radio song into the
// Info-pane art box. Mirrors the Discord committed-song decision but runs
// independently (so the pane's art works with Discord presence off). UI thread.
// rec-cover-art: the committed-song identity parse, one home for the pane and
// the recording wiring (the RAW pane parse - deliberately NOT deinverted, so
// the fetch key matches what the pane always used).
std::string UIManager::radioSongIdentity(const std::string& np,
                                         std::string& artist, std::string& title) {
    std::string song_key;
    auto dash = np.find(" - ");
    if (dash != std::string::npos) {
        artist = np.substr(0, dash);
        title  = np.substr(dash + 3);
        auto trim = [](std::string& x){
            while (!x.empty() && (x.front()==' '||x.front()=='\t')) x.erase(x.begin());
            while (!x.empty() && (x.back()==' '||x.back()=='\t')) x.pop_back();
        };
        trim(artist); trim(title);
        if (!artist.empty() && !title.empty()) song_key = artist + "\t" + title;
    }
    return song_key;
}

// rec-cover-art: the pickup half of the radio-art machinery, extracted
// VERBATIM from refreshRadioArt so the recording wiring can consume fetch
// results with the Info pane closed. Pick up a finished fetch for the
// still-current song. A confirmed miss on a urlBySong lookup is remembered in
// the shared negative cache so the same song returning in rotation keeps the
// logo without re-querying (station-art misses are NOT neg-cached: a
// late-landing station cover should still get a chance).
void UIManager::radioArtPickup(const std::string& song_key) {
    if (radio_art_done_.exchange(false)) {
        std::vector<uint8_t> bytes; std::string forkey; bool was_station = radio_fetch_station_;
        { std::lock_guard<std::mutex> lk(radio_art_mtx_);
          bytes = std::move(radio_art_result_); forkey = radio_art_want_key_; }
        if (radio_art_thread_.joinable()) radio_art_thread_.join();
        radio_art_active_.store(false);
        if (forkey == song_key) {
            radio_bytes_ = std::move(bytes);
            radio_bytes_key_ = song_key;
            radio_bytes_resolved_ = true;
            radio_render_key_.clear();                       // force a re-decode
            if (radio_bytes_.empty() && !was_station)
                discord_art_neg_.add(song_key, port::tickMs());
            requestRedraw();                                 // cover landed -> repaint
        }
        // else: the song moved on mid-fetch; the (re)trigger handles the new one.
    }
}

// rec-cover-art: the trigger half, extracted VERBATIM from refreshRadioArt.
// (Re)start resolution on a committed song-change, or when the station
// supplies a new non-empty cover URL for the same song (iHeart digital art
// can land a tick after the title commits). While a fetch is in flight we
// hold off so the in-flight result isn't discarded; once it clears we
// re-evaluate and catch up.
void UIManager::radioArtKick(const std::string& artist, const std::string& title,
                             const std::string& song_key) {
    if (song_key.empty()) return;
    const std::string station_art = audio_.streamArtUrl();
    const bool song_changed    = (song_key != radio_bytes_key_);
    const bool station_changed = (!station_art.empty() && station_art != radio_last_station_art_);
    if ((song_changed || station_changed) && !radio_art_active_.load()) {
        radio_last_station_art_ = station_art;
        radio_bytes_key_        = song_key;
        radio_bytes_resolved_   = false;                 // show the logo floor while we fetch
        radio_render_key_.clear();
        if (!station_art.empty())
            startRadioArtFetch(artist, title, station_art);
        else if (!discord_art_neg_.hit(song_key, port::tickMs()))
            startRadioArtFetch(artist, title, "");       // song-entity lookup
        else { radio_bytes_.clear(); radio_bytes_resolved_ = true; }   // fresh miss -> floor
    }
}

// radio-art-refresh-fix: the empty-key floor reset, hoisted from
// refreshRadioArt's inline else-branch so BOTH drivers (the pane and the
// recording tick) share it. The confirmed stale-until-bounce bug existed
// precisely because the tick driver was extracted with a SUBSET of the
// original's branches: a fetch completing during a metadata dip was
// discarded while radio_bytes_key_ still named the song, so the catch-up
// re-kick (song_changed) never fired when the song returned. With all four
// operations (identity/pickup/kick/floor) shared, the drivers cannot
// diverge again.
void UIManager::radioArtFloor(const std::string& song_key) {
    if (song_key != radio_bytes_key_) {
        // No parseable now-playing (ad break / LIVE / pre-title): float on the logo.
        radio_bytes_key_ = song_key;   // ""
        radio_bytes_.clear();
        radio_bytes_resolved_ = true;
        radio_render_key_.clear();
    }
}

void UIManager::refreshRadioArt(int box_cols, int box_rows) {
    // Committed-song identity - same parse as updateScrobbler's radio branch.
    std::string artist, title;
    std::string song_key = radioSongIdentity(audio_.streamNowPlaying(), artist, title);

    radioArtPickup(song_key);
    if (!song_key.empty())
        radioArtKick(artist, title, song_key);
    else
        radioArtFloor(song_key);   // same code, new home - behavior identical

    // Decode step: real cover if we have one, else the logo floor. Cached on
    // (source | box), so no per-frame re-decode and the logo doesn't thrash.
    const bool use_logo = !(radio_bytes_resolved_ && !radio_bytes_.empty());
    const std::vector<uint8_t>& src = use_logo ? logoBytes() : radio_bytes_;
    std::string rkey = (use_logo ? std::string("\x01logo") : song_key)
                     + "|" + std::to_string(box_cols) + "x" + std::to_string(box_rows);
    if (rkey == radio_render_key_) return;
    radio_render_key_ = rkey;
    radio_art_ = cover::Rendered{};
    if (src.empty() || box_cols < 4 || box_rows < 2) return;
    cover::Rendered r = cover::render(src, box_cols, box_rows);
    if (!r.ok) return;   // failed render -> radio_art_ stays {} (no art); colours alloc at the blit
    radio_art_ = std::move(r);
}

static std::string pathSafeAscii(const std::string& s);   // defined with the podcast cache helpers

void UIManager::drawTrackInfo() {
    WINDOW* w = win_playlist_;
    werase(w);
    int rows, cols;
    getmaxyx(w, rows, cols);

    // WHAT the pane is looking at is infoPaneSubject()'s decision, not this
    // function's - the 'e' handler reads the same answer, so the pane and the tag
    // editor cannot disagree about which file they mean. That mattered: before
    // slice 10 each computed it separately and neither consulted the browser.
    const InfoSubject subj = infoPaneSubject();

    // Header. It advertises 'e' only when 'e' will actually do something - editing is
    // playlist-only until LIB-S14, and a header offering an action that then refuses
    // is how a user learns to distrust the header.
    std::string hdr = tag_edit_mode_
        ? " Track Info  [Enter:save  Esc:cancel  Up/Dn:field] "
        : (subj.source == InfoSource::Playlist ? " Track Info  [i:close  e:edit tags] "
                                               : " Track Info  [i:close] ");
    hdr.resize((size_t)cols, ' ');
    wattron(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
    mvwaddnstr(w, 0, 0, hdr.c_str(), cols);
    wattroff(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);

    // Browsing the [Podcasts] section: the HIGHLIGHTED row drives the pane - show ITS
    // title + RSS art, playing or not (Dos's "normal behavior": the info pane follows
    // the cursor here, never a stale/unrelated playlist track). Feed rows preview the
    // show art; episode rows prefer the episode image, falling back to show art.
    //
    // ONLY THE ART is decided here as of slice 10. The subject - which row, and what
    // its title and duration are - is infoPaneSubject()'s, and this block used to
    // compute a second copy of it. The two agreeing was maintenance rather than
    // structure, and that is precisely what let the pane and 'e' drift apart.
    std::string browse_art_url, browse_art_disk;
    bool browse_art_feed = false;
    bool podcast_browse  = false;
    if (in_podcasts_ && focus_ == Pane::DirBrowser && dir_cursor_ >= 1) {
        if (in_podcast_feed_ && dir_cursor_ - 1 < (int)podcast_episodes_.size()) {
            const PodcastEpisode& ep = podcast_episodes_[(size_t)(dir_cursor_ - 1)];
            resolveEpisodeArt(ep, browse_art_url, browse_art_feed, browse_art_disk);
            podcast_browse = true;
        } else if (!in_podcast_feed_ && dir_cursor_ - 1 < (int)config_.podcast_feeds.size()) {
            const std::string& furl = config_.podcast_feeds[(size_t)(dir_cursor_ - 1)];
            browse_art_url  = config_.podcastFeedArt(furl);
            browse_art_feed = true;
            browse_art_disk = browse_art_url.empty() ? std::string()
                                                     : feedArtDiskPath(furl, browse_art_url);
            podcast_browse = true;
        }
    }

    if (subj.source == InfoSource::None) {
        // Nothing to show, said honestly rather than by falling back to an unrelated
        // track. Reachable two ways: an empty playlist with nothing playing, and a
        // browser row that is not a file - an artist, album or genre row, a section
        // pin, "..", or a directory. None of those has track metadata, and showing
        // the playlist's current row for them is exactly the bug this slice fixed.
        wattron(w, COLOR_PAIR(CP_DIM));
        mvwaddstr(w, rows/2, 2,
                  (focus_ == Pane::DirBrowser) ? "No track info for this row"
                                               : "No track selected");
        wattroff(w, COLOR_PAIR(CP_DIM));
    } else {
        // One synthetic entry so the rest of the function reads the subject and only
        // the subject. A playlist subject still resolves to its real row, so nothing
        // about the playlist path changes.
        PlaylistEntry subj_entry;
        subj_entry.path          = subj.path;
        subj_entry.display_title = subj.display_title;
        subj_entry.duration_sec  = subj.duration_sec;
        const PlaylistEntry& entry = subj_entry;
        const std::string& path = entry.path;

        // Use cached metadata from PlaylistManager - no file open needed
        // For currently playing track, use AudioManager's richer TrackInfo cache
        const TrackInfo* ct_ptr = nullptr;
        if (entry.path == audio_.currentTrack().path) {
            ct_ptr = &audio_.currentTrack();
            info_cached_path_.clear();  // invalidate cache when playing track shown
        } else {
            // For non-playing tracks: read TagLib once and cache by path
            if (info_cached_path_ != path) {
                info_cached_track_ = TrackInfo{};
                info_cached_track_.path         = path;
                info_cached_track_.title        = entry.display_title;
                info_cached_track_.duration_sec = entry.duration_sec;
                // A cue track: the file read for bitrate and the like is the audio
                // file it lies in; title, artist and album come from the sheet below.
                cue::VirtualTrack cue_vt;
                const bool is_cue = cue::isCuePath(path);
                const bool cue_ok = is_cue && cue::resolve(path, cue_vt);
                const std::string tag_path = is_cue ? (cue_ok ? cue_vt.source : std::string()) : path;
                if (!isCDTrackPath(path) && !tag_path.empty()) {
                    try {
                        tagfile::Ref ref(tag_path, true, TagLib::AudioProperties::Fast);
                        if (!ref.isNull()) {
                            if (auto* tag = ref.tag(); tag) {
                                // RAW, matching LocalFileSource: this cache is also
                                // the tag editor's seed (Ctrl+E), so folding here
                                // would write folded text back into the file. The
                                // fold runs at the add() calls below.
                                info_cached_track_.title   = tag->title().to8Bit(true);
                                info_cached_track_.artist  = tag->artist().to8Bit(true);
                                info_cached_track_.album   = tag->album().to8Bit(true);
                                info_cached_track_.genre   = tag->genre().to8Bit(true);
                                if (!tag->comment().isEmpty()) {
                                    std::string c = tag->comment().to8Bit(true);
                                    if (c.size() > 80) {   // cut on a codepoint boundary
                                        size_t n = 77;
                                        while (n > 0 && ((unsigned char)c[n] & 0xC0) == 0x80) --n;
                                        c = c.substr(0, n) + "...";
                                    }
                                    info_cached_track_.comment = c;
                                }
                                info_cached_track_.year      = (int)tag->year();
                                info_cached_track_.track_num = (int)tag->track();
                            }
                            if (auto* ap = ref.audioProperties(); ap) {
                                info_cached_track_.bitrate_kbps = ap->bitrate();
                                info_cached_track_.sample_rate  = ap->sampleRate();
                                info_cached_track_.channels     = ap->channels();
                            }
                            // TagLib reports the legacy stsd channelcount for AAC (often
                            // hardcoded to 2 even for mono); prefer the true ASC count.
                            if (int real = mp4AacChannelCount(tag_path); real > 0)
                                info_cached_track_.channels = real;
                        }
                    } catch (...) {}
                }
                if (cue_ok) {
                    info_cached_track_.source_path = cue_vt.source;
                    info_cached_track_.title       = cue_vt.title;
                    if (!cue_vt.performer.empty()) info_cached_track_.artist = cue_vt.performer;
                    if (!cue_vt.album.empty())     info_cached_track_.album  = cue_vt.album;
                    if (!cue_vt.genre.empty())     info_cached_track_.genre  = cue_vt.genre;
                    if (cue_vt.year > 0)           info_cached_track_.year   = cue_vt.year;
                    info_cached_track_.track_num    = cue_vt.number;
                    info_cached_track_.duration_sec = cue_vt.duration_sec;
                }
                info_cached_path_ = path;  // mark cache valid
            }
            ct_ptr = &info_cached_track_;
        }
        const TrackInfo& ct = *ct_ptr;

        // Collect field/value pairs
        struct Field { std::string label; std::string value; };
        std::vector<Field> fields;

        // In edit mode always show all 5 editable fields (even if empty)
        // so user can type into them. Outside edit mode skip empty fields.
        auto add = [&](const char* label, const std::string& val) {
            // Check if this is an editable field
            static const char* editable_labels[] = {"Title","Artist","Album","Genre","Year"};
            bool is_editable = false;
            for (auto* el : editable_labels) if (std::string(label) == el) { is_editable = true; break; }
            // THE fold for this pane, in one place. TrackInfo now arrives raw, and
            // every field routes through here. Edit mode is unaffected: it draws
            // tag_edit_values_ directly (see the Value block below), so what the
            // user types and what gets written back stay raw.
            if (!val.empty() || (tag_edit_mode_ && is_editable))
                fields.push_back({label, foldForDisplay(val)});
        };
        auto addInt = [&](const char* label, int val, const std::string& suffix = "") {
            if (val > 0) fields.push_back({label, std::to_string(val) + suffix});
        };

        add("Title",   ct.title);
        add("Artist",  ct.artist);
        add("Album",   ct.album);
        add("Genre",   ct.genre);
        add("Comment", ct.comment);
        // Year: show as string so add() handles the empty-in-edit-mode logic
        if (tag_edit_mode_)
            add("Year", ct.year > 0 ? std::to_string(ct.year) : "");
        else
            addInt("Year", ct.year);
        addInt("Track",       ct.track_num);
        add("Duration",       ct.duration_sec > 0 ? formatTime(ct.duration_sec) : "");  // H:MM:SS, not raw "192s"
        addInt("Bitrate",     ct.bitrate_kbps,  " kbps");
        addInt("Sample Rate", ct.sample_rate,    " Hz");
        addInt("Channels",    ct.channels);
        if (audio_.streamMode() && path == audio_.streamUrl()) {      // the station that is playing
            const RemoctStreamInfo si = audio_.streamInfo();
            std::string f = streamFormatName(si.format);
            if (!f.empty()) add("Stream", streamProtocolName(si.protocol) + ", " + f);
            addInt("Sample Rate", si.sample_rate, " Hz");
            addInt("Channels",    si.channels);
            addInt("Measured",   si.kbps_measured,   " kbps");
            addInt("Advertised", si.kbps_advertised, " kbps");
            const auto known = directory_ids_.find(path);         // only when it was found there in this session
            add("Station ID", stationIdText(si, known == directory_ids_.end() ? std::string() : known->second));
        }

        // BPM - from live detection if this is the current track
        {
            const auto& ct = audio_.currentTrack();
            int live_bpm = audio_.currentBpm();
            if (ct.path == path && live_bpm > 0)
                addInt("BPM", live_bpm);
            else if (ct.path == path && audio_.state() != PlaybackState::Stopped)
                add("BPM", "detecting...");
            // ReplayGain tag
            if (ct.path == path && ct.replaygain_db != 0.0f) {
                char rg[16];
                std::snprintf(rg, sizeof(rg), "%+.2f dB", ct.replaygain_db);
                add("ReplayGain", rg);
            }
        }

        // File info
        // For a cue track: the audio file it lies in, and that file's size.
        const std::string file_path = ct.filePath().empty() ? path : ct.filePath();
        add("File", foldForDisplay(fs::path(file_path).filename().string()));
        try {
            auto sz = fs::file_size(file_path);
            std::string szstr;
            if (sz >= 1024*1024)
                szstr = std::to_string(sz / (1024*1024)) + "." +
                        std::to_string((sz % (1024*1024)) / (1024*102)) + " MB";
            else
                szstr = std::to_string(sz / 1024) + " KB";
            add("Size", szstr);
        } catch (...) {}
        add("Path", foldForDisplay(path));

        // Play statistics - not applicable for CD tracks (volatile, not saved)
        //
        // SLICE 10: through the SAME folded, aggregating lookup the most-played view
        // ranks on, so the number here and the number there cannot disagree. The old
        // byte-exact track_stats.find(path) was wrong on real data and visibly so:
        // Config keys stats on whatever path the playlist entry held at play time, and
        // those disagree on case, so 17 files on Dos's machine hold TWO entries with
        // their counts split. `One of Us` is 73 + 22 and this pane showed one of them,
        // and files whose only entry differed in case from the path they were opened by
        // read "never". Fixed here; normalising the STORED keys is LIB-S13.
        if (!isCDTrackPath(path)) {
            const libidx::PlayStat st = libidx::lookupPlayStat(playStats(), path);
            if (st.play_count > 0) {
                addInt("Times Played", (int)st.play_count);
                if (st.last_played > 0) {
                    char tsbuf[32];
                    std::tm tmbuf{}; localtimeSafe((std::time_t)st.last_played, tmbuf); std::tm* tm = &tmbuf;
                    std::strftime(tsbuf, sizeof(tsbuf), "%Y-%m-%d %H:%M", tm);
                    add("Last Played", tsbuf);
                }
            } else {
                add("Times Played", "never");
            }
        }

        // ── Cover art (top-left half-block box) + metadata reflow ──
        // Box ~22 cols wide (square-ish given the 2:1 cell aspect), clamped so the
        // metadata keeps room beside it; skipped on a too-small pane or in tag-edit
        // mode. Rendered + colour-allocated once per (track, box) - cached.
        const int art_x = 1, art_y = 2;
        // Below 4 x 2 there is no art. std::clamp is wrong here: in a pane of less than 30
        // columns its limits cross, and the checked library ends the program for that.
        const int box_cols = std::min(22, cols - 26);
        const int box_rows = std::min(11, rows - 4);
        // Live-stream item shown while it's the playing stream: resolve radio art
        // (station cover / song lookup / logo floor). Everything else: local-file
        // embedded art. Both feed the same half-block box below.
        const bool radio_item = audio_.streamMode() && path == audio_.streamUrl();
        // Podcasts (slice 5): a playing episode shows its RSS art (episode image, else
        // show art) via the radio-style URL path, not the file's embedded art. A
        // browsed [Podcasts] row (podcast_browse) previews its art the same way; a
        // feed with no art falls through to refreshInfoArt on the cache file, which
        // shows the downloaded file's embedded art or nothing.
        const std::string& pod_art_url  = podcast_browse ? browse_art_url  : podcast_playing_art_url_;
        const bool         pod_art_feed = podcast_browse ? browse_art_feed : podcast_playing_art_is_feed_;
        const std::string& pod_art_disk = podcast_browse ? browse_art_disk : podcast_playing_art_disk_;
        const bool podcast_item = !radio_item && !pod_art_url.empty()
                                  && (podcast_browse || (!podcast_playing_path_.empty()
                                                         && path == podcast_playing_path_));
        if      (radio_item)   refreshRadioArt(box_cols, box_rows);
        else if (podcast_item) refreshPodcastArt(pod_art_url, pod_art_feed, pod_art_disk,
                                                 box_cols, box_rows);
        else                   refreshInfoArt(path, box_cols, box_rows);
        const cover::Rendered& art_r = radio_item ? radio_art_
                                     : podcast_item ? podcast_art_ : info_art_;
        const std::string&     key   = radio_item ? radio_render_key_
                                     : podcast_item ? podcast_art_render_key_ : info_art_key_;

        // Allocate curses pairs only when the global table doesn't already hold this
        // image's colours. A pair index is valid only while the palette holds the
        // colours it was allocated for; art_pairs_key_ records who owns it now.
        if (art_r.ok && key != art_pairs_key_) {
            art_pairs_.clear();
            if (allocArtColorPairs(art_r, art_pairs_)) art_pairs_key_ = key;
            else                                       art_pairs_key_.clear();
        }
        const bool has_art    = art_r.ok && !tag_edit_mode_ && !art_pairs_.empty();
        const int  art_cols   = has_art ? art_r.cols : 0;
        const int  art_rows   = has_art ? art_r.rows : 0;
        const int  art_bottom = art_y + art_rows;      // first row below the art band
        if (has_art) {
            for (int cy = 0; cy < art_rows; ++cy)
                for (int cx = 0; cx < art_cols; ++cx) {
                    cchar_t cc; wchar_t s[2] = { (wchar_t)0x2580, 0 };   // ▀ UPPER HALF BLOCK
                    setcchar(&cc, s, A_NORMAL,
                             art_pairs_[(size_t)cy * art_cols + cx], nullptr);
                    mvwadd_wch(w, art_y + cy, art_x + cx, &cc);
                }
        }
        const int meta_right_x = has_art ? (art_x + art_cols + 2) : 0;

        // Render label: value pairs
        // Editable fields: Title(0) Artist(1) Album(2) Genre(3) Year(4)
        static const char* editable[] = {"Title","Artist","Album","Genre","Year"};
        const int label_w = 13;
        int row = 2;
        for (const auto& f : fields) {
            if (row >= rows - 1) break;

            // Position: right of the art within its vertical band, then full-width
            // below it (or from col 0 when there's no art).
            const int base_x = (has_art && row < art_bottom) ? meta_right_x : 0;

            // Check if this field is editable
            int edit_idx = -1;
            if (!path.empty() && !isCDTrackPath(path)) {
                for (int ei = 0; ei < 5; ++ei)
                    if (f.label == editable[ei]) { edit_idx = ei; break; }
            }
            bool is_selected = tag_edit_mode_ && edit_idx == tag_edit_field_;

            // Label
            wattron(w, is_selected ? (COLOR_PAIR(CP_SELECTED)|A_BOLD)
                                   : (COLOR_PAIR(CP_TITLE)|A_BOLD));
            std::string lbl = "  " + f.label + ": ";
            lbl.resize((size_t)(label_w + 2), ' ');
            mvwaddnstr(w, row, base_x, lbl.c_str(), label_w + 2);
            wattroff(w, is_selected ? (COLOR_PAIR(CP_SELECTED)|A_BOLD)
                                    : (COLOR_PAIR(CP_TITLE)|A_BOLD));

            // Value
            const int val_x = base_x + label_w + 2;
            int val_w = cols - val_x - 1;
            if (val_w > 0) {
                std::string val;
                if (tag_edit_mode_ && edit_idx >= 0)
                    val = tag_edit_values_[edit_idx];  // show live edit buffer
                else
                    val = f.value;

                if (is_selected) {
                    // Show the edit cursor: _ at the end, the character reversed inside
                    wattron(w, COLOR_PAIR(CP_SELECTED) | A_BOLD);
                    const textin::View tv = textin::view(val, tag_edit_cursor_, val_w);
                    std::wstring wdisp = utf8_to_wide(tv.text);
                    mvwaddnwstr(w, row, val_x, wdisp.c_str(), (int)wdisp.size());
                    if (tag_edit_cursor_ >= (int)val.size()) {
                        mvwaddch(w, row, val_x + tv.col, '_');
                    } else {
                        const std::wstring wc = utf8_to_wide(tv.under);
                        wattron(w, A_REVERSE);
                        mvwaddnwstr(w, row, val_x + tv.col, wc.c_str(), (int)wc.size());
                        wattroff(w, A_REVERSE);
                    }
                    wattroff(w, COLOR_PAIR(CP_SELECTED) | A_BOLD);
                } else {
                    wattron(w, edit_idx >= 0 && !tag_edit_mode_
                              ? (COLOR_PAIR(CP_DIM)|A_BOLD) : COLOR_PAIR(CP_DIM));
                    std::wstring wval = utf8_to_wide(scrollToWidth(val, val_w, text_scroll_offset_));
                    mvwaddnwstr(w, row, val_x, wval.c_str(), (int)wval.size());
                    wattroff(w, edit_idx >= 0 && !tag_edit_mode_
                               ? (COLOR_PAIR(CP_DIM)|A_BOLD) : COLOR_PAIR(CP_DIM));
                }
            }
            ++row;
            if (has_art && row == art_bottom) ++row;   // 1-row gap below the art band
        }

        // Hint when not in edit mode and file is editable
        if (!tag_edit_mode_ && !path.empty() &&
            !isCDTrackPath(path) && row < rows - 1) {
            wattron(w, COLOR_PAIR(CP_STATUS_OK));
            mvwaddnstr(w, rows-2, 2, "e - edit tags", cols-3);
            wattroff(w, COLOR_PAIR(CP_STATUS_OK));
        }

        // Separator before file info
        // (already integrated above)
    }

    if (config_.awesome_mode) {
        panelFrame(w, hdr, focus_ == Pane::Playlist, L'\uf129');
    } else {
        // Border
        wattron(w, COLOR_PAIR(CP_BORDER));
        box(w, 0, 0);
        wattroff(w, COLOR_PAIR(CP_BORDER));
        // Redraw header over border
        wattron(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
        mvwaddnstr(w, 0, 0, hdr.c_str(), cols);
        wattroff(w, COLOR_PAIR(CP_FOCUSED) | A_BOLD);
    }
}

void UIManager::drawProgress() {
    werase(win_progress_);
    int cols; { int _r; getmaxyx(win_progress_, _r, cols); (void)_r; }
    double pos = audio_.positionSec();
    double dur = audio_.durationSec();
    if (audio_.cdMode()) {
        pos = (double)audio_.cdPositionSec();
        dur = (double)audio_.cdDurationSec();
    }
    const auto& track = audio_.currentTrack();

    // Time string: elapsed / total  OR  -remaining / total
    std::string ts;
    if (show_remaining_ && dur > 0) {
        double rem = dur - pos;
        ts = "-" + formatTime((int)rem) + " / " + formatTime((int)dur);
    } else {
        ts = formatTime((int)pos) + " / " + formatTime((int)dur);
    }

    std::vector<std::string> details;   // most important first: the row drops from the end
    if (audio_.cdMode()) {
        details = {"1411 kbps", "44.1 kHz", "stereo", "CD"};
        // Live BPM is detected from the playback stream just like file mode; show
        // it here too (the CD details above are otherwise fixed Red Book values).
        if (audio_.currentBpm() > 0)
            details.push_back(std::to_string(audio_.currentBpm()) + " bpm");
        else if (audio_.state() == PlaybackState::Playing)
            details.push_back("bpm:...");
    } else {
    if (track.bitrate_kbps > 0 || audio_.bitrateKbps() > 0) {
        int br = audio_.bitrateKbps();
        if (br <= 0) br = track.bitrate_kbps;
        details.push_back(std::to_string(br) + " kbps");
    }
    if (track.sample_rate  > 0) {
        std::string rate = std::to_string(track.sample_rate/1000)+"."+
                           std::to_string((track.sample_rate%1000)/100)+" kHz";
        // ── What actually reaches the DAC (docs/DESIGN-bit-perfect.md) ──────
        // The number above is the FILE's rate, read from its tags. It has never
        // said anything about the output, and on hardware whose endpoints do not
        // offer that rate the two differ on every single track - measured here,
        // all 11 WASAPI endpoints report 48000 and none offers 44100, so every
        // 44.1 rip is resampled by Windows before it is heard.
        //
        // THE MISMATCH IS NOT GATED behind the bit_perfect flag. It is true
        // whether or not anyone asked for it, it costs the same three characters,
        // and making someone opt in to learn that their music is resampled buries
        // the one fact that applies to the hardware they actually own. The claims
        // ARE gated, because a claim is only meaningful about a mode you chose.
        // ASCII "->" and "=", not an arrow glyph: this row is drawn with the
        // NARROW curses calls, which do not decode UTF-8 (the 1.6.1 fold work).
        const uint32_t out_rate = audio_.endpointMixRate();
        if (audio_.bitPerfectRequested() && (audio_.dspActive() || audio_.volume() != 1.0f)) {
            rate += " -> dsp";                       // scaling: no claim can hold
        } else if (audio_.bitPerfectActive() && track.sample_rate == 44100) {
            rate += " =";                            // the device as asked; other rates were converted to 44.1 before
        } else if (out_rate > 0 && (int)out_rate != track.sample_rate) {
            rate += " -> " + std::to_string(out_rate / 1000);   // "44.1 kHz -> 48"
        }
        details.push_back(rate);
    }
    if (track.channels > 0) {
        details.push_back(track.channels==1?"mono":"stereo");
    }
    if (audio_.currentBpm() > 0) {
        details.push_back(std::to_string(audio_.currentBpm()) + " bpm");
    } else if (audio_.state() == PlaybackState::Playing) {
        details.push_back("bpm:...");
    }
    }
    const int vp = (int)(audio_.volume() * 100.0f + 0.5f);
    const ProgressRow row = layoutProgressRow(cols, ts, std::move(details),
                                              "vol:" + std::to_string(vp) + "%");
    const int bw = row.bar;
    int filled = (dur > 0) ? (int)((pos/dur)*bw) : 0;
    filled = std::clamp(filled, 0, bw);
    // Stream status readouts - portable since slice 2 (the whole radio path
    // runs on Linux); the _WIN32 gate here was slice-1 scaffolding and left
    // Linux drawing the file-mode bar (blank 0:00 + bpm) over a live stream.
    if (audio_.streamConnecting()) {
        // Backgrounded connect in progress - make the current operation obvious.
        std::string left  = "Negotiating Radio Stream...";
        std::string right = "vol:" + std::to_string((int)(audio_.volume()*100.0f+0.5f)) + "%";
        int avail = cols - (int)right.size() - 3;
        if (avail < 1) avail = 1;
        if ((int)left.size() > avail) left = left.substr(0, (size_t)avail);
        wattron(win_progress_, COLOR_PAIR(CP_TITLE) | A_BOLD);
        mvwaddstr(win_progress_, 0, 1, left.c_str());
        wattroff(win_progress_, A_BOLD);
        mvwaddstr(win_progress_, 0, cols - (int)right.size() - 1, right.c_str());
        wattroff(win_progress_, COLOR_PAIR(CP_TITLE));
        return;
    }
    if (audio_.streamMode()) {
        // Live stream: no position/duration. Repurpose this row for the ICY
        // now-playing title, a [LIVE]/[BUFFERING] marker + volume, and a KITT
        // scanner sweeping the idle gap between them. It all draws in this single
        // stream-bar pass (one wnoutrefresh by the caller), so the scanner and the
        // title can never fight for the region -> no flicker.
        std::string title = foldForDisplay(audio_.streamNowPlaying());   // raw off the wire
        std::string right = audio_.streamBuffering() ? "[BUFFERING]" : "[LIVE]";
        right += "  vol:" + std::to_string((int)(audio_.volume()*100.0f+0.5f)) + "%";
        std::string left = title.empty() ? "(live stream)" : title;

        const int title_x = 1;
        const RadioRow rr = layoutRadioRow(cols, dispWidth(left), streamDetails(audio_.streamInfo()),
                                           (int)right.size());   // ASCII -> byte width == display width
        const int right_x = rr.right_x;                 // first col of the right block
        if (dispWidth(left) > rr.title) left = truncateToWidth(left, rr.title);   // keep the head
        const int left_w   = dispWidth(left);
        const int left_end = title_x + left_w;          // first free col past the title

        wattron(win_progress_, COLOR_PAIR(CP_TITLE));
        if (left_w > 0) {
            std::wstring wl = utf8_to_wide(left);
            mvwaddnwstr(win_progress_, 0, title_x, wl.c_str(), (int)wl.size());
        }
        if (right_x >= left_end)
            mvwaddstr(win_progress_, 0, right_x, right.c_str());
        if (!rr.tech.empty())
            mvwaddstr(win_progress_, 0, rr.tech_x, rr.tech.c_str());
        wattroff(win_progress_, COLOR_PAIR(CP_TITLE));

        // Scanner track = free cells between the title and the stream details (or the
        // right block), 1-col padded each side so the bright head never touches text. If
        // the title fills the gap (long song, narrow window) there's no room -> draw
        // nothing, exactly the graceful-collapse the spectrum strip uses.
        const int track_x0 = rr.scan_x;
        const int track_w  = rr.scan_w;
        if (track_w > 0) {
            // Advance on a wall-clock step so the sweep speed is independent of the
            // draw cadence / keypress jitter (rides the ~80ms heartbeat; ~1 cell/tick).
            using namespace std::chrono;
            auto now = steady_clock::now();
            if (scanner_last_.time_since_epoch().count() == 0) scanner_last_ = now;
            long steps = (long)(duration_cast<milliseconds>(now - scanner_last_).count()
                                / kScannerStepMs);
            if (scanner_pos_ >= track_w) { scanner_pos_ = track_w - 1; scanner_dir_ = -1; }
            for (long s = 0; s < steps; ++s) {
                scanner_pos_ += scanner_dir_;
                if      (scanner_pos_ >= track_w - 1) { scanner_pos_ = track_w - 1; scanner_dir_ = -1; }
                else if (scanner_pos_ <= 0)           { scanner_pos_ = 0;           scanner_dir_ =  1; }
            }
            if (steps > 0) scanner_last_ = now;
            if (scanner_pos_ < 0) scanner_pos_ = 0;      // window shrank since last frame

            // Bright head + a long gradient tail trailing kScannerTail cells in the
            // travel direction. THE GLYPH RAMP IS THE GRADIENT and is identical in
            // both modes; only the colour differs.
            //
            // Awesome: the four solid viz pairs, so the sweep rhymes with the
            // spectrum strip drawn right beneath it. Unchanged.
            //
            // Classic: ONE pair, shaded by glyph alone - the technique the [#---] bar
            // and Awesome's own comet already use (that comet's whole gradient is
            // glyph density inside a single CP_PROGRESS attron, below). Taking the
            // four viz pairs in BOTH modes made this the only per-cell-coloured thing
            // in a row that is otherwise one pair, so Classic drew white->cyan->
            // yellow->green across a stream bar whose only other colour is CP_TITLE -
            // green and yellow appear nowhere else in that row. The stream branch
            // returns above the awesome_mode branch, which is why it had no mode gate
            // at all. CP_TITLE and not CP_PROGRESS: CP_PROGRESS is white-on-blue in
            // Classic and solid blocks would paint a slab across the idle gap, a bar
            // where there is no bar. Classic gets no 14th theme role for one widget.
            const bool aw_scan = config_.awesome_mode;
            for (int i = 0; i < track_w; ++i) {
                const int behind = (scanner_dir_ > 0) ? (scanner_pos_ - i) : (i - scanner_pos_);
                if (behind < 0 || behind > kScannerTail) continue;   // ahead of head / past the tail
                wchar_t g; short vpair;
                if (behind == 0) { g = 0x2588; vpair = CP_VIZ_PEAK; }            // █ head
                else {
                    const float f = (float)behind / (kScannerTail + 1);          // 0..1 down the tail
                    if      (f < 0.34f) { g = 0x2593; vpair = CP_VIZ_HIGH; }     // ▓ near
                    else if (f < 0.67f) { g = 0x2592; vpair = CP_VIZ_MID;  }     // ▒ mid
                    else                { g = 0x2591; vpair = CP_VIZ_LOW;  }     // ░ far
                }
                const short pair = aw_scan ? vpair : CP_TITLE;
                cchar_t cc; wchar_t s[2] = { g, 0 };
                setcchar(&cc, s, A_NORMAL, pair, nullptr);
                mvwadd_wch(win_progress_, 0, track_x0 + i, &cc);
            }
        }
        return;
    }
    wattron(win_progress_, COLOR_PAIR(CP_PROGRESS));
    if (bw <= 0) {
        wmove(win_progress_, 0, 0);             // no room for a bar
    } else if (config_.awesome_mode) {
        // Comet-style progress with a proportional gradient tail: a bright █ head at
        // the playhead, fading back through ▓▒░ over a span sized to how much has
        // PLAYED - so the gradient stretches across the whole track. The 2-cell head
        // stays visible even when a crossfade hands off before 100%; ahead is blank.
        // While playing it gently "breathes" 1↔2↔3 cells on a ~1.2s sine (the run loop
        // forces per-tick redraws only in Awesome mode while playing).
        int head_cells = 2;
        if (audio_.state() == PlaybackState::Playing) {
            using namespace std::chrono;
            double t = duration<double>(steady_clock::now().time_since_epoch()).count();
            double a = 0.5 * (std::sin(t * (2.0 * 3.14159265358979 / 1.2)) + 1.0);  // 0..1
            if      (a > 0.70) head_cells = 3;   // gentle breathe out
            else if (a < 0.30) head_cells = 1;   // gentle breathe in
        }
        // During a crossfade decoder_ is still the outgoing track but the swap to the
        // next track snaps position to ~0% a beat before the head visually completes.
        // Let the head ride to the end while crossfading; it releases the instant the
        // next track takes over (crossfading_ clears in the same step as the swap).
        int hfilled = audio_.isCrossfading() ? bw : filled;
        std::wstring wbar;
        wbar.reserve((size_t)bw + 2);
        wbar += L'[';
        const double played_len = (hfilled > 0) ? (double)hfilled : 1.0;
        for (int i = 0; i < bw; ++i) {
            wchar_t ch;
            if (i >= hfilled) {
                ch = L' ';                          // unplayed track (blank)
            } else {
                int    d = (hfilled - 1) - i;       // cells behind the head
                double f = (double)d / played_len;  // 0 at head → ~1 at the start
                if      (d < head_cells) ch = L'\u2588';  // █ bright (breathing) head
                else if (f < 0.18)       ch = L'\u2593';  // ▓ near trail
                else if (f < 0.48)       ch = L'\u2592';  // ▒ mid trail
                else                     ch = L'\u2591';  // ░ long faint trail
            }
            wbar += ch;
        }
        wbar += L']';
        mvwaddnwstr(win_progress_, 0, 0, wbar.c_str(), (int)wbar.size());
    } else {
        // Classic mode: the original plain ASCII bar.
        std::string bar = "[" + std::string((size_t)filled, '#')
                              + std::string((size_t)(bw - filled), '-') + "]";
        mvwaddstr(win_progress_, 0, 0, bar.c_str());
    }
    wattroff(win_progress_, COLOR_PAIR(CP_PROGRESS));
    wattron(win_progress_, COLOR_PAIR(CP_TITLE));
    waddstr(win_progress_, row.text.c_str());
    wattroff(win_progress_, COLOR_PAIR(CP_TITLE));
}

void UIManager::drawCmdLine() {
    if (goto_active_) { drawGotoBar(); return; }
    werase(win_cmdline_);
    // Transient warning takes the bar for its ~5s lifetime (both platforms).
    if (!warn_msg_.empty()) {
        wattron(win_cmdline_, COLOR_PAIR(CP_STATUS_ERR) | A_BOLD);
        mvwaddnstr(win_cmdline_, 0, 1, warn_msg_.c_str(), screen_cols_ - 2);
        wattroff(win_cmdline_, COLOR_PAIR(CP_STATUS_ERR) | A_BOLD);
        wnoutrefresh(win_cmdline_);
        return;
    }
    // Status line (see UIManager.h) - drawn exactly like rip_status_, except
    // the iHeart mode confirms (Ctrl+K/F6) draw in yellow so they read as mode state.
    // Both platforms: mode confirms are in-place status, never a toast.
    if (!status_msg_.empty()) {
        const short sm_pair = status_msg_yellow_ ? CP_MODE : CP_STATUS_OK;
        wattron(win_cmdline_, COLOR_PAIR(sm_pair) | A_BOLD);
        mvwaddnstr(win_cmdline_, 0, 1, status_msg_.c_str(), screen_cols_ - 2);
        wattroff(win_cmdline_, COLOR_PAIR(sm_pair) | A_BOLD);
        wnoutrefresh(win_cmdline_);
        return;
    }
    // slice 6: MB/rip status on the cmdline is common - CD lookup (^R) and rip
    // (^Y) progress now render on Linux too. On Linux this runs AFTER the toast-
    // fallback above; on Windows there is no toast-fallback block, so this is the
    // first cmdline path exactly as before (behavior unchanged).
    std::string mb_status_snap, mb_error_snap;
    {
        std::lock_guard<std::mutex> lk(mb_mutex_);   // mb_status_/mb_error_ are written by worker threads
        mb_status_snap = mb_status_;
        mb_error_snap  = mb_error_;
    }
    if (!mb_status_snap.empty()) {
        // "ambiguous" joins the existing markers so the assumed-disc note draws
        // as a warning instead of as a green OK line. Same phrase-matching idiom
        // already here - not a new mechanism, and discAmbiguityNote() is the one
        // producer of that word, so the coupling has exactly one end to check.
        bool is_err = (mb_status_snap.find("No results") != std::string::npos
                    || mb_status_snap.find("error")      != std::string::npos
                    || mb_status_snap.find("failed")     != std::string::npos
                    || mb_status_snap.find("ambiguous")  != std::string::npos);
        wattron(win_cmdline_, COLOR_PAIR(is_err ? CP_STATUS_ERR : CP_STATUS_OK) | A_BOLD);
        mvwaddnstr(win_cmdline_, 0, 1, mb_status_snap.c_str(), screen_cols_ - 2);
        wattroff(win_cmdline_, COLOR_PAIR(is_err ? CP_STATUS_ERR : CP_STATUS_OK) | A_BOLD);
        wnoutrefresh(win_cmdline_);
        return;
    }
    if (!mb_error_snap.empty()) {
        // Unknown is an answer; "try again" is a fault, and drawn as one.
        const short pair = mb_error_snap.find("try again") != std::string::npos ? CP_STATUS_ERR : CP_STATUS_OK;
        wattron(win_cmdline_, COLOR_PAIR(pair) | A_BOLD);
        mvwaddnstr(win_cmdline_, 0, 1, ("MB: " + mb_error_snap).c_str(), screen_cols_ - 2);
        wattroff(win_cmdline_, COLOR_PAIR(pair) | A_BOLD);
        wnoutrefresh(win_cmdline_);
        return;
    }
    if (!podcast_dl_status_.empty()) {
        // Podcast episode download: same visual language as the rip progress line
        // (green, bold when the download is done). Percent is embedded in the text.
        bool dl_done = podcast_dl_status_.rfind("Downloaded", 0) == 0;
        wattron(win_cmdline_, COLOR_PAIR(CP_STATUS_OK) | (dl_done ? A_BOLD : 0));
        mvwaddnstr(win_cmdline_, 0, 1, podcast_dl_status_.c_str(), screen_cols_ - 2);
        wattroff(win_cmdline_, COLOR_PAIR(CP_STATUS_OK) | (dl_done ? A_BOLD : 0));
        wnoutrefresh(win_cmdline_);
        return;
    }
    if (!rip_status_.empty()) {
        // Green for ripping progress, normal for errors/done
        bool is_done = (rip_status_.find("complete") != std::string::npos
                     || rip_status_.find("Output") != std::string::npos);
        bool is_err  = (rip_status_.find("error") != std::string::npos
                     || rip_status_.find("failed") != std::string::npos
                     || rip_status_.find("cancelled") != std::string::npos);
        (void)is_err;
        const bool  problem = !rip_problem_.empty() && rip_status_ == rip_problem_;
        const short pair    = problem ? CP_MODE : CP_STATUS_OK;
        wattron(win_cmdline_, COLOR_PAIR(pair) | (is_done || problem ? A_BOLD : 0));
        mvwaddnstr(win_cmdline_, 0, 1, rip_status_.c_str(), screen_cols_ - 2);
        wattroff(win_cmdline_, COLOR_PAIR(pair) | (is_done || problem ? A_BOLD : 0));
        wnoutrefresh(win_cmdline_);
        return;
    }

    // Build a styled command bar: [key] desc pairs, cyan keys on dark bg
    // Only show the most-used commands; rest are in ? help
    struct Cmd { const char* key; const char* desc; };

    Cmd cmds_normal[] = {
        {"SPC","pause"}, {"n/p","next/prev"}, {"[/]","seek"},
        {"-/+","vol"}, {"Tab","focus"}, {"Enter","play"},
        {"?","help"}, {"^Q","quit"},
    };
    Cmd cmds_viz[] = {
        {"SPC","pause"}, {"n/p","next/prev"}, {"[/]","seek"},
        {"-/+","vol"}, {"v","back"}, {"?","help"}, {"^Q","quit"},
    };
    Cmd cmds_help[] = {
        {"j/k","scroll"}, {"?","close"}, {"^Q","quit"},
    };

    Cmd* cmds = cmds_normal;
    int  n    = (int)(sizeof(cmds_normal)/sizeof(cmds_normal[0]));
    if (right_pane_ == RightPane::Visualizer) { cmds = cmds_viz;  n = (int)(sizeof(cmds_viz)/sizeof(cmds_viz[0])); }
    if (right_pane_ == RightPane::Help)        { cmds = cmds_help; n = (int)(sizeof(cmds_help)/sizeof(cmds_help[0])); }

    int x = 1;
    for (int i = 0; i < n; ++i) {
        // Key in cyan bold
        wattron(win_cmdline_, COLOR_PAIR(CP_TITLE) | A_BOLD);
        mvwaddstr(win_cmdline_, 0, x, cmds[i].key);
        x += (int)strlen(cmds[i].key);
        wattroff(win_cmdline_, COLOR_PAIR(CP_TITLE) | A_BOLD);

        // Colon + description in dim
        wattron(win_cmdline_, COLOR_PAIR(CP_DIM));
        std::string d = std::string(":") + cmds[i].desc;
        mvwaddstr(win_cmdline_, 0, x, d.c_str());
        x += (int)d.size();
        wattroff(win_cmdline_, COLOR_PAIR(CP_DIM));

        // Separator
        if (i < n-1) {
            wattron(win_cmdline_, COLOR_PAIR(CP_DIM));
            mvwaddstr(win_cmdline_, 0, x, "  ");
            x += 2;
            wattroff(win_cmdline_, COLOR_PAIR(CP_DIM));
        }
        if (x >= screen_cols_ - 2) break;
    }
}

void UIManager::drawGotoBar() {
    werase(win_cmdline_);
    std::string prompt;
    switch (input_mode_) {
        case InputMode::Goto:    prompt = " goto: ";      break;
        case InputMode::SaveM3U: prompt = " save playlist (.m3u/.m3u8/.pls/.xspf): "; break;
        case InputMode::LoadM3U: prompt = " load m3u: ";  break;
        case InputMode::StreamURL: prompt = " radio url: "; break;
        case InputMode::StreamName: prompt = " station name (optional, Enter to skip): "; break;
        // Slice 7: names the SCOPE, because the whole point of the key is that it is
        // wider than '\' - the user has to be able to tell which search they opened.
        case InputMode::LibrarySearch: prompt = " search collection: "; break;
        case InputMode::PodcastAddUrl: prompt = " podcast feed url: "; break;
        case InputMode::PodcastIndexSearch: prompt = " search podcasts: "; break;
        case InputMode::PodcastIndexKey:    prompt = " podcast index API key: "; break;
        case InputMode::PodcastIndexSecret: prompt = " podcast index secret: "; break;
        case InputMode::RadioSearch: prompt = " search radio: "; break;
        case InputMode::LastfmKey:    prompt = " last.fm API key: "; break;
        case InputMode::LastfmSecret: prompt = " last.fm secret: ";  break;
        case InputMode::ListenBrainzToken: prompt = " listenbrainz token: "; break;
        case InputMode::PlaylistSearch:   // serves both sources; label from search_source_
            prompt = (search_source_ == SearchSource::Browser) ? " search list: "
                                                               : " search playlist: ";
            break;
        case InputMode::RecDir: prompt = " recordings dir: "; break;
        case InputMode::PlaylistName:
            prompt = lists_name_for_ == NameFor::New    ? " new playlist (Enter alone: " + lists_.freeName() + "): "
                   : lists_name_for_ == NameFor::Rename ? " rename playlist: " : " name of the copy: ";
            break;
        case InputMode::RecOffset: prompt = " split hold ms (0-5000): "; break;
    }
    wattron(win_cmdline_, COLOR_PAIR(CP_TITLE) | A_BOLD);
    mvwaddstr(win_cmdline_, 0, 0, prompt.c_str());
    wattroff(win_cmdline_, COLOR_PAIR(CP_TITLE) | A_BOLD);

    int cols; { int _r; getmaxyx(win_cmdline_, _r, cols); (void)_r; }
    int input_x = (int)prompt.size();
    int input_w = cols - input_x - 1;
    const textin::View gv = textin::view(goto_input_, goto_cursor_, input_w);

    wattron(win_cmdline_, COLOR_PAIR(CP_SELECTED));
    const std::wstring wfield = utf8_to_wide(gv.text);
    mvwaddnwstr(win_cmdline_, 0, input_x, wfield.c_str(), (int)wfield.size());
    wattroff(win_cmdline_, COLOR_PAIR(CP_SELECTED));

    const int cursor_col = std::min(input_x + gv.col, std::max(0, cols - 1));
    curs_set(1);
    wmove(win_cmdline_, 0, cursor_col);
    wnoutrefresh(win_cmdline_);
}

// ─────────────────────────────────────────────────────────────────────────────
// Input

static std::string radioLabel(const std::string& url) {
    return PlaylistManager::streamLabel(url);   // single source of truth
}

std::string UIManager::stationLabel(const std::string& url) const {
    std::string nm = config_.radioStationName(url);
    if (!nm.empty()) return "RADIO: " + foldForDisplay(nm);
    return radioLabel(url);
}

// Shared junk-metadata gate for scrobbling. Real radio tracks (e.g. "Sia -
// Unstoppable") pass; ad/station-break markers and empty/Unknown fields are
// dropped so neither Last.fm nor ListenBrainz gets polluted. Heuristic by
// nature - extend the marker list as new junk patterns turn up in the log.
// (deinvertArtist moved verbatim to StringUtils.h in stream-record R2 so the
// recorder's parseNowPlaying shares it; the :4663 caller is unchanged.)

// (looksLikeRealTrack moved verbatim to StringUtils.h in the ad-aware slice so
// the recorder's ad classification shares the scrobbler's vocabulary; the two
// callers below are unchanged.)

// Canonical track identity for scrobble dedup. iHeart sometimes relabels the SAME
// song mid-play with a different EXTINF string - moving the featured artist between
// the artist and title fields and/or changing spacing, e.g.:
//     "Pink Pantheress / Zara Larsson - Stateside"
//     "PinkPantheress - Stateside + Zara Larsson"
// Raw-string comparison reads those as two tracks and re-arms now-playing/scrobble.
// We collapse both to the same identity by: lowercasing the combined artist+title,
// splitting on featuring/separator markers into name-chunks, stripping every chunk
// to bare alphanumerics (so "pink pantheress" == "pinkpantheress"), then sorting the
// chunks (so field position doesn't matter) and joining. Identical sets -> same id.
static std::string normTrackId(const std::string& artist, const std::string& track) {
    std::string blob = artist + " - " + track;
    for (auto& c : blob) c = (char)std::tolower((unsigned char)c);

    // Replace separator/featuring markers with a sentinel newline. Longest first so
    // multi-char markers win over their substrings.
    static const char* seps[] = {
        " featuring ", " feat. ", " feat ", " ft. ", " ft ", " with ",
        "(featuring ", "(feat. ", "(feat ", "(ft. ", "(ft ",
        " vs. ", " vs ", " x ", " - ", " / ", " + ", " & ",
        "/", "+", "&", ",", "(", ")", "[", "]"
    };
    for (const char* s : seps) {
        std::string from = s;
        size_t pos = 0;
        while ((pos = blob.find(from, pos)) != std::string::npos) {
            blob.replace(pos, from.size(), "\n");
            pos += 1;
        }
    }

    // Split on the sentinel; reduce each chunk to bare [a-z0-9].
    std::vector<std::string> chunks;
    size_t i = 0;
    while (i <= blob.size()) {
        size_t e = blob.find('\n', i);
        if (e == std::string::npos) e = blob.size();
        std::string c;
        for (size_t k = i; k < e; ++k)
            if (std::isalnum((unsigned char)blob[k])) c += blob[k];
        if (!c.empty()) chunks.push_back(c);
        i = e + 1;
    }
    std::sort(chunks.begin(), chunks.end());

    std::string id;
    for (const auto& c : chunks) { id += c; id += '|'; }
    return id;
}

// Spawn a one-shot worker to resolve an album-cover URL (iTunes/Deezer) off the
// UI thread. Single in-flight at a time; the result is picked up by the deferred
// art-commit in updateScrobbler. No-op if a lookup is already running.
// Portable since slice 4 (CoverArt has been WinINet-free since group (c)).
void UIManager::startDiscordArtLookup(const std::string& artist,
                                      const std::string& album,
                                      const std::string& key,
                                      bool song) {
    if (discord_art_active_.load()) return;
    discord_art_active_.store(true);
    discord_art_done_.store(false);
    { std::lock_guard<std::mutex> lk(discord_art_mtx_);
      discord_art_key_ = key; discord_art_url_.clear(); }
    if (discord_art_thread_.joinable()) discord_art_thread_.join();  // prior worker already done
    std::string a = artist, al = album;
    discord_art_thread_ = std::thread([this, a, al, song]() {
        std::string u = song ? CoverArt::urlBySong(a, al)
                             : CoverArt::urlByText(a, al);
        { std::lock_guard<std::mutex> lk(discord_art_mtx_); discord_art_url_ = u; }
        discord_art_done_.store(true);
    });
}

// The repeat-one loop restarted the same track. A repeated play is a distinct
// listen - the scrobble format is (track, start time), so consecutive identical
// scrobbles with different timestamps are correct, not duplicates - but
// updateScrobbler identifies a track by its metadata, and a loop's metadata is
// byte-identical, so the same-track guard reads the new pass as the play it is
// already counting and the loop never scrobbles again.
//
// Clearing the committed identity is the whole fix: on the next tick the guard's
// EXISTING new-track branch fires and does the rest itself - fresh start time,
// latch cleared, now-playing re-sent. No new condition is added to the guard,
// which matters, because its default suppression is load-bearing (iHeart relabels
// a song mid-play, and re-firing on that would be a real duplicate).
//
// All THREE strings have to go. The branch needs `!same_track` AND a differing
// artist-or-title; clearing scrob_normid_ alone satisfies the first and leaves
// the second false, so nothing would happen.
//
// Deliberately a direct clear rather than a deferred flag: this is called from
// the track-end callback, which runs from audio_.pollEvents() on the UI thread
// earlier in the same tick than updateScrobbler(), so the clear is already
// visible when the scrobbler next looks.
void UIManager::onTrackReplayed() {
    scrob_normid_.clear();
    scrob_artist_.clear();
    scrob_track_.clear();
    // Discord Rich Presence has the same blind spot, for the same reason: its
    // change gate is keyed on artist and title, so a replay of the same track
    // never opens it and discord_start_ is never re-based - Discord keeps counting
    // up from the FIRST play and sails past the track's length.
    //
    // force_update rather than clearing discord_artist_/discord_track_: the
    // deferred art commit builds its cache key from those two strings, so blanking
    // them would leave an in-flight cover lookup with an empty key to match
    // against. This flag is the mechanism already built for "push the current
    // track on the next tick" (the Discord toggle uses it), and it opens the gate
    // without lying about what was last sent.
    discord_force_update_ = true;
}

void UIManager::updateScrobbler() {
    // Portable since slice 2 (the scrobble clients + MD5 signing run on both
    // platforms) - the whole-body _WIN32 gate came off with the ^B/^G key fix:
    // it was slice-1 scaffolding from the MD5-placeholder era, and it silently
    // no-op'd every scrobble/auth-commit on Linux while the login PROMPTS
    // worked (Dos-found). Discord RP's inner gates came off at slice 4
    // (Unix-socket IIpc) - the whole tick is common code now.
    static bool announced = false;
    if (!announced) {
        sclog("updateScrobbler active (session=%s)",
              config_.lastfm_session.empty() ? "EMPTY" : "set");
        announced = true;
    }

    // Commit a completed auto-poll authorization (worker filled the slots).
    if (lf_poll_done_.exchange(false)) {
        std::string sk, user;
        { std::lock_guard<std::mutex> lk(lf_poll_mtx_); sk = lf_poll_session_; user = lf_poll_user_; }
        config_.lastfm_session = sk;
        config_.lastfm_user    = user;
        config_.lastfm_pending.clear();
        config_.save();
        lf_poll_active_.store(false);
        if (lf_poll_thread_.joinable()) lf_poll_thread_.join();
        sclog("auto-poll: committed session for %s", user.c_str());
        showTrackToast("Last.fm: logged in as " + user, "", "");
    }

    // Commit a completed ListenBrainz token validation (worker filled the slots).
    // Placed before the Last.fm early-return so it runs even with no Last.fm login.
    if (lb_validate_done_.exchange(false)) {
        std::string tok, user; bool ok;
        { std::lock_guard<std::mutex> lk(lb_validate_mtx_);
          tok = lb_validate_token_; user = lb_validate_user_; ok = lb_validate_ok_; }
        if (lb_validate_thread_.joinable()) lb_validate_thread_.join();
        if (ok) {
            config_.listenbrainz_token = tok;
            config_.listenbrainz_user  = user;
            config_.save();
            sclog("listenbrainz: token validated for %s", user.c_str());
            showTrackToast("ListenBrainz: logged in as " + user, "", "");
        } else {
            sclog("listenbrainz: token validation failed");
            showTrackToast("ListenBrainz: token invalid - press Ctrl+B to retry", "", "");
        }
    }

    if (config_.lastfm_session.empty() && config_.listenbrainz_token.empty()
        && !config_.discord_presence && !config_.os_media_control
        )
        return;   // nothing to drive (no scrobbler, no Discord, no media card) -> no-op

    auto st = audio_.state();
    if (st != PlaybackState::Playing && st != PlaybackState::Paused) {
        // Stopped -> reset. scrob_normid_ goes too: it is what the same-track
        // guard actually compares, so leaving it set meant stopping a track and
        // playing the SAME one again was read as a continuation of the play
        // already scrobbled, and the replay was silently dropped. Clearing all
        // three lets the guard's normal new-track branch fire on the replay.
        scrob_artist_.clear(); scrob_track_.clear(); scrob_normid_.clear();
        if (discord_active_) { discord_.clearActivity(); discord_active_ = false; }
        // discord_normid_ goes with them: it is what the gate now compares, so
        // leaving it set would make playing the SAME song again after a stop look
        // like the activity already on screen, and the elapsed bar would never
        // re-anchor to the new play.
        discord_artist_.clear(); discord_track_.clear(); discord_normid_.clear();
        return;
    }

    // A new play instance? Then whatever the guard below is holding belongs to the
    // previous play, even when the track is byte-identical - replaying the current
    // row, starting the same file again from any of the browser sections, or
    // re-entering the CD track already playing is a new listen and must be allowed
    // to scrobble on its own merits. The counter answers this with a number
    // instead of asking metadata a question it cannot answer, and it covers files
    // and discs alike. It never moves for a stream (play() diverts to beginStream
    // before its increment, and playCDTrack needs a CD mode that beginStream tears
    // down), so an iHeart mid-play relabel cannot reach this and the guard still
    // suppresses it. The repeat-one callback and the stopped-state reset still
    // clear directly; those routes are now belt-and-braces rather than the only
    // cover, and they are idempotent with this one.
    if (const std::uint64_t gen = audio_.playGeneration(); gen != scrob_play_gen_) {
        scrob_play_gen_ = gen;
        onTrackReplayed();      // same clear, so both routes behave identically
    }

    std::string artist, track, album;
    bool is_radio = false;
    bool cd_unmatched = false;   // CD playing, no MusicBrainz match (see below)
    int  pos = 0, dur = 0;

    if (audio_.streamMode()) {
        is_radio = true;
        std::string np = audio_.streamNowPlaying();    // "Artist - Title"
        auto dash = np.find(" - ");
        if (dash == std::string::npos) return;         // no parseable now-playing yet
        artist = np.substr(0, dash);
        track  = np.substr(dash + 3);
    } else if (audio_.cdMode() && audio_.cdCurrentTrack() != CDSource::kNoTrack) {
        // CD: pull raw UTF-8 artist/title from the cached MusicBrainz release.
        // (The playlist's display_title is combined "Artist - Title" AND
        //  ASCII-sanitized for the terminal, so it's unsuitable for scrobbling.)
        // No MB metadata for this track -> leave artist/track empty so the guard
        // below skips: CD scrobbling requires a MusicBrainz lookup (Ctrl+R).
        int tnum = audio_.cdCurrentTrack();
        // THE DISPLAY'S ANSWER, NOT A SECOND ONE. This used to call
        // pickDiscForTrackCount itself - a fifth site re-deriving a decision
        // four others had already made - and it got that decision wrong two
        // different ways. It could not see the medium the user had CHOSEN, so a
        // chosen disc 2 scrobbled disc 1's track of the same number. And it
        // resolved a possibly-STALE release against a LIVE count of the current
        // playlist's rows, which does not fail but succeeds wrongly: it finds
        // whichever medium of the old release happens to match the new disc's
        // track count and reports it with full confidence.
        //
        // cd_identity_ is written by applyReleaseTitles at the moment it titles
        // the rows, so this is by construction the same release AND the same
        // medium the screen is showing. It cannot drift, because there is no
        // longer a second derivation to drift from. Absent = we do not know what
        // this track is, and the branch below refuses to send anything.
        std::string cd_title, cd_artist, cd_album;
        if (auto it = cd_identity_.find(tnum); it != cd_identity_.end()) {
            cd_title  = it->second.title;
            cd_artist = it->second.artist;
            cd_album  = it->second.album;
        } else if (!deck_.discPlays()) {
            // A CD track of the playlist brings its own words, from the release it was
            // added under.
            if (const cdid::Note* w = deck_.note(cdid::make(deck_.disc().id, tnum))) {
                cd_title = w->title; cd_artist = w->artist; cd_album = w->album;
            }
        }
        if (!cd_title.empty()) {
            artist = cd_artist;
            track  = cd_title;
            album  = cd_album;
            pos = (int)audio_.cdPositionSec();
            dur = (int)audio_.cdDurationSec();
        } else {
            // No MusicBrainz match: the OS card still gets real track identity -
            // the same title the playlist rows show for this disc ("CD Track NN",
            // or whatever the row displays) and the CD clocks - instead of being
            // skipped by the guard below, which left the card showing the
            // PREVIOUS track's metadata over a live CD position. artist stays
            // empty (title-only publish, the podcast shape); cd_unmatched keeps
            // the Last.fm/ListenBrainz section skipped exactly as the old
            // empty-fields trick did - a track-number pseudo-title must never
            // scrobble.
            cd_unmatched = true;
            track = cdRowTitle(tnum);
            if (track.empty()) {   // no row says anything: synthesize
                char buf[16];
                std::snprintf(buf, sizeof buf, "CD Track %02d", tnum);
                track = buf;
            }
            pos = (int)audio_.cdPositionSec();
            dur = (int)audio_.cdDurationSec();
        }
    } else {
        const auto& t = audio_.currentTrack();
        artist = t.artist; track = t.title; album = t.album;
        pos = (int)audio_.positionSec();
        dur = (int)audio_.durationSec();
    }
    // Trim whitespace on radio-derived fields.
    auto trim = [](std::string& x){
        while (!x.empty() && (x.front()==' '||x.front()=='\t')) x.erase(x.begin());
        while (!x.empty() && (x.back()==' '||x.back()=='\t')) x.pop_back();
    };
    trim(artist); trim(track);
    // Episodes routinely ship no artist ID3 tag (LocalFileSource leaves artist empty;
    // title falls back to the filename). Require only a title for a podcast so the OS
    // card / Discord still publish with the RSS art - otherwise the whole publish below
    // is skipped and nothing shows. Music/radio keep both-required as the junk filter
    // (empty metadata = ad break / unresolved stream).
    if (track.empty() || (artist.empty() && !isPlayingPodcast() && !cd_unmatched)) {
        // A station between two songs keeps the last one on the card. Another source that
        // says nothing of itself does not: that title is not its own.
        if (media_last_valid_ && (is_radio != media_last_radio_ || deck_.rowStamp() != media_last_row_ || audio_.currentTrack().path != media_last_file_)) forgetMedia();
        static bool warned = false;
        if (!warned) { sclog("skip: empty artist/track (radio=%d) np=\"%s\"",
                             (int)is_radio, audio_.streamMode() ? audio_.streamNowPlaying().c_str() : "(file)"); warned = true; }
        return;
    }
    artist = deinvertArtist(artist);   // "Shins, The" -> "The Shins" for both services
    // OS media control (osmedia-seam): publish to SMTC / MPRIS on a real change,
    // reusing these resolved values (no second assembler) and independent of the
    // Discord toggle. Radio art is the stream cover URL; local-file cover via the
    // OS surface is a v1 follow-up (title/artist/status/scrubber are full).
    // Resolve the OS-card cover BYTES, reusing existing machinery (no new lookup):
    //  - radio: radio_bytes_ from the shared radio-art machinery (station cover or
    //    the iTunes/Deezer song lookup - the same the pane/recorder/Discord use),
    //    driven each tick above; resolved+non-empty means it belongs to this song.
    //  - local file: the embedded picture, extracted ONCE per file (path-cached).
    static const std::vector<uint8_t> kNoArt;
    const std::vector<uint8_t>* art_bytes = &kNoArt;
    std::string art_url;
    if (isPlayingPodcast()) {
        // Podcast episode (ruling A): the OS card shows the RSS art, not the file's
        // embedded picture. Resolve the bytes here every tick - independent of the Info
        // pane - so the card has art even with the pane closed (mirrors radio_bytes_);
        // also hand the URL through for the MPRIS art-URL path.
        resolvePodcastArtBytes(podcast_playing_art_url_, podcast_playing_art_is_feed_,
                               podcast_playing_art_disk_);
        art_url = podcast_playing_art_url_;
        if (podcast_art_have_url_ == podcast_playing_art_url_ && !podcast_art_bytes_.empty())
            art_bytes = &podcast_art_bytes_;
    } else if (audio_.streamMode()) {
        if (radio_bytes_resolved_ && !radio_bytes_.empty()) art_bytes = &radio_bytes_;
    } else {
        const std::string& p = audio_.currentTrack().path;
        if (p != media_art_path_) {   // extract once per file, not per tick
            media_art_path_  = p;
            media_art_cache_ = p.empty() ? std::vector<uint8_t>{} : extractEmbeddedArt(p);
        }
        if (!media_art_cache_.empty()) art_bytes = &media_art_cache_;
    }
    publishMedia(artist, track, album, art_url, *art_bytes, pos, dur);
    // Discord Rich Presence - same resolved metadata, independent of scrobbling.
    // Portable since slice 4 (Unix-socket IIpc twin).
    if (config_.discord_presence) {
        // iHeart digital cover (empty in raw mode / on ad breaks -> logo). Tracked so a
        // cover that lands a tick after the track commits still refreshes the presence.
        std::string radio_art = audio_.streamMode() ? audio_.streamArtUrl() : std::string();
        // Compare CANONICAL identity, not the raw strings: iHeart relabels the song
        // it is already playing (the featured artist hops between fields, spacing
        // shifts), and a raw comparison reads that as a different song. The
        // scrobbler has always collapsed those with normTrackId; this gate did not,
        // so a relabel re-fired the activity and reset the elapsed bar mid-song.
        // The scrobbler's own call site is left alone - a second call here is cheap
        // and keeps this fix out of its code.
        const std::string dnorm = normTrackId(artist, track);
        if (dnorm != discord_normid_ || discord_force_update_
            || radio_art != discord_radio_art_) {
            // Which of the three reasons opened the gate decides whether the bar is
            // re-anchored. Captured BEFORE discord_normid_ is overwritten below.
            const bool song_changed = (dnorm != discord_normid_);
            discord_radio_art_ = radio_art;
            discord_normid_ = dnorm;
            discord_artist_ = artist; discord_track_ = track; discord_album_ = album;
            long nowt = (long)std::time(nullptr);
            // Anchor the elapsed bar only when the SONG changed, or a replay asked
            // for it. Artwork arriving is a reason to push an updated activity, not
            // to claim the song restarted - and on a stream the anchor would snap to
            // zero, because a stream has no position to anchor to.
            if (song_changed || discord_force_update_)
                discord_start_ = (pos > 0) ? (nowt - pos) : nowt;
            std::string det = track;
            std::string sta = album.empty() ? artist : (artist + " - " + album);

            // Cover image: file OR cd -> async iTunes/Deezer lookup by artist+album
            // (the cd scrobble branch already set album = rel.title). The Cover Art
            // Archive is unreliable here (often no front cover, esp. Discogs-sourced
            // releases) -> a bad CAA URL shows Discord's broken-image dice, so we use
            // the same proven lookup files use. radio / no album -> the logo.
            std::string image = "remoct_logo";
            const std::string key = artist + "\t" + track;
            if (isPlayingPodcast()) {
                // Episode (ruling B): the RSS art URL directly. Discord fetches URLs (like
                // radio art), so no ID3-tag cover lookup (which finds the wrong album) and
                // no CAA dice. Logo stays if the feed has no art.
                if (!podcast_playing_art_url_.empty()) image = podcast_playing_art_url_;
            } else if (!radio_art.empty()) {
                image = radio_art;                            // iHeart digital cover for the live song
            } else if (!audio_.streamMode() && !album.empty()) {
                if (key == discord_art_cache_key_ && !discord_art_cache_url_.empty())
                    image = discord_art_cache_url_;            // resolved earlier
                else
                    startDiscordArtLookup(artist, album, key); // logo now, cover when it lands
            } else if (audio_.streamMode()) {
                // Radio with no station-supplied cover (ICY always; iHeart raw mode;
                // iHeart digital during ad/boundary skew). Fall back to a song-entity
                // lookup keyed on artist+title. Logo stays until/unless one lands; a
                // confirmed miss is remembered so rotation repeats don't re-query.
                if (key == discord_art_cache_key_ && !discord_art_cache_url_.empty())
                    image = discord_art_cache_url_;            // resolved earlier this session
                else if (!discord_art_neg_.hit(key, port::tickMs()))
                    startDiscordArtLookup(artist, track, key, /*song=*/true);
            }

            discord_.setActivity(det, sta, discord_start_, image, "RE-MOCT");
            discord_active_       = true;
            discord_force_update_ = false;
        }

        // Deferred art commit: when an async file lookup finishes, swap the logo
        // for the real cover on the still-current track.
        if (discord_art_done_.exchange(false)) {
            std::string url, forkey;
            { std::lock_guard<std::mutex> lk(discord_art_mtx_);
              url = discord_art_url_; forkey = discord_art_key_; }
            if (discord_art_thread_.joinable()) discord_art_thread_.join();
            discord_art_active_.store(false);
            const std::string curkey = discord_artist_ + "\t" + discord_track_;
            if (forkey == curkey) {
                if (!url.empty()) {
                    discord_art_cache_key_ = forkey;
                    discord_art_cache_url_ = url;
                    std::string sta = discord_album_.empty() ? discord_artist_
                                    : (discord_artist_ + " - " + discord_album_);
                    discord_.setActivity(discord_track_, sta, discord_start_, url, "RE-MOCT");
                } else if (audio_.streamMode()) {
                    // Radio lookup came back empty for the still-current track: remember
                    // the miss (time-bounded - a transient failure self-heals after the
                    // TTL) so the same song returning soon keeps the logo without
                    // re-hitting iTunes/Deezer. Logo is already on screen.
                    discord_art_neg_.add(forkey, port::tickMs());
                }
            } else if (!audio_.streamMode() && !discord_album_.empty() && !isPlayingPodcast()) {
                // The finished lookup was for a since-skipped track - retry for the
                // one we actually landed on (unless already cached). Covers file+cd.
                // Skipped for an episode: its art is the RSS URL, never a tag lookup, so
                // a stale music lookup landing mid-episode must not start a new one.
                if (!(curkey == discord_art_cache_key_ && !discord_art_cache_url_.empty()))
                    startDiscordArtLookup(discord_artist_, discord_album_, curkey);
            }
        }
    }

    // Nobody to scrobble to: the card and Discord above were all there was to do.
    // Without this a listener with no account would be told that a disc is not
    // scrobbled, and the log would name scrobbles that are never sent.
    if (config_.lastfm_session.empty() && config_.listenbrainz_token.empty())
        return;

    // Podcasts are not music: a playing episode never reaches the scrobbler. The OS
    // now-playing card + Discord above publish it with the show's RSS art (handled via
    // isPlayingPodcast above); only the Last.fm/ListenBrainz path below is skipped (the
    // scrobble code itself is untouched - it is simply never invoked, like other
    // non-music sources). This is the load-bearing exclusion point, via the one predicate.
    if (isPlayingPodcast())
        return;
    // An unmatched CD publishes to the card/Discord above but never scrobbles:
    // "CD Track NN" is a slot number, not a song identity. Same exclusion the
    // old empty-fields trick provided, now explicit (the fields carry real
    // display values for the card these days).
    if (cd_unmatched)
        return;
    // Q3: THE MEDIUM WAS ASSUMED, SO NOTHING PERMANENT LEAVES. The rows above
    // were titled from a disc the program fell back to, not one it identified,
    // and the screen says so in red. A scrobble carries no such warning and
    // cannot be taken back - the wrong ones from this exact cause are in a real
    // listening history now.
    //
    // Deliberately BELOW publishMedia and the Discord block: those two show what
    // the screen shows and replace themselves on the next track, so suppressing
    // them would be a worse lie than showing the same guess. This is the same
    // line cd_unmatched draws one statement above, for the same reason.
    //
    // A release the user picked BY HAND is not caught here and is not meant to
    // be: its tracklist is trusted on his say-so, which is the workaround he
    // relies on when the disc ID matches badly.
    if (audio_.cdMode() && cd_identity_assumed_) {
        const int tn = audio_.cdCurrentTrack();
        if (tn != scrob_assumed_said_for_) {
            scrob_assumed_said_for_ = tn;   // once per track, not once per tick
            // A toast, not mb_status_: the ambiguity note already occupies that
            // line with the CAUSE, and this is the consequence. Overwriting the
            // explanation with its own result would lose the more useful half.
            showTrackToast("Not scrobbling: this disc is assumed, not confirmed",
                           "F5 to choose which disc", "");
        }
        return;
    }

    const std::string& k  = config_.lastfm_key;
    const std::string& s  = config_.lastfm_secret;
    const std::string& sk = config_.lastfm_session;

    // New track? -> reset state + send now-playing in the background.
    // Compare on canonical identity, not the raw string: iHeart relabels the same
    // song mid-play (featured artist hops fields / spacing changes), which would
    // otherwise reset the timer, re-send now-playing, and risk a duplicate scrobble.
    // A relabel keeps the FIRST-seen (usually cleaner) strings and the original timer.
    std::string normid = normTrackId(artist, track);
    bool same_track = !scrob_normid_.empty() && normid == scrob_normid_;
    if (!same_track && (artist != scrob_artist_ || track != scrob_track_)) {
        scrob_artist_ = artist; scrob_track_ = track; scrob_album_ = album;
        scrob_normid_ = normid;
        scrob_start_  = (long)std::time(nullptr);
        scrob_done_   = false;
        if (!looksLikeRealTrack(artist, track) || (is_radio && (hasDamagedText(artist) || hasDamagedText(track)))) {   // ad/station junk -> skip both services
            sclog("skip now-playing (junk): %s - %s", artist.c_str(), track.c_str());
            return;
        }
        sclog("now-playing: %s - %s (radio=%d dur=%d)", artist.c_str(), track.c_str(), (int)is_radio, dur);
        if (!sk.empty())
            std::thread([=]{ LastFm::updateNowPlaying(k, s, sk, artist, track, album); }).detach();
        if (!config_.listenbrainz_token.empty()) {
            std::string lbtok = config_.listenbrainz_token;
            std::thread([=]{ ListenBrainz::playingNow(lbtok, artist, track, album); }).detach();
        }
        return;
    }

    if (scrob_done_) return;

    // Scrobble threshold: >30s track, played >=50% or 4min (files);
    // radio has no known duration, so use a conservative 90s of listening.
    long elapsed = (long)std::time(nullptr) - scrob_start_;
    bool ready = false;
    if (is_radio) {
        ready = (elapsed >= 90);
    } else if (dur > 30) {
        int threshold = dur / 2;
        if (threshold > 240) threshold = 240;
        ready = (pos >= threshold);
    }
    if (ready) {
        scrob_done_ = true;
        if (!looksLikeRealTrack(artist, track) || (is_radio && (hasDamagedText(artist) || hasDamagedText(track)))) {   // ad/station junk -> skip both services
            sclog("skip scrobble (junk): %s - %s", artist.c_str(), track.c_str());
            return;
        }
        sclog("scrobble: %s - %s (elapsed=%ld pos=%d dur=%d)", artist.c_str(), track.c_str(), elapsed, pos, dur);
        long ts = scrob_start_;
        bool chosen = !is_radio;          // radio: chosenByUser=0
        std::string a = artist, t = track, al = album;
        if (!sk.empty())
            std::thread([=]{ LastFm::scrobble(k, s, sk, a, t, ts, chosen, al); }).detach();
        if (!config_.listenbrainz_token.empty()) {
            std::string lbtok = config_.listenbrainz_token;
            std::thread([=]{ ListenBrainz::submitSingle(lbtok, a, t, ts, al); }).detach();
        }
    }
}

void UIManager::startLastfmPoll(const std::string& token) {
    // Portable since slice 2 (getSession = seam HTTP + vendored MD5).
    if (lf_poll_active_.exchange(true)) return;        // already polling
    lf_poll_done_.store(false);
    if (lf_poll_thread_.joinable()) lf_poll_thread_.join();
    std::string key = config_.lastfm_key, secret = config_.lastfm_secret, tok = token;
    lf_poll_thread_ = std::thread([this, key, secret, tok]() {
        // Retry getSession for ~60s; the worker NEVER touches config_ - it only
        // drops the result into guarded slots for the UI thread to commit.
        for (int attempt = 0; attempt < 20 && lf_poll_active_.load(); ++attempt) {
            for (int w = 0; w < 30 && lf_poll_active_.load(); ++w)   // ~3s, responsive
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (!lf_poll_active_.load()) break;
            std::string sk, user;
            if (LastFm::getSession(key, secret, tok, sk, user) && !sk.empty()) {
                std::lock_guard<std::mutex> lk(lf_poll_mtx_);
                lf_poll_session_ = sk;
                lf_poll_user_    = user;
                lf_poll_done_.store(true);
                break;
            }
        }
        lf_poll_active_.store(false);
    });
}

void UIManager::startListenBrainzValidate(const std::string& token) {
    // Portable since slice 2 (validate-token = seam HTTP, no signing).
    if (lb_validate_active_.exchange(true)) return;     // one validation already in flight
    lb_validate_done_.store(false);
    if (lb_validate_thread_.joinable()) lb_validate_thread_.join();
    std::string tok = token;
    lb_validate_thread_ = std::thread([this, tok]() {
        // Network call lives entirely off the UI thread; the worker NEVER touches
        // config_ - it drops the result into guarded slots for the UI thread to commit.
        std::string user;
        bool ok = ListenBrainz::validateToken(tok, user);
        {
            std::lock_guard<std::mutex> lk(lb_validate_mtx_);
            lb_validate_token_ = tok;
            lb_validate_user_  = ok ? user : std::string();
            lb_validate_ok_    = ok;
        }
        lb_validate_done_.store(true);
        lb_validate_active_.store(false);
    });
}

// Fire-and-forget browser launcher, factored from lastfmBeginAuth so the Last.fm auth
// flow and the Podcast Index signup link share ONE call and ONE platform split (no
// second launcher). Behaviour for the Last.fm URL is byte-identical to the prior
// inline call. URLs used here are https with no shell-hostile characters.
void UIManager::openUrlInBrowser(const std::string& url) {
    if (url.empty()) return;
#ifdef _WIN32
    ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
    (void)std::system(("xdg-open '" + url + "' >/dev/null 2>&1 &").c_str());
#endif
}

void UIManager::lastfmBeginAuth() {
    std::string token, url;
    if (LastFm::requestToken(config_.lastfm_key, config_.lastfm_secret, token, url)) {
        config_.lastfm_pending = token;   // persisted so it survives an app restart
        config_.save();
        sclog("beginAuth: token acquired, browser opened, auto-poll started");
        openUrlInBrowser(url);
        startLastfmPoll(token);           // auto-complete after you click allow
        showTrackToast("Last.fm: approve in browser - finishes automatically", "", "");
    } else {
        sclog("beginAuth: requestToken FAILED");
        showTrackToast("Last.fm: token request failed", "", "");
    }
}

// Every key while a tag is being edited. Letters are text here, whatever they do
// elsewhere: i, j, k and v could not be typed until 1.6.4 (found and first fixed by
// Ron Moore, PR #95).
void UIManager::handleTagEditInput(int ch) {
    std::string& v = tag_edit_values_[tag_edit_field_];
    auto toField = [&](int f) {
        if (f < 0 || f > 4) return;
        tag_edit_field_  = f;
        tag_edit_cursor_ = (int)tag_edit_values_[f].size();
    };
    switch (ch) {
        case 27:  // Esc - cancel
            tag_edit_mode_ = false;
            break;
        case '\n': case KEY_ENTER: case '\r':  // Enter - save
            if (!saveTagEdits()) {
                // Write refused (file locked/read-only). Exit edit mode anyway -
                // staying would trap the user (s = stop isn't reachable from
                // inside edit mode). Warn persistently; the display title was NOT
                // updated, so the UI still shows the unchanged disk.
                warn_msg_ = "Tag save failed - file locked or read-only";
                warn_msg_ticks_ = 0;
            }
            tag_edit_mode_ = false;
            break;
        case KEY_UP:    toField(tag_edit_field_ - 1); break;
        case KEY_DOWN:  toField(tag_edit_field_ + 1); break;
        case KEY_LEFT:  textin::left (v, tag_edit_cursor_); break;
        case KEY_RIGHT: textin::right(v, tag_edit_cursor_); break;
        case KEY_HOME:  tag_edit_cursor_ = 0; break;
        case KEY_END:   tag_edit_cursor_ = (int)v.size(); break;
        case KEY_DC:    textin::del(v, tag_edit_cursor_); break;
        case KEY_BACKSPACE: case 127: case 8:
            textin::backspace(v, tag_edit_cursor_);
            break;
        default:
            textin::insert(v, tag_edit_cursor_, text_keys_.feed(ch));
            break;
    }
    redraw_needed_.store(true);
}

void UIManager::takeRipWords() {
    if (!rip_said_new_.exchange(false)) return;
    std::lock_guard<std::mutex> lk(rip_said_mutex_);
    rip_status_    = rip_said_;
    rip_msg_ticks_ = 0;
    rip_hold_      = rip_said_problem_;
    rip_problem_   = rip_said_problem_ ? rip_said_ : std::string();
    redraw_needed_.store(true);
}

// Where the disc that plays could not be read there is silence. That is said once for each
// track, and written down as it grows.
void UIManager::tellUnreadSectors() {
    const std::uint32_t n = audio_.cdMode() ? audio_.cdSource().unreadSectors() : 0;
    if (n < cd_unread_said_ || n == 0) cd_unread_logged_ = 0;
    const bool first = n > 0 && cd_unread_logged_ == 0;
    if (first || n >= 2 * cd_unread_logged_ + 1) {
        if (n > 0) Log::writef("cd", "track %d: %u unreadable sectors so far, silence instead", audio_.cdCurrentTrack(), (unsigned)n);
        cd_unread_logged_ = n;
    }
    cd_unread_said_ = n;
    if (!first) return;
    status_msg_        = "CD track " + std::to_string(audio_.cdCurrentTrack()) + ": some of it can not be read, silence instead";
    status_msg_ticks_  = 0;
    status_msg_yellow_ = true;
    redraw_needed_.store(true);
}

// Another player had saved a playlist of its own when this one (or the one before it)
// saved: that list was not thrown away, and this says where it is.
void UIManager::tellDisplacedPlaylist() {
    if (config_.displaced_playlist.empty()) return;
    const std::string file = std::move(config_.displaced_playlist);
    config_.displaced_playlist.clear();
    Log::writef("config", "playlist changed by two players, the other one is kept: %s", file.c_str());
    const std::size_t cut = file.find_last_of("/\\");
    status_msg_        = foldForDisplay("Playlist changed by two players, the other one is kept in the settings folder: "
                                        + (cut == std::string::npos ? file : file.substr(cut + 1)));
    status_msg_ticks_  = 0;
    status_msg_yellow_ = true;
    redraw_needed_.store(true);
}

void UIManager::handleInput(int ch) {
    rip_hold_ = false;             // somebody is here and has seen it
    // slice 6: overlay input is common. The RipConfirm modal (^Y) is live on Linux;
    // both MB modals are live on Linux now (^F is no longer gated).
    if (ui_overlay_ == UIOverlay::MBSearch) { handleMBSearchInput(ch); return; }
    if (ui_overlay_ == UIOverlay::MBPick)   { handleMBPickInput(ch);   return; }
    if (ui_overlay_ == UIOverlay::ArtPick)  { handleArtPickInput(ch);  return; }
    // ── Podcast Index first-use credentials modal (slice 6): [S] open the signup page,
    // [E] enter key+secret now (chains to the input bar), [Esc]/[C] cancel (nothing set).
    if (ui_overlay_ == UIOverlay::PodcastIndexCreds) {
        if (ch == 's' || ch == 'S') {
            openUrlInBrowser("https://api.podcastindex.org/signup");
            return;   // leave the modal up so they can then pick [E]
        }
        if (ch == 'e' || ch == 'E') {
            ui_overlay_ = UIOverlay::None;
            openInputBar(InputMode::PodcastIndexKey, "");
            return;
        }
        if (ch == 27 || ch == 'c' || ch == 'C') {   // Esc / C
            ui_overlay_ = UIOverlay::None;
            redraw_needed_.store(true);
            return;
        }
        return;   // modal captures all other keys
    }
    // ── Podcast play-conflict popup: a DIFFERENT episode is downloading and the user
    // pressed play. [W] wait (queue it to play next) / [P] play now (interrupt the
    // active download, which restarts later) / [Esc] cancel.
    if (ui_overlay_ == UIOverlay::LibraryRoot) {
        if (ch == 'y' || ch == 'Y') {
            ui_overlay_ = UIOverlay::None;
            if (lib_root_removing_) removeLibraryRoot(lib_root_candidate_);
            else                    addLibraryRoot(lib_root_candidate_);
            lib_root_candidate_.clear();
            redraw_needed_.store(true);
            return;
        }
        if (ch == 27 || ch == 'n' || ch == 'N') {
            ui_overlay_ = UIOverlay::None;
            lib_root_candidate_.clear();
            redraw_needed_.store(true);
            return;
        }
        return;                              // modal: swallow everything else
    }
    if (ui_overlay_ == UIOverlay::PodcastPlayConflict) {
        int idx = podcast_conflict_index_;
        if (ch == 'w' || ch == 'W') {
            ui_overlay_ = UIOverlay::None;
            podcast_conflict_index_ = -1;
            if (idx >= 0) enqueueEpisodeDownload(idx, /*play_when_done=*/true, /*front=*/true);
            redraw_needed_.store(true);
            return;
        }
        if (ch == 'p' || ch == 'P') {
            ui_overlay_ = UIOverlay::None;
            podcast_conflict_index_ = -1;
            if (idx >= 0 && idx < (int)podcast_episodes_.size()) {
                const PodcastEpisode& ep = podcast_episodes_[(size_t)idx];
                if (!ep.audio_url.empty()) {
                    PodcastQueueItem target;
                    target.url = ep.audio_url;
                    target.dest = episodeCachePath(podcast_feed_url_, ep);
                    target.id = podcastEpisodeId(ep);
                    target.title = ep.title.empty() ? target.id : ep.title;
                    target.play_when_done = true;
                    // Re-queue the interrupted transfer to resume AFTER the target, then
                    // put the target at the very front and abort the active download. The
                    // cancel is picked up by pollPodcastDownload, which pumps the target.
                    podcast_queue_.push_front(podcast_dl_item_);
                    podcast_queue_.push_front(target);
                    std::atomic_ref<std::int32_t>(podcast_dl_cancel_).store(1);
                }
            }
            redraw_needed_.store(true);
            return;
        }
        if (ch == 27 || ch == 'n' || ch == 'N') {   // Esc / no -> do nothing
            ui_overlay_ = UIOverlay::None;
            podcast_conflict_index_ = -1;
            redraw_needed_.store(true);
            return;
        }
        return;   // swallow other keys while the popup is up
    }
    // ── [Rec] panel (stream-record R2) - intercepts all input when active ──
    // The rip modal's structural disambiguation, minus its empty-selection
    // guard (a single-select radio always has exactly one format chosen):
    // N/Esc first (close always works; recording continues), then the
    // recording-view keys, then settings keys, then start.
    if (ui_overlay_ == UIOverlay::RecPanel) {
        auto& rec = audio_.streamRecorder();
        if (ch == 'n' || ch == 'N' || ch == 27) {
            ui_overlay_ = UIOverlay::None;      // close; [REC] badge carries state
            redraw_needed_.store(true);
            return;
        }
        if (rec.recording()) {
            if (ch == 'x' || ch == 'X') {
                audio_.endRecording();          // finalizes the in-flight cut
                                                // + clears the drain signal
                // Session-end summary: the ads-skipped count rides the toast -
                // the Discard trust surface survives past the live panel.
                std::string sum = std::to_string(rec.cuts().size() -
                                                 (size_t)rec.adsSkipped()) + " cut(s) saved";
                if (int sk = rec.adsSkipped(); sk > 0)
                    sum += ", " + std::to_string(sk) + " ad(s) skipped";
                showTrackToast("Recording stopped", sum, "");
                redraw_needed_.store(true);     // panel flips to settings view
            }
            return;                             // settings keys inert while recording
        }
        if (ch == '1') { rec_fmt_ = RipFormat::Opus; rec_copy_ = false; redraw_needed_.store(true); return; }
        if (ch == '2') { rec_fmt_ = RipFormat::Mp3;  rec_copy_ = false; redraw_needed_.store(true); return; }
        if (ch == '3') { rec_fmt_ = RipFormat::M4a;  rec_copy_ = false; redraw_needed_.store(true); return; }
        if (ch == '4') {   // Copy (slice B): selectable only when the plugin has the tee
            if (audio_.recordingCopySupported()) rec_copy_ = true;
            redraw_needed_.store(true);
            return;
        }
        // encoder-bitrate-mode: per-row quality editor for the REC fields.
        // Up/Down focus over Opus(0)/MP3(1)/M4A(2)/Copy(3); Left/Right cycle the
        // focused row's axis; [M] flips its mode. The Copy row has no axis (inert).
        if (ch == KEY_UP || ch == KEY_DOWN) {
            rec_focus_ += (ch == KEY_DOWN) ? 1 : -1;
            if (rec_focus_ < 0) rec_focus_ = 3;
            if (rec_focus_ > 3) rec_focus_ = 0;
            redraw_needed_.store(true);
            return;
        }
        if (ch == KEY_LEFT || ch == KEY_RIGHT) {
            int dir = (ch == KEY_RIGHT) ? 1 : -1;
            if (rec_focus_ == 0) {                      // Opus: bitrate only
                config_.rec_opus_bitrate = cycleBitrate(config_.rec_opus_bitrate, dir);
            } else if (rec_focus_ == 1) {               // MP3: V-scale or CBR bitrate
                if (config_.rec_mp3_cbr)
                    config_.rec_mp3_cbr_bitrate = cycleBitrate(config_.rec_mp3_cbr_bitrate, dir);
                else
                    config_.rec_mp3 = cycleMp3Vbr(config_.rec_mp3, dir);
            } else if (rec_focus_ == 2) {               // M4A: VBR ladder or CBR bitrate
                if (config_.rec_aac_vbr)
                    config_.rec_aac_vbr_level = cycleAacVbr(config_.rec_aac_vbr_level, dir);
                else
                    config_.rec_aac_cbr_bitrate = cycleBitrate(config_.rec_aac_cbr_bitrate, dir);
            }
            redraw_needed_.store(true);
            return;
        }
        if (ch == 'm' || ch == 'M') {
            if (rec_focus_ == 0)      config_.rec_opus_vbr = !config_.rec_opus_vbr;
            else if (rec_focus_ == 1) config_.rec_mp3_cbr  = !config_.rec_mp3_cbr;
            else if (rec_focus_ == 2) config_.rec_aac_vbr  = !config_.rec_aac_vbr;
            redraw_needed_.store(true);
            return;
        }
        if (ch == 's' || ch == 'S') {
            rec_split_on_ = !rec_split_on_;
            redraw_needed_.store(true);
            return;
        }
        if (ch == 't' || ch == 'T') {   // split-trim: edit the hold (ms)
            ui_overlay_ = UIOverlay::None;
            openInputBar(InputMode::RecOffset, std::to_string(rec_offset_ms_));
            return;
        }
        if (ch == 'a' || ch == 'A') {   // ad-aware: Save <-> Discard
            rec_ads_discard_ = !rec_ads_discard_;
            redraw_needed_.store(true);
            return;
        }
        if (ch == 'd' || ch == 'D') {
            // The goto bar and an overlay don't compose (drawGotoBar returns
            // early) - close the panel, prompt, reopen on submit.
            ui_overlay_ = UIOverlay::None;
            openInputBar(InputMode::RecDir,
                         rec_dir_.empty() ? CDRipper::recordingsDir() : rec_dir_);
            return;
        }
        if (ch == 'r' || ch == 'R' || ch == '\n' || ch == '\r' || ch == KEY_ENTER) {
            if (!audio_.streamMode()) {         // stream died while the panel was open
                ui_overlay_ = UIOverlay::None;
                showTrackToast("Stream recording", "Start a stream first (Ctrl+U)", "");
                redraw_needed_.store(true);
                return;
            }
            if (rec_copy_ && audio_.recordingCopySupported() && audio_.streamEncodedCaps() == REMOCT_CODEC_OTHER) {
                showTrackToast("Recording", "Copy is not possible with this station's format, choose Opus, MP3 or M4A", "");
                redraw_needed_.store(true);
                return;
            }
            RecOptions opt;
            opt.formats         = { rec_fmt_ };
            // encoder-bitrate-mode: recording reads its OWN quality set (rec_*),
            // independent of the rip knobs, so radio can be right-sized.
            opt.mp3_vbr_q       = parseMp3VbrQ(config_.rec_mp3);
            opt.mp3_cbr         = config_.rec_mp3_cbr;
            opt.mp3_cbr_bitrate = std::clamp(config_.rec_mp3_cbr_bitrate, 6000, 510000);
            opt.opus_bitrate    = std::clamp(config_.rec_opus_bitrate, 6000, 510000);
            opt.opus_vbr        = config_.rec_opus_vbr;
            opt.aac_vbr         = config_.rec_aac_vbr;
            opt.aac_vbr_level   = std::clamp(config_.rec_aac_vbr_level, 1, 5);
            opt.aac_cbr_bitrate = std::clamp(config_.rec_aac_cbr_bitrate, 6000, 510000);
            opt.split_on_meta   = rec_split_on_;
            opt.split_offset_ms = rec_offset_ms_;
            opt.ads_discard     = rec_ads_discard_;
            // Copy (slice B): the wrapper wires the pull + arms the tee; the
            // selection can only be true when the capability probe passed,
            // but a plugin swap mid-session falls back honestly here.
            opt.copy_mode       = rec_copy_ && audio_.recordingCopySupported();
            std::string st = stationLabel(audio_.streamUrl());
            if (st.rfind("RADIO: ", 0) == 0) st = st.substr(7);
            // abi-cluster: start through the wrapper so the keep-draining
            // signal travels with the recorder lifecycle.
            if (audio_.beginRecording(opt, st, rec_dir_.empty() ? CDRipper::recordingsDir()
                                                                : rec_dir_))
                rec.onTitle(audio_.streamNowPlaying());   // seed the first label
            else
                showTrackToast("Recording failed", rec.lastError(), "");
            redraw_needed_.store(true);         // panel flips to recording view
            return;
        }
        return;   // swallow everything else - the overlay is modal
    }
    // ── batch-r128: the ^O tag/force prompt intercepts until answered ────────
    if (rgscan_prompt_) {
        if (ch == '\n' || ch == '\r' || ch == KEY_ENTER || ch == 'f' || ch == 'F') {
            const bool force = (ch == 'f' || ch == 'F');
            rgscan_prompt_ = false;
            if (gain_scan_.start(rgscan_dir_, force)) {
                rip_status_ = std::string("ReplayGain scan started") +
                              (force ? " (force re-tag)" : "") + "...";
            } else {
                rip_status_ = "ReplayGain scan: could not read the folder.";
            }
            rip_msg_ticks_ = 0;
            redraw_needed_.store(true);
            return;
        }
        if (ch == 27) {
            rgscan_prompt_ = false;
            rip_status_.clear();
            redraw_needed_.store(true);
            return;
        }
        rip_msg_ticks_ = 0;   // keep the prompt line alive while undecided
        return;               // modal until answered
    }
    // ── Rip mode selection modal - intercepts all input when active ─────────
    // Input disambiguation is STRUCTURAL (rip-format-select): N/Esc first
    // (cancel always works), digits toggle and return inside their own case
    // (can never commit), letters carry the empty-selection guard (can never
    // toggle, and commit is inert - not "commits with empty list" - while
    // nothing is checked; the dimmed rows + red hint explain why).
    if (ui_overlay_ == UIOverlay::RipConfirm) {
        // Cancel - always allowed, selection state irrelevant.
        if (ch == 'n' || ch == 'N' || ch == 27) {
            ui_overlay_ = UIOverlay::None;
            redraw_needed_.store(true);
            return;
        }
        // [P] picture - the cover-art picker. NO GLOBAL KEY IS CONSUMED: art only
        // exists in the context of a rip, and this modal is already the
        // review-before-writing screen. Changing art changes ART - the release,
        // the titles, the disc number and the folder name all stay as they are.
        //
        // WAS [A], WHICH WAS A COLLISION AND SHIPPED. [A] is AccurateRip, the
        // mode used most, and it predates this by many versions - and because
        // this test sat ABOVE the mode switch and returned, AccurateRip was not
        // merely shadowed, it was UNREACHABLE from the modal. `P` is free on this
        // screen and deliberately not adjacent to `c`, `y` or `b`: all three
        // start a rip, so a mis-hit beside them writes files.
        if (ch == 'p' || ch == 'P') {
            openArtPicker();
            return;
        }
        // [F5] reopen the release picker without leaving this screen. The art
        // preview is what tells you the release is wrong - a box front instead of
        // the album's own cover - so the fix belongs on the same screen that
        // showed you the problem, not three keystrokes away through a cancel.
        //
        // The modal's `default: return` swallows every unhandled key, so this
        // would never have reached the global F5 on its own.
        if (ch == KEY_F(5)) {
            reopenPicker(UIOverlay::RipConfirm);
            return;
        }
        // Digit toggles: '1'..'0'+kRipFormatCount flip a row and stay open.
        if (ch > '0' && ch <= '0' + kRipFormatCount) {
            RipFormat f = kRipFormats[ch - '1'].id;
            auto it = std::find(rip_sel_.begin(), rip_sel_.end(), f);
            if (it != rip_sel_.end()) rip_sel_.erase(it);
            else                      rip_sel_.push_back(f);
            redraw_needed_.store(true);
            return;
        }
        // encoder-bitrate-mode: per-row quality editor. Up/Down move the focus
        // cursor; Left/Right cycle the focused row's active axis; [M] flips its
        // CBR/VBR mode. Inert on FLAC/WAV/WavPack (no bitrate axis).
        if (ch == KEY_UP || ch == KEY_DOWN) {
            rip_focus_ += (ch == KEY_DOWN) ? 1 : -1;
            if (rip_focus_ < 0)                 rip_focus_ = kRipFormatCount - 1;
            if (rip_focus_ >= kRipFormatCount)  rip_focus_ = 0;
            redraw_needed_.store(true);
            return;
        }
        if (ch == KEY_LEFT || ch == KEY_RIGHT) {
            int dir = (ch == KEY_RIGHT) ? 1 : -1;
            switch (kRipFormats[rip_focus_].id) {
                case RipFormat::Mp3:
                    if (config_.mp3_cbr)
                        config_.mp3_cbr_bitrate = cycleBitrate(config_.mp3_cbr_bitrate, dir);
                    else
                        config_.mp3 = cycleMp3Vbr(config_.mp3, dir);
                    redraw_needed_.store(true);
                    break;
                case RipFormat::Opus:
                    config_.opus_bitrate = cycleBitrate(config_.opus_bitrate, dir);
                    redraw_needed_.store(true);
                    break;
                case RipFormat::M4a:
                    if (config_.aac_vbr)
                        config_.aac_vbr_level = cycleAacVbr(config_.aac_vbr_level, dir);
                    else
                        config_.aac_cbr_bitrate = cycleBitrate(config_.aac_cbr_bitrate, dir);
                    redraw_needed_.store(true);
                    break;
                default: break;   // no axis on the lossless rows
            }
            return;
        }
        if (ch == 'm' || ch == 'M') {
            switch (kRipFormats[rip_focus_].id) {
                case RipFormat::Mp3:  config_.mp3_cbr  = !config_.mp3_cbr;  redraw_needed_.store(true); break;
                case RipFormat::Opus: config_.opus_vbr = !config_.opus_vbr; redraw_needed_.store(true); break;
                case RipFormat::M4a:  config_.aac_vbr  = !config_.aac_vbr;  redraw_needed_.store(true); break;
                default: break;
            }
            return;
        }
        RipMode chosen = RipMode::None;
        switch (ch) {
            case 'a': case 'A': chosen = RipMode::AccurateRip; break;
            case 'c': case 'C': chosen = RipMode::CUETools;    break;
            case 'y': case 'Y': chosen = RipMode::Local;       break;
            case 'b': case 'B': chosen = RipMode::LocalVerify; break;
            default: return;  // ignore everything else
        }
        if (rip_sel_.empty()) {           // commit keys inert at zero selected
            redraw_needed_.store(true);
            return;
        }
        // CD-S3, paying CD-S2's deferred debt: [C] is unavailable while the
        // selection is partial. CTDB is ONE CRC32 over the whole disc's audio and
        // has no partial form. CD-S2 already refuses the combination inside
        // start(); this makes it UNSELECTABLE, so that refusal stays a backstop
        // rather than something a user ever meets. Inert exactly like the
        // zero-format case above - the row is drawn unavailable, so a keypress
        // that cannot work simply does nothing.
        if (chosen == RipMode::CUETools && cdSelectionIsPartial()) {
            redraw_needed_.store(true);
            return;
        }
        ui_overlay_ = UIOverlay::None;
        // The question may have stood on the screen for a while: is it still this disc?
        if (!discThere()) return;
        const CdDeck::Disc cd = deck_.disc();
        const auto& tracks = cd.tracks;
        MBRelease rel;
        std::string out_dir;
        {
            std::lock_guard<std::mutex> lk(mb_mutex_);
            rel = mb_release_;
            // P4: the COMPLETE path, "Disc N" included, so this status line and
            // the confirm modal name the folder the rip actually writes to. The
            // pick comes from `tracks` - the same vector start() is handed two
            // statements down - so the worker cannot resolve a different disc.
            out_dir = CDRipper::buildOutputDir(rel, resolvedPick(rel, (int)tracks.size()).disc);
        }
        rip_status_    = "Initializing rip...  Output: " + out_dir;
        rip_msg_ticks_ = 0;
        redraw_needed_.store(true);
        // Build the rip request: selection normalized to TABLE order (the
        // fan-out sequence must not depend on toggle history - default set
        // always rips FLAC-then-MP3, byte-identical to pre-selection), plus
        // the config-fed quality values (defaults == the old literals).
        RipOptions opt;
        opt.formats.clear();
        for (const auto& r : kRipFormats)
            if (std::find(rip_sel_.begin(), rip_sel_.end(), r.id) != rip_sel_.end())
                opt.formats.push_back(r.id);
        opt.flac_level   = std::clamp(config_.flac_level, 0, 8);
        opt.mp3_vbr_q    = parseMp3VbrQ(config_.mp3);
        opt.mp3_cbr      = config_.mp3_cbr;
        opt.mp3_cbr_bitrate = std::clamp(config_.mp3_cbr_bitrate, 6000, 510000);
        opt.opus_bitrate = std::clamp(config_.opus_bitrate, 6000, 510000);
        opt.opus_vbr     = config_.opus_vbr;
        opt.wavpack_mode = config_.wavpack_mode == "fast"      ? 0
                         : config_.wavpack_mode == "high"      ? 2
                         : config_.wavpack_mode == "very_high" ? 3 : 1;
        opt.aac_vbr      = config_.aac_vbr;
        opt.aac_vbr_level = std::clamp(config_.aac_vbr_level, 1, 5);
        opt.aac_cbr_bitrate = std::clamp(config_.aac_cbr_bitrate, 6000, 510000);
        // CD-S3: hand the marked rows to the engine as TOC INDICES. `tracks` is
        // always the FULL TOC - CD-S1's whole point - and the selection rides
        // alongside it. An empty set maps to an empty vector, which is byte-for-byte
        // today's call.
        //
        // The mapping LOOKS THE NUMBER UP in the TOC; it never computes num-1.
        // A track's number is not its index on a disc with a data track or
        // non-contiguous numbering, and that is the same class as CD-S1's finding
        // (5) - correct on the common disc, silently wrong on the one that matters.
        std::vector<int> toc_numbers;
        toc_numbers.reserve(tracks.size());
        for (const auto& t : tracks) toc_numbers.push_back(t.number);
        const auto sel = cdsel::toTocIndices(cd_sel_.list(), cd.drive, toc_numbers);
        // Nothing marked at all is the whole disc; the hidden track marked on
        // its own is NOT - it means no numbered track was asked for. Both hand
        // start() an empty toc_indices, so the bool is what tells them apart.
        if (cdsel::selectsNothing(sel) && cd_sel_.size() > 0) {
            rip_status_ = "Rip: nothing on this disc was selected";
            rip_msg_ticks_ = 0;
            return;
        }
        if (sel.unresolved > 0) {
            // Expected to be impossible: the rows were marked off this very
            // playlist. Said out loud rather than dropped, because a silent drop
            // here throws away tracks somebody asked for. It is also where an
            // HTOA row would land once one exists.
            rip_status_ = "Rip: " + std::to_string(sel.unresolved)
                        + " marked row(s) matched no track on this disc and were skipped";
            rip_msg_ticks_ = 0;
        }
        int disc_override = 0;
        { std::lock_guard<std::mutex> lk(mb_mutex_); disc_override = mb_disc_override_; }
        // The art in force - automatic or chosen - goes to the ripper, so the
        // worker embeds and writes THESE bytes instead of re-fetching a front
        // cover and quietly overriding the choice. Empty = it fetches as before.
        cd_ripper_.setArtOverride(rip_art_bytes_);
        // The ripper needs the drive for itself. If this disc plays, it stops here; the
        // playlist, or a station, goes on.
        if (audio_.cdMode() && audio_.cdSource().driveLetter() == cd.drive) {
            audio_.stop();
            audio_.clearTrackEnd();
        }
        rip_drive_      = cd.drive;
        rip_disc_id_    = cd.id;
        rip_tracks_     = cd.tracks;
        rip_hidden_sec_ = cd.hidden_sec;
        cd_ripper_.start({ cd.drive, cd.model, cd.read_offset, cd.leadout_frame, cd.data_frames }, tracks, out_dir, rel, chosen, std::move(opt),
            [this](const RipProgress& p) {
                { std::lock_guard<std::mutex> lk(rip_said_mutex_); rip_said_ = p.status_msg; rip_said_problem_ = p.problem; }
                rip_said_new_.store(true);
            }, sel.toc_indices, sel.htoa, disc_override);
        cd_sel_.clear();   // consumed, mirroring how marked_ is cleared after a convert
        return;
    }

    // ── Convert scope chooser (convert-core) ────────────────────────────────
    if (ui_overlay_ == UIOverlay::CdAdd)     { handleCdAddInput(ch);     return; }
    if (ui_overlay_ == UIOverlay::CdReplace) { handleCdReplaceInput(ch); return; }
    if (ui_overlay_ == UIOverlay::ConvertScope) {
        if (ch == 'n' || ch == 'N' || ch == 27) {
            ui_overlay_ = UIOverlay::None; redraw_needed_.store(true); return;
        }
        if (ch == '1' && !convert_single_.empty()) {
            convert_scope_ = 1; convert_focus_ = 0;
            ui_overlay_ = UIOverlay::ConvertConfirm; redraw_needed_.store(true); return;
        }
        if (ch == '2' && !convert_src_dir_.empty()) {
            convert_scope_ = 2; convert_focus_ = 0;
            ui_overlay_ = UIOverlay::ConvertConfirm; redraw_needed_.store(true); return;
        }
        if (ch == '3' && !marked_.empty()) {
            convert_scope_ = 3; convert_focus_ = 0;
            ui_overlay_ = UIOverlay::ConvertConfirm; redraw_needed_.store(true); return;
        }
        if (ch == '4' && viewed().size() > 0) {   // audio transcode: live pane entries
            convert_scope_ = 4; convert_focus_ = 0;
            ui_overlay_ = UIOverlay::ConvertConfirm; redraw_needed_.store(true); return;
        }
        if (ch == '5' && !convert_pl_file_.empty()) {  // audio transcode: focused playlist file
            convert_scope_ = 5; convert_focus_ = 0;
            ui_overlay_ = UIOverlay::ConvertConfirm; redraw_needed_.store(true); return;
        }
        return;   // modal
    }

    // ── Shift+S reformat popup (playlist file under the browser cursor) ──────
    //    Reformat the focused playlist file into another container: pick a format
    //    (preview shows where it lands, auto-suffixed, never overwrites), or [S]
    //    to drop into the normal pane-save bar. Scratch-load keeps the live pane
    //    untouched; the serializers skip CD/stream entries.
    if (ui_overlay_ == UIOverlay::PlaylistFormat) {
        namespace fs = std::filesystem;
        static const char* kPlExts[] = { ".m3u8", ".pls", ".xspf" };
        if (ch == 'n' || ch == 'N' || ch == 27) {
            ui_overlay_ = UIOverlay::None; redraw_needed_.store(true); return;
        }
        if (ch == 's' || ch == 'S') {          // Save as... -> the normal pane save bar
            ui_overlay_ = UIOverlay::None; redraw_needed_.store(true);
            openInputBar(InputMode::SaveM3U, (fs::path(current_dir_) / "playlist.m3u").string());
            return;
        }
        if (ch >= '1' && ch <= '3') { plexp_focus_ = ch - '1'; redraw_needed_.store(true); return; }
        if (ch == KEY_UP || ch == KEY_DOWN) {
            plexp_focus_ = (plexp_focus_ + (ch == KEY_DOWN ? 1 : 2)) % 3;
            redraw_needed_.store(true); return;
        }
        if (ch == '\n' || ch == '\r' || ch == KEY_ENTER) {
            const std::string ext = kPlExts[plexp_focus_];
            fs::path dir = fs::path(plexp_src_).parent_path();
            std::string stem = fs::path(plexp_src_).stem().string();
            fs::path dst = dir / (stem + ext);
            for (int suf = 1; fs::exists(dst) && suf < 100; ++suf)      // never overwrite
                dst = dir / (stem + "-" + std::to_string(suf) + ext);
            PlaylistManager scratch;                                    // off the live pane by design
            int n = scratch.loadPlaylist(plexp_src_);
            bool ok = n > 0 && scratch.savePlaylist(dst.string());
            ui_overlay_ = UIOverlay::None; redraw_needed_.store(true);
            if (!ok)
                showTrackToast("Playlist", n == 0 ? "Nothing to reformat" : "Write failed", "");
            else
                showTrackToast("Playlist -> " + dst.filename().string(),
                               std::to_string(n) + (n == 1 ? " entry" : " entries"), "");
            return;
        }
        return;   // modal
    }

    // ── Convert target picker (convert-core): single-select output format +
    //    the per-row quality editor reusing EncoderQuality.h (the [Rec] shape).
    //    Quality edits the shared rip config fields (the brief's reuse). ────────
    if (ui_overlay_ == UIOverlay::ConvertConfirm) {
        if (ch == 'n' || ch == 'N' || ch == 27) {
            ui_overlay_ = UIOverlay::None; redraw_needed_.store(true); return;
        }
        if (ch > '0' && ch <= '0' + kRipFormatCount) {   // radio-select output format
            convert_fmt_ = kRipFormats[ch - '1'].id;
            convert_focus_ = ch - '1';
            redraw_needed_.store(true); return;
        }
        if (ch == KEY_UP || ch == KEY_DOWN) {
            convert_focus_ += (ch == KEY_DOWN) ? 1 : -1;
            if (convert_focus_ < 0)                convert_focus_ = kRipFormatCount - 1;
            if (convert_focus_ >= kRipFormatCount) convert_focus_ = 0;
            redraw_needed_.store(true); return;
        }
        if (ch == KEY_LEFT || ch == KEY_RIGHT) {
            int dir = (ch == KEY_RIGHT) ? 1 : -1;
            switch (kRipFormats[convert_focus_].id) {
                case RipFormat::Flac:
                    config_.flac_level = std::clamp(config_.flac_level + dir, 0, 8);
                    redraw_needed_.store(true); break;
                case RipFormat::Mp3:
                    if (config_.mp3_cbr)
                        config_.mp3_cbr_bitrate = cycleBitrate(config_.mp3_cbr_bitrate, dir);
                    else
                        config_.mp3 = cycleMp3Vbr(config_.mp3, dir);
                    redraw_needed_.store(true); break;
                case RipFormat::Opus:
                    config_.opus_bitrate = cycleBitrate(config_.opus_bitrate, dir);
                    redraw_needed_.store(true); break;
                case RipFormat::WavPack: {
                    static const char* modes[] = { "fast", "normal", "high", "very_high" };
                    int mi = config_.wavpack_mode == "fast" ? 0 : config_.wavpack_mode == "high" ? 2
                           : config_.wavpack_mode == "very_high" ? 3 : 1;
                    mi = ((mi + dir) % 4 + 4) % 4;
                    config_.wavpack_mode = modes[mi];
                    redraw_needed_.store(true); break;
                }
                case RipFormat::M4a:
                    if (config_.aac_vbr)
                        config_.aac_vbr_level = cycleAacVbr(config_.aac_vbr_level, dir);
                    else
                        config_.aac_cbr_bitrate = cycleBitrate(config_.aac_cbr_bitrate, dir);
                    redraw_needed_.store(true); break;
                default: break;   // WAV: no axis
            }
            return;
        }
        if (ch == 'm' || ch == 'M') {
            switch (kRipFormats[convert_focus_].id) {
                case RipFormat::Mp3:  config_.mp3_cbr  = !config_.mp3_cbr;  redraw_needed_.store(true); break;
                case RipFormat::Opus: config_.opus_vbr = !config_.opus_vbr; redraw_needed_.store(true); break;
                case RipFormat::M4a:  config_.aac_vbr  = !config_.aac_vbr;  redraw_needed_.store(true); break;
                default: break;
            }
            return;
        }
        if (ch == '\n' || ch == '\r' || ch == KEY_ENTER) {
            RipOptions opt;
            opt.formats         = { convert_fmt_ };
            opt.flac_level      = std::clamp(config_.flac_level, 0, 8);
            opt.mp3_vbr_q       = parseMp3VbrQ(config_.mp3);
            opt.mp3_cbr         = config_.mp3_cbr;
            opt.mp3_cbr_bitrate = std::clamp(config_.mp3_cbr_bitrate, 6000, 510000);
            opt.opus_bitrate    = std::clamp(config_.opus_bitrate, 6000, 510000);
            opt.opus_vbr        = config_.opus_vbr;
            opt.wavpack_mode    = config_.wavpack_mode == "fast" ? 0
                                : config_.wavpack_mode == "high" ? 2
                                : config_.wavpack_mode == "very_high" ? 3 : 1;
            opt.aac_vbr         = config_.aac_vbr;
            opt.aac_vbr_level   = std::clamp(config_.aac_vbr_level, 1, 5);
            opt.aac_cbr_bitrate = std::clamp(config_.aac_cbr_bitrate, 6000, 510000);
            bool started = false;
            if (convert_scope_ == 1 && !convert_single_.empty()) {
                std::string dst = convertDstPath(convert_single_, convert_fmt_);
                started = convert_job_.startFiles({{ convert_single_, dst }}, convert_fmt_, opt);
            } else if (convert_scope_ == 2 && !convert_src_dir_.empty()) {
                started = convert_job_.startFolder(convert_src_dir_, convert_fmt_, opt);
            } else if (convert_scope_ == 3) {
                std::vector<ConvertPair> pairs;
                for (const auto& s : marked_.list())
                    pairs.push_back({ s, convertDstPath(s, convert_fmt_) });
                started = convert_job_.startFiles(std::move(pairs), convert_fmt_, opt);
                if (started) marked_.clear();   // consumed: clear the marked set
            } else if (convert_scope_ == 4) {                       // live pane, audio transcode
                std::vector<ConvertPair> pairs;
                for (std::size_t i = 0; i < viewed().size(); ++i) {
                    const std::string& s = viewed().at(i).path;
                    if (isCDTrackPath(s) || isStreamPath(s)) continue;   // skip radio/CD
                    if (!convertSupportedInput(s)) continue;             // decodable only
                    pairs.push_back({ s, convertDstPath(s, convert_fmt_) });
                }
                started = !pairs.empty()
                        && convert_job_.startFiles(std::move(pairs), convert_fmt_, opt);
            } else if (convert_scope_ == 5 && !convert_pl_file_.empty()) {  // focused playlist file
                PlaylistManager scratch;                            // off the live pane by design
                int n = scratch.loadPlaylist(convert_pl_file_);
                std::vector<ConvertPair> pairs;
                for (int i = 0; n > 0 && i < (int)scratch.size(); ++i) {
                    const std::string& s = scratch.at((std::size_t)i).path;
                    if (isCDTrackPath(s) || isStreamPath(s)) continue;
                    if (!convertSupportedInput(s)) continue;
                    pairs.push_back({ s, convertDstPath(s, convert_fmt_) });
                }
                started = !pairs.empty()
                        && convert_job_.startFiles(std::move(pairs), convert_fmt_, opt);
            }
            ui_overlay_ = UIOverlay::None;
            if (started) { rip_status_ = "Converting..."; rip_msg_ticks_ = 0; }
            else showTrackToast("Convert", "Nothing to convert (or a job is running)", "");
            redraw_needed_.store(true);
            return;
        }
        return;   // modal
    }

    // The tag editor takes every key while it is open. It has to come before the first
    // shortcut below: i and v used to be tested ahead of it and never reached the text.
    if (right_pane_ == RightPane::TrackInfo && tag_edit_mode_) {
        handleTagEditInput(ch);
        return;
    }

    if (ch == 'L') {
        right_pane_ = (right_pane_ == RightPane::Lyrics)
                    ? RightPane::Playlist : RightPane::Lyrics;
        return;
    }

    // ? toggles help from anywhere
    if (ch == '?') {
        if (right_pane_ == RightPane::Help) {
            right_pane_ = RightPane::Playlist;
        } else {
            right_pane_ = RightPane::Help;
            help_scroll_ = 0;
        }
        return;
    }

    if (ch == 'A') {
        right_pane_ = (right_pane_ == RightPane::About)
                    ? RightPane::Playlist : RightPane::About;
        return;
    }

    // EQ pane
    if (right_pane_ == RightPane::EQ) {
        switch (ch) {
            case 'e': case 27:   // E freed for eject (was a pure dupe of e)
                right_pane_ = RightPane::Playlist; return;
            case 17: audio_.stop(); running_ = false; return;
            case ' ': audio_.togglePause(); return;
            case KEY_LEFT:  case 'h':
                if (eq_cursor_ > 0) { --eq_cursor_; } return;
            case KEY_RIGHT: case 'l':
                if (eq_cursor_ < AudioManager::EQ_BANDS-1) { ++eq_cursor_; } return;
            case KEY_UP:    case 'k':
                audio_.setEqGain(eq_cursor_, audio_.getEqGain(eq_cursor_) + 1.0f);
                if (!audio_.eqEnabled()) audio_.setEqEnabled(true);
                eq_preset_name_ = "";
                return;
            case KEY_DOWN:  case 'j':
                audio_.setEqGain(eq_cursor_, audio_.getEqGain(eq_cursor_) - 1.0f);
                if (!audio_.eqEnabled()) audio_.setEqEnabled(true);
                eq_preset_name_ = "";
                return;
            case 'f':   // F freed for the filetype toggle (was a pure dupe of f)
                audio_.setEqEnabled(!audio_.eqEnabled()); return;
            case '0':
                audio_.resetEq(); eq_preset_name_ = "Flat"; return;
            case '1': {
                static const float p[] = {4,5,3,-1,-2,0,2,4,4,2};
                for (int b=0;b<10;++b) audio_.setEqGain(b,p[b]);
                audio_.setEqEnabled(true); eq_preset_name_ = "Rock"; return;
            }
            case '2': {
                static const float p[] = {6,6,5,3,1,0,0,1,2,2};
                for (int b=0;b<10;++b) audio_.setEqGain(b,p[b]);
                audio_.setEqEnabled(true); eq_preset_name_ = "Bass Boost"; return;
            }
            case '3': {
                static const float p[] = {-3,-2,-1,0,2,3,4,3,2,1};
                for (int b=0;b<10;++b) audio_.setEqGain(b,p[b]);
                audio_.setEqEnabled(true); eq_preset_name_ = "Vocal"; return;
            }
            case '4': {
                audio_.resetEq(); audio_.setEqEnabled(false);
                eq_preset_name_ = "Reference"; return;
            }
            case '5': {
                static const float p[] = {-4,-2,1,2,2,1,0,-2,-4,-5};
                for (int b=0;b<10;++b) audio_.setEqGain(b,p[b]);
                audio_.setEqEnabled(true); eq_preset_name_ = "Night Mode"; return;
            }
            default: return;
        }
    }

    // Queue pane
    if (right_pane_ == RightPane::Queue) {
        switch (ch) {
            case 'Q': case 27: right_pane_ = RightPane::Playlist; return;
            case 17: audio_.stop(); running_ = false; return;
            case ' ': audio_.togglePause(); return;
            case 'j': case 'J': case KEY_DOWN:
                if (q_cursor_ < playlist_.queueSize() - 1) ++q_cursor_;
                return;
            case 'k': case 'K': case KEY_UP:
                if (q_cursor_ > 0) --q_cursor_;
                return;
            case 'd':
                if (q_cursor_ < playlist_.queueSize()) {
                    playlist_.queueRemoveAt(q_cursor_);
                    if (q_cursor_ >= playlist_.queueSize() && q_cursor_ > 0)
                        --q_cursor_;
                }
                return;
            case 'c': case 'C':
                playlist_.queueClear();
                q_cursor_ = 0;
                return;
            default: return;
        }
    }

    // Device picker
    if (right_pane_ == RightPane::Devices) {
        switch (ch) {
            case 'X': case 27: right_pane_ = RightPane::Playlist; return;
            case 17: audio_.stop(); running_ = false; return;
            case ' ': audio_.togglePause(); return;
            case 'j': case 'J': case KEY_DOWN:
                if (device_cursor_ < (int)device_list_.size()-1) ++device_cursor_;
                return;
            case 'k': case 'K': case KEY_UP:
                if (device_cursor_ > 0) --device_cursor_;
                return;
            case 'd':
                audio_.setDevice(nullptr);
                right_pane_ = RightPane::Playlist;
                return;
            case '\n': case KEY_ENTER: case '\r':
                if (!device_list_.empty()) {
                    device_cursor_ = std::clamp(device_cursor_, 0,
                                     (int)device_list_.size()-1);
                    audio_.setDevice(&device_list_[(size_t)device_cursor_].id);
                    audio_.setSelectedDeviceIndex(device_cursor_);
                    right_pane_ = RightPane::Playlist;
                }
                return;
            default: return;
        }
    }

    if (ch == 'i' || ch == 'I') {
        if (right_pane_ == RightPane::TrackInfo) {
            right_pane_ = RightPane::Playlist;  // always return to playlist
        } else {
            right_pane_ = RightPane::TrackInfo;
        }
        return;
    }

    // Dismiss help with any non-? key too (just re-route to normal handling)
    // Actually let ? be the only toggle - other keys pass through below

    // v: Awesome -> show/hide the full-width Spectrum strip; Classic -> the
    // right-pane visualizer overlay (unchanged MOC-style toggle).
    if (ch == 'v' || ch == 'V') {
        if (config_.awesome_mode) {
            awesome_viz_strip_ = !awesome_viz_strip_;
            resizeWindows();              // rebuild panes with/without the strip
            redraw_needed_.store(true);
        } else {
            right_pane_ = (right_pane_ == RightPane::Visualizer)
                              ? RightPane::Playlist : RightPane::Visualizer;
        }
        return;
    }

    // When help is showing, j/k scroll it; other keys still work globally.
    // PgUp/PgDn/Home/End mirror the playlist's nav SEMANTICS (page = one
    // visible page minus a row of overlap, clamped at both ends) applied to
    // the help pane's scroll offset. The end clamp is drawHelp's draw-time
    // invariant (help_scroll_ = clamp(0, max_scroll)), the same pattern the
    // playlist uses for its cursor scroll, so setting help_scroll_ past a
    // bound here is pinned on the next render - short content (max_scroll==0)
    // clamps every key to 0, a harmless no-op.
    if (right_pane_ == RightPane::Help) {
        // Page size from the help viewport (win_playlist_ hosts the pane):
        // rows-2 visible rows (header + bottom border), minus one for overlap,
        // exactly as drawHelp computes visible_rows.
        int hr = 0, hc = 0;
        if (win_playlist_) getmaxyx(win_playlist_, hr, hc);
        (void)hc;
        int help_page = std::max(1, (hr - 2) - 1);
        switch (ch) {
            case 17: audio_.stop(); running_ = false; return;
            case 'j': case 'J': case KEY_DOWN: ++help_scroll_; redraw_needed_.store(true); return;
            case 'k': case 'K': case KEY_UP:   --help_scroll_; redraw_needed_.store(true); return;
            case KEY_NPAGE: help_scroll_ += help_page; redraw_needed_.store(true); return;  // PgDn
            case KEY_PPAGE: help_scroll_ -= help_page; redraw_needed_.store(true); return;  // PgUp
            case KEY_HOME:  help_scroll_ = 0;          redraw_needed_.store(true); return;
            case KEY_END:   help_scroll_ = INT_MAX;    redraw_needed_.store(true); return;  // draw clamps to max_scroll
            case ' ': audio_.togglePause(); return;
            case 's': audio_.stop(); return;
            default: return;
        }
    }

    // Bookmarks popup - j/k navigate, Enter jump, x delete, B close
    if (right_pane_ == RightPane::Chapters) {
        switch (ch) {
            case 17: audio_.stop(); running_ = false; return;
            case ';': case 27: right_pane_ = RightPane::Playlist; return;
            case 'j': case 'J': case KEY_DOWN:
                ++chapter_cursor_; redraw_needed_.store(true); return;
            case 'k': case 'K': case KEY_UP:
                --chapter_cursor_; redraw_needed_.store(true); return;
            case '\n': case KEY_ENTER: case '\r':
                if (!current_chapters_.empty()) {
                    chapter_cursor_ = std::clamp(chapter_cursor_, 0,
                                       (int)current_chapters_.size()-1);
                    // Capture the chosen start NOW, by value: playEpisodeFile below
                    // resolves the episode's feed chapters and may replace
                    // current_chapters_ (a stale sidecar revalidated), so indexing it
                    // after the play could read a shorter or empty list. The seek
                    // target is a time, not a row - hold the time.
                    double chosen_start = current_chapters_[(size_t)chapter_cursor_].start_sec;
                    // Browsed item (chapters belong to a file that isn't
                    // playing): start playing it at the chosen chapter. An
                    // explicit chapter selection WINS over any stored resume
                    // position - both resume mechanisms are one-shot pendings
                    // that fire only while pos < 2s, so without suppression a
                    // chapter-1 pick on a half-finished book or episode would
                    // be yanked to the saved spot a tick later.
                    if (chapters_for_path_ != audio_.currentTrack().path) {
                        if (!chapters_ep_id_.empty()) {
                            // Podcast episode: play through the podcast machinery
                            // so the episode keeps its identity (art, no-scrobble,
                            // played state) - never a bare file play, and never a
                            // playlist row (episodes are standalone by design).
                            std::error_code ec;
                            if (!fs::exists(chapters_for_path_, ec)) {
                                // No audio. Two honest answers, and which one
                                // depends on whether there ever was a file: the
                                // chapter list may have come from the feed for an
                                // episode nobody has downloaded. Playing from a
                                // chapter needs the local file either way -
                                // episodes play as local files by architecture and
                                // the live stream path cannot seek.
                                showTrackToast(chapters_ep_downloaded_
                                                   ? "Episode file is gone - download it again"
                                                   : "Download the episode to play from a chapter",
                                               "", "");
                                return;
                            }
                            playEpisodeFile(chapters_for_path_, chapters_ep_id_,
                                            chapters_ep_art_url_,
                                            chapters_ep_art_is_feed_,
                                            chapters_ep_art_disk_,
                                            chapters_ep_chapters_url_);
                            podcast_resume_pending_ = false;   // the choice wins
                        } else {
                            // Plain file or book: full playlist bookkeeping.
                            // addTrack dedups, so a playlist-origin row reuses its
                            // existing row; a [Books]/browser file joins the
                            // playlist exactly as its Enter handler would.
                            playViewed();
                            std::size_t idx = playlist_.addTrack(chapters_for_path_);
                            if (idx != std::string::npos) playlist_.selectAt(idx);
                            if (!audio_.play(chapters_for_path_)) {
                                showTrackToast("Cannot play file", "", "");
                                return;
                            }
                            if (PlaylistManager::isAudiobook(chapters_for_path_)) {
                                config_.addAudiobook(chapters_for_path_);  // keep in [Books]
                                // Pre-latch the book-progress transition so
                                // updateBookProgress does not arm its one-shot
                                // resume over the chapter seek below.
                                flushBookProgress();
                                book_progress_path_  = chapters_for_path_;
                                book_progress_dur_   = 0.0;
                                book_resume_pending_ = false;
                            }
                            config_.addRecentTrack(chapters_for_path_);
                        }
                    }
                    audio_.seekTo(chosen_start);
                    redraw_needed_.store(true);
                }
                return;
            case ',': jumpChapter(-1); return;
            case '.': jumpChapter(+1); return;
            case ' ': audio_.togglePause(); return;
            case 's': audio_.stop(); return;
            default: return;
        }
    }

    // Focus-aware search results - pick-to-jump (mirrors the Bookmarks popup)
    if (right_pane_ == RightPane::SearchResults) {
        switch (ch) {
            case 17: audio_.stop(); running_ = false; return;
            case 27: case '\\':   // Esc / \ close without jumping
                right_pane_ = RightPane::Playlist;
                search_results_.clear();
                search_labels_.clear();
                redraw_needed_.store(true);
                return;
            case 'j': case 'J': case KEY_DOWN:
                ++search_cursor_; redraw_needed_.store(true); return;
            case 'k': case 'K': case KEY_UP:
                --search_cursor_; redraw_needed_.store(true); return;
            case KEY_NPAGE: {   // PgDn - fast movement for large result sets
                int page = std::max(1, paneVisibleRows(win_playlist_) - 1);
                search_cursor_ = std::clamp(search_cursor_ + page, 0,
                                   std::max(0, (int)search_results_.size() - 1));
                redraw_needed_.store(true); return;
            }
            case KEY_PPAGE: {   // PgUp
                int page = std::max(1, paneVisibleRows(win_playlist_) - 1);
                search_cursor_ = std::clamp(search_cursor_ - page, 0,
                                   std::max(0, (int)search_results_.size() - 1));
                redraw_needed_.store(true); return;
            }
            case KEY_HOME:
                search_cursor_ = 0; redraw_needed_.store(true); return;
            case KEY_END:
                search_cursor_ = std::max(0, (int)search_results_.size() - 1);
                redraw_needed_.store(true); return;
            case '\n': case KEY_ENTER: case '\r':
                if (!search_results_.empty()) {
                    search_cursor_ = std::clamp(search_cursor_, 0,
                                       (int)search_results_.size()-1);
                    std::size_t pi = search_results_[(size_t)search_cursor_];
                    if (search_source_ == SearchSource::Browser) {
                        // Validate-on-use: the target's live text must still equal the
                        // snapshot from search time, else the list changed underneath
                        // and this index now points elsewhere - refuse the jump.
                        if (pi < dir_display_.size()
                            && dir_display_[pi] == search_labels_[(size_t)search_cursor_]) {
                            jumpToBrowserIndex(pi);
                        } else {
                            showTrackToast("List changed - search closed", "", "");
                            right_pane_ = RightPane::Playlist;
                            search_results_.clear();
                            search_labels_.clear();
                            redraw_needed_.store(true);
                        }
                    } else {
                        jumpToPlaylistIndex(pi);
                    }
                }
                return;
            default: return;
        }
    }

    if (right_pane_ == RightPane::Playlists) { handlePlaylistsInput(ch); return; }

    if (right_pane_ == RightPane::Bookmarks) {
        switch (ch) {
            case 17: audio_.stop(); running_ = false; return;
            case 'B': right_pane_ = RightPane::Playlist; return;
            case 27:  right_pane_ = RightPane::Playlist; return;
            case 'j': case 'J': case KEY_DOWN:
                ++bookmark_cursor_; redraw_needed_.store(true); return;
            case 'k': case 'K': case KEY_UP:
                --bookmark_cursor_; redraw_needed_.store(true); return;
            case '\n': case KEY_ENTER: case '\r':
                if (!config_.bookmarks.empty()) {
                    bookmark_cursor_ = std::clamp(bookmark_cursor_, 0,
                                       (int)config_.bookmarks.size()-1);
                    current_dir_   = config_.bookmarks[(size_t)bookmark_cursor_];
                    in_drive_list_ = false;
                    in_recent_     = false;
                    dir_cursor_    = 0;
                    dir_scroll_    = 0;
                    refreshDir();
                    right_pane_ = RightPane::Playlist;
                }
                return;
            case 'x': case 'X':
                if (!config_.bookmarks.empty()) {
                    bookmark_cursor_ = std::clamp(bookmark_cursor_, 0,
                                       (int)config_.bookmarks.size()-1);
                    config_.bookmarks.erase(
                        config_.bookmarks.begin() + bookmark_cursor_);
                    if (bookmark_cursor_ >= (int)config_.bookmarks.size() && bookmark_cursor_ > 0)
                        --bookmark_cursor_;
                    redraw_needed_.store(true);
                }
                return;
            case ' ': audio_.togglePause(); return;
            case 's': audio_.stop(); return;
            default: return;
        }
    }

    // Track info - global keys only
    if (right_pane_ == RightPane::TrackInfo) {
        // Normal mode
        switch (ch) {
            case 17: audio_.stop(); running_ = false; return;
            case ' ': audio_.togglePause(); return;
            case 's': audio_.stop(); return;
            case 'i': case 'I': case 27:
                right_pane_ = RightPane::Playlist;
                info_cached_path_.clear();
                return;
            case 'e': {   // E freed for eject (was a pure dupe of e)
                // Enter edit mode - only for real files, not CD tracks, not currently playing
                //
                // THE SAME RESOLVER THE PANE DRAWS FROM. This used to be a verbatim
                // copy of drawTrackInfo's idx dance, which is how the two could mean
                // different files; now they cannot.
                //
                // EDITING WORKS ON A BROWSER ROW AS OF SLICE 14, and it is the same
                // writer it always was pointed at the subject this resolver already
                // returns. Slice 10 refused browser rows because fixing the display
                // alone would have shown one file while 'e' wrote another; that gate
                // was a placeholder, and its stated reason - that tagEditability,
                // PlayingLocked and saveTagEdits assume a playlist entry - turned out
                // NOT TO BE TRUE OF ANY OF THE THREE when they were finally read.
                // tagEditability takes a path, PlayingLocked compares against what is
                // SOUNDING, and the sync loop simply finds nothing for a file that is
                // not in the playlist.
                const InfoSubject subj = infoPaneSubject();
                if (subj.source == InfoSource::Podcast) {
                    // STILL REFUSED, and deliberately. A cached episode belongs to the
                    // download manager: d/Del deletes it, a re-download replaces it,
                    // and its identity in podcast_progress is the episode id rather
                    // than the path - so tags edited into it vanish silently the next
                    // time any of that happens.
                    warn_msg_ = "Podcast episodes are managed downloads - tags would be lost";
                    warn_msg_ticks_ = 0;
                    redraw_needed_.store(true);
                    return;
                }
                if (subj.source != InfoSource::Playlist
                    && subj.source != InfoSource::Browser) return;   // nothing to edit

                const std::string path = subj.path;
                switch (tagEditability(path)) {
                    case TagEditability::NotAFile:      // CD track / radio stream
                    case TagEditability::Empty:
                        return;                          // silently ignore, as today
                    case TagEditability::PlayingLocked:
                        // Currently playing - warn in the cmdline bar (persists ~5s).
                        // Applies to a browser row exactly as to a playlist one: the
                        // check is on the PATH, and the decoder has that file open
                        // whichever pane the cursor is in.
                        warn_msg_ = "Stop playback first to edit tags  (s = stop)";
                        warn_msg_ticks_ = 0;
                        redraw_needed_.store(true);
                        return;
                    case TagEditability::Editable:
                        break;                           // fall through to enter edit mode
                }
                // All checks passed - enter edit mode
                tag_edit_path_ = path;
                tag_edit_field_ = 0;
                {
                    const auto& ct = (path == audio_.currentTrack().path)
                                   ? audio_.currentTrack() : TrackInfo{};
                    // THE SEED. A playlist row keeps its display_title fallback, which
                    // is a real "Artist - Title" and is unchanged behaviour.
                    //
                    // A BROWSER ROW SEEDS EMPTY. Its subject.display_title is a
                    // formatted ROW LABEL - "01  Apocalypse Please        3:21" at
                    // level 3, "Muse - Apocalypse Please  [Absolution]  (flac)" in a
                    // search result - and the TagLib read below overwrites the seed
                    // whenever it finds real tags. So the seed only ever SURVIVES for a
                    // file whose tags cannot be read, which is exactly the case where
                    // writing a row label into the Title field would be worst. An empty
                    // field for an untagged file is honest, and untagged is why the
                    // user is here.
                    tag_edit_values_[0] = ct.title;
                    if (tag_edit_values_[0].empty() && subj.source == InfoSource::Playlist)
                        tag_edit_values_[0] = subj.display_title;
                    tag_edit_values_[1] = ct.artist;
                    tag_edit_values_[2] = ct.album;
                    tag_edit_values_[3] = ct.genre;
                    tag_edit_values_[4] = ct.year > 0 ? std::to_string(ct.year) : "";
                    if (ct.title.empty()) {
                        try {
                            tagfile::Ref ref(path, true, TagLib::AudioProperties::Fast);
                            if (!ref.isNull() && ref.tag()) {
                                auto* t = ref.tag();
                                if (!t->title().isEmpty())  tag_edit_values_[0] = t->title().to8Bit(true);
                                if (!t->artist().isEmpty()) tag_edit_values_[1] = t->artist().to8Bit(true);
                                if (!t->album().isEmpty())  tag_edit_values_[2] = t->album().to8Bit(true);
                                if (!t->genre().isEmpty())  tag_edit_values_[3] = t->genre().to8Bit(true);
                                if (t->year() > 0) tag_edit_values_[4] = std::to_string(t->year());
                            }
                        } catch (...) {}
                    }
                }
                tag_edit_cursor_ = (int)tag_edit_values_[0].size();
                tag_edit_mode_ = true;
                text_keys_.reset();
                return;
            }
            case 'n': case 'N':
                manualNext();
                return;
            case 'p': case 'P':
                manualPrevious();
                return;
            default: return;
        }
    }

    // When visualizer is showing, only global keys work
    if (right_pane_ == RightPane::Visualizer) {
        switch (ch) {
            case 17: audio_.stop(); running_ = false; break;
            case ' ':           audio_.togglePause(); break;
            case 's': case 'S': audio_.stop(); break;
            case '-': case '_': audio_.adjustVolume(-0.05f); break;
            case '=': case '+': audio_.adjustVolume(+0.05f); break;
            case 'n': case 'N':
                manualNext();
                break;
            case 'p': case 'P':
                manualPrevious();
                break;
            case '[': requestSeek(-5.0); break;
            case ']': requestSeek(+5.0); break;
            case ',': jumpChapter(-1); break;
            case '.': jumpChapter(+1); break;
            case 't': case 'T': show_remaining_ = !show_remaining_; break;
            case 'w': case 'W': show_clock_ = !show_clock_; break;
            default: break;
        }
        return;
    }

    switch (ch) {
        case 17:  // Ctrl+Q - quit
            audio_.stop(); running_ = false; break;
        // Ctrl+A / Ctrl+K un-gated for Linux (slice-5 follow-up, Dos-found: both
        // keys dead on Linux - the whole case was compiled out, not the tty).
        // Both are portable and depend on NO unported subsystem: IHeartDeepLog is
        // portable since slice 1; the digital(HLS)/raw(ICY) stream paths are both
        // ported (slices 2/3). Unlike ^F/^Y/^R (overlay/CD still Windows-gated),
        // these had no reason to stay gated - a missed un-gate, same class as
        // b2abb12.
        case 1:  // Ctrl+A - toggle deep-analysis iHeart capture log (diagnostic; not persisted)
        {
            // Deep log lives in the streaming plugin now (slice c): toggle it across
            // the ABI (audio_.setDeepLog -> set_config("deeplog",...)). The host
            // tracks the on/off state; the plugin-side capture path is no longer
            // surfaced in the toast (it was lazily created on the producer thread
            // anyway - path() right after enable was already racy/empty).
            deeplog_on_ = !deeplog_on_;
            audio_.setDeepLog(deeplog_on_);
            showTrackToast(deeplog_on_ ? "Deep log: ON" : "Deep log: OFF", "", "");
        }
            break;
        case 11:  // Ctrl+K - toggle iHeart stream mode: digital (web player) vs raw broadcast
            config_.prefer_digital_stream = !config_.prefer_digital_stream;
            config_.save();
            audio_.setPreferDigital(config_.prefer_digital_stream);
            // Confirm ONCE, on the cmdline status row, in yellow - both platforms,
            // never a toast (same surface as F6, the one place mode changes report).
            status_msg_ = config_.prefer_digital_stream ? "Feed: digital (web player)"
                                                        : "Feed: raw broadcast";
            status_msg_ticks_ = 0;
            status_msg_yellow_ = true;
            redraw_needed_.store(true);
            if (audio_.streamMode())                 // reconnect now so it takes effect
                audio_.beginStream(audio_.streamUrl());
            break;
        case 16:  // Ctrl+P - PROBE: toggle iHeart digital-handshake identity arm
                  // (anon vs minted anonymous profileId). Hidden A/B control; only has
                  // an effect while the deep log (Ctrl+A) is ON - the mint is probe-gated
                  // in hlsConnect. Read at reconnect, so reconnect now to switch arms.
            config_.iheart_probe_minted = !config_.iheart_probe_minted;
            config_.save();
            audio_.setProbeMinted(config_.iheart_probe_minted);
            showTrackToast(config_.iheart_probe_minted
                               ? "Probe: minted profileId arm (deep log only)"
                               : "Probe: anon handshake arm", "", "");
            if (audio_.streamMode())                 // reconnect now so the arm takes effect
                audio_.beginStream(audio_.streamUrl());
            break;
        case 20:  // Ctrl+T - toggle Classic / Awesome theme
            config_.awesome_mode = !config_.awesome_mode;
            config_.save();
            // Awesome has no right-pane visualizer (the spectrum is the bottom
            // strip); if Classic left the right pane in viz mode, reset it so the
            // pane doesn't come up blank after the switch.
            if (config_.awesome_mode && right_pane_ == RightPane::Visualizer)
                right_pane_ = RightPane::Playlist;
            // Re-init colour pairs for the new mode BEFORE rebuilding windows: Awesome
            // gives CP_DIM a solid base bg, so createWindows()'s wbkgd(CP_DIM) then fills
            // every pane (and the title/cwd/cmdline strips) with the themed base; Classic
            // restores the transparent -1 defaults so it re-inherits the terminal bg.
            initColours();
            resizeWindows();        // rebuild panes with theme-aware geometry +
            redraw_needed_.store(true);   // full shrink-safe screen wipe
            theme_tag_ticks_ = 0;   // flash [THEME:<name>] on the cwd line for ~10s
            break;
        case 14:  // Ctrl+N - toggle Nerd Font title icons (needs a Nerd Font)
            config_.nerd_icons = !config_.nerd_icons;
            config_.save();
            redraw_needed_.store(true);
            showTrackToast(config_.nerd_icons ? "Nerd icons: ON (needs Nerd Font)"
                                              : "Nerd icons: OFF", "", "");
            break;
        case KEY_F(2):    // toggle spectrum style: classic solid bars <-> 80s LED
            config_.viz_led = !config_.viz_led;
            config_.save();
            redraw_needed_.store(true);
#ifndef _WIN32
            status_msg_ = config_.viz_led ? "Spectrum: 80s LED" : "Spectrum: classic bars";
            status_msg_ticks_ = 0;
            status_msg_yellow_ = false;
#else
            showTrackToast(config_.viz_led ? "Spectrum: 80s LED" : "Spectrum: classic bars", "", "");
#endif
            break;
        case KEY_F(3):    // toggle follow-the-playing-row (persisted)
            config_.follow_playing = !config_.follow_playing;
            config_.save();
            if (config_.follow_playing) {   // snap to the playing row now, not next track change
                if (auto row = nowPlayingRow()) pl_cursor_ = (int)*row;
            }
            redraw_needed_.store(true);
            showTrackToast(config_.follow_playing ? "Follow playing: ON"
                                                  : "Follow playing: OFF", "", "");
            break;
        // Playlists. Here and nowhere earlier: these are text wherever text is typed.
        case '(': cycleList(-1); break;
        case ')': cycleList(+1); break;
        case '#': openPlaylists(); break;
        case KEY_F(4):    // the playlist area: playlist <-> loaded CD
            if (ui_overlay_ == UIOverlay::None) {
                setCdView(!cd_view_);
                if (cd_view_) focus_ = Pane::Playlist;
            }
            break;
        case KEY_F(9):    // what loading a CD does to the playlist (persisted)
            config_.cd_preserve_playlist = !config_.cd_preserve_playlist;
            // Only for the next disc that is loaded: nothing changes now.
            showTrackToast(config_.cd_preserve_playlist ? "Loading a CD keeps the playlist"
                                                        : "Loading a CD replaces the playlist",
                           "From the next CD you load", "");
            redraw_needed_.store(true);
            break;
        case KEY_F(5):    // reopen the release / disc picker (O4)
            // Free key, checked against BOTH binding forms before it was
            // chosen: every control code is taken except ^S/^V/^W/^X, and Tab,
            // Enter and Backspace bind as character literals rather than as
            // numbers, so a numeric-only scan would have called them free.
            reopenPicker();
            break;
        case KEY_F(6): {  // cycle iHeart re-pin mode: off -> ad-escape -> hybrid -> timed -> live-edge (persisted)
            // Feed (Ctrl+K) and re-pin behaviour are independent axes; F6 changes only
            // the re-pin half. Read live by the producer/SM, so no reconnect is needed.
            // Confirm ONCE, on the cmdline status row, in yellow - both platforms,
            // never a toast (it is in-place mode state, not a notification).
            config_.repin_mode = (config_.repin_mode + 1) % 5;
            config_.save();
            audio_.setRepinMode(config_.repin_mode);
            const char* rp6 = config_.repin_mode == 0 ? "off"
                            : config_.repin_mode == 1 ? "ad-escape"
                            : config_.repin_mode == 2 ? "hybrid"
                            : config_.repin_mode == 3 ? "timed" : "live-edge";
            status_msg_ = std::string("Re-pin: ") + rp6;
            status_msg_ticks_ = 0;
            status_msg_yellow_ = true;
            redraw_needed_.store(true);
            break;
        }
        case KEY_F(7):    // previous Awesome named palette (F7)
        case KEY_F(8): {  // next Awesome named palette (F8)
            if (!config_.awesome_mode) {
                // F7/F8 only cycle in Awesome mode; hint otherwise (Classic keeps its
                // theme.conf colours; named palettes are an Awesome feature).
#ifndef _WIN32
                status_msg_ = "Themes live in Awesome mode (Ctrl+T)";
                status_msg_ticks_ = 0;
                status_msg_yellow_ = false;
                redraw_needed_.store(true);
#else
                showTrackToast("Themes live in Awesome mode (Ctrl+T)", "", "");
#endif
                break;
            }
            // F7 steps back, F8 steps forward - a smooth forward/back cycle.
            const int step = (ch == KEY_F(7)) ? (kNumAwesomeThemes - 1) : 1;
            config_.awesome_theme = (config_.awesome_theme + step) % kNumAwesomeThemes;
            config_.save();
            applyAwesomeTheme();          // recolour in place - pairs are global, no rebuild
            clearok(stdscr, TRUE);
            redraw_needed_.store(true);
            theme_tag_ticks_ = 0;   // flash [THEME:<name>] on the cwd line for ~10s
            break;
        }
        case 'F':   // Shift+F: toggle the per-row filetype column (persisted)
            // Not an F-key: F11 is grabbed by Linux terminals for fullscreen
            // before the app ever sees it. Shift+F is terminal-safe and
            // mnemonic (f=ReplayGain, F=Filetype), like e/E.
            // No toast: the column appearing/disappearing is its own feedback
            // (unlike F12, whose refresh may change nothing visible).
            config_.show_filetype = !config_.show_filetype;
            config_.save();
            redraw_needed_.store(true);
            break;
        case KEY_F(12):   // manual refresh of the section under the cursor
            // F12 means "this section deliberately does not auto-detect changes, so
            // here is the manual trigger". [Drives] has meant that since it shipped;
            // slice 6 gives [Library] the same key for the same reason - the library
            // never rescans implicitly (scan-on-entry is a regression this project has
            // already paid for), so a rescan has to be asked for.
            //
            // Works at ALL THREE library levels. LIB-S4 routed scan completion through
            // populateLevel() precisely so a rescan finishing at level 3 relists level 3
            // rather than yanking the user to the artist list, and noted it was
            // untestable then. This is what makes it reachable.
            if (in_library_) {
                if (lib_scan_running_) {
                    showTrackToast("Already scanning", "Esc to cancel", "");
                } else {
                    startLibraryScan();
                    redraw_needed_.store(true);
                }
                break;
            }
            if (in_drive_list_) {
                // enterDriveList() resets the cursor to the top; restore it onto
                // the previously-selected entry if it still exists so a refresh
                // isn't disruptive. Gone entry (drive removed) -> top is correct.
                const std::string sel =
                    (dir_cursor_ >= 0 && dir_cursor_ < (int)dir_entries_.size())
                        ? dir_entries_[(size_t)dir_cursor_] : "";
                enterDriveList();
                if (!sel.empty()) {
                    for (std::size_t i = 0; i < dir_entries_.size(); ++i)
                        if (dir_entries_[i] == sel) { dir_cursor_ = (int)i; break; }
                }
                showTrackToast("Drives refreshed", "", "");
                redraw_needed_.store(true);
            }
            break;
        case 27:    // Esc - cancel a running library scan
            // Scoped by a condition that is only true DURING a scan, so Esc keeps
            // meaning nothing here the rest of the time. Popups and the input bar
            // intercept Esc before this switch is reached, so neither is affected.
            //
            // This is the key that makes shipped code reachable: LibraryScanner::cancel()
            // had exactly one caller, the destructor, so slice 3's cancelled-and-retry
            // state could only be entered by quitting mid-scan - which destroyed the flag
            // before its message could render.
            // NOT gated on in_library_ any more (slice 11): '@' can start a scan from
            // the folder browser, so cancel has to be reachable from there too, or the
            // user is told "Esc to cancel" by a key that does nothing. lib_scan_running_
            // alone still scopes it to exactly the moments a scan is in flight.
            if (lib_scan_running_) {
                cancelLibraryScan();
                redraw_needed_.store(true);
            }
            break;
        case 'E':   // Shift+E - eject the highlighted CD drive ([Drives] only)
            // Per-pane key meaning (like d / K / J): e stays EQ / tag-edit
            // everywhere; E acts only in [Drives], and only on a row the eject
            // hint is shown for (CD drive with media at last enumeration).
            if (in_drive_list_ && dir_cursor_ >= 0
                && dir_cursor_ < (int)dir_entries_.size()) {
                const std::string& drv = dir_entries_[(size_t)dir_cursor_];
                if (driveHasMedia(drv)) ejectDrive(drv);
                // else: no hint was shown - silent no-op
            }
            break;
#ifdef PDCURSES
        case ALT_ENTER:      // Alt+Enter - wingui borderless-fullscreen toggle
        case ALT_PADENTER:   // (numpad Enter variant)
            toggleWinguiFullscreen();
            clearok(stdscr, TRUE);
            redraw_needed_.store(true);
            break;
#endif
        // Per-case Windows gates below (slice-2 fix): a single #ifdef here
        // used to span ^D/^B/^F/^G/^U/^Y/^R, silently deleting the portable
        // scrobbler-login and radio-URL keys from the Linux build (Dos-found:
        // ^U/^G/^B dead while ^N/^T/^L/^Q worked - a key probe proved the tty
        // delivers all of them; the gap was here). Gate each key on WHY:
        // ^D = common since slice 4 (Unix-socket IIpc); ^F = COMMON as of the
        // release/disc picker - the last thing keeping it Windows-only was the
        // gate itself; ^Y/^R = common since slice 6 (SG_IO CD).
        case 4:  // Ctrl+D - toggle Discord Rich Presence
            config_.discord_presence = !config_.discord_presence;
            config_.save();
            if (config_.discord_presence) {
                discord_force_update_ = true;   // push the current track on the next tick
                showTrackToast("Discord presence: ON", "", "");
            } else {
                discord_.clearActivity();
                discord_active_ = false;
                discord_artist_.clear(); discord_track_.clear(); discord_normid_.clear();
                showTrackToast("Discord presence: OFF", "", "");
            }
            break;
        case 2:  // Ctrl+B - ListenBrainz login (paste user token; no browser/handshake)
            if (config_.listenbrainz_token.empty())
                openInputBar(InputMode::ListenBrainzToken, "");
            else
                showTrackToast("ListenBrainz: logged in as " + config_.listenbrainz_user, "", "");
            break;
        case 6:  // Ctrl+F - MusicBrainz / Discogs manual search
            // UNGATED. This was #ifdef _WIN32 with the reason "the feature is
            // Windows-only for now", and the tree said twice that the draw and
            // input handlers were already portable. The picker this feeds is
            // common, MBLookup is entirely core::IHttp + std, and the modal is
            // ncurses and std::string throughout - so the gate had nothing left
            // to protect. Linux had NO manual metadata override at all until now.
            if (ui_overlay_ == UIOverlay::None && !mb_lookup_.isActive()) {
                mb_search_ = {};
                ui_overlay_ = UIOverlay::MBSearch;
                redraw_needed_.store(true);
            }
            break;
        case 7:  // Ctrl+G - Last.fm login (stateful: request token, then exchange)
            if (!config_.lastfm_session.empty()) {
                // Already logged in - report it, mirroring ^B. (Re-auth = clear
                // lastfm-session in the conf, same convention as ListenBrainz.)
                showTrackToast("Last.fm: logged in as " + config_.lastfm_user, "", "");
            } else if (config_.lastfm_key.empty() || config_.lastfm_secret.empty()) {
                openInputBar(InputMode::LastfmKey, "");   // first-time: prompt in-app
            } else if (config_.lastfm_pending.empty()) {
                sclog("ctrl+G: begin auth");
                lastfmBeginAuth();
            } else {
                std::string sk, user;
                int err = 0;
                bool ok = LastFm::getSession(config_.lastfm_key, config_.lastfm_secret,
                                             config_.lastfm_pending, sk, user, &err);
                sclog("ctrl+G: getSession ok=%d err=%d user=%s", (int)ok, err, user.c_str());
                if (ok) {
                    config_.lastfm_session = sk;
                    config_.lastfm_user    = user;
                    config_.lastfm_pending.clear();
                    config_.save();
                    lf_poll_active_.store(false);   // stop any background poll
                    showTrackToast("Last.fm: logged in as " + user, "", "");
                } else if (err == 14) {
                    // Token valid but not authorized yet - keep it; re-arm the
                    // auto-poll so clicking Allow still completes hands-free.
                    startLastfmPoll(config_.lastfm_pending);
                    showTrackToast("Last.fm: approve in browser - finishes automatically", "", "");
                } else if (err != 0) {
                    // Definitive API rejection (15 expired / 4 invalid / other):
                    // the pending token can never succeed - drop it and start a
                    // fresh auth right away instead of looping on a dead token.
                    config_.lastfm_pending.clear();
                    config_.save();
                    sclog("ctrl+G: pending token dead (err=%d), restarting auth", err);
                    lastfmBeginAuth();
                } else {
                    // Transport failure - token may still be good, keep it.
                    showTrackToast("Last.fm: network error - press Ctrl+G to retry", "", "");
                }
            }
            break;
        case 21:  // Ctrl+U - input an internet-radio stream URL
            if (ui_overlay_ == UIOverlay::None)
                openInputBar(InputMode::StreamURL, "");
            break;
        case 15:  // Ctrl+O - batch ReplayGain scan over the browsed folder (batch-r128)
            if (gain_scan_.running()) {
                gain_scan_.cancel();
                rip_status_ = "ReplayGain scan: cancelling (finishing nothing mid-file)...";
                rip_msg_ticks_ = 0;
                redraw_needed_.store(true);
            } else if (cd_ripper_.isActive()) {
                showTrackToast("ReplayGain scan", "Wait for the rip to finish", "");
            } else {
                // The prompt names the folder - no fat-fingered scans on the
                // wrong directory. Enter = tag untagged, F = force re-tag all.
                rgscan_prompt_ = true;
                rgscan_dir_    = current_dir_;
                rip_status_ = "ReplayGain scan '" + foldForDisplay(rgscan_dir_) +
                              "': [Enter] tag untagged  [F] force re-tag  [Esc] cancel";
                rip_msg_ticks_ = 0;
                redraw_needed_.store(true);
            }
            break;
        case 5:  // Ctrl+E - stream recording: the [Rec] panel (stream-record R2)
            if (ui_overlay_ != UIOverlay::None) break;  // already showing a modal
            if (audio_.streamMode() || audio_.streamRecorder().recording()) {
                // Idle -> settings view; recording -> live-state view (the
                // draw fn branches on the recorder's own state).
                ui_overlay_ = UIOverlay::RecPanel;
                redraw_needed_.store(true);
            } else {
                // Precondition: recording taps the playing stream - nothing
                // to record from a CD/file/silence. Toast, no panel.
                showTrackToast("Stream recording", "Start a stream first (Ctrl+U)", "");
            }
            break;
        case 25:  // Ctrl+Y - CD rip  (slice 6: common - CD path live on Linux)
            if (ui_overlay_ != UIOverlay::None) break;  // already showing modal
            if (cd_ripper_.isActive()) {
                // Already ripping - Ctrl+Y cancels
                cd_ripper_.cancel();
                rip_status_    = "Rip cancelled by user.";
                rip_msg_ticks_ = 0;
                redraw_needed_.store(true);
            } else if (!cdDrive().empty()) {
                // A loaded disc is enough, it need not play, and what plays goes on.
                if (!discThere()) break;
                ui_overlay_ = UIOverlay::RipConfirm;
                redraw_needed_.store(true);
            } else {
                rip_status_    = "Ctrl+Y: Insert a CD and load it from [Drives] first.";
                rip_msg_ticks_ = 0;
                redraw_needed_.store(true);
            }
            break;
        case 18:  // Ctrl+R - MusicBrainz CD lookup
            // Every refusal below now SAYS SO. All but one used to be a bare
            // `break`, so a press could do nothing at all with no feedback -
            // which is how repeated presses came to look like they were cycling
            // through candidates. Nothing in the build ever cycled: each press
            // is a fresh identical request that replaces the previous answer.
            if (cdDrive().empty()) {
                showTrackToast("MB: no disc loaded", "", "");
                break;
            }
            if (mb_fetching_.load() || mb_lookup_.isActive()) {
                showTrackToast("MB: lookup already running", "", "");
                break;
            }
            {
                // A loaded disc is enough, it need not play, and what plays goes on.
                if (!discThere()) break;
                const CdDeck::Disc& cd = deck_.disc();
                mb_fetching_.store(true);
                redraw_needed_.store(true);
                int first = cd.tracks.front().number;
                int last  = cd.tracks.back().number;
                const int n_phys = cdTrackCount();
                auto offsets = cd.offsets;
                { std::lock_guard<std::mutex> lk(mb_mutex_); mb_error_.clear(); }
                mb_lookup_.lookup(first, last, offsets,
                    [this, n_phys, disc = cd.id](bool ok, std::vector<MBRelease> rels,
                                   const std::string& note) {
                        // All writes to UIManager state from worker thread
                        // must be under mb_mutex_ to prevent races with UI reads
                        std::lock_guard<std::mutex> lk(mb_mutex_);
                        if (lateAnswer(disc)) return;
                        mb_fetching_.store(false);
                        if (!ok || rels.empty()) {
                            mb_error_ = ok ? "No releases matched this disc" : note;
                            mb_status_.clear();   // it is drawn before the error
                            redraw_needed_.store(true);
                            return;
                        }
                        mb_error_.clear();

                        // IS THIS THE SAME ANSWER AS LAST TIME? This closes the
                        // loop the whole feature started from: ^R was pressed
                        // repeatedly in the belief that it cycled through
                        // candidates, and every press silently replaced the
                        // answer with an identical one. Nothing in the build ever
                        // cycled - each press is a fresh identical request - and
                        // the only honest thing to do is say so and point at the
                        // key that DOES let you choose.
                        bool same = rels.size() == mb_pick_.cands.size()
                                 && !mb_release_.title.empty();
                        if (same)
                            for (std::size_t i = 0; i < rels.size(); ++i)
                                if (rels[i].mb_id != mb_pick_.cands[i].mb_id) { same = false; break; }

                        mb_pick_.cands      = std::move(rels);
                        mb_pick_.note       = note;      // "" unless truncated
                        mb_pick_.n_physical = n_phys;

                        if (same) {
                            // Re-applying would be pointless work, and on the
                            // single-candidate path it would also re-title the
                            // playlist under a release that has not changed. Say
                            // nothing happened, because nothing did.
                            mb_status_ = mb_pick_.cands.size() >= 2
                                ? "MB: same release as before ("
                                  + std::to_string(mb_pick_.cands.size())
                                  + " candidates). F5 to choose."
                                : "MB: same release as before. Nothing else matches this disc.";
                            mb_status_ticks_ = 0;
                        } else if (mb_pick_.cands.size() == 1) {
                            // ONE candidate: nothing to choose, so no modal. This
                            // is most discs, and a dialog on every lookup would
                            // train the user to dismiss the one that matters.
                            adoptReleaseLocked(mb_pick_.cands.front());
                            mb_titles_pending_.store(true);
                            // The run loop still opens the MEDIUM stage if this
                            // single release cannot name a disc - Mellon Collie
                            // needs that even when the release is not in doubt.
                        } else {
                            // Several: the choice is the user's. Nothing is
                            // applied yet, so Escape genuinely leaves the
                            // previous state alone.
                            mb_status_       = std::to_string(mb_pick_.cands.size())
                                             + " releases match this disc"
                                             + (note.empty() ? "" : " (" + note + ")");
                            mb_status_ticks_ = 0;
                            mb_pick_open_pending_.store(true);
                        }
                        redraw_needed_.store(true);
                    });
            }
            break;
        case 'Q':
            // Toggle queue pane
            right_pane_ = (right_pane_ == RightPane::Queue)
                        ? RightPane::Playlist : RightPane::Queue;
            break;
        case 'q': {
            // Add highlighted track to play queue
            // From playlist pane: add the cursor track
            // From dir browser: add the highlighted file
            PlaylistEntry qe;
            if (focus_ == Pane::Playlist && pl_cursor_ < (int)shown().size()) {
                qe = shown().at((size_t)pl_cursor_);
                // A row of the disc: the queue may come to it when the disc is gone, so
                // it takes the track with the disc's name on it.
                if (cd_view_)
                    qe = deck_.entryFor(cdTrackNumber(qe.path), [this](int n) { return cdNoteFor(n); });
            } else if (focus_ == Pane::DirBrowser && in_library_
                       && !libnav::rowIsPath(lib_nav_.level)) {
                // Levels 1-2 are artist and album NAMES - nothing queueable, and
                // treating one as a path would reach fs::is_directory /
                // fs::path::stem below, both of which throw on tag text that is not
                // valid UTF-8. LEVEL 3 FALLS THROUGH to the branch below, where the
                // explicit in_library_ term resolves the row without rebuilding it.
                break;
            } else if (focus_ == Pane::DirBrowser && dir_cursor_ < (int)dir_entries_.size()) {
                const std::string& nm = dir_entries_[(size_t)dir_cursor_];
                // Build full path - dir_entries_ stores names, not full paths
                std::string p;
                // in_library_ is listed EXPLICITLY rather than left to the
                // is_absolute() fallback. Relying on that fallback would make levels
                // 1-2's safety depend on a tag string happening not to look like an
                // absolute path, which is not a property tag text has - and reaching
                // is_absolute() at all means fs::path() has already been constructed
                // from it, which is the throw. Only level 3 gets here (see above), and
                // its identity is already the full path.
                if (in_recent_ || in_favs_ || in_radio_ || in_podcasts_ || in_library_ || in_cue_
                    || fs::path(nm).is_absolute()) {
                    p = nm;  // recent/fav/radio/podcast/library/cue rows are already full paths or URLs
                } else {
                    p = (fs::path(current_dir_) / nm).string();
                }
                if (cue::isCuePath(p)) {
                    // A cue track, from the sheet's own view or from [Recent]/[FAVs]:
                    // its title and length come from the sheet, no tag is read.
                    cue::VirtualTrack vt;
                    if (cue::resolve(p, vt) && vt.playable) {
                        qe.path          = p;
                        qe.display_title = PlaylistManager::displayTitleFor(p, vt.performer, vt.title);
                        qe.duration_sec  = vt.duration_sec;
                    }
                } else
                if (!fs::is_directory(p) && PlaylistManager::isSupportedAudio(p)) {
                    qe.path          = p;
                    // Default to sanitized stem; TagLib will override if tags present
                    qe.display_title = foldForDisplay(fs::path(p).stem().string());
                    qe.duration_sec  = 0;
                    try {
                        tagfile::Ref ref(p, true, TagLib::AudioProperties::Average);
                        if (!ref.isNull()) {
                            if (auto* tag = ref.tag()) {
                                std::string t = foldForDisplay(tag->title().to8Bit(true));
                                std::string a = foldForDisplay(tag->artist().to8Bit(true));
                                if (!t.empty())
                                    qe.display_title = a.empty() ? t : a + " - " + t;
                            }
                            qe.duration_sec = tagfile::audio(ref, p).seconds();
                        }
                    } catch (...) {}
                }
            }
            if (!qe.path.empty()) {
                playlist_.queueAdd(qe);
                // Discard any preloaded next-playlist track so crossfade
                // doesn't bypass the queue and play the wrong track
                audio_.clearNext();
                right_pane_ = RightPane::Queue;
            }
            break;
        }
        case '\t':
            toggleFocus(); break;
        case '~':
            // Live-reload theme.conf: re-init the colour pairs and force a full
            // repaint. Pairs are global state, so re-running init_pair() updates
            // every COLOR_PAIR() reference in place - no need to rebuild windows.
            initColours();
            clearok(stdscr, TRUE);
            showTrackToast("Theme reloaded", DigiConfig::themePath(), "");
            break;
        case ' ':
            // After a CD has ended, was stopped or taken out: go on with what it interrupted.
            if (audio_.state() == PlaybackState::Stopped && deck_.session().valid) resumeSession();
            else audio_.togglePause();
            break;
        case 't': case 'T':
            show_remaining_ = !show_remaining_; break;
        case 'Z': {
            // Cycle through sleep presets: 0→15→30→45→60→90→0
            static const int presets[] = {15,30,45,60,90,0};
            static const int npresets  = 6;
            int cur = sleep_minutes_;
            int next = 0;
            for (int i = 0; i < npresets; ++i) {
                if (presets[i] > cur) { next = presets[i]; break; }
            }
            sleep_minutes_ = next;
            if (next > 0) sleep_start_ = std::chrono::steady_clock::now();
            break;
        }
        case 'w': case 'W':
            show_clock_ = !show_clock_; break;
        case 'H':
            show_hidden_ = !show_hidden_;
            refreshDir();
            break;
        case 'm': case 'M':
            audio_.toggleMute(); break;
        case 'X':
            if (right_pane_ == RightPane::Devices) {
                right_pane_ = RightPane::Playlist;
            } else {
                device_list_.clear();
                for (auto& d : audio_.enumerateDevices())
                    device_list_.push_back({d.name, d.id});
                device_cursor_ = std::max(0, audio_.selectedDeviceIndex());
                right_pane_ = RightPane::Devices;
            }
            break;
        case 'e':   // E freed for eject in [Drives] (was a pure dupe of e)
            if (right_pane_ == RightPane::EQ)
                right_pane_ = RightPane::Playlist;
            else
                right_pane_ = RightPane::EQ;
            break;
        case '{':
            if (!audio_.cdMode()) { audio_.adjustSpeed(-0.02f); } break;
        case '}':
            if (!audio_.cdMode()) { audio_.adjustSpeed(+0.02f); } break;
        case 'f':   // F freed for the filetype toggle (was a pure dupe of f)
            if (!audio_.cdMode())
                audio_.setReplayGain(!audio_.replayGain());
            break;
        case '*': {
            // Star/favourite the highlighted track - playlist pane or browser
            std::string fav_path;
            if (focus_ == Pane::Playlist && pl_cursor_ < (int)shown().size()) {
                fav_path = shown().at((size_t)pl_cursor_).path;
            } else if (focus_ == Pane::DirBrowser && in_favs_
                       && dir_cursor_ < (int)dir_entries_.size()) {
                fav_path = dir_entries_[(size_t)dir_cursor_];
            } else if (focus_ == Pane::DirBrowser && in_library_) {
                // A level-3 library row is a path, so favouriting it is the obvious
                // motion once you have found something by artist. Empty above level 3,
                // where the row is tag text. The shared checks below still apply.
                fav_path = libraryRowPath();
            } else if (focus_ == Pane::DirBrowser
                       && dir_cursor_ < (int)dir_entries_.size()
                       && !in_drive_list_ && !in_recent_ && !in_favs_ && !in_radio_ && !in_podcasts_ && !in_books_ && !in_library_) {
                const std::string& nm = dir_entries_[(size_t)dir_cursor_];
                std::string full = (fs::path(nm).is_absolute()) ? nm
                                 : (fs::path(current_dir_) / nm).string();
                // In a cue sheet the row is a track's virtual path (and ".." is not).
                if (PlaylistManager::isSupportedAudio(full) || (in_cue_ && cue::isCuePath(full))) fav_path = full;
            }
            if (!fav_path.empty() && !isCDTrackPath(fav_path)
                && (PlaylistManager::isSupportedAudio(fav_path) || cue::isCuePath(fav_path))) {
                if (config_.isFav(fav_path)) {
                    config_.removeFavTrack(fav_path);
                    showTrackToast("Removed from FAVs", "", "");
                } else {
                    config_.addFavTrack(fav_path);
                    showTrackToast("Added to FAVs", browserFileLabel(fav_path), "");
                }
            }
            break;
        }
        case KEY_DC:  // Del key - remove from FAVs pane
            if (focus_ == Pane::DirBrowser && in_favs_
                && dir_cursor_ < (int)dir_entries_.size()) {
                const std::string& nm = dir_entries_[(size_t)dir_cursor_];
                if (nm != "[Back]" && !nm.empty()) {
                    config_.removeFavTrack(nm);
                    // Rebuild the fav list in dir_entries_
                    dir_entries_.clear(); dir_display_.clear();
                    dir_entries_.push_back("[Back]"); dir_display_.push_back("[Back]");
                    for (const auto& fp : config_.fav_tracks) {
                        dir_entries_.push_back(fp);
                        std::string disp = browserFileLabel(fp);
                        dir_display_.push_back(foldForDisplay(disp.empty() ? fp : disp));
                    }
                    if (dir_cursor_ >= (int)dir_entries_.size())
                        dir_cursor_ = std::max(0, (int)dir_entries_.size() - 1);
                }
            }
            if (focus_ == Pane::DirBrowser && in_radio_
                && dir_cursor_ < (int)dir_entries_.size()) {
                const std::string& nm = dir_entries_[(size_t)dir_cursor_];
                if (nm != "[Back]" && !nm.empty()) {
                    config_.removeRadioStation(nm);
                    dir_entries_.clear(); dir_display_.clear();
                    dir_entries_.push_back("[Back]"); dir_display_.push_back("[Back]");
                    for (const auto& st : config_.radio_stations) {
                        dir_entries_.push_back(st);
                        dir_display_.push_back(foldForDisplay(stationLabel(st)));
                    }
                    if (dir_cursor_ >= (int)dir_entries_.size())
                        dir_cursor_ = std::max(0, (int)dir_entries_.size() - 1);
                }
            }
            if (focus_ == Pane::DirBrowser && in_podcasts_ && !in_podcast_feed_
                && dir_cursor_ < (int)dir_entries_.size()) {
                const std::string& nm = dir_entries_[(size_t)dir_cursor_];
                if (nm != "[Back]" && !nm.empty()) {
                    int keep = dir_cursor_;
                    config_.removePodcastFeed(nm);
                    config_.save();                    // persist the removal so it survives restart
                    showPodcastFeedList();
                    dir_cursor_ = std::clamp(keep, 0, std::max(0, (int)dir_entries_.size() - 1));
                }
            }
            if (focus_ == Pane::DirBrowser && in_podcasts_ && in_podcast_feed_
                && dir_cursor_ >= 1) {
                deleteEpisodeDownload(dir_cursor_ - 1);   // level 2: delete this episode's cached file
            }
            if (focus_ == Pane::DirBrowser && in_books_
                && dir_cursor_ < (int)dir_entries_.size()) {
                const std::string& nm = dir_entries_[(size_t)dir_cursor_];
                if (nm != "[Back]" && !nm.empty()) {
                    config_.removeAudiobook(nm);
                    config_.save();
                    dir_entries_.clear(); dir_display_.clear();
                    dir_entries_.push_back("[Back]"); dir_display_.push_back("[Back]");
                    for (const auto& bk : config_.audiobooks) {
                        dir_entries_.push_back(bk);
                        std::string disp = fs::path(bk).filename().string();
                        dir_display_.push_back(foldForDisplay(disp.empty() ? bk : disp));
                    }
                    if (dir_cursor_ >= (int)dir_entries_.size())
                        dir_cursor_ = std::max(0, (int)dir_entries_.size() - 1);
                }
            }
            break;
        case 'o':
            // Cycle playlist sort mode
            if (refuseInCdView()) break;
            viewed().cycleSort();
            pl_cursor_ = (int)viewed().current();
            break;
        case 'O':
            // Cycle browser sort mode
            browser_sort_ = static_cast<BrowserSort>(((int)browser_sort_ + 1) % 3);
            refreshDir();
            break;
        case 'b':
            // Cursor on an audiobook file in the normal browser -> toggle in [Books].
            if (focus_ == Pane::DirBrowser
                && !in_drive_list_ && !in_recent_ && !in_favs_ && !in_radio_ && !in_podcasts_ && !in_books_
                && (!in_library_ || libnav::rowIsPath(lib_nav_.level))
                && dir_cursor_ < (int)dir_entries_.size()) {
                const std::string& nm = dir_entries_[(size_t)dir_cursor_];
                // A library row is ALREADY absolute, so it is resolved rather than
                // joined to current_dir_. Levels 1-2 never reach here (the term above),
                // which matters because the join would construct fs::path from tag text.
                std::string full = in_library_
                                 ? libraryRowPath()
                                 : (fs::path(nm).is_absolute() ? nm
                                    : (fs::path(current_dir_) / nm).string());
                if (!full.empty() && PlaylistManager::isAudiobook(full) && fs::exists(full)) {
                    if (config_.isSavedBook(full)) {
                        config_.removeAudiobook(full);
                        showTrackToast("Removed from Books", "", "");
                    } else {
                        config_.addAudiobook(full);
                        showTrackToast("Added to Books", fs::path(full).filename().string(), "");
                    }
                    config_.save();
                    break;                       // handled; don't also bookmark the dir
                }
            }
            // Add current directory to bookmarks (not available from [Drives] list)
            if (!in_drive_list_ && !in_recent_ && !in_radio_ && !in_podcasts_ && !in_library_ && !current_dir_.empty()) {
                // Don't bookmark CD drive roots - physical drives are volatile
#ifdef _WIN32
                std::string dp = current_dir_;
                if (dp.back() != '\\') dp += '\\';
                std::wstring wdp(dp.begin(), dp.end());
                if (GetDriveTypeW(wdp.c_str()) == DRIVE_CDROM) break;
#endif
                auto& bm = config_.bookmarks;
                if (std::find(bm.begin(), bm.end(), current_dir_) == bm.end())
                    bm.push_back(current_dir_);
            }
            break;
        case 'B':
            // Show bookmarks popup
            if (right_pane_ == RightPane::Bookmarks) {
                right_pane_ = RightPane::Playlist;
            } else {
                right_pane_ = RightPane::Bookmarks;
                bookmark_cursor_ = 0;
            }
            break;
        case 'g': case 'G':
            // Inside [Library] this is the genre list; everywhere else it stays
            // goto-directory. The d/D-in-[Podcasts] pattern: a key that means something
            // else where it has nothing to do, since a library section has no
            // directories to go to.
            //
            // The g/G ALIAS IS KEPT INTACT rather than split. Most letter pairs in this
            // handler are aliases, and taking a Shift+letter means splitting one - which
            // would leave G doing goto-directory inside a section where that is exactly
            // as meaningless as it is for g.
            if (ui_overlay_ == UIOverlay::None && focus_ == Pane::DirBrowser
                && in_library_ && !lib_scan_running_) {
                // Slice 16: a TOGGLE, through libnav, exactly as '%' goes through
                // cycleStats. This used to assign the level directly, which is what
                // made it the one view key with no way back.
                libnav::toggleGenres(lib_nav_);
                populateLevel();
                redraw_needed_.store(true);
                break;
            }
            gotoOpen(); break;
        case '\\':   // focus-aware list search - pick-to-jump (never a filter)
            // Same modal guard as the other input-bar keys; the goto machinery
            // supplies the input line, cursor, backspace, and Esc for free. The
            // ONLY read of pane identity: focus_ picks the source (Playlist vs the
            // browser's dir_display_, which covers every browser sub-mode at once).
            if (ui_overlay_ == UIOverlay::None) {
                search_source_ = (focus_ == Pane::DirBrowser)
                    ? SearchSource::Browser : SearchSource::Playlist;
                openInputBar(InputMode::PlaylistSearch, "");
            }
            break;
        case '|':   // Shift+\ - search the WHOLE COLLECTION
            // The pair reads itself: '\' searches what you are looking at, '|' searches
            // everything you have. Same key, shifted, escalating scope.
            //
            // NOT '/': that key already means "find something NEW ONLINE" (station
            // search, Podcast Index), which is the opposite of searching what you
            // already own - the codebase draws that distinction explicitly and this
            // keeps it. And not a bare F-key: '|' is plain printable ASCII, so it
            // arrives as itself on both wingui and ncursesw with no terminfo involved,
            // which is exactly what F11 could not promise.
            //
            // Works from the folder browser too, not just inside [Library]: finding a
            // track without knowing where it lives should not require first navigating
            // to where you do not know it is.
            if (ui_overlay_ == UIOverlay::None && focus_ == Pane::DirBrowser
                && config_.library) {
                if (!in_library_) enterLibrarySection();   // arrive, then search
                if (lib_scan_running_) {
                    showTrackToast("Still scanning the library", "Esc to cancel", "");
                    break;
                }
                libnav::beginSearch(lib_nav_, "");         // remembers the level to return to
                showLibrarySearch();
                openInputBar(InputMode::LibrarySearch, "");
            }
            break;
        case '@': {  // make this folder a library folder, or stop it being one
            // '@' reads as "this location", it is plain printable ASCII so it needs no
            // cross-platform proof (the '|' precedent), and the sweep confirmed it
            // unbound - re-run against the tree rather than trusting the survey, since
            // the last one handed over said '?' was free and '?' is the Help pane.
            //
            // FOLDER BROWSER ONLY, on a directory row. The mirror of 'g': a key that
            // means something where it has something to do. Inside [Library] there are
            // no directories to make a root of.
            if (ui_overlay_ != UIOverlay::None || focus_ != Pane::DirBrowser) break;
            if (!config_.library) { libRootReject("The library is switched off"); break; }
            if (in_library_ || in_drive_list_ || in_recent_ || in_favs_
                || in_radio_ || in_podcasts_ || in_books_) break;
            if (lib_scan_running_) { libRootReject("A library scan is already running"); break; }
            if (dir_cursor_ < 0 || dir_cursor_ >= (int)dir_entries_.size()) break;
            const std::string& nm = dir_entries_[(size_t)dir_cursor_];
            if (nm.empty() || nm == ".." || nm == "[Back]" || nm.front() == '[') break;
            namespace fsx = std::filesystem;
            std::string cand = fsx::path(nm).is_absolute()
                             ? nm : (fsx::path(current_dir_) / nm).string();
            std::error_code dec;
            if (!fsx::is_directory(fsx::path(cand), dec) || dec) {
                libRootReject("Only a folder can be a library folder");
                break;
            }
            lib_root_candidate_ = libidx::detail::normaliseRoot(cand);
            lib_root_removing_  = isLibraryRoot(lib_root_candidate_);
            ui_overlay_ = UIOverlay::LibraryRoot;
            redraw_needed_.store(true);
            break;
        }
        case '%':   // cycle the stat views: most played -> never played -> back out
            // SECTION-SCOPED, and it has to be. 'p' was rejected for this: previous-track
            // is a transport control, music playing while browsing is the normal state,
            // and [Library] is precisely where someone reaches for it. '%' is unbound
            // (swept: every case label AND every pre-switch if - which is how '?' turned
            // out to be the Help pane and not free at all), it reads as statistics, and
            // it is plain printable ASCII so it needs no cross-platform proof. The '|'
            // precedent exactly.
            if (ui_overlay_ == UIOverlay::None && focus_ == Pane::DirBrowser
                && in_library_ && !lib_scan_running_) {
                libnav::cycleStats(lib_nav_);
                populateLevel();
                redraw_needed_.store(true);
            }
            break;
        case 's':
            audio_.stop(); break;
        case 'S': {
            // Shift+S: save the playlist pane to a container - the SaveM3U bar (type
            // name + path, the extension picks the format). If the browser cursor is on
            // a playlist file, open the reformat popup instead (with the plain save
            // still reachable from inside it via [S]).
            std::string pl_file;
            if (focus_ == Pane::DirBrowser) {
                std::string p = browserEntryPath(dir_cursor_);
                if (!p.empty()) {
                    std::string e = fs::path(p).extension().string();
                    for (auto& c : e) c = (char)std::tolower((unsigned char)c);
                    if (e == ".m3u" || e == ".m3u8" || e == ".pls" || e == ".xspf")
                        pl_file = p;
                }
            }
            if (!pl_file.empty()) {                 // reformat popup for the focused file
                plexp_src_ = pl_file; plexp_focus_ = 0;
                ui_overlay_ = UIOverlay::PlaylistFormat; redraw_needed_.store(true);
            } else if (!viewed().empty()) {        // original pane save, unchanged
                openInputBar(InputMode::SaveM3U, (fs::path(current_dir_) / "playlist.m3u").string());
            }
            break;
        }
        case 'l': case 'L':
            openInputBar(InputMode::LoadM3U, current_dir_); break;
        case '!':
            config_.toast_enabled = !config_.toast_enabled;
            break;
        case 'c': case 'C':
            if (focus_ == Pane::Playlist) {
                if (refuseInCdView()) break;
                // The loaded disc plays from its own list and has no part in this.
                bool was_playing = audio_.state() != PlaybackState::Stopped && !deck_.discPlays();
                viewed().clear();
                if (viewed_ == lists_.playing()) {     // what another list plays has none either
                    deck_.dropSession();
                    if (was_playing) audio_.stop();
                }
                pl_cursor_ = 0; pl_scroll_ = 0;
            }
            break;
        case 'r': case 'R':
            // The repeat-change callback (main.cpp, playlist.setRepeatChanged)
            // pushes the audio-side flag and clears the armed next on entering
            // One - this handler no longer syncs manually, so no route into a
            // mode change can forget.
            playlist_.cycleRepeat();
            break;
        case 'z':
            playlist_.toggleShuffle(); break;
        case 'u':   // convert-core: mark/unmark the focused browser file
            if (focus_ == Pane::DirBrowser) {
                std::string p = browserEntryPath(dir_cursor_);
                if (!p.empty() && convertSupportedInput(p)) {
                    bool now = marked_.toggle(p);
                    // Status row, yellow, ~2s - the same treatment as the CD rip
                    // marking below, and for the same reason: marking is in-place
                    // state you watch while working down a list, not a
                    // notification. foldForDisplay because this one is a real
                    // filename rather than a synthetic row label.
                    status_msg_ = (now ? "Marked " : "Unmarked ")
                                + foldForDisplay(fs::path(p).filename().string());
                    status_msg_ticks_  = 0;
                    status_msg_yellow_ = true;
                    status_short_pin_  = status_msg_;
                    redraw_needed_.store(true);
                }
            } else if (focus_ == Pane::Playlist) {
                // CD-S3: the same key, in the pane where CD tracks actually live.
                // `u` was a no-op here, so this costs no new binding. Only CD rows
                // respond; every other playlist row stays inert exactly as before.
                if (pl_cursor_ >= 0 && pl_cursor_ < (int)shown().size()) {
                    const std::string& p = shown().at((size_t)pl_cursor_).path;
                    if (isLoadedCDPath(p)) {
                        bool now = cd_sel_.toggle(p);
                        // Lower-left status row, yellow, ~2s - NOT a toast. This
                        // is in-place state the user is looking straight at while
                        // they work down the list, the same reason F6 and Ctrl+K
                        // confirm on the status row instead of notifying.
                        status_msg_ = (now ? "Marked " : "Unmarked ")
                                    + p.substr(p.find(':') + 1);
                        status_msg_ticks_  = 0;
                        status_msg_yellow_ = true;
                        status_short_pin_  = status_msg_;
                        redraw_needed_.store(true);
                    }
                }
            }
            break;
        case 'U':
            // CD-S3: `U` already means "clear marks"; it now clears the marks of
            // the pane you are LOOKING AT. Previously it cleared the browser's set
            // from any pane, which after the change above would have cleared the
            // convert marks while leaving the CD selection standing - the opposite
            // of what the user just asked for.
            if (focus_ == Pane::Playlist && !cd_sel_.empty()) {
                cd_sel_.clear();
                // Same treatment as the toggle above: it confirms the same state.
                status_msg_        = "Rip selection cleared";
                status_msg_ticks_  = 0;
                status_msg_yellow_ = true;
                status_short_pin_  = status_msg_;
                redraw_needed_.store(true);
            } else if (focus_ != Pane::Playlist && !marked_.empty()) {
                marked_.clear();
                status_msg_        = "Marks cleared";
                status_msg_ticks_  = 0;
                status_msg_yellow_ = true;
                status_short_pin_  = status_msg_;
                redraw_needed_.store(true);
            }
            break;
        case 'x': {  // convert-core: open the convert scope chooser (or cancel a run)
            if (ui_overlay_ != UIOverlay::None) break;
            if (convert_job_.running()) {
                convert_job_.cancel();
                rip_status_ = "Convert: cancelling (finishing nothing mid-file)...";
                rip_msg_ticks_ = 0; redraw_needed_.store(true);
                break;
            }
            convert_single_.clear(); convert_src_dir_.clear(); convert_pl_file_.clear();
            if (focus_ == Pane::DirBrowser) {
                std::string p = browserEntryPath(dir_cursor_);
                if (!p.empty() && convertSupportedInput(p)) convert_single_ = p;
                if (!p.empty()) {   // [5] audio transcode: a playlist file under the cursor
                    std::string e = fs::path(p).extension().string();
                    for (auto& c : e) c = (char)std::tolower((unsigned char)c);
                    if (e == ".m3u" || e == ".m3u8" || e == ".pls" || e == ".xspf")
                        convert_pl_file_ = p;
                }
                if (!in_drive_list_ && !in_radio_ && !in_podcasts_ && !in_favs_ && !in_recent_ && !in_books_ && !in_library_ && !in_cue_)
                    convert_src_dir_ = current_dir_;
            }
            if (convert_single_.empty() && convert_src_dir_.empty() && marked_.empty()
                && convert_pl_file_.empty() && viewed().size() == 0) {
                showTrackToast("Convert", "No file, folder, marks, or playlist here", "");
                break;
            }
            convert_scope_ = 0; convert_focus_ = 0;
            ui_overlay_ = UIOverlay::ConvertScope;
            redraw_needed_.store(true);
            break;
        }
        // Manual next/prev - one home (manualNext/manualPrevious); an OS
        // Next/Previous command routes through the same methods (osmedia-seam).
        case 'n': case 'N': manualNext();     break;
        case 'p': case 'P': manualPrevious(); break;
        case '[': requestSeek(-5.0); break;
        case ']': requestSeek(+5.0); break;
        case ',': jumpChapter(-1); break;
        case '.': jumpChapter(+1); break;
        case ';':
            // Toggle the chapter list. Loads chapters for the HIGHLIGHTED row in
            // the FOCUSED pane - a playlist row, a [Books]/browser file, or a
            // downloaded podcast episode - so chapters can be browsed before
            // playing anything. Browsing is exactly when a chapter list is
            // useful: you are deciding what to listen to. (Previously only
            // playlist rows were consulted, so [Books] and [Podcasts] reported
            // "no chapters" without ever looking.)
            if (right_pane_ == RightPane::Chapters) {
                right_pane_ = RightPane::Playlist;
            } else {
                if (focus_ == Pane::Playlist && pl_cursor_ < (int)shown().size()) {
                    refreshChaptersIfNeeded(shown().at((size_t)pl_cursor_).path);
                    chapters_ep_id_.clear();
                } else if (focus_ == Pane::DirBrowser) {
                    if (in_podcasts_ && in_podcast_feed_ && dir_cursor_ >= 1 &&
                        dir_cursor_ - 1 < (int)podcast_episodes_.size()) {
                        // Episode row: chapters come from the downloaded file if it
                        // has them, and otherwise from the document the feed
                        // publishes - so VIEWING no longer needs the audio at all.
                        // (Playing from a chapter still does; that message moved to
                        // the chapter-select handler, where it is still true.)
                        const PodcastEpisode& ep =
                            podcast_episodes_[(size_t)(dir_cursor_ - 1)];
                        std::error_code ec;
                        std::string f  = episodeCacheFile(podcast_feed_url_, ep);
                        std::string id = podcastEpisodeId(ep);
                        bool have_file = fs::exists(f, ec) && fs::file_size(f, ec) > 0;
                        // Point of use, and the only point: is a cached document
                        // present, still from this URL, and still inside the
                        // revalidation window? An unusable one is deleted here.
                        bool have_side = !ep.chapters_url.empty() &&
                                         chaptersSidecarUsable(f, ep.chapters_url);
                        // Holding nothing, re-evaluate from scratch: the file or the
                        // sidecar may have landed since the last ; on this same row,
                        // and the path memo alone would keep answering "empty".
                        if (current_chapters_.empty()) chapters_for_path_.clear();
                        refreshChaptersIfNeeded(f, have_side ? chaptersSidecarPath(f)
                                                             : std::string());
                        chapters_ep_id_          = id;
                        chapters_ep_downloaded_  = have_file;
                        chapters_ep_chapters_url_ = ep.chapters_url;
                        resolveEpisodeArt(ep, chapters_ep_art_url_,
                                          chapters_ep_art_is_feed_,
                                          chapters_ep_art_disk_);
                        if (current_chapters_.empty() && !have_side &&
                            !ep.chapters_url.empty()) {
                            // Nothing in hand, but the feed publishes chapters for
                            // this episode: go and get them WITHOUT blocking the
                            // keypress. The pane opens when they land, if this is
                            // still the row you asked about. Pressing ; again
                            // meanwhile re-states the status and nothing else - the
                            // fetch in flight is never restarted or aborted.
                            chapters_want_ep_id_     = id;
                            chapters_want_url_       = ep.chapters_url;
                            chapters_want_base_      = f;
                            chapters_want_is_browse_ = true;   // explicit request: toast/pane on landing
                            startChaptersFetch();
                            showTrackToast("Loading chapters...", "", "");
                            break;
                        }
                        // Otherwise fall through: open the pane, or say "no chapters"
                        // honestly - nothing embedded, nothing published.
                    } else {
                        std::string p = browserEntryPath(dir_cursor_);
                        if (!p.empty() && PlaylistManager::isSupportedAudio(p)) {
                            refreshChaptersIfNeeded(p);
                            chapters_ep_id_.clear();
                        }
                    }
                }
                if (!current_chapters_.empty()) {
                    // Playing book: open on the chapter under the playhead. Browsed
                    // (not playing) book: the playhead is another file's position -
                    // meaningless here - so open on chapter 1.
                    chapter_cursor_ = (chapters_for_path_ == audio_.currentTrack().path)
                                          ? std::max(0, currentChapterIndex()) : 0;
                    right_pane_ = RightPane::Chapters;
                } else {
                    showTrackToast("No chapters in this track", "", "");
                }
            }
            break;
        case '-': case '_':
            audio_.adjustVolume(-0.05f); break;
        case '=': case '+':
            audio_.adjustVolume(+0.05f); break;
        case '<':
            audio_.setBalance(std::clamp(audio_.balance() - 0.1f, -1.0f, 1.0f)); break;
        case '>':
            audio_.setBalance(std::clamp(audio_.balance() + 0.1f, -1.0f, 1.0f)); break;
        case '`':
            audio_.setBalance(0.0f); break;
        case 'K':   // move track up (was u/U)
            if (focus_ == Pane::Playlist && refuseInCdView()) break;
            if (focus_ == Pane::Playlist && pl_cursor_ < (int)viewed().size()) {
                viewed().moveUp((std::size_t)pl_cursor_);
                if (pl_cursor_ > 0) --pl_cursor_;   // scroll follows via the draw-time invariant
                // Prevent cursor sync from snapping us away
                // Keep the follow-sync from stealing the cursor onto the playing
                // track when the move shifts its row index - we are deliberately
                // moving pl_cursor_ ourselves. Refreshing the marker means the
                // follow-sync sees the new position as already accounted for; if
                // the moved track IS the playing one, cursor and marker move
                // together, so it still rides.
                if (auto npr = nowPlayingRow()) last_now_playing_row_ = (int)*npr;
            }
            break;
        case 'J':   // move track down (was D)
            if (focus_ == Pane::Playlist && refuseInCdView()) break;
            if (focus_ == Pane::Playlist && pl_cursor_ < (int)viewed().size()) {
                viewed().moveDown((std::size_t)pl_cursor_);
                if (pl_cursor_ + 1 < (int)viewed().size()) ++pl_cursor_;   // scroll follows via the invariant
                // Same follow-sync marker refresh as K above.
                if (auto npr = nowPlayingRow()) last_now_playing_row_ = (int)*npr;
            }
            break;
        case 'd':
            if (focus_ == Pane::Playlist && refuseInCdView()) break;
            if (focus_ == Pane::Playlist && pl_cursor_ < (int)viewed().size()) {
                // Stream-aware "is the cursor on the playing row" - nowPlayingRow()
                // folds in the state()!=Stopped check and is not stale in stream mode,
                // so deleting an unrelated row under a stream no longer stops it.
                auto now = nowPlayingRow();
                bool was_playing = now && (size_t)pl_cursor_ == *now;
                viewed().removeAt((size_t)pl_cursor_);
                if (was_playing) audio_.stop();
                // Keep cursor in bounds; scroll re-clamps via the draw-time invariant.
                if (pl_cursor_ >= (int)viewed().size() && pl_cursor_ > 0)
                    --pl_cursor_;
                // Deleting an entry above the playing track shifts current()'s
                // index; resync the marker so the follow logic doesn't read it as
                // a track change and snap the cursor to the playing row.
                // Same for the follow-sync marker (same family as the K/J fix):
                // the deletion shifted the playing row's index, not the track.
                if (auto npr = nowPlayingRow()) last_now_playing_row_ = (int)*npr;
            }
            else if (focus_ == Pane::DirBrowser && in_radio_
                     && dir_cursor_ < (int)dir_entries_.size()) {
                // 'd' also removes a saved station from the [Radio] list (like Del)
                const std::string& nm = dir_entries_[(size_t)dir_cursor_];
                if (nm != "[Back]" && !nm.empty()) {
                    config_.removeRadioStation(nm);
                    dir_entries_.clear(); dir_display_.clear();
                    dir_entries_.push_back("[Back]"); dir_display_.push_back("[Back]");
                    for (const auto& st : config_.radio_stations) {
                        dir_entries_.push_back(st);
                        dir_display_.push_back(foldForDisplay(stationLabel(st)));
                    }
                    if (dir_cursor_ >= (int)dir_entries_.size())
                        dir_cursor_ = std::max(0, (int)dir_entries_.size() - 1);
                }
            }
            else if (focus_ == Pane::DirBrowser && in_podcasts_ && !in_podcast_feed_
                     && dir_cursor_ < (int)dir_entries_.size()) {
                // 'd' also removes a subscribed feed from the [Podcasts] list (like Del)
                const std::string& nm = dir_entries_[(size_t)dir_cursor_];
                if (nm != "[Back]" && !nm.empty()) {
                    int keep = dir_cursor_;
                    config_.removePodcastFeed(nm);
                    config_.save();
                    showPodcastFeedList();
                    dir_cursor_ = std::clamp(keep, 0, std::max(0, (int)dir_entries_.size() - 1));
                }
            }
            else if (focus_ == Pane::DirBrowser && in_podcasts_ && in_podcast_feed_
                     && dir_cursor_ >= 1) {
                deleteEpisodeDownload(dir_cursor_ - 1);   // level 2: delete this episode's cached file
            }
            break;
        case '/':
            // "/ = find something new online" in the section you're in. Radio: station
            // search. Podcasts (feed level): Podcast Index search for new feeds. First
            // use with no credentials -> the reactive signup/enter modal (never a
            // startup nag). '\' stays focus-aware local search; these are distinct.
            if (focus_ == Pane::DirBrowser && in_radio_) {
                openInputBar(InputMode::RadioSearch, "");
            } else if (focus_ == Pane::DirBrowser && in_podcasts_ && !in_podcast_feed_) {
                if (config_.podcastindex_key.empty() || config_.podcastindex_secret.empty()) {
                    ui_overlay_ = UIOverlay::PodcastIndexCreds;
                    redraw_needed_.store(true);
                } else {
                    openInputBar(InputMode::PodcastIndexSearch, "");
                }
            }
            break;
        case 'D':   // Shift+D: download the highlighted episode for offline (podcast list)
            if (focus_ == Pane::DirBrowser && in_podcasts_ && in_podcast_feed_
                && dir_cursor_ >= 1)
                enqueueEpisodeDownload(dir_cursor_ - 1, /*play_when_done=*/false, /*front=*/false);
            break;
        case 'y': case 'Y':   // mark the highlighted episode played / unplayed (toggle)
            // Episode level only. Status change ONLY: the resume position and the
            // downloaded file are left untouched in both directions (setPodcastEpisodePlayed
            // writes just the played flag). The row glyph re-renders the new state.
            if (focus_ == Pane::DirBrowser && in_podcasts_ && in_podcast_feed_
                && dir_cursor_ >= 1 && (size_t)(dir_cursor_ - 1) < podcast_episodes_.size()) {
                const PodcastEpisode& ep = podcast_episodes_[(size_t)(dir_cursor_ - 1)];
                std::string epid = podcastEpisodeId(ep);
                config_.setPodcastEpisodePlayed(epid, !config_.podcastEpisodePlayed(epid));
                config_.save();               // persist across restart
                redraw_needed_.store(true);
            }
            break;
        case 'a': case 'A':
            if (focus_ == Pane::Playlist) {
                // On a track of the loaded disc: which of them, or all.
                if (cd_view_ || cdCursorTrack() >= 0) openCdAdd();
            } else if (in_drive_list_) {
                // On an optical drive: the whole disc, whatever loading a disc is set to
                // do, and without a change of what is on screen.
                const std::string spec = dir_cursor_ >= 0 && dir_cursor_ < (int)dir_entries_.size()
                                       ? opticalSpec(dir_entries_[(size_t)dir_cursor_]) : std::string();
                if (spec.empty()) break;
                if (cdDrive() != spec || deck_.check() != CdDeck::Open::Ready) {
                    const CdDeck::Open o = deck_.load(spec, false);
                    if (o != CdDeck::Open::Ready) {
                        showTrackToast(o == CdDeck::Open::Busy ? "CD drive busy" : "No audio CD in this drive",
                                       o == CdDeck::Open::Busy ? "Try again" : "", "");
                        redraw_needed_.store(true);
                        break;
                    }
                }
                addCdTracks(deck_.allTracks());
            } else if (focus_ == Pane::DirBrowser && in_podcasts_) {
                // Podcasts: 'a' = add a feed by URL, at the FEED level only (mirrors the
                // original '/' scoping). Episode level has no add-feed verb -> explicit
                // no-op: must NOT fall through to the file-add below, which would build
                // current_dir_/<episode-URL> (not a file/dir -> silent accidental no-op,
                // the very trap that made 'a' look "unbound" here).
                if (!in_podcast_feed_)
                    openInputBar(InputMode::PodcastAddUrl, "");
            } else if (focus_ == Pane::DirBrowser && in_library_) {
                // At levels 1-2 this stays an explicit no-op, for the same reason the
                // podcast branch above is explicit: falling through would build
                // current_dir_/<artist>, which is not a file and - worse than the
                // podcast case - THROWS if the tag text is not valid UTF-8.
                //
                // 'a' means the SAME thing at every depth - add what the cursor is on -
                // and only the cursor's subject changes. Level 3 is a track; level 2 is
                // a whole album (LIB-AA); level 1 stays the no-op it was, because an
                // artist is unbounded and appending 400 tracks from one keypress wants a
                // confirmation, which is new UI and its own slice.
                //
                // At level 3 this APPENDS WITHOUT PLAYING, which is the single
                // difference between 'a' and Enter. libraryRowPath() returns empty and
                // silent at level 1, so that case needs no branch of its own.
                if (lib_nav_.level == libnav::Level::Albums) {
                    appendAlbumUnderCursor();
                } else {
                    const std::string p = libraryRowPath();
                    if (!p.empty() && (PlaylistManager::isSupportedAudio(p) || cue::isCuePath(p))) {
                        if (const libidx::LibraryTrack* t = libraryTrackFor(p))
                            viewed().addIndexedTrack(p, t->artist, t->title, t->duration_sec);
                        else
                            viewed().addTrack(p);
                    }
                }
            } else if (focus_ == Pane::DirBrowser && in_cue_) {
                // A track of a cue sheet: add it, without playing - the one
                // difference to Enter, as everywhere. On ".." nothing is under
                // the cursor to add.
                if (cue_album_ && dir_cursor_ >= 1 && (size_t)(dir_cursor_ - 1) < cue_album_->tracks.size()) {
                    const cue::VirtualTrack& vt = cue_album_->tracks[(size_t)(dir_cursor_ - 1)];
                    if (vt.playable) viewed().addTrack(vt.path);
                    else showTrackToast("Track can not be added", foldForDisplay(vt.problem), "");
                }
            } else if (focus_ == Pane::DirBrowser && dir_cursor_ < (int)dir_entries_.size()) {
                fs::path full = fs::path(current_dir_) / dir_entries_[(size_t)dir_cursor_];
                // A cue sheet, or an audio file that carries one: 'a' adds the
                // album, as 'a' on a folder adds the folder.
                if (cue::isSheetFile(full.string()))
                    appendCueAlbum(full.string());
                else if (PlaylistManager::isSupportedAudio(full.string())) {
                    bool album = false;
                    if (cue::mayHoldEmbeddedSheet(full.string())) {
                        const auto a = cue::get(full.string());
                        album = a->ok && a->tracks.size() >= 2;
                    }
                    if (album) appendCueAlbum(full.string());
                    else       viewed().addTrack(full.string());
                }
                else if (fs::is_directory(full))
                    viewed().addDirectoryAsync(full.string());
            }
            break;
        case KEY_DOWN: case 'j': navigateDown(); break;   // J freed for move-down
        case KEY_UP:   case 'k': navigateUp();   break;   // K freed for move-up
        // Page nav for the focused list. The KEY_HOME/KEY_END in handleGotoInput
        // are the goto-bar TEXT-cursor handlers - separate context, no collision
        // (goto_active_ intercepts before this switch).
        case KEY_NPAGE: navigatePage(+1);        break;   // PgDn
        case KEY_PPAGE: navigatePage(-1);        break;   // PgUp
        case KEY_HOME:  navigateHomeEnd(false);  break;
        case KEY_END:   navigateHomeEnd(true);   break;
        case KEY_RIGHT:
            if (focus_ == Pane::Playlist && right_pane_ == RightPane::Playlist
                && (cd_view_ || lists_.count() > 1)) cycleList(+1);
            break;
        case KEY_LEFT:
            if (focus_ == Pane::Playlist && right_pane_ == RightPane::Playlist
                && (cd_view_ || lists_.count() > 1)) { cycleList(-1); break; }
            if (focus_ == Pane::DirBrowser) {
                // In ANY virtual section, Left ascends: one level where the section
                // has levels, out of the section otherwise, and never a move of
                // current_dir_. Exactly what [Back] does, because it is the same
                // function. Only a real directory falls through to the parent below.
                if (sectionAscend()) break;
                fs::path p(current_dir_);
                if (p.parent_path() == p) {
                    enterDriveList();
                } else {
                    fs::path parent = p.parent_path();
                    if (!parent.empty() && parent.string() != current_dir_) {
                        current_dir_ = parent.string();
                        dir_cursor_ = 0; dir_scroll_ = 0; refreshDir();
                    }
                }
            }
            break;
        case '\n': case KEY_ENTER: case '\r':
            activateSelection(); break;
        default: break;
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// Goto-directory input bar
// ─────────────────────────────────────────────────────────────────────────────
void UIManager::gotoOpen() {
    openInputBar(InputMode::Goto, current_dir_);
}

void UIManager::openInputBar(InputMode mode, const std::string& initial) {
    goto_active_ = true;
    input_mode_  = mode;
    goto_input_  = initial;
    goto_cursor_ = (int)goto_input_.size();
    tab_matches_.clear();
    tab_idx_    = -1;
    tab_prefix_ = "";
    text_keys_.reset();
    curs_set(1);
    redraw_needed_.store(true);
}

void UIManager::gotoClose(bool commit) {
    curs_set(0);
    goto_active_ = false;
    if (commit) {
        std::string target = goto_input_;
        // Strip trailing separator - but preserve drive roots (e.g. "G:\")
        // A bare "G:" without separator is not a valid Windows path
        auto is_drive_root = [](const std::string& s) {
            return s.size() == 3 && std::isalpha((unsigned char)s[0])
                   && s[1] == ':' && (s[2] == '\\' || s[2] == '/');
        };
        while (target.size() > 1 && !is_drive_root(target)
               && (target.back() == '/' || target.back() == '\\'))
            target.pop_back();

        switch (input_mode_) {
            case InputMode::Goto: {
                // Check if target is a playlist file
                std::string ext = fs::path(target).extension().string();
                for (char& c : ext) c = (char)std::tolower((unsigned char)c);
                bool is_playlist = (ext == ".m3u" || ext == ".m3u8" ||
                                    ext == ".pls" || ext == ".xspf");

                if (is_playlist && fs::exists(target)) {
                    std::size_t before = viewed().size();
                    viewed().loadPlaylist(target);
                    std::size_t after  = viewed().size();
                    if (int miss = viewed().lastLoadMissing(); miss > 0)
                        showTrackToast("Playlist loaded", std::to_string(miss) + " file(s) not found", "");
                    if (after > before) {
                        // Jump to the first genuinely-new entry (trust the size
                        // delta, not the line count - dedup may drop duplicates).
                        setCdView(false);
                        pl_cursor_ = (int)before;   // scroll placed by the draw-time invariant
                        if (audio_.state() == PlaybackState::Stopped) {
                            playViewed();
                            playlist_.selectAt(before);
                            if (auto path = playlist_.currentPath(); path.has_value()) {
                                audio_.play(path.value());
                            }
                        }
                    } else {
                        // All duplicates / none on disk - keep the view valid.
                        if (!cd_view_ && pl_cursor_ >= (int)after) pl_cursor_ = std::max(0, (int)after - 1);
                    }
                } else if (fs::exists(target) && fs::is_directory(target)) {
                    current_dir_   = target;
                    dir_cursor_    = 0;
                    dir_scroll_    = 0;
                    in_drive_list_ = false;
                    refreshDir();
                }
                break;
            }
            case InputMode::RecDir: {
                // Stream-record R2: [D] from the [Rec] panel. Session override
                // only (never written back to config); empty submit keeps the
                // derived default. Reopen the panel with the new value.
                rec_dir_ = target;
                ui_overlay_ = UIOverlay::RecPanel;
                redraw_needed_.store(true);
                break;
            }
            case InputMode::PlaylistName: {
                std::string name = plstore::cleanName(goto_input_);
                if (name.empty() && lists_name_for_ == NameFor::New) name = lists_.freeName();
                if (name.empty()) break;                     // nothing typed: nothing done
                if (lists_name_for_ == NameFor::Rename) lists_.rename(lists_name_id_, name);
                else if (lists_name_for_ == NameFor::Copy) {
                    if (const int made = lists_.copy(lists_name_id_, name); made != 0)
                        lists_cursor_ = (int)lists_.placeOf(made);
                } else {
                    showList(lists_.add(name));              // there it is, to be filled
                }
                redraw_needed_.store(true);
                break;
            }
            case InputMode::RecOffset: {
                // split-trim: [T] from the [Rec] panel. Clamp 0-5000 (lead is
                // reserved - negative folds to 0); junk keeps the prior value.
                try { rec_offset_ms_ = std::clamp(std::stoi(target), 0, 5000); }
                catch (...) {}
                ui_overlay_ = UIOverlay::RecPanel;
                redraw_needed_.store(true);
                break;
            }
            case InputMode::SaveM3U: {
                // Default to .m3u if no recognised playlist extension given
                std::string ext = fs::path(target).extension().string();
                for (char& c : ext) c = (char)std::tolower((unsigned char)c);
                if (ext != ".m3u" && ext != ".m3u8" && ext != ".pls" && ext != ".xspf")
                    target += ".m3u";
                viewed().savePlaylist(target);
                break;
            }
            case InputMode::LoadM3U: {
                std::size_t before = viewed().size();
                viewed().loadPlaylist(target);
                std::size_t after  = viewed().size();
                if (int miss = viewed().lastLoadMissing(); miss > 0)
                    showTrackToast("Playlist loaded", std::to_string(miss) + " file(s) not found", "");
                if (after > before) {
                    // Jump to the first genuinely-new entry. Dedup may have
                    // dropped some lines, so trust the size delta rather than
                    // the raw line count returned by loadPlaylist().
                    setCdView(false);
                    pl_cursor_ = (int)before;   // scroll placed by the draw-time invariant
                    if (audio_.state() == PlaybackState::Stopped) {
                        playViewed();
                        playlist_.selectAt(before);
                        if (auto path = playlist_.currentPath(); path.has_value()) {
                            audio_.play(path.value());
                        }
                    }
                } else {
                    // Nothing new was appended (every track was already present,
                    // or none existed on disk). Keep the view on-screen instead
                    // of scrolling past the end and blanking the pane.
                    if (!cd_view_ && pl_cursor_ >= (int)after) pl_cursor_ = std::max(0, (int)after - 1);
                }
                break;
            }
            case InputMode::StreamURL: {
                std::string url = goto_input_;
                // Trim whitespace (paste artifacts)
                while (!url.empty() && (url.front() == ' ' || url.front() == '\t'))
                    url.erase(url.begin());
                while (!url.empty() && (url.back() == ' ' || url.back() == '\t' ||
                                        url.back() == '\r' || url.back() == '\n'))
                    url.pop_back();
                // Collapse an accidental doubled scheme (e.g. prefilled + pasted)
                if (url.rfind("https://https://", 0) == 0)     url.erase(0, 8);
                else if (url.rfind("http://http://", 0) == 0)  url.erase(0, 7);
                if (!url.empty()) {
                    // Stash the cleaned URL and chain to an optional name prompt.
                    // The actual add/persist/play happens on StreamName submit so a
                    // user-supplied name can label the station (blank = derived label).
                    pending_stream_url_ = url;
                    openInputBar(InputMode::StreamName, "");
                }
                break;
            }
            case InputMode::PodcastAddUrl: {
                std::string url = goto_input_;
                while (!url.empty() && (url.front() == ' ' || url.front() == '\t'))
                    url.erase(url.begin());
                while (!url.empty() && (url.back() == ' ' || url.back() == '\t' ||
                                        url.back() == '\r' || url.back() == '\n'))
                    url.pop_back();
                if (!url.empty())
                    startPodcastFetch(url, PodcastFetchPurpose::Subscribe);   // fetch+parse off the UI thread
                break;
            }
            case InputMode::StreamName: {
                std::string name = goto_input_;
                while (!name.empty() && (name.front() == ' ' || name.front() == '\t'))
                    name.erase(name.begin());
                while (!name.empty() && (name.back() == ' ' || name.back() == '\t' ||
                                         name.back() == '\r' || name.back() == '\n'))
                    name.pop_back();
                std::string url = pending_stream_url_;
                pending_stream_url_.clear();
                if (!url.empty()) {
                    // Supplied name -> "RADIO: <name>" (keeps the station-signalling
                    // prefix); blank -> today's URL-derived label. Name is in-session
                    // only for now - persistence needs the Config schema change.
                    std::string label = name.empty() ? radioLabel(url)
                                                      : ("RADIO: " + foldForDisplay(name));
                    config_.addRadioStation(url, name);   // persist URL + name, show in [Radio]
                    config_.save();                       // flush now so the name survives restart

                    // Append as a playlist entry (visible, removable, re-selectable),
                    // jump to it, reveal the playlist pane, then play. Coexists with
                    // existing file/CD entries; addStream dedups by URL.
                    playViewed();
                    std::size_t idx = playlist_.addStream(url, label);
                    setCdView(false);
                    pl_cursor_  = (int)idx;   // scroll placed by the draw-time invariant
                    right_pane_ = RightPane::Playlist;
                    playlist_.selectAt(idx);
                    audio_.beginStream(url);   // non-blocking; connects on a worker thread
                    showTrackToast("Negotiating Radio Stream...", label, "");
                }
                break;
            }
            case InputMode::RadioSearch: {
                std::string q = goto_input_;
                while (!q.empty() && (q.front() == ' ' || q.front() == '\t')) q.erase(q.begin());
                while (!q.empty() && (q.back() == ' ' || q.back() == '\t' ||
                                      q.back() == '\r' || q.back() == '\n')) q.pop_back();
                if (!q.empty()) {
                    radio_results_   = RadioBrowser::search(q, 30);   // synchronous, bounded
                    in_cue_          = false;   // a search started from inside a cue sheet leaves it
                    in_radio_        = true;
                    in_radio_search_ = true;
                    dir_entries_.clear(); dir_display_.clear();
                    dir_entries_.push_back("[Back]"); dir_display_.push_back("[Back]");
                    for (const auto& r : radio_results_) {
                        dir_entries_.push_back(r.url);
                        std::string meta;
                        if (r.bitrate > 0)          meta  = std::to_string(r.bitrate) + "k";
                        if (!r.codec.empty())       meta += (meta.empty() ? "" : " ") + r.codec;
                        if (!r.country.empty())     meta += (meta.empty() ? "" : ", ") + r.country;
                        std::string info = r.name + (meta.empty() ? "" : "  (" + meta + ")");
                        dir_display_.push_back(foldForDisplay(info));
                    }
                    dir_cursor_ = 0; dir_scroll_ = 0;
                    if (radio_results_.empty())
                        showTrackToast("No stations found", q, "");
                }
                break;
            }
            case InputMode::LastfmKey: {
                std::string k = goto_input_;
                while (!k.empty() && (k.front()==' '||k.front()=='\t')) k.erase(k.begin());
                while (!k.empty() && (k.back()==' '||k.back()=='\t'||k.back()=='\r'||k.back()=='\n')) k.pop_back();
                if (!k.empty()) {
                    config_.lastfm_key = k;
                    openInputBar(InputMode::LastfmSecret, "");   // chain to secret prompt
                }
                break;
            }
            case InputMode::LastfmSecret: {
                std::string sec = goto_input_;
                while (!sec.empty() && (sec.front()==' '||sec.front()=='\t')) sec.erase(sec.begin());
                while (!sec.empty() && (sec.back()==' '||sec.back()=='\t'||sec.back()=='\r'||sec.back()=='\n')) sec.pop_back();
                if (!sec.empty()) {
                    config_.lastfm_secret = sec;
                    config_.save();           // creds persisted
                    lastfmBeginAuth();        // start browser authorization
                }
                break;
            }
            case InputMode::PodcastIndexSearch: {
                std::string q = goto_input_;
                while (!q.empty() && (q.front()==' '||q.front()=='\t')) q.erase(q.begin());
                while (!q.empty() && (q.back()==' '||q.back()=='\t'||q.back()=='\r'||q.back()=='\n')) q.pop_back();
                if (!q.empty()) startPodcastIndexSearch(q);   // async worker; poll installs results
                break;
            }
            case InputMode::PodcastIndexKey: {
                std::string k = goto_input_;
                while (!k.empty() && (k.front()==' '||k.front()=='\t')) k.erase(k.begin());
                while (!k.empty() && (k.back()==' '||k.back()=='\t'||k.back()=='\r'||k.back()=='\n')) k.pop_back();
                if (!k.empty()) {
                    config_.podcastindex_key = k;
                    openInputBar(InputMode::PodcastIndexSecret, "");   // chain to secret prompt
                }
                break;
            }
            case InputMode::PodcastIndexSecret: {
                std::string sec = goto_input_;
                while (!sec.empty() && (sec.front()==' '||sec.front()=='\t')) sec.erase(sec.begin());
                while (!sec.empty() && (sec.back()==' '||sec.back()=='\t'||sec.back()=='\r'||sec.back()=='\n')) sec.pop_back();
                if (!sec.empty()) {
                    config_.podcastindex_secret = sec;
                    config_.save();           // creds persisted (secret protected at rest)
                    openInputBar(InputMode::PodcastIndexSearch, "");   // straight into searching
                }
                break;
            }
            case InputMode::ListenBrainzToken: {
                std::string tok = goto_input_;
                while (!tok.empty() && (tok.front()==' '||tok.front()=='\t')) tok.erase(tok.begin());
                while (!tok.empty() && (tok.back()==' '||tok.back()=='\t'||tok.back()=='\r'||tok.back()=='\n')) tok.pop_back();
                if (!tok.empty()) {
                    showTrackToast("ListenBrainz: validating token...", "", "");
                    startListenBrainzValidate(tok);   // async; result applied on next tick (never blocks UI)
                }
                break;
            }
            // Slice 7: the results are ALREADY on screen - they narrowed on every
            // keystroke - so Enter simply closes the bar and hands the pane back with
            // the cursor on the first result. Nothing to run here; the work happened
            // while typing. This case exists so the mode is handled explicitly rather
            // than falling into Goto's path-completion behaviour.
            case InputMode::LibrarySearch:
                focus_ = Pane::DirBrowser;
                break;
            case InputMode::PlaylistSearch: {
                // Use goto_input_ raw, NOT the separator-stripped `target` - the
                // stripping above is path-mode behaviour and would mangle a query
                // ending in '/' or '\'. Match case-insensitively against the row's
                // display text (WYSIWYG: exactly what's on screen). search_source_
                // (set from focus_ at \-time) picks the list; the browser source
                // covers dirs, feeds, episodes, radio, books, favs, recent, drives
                // in one branch (all funnel through dir_display_) - NOT the in_*
                // sub-mode flags. search_labels_ mirrors the matched text for the
                // pick UI's validate-on-use guard.
                std::string q = goto_input_;
                for (char& c : q) c = (char)std::tolower((unsigned char)c);
                search_results_.clear();
                search_labels_.clear();
                search_query_ = goto_input_;
                const bool browse = (search_source_ == SearchSource::Browser);
                const std::size_t n = browse ? dir_display_.size() : shown().size();
                if (!q.empty()) {
                    for (std::size_t i = 0; i < n; ++i) {
                        const std::string& row = browse ? dir_display_[i]
                                                        : shown().at(i).display_title;
                        std::string disp = row;
                        for (char& c : disp) c = (char)std::tolower((unsigned char)c);
                        if (disp.find(q) != std::string::npos) {
                            search_results_.push_back(i);
                            search_labels_.push_back(row);   // snapshot for validate-on-use
                        }
                    }
                }
                if (search_results_.empty()) {
                    // Status line (not a toast): name the query AND the list searched,
                    // so a not-found from the now focus-aware \ never reads as flaky and
                    // a misroute (searched the wrong pane) is visible at a glance.
                    status_msg_ = browse
                        ? ("No match for \"" + goto_input_ + "\" in browser: " + browserSectionLabel())
                        : ("No match for \"" + goto_input_ + "\" in playlist");
                    status_msg_ticks_  = 0;
                    status_msg_yellow_ = true;
                } else if (search_results_.size() == 1) {
                    // Single hit: jump straight, skip the overlay.
                    if (browse) jumpToBrowserIndex(search_results_[0]);
                    else        jumpToPlaylistIndex(search_results_[0]);
                } else {
                    search_cursor_ = 0;
                    right_pane_ = RightPane::SearchResults;
                }
                break;
            }
        }
    }
    tab_matches_.clear();
    tab_idx_    = -1;
    redraw_needed_.store(true);
}

std::vector<std::string> UIManager::gotoGetMatches(const std::string& partial) const {
    std::vector<std::string> matches;
    fs::path p(partial);
    // Determine directory to search and prefix to match
    fs::path search_dir;
    std::string stem;
    if (partial.empty() || partial == "/" || partial == "\\") {
        search_dir = partial.empty() ? "." : partial;
        stem = "";
    } else if (fs::is_directory(p)) {
        // Exact dir - list its children
        search_dir = p;
        stem = "";
    } else {
        search_dir = p.parent_path().empty() ? fs::path(".") : p.parent_path();
        stem = p.filename().string();
    }

    std::string stem_lower = stem;
    std::transform(stem_lower.begin(), stem_lower.end(), stem_lower.begin(), ::tolower);

    try {
        for (const auto& de : fs::directory_iterator(search_dir)) {
            bool is_dir = de.is_directory();
            // In LoadM3U mode also match .m3u files; otherwise dirs only
            bool is_m3u = false;
            if (!is_dir && de.is_regular_file()) {
                std::string ext = de.path().extension().string();
                std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
                is_m3u = (ext == ".m3u" || ext == ".m3u8" || ext == ".pls" || ext == ".xspf");
            }
            if (!is_dir && !is_m3u) continue;
            std::string name = de.path().filename().string();
            std::string name_lower = name;
            std::transform(name_lower.begin(), name_lower.end(), name_lower.begin(), ::tolower);
            if (stem.empty() || name_lower.substr(0, stem_lower.size()) == stem_lower) {
                std::string full = de.path().string();
                // Normalise separators to backslash on Windows
#ifdef _WIN32
                for (auto& c : full) if (c == '/') c = '\\';
#endif
                matches.push_back(full);
            }
        }
    } catch (...) {}

    std::sort(matches.begin(), matches.end());
    return matches;
}

void UIManager::gotoTabComplete() {
    // First Tab press - compute matches
    if (tab_idx_ == -1) {
        tab_prefix_  = goto_input_;
        tab_matches_ = gotoGetMatches(goto_input_);
        if (tab_matches_.empty()) return;
        tab_idx_ = 0;
    } else {
        // Subsequent Tab - cycle forward
        tab_idx_ = (tab_idx_ + 1) % (int)tab_matches_.size();
    }

    goto_input_  = tab_matches_[(size_t)tab_idx_];
    // Append separator if it's a directory so user can keep drilling down
    if (fs::is_directory(goto_input_) && goto_input_.back() != '\\' && goto_input_.back() != '/')
        goto_input_ += static_cast<char>(fs::path::preferred_separator);
    goto_cursor_ = (int)goto_input_.size();
}

void UIManager::handleGotoInput(int ch) {
    // Any non-Tab keystroke resets tab-completion cycle
    auto resetTab = [&]() {
        if (tab_idx_ != -1) {
            tab_matches_.clear();
            tab_idx_ = -1;
        }
    };

    switch (ch) {
        case 27:  // Escape
            resetTab();
            gotoClose(false);
            break;
        case '\n': case KEY_ENTER: case '\r':
            resetTab();
            gotoClose(true);
            break;
        case '\t':
            gotoTabComplete();
            break;
        case KEY_BACKSPACE: case 127: case 8:
            resetTab();
            textin::backspace(goto_input_, goto_cursor_);
            break;
        case KEY_DC:
            resetTab();
            textin::del(goto_input_, goto_cursor_);
            break;
        case KEY_LEFT:
            resetTab();
            textin::left(goto_input_, goto_cursor_);
            break;
        case KEY_RIGHT:
            resetTab();
            textin::right(goto_input_, goto_cursor_);
            break;
        case KEY_HOME:
            resetTab();
            goto_cursor_ = 0;
            break;
        case KEY_END:
            resetTab();
            goto_cursor_ = (int)goto_input_.size();
            break;
        default:
            if (textin::insert(goto_input_, goto_cursor_, text_keys_.feed(ch))) resetTab();
            break;
    }
    // LIVE SEARCH (slice 7). One hook at the ONE exit point, so it cannot miss a
    // mutation path - the switch above changes goto_input_ in three separate places.
    //
    // The text compare IS the coalescing, and the reason no debouncer was built: a
    // cursor move, Home, End or Tab leaves the query identical and re-queries nothing.
    // Only typing or deleting costs anything, and that costs half a millisecond on the
    // real collection.
    //
    // goto_active_ is load-bearing: Esc and Enter both call gotoClose inside the switch,
    // which clears the bar, and without this guard the hook would then fire on an emptied
    // query and wipe the results the user just asked for.
    //
    // SLICE 17 adds in_library_. Without it, any path that clears the section flags
    // while this bar is open leaves the bar still bound to LibrarySearch, so the
    // next keystroke repopulated the pane with library results while in_library_
    // was false - the pane then alternated between the folder browser and library
    // rows depending on which ran last. The poll was one such path and is fixed;
    // this term is what makes the bar's own state agree with the pane's regardless.
    if (in_library_ && goto_active_ && input_mode_ == InputMode::LibrarySearch
        && goto_input_ != lib_nav_.query) {
        lib_nav_.query = goto_input_;
        showLibrarySearch();
    }
    redraw_needed_.store(true);
}

void UIManager::toggleFocus() {
    // Defensive: a search-results overlay is bound to the pane it searched, so a focus
    // flip must close it. In practice the pick-list handler captures all input (Tab
    // never reaches here while it's open), so this is belt-and-suspenders - but it keeps
    // the overlay from ever outliving its pane if that capture is later loosened.
    if (right_pane_ == RightPane::SearchResults) {
        right_pane_ = RightPane::Playlist;
        search_results_.clear();
        search_labels_.clear();
    }
    focus_ = (focus_ == Pane::DirBrowser) ? Pane::Playlist : Pane::DirBrowser;
}

// Both branches are now one cursor assignment each, and the two panes read the same.
// The browser's used to nudge dir_scroll_ by hand - `++dir_scroll_` past the bottom,
// `dir_scroll_ = dir_cursor_` past the top. That is not a similar mechanism to the
// invariant, it is the SAME arithmetic: for a single-step move ensureVisible's
// `cursor - visible + 1` is exactly one more than the old scroll. Written twice, it
// was the pattern that let slice 9's defect exist - the paths nobody remembered to
// write it into were the bug.
void UIManager::navigateDown() {
    if (focus_ == Pane::DirBrowser) {
        if (dir_cursor_+1 < (int)dir_entries_.size()) ++dir_cursor_;   // scroll follows via the invariant
    } else {
        if (pl_cursor_+1 < (int)shown().size()) ++pl_cursor_;   // scroll follows via the invariant
    }
}

void UIManager::navigateUp() {
    if (focus_ == Pane::DirBrowser) {
        if (dir_cursor_ > 0) --dir_cursor_;   // scroll follows via the invariant
    } else {
        if (pl_cursor_ > 0) --pl_cursor_;   // scroll follows via the invariant
    }
}

// PgUp/PgDn: move the focused pane's cursor by one visible page (visible-1, the
// standard pager overlap: the old view's last row becomes the new view's first).
// Page size is the REAL pane height via paneVisibleRows, not a constant.
void UIManager::navigatePage(int dir) {
    if (focus_ == Pane::DirBrowser) {
        int n = (int)dir_entries_.size();
        if (n == 0) return;
        int v = std::max(1, paneVisibleRows(win_dir_) - 1);
        dir_cursor_ = std::clamp(dir_cursor_ + dir * v, 0, n - 1);
        // scroll follows via the draw-time invariant
    } else {
        int n = (int)shown().size();
        if (n == 0) return;
        int v = std::max(1, paneVisibleRows(win_playlist_) - 1);
        pl_cursor_ = std::clamp(pl_cursor_ + dir * v, 0, n - 1);
        // scroll follows via the slice-5 draw-time invariant
    }
    redraw_needed_.store(true);
}

// Home/End: cursor to the first / last row of the focused list.
void UIManager::navigateHomeEnd(bool to_end) {
    if (focus_ == Pane::DirBrowser) {
        int n = (int)dir_entries_.size();
        if (n == 0) return;
        dir_cursor_ = to_end ? n - 1 : 0;   // scroll via the invariant
    } else {
        int n = (int)shown().size();
        if (n == 0) return;
        pl_cursor_ = to_end ? n - 1 : 0;   // scroll via the invariant
    }
    redraw_needed_.store(true);
}

void UIManager::activateSelection() {
    if (focus_ == Pane::DirBrowser) {
        if (dir_cursor_ >= (int)dir_entries_.size()) return;
        const auto& name = dir_entries_[(size_t)dir_cursor_];
        if (in_drive_list_) {
            if (name == "[Back]") {
                // Back to the directory we were browsing. enterDriveList never
                // touches current_dir_, so refreshDir lands exactly where the
                // user left - same behaviour [Back] has in every other section.
                sectionAscend();
                return;
            }
            if (name == "[Recent]") {
                // Show recently played as virtual dir
                in_drive_list_ = false;
                in_recent_     = true;
                dir_entries_.clear();
                dir_display_.clear();
                // "[Back]", not "[Drives]". This row has always called refreshDir,
                // which lands in the DIRECTORY BROWSER and not in the drive list, so
                // the old label promised somewhere it never went - and [Recent]'s
                // other entry path pushed "[Back]" for the identical behaviour. One
                // label for one behaviour, and it is now the honest one.
                dir_entries_.push_back("[Back]");
                dir_display_.push_back("[Back]");
                for (const auto& p : config_.recent_tracks) {
                    dir_entries_.push_back(p);
                    std::string disp = browserFileLabel(p);
                    dir_display_.push_back(foldForDisplay(disp.empty() ? p : disp));
                }
                dir_cursor_ = 0; dir_scroll_ = 0;
                return;
            }
            if (name == "[FAVs]") {
                in_drive_list_ = false;
                in_favs_       = true;
                dir_entries_.clear(); dir_display_.clear();
                dir_entries_.push_back("[Back]"); dir_display_.push_back("[Back]");
                for (const auto& fp : config_.fav_tracks) {
                    dir_entries_.push_back(fp);
                    std::string disp = browserFileLabel(fp);
                    dir_display_.push_back(foldForDisplay(disp.empty() ? fp : disp));
                }
                dir_cursor_ = 0; dir_scroll_ = 0;
                return;
            }
            if (name == "[Radio]") {
                in_drive_list_ = false;
                in_radio_      = true;
                showRadioStationList();
                return;
            }
            if (name == "[Podcasts]") { enterPodcastSection(); return; }
            if (name == "[Library]")  { enterLibrarySection(); return; }
            if (name == "[Books]") {
                in_drive_list_ = false;
                in_books_      = true;
                dir_entries_.clear(); dir_display_.clear();
                dir_entries_.push_back("[Back]"); dir_display_.push_back("[Back]");
                for (const auto& bk : config_.audiobooks) {
                    dir_entries_.push_back(bk);
                    std::string disp = fs::path(bk).filename().string();
                    dir_display_.push_back(foldForDisplay(disp.empty() ? bk : disp));
                }
                dir_cursor_ = 0; dir_scroll_ = 0;
                return;
            }
            if (name == "[Bookmarks]") {
                right_pane_      = RightPane::Bookmarks;
                bookmark_cursor_ = 0;
                return;
            }
            activateDrive(name);
            return;
        }

        if (in_recent_) {
            // "[Drives]" is kept alongside "[Back]" deliberately: no [Recent] entry
            // path pushes that row any more, but a config carrying a recent track
            // literally named "[Drives]" would otherwise be treated as a path.
            if (name == "[Drives]" || name == "[Back]") {
                sectionAscend();
                return;
            }
            // Play the selected recent track
            if (trackPathPlayable(name)) {
                playViewed();
                size_t idx = playlist_.addTrack(name);
                playlist_.selectAt(idx);
                if (auto p = playlist_.currentPath(); p.has_value()) {
                    audio_.play(p.value());
                }
            }
            return;
        }
        if (in_radio_) {
            if (name == "[Back]") {
                sectionAscend();      // the SAME path Left takes, at every level
                return;
            }
            // Resolve the station. Search results carry the real station name +
            // uuid (persist the name); saved stations keep their stored name.
            std::string url, uuid;
            if (in_radio_search_) {
                int ri = dir_cursor_ - 1;            // [Back] occupies index 0
                if (ri < 0 || ri >= (int)radio_results_.size()) return;
                url   = radio_results_[(size_t)ri].url;
                uuid  = radio_results_[(size_t)ri].uuid;
                if (!uuid.empty()) directory_ids_[url] = uuid;
                config_.addRadioStation(url, radio_results_[(size_t)ri].name);  // persist real name
            } else {
                url   = name;
                config_.addRadioStation(url);        // preserve any stored name
            }
            config_.save();                          // flush so persisted names survive restart
            // Unified label so search-played and saved stations read the same,
            // now and after restart: "RADIO: <name>" if known, else derived.
            std::string label = stationLabel(url);
            if (!uuid.empty()) RadioBrowser::countClick(uuid);  // popularity courtesy
            // Append the station and jump to it - coexists with existing file/CD
            // entries (delete from the playlist to remove). addStream dedups by
            // URL, so re-selecting a station just jumps to its existing row.
            playViewed();
            std::size_t idx = playlist_.addStream(url, label);
            setCdView(false);
            pl_cursor_ = (int)idx;   // reported bug fix: scroll placed by the draw-time invariant
            playlist_.selectAt(idx);
            right_pane_ = RightPane::Playlist;
            in_radio_search_ = false;
            audio_.beginStream(url);   // non-blocking; connects on a worker thread
            showTrackToast("Negotiating Radio Stream...", label, "");
            return;
        }
        if (in_library_) {
            if (name == "[Back]") {
                sectionAscend();      // the SAME path Left takes, at every level
                return;
            }
            if (dir_cursor_ < 1 || dir_cursor_ >= (int)dir_entries_.size()) return;
            const std::string& e = dir_entries_[(size_t)dir_cursor_];
            // The status and empty-state rows push "" as identity and are not
            // selectable. An artist or album genuinely CAN be the empty string
            // (untagged files), and those rows are real, so they are told apart by
            // what the display says rather than by the identity being empty.
            if (e.empty()) {
                const std::string& d = dir_display_[(size_t)dir_cursor_];
                if (d != "(no artist)" && d != "(no album)") return;
            }
            switch (libnav::descend(lib_nav_, e)) {
                case libnav::Action::Repopulate:
                    populateLevel();
                    break;
                case libnav::Action::None: {
                    // Level 3: THE FOLDER-BROWSER PRECEDENT, all four steps of it -
                    // append, select, play, record as recently played. Identical to
                    // pressing Enter on this same file in the directory browser, which
                    // is the point: the same file behaves the same way whichever route
                    // reached it, and the track becomes a playlist MEMBER so it saves
                    // and loads with the rest.
                    //
                    // The contrast is the PODCAST path, where an episode plays
                    // standalone and never joins the playlist at all - which is why
                    // that path needs its own scrobble guard and its own resume
                    // bookkeeping and this one needs neither.
                    //
                    // 'a' is the same thing WITHOUT playing, for walking an album
                    // adding tracks. That is the only difference between the two keys.
                    const std::string p = libraryRowPath();
                    if (p.empty()) break;      // not actionable; already reported if it mattered
                    // Index metadata when we have it (slice 6) - identical fields from an
                    // identical read, so the row is indistinguishable from a browser-added
                    // one, without opening the file again. Falls back to addTrack if the
                    // path somehow is not in the index.
                    const libidx::LibraryTrack* t = libraryTrackFor(p);
                    playViewed();
                    const std::size_t pi = t
                        ? playlist_.addIndexedTrack(p, t->artist, t->title, t->duration_sec)
                        : playlist_.addTrack(p);
                    playlist_.selectAt(pi);
                    if (auto cp = playlist_.currentPath(); cp.has_value()) {
                        audio_.play(cp.value());
                        config_.addRecentTrack(cp.value());
                    }
                    break;
                }
                case libnav::Action::LeaveSection:
                    break;            // descend never leaves; here for exhaustiveness
            }
            return;
        }
        if (in_podcasts_) {
            if (name == "[Back]") {
                sectionAscend();      // the SAME path Left takes, at every level
                return;
            }
            if (in_podcastindex_search_) {
                // A search result: subscribe via the EXISTING paste-URL path (the feed
                // URL is dir_entries_[cursor] = name). The Subscribe completion refreshes
                // the feed list (pollPodcastFetch), returning here with the new feed present.
                int ri = dir_cursor_ - 1;        // [Back] occupies index 0
                if (ri < 0 || ri >= (int)pi_results_.size()) return;
                if (config_.isPodcastFeed(name)) {
                    status_msg_ = "Already subscribed: " + foldForDisplay(pi_results_[(size_t)ri].title);
                    status_msg_ticks_ = 0; status_msg_yellow_ = true;
                    return;
                }
                startPodcastFetch(name, PodcastFetchPurpose::Subscribe);
                return;
            }
            if (!in_podcast_feed_) {
                // A feed row: fetch its episodes on a worker thread (feeds run large;
                // never freeze the UI). The episode list installs when the fetch lands.
                startPodcastFetch(name, PodcastFetchPurpose::Enter);
                return;
            }
            // An episode row: download (if needed) then play, with resume + state.
            startEpisodePlay(dir_cursor_ - 1);   // [Back] occupies index 0
            return;
        }
        if (in_favs_) {
            if (name == "[Back]") {
                sectionAscend();
                return;
            }
            if (!trackPathPlayable(name)) return;  // dead path - ignore
            {
                // Add to playlist and play
                playViewed();
                size_t idx = playlist_.addTrack(name);
                playlist_.selectAt(idx);
                if (auto p = playlist_.currentPath(); p.has_value()) {
                    audio_.play(p.value());
                    config_.addRecentTrack(p.value());
                }
                // Also navigate browser to that file's parent dir (for a cue track:
                // the folder its sheet lies in)
                fs::path parent = fs::path(cue::isCuePath(name) ? cue::containerOf(name) : name).parent_path();
                if (fs::exists(parent)) {
                    current_dir_ = parent.string();
                    in_favs_ = false;
                    refreshDir();
                }
            }
            return;
        }
        if (in_books_) {
            if (name == "[Back]") {
                sectionAscend();
                return;
            }
            if (!fs::exists(name)) return;            // dead path - ignore
            if (PlaylistManager::isSupportedAudio(name)) {
                playViewed();
                size_t idx = playlist_.addTrack(name);
                playlist_.selectAt(idx);
                if (auto p = playlist_.currentPath(); p.has_value()) {
                    audio_.play(p.value());
                    config_.addAudiobook(p.value());   // keep/refresh in [Books]
                    config_.addRecentTrack(p.value());
                }
            }
            return;
        }
        if (in_cue_) {
            // The tracks of a cue sheet. ".." is the way back to the folder, the
            // same function Left calls; it must be caught here, because the plain
            // ".." below walks current_dir_ up a level instead.
            if (name == ".." || dir_cursor_ == 0 || !cue_album_) { sectionAscend(); return; }
            if ((size_t)(dir_cursor_ - 1) >= cue_album_->tracks.size()) return;
            const cue::VirtualTrack& vt = cue_album_->tracks[(size_t)(dir_cursor_ - 1)];
            if (!vt.playable) {
                showTrackToast("Track can not be played", foldForDisplay(vt.problem), "");
                return;
            }
            // Exactly what Enter does on an audio file: one row, selected, played.
            playViewed();
            size_t idx = playlist_.addTrack(vt.path);
            playlist_.selectAt(idx);
            if (auto p = playlist_.currentPath(); p.has_value()) {
                audio_.play(p.value());
                config_.addRecentTrack(p.value());
            }
            return;
        }
        if (name == "[Drives]") { enterDriveList(); return; }
        if (name == "[Radio]") {
            in_radio_  = true;
            in_recent_ = false;
            in_favs_   = false;
            in_drive_list_ = false;
            showRadioStationList();
            return;
        }
        if (name == "[Podcasts]") { enterPodcastSection(); return; }
        if (name == "[Library]")  { enterLibrarySection(); return; }
        if (name == "[Recent]") {
            in_recent_ = true;
            in_favs_   = false;
            in_drive_list_ = false;
            dir_entries_.clear(); dir_display_.clear();
            dir_entries_.push_back("[Back]"); dir_display_.push_back("[Back]");
            for (const auto& rp : config_.recent_tracks) {
                dir_entries_.push_back(rp);
                std::string disp = browserFileLabel(rp);
                dir_display_.push_back(foldForDisplay(disp.empty() ? rp : disp));
            }
            dir_cursor_ = 0; dir_scroll_ = 0;
            return;
        }
        if (name == "[FAVs]") {
            in_favs_   = true;
            in_recent_ = false;
            in_drive_list_ = false;
            dir_entries_.clear(); dir_display_.clear();
            dir_entries_.push_back("[Back]"); dir_display_.push_back("[Back]");
            for (const auto& fp : config_.fav_tracks) {
                dir_entries_.push_back(fp);
                std::string disp = browserFileLabel(fp);
                dir_display_.push_back(foldForDisplay(disp.empty() ? fp : disp));
            }
            dir_cursor_ = 0; dir_scroll_ = 0;
            return;
        }
        if (name == "[Books]") {
            in_books_  = true;
            in_favs_   = false;
            in_recent_ = false;
            in_drive_list_ = false;
            dir_entries_.clear(); dir_display_.clear();
            dir_entries_.push_back("[Back]"); dir_display_.push_back("[Back]");
            for (const auto& bk : config_.audiobooks) {
                dir_entries_.push_back(bk);
                std::string disp = fs::path(bk).filename().string();
                dir_display_.push_back(foldForDisplay(disp.empty() ? bk : disp));
            }
            dir_cursor_ = 0; dir_scroll_ = 0;
            return;
        }
        if (name == "..") {
            fs::path parent = fs::path(current_dir_).parent_path();
            if (!parent.empty() && parent.string() != current_dir_) {
                current_dir_ = parent.string();
                dir_cursor_ = 0; dir_scroll_ = 0; refreshDir();
            } else {
                enterDriveList();
            }
            return;
        }
        fs::path full = fs::path(current_dir_) / name;
        if (fs::is_directory(full)) {
            current_dir_ = full.string();
            dir_cursor_ = 0; dir_scroll_ = 0; refreshDir();
        } else if (PlaylistManager::isSupportedAudio(full.string())) {
            // An audio file that carries a cue sheet of two or more tracks is an
            // album: Enter opens it like a .cue file. (One open of the file's tags,
            // for the two formats that carry sheets in practice.)
            if (cue::mayHoldEmbeddedSheet(full.string())) {
                const auto album = cue::get(full.string());
                if (album->ok && album->tracks.size() >= 2) { enterCueSheet(full.string()); return; }
            }
            playViewed();
            size_t idx = playlist_.addTrack(full.string());
            playlist_.selectAt(idx);
            if (auto p = playlist_.currentPath(); p.has_value()) {
                audio_.play(p.value());
                config_.addRecentTrack(p.value());
            }
        } else if (cue::isSheetFile(full.string())) {
            enterCueSheet(full.string());
        } else {
            // M3U file - load it
            std::string ext = full.extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
            if (ext == ".m3u" || ext == ".m3u8" || ext == ".pls" || ext == ".xspf") {
                viewed().loadPlaylist(full.string());
                if (int miss = viewed().lastLoadMissing(); miss > 0)
                    showTrackToast("Playlist loaded", std::to_string(miss) + " file(s) not found", "");
                setCdView(false);
                pl_cursor_ = 0; pl_scroll_ = 0;
            }
        }
    } else {
        if (cd_view_) {
            if (pl_cursor_ >= 0 && pl_cursor_ < (int)shown().size()) playDiscRow((size_t)pl_cursor_);
        } else if (pl_cursor_ >= 0 && pl_cursor_ < (int)viewed().size()) {
            const std::string path = viewed().at((size_t)pl_cursor_).path;
            const std::size_t row  = (size_t)pl_cursor_;
            const bool started = playPath(path);
            // A CD track whose disc is not there changes nothing: what plays goes on,
            // from its own row.
            if (isCDTrackPath(path) && !started) return;
            playViewed();
            playlist_.selectAt(row);
            if (!isCDTrackPath(path)) config_.addRecentTrack(path);
        }
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// Drive helpers
// ─────────────────────────────────────────────────────────────────────────────
#ifndef _WIN32
// /proc/mounts encodes space/tab/newline/backslash in mount paths as octal \NNN
// escapes; decode them so e.g. "/media/dave/My\040USB" browses as "My USB".
static std::string decodeMountOctal(const std::string& s) {
    std::string out; out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 3 < s.size() &&
            s[i+1] >= '0' && s[i+1] <= '7' &&
            s[i+2] >= '0' && s[i+2] <= '7' &&
            s[i+3] >= '0' && s[i+3] <= '7') {
            out += (char)((s[i+1]-'0')*64 + (s[i+2]-'0')*8 + (s[i+3]-'0'));
            i += 3;
        } else out += s[i];
    }
    return out;
}
#endif

std::vector<std::string> UIManager::listDrives() {
    std::vector<std::string> drives;
#ifdef _WIN32
    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i)
        if (mask & (1u << i)) {
            std::string d; d += (char)('A'+i); d += ":\\";
            drives.push_back(d);
        }
#else
    // Linux (slice 6): CD devices first (/dev/sr*), then browsable roots + the
    // user's mount points. CD entries route to CD mode in activateDrive; every
    // other entry is a directory the browser descends into. This is also the fix
    // for the empty [Drive] menu on Linux - Windows enumerated drive letters here.
    try {
        std::vector<std::string> cds;
        for (const auto& de : fs::directory_iterator("/dev")) {
            std::string nm = de.path().filename().string();
            if (nm.size() > 2 && nm.compare(0, 2, "sr") == 0 &&
                std::all_of(nm.begin() + 2, nm.end(),
                            [](unsigned char c){ return c >= '0' && c <= '9'; }))
                cds.push_back(de.path().string());              // "/dev/sr0"
        }
        std::sort(cds.begin(), cds.end());
        drives.insert(drives.end(), cds.begin(), cds.end());
    } catch (...) {}
    // Filesystem root + home directory as browse starting points.
    drives.push_back("/");
    if (const char* h = std::getenv("HOME"); h && *h) drives.push_back(h);
    // User / removable mount points from /proc/mounts (under /media, /run/media,
    // /mnt) - where udisks / desktop environments mount USB sticks, discs, phones.
    std::ifstream mounts("/proc/mounts");
    std::string line;
    while (std::getline(mounts, line)) {
        // fields: device  mountpoint  fstype ...  (mountpoint is octal-escaped)
        auto s1 = line.find(' ');
        if (s1 == std::string::npos) continue;
        auto s2 = line.find(' ', s1 + 1);
        if (s2 == std::string::npos) continue;
        std::string mp = decodeMountOctal(line.substr(s1 + 1, s2 - s1 - 1));
        if (mp.rfind("/media/", 0) == 0 || mp.rfind("/run/media/", 0) == 0 ||
            mp.rfind("/mnt/", 0) == 0)
            if (std::find(drives.begin(), drives.end(), mp) == drives.end())
                drives.push_back(mp);
    }
#endif
    return drives;
}

void UIManager::enterDriveList() {
    // Slice 17: was the same ten hand-written assignments refreshDir() carried,
    // differing only in in_drive_list_ - which is set true again immediately below,
    // so the behaviour is identical. The sub-mode flags are part of the set for the
    // reason this comment used to give at length: in_radio_search_ was reset at
    // NEITHER site and in_podcastindex_search_ at only one, so searching and then
    // refreshing left the flag set - re-entering [Radio] drew the saved stations
    // while Enter still took the search-results branch and indexed radio_results_,
    // so the station silently did not play. Bounds-guarded, which is why it failed
    // quietly, which is why nobody found it. The completeness of the list IS the
    // fix, and it is now impossible for the two sites to disagree about it.
    clearSectionFlags();
    in_drive_list_ = true;
    dir_entries_   = listDrives();
    dir_display_   = dir_entries_;
    // The section rows come from browserpins::kPins - the SAME list refreshDir pushes
    // and the comparator ranks. Before slice 6 these were literal reverse-order
    // inserts written out here: a THIRD hand-maintained copy of the section names,
    // reading none of that header, and the copy that gets forgotten - which is exactly
    // the failure BrowserPins.h was written to end. Routing it here is what lets the
    // [Library] toggle be one predicate instead of two filters that must agree.
    //
    // Rendered order is preserved exactly: [Back] leads the way it does in every other
    // section, then the kPins order minus [Drives] itself (we are inside it) and minus
    // ".." (a drive list has no parent to rise to), then [Bookmarks] - which is
    // deliberately NOT a pin, because it exists only in this list.
    //
    // Built forwards into one vector and inserted once, rather than reverse-inserted
    // at begin() seven times, so the code reads in the order the pane draws.
    std::vector<std::string> pre;
    pre.reserve(browserpins::kCount + 2);
    pre.push_back("[Back]");
    for (std::size_t i = 0; i < browserpins::kCount; ++i) {
        const std::string nm = browserpins::kPins[i];
        if (nm == "[Drives]" || nm == "..") continue;
        if (!browserpins::shown(nm, config_.library)) continue;
        pre.push_back(nm);
    }
    pre.push_back("[Bookmarks]");
    dir_entries_.insert(dir_entries_.begin(), pre.begin(), pre.end());
    dir_display_.insert(dir_display_.begin(), pre.begin(), pre.end());
    dir_cursor_    = 0;
    dir_scroll_    = 0;

    // Media detection for the Shift+E eject hint - ONCE, here, at enumeration
    // time (entering [Drives] or F12), NEVER polled: a CHECK_VERIFY-class probe
    // repeated on an idle drive spins it up audibly (probe B2 / slice 1). Each
    // CD drive gets one seam open + one mediaPresent, both user-triggered.
    // Concurrent opens of a drive CDSource holds are contract (see CdIoWin).
    cd_drives_with_media_.clear();
    for (const auto& e : dir_entries_) {
        const std::string spec = opticalSpec(e);
        if (spec.empty()) continue;
        if (cd_ripper_.isActive() && spec == rip_drive_) { cd_drives_with_media_.push_back(e); continue; }
        if (auto dev = core::cdio().open(spec); dev && dev->mediaPresent())
            cd_drives_with_media_.push_back(e);
        else if (dev) {                                  // it answered: there is nothing in it
            if (spec == cdDrive()) deck_.unload();
            deck_.forgetDrive(spec);
        }
    }
    // And if the playlist has CD tracks: which discs are they? One more read of the
    // drives with a disc in them, asked for by the same key, and not without a reason.
    bool cd_tracks = false;
    lists_.each([&](PlaylistManager& l) {
        cd_tracks = cd_tracks || std::any_of(l.entries().begin(), l.entries().end(),
                                             [](const PlaylistEntry& p) { return cdid::isPath(p.path); });
    });
    if (cd_tracks) {
        std::vector<std::string> with;
        for (const auto& e : cd_drives_with_media_) with.push_back(opticalSpec(e));
        deck_.lookInto(with);
    }
}

// CD-S3: the one answer to "is this a partial rip?". Counted off what
// the deck knows of the disc, so it costs nothing on the draw path and needs no disc
// access. Marking every row is NOT partial - it is the same rip as
// marking none, which is why both must answer false or the modal would grow a
// summary line for a selection that takes the whole disc anyway.
// How many of the DISC's tracks are on screen. The hidden track is a row but it
// is not one of them - it has no TOC entry, and the disc's own track count is
// what "whole disc" has always meant. Counting it here would make marking all
// thirteen tracks of a thirteen-track disc read as a partial rip, which silently
// drops the cue sheet, the album ReplayGain and the CUETools verdict.
size_t UIManager::cdRowCount() const { return deck_.disc().tracks.size(); }

// Is there a hidden-track row on screen? One at most, and always track 0.
bool UIManager::cdHasHtoaRow() const {
    for (size_t i = 0; i < shown().size(); ++i) {
        std::string drv; int num = 0;
        if (parseCDPath(shown().at(i).path, drv, num) && num == 0) return true;
    }
    return false;
}

// Is the hidden-track row marked? Kept apart from the numbered selection on
// purpose: it is a separate output and it never moves the partial predicate.
bool UIManager::cdHtoaMarked() const {
    for (const std::string& p : cd_sel_.list()) {
        std::string drv; int num = 0;
        if (parseCDPath(p, drv, num) && num == 0) return true;
    }
    return false;
}

// How many NUMBERED tracks are marked. The hidden track is excluded, so it can
// never tip this predicate one way or the other.
size_t UIManager::cdNumberedMarkCount() const {
    size_t n = 0;
    for (const std::string& p : cd_sel_.list()) {
        std::string drv; int num = 0;
        if (parseCDPath(p, drv, num) && num >= 1) ++n;
    }
    return n;
}

// A rip is partial when some but not all of the DISC's tracks are taken. Reads
// only the numbered subset, so marking the hidden track alongside every track
// still counts as the whole disc - which is the ruling, and which keeps the
// side products a whole-disc rip has always written.
//
// On a disc with no hidden-track row this is what it has always been: no row
// means no track-0 path can be in cd_sel_, so the numbered count IS cd_sel_'s
// size and cdRowCount() is the row count. Unchanged by construction rather than
// by test.
bool UIManager::cdSelectionIsPartial() const {
    const size_t marked = cdNumberedMarkCount();
    if (marked == 0) return false;              // empty means ALL
    const size_t rows = cdRowCount();
    return rows > 0 && marked < rows;
}

void UIManager::activateDrive(const std::string& drive_entry) {
    if (const std::string spec = opticalSpec(drive_entry); !spec.empty()) {
        // The setting is asked here and nowhere else (F9, cd_preserve_playlist): the disc
        // gets a list of its own, or it replaces the playlist as it did before 1.7.
        const bool own = config_.cd_preserve_playlist;
        // The old way takes the place of the list on screen, and plays from it. If it comes
        // to nothing, the list that plays stays the one that did.
        const int was = lists_.playing();
        if (!own) lists_.play(viewed_);
        const CdDeck::Open loaded = deck_.load(spec, !own);
        if (!own && loaded != CdDeck::Open::Ready && was != 0) lists_.play(was);
        switch (loaded) {
            case CdDeck::Open::Ready:
                right_pane_ = RightPane::Playlist;
                if (own) setCdView(true);
                else { pl_cursor_ = 0; pl_scroll_ = 0; }
                redraw_needed_.store(true);
                return;
            case CdDeck::Open::Busy:
                if (cd_ripper_.isActive() && rip_drive_ == spec)
                    showTrackToast("The CD is being ripped", "Ctrl+Y cancels the rip", "");
                else showTrackToast("CD drive busy", "Try again", "");
                redraw_needed_.store(true);
                return;
            default: break;      // no audio disc: a data disc is browsed like a folder
        }
#ifndef _WIN32
        showTrackToast("No audio CD in this drive", "", "");
        redraw_needed_.store(true);
        return;                  // a device node is no folder
#endif
    }
    if (fs::exists(drive_entry)) {
        current_dir_   = drive_entry;
        in_drive_list_ = false;
        dir_cursor_    = 0;
        dir_scroll_    = 0;
        refreshDir();
    }
}

// Is the browser showing a virtual section rather than current_dir_'s contents?
// The set is section_flags_ (the constructor); the operation is browsersec::anySet.
bool UIManager::inVirtualSection() const {
    return browsersec::anySet(section_flags_, kSectionFlagCount);
}

// THE RESET TRAP, in one function. Both sites called this out in comments begging
// to be kept in step - "BOTH sites, or a refresh leaks", "the completeness of this
// list IS the fix" - and a third reader, the directory poll, had fallen six
// sections behind and was calling refreshDir() from inside a live section.
//
// libnav::reset stays here, in the same relative position it held at both sites:
// the level, the path taken through it, and the deeper cursors are as much part of
// "no section is showing" as the flags are.
void UIManager::clearSectionFlags() {
    browsersec::clearAll(section_flags_, kSectionFlagCount);
    libnav::reset(lib_nav_);    // level AND the path taken AND the deeper cursors
}

void UIManager::refreshDir() {
    clearSectionFlags();        // slice 17: was ten hand-written assignments here
    cue_album_.reset();         // the folder is on screen again, no sheet is
    cue_container_.clear();
    dir_entries_.clear();
    dir_display_.clear();
    dir_poll_ticks_ = 0;
    try { dir_mtime_ = fs::last_write_time(current_dir_); } catch (...) {}
    try {
        fs::path p(current_dir_);
        bool at_root = (p.parent_path() == p);

        // The pinned rows, pushed straight from browserpins::kPins - the SAME list
        // the sort comparator ranks against, so a row cannot be pushed here and
        // forgotten there (which is exactly how [Library] ended up at the bottom
        // of the pane). ".." is the one conditional entry: a filesystem root has
        // no parent to go up to.
        for (std::size_t i = 0; i < browserpins::kCount; ++i) {
            const std::string nm = browserpins::kPins[i];
            if (nm == ".." && at_root) continue;
            // Slice 6: [Library] is absent when the toggle is off, and the SAME
            // predicate gates the comparator below and enterDriveList's list.
            if (!browserpins::shown(nm, config_.library)) continue;
            dir_entries_.push_back(nm);
            dir_display_.push_back(nm);
        }

        for (const auto& de : fs::directory_iterator(current_dir_)) {
            std::string nm = de.path().filename().string();
            if (nm.empty()) continue;
            // Skip dot-files unless show_hidden_
            if (nm[0] == '.' && !show_hidden_) continue;
            // Skip Windows hidden-attribute files unless show_hidden_
#ifdef _WIN32
            if (!show_hidden_) {
                DWORD attr = GetFileAttributesW(de.path().wstring().c_str());
                if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_HIDDEN))
                    continue;
            }
#endif
            std::string ext = fs::path(nm).extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
            bool is_m3u = (ext == ".m3u" || ext == ".m3u8" || ext == ".pls" || ext == ".xspf");
            // A cue sheet is listed like a playlist file; Enter opens it as an album.
            bool is_cue = (ext == ".cue");
            if (de.is_directory() || PlaylistManager::isSupportedAudio(de.path().string()) || is_m3u || is_cue) {
                dir_entries_.push_back(nm);
                dir_display_.push_back(foldForDisplay(nm));
            }
        }

        // cue_hide_sources: the audio files a sheet of this folder covers are left
        // out, the sheet stands for them. Only sheets that resolve hide anything,
        // so a broken sheet never makes its audio unreachable.
        if (config_.cue_hide_sources) {
            std::vector<std::string> covered;
            for (const std::string& nm : dir_entries_) {
                if (!cue::isSheetFile(nm)) continue;
                const auto album = cue::get((fs::path(current_dir_) / nm).string());
                if (!album->ok) continue;
                for (const std::string& src : album->sources) covered.push_back(cue::detail::pathKey(src));
            }
            if (!covered.empty()) {
                std::vector<std::string> ke, kd;
                for (std::size_t i = 0; i < dir_entries_.size(); ++i) {
                    const std::string key = cue::detail::pathKey((fs::path(current_dir_) / dir_entries_[i]).string());
                    const bool hide = PlaylistManager::isSupportedAudio(dir_entries_[i])
                                   && std::find(covered.begin(), covered.end(), key) != covered.end();
                    if (hide) continue;
                    ke.push_back(std::move(dir_entries_[i]));
                    kd.push_back(std::move(dir_display_[i]));
                }
                dir_entries_ = std::move(ke);
                dir_display_ = std::move(kd);
            }
        }

        std::vector<std::size_t> idx(dir_entries_.size());
        std::iota(idx.begin(), idx.end(), 0);
        std::stable_sort(idx.begin(), idx.end(),
            [&](std::size_t a, std::size_t b) {
                const auto& ea = dir_entries_[a];
                const auto& eb = dir_entries_[b];
                // Pinned rows first, in browserpins order - the same list
                // refreshDir pushes from, so the two cannot drift apart. Equal
                // ranks compare false, which the old open-coded chain got wrong
                // (comp(a, a) == true is undefined behaviour in std::sort).
                bool decided = false;
                const bool pinned = browserpins::before(ea, eb, decided, config_.library);
                if (decided) return pinned;

                bool ad = fs::is_directory(fs::path(current_dir_)/ea);
                bool bd = fs::is_directory(fs::path(current_dir_)/eb);

                switch (browser_sort_) {
                    case BrowserSort::Name:
                        if (ad != bd) return ad > bd;
                        return ea < eb;
                    case BrowserSort::Modified: {
                        if (ad != bd) return ad > bd;
                        try {
                            auto ta = fs::last_write_time(fs::path(current_dir_)/ea);
                            auto tb = fs::last_write_time(fs::path(current_dir_)/eb);
                            return ta > tb;  // newer first
                        } catch (...) { return ea < eb; }
                    }
                    case BrowserSort::Size: {
                        if (ad != bd) return ad > bd;
                        try {
                            auto sa = ad ? 0 : (std::intmax_t)fs::file_size(fs::path(current_dir_)/ea);
                            auto sb = bd ? 0 : (std::intmax_t)fs::file_size(fs::path(current_dir_)/eb);
                            return sa > sb;  // larger first
                        } catch (...) { return ea < eb; }
                    }
                }
                return ea < eb;
            });

        std::vector<std::string> sorted_e, sorted_d;
        sorted_e.reserve(dir_entries_.size());
        sorted_d.reserve(dir_display_.size());
        for (auto i : idx) {
            sorted_e.push_back(std::move(dir_entries_[i]));
            sorted_d.push_back(std::move(dir_display_[i]));
        }
        dir_entries_ = std::move(sorted_e);
        dir_display_ = std::move(sorted_d);
    } catch (...) {}
}

std::string UIManager::formatTime(double s) const {
    if (s < 0.0) s = 0.0;   // guard against negative (e.g. position overrun) -> "-1:-30"
    int si=(int)s, m=si/60; si%=60; int h=m/60; m%=60;
    std::ostringstream ss;
    if (h > 0) ss << h << ':' << std::setw(2) << std::setfill('0');
    ss << m << ':' << std::setw(2) << std::setfill('0') << si;
    return ss.str();
}

// ── Scrolled text helper ──────────────────────────────────────────────────────
// Returns a substring of `text` of length `width` using the shared scroll
// offset. If text fits within width, returns it padded. If not, scrolls.
// (Removed: all consumers now use the column-aware scrollToWidth in StringUtils.h.)

// convert-core: the absolute path of browser entry idx, respecting the mode.
// Favs/Recent/Books entries are already absolute; normal-dir entries join
// current_dir_. Pseudo-entries and drive/radio modes have no file path.
std::string UIManager::browserEntryPath(int idx) const {
    if (idx < 0 || idx >= (int)dir_entries_.size()) return {};
    const std::string& nm = dir_entries_[(size_t)idx];
    if (nm.empty() || nm == ".." || nm == "[Back]" || nm.front() == '[') return {};
    // in_library_ - and this is THE seam, so the decision is stated in full.
    //
    // Levels 1-2 are artist and album NAMES from tags. Building a path from them is
    // exactly what the library guards exist to prevent: invalid UTF-8 throws out of
    // fs::path() and out of fs::exists(s, ec) too, ec included, because the
    // conversion runs before ec applies.
    //
    // Level 3 rows DO carry a real, OS-origin path - the scanner's own directory walk
    // produced it - so as of slice 5 they resolve here like any [FAVs] row. That one
    // narrowing is what turns on playback, queueing, marking, converting and chapters
    // for library tracks, because this function is the single definition of "what path
    // is this row" that all of them consult. Slices 3 and 4 deliberately held it shut
    // so depth could ship without those five call sites changing behaviour unwatched.
    if (in_drive_list_ || in_radio_ || in_podcasts_) return {};
    if (in_library_ && !libnav::rowIsPath(lib_nav_.level)) return {};
    namespace fs = std::filesystem;
    return fs::path(nm).is_absolute() ? nm : (fs::path(current_dir_) / nm).string();
}

// Does this browser row name a real file, i.e. something with track metadata?
//
// browserEntryPath already rejects the pseudo-rows (section pins, "..", "[Back]",
// empty identities) and every level whose identity is tag text. What it does NOT
// reject is a DIRECTORY in the plain folder browser, which resolves to a perfectly
// good path with no tags behind it.
//
// The fs::is_directory guard mirrors the draw loop's own at drawDirBrowser: it runs
// ONLY outside the virtual sections, because a library or feed row is tag text and
// fs::path over invalid UTF-8 throws on Windows. Cost is one call for the cursor
// row; the draw loop already makes the same call for every VISIBLE row.
bool UIManager::browserRowIsFile(int idx) const {
    const std::string p = browserEntryPath(idx);
    if (p.empty()) return false;
    if (in_recent_ || in_favs_ || in_books_ || in_library_ || in_cue_) return true;   // always files
    namespace fs = std::filesystem;
    std::error_code ec;
    const bool dir = fs::is_directory(fs::path(p), ec);
    return !ec && !dir;
}

// The ONE place that decides what the info pane is looking at. See UIManager.h.
//
// Order matters and each step earns its place:
//   1. a [Podcasts] row under the cursor - the podcast campaign's behaviour, kept
//   2. any other browser row - THE SLICE-10 FIX
//   3. a standalone playing episode - so the pane follows it from the playlist side
//   4. the playlist: cursored row, else the playing row, else the last-known index
//
// THE RULE, in one sentence: when the browser has focus the pane shows the row under
// the cursor, or says it has nothing. No exceptions, because "sometimes follows the
// cursor and sometimes shows the playing track" is the behaviour that reads as broken.
UIManager::InfoSubject UIManager::infoPaneSubject() const {
    InfoSubject s;

    if (in_podcasts_ && focus_ == Pane::DirBrowser && dir_cursor_ >= 1) {
        if (in_podcast_feed_ && dir_cursor_ - 1 < (int)podcast_episodes_.size()) {
            const PodcastEpisode& ep = podcast_episodes_[(size_t)(dir_cursor_ - 1)];
            s.source        = InfoSource::Podcast;
            s.path          = episodeCacheFile(podcast_feed_url_, ep);   // ASCII-safe
            s.display_title = foldForDisplay(ep.title);
            s.duration_sec  = (int)ep.duration_sec;
            return s;
        }
        if (!in_podcast_feed_ && dir_cursor_ - 1 < (int)config_.podcast_feeds.size()) {
            const std::string& furl = config_.podcast_feeds[(size_t)(dir_cursor_ - 1)];
            const std::string title = config_.podcastFeedTitle(furl);
            s.source        = InfoSource::Podcast;
            s.path          = pathSafeAscii(furl);   // pseudo-path; never a real file
            s.display_title = foldForDisplay(title.empty() ? furl : title);
            return s;                                // a feed row: art and title, no file
        }
    }

    if (focus_ == Pane::DirBrowser) {
        if (browserRowIsFile(dir_cursor_)) {
            s.source = InfoSource::Browser;
            s.path   = browserEntryPath(dir_cursor_);
            s.display_title = (dir_cursor_ >= 0 && dir_cursor_ < (int)dir_display_.size())
                            ? dir_display_[(size_t)dir_cursor_] : s.path;
            return s;
        }
        return s;                           // source stays None: an honest empty state
    }

    if (isPlayingPodcast() && audio_.state() != PlaybackState::Stopped
        && !(focus_ == Pane::Playlist && pl_cursor_ < (int)shown().size())) {
        s.source        = InfoSource::Podcast;
        s.path          = podcast_playing_path_;
        s.display_title = foldForDisplay(audio_.currentTrack().title);   // TrackInfo is raw
        s.duration_sec  = audio_.currentTrack().duration_sec;
        return s;
    }

    // The row under the cursor, else what plays, else the current row. What plays may be in
    // a list that is not on screen.
    const PlaylistManager* list = &shown();
    std::size_t idx;
    if (focus_ == Pane::Playlist && pl_cursor_ < (int)shown().size()) idx = (std::size_t)pl_cursor_;
    else if (auto r = nowPlayingRow())                                  idx = *r;
    else {
        if (!cd_view_ && audio_.state() != PlaybackState::Stopped) list = &playlist_;
        idx = list->current();
    }
    if (list->empty()) return s;
    if (idx >= list->size()) idx = list->size() - 1;       // defensive, as before
    s.source        = InfoSource::Playlist;
    s.path          = list->at(idx).path;
    s.display_title = list->at(idx).display_title;
    s.duration_sec  = list->at(idx).duration_sec;
    return s;
}

// ─── [Podcasts] section (slice 2) ────────────────────────────────────────────

// Format one episode row: "Title  (YYYY-MM-DD, H:MM:SS)". Date derived from the
// parsed epoch via pure civil-from-days (no libc timezone); duration from
// duration_sec. Missing pieces are omitted. Single-string row, mirroring the
// radio-search idiom (there is no column renderer in drawDirBrowser).
static std::string podcastEpisodeLabel(const PodcastEpisode& ep) {
    auto pad2 = [](long v) {
        std::string s = std::to_string(v);
        return s.size() < 2 ? "0" + s : s;
    };
    std::string meta;
    if (ep.pub_date_unix > 0) {
        // civil_from_days (Howard Hinnant), inverse of the parser's daysFromCivil.
        long days = ep.pub_date_unix / 86400;
        long z = days + 719468;
        long era = (z >= 0 ? z : z - 146096) / 146097;
        unsigned doe = (unsigned)(z - era * 146097);
        unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
        long y = (long)yoe + era * 400;
        unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
        unsigned mp = (5 * doy + 2) / 153;
        unsigned d = doy - (153 * mp + 2) / 5 + 1;
        unsigned m = mp + (mp < 10 ? 3 : -9);
        y += (m <= 2);
        meta = std::to_string(y) + "-" + pad2((long)m) + "-" + pad2((long)d);
    }
    if (ep.duration_sec > 0) {
        long s = (long)ep.duration_sec, h = s / 3600, mm = (s % 3600) / 60, ss = s % 60;
        std::string dur = h > 0 ? (std::to_string(h) + ":" + pad2(mm) + ":" + pad2(ss))
                                : (std::to_string(mm) + ":" + pad2(ss));
        meta += (meta.empty() ? "" : ", ") + dur;
    }
    std::string title = ep.title.empty() ? "(untitled)" : ep.title;
    return title + (meta.empty() ? "" : "  (" + meta + ")");
}

// Enter the [Podcasts] section (level 1): clear the sibling section flags and
// build the subscribed-feed list. Both entry paths (normal browser row and the
// [Drives] list) funnel through here.
void UIManager::enterPodcastSection() {
    in_recent_ = false; in_favs_ = false; in_radio_ = false; in_radio_search_ = false;
    in_books_ = false;  in_drive_list_ = false; in_cue_ = false;
    in_podcasts_ = true;
    showPodcastFeedList();
}

// (Re)populate the browser with the subscribed feed list (level 1). A [Back] row
// leads at index 0; each feed shows its cached title (or the URL if untitled).
void UIManager::showPodcastFeedList() {
    in_podcast_feed_ = false;
    in_podcastindex_search_ = false;   // leaving any search-results view back to the feed list
    podcast_feed_url_.clear();
    podcast_episodes_.clear();
    dir_entries_.clear(); dir_display_.clear();
    dir_entries_.push_back("[Back]"); dir_display_.push_back("[Back]");
    for (const auto& url : config_.podcast_feeds) {
        dir_entries_.push_back(url);
        std::string title = config_.podcastFeedTitle(url);
        dir_display_.push_back(foldForDisplay(title.empty() ? url : title));
    }
    dir_cursor_ = 0; dir_scroll_ = 0;
}

// ─── [Library] section (library slice 3) ─────────────────────────────────────

// Enter [Library] (level 1). Clears the sibling section flags, then decides what
// the section should be showing:
//
//   scan already running   -> show progress, touch nothing
//   an index file exists   -> load it and list artists. NEVER scans; revalidation
//                             is explicit-rescan and first-enable only, and
//                             scanning on entry is the slice-5 load-path regression
//   a scan was cancelled   -> show the cancelled line and ARM a retry; the NEXT
//                             entry scans. Without this, cancelling a 15.8 s scan
//                             and reopening the section would restart it at once,
//                             which is the section fighting the user
//   otherwise (no file)    -> FIRST ENABLE: start the scan
//
// The first-enable guard is deliberately "no index file", never "empty index": a
// completed scan of a collection with no audio in it still writes a zero-track
// file, so it settles instead of rescanning forever.
// (Re)build the saved-station list, the [Radio] level-1 view. Extracted because
// the same eight lines appeared at FIVE sites and the ascent path needed a third
// caller; the three that reset the cursor now share this one. (The two in the
// station-remove handler keep their own cursor CLAMP - deleting the last row must
// not jump to the top - and are deliberately left alone.)
//
// in_radio_search_ = false is part of the view, not incidental: this list IS the
// non-search view, so building it and leaving the flag set would leave the section
// drawing stations while Enter still read search results.
void UIManager::showRadioStationList() {
    in_radio_search_ = false;
    dir_entries_.clear(); dir_display_.clear();
    dir_entries_.push_back("[Back]"); dir_display_.push_back("[Back]");
    for (const auto& st : config_.radio_stations) {
        dir_entries_.push_back(st);
        dir_display_.push_back(foldForDisplay(stationLabel(st)));
    }
    dir_cursor_ = 0; dir_scroll_ = 0;
}

// Ascend one level in [Radio]: search results -> saved stations -> out.
void UIManager::radioAscend() {
    if (in_radio_search_) { showRadioStationList(); return; }
    in_radio_ = false;
    refreshDir();                    // relists where the browser already was; no move
}

// Ascend one level in [Podcasts]. Extracted VERBATIM from the [Back] handler so
// [Back] and Left cannot drift, and called from both.
//
// Library slice 4's authorised widening. Before it, Left inside [Podcasts] fell
// through to the browser's parent-directory path, so it left the section entirely
// AND walked current_dir_ up a level - which meant the only shipped two-level
// section did not ascend on Left. Shipping a three-level [Library] that ascends
// beside a [Podcasts] that does not would be an inconsistency the user meets
// immediately. Nothing else in the podcast path is in scope.
//
// The search-results sub-mode ascends to the feed list too. That is one more
// sub-state than the ruling named, and it is included because it is the same
// [Back] logic and excluding it would leave Left dumping the user out of a
// sub-mode that [Back] returns from - the exact inconsistency being fixed.
void UIManager::podcastAscend() {
    if (in_podcastindex_search_ || in_podcast_feed_) {  // results/episodes -> feed list
        showPodcastFeedList();
        return;
    }
    in_podcasts_ = false;            // level 1 -> leave the section
    refreshDir();                    // relists where the browser already was; no move
}

// utf8Path is a file-static defined further down (beside the podcast cache paths) and
// is needed up here for the untrusted config root. Declared rather than moved so the
// diff stays where the slice is.
static fs::path utf8Path(const std::string& s);

// The folder the library indexes. A configured root wins; otherwise the OS music
// folder, MEMOIZED - CDRipper::musicRoot() is a COM SHGetKnownFolderPath, and calling
// one of those per row per frame was the suspected cause of a scroll-time crash during
// the podcast campaign. This is a session constant either way.
std::vector<std::string> UIManager::libraryRoots() const {
    if (!config_.library_roots.empty()) return config_.library_roots;
    static const std::string kMusicRoot = CDRipper::musicRoot();
    return { kMusicRoot };
}

// Is this exact folder one of the configured roots? Exact (folded) match, not
// coverage: '@' on a SUBFOLDER of a root must offer to add it and then be told it is
// already covered, rather than silently offering to remove the parent.
bool UIManager::isLibraryRoot(const std::string& path) const {
    const std::string p = libidx::detail::foldPathKey(libidx::detail::normaliseRoot(path));
    for (const std::string& e : config_.library_roots)
        if (libidx::detail::foldPathKey(libidx::detail::normaliseRoot(e)) == p) return true;
    return false;
}

// Yellow, bottom-left, ~5 s. THE mechanism for an in-place refusal, and not
// lib_status_ - that is a ROW INSIDE the library pane (the scanning line), with no
// colour and no timeout. This is the F6-confirm line, which is where "yellow, in
// place, never a toast" was ruled.
void UIManager::libRootReject(const std::string& msg) {
    status_msg_        = msg;
    status_msg_ticks_  = 0;
    status_msg_yellow_ = true;
    redraw_needed_.store(true);
}

// Add a folder as a library root, or explain why not.
//
// THREE REJECTIONS, and the third is the one worth arguing about. Adding a PARENT of
// an existing root is refused rather than absorbing the child: absorbing silently
// deletes a root the user configured, its undo is a 15.8 s rescan, and it is the one
// case where a typo ("C:\") has a blast radius measured in the whole disk. Refusing
// and naming the conflict leaves them able to remove the child first if that is what
// they meant.
void UIManager::addLibraryRoot(const std::string& raw) {
    const std::string root = libidx::detail::normaliseRoot(raw);
    if (root.empty()) return;

    for (const std::string& e : config_.library_roots) {
        if (libidx::detail::foldPathKey(libidx::detail::normaliseRoot(e))
            == libidx::detail::foldPathKey(root)) {
            libRootReject("Folder is already in the library");
            return;
        }
        if (libidx::detail::isPathUnder(root, e)) {
            libRootReject("Already covered by " + foldForDisplay(e));
            return;
        }
        if (libidx::detail::isPathUnder(e, root)) {
            libRootReject("That folder contains " + foldForDisplay(e)
                          + " - remove that one first");
            return;
        }
    }

    // The FIRST explicit root must not silently drop the implicit default. Until now
    // an empty list meant the OS music folder; writing one root would make that folder
    // vanish from the library without the user having removed anything.
    if (config_.library_roots.empty()) {
        const std::vector<std::string> implied = libraryRoots();   // the memoized default
        for (const std::string& d : implied) {
            const std::string nd = libidx::detail::normaliseRoot(d);
            if (nd.empty()) continue;
            if (libidx::detail::foldPathKey(nd) == libidx::detail::foldPathKey(root)) continue;
            if (libidx::detail::isPathUnder(root, nd)) {   // the default already covers it
                libRootReject("Already covered by " + foldForDisplay(nd));
                return;
            }
            config_.library_roots.push_back(nd);
        }
    }

    config_.library_roots.push_back(root);
    config_.save();
    startLibraryScan("Added a library folder - scanning...");
}

// Remove a root. Its records leave IMMEDIATELY - isPathUnder already identifies them,
// so no walk is needed - and the index file is rewritten so the removal survives a
// restart. Instant is the honest behaviour here: a removal that waited for a rescan
// would leave the user unable to tell whether it had worked.
void UIManager::removeLibraryRoot(const std::string& raw) {
    const std::string root = libidx::detail::normaliseRoot(raw);
    auto& roots = config_.library_roots;
    const std::size_t before = roots.size();
    roots.erase(std::remove_if(roots.begin(), roots.end(),
                    [&](const std::string& e) {
                        return libidx::detail::foldPathKey(libidx::detail::normaliseRoot(e))
                            == libidx::detail::foldPathKey(root);
                    }),
                roots.end());
    if (roots.size() == before) { libRootReject("That folder is not a library folder"); return; }

    auto& tr = library_index_.tracks;
    const std::size_t tracks_before = tr.size();
    tr.erase(std::remove_if(tr.begin(), tr.end(),
                 [&](const libidx::LibraryTrack& t) {
                     return libidx::detail::isPathUnder(t.path, root);
                 }),
             tr.end());
    library_index_.roots = roots;
    // The compilation set is DERIVED from the records, so it has to be rebuilt or a
    // removed root could leave an album flagged on evidence that is no longer there.
    libidx::rebuildCompilations(library_index_);
    (void)libidx::saveIndexFileAtomic(libidx::libraryIndexPath(), library_index_);
    config_.save();

    if (in_library_) { libnav::reset(lib_nav_); populateLevel(); }
    libRootReject("Removed " + foldForDisplay(root) + " - "
                  + std::to_string(tracks_before - tr.size()) + " tracks left the library");
}

// Every configured root on one line, for messages. Named rather than formatted at the
// call site because two messages that list roots differently is a small version of the
// two-lists problem this campaign keeps closing.
std::string UIManager::rootsSummary() const {
    const std::vector<std::string> roots = libraryRoots();
    if (roots.empty()) return CDRipper::musicRoot();
    std::string s;
    for (std::size_t i = 0; i < roots.size(); ++i) {
        if (i) s += (i + 1 == roots.size()) ? " and " : ", ";
        s += roots[i];
    }
    return s;
}

// Can that folder actually be walked? Answering BEFORE starting a scan is what makes a
// bad root honest: the scanner reports only "did not complete" for an unreadable root,
// which is the same thing it reports for a cancellation.
//
// The string is UNTRUSTED - a user types library_root into a file - so it goes through
// utf8Path, which converts explicitly and cannot throw on invalid UTF-8, rather than a
// bare fs::exists(std::string), which throws on Windows even in the error_code form
// because the conversion runs before the code applies. The catch is belt-and-braces.
bool UIManager::libraryRootReadable(const std::string& root) const {
    if (root.empty()) return false;
    try {
        std::error_code ec;
        const bool ok = fs::is_directory(utf8Path(root), ec);
        return ok && !ec;
    } catch (...) { return false; }
}

// Start a scan. Shared by first enable, a changed root, and the F12 rescan, so all
// three validate the root and set the same state - there is one way to start a scan.
void UIManager::startLibraryScan(const char* reason) {
    const std::vector<std::string> roots = libraryRoots();
    // Slice 11: refuse only when NOT ONE root is readable. With a single configured
    // root that is exactly the shipped test and exactly the shipped message; with
    // several, one offline drive must not stop the others being scanned, and the
    // scanner carries the offline one's records forward untouched.
    std::size_t readable = 0;
    for (const std::string& r : roots) if (libraryRootReadable(r)) ++readable;
    if (readable == 0) {
        // NOT "cancelled". This is the message that did not exist before slice 6, and
        // its absence is why an unreadable root reported a cancellation.
        lib_scan_running_     = false;
        lib_cancel_requested_ = false;
        lib_status_ = (roots.size() == 1)
            ? "Cannot read the music folder: " + foldForDisplay(roots.front())
            : "Cannot read any of the " + std::to_string(roots.size()) + " library folders";
        // ONLY WHEN THE USER IS LOOKING AT THE LIBRARY. See the note below.
        if (in_library_) populateLevel();
        else             libRootReject(lib_status_);
        return;
    }
    library_scanner_.start(roots, libidx::libraryIndexPath());
    lib_scan_running_     = true;
    lib_cancel_requested_ = false;
    // The reason is part of the message, not set by the caller beforehand: this
    // function owns lib_status_ while a scan is starting, so a caller setting it first
    // would simply be overwritten here - which is what happened to the root-changed
    // message on the first cut of this slice.
    lib_status_ = std::string(reason ? reason : "Scanning the music folder...")
                + " (Esc to cancel)";

    // ── THE PANE IS NOT THIS FUNCTION'S TO TAKE (slice 11 gate failure) ────────
    //
    // populateLevel() used to run unconditionally here, and every caller of this
    // function was inside [Library] until slice 11 added '@'. Pressing '@' in the
    // FOLDER BROWSER therefore cleared dir_entries_ and pushed the library's [Back]
    // row and lib_status_ into it: the directory listing vanished, the header still
    // said "Dir: D:\", and the completion path could not put it back because THAT one
    // is correctly guarded on in_library_.
    //
    // lib_status_ is a row inside the LIBRARY pane - established when this campaign
    // corrected the brief's claim that it was the bottom-left line. Writing it into a
    // pane the library does not own was the whole bug.
    //
    // So: repopulate only when the library pane is what the user is looking at.
    // Otherwise the scan is background work and reports on the bottom-left yellow
    // line, which is the mechanism for saying something without taking a pane.
    if (in_library_) populateLevel();
    else             libRootReject(lib_status_);
}

// Esc while a scan is running. The scanner already polls this per file and already
// commits nothing on a partial walk (the LIB-S2 invariant); what did not exist was any
// way for the USER to reach it - cancel() had exactly one caller, the destructor, so
// the whole cancelled-and-retry path below was unreachable in the shipped product.
void UIManager::cancelLibraryScan() {
    if (!lib_scan_running_) return;
    lib_cancel_requested_ = true;      // tells the pickup which of the two this was
    library_scanner_.cancel();
    lib_status_ = "Cancelling the library scan...";
    if (in_library_) populateLevel();  // same rule as startLibraryScan - never take a
    else             libRootReject(lib_status_);   // pane the library is not showing
}

void UIManager::enterLibrarySection() {
    in_recent_ = false; in_favs_ = false; in_radio_ = false; in_radio_search_ = false;
    in_books_ = false;  in_drive_list_ = false;
    in_podcasts_ = false; in_podcast_feed_ = false; in_podcastindex_search_ = false;
    in_cue_ = false;
    in_library_ = true;
    libnav::reset(lib_nav_);   // entering is definitionally a return to level 1

    if (lib_scan_running_) { showLibraryArtists(); return; }

    const std::string idx_path = libidx::libraryIndexPath();
    if (libidx::loadIndexFile(idx_path, library_index_)) {
        // THE ROOT-CHANGED CASE, and the one narrow exception to "no scan on section
        // entry" in this program. LIB-S2 invalidates by construction - revalidation is
        // keyed on absolute path, so a different root matches nothing - but NOTHING
        // DETECTED IT, so a stale index over a different folder listed tracks that are
        // not where it said they were.
        //
        // It is an exception rather than a regression because it fires only when a
        // config value actually changed, and because it SETTLES: the scan writes the new
        // root into the index, so the next entry compares equal and does nothing. Same
        // shape as the first-enable guard being "no index FILE" rather than "empty
        // index" - the guard has to be a condition the scan itself resolves.
        // Slice 11: the comparison is over the LIST, order included. Two roots that
        // swapped places index the same files, but comparing sets rather than lists
        // would mean writing a second comparison rule for a case nobody can reach
        // without editing the config by hand - and the rescan it triggers is 251 ms
        // of revalidation, not a re-read.
        const std::vector<std::string> roots = libraryRoots();
        if (!library_index_.roots.empty() && library_index_.roots != roots) {
            startLibraryScan(roots.size() == 1 ? "Music folder changed - rescanning..."
                                               : "Library folders changed - rescanning...");
            return;
        }
        lib_status_.clear();
        showLibraryArtists();
        return;
    }
    if (lib_scan_cancelled_) {
        lib_scan_cancelled_ = false;          // arm: the next entry will scan
        lib_status_ = "Library scan cancelled. Open [Library] again to retry.";
        showLibraryArtists();
        return;
    }
    startLibraryScan();                       // first enable
}

// The index record for a path, or nullptr. Linear over the index, called once per
// keypress - never per row, never per frame - and deliberately not cached, because a
// query result surviving a frame is exactly the staleness this campaign has avoided.
const libidx::LibraryTrack* UIManager::libraryTrackFor(const std::string& path) const {
    for (const libidx::LibraryTrack& t : library_index_.tracks)
        if (t.path == path) return &t;
    return nullptr;
}

// (Re)populate the browser with the artist list. A [Back] row leads at index 0,
// exactly as every other virtual section does.
//
// dir_entries_ holds the RAW artist string (identity), dir_display_ the sanitized
// one (what is drawn) - the lockstep idiom. The raw string is never used to build
// a path: it comes from a tag and may be invalid UTF-8, which is what the
// !in_library_ guards on the fs::path sites exist to prevent.
//
// The cursor is restored BY NAME through libidx::restoreCursor, so a scan landing
// underneath a live selection re-seats it on the same artist rather than on
// whatever row that subscript now happens to be.
void UIManager::showLibraryArtists() {
    lib_nav_.level = libnav::Level::Artists;
    dir_entries_.clear(); dir_display_.clear();
    dir_entries_.push_back("[Back]"); dir_display_.push_back("[Back]");

    if (!lib_status_.empty()) {
        dir_entries_.push_back("");                       // not selectable as a path
        dir_display_.push_back(foldForDisplay(lib_status_));
        dir_cursor_ = 0; dir_scroll_ = 0;
        return;
    }

    // Slice 10: the genre filter, if one is active. libidx::artists falls straight
    // through to the unfiltered form on an empty genre, so there is one call here
    // rather than a branch that could drift.
    const std::vector<std::string> rows = libidx::artists(library_index_, lib_nav_.genre);
    if (rows.empty()) {
        dir_entries_.push_back("");
        // Slice 11: the empty state NAMES EVERY ROOT. "under X" was right when there
        // was one; with three configured it would be wrong about where it looked.
        dir_display_.push_back(!lib_nav_.genre.empty()
            ? ("No artists in " + foldForDisplay(lib_nav_.genre))
            : ("No audio found under " + foldForDisplay(rootsSummary())));
        dir_cursor_ = 0; dir_scroll_ = 0;
        return;
    }
    for (const auto& a : rows) {
        dir_entries_.push_back(a);
        dir_display_.push_back(foldForDisplay(a.empty() ? std::string("(no artist)") : a));
    }
    const int row = libidx::restoreCursor(lib_nav_.sel_artist, rows);
    dir_cursor_ = (row < 0) ? 0 : row + 1;                // +1 for the [Back] row
    if (dir_cursor_ >= (int)dir_entries_.size()) dir_cursor_ = 0;
    // NO dir_scroll_ = 0 here. Restoring the cursor by name and then pinning the
    // view to the top is what hid it: the row was correct and off-pane. The scroll
    // is left as the user had it and drawDirBrowser's invariant reconciles the two
    // against the NEW list, so a stale offset cannot survive as anything wrong -
    // and a restored cursor of 0 drives it to 0 anyway, which is what this line did.
}

// ─── [Library] levels 2 and 3 (slice 4) ──────────────────────────────────────
//
// Both mirror showLibraryArtists exactly - [Back] at index 0, identity in
// dir_entries_, sanitized display in dir_display_, cursor restored BY NAME - and
// neither goes through the browser sort, because the order is the index's and is
// already total. See LibraryNav.h for why nothing here stores an index.

// Level 2: one artist's albums. Identity is the raw album string from a tag and
// may be invalid UTF-8, so it is subject to exactly the same prohibition as an
// artist string - nothing may build an fs::path from it.
void UIManager::showLibraryAlbums() {
    lib_nav_.level = libnav::Level::Albums;
    dir_entries_.clear(); dir_display_.clear();
    dir_entries_.push_back("[Back]"); dir_display_.push_back("[Back]");

    const std::vector<std::string> rows =
        libidx::albumsForArtist(library_index_, lib_nav_.artist, lib_nav_.genre);
    if (rows.empty()) {
        // Reachable without a bug: a rescan can complete while this level is open
        // and no longer carry the artist (every file by them deleted or retagged).
        // An honest empty state, not an error.
        dir_entries_.push_back("");
        dir_display_.push_back("No albums for " +
                               foldForDisplay(lib_nav_.artist.empty()
                                                  ? std::string("(no artist)") : lib_nav_.artist));
        dir_cursor_ = 0; dir_scroll_ = 0;
        return;
    }
    for (const auto& al : rows) {
        dir_entries_.push_back(al);
        dir_display_.push_back(foldForDisplay(al.empty() ? std::string("(no album)") : al));
    }
    const int row = libidx::restoreCursor(lib_nav_.sel_album, rows);
    dir_cursor_ = (row < 0) ? 0 : row + 1;
    if (dir_cursor_ >= (int)dir_entries_.size()) dir_cursor_ = 0;
    // No dir_scroll_ reset - see showLibraryArtists.
}

// Level 3: one album's tracks.
//
// THE STALENESS RULE now lives in libnav::albumTracks, which is where index
// subscripts are resolved and where they die - LIB-AA moved it there so the album
// append reads the SAME function and the drawn order cannot drift from the appended
// order. No subscript reaches this function at all any more.
//
// A track path is OS-origin - the scanner's directory walk produced it - so unlike
// levels 1-2 it is safe to hand to the filesystem, which is what LIB-S5 wired: a
// level-3 row resolves through browserEntryPath like any [FAVs] row.
void UIManager::showLibraryTracks() {
    lib_nav_.level = libnav::Level::Tracks;
    dir_entries_.clear(); dir_display_.clear();
    dir_entries_.push_back("[Back]"); dir_display_.push_back("[Back]");

    // libnav::albumTracks, not libidx::tracksForAlbum directly: the album append reads
    // the SAME function, so the order rows are drawn in and the order they are appended
    // in cannot drift apart. It is also where the index subscripts are resolved, so
    // none reaches this function at all.
    const std::vector<libidx::LibraryTrack> rows =
        libnav::albumTracks(library_index_, lib_nav_.artist, lib_nav_.album);
    if (rows.empty()) {
        dir_entries_.push_back("");
        dir_display_.push_back("No tracks on " +
                               foldForDisplay(lib_nav_.album.empty()
                                                  ? std::string("(no album)") : lib_nav_.album));
        dir_cursor_ = 0; dir_scroll_ = 0;
        return;
    }
    // Slice 8: on a compilation every row is a different artist, so the rows carry it.
    // Asked once for the album rather than per row - the verdict is per album by
    // construction, and asking per row would invite the two disagreeing.
    const bool compilation = !rows.empty() && libidx::isCompilation(library_index_, rows.front());

    std::vector<std::string> ident;      // for restoreCursor: the paths, in row order
    ident.reserve(rows.size());
    for (const libidx::LibraryTrack& t : rows) {
        const std::string dur = (t.duration_sec > 0)
                              ? formatTime((double)t.duration_sec) : std::string();
        dir_entries_.push_back(t.path);                  // IDENTITY: the real path
        dir_display_.push_back(
            foldForDisplay(libnav::trackRowLabel(t, dur, compilation)));
        ident.push_back(t.path);
    }
    const int row = libidx::restoreCursor(lib_nav_.sel_track, ident);
    dir_cursor_ = (row < 0) ? 0 : row + 1;
    if (dir_cursor_ >= (int)dir_entries_.size()) dir_cursor_ = 0;
    // No dir_scroll_ reset - see showLibraryArtists.
}

// 'a' on a level-2 album row: append the whole album, in the order level 3 draws it.
//
// WHY THE COUNT IS MEASURED AND NOT COUNTED. PlaylistManager::addTrack DEDUPS BY PATH -
// it returns the existing index rather than appending a second copy - so appending an
// album three of whose tracks are already in the playlist adds fifteen rows, not
// eighteen. Reporting the number of paths iterated would over-report on every
// partially-owned album, which is the common case for anyone who built a playlist by
// hand first. So the report is playlist_.size() before against after: what actually
// happened, not what was attempted.
//
// Missing files are SKIPPED AND COUNTED rather than aborting the append: fifteen tracks
// is more useful than nothing, and a silent skip of three of eighteen is exactly the
// silence LIB-S5 ruled against for one of one. The index is a cache and the remedy is a
// rescan, so the count says so.
//
// Ordering, and the fact that it is the same order the pane shows, belong to
// libnav::albumTracks. This function does no ordering of its own.
void UIManager::appendAlbumUnderCursor() {
    if (dir_cursor_ < 1 || dir_cursor_ >= (int)dir_entries_.size()) return;
    const std::string album = dir_entries_[(size_t)dir_cursor_];
    // The status and empty-state rows push "" as identity. An album name genuinely CAN
    // be empty (untagged files), and that row is real and displays "(no album)", so the
    // two are told apart by the display rather than by the identity being empty.
    if (album.empty() && dir_display_[(size_t)dir_cursor_] != "(no album)") return;
    const std::string label = dir_display_[(size_t)dir_cursor_];

    const std::vector<libidx::LibraryTrack> rows =
        libnav::albumTracks(library_index_, lib_nav_.artist, album);
    if (rows.empty()) {                       // the index no longer lists this album
        showTrackToast("No tracks on this album", label, "");
        return;
    }

    const std::size_t before  = viewed().size();
    std::size_t       missing = 0;
    for (const libidx::LibraryTrack& t : rows) {
        // OS-origin paths - the scanner's own walk produced them - so this cannot throw
        // the way a path built from tag text would. The error_code form regardless.
        std::error_code ec;
        if (!fs::exists(cue::isCuePath(t.path) ? cue::containerOf(t.path) : t.path, ec) || ec) { ++missing; continue; }
        // addIndexedTrack, not addTrack: the record in hand already carries what
        // populateMetadata would open the file to read, from an identical TagLib Fast
        // read, so re-reading it was the whole 125-158 ms of a cold album append.
        viewed().addIndexedTrack(t.path, t.artist, t.title, t.duration_sec);
    }
    const std::size_t added = viewed().size() - before;

    const char* unit = (added == 1) ? " track" : " tracks";
    if (added == 0 && missing == rows.size()) {
        showTrackToast("No tracks found on disk - rescan the library", label, "");
    } else if (added == 0 && missing > 0) {
        showTrackToast("Already in the playlist, " + std::to_string(missing) + " missing",
                       label, "");
    } else if (added == 0) {
        showTrackToast("Already in the playlist", label, "");
    } else if (missing > 0) {
        showTrackToast("Added " + std::to_string(added) + unit + ", " +
                       std::to_string(missing) + " missing", label, "");
    } else {
        showTrackToast("Added " + std::to_string(added) + unit, label, "");
    }
}

// The level-3 row under the cursor as a path something can be DONE to, or empty.
//
// Empty and silent at levels 1-2: an artist or album row is not actionable and
// pressing a file key there is not an error worth a message. Empty and LOUD when the
// row names a file the disk no longer has.
//
// That second case is the one thing a library row can do that no folder-browser row
// can. The index is a CACHE: a track can be deleted, moved or renamed between the
// last scan and this keypress, and the row will still be listed. [FAVs] and [Recent]
// hit the same situation and fail silently (`if (!fs::exists(name)) return;`), which
// is survivable there because those lists are user-curated and short. A library row
// is one of thousands and the remedy is a rescan, which is not something silence can
// convey - so it is named.
//
// fs::exists takes the error_code form on principle even though a scanner-produced
// path is OS-origin and safe: the conversion runs before the code applies, so the
// code is not what protects us here - the origin of the string is.
std::string UIManager::libraryRowPath() {
    const std::string p = browserEntryPath(dir_cursor_);
    if (p.empty()) return {};                   // wrong level, or a non-row
    std::error_code ec;
    // A cue track (an album kept as one file with a sheet) is there while its
    // sheet is; the sheet's path is OS-origin like every other library path.
    if (!fs::exists(cue::isCuePath(p) ? cue::containerOf(p) : p, ec) || ec) {
        showTrackToast("Missing file - rescan the library",
                       foldForDisplay(libnav::pathStem(p)), "");
        return {};
    }
    return p;
}

// The one populate dispatch. Every caller that means "relist the section" calls
// this rather than a level-specific function, so a repopulate can never land on
// the wrong level.
void UIManager::populateLevel() {
    switch (lib_nav_.level) {
        case libnav::Level::Genres:  showLibraryGenres(); break;
        case libnav::Level::Artists: showLibraryArtists(); break;
        case libnav::Level::Albums:  showLibraryAlbums();  break;
        case libnav::Level::Tracks:  showLibraryTracks();  break;
        case libnav::Level::Results: showLibrarySearch();  break;
        case libnav::Level::Stats:   showLibraryStats();   break;
    }
}

// The folded play-stat map, rebuilt only when the source changed. See the header
// for why it is folded at all; the short version is that a byte-exact join over
// Dos's real config matched 20 entries of 295.
const std::unordered_map<std::string, libidx::PlayStat>& UIManager::playStats() {
    if (play_stats_dirty_) {
        play_stats_ = libidx::buildPlayStats(config_.track_stats);
        play_stats_dirty_ = false;
    }
    return play_stats_;
}

// ─── Most-played sparkle: which playlist rows win ────────────────────────────
//
// See the header for the scope, floor and tie-cap rulings. This is the one place
// that decides, so the draw loop only asks "is this row in the set".
//
// Every lookup goes through libidx::lookupPlayStat / foldPathKey, NEVER a raw path
// compare: track_stats keys are case-split on Windows, and on the reference config
// 17 files hold two entries whose counts are split between them. A byte-exact join
// would rank on half a track's plays.
const std::unordered_set<std::string>& UIManager::sparkleWinners() {
    const std::uint64_t rev = viewed().contentRevision();
    if (!sparkle_dirty_ && rev == sparkle_pl_rev_ && viewed_ == sparkle_list_) return sparkle_winners_;
    sparkle_pl_rev_ = rev;
    sparkle_list_   = viewed_;
    sparkle_dirty_  = false;
    sparkle_winners_.clear();

    // Still loading: the answer changes on every drain tick, and a directory load is
    // exactly when the playlist is largest - the one case this cache exists to avoid.
    // Re-arm rather than cache the empty answer, or the final drain would leave this
    // holding "nothing sparkles" until the next mutation.
    if (viewed().isLoading()) { sparkle_dirty_ = true; return sparkle_winners_; }

    const auto& ps = playStats();   // hoisted: the accessor is cheap but not free
    std::int64_t best = 0;
    std::vector<std::size_t> win;   // indices, by value - no subscript escapes
    for (std::size_t i = 0; i < viewed().size(); ++i) {
        const auto& e = viewed().at(i);
        // AUDIOBOOKS NEVER SPARKLE. recordPlay fires on every current-track change,
        // so RESUMING a book inflates it: a book reopened forty times would outrank a
        // song someone loves, and the annotation would be lying. isSavedBook is a scan
        // over <=200 entries - fine once, here, and not fine per row per frame, which
        // is the other reason this is computed once into a cached set.
        if (config_.isSavedBook(e.path)) continue;
        // Radio and CD rows need no test: recordPlay skips streams (the caller checks
        // isStreamPath) and returns early on isCDTrackPath, so their count is always
        // 0 and the floor below excludes them for free. Podcast episodes are ordinary
        // files on the normal transport path, so they count and they may win.
        const std::int64_t n = libidx::lookupPlayStat(ps, e.path).play_count;
        if (n <= 0) continue;                       // THE FLOOR
        if (n > best) { best = n; win.clear(); }
        if (n == best) win.push_back(i);
    }
    if (win.empty() || win.size() > kSparkleMaxTies) return sparkle_winners_;  // THE TIE CAP
    for (std::size_t i : win)
        sparkle_winners_.insert(libidx::detail::foldPathKey(viewed().at(i).path));
    return sparkle_winners_;
}

// ─── [Library] genres (slice 10) ─────────────────────────────────────────────
//
// A genre row's identity is TAG TEXT, exactly like an artist or album row, so it is
// subject to the same prohibition: nothing may build an fs::path from it. That is
// why Genres is absent from libnav::rowIsPath.
void UIManager::showLibraryGenres() {
    lib_nav_.level = libnav::Level::Genres;
    dir_entries_.clear(); dir_display_.clear();
    dir_entries_.push_back("[Back]"); dir_display_.push_back("[Back]");

    const std::vector<std::string> rows = libidx::genres(library_index_);
    if (rows.empty()) {
        // Honest and reachable without a bug: a collection where nothing is tagged
        // with a genre. 679 of Dos's 2,157 records have none, so an entirely
        // untagged collection is only more of the same.
        dir_entries_.push_back("");
        dir_display_.push_back("No genres tagged in this collection");
        dir_cursor_ = 0;
        return;
    }
    for (const auto& g : rows) {
        dir_entries_.push_back(g);
        dir_display_.push_back(foldForDisplay(g));
    }
    const int row = libidx::restoreCursor(lib_nav_.sel_genre, rows);
    dir_cursor_ = (row < 0) ? 0 : row + 1;
    if (dir_cursor_ >= (int)dir_entries_.size()) dir_cursor_ = 0;
    // No dir_scroll_ reset - see showLibraryArtists.
}

// ─── [Library] stat views (slice 10) ─────────────────────────────────────────
//
// Two views, one level, no new section - the same shape as Results, so every
// operation slices 5 and AA wired works on these rows by construction.
//
// THE JOIN IS THE INTERESTING PART. Config::track_stats is keyed on whatever path
// the playlist entry held at play time, and those disagree on case: MEASURED on the
// real config, a byte-exact join matched 20 of 295 entries and 17 files held two
// case-variant entries with their counts SPLIT between them. libidx::buildPlayStats
// folds and SUMS them, so what is ranked here is what the file was actually played.
// The read-side fold is this slice; normalising the stored keys is LIB-S13.
void UIManager::showLibraryStats() {
    lib_nav_.level = libnav::Level::Stats;
    dir_entries_.clear(); dir_display_.clear();
    dir_entries_.push_back("[Back]"); dir_display_.push_back("[Back]");
    lib_result_count_.clear();

    const auto& ps = playStats();
    const bool most = (lib_nav_.stat_view == libnav::StatView::MostPlayed);

    std::size_t total = 0;
    const std::vector<libidx::LibraryTrack> rows =
        most ? libidx::mostPlayed (library_index_, ps, kLibSearchMax, &total)
             : libidx::neverPlayed(library_index_, ps, kLibSearchMax, &total);

    if (rows.empty()) {
        dir_entries_.push_back("");
        dir_display_.push_back(most ? "Nothing played yet"
                                    : "Everything here has been played");
        dir_cursor_ = 0;
        return;
    }

    lib_result_count_ = (total > rows.size())
        ? ("(" + std::to_string(rows.size()) + " of " + std::to_string(total) + ")")
        : ("(" + std::to_string(total) + ")");

    int wrows = 0, wcols = 0;
    if (win_dir_) getmaxyx(win_dir_, wrows, wcols);
    (void)wrows;
    const int cols = std::max(20, wcols - 4);

    std::vector<std::string> ident;
    ident.reserve(rows.size());
    for (const libidx::LibraryTrack& t : rows) {
        dir_entries_.push_back(t.path);                  // IDENTITY: the real path
        // Most-played leads with the count, because the count is why the row is in
        // the list. Never-played has no count worth showing and is the ordinary
        // search row, so the two views share one builder plus a prefix.
        dir_display_.push_back(foldForDisplay(
            most ? libnav::statRowLabel(t, cols, libidx::lookupPlayStat(ps, t.path).play_count,
                                        &library_index_)
                 : libnav::searchRowLabel(t, cols, &library_index_)));
        ident.push_back(t.path);
    }
    const int row = libidx::restoreCursor(lib_nav_.sel_track, ident);
    dir_cursor_ = (row < 0) ? 0 : row + 1;
    if (dir_cursor_ >= (int)dir_entries_.size()) dir_cursor_ = 0;
    // No dir_scroll_ reset - see showLibraryArtists.
}

// Whole-collection search results as a browser level (slice 7).
//
// Re-runs the query from lib_nav_.query every time, which is what makes results need no
// invalidation: an F12 rescan, or anything else that repopulates, produces results
// against the new index for free. Same property the artist and album levels have had
// since slice 4, and the reason the query is a STRING and not a saved result set.
void UIManager::showLibrarySearch() {
    lib_nav_.level = libnav::Level::Results;
    dir_entries_.clear(); dir_display_.clear();
    dir_entries_.push_back("[Back]"); dir_display_.push_back("[Back]");
    lib_result_count_.clear();

    if (lib_nav_.query.empty()) {          // the bar is open but nothing typed yet
        dir_entries_.push_back("");
        dir_display_.push_back("Type to search the collection");
        dir_cursor_ = 0; dir_scroll_ = 0;
        return;
    }

    std::size_t total = 0;
    const std::vector<libidx::LibraryTrack> rows =
        libidx::search(library_index_, lib_nav_.query, kLibSearchMax, &total);

    if (rows.empty()) {
        dir_entries_.push_back("");
        dir_display_.push_back("No match for \"" + foldForDisplay(lib_nav_.query) + "\"");
        dir_cursor_ = 0; dir_scroll_ = 0;
        return;
    }

    // "N" when complete, "N of M" when the cap bit. The total comes from search() and is
    // counted BEFORE the cap, so it never understates.
    lib_result_count_ = (total > rows.size())
        ? ("(" + std::to_string(rows.size()) + " of " + std::to_string(total) + ")")
        : ("(" + std::to_string(total) + ")");

    // Width hint for the row builder: the pane's content columns, so it can decide
    // whether the album still fits. The pane does the actual column-correct clipping.
    int wrows = 0, wcols = 0;
    if (win_dir_) getmaxyx(win_dir_, wrows, wcols);
    (void)wrows;
    const int cols = std::max(20, wcols - 4);     // borders plus the row prefix
    std::vector<std::string> ident;
    ident.reserve(rows.size());
    for (const libidx::LibraryTrack& t : rows) {
        dir_entries_.push_back(t.path);                  // IDENTITY: the real path
        // Index-aware since slice 10: a compilation track with no artist tag now shows
        // `Various Artists` here rather than the raw album-artist string.
        dir_display_.push_back(foldForDisplay(libnav::searchRowLabel(t, cols, &library_index_)));
        ident.push_back(t.path);
    }
    const int row = libidx::restoreCursor(lib_nav_.sel_track, ident);
    dir_cursor_ = (row < 0) ? 0 : row + 1;
    if (dir_cursor_ >= (int)dir_entries_.size()) dir_cursor_ = 0;
    // No dir_scroll_ reset - see showLibraryArtists. Live as-you-type search relies
    // on this too: every keystroke repopulates, and resetting the scroll each time
    // would fight the user's own scrolling through a 500-row result set.
}

// The ONE ascent path. [Back] and Left both call this, which is what makes them
// identical at every level rather than two handlers that happen to agree.
//
// Leaving the section does NOT move current_dir_: refreshDir() relists wherever
// the browser already was. That is the [Drives] back-row precedent, and it is the
// difference from the shipped fall-through, which walked the browser up a
// directory as a side effect of leaving - invisible until the user looked at the
// pane and found themselves somewhere else.
void UIManager::libraryAscend() {
    switch (libnav::ascend(lib_nav_)) {
        case libnav::Action::Repopulate:
            populateLevel();
            break;
        case libnav::Action::LeaveSection:
            in_library_ = false;
            lib_nav_.sel_artist.clear();   // slice-3 behaviour: an explicit exit forgets the row
            refreshDir();
            break;
        case libnav::Action::None:
            break;
    }
}

// ─── The one ascent path, for every browser section ──────────────────────────
//
// Called by [Back] in all seven sections and by Left. Before this, Left had a
// branch for [Drives] only and every other section fell through to the
// parent-directory path, so Left left the section AND walked current_dir_ up a
// level - and in the two sections that HAVE levels it skipped the levels entirely,
// which is why [Podcasts] could not step back from episodes to shows.
//
// Leaving a section never moves current_dir_. refreshDir() relists wherever the
// browser already was, which is the [Drives] back-row precedent: the directory
// move was invisible until the user looked at the pane and found themselves
// somewhere else.
//
// The three sections with sub-levels come first and own their own ascent, so a
// level is consumed before the section is. The flat four are one line each. Order
// is otherwise immaterial - the section flags are mutually exclusive, every
// enter path clearing the rest.
// ── Cue sheets in the browser ────────────────────────────────────────────────
// A cue sheet opens as a virtual album folder: ".." and one row per track. The
// sheet is read through cue::get, which keeps it while the file is unchanged.
bool UIManager::enterCueSheet(const std::string& container) {
    const std::shared_ptr<const cue::Album> album = cue::get(container);
    if (album->tracks.empty()) {
        showTrackToast("Cue sheet not opened",
                       foldForDisplay(album->error.empty() ? "no tracks" : album->error), "");
        return false;
    }
    clearSectionFlags();
    in_cue_        = true;
    cue_album_     = album;
    cue_container_ = container;
    dir_entries_.clear(); dir_display_.clear();
    dir_entries_.push_back(".."); dir_display_.push_back("..");
    for (const cue::VirtualTrack& t : album->tracks) {
        dir_entries_.push_back(t.path);
        dir_display_.push_back(foldForDisplay((t.number < 10 ? "0" : "") + std::to_string(t.number)
                                              + " " + t.title));
    }
    dir_cursor_ = 1; dir_scroll_ = 0;       // on the first track
    if (!album->ok) {
        showTrackToast("Cue sheet", foldForDisplay(album->error), "");
    } else if (!album->warnings.empty()) {
        // In place, on the bottom line: something about the sheet was repaired
        // or left out, and the user should know before trusting the list.
        status_msg_        = "CUE: " + foldForDisplay(album->warnings.front());
        status_msg_ticks_  = 0;
        status_msg_yellow_ = true;
    }
    redraw_needed_.store(true);
    return true;
}

// 'a' on a cue sheet: its playable tracks, appended, nothing played. Says what
// happened in numbers, as the album add of [Library] does.
void UIManager::appendCueAlbum(const std::string& container) {
    const std::shared_ptr<const cue::Album> album = cue::get(container);
    std::string label = foldForDisplay(album->title);
    if (label.empty()) label = foldForDisplay(fs::path(container).stem().string());
    if (album->tracks.empty()) {
        showTrackToast("Cue sheet not added",
                       foldForDisplay(album->error.empty() ? "no tracks" : album->error), "");
        return;
    }
    int playable = 0, missing = 0, added = 0;
    for (const cue::VirtualTrack& t : album->tracks) (t.playable ? playable : missing)++;
    if (playable == 0) {
        showTrackToast("No audio found for this cue sheet", label, "");
        return;
    }
    viewed().addCueAlbum(container, &added);
    const std::string unit = (added == 1) ? " track" : " tracks";
    if (added == 0)
        showTrackToast(missing ? "Already in the playlist, " + std::to_string(missing) + " missing"
                               : std::string("Already in the playlist"), label, "");
    else
        showTrackToast("Added " + std::to_string(added) + unit +
                       (missing ? ", " + std::to_string(missing) + " missing" : std::string()), label, "");
    redraw_needed_.store(true);
}

bool UIManager::sectionAscend() {
    if (in_cue_) {
        // Out of the sheet, back to the folder it lies in, cursor on its row.
        const std::string back = fs::path(cue_container_).filename().string();
        refreshDir();           // clears in_cue_ with every other section flag
        dir_cursor_ = 0; dir_scroll_ = 0;
        for (std::size_t i = 0; i < dir_entries_.size(); ++i)
            if (dir_entries_[i] == back) { dir_cursor_ = (int)i; break; }
        redraw_needed_.store(true);
        return true;
    }
    if (in_library_)    { libraryAscend(); return true; }   // tracks -> albums -> artists -> out
    if (in_podcasts_)   { podcastAscend(); return true; }   // episodes/results -> feeds -> out
    if (in_radio_)      { radioAscend();   return true; }   // results -> stations -> out
    if (in_drive_list_) { in_drive_list_ = false; refreshDir(); return true; }
    if (in_recent_)     { in_recent_     = false; refreshDir(); return true; }
    if (in_favs_)       { in_favs_       = false; refreshDir(); return true; }
    if (in_books_)      { in_books_      = false; refreshDir(); return true; }
    return false;       // not in a section: the caller owns ordinary navigation
}

// Per-frame pickup for the scan worker, mirroring pollPodcastFetch. A COMPLETED
// scan installs its index and relists; a CANCELLED one installs nothing (the
// LIB-S2 invariant - a partial result would read as mass deletion) and leaves a
// state the next entry can retry from.
void UIManager::pollLibraryScan() {
    if (!lib_scan_running_) return;

    if (library_scanner_.active()) {                       // still walking: live count
        const uint32_t seen = library_scanner_.progress().files_seen.load();
        std::string s = "Scanning the music folder... " + std::to_string(seen) + " files";
        if (in_library_) {
            // Level 1 specifically, not populateLevel(): a scan can only be in
            // flight AT level 1, because the only row a scanning section shows is
            // the status row, whose identity is "" and which therefore cannot be
            // descended through. The status row belongs to level 1 and so does this.
            if (s != lib_status_) { lib_status_ = s; showLibraryArtists(); }
        } else {
            // Slice 11: a scan started with '@' runs while the user stands in the
            // folder browser, so its progress goes on the bottom-left line and the
            // listing is left alone. REFRESHED EVERY POLL on purpose - status_msg_
            // expires after ~60 ticks (~5 s) and a scan takes 15, so a set-once
            // message would vanish two-thirds of the way through and read as a
            // finished scan. Re-setting resets the tick count.
            lib_status_        = s;
            status_msg_        = s + " (Esc to cancel)";
            status_msg_ticks_  = 0;
            status_msg_yellow_ = true;
        }
        return;
    }
    if (!library_scanner_.done()) return;

    libidx::ScanOutcome out = library_scanner_.take();
    lib_scan_running_ = false;
    // Whether the user was watching the library pane while this ran. Decides who
    // reports the result: the pane, or the bottom-left line.
    const bool watching = in_library_;

    if (out.completed) {
        // Slice 11: a scan that skipped a root SUCCEEDED - the other roots were walked
        // and committed, and the skipped root's records were carried forward untouched.
        // But it is not a clean scan, and saying nothing would let a user believe an
        // offline drive had been rescanned. Yellow on the command line, in place, ~5s.
        if (!out.skipped_roots.empty()) {
            std::string s = "Kept tracks from " + std::to_string(out.skipped_roots.size())
                          + (out.skipped_roots.size() == 1 ? " folder that is" : " folders that are")
                          + " not readable: " + foldForDisplay(out.skipped_roots.front());
            if (out.skipped_roots.size() > 1) s += ", ...";
            status_msg_        = s;
            status_msg_ticks_  = 0;
            status_msg_yellow_ = true;
        }
        const std::size_t n = out.index.tracks.size();
        library_index_ = std::move(out.index);
        lib_status_.clear();
        lib_scan_cancelled_ = false;
        // Started from the folder browser: the pane never changed and must not change
        // now, so the ONLY sign the scan finished is this line. Without it the progress
        // message would simply stop updating and expire, which reads as a scan that
        // died rather than one that finished. Skipped-root warnings above win.
        // Not keyed on status_msg_yellow_: that flag can be true for an unrelated
        // reason, and "was the user watching the library pane" is the actual question.
        if (!watching && out.skipped_roots.empty()) {
            status_msg_        = "Library scan complete - " + std::to_string(n) + " tracks";
            status_msg_ticks_  = 0;
            status_msg_yellow_ = true;
        }
    } else if (lib_cancel_requested_) {
        // The user pressed Esc. Nothing was committed - the LIB-S2 invariant - so any
        // previous index file is still on disk, byte for byte.
        lib_scan_cancelled_ = true;
        lib_status_ = "Library scan cancelled. Open [Library] again to retry.";
    } else {
        // NOT a cancellation: the walk failed, which in practice means the root went
        // away or became unreadable mid-scan. ScanOutcome reports both as "did not
        // complete", so this branch is the difference. It does NOT arm the retry, because
        // retrying an unreadable folder just fails again.
        lib_scan_cancelled_ = false;
        lib_status_ = "Could not read the music folder: " +
                      foldForDisplay(rootsSummary());
    }
    lib_cancel_requested_ = false;
    // populateLevel() rather than showLibraryArtists(): a completed scan relists
    // whatever level is open instead of yanking the user back to the artist list.
    // In slice 4 that is always level 1 (see the note above), so this is not a
    // behaviour change today - it is the correct shape for slice 6's rescan key,
    // which CAN fire from any level, and it re-queries from the two held strings
    // rather than from anything the old index handed out.
    //
    // The in_library_ guard was ALREADY here and correct; what was wrong was that
    // startLibraryScan had no matching one, so a scan begun from the folder browser
    // took the pane on the way in and nothing could give it back.
    if (!watching) {
        // Not watching: the pane was never touched, so there is nothing to relist.
        // Cancelled and failed scans still owe the user a word, since the progress
        // line they were reading is about to stop.
        if (!out.completed && !lib_status_.empty()) libRootReject(lib_status_);
        redraw_needed_.store(true);
        return;
    }
    populateLevel();
}

// Spawn the byterm search worker (slice 6). Runs off the UI thread - a slow endpoint
// or a disconnected network never blocks the TUI. Single in-flight; the credentials
// and a per-call unix timestamp are captured by value so the worker never touches
// config_ or the clock across the thread boundary. pollPodcastIndexSearch() installs.
void UIManager::startPodcastIndexSearch(const std::string& term) {
    if (pi_search_active_.load()) {                 // one at a time
        showTrackToast("A podcast search is still running...", "", "");
        return;
    }
    pi_search_active_.store(true);
    pi_search_done_.store(false);
    { std::lock_guard<std::mutex> lk(pi_search_mtx_);
      pi_search_term_   = term;
      pi_search_result_ = PodcastIndexSearchResult{}; }
    if (pi_search_thread_.joinable()) pi_search_thread_.join();   // prior worker already done
    status_msg_ = "Searching podcasts: " + term + "...";
    status_msg_ticks_ = 0; status_msg_yellow_ = true;
    std::string  key    = config_.podcastindex_key;
    std::string  secret = config_.podcastindex_secret;
    std::int64_t now    = (std::int64_t)std::time(nullptr);   // X-Auth-Date (captured, not read in worker)
    std::string  t      = term;
    pi_search_thread_ = std::thread([this, key, secret, t, now]() {
        PodcastIndexSearchResult r = PodcastIndex::search(key, secret, t, now, 30);
        { std::lock_guard<std::mutex> lk(pi_search_mtx_); pi_search_result_ = std::move(r); }
        pi_search_done_.store(true);
    });
}

// UI thread, per-frame: install a finished search. Every failure degrades to the
// status line and leaves paste-URL subscribe fully working (non-load-bearing).
void UIManager::pollPodcastIndexSearch() {
    if (!pi_search_done_.exchange(false)) return;
    PodcastIndexSearchResult r;
    std::string term;
    { std::lock_guard<std::mutex> lk(pi_search_mtx_);
      r = std::move(pi_search_result_);
      term = pi_search_term_; }
    if (pi_search_thread_.joinable()) pi_search_thread_.join();
    pi_search_active_.store(false);

    // Discard if the user has since left the feed level of [Podcasts].
    if (!in_podcasts_ || in_podcast_feed_) return;

    auto yellow = [&](const std::string& m){ status_msg_ = m; status_msg_ticks_ = 0; status_msg_yellow_ = true; };
    switch (r.status) {
        case PodcastIndexStatus::NoCreds:
            yellow("Podcast Index: no credentials - press / to set them"); return;
        case PodcastIndexStatus::AuthFailed:
            // A drifted system clock (>3 min) fails auth identically to a bad secret,
            // so name both rather than sending the user to re-enter a correct key.
            yellow("Podcast Index auth failed: check key/secret and system clock"); return;
        case PodcastIndexStatus::NetworkError:
            yellow("Podcast Index: network error - try again"); return;
        case PodcastIndexStatus::Ok:
            break;
    }
    pi_results_ = std::move(r.feeds);
    if (pi_results_.empty()) { yellow("No podcasts found for \"" + term + "\""); return; }
    showPodcastIndexResults();
    redraw_needed_.store(true);
}

// (Re)populate the browser with search results (level-1 sub-mode). [Back] at index 0
// returns to the feed list; each result shows "title (author)" and its dir_entries_
// row is the FEED URL that Enter hands to the existing subscribe path.
void UIManager::showPodcastIndexResults() {
    in_podcast_feed_ = false;
    in_podcastindex_search_ = true;
    dir_entries_.clear(); dir_display_.clear();
    dir_entries_.push_back("[Back]"); dir_display_.push_back("[Back]");
    for (const auto& r : pi_results_) {
        dir_entries_.push_back(r.url);
        std::string info = r.title + (r.author.empty() ? "" : "  (" + r.author + ")");
        dir_display_.push_back(foldForDisplay(info));
    }
    dir_cursor_ = 0; dir_scroll_ = 0;
}

// Spawn the one-shot feed-fetch worker (mirrors startInfoArtDecode / startRadioArtFetch):
// the GET + parse run off the UI thread so a large feed never freezes the TUI.
// Single in-flight; pollPodcastFetch() installs the result. `purpose` separates an
// explicit subscribe from entering a feed to view its episodes.
void UIManager::startPodcastFetch(const std::string& url, PodcastFetchPurpose purpose) {
    if (url.empty()) return;
    if (podcast_fetch_active_.load()) {                 // one at a time
        showTrackToast("A feed is still loading...", "", "");
        return;
    }
    podcast_fetch_active_.store(true);
    podcast_fetch_done_.store(false);
    { std::lock_guard<std::mutex> lk(podcast_fetch_mtx_);
      podcast_fetch_want_url_ = url;
      podcast_fetch_purpose_  = purpose;
      podcast_fetch_result_   = PodcastClient::Result{}; }
    if (podcast_fetch_thread_.joinable()) podcast_fetch_thread_.join();   // prior worker already done
    // Working state in the status line (same voice as download progress), not a toast.
    // Pinned for the whole fetch via podcast_fetch_pin_ (a 22 MB / thousands-of-items
    // feed can outlast the 5s status linger); the tick loop holds it only while
    // status_msg_ still equals this text.
    std::string cached = config_.podcastFeedTitle(url);
    podcast_fetch_pin_ = purpose == PodcastFetchPurpose::Subscribe
                       ? std::string("Fetching feed...")
                       : ("Loading " + (cached.empty() ? std::string("feed") : cached) + "...");
    status_msg_        = podcast_fetch_pin_;
    status_msg_ticks_  = 0;
    status_msg_yellow_ = true;
    std::string u = url;
    podcast_fetch_thread_ = std::thread([this, u]() {
        PodcastClient::Result r = PodcastClient::fetch(u);
        { std::lock_guard<std::mutex> lk(podcast_fetch_mtx_); podcast_fetch_result_ = std::move(r); }
        podcast_fetch_done_.store(true);
    });
}

// UI thread, per-frame: pick up a finished feed fetch and act on it. Subscribe ->
// persist + refresh the feed list; Enter -> swap in the episode list (level 2). A
// result for a feed the user has since navigated away from is discarded.
void UIManager::pollPodcastFetch() {
    if (!podcast_fetch_done_.exchange(false)) return;
    PodcastClient::Result r;
    std::string url;
    PodcastFetchPurpose purpose;
    { std::lock_guard<std::mutex> lk(podcast_fetch_mtx_);
      r = std::move(podcast_fetch_result_);
      url = podcast_fetch_want_url_;
      purpose = podcast_fetch_purpose_; }
    if (podcast_fetch_thread_.joinable()) podcast_fetch_thread_.join();
    podcast_fetch_active_.store(false);
    // Fetch done: retire the loading line if it's still showing (success -> the list
    // appears; errors set their own toast below), and drop the pin guard.
    if (status_msg_ == podcast_fetch_pin_) { status_msg_.clear(); status_msg_ticks_ = 0; }
    podcast_fetch_pin_.clear();

    if (purpose == PodcastFetchPurpose::Subscribe) {
        if (!r.fetched) {
            showTrackToast("Couldn't fetch feed", "", "");
        } else if (!r.feed.ok) {
            showTrackToast("Not a valid podcast feed", "", "");
        } else {
            config_.addPodcastFeed(url, r.feed.title, r.feed.image_url);
            config_.save();
            showTrackToast("Subscribed", r.feed.title.empty() ? url : r.feed.title, "");
            if (in_podcasts_ && !in_podcast_feed_) showPodcastFeedList();   // reveal the new entry
        }
        requestRedraw();
        return;
    }

    // Enter: install only if the user is still in the section (else discard).
    if (!in_podcasts_) return;
    if (!r.fetched) {
        showTrackToast("Couldn't fetch feed", "", "");
    } else if (!r.feed.ok || r.feed.episodes.empty()) {
        showTrackToast("Not a valid podcast feed", "", "");
    } else {
        // Refresh the cached title/art in place (no reorder) if still subscribed.
        if (config_.isPodcastFeed(url)) {
            if (!r.feed.title.empty())     config_.podcast_feed_titles[url] = r.feed.title;
            if (!r.feed.image_url.empty()) config_.podcast_feed_art[url]    = r.feed.image_url;
            config_.save();
        }
        podcast_episodes_ = std::move(r.feed.episodes);
        podcast_feed_url_ = url;
        in_podcast_feed_  = true;
        migrateEpisodeCacheNames();   // reconcile pre-ASCII-scheme downloads (see impl)
        dir_entries_.clear(); dir_display_.clear();
        dir_entries_.push_back("[Back]"); dir_display_.push_back("[Back]");
        for (const auto& ep : podcast_episodes_) {
            // Row id = the playable URL (slice 3 will use it); "" ids fall back to guid.
            dir_entries_.push_back(ep.audio_url.empty() ? ep.guid : ep.audio_url);
            dir_display_.push_back(foldForDisplay(podcastEpisodeLabel(ep)));
        }
        dir_cursor_ = 0; dir_scroll_ = 0;
    }
    requestRedraw();
}

// ─── Episode playback: download-then-play (slice 3) ──────────────────────────
// Episodes must be LOCAL files to seek / resume / finish / show chapters (the live
// StreamSource can do none of those), so an episode is fetched to a cache file and
// played through the normal LocalFileSource path.

// <music>/re-moct/podcasts/<feed-slug>/<episode>.<ext>. Mirrors the rip output
// convention (CDRipper::musicRoot()/"re-moct"). Creates the dir. Extension is taken
// from the audio URL (before any query), defaulting to .mp3.
// Pure cache path for an episode - <Music>/re-moct/podcasts/<feed>/<ep>.<ext>. No
// filesystem side effects, so the per-row "downloaded?" glyph check can call it every
// frame. episodeCachePath() wraps this and also ensures the directory exists.
// Replace every non-ASCII byte with '_'. Episode/feed titles carry UTF-8 (smart
// quotes, accents, the odd mojibake byte), and building an std::filesystem::path from
// such a string THROWS in the app's locale - setlocale(LC_ALL,"") resolves to the
// system ANSI codepage (not UTF-8), and the narrow->wide conversion rejects a byte it
// can't map ("Illegal byte sequence"). The glyph block builds an episode's cache path
// EVERY frame (even the ec-guarded fs::exists converts the string to a path first), so
// one non-mappable title std::terminate'd the whole [Podcasts] list draw when it
// scrolled into view. An ASCII cache filename is internal and never displayed, and the
// real download/playback file I/O uses wide (_wfopen / ma_decoder_init_file_w) paths,
// so nothing user-visible loses its Unicode.
static std::string pathSafeAscii(const std::string& s) {
    std::string out; out.reserve(s.size());
    for (unsigned char c : s) out += (c < 0x80) ? (char)c : '_';
    return out;
}

std::string UIManager::episodeCacheFile(const std::string& feed_url, const PodcastEpisode& ep) const {
    std::string feed_title = config_.podcastFeedTitle(feed_url);
    std::string feed_slug  = pathSafeAscii(sanitizePathComponent(feed_title.empty() ? feed_url : feed_title));
    std::string base       = pathSafeAscii(sanitizePathComponent(ep.title.empty() ? podcastEpisodeId(ep) : ep.title));
    if (base.size() > 120) base = base.substr(0, 120);       // keep within path limits
    // Extension from the audio URL, string-based (no fs::path(url) - a mojibake URL
    // would throw the same way): last '.' after the last '/', <= 5 chars.
    std::string ext = ".mp3";
    {
        std::string u = ep.audio_url;
        if (auto q = u.find('?'); q != std::string::npos) u = u.substr(0, q);
        auto slash = u.find_last_of("/\\");
        auto dot   = u.find_last_of('.');
        if (dot != std::string::npos && (slash == std::string::npos || dot > slash)
            && u.size() - dot <= 5 && u.size() - dot >= 2) {
            std::string e = u.substr(dot);
            for (char& c : e) c = (char)std::tolower((unsigned char)c);
            ext = e;
        }
    }
    // Memoize the (session-constant) music root: this runs per visible row per frame
    // for the episode-list glyph, and CDRipper::musicRoot() is a COM SHGetKnownFolderPath
    // call - a per-frame COM churn while scrolling a large feed. Thread-safe static init.
    static const std::string kMusicRoot = CDRipper::musicRoot();
    fs::path dir = fs::path(kMusicRoot) / "re-moct" / "podcasts" / feed_slug;
    return (dir / (base + ext)).string();
}

std::string UIManager::episodeCachePath(const std::string& feed_url, const PodcastEpisode& ep) {
    std::string path = episodeCacheFile(feed_url, ep);
    std::error_code ec; fs::create_directories(fs::path(path).parent_path(), ec);
    return path;
}


// fs::path from UTF-8 WITHOUT the locale narrow->wide conversion (which throws on
// bytes the ANSI codepage can't map - the pathSafeAscii comment above). Windows
// converts explicitly; POSIX paths are raw bytes so the string passes through.
static fs::path utf8Path(const std::string& s) {
#ifdef _WIN32
    return fs::path(utf8_to_wide(s));
#else
    return fs::path(s);
#endif
}

// One-time reconcile, run on feed entry (pathSafeAscii fallout): downloads made
// BEFORE the ASCII cache-name scheme sit under their original Unicode names, which
// episodeCacheFile no longer produces - those episodes looked un-downloaded, and
// Enter silently RE-downloaded instead of playing (leaving the info pane on the
// stale playlist track: the "art broken again" hardware regression). Rename each
// legacy-named file (and a legacy-named feed dir) to its ASCII name so the cache
// matches again. Unicode names go through utf8Path (wide on Windows) - never the
// throwing locale conversion. Non-ASCII titles only; ASCII episodes cost nothing.
void UIManager::migrateEpisodeCacheNames() {
    std::error_code ec;
    const std::string feed_title = config_.podcastFeedTitle(podcast_feed_url_);
    const std::string raw_slug   = sanitizePathComponent(feed_title.empty() ? podcast_feed_url_ : feed_title);
    const std::string ascii_slug = pathSafeAscii(raw_slug);
    const fs::path    pods       = utf8Path(CDRipper::musicRoot()) / "re-moct" / "podcasts";
    const fs::path    dir        = pods / utf8Path(ascii_slug);
    if (ascii_slug != raw_slug) {              // whole feed dir under a legacy name?
        fs::path legacy_dir = pods / utf8Path(raw_slug);
        if (fs::exists(legacy_dir, ec) && !fs::exists(dir, ec))
            fs::rename(legacy_dir, dir, ec);
    }
    if (!fs::exists(dir, ec)) return;          // nothing downloaded for this feed
    for (const auto& ep : podcast_episodes_) {
        std::string raw_base = sanitizePathComponent(ep.title.empty() ? podcastEpisodeId(ep) : ep.title);
        if (raw_base.size() > 120) raw_base = raw_base.substr(0, 120);
        const std::string ascii_base = pathSafeAscii(raw_base);
        if (ascii_base == raw_base) continue;  // ASCII title: name unchanged, skip
        // Extension exactly as episodeCacheFile derives it (string-based, no fs::path(url)).
        std::string ext = ".mp3";
        {
            std::string u = ep.audio_url;
            if (auto q = u.find('?'); q != std::string::npos) u = u.substr(0, q);
            auto slash = u.find_last_of("/\\");
            auto dot   = u.find_last_of('.');
            if (dot != std::string::npos && (slash == std::string::npos || dot > slash)
                && u.size() - dot <= 5 && u.size() - dot >= 2) {
                std::string e = u.substr(dot);
                for (char& c : e) c = (char)std::tolower((unsigned char)c);
                ext = e;
            }
        }
        fs::path legacy = dir / utf8Path(raw_base + ext);
        fs::path target = dir / (ascii_base + ext);
        if (fs::exists(legacy, ec) && !fs::exists(target, ec))
            fs::rename(legacy, target, ec);
    }
}

// ─── Episode art (slice 5) ───────────────────────────────────────────────────
// <feeddir>/cover.<ext> - the disk cache for a feed's show art (ext from the art
// URL, default .jpg). Pure.
std::string UIManager::feedArtDiskPath(const std::string& feed_url, const std::string& art_url) const {
    std::string feed_title = config_.podcastFeedTitle(feed_url);
    std::string feed_slug  = pathSafeAscii(sanitizePathComponent(feed_title.empty() ? feed_url : feed_title));
    std::string ext = ".jpg";
    {
        std::string u = art_url;
        if (auto q = u.find('?'); q != std::string::npos) u = u.substr(0, q);
        auto slash = u.find_last_of("/\\");
        auto dot   = u.find_last_of('.');
        if (dot != std::string::npos && (slash == std::string::npos || dot > slash)
            && u.size() - dot <= 5 && u.size() - dot >= 2) {
            std::string e = u.substr(dot);
            for (char& c : e) c = (char)std::tolower((unsigned char)c);
            ext = e;
        }
    }
    fs::path dir = fs::path(CDRipper::musicRoot()) / "re-moct" / "podcasts" / feed_slug;
    return (dir / ("cover" + ext)).string();
}

// Episode art = the episode image if present (on-demand), else the feed show art
// (disk-cached). "" url when the feed has no art -> the pane stays empty.
void UIManager::resolveEpisodeArt(const PodcastEpisode& ep, std::string& url,
                                  bool& is_feed, std::string& disk) const {
    if (!ep.image_url.empty()) { url = ep.image_url; is_feed = false; disk.clear(); return; }
    url     = config_.podcastFeedArt(podcast_feed_url_);
    is_feed = true;
    disk    = url.empty() ? std::string() : feedArtDiskPath(podcast_feed_url_, url);
}

// Spawn the one-shot art fetch (mirrors startRadioArtFetch). Feed art reads the disk
// cache first (offline-capable), else fetches and writes it; episode art is on-demand.
void UIManager::startPodcastArtFetch(const std::string& url, bool is_feed, const std::string& disk) {
    if (url.empty() || podcast_art_active_.load()) return;
    podcast_art_active_.store(true);
    podcast_art_done_.store(false);
    { std::lock_guard<std::mutex> lk(podcast_art_mtx_);
      podcast_art_want_url_ = url; podcast_art_result_.clear(); }
    if (podcast_art_thread_.joinable()) podcast_art_thread_.join();
    std::string u = url, d = disk; bool feed = is_feed;
    podcast_art_thread_ = std::thread([this, u, d, feed]() {
        std::vector<std::uint8_t> bytes;
        if (feed && !d.empty()) {                       // offline path: disk cache first
            std::error_code ec;
            if (fs::exists(d, ec)) {
                std::ifstream f(d, std::ios::binary);
                bytes.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
            }
        }
        if (bytes.empty()) {
            bytes = CoverArt::bytesByUrl(u);            // {} if empty / not a real image
            if (feed && !bytes.empty() && !d.empty()) { // cache the show art for offline reuse
                std::error_code ec; fs::create_directories(fs::path(d).parent_path(), ec);
                std::ofstream of(d, std::ios::binary);
                of.write((const char*)bytes.data(), (std::streamsize)bytes.size());
            }
        }
        { std::lock_guard<std::mutex> lk(podcast_art_mtx_); podcast_art_result_ = std::move(bytes); }
        podcast_art_done_.store(true);
    });
}

// UI thread, per-frame (from drawTrackInfo when a podcast episode plays OR a
// [Podcasts] row is browsed): pick up a finished fetch, kick one if the wanted
// URL's bytes aren't in hand, and (re)render into podcast_art_ when the URL or box
// changes. Mirrors refreshRadioArt. The caller resolves which art (playing episode
// vs highlighted preview) and passes its url/is_feed/disk triple.
// Byte resolution only (no render): pick up a finished fetch for `url` and kick one if
// the resolved bytes aren't for it yet. Single in-flight. Called both per-tick from the
// publish path (so the OS card has art with the Info pane closed) and by refreshPodcastArt
// (which then renders). Sharing one pickup point avoids a double-exchange race.
void UIManager::resolvePodcastArtBytes(const std::string& url, bool is_feed,
                                       const std::string& disk) {
    if (url.empty()) return;
    if (podcast_art_done_.exchange(false)) {            // pick up a finished fetch
        std::vector<std::uint8_t> bytes; std::string forurl;
        { std::lock_guard<std::mutex> lk(podcast_art_mtx_);
          bytes = std::move(podcast_art_result_); forurl = podcast_art_want_url_; }
        if (podcast_art_thread_.joinable()) podcast_art_thread_.join();
        podcast_art_active_.store(false);
        if (forurl == url) {
            podcast_art_bytes_    = std::move(bytes);
            podcast_art_have_url_ = url;
            podcast_art_render_key_.clear();            // force a re-decode
            requestRedraw();
        }
    }
    if (podcast_art_have_url_ != url && !podcast_art_active_.load())
        startPodcastArtFetch(url, is_feed, disk);
}

void UIManager::refreshPodcastArt(const std::string& url, bool is_feed,
                                  const std::string& disk, int box_cols, int box_rows) {
    if (url.empty()) { podcast_art_ = cover::Rendered{}; podcast_art_render_key_.clear(); return; }

    resolvePodcastArtBytes(url, is_feed, disk);         // pickup + fetch trigger (shared)

    std::string rkey = url + "|" + std::to_string(box_cols) + "x" + std::to_string(box_rows);
    if (rkey == podcast_art_render_key_) return;
    if (podcast_art_have_url_ != url) return;           // bytes not resolved yet
    podcast_art_render_key_ = rkey;
    podcast_art_ = cover::Rendered{};
    if (podcast_art_bytes_.empty() || box_cols < 4 || box_rows < 2) return;
    cover::Rendered r = cover::render(podcast_art_bytes_, box_cols, box_rows);
    if (r.ok) podcast_art_ = std::move(r);
}

// THE playing-item predicate. Episodes play as local files, so "what is playing" is
// state-derived: an episode is playing iff we launched one (podcast_playing_path_ set)
// and the audio layer is still on that exact file, and it is not a stream/CD. Every
// consumer that must treat an episode differently from music routes through this - one
// definition, no drift. Deliberately NOT path-based: an episode played as an ordinary
// browser file is a file (Dos ruling D), and it never sets podcast_playing_path_.
bool UIManager::isPlayingPodcast() const {
    return !podcast_playing_path_.empty()
        && !audio_.streamMode() && !audio_.cdMode()
        && audio_.currentTrack().path == podcast_playing_path_;
}

// Play a cached episode file: standalone (NOT added to the playlist, so it never
// mixes into the music queue or scrobbles). Resume is applied by the per-tick
// updatePodcastProgress one-shot, exactly like an audiobook.
void UIManager::playEpisodeFile(const std::string& local_path, const std::string& id,
                                const std::string& art_url, bool art_is_feed,
                                const std::string& art_disk,
                                const std::string& chapters_url) {
    // The episode before this one ends here: its place is kept under its own name.
    if (!podcast_playing_id_.empty() && podcast_playing_id_ != id) flushPodcastProgress();
    audio_.play(local_path);
    podcast_playing_id_     = id;
    podcast_playing_path_   = local_path;
    podcast_playing_pos_    = 0.0;
    podcast_playing_dur_    = 0.0;              // refined from TagLib (track duration) each tick
    podcast_resume_pending_ = true;             // silent one-shot seek to the saved position
    // slice 5: the art shown in the Info pane while this episode plays.
    podcast_playing_art_url_     = art_url;
    podcast_playing_art_is_feed_ = art_is_feed;
    podcast_playing_art_disk_    = art_disk;
    podcast_art_have_url_.clear();              // force a fetch for the new episode's art
    // v1.4.0 (B): resolve this episode's feed chapters now, at play time, so the
    // now-playing suffix and the ,/. jumps work without opening the list first -
    // and so the weekly revalidation runs on an event that actually happens.
    podcast_playing_chapters_url_ = chapters_url;
    resolvePlayingChapters(local_path, chapters_url);
    requestRedraw();
}

// Resolve the playing episode's feed chapters (B). Called once per play, so its one
// filesystem check is not a per-tick probe. A usable sidecar (present, same URL,
// inside the week) is folded straight into the live list; the per-tick chapter path
// then keeps it there. Otherwise - chaptersSidecarUsable having deleted a stale one
// as its side effect, which IS the weekly revalidation firing here - a background
// refetch is kicked and folds in when it lands (pollPodcastChapters). An episode
// that publishes no chapters URL resolves to nothing, exactly as before.
void UIManager::resolvePlayingChapters(const std::string& local_path,
                                       const std::string& chapters_url) {
    if (local_path.empty()) return;
    // Force the per-tick memo to re-read this path: the same file may have just been
    // replayed, or a stale sidecar was deleted a line ago, and the path alone would
    // otherwise keep answering with the old (or empty) list.
    if (chapters_for_path_ == local_path) chapters_for_path_.clear();
    if (!chapters_url.empty() && chaptersSidecarUsable(local_path, chapters_url)) {
        refreshChaptersIfNeeded(local_path, chaptersSidecarPath(local_path));
        return;
    }
    // Embedded chapters (an .m4a that carries its own) still resolve; a gap that the
    // feed could fill kicks the refetch.
    refreshChaptersIfNeeded(local_path);
    if (current_chapters_.empty() && !chapters_url.empty()) {
        chapters_want_ep_id_     = podcast_playing_id_;
        chapters_want_url_       = chapters_url;
        chapters_want_base_      = local_path;
        chapters_want_is_browse_ = false;       // background nicety: silent on failure
        startChaptersFetch();
    }
}

bool UIManager::episodeQueued(const std::string& id) const {
    for (const auto& q : podcast_queue_) if (q.id == id) return true;
    return false;
}

// Enter on an episode row: play the cached file instantly if present; else start (or
// queue) a download that auto-plays when done. If a DIFFERENT episode is mid-download,
// ask the user (popup) whether to wait or interrupt.
void UIManager::startEpisodePlay(int episode_index) {
    if (episode_index < 0 || episode_index >= (int)podcast_episodes_.size()) return;
    const PodcastEpisode& ep = podcast_episodes_[(size_t)episode_index];
    if (ep.audio_url.empty()) { showTrackToast("Episode has no audio", "", ""); return; }

    std::string id   = podcastEpisodeId(ep);
    std::string file = episodeCacheFile(podcast_feed_url_, ep);
    std::error_code ec;
    if (fs::exists(file, ec) && fs::file_size(file, ec) > 0) {
        std::string au; bool af; std::string ad; resolveEpisodeArt(ep, au, af, ad);
        playEpisodeFile(file, id, au, af, ad, ep.chapters_url);  // already downloaded -> instant
        return;
    }
    // Not downloaded. If a DIFFERENT episode is transferring, let the user decide.
    if (podcast_dl_active_.load() && podcast_dl_item_.id != id) {
        podcast_conflict_index_ = episode_index;
        ui_overlay_ = UIOverlay::PodcastPlayConflict;
        requestRedraw();
        return;
    }
    // Nothing active (or THIS episode is the active/queued download) -> queue to play,
    // jumping the front so it plays as soon as the current transfer (if any) frees up.
    enqueueEpisodeDownload(episode_index, /*play_when_done=*/true, /*front=*/true);
}

// Queue an episode for download. play_when_done -> auto-play on completion; front ->
// jump the queue (a play request). Rejects a full queue and dedups against the active
// and queued items. Then pumps the queue.
void UIManager::enqueueEpisodeDownload(int episode_index, bool play_when_done, bool front) {
    if (episode_index < 0 || episode_index >= (int)podcast_episodes_.size()) return;
    const PodcastEpisode& ep = podcast_episodes_[(size_t)episode_index];
    if (ep.audio_url.empty()) { showTrackToast("Episode has no audio", "", ""); return; }

    std::string id   = podcastEpisodeId(ep);
    std::string dest = episodeCachePath(podcast_feed_url_, ep);   // ensures the dir exists
    std::error_code ec;
    if (fs::exists(dest, ec) && fs::file_size(dest, ec) > 0) {    // already downloaded
        if (play_when_done) {
            std::string au; bool af; std::string ad; resolveEpisodeArt(ep, au, af, ad);
            playEpisodeFile(dest, id, au, af, ad, ep.chapters_url);
        } else showTrackToast("Already downloaded", "", "");
        return;
    }
    if (podcast_dl_active_.load() && podcast_dl_item_.id == id) { // this one is transferring now
        if (play_when_done) podcast_dl_item_.play_when_done = true;  // play it when it lands
        else                showTrackToast("Already downloading", "", "");
        return;
    }
    if (episodeQueued(id)) { showTrackToast("Already queued", "", ""); return; }
    if ((int)podcast_queue_.size() >= PODCAST_QUEUE_MAX) {
        showTrackToast("Download queue full (max 5)", "", "");
        return;
    }
    PodcastQueueItem item;
    item.url = ep.audio_url; item.dest = dest; item.id = id;
    item.title = ep.title.empty() ? id : ep.title;
    resolveEpisodeArt(ep, item.art_url, item.art_is_feed, item.art_disk);   // slice 5
    item.chapters_url = ep.chapters_url;    // v1.4.0: primed on completion, like the art
    item.play_when_done = play_when_done;
    if (front) podcast_queue_.push_front(item);
    else       podcast_queue_.push_back(item);
    if (!play_when_done) showTrackToast("Queued for download", foldForDisplay(item.title), "");
    pumpPodcastQueue();
    requestRedraw();
}

// Start the next queued item if the single worker is idle.
void UIManager::pumpPodcastQueue() {
    if (podcast_dl_active_.load() || podcast_queue_.empty()) return;
    PodcastQueueItem item = podcast_queue_.front();
    podcast_queue_.pop_front();
    startActiveDownload(item);
}

// Spawn the download worker for one item (the ONLY transfer at a time). If the file
// appeared meanwhile, skip straight to done.
void UIManager::startActiveDownload(const PodcastQueueItem& item) {
    std::error_code ec;
    if (fs::exists(item.dest, ec) && fs::file_size(item.dest, ec) > 0) {
        if (item.play_when_done)
            playEpisodeFile(item.dest, item.id, item.art_url, item.art_is_feed, item.art_disk,
                            item.chapters_url);
        pumpPodcastQueue();
        return;
    }
    podcast_dl_item_ = item;
    podcast_dl_active_.store(true);
    podcast_dl_done_.store(false);
    podcast_dl_ok_.store(false);
    podcast_dl_received_.store(0);
    podcast_dl_total_.store(0);
    std::atomic_ref<std::int32_t>(podcast_dl_cancel_).store(0);
    if (podcast_dl_thread_.joinable()) podcast_dl_thread_.join();
    podcast_dl_status_ = "Downloading " + foldForDisplay(item.title) + "  [0%]";
    podcast_dl_ticks_ = 0;
    std::string url = item.url, dest = item.dest;
    std::string art_url = item.art_url, art_disk = item.art_disk;
    std::string chap_url = item.chapters_url;
    bool art_is_feed = item.art_is_feed;
    podcast_dl_thread_ = std::thread([this, url, dest, art_url, art_disk, art_is_feed,
                                      chap_url]() {
        core::ProgressFn progress = [this](std::uint64_t recv, std::uint64_t total) {
            podcast_dl_received_.store(recv);
            podcast_dl_total_.store(total);
        };
        bool ok = PodcastClient::download(url, dest, progress, &podcast_dl_cancel_);
        // slice 5: while we're online, cache the show art beside the audio so this
        // downloaded episode shows its poster offline later. Best-effort; never fails
        // the download.
        if (ok && art_is_feed && !art_url.empty() && !art_disk.empty()) {
            std::error_code ec;
            if (!fs::exists(art_disk, ec)) {
                std::vector<std::uint8_t> ab = CoverArt::bytesByUrl(art_url);
                if (!ab.empty()) {
                    fs::create_directories(fs::path(art_disk).parent_path(), ec);
                    std::ofstream of(art_disk, std::ios::binary);
                    of.write((const char*)ab.data(), (std::streamsize)ab.size());
                }
            }
        }
        // v1.4.0: while we're online, cache the feed's chapter document beside the
        // audio, so this episode has its chapters offline - the one you pulled at
        // home and open on the couch with no wifi must not have lost them to lazy
        // fetching. Strictly AFTER the audio succeeded and entirely outside the
        // retry state machine: the episode is already complete (the file IS the
        // truth), so a 404, a timeout or a garbage body is logged and DROPPED -
        // `attempts` is never touched, nothing is requeued, no toast. The sidecar
        // is simply absent, and the next ; on the episode refetches it. A dead
        // chapters URL can cost the chapters; it can never cost the audio.
        if (ok && !chap_url.empty() && !chaptersSidecarUsable(dest, chap_url))
            (void)fetchChaptersSidecar(dest, chap_url);
        podcast_dl_ok_.store(ok);
        podcast_dl_done_.store(true);   // set AFTER ok, so the reader sees a consistent result
    });
    requestRedraw();
}

// Remove the pending/downloaded thing under the cursor (d/Del at the episode level):
// a queued episode leaves the queue, a downloaded one's file is deleted. Resume /
// played state is always kept, so a re-download resumes. Refuses the active transfer
// and a currently-playing file.
void UIManager::deleteEpisodeDownload(int episode_index) {
    if (episode_index < 0 || episode_index >= (int)podcast_episodes_.size()) return;
    const PodcastEpisode& ep = podcast_episodes_[(size_t)episode_index];
    std::string id = podcastEpisodeId(ep);

    if (podcast_dl_active_.load() && podcast_dl_item_.id == id) {
        showTrackToast("Downloading now - can't delete yet", "", "");
        return;
    }
    if (episodeQueued(id)) {                       // pending -> drop it from the queue
        for (auto it = podcast_queue_.begin(); it != podcast_queue_.end(); ++it)
            if (it->id == id) { podcast_queue_.erase(it); break; }
        showTrackToast("Removed from download queue", foldForDisplay(ep.title), "");
        requestRedraw();
        return;
    }
    std::string file = episodeCacheFile(podcast_feed_url_, ep);
    std::error_code ec;
    if (!fs::exists(file, ec) || fs::file_size(file, ec) == 0) {
        showTrackToast("Not downloaded", "", "");
        return;
    }
    if (file == podcast_playing_path_) {
        showTrackToast("Stop the episode before deleting it", "", "");
        return;
    }
    fs::remove(file, ec);
    // The chapters sidecar goes with the audio: unlike resume position and played
    // state - which are kept on purpose, so a re-download resumes - it is derived,
    // refetchable data with nothing of the user's in it.
    fs::remove(chaptersSidecarPath(file), ec);
    fs::remove(chaptersSrcPath(file), ec);
    showTrackToast("Deleted download", foldForDisplay(ep.title), "");
    requestRedraw();
}

// UI thread, per-frame: refresh the live progress line while downloading, and on
// completion play the file (or report failure). The status line lingers ~5s (the
// tick-loop expiry owns the timer).
void UIManager::pollPodcastDownload() {
    if (podcast_dl_active_.load() && !podcast_dl_done_.load()) {
        std::uint64_t recv = podcast_dl_received_.load(), tot = podcast_dl_total_.load();
        int pct = tot > 0 ? (int)(100.0 * (double)recv / (double)tot) : 0;
        std::string line = "Downloading " + foldForDisplay(podcast_dl_item_.title) +
                           "  [" + std::to_string(pct) + "%]";
        if (line != podcast_dl_status_) { podcast_dl_status_ = line; requestRedraw(); }
        return;
    }
    if (podcast_dl_done_.exchange(false)) {
        PodcastQueueItem item = podcast_dl_item_;      // the finished item (UI-thread copy)
        bool ok = podcast_dl_ok_.load();
        if (podcast_dl_thread_.joinable()) podcast_dl_thread_.join();
        podcast_dl_active_.store(false);
        bool cancelled = std::atomic_ref<std::int32_t>(podcast_dl_cancel_).load() != 0;

        if (ok) {
            podcast_dl_status_ = "Downloaded " + foldForDisplay(item.title) + "  [100%]";
            podcast_dl_ticks_ = 0;
            if (item.play_when_done)
                playEpisodeFile(item.dest, item.id, item.art_url, item.art_is_feed, item.art_disk,
                            item.chapters_url);
        } else if (cancelled) {
            // Aborted (quit, or a play-now preempt that already re-queued this item).
            podcast_dl_status_.clear();
            podcast_dl_ticks_ = 0;
        } else {
            // Failure: retry up to 3 times (fetchToFile already removed the partial),
            // then skip so one dead URL never stalls the queue.
            if (++item.attempts < 3) {
                podcast_queue_.push_front(item);                 // restart from scratch
                podcast_dl_status_ = "Retrying " + foldForDisplay(item.title) +
                                     "  (" + std::to_string(item.attempts) + "/3)";
            } else {
                podcast_dl_status_ = "Download failed: " + foldForDisplay(item.title);
            }
            podcast_dl_ticks_ = 0;
        }
        pumpPodcastQueue();     // start the next queued item
        requestRedraw();
    }
}

// ─── Feed-published chapters: the browse-time fetch ──────────────────────────
// One worker for whatever ; last asked for. Idempotent under hammering: a fetch
// already running is never restarted and never cancelled, so pressing ; again on
// the same episode only re-states the status. A ; on a DIFFERENT episode
// meanwhile just moves the want - the running fetch still finishes and still
// caches its document (never wasted), and the newly-wanted one starts when the
// old one lands.
void UIManager::startChaptersFetch() {
    if (podcast_chap_active_.load()) return;                  // single flight
    if (chapters_want_ep_id_.empty() || chapters_want_url_.empty() ||
        chapters_want_base_.empty()) return;

    podcast_chap_active_.store(true);
    podcast_chap_done_.store(false);
    podcast_chap_ok_.store(false);
    { std::lock_guard<std::mutex> lk(podcast_chap_mtx_);
      podcast_chap_key_  = chapters_want_ep_id_;
      podcast_chap_base_ = chapters_want_base_; }
    if (podcast_chap_thread_.joinable()) podcast_chap_thread_.join();
    std::string url = chapters_want_url_, base = chapters_want_base_;
    podcast_chap_thread_ = std::thread([this, url, base]() {
        bool ok = fetchChaptersSidecar(base, url);
        podcast_chap_ok_.store(ok);
        podcast_chap_done_.store(true);   // set AFTER ok, so the reader sees a consistent result
    });
}

// UI thread, per-frame: install a landed fetch. A result serves two independent
// consumers, routed by the episode id it fetched for:
//   1. the PLAYING episode (B) - fold a fresh document into the live list so the
//      now-playing suffix and the ,/. jumps update without the list ever opening;
//   2. the pending ; browse want - open the pane, but only if that same row is
//      still highlighted.
// The two can both fire (browsing the very episode that plays) and stay consistent.
void UIManager::pollPodcastChapters() {
    if (!podcast_chap_done_.exchange(false)) return;
    std::string key, base;
    { std::lock_guard<std::mutex> lk(podcast_chap_mtx_);
      key = podcast_chap_key_; base = podcast_chap_base_; }
    const bool ok = podcast_chap_ok_.load();
    if (podcast_chap_thread_.joinable()) podcast_chap_thread_.join();
    podcast_chap_active_.store(false);

    // Consumer 1 - the playing episode. Fold only when the per-tick chapter path
    // owns the playing chapters (chapters_for_path_ == the playing file): if a
    // browse pane is showing some OTHER item's list, we must not clobber it - the
    // per-tick sidecar-aware refresh will pick the new document up when that pane
    // closes. The download-worker priming never reaches here (it writes the sidecar
    // directly, off this machinery), so a just-downloaded episode already has it.
    if (ok && isPlayingPodcast() && key == podcast_playing_id_ &&
        chapters_for_path_ == podcast_playing_path_) {
        // THE mid-episode swap, made deliberate. The playhead is the anchor: this
        // replaces chapter DATA only and never issues a seek, so the audio does not
        // move one sample. currentChapterIndex() is derived live from positionSec(),
        // so the suffix re-names, and ,/. re-bound, to the new list on the next frame
        // and the next press - the listener is re-described where they are, not
        // relocated. A fetched-but-empty document must not blank a working list under
        // the listener: fold only a non-empty result; the on-disk sidecar is updated
        // regardless, so a genuinely emptied document takes hold at the next play.
        std::vector<Mp4Chapter> prev = current_chapters_;
        std::string prev_path = chapters_for_path_;
        chapters_for_path_.clear();          // force the memo to re-read the new sidecar
        refreshChaptersIfNeeded(podcast_playing_path_,
                                chaptersSidecarPath(podcast_playing_path_));
        if (current_chapters_.empty() && !prev.empty()) {
            current_chapters_  = std::move(prev);      // keep the working list
            chapters_for_path_ = prev_path;
        } else if (right_pane_ == RightPane::Chapters) {
            // Pane open on the playing episode: a changed list can leave the cursor on
            // a now-wrong or out-of-range row, so re-seat it on the chapter under the
            // playhead - the rule ; uses to open the pane while playing.
            chapter_cursor_ = std::max(0, currentChapterIndex());
        }
        requestRedraw();
    }

    // Consumer 2 - the pending want. The want is cleared regardless of who asked, so
    // the single worker frees up; the VISIBLE response (a toast, or opening the pane)
    // belongs to an explicit ; browse only. A play-time revalidation is silent: on
    // success consumer 1 has already folded it, and a failure was logged and dropped
    // in the worker, the same as the download-worker priming.
    if (key == chapters_want_ep_id_) {
        bool was_browse = chapters_want_is_browse_;
        chapters_want_ep_id_.clear();
        chapters_want_url_.clear();
        chapters_want_base_.clear();
        chapters_want_is_browse_ = false;
        if (was_browse) {
            if (!ok) {
                // One honest line; a LATER ; retries. One attempt per explicit press:
                // human-rate, so no storm is possible and no back-off latch is needed.
                showTrackToast("Couldn't fetch chapters", "", "");
            } else if (in_podcasts_ && in_podcast_feed_ && dir_cursor_ >= 1 &&
                       dir_cursor_ - 1 < (int)podcast_episodes_.size() &&
                       podcastEpisodeId(podcast_episodes_[(size_t)(dir_cursor_ - 1)]) == key) {
                const PodcastEpisode& ep = podcast_episodes_[(size_t)(dir_cursor_ - 1)];
                std::error_code ec;
                chapters_for_path_.clear();     // the sidecar landed after the memo was set
                refreshChaptersIfNeeded(base, chaptersSidecarPath(base));
                chapters_ep_id_           = key;
                chapters_ep_downloaded_   = fs::exists(base, ec) && fs::file_size(base, ec) > 0;
                chapters_ep_chapters_url_ = ep.chapters_url;
                resolveEpisodeArt(ep, chapters_ep_art_url_, chapters_ep_art_is_feed_,
                                  chapters_ep_art_disk_);
                if (!current_chapters_.empty()) {
                    // Open on the playhead when this browsed row is the playing episode,
                    // else on chapter 1 (a browsed row has no playhead of its own).
                    chapter_cursor_ = (chapters_for_path_ == audio_.currentTrack().path)
                                          ? std::max(0, currentChapterIndex()) : 0;
                    right_pane_ = RightPane::Chapters;
                } else {
                    showTrackToast("No chapters in this track", "", "");  // fetched, but says nothing
                }
                requestRedraw();
            }
            // Moved to another row: cached silently, no pane, no message.
        }
    }
    startChaptersFetch();   // a want that arrived mid-flight has been waiting on this join
}

// Per-tick resume latch (mirrors updateBookProgress): track the playing episode's
// position, apply the silent one-shot resume, and flush progress on a transition.
void UIManager::updatePodcastProgress() {
    bool playing = (audio_.state() != PlaybackState::Stopped);
    const auto& tr = audio_.currentTrack();
    bool is_ep = playing && isPlayingPodcast();   // identity via the one predicate; `playing` gates the transition/flush

    if (!is_ep) {
        if (!podcast_playing_id_.empty()) {     // transition: stopped or switched away
            flushPodcastProgress();
            podcast_playing_id_.clear();
            podcast_playing_path_.clear();
            podcast_playing_pos_ = 0.0;
            podcast_playing_dur_ = 0.0;
            podcast_resume_pending_ = false;
            podcast_playing_art_url_.clear();   // slice 5: drop the episode art
            podcast_playing_art_disk_.clear();
            podcast_playing_chapters_url_.clear();   // v1.4.0: drop the episode chapters URL
        }
        return;
    }
    if (podcast_resume_pending_) {
        double saved = config_.podcastEpisodePos(podcast_playing_id_);
        double pos   = audio_.positionSec();
        if (saved <= 1.0)      podcast_resume_pending_ = false;        // nothing to resume
        else if (pos < 2.0)  { audio_.seekTo(saved); podcast_resume_pending_ = false; }
        else if (pos > 3.0)    podcast_resume_pending_ = false;        // already moved on
        // else 2..3s: wait a tick for the decoder to settle
    }
    podcast_playing_pos_ = audio_.positionSec();
    if (tr.duration_sec > 0) podcast_playing_dur_ = (double)tr.duration_sec;
}

// Persist the playing episode's resume position (mirrors flushBookProgress). Near
// the start -> not-started (0). Within 15s of the end -> finished (played, 0).
void UIManager::flushPodcastProgress() {
    if (podcast_playing_id_.empty()) return;
    double pos = podcast_playing_pos_, dur = podcast_playing_dur_;
    if (pos < 5.0) {
        config_.setPodcastEpisodePos(podcast_playing_id_, 0.0);
    } else if (dur > 0.0 && pos > dur - 15.0) {
        config_.setPodcastEpisodePos(podcast_playing_id_, 0.0);
        config_.setPodcastEpisodePlayed(podcast_playing_id_, true);
    } else {
        config_.setPodcastEpisodePos(podcast_playing_id_, pos);
    }
    config_.save();
}

// Track-end hook (called from main's auto-advance callback BEFORE any playlist
// advance): if the finished track is the podcast episode, mark it played and STOP -
// no auto-advance into the music queue. Returns true if it consumed the event.
bool UIManager::onEpisodeTrackEnd() {
    const auto& tr = audio_.currentTrack();
    if (podcast_playing_path_.empty() || tr.path != podcast_playing_path_) return false;
    if (!podcast_playing_id_.empty()) {
        config_.setPodcastEpisodePos(podcast_playing_id_, 0.0);
        config_.setPodcastEpisodePlayed(podcast_playing_id_, true);
        config_.save();
    }
    podcast_playing_id_.clear();
    podcast_playing_path_.clear();
    podcast_playing_pos_ = 0.0;
    podcast_playing_dur_ = 0.0;
    podcast_resume_pending_ = false;
    audio_.stop();
    requestRedraw();
    return true;
}

// Podcast play-conflict popup (slice 4): a different episode is downloading and the
// user pressed play. Offers wait-and-queue vs interrupt. Mirrors drawConvertScope's box.
void UIManager::drawPodcastPlayConflict() {
    const int BOX_W = 62, BOX_H = 9;
    int y0 = (screen_rows_ - BOX_H) / 2, x0 = (screen_cols_ - BOX_W) / 2;
    if (y0 < 0) y0 = 0;
    if (x0 < 0) x0 = 0;
    WINDOW* w = newwin(BOX_H, BOX_W, y0, x0);
    if (!w) return;
    wbkgd(w, config_.awesome_mode ? COLOR_PAIR(CP_DIM) : COLOR_PAIR(0));
    werase(w);
    const char* title = " DOWNLOAD IN PROGRESS ";
    panelFrame(w, title, true);
    if (!config_.awesome_mode) mvwaddstr(w, 0, (BOX_W - (int)strlen(title)) / 2, title);

    std::string active = "Downloading: " + foldForDisplay(podcast_dl_item_.title);
    std::string want;
    if (podcast_conflict_index_ >= 0 && podcast_conflict_index_ < (int)podcast_episodes_.size())
        want = "You pressed play on: " +
               foldForDisplay(podcast_episodes_[(size_t)podcast_conflict_index_].title);
    mvwaddnstr(w, 2, 3, active.c_str(), BOX_W - 5);
    mvwaddnstr(w, 3, 3, want.c_str(),   BOX_W - 5);
    mvwaddstr(w, 5, 3, "[W] Wait - queue this to play next");
    mvwaddstr(w, 6, 3, "[P] Play now - interrupt the download (it restarts later)");
    mvwaddstr(w, 7, 3, "[Esc] Cancel");
    show(w);
    delwin(w);
}

// Add or remove a library root (slice 11). Mirrors drawPodcastPlayConflict's box.
//
// A popup rather than a silent toggle because ADDING a root starts a scan, and a
// keystroke that costs 15.8 seconds should say so first. Removal confirms too, and
// says what it does - the records go IMMEDIATELY, no rescan - because "did that work,
// or is something still pending?" is the question a silent removal leaves behind.
void UIManager::drawLibraryRootConfirm() {
    const int BOX_W = 66, BOX_H = 9;
    int y0 = (screen_rows_ - BOX_H) / 2, x0 = (screen_cols_ - BOX_W) / 2;
    if (y0 < 0) y0 = 0;
    if (x0 < 0) x0 = 0;
    WINDOW* w = newwin(BOX_H, BOX_W, y0, x0);
    if (!w) return;
    wbkgd(w, config_.awesome_mode ? COLOR_PAIR(CP_DIM) : COLOR_PAIR(0));
    werase(w);
    const char* title = lib_root_removing_ ? " REMOVE LIBRARY FOLDER " : " ADD LIBRARY FOLDER ";
    panelFrame(w, title, true);
    if (!config_.awesome_mode) mvwaddstr(w, 0, (BOX_W - (int)strlen(title)) / 2, title);

    mvwaddnstr(w, 2, 3, foldForDisplay(lib_root_candidate_).c_str(), BOX_W - 5);
    if (lib_root_removing_) {
        mvwaddstr(w, 4, 3, "Its tracks leave the library immediately. The files are");
        mvwaddstr(w, 5, 3, "not touched, and no rescan is needed.");
    } else {
        mvwaddstr(w, 4, 3, "The library will scan this folder and everything under it.");
        mvwaddstr(w, 5, 3, "Folders already indexed are revalidated, not re-read.");
    }
    mvwaddstr(w, 7, 3, lib_root_removing_ ? "[Y] Remove it    [Esc] Cancel"
                                          : "[Y] Add it       [Esc] Cancel");
    show(w);
    delwin(w);
}

// First-use Podcast Index credentials modal (slice 6). Reactive - only shown when the
// user presses / in [Podcasts] with no key/secret configured (never a startup nag). The
// signup URL is shown as READABLE TEXT, not just behind [S], so a failed launcher, a
// headless/SSH session, or a moved page is an inconvenience rather than a dead end.
void UIManager::drawPodcastIndexCreds() {
    const int BOX_W = 66, BOX_H = 11;
    int y0 = (screen_rows_ - BOX_H) / 2, x0 = (screen_cols_ - BOX_W) / 2;
    if (y0 < 0) y0 = 0;
    if (x0 < 0) x0 = 0;
    WINDOW* w = newwin(BOX_H, BOX_W, y0, x0);
    if (!w) return;
    wbkgd(w, config_.awesome_mode ? COLOR_PAIR(CP_DIM) : COLOR_PAIR(0));
    werase(w);
    const char* title = " PODCAST INDEX SEARCH ";
    panelFrame(w, title, true);
    if (!config_.awesome_mode) mvwaddstr(w, 0, (BOX_W - (int)strlen(title)) / 2, title);

    mvwaddnstr(w, 2, 3, "Searching for new podcasts needs a free Podcast Index API key.", BOX_W - 5);
    mvwaddnstr(w, 3, 3, "Register with just an email and get a key + secret instantly:", BOX_W - 5);
    mvwaddnstr(w, 4, 5, "https://api.podcastindex.org/signup", BOX_W - 7);
    mvwaddstr(w, 6, 3, "[S] Open that page in your browser");
    mvwaddstr(w, 7, 3, "[E] Enter key and secret now");
    mvwaddstr(w, 8, 3, "[Esc] Cancel");
    show(w);
    delwin(w);
}

// convert-core: pick the convert scope (this file / this folder / marked set).
void UIManager::drawConvertScope() {
    const int BOX_W = 60, BOX_H = 13;
    int y0 = (screen_rows_ - BOX_H) / 2, x0 = (screen_cols_ - BOX_W) / 2;
    if (y0 < 0) y0 = 0; if (x0 < 0) x0 = 0;
    WINDOW* w = newwin(BOX_H, BOX_W, y0, x0);
    if (!w) return;
    wbkgd(w, config_.awesome_mode ? COLOR_PAIR(CP_DIM) : COLOR_PAIR(0));
    werase(w);
    const char* title = " CONVERT ";
    panelFrame(w, title, true);
    if (!config_.awesome_mode) mvwaddstr(w, 0, (BOX_W - (int)strlen(title)) / 2, title);

    int folder_n = 0;
    if (!convert_src_dir_.empty()) {
        std::error_code ec;
        namespace fs = std::filesystem;
        for (fs::directory_iterator it(convert_src_dir_, ec), end; !ec && it != end; it.increment(ec))
            if (it->is_regular_file(ec) && convertSupportedInput(it->path().string())) ++folder_n;
    }

    mvwaddstr(w, 2, 3, "Convert to another format:");
    auto row = [&](int y, bool on, const std::string& s) {
        if (!on) wattron(w, A_DIM);
        mvwaddnstr(w, y, 3, s.c_str(), BOX_W - 5);
        if (!on) wattroff(w, A_DIM);
    };
    row(4, !convert_single_.empty(), convert_single_.empty()
        ? "[1] This file: (no audio file focused)"
        : "[1] This file: " + foldForDisplay(std::filesystem::path(convert_single_).filename().string()));
    row(5, !convert_src_dir_.empty(), convert_src_dir_.empty()
        ? "[2] This folder: (n/a here)"
        : "[2] This folder: " + std::to_string(folder_n) + " file(s)");
    row(6, !marked_.empty(), marked_.empty()
        ? "[3] Marked set: (none - press u to mark)"
        : "[3] Marked set: " + std::to_string((int)marked_.size()) + " file(s)");
    // [4]/[5] audio-transcode the pane / a focused playlist file's entries through
    // the same encoder as [1]-[3]; CD/stream entries are skipped (counted here).
    int pl_skip = 0;
    for (std::size_t i = 0; i < viewed().size(); ++i) {
        const std::string& pp = viewed().at(i).path;
        if (isCDTrackPath(pp) || isStreamPath(pp)) ++pl_skip;
    }
    const int pl_keep = (int)viewed().size() - pl_skip;
    row(7, viewed().size() > 0, viewed().size() == 0
        ? "[4] Playlist pane: (empty)"
        : "[4] Playlist pane: " + std::to_string(pl_keep) +
          (pl_keep == 1 ? " entry" : " entries") +
          (pl_skip ? " (+" + std::to_string(pl_skip) + " stream/CD skipped)" : ""));
    row(8, !convert_pl_file_.empty(), convert_pl_file_.empty()
        ? "[5] Playlist file: (focus a .m3u/.pls/.xspf)"
        : "[5] Playlist file: " +
          foldForDisplay(std::filesystem::path(convert_pl_file_).filename().string()));
    mvwaddstr(w, 10, 3, "[1-5] pick   [Esc] cancel");
    show(w); delwin(w);
}

// Shift+S on a playlist file: pick a container to reformat it into, with the dst
// preview (auto-suffixed, never overwrites), or [S] to fall back to the normal
// pane save. The write itself is handled in the input path (scratch load -> save).
void UIManager::drawPlaylistFormat() {
    const int BOX_W = 60, BOX_H = 13;
    int y0 = (screen_rows_ - BOX_H) / 2, x0 = (screen_cols_ - BOX_W) / 2;
    if (y0 < 0) y0 = 0;
    if (x0 < 0) x0 = 0;
    WINDOW* w = newwin(BOX_H, BOX_W, y0, x0);
    if (!w) return;
    wbkgd(w, config_.awesome_mode ? COLOR_PAIR(CP_DIM) : COLOR_PAIR(0));
    werase(w);
    const char* title = " SAVE PLAYLIST ";
    panelFrame(w, title, true);
    if (!config_.awesome_mode) mvwaddstr(w, 0, (BOX_W - (int)strlen(title)) / 2, title);

    namespace fs = std::filesystem;
    static const char* kPlNames[] = { "M3U8 (extended M3U)", "PLS", "XSPF" };
    static const char* kPlExts[]  = { ".m3u8", ".pls", ".xspf" };
    mvwaddnstr(w, 2, 3, ("Reformat: " +
        foldForDisplay(fs::path(plexp_src_).filename().string())).c_str(), BOX_W - 5);
    for (int i = 0; i < 3; ++i) {
        if (i == plexp_focus_) wattron(w, A_REVERSE);
        mvwaddnstr(w, 4 + i, 3,
                   ("[" + std::to_string(i + 1) + "] " + kPlNames[i]).c_str(), BOX_W - 5);
        if (i == plexp_focus_) wattroff(w, A_REVERSE);
    }
    // dst preview (same derivation as the Enter handler, incl. the collision suffix)
    fs::path dir = fs::path(plexp_src_).parent_path();
    std::string stem = fs::path(plexp_src_).stem().string();
    fs::path dst = dir / (stem + kPlExts[plexp_focus_]);
    for (int suf = 1; fs::exists(dst) && suf < 100; ++suf)
        dst = dir / (stem + "-" + std::to_string(suf) + kPlExts[plexp_focus_]);
    mvwaddnstr(w, 8, 3, ("To: " + foldForDisplay(dst.string())).c_str(), BOX_W - 5);
    mvwaddnstr(w, 9, 3, "[S] Save as... (pane -> name + path)", BOX_W - 5);
    mvwaddstr(w, BOX_H - 2, 3, "[1-3/Up/Down] format   [Enter] write   [Esc] cancel");
    show(w); delwin(w);
}

// convert-core: pick the output format + quality (single-select + the shared
// per-row quality editor). Quality edits the rip config knobs (the reuse).
void UIManager::drawConvertConfirm() {
    const int BOX_W = 62, BOX_H = 12 + kRipFormatCount;
    int y0 = (screen_rows_ - BOX_H) / 2, x0 = (screen_cols_ - BOX_W) / 2;
    if (y0 < 0) y0 = 0; if (x0 < 0) x0 = 0;
    WINDOW* w = newwin(BOX_H, BOX_W, y0, x0);
    if (!w) return;
    wbkgd(w, config_.awesome_mode ? COLOR_PAIR(CP_DIM) : COLOR_PAIR(0));
    werase(w);
    const char* title = " CONVERT TO ";
    panelFrame(w, title, true);
    if (!config_.awesome_mode) mvwaddstr(w, 0, (BOX_W - (int)strlen(title)) / 2, title);

    namespace fs = std::filesystem;
    std::string scope;
    if (convert_scope_ == 1) scope = "1 file: " + fs::path(convert_single_).filename().string();
    else if (convert_scope_ == 2) scope = "folder: " + fs::path(convert_src_dir_).filename().string();
    else if (convert_scope_ == 3) scope = std::to_string((int)marked_.size()) + " marked file(s)";
    else if (convert_scope_ == 4) {
        int keep = 0;
        for (std::size_t i = 0; i < viewed().size(); ++i) {
            const std::string& pp = viewed().at(i).path;
            if (!isCDTrackPath(pp) && !isStreamPath(pp)) ++keep;
        }
        scope = std::to_string(keep) + (keep == 1 ? " pane entry" : " pane entries");
    }
    else if (convert_scope_ == 5) scope = "file: " + fs::path(convert_pl_file_).filename().string();
    mvwaddnstr(w, 2, 3, foldForDisplay(scope).c_str(), BOX_W - 5);

    mvwaddstr(w, 4, 3, "Output format");
    mvwaddstr(w, 4, BOX_W - 15, "(1-6 select)");
    for (int i = 0; i < kRipFormatCount; ++i) {
        const auto& r = kRipFormats[i];
        bool alt = r.id == RipFormat::Mp3 ? config_.mp3_cbr
                 : r.id == RipFormat::Opus ? !config_.opus_vbr
                 : r.id == RipFormat::M4a ? !config_.aac_vbr : false;
        std::string q = encoderQualityLabel(r.id, alt, config_.mp3,
            r.id == RipFormat::Mp3 ? config_.mp3_cbr_bitrate
            : r.id == RipFormat::M4a ? config_.aac_cbr_bitrate : config_.opus_bitrate,
            config_.flac_level, config_.wavpack_mode, config_.aac_vbr_level);
        const char* cur = (i == convert_focus_) ? "> " : "  ";
        mvwprintw(w, 5 + i, 3, "%s(%c) %d  %-8s %s",
                  cur, (convert_fmt_ == r.id) ? '*' : ' ', i + 1, r.label, q.c_str());
    }
    {
        const auto& fr = kRipFormats[convert_focus_];
        bool alt = fr.id == RipFormat::Mp3 ? config_.mp3_cbr
                 : fr.id == RipFormat::Opus ? !config_.opus_vbr
                 : fr.id == RipFormat::M4a ? !config_.aac_vbr : false;
        if (const char* hint = encoderAxisHint(fr.id, alt))
            mvwaddstr(w, 5 + kRipFormatCount, 5, hint);
    }
    int note_y = 6 + kRipFormatCount;
    mvwaddstr(w, note_y, 3, "Output is 44.1 kHz (sources are resampled).");
    if (convert_scope_ == 1 && !convert_single_.empty()) {
        int sr = 0;
        try {
            // A cue track: the rate that matters is the audio file's.
            const std::string probe = cue::sourceOf(convert_single_);
            tagfile::Ref f(probe, true);
            sr = tagfile::audio(f, probe).rate;
        } catch (...) {}
        if (sr > 44100) {
            wattron(w, COLOR_PAIR(CP_STATUS_ERR) | A_BOLD);
            mvwprintw(w, note_y + 1, 3, "Source is %d kHz; output will be 44.1 kHz.", sr / 1000);
            wattroff(w, COLOR_PAIR(CP_STATUS_ERR) | A_BOLD);
        }
    }
    mvwaddstr(w, BOX_H - 2, 3, "[Enter] convert   [Esc] cancel");
    show(w); delwin(w);
}

// ─── The release / medium picker (^R) ────────────────────────────────────────
// Its own overlay rather than a mode bolted onto MBSearch: that modal is two
// text fields over a list of MBSearchResult, this is no text fields over a list
// of MBRelease, and threading a flag through both handlers would make one
// function mean two things. What IS shared is formatCandidateRow() - the two
// lists must look identical, because Dos already reads the ^F rows fluently.
// ─── Cover art: the modal preview, and the picker ───────────────────────────
// The confirm modal shows the IMAGE, not a filename, because "is this the right
// cover" is not a question a path answers. The automatic pick is previewed from
// /front-250 (~10 KB) rather than the index, so seeing it costs one small
// request and the 27 KB listing is fetched only if somebody asks to choose.
void UIManager::startRipArtFetch(const std::string& mbid, int box_cols, int box_rows) {
    if (rip_art_active_.load()) return;
    rip_art_active_.store(true);
    rip_art_done_.store(false);
    if (rip_art_thread_.joinable()) rip_art_thread_.join();
    std::string id = mbid; int bc = box_cols, br = box_rows;
    rip_art_thread_ = std::thread([this, id, bc, br]() {
        std::vector<std::uint8_t> b = CoverArt::frontThumbByMbid(id);
        { std::lock_guard<std::mutex> lk(rip_art_mtx_); rip_art_result_ = std::move(b); }
        (void)bc; (void)br;
        rip_art_done_.store(true);
    });
}

// Called from the modal's draw. Never blocks: the box is empty for a beat and
// then fills in, the same contract the Info pane's art already has.
void UIManager::refreshRipArt(const std::string& mbid, int box_cols, int box_rows) {
    const std::string key = mbid + "|" + std::to_string(box_cols) + "x" + std::to_string(box_rows);
    if (rip_art_done_.exchange(false)) {
        std::vector<std::uint8_t> b;
        { std::lock_guard<std::mutex> lk(rip_art_mtx_); b = std::move(rip_art_result_); }
        rip_art_active_.store(false);
        // Only adopt the automatic art if nobody has CHOSEN any. A choice
        // outranks the default and must not be overwritten by a late fetch.
        if (!b.empty() && rip_art_bytes_.empty()) {
            rip_art_bytes_ = std::move(b);
            rip_art_label_ = "front cover (automatic)";
        }
        if (!rip_art_bytes_.empty())
            rip_art_render_ = cover::render(rip_art_bytes_, box_cols, box_rows);
        rip_art_key_ = key;
        redraw_needed_.store(true);
        return;
    }
    if (rip_art_key_ == key) return;              // already current
    if (!rip_art_bytes_.empty()) {                // have bytes, just need this size
        rip_art_render_ = cover::render(rip_art_bytes_, box_cols, box_rows);
        rip_art_key_    = key;
        return;
    }
    if (!mbid.empty()) startRipArtFetch(mbid, box_cols, box_rows);
}

// ─── The picker ─────────────────────────────────────────────────────────────
void UIManager::openArtPicker() {
    std::string mbid, artist, album;
    {
        std::lock_guard<std::mutex> lk(mb_mutex_);
        mbid   = mb_release_.mb_id;
        artist = mb_release_.artist;
        album  = mb_release_.title;
    }
    // A Discogs release carries no MusicBrainz id, so there is no archive to
    // list - this used to refuse to open at all, which left the discs with the
    // LEAST trustworthy automatic pick as the only ones with no way to change
    // it. The free-text search that the ripper would run anyway now runs here
    // instead, and its candidates become the rows.
    art_pick_ = {};
    art_pick_.loading = true;
    art_pick_.disc_tracks = cdTrackCount();
    art_thumb_want_   = -1;
    art_thumb_row_    = -1;
    art_index_done_.store(false);
    if (art_index_thread_.joinable()) art_index_thread_.join();
    art_index_thread_ = std::thread([this, mbid, artist, album]() {
        std::vector<CoverArt::CaaImage> v;
        std::vector<art::Candidate>     t;
        if (!mbid.empty()) v = CoverArt::indexByMbid(mbid);
        // The SAME condition the ripper's own fallback uses (CDRipper.cpp: only
        // when CAA gave nothing), so the picker never offers a source the rip
        // would not have reached.
        if (v.empty()) t = CoverArt::candidatesByText(artist, album);
        {
            std::lock_guard<std::mutex> lk(art_pick_mtx_);
            art_index_result_ = std::move(v);
            art_text_result_  = std::move(t);
        }
        art_index_done_.store(true);
    });
    ui_overlay_ = UIOverlay::ArtPick;
    redraw_needed_.store(true);
}

// Run-loop drain. Two async results land here: the index once, and a preview
// thumbnail whenever the cursor settles. Debounced so holding an arrow key does
// not fetch a picture per row.
void UIManager::serviceArtPicker() {
    if (art_index_done_.exchange(false)) {
        std::vector<CoverArt::CaaImage> v;
        std::vector<art::Candidate>     t;
        {
            std::lock_guard<std::mutex> lk(art_pick_mtx_);
            v = std::move(art_index_result_);
            t = std::move(art_text_result_);
        }
        art_pick_.images  = std::move(v);
        art_pick_.texts   = std::move(t);
        art_pick_.loading = false;
        if (art_pick_.rows() == 0)
            art_pick_.note = "No cover art found for this release";
        else {
            // Start on what the automatic path would have taken - the honest
            // opening position, and it answers "what would I have got" before
            // "what else is there". NOT on a row whose comment happens to start
            // with the disc number: that would invent a link the data lacks.
            // Both sources mark that row; only the field differs.
            if (art_pick_.images.empty()) {
                for (std::size_t i = 0; i < art_pick_.texts.size(); ++i)
                    if (art_pick_.texts[i].automatic) { art_pick_.cursor = (int)i; break; }
            } else {
                for (std::size_t i = 0; i < art_pick_.images.size(); ++i)
                    if (art_pick_.images[i].front) { art_pick_.cursor = (int)i; break; }
            }
            art_thumb_want_ = art_pick_.cursor;
        }
        redraw_needed_.store(true);
    }
    if (art_thumb_done_.exchange(false)) {
        cover::Rendered r; int row;
        { std::lock_guard<std::mutex> lk(art_pick_mtx_); r = std::move(art_thumb_result_); row = art_thumb_row_; }
        // Only show it if the cursor is still on the row it was fetched for -
        // otherwise a slow fetch would paint a stale neighbour's picture.
        if (row == art_pick_.cursor) { art_pick_.preview = std::move(r); art_pick_.preview_for = row; }
        art_thumb_row_ = -1;
        redraw_needed_.store(true);
    }
    if (ui_overlay_ != UIOverlay::ArtPick) return;
    if (art_thumb_want_ >= 0 && art_thumb_want_ != art_pick_.preview_for
        && art_thumb_row_ < 0) {
        if (++art_thumb_settle_ < 3) return;        // ~a quarter second of rest
        art_thumb_settle_ = 0;
        const int row = art_thumb_want_;
        if (row < 0 || row >= art_pick_.rows()) return;
        if (art_thumb_thread_.joinable()) art_thumb_thread_.join();
        art_thumb_row_ = row;
        const std::string url = art_pick_.thumbUrl(row);
        art_thumb_thread_ = std::thread([this, url]() {
            std::vector<std::uint8_t> b = CoverArt::bytesByUrl(url);
            cover::Rendered r;
            if (!b.empty()) r = cover::render(b, 22, 11);
            { std::lock_guard<std::mutex> lk(art_pick_mtx_); art_thumb_result_ = std::move(r); }
            art_thumb_done_.store(true);
        });
    }
}

// Draw a rendered art grid at (y, x) in `w`, allocating the shared colour-pair
// table for it first. THE TABLE IS ONE GLOBAL RESOURCE with an ownership key
// (art_pairs_key_) - the Info pane, the confirm modal and the art picker all
// draw through here so only one protocol touches it, and whoever drew last owns
// it. A different key simply re-allocates on the next draw, which is what the
// key was built to do.
void UIManager::drawArtGrid(WINDOW* w, const cover::Rendered& art,
                            int y, int x, const std::string& key) {
    if (!w || !art.ok || art.cells.empty()) return;
    if (key != art_pairs_key_) {
        art_pairs_.clear();
        if (allocArtColorPairs(art, art_pairs_)) art_pairs_key_ = key;
        else { art_pairs_key_.clear(); return; }
    }
    if (art_pairs_.size() < art.cells.size()) return;
    for (int cy = 0; cy < art.rows; ++cy)
        for (int cx = 0; cx < art.cols; ++cx) {
            cchar_t cc; wchar_t s[2] = { (wchar_t)0x2580, 0 };   // UPPER HALF BLOCK
            setcchar(&cc, s, A_NORMAL,
                     art_pairs_[(std::size_t)cy * art.cols + cx], nullptr);
            mvwadd_wch(w, y + cy, x + cx, &cc);
        }
}

void UIManager::drawArtPick() {
    const int BOX_W = std::min(screen_cols_ - 4, 78);
    const int BOX_H = std::min(screen_rows_ - 4, 20);
    int y0 = (screen_rows_ - BOX_H) / 2, x0 = (screen_cols_ - BOX_W) / 2;
    if (y0 < 0) y0 = 0;
    if (x0 < 0) x0 = 0;
    if (!art_pick_win_ || getmaxx(art_pick_win_) != BOX_W || getmaxy(art_pick_win_) != BOX_H) {
        if (art_pick_win_) { delwin(art_pick_win_); art_pick_win_ = nullptr; }
        art_pick_win_ = newwin(BOX_H, BOX_W, y0, x0);
    } else mvwin(art_pick_win_, y0, x0);
    WINDOW* w = art_pick_win_;
    if (!w) return;
    wbkgd(w, config_.awesome_mode ? COLOR_PAIR(CP_DIM) : COLOR_PAIR(0));
    werase(w);
    const char* title = " COVER ART ";
    panelFrame(w, title, true);
    if (!config_.awesome_mode)
        mvwaddstr(w, 0, (BOX_W - (int)strlen(title)) / 2, title);

    // The preview column only exists if the box is wide enough for it. The list
    // is the feature and the picture is the aid, so the list never gives up room.
    const int ART_W = 22;
    const bool art_col = BOX_W >= 44 + ART_W + 4;
    const int  list_w  = (art_col ? BOX_W - ART_W - 6 : BOX_W - 4);

    if (art_pick_.loading) {
        mvwaddstr(w, 2, 3, "Fetching the cover-art listing...");
    } else if (art_pick_.rows() == 0) {
        mvwaddnstr(w, 2, 3, art_pick_.note.c_str(), list_w);
    } else {
        const bool caa = !art_pick_.images.empty();
        if (caa) {
            mvwprintw(w, 2, 3, "%d images. The comment is whoever uploaded it talking.",
                      (int)art_pick_.images.size());
        } else {
            // The disc's OWN track count, stated ONCE. It belongs to the disc,
            // not to any candidate, and saying it here lets every row's "20t"
            // be compared without RE-MOCT ranking on it. No match tick: a
            // 12-track DIFFERENT album matches a 12-track disc just as exactly,
            // so a tick would read as verification the data cannot support.
            if (art_pick_.disc_tracks > 0)
                mvwprintw(w, 2, 3,
                          "%d albums. This disc has %d tracks.  * = the automatic pick.",
                          (int)art_pick_.texts.size(), art_pick_.disc_tracks);
            else
                mvwprintw(w, 2, 3, "%d albums.  * = the automatic pick.",
                          (int)art_pick_.texts.size());
        }
        const int LIST_START = 4;
        const int LIST_ROWS  = BOX_H - LIST_START - 3;
        int top = art_pick_.cursor - LIST_ROWS + 1;
        if (top < 0) top = 0;
        for (int i = 0; i < LIST_ROWS; ++i) {
            const int idx = top + i;
            if (idx >= art_pick_.rows()) break;
            std::string line;
            if (caa) {
                const CoverArt::CaaImage& im = art_pick_.images[(std::size_t)idx];
                // Type is a NARROW hint and never the wide column: it reads
                // "Medium" for nineteen rows on the measured release, several of
                // whose comments say Booklet or Tracklist. No dimensions column -
                // the index has no such field. No size column - it is constant.
                std::string ty = foldForDisplay(im.type);
                if (ty.size() > 8) ty.resize(8);
                std::string cm = foldForDisplay(im.comment);
                if (cm.empty()) cm = "-";
                char head[24];
                std::snprintf(head, sizeof head, "%-8s ", ty.c_str());
                line = head + cm;
                if (im.front) line += "   (automatic)";
            } else {
                // THE SAME ROW AS ^F AND ^R. These candidates have no comment and
                // no type, but they do have what those lists show - title, year,
                // country, track count - so this reuses the shared formatter
                // rather than inventing a third grammar. Folded HERE, because
                // formatCandidateRow takes strings already folded (MBLookup.h).
                const art::Candidate& c = art_pick_.texts[(std::size_t)idx];
                CandidateRow r;
                r.artist     = foldForDisplay(c.artist);
                r.title      = foldForDisplay(c.title);
                r.year       = c.year;          // "" on Deezer - omitted, not padded
                r.country    = c.country;       // "" on Deezer - likewise
                r.right      = art::trackCell(c.tracks);
                // The automatic pick is marked INSIDE the tag - "[iT*]" - and the
                // header line says what the star means. The CAA list appends the
                // word "(automatic)", which cannot work here: formatCandidateRow
                // pads to exactly `width` and right-aligns the tail, so an
                // appended word is past the edge and mvwaddnstr cuts it off. The
                // fix of reserving 12 columns for it was measured and rejected -
                // with the preview column the list is 50 wide, and the reserve
                // truncated "Relish (Expanded Edition)" to "Relish>", destroying
                // THE ONE FIELD THAT DISTINGUISHES THESE ROWS. A star costs one
                // column and keeps every other column aligned.
                r.source_tag = c.automatic ? c.source + "*" : c.source;
                line = formatCandidateRow(idx, r, list_w);
            }
            const bool hi = (idx == art_pick_.cursor);
            if (hi) wattron(w, COLOR_PAIR(CP_SELECTED) | A_BOLD);
            mvwaddnstr(w, LIST_START + i, 2, line.c_str(), list_w);
            if (hi) wattroff(w, COLOR_PAIR(CP_SELECTED) | A_BOLD);
        }
        if (art_col) {
            const int ax = BOX_W - ART_W - 3, ay = 4;
            if (art_pick_.preview.ok && art_pick_.preview_for == art_pick_.cursor)
                drawArtGrid(w, art_pick_.preview, ay, ax,
                            "artpick|" + art_pick_.rowKey(art_pick_.cursor));
            else
                mvwaddstr(w, ay, ax, "...");
        }
    }
    mvwhline(w, BOX_H - 2, 1, ACS_HLINE, BOX_W - 2);
    mvwaddstr(w, BOX_H - 1, 2, "Up/Down:choose   Enter:use this art   Esc:keep the current");
    show(w);
}

void UIManager::handleArtPickInput(int ch) {
    auto close = [&]() {
        if (art_pick_win_) { delwin(art_pick_win_); art_pick_win_ = nullptr; }
        ui_overlay_ = UIOverlay::RipConfirm;   // back to where it was opened from
        redraw_needed_.store(true);
    };
    if (ch == 27) { close(); return; }
    if (ch < 32 && ch != '\n' && ch != '\r') { close(); handleInput(ch); return; }
    if (art_pick_.rows() == 0) {
        if (ch == '\n' || ch == '\r' || ch == KEY_ENTER) close();
        return;
    }
    if (ch == KEY_UP) {
        if (art_pick_.cursor > 0) {
            --art_pick_.cursor; art_thumb_want_ = art_pick_.cursor;
            art_thumb_settle_ = 0; redraw_needed_.store(true);
        }
        return;
    }
    if (ch == KEY_DOWN) {
        if (art_pick_.cursor < art_pick_.rows() - 1) {
            ++art_pick_.cursor; art_thumb_want_ = art_pick_.cursor;
            art_thumb_settle_ = 0; redraw_needed_.store(true);
        }
        return;
    }
    if (ch != '\n' && ch != '\r' && ch != KEY_ENTER) return;

    // Chosen. The FULL image is fetched now - the 250px preview is for looking
    // at, not for embedding. Both sources publish a full-size URL, so the two
    // row kinds differ only in what the choice is CALLED afterwards.
    std::string url, label;
    if (!art_pick_.images.empty()) {
        const CoverArt::CaaImage& im = art_pick_.images[(std::size_t)art_pick_.cursor];
        url   = im.image_url;
        label = im.comment.empty()
              ? (im.type.empty() ? std::string("chosen") : foldForDisplay(im.type))
              : foldForDisplay(im.comment);
    } else {
        const art::Candidate& c = art_pick_.texts[(std::size_t)art_pick_.cursor];
        url = c.image_url;
        // The title is what distinguishes these rows, so it is what the confirm
        // modal should call the choice - "Relish (Expanded Edition)" says which
        // one was taken in a way "chosen" never could.
        label = c.title.empty() ? std::string("chosen") : foldForDisplay(c.title);
    }
    std::vector<std::uint8_t> full = CoverArt::bytesByUrl(url);
    if (full.empty()) {
        showTrackToast("That image could not be downloaded", "keeping the current art", "");
        close();
        return;
    }
    // ONE set of bytes. folder.jpg and every embedded tag come from this, so a
    // choice cannot leave them disagreeing.
    rip_art_bytes_ = std::move(full);
    rip_art_label_ = label;
    rip_art_key_.clear();          // force the confirm modal to re-render it
    rip_art_render_ = cover::Rendered{};
    showTrackToast("Cover art: " + rip_art_label_, "", "");
    close();
}

void UIManager::drawMBPick() {
    const int BOX_W = std::min(screen_cols_ - 4, 76);
    const int BOX_H = std::min(screen_rows_ - 4, 22);
    int y0 = (screen_rows_ - BOX_H) / 2;
    int x0 = (screen_cols_ - BOX_W) / 2;
    if (y0 < 0) y0 = 0;
    if (x0 < 0) x0 = 0;

    // Snapshot under the lock: the candidate vector is written by the lookup
    // worker (same discipline drawMBSearch uses).
    int stage, cursor, n_phys;
    std::string note, applied_title, applied_id;
    std::vector<MBRelease> cands;
    MBRelease chosen;
    {
        std::lock_guard<std::mutex> lk(mb_mutex_);
        stage  = mb_pick_.stage;   cursor = mb_pick_.cursor;
        n_phys = mb_pick_.n_physical;
        note   = mb_pick_.note;
        if (stage == 0) cands = mb_pick_.cands; else chosen = mb_pick_.chosen;
        applied_title = mb_release_.title;
        applied_id    = mb_release_.mb_id;
    }
    // Is the release currently in force one of the rows below? After a ^F pick
    // it is not - those candidates came from the disc ID and remain valid
    // answers for the disc, but the user chose something outside the list. That
    // has to be SAID: four rows, none of them the one in effect, and no
    // indication which, is the quiet wrongness this campaign has been removing.
    bool applied_listed = applied_title.empty();
    for (const auto& c : cands)
        if (!applied_id.empty() && c.mb_id == applied_id) { applied_listed = true; break; }

    if (!mb_pick_win_ || getmaxx(mb_pick_win_) != BOX_W
                      || getmaxy(mb_pick_win_) != BOX_H) {
        if (mb_pick_win_) { delwin(mb_pick_win_); mb_pick_win_ = nullptr; }
        mb_pick_win_ = newwin(BOX_H, BOX_W, y0, x0);
    } else {
        mvwin(mb_pick_win_, y0, x0);
    }
    WINDOW* w = mb_pick_win_;
    if (!w) return;
    wbkgd(w, config_.awesome_mode ? COLOR_PAIR(CP_DIM) : COLOR_PAIR(0));
    werase(w);

    const char* title = (stage == 0) ? " WHICH RELEASE IS THIS DISC? "
                                     : " WHICH DISC OF THE SET? ";
    panelFrame(w, title, true);
    if (!config_.awesome_mode)
        mvwaddstr(w, 0, (BOX_W - (int)strlen(title)) / 2, title);

    // LIST_START is computed, not fixed: the ambiguity note wraps to as many
    // rows as it needs and the list begins under it. A constant here is what let
    // the note be drawn into a single row it did not fit in.
    int       LIST_START = 4;
    const int ROW_W      = BOX_W - 4;

    if (stage == 0) {
        mvwprintw(w, 2, 3, "This disc (%d tracks) matches %d releases.",
                  n_phys, (int)cands.size());
        // One sub-line, by precedence: what is in force but absent from the list
        // beats a truncation notice, which beats the standing hint. Wrapped like
        // the ambiguity note, so a long title cannot run off the edge either.
        std::string sub; bool warn = true;
        if (!applied_listed)
            sub = "current: " + foldForDisplay(applied_title) + " (not in this list)";
        else if (!note.empty()) sub = note;
        else { sub  = "The right-hand column is the disc each one would give.";
               warn = false; }
        if (warn) wattron(w, COLOR_PAIR(CP_STATUS_ERR) | A_BOLD);
        int sy = 3;
        for (const auto& ln : wrapToWidth(sub, ROW_W)) {
            if (sy >= BOX_H - 4) break;
            mvwaddnstr(w, sy++, 3, ln.c_str(), ROW_W);
        }
        if (warn) wattroff(w, COLOR_PAIR(CP_STATUS_ERR) | A_BOLD);
        LIST_START = sy + 1;
        const int LIST_ROWS = BOX_H - LIST_START - 3;
        int top = std::max(0, cursor - LIST_ROWS + 1);
        for (int i = 0; i < LIST_ROWS; ++i) {
            const int idx = top + i;
            if (idx >= (int)cands.size()) break;
            const MBRelease& r = cands[(std::size_t)idx];
            // FOLD HERE, at the draw, and nowhere earlier: mb_release_ and the
            // candidates stay raw for the scrobblers and the tag writers.
            CandidateRow row;
            row.artist   = foldForDisplay(r.artist);
            row.title    = foldForDisplay(r.title);
            row.disambig = foldForDisplay(r.disambiguation);
            row.year     = r.date.size() >= 4 ? r.date.substr(0, 4) : "";
            row.right    = discColumn(pickDisc(r, n_phys));
            const std::string line = formatCandidateRow(idx, row, ROW_W);
            const bool hi = (idx == cursor);
            if (hi) wattron(w, COLOR_PAIR(CP_SELECTED) | A_BOLD);
            mvwaddnstr(w, LIST_START + i, 2, line.c_str(), ROW_W);
            if (hi) wattroff(w, COLOR_PAIR(CP_SELECTED) | A_BOLD);
        }
    } else {
        int total = 1;
        for (const auto& t : chosen.tracks) if (t.disc > total) total = t.disc;
        mvwaddnstr(w, 2, 3, foldForDisplay(chosen.title).c_str(), ROW_W);
        // The same string the command line shows, WRAPPED to this box rather
        // than truncated by it. Two rows on a 76-column modal, one on a wide
        // terminal - the text is identical either way.
        const std::vector<std::string> note_lines =
            wrapToWidth(discAmbiguityNote(pickDisc(chosen, n_phys), n_phys), ROW_W);
        wattron(w, COLOR_PAIR(CP_STATUS_ERR) | A_BOLD);
        int ny = 3;
        for (const auto& ln : note_lines) {
            if (ny >= BOX_H - 4) break;          // never write over the footer
            mvwaddnstr(w, ny++, 3, ln.c_str(), ROW_W);
        }
        wattroff(w, COLOR_PAIR(CP_STATUS_ERR) | A_BOLD);
        LIST_START = ny + 1;
        int top = std::max(0, cursor - (BOX_H - LIST_START - 3) + 1);
        const int LIST_ROWS = BOX_H - LIST_START - 3;
        for (int i = 0; i < LIST_ROWS; ++i) {
            const int d = top + i + 1;          // 1-based medium
            if (d > total) break;
            int count = 0;
            const MBTrack* firstt = nullptr;
            for (const auto& t : chosen.tracks)
                if (t.disc == d) { ++count; if (!firstt || t.number < firstt->number) firstt = &t; }
            // The FIRST TRACK TITLE is the row's whole point. Mellon Collie's two
            // media both hold 14 tracks, so the count cannot separate them and
            // "Mellon Collie and the Infinite Sadness" vs "Where Boys Fear to
            // Tread" can.
            char head[24];
            std::snprintf(head, sizeof(head), "%2d.  %2d trk  ", d, count);
            std::string line = head;
            line += firstt ? foldForDisplay(firstt->title) : std::string("(no titles)");
            if (count == n_phys) line += "   <- fits";
            const bool hi = (top + i == cursor);
            if (hi) wattron(w, COLOR_PAIR(CP_SELECTED) | A_BOLD);
            mvwaddnstr(w, LIST_START + i, 2, line.c_str(), ROW_W);
            if (hi) wattroff(w, COLOR_PAIR(CP_SELECTED) | A_BOLD);
        }
    }

    mvwhline(w, BOX_H - 2, 1, ACS_HLINE, BOX_W - 2);
    mvwaddstr(w, BOX_H - 1, 2,
              "Up/Down:choose   Enter:use it   Esc:cancel (nothing applied)");
    show(w);
}

// Input for both stages. Escape CANCELS rather than falling back to candidate 1:
// defaulting on dismissal would be the same silent arbitrary pick this whole
// feature exists to remove, just behind one more keystroke. The cursor starts on
// candidate 1, so Enter still reproduces the old behaviour in one press.
void UIManager::handleMBPickInput(int ch) {
    int stage, cursor, rows = 0, n_phys;
    MBRelease chosen;
    {
        std::lock_guard<std::mutex> lk(mb_mutex_);
        stage = mb_pick_.stage; cursor = mb_pick_.cursor; n_phys = mb_pick_.n_physical;
        if (stage == 0) rows = (int)mb_pick_.cands.size();
        else {
            chosen = mb_pick_.chosen;
            for (const auto& t : chosen.tracks) if (t.disc > rows) rows = t.disc;
        }
    }

    if (ch == 27) {   // Escape
        const bool was_release_stage = (stage == 0);
        {
            std::lock_guard<std::mutex> lk(mb_mutex_);
            mb_status_       = was_release_stage
                             ? "Release not chosen - no metadata applied"
                             : "Disc not chosen - disc 1 assumed, titles may be wrong";
            mb_status_ticks_ = 0;
        }
        if (mb_pick_win_) { delwin(mb_pick_win_); mb_pick_win_ = nullptr; }
        ui_overlay_ = mb_pick_return_;
        redraw_needed_.store(true);
        return;
    }
    // Global control keys pass through, exactly as the search modal does.
    if (ch < 32 && ch != '\n' && ch != '\r') {
        if (mb_pick_win_) { delwin(mb_pick_win_); mb_pick_win_ = nullptr; }
        ui_overlay_ = mb_pick_return_;
        redraw_needed_.store(true);
        handleInput(ch);
        return;
    }
    if (ch == KEY_UP)   {
        std::lock_guard<std::mutex> lk(mb_mutex_);
        if (mb_pick_.cursor > 0) { --mb_pick_.cursor; redraw_needed_.store(true); }
        return;
    }
    if (ch == KEY_DOWN) {
        std::lock_guard<std::mutex> lk(mb_mutex_);
        if (mb_pick_.cursor < rows - 1) { ++mb_pick_.cursor; redraw_needed_.store(true); }
        return;
    }
    if (ch != '\n' && ch != '\r' && ch != KEY_ENTER) return;

    if (stage == 0) {
        MBRelease pickd;
        {
            std::lock_guard<std::mutex> lk(mb_mutex_);
            if (cursor < 0 || cursor >= (int)mb_pick_.cands.size()) return;
            pickd = mb_pick_.cands[(std::size_t)cursor];
        }
        applyChosenRelease(pickd);
        // Straight into the medium stage when this release still cannot name a
        // disc - no close-then-reopen, which would flash the overlay. The run
        // loop's opener is guarded on ui_overlay_ == None, so it will not fire
        // a second one behind this.
        if (pickDisc(pickd, n_phys).ambiguous()) {
            openMediumStage(pickd, n_phys);
        } else {
            if (mb_pick_win_) { delwin(mb_pick_win_); mb_pick_win_ = nullptr; }
            ui_overlay_ = mb_pick_return_;
        }
        redraw_needed_.store(true);
        return;
    }

    // Stage 1: the medium. This is the producer of disc_source "user".
    const int disc = cursor + 1;
    {
        std::lock_guard<std::mutex> lk(mb_mutex_);
        mb_disc_override_ = disc;
        mb_status_        = "Disc " + std::to_string(disc) + " of "
                          + std::to_string(rows) + " chosen";
        mb_status_ticks_  = 0;
    }
    // Re-title the playlist against the medium the user just named. ambiguous()
    // is false once `user` is set, so this pass cannot reopen this stage.
    mb_titles_pending_.store(true);
    if (mb_pick_win_) { delwin(mb_pick_win_); mb_pick_win_ = nullptr; }
    ui_overlay_ = mb_pick_return_;
    redraw_needed_.store(true);
}

void UIManager::drawMBSearch() {
    const int BOX_W = std::min(screen_cols_ - 4, 72);
    const int BOX_H = std::min(screen_rows_ - 4, 24);
    int y0 = (screen_rows_ - BOX_H) / 2;
    int x0 = (screen_cols_ - BOX_W) / 2;
    if (y0 < 0) y0 = 0;
    if (x0 < 0) x0 = 0;

    // Snapshot fields written by worker callbacks under mb_mutex_
    // so draw never races with the search/fetch thread.
    bool        snap_searching;
    std::string snap_status;
    std::vector<MBSearchResult> snap_results;
    int         snap_field, snap_list_cursor;
    {
        std::lock_guard<std::mutex> lk(mb_mutex_);
        snap_searching   = mb_search_.searching;
        snap_status      = mb_search_.status_msg;
        snap_results     = mb_search_.results;
        snap_field       = mb_search_.field;
        snap_list_cursor = mb_search_.list_cursor;
    }
    // Input-only fields (artist_buf, album_buf, cursors) are only ever
    // written on the UI thread, so no lock needed for those.

    // Reuse or create the modal window - avoids newwin/delwin churn every 80ms
    // which can corrupt ncurses window list on Windows after many iterations.
    if (!mb_search_win_ || getmaxx(mb_search_win_) != BOX_W
                        || getmaxy(mb_search_win_) != BOX_H) {
        if (mb_search_win_) { delwin(mb_search_win_); mb_search_win_ = nullptr; }
        mb_search_win_ = newwin(BOX_H, BOX_W, y0, x0);
    } else {
        mvwin(mb_search_win_, y0, x0);
    }
    WINDOW* w = mb_search_win_;
    if (!w) return;
    // Themed base bg (Awesome) like the panes so frame colours + rounded corners
    // render on this reused window; set each draw so a theme toggle updates it.
    // Classic: plain default (see drawRipConfirm for the wingui rationale).
    wbkgd(w, config_.awesome_mode ? COLOR_PAIR(CP_DIM) : COLOR_PAIR(0));
    werase(w);

    // Frame + title. Route the title through panelFrame so Awesome themes it
    // (rounded cyan frame + inset label); panelFrame draws no title in Classic,
    // so keep the manual centered one there.
    const char* title = " MUSICBRAINZ SEARCH ";
    panelFrame(w, title, true);
    if (!config_.awesome_mode)
        mvwaddstr(w, 0, (BOX_W - (int)strlen(title)) / 2, title);

    auto field = [&](int row, const char* label, const std::string& text, int cur, bool active) {
        const int fw = BOX_W - 18;
        if (fw <= 0) return;
        const textin::View v = textin::view(text, cur, fw);
        const std::wstring wl = utf8_to_wide("[" + v.text + "]");
        mvwaddstr(w, row, 3, label);
        mvwaddnwstr(w, row, 12, wl.c_str(), (int)wl.size());
        if (!active) return;
        const std::wstring wc = utf8_to_wide(v.under);
        wattron(w, A_REVERSE);
        mvwaddnwstr(w, row, 13 + v.col, wc.c_str(), (int)wc.size());
        wattroff(w, A_REVERSE);
    };
    field(2, "Artist :", mb_search_.artist_buf, mb_search_.artist_cursor, snap_field == 0);
    field(4, "Album  :", mb_search_.album_buf,  mb_search_.album_cursor,  snap_field == 1);

    // Divider
    mvwhline(w, 6, 1, ACS_HLINE, BOX_W - 2);

    // Status line
    if (snap_searching) {
        mvwaddstr(w, 7, 3, "Searching...");
    } else if (!snap_status.empty()) {
        mvwaddnstr(w, 7, 3, snap_status.c_str(), BOX_W - 6);
    } else {
        mvwaddstr(w, 7, 3, "Tab or Enter to search");
    }

    // Results list
    if (!snap_results.empty()) {
        mvwaddstr(w, 8, 3, "Up/Down to select, Enter to load:");

        const int LIST_START = 9;
        const int LIST_ROWS  = BOX_H - LIST_START - 3;
        bool in_list = (snap_field == 2);
        int top = std::max(0, snap_list_cursor - LIST_ROWS + 1);

        for (int i = 0; i < LIST_ROWS; ++i) {
            int idx = top + i;
            if (idx >= (int)snap_results.size()) break;
            const auto& r = snap_results[(size_t)idx];
            bool hi = in_list && (idx == snap_list_cursor);

            // THE SHARED FORMATTER. Both candidate lists go through
            // formatCandidateRow so they cannot drift; the fold stays here, at
            // the draw, which is also what makes the byte-based truncation
            // inside it safe. The disambiguation is new and load-bearing: two
            // MusicBrainz releases can agree on artist, title, date and country
            // and differ only in it.
            CandidateRow row;
            row.artist       = foldForDisplay(r.artist);
            row.title        = foldForDisplay(r.title);
            row.disambig     = foldForDisplay(r.disambiguation);
            row.year         = r.date.size() >= 4 ? r.date.substr(0, 4) : r.date;
            row.country      = r.country.substr(0, 2);
            row.right        = r.track_count > 0
                             ? std::to_string(r.track_count) + "t" : std::string();
            row.from_discogs = r.from_discogs;
            const std::string line_s = formatCandidateRow(idx, row, BOX_W - 4);
            const char* line = line_s.c_str();

            if (hi) {
                // Selected result row - use the themeable 'selected' pair so the
                // modal matches the playlist/dir selection instead of raw reverse.
                wattron(w, COLOR_PAIR(CP_SELECTED) | A_BOLD);
                mvwprintw(w, LIST_START + i, 2, "%-*s", BOX_W - 4, line);
                wattroff(w, COLOR_PAIR(CP_SELECTED) | A_BOLD);
            } else {
                mvwaddnstr(w, LIST_START + i, 2, line, BOX_W - 4);
            }
        }
    }

    // Footer
    mvwhline(w, BOX_H - 2, 1, ACS_HLINE, BOX_W - 2);
    mvwaddstr(w, BOX_H - 1, 2, "Tab:field  Enter:search/select  Up/Down:list  Esc:close");

    show(w);
    // Don't delwin - window is cached in mb_search_win_ and reused each frame
}

// ─── handleMBSearchInput ──────────────────────────────────────────────────────

void UIManager::handleMBSearchInput(int ch) {
    auto& s = mb_search_;

    if (ch == 27) {  // Escape - close modal
        if (s.searching) mb_lookup_.cancel();
        mb_search_ = {};
        if (mb_search_win_) { delwin(mb_search_win_); mb_search_win_ = nullptr; }
        ui_overlay_ = UIOverlay::None;
        redraw_needed_.store(true);
        return;
    }
    // Pass global control keys (Ctrl+R, Ctrl+Y, Ctrl+Q, Ctrl+L etc.) through
    // to the normal handler - don't trap them in the search modal.
    if (ch < 32 && ch != '\t' && ch != '\n' && ch != '\r' && ch != '\b'
        && ch != KEY_BACKSPACE) {
        mb_search_ = {};
        if (mb_search_win_) { delwin(mb_search_win_); mb_search_win_ = nullptr; }
        ui_overlay_ = UIOverlay::None;
        redraw_needed_.store(true);
        handleInput(ch);  // re-dispatch to normal handler
        return;
    }

    // ── Navigation when results are showing ───────────────────────────────────
    if (s.field == 2 && !s.results.empty()) {
        if (ch == KEY_UP) {
            if (s.list_cursor > 0) { --s.list_cursor; redraw_needed_.store(true); }
            return;
        }
        if (ch == KEY_DOWN) {
            if (s.list_cursor < (int)s.results.size() - 1)
                { ++s.list_cursor; redraw_needed_.store(true); }
            return;
        }
        if (ch == '\n' || ch == KEY_ENTER || ch == '\r') {
            // Snapshot the selected result under mb_mutex_ - the search callback
            // writes mb_search_.results under this same mutex, so we must hold
            // it while reading to avoid a data race on the vector/strings.
            bool        p_discogs = false;
            std::string p_mbid, p_title, p_artist, p_date;
            {
                std::lock_guard<std::mutex> lk(mb_mutex_);
                if (s.list_cursor < 0 || s.list_cursor >= (int)s.results.size()) return;
                p_discogs = s.results[(size_t)s.list_cursor].from_discogs;
                p_mbid    = s.results[(size_t)s.list_cursor].mbid;
                p_title   = s.results[(size_t)s.list_cursor].title;
                p_artist  = s.results[(size_t)s.list_cursor].artist;
                p_date    = s.results[(size_t)s.list_cursor].date;
            }

            // Cancel any running worker - all result data safely copied above.
            mb_lookup_.cancel();

            if (p_discogs) {
                // Discogs result: the search endpoint carries no tracklist, so
                // fetch the release detail (/releases/{id}) - mirrors the MB
                // second-fetch - and populate tracks the same way an MB pick does.
                std::string discogs_id = p_mbid;
                const std::string pfx = "discogs:";
                if (discogs_id.rfind(pfx, 0) == 0)
                    discogs_id = discogs_id.substr(pfx.size());

                s.searching  = true;
                s.status_msg = "Fetching Discogs release data...";
                redraw_needed_.store(true);

                bool started = mb_lookup_.lookupDiscogsRelease(discogs_id,
                    [this, disc = deck_.disc().id](bool ok, const MBRelease& rel, const std::string& err) {
                        std::lock_guard<std::mutex> lk(mb_mutex_);
                        if (lateAnswer(disc)) return;
                        mb_search_.searching = false;
                        if (!ok) {
                            mb_status_       = "Discogs fetch failed: " + err;
                            mb_status_ticks_ = 0;
                            mb_search_.status_msg = mb_status_;
                            redraw_needed_.store(true);
                            return;
                        }
                        mb_error_.clear();
                        adoptReleaseLocked(rel);
                        mb_titles_pending_.store(true);   // apply titles on UI thread
                        // Same composer the indicator uses. No disc here: this
                        // runs on a worker thread and the CD track count is not
                        // this thread's to read.
                        mb_status_       = "Discogs: Metadata loaded - " + releaseLabel(rel);
                        mb_status_ticks_ = 0;
                        mb_search_close_pending_.store(true);
                        redraw_needed_.store(true);
                    });

                if (!started) {
                    s.searching  = false;
                    s.status_msg = "Error: lookup busy, press Enter again.";
                    redraw_needed_.store(true);
                }
                return;
            }

            // MusicBrainz result - fetch full release by MBID.
            s.searching  = true;
            s.status_msg = "Fetching full release data...";
            redraw_needed_.store(true);

            bool started = mb_lookup_.lookupByMbid(p_mbid,
                [this, disc = deck_.disc().id](bool ok, const MBRelease& rel, const std::string& err) {
                    std::lock_guard<std::mutex> lk(mb_mutex_);
                    if (lateAnswer(disc)) return;
                    mb_search_.searching = false;
                    if (!ok) {
                        mb_status_       = "MB fetch failed: " + err;
                        mb_status_ticks_ = 0;
                        mb_search_.status_msg = mb_status_;
                        redraw_needed_.store(true);
                        return;
                    }
                    mb_error_.clear();
                    adoptReleaseLocked(rel);
                    mb_titles_pending_.store(true);   // apply titles on UI thread
                    mb_status_       = "MB: Metadata loaded - " + releaseLabel(rel);
                    mb_status_ticks_ = 0;
                    mb_search_close_pending_.store(true);
                    redraw_needed_.store(true);
                });

            if (!started) {
                s.searching  = false;
                s.status_msg = "Error: lookup busy, press Enter again.";
                redraw_needed_.store(true);
            }
            return;
        }
        // Tab or any other key in result mode - go back to input fields
        if (ch == '\t') { s.field = 0; redraw_needed_.store(true); return; }
    }

    // ── Tab: cycle fields (artist → album → trigger search → results) ─────────
    if (ch == '\t') {
        if (s.field == 0) { s.field = 1; redraw_needed_.store(true); return; }
        if (s.field == 1) {
            // Tab from album field triggers the search
            if (!s.artist_buf.empty() || !s.album_buf.empty()) {
                s.searching  = true;
                s.status_msg = "Searching...";
                s.results.clear();
                s.list_cursor = 0;
                redraw_needed_.store(true);

                std::string art = s.artist_buf, alb = s.album_buf;
                mb_lookup_.search(art, alb,
                    [this](bool ok, std::vector<MBSearchResult> results,
                           const std::string& info) {
                        std::lock_guard<std::mutex> lk(mb_mutex_);
                        mb_search_.searching = false;
                        if (!ok) {
                            mb_search_.status_msg = info + ".";
                            mb_status_      = mb_search_.status_msg;
                            mb_status_ticks_ = 0;
                        } else {
                            mb_search_.results    = std::move(results);
                            mb_search_.list_cursor = 0;
                            mb_search_.field      = 2;  // move focus to list
                            bool discogs = !mb_search_.results.empty()
                                         && mb_search_.results[0].from_discogs;
                            mb_search_.status_msg = discogs
                                ? (info == "Discogs" ? "MusicBrainz: no match." : info + ".") + " Showing Discogs results:"
                                : "MusicBrainz results (" + info + "):";
                        }
                        redraw_needed_.store(true);
                    });
            }
            return;
        }
    }

    // ── Enter in input fields also triggers search ────────────────────────────
    if ((ch == '\n' || ch == '\r' || ch == KEY_ENTER) && s.field < 2) {
        if (!s.artist_buf.empty() || !s.album_buf.empty()) {
            s.searching  = true;
            s.status_msg = "Searching...";
            s.results.clear();
            s.list_cursor = 0;
            redraw_needed_.store(true);

            std::string art = s.artist_buf, alb = s.album_buf;
            mb_lookup_.search(art, alb,
                [this](bool ok, std::vector<MBSearchResult> results,
                       const std::string& info) {
                    std::lock_guard<std::mutex> lk(mb_mutex_);
                    mb_search_.searching = false;
                    if (!ok) {
                        mb_search_.status_msg = info + ".";
                        mb_status_       = mb_search_.status_msg;
                        mb_status_ticks_ = 0;
                    } else {
                        mb_search_.results     = std::move(results);
                        mb_search_.list_cursor = 0;
                        mb_search_.field       = 2;
                        bool discogs = !mb_search_.results.empty()
                                      && mb_search_.results[0].from_discogs;
                        mb_search_.status_msg = discogs
                            ? (info == "Discogs" ? "MusicBrainz: no match." : info + ".") + " Showing Discogs results:"
                            : "MusicBrainz results (" + info + "):";
                    }
                    redraw_needed_.store(true);
                });
        }
        return;
    }

    // ── Text editing in active input field ────────────────────────────────────
    std::string& buf = (s.field == 0) ? s.artist_buf : s.album_buf;
    int&         cur = (s.field == 0) ? s.artist_cursor : s.album_cursor;

    switch (ch) {
        case KEY_LEFT:  textin::left (buf, cur); break;
        case KEY_RIGHT: textin::right(buf, cur); break;
        case KEY_HOME:  cur = 0; break;
        case KEY_END:   cur = (int)buf.size(); break;
        case KEY_BACKSPACE: case 127: case '\b': textin::backspace(buf, cur); break;
        case KEY_DC:    // Delete key
            textin::del(buf, cur);
            break;
        default:
            textin::insert(buf, cur, text_keys_.feed(ch), 128);
            break;
    }
    redraw_needed_.store(true);
}
