// LocalEndpointUnix.cpp - core::ILocalEndpoint on Linux: a Unix socket in a
// folder of the user's own. Experimental (detachable engine).
//
//   The folder   $XDG_RUNTIME_DIR/<name> when that variable names an absolute
//                folder, else /tmp/<name>-<uid>. Made with mode 0700. Before it
//                is used it is looked at without following a link: it must be a
//                real folder, owned by this user, with no access for anyone
//                else. A folder that fails this is somebody else's or a trap,
//                and nothing is put into it.
//   One engine   <folder>/engine.lock is locked (flock) for as long as the
//                listener lives. A second listener can not get the lock and is
//                told that an engine is running. A lock nobody holds means the
//                socket beside it is left over from an engine that died: it is
//                removed before the new one is bound.
//   Only me      The socket has mode 0600 in a 0700 folder, and each client's
//                user is asked of the kernel (SO_PEERCRED) and compared. A
//                client asks the same of the listener.
//   No signal    MSG_NOSIGNAL on every send: a client that went away is a
//                false return, not a SIGPIPE that kills the engine.
#ifdef __linux__

#include "core/ILocalEndpoint.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstring>

namespace platform::lnx {

namespace {

std::string folderFor(const std::string& name) {
    const char* x = std::getenv("XDG_RUNTIME_DIR");
    if (x && x[0] == '/') return std::string(x) + "/" + name;
    return "/tmp/" + name + "-" + std::to_string((unsigned long)::geteuid());
}

// The folder exists, is a real folder, is ours and is closed to everyone else.
bool folderIsOurs(const std::string& dir, std::string& why) {
    struct stat st{};
    if (::lstat(dir.c_str(), &st) != 0) { why = "the folder " + dir + " can not be read"; return false; }
    if (!S_ISDIR(st.st_mode))           { why = dir + " is not a folder"; return false; }
    if (st.st_uid != ::geteuid())       { why = "the folder " + dir + " belongs to another user"; return false; }
    if ((st.st_mode & 077) != 0)        { why = "the folder " + dir + " is open to other users"; return false; }
    return true;
}

bool peerIsMe(int fd) {
    struct ucred cred{};
    socklen_t len = sizeof cred;
    if (::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0 || len != sizeof cred) return false;
    return cred.uid == ::geteuid();
}

bool fillAddress(const std::string& path, sockaddr_un& a) {
    std::memset(&a, 0, sizeof a);
    a.sun_family = AF_UNIX;
    if (path.size() >= sizeof a.sun_path) return false;      // a path that does not fit is not cut short
    std::memcpy(a.sun_path, path.c_str(), path.size() + 1);
    return true;
}

class Conn final : public core::ILocalConn {
public:
    explicit Conn(int fd) : fd_(fd) {
        // A client that does not read must not hold a sender for ever.
        struct timeval tv{}; tv.tv_sec = 5;
        ::setsockopt(fd_, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    }
    ~Conn() override { close(); const int fd = fd_.exchange(-1); if (fd >= 0) ::close(fd); }

    bool send(const void* data, std::size_t len) override {
        const char* p = static_cast<const char*>(data);
        while (len > 0) {
            const int fd = fd_.load();
            if (fd < 0 || closed_.load()) return false;
            const ssize_t n = ::send(fd, p, len, MSG_NOSIGNAL);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return false;                           // gone, or did not take it in five seconds
            p += n; len -= static_cast<std::size_t>(n);
        }
        return true;
    }

    int recv(void* out, std::size_t max, int timeout_ms) override {
        const int fd = fd_.load();
        if (fd < 0 || closed_.load()) return -1;
        pollfd p{}; p.fd = fd; p.events = POLLIN;
        int r;
        do { r = ::poll(&p, 1, timeout_ms); } while (r < 0 && errno == EINTR);
        if (r < 0) return -1;
        if (r == 0) return closed_.load() ? -1 : 0;
        ssize_t n;
        do { n = ::recv(fd, out, max, 0); } while (n < 0 && errno == EINTR);
        if (n <= 0) return -1;                                  // 0: the other side closed
        return static_cast<int>(n);
    }

    void close() override {
        if (closed_.exchange(true)) return;
        const int fd = fd_.load();
        if (fd >= 0) ::shutdown(fd, SHUT_RDWR);                 // wakes a poll or a send in another thread
    }

private:
    std::atomic<int>  fd_;
    std::atomic<bool> closed_ { false };
};

class Listener final : public core::ILocalListener {
public:
    Listener(int fd, int lock_fd, std::string sock_path) : fd_(fd), lock_fd_(lock_fd), sock_path_(std::move(sock_path)) {}
    ~Listener() override {
        close();
        const int fd = fd_.exchange(-1);
        if (fd >= 0) ::close(fd);
        if (lock_fd_ >= 0) ::close(lock_fd_);                   // gives the lock up; the lock file stays
    }

    std::unique_ptr<core::ILocalConn> accept(int timeout_ms) override {
        const int fd = fd_.load();
        if (fd < 0 || closed_.load()) return nullptr;
        pollfd p{}; p.fd = fd; p.events = POLLIN;
        int r;
        do { r = ::poll(&p, 1, timeout_ms); } while (r < 0 && errno == EINTR);
        if (r <= 0 || closed_.load()) return nullptr;
        const int c = ::accept4(fd, nullptr, nullptr, SOCK_CLOEXEC);
        if (c < 0) return nullptr;
        if (!peerIsMe(c)) { ::close(c); return nullptr; }       // another user's process: not let in
        return std::make_unique<Conn>(c);
    }

    void close() override {
        if (closed_.exchange(true)) return;
        const int fd = fd_.load();
        if (fd >= 0) ::shutdown(fd, SHUT_RDWR);
        ::unlink(sock_path_.c_str());                           // nobody finds a closed engine
    }
    bool closed() const override { return closed_.load(); }

private:
    std::atomic<int>  fd_;
    int               lock_fd_;
    std::string       sock_path_;
    std::atomic<bool> closed_ { false };
};

} // namespace
} // namespace platform::lnx

namespace core {

std::string localEndpointPath(const std::string& name) {
    return platform::lnx::folderFor(name) + "/engine.sock";
}

std::unique_ptr<ILocalListener> listenLocal(const std::string& name, ListenResult& result, std::string& why) {
    using namespace platform::lnx;
    result = ListenResult::Failed; why.clear();
    if (!localNameOk(name)) { why = "not a name for an endpoint"; return nullptr; }
    const std::string dir = folderFor(name);
    if (::mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST) { why = "the folder " + dir + " can not be made"; return nullptr; }
    if (!folderIsOurs(dir, why)) return nullptr;

    const std::string lock_path = dir + "/engine.lock", sock_path = dir + "/engine.sock";
    const int lock_fd = ::open(lock_path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (lock_fd < 0) { why = "the lock file can not be opened"; return nullptr; }
    if (::flock(lock_fd, LOCK_EX | LOCK_NB) != 0) {
        ::close(lock_fd);
        result = ListenResult::AlreadyRunning;
        return nullptr;
    }
    // The lock is ours: whatever socket lies here belongs to nobody alive.
    ::unlink(sock_path.c_str());
    sockaddr_un a;
    if (!fillAddress(sock_path, a)) { ::close(lock_fd); why = "the path of the endpoint is too long"; return nullptr; }
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) { ::close(lock_fd); why = "no socket"; return nullptr; }
    const mode_t old = ::umask(0177);                           // the socket is born 0600
    const int b = ::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a);
    ::umask(old);
    if (b != 0 || ::chmod(sock_path.c_str(), 0600) != 0 || ::listen(fd, 8) != 0) {
        ::close(fd); ::unlink(sock_path.c_str()); ::close(lock_fd);
        why = "the endpoint can not be bound";
        return nullptr;
    }
    result = ListenResult::Ok;
    return std::make_unique<Listener>(fd, lock_fd, sock_path);
}

std::unique_ptr<ILocalConn> connectLocal(const std::string& name, std::string& why) {
    using namespace platform::lnx;
    why.clear();
    if (!localNameOk(name)) { why = "not a name for an endpoint"; return nullptr; }
    const std::string dir = folderFor(name);
    struct stat st{};
    if (::lstat(dir.c_str(), &st) != 0) return nullptr;         // no folder: no engine
    if (!folderIsOurs(dir, why)) return nullptr;
    sockaddr_un a;
    if (!fillAddress(dir + "/engine.sock", a)) { why = "the path of the endpoint is too long"; return nullptr; }
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) { why = "no socket"; return nullptr; }
    int r;
    do { r = ::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a); } while (r != 0 && errno == EINTR);
    if (r != 0) { ::close(fd); return nullptr; }                // nobody listens (or a socket nobody is behind)
    if (!peerIsMe(fd)) { ::close(fd); why = "what listens there is not this user's"; return nullptr; }
    return std::make_unique<Conn>(fd);
}

} // namespace core

#endif // __linux__
