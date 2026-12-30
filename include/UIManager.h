#pragma once
#include <utility>
#include <memory>
namespace cue { struct Album; }   // CueResolve.h; the browser holds one by pointer
#include "InputWait.h"
#include "PlayCount.h"
#include "StandIn.h"
#include "TerminalKeys.h"
#include "TextInput.h"
#include "CursesSeam.h"
#include <algorithm>
#include <string>
#include <vector>
#include <map>
#include <array>
#include <filesystem>
#include <chrono>
#include <mutex>
#include <atomic>
#include <thread>
#include <unordered_set>
#include <optional>
#include "MBLookup.h"
#include "Playlists.h"
#include "CdDeck.h"
#include "CDRipper.h"
#include "RadioBrowser.h"
#include "PodcastFeed.h"    // podcasts slice 2: PodcastEpisode/PodcastFeed for the [Podcasts] section
#include "PodcastClient.h"  // podcasts slice 2: the async feed fetch result type
#include "PodcastIndex.h"   // podcasts slice 6: Podcast Index byterm search result types
#include "LibraryScanner.h" // library slice 3: the [Library] index + its off-thread scanner
#include "LibraryNav.h"     // library slice 4: the pure level state machine (levels 2-3)
#include <cstdint>          // podcasts slice 3: uint64_t/int32_t download-progress + cancel state
#include <deque>            // podcasts slice 4: the download queue
#include "LastFm.h"
#include "ListenBrainz.h"
#include "DiscordRP.h"
#include "AudioManager.h"
#include "VizFFT.h"
#include "miniaudio.h"
#include "LrcData.h"
#include "Mp4Chapters.h"
#include "AwesomeThemes.h"
#include "CoverArtRender.h"
#include "CoverArt.h"      // CaaImage + art::Candidate - the art picker's two row sources
#include "ArtMissCache.h"   // time-bounded art negative cache (radio-art-refresh-fix)
#include "GainScan.h"       // batch ReplayGain over a folder (batch-r128)
#include "ConvertJob.h"     // convert-core: decode -> IEncoder batch convert engine
#include "MarkSet.h"        // convert-core: the browser's path-keyed marked set
#include "core/INotify.h"
#include "core/IMediaControl.h"   // OS media control seam (osmedia-seam)
#include "MediaRouter.h"          // OS-command marshal + split sink
#include "SeekCoalescer.h"        // shared seek lanes (TUI [/] + OS SetPosition/Seek)

class PlaylistManager;
struct DigiConfig;

enum class Pane      { DirBrowser, Playlist };
enum class RightPane { Playlist, Visualizer, Help, TrackInfo, Bookmarks, Lyrics, About, Devices, EQ, Queue, Chapters, SearchResults, Playlists };
enum class SearchSource { Playlist, Browser };   // which list \-search targets (from focus_)

// Modal overlays drawn on top of the normal layout
enum class UIOverlay { None, RipConfirm, MBSearch, MBPick, ArtPick, RecPanel, ConvertScope, ConvertConfirm, PlaylistFormat, PodcastPlayConflict, PodcastIndexCreds, LibraryRoot, CdAdd, CdReplace };

class UIManager {
public:
    // notify == nullptr -> the production platform notifier (core::notifier());
    // tests inject a fake here (constructor injection - no setNotify global).
    // media == nullptr -> the production platform impl (core::mediaControl());
    // tests inject a fake here (constructor injection, the notify_ pattern).
    UIManager(PlaylistManager& playlist, Playlists& lists, AudioManager& audio, CdDeck& deck,
              DigiConfig& config,
              const std::string& initial_dir = "",
              core::INotify* notify = nullptr,
              core::IMediaControl* media = nullptr);
    ~UIManager();

    void run();
    void requestRedraw() { redraw_needed_.store(true); }
    // Something from before the first screen, on the status line.
    void sayAtStart(const std::string& s) { status_msg_ = s; status_msg_ticks_ = 0; status_msg_yellow_ = true; }
    // Podcast episode finished (slice 3): if the ended track is the playing episode,
    // mark it played and stop, returning true so the auto-advance callback in main
    // does NOT advance into the music queue. Public: called from that callback.
    bool onEpisodeTrackEnd();
    // A new pass of the SAME track began (the repeat-one loop). Public: called
    // from that same auto-advance callback. Scrobbling identifies a track by its
    // metadata, which is byte-identical across a loop, so without being told a
    // new pass started the scrobbler cannot tell a repeat from the song it is
    // already counting. See the definition for why this is a clear, not a flag.
    void onTrackReplayed();
    // wingui only: repaint live during Windows' modal resize-drag loop (the app's
    // getch() loop is blocked there, so without this the window is blank mid-drag).
    // Registered as PDCurses' window-resized callback; a no-op elsewhere.
    void onWinguiLiveResize();
    // wingui only: repaint tick pumped from a timer inside Windows' modal
    // move/size loop, so the marquee/spectrum keep animating during a title-bar
    // move (WM_MOVE never fires the resize callback). Renders one tickFrame().
    void onWinguiPaintTick();
    // Raised from the WM_MOVING subclass (remoctWndProc). Flag only - a held drag
    // starves WM_TIMER completely, so the timer alone cannot repaint a move.
    void onWinguiLiveMove();
    // Windows shuts down or signs the user out: saves what the end of the program would.
    void onWindowsEnds();
    const std::string& currentDir() const { return current_dir_; }
#ifdef PDCURSES
    // wingui only (Alt+Enter): toggle a borderless window that fills the monitor,
    // and back to the previous framed size. The curses grid reflows via the resize
    // callback, exactly like a user drag.
    void toggleWinguiFullscreen();
#endif

private:
    // Notifications seam (slice 7): injected fake in tests, core::notifier() in prod.
    core::INotify* notify_;
    // OS media control seam (osmedia-seam): SMTC / MPRIS, injected fake in tests,
    // core::mediaControl() in prod. Bidirectional - outbound now-playing +
    // inbound transport via media_router_ (marshalled to the UI-loop drain).
    core::IMediaControl* media_;
    MediaRouter         media_router_;
    void wireMediaControl();           // ctor: register sinks + command handler
    void pumpMedia();                  // per tick: the bus, then the queued commands
    void publishMediaPosition();       // per tick: position, or clear once stopped
    void forgetMedia();
    // The loop's playback work, each a function of its own because two callers need
    // it: run(), and the stand-in while a write to the terminal does not come back.
    void flushDueSeek();
    void checkSleepTimer();
    void noteTrackChange();
    void playbackHeldUp();
    std::unique_ptr<StandIn> stand_in_;   // Linux, while run() runs; null = nobody
    void show();                       // doupdate()
    void show(WINDOW* w);              // wrefresh(w)
    static constexpr int kTickMs = 80;
#ifndef PDCURSES
    termkeys::Reader term_keys_;
#endif
    InputWait input_wait_;
    int  readKey();                    // a key, or ERR after kTickMs or when another thread wakes the loop
    // updateScrobbler tail: publish now-playing to the OS on a real change
    // (the resolved Discord-feed values, reused - no second assembler).
    void publishMedia(const std::string& artist, const std::string& track,
                      const std::string& album, const std::string& art_url,
                      const std::vector<uint8_t>& art_bytes, int pos, int dur);
    // Local-file embedded cover, extracted once per file (path-keyed) so the
    // per-tick OS-media publish never re-reads the tag (osmedia-art-floor).
    std::string          media_art_path_;
    std::vector<uint8_t> media_art_cache_;
    core::MediaStatus   mediaStatus() const;
    // Last-published OS-media identity (independent of the Discord toggle so the
    // two features are orthogonal).
    std::string media_last_artist_, media_last_track_, media_last_art_;
    bool        media_last_valid_ = false;
    bool        media_active_     = false;     // it was told that something plays or is paused
    bool        media_last_radio_ = false; int media_last_row_ = 0; std::string media_last_file_;      // what that title belongs to
    void        manualNext();         // the case 'n' body, one home (OS Next routes here too)
    void        manualPrevious();     // the case 'p' body, one home
    // Same name/arity as the pre-slice-7 free function, so every toast call site
    // in UIManager.cpp compiles unchanged (class scope hides the 4-arg adapter in
    // Toast.h); forwards to that adapter with the injected notifier. Defined in
    // UIManager.cpp.
    void showTrackToast(const std::string& title, const std::string& artist,
                        const std::string& album);

    WINDOW* win_title_    = nullptr;
    WINDOW* win_cwd_      = nullptr;
    WINDOW* win_dir_      = nullptr;
    WINDOW* win_playlist_ = nullptr;
    WINDOW* win_viz_      = nullptr;
    WINDOW* win_progress_ = nullptr;
    WINDOW* win_cmdline_  = nullptr;

    void createWindows();
    void destroyWindows();
    // Theme-aware panel border. Classic: identical to box(w,0,0). Awesome: rounded
    // corners + accent colour, with an optional title embedded in the top edge.
    void panelFrame(WINDOW* w, const std::string& title = "", bool focused = true,
                    wchar_t icon = 0);
    // Rows of list content actually painted inside a pane. Classic spends one row
    // on the header bar; Awesome spends a top + bottom border row. Draw and scroll
    // math must share this, or the last entry hides under the frame.
    int  paneVisibleRows(WINDOW* w) const;

    void drawAll();
    // popup-artifact-repaint: on overlay dismiss, mark stdscr (the gutter/insets layer
    // a popup physically overwrites but whose ncurses buffer is unchanged) and every
    // pane dirty, so the following drawAll() re-pushes exactly the clobbered cells in
    // z-order without a clearok full-screen flash.
    void repaintAfterOverlay();
    void drawTitleBar();
    void drawCwd();
    void drawDirBrowser();
    void drawPlaylist();
    void drawVisualizer();
    void drawHelp();
    void drawTrackInfo();
    void drawBookmarks();
    void drawChapters();
    void drawLyrics();
    void drawAbout();
    void drawDevices();
    void drawEq();
    void drawQueue();
    void drawFavs();
    bool saveTagEdits();   // true only if the file was actually written; UI updates gated on it
    // Queue-aware preload (XF C3): per-tick convergence of the armed next
    // decoder onto resolveNextPath (NextArm.h). Replaces the old per-call-site
    // maybePreloadNext arming. Runs right after audio_.pollEvents() in run() -
    // pollEvents fires the callbacks that advance the playlist index, so the
    // resolver must see the post-advance state. Guards keep arming scoped to
    // active LOCAL FILE playback (never CD/stream/podcast/stopped).
    void reconcileNextArm();
    void drawRipConfirm();
    void drawMBSearch();
    void drawRecPanel();   // stream-record R2: the [Rec] panel (^E)
    void drawConvertScope();    // convert-core: pick scope (this file/folder/marked/pane/playlist)
    void drawPlaylistFormat();  // Shift+S on a playlist file: reformat to m3u8/pls/xspf, or Save as
    void drawConvertConfirm();  // convert-core: pick output format + quality
    // One frame of the main loop's post-input body (marquee/viz/breath advance +
    // the draw block), extracted so run() and the wingui modal-move paint tick
    // render identically. See run() / onWinguiPaintTick.
    void tickFrame();
    // viz-live-under-overlay: stage the animated background panes (title/marquee,
    // cwd, progress, and the spectrum when shown) without flushing; the caller
    // flushes (doupdate, or an overlay draw fn's wrefresh compositing on top).
    void drawAnimatedPanes();
    // Dispatch the current modal overlay to its draw fn (each wrefreshes itself).
    void drawOverlay();
    // Absolute path of browser entry idx, respecting the browser mode (favs/
    // recent entries are already absolute; normal-dir entries join current_dir_).
    // "" for pseudo-entries ("..", "[Drives]", ...) and drive/radio modes.
    std::string browserEntryPath(int idx) const;

    // ── The info pane's subject: ONE resolver, two readers (slice 10) ─────────
    //
    // Before this, drawTrackInfo and the 'e' tag-edit handler each computed the
    // subject with their own VERBATIM COPY of the same three-branch idx dance, and
    // neither looked at the browser at all except for the one [Podcasts] case wired
    // during the podcast campaign. So pressing 'i' on any browser row - a library
    // track, a search result, a [FAVs] entry, a plain file - showed whatever the
    // playlist cursor happened to be on. Two copies of one rule is the defect class
    // BrowserPins.h and PaneScroll.h both exist to end; this is the third.
    //
    // WHERE the subject came from is part of the answer, not a detail: tag editing
    // WRITES the file, so 'e' must refuse anything that did not come from the
    // playlist. Fixing the display without that gate would have made the pane show
    // one file while 'e' wrote another, which is worse than the bug it fixes.
    // Editing browser rows properly is LIB-S14.
    enum class InfoSource { None, Playlist, Podcast, Browser };
    struct InfoSubject {
        InfoSource  source = InfoSource::None;
        std::string path;
        std::string display_title;
        int         duration_sec = 0;
    };
    InfoSubject infoPaneSubject() const;
    // Does this browser row name a real FILE? A section pin, "..", "[Back]", an
    // artist/album/genre row and a directory all answer no - none of them has track
    // metadata to show.
    bool browserRowIsFile(int idx) const;
    // rec-cover-art: the radio-art machinery's identity/pickup/trigger halves,
    // extracted from refreshRadioArt so the recording wiring can drive the
    // SAME fetch path (same guard, caches, providers) with the pane closed.
    std::string radioSongIdentity(const std::string& np,
                                  std::string& artist, std::string& title);
    void radioArtPickup(const std::string& song_key);
    void radioArtKick(const std::string& artist, const std::string& title,
                      const std::string& song_key);
    void radioArtFloor(const std::string& song_key);   // radio-art-refresh-fix: the
                                                       // empty-key reset BOTH drivers share
    void handleMBSearchInput(int ch);
    void drawProgress();
    void drawCmdLine();
    void drawGotoBar();   // inline path input at cmdline row

    void handleInput(int ch);
    void handleTagEditInput(int ch);
    void handleGotoInput(int ch);   // input handler when goto bar is active
    void toggleFocus();
    void navigateDown();
    void navigateUp();
    // Page / Home / End for the focused list pane (playlist or browser).
    //
    // CURSOR MOVEMENT ONLY. Both panes reconcile scroll at DRAW TIME - the playlist
    // since slice 5, the browser since library slice 9 - so every one of these just
    // moves a cursor and lets the next draw reveal it.
    //
    // Per-handler scroll math is the defect slice 9 removed, and slice 12 deleted the
    // last six copies of it. It is not a second way of doing the same thing: for a
    // single-step move the inline `++dir_scroll_` and the helper's
    // `cursor - visible + 1` compute the SAME value. Writing it here as well as there
    // is what let paths exist that nobody remembered to write it into. Do not add it back.
    void navigatePage(int dir);          // +1 = PgDn, -1 = PgUp; page = visible-1
    void navigateHomeEnd(bool to_end);   // false = Home (row 0), true = End (last)
    void activateSelection();

    Pane      focus_           = Pane::DirBrowser;
    RightPane right_pane_      = RightPane::Playlist;
    RightPane prev_right_pane_ = RightPane::Playlist;
    // Awesome mode: a permanent full-width Spectrum strip below the panes,
    // toggled with 'v' (default on). Classic mode ignores this and keeps its
    // RightPane::Visualizer overlay instead. The strip is only actually created
    // (win_viz_ non-null in Awesome) when this is on AND the terminal is tall
    // enough; vizStripShown() is the live "is the strip on screen" test.
    bool awesome_viz_strip_ = true;
    bool vizStripShown() const;   // Awesome + strip actually on screen (win_viz_ != null)
    bool running_       = false;
    std::atomic<bool> redraw_needed_ { true };
    // wingui move-drag: WM_MOVING (app-side subclass) only RAISES this. The paint
    // happens on the loop/paint-tick side, and never touches geometry.
    std::atomic<bool> live_move_pending_ { false };
    int  help_scroll_   = 0;   // scroll position in help pane
    void resizeWindows();
    // Repaints the animated subset for a raised WM_MOVING. Throttled, and
    // structurally incapable of calling resizeWindows() - a move has no geometry
    // change. Unlike a resize, a move has no synchronous rebuild to piggyback on.
    void servicePendingMove();

    // Time display mode
    bool show_remaining_ = false;
    bool show_clock_     = false;
    bool show_hidden_    = false;
    // iHeart deep-analysis capture toggle (Ctrl+A). Host-tracked since slice c:
    // IHeartDeepLog moved into the streaming plugin, so the state is pushed across
    // the ABI (audio_.setDeepLog) rather than read back from the plugin. Diagnostic,
    // not persisted.
    bool deeplog_on_     = false;
    int  sleep_minutes_  = 0;   // 0 = disabled
    std::chrono::steady_clock::time_point sleep_start_;  // show hidden (dot) files in browser   // show wall clock in title bar

    // Dir browser
    enum class BrowserSort { Name, Modified, Size };
    BrowserSort  browser_sort_ = BrowserSort::Name;
    std::string              current_dir_;
    std::vector<std::string> dir_entries_;
    std::vector<std::string> dir_display_;
    int dir_scroll_ = 0;
    int dir_cursor_ = 0;

    // Playlist
    int pl_scroll_ = 0;
    int pl_cursor_ = 0;
    PlayCount play_count_;                    // when a listen begins, for counts and toasts
    // Queue-aware preload (XF C3), UI-thread-only mirrors for NextArm.h's
    // reconcile: the last path handed to preloadNext, and the failure latch.
    // Never read back from AudioManager - next_path_ is audio-thread-mutated.
    std::string armed_next_;
    std::string failed_next_;
    // Last nowPlayingRow() seen by the run-loop follow-sync (-1 = none). The
    // F3 cursor snap triggers on a CHANGE in this, not in playlist_.current():
    // starting a stream never moves current(), so song->radio / CD->radio were
    // invisible to a current()-gated snap. -1 resets when nothing is playing.
    int last_now_playing_row_ = -1;

    // The playlist row currently PLAYING, stream-aware - unlike playlist_.current(),
    // which is a raw index and goes stale in stream mode (audio_.currentTrack() still
    // holds the last file; a queue-launched station has no row at all). Returns
    // nullopt when nothing plays, when stopped, or when the playing stream matches no
    // row (queue-launched station - it shows on the now-playing line, lights no row).
    // This is the canonical "which row is lit" test; drawPlaylist() and the info/tag
    // panes route through it. It deliberately does NOT replace current(); current()
    // keeps its index-identity meaning for seek-stamp and auto-advance. See lessons.md.
    std::optional<std::size_t> nowPlayingRow() const;

    // The TrackInfo to display for the playing item, or nullptr in stream mode (a
    // stream has no TrackInfo; callers show stream metadata separately). File/CD only.
    const TrackInfo* nowPlayingTrack() const;

    // The single owner of each pane's scroll/cursor relationship: clamp the cursor
    // into range, scroll the minimum needed to bring it inside the visible window,
    // and never leave the view past the end of the list. Both are wrappers over
    // panescroll::ensureVisible (PaneScroll.h) - ONE rule, so the two panes cannot
    // disagree. Each is enforced once at the top of its pane's draw; every path that
    // moves a cursor just lets the next draw reveal it. Idempotent. See lessons.md -
    // do NOT reintroduce per-handler "if cursor < scroll then nudge" math.
    void ensurePlaylistCursorVisible();   // enforced at the top of drawPlaylist()
    void ensureDirCursorVisible();        // enforced at the top of drawDirBrowser()
    std::string browserSectionLabel() const;   // display-only: names the current browser list
                                               // (dir leaf / feed title / section) for messages

    // Screen dims
    int screen_rows_ = 0;
    int screen_cols_ = 0;

    // Visualizer
    static constexpr int VIZ_BINS = 64;   // finer spectrum: fills a wide strip with
                                          // thin bars (bin cost is integration, not DFT)
    std::array<float, VIZ_BINS> viz_bars_     {};
    std::array<float, VIZ_BINS> viz_smoothed_ {};
    // Slice C: real radix-2 FFT replaces the stride-4 DFT that aliased
    // everything above ~sr/8 (~5.5 kHz) - the top ~10 bars were noise-derived.
    // Members, not locals: tables/scratch precomputed once, magnitude() is
    // allocation-free (per-frame hot path). Proven by tests/viz_fft_test.cpp.
    VizFFT<AudioManager::VIZ_BUF_SIZE> viz_fft_;
    std::array<float, AudioManager::VIZ_BUF_SIZE / 2> viz_fft_mag_ {};
    // Coupled per-band peak normalization (viz-normalize A+B). MEMBERS with slow
    // decay persisting across calls - the bug this replaced was a loop-scope
    // `static float peak_mag` acting as one global AGC shared by all 64 bands,
    // so every band normalized against the bass peak and the top pinned low.
    std::array<float, VIZ_BINS> viz_peak_ {};   // per-band rolling peak
    float viz_global_peak_ = 0.001f;            // global rolling peak (coupling floor)
    void computeVizBins();

    // Input bar state (goto dir / save M3U / load M3U)
    // LibrarySearch (slice 7) is the ONE mode that applies on every keystroke rather
    // than on Enter, because it narrows a list instead of submitting a request. The
    // difference is one hook at handleGotoInput's single exit point.
    enum class InputMode { Goto, SaveM3U, LoadM3U, StreamURL, StreamName, RadioSearch, LastfmKey, LastfmSecret, ListenBrainzToken, PlaylistSearch, RecDir, RecOffset, PodcastAddUrl, PodcastIndexSearch, PodcastIndexKey, PodcastIndexSecret, LibrarySearch, PlaylistName };
    bool        goto_active_  = false;
    InputMode   input_mode_   = InputMode::Goto;
    std::string goto_input_;
    std::string pending_stream_url_;   // URL stashed between the Ctrl+U URL prompt and its name prompt
    int         goto_cursor_  = 0;
    // Tab-completion state
    std::vector<std::string> tab_matches_;
    int                      tab_idx_   = -1;
    std::string              tab_prefix_;

    void gotoOpen();
    void openInputBar(InputMode mode, const std::string& initial = "");
    // Name-aware station label: "RADIO: <stored name>" if Config has one for this
    // URL, else the URL-derived label. Single source of truth for [Radio]/playlist
    // station labels so persisted names show everywhere.
    std::string stationLabel(const std::string& url) const;
    void gotoClose(bool commit);
    void gotoTabComplete();
    std::vector<std::string> gotoGetMatches(const std::string& partial) const;

    PlaylistManager& playlist_;        // the list that PLAYS; what is on screen is viewed(), or shown()
    Playlists&       lists_;
    AudioManager&    audio_;
    DigiConfig&      config_;

    // Lyrics
    LrcData     lrc_;
    std::string lrc_loaded_path_;  // track path the LRC was loaded for

    // Bookmark popup state
    int bookmark_cursor_ = 0;
    int chapter_cursor_  = 0;

    // Device picker state
    struct DeviceEntry { std::string name; ma_device_id id; };
    std::vector<DeviceEntry> device_list_;
    int device_cursor_ = 0;

    // EQ state
    int         eq_cursor_       = 0;
    std::string eq_preset_name_  = "";
    int         q_cursor_        = 0;

    // Tag edit state (info pane)
    bool        tag_edit_mode_   = false;
    int         tag_edit_field_  = 0;
    int         tag_edit_cursor_ = 0;       // byte offset into the field
    std::string tag_edit_values_[5];
    std::string tag_edit_path_;
    textin::Decoder text_keys_;             // getch() values -> typed characters

    // Whether a playlist row's tags can be edited, and why not if not. One source of
    // truth shared by the 'e' entry guard and saveTagEdits's reasoning about locking.
    enum class TagEditability { Editable, PlayingLocked, NotAFile, Empty };
    TagEditability tagEditability(const std::string& path) const;

    // Track info cache - avoids TagLib re-read on every drawTrackInfo call
    std::string info_cached_path_;
    TrackInfo   info_cached_track_;

    // Cover art in the Info pane (half-block cells). Rendered + colour-allocated
    // once per (track, art-box size), cached and blitted each frame. See
    // refreshInfoArt / drawArt in UIManager.cpp.
    std::string        info_art_key_;    // "<path>|<cols>x<rows>" the COMMITTED art reflects
    cover::Rendered    info_art_;        // decoded half-block grid (info_art_.ok gates drawing)
    // The curses pair table is global. Only one art image's colours can occupy
    // slots kArtColourBase.. / pairs kArtPairBase.. at a time, so exactly one
    // variable may hold those indices - and it must record whose they are. Shared
    // by info (file) and radio art: whichever the Info pane is drawing owns it,
    // reallocated at the blit when the key changes (see drawTrackInfo).
    std::string        art_pairs_key_;   // render key whose colours currently occupy the table
    std::vector<short> art_pairs_;       // pair index per cell, parallel to the owning grid
    void refreshInfoArt(const std::string& path, int box_cols, int box_rows);
    bool allocArtColorPairs(const cover::Rendered& art, std::vector<short>& out_pairs);
    // The ONE place a rendered grid reaches the screen. Owns the shared pair
    // table's key protocol so the Info pane, the confirm modal and the art
    // picker cannot each invent their own.
    void drawArtGrid(WINDOW* w, const cover::Rendered& art, int y, int x,
                     const std::string& key);

    // Async local-file cover decode: the file read (TagLib) + stb decode run on a
    // worker so drawTrackInfo NEVER blocks the UI thread (a synchronous decode
    // stalled input on Linux, where the draw loop repaints frequently - a quick
    // 'e'/Esc around a stall felt dropped). Colour-pair allocation stays on the UI
    // thread (curses palette). A small MRU cache of recent (path|box) decodes keeps
    // tag-edit toggles and track re-visits instant (no re-decode, no re-read).
    std::thread          info_art_thread_;
    std::atomic<bool>    info_art_active_{false};   // decode worker in flight
    std::atomic<bool>    info_art_done_{false};     // decoded grid ready for pickup
    std::mutex           info_art_mtx_;
    std::string          info_art_want_key_;        // "path|box" the worker decodes for (guarded)
    cover::Rendered      info_art_result_;          // decoded grid from the worker (guarded)
    struct ArtCacheEntry { std::string key; cover::Rendered art; };
    std::vector<ArtCacheEntry> info_art_cache_;     // small MRU cache (FIFO-evicted)
    static constexpr std::size_t kInfoArtCacheMax = 6;
    void startInfoArtDecode(const std::string& path, const std::string& key,
                            int box_cols, int box_rows);
    void commitInfoArt(const std::string& key, const cover::Rendered& r);   // UI thread: alloc + show
    const cover::Rendered* artCacheGet(const std::string& key);
    void artCachePut(const std::string& key, const cover::Rendered& r);

    // ── Radio cover art (Info pane) ───────────────────────────────────────────
    // Live-stream art shadows the Discord committed-song decision: on a committed
    // radio track-change, resolve a cover URL (the station-supplied iHeart cover
    // if any, else a urlBySong lookup) off the UI thread, GET the bytes, and
    // half-block render them into the SAME Info-pane art box as local files. No
    // confident match => the bundled RE-MOCT logo floor (its own cache key so it
    // never thrashes against real covers). Best-effort/decorative: a slow fetch
    // shows the logo now and fills the cover when it lands (never stalls the UI).
    std::thread          radio_art_thread_;
    std::atomic<bool>    radio_art_active_{false};   // fetch worker in flight
    std::atomic<bool>    radio_art_done_{false};     // bytes ready for pickup
    std::mutex           radio_art_mtx_;
    std::string          radio_art_want_key_;        // "artist\ttitle" the worker fetches for (guarded)
    std::vector<uint8_t> radio_art_result_;          // downloaded image bytes (guarded; {} => no match)
    bool                 radio_fetch_station_ = false; // worker used the station URL (skip neg-cache on miss)
    // Bytes cache (one committed song): avoids re-GET on rotation-return and on box resize.
    std::string          radio_bytes_key_;           // song key the bytes belong to ("" = none/floor)
    std::vector<uint8_t> radio_bytes_;               // cached cover bytes ({} + resolved => logo floor)
    bool                 radio_bytes_resolved_ = false; // fetch finished for radio_bytes_key_
    std::string          radio_last_station_art_;    // station art URL a resolution was based on
    // Decoded-block cache (keyed on song + box + logo-vs-cover), parallel to info_art_.
    std::string          radio_render_key_;
    cover::Rendered      radio_art_;      // pair indices live in the shared art_pairs_ (see above)
    // Bundled RE-MOCT logo, decoded once and reused as the floor (own cache key).
    std::vector<uint8_t> logo_bytes_;                // loaded lazily from remoct_logo.jpg
    bool                 logo_load_tried_ = false;
    void refreshRadioArt(int box_cols, int box_rows);              // UI thread: resolve/fetch/decode
    void startRadioArtFetch(const std::string& artist, const std::string& title,
                            const std::string& station_art);       // spawn the off-UI fetch worker
    const std::vector<uint8_t>& logoBytes();                       // lazy-load the bundled logo bytes

    // ── The CD beside the playlist (CdDeck.h) ────────────────────────────────
    // The deck has the disc, its list and whose turn it is. Here is only what is seen:
    // the playlist area shows the playlist or the loaded disc (F4), and each has a
    // cursor and a scroll position of its own. pl_cursor_ and pl_scroll_ belong to the
    // list on screen, the parked pair to the other one.
    CdDeck&     deck_;
    bool        cd_view_       = false;
    int         parked_cursor_ = 0;
    int         parked_scroll_ = 0;
    bool session_told_ = false;          // the hint that Space goes back was shown
    bool        cd_was_playing_ = false;
    std::string rip_drive_;                       // the drive a rip reads from
    // The list on screen. For everything that belongs to the cursor.
    PlaylistManager&       shown()       { return cd_view_ ? deck_.rows() : viewed(); }
    const PlaylistManager& shown() const { return cd_view_ ? std::as_const(deck_).rows() : viewed(); }
    const std::string&     cdDrive() const { return deck_.disc().drive; }   // "" = no disc is loaded
    int         cdTrackCount() const { return (int)deck_.disc().tracks.size(); }
    void        setCdView(bool on);

    // ── Several playlists (Playlists.h) ──────────────────────────────────────
    // The playlist area shows one of them; another one may be playing. What belongs to the
    // cursor, and every change of the rows, is for the one on screen; next, previous and
    // the end of a track are for the one that plays. The other lists' cursors and scroll
    // positions wait in places_.
    int         viewed_ = 1;
    std::map<int, std::pair<int, int>> places_;
    PlaylistManager&       viewed()       { return lists_.rows(viewed_); }
    const PlaylistManager& viewed() const { return std::as_const(lists_).rows(viewed_); }
    void        showList(int id);
    void        cycleList(int step);
    void        playViewed();                     // the list on screen becomes the playing one
    void        transportList();                  // ... if nothing plays
    int         lists_cursor_ = 0;                // the manager (#)
    int         lists_delete_ = 0;                // asked: delete this one?
    enum class NameFor { New, Rename, Copy };
    NameFor     lists_name_for_ = NameFor::New;
    int         lists_name_id_  = 0;
    void        openPlaylists();
    void        drawPlaylists();
    void        handlePlaylistsInput(int ch);
    // Move the cursor of the playing list, whatever is on screen.
    void        setPlaylistCursor(int row);
    // In the CD view: say that this key works on the playlist. True: said, do nothing.
    bool        refuseInCdView();
    void        onDiscChanged();                  // from the deck
    void        forgetRelease();                  // everything known of the disc by lookup
    cdid::Note  cdNoteFor(int track) const;
    std::string cdRowTitle(int track) const;      // what the disc's row says
    std::string cdLabel() const;                  // drive and album, for headers
    std::vector<std::string> opticalDrives() const;
    static std::string opticalSpec(const std::string& drive_entry);   // "" = no optical drive
    // Play a path from wherever it comes and say why if it does not.
    bool        playPath(const std::string& path);
    bool        playDiscRow(std::size_t row);
    bool        sayCdStart(CdDeck::Start s, const std::string& path);
    bool        transportIsDisc();                // do next and previous mean the disc?
    void        resumeSession();
    // Is the loaded disc there, for a lookup or a rip? Says so if not.
    bool        discThere();
    // `a`: which tracks go to the playlist, or the whole playlist for this disc.
    bool        cd_add_sure_ = false;             // the second question
    std::vector<int> cdMarkedTracks() const;
    int         cdCursorTrack() const;            // -1 = the cursor is on no row of the disc
    void        openCdAdd();
    void        drawCdAdd();
    void        handleCdAddInput(int ch);
    void        addCdTracks(const std::vector<int>& tracks);
    // After a rip: ripped files in the place of the same tracks in the playlist.
    struct CdSwap { std::string entry, file, title; bool chosen = false; };
    std::vector<CdSwap> cd_swap_;
    std::string cd_swap_note_;                    // what is not in the list, and why
    int         cd_swap_cursor_ = 0;
    int         cd_swap_scroll_ = 0;
    bool        rip_was_active_ = false;
    std::string rip_disc_id_;                     // the disc that is being ripped
    std::vector<CDTrack> rip_tracks_;
    int         rip_hidden_sec_ = 0;
    void        offerRippedFiles();
    void        drawCdReplace();
    void        handleCdReplaceInput(int ch);

    // Focus-aware search (\): pick-to-jump, deliberately NOT a filter. The results
    // overlay lists matches; picking one moves the ACTIVE pane's cursor to the row's
    // REAL index and closes - the list is never narrowed or reordered, so there is
    // no display-index/real-index duality (the proxy-vs-direct bug class the three
    // cursor bugs came from). Matching is a case-insensitive substring over the row's
    // display text. search_source_ (set from focus_ at \-time) selects the source:
    //   Playlist -> playlist_ / pl_cursor_ / jumpToPlaylistIndex
    //   Browser  -> dir_display_ / dir_cursor_ / jumpToBrowserIndex (all sub-modes)
    // search_labels_ stores each match's display string as it was at search time; the
    // pick UI compares it to the live row on draw and on Enter (validate-on-use), so a
    // list rebuilt underneath the overlay (dir poll, async feed load, anything) closes
    // it rather than ever jumping to a stale row. Immune to which/how-many rebuild
    // sites exist - no invalidate-on-change wiring needed.
    std::vector<std::size_t> search_results_;   // indices into the active source
    std::vector<std::string> search_labels_;    // matched display text, parallel to results
    SearchSource search_source_ = SearchSource::Playlist;
    int         search_cursor_ = 0;             // cursor within search_results_
    std::string search_query_;                  // shown in the results header
    void drawSearchResults();
    void jumpToPlaylistIndex(std::size_t idx);
    void jumpToBrowserIndex(std::size_t idx);   // browser twin: keeps focus on DirBrowser

    // Shift+E in [Drives]: eject the highlighted CD drive. Stops + fully unloads
    // first when it's the loaded disc (slice-3 teardown, incl. the media-removal
    // unlock on close); a drive RE-MOCT never loaded gets a bare seam handle just
    // to send the eject. Refuses while a rip is active on the loaded disc.
    void ejectDrive(const std::string& drive_entry);

    // Drive entries (as listed in dir_entries_, e.g. "F:\" / "/dev/sr0") that are
    // CD drives with media PRESENT AT ENUMERATION TIME. Computed once per
    // enterDriveList() (entry / F12) - never polled (probe B2: repeated media
    // checks spin an idle drive up audibly). Insert a disc while sitting in
    // [Drives] and the eject hint appears only after F12 - by design.
    std::vector<std::string> cd_drives_with_media_;
    bool driveHasMedia(const std::string& entry) const {
        return std::find(cd_drives_with_media_.begin(),
                         cd_drives_with_media_.end(), entry)
               != cd_drives_with_media_.end();
    }
    MBLookup    mb_lookup_;
    std::atomic<bool> mb_fetching_ { false };
    int         mb_attempt_shown_ = 0;   // UI thread only
    std::string mb_error_;    // protected by mb_mutex_
    MBRelease   mb_release_;  // cached full release for ripping, protected by mb_mutex_
    std::mutex  mb_mutex_;
    // Set true by a worker callback once mb_release_ is cached; the run loop then
    // applies the track titles to playlist_ on the UI thread. playlist_ must only
    // ever be touched by the UI thread (its entries_ vector is unsynchronised),
    // so worker callbacks never call playlist_ methods directly.
    std::atomic<bool> mb_titles_pending_ { false };
    std::string       mb_disc_id_;   // the loaded disc, for the lookup workers: under mb_mutex_
    // Under mb_mutex_, first thing in a worker's callback: the answer to a question about a
    // disc that is not the loaded one any more. It is dropped.
    bool lateAnswer(const std::string& asked_for) {
        if (asked_for == mb_disc_id_) return false;
        mb_fetching_.store(false);
        mb_search_.searching = false;
        return true;
    }
    // Returns the pick it applied, so the run loop can open the medium stage
    // when the disc was assumed rather than determined. Computing it twice would
    // be two chances to disagree.
    DiscPick applyReleaseTitles(const MBRelease& rel);   // UI thread only

    // ── The identity the ROWS were titled from ───────────────────────────────
    // RAW artist/title/album, keyed by CD track number, written by
    // applyReleaseTitles at the moment it resolves a medium and titles the
    // playlist from it. The scrobbler, the OS media card and Discord read THIS
    // instead of resolving a medium of their own.
    //
    // There used to be a fifth resolution site: updateScrobbler() called
    // pickDiscForTrackCount directly. It missed the user's disc override (so a
    // chosen disc 2 scrobbled disc 1's track), and - worse - it paired a STALE
    // release with a LIVE playlist row count. That pairing does not fail, it
    // SUCCEEDS WRONGLY: it finds whichever medium of the old release happens to
    // have the new disc's track count. A 10-row playlist against a stale
    // 7-medium release resolved medium 7 and scrobbled a track by a composer who
    // is on no other disc of the set.
    //
    // Binding the identity to the ROWS closes both, because the rows are rebuilt
    // on every disc open. Empty means "we do not know what this is", and nothing
    // outbound may be sent from a guess.
    struct CdIdentity { std::string title, artist, album; };
    std::map<int, CdIdentity> cd_identity_;   // key = CD track number (0 = hidden)

    // Was the medium these identities came from ASSUMED rather than determined?
    // Recorded from the very DiscPick that built them, so it cannot drift from
    // what the screen is warning about, and it is already false once the user
    // has chosen a medium (DiscPick::user clears ambiguous()).
    //
    // A display guess is fine - it is visible, it carries a red warning, and it
    // is gone on the next track. A SCROBBLE IS PERMANENT. So this suppresses
    // Last.fm and ListenBrainz only; the media card and Discord still publish,
    // because blanking them while the screen shows a title would be the worse
    // lie and they correct themselves on the next track.
    //
    // Single-disc releases are never ambiguous, and neither is a unique
    // track-count match, so the ordinary case cannot be blocked by this.
    bool cd_identity_assumed_ = false;
    // The CD track this was last announced for: once per TRACK, not per tick.
    int  scrob_assumed_said_for_ = -1;
    // UI thread only, like the rows it describes.
    void clearCdIdentity() {
        cd_identity_.clear();
        cd_identity_assumed_    = false;
        scrob_assumed_said_for_ = -1;
    }

    // ── The release / medium picker (^R), two stages in one overlay ──────────
    // Stage 0 chooses between the releases a disc ID resolves to; stage 1
    // chooses the medium when the chosen release cannot resolve one by track
    // count. Each stage is skipped when it has nothing to ask: one candidate
    // skips stage 0, an unambiguous release skips stage 1. Mellon Collie's
    // disc 2 is the case that needs both.
    struct MBPickState {
        int  stage  = 0;                  // 0 = release list, 1 = medium list
        int  cursor = 0;
        int  n_physical = 0;              // the disc's audio track count
        std::vector<MBRelease> cands;     // stage 0 rows (guarded by mb_mutex_)
        MBRelease chosen;                 // stage 1's release
        std::string note;                 // truncation notice, or ""
    } mb_pick_;
    WINDOW* mb_pick_win_ = nullptr;       // cached modal window
    // Set by a worker callback, drained by the run loop: overlays are UI-thread
    // state and a worker must never open one directly (the mb_search_close_
    // pending_ pattern, which exists for exactly this reason).
    std::atomic<bool> mb_pick_open_pending_ { false };
    // The medium stage is OWED. UI-thread only, and a flag rather than an
    // immediate open because the screen is not always free on the tick the
    // need is discovered - a ^F pick closes its own modal in a later block of
    // the same pass. It survives until the screen frees up.
    bool mb_medium_pending_ = false;
    void drawMBPick();
    void handleMBPickInput(int ch);
    // cursor_disc preselects a medium (1-based); 1 = today's silent fallback,
    // which is what the forward flow wants. A re-open passes the disc in force.
    void openMediumStage(const MBRelease& rel, int n_physical, int cursor_disc = 1);
    void applyChosenRelease(const MBRelease& rel);   // UI thread only
    // Adopt a release, dropping a medium chosen for a DIFFERENT one. Caller
    // holds mb_mutex_. One rule in one place: every path that swaps the
    // release used to clear the override unconditionally, which meant a repeat
    // ^R returning the SAME release threw away the disc the user had chosen.
    void adoptReleaseLocked(const MBRelease& rel);

    // ── Which disc this release was adopted FOR ──────────────────────────────
    // The MusicBrainz disc ID of whatever was in the drive when the release was
    // taken, stamped by adoptReleaseLocked. Guarded by mb_mutex_.
    //
    // The question is NOT "does this release describe this disc" - that is
    // unanswerable for a ^F pick, where choosing something outside the disc-ID
    // candidate list is the whole point and a mismatch is the expected state.
    // The question is "was this release adopted for THIS disc", which is always
    // answerable and needs no special case for how it was chosen.
    //
    // Empty means it was adopted with no disc loaded (^F works with an empty
    // tray), which no disc can claim: a search done before inserting a disc must
    // not end up tagging whatever turns up.
    std::string mb_release_disc_id_;
    // Called when the loaded disc changes. Drops the release cluster when the
    // disc is not the one it was adopted for, and says so.
    void dropReleaseIfDiscChanged();
    // Where the picker returns when it closes. The art picker already had to
    // solve this (it closes back to RipConfirm); the release picker closing to
    // None would dump the user off the confirm screen, which is the screen the
    // whole point was to stay on.
    UIOverlay mb_pick_return_ = UIOverlay::None;
    // `return_to` is also the ORIGIN: the never-stack-modals guard is relaxed for
    // exactly that overlay and nothing else, so a picker still cannot open over a
    // picker.
    void reopenPicker(UIOverlay return_to = UIOverlay::None);

    // ── Cover art: see it before ripping, change only it ────────────────────
    // The complaint was that RE-MOCT took the automatic cover with no way to
    // review it. The release picker turned out to fix most of that - the wrong
    // art was usually a symptom of the wrong release - so this is the refinement
    // for when the release is RIGHT and a different image inside it is wanted,
    // which is the box-set case.
    //
    // `rip_art_bytes_` is the art in force: the automatic front until somebody
    // chooses otherwise. It is what gets embedded and written to folder.jpg, so
    // one choice changes both and they cannot disagree.
    std::vector<std::uint8_t> rip_art_bytes_;
    std::string               rip_art_label_;   // what the confirm modal calls it
    cover::Rendered           rip_art_render_;  // the modal's preview grid
    std::string               rip_art_key_;     // mbid|cols|rows already rendered
    std::atomic<bool>         rip_art_active_ { false };
    std::atomic<bool>         rip_art_done_   { false };
    std::mutex                rip_art_mtx_;
    std::vector<std::uint8_t> rip_art_result_;  // handed back by the worker
    std::thread               rip_art_thread_;
    void startRipArtFetch(const std::string& mbid, int box_cols, int box_rows);
    void refreshRipArt(const std::string& mbid, int box_cols, int box_rows);

    // The picker itself. Rows lead with the COMMENT because it is the only field
    // that discriminates - `types` says "Medium" nineteen times on the measured
    // release, and there are no dimensions in the index at all.
    //
    // TWO ROW SOURCES, NEVER BOTH AT ONCE. `images` is the Cover Art Archive
    // listing; `texts` is the iTunes/Deezer fallback, filled only when the
    // archive had nothing to list (no MBID at all, or an MB release with no CAA
    // entry) - which is the same condition the ripper's own fallback runs on, so
    // the picker and the rip agree about which source is in play. That mutual
    // exclusion is why the two row LAYOUTS can differ without either looking
    // broken: a CAA row leads with the uploader's comment, a text row is the
    // candidate row Dos already reads in ^F and ^R.
    struct ArtPickState {
        std::vector<CoverArt::CaaImage>  images;
        std::vector<art::Candidate>      texts;
        int         disc_tracks = 0;          // the disc's OWN count, for the header
        int         cursor  = 0;
        bool        loading = false;
        std::string note;                     // "" or why the list is empty
        int         preview_for = -1;         // row the preview belongs to
        cover::Rendered preview;
        int  rows() const {
            return images.empty() ? (int)texts.size() : (int)images.size();
        }
        // The 250px preview URL for a row, whichever source it came from. All
        // three services publish that size, so the preview pane is identical.
        std::string thumbUrl(int i) const {
            if (i < 0 || i >= rows()) return {};
            return images.empty() ? texts[(std::size_t)i].thumb_url
                                  : images[(std::size_t)i].thumb_url;
        }
        // Stable per-row key for the art-grid cache.
        std::string rowKey(int i) const {
            if (i < 0 || i >= rows()) return {};
            return images.empty() ? ("txt|" + texts[(std::size_t)i].source + "|"
                                     + texts[(std::size_t)i].image_url)
                                  : images[(std::size_t)i].id;
        }
    } art_pick_;
    WINDOW*           art_pick_win_ = nullptr;
    std::atomic<bool> art_index_done_  { false };
    std::atomic<bool> art_thumb_done_  { false };
    std::mutex        art_pick_mtx_;
    std::vector<CoverArt::CaaImage> art_index_result_;
    std::vector<art::Candidate>     art_text_result_;
    cover::Rendered   art_thumb_result_;
    int               art_thumb_row_ = -1;    // row the in-flight thumb is for
    int               art_thumb_want_ = -1;   // row the cursor has settled on
    int               art_thumb_settle_ = 0;  // debounce ticks
    std::thread       art_index_thread_;
    std::thread       art_thumb_thread_;
    void openArtPicker();
    void drawArtPick();
    void handleArtPickInput(int ch);
    void serviceArtPicker();                  // run-loop drain: index + thumbs

    // The medium a PERSON chose, 0 = nobody has. Guarded by mb_mutex_ and
    // cleared wherever mb_release_ is: it describes the disc in the drive, so a
    // stale value surviving an eject would mislabel the next one.
    int mb_disc_override_ = 0;
    // The pick every consumer should use: the track-count result, with the
    // user's choice applied when there is one. One place, so the three sites
    // that ask cannot answer differently.
    DiscPick resolvedPick(const MBRelease& rel, int n_physical) const;

    // ── MusicBrainz manual search modal (Ctrl+F) ──────────────────────────────
    struct MBSearchState {
        int  field        = 0;   // 0=artist 1=album 2=results
        std::string artist_buf;
        std::string album_buf;
        int  artist_cursor = 0;
        int  album_cursor  = 0;
        std::vector<MBSearchResult> results;
        int  list_cursor   = 0;
        bool searching     = false;
        std::string status_msg;
    } mb_search_;
    std::string       mb_status_;
    int               mb_status_ticks_ = 0;
    static constexpr int MB_STATUS_LIFETIME = 62;
    std::atomic<bool> mb_search_close_pending_ { false };
    WINDOW*           mb_search_win_ = nullptr;  // cached modal window

    CDRipper    cd_ripper_;
    UIOverlay   ui_overlay_    = UIOverlay::None;
    UIOverlay   overlay_drawn_ = UIOverlay::None;   // last overlay actually rendered; the
                                                    // None-transition triggers repaintAfterOverlay()
    // Session rip-format selection (rip-format-select): seeded ONCE from
    // config_.rip_formats in the ctor, toggled by the modal's digit keys,
    // NEVER written back to config (the conf key is the default only).
    // Deliberately not reset on eject - user preference, not disc data.
    std::vector<RipFormat> rip_sel_;
    // encoder-bitrate-mode: the `>` row-focus cursor for the per-row quality
    // editor (Up/Down move it, Left/Right cycle the focused row's axis, [M]
    // flips its mode). Session state, seeded to 0; the rip modal focuses over
    // kRipFormats, the [Rec] panel over its 3 rows (Opus/Mp3/Copy).
    int rip_focus_ = 0;
    int rec_focus_ = 0;
    // convert-core: the marked-file set (path-keyed, survives re-sort/refresh/
    // dir-change), the batch convert engine, and the convert overlay state.
    MarkSet    marked_;
    // CD-S3: which CD tracks to rip, keyed on the SYNTHETIC PLAYLIST PATH
    // ("G:CD Track 05") so it survives activateDrive's clear-and-repopulate.
    // EMPTY MEANS ALL, mirroring CDRipper::start's selected_toc contract - a user
    // who never marks gets today's whole-disc rip with no new state, and
    // unmarking the last track returns to ripping everything, not to ripping
    // nothing. A SEPARATE INSTANCE from marked_: that one is the convert domain's,
    // and convertSupportedInput denies isCDTrackPath, so a CD row can never be in
    // it. Same type, different set. Cleared on media change - the paths are
    // disc-INDEPENDENT, so a stale one would silently select a track on a disc the
    // user never saw.
    MarkSet    cd_sel_;
    ConvertJob convert_job_;
    int        convert_scope_ = 0;             // 1 file, 2 folder, 3 marked, 4 pane, 5 playlist file
    std::string convert_pl_file_;              // [5]: the focused playlist file whose entries transcode
    // Shift+S reformat popup (PlaylistFormat overlay): the focused playlist file to
    // re-serialize into another container, and the format-row cursor.
    std::string plexp_src_;                    // focused playlist file under the S popup
    int         plexp_focus_ = 0;              // format focus: 0 m3u8 / 1 pls / 2 xspf
    std::string convert_src_dir_;              // folder scope: the dir to enumerate
    std::string convert_single_;               // file scope: the one source path
    RipFormat  convert_fmt_ = RipFormat::Flac; // single-select output format
    int        convert_focus_ = 0;             // ConvertConfirm row cursor
    // Stream-record R2: the [Rec] panel's SETTINGS (session state seeded from
    // config, like rip_sel_ - config is load-once, the panel never writes
    // back). Lifecycle state (recording/elapsed/cuts/dropped) is deliberately
    // NOT mirrored here - every render reads the recorder's own atomic
    // accessors, so panel/badge and engine can never drift.
    RipFormat   rec_fmt_      = RipFormat::Opus;   // single-select: Opus | Mp3
    bool        rec_copy_     = false;             // 3rd radio: Copy (as broadcast,
                                                   // no re-encode); wins over rec_fmt_
    bool        rec_split_on_ = true;              // split on title change
    bool        rec_was_on_   = false;             // to notice a recording that ended by itself
    std::string rec_dir_;                          // "" = recordingsDir() at start
    int         rec_offset_ms_ = 1200;             // split-trim hold (session, [T])
    bool        rec_ads_discard_ = false;          // ad-aware: [A] Save/Discard
    int         rec_panel_tick_ = 0;               // ~2 Hz live-state refresh
    std::string rec_art_pushed_key_;               // rec-cover-art: dedupe onArt pushes
    // batch-r128: the folder ReplayGain scan (worker-threaded engine) + the
    // ^O tag/force/cancel prompt state (the prompt text lives in rip_status_,
    // the app's de-facto status line; no new draw plumbing).
    GainScan    gain_scan_;
    bool        rgscan_prompt_ = false;
    std::string rgscan_dir_;
    // [REC] badge pulse: phase advanced ~every 0.64s by the tick loop while
    // recording; drawTitleBar overpaints the badge in red with the phase attr.
    int         rec_pulse_ = 0, rec_pulse_tick_ = 0;
    std::string rip_status_;   // shown in cmdline during/after rip
    int         rip_msg_ticks_ = 0;  // auto-clear counter
    // The ripper speaks from its own thread. What it says is laid down here and taken over
    // by the loop. A last word that names a problem is yellow and stays until a key is hit.
    std::mutex        rip_said_mutex_;
    std::string       rip_said_;
    bool              rip_said_problem_ = false;
    std::atomic<bool> rip_said_new_ { false };
    std::string       rip_problem_;       // that last word
    bool              rip_hold_ = false;
    void takeRipWords();
    void tellUnreadSectors();
    void tellDisplacedPlaylist();
    std::uint32_t cd_unread_said_ = 0, cd_unread_logged_ = 0;   // of the CD track that plays

    // [THEME:name] tag on the cwd line, shown on a theme switch (Ctrl+T / F8):
    // bold, then dimmed near the end, gone after ~10s. Counts ~80ms loop ticks
    // (kTickMs). Initialised past the timeout so it is hidden at startup.
    int         theme_tag_ticks_ = 125;

    // Cmdline status line (both platforms). On Linux it is also the toast echo
    // (KEPT past slice 5): a real notify-send toast renders on a desktop with a
    // notification daemon, but headless/no-daemon Linux (WSL2, CI, SSH) shows
    // nothing - so every showTrackToast message ALSO surfaces here for a few
    // seconds (otherwise toast-only flows like ^B "logged in as" / ^G "approve
    // in browser" look dead). Same shape as rip_status_/rip_msg_ticks_.
    // The iHeart mode confirms (Ctrl+K feed / F6 re-pin) set it DIRECTLY on both
    // platforms - they are in-place mode state, not a notification, so they never
    // go through the toast path - and draw in yellow (CP_MODE) via the flag below;
    // every other setter resets the flag so the next message goes back to the
    // normal status colour.
    std::string status_msg_;
    int         status_msg_ticks_ = 0;
    bool        status_msg_yellow_ = false;
    // CD-S3: a status line that should live ~2s instead of the usual ~5s, pinned
    // BY ITS TEXT rather than by a mutable timeout field. Thirteen sites set
    // status_msg_ and none of them would know to reset a timeout, so a field
    // would silently shorten whichever message happened to come next. Matching
    // the text instead means the short life belongs to this message and expires
    // with it: any other setter replaces status_msg_, the pin stops matching, and
    // the default applies again. Same idiom as podcast_fetch_pin_ above.
    std::string status_short_pin_;

    // Transient warning on the cmdline bar (both platforms), e.g. "stop playback
    // first to edit tags". Rendered red in drawCmdLine() and expired after ~5s in
    // the main loop - a persistent replacement for a one-shot paint the next
    // repaint would clobber before it could be read. Not a toast: a warning is an
    // in-place status, not a notification.
    std::string warn_msg_;
    int         warn_msg_ticks_ = 0;

    // Recently played virtual dir state
    bool in_recent_      = false;
    bool in_favs_        = false;
    bool in_radio_       = false;
    bool in_radio_search_ = false;       // showing radio-browser results in [Radio]
    bool in_books_       = false;        // showing the [Books] audiobook list
    // [Podcasts] two-level state, mirroring [Radio] + its in_radio_search_ sub-mode:
    //   in_podcasts_ && !in_podcast_feed_  -> level 1, subscribed feed list
    //   in_podcasts_ &&  in_podcast_feed_  -> level 2, one feed's episode list
    bool in_podcasts_    = false;
    bool in_podcast_feed_ = false;
    bool in_podcastindex_search_ = false;  // slice 6: showing Podcast Index results at level 1
    std::string podcast_feed_url_;       // the feed whose episodes are shown at level 2

    // ── [Library] (library slice 3) ─────────────────────────────────────────
    // ONE flag, because every exclusion chain in this file is a conjunction of
    // !in_X_ and a library section has to appear in them or it inherits
    // file-browser behaviour. The LEVELS are not flags: they live in the
    // library-only descriptor below, and slice 4 added depth by extending that
    // descriptor into libnav::State plus one populate switch, exactly as the hedge
    // promised - no in_library_album_ / in_library_track_ was ever needed.
    //
    // WHY THE EXCLUSION-CHAIN EDITS ARE CORRECTNESS WORK, NOT BOOKKEEPING: rows
    // here are ARTIST STRINGS FROM TAGS, and several existing sites build an
    // fs::path out of a dir_entries_ value. Tag text may be raw Latin-1, and an
    // fs::path built from invalid UTF-8 throws on Windows - site 2992 does it in
    // the DRAW LOOP, which is the slice-5 crash exactly. Every such site is
    // guarded with !in_library_.
    bool in_library_ = false;

    // ── A cue sheet opened in the browser ───────────────────────────────────
    // A cue sheet is a virtual album folder: Enter on a .cue row (or on an audio
    // file that carries a sheet) lists its tracks, ".." or Left goes back to the
    // folder. An eleventh section flag, so it is in section_flags_ below.
    //
    // Row 0 is "..", row n is cue_album_->tracks[n - 1], and the row's identity
    // in dir_entries_ is the track's virtual path (<sheet>#cue=NN, CuePath.h),
    // which is absolute, so browserEntryPath gives it back unchanged and every
    // key that works on "the file under the cursor" works on a track.
    // current_dir_ does not move: it stays the folder the sheet lies in.
    bool in_cue_ = false;
    std::shared_ptr<const cue::Album> cue_album_;   // the album on screen
    std::string cue_container_;                     // its sheet, the row ".." returns to
    // WHERE the section is, and WHAT THE USER CAME THROUGH. Slice 4 replaced the
    // slice-3 LibLevel enum and its four loose members (lib_level_, lib_artist_,
    // lib_album_, lib_selected_) with this one, for two reasons: there is now a
    // single source of truth, so the level and its remembered cursor cannot
    // disagree; and the transitions are PURE, so three levels times two directions
    // is proved by library_level_test rather than by pressing keys.
    //
    // Every member is an identity STRING and never an index. That is the staleness
    // answer carried into depth: libidx::tracksForAlbum returns indices valid only
    // against the instance that produced them, so they are turned into paths inside
    // the one populate call that asked for them and never stored. See LibraryNav.h.
    libnav::State lib_nav_;
    libidx::LibraryIndex  library_index_;
    libidx::LibraryScanner library_scanner_;
    bool        lib_scan_running_   = false;
    // Set when the user cancels a scan. The NEXT entry into [Library] shows the
    // cancelled state and clears this, arming a retry; the entry after that
    // scans. Without it, cancelling a 15.8 s scan and reopening the section would
    // immediately restart it - the section fighting the user.
    bool        lib_scan_cancelled_ = false;
    // Slice 6: was the in-flight scan cancelled BY THE USER, as opposed to failing
    // because the root could not be read? ScanOutcome reports only "did not complete"
    // for both, so without this the two are indistinguishable - and they were, which is
    // why pointing the library at a folder that does not exist used to report that you
    // had cancelled it. This is the difference, held on the UI side so LibraryScanner
    // keeps its shape.
    bool        lib_cancel_requested_ = false;
    std::string lib_status_;      // honest in-progress / empty / cancelled line
    // Chapter table for the currently playing book (empty if none / not a book).
    std::vector<Mp4Chapter> current_chapters_;
    std::string             chapters_for_path_;   // path current_chapters_ reflects
    // `sidecar`, when given, is a cached <podcast:chapters> JSON document to fall
    // back on if the file itself yields nothing. ONLY the ; handler's episode
    // branch passes one - it alone knows which episode a path belongs to - so
    // books and plain files reach the identical one-argument behaviour and never
    // gain so much as an extra filesystem probe.
    void refreshChaptersIfNeeded(const std::string& path,
                                 const std::string& sidecar = std::string());
    int  currentChapterIndex() const;             // index into current_chapters_, -1 if none
    void jumpChapter(int dir);                     // -1 prev (position-aware), +1 next; ±5s fallback
    // Audiobook resume (Phase C): latch the active book's live position and
    // persist it on stop / track-switch / exit; seek back to it on (re)start.
    std::string book_progress_path_;
    double      book_progress_pos_   = 0.0;
    double      book_progress_dur_   = 0.0;
    bool        book_resume_pending_ = false;
    void updateBookProgress();
    void flushBookProgress();
    std::string lastfm_pending_token_;   // (legacy; token now persisted in config)
    void lastfmBeginAuth();              // request token + open browser

    // Last.fm auth auto-poll: worker polls getSession; UI thread commits the result.
    std::atomic<bool> lf_poll_active_{false};
    std::atomic<bool> lf_poll_done_{false};
    std::mutex        lf_poll_mtx_;
    std::string       lf_poll_session_;
    std::string       lf_poll_user_;
    std::thread       lf_poll_thread_;
    void startLastfmPoll(const std::string& token);

    // ListenBrainz token validation: worker validates off the UI thread; the UI
    // thread commits the result (store token+user, save, toast) on the next tick.
    std::atomic<bool> lb_validate_active_{false};
    std::atomic<bool> lb_validate_done_{false};
    std::mutex        lb_validate_mtx_;
    std::string       lb_validate_token_;       // token that was validated (guarded)
    std::string       lb_validate_user_;        // username on success (guarded)
    bool              lb_validate_ok_ = false;  // result (guarded)
    std::thread       lb_validate_thread_;
    void startListenBrainzValidate(const std::string& token);

    // Last.fm scrobble state machine
    std::string scrob_artist_, scrob_track_, scrob_album_;
    std::string scrob_normid_;           // canonical identity of the committed track (relabel dedup)
    std::string discord_radio_art_;      // last iHeart digital cover URL pushed to Discord ("" = logo)
    // Discord Rich Presence (Ctrl+D). Mirrors the scrobbler's track-change moment.
    DiscordRP   discord_{"1519141025195491338"};   // RE-MOCT application id
    bool        discord_active_       = false;      // an activity is currently set
    bool        discord_force_update_ = false;      // push current track on next tick
    std::string discord_artist_, discord_track_;    // last activity sent (raw, for display + art key)
    // Canonical identity of the song the current activity belongs to. The gate and
    // the elapsed-bar anchor compare THIS, not the raw strings above, so a station
    // relabelling the song it is already playing is recognised as the same song.
    // The raw strings stay raw: they feed the display and the art-lookup cache key.
    std::string discord_normid_;
    std::string discord_album_;                     // for rebuilding state on art commit
    long        discord_start_ = 0;
    // Async album-art URL resolution (files: iTunes/Deezer lookup, off the UI thread).
    std::thread       discord_art_thread_;
    std::atomic<bool> discord_art_active_{false};   // worker in flight
    std::atomic<bool> discord_art_done_{false};     // result ready for pickup
    std::mutex        discord_art_mtx_;
    std::string       discord_art_url_;             // resolved url   (guarded)
    std::string       discord_art_key_;            // "artist\ttrack" the result is for (guarded)
    std::string       discord_art_cache_key_;       // last resolved key (UI thread only)
    std::string       discord_art_cache_url_;       // last resolved url (UI thread only)
    ArtMissCache      discord_art_neg_;             // radio keys whose art lookup MISSED -
                                                    // time-bounded (radio-art-refresh-fix Fix #2:
                                                    // a transient failure self-heals after the
                                                    // TTL; a genuine no-art song stays
                                                    // rate-limited). UI thread only. Stream-only;
                                                    // shared by the pane and Discord paths.
    void startDiscordArtLookup(const std::string& artist,
                               const std::string& album,
                               const std::string& key,
                               bool song = false);
    long        scrob_start_ = 0;        // unix time the current track started
    bool        scrob_done_  = false;    // already scrobbled this track
    // The play generation this scrobble state belongs to. When AudioManager's
    // count moves, a new FILE play started - which is the one thing metadata
    // cannot tell us when the replayed track is the same one.
    std::uint64_t scrob_play_gen_ = 0;
    void        updateScrobbler();       // called each tick; fires now-playing + scrobble
    std::vector<RadioStation> radio_results_;
    std::map<std::string, std::string> directory_ids_;   // address -> Radio Browser id, for stations started from a search
    // [Podcasts] level-2 backing store: the episodes of the entered feed. The
    // visible rows in dir_display_ are pre-formatted from these (title, date,
    // duration), mirroring how radio_results_ backs the radio search list.
    std::vector<PodcastEpisode> podcast_episodes_;

    // Podcast feed fetch worker - mirrors the info_art / radio_art async idiom so
    // subscribing to or entering a feed never freezes the TUI (feeds run large,
    // up to ~22 MB). Single in-flight; a finished fetch is installed per-frame by
    // pollPodcastFetch(). podcast_fetch_want_url_ is the staleness guard: a result
    // for a feed the user has since navigated away from is discarded.
    enum class PodcastFetchPurpose { Subscribe, Enter };
    std::thread           podcast_fetch_thread_;
    std::atomic<bool>     podcast_fetch_active_{false};  // worker in flight
    std::atomic<bool>     podcast_fetch_done_{false};    // result ready for pickup
    std::mutex            podcast_fetch_mtx_;
    std::string           podcast_fetch_want_url_;       // feed URL the worker fetches (guarded)
    PodcastFetchPurpose   podcast_fetch_purpose_ = PodcastFetchPurpose::Enter;  // (guarded)
    PodcastClient::Result podcast_fetch_result_;         // worker output (guarded)
    // Guard token for the feed-loading status pin: holds the exact "Loading ..." text
    // shown at fetch start. The tick loop keeps status_msg_ alive while a fetch is in
    // flight ONLY when status_msg_ still equals this - so an unrelated status set mid-
    // fetch expires on its own instead of inheriting the pin. Cleared on pickup.
    std::string           podcast_fetch_pin_;
    void startPodcastFetch(const std::string& url, PodcastFetchPurpose purpose);
    // ── [Library] (slices 3-4) ──
    void enterLibrarySection();     // enter [Library]: load the index, or start the first scan
    // ── slice 6 ──
    // The folder the library indexes: config_.library_root if set, else the OS music
    // folder MEMOIZED (CDRipper::musicRoot is a COM SHGetKnownFolderPath).
    std::vector<std::string> libraryRoots() const;   // slice 11: configured roots, or the OS music folder
    std::string rootsSummary() const;                // all roots on one line, for messages
    void addLibraryRoot(const std::string& raw);     // with the three dedupe rejections
    void removeLibraryRoot(const std::string& raw);  // records leave immediately, no rescan
    void libRootReject(const std::string& msg);      // yellow bottom-left, ~5s (NOT lib_status_)
    bool isLibraryRoot(const std::string& path) const;
    // Is that folder actually readable? Treats the string as UNTRUSTED - a config root
    // can be invalid UTF-8, which throws out of fs::path on Windows - so it goes through
    // utf8Path inside a catch, never a bare fs::exists(std::string).
    bool libraryRootReadable(const std::string& root) const;
    // Shared by first enable, a changed root and the F12 rescan, so all three validate
    // the root and set the same state. `reason` replaces the leading half of the status
    // line; the "(Esc to cancel)" hint is always appended, because a cancellable
    // operation that does not say so is not offered.
    void startLibraryScan(const char* reason = nullptr);
    void cancelLibraryScan();       // Esc while scanning
    // The index record for a path, or nullptr. Linear, and called once per KEYPRESS -
    // never per row and never per frame. Deliberately uncached: a query result that
    // survives a frame is the staleness rule this campaign has kept for six slices.
    const libidx::LibraryTrack* libraryTrackFor(const std::string& path) const;
    void populateLevel();           // slice 4: dispatch to the populate for lib_nav_.level
    // Slice 5: the level-3 row under the cursor as an ACTIONABLE path, or empty.
    // One definition, so Enter, 'a', '*' and 'b' cannot disagree about which rows are
    // actionable or about what to say when the index is out of date.
    std::string libraryRowPath();
    // LIB-AA: 'a' on a level-2 row appends that album's tracks, in the order level 3
    // draws them. Reports rows ACTUALLY added, which is not the track count.
    void appendAlbumUnderCursor();
    void showLibraryArtists();      // (re)populate dir_entries_/dir_display_ at level 1
    void showLibraryAlbums();       // slice 4: level 2 - one artist's albums
    void showLibraryTracks();       // slice 4: level 3 - one album's tracks
    void showLibrarySearch();       // slice 7: whole-collection results, re-run per keystroke
    void showLibraryGenres();       // slice 10: the genre list, one level above artists
    void showLibraryStats();        // slice 10: most-played / never-played, one level, two views

    // The folded play-stat map, built lazily and reused (slice 10).
    //
    // Config::track_stats is keyed on whatever path the playlist entry held at play
    // time, so its keys disagree on case; libidx::buildPlayStats folds and SUMS them.
    // Cached rather than rebuilt per call because BOTH the stat views and the info
    // pane's "Times Played" read it, and the info pane reads it on every draw - a
    // per-frame rebuild over the stat map is work with a constant answer.
    // Invalidated by recordPlay, which is the only thing that changes the source.
    const std::unordered_map<std::string, libidx::PlayStat>& playStats();
    void invalidatePlayStats() { play_stats_dirty_ = true; sparkle_dirty_ = true; }
    std::unordered_map<std::string, libidx::PlayStat> play_stats_;
    bool play_stats_dirty_ = true;

    // ── Most-played sparkle (playlist pane) ──────────────────────────────────
    //
    // The playlist rows tied for the highest play count, held as FOLDED paths so a
    // reorder cannot invalidate them - which is why PlaylistManager::contentRevision()
    // deliberately ignores sorts and moves. Empty means NOTHING SPARKLES, and that is
    // a real answer, not a miss: see the two rules below.
    //
    // PLAYLIST-SCOPED, not library-scoped, and the reason is a fact rather than a
    // preference. Config::track_stats counts any file played through the transport;
    // LibraryIndex only covers configured [Library] roots after a scan. A library-
    // scoped winner would be absent from most playlists, and would do nothing at all,
    // silently, for anyone who never set [Library] up.
    //
    // THE FLOOR is max > 0: a fresh playlist is all zeros, so every row would tie.
    // No higher threshold - a new user seeing nothing for weeks with no explanation
    // is the worse failure.
    //
    // THE TIE CAP is the same failure at the other end. An album played through eight
    // times has every row tied at 8, and forty shimmering rows carry exactly as much
    // information as none. Above kSparkleMaxTies the annotation is suppressed whole.
    // This is NOT a tiebreak: it never picks a winner among tied tracks. Two or three
    // tied rows all sparkle.
    //
    // Cached because the scan folds a path per entry and foldPathKey allocates; at
    // ~3.3 full redraws a second (the text-scroll beat) a 5000-row playlist would be
    // 5000 allocations per frame on the draw path. Same shape as play_stats_ above.
    const std::unordered_set<std::string>& sparkleWinners();
    std::unordered_set<std::string> sparkle_winners_;
    std::uint64_t sparkle_pl_rev_ = 0;
    int           sparkle_list_   = 0;
    bool          sparkle_dirty_  = true;   // also set by invalidatePlayStats()
    static constexpr std::size_t kSparkleMaxTies = 3;
    // Cap on rendered results, and on the stat views for the same reason: never-played
    // is ~89% of the collection (1,921 rows measured). The true count is shown alongside
    // when it bites, so a capped list never reads as a complete answer - a one-character
    // query matches almost the whole collection (measured: 2045 of 2156).
    static constexpr std::size_t kLibSearchMax = 500;
    std::string lib_result_count_;  // "(N)" or "(N of M)" for the header
    // The ONE ascent path, so [Back] and Left are identical at every level by
    // construction rather than by two handlers happening to agree.
    void libraryAscend();
    void pollLibraryScan();         // UI thread, per-frame: install a finished scan

    void pollPodcastFetch();        // UI thread, per-frame: install a finished fetch
    void enterPodcastSection();     // enter [Podcasts]: build the level-1 feed list
    void showPodcastFeedList();     // (re)populate dir_entries_/dir_display_ at level 1
    void podcastAscend();
    void showRadioStationList();    // (re)build the saved-station list at level 1
    void radioAscend();             // search results -> stations -> leave

    // ── THE ONE ASCENT PATH, for every browser section ───────────────────────
    // [Back] and Left both call this, so the two keys are identical everywhere by
    // construction rather than by seven pairs of handlers happening to agree.
    // Returns false when the browser is not in a section at all, which is the
    // caller's signal to fall through to ordinary directory navigation.
    //
    // This is BrowserPins.h's lesson applied to behaviour instead of to order: the
    // pinned rows were two lists that had to agree and stopped agreeing, and an
    // ascent duplicated seven times is the same defect waiting to happen. Leaving a
    // section NEVER moves current_dir_ - refreshDir relists wherever the browser
    // already was.
    bool sectionAscend();
    // Cue sheets (see in_cue_). enterCueSheet lists the tracks of `container` and
    // returns false, with a toast and the browser unchanged, when it gives none.
    // appendCueAlbum adds every playable track to the playlist without playing.
    bool enterCueSheet(const std::string& container);
    void appendCueAlbum(const std::string& container);

    // Podcast Index search (slice 6) - find NEW feeds by term, mirroring the radio
    // results sub-mode (in_podcastindex_search_ + pi_results_ rendered through the
    // shared dir_entries_/dir_display_). Search runs on a worker thread (the podcast-
    // fetch async idiom, NOT radio's blocking call) so a slow/dead endpoint or a
    // disconnected network never hangs the UI. Single in-flight; installed per-frame.
    std::vector<PodcastIndexResult> pi_results_;
    std::thread              pi_search_thread_;
    std::atomic<bool>        pi_search_active_{false};
    std::atomic<bool>        pi_search_done_{false};
    std::mutex               pi_search_mtx_;
    std::string              pi_search_term_;              // shown in the results header (guarded)
    PodcastIndexSearchResult pi_search_result_;            // worker output (guarded)
    void startPodcastIndexSearch(const std::string& term); // kick the async byterm search
    void pollPodcastIndexSearch();  // UI thread, per-frame: install finished results
    void showPodcastIndexResults(); // populate dir_entries_/dir_display_ with pi_results_
    void drawPodcastIndexCreds();   // the [S]ignup / [E]nter / [Esc] first-use credentials modal
    void openUrlInBrowser(const std::string& url);  // shared launcher (ShellExecute / xdg-open)

    // Episode download-then-play (slice 3) + managed download queue (slice 4).
    // Episodes must be LOCAL files to seek / resume / finish / show chapters
    // (StreamSource is live-only), so an episode is downloaded to a cache file then
    // played via the normal LocalFileSource path. Streaming-to-disk with rip-style %
    // progress; ONE transfer at a time; cancellable so a mid-download quit aborts fast.
    //
    // Slice 4: a FIFO queue (max 5) drives that single worker one item at a time.
    // Both "download for later" and "play needs a download" feed the queue; a play
    // request jumps to the front. play_when_done makes the item auto-play when it
    // finishes; attempts drives retry-3-then-skip.
    struct PodcastQueueItem {
        std::string url, dest, id, title;
        std::string art_url;                // slice 5: episode-else-feed art URL
        bool        art_is_feed = false;    // true -> disk-cacheable show art
        std::string art_disk;               // feed-art cache path (when art_is_feed)
        std::string chapters_url;           // v1.4.0: <podcast:chapters> doc, primed on completion
        bool play_when_done = false;
        int  attempts = 0;
    };
    std::deque<PodcastQueueItem> podcast_queue_;            // pending downloads (FIFO, front = next)
    static constexpr int         PODCAST_QUEUE_MAX = 5;
    PodcastQueueItem             podcast_dl_item_;          // the ACTIVE download (UI-thread only)
    std::thread                  podcast_dl_thread_;
    std::atomic<bool>            podcast_dl_active_{false};   // worker in flight
    std::atomic<bool>            podcast_dl_done_{false};     // finished, ready for pickup
    std::atomic<bool>            podcast_dl_ok_{false};       // worker result (set before done)
    std::atomic<std::uint64_t>   podcast_dl_received_{0};     // bytes so far (progress)
    std::atomic<std::uint64_t>   podcast_dl_total_{0};        // total bytes (0 = unknown)
    std::int32_t                 podcast_dl_cancel_ = 0;      // int32 cancel flag (atomic_ref)
    std::string                  podcast_dl_status_;          // rip-style cmdline line
    int                          podcast_dl_ticks_ = 0;       // linger counter (~5s after done)
    int                          podcast_conflict_index_ = -1;// episode pending the play-conflict popup

    void enqueueEpisodeDownload(int episode_index, bool play_when_done, bool front);
    void pumpPodcastQueue();                    // start the next queued item if idle
    void startActiveDownload(const PodcastQueueItem& item);  // spawn the worker for one item
    void deleteEpisodeDownload(int episode_index);           // remove the cached file (state kept)
    bool episodeQueued(const std::string& id) const;         // in the pending queue?
    std::string episodeCacheFile(const std::string& feed_url, const PodcastEpisode& ep) const;  // pure, no mkdir
    void drawPodcastPlayConflict();             // the [W]ait / [P]lay-now / [Esc] popup
    // Slice 11: the add/remove-a-library-root confirm. A popup rather than a silent
    // toggle because adding a root starts a scan (15.8 s for 2,155 files, measured),
    // and something that costs that much should say so before it happens.
    void drawLibraryRootConfirm();
    std::string lib_root_candidate_;   // the folder the popup is about
    bool        lib_root_removing_ = false;   // true = it is already a root, so this removes

    // The podcast episode currently playing (resume latch + played-on-finish).
    std::string  podcast_playing_id_;          // episode id of the playing local file
    std::string  podcast_playing_path_;        // its local cache path
    double       podcast_playing_pos_    = 0.0;// latched position (persisted on transition)
    double       podcast_playing_dur_    = 0.0;// duration (for the finished threshold)
    bool         podcast_resume_pending_ = false;  // one-shot silent seek to the saved pos

    void startEpisodePlay(int episode_index);  // download-if-needed, then play
    void playEpisodeFile(const std::string& local_path, const std::string& id,
                         const std::string& art_url, bool art_is_feed,
                         const std::string& art_disk,
                         const std::string& chapters_url);   // play a cached episode (slice 5: art; v1.4.0: chapters)

    // Podcast episode art (slice 5): the playing episode's cover in the Info pane,
    // mirroring the radio-art path (URL -> CoverArt::bytesByUrl -> cover::render), NOT
    // info_art_ (which decodes a local file's embedded art). Single in-flight async
    // worker; feed show-art is disk-cached for offline, episode-level art is on-demand.
    std::thread                 podcast_art_thread_;
    std::atomic<bool>           podcast_art_active_{false};
    std::atomic<bool>           podcast_art_done_{false};
    std::mutex                  podcast_art_mtx_;
    std::string                 podcast_art_want_url_;    // (guarded) URL the worker fetched for
    std::vector<std::uint8_t>   podcast_art_result_;      // (guarded) fetched bytes
    std::string                 podcast_art_have_url_;    // URL whose bytes are in podcast_art_bytes_
    std::vector<std::uint8_t>   podcast_art_bytes_;       // resolved bytes (UI thread)
    cover::Rendered             podcast_art_;             // rendered grid (drawn like radio_art_)
    std::string                 podcast_art_render_key_;  // "<url>|<box>" of podcast_art_
    // The playing episode's resolved art (set by playEpisodeFile).
    std::string                 podcast_playing_art_url_;
    bool                        podcast_playing_art_is_feed_ = false;
    std::string                 podcast_playing_art_disk_;
    // The playing episode's feed chapters URL (v1.4.0), stashed like the art so the
    // per-tick chapter path and the play-time revalidation both have it without a
    // lookup. Empty when the episode publishes none. This is what keeps the weekly
    // revalidation running for the listener who plays but never opens the list.
    std::string                 podcast_playing_chapters_url_;
    // Chapter-pane origin: when ; loaded chapters from a PODCAST episode's cache
    // file, these carry the playEpisodeFile identity so selecting a chapter can
    // start the episode AS a podcast (art, no-scrobble, played state). Empty
    // id = the chapter list belongs to a plain file or book.
    std::string                 chapters_ep_id_;
    std::string                 chapters_ep_art_url_;
    bool                        chapters_ep_art_is_feed_ = false;
    std::string                 chapters_ep_art_disk_;
    std::string                 chapters_ep_chapters_url_;  // the episode's feed chapters URL (for play-from-chapter)
    // Was the audio actually on disk when ; built this list? Chapters can now be
    // VIEWED for an episode that was never downloaded (they come from the feed),
    // so "no file at Enter time" has two different honest answers and this tells
    // them apart: never downloaded, or downloaded and deleted since.
    bool                        chapters_ep_downloaded_ = false;

    // Feed-published chapters (v1.4.0). A <podcast:chapters> JSON document is
    // cached beside the episode as a two-file sidecar - <cachefile>.chapters.json
    // (the raw document) and <cachefile>.chapters.src (the URL that produced it) -
    // written by the download worker so a downloaded episode keeps its chapters
    // OFFLINE, and fetched lazily on ; for an episode that was never downloaded.
    // At most one network hit per episode; never a bulk fetch on feed refresh.
    //
    // The fetch is a single-flight worker with a want-key, the art/feed idiom:
    // want_ep_id_ is "what the user last asked for", so hammering ; is idempotent,
    // a fetch already in flight is never restarted or aborted, and a result that
    // lands for a row the user has moved off still reaches its cache - it just
    // does not open the pane.
    std::thread                 podcast_chap_thread_;
    std::atomic<bool>           podcast_chap_active_{false};
    std::atomic<bool>           podcast_chap_done_{false};
    std::atomic<bool>           podcast_chap_ok_{false};   // set before done_
    std::mutex                  podcast_chap_mtx_;
    std::string                 podcast_chap_key_;         // (guarded) episode id being fetched
    std::string                 podcast_chap_base_;        // (guarded) its episode cache path
    std::string                 chapters_want_ep_id_;      // "" = nothing outstanding
    std::string                 chapters_want_url_;
    std::string                 chapters_want_base_;
    // Who asked for the pending fetch. A ; browse is an explicit request: on
    // failure it toasts, on success it opens the pane. A play-time revalidation is
    // a background nicety like the download-worker priming: on failure it is logged
    // and dropped in silence, on success it folds into the live list with no pane.
    // The playing-episode fold is routed by result key regardless of this flag.
    bool                        chapters_want_is_browse_ = false;

    void startChaptersFetch();     // spawn for the current want, if the worker is idle
    void pollPodcastChapters();    // UI thread, per-frame: install a landed fetch
    // Resolve the playing episode's feed chapters at play time (B): fold a usable
    // sidecar in immediately, else - respecting the weekly revalidation, which may
    // delete a stale one - kick a background refetch that folds in when it lands.
    void resolvePlayingChapters(const std::string& local_path, const std::string& chapters_url);
    // THE playing-item predicate: true iff the current audio is a podcast episode
    // (state-derived, since episodes play as local files). One definition so every
    // consumer decides on purpose instead of inheriting music behaviour.
    bool isPlayingPodcast() const;
    void startPodcastArtFetch(const std::string& url, bool is_feed, const std::string& disk);
    // Resolve the playing episode's RSS-art BYTES independent of the Info pane (picks up
    // a finished fetch, kicks one if needed). Factored from refreshPodcastArt so the OS
    // media card can show the art with the Info pane closed, mirroring radio_bytes_.
    void resolvePodcastArtBytes(const std::string& url, bool is_feed, const std::string& disk);
    void refreshPodcastArt(const std::string& url, bool is_feed, const std::string& disk,
                           int box_cols, int box_rows);   // UI thread, per-frame
    void resolveEpisodeArt(const PodcastEpisode& ep, std::string& url,
                           bool& is_feed, std::string& disk) const;
    std::string feedArtDiskPath(const std::string& feed_url, const std::string& art_url) const;
    void pollPodcastDownload();                // UI thread, per-frame: finish -> play + linger
    void updatePodcastProgress();              // per-tick resume latch (mirrors updateBookProgress)
    void flushPodcastProgress();               // persist resume pos on transition / quit
    std::string episodeCachePath(const std::string& feed_url, const PodcastEpisode& ep);
    void migrateEpisodeCacheNames();           // feed entry: legacy Unicode cache names -> ASCII

    int  fav_cursor_     = 0;

    void        refreshDir();
    std::string formatTime(double seconds) const;
    // Directory watch
    std::filesystem::file_time_type dir_mtime_ {};
    int dir_poll_ticks_ = 0;
    // Marquee scroll state for long track names
    int         marquee_offset_  = 0;

    // Seek coalescing: holding [/] fires key-repeats, and applying a full device
    // stop/seek/start per repeat is choppy on MP3 (bit-reservoir warm-up after each
    // seek). Coalesce rapid repeats into ~one seek per cooldown while keeping single
    // taps instant. The run loop flushes the tail after the key is released.
    // The lanes (relative [/] + absolute OS SetPosition) live in SeekCoalescer,
    // shared so both routes flush through the one seekBy home (osmedia-seam).
    SeekCoalescer seek_;
    std::chrono::steady_clock::time_point last_seek_apply_ {};
    void        requestSeek(double delta);      // relative ([/] + MPRIS Seek)
    void        requestSeekAbs(double target);  // absolute (OS SetPosition)
    void        flushPendingSeek();
    bool        seekPending() const { return seek_.pending(); }
    int         marquee_ticks_   = 0;
    std::string marquee_last_path_;  // detect track change to reset offset
    static constexpr int MARQUEE_PAUSE  = 20;
    static constexpr int MARQUEE_SPEED  = 3;
    int  text_scroll_offset_ = 0;   // shared offset for all truncated text rows
    int  text_scroll_ticks_  = 0;

    // KITT scanner (radio status bar). A bright head + fading gradient tail sweeps
    // the idle gap between the now-playing title and the [LIVE] tag, bouncing end
    // to end. Rides the existing ~80ms draw heartbeat (advances on a wall-clock
    // step so keypress/tick jitter doesn't change its speed); theme-coloured via
    // the viz roles so each palette gets its own scanner. Drawn in drawProgress'
    // single stream-bar repaint pass (no separate refresh) so it can't fight the
    // title for the region. Always animates while live/connected.
    static constexpr double kScannerStepMs = 70.0;   // ~1 cell per heartbeat; tune by eye
    static constexpr int    kScannerTail   = 14;     // trailing cells behind the head (~4x the head)
    int    scanner_pos_ = 0;         // head column within the scanner track (0..track_w-1)
    int    scanner_dir_ = 1;         // +1 / -1 sweep direction
    std::chrono::steady_clock::time_point scanner_last_ {};  // last wall-clock advance

    // Drive browser
    bool in_drive_list_ = false;

    // ── THE set of virtual-section flags, enumerated ONCE (slice 17) ────────
    //
    // Every one of the ten flags above, by address, in the order the two reset
    // sites used to write them out by hand. This array IS the list; nothing else
    // may carry a second copy of it.
    //
    // It exists because four hand-written copies had already drifted apart. The
    // worst was in the main loop's directory-mtime poll, which tested one flag out
    // of ten and so ran refreshDir() - the function that tears every section down -
    // while a section was on screen. [Library] and five other sections evicted
    // themselves whenever the last-browsed folder changed on disk; on Linux under
    // /mnt/hgfs that happened unprompted, about a second after entry.
    //
    // THE REMAINING HAZARD, named because a header cannot enforce it: an ELEVENTH
    // section flag has to be added here. That is now ONE place to remember instead
    // of four, and it sits beside the members themselves - but browser_sections_test
    // proves the algorithms, not this array's completeness, and no test can.
    static constexpr std::size_t kSectionFlagCount = 11;
    bool* section_flags_[kSectionFlagCount] {};      // filled in the constructor

    // Is the browser showing a virtual section rather than current_dir_'s real
    // contents? Anything keyed on current_dir_ must not run when this is true.
    bool inVirtualSection() const;
    // Clear every section flag AND the library navigation state - the whole of
    // "the reset trap", in one place, called by both reset sites.
    void clearSectionFlags();

    static std::vector<std::string> listDrives();
    void enterDriveList();
    void activateDrive(const std::string& drive_entry);
    // CD-S3: is the rip selection partial? ONE predicate, read by the modal's
    // [C] row, its summary line, its height and the commit keys - rather than
    // four places free to disagree about what "partial" means. Empty is NOT
    // partial: empty means ALL (addition A), so unmarking the last track puts
    // the modal back in exactly its default shape.
    bool cdSelectionIsPartial() const;
    // The hidden track is a row but not a disc track, so it needs its own
    // questions rather than sharing the numbered ones. See the bodies.
    bool   cdHasHtoaRow() const;
    bool   cdHtoaMarked() const;
    size_t cdNumberedMarkCount() const;
    // How many CD rows the playlist holds. One counting implementation, so the
    // predicate above and the modal's summary line cannot disagree about the
    // denominator.
    size_t cdRowCount() const;

    static constexpr short CP_TITLE      = 1;
    static constexpr short CP_FOCUSED    = 2;
    static constexpr short CP_SELECTED   = 3;
    static constexpr short CP_PROGRESS   = 4;
    static constexpr short CP_STATUS_OK  = 5;
    static constexpr short CP_STATUS_ERR = 6;
    static constexpr short CP_BORDER     = 7;
    static constexpr short CP_DIM        = 8;
    static constexpr short CP_VIZ_LOW    = 9;
    static constexpr short CP_VIZ_MID    = 10;
    static constexpr short CP_VIZ_HIGH   = 11;
    static constexpr short CP_VIZ_PEAK   = 12;
    static constexpr short CP_SELECTED_UNFOCUSED = 13;
    static constexpr short CP_VIZ_TIP    = 14;  // viz fractional tip: peak fg on default bg
    // Segmented "LED" spectrum: the viz band colours on the base/dark bg (like the
    // tip). A lower half-block (▄) drawn in these leaves a dark gap above each cell,
    // so a bar reads as stacked LEDs. Peak band reuses CP_VIZ_TIP.
    static constexpr short CP_VIZ_LOW_B  = 15;
    static constexpr short CP_VIZ_MID_B  = 16;
    static constexpr short CP_VIZ_HIGH_B = 17;
    static constexpr short CP_MODE       = 18;  // iHeart mode confirms (Ctrl+K/F6) on the cmdline: yellow on default bg

    // Art half-block cells allocate curses colours and pairs above the theme's
    // fixed CP_* range. The pair table is global; a collision here would let a
    // theme apply silently repaint art cells. Keep this assertion loud.
    static constexpr short kArtColourBase = 64;   // theme truecolour slots run 16..~31
    static constexpr short kArtPairBase   = 20;   // theme pairs run 1..CP_VIZ_HIGH_B

    static_assert(CP_VIZ_HIGH_B < kArtPairBase,
                  "theme colour pairs have grown into the art pair range; "
                  "raise kArtPairBase and re-check p_budget in allocArtColorPairs()");

    void initColours();
    void loadTheme(short* fg, short* bg);   // overrides defaults from theme.conf
    // Re-inits the colour pairs from kAwesomeThemes[config_.awesome_theme] without
    // rebuilding windows (truecolor via init_color, or nearest-ANSI-16 fallback).
    // Idempotent; safe to call repeatedly (F8 cycle, Ctrl+T into Awesome).
    void applyAwesomeTheme();
};
