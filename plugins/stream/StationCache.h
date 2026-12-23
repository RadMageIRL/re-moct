// StationCache.h - the station cache file, shared safely with other programs.
//
// re-moct-iheart-stations.json lives in the temp folder and SniffIHeartRadio
// writes it too. Both programs follow the same protocol, and it only works while
// both keep to it:
//
//   lock     <file>.lock around read, change and replace. Windows: CreateFile
//            with no sharing, deleted on close. Linux: flock on a file that
//            stays, because removing it would race the next opener.
//   replace  write a new file beside it, then rename it over the old one, so a
//            reader never sees half a file.
//   damaged  a file that does not parse is copied to <file>.damaged-N first. It
//            can hold station names the user typed.
//
// Neither half is enough alone: a rename without the lock still loses entries,
// and a lock without the rename still shows readers half a file.
//
// Every wait here is short and bounded. This runs on the stream's producer
// thread and the cache is a convenience: when it is busy, update() says so and
// the caller tries again later, instead of holding up the audio.
//
// Header-only and free of any radio logic, so tests can drive it on any path.
#pragma once
#include "PortUtil.h"   // sleepMs (and windows.h on Windows)
#include "json.hpp"

#include <cstdio>
#include <filesystem>
#include <functional>
#include <random>
#include <string>

#ifndef _WIN32
#  include <cerrno>
#  include <fcntl.h>
#  include <sys/file.h>
#  include <unistd.h>
#endif

namespace station_cache {

using json = nlohmann::json;

enum class Read  { Ok, Missing, Damaged, Failed };
enum class Write { Ok, Busy, Failed };

inline constexpr int kLockWaitMs    = 250;   // whole budget for getting the lock
inline constexpr int kReplaceWaitMs = 250;   // Windows: a reader can block the rename

class Lock {
public:
    explicit Lock(const std::string& path, int wait_ms = kLockWaitMs) {
        const std::string name = path + ".lock";
        for (int waited = 0;; waited += 10) {
#ifdef _WIN32
            h_ = CreateFileA(name.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                             FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
#else
            fd_ = ::open(name.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
            if (fd_ >= 0 && ::flock(fd_, LOCK_EX | LOCK_NB) != 0) { ::close(fd_); fd_ = -1; }
#endif
            if (held() || waited >= wait_ms) return;
            port::sleepMs(10);
        }
    }
    ~Lock() {
        if (!held()) return;
#ifdef _WIN32
        CloseHandle(h_);
#else
        ::close(fd_);
#endif
    }
    Lock(const Lock&)            = delete;
    Lock& operator=(const Lock&) = delete;
#ifdef _WIN32
    bool held() const { return h_ != INVALID_HANDLE_VALUE; }
private:
    HANDLE h_ = INVALID_HANDLE_VALUE;
#else
    bool held() const { return fd_ >= 0; }
private:
    int fd_ = -1;
#endif
};

// The whole file as bytes. Windows opens it with FILE_SHARE_DELETE, so that
// reading does not make another program's rename fail.
inline Read readBytes(const std::string& path, std::string& out) {
    out.clear();
    char buf[8192];
#ifdef _WIN32
    HANDLE h = CreateFileA(path.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND ? Read::Missing : Read::Failed;
    DWORD n = 0; BOOL ok = TRUE;
    while ((ok = ReadFile(h, buf, sizeof buf, &n, nullptr)) != 0 && n > 0) out.append(buf, n);
    CloseHandle(h);
    return ok ? Read::Ok : Read::Failed;
#else
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return errno == ENOENT ? Read::Missing : Read::Failed;
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    const bool ok = std::ferror(f) == 0;
    std::fclose(f);
    return ok ? Read::Ok : Read::Failed;
#endif
}

// Read and parse. RE-MOCT 1.6.3 and older rewrite the file in place, so a file
// that does not parse may only be a write in progress: look again before calling
// it damaged. An empty file holds nothing worth keeping and counts as missing.
inline Read load(const std::string& path, json& root) {
    root = json::object();
    Read last = Read::Missing;
    for (int i = 0; i < 4; ++i) {
        if (i) port::sleepMs(30);
        std::string text;
        last = readBytes(path, text);
        if (last == Read::Missing) return last;
        if (last == Read::Failed)  continue;
        if (text.empty()) { last = Read::Missing; continue; }
        json j = json::parse(text, nullptr, /*allow_exceptions=*/false);
        if (!j.is_discarded() && j.is_object()) { root = std::move(j); return Read::Ok; }
        last = Read::Damaged;
    }
    return last;
}

// Read for display. The lock is taken here as well, because on Windows a rename
// fails while anyone has the file open, and SniffIHeartRadio 1.0.0-rc.1 does not
// try again. Without the lock the file is still read: it is whole either way.
inline Read loadShared(const std::string& path, json& root) {
    const Lock lock(path);
    return load(path, root);
}

// Copy a damaged file to the first free ".damaged-N" name. A copy that already
// has the same bytes is enough, so a file nobody repairs is kept only once.
inline bool keepDamaged(const std::string& path) {
    namespace fs = std::filesystem;
    std::string bytes, other;
    if (readBytes(path, bytes) != Read::Ok) return false;
    for (int n = 1; n < 100; ++n) {
        const std::string copy = path + ".damaged-" + std::to_string(n);
        std::error_code ec;
        if (fs::exists(copy, ec)) {
            if (readBytes(copy, other) == Read::Ok && other == bytes) return true;
            continue;
        }
        return fs::copy_file(path, copy, ec) && !ec;
    }
    return false;
}

inline bool replaceFile(const std::string& path, const std::string& data) {
    std::random_device rd;
    char tag[16];
    std::snprintf(tag, sizeof tag, "%08x", (unsigned)rd());
    const std::string tmp = path + ".tmp" + tag;
    bool ok = false;
    // "x": never opens an existing file or follows a link. /tmp is shared.
    if (std::FILE* f = std::fopen(tmp.c_str(), "wbx")) {
        ok = std::fwrite(data.data(), 1, data.size(), f) == data.size();
        ok = std::fclose(f) == 0 && ok;
    }
#ifdef _WIN32
    if (ok) {
        ok = false;
        for (int waited = 0; !ok && waited <= kReplaceWaitMs; waited += 10) {
            if (waited) port::sleepMs(10);
            ok = MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
        }
    }
#else
    ok = ok && std::rename(tmp.c_str(), path.c_str()) == 0;
#endif
    if (!ok) std::remove(tmp.c_str());
    return ok;
}

// One locked read, change and replace. `change` gets the current entries. The
// file is left alone when the lock is busy, when it cannot be read, or when it is
// damaged and could not be copied aside.
inline Write update(const std::string& path, const std::function<void(json&)>& change) {
    const Lock lock(path);
    if (!lock.held()) return Write::Busy;
    json root;
    const Read r = load(path, root);
    if (r == Read::Failed) return Write::Busy;
    if (r == Read::Damaged && !keepDamaged(path)) return Write::Failed;
    change(root);
    const std::string text = root.dump(2, ' ', false, json::error_handler_t::replace) + "\n";
    return replaceFile(path, text) ? Write::Ok : Write::Failed;
}

}  // namespace station_cache
