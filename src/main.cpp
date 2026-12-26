// RE-MOCT – entry point

#include "AppIdentity.h"   // the names of this (experimental) build
#include <iostream>
#include <stdexcept>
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

#include "UIManager.h"
#include "AudioManager.h"
#include "PlaylistManager.h"
#include "Engine.h"
#include "ConfigStore.h"
#include "ScrobbleSender.h"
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
#endif

namespace fs = std::filesystem;

// ─── Informational command-line flags ────────────────────────────────────────
// Version tag single-sourced from Version.h with the honest per-platform suffix -
// the same form the status line and About panel show.
#ifdef _WIN32
static const char* const kVersionTag = "v" REMOCT_VERSION "-win";
#else
static const char* const kVersionTag = "v" REMOCT_VERSION "-linux";
#endif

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
static const wchar_t* const kRemoctAumid = REMOCT_AUMID_W;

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
                   L"%ls\\Microsoft\\Windows\\Start Menu\\Programs\\" REMOCT_SHORTCUT_W, appdata) < 0)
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
            link->SetDescription(REMOCT_SHORTCUT_DESC_W);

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
    tlschain::logTo() = +[](const std::string& s) { Log::write("tls", s); };
#endif

    try {
        AudioManager    audio;
        PlaylistManager playlist;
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

        // Restore saved playlist
        for (const auto& path : config.playlist_paths)
            playlist.addTrack(path);
        // Re-label restored radio entries with their persisted friendly names.
        // addTrack derives a URL-based label ("RADIO: hls.m3u8"); the friendly
        // name lives in config's name map. This mirrors UIManager::stationLabel's
        // "RADIO: <name>" format so the playlist matches the [Radio] pane.
        for (std::size_t i = 0; i < playlist.size(); ++i) {
            const auto& e = playlist.at(i);
            if (e.path.rfind("http://", 0) == 0 || e.path.rfind("https://", 0) == 0) {
                std::string nm = config.radioStationName(e.path);
                if (!nm.empty())
                    playlist.setDisplayTitle(i, "RADIO: " + foldForDisplay(nm));
            }
        }
        if (!config.playlist_paths.empty())
            playlist.selectAt(config.playlist_current);

        // ── The playback engine (experimental-detachengine, step B2a) ──────
        // What plays when a track ends, and the arming of the next track, are the
        // engine's now (Engine.cpp; the policy was two lambdas here and is moved
        // there unchanged). The two calls it makes into the UI are hooks, set once
        // the UI exists.
        ConfigStore store(config);               // the settings, as far as the services may see them
        Engine engine(audio, playlist);
        engine.installAdvancePolicy();
        // The scrobble rule is the engine's. It reads the two accounts through
        // the store and sends through this sender; a client has neither.
        engine.services().attachStore(&store);
        engine.services().send = services::accountSender(store);

        // ── Command-line args ─────────────────────────────────────────────
        for (int i = 1; i < argc; ++i) {
            std::string arg(argv[i]);
            if (PlaylistManager::isSupportedAudio(arg))
                playlist.addTrack(arg);
            else if (cue::isSheetFile(arg)) {
                // A cue sheet is its album. The sheet's path is part of every
                // track's identity, so it is made absolute first.
                std::error_code ec;
                const auto abs = std::filesystem::absolute(cue::detail::toFsPath(arg), ec);
                playlist.addCueAlbum(ec ? arg : cue::detail::fromFsPath(abs));
            }
            else
                playlist.addDirectory(arg);
        }

        // ── Start UI ──────────────────────────────────────────────────────
        UIManager ui(playlist, audio, config,
                     config.last_dir.empty() ? "" : config.last_dir);
        g_ui    = &ui;
        ui.attachEngine(&engine);
        // Whatever ends this scope, the clock stops and forgets the UI before the
        // UI is destroyed (declared after it, so destroyed first).
        struct ClockScope {
            Engine& e;
            ~ClockScope() {
                e.stopClock();
                e.on_episode_track_end = nullptr; e.on_track_replayed = nullptr; e.arming_blocked = nullptr; e.cd_reopen = nullptr;
            }
        } clock_scope { engine };
        // The engine's own clock. REMOCT_X_CLOCK=off leaves it off: the engine is
        // then driven by the UI loop alone, as the program was before step B2a.
        {
            const char* ck = std::getenv("REMOCT_X_CLOCK");
            if (!(ck && std::string(ck) == "off")) engine.startClock();
        }
        g_audio = &audio;
        std::signal(SIGSEGV, handle_sigsegv);

        // NOTE deliberately NO custom SIGWINCH handler: ncursesw installs its
        // own at initscr(), which is what turns a terminal resize into
        // KEY_RESIZE through getch() - the resize path UIManager already
        // handles (KEY_RESIZE → relayout). Installing ours DISPLACED that
        // handler, so ncurses never learned the new size and redraws happened
        // at the stale geometry (the Dos-found resize bug on the Debian VM).

        ui.run();
        engine.stopClock();   // run() has given the lock up; nothing ticks while the settings are saved

        // ── Save config on exit ───────────────────────────────────────────
        config.last_dir         = ui.currentDir();
        config.volume           = audio.volume();
        config.repeat_mode      = (int)playlist.repeatMode();
        config.shuffle          = playlist.shuffle();
        // toast_enabled is toggled in-place via UIManager's config reference, so
        // it is already current here - no copy needed.
        config.eq_enabled       = audio.eqEnabled();
        for (int b = 0; b < AudioManager::EQ_BANDS; ++b)
            config.eq_gains[b]  = audio.getEqGain(b);
        config.playlist_current = playlist.current();
        config.playlist_paths.clear();
        for (const auto& e : playlist.entries()) {
            if (isCDTrackPath(e.path)) continue;
            config.playlist_paths.push_back(e.path);
        }
        // If we exited during CD playback the saved index would be CD-relative.
        // Reset to 0 so next launch starts from beginning of file playlist.
        if (config.playlist_current >= config.playlist_paths.size())
            config.playlist_current = 0;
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
