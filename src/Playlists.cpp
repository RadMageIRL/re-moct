#include "Playlists.h"

#include <algorithm>
#include <filesystem>
#include <set>
#include <system_error>

#include "Log.h"
#include "StringUtils.h"

namespace {
using Clock = std::chrono::steady_clock;
constexpr auto kEvery = std::chrono::seconds(1);       // one file is written at most this often
constexpr auto kRetry = std::chrono::seconds(10);
}

Playlists::Playlists(PlaylistManager& playing) : pl_(playing) {
    Slot s; s.id = 1; s.name = "Playlist 1"; s.read = true;
    slots_.push_back(std::move(s));
}
Playlists::~Playlists() = default;                     // the writer finishes what it was given

// ─── What there is ───────────────────────────────────────────────────────────────

std::size_t Playlists::placeOf(int id) const {
    for (std::size_t i = 0; i < slots_.size(); ++i) if (slots_[i].id == id) return i;
    return npos;
}
Playlists::Slot* Playlists::slot(int id) {
    const std::size_t i = placeOf(id);
    return i == npos ? nullptr : &slots_[i];
}
const std::string& Playlists::name(int id) const {
    static const std::string none;
    const std::size_t i = placeOf(id);
    return i == npos ? none : slots_[i].name;
}
PlaylistManager& Playlists::rows(int id) {
    Slot* s = slot(id);
    if (!s) s = &slots_.front();
    return s->parked ? *s->parked : pl_;
}
int Playlists::neighbour(int id, int step) const {
    const std::size_t i = placeOf(id);
    if (i == npos) return slots_.front().id;
    const int n = (int)slots_.size();
    return slots_[(std::size_t)((((int)i + step) % n + n) % n)].id;
}
void Playlists::each(const std::function<void(PlaylistManager&)>& f) {
    if (!has(playing_)) f(pl_);
    for (Slot& s : slots_) f(s.parked ? *s.parked : pl_);
}
std::string Playlists::freeName() const {
    for (int n = 1;; ++n) {
        const std::string s = "Playlist " + std::to_string(n);
        if (std::none_of(slots_.begin(), slots_.end(), [&](const Slot& x) { return x.name == s; })) return s;
    }
}

// ─── Changes ─────────────────────────────────────────────────────────────────────

// Repeat and shuffle belong to the playing object. The order of shuffle of a list that
// waits is made for the same setting, so it is still its own when the list comes back.
void Playlists::syncModes() {
    for (Slot& s : slots_)
        if (s.parked && s.parked->shuffle() != pl_.shuffle()) s.parked->setShuffle(pl_.shuffle());
}

int Playlists::add(const std::string& name) {
    // A number whose file is there belongs to another RE-MOCT that runs beside this one.
    std::error_code ec;
    do ++last_id_; while (writer_ && std::filesystem::exists(plstore::listFile(dir_, last_id_), ec));
    Slot s;
    s.id     = last_id_;
    s.name   = plstore::cleanName(name);
    if (s.name.empty()) s.name = freeName();
    s.parked = std::make_unique<PlaylistManager>();
    s.parked->setShuffle(pl_.shuffle());
    s.read   = true;
    slots_.push_back(std::move(s));
    ++rev_;
    return last_id_;
}

int Playlists::copy(int id, const std::string& name) {
    if (!has(id)) return 0;
    std::vector<PlaylistEntry> rows = this->rows(id).entries();
    // The rows of a disc that was loaded the old way are of that disc's stay in the drive.
    std::erase_if(rows, [](const PlaylistEntry& e) { return isLoadedCDPath(e.path); });
    const std::size_t current = this->rows(id).current();
    const int made = add(name);
    slot(made)->read = slot(id)->read;
    this->rows(made).restoreRows(std::move(rows), current);
    std::rotate(slots_.begin() + (std::ptrdiff_t)placeOf(id) + 1, slots_.end() - 1, slots_.end());
    return made;
}

bool Playlists::rename(int id, const std::string& name) {
    Slot* s = slot(id);
    const std::string clean = plstore::cleanName(name);
    if (!s || clean.empty()) return false;
    if (clean == s->name) return true;
    s->name = clean; s->named = true;
    ++rev_;
    return true;
}

bool Playlists::move(int id, int step) {
    const std::size_t i = placeOf(id);
    if (i == npos) return false;
    const std::ptrdiff_t to = (std::ptrdiff_t)i + step;
    if (to < 0 || to >= (std::ptrdiff_t)slots_.size() || to == (std::ptrdiff_t)i) return false;
    std::swap(slots_[i], slots_[(std::size_t)to]);
    ++rev_;
    return true;
}

bool Playlists::remove(int id) {
    const std::size_t i = placeOf(id);
    if (i == npos || slots_.size() < 2) return false;
    if (id == playing_) {
        PlaylistManager gone;
        pl_.swapRows(gone);
        playing_ = 0;
    }
    slots_.erase(slots_.begin() + (std::ptrdiff_t)i);
    if (shown_ == id) shown_ = slots_[std::min(i, slots_.size() - 1)].id;
    // The file first: an index that still names it is no harm, a file that nothing names
    // would come back.
    if (writer_) writer_->drop(plstore::listFile(dir_, id));
    ++rev_;
    return true;
}

bool Playlists::play(int id) {
    if (id == playing_) return true;
    Slot* to = slot(id);
    if (!to) return false;
    syncModes();
    if (Slot* from = slot(playing_)) {
        from->parked = std::make_unique<PlaylistManager>();
        from->parked->setShuffle(pl_.shuffle());
        pl_.swapRows(*from->parked);
    } else {
        PlaylistManager gone;                          // the rest of a list that was deleted
        gone.setShuffle(pl_.shuffle());
        pl_.swapRows(gone);
    }
    pl_.swapRows(*to->parked);
    to->parked.reset();
    playing_ = id;
    ++rev_;
    if (!to->read) { to->read = true; pl_.refreshAsync(); }
    return true;
}

void Playlists::shown(int id) {
    Slot* s = slot(id);
    if (!s) return;
    shown_ = id;
    if (!s->read) { s->read = true; rows(id).refreshAsync(); }
}

// ─── Kept on disk ────────────────────────────────────────────────────────────────

Playlists::Opened Playlists::open(const std::string& dir) {
    Opened out;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    plstore::Loaded l = plstore::load(dir);
    dir_    = dir;
    writer_ = std::make_unique<plstore::Writer>();
    writer_->known(l.texts);
    out.problems = l.problems;
    out.shown    = shown_;
    for (const std::string& p : l.problems) Log::writef("lists", "%s", p.c_str());
    last_id_ = std::max(last_id_, l.highest);
    out.fresh = l.fresh;
    if (l.lists.empty()) {
        // Files are there and none could be read: this one must not take the place of one.
        if (!l.fresh && l.highest > 0) { slots_.front().id = ++last_id_; playing_ = shown_ = out.shown = last_id_; }
        return out;
    }
    slots_.clear();
    playing_ = l.index.playing > 0 ? l.index.playing : l.index.viewed > 0 ? l.index.viewed : l.lists.front().id;
    shown_   = l.index.viewed  > 0 ? l.index.viewed  : l.lists.front().id;
    out.shown = shown_;
    for (std::size_t i = 0; i < l.lists.size(); ++i) {
        plstore::List& from = l.lists[i];
        std::vector<PlaylistEntry> rows;
        rows.reserve(from.rows.size());
        for (plstore::Row& r : from.rows) {
            if (cdid::isPath(r.entry.path)) out.notes.emplace_back(r.entry.path, r.note);
            rows.push_back(std::move(r.entry));
        }
        Slot s; s.id = from.id; s.name = from.name;
        s.named = std::find(l.damaged.begin(), l.damaged.end(), from.id) != l.damaged.end();   // it is written anew
        if (s.id != playing_) { s.parked = std::make_unique<PlaylistManager>(); s.parked->setShuffle(pl_.shuffle()); }
        PlaylistManager& to = s.parked ? *s.parked : pl_;
        to.restoreRows(std::move(rows), l.index.order[i].row);
        s.saved = to.rowsRevision();
        slots_.push_back(std::move(s));
    }
    ++rev_;
    return out;
}

std::string Playlists::textOf(const Slot& s) {
    plstore::List l; l.id = s.id; l.name = s.name;
    for (const PlaylistEntry& e : (s.parked ? *s.parked : pl_).entries()) {
        if (isLoadedCDPath(e.path)) continue;          // a disc that was loaded the old way
        plstore::Row r { e, {} };
        if (notes_ && cdid::isPath(e.path)) if (const cdid::Note* n = notes_(e.path)) r.note = *n;
        l.rows.push_back(std::move(r));
    }
    return plstore::formatList(l);
}

std::string Playlists::textOfIndex() {
    plstore::Index x; x.viewed = shown_; x.playing = playing_;
    for (const Slot& s : slots_) {
        const PlaylistManager& p = s.parked ? *s.parked : pl_;
        const auto path = p.currentPath();
        const bool lasts = path && !isLoadedCDPath(*path);
        x.order.push_back({ s.id, lasts ? p.current() : 0, lasts ? *path : std::string() });
    }
    return plstore::formatIndex(x);
}

void Playlists::write(bool all) {
    if (!writer_) return;
    const auto now = Clock::now();
    if (const auto failed = writer_->failed(); !failed.empty()) {
        for (Slot& s : slots_) if (failed.count(plstore::listFile(dir_, s.id))) s.named = true;
        if (failed.count(plstore::indexFile(dir_))) index_.clear();
        for (const auto& f : failed)                   // a list that was deleted and is still there
            if (f.first != plstore::indexFile(dir_)
                && std::none_of(slots_.begin(), slots_.end(), [&](const Slot& s) { return plstore::listFile(dir_, s.id) == f.first; }))
                undropped_.insert(f.first);
        retry_at_ = now + kRetry;
        for (const auto& f : failed) Log::writef("lists", "not saved: %s: %s", f.first.c_str(), f.second.c_str());
        if (!failing_) { failing_ = true; error_ = failed.begin()->second; }
    }
    if (!all && now < retry_at_) return;
    for (const std::string& f : undropped_) writer_->drop(f);
    undropped_.clear();
    bool lists = false;
    for (Slot& s : slots_) {
        const std::uint64_t rev = (s.parked ? *s.parked : pl_).rowsRevision();
        if (!s.named && rev == s.saved) continue;
        if (!all && s.at != Clock::time_point{} && now - s.at < kEvery) continue;
        writer_->put(plstore::listFile(dir_, s.id), textOf(s));
        s.named = false; s.saved = rev; s.at = now;
        lists = true;
    }
    if (all || lists || index_at_ == Clock::time_point{} || now - index_at_ >= kEvery) {
        std::string x = textOfIndex();
        if (x != index_) { writer_->put(plstore::indexFile(dir_), x); index_ = std::move(x); index_at_ = now; }
        else if (!lists && failing_ && now >= retry_at_ + std::chrono::seconds(2)) failing_ = false;      // everything is on disk again
    }
}

bool Playlists::tick() {
    syncModes();
    bool changed = false;
    each([&](PlaylistManager& p) { changed = p.drainPending() || changed; });
    write(false);
    return changed;
}

void Playlists::save() {
    if (!writer_) return;
    write(true);
    writer_->flush();
    if (const auto failed = writer_->failed(); !failed.empty())
        for (const auto& f : failed) Log::writef("lists", "not saved: %s: %s", f.first.c_str(), f.second.c_str());
}

std::string Playlists::takeKept() {
    std::string names;
    if (writer_) for (const std::string& n : writer_->kept()) {
        Log::writef("lists", "changed by two players, the other version is kept: %s", n.c_str());
        names += (names.empty() ? "" : ", ") + n;
    }
    return names;
}

std::string Playlists::takeError() {
    std::string e;
    std::swap(e, error_);
    return e;
}
