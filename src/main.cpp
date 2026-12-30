// RE-MOCT – entry point

#ifdef __linux__
#  include <cstdarg>
#  include <dlfcn.h>
#endif
#include <iostream>
#include <stdexcept>
#include <mutex>
#include <set>
#include <csignal>
#ifdef _WIN32
#include <io.h>        // _write - async-signal-safe stderr from handle_sigsegv
#else
#include <unistd.h>    // write
#endif
#include <clocale>
#include <filesystem>

#ifdef _WIN32
#  include <windows.h>
#  include <shlobj.h>      // IShellLinkW, CLSID_ShellLink, IPersistFile
#  include <shobjidl.h>    // SetCurrentProcessExplicitAppUserModelID
#  include <propsys.h>     // IPropertyStore
#  include <objbase.h>     // CoInitializeEx, PropVariant*
#endif

#include "Leave.h"
#include "UIManager.h"
#include "AudioManager.h"
#include "PlaylistManager.h"
#include "Playlists.h"
#include "PlaylistStart.h"
#include "Config.h"
#include "StringUtils.h"
#include "Version.h"
#include "CueResolve.h"   // cue sheets: settings and the .cue operand
#ifdef __linux__
#include "Log.h"
#include "TlsChain.h"
#endif
#ifdef _WIN32
#include "CDSource.h"
#include "CdDeck.h"
#include "MBLookup.h"
#endif

namespace fs = std::filesystem;

// ─── Informational command-line flags ────────────────────────────────────────
// Version tag from Version.h, with platform and architecture - the same text the
// status line and About panel show.
static const char* const kVersionTag = REMOCT_VERSION_TAG;

static const char* const kUsage =
    "RE-MOCT - Music On Console Terminal\n"
    "\n"
    "Usage: remoct [FILE|DIRECTORY]...\n"
    "\n"
    "Audio files are added to the playlist; a directory is searched recursively\n"
    "and its audio files added in sorted order; a .cue file adds the tracks of\n"
    "its album. With no arguments, the previous session's playlist and browser\n"
    "location are restored.\n"
    "\n"
    "Options:\n"
    "  -h, --help     show this message and exit\n"
    "  -V, --version  show the version and exit\n"
    "\n"
    "Press ? inside RE-MOCT for the key bindings.\n";

#ifdef _WIN32
// THE AppUserModelID string - used for BOTH the shortcut stamp and the process call.
// If the two ever differ, Windows duplicates the taskbar icon, so it is defined exactly
// ONCE. NOTE: the .lnk BASENAME ("RE-MOCT") is also load-bearing - the media card shows
// the display name of the shortcut whose AUMID matches, so a future rename of the file
// would silently change the card name. Keep the constant and the basename in sync.
static const wchar_t* const kRemoctAumid = L"RE-MOCT";

// PKEY_AppUserModel_ID = {9F4C2855-9F79-4B39-A8D0-E1D42DE1D5F3}, PID 5. Defined here so
// we don't depend on propkey.h's INITGUID plumbing under MinGW.
static const PROPERTYKEY kPkeyAumid = {
    { 0x9F4C2855, 0x9F79, 0x4B39, { 0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3 } }, 5 };

// Best-effort: ensure a Start-menu shortcut to THIS exe exists and carries the AUMID, so
// the Windows media card resolves "RE-MOCT" instead of "Unknown app". Check-and-heal
// every launch: create if missing, repoint if the exe moved, else no-op. Cosmetic only -
// every step is HRESULT-guarded and NOTHING here can block or crash startup; on any
// failure (read-only APPDATA, locked .lnk, COM failure) the card simply stays "Unknown
// app", which is the pre-slice behaviour. UI launch never depends on this.
static void ensureStartMenuShortcut() noexcept {
    wchar_t exe[MAX_PATH];
    if (GetModuleFileNameW(nullptr, exe, MAX_PATH) == 0) return;

    wchar_t appdata[MAX_PATH];
    DWORD an = GetEnvironmentVariableW(L"APPDATA", appdata, MAX_PATH);
    if (an == 0 || an >= MAX_PATH) return;

    wchar_t lnk[MAX_PATH];
    if (_snwprintf(lnk, MAX_PATH,
                   L"%ls\\Microsoft\\Windows\\Start Menu\\Programs\\RE-MOCT.lnk", appdata) < 0)
        return;

    HRESULT hrco = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(hrco) && hrco != RPC_E_CHANGED_MODE) return;   // COM unavailable -> bail
    const bool weInit = SUCCEEDED(hrco);                      // only uninit what we init'd

    IShellLinkW* link = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_IShellLinkW, (void**)&link))) {
        bool need_write = true;

        // Existing .lnk: load it and decide whether it is already correct (no-op case).
        IPersistFile* pf = nullptr;
        if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, (void**)&pf))) {
            if (SUCCEEDED(pf->Load(lnk, STGM_READ))) {
                wchar_t cur[MAX_PATH] = L"";
                link->GetPath(cur, MAX_PATH, nullptr, SLGP_RAWPATH);
                bool target_ok = (_wcsicmp(cur, exe) == 0);
                bool aumid_ok  = false;
                IPropertyStore* ps = nullptr;
                if (SUCCEEDED(link->QueryInterface(IID_IPropertyStore, (void**)&ps))) {
                    PROPVARIANT r; PropVariantInit(&r);
                    if (SUCCEEDED(ps->GetValue(kPkeyAumid, &r)) && r.vt == VT_LPWSTR)
                        aumid_ok = (wcscmp(r.pwszVal, kRemoctAumid) == 0);
                    PropVariantClear(&r);
                    ps->Release();
                }
                if (target_ok && aumid_ok) need_write = false;
            }
            pf->Release();
        }

        if (need_write) {   // create, or repoint/re-stamp a stale one
            link->SetPath(exe);
            wchar_t dir[MAX_PATH]; wcscpy(dir, exe);
            if (wchar_t* slash = wcsrchr(dir, L'\\')) { *slash = 0; link->SetWorkingDirectory(dir); }
            link->SetDescription(L"RE-MOCT - Music On Console Terminal");

            IPropertyStore* ps = nullptr;
            if (SUCCEEDED(link->QueryInterface(IID_IPropertyStore, (void**)&ps))) {
                PROPVARIANT pv{}; pv.vt = VT_LPWSTR;
                size_t n = wcslen(kRemoctAumid) + 1;
                pv.pwszVal = (LPWSTR)CoTaskMemAlloc(n * sizeof(wchar_t));
                if (pv.pwszVal) {
                    wcscpy(pv.pwszVal, kRemoctAumid);
                    if (SUCCEEDED(ps->SetValue(kPkeyAumid, pv))) ps->Commit();
                }
                PropVariantClear(&pv);   // frees pwszVal via CoTaskMemFree (matches CoTaskMemAlloc)
                ps->Release();
            }
            IPersistFile* pfw = nullptr;
            if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, (void**)&pfw))) {
                pfw->Save(lnk, TRUE);
                pfw->Release();
            }
        }
        link->Release();
    }

    if (weInit) CoUninitialize();
}

static void win32_console_init() {
    // Media-card identity: heal the Start-menu shortcut, then set the SAME AUMID on the
    // process (before initscr / any window / SMTC). Both best-effort; neither gates UI.
    ensureStartMenuShortcut();
    SetCurrentProcessExplicitAppUserModelID(kRemoctAumid);
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD  m = 0;
    if (GetConsoleMode(h, &m))
        SetConsoleMode(h, m | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    // Silence TagLib warnings (TDAT frame deprecation etc) by redirecting stderr
    freopen("NUL", "w", stderr);
}
#else
static void win32_console_init() {}
#endif

#ifdef __linux__
// The sound library writes its complaints to the terminal, straight across the player's
// screen. They go to the log. Looked up at run time: the program does not link ALSA.
static void alsaSays(const char* file, int line, const char* function, int err, const char* fmt, ...) {
    char text[400];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    // Without a device it says the same hundred things at every try: each of them once.
    static auto& m    = *new std::mutex;             // never destroyed: a thread may still say something at the end
    static auto& said = *new std::set<std::string>;
    {
        std::lock_guard<std::mutex> lock(m);
        if (said.size() >= 200 || !said.insert(text).second) return;
    }
    Log::writef("alsa", "%s (%s:%d %s, %d)", text, file ? file : "", line, function ? function : "", err);
}
static void quietAlsa() {
    using Handler = void (*)(const char*, int, const char*, int, const char*, ...);
    void* lib = dlopen("libasound.so.2", RTLD_NOW);           // stays loaded: the player needs it
    if (!lib) return;
    if (const auto set = reinterpret_cast<int (*)(Handler)>(dlsym(lib, "snd_lib_error_set_handler"))) set(&alsaSays);
}
#endif

static UIManager*    g_ui    = nullptr;
static AudioManager* g_audio = nullptr;

// SIGSEGV is NOT recoverable, and this handler used to pretend it was: it set a
// flag and RETURNED, which resumes at the faulting instruction, faults again, and
// loops forever - the process wedges instead of dying, and no crash record is ever
// produced. It was written for one theory (miniaudio hitting a corrupt MP3 frame)
// and it cost real diagnosis time on a fault it had nothing to do with.
//
// A real memory fault must be REPORTED and then be fatal. Everything below is
// async-signal-safe: a fixed string to stderr with write(), then re-raise through
// the default handler so the OS records the crash the way it records any other.
// signalTrackEnd() is deliberately NOT called - it takes locks and touches the
// audio graph, neither of which is safe from a signal handler on a corrupt stack.
static void handle_sigsegv(int sig) {
    static const char msg[] =
        "\nRE-MOCT: fatal memory fault (SIGSEGV).\n"
        "Run under gdb to capture a backtrace:\n"
        "  gdb -batch -ex run -ex \"bt 60\" --args remoct\n";
#ifdef _WIN32
    _write(2, msg, (unsigned)(sizeof msg - 1));
#else
    ssize_t n = write(2, msg, sizeof msg - 1); (void)n;
#endif
    // Back to the default disposition, then let the same fault kill us properly:
    // exit code, WER record and core file all become what the platform expects.
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}

int main(int argc, char* argv[]) {
    // Informational flags are answered FIRST, before any initialisation: they must
    // print to a plain stdout and exit, never opening an audio device, stamping the
    // Windows Start-menu shortcut, or putting the terminal into curses mode. A
    // packaged install runs `remoct --version` as its post-install check, and
    // anything short of an immediate quiet exit drops that user into the player.
    // Arguments that match nothing here stay file/directory operands, as before.
    for (int i = 1; i < argc; ++i) {
        const std::string arg(argv[i]);
        if (arg == "--version" || arg == "-V") {
            std::cout << "RE-MOCT " << kVersionTag << "\n";
            return 0;
        }
        if (arg == "--help" || arg == "-h") {
            std::cout << kUsage;
            return 0;
        }
    }

    win32_console_init();
#ifdef __linux__
    quietAlsa();
    tlschain::logTo() = +[](const std::string& s) { Log::write("tls", s); };
#endif

    try {
        AudioManager    audio;
        PlaylistManager playlist;          // the playing list: always this object (Playlists.h)
        Playlists       lists(playlist);
        CdDeck          deck(audio, playlist, MBLookup::computeDiscId);
        DigiConfig      config;

        // Repeat-mode ownership (XF): the playlist is the authority; this
        // callback is the ONE sync point for the derived audio-side flag.
        // Wired BEFORE the config restore below so the persisted mode syncs
        // at startup too - the desync this kills was exactly the restore
        // path forgetting the push (mode=One on the playlist, repeat_one_
        // false, every C2 guard inert until the first r press). Entering
        // repeat-one also discards any armed next track, whatever route the
        // mode change arrived by.
        playlist.setRepeatChanged([&](RepeatMode m) {
            audio.setRepeatOne(m == RepeatMode::One);
            if (m == RepeatMode::One) audio.clearNext();
        });

        // ── Load saved config ─────────────────────────────────────────────
        config.load();
        audio.setVolume(config.volume);
        // Crossfade length (0 = off, the default). Applied before any playback
        // exists, so the plain member write cannot race the audio callback; a
        // future live-set path must make this atomic first.
        audio.crossfade_secs = config.crossfade_secs;
        playlist.setRepeat(static_cast<RepeatMode>(config.repeat_mode));
        playlist.setShuffle(config.shuffle);
        // Bit-perfect: config-only, no key and no menu, so it is applied here and
        // never written back - nothing in the UI can change it (DESIGN-bit-perfect).
        audio.setBitPerfect(config.bit_perfect);
        // CUE sheets: both settings are read by the resolver, wherever it is asked.
        cue::sheetsPreferredSetting().store(config.cue_hide_sources);
        {
            cue::Encoding enc = cue::Encoding::Utf8;
            cue::forcedEncodingSetting().store(
                cue::encodingFromName(config.cue_encoding, enc) ? static_cast<int>(enc) : -1);
        }
        // Restore EQ
        audio.setEqEnabled(config.eq_enabled);
        for (int b = 0; b < AudioManager::EQ_BANDS; ++b)
            audio.setEqGain(b, config.eq_gains[b]);

        // The playlists; at the first start the one that remoct.conf holds (PlaylistStart.h)
        const plstart::Started started = plstart::open(lists, config, deck);

        // Every save writes the present values, not those of the start: a crash or a
        // second player otherwise brings back an old volume or playlist.
        config.before_save = [&] {
            if (g_ui) config.last_dir = g_ui->currentDir();
            config.volume       = audio.volume();
            config.repeat_mode  = (int)playlist.repeatMode();
            config.shuffle      = playlist.shuffle();
            config.eq_enabled   = audio.eqEnabled();
            for (int b = 0; b < AudioManager::EQ_BANDS; ++b)
                config.eq_gains[b] = audio.getEqGain(b);
            // The playlists have files of their own. remoct.conf gets the first of them,
            // for older versions.
            plstart::firstList(lists, deck, config);
        };
        config.settled();

        // ── Preload-only callback (after crossfade swap) ──────────────────
        // Accounts for WHAT the swap consumed - the one job the reconcile poll
        // (XF C3, UIManager::reconcileNextArm) cannot do, because only this
        // callback fires exactly once per completed swap.
        //
        // Since C3 the armed track can be the QUEUE HEAD, and a completed
        // crossfade consumes it WITHOUT passing through the track-end callback's
        // queue-pop (a crossfade completion raises preload_next_flag_, never
        // track_ended_flag_). The head must be popped HERE, or it stays queued,
        // the poll re-arms the same entry on the next tick, and queue item 1
        // replays forever - never advancing, never returning to the playlist.
        //
        // The identity test is exact: installPendingSwap() ran at the top of
        // THIS pollEvents pass (C1), so currentTrack() is already the swapped-in
        // track, and its .path is the verbatim string the poll armed from
        // queueAt(0) (LocalFileSource carries the open path unchanged). If the
        // head does NOT match, the head was removed or replaced mid-fade while
        // the committed fade played the old entry anyway - nothing to consume,
        // leave the queue alone.
        //
        // Queue empty -> the swap consumed the playlist successor: advance the
        // index past it, as always. The repeat-one check is real since XF item
        // 4: next() NAVIGATES under repeat-one now (the old identity early
        // return is gone), and a swap cannot happen under repeat-one anyway
        // (R1a/b) - the guard keeps that invariant local. The pop deliberately
        // does NOT advance the playlist index - a queued track is an override
        // lane, and afterwards playback resumes from the playlist position it
        // interrupted, exactly as the track-end pop path behaves.
        audio.setPreloadNextCallback([&]() {
            if (!playlist.queueEmpty() &&
                playlist.queueAt(0).path == audio.currentTrack().path) {
                playlist.queuePop();
                return;
            }
            if (playlist.queueEmpty() &&
                playlist.repeatMode() != RepeatMode::One)
                playlist.next();
            // Queue has items but the head was not what swapped in: leave the
            // playlist index where it is - on_track_end_ / the poll handle it.
        });

        // ── Auto-advance callback ─────────────────────────────────────────
        audio.setTrackEndCallback([&]() {

            // Podcast episode finished: mark it played and STOP - no auto-advance
            // into the music queue. g_ui is set before ui.run() (this fires during it).
            if (g_ui && g_ui->onEpisodeTrackEnd()) return;

            // ── Gapless-splice advance: account, never restart ────────────
            // When crossfade is inactive at a boundary (crossfade_secs 0, or a
            // varispeed track end - speed != 1 suppresses the fade trigger but
            // not arming), the audio thread's splice already swapped the armed
            // track in: it IS playing. This callback's only job then is the
            // same accounting the crossfade-completion callback does - pop the
            // consumed queue head, or advance the playlist index - and NOT the
            // restart-from-zero it used to do, which doubled the first ~10-90ms
            // of the track (audible on a quiet intro). Identity test exact as
            // in the preload callback: installPendingSwap ran at the top of
            // this pollEvents pass, and paths ride verbatim.
            if (audio.takeTrackEndAdvanced()) {
                if (!playlist.queueEmpty() &&
                    playlist.queueAt(0).path == audio.currentTrack().path)
                    playlist.queuePop();
                else if (playlist.queueEmpty() &&
                         playlist.repeatMode() != RepeatMode::One)
                    playlist.next();
                return;
            }

            // ── The disc's own list plays ─────────────────────────────────
            // It goes on in that list and stops at its end. The playlist and the
            // queue wait (CdDeck.h).
            if (deck.discPlays()) {
                if (playlist.repeatMode() == RepeatMode::One && g_ui) g_ui->onTrackReplayed();
                deck.discTrackEnded();
                return;
            }

            // ── Queue priority ────────────────────────────────────────────
            // An entry whose disc is not there is dropped, and the next one tried.
            if (deck.playQueue()) return;

            // ── Repeat-one: replay the current row ────────────────────────
            // ABOVE the advance on purpose (XF item 4): next() navigates under
            // repeat-one, so that n and p work.
            if (playlist.repeatMode() == RepeatMode::One) {
                if (auto p = playlist.currentPath(); p.has_value()) {
                    // Tell the scrobbler a NEW PASS of the same track is starting.
                    // It identifies tracks by metadata, which does not change on a
                    // loop, so without this the repeat is read as the play already
                    // counted and never scrobbles again. Only the threshold decides
                    // whether the new pass earns a scrobble; this just stops the
                    // guard from suppressing it. Reachable by files and CD only -
                    // a stream never fires this callback.
                    if (g_ui) g_ui->onTrackReplayed();
                    if (deck.startPath(p.value()) != CdDeck::Start::Started && isCDTrackPath(p.value()))
                        audio.stop();      // its disc is gone
                } else audio.stop();       // the list was emptied or deleted while it played
                return;
            }

            // ── Normal playlist advance ───────────────────────────────────
            // Files, stations and CD tracks alike, on both systems. A CD track whose
            // disc is not there is passed over.
            if (!deck.playlistNext()) {
                // End of playlist (repeat off, shuffle order exhausted or last
                // row done): STOP. Without this the callback returned having
                // done nothing while the engine stayed in Playing at EOF -
                // silence out, position pinned at full duration, and
                // track_ended re-firing every callback pass - so the UI showed
                // the finished track "playing" at 3:34/3:34 forever. stop()
                // from inside on_track_end_ is the podcast-finish path's
                // proven shape (UIManager::onEpisodeTrackEnd), and it also
                // clears track_ended_flag_, ending the re-fire loop. Matches
                // what n at the end of the playlist has always done.
                audio.stop();
            }
        });

        // ── Command-line args ─────────────────────────────────────────────
        // Into the list that is shown.
        PlaylistManager& opened = lists.rows(started.shown);
        for (int i = 1; i < argc; ++i) {
            std::string arg(argv[i]);
            if (PlaylistManager::isSupportedAudio(arg))
                opened.addTrack(arg);
            else if (cue::isSheetFile(arg)) {
                // A cue sheet is its album. The sheet's path is part of every
                // track's identity, so it is made absolute first.
                std::error_code ec;
                const auto abs = std::filesystem::absolute(cue::detail::toFsPath(arg), ec);
                opened.addCueAlbum(ec ? arg : cue::detail::fromFsPath(abs));
            }
            else
                opened.addDirectory(arg);
        }

        // ── Start UI ──────────────────────────────────────────────────────
        UIManager ui(playlist, lists, audio, deck, config,
                     config.last_dir.empty() ? "" : config.last_dir);
        if (!started.say.empty()) ui.sayAtStart(started.say);
        g_ui    = &ui;
        g_audio = &audio;
        std::signal(SIGSEGV, handle_sigsegv);
        leave::listen();

        // NOTE deliberately NO custom SIGWINCH handler: ncursesw installs its
        // own at initscr(), which is what turns a terminal resize into
        // KEY_RESIZE through getch() - the resize path UIManager already
        // handles (KEY_RESIZE → relayout). Installing ours DISPLACED that
        // handler, so ncurses never learned the new size and redraws happened
        // at the stale geometry (the Dos-found resize bug on the Debian VM).

        ui.run();

        // ── Save config on exit ───────────────────────────────────────────
        lists.save();                  // on disk already, up to the last second
        config.save();

    } catch (const std::exception& ex) {
        endwin();
#ifdef _WIN32
        // stderr was redirected to NUL at startup (win32_console_init) to silence
        // TagLib's frame-deprecation chatter. Reopen the console here so this fatal
        // message is actually visible instead of vanishing into NUL.
        freopen("CONOUT$", "w", stderr);
#endif
        std::cerr << "[RE-MOCT] fatal: " << ex.what() << '\n';
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
