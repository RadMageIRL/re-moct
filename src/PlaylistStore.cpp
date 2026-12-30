#include "PlaylistStore.h"
#include "SaveLock.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <system_error>

#ifdef _WIN32
#  include <windows.h>
#else
#  include <fcntl.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif

#include "StringUtils.h"

namespace fs = std::filesystem;

namespace plstore {
namespace {

constexpr const char* kListHead  = "re-moct playlist ";
constexpr const char* kIndexHead = "re-moct playlists ";
constexpr int         kFormat    = 1;

// A field may hold anything a file name may hold, a line break too.
std::string esc(const std::string& s) {
    std::string o; o.reserve(s.size());
    for (char c : s) switch (c) {
        case '\\': o += "\\\\"; break;
        case '\t': o += "\\t";  break;
        case '\n': o += "\\n";  break;
        case '\r': o += "\\r";  break;
        default:   o += c;
    }
    return o;
}
std::string unesc(const std::string& s) {
    std::string o; o.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\\' || i + 1 >= s.size()) { o += s[i]; continue; }
        switch (s[++i]) {
            case 't': o += '\t'; break;
            case 'n': o += '\n'; break;
            case 'r': o += '\r'; break;
            default:  o += s[i];
        }
    }
    return o;
}
std::vector<std::string> fields(const std::string& s) {
    std::vector<std::string> out(1);
    for (char c : s) { if (c == '\t') out.emplace_back(); else out.back() += c; }
    for (auto& f : out) f = unesc(f);
    return out;
}
bool number(const std::string& s, long long& n) {
    if (s.empty() || s.size() > 12 || !std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; })) return false;
    n = std::stoll(s);
    return true;
}

// The lines of a text; a last one without its end is given as well.
template <class F> void eachLine(const std::string& text, F f) {
    for (std::size_t at = 0; at < text.size();) {
        std::size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        f(line);
        at = end + 1;
    }
}

// The first line: does this version know the format?
Read head(const std::string& line, const char* kind) {
    long long v = 0;
    if (line.rfind(kind, 0) != 0 || !number(line.substr(std::strlen(kind)), v) || v < 1) return Read::Damaged;
    return v > kFormat ? Read::Newer : Read::Ok;
}

bool readFile(const std::string& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return !f.bad();
}

} // namespace

std::string cleanName(const std::string& s) {
    std::string o;
    for (unsigned char c : s) o += c < 0x20 || c == 0x7f ? ' ' : (char)c;
    const std::size_t a = o.find_first_not_of(' ');
    if (a == std::string::npos) return {};
    o = o.substr(a, o.find_last_not_of(' ') - a + 1);
    std::size_t chars = 0, i = 0;
    for (; i < o.size(); ++i)
        if (((unsigned char)o[i] & 0xC0) != 0x80 && ++chars > 100) break;       // never through a character
    o.resize(i);
    while (!o.empty() && o.back() == ' ') o.pop_back();
    return o;
}

std::string listFile(const std::string& dir, int id) {
    return (fs::path(dir) / (std::to_string(id) + ".list")).string();
}
std::string indexFile(const std::string& dir) { return (fs::path(dir) / "index").string(); }

// ─── The formats ─────────────────────────────────────────────────────────────────

std::string formatList(const List& l) {
    std::string o = kListHead + std::to_string(kFormat) + "\nname=" + esc(l.name) + "\n";
    for (const Row& r : l.rows) {
        const PlaylistEntry& e = r.entry;
        if (cdid::isPath(e.path))
            o += "cd=" + esc(e.path) + "\t" + std::to_string(std::max(0, e.duration_sec)) + "\t" + (r.note.assumed ? "1" : "0")
               + "\t" + esc(r.note.artist) + "\t" + esc(r.note.title) + "\t" + esc(r.note.album) + "\t" + esc(e.display_title) + "\n";
        else
            o += "row=" + esc(e.path) + "\t" + std::to_string(std::max(0, e.duration_sec)) + "\t" + esc(e.display_title) + "\n";
    }
    return o + "end=" + std::to_string(l.rows.size()) + "\n";
}

Read parseList(const std::string& text, List& out) {
    out.name.clear(); out.rows.clear();
    Read r = Read::Damaged; bool first = true, whole = false;
    eachLine(text, [&](const std::string& line) {
        if (first) { first = false; r = head(line, kListHead); return; }
        if (r == Read::Newer || line.empty()) return;
        whole = false;                                      // the end is the last line
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) { r = Read::Damaged; return; }
        const std::string key = line.substr(0, eq);
        const std::vector<std::string> f = fields(line.substr(eq + 1));
        long long n = 0;
        if (key == "name") out.name = cleanName(f[0]);
        else if (key == "row" && f.size() >= 3 && !f[0].empty() && number(f[1], n))
            out.rows.push_back({ { f[0], f[2], (int)std::min(n, 1LL << 30) }, {} });
        else if (key == "cd" && f.size() >= 7 && cdid::isPath(f[0]) && number(f[1], n)) {
            Row row { { f[0], f[6], (int)std::min(n, 1LL << 30) }, {} };
            row.note.duration_sec = row.entry.duration_sec; row.note.assumed = f[2] != "0";
            row.note.artist = f[3]; row.note.title = f[4]; row.note.album = f[5];
            out.rows.push_back(std::move(row));
        }
        else if (key == "end") whole = number(f[0], n) && n == (long long)out.rows.size();
        else r = Read::Damaged;
    });
    return r == Read::Ok && !whole ? Read::Damaged : r;
}

std::string formatIndex(const Index& i) {
    std::string o = kIndexHead + std::to_string(kFormat) + "\n";
    for (const Place& p : i.order) o += "list=" + std::to_string(p.id) + "\t" + std::to_string(p.row) + "\t" + esc(p.path) + "\n";
    return o + "viewed=" + std::to_string(i.viewed) + "\nplaying=" + std::to_string(i.playing)
             + "\nend=" + std::to_string(i.order.size()) + "\n";
}

Read parseIndex(const std::string& text, Index& out) {
    out = {};
    Read r = Read::Damaged; bool first = true, whole = false;
    eachLine(text, [&](const std::string& line) {
        if (first) { first = false; r = head(line, kIndexHead); return; }
        if (r == Read::Newer || line.empty()) return;
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) { r = Read::Damaged; return; }
        const std::string key = line.substr(0, eq);
        const std::vector<std::string> f = fields(line.substr(eq + 1));
        long long a = 0, b = 0;
        if (key == "list" && f.size() >= 3 && number(f[0], a) && a > 0 && a < (1 << 30) && number(f[1], b))
            out.order.push_back({ (int)a, (std::size_t)b, f[2] });
        else if (key == "viewed"  && number(f[0], a) && a < (1 << 30)) out.viewed  = (int)a;
        else if (key == "playing" && number(f[0], a) && a < (1 << 30)) out.playing = (int)a;
        else if (key == "end") whole = number(f[0], a) && a == (long long)out.order.size();
        else r = Read::Damaged;
    });
    return r == Read::Ok && !whole ? Read::Damaged : r;
}

// ─── One file, whole or not at all ───────────────────────────────────────────────

bool writeFile(const std::string& path, const std::string& content, std::string* error) {
#ifdef _WIN32
    const std::string tmp = path + "." + std::to_string(GetCurrentProcessId()) + ".tmp";
    const std::wstring wtmp = fs::path(tmp).wstring(), wpath = fs::path(path).wstring();
    auto fail = [&](const char* what) {
        const DWORD e = GetLastError();
        DeleteFileW(wtmp.c_str());
        if (error) *error = std::string(what) + ": " + std::system_category().message((int)e);
        return false;
    };
    HANDLE h = CreateFileW(wtmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return fail("create");
    for (std::size_t at = 0; at < content.size();) {
        DWORD n = 0;
        if (!WriteFile(h, content.data() + at, (DWORD)std::min<std::size_t>(content.size() - at, 1u << 20), &n, nullptr) || n == 0) {
            const DWORD e = GetLastError(); CloseHandle(h); SetLastError(e); return fail("write");
        }
        at += n;
    }
    if (!FlushFileBuffers(h)) { const DWORD e = GetLastError(); CloseHandle(h); SetLastError(e); return fail("flush"); }
    if (!CloseHandle(h)) return fail("close");
    // A virus scanner or a backup may have the old file open for a moment.
    for (int attempt = 0; !MoveFileExW(wtmp.c_str(), wpath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH); ++attempt) {
        const DWORD e = GetLastError();
        if (attempt >= 20 || (e != ERROR_ACCESS_DENIED && e != ERROR_SHARING_VIOLATION)) { SetLastError(e); return fail("replace"); }
        Sleep(25);
    }
    return true;
#else
    const std::string tmp = path + "." + std::to_string((long)getpid()) + ".tmp";
    auto fail = [&](const char* what, int fd) {
        const int e = errno;
        if (fd >= 0) ::close(fd);
        ::unlink(tmp.c_str());
        if (error) *error = std::string(what) + ": " + std::strerror(e);
        return false;
    };
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return fail("create", -1);
    for (std::size_t at = 0; at < content.size();) {
        const ssize_t n = ::write(fd, content.data() + at, content.size() - at);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return fail("write", fd);
        at += (std::size_t)n;
    }
    if (::fsync(fd) != 0) return fail("flush", fd);
    if (::close(fd) != 0) return fail("close", -1);
    if (::rename(tmp.c_str(), path.c_str()) != 0) return fail("replace", -1);
    // The new name has to reach the disk too. A file system that can not do that is no error.
    const int d = ::open(fs::path(path).parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (d >= 0) { (void)::fsync(d); ::close(d); }
    return true;
#endif
}

// ─── Reading them all ────────────────────────────────────────────────────────────

Loaded load(const std::string& dir) {
    Loaded out;
    std::error_code ec;
    std::set<int> files;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        std::error_code e2;
        // Left behind by a program that was ended while it wrote. An hour: another one may be writing now.
        if (name.size() > 4 && name.compare(name.size() - 4, 4, ".tmp") == 0) {
            const auto age = fs::file_time_type::clock::now() - fs::last_write_time(it->path(), e2);
            if (!e2 && age > std::chrono::hours(1)) fs::remove(it->path(), e2);
            continue;
        }
        long long id = 0;
        if (name.size() > 5 && name.compare(name.size() - 5, 5, ".list") == 0 && number(name.substr(0, name.size() - 5), id)
            && id > 0 && id < (1 << 30) && std::to_string(id) + ".list" == name) files.insert((int)id);
    }
    out.highest = files.empty() ? 0 : *files.rbegin();

    std::string text;
    const bool has_index = readFile(indexFile(dir), text);
    out.fresh = files.empty() && !has_index;
    if (out.fresh) return out;
    // The file as it was found is kept beside the one that takes its place.
    auto keep = [&](const std::string& file, const char* what) {
        std::string kept;
        for (int n = 1; n < 100 && kept.empty(); ++n)
            if (const std::string c = file + what + (n > 1 ? std::to_string(n) : ""); !fs::exists(c, ec)) kept = c;
        if (!kept.empty()) fs::copy_file(file, kept, ec);
        return kept;
    };
    Index index;
    if (has_index)
        if (const Read r = parseIndex(text, index); r != Read::Ok) {
            keep(indexFile(dir), r == Read::Newer ? ".newer" : ".damaged");
            out.problems.push_back(r == Read::Newer ? "the index was written by a newer version" : "the index is damaged, the lists are read by their numbers");
        }

    // In the order of the index, then what it does not name.
    std::vector<Place> want;
    for (const Place& p : index.order)
        if (files.erase(p.id) > 0) want.push_back(p);
        else out.problems.push_back("list " + std::to_string(p.id) + " is in the index and has no file");
    for (int id : files) want.push_back({ id, 0, {} });

    for (const Place& p : want) {
        List l; l.id = p.id;
        const std::string file = listFile(dir, p.id);
        if (!readFile(file, text)) { out.problems.push_back("list " + std::to_string(p.id) + " can not be read"); continue; }
        out.texts[file] = text;
        switch (parseList(text, l)) {
            case Read::Ok: break;
            case Read::Newer:
                out.problems.push_back("list " + std::to_string(p.id) + " was written by a newer version, it is left alone");
                continue;
            case Read::Damaged: {
                // What can be read is used, and the file as it was found is kept beside it.
                const std::string kept = keep(file, ".damaged");
                out.damaged.push_back(p.id);
                out.problems.push_back("list " + std::to_string(p.id) + " is damaged, " + std::to_string(l.rows.size())
                                       + " rows were read, a copy is " + kept);
                break;
            }
        }
        l.id = p.id;
        if (l.name.empty()) l.name = "Playlist " + std::to_string(p.id);
        // The current row, by its path: the number alone may be older than the list.
        Place at = p;
        if (at.row >= l.rows.size() || l.rows[at.row].entry.path != at.path) {
            const auto it = std::find_if(l.rows.begin(), l.rows.end(), [&](const Row& r) { return r.entry.path == at.path; });
            if (it != l.rows.end()) at.row = (std::size_t)(it - l.rows.begin());
            else if (at.row >= l.rows.size()) at.row = 0;
        }
        out.index.order.push_back(at);
        out.lists.push_back(std::move(l));
    }
    auto known = [&](int id) { return std::any_of(out.lists.begin(), out.lists.end(), [&](const List& l) { return l.id == id; }) ? id : 0; };
    out.index.viewed  = known(index.viewed);
    out.index.playing = known(index.playing);
    return out;
}

// ─── The thread that writes ──────────────────────────────────────────────────────

Writer::~Writer() {
    { std::lock_guard<std::mutex> l(m_); end_ = true; }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();                 // what waits is written first
}

void Writer::add(Op op) {
    {
        std::lock_guard<std::mutex> l(m_);
        ops_.erase(std::remove_if(ops_.begin(), ops_.end(), [&](const Op& o) { return o.path == op.path; }), ops_.end());
        ops_.push_back(std::move(op));
        if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
    }
    wake_.notify_all();
}
void Writer::put(const std::string& path, std::string content) { add({ path, std::move(content), false }); }
void Writer::drop(const std::string& path)                     { add({ path, {}, true }); }

void Writer::known(std::map<std::string, std::string> texts) {
    std::lock_guard<std::mutex> l(m_);
    known_ = std::move(texts);
}

std::vector<std::string> Writer::kept() {
    std::lock_guard<std::mutex> l(m_);
    std::vector<std::string> out;
    std::swap(out, kept_);
    return out;
}

// On the writing thread. known_ and other_ are used by it alone once it runs.
bool Writer::keepOther(const Op& op) {
    const fs::path file(op.path);
    if (file.extension() != ".list") return true;                 // the index is worth no copy
    std::string now;
    if (!readFile(op.path, now)) return true;                     // not there: nothing to lose
    const auto k = known_.find(op.path);
    if (now == op.content || (k != known_.end() && now == k->second)) return true;
    auto paths = [](const List& l) { std::vector<std::string> v; for (const Row& r : l.rows) v.push_back(r.entry.path); return v; };
    List theirs, last, mine;
    if (parseList(now, theirs) != Read::Ok) return true;          // load() has looked after a damaged one
    auto same = [&](const List& l) { return l.name == theirs.name && paths(l) == paths(theirs); };
    // Lengths and titles that were read meanwhile are no change of the list.
    if (k != known_.end() && parseList(k->second, last) == Read::Ok && same(last)) return true;
    if (!op.drop && parseList(op.content, mine) == Read::Ok && same(mine)) return true;
    if (theirs.rows.empty()) return true;

    // The same list grown further goes into the same file.
    std::string to;
    if (const auto o = other_.find(op.path); o != other_.end()) {
        List before; std::string text;
        if (readFile(o->second, text) && parseList(text, before) == Read::Ok && before.name == cleanName(theirs.name.substr(0, 90) + " (2)")) {
            const auto have = paths(theirs), had = paths(before);
            if (std::all_of(had.begin(), had.end(), [&](const std::string& p) { return std::find(have.begin(), have.end(), p) != have.end(); }))
                to = o->second;
        }
    }
    const std::string name = cleanName(theirs.name.substr(0, 90) + " (2)");
    const bool fresh = to.empty();
    std::string why;
    if (fresh) {
        int id = 0;
        std::error_code ec;
        for (fs::directory_iterator it(file.parent_path(), ec), end; !ec && it != end; it.increment(ec))
            if (long long n = 0; it->path().extension() == ".list" && number(it->path().stem().string(), n) && n < (1 << 30)) id = std::max(id, (int)n);
        to = listFile(file.parent_path().string(), id + 1);
    }
    theirs.name = name;
    if (!writeFile(to, formatList(theirs), &why)) return false;
    // Not among the known ones: should this player give the same number to a list that is
    // not written yet, the kept one moves on to the next number.
    other_[op.path] = to;
    if (fresh) { std::lock_guard<std::mutex> l(m_); kept_.push_back(theirs.name); }
    return true;
}

void Writer::flush() {
    std::unique_lock<std::mutex> l(m_);
    idle_.wait(l, [&] { return ops_.empty() && !busy_; });
}

std::map<std::string, std::string> Writer::failed() {
    std::lock_guard<std::mutex> l(m_);
    std::map<std::string, std::string> out;
    std::swap(out, failed_);
    return out;
}

void Writer::run() {
    std::unique_lock<std::mutex> l(m_);
    while (true) {
        wake_.wait(l, [&] { return end_ || !ops_.empty(); });
        if (ops_.empty()) return;
        const Op op = std::move(ops_.front());
        ops_.pop_front();
        busy_ = true;
        l.unlock();
        std::string why; bool ok = true;
        {
        const SaveLock one_at_a_time((fs::path(op.path).parent_path() / "lock").string());
        if (!keepOther(op)) {
            ok = false; why = "another player has changed it, and its version could not be kept";
        } else if (op.drop) {
            std::error_code ec;
            fs::remove(op.path, ec);
            if (ec) { ok = false; why = "remove: " + ec.message(); }
        } else ok = writeFile(op.path, op.content, &why);
        if (ok) known_[op.path] = op.drop ? std::string() : op.content;
        }
        l.lock();
        busy_ = false;
        if (ok) failed_.erase(op.path); else failed_[op.path] = why;
        if (ops_.empty()) idle_.notify_all();
    }
}

} // namespace plstore
