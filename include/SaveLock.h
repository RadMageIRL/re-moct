#pragma once
// SaveLock.h - two players that save the same file take turns.
#include <string>
#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#else
#  include <fcntl.h>
#  include <sys/file.h>
#  include <unistd.h>
#endif

// One player at a time between reading the file and replacing it. A lock that can not be
// had in three seconds (a network home, a player that hangs) does not stop the saving.
class SaveLock {
public:
    explicit SaveLock(const std::string& path) {
#ifdef _WIN32
        for (const ULONGLONG t0 = GetTickCount64(); h_ == INVALID_HANDLE_VALUE && GetTickCount64() - t0 < 3000; ) {
            h_ = CreateFileA(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h_ == INVALID_HANDLE_VALUE) { if (GetLastError() != ERROR_SHARING_VIOLATION) break; Sleep(1); }
        }
#else
        fd_ = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        for (int i = 0; fd_ >= 0 && i < 1500 && ::flock(fd_, LOCK_EX | LOCK_NB) != 0; ++i) ::usleep(2000);
#endif
    }
    ~SaveLock() {
#ifdef _WIN32
        if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
#else
        if (fd_ >= 0) ::close(fd_);
#endif
    }
    SaveLock(const SaveLock&)            = delete;
    SaveLock& operator=(const SaveLock&) = delete;
private:
#ifdef _WIN32
    HANDLE h_ = INVALID_HANDLE_VALUE;
#else
    int fd_ = -1;
#endif
};
