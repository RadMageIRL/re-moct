#pragma once
#include <string>
#include <vector>
#include <deque>
#include <optional>
#include <cstddef>
#include <queue>
#include <mutex>
#include <algorithm>
#include <thread>
#include <atomic>
#include <cstdint>
#include <functional>
#include <iterator>
#include <memory>

struct PlaylistEntry {
    std::string path;
    std::string display_title;
    int         duration_sec = 0;
};

enum class RepeatMode { Off, One, All };

class PlaylistManager {
public:
    PlaylistManager()  = default;
    ~PlaylistManager() = default;            // its loader stops with it

    // Several playlists (Playlists.h): this list's rows, its current row, its order of
    // shuffle, its sorting and the folder it is reading go to `o`, and those of `o` come
    // here. The queue, repeat and shuffle belong to playback and stay where they are.
    void swapRows(PlaylistManager& o);
    // Rows whose words are known already, all at once: what was saved.
    void restoreRows(std::vector<PlaylistEntry> rows, std::size_t current);
    // Read the tags of all files again, in the background; drainPending() puts in what
    // has changed. A file that can not be read keeps the words it has.
    void refreshAsync();

    // Mutation
    std::size_t addTrack(const std::string& path);
    std::size_t addStream(const std::string& url, const std::string& title);
    static std::string streamLabel(const std::string& url);  // "RADIO: <name>" from a URL
    // Put a file in the place of the entry with this path: same row, same order, and the
    // current row stays the current row. False: there is no such entry, the file can not
    // be read, or it is in the list already.
    bool replacePath(const std::string& path, const std::string& file);
    std::size_t addCDTrack(const std::string& fake_path,
                           const std::string& title, int duration_sec);

    // ── Adding a track whose metadata is ALREADY KNOWN (library slice 6) ──────
    // Identical to addTrack in every respect - the same http/CD rejections, the same
    // DEDUP BY PATH, the same shuffle rebuild - except that it does not open the file
    // to read tags, because the caller already has them.
    //
    // For the [Library] section, which holds artist, title and duration in its index.
    // Re-reading tags it already has in memory was the entire cost of an album append:
    // measured at 5.5-7.9 ms per track cold against ~0.2 ms warm, so a twenty-track
    // album cost 125-158 ms of pure file I/O. This makes it near-free.
    //
    // The dedup is not optional: the album append reports how many rows it ACTUALLY
    // added, and that count is only honest because re-adding an owned track is a no-op.
    //
    // NOT for the folder browser, [FAVs], [Recent], radio or podcasts - none of them
    // has metadata in hand, so they keep calling addTrack.
    std::size_t addIndexedTrack(const std::string& path, const std::string& artist,
                                const std::string& title, int duration_sec);

    // The display-title rule, extracted so the tag-reading path and the index path
    // cannot format differently. populateMetadata calls this too; that is the point.
    // "artist - title" when both are present, else the title, else the filename stem.
    static std::string displayTitleFor(const std::string& path,
                                       const std::string& artist,
                                       const std::string& title);
    template<typename Pred>
    void removeIf(Pred pred) {
        size_t old_current = current_;
        size_t removed_before = 0;
        size_t removed = 0;
        for (size_t i = 0; i < entries_.size(); ) {
            if (pred(entries_[i])) {
                if (i < old_current) ++removed_before;
                entries_.erase(entries_.begin() + (std::ptrdiff_t)i);
                ++removed;
            } else {
                ++i;
            }
        }
        if (removed) { ++content_rev_; touched(); }   // membership changed; see contentRevision()
        if (old_current >= removed_before)
            current_ = old_current - removed_before;
        else
            current_ = 0;
        if (current_ >= entries_.size() && !entries_.empty())
            current_ = entries_.size() - 1;
        rebuildShuffleOrder();
    }
    // Every playable track of a cue sheet (a .cue file, or an audio file with a
    // sheet inside), in sheet order. Each is an ordinary row whose path is the
    // virtual path <container>#cue=NN (CuePath.h). Returns the row of the first
    // track, npos when the sheet gives none; *added counts the rows that are new.
    std::size_t addCueAlbum(const std::string& container, int* added = nullptr);
    void        addDirectory(const std::string& dir_path);
    void        removeAt(std::size_t index);
    void        clear();
    void        moveUp(std::size_t index);    // swap with previous entry
    void        moveDown(std::size_t index);  // swap with next entry

    // Navigation
    std::optional<std::string> currentPath() const;
    std::optional<std::string> next();
    std::optional<std::string> previous();
    std::optional<std::string> peekNext() const;  // look ahead without advancing
    bool selectAt(std::size_t index);

    // Repeat. The playlist is the ONE authority on repeat mode; every mutation
    // fires on_repeat_change_ so derived state (AudioManager's repeat_one_
    // mirror, the clear-on-entering-One) syncs BY CONSTRUCTION. Before this,
    // two call sites synced manually and the startup restore forgot - so a
    // relaunch with repeat-one persisted left the audio-side flag false and
    // every guard keyed on it inert until the first r press.
    RepeatMode  repeatMode()  const { return repeat_; }
    void        setRepeat(RepeatMode m) { repeat_ = m; fireRepeatChange(); }
    void        cycleRepeat() { repeat_ = static_cast<RepeatMode>((int(repeat_)+1) % 3); fireRepeatChange(); }
    void        setRepeatChanged(std::function<void(RepeatMode)> cb) { on_repeat_change_ = std::move(cb); }
    const char* repeatLabel() const {
        switch (repeat_) {
            case RepeatMode::Off: return "  ";
            case RepeatMode::One: return "R1";
            case RepeatMode::All: return "RA";
        }
        return "  ";
    }

    // Shuffle
    bool shuffle()           const { return shuffle_; }
    void setShuffle(bool on)       { shuffle_ = on; rebuildShuffleOrder(); }
    void toggleShuffle()           { setShuffle(!shuffle_); }
    const char* shuffleLabel() const { return shuffle_ ? "SH" : "  "; }

    // Query
    std::size_t size()    const { return entries_.size(); }
    bool        empty()   const { return entries_.empty(); }
    // ── Membership fingerprint, for caches keyed on WHICH tracks are in the list ──
    //
    // Bumped by every mutation that changes the SET of entries (add, remove, clear,
    // the async drain) and DELIBERATELY NOT by a reorder - sort, move, shuffle and a
    // display-title refresh all leave it alone, because the set is the same set.
    //
    // That is the contract, not an oversight: the caller this exists for (the
    // playlist pane's most-played sparkle) caches folded PATHS, which a reorder
    // cannot invalidate. A counter that also moved on a sort would make it recompute
    // for an answer that cannot have changed. If a future caller needs "did the rows
    // move", that is a different question and wants a different counter - do not
    // widen this one, because widening it silently breaks the caller above.
    //
    // A dedup'd add is not a change: those paths return early, above the bump.
    std::uint64_t contentRevision() const { return content_rev_; }

    // ── Has anything of the rows changed? (experimental-detachengine, F3) ────
    // The other question, for a copy of this list in another process:
    // rowsRevision() moves with EVERY change of the rows (order and titles too).
    // rowsBase() is its value at the last change that was not "rows were added at
    // the end": a copy that is not older than that needs only the rows it lacks.
    std::uint64_t rowsRevision() const  { return rows_rev_; }
    std::uint64_t rowsBase() const      { return rows_base_; }
    std::uint64_t queueRevision() const { return queue_rev_; }
    // Make this list a copy of another process's. For such a copy only: nothing
    // is read from disk, no callback fires, and nothing else may change it.
    struct CopyFacts {
        std::size_t current = 0; bool shuffle = false; RepeatMode repeat = RepeatMode::Off; int sort = 0;
        std::uint64_t content_rev = 0;
    };
    void copyFacts(const CopyFacts& f) {
        current_ = f.current; shuffle_ = f.shuffle; repeat_ = f.repeat; content_rev_ = f.content_rev;
        sort_mode_ = f.sort >= 0 && f.sort <= 4 ? static_cast<SortMode>(f.sort) : SortMode::None;
    }
    void copyRows(std::size_t from, std::vector<PlaylistEntry> rows) {      // everything from row `from` on is replaced
        entries_.resize(std::min(from, entries_.size()));
        for (auto& e : rows) entries_.push_back(std::move(e));
    }
    void copyQueue(std::vector<PlaylistEntry> q) { play_queue_.assign(std::make_move_iterator(q.begin()), std::make_move_iterator(q.end())); }

    // index identity for seek/auto-advance; UI "playing row" is UIManager::nowPlayingRow().
    std::size_t current() const { return current_; }
    const PlaylistEntry&              at(std::size_t i) const { return entries_.at(i); }
    const std::vector<PlaylistEntry>& entries()         const { return entries_; }
    void setDisplayTitle(std::size_t i, const std::string& t) {
        if (i < entries_.size()) { entries_[i].display_title = t; touched(); }
    }

    // Sort
    enum class SortMode { None, Title, Artist, Duration, Filename };
    void sortBy(SortMode mode);
    SortMode sortMode() const { return sort_mode_; }
    const char* sortLabel() const {
        switch (sort_mode_) {
            case SortMode::None:     return "";
            case SortMode::Title:    return "title";
            case SortMode::Artist:   return "artist";
            case SortMode::Duration: return "duration";
            case SortMode::Filename: return "filename";
        }
        return "";
    }
    void cycleSort() {
        sort_mode_ = static_cast<SortMode>((int(sort_mode_)+1) % 5);
        sortBy(sort_mode_);
    }

    // M3U save / load
    // saveM3U writes an extended M3U (#EXTM3U) to path, returns true on success
    bool saveM3U(const std::string& path) const;
    // loadM3U appends tracks from an M3U file, returns number added
    int  loadM3U(const std::string& path);

    // PLS support
    bool savePLS(const std::string& path) const;
    int  loadPLS(const std::string& path);

    // XSPF support
    bool saveXSPF(const std::string& path) const;
    int  loadXSPF(const std::string& path);

    // Unified: detect format from extension (.m3u/.m3u8/.pls/.xspf)
    bool savePlaylist(const std::string& path) const;
    int  loadPlaylist(const std::string& path);
    // Count of audio entries in the last load whose file was not found on disk
    // (reset at the start of each loadPlaylist; ignores non-audio entries).
    int  lastLoadMissing() const { return last_load_missing_; }

    // ── Play Queue ───────────────────────────────────────────────────────────
    // FIFO queue that overrides playlist order. Consumed one entry at a time.
    void                       queueAdd(const PlaylistEntry& e);
    bool                       queueEmpty()  const { return play_queue_.empty(); }
    int                        queueSize()   const { return (int)play_queue_.size(); }
    std::optional<PlaylistEntry> queuePop();        // take front, remove it
    const PlaylistEntry&       queueAt(int i) const { return play_queue_.at((size_t)i); }
    void                       queueRemoveAt(int i);
    void                       queueClear()        { play_queue_.clear(); ++queue_rev_; }

    template<typename Pred>
    void queueRemoveIf(Pred pred) {
        auto it = std::remove_if(play_queue_.begin(), play_queue_.end(), pred);
        play_queue_.erase(it, play_queue_.end());
        ++queue_rev_;
    }

    static bool isSupportedAudio(const std::string& path);
    static bool isAudiobook(const std::string& path);   // .m4b (book container)

    // Background loader - non-blocking addDirectory
    void addDirectoryAsync(const std::string& dir_path);
    bool drainPending();   // call from UI tick; returns true if any added
    int  pendingCount() const { return loader_ ? loader_->pending.load() : 0; }
    bool isLoading()    const { return loader_ && loader_->adding.load(); }

private:
    void fireRepeatChange() { if (on_repeat_change_) on_repeat_change_(repeat_); }
    std::function<void(RepeatMode)> on_repeat_change_;   // see setRepeatChanged
    std::vector<PlaylistEntry> entries_;
    std::uint64_t content_rev_ = 0;   // see contentRevision()
    std::uint64_t rows_rev_ = 0, rows_base_ = 0, queue_rev_ = 0;   // see rowsRevision()
    void touched(bool added_at_the_end = false) { ++rows_rev_; if (!added_at_the_end) rows_base_ = rows_rev_; }
    std::size_t current_ = 0;
    RepeatMode  repeat_  = RepeatMode::Off;
    bool        shuffle_ = false;
    std::deque<PlaylistEntry>  play_queue_;  // overrides playlist order when non-empty

    // Shuffle order: shuffle_order_[play_pos] = real index into entries_
    std::vector<std::size_t> shuffle_order_;
    std::size_t              shuffle_pos_ = 0;

    SortMode sort_mode_ = SortMode::None;
    int last_load_missing_ = 0;   // see lastLoadMissing()

    void rebuildShuffleOrder();
    static bool populateMetadata(PlaylistEntry& entry);      // false: nothing could be read, the name stands in
    // One entry of a playlist file that is being loaded: an audio file, a CUE
    // virtual track, or a sheet (which stands for its album). Returns the rows
    // it gave and counts an entry whose file is gone in last_load_missing_.
    int addLoadedPath(const std::string& abs);

    // ── "Is this file already in the playlist?" - asked in exactly one place ──
    //
    // Library slice 15. Four call sites used to answer this with their own copy of
    // `e.path == p`, and a byte-exact compare is the wrong answer on Windows: the
    // same file reached through the goto bar as `c:\users\...` and through the
    // library as `C:\Users\...` produced two rows for one file. Measured in the
    // live config: five of fifty-nine saved entries were a second spelling of an
    // entry already present.
    //
    // Uses libidx::detail::foldPathKey - THE path-identity rule, and its fifth
    // user. Case- and separator-folded on Windows because NTFS is
    // case-insensitive; the IDENTITY on Linux, where two paths differing in case
    // may genuinely be two files. So this is a no-op on Linux by construction.
    //
    // IT FOLDS BYTES AND NEVER SPLITS A PATH. `song.flac`, `song.opus` and
    // `song.mp3` are three different strings, therefore three different files,
    // therefore three playlist rows - which is correct, and load-bearing: 349
    // groups of same-stem multi-format files live in the real collection, 12.6% of
    // the index. Nothing here may ever compare stems. See playlist_dedup_test
    // blocks 7 and 8, the second of which is the exact pair of bytes from the live
    // config that differs in case AND extension at once.
    //
    // Returns the existing row's index, or npos.
public:
    std::size_t indexOfPath(const std::string& path) const;
private:

    // Async loader internals
    // Reads tags on a thread of its own. It goes along when the rows go (swapRows), so
    // what it finds lands in the list that asked for it.
    struct Loader {
        // A refresh is for a row that is there already: where it was, and what it said then.
        struct Refresh { std::string path; std::size_t row = 0; std::string title; };
        struct Done    { PlaylistEntry entry; bool refresh = false; std::size_t row = 0; std::string title; };
        std::queue<std::string> work;           // files to add: they go first
        std::queue<Refresh>     again;
        std::queue<Done>        done;
        std::mutex        work_mutex, done_mutex;
        std::atomic<int>  pending { 0 };        // files still to be added
        std::atomic<bool> adding  { false };
        std::atomic<bool> running { false };
        std::atomic<bool> stop    { false };
        std::thread       thread;
        ~Loader() { stop.store(true); if (thread.joinable()) thread.join(); }
        void run();
        void start();
    };
    std::unique_ptr<Loader> loader_;
    Loader& loader() { if (!loader_) loader_ = std::make_unique<Loader>(); return *loader_; }
};
