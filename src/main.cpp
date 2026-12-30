// RE-MOCT – entry point

#ifdef __linux__
#  include <cstdarg>
#  include <dlfcn.h>
#endif
#include "AppIdentity.h"   // the names of this (experimental) build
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

#include "LocalPlayer.h"
#include "RemotePlayer.h"
#include "Leave.h"
#include "UIManager.h"
#include "AudioManager.h"
#include "PlaylistManager.h"
#include "Engine.h"
#include "MBLookup.h"
#include "OpticalDrives.h"
#include "ConfigStore.h"
#include "ScrobbleSender.h"
#include "EngineServer.h"       // experimental-detachengine: the engine, reachable by other processes of this user
#include "EngineCli.h"          // experimental-detachengine: the command line as a client of a running engine
#include "core/ILocalEndpoint.h"
#include "Log.h"
#include "PlaylistStart.h"
#include <atomic>
#include <chrono>
#include <thread>
#ifndef _WIN32
#include <fcntl.h>
#include <poll.h>
#include <sys/types.h>
#endif
#include "Config.h"
#include "StringUtils.h"
#include "Version.h"
#include "CueResolve.h"   // cue sheets: settings and the .cue operand
#ifdef __linux__
#include "TlsChain.h"
#endif
#ifdef _WIN32
#include "CDSource.h"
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
    "  --daemon       (experimental) run the playback engine with no window and no terminal,\n"
    "                 and return when it listens; --foreground with it: stay in this terminal\n"
    "\n"
    "Press ? inside RE-MOCT for the key bindings.\n"
    "\n";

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

// ── The engine with no UI (experimental-detachengine) ──────────────────────
static std::atomic<bool> g_stop { false };       // the system asked the engine to end

#ifdef _WIN32
static BOOL WINAPI onConsoleEvent(DWORD) { g_stop.store(true); return TRUE; }
static void installStopSignals() { SetConsoleCtrlHandler(onConsoleEvent, TRUE); }
static void reportReady(int, const char*) {}

// Starts this program again as an engine with no window and no console, and
// waits until it listens. The exit code of the starting process.
static int detachDaemon(int argc, char* argv[], int&) {
    std::string why;
    if (core::connectLocal(enginecli::endpointName(REMOCT_IPC_PREFIX), why)) {
        std::cerr << "remoct-x: an engine is already running\n";
        return enginecli::kAlreadyRunning;
    }
    wchar_t self[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(nullptr, self, MAX_PATH * 4);
    if (n == 0 || n >= MAX_PATH * 4) { std::cerr << "remoct-x: the program's own path can not be read\n"; return EXIT_FAILURE; }
    std::wstring cmd = L"\"" + std::wstring(self) + L"\" --daemon --foreground";
    for (int i = 1; i < argc; ++i) {
        const std::string a(argv[i]);
        if (a == "--daemon" || a == "--foreground") continue;
        cmd += L" \"" + utf8_to_wide(a) + L"\"";
    }
    STARTUPINFOW si{}; si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(self, cmd.data(), nullptr, nullptr, FALSE,
                        DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP | CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        std::cerr << "remoct-x: the engine could not be started (error " << GetLastError() << ")\n";
        return EXIT_FAILURE;
    }
    int rc = EXIT_FAILURE;
    for (int i = 0; i < 150; ++i) {                                  // fifteen seconds
        if (core::connectLocal(enginecli::endpointName(REMOCT_IPC_PREFIX), why)) { rc = 0; break; }
        if (WaitForSingleObject(pi.hProcess, 100) == WAIT_OBJECT_0) {  // it ended before it listened
            DWORD code = 1; GetExitCodeProcess(pi.hProcess, &code);
            std::cerr << "remoct-x: the engine ended while starting (exit code " << code << ")\n";
            rc = code == (DWORD)enginecli::kAlreadyRunning ? enginecli::kAlreadyRunning : EXIT_FAILURE;
            break;
        }
    }
    if (rc == EXIT_FAILURE && WaitForSingleObject(pi.hProcess, 0) != WAIT_OBJECT_0)
        std::cerr << "remoct-x: the engine was started and does not listen yet\n";
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return rc;
}
#else
static void onStopSignal(int) { g_stop.store(true); }
static void installStopSignals() {
    std::signal(SIGTERM, onStopSignal);
    std::signal(SIGINT,  onStopSignal);
    std::signal(SIGHUP,  SIG_IGN);              // the terminal it was started from may go away
    std::signal(SIGPIPE, SIG_IGN);
}
// The detached engine tells the process that started it how it went.
static void reportReady(int fd, const char* word) {
    if (fd < 0) return;
    ssize_t n = ::write(fd, word, std::strlen(word)); (void)n;
    ::close(fd);
}

// Makes this process two: the one that was started returns its exit code here
// when the other, detached from the terminal, has said that it listens. The
// detached one returns -1 and goes on as the engine, with `ready_fd` to report
// on. Nothing has been started yet at this point (no thread, no device), which
// is what makes this safe.
static int detachDaemon(int, char*[], int& ready_fd) {
    int fds[2];
    if (::pipe(fds) != 0) { std::cerr << "remoct-x: no pipe\n"; return EXIT_FAILURE; }
    const pid_t pid = ::fork();
    if (pid < 0) { std::cerr << "remoct-x: the engine could not be started\n"; return EXIT_FAILURE; }
    if (pid == 0) {
        ::close(fds[0]);
        ::setsid();                               // no terminal of its own any more
        const int nul = ::open("/dev/null", O_RDWR);
        if (nul >= 0) { ::dup2(nul, 0); ::dup2(nul, 1); ::dup2(nul, 2); if (nul > 2) ::close(nul); }
        ::fcntl(fds[1], F_SETFD, FD_CLOEXEC);
        ready_fd = fds[1];
        return -1;
    }
    ::close(fds[1]);
    char word[16] = {0};
    pollfd p{}; p.fd = fds[0]; p.events = POLLIN;
    ssize_t n = 0;
    if (::poll(&p, 1, 20000) > 0) n = ::read(fds[0], word, sizeof word - 1);
    ::close(fds[0]);
    const std::string w(word, n > 0 ? (std::size_t)n : 0);
    if (w == "ok") return 0;
    if (w == "running") { std::cerr << "remoct-x: an engine is already running\n"; return enginecli::kAlreadyRunning; }
    std::cerr << "remoct-x: the engine did not start" << (w.empty() ? "" : " (" + w + ")") << "\n";
    return EXIT_FAILURE;
}
#endif

// CUE sheets: both settings are read by the resolver, wherever it is asked.
static void applyCueSettings(const DigiConfig& config) {
    cue::sheetsPreferredSetting().store(config.cue_hide_sources);
    cue::Encoding enc = cue::Encoding::Utf8;
    cue::forcedEncodingSetting().store(
        cue::encodingFromName(config.cue_encoding, enc) ? static_cast<int>(enc) : -1);
}

// `remoct-x attach`: the RE-MOCT interface on an engine that runs in another
// process of this user. The same interface as the player's (UIManager); only what
// is behind the port is another (RemotePlayer.h). It has no audio device and no
// playlist of its own, and it opens no endpoint.
static int runAttached() {
    enginelink::Link link;
    if (const int rc = enginecli::connect(link, enginecli::endpointName(REMOCT_IPC_PREFIX), REMOCT_VERSION); rc != enginecli::kOk) return rc;
    std::string why;
    bool lost = false;
    try {
        RemotePlayer player(std::move(link));
        if (!player.ready(why)) { std::cerr << "remoct-x: " << why << "\n"; return enginecli::kTimeout; }
        win32_console_init();
#ifdef __linux__
        tlschain::logTo() = +[](const std::string& s) { Log::write("tls", s); };
        std::signal(SIGPIPE, SIG_IGN);           // an engine that goes away is told by a return value
#endif
        // The settings: the engine writes what it has not written, then they are
        // read. What this interface changes it writes itself, merged into the file
        // (SettingsMerge.h), and says so; what the engine owns it never writes.
        player.settleSettings();
        std::uint64_t known = player.settingsRevision();      // before the file is read, so that nothing is missed
        DigiConfig config;
        config.attached_client = true;
        config.load();
        applyCueSettings(config);
        std::uint64_t told = config.saves();
        auto looked = std::chrono::steady_clock::now();
        auto lookAfterSettings = [&] {
            if (const auto now = std::chrono::steady_clock::now(); now - looked > std::chrono::milliseconds(400)) {
                looked = now;
                if (config.unsaved()) config.save();
            }
            // The number after that is not taken for known: the engine may have written in between,
            // a counted play for example. Reading a file that did not change costs little.
            if (config.saves() != told) { told = config.saves(); player.settingsWritten(); }
            if (player.settingsRevision() != known) { known = player.settingsRevision(); config.poke(); }
        };
        std::string last_dir;
        {
            UIManager ui(player, config, config.last_dir);
            g_ui = &ui;
            ui.on_pass = lookAfterSettings;
            std::signal(SIGSEGV, handle_sigsegv);
            leave::listen();
            Log::write("engine", "interface attached");
            ui.last_save = [&] { config.last_dir = ui.currentDir(); config.save(); };
            ui.run();
            last_dir = ui.currentDir();
        }
        g_ui = nullptr;
        config.last_dir = last_dir;
        config.save();
        if (player.alive()) lookAfterSettings();
        lost = !player.alive() && !player.askedToEnd();
        why  = player.lostWhy();
    } catch (const std::exception& ex) {
        endwin();
        std::cerr << "[RE-MOCT] fatal: " << ex.what() << '\n';
        return EXIT_FAILURE;
    }
    if (lost) { std::cerr << "remoct-x: the interface was closed: " << why << "\n"; return enginecli::kNoEngine; }
    return enginecli::kOk;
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
            std::cout << kUsage << enginecli::usage();
            return 0;
        }
    }

    // ── A command to a running engine? Then this process is no player. ──────
    // (experimental-detachengine, the command line client: EngineCli.h)
    if (argc > 1 && enginecli::isClientCommand(argv[1])) {
        const int rc = enginecli::run(argc, argv, enginecli::endpointName(REMOCT_IPC_PREFIX), REMOCT_VERSION);
        return rc == enginecli::kIsAttach ? runAttached() : rc;
    }

    // ── --daemon: the engine with no UI ─────────────────────────────────────
    bool daemon_mode = false, daemon_foreground = false;
    for (int i = 1; i < argc; ++i) {
        const std::string arg(argv[i]);
        if (arg == "--daemon")     daemon_mode = true;
        if (arg == "--foreground") daemon_foreground = true;
    }
    int ready_fd = -1;                       // where a detached engine says that it listens (Linux)
    if (daemon_mode && !daemon_foreground) {
        const int rc = detachDaemon(argc, argv, ready_fd);
        if (rc >= 0) return rc;              // this was the process that started it: its work is done
        // (Linux only: this is the detached child, and it goes on as the engine.)
    }

    // ── The endpoint first: it says at once whether an engine of this user runs.
    // One engine per user. A second player would write the same settings and
    // open a second audio session; it is told so and ends before it has touched
    // anything. REMOCT_X_NO_ENDPOINT=1 runs without an endpoint, as before.
    const std::string endpoint = enginecli::endpointName(REMOCT_IPC_PREFIX);
    std::unique_ptr<core::ILocalListener> listener;
    {
        const char* off = std::getenv("REMOCT_X_NO_ENDPOINT");
        core::ListenResult lr = core::ListenResult::Failed; std::string lwhy;
        if (!(off && *off && std::string(off) != "0")) {
            listener = core::listenLocal(endpoint, lr, lwhy);
            if (!listener && lr == core::ListenResult::AlreadyRunning) {
                reportReady(ready_fd, "running");
                std::cerr << "RE-MOCT-X is already running for this user (an engine listens at "
                          << core::localEndpointPath(endpoint) << ").\n"
                             "Talk to it with: remoct-x status, remoct-x pause, remoct-x queue list ...\n"
                             "End it with:     remoct-x shutdown\n";
                return enginecli::kAlreadyRunning;
            }
            if (!listener && daemon_mode) {
                reportReady(ready_fd, "failed");
                std::cerr << "remoct-x: the engine's endpoint can not be opened: " << lwhy << "\n";
                return EXIT_FAILURE;
            }
            if (!listener) Log::write("engine", "no endpoint: " + lwhy);
        } else if (daemon_mode) {
            std::cerr << "remoct-x: --daemon needs the endpoint (REMOCT_X_NO_ENDPOINT is set)\n";
            return EXIT_FAILURE;
        }
    }

#ifdef __linux__
    quietAlsa();
#endif
    if (!daemon_mode) win32_console_init();   // the engine alone needs no shortcut, no media identity, no console setup
#ifdef __linux__
    tlschain::logTo() = +[](const std::string& s) { Log::write("tls", s); };
#endif

    try {
        AudioManager    audio;
        PlaylistManager playlist;          // the playing list: always this object (Playlists.h)
        DigiConfig      config;
        std::atomic<std::uint64_t> settings_changed_by_others { 0 };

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
        applyCueSettings(config);
        // Restore EQ
        audio.setEqEnabled(config.eq_enabled);
        for (int b = 0; b < AudioManager::EQ_BANDS; ++b)
            audio.setEqGain(b, config.eq_gains[b]);

        // The saved station settings: the web rendition, the diagnostic identity,
        // and how a station that wanders off is brought back.
        audio.setPreferDigital(config.prefer_digital_stream);
        audio.setProbeMinted(config.iheart_probe_minted);
        audio.setRepinMode(config.repin_mode);

        // The engine is made here, before the playlists are restored: tracks of a CD in it
        // belong to the engine's deck (CdDeck.h). It does nothing yet.
        ConfigStore store(config);               // the settings, as far as the services may see them
        Engine engine(audio, playlist, MBLookup::computeDiscId);
        engine.drives = opticaldrives::list;

        // The playlists are the engine's, and so are the files they are kept in. At the first
        // start the one that remoct.conf holds is taken over (PlaylistStart.h).
        Playlists& lists = engine.lists();
        const plstart::Started started = plstart::open(lists, config, engine.deck());
        if (!started.say.empty()) Log::write("lists", started.say);
        if (daemon_mode) engine.say_at_start = started.say;

        // ── The playback engine (experimental-detachengine, step B2a) ──────
        // What plays when a track ends, and the arming of the next track, are the
        // engine's now (Engine.cpp; the policy was two lambdas here and is moved
        // there unchanged). The two calls it makes into the UI are hooks, set once
        // the UI exists.
        engine.installAdvancePolicy();
        // The scrobble rule is the engine's. It reads the two accounts through
        // the store and sends through this sender; a client has neither.
        engine.services().attachStore(&store);
        engine.services().send = services::accountSender(store);
        // Other processes of this user reach the engine through this. Declared
        // after the engine and before any UI: it outlives the UI.
        EngineServer server(engine, playlist, REMOCT_VERSION, "remoct-x");

        // The media card with its keys, and Discord: the engine's, whether or not an
        // interface is there. Started below, when what it needs exists; it ends
        // before the engine does.
        Integrations integrations([&] {
            Integrations::Ways w;
            w.post         = [&engine](const engineproto::Command& k) { return engine.post(k); };
            w.recorder_art = [&engine](const std::string& np, const std::vector<std::uint8_t>& b) { engine.recorderArt(np, b); };
            return w;
        }());
        engine.on_facts     = [&integrations](Integrations::Facts f) { integrations.look(std::move(f)); };
        engine.cover_now    = [&integrations] { return integrations.stationCover(); };
        engine.cover_wanted = [&integrations] { integrations.wantStationCover(); };
        // The settings file has more than one writer when an interface is attached.
        engine.settings_revision = [&config, changed = &settings_changed_by_others] { return config.saves() + changed->load(); };
        engine.settings_changed  = [&config, changed = &settings_changed_by_others] { config.poke(); changed->fetch_add(1); };

        // ── Command-line args ─────────────────────────────────────────────
        // Into the list that is shown.
        PlaylistManager& opened = lists.rows(started.shown);
        for (int i = 1; i < argc; ++i) {
            std::string arg(argv[i]);
            if (arg == "--daemon" || arg == "--foreground") continue;     // not something to play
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

        // What is written at the end of a run, and by the engine with no UI now and
        // then while it runs (it may be ended without a word).
        auto present = [&] {
            config.volume           = audio.volume();
            config.repeat_mode      = (int)playlist.repeatMode();
            config.shuffle          = playlist.shuffle();
            // toast_enabled is toggled in-place via UIManager's config reference, so
            // it is already current here - no copy needed.
            config.eq_enabled       = audio.eqEnabled();
            for (int b = 0; b < AudioManager::EQ_BANDS; ++b)
                config.eq_gains[b]  = audio.getEqGain(b);
            // The playlists have files of their own. remoct.conf gets the first of them,
            // for older versions.
            plstart::firstList(lists, engine.deck(), config);
        };
        auto writeSession = [&](const std::string& last_dir) {
            config.last_dir = last_dir;
            lists.save();                        // on disk already, up to the last second
            config.save();
        };
        // Every save writes the present values, not those of the start: a crash otherwise
        // brings back an old volume.
        config.before_save = present;

        engine.settings_write = [&] { writeSession(config.last_dir); };

        // What both ways of running write at their end.
        std::string last_dir_at_exit = config.last_dir;

        if (daemon_mode) {
            // ── The engine alone ─────────────────────────────────────────────
            // No UI is made. The engine's own clock does everything that has to
            // happen while music plays; the server lets this user's other
            // processes say what should play. It ends when a client asks for it
            // (remoct-x shutdown) or when it is told to by the system.
            if (listener) server.start(std::move(listener), core::localEndpointPath(endpoint));
            integrations.start();
            engine.startClock();
            installStopSignals();
            Log::write("engine", "running with no UI");
            reportReady(ready_fd, "ok");
            // The playlists are written within a second (Playlists.h). The settings file is
            // also written while it runs, when its playlist, the row or a mode changed and
            // half a minute has passed: an engine that is killed loses at most that.
            auto signature = [&] {
                const PlaylistManager& first = lists.rows(lists.idAt(0));       // what remoct.conf holds
                return std::to_string(lists.idAt(0)) + "/" + std::to_string(first.contentRevision()) + "/" + std::to_string(first.rowsRevision()) + "/" + std::to_string(first.current()) + "/"
                     + std::to_string((int)playlist.repeatMode()) + "/" + std::to_string(playlist.shuffle()) + "/" + std::to_string((int)(audio.volume() * 100.0f + 0.5f));
            };
            // A counted play is written within a second: an interface shows the counts from the
            // file, and the track may be in any of the playlists.
            std::string written; std::uint64_t plays = 0; { Engine::Guard g(engine); written = signature(); }
            auto last_write = std::chrono::steady_clock::now();
            while (!g_stop.load() && !server.shutdownRequested()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                { Engine::Guard g(engine); if (config.adopt()) Log::write("engine", "settings read again: somebody else wrote them"); }
                if (std::chrono::steady_clock::now() - last_write < std::chrono::seconds(1)) continue;
                Engine::Guard g(engine);
                const bool played = config.plays_counted != plays;
                if (!played && std::chrono::steady_clock::now() - last_write < std::chrono::seconds(30)) continue;
                last_write = std::chrono::steady_clock::now();
                const std::string now = signature();
                if (played || now != written) { written = now; plays = config.plays_counted; writeSession(config.last_dir); Log::write("engine", "session written"); }
            }
            Log::write("engine", g_stop.load() ? "told to end by the system" : "told to end by a client");
            server.stop();
            engine.stopClock();
            integrations.stop();
            {
                Engine::Guard g(engine);
                engine.services().flushBook();       // where a book or an episode is, if one plays
                engine.services().flushEpisode();
                audio.stop();
                last_dir_at_exit = config.last_dir;      // an interface may have been elsewhere since the start
            }
        } else {
            // ── Start UI ──────────────────────────────────────────────────────
            LocalPlayer player(engine, audio, playlist);     // the engine above, as the interface sees it
            UIManager ui(player, config, config.last_dir.empty() ? "" : config.last_dir);
            if (!started.say.empty()) ui.sayAtStart(started.say);
            g_ui    = &ui;
            if (listener) server.start(std::move(listener), core::localEndpointPath(endpoint));
            ui.last_save      = [&] { writeSession(ui.currentDir()); };
            ui.quit_requested = [&server] { return server.shutdownRequested(); };   // remoct-x shutdown ends this player too
            integrations.start();       // after the window exists: on Windows the card belongs to it
            // Whatever ends this scope, the clock stops and forgets the UI before the
            // UI is destroyed (declared after it, so destroyed first).
            struct ClockScope {
                Engine& e;
                ~ClockScope() {
                    e.stopClock();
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
            leave::listen();

            // NOTE deliberately NO custom SIGWINCH handler: ncursesw installs its
            // own at initscr(), which is what turns a terminal resize into
            // KEY_RESIZE through getch() - the resize path UIManager already
            // handles (KEY_RESIZE → relayout). Installing ours DISPLACED that
            // handler, so ncurses never learned the new size and redraws happened
            // at the stale geometry (the Dos-found resize bug on the Debian VM).

            ui.run();
            server.stop();        // run() has given the lock up: the clients are told goodbye
            engine.stopClock();   // nothing ticks while the settings are saved
            integrations.stop();  // before the window goes
            last_dir_at_exit = ui.currentDir();
        }

        // ── Save config on exit ─────────────────────────────────────────────
        writeSession(last_dir_at_exit);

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
