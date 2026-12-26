// LocalEndpointWin.cpp - core::ILocalEndpoint on Windows: a named pipe of the
// user's own. Experimental (detachable engine).
//
//   The name     \\.\pipe\<name>-<16 hex digits made from the user's SID>, so
//                that two users of one machine have two endpoints.
//   One engine   The first instance of the pipe is created with
//                FILE_FLAG_FIRST_PIPE_INSTANCE: a second creator fails, and is
//                told that an engine is running when the pipe that is there is
//                this user's. A pipe dies with its process, so there is no
//                stale endpoint to clean up.
//   Only me      The pipe's security descriptor names this user as owner and
//                gives access to this user alone; nothing is inherited. Remote
//                clients are rejected by the pipe itself. A client looks at the
//                owner of what it has connected to before it says anything: a
//                pipe that somebody else made first under this name is not
//                talked to.
//   No waiting for ever. Every read, write and accept is overlapped and has a
//                limit or can be cancelled from another thread.
#ifdef _WIN32

#include "core/ILocalEndpoint.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace platform::win {

namespace {

// This user's SID, as bytes and as text.
bool currentUser(std::vector<BYTE>& sid, std::wstring& text) {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
    DWORD need = 0;
    GetTokenInformation(tok, TokenUser, nullptr, 0, &need);
    std::vector<BYTE> buf(need);
    const bool ok = need > 0 && GetTokenInformation(tok, TokenUser, buf.data(), need, &need);
    CloseHandle(tok);
    if (!ok) return false;
    PSID p = reinterpret_cast<TOKEN_USER*>(buf.data())->User.Sid;
    const DWORD len = GetLengthSid(p);
    sid.assign(reinterpret_cast<BYTE*>(p), reinterpret_cast<BYTE*>(p) + len);
    LPWSTR s = nullptr;
    if (!ConvertSidToStringSidW(p, &s)) return false;
    text = s;
    LocalFree(s);
    return true;
}

std::wstring pipePath(const std::string& name, const std::wstring& sid_text) {
    std::uint64_t h = 1469598103934665603ULL;                   // FNV-1a over the SID's text
    for (wchar_t c : sid_text) { h ^= static_cast<std::uint64_t>(c); h *= 1099511628211ULL; }
    wchar_t hex[20];
    std::swprintf(hex, 20, L"%016llx", static_cast<unsigned long long>(h));
    std::wstring p = L"\\\\.\\pipe\\";
    for (unsigned char c : name) p += static_cast<wchar_t>(c);
    p += L"-";
    p += hex;
    return p;
}

// True when the pipe behind `h` is owned by the user with `sid`.
bool ownedBy(HANDLE h, const std::vector<BYTE>& sid) {
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (GetSecurityInfo(h, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr, nullptr, &sd) != ERROR_SUCCESS)
        return false;
    const bool same = owner && EqualSid(owner, const_cast<PSID>(static_cast<const void*>(sid.data())));
    LocalFree(sd);
    return same;
}

class Conn final : public core::ILocalConn {
public:
    Conn(HANDLE h, bool /*server_end*/) : h_(h) {
        rd_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        wr_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }
    ~Conn() override {
        close();
        if (reading_) { DWORD n = 0; CancelIoEx(h_, &rov_); GetOverlappedResult(h_, &rov_, &n, TRUE); }   // the system lets go of the buffer
        // The handle is closed and the pipe is NOT disconnected first: a
        // disconnect throws away what the other side has not read yet, and the
        // last thing written to a client is the sentence that says why it is
        // being let go. Closed like this, the other side still reads what was
        // written and is then told that the pipe is broken.
        CloseHandle(h_);
        if (rd_) CloseHandle(rd_);
        if (wr_) CloseHandle(wr_);
        if (stop_) CloseHandle(stop_);
    }

    bool send(const void* data, std::size_t len) override {
        const char* p = static_cast<const char*>(data);
        while (len > 0) {
            if (closed_.load()) return false;
            OVERLAPPED ov{}; ov.hEvent = wr_;
            ResetEvent(wr_);
            DWORD n = 0;
            const DWORD chunk = len > 65536 ? 65536 : static_cast<DWORD>(len);
            if (!WriteFile(h_, p, chunk, nullptr, &ov)) {
                if (GetLastError() != ERROR_IO_PENDING) return false;
                // A client that does not read must not hold a sender for ever.
                if (WaitForSingleObject(wr_, 5000) != WAIT_OBJECT_0) {
                    CancelIoEx(h_, &ov);
                    GetOverlappedResult(h_, &ov, &n, TRUE);
                    return false;
                }
            }
            if (!GetOverlappedResult(h_, &ov, &n, TRUE) || n == 0) return false;
            p += n; len -= n;
        }
        return true;
    }

    // One read is always under way, into a buffer of this side's; a call waits
    // for it no longer than it may and leaves it standing when nothing came. So
    // data is given on at the moment it arrives. (The first version looked every
    // 5 ms, which on Windows is a timer tick or two: 10 to 30 ms a round trip,
    // nothing for a command line and too much for an interface.)
    int recv(void* out, std::size_t max, int timeout_ms) override {
        if (have_ == 0) {
            if (closed_.load()) return -1;
            if (!reading_) {
                rov_ = OVERLAPPED{}; rov_.hEvent = rd_;
                ResetEvent(rd_);
                if (!ReadFile(h_, buf_, sizeof buf_, nullptr, &rov_) && GetLastError() != ERROR_IO_PENDING) return -1;     // the other side is gone
                reading_ = true;
            }
            const HANDLE what[2] = { rd_, stop_ };
            const DWORD w = WaitForMultipleObjects(2, what, FALSE, timeout_ms < 0 ? 0 : static_cast<DWORD>(timeout_ms));
            if (w == WAIT_TIMEOUT) return 0;
            if (w != WAIT_OBJECT_0) return -1;                                    // closed from another thread
            reading_ = false;
            DWORD n = 0;
            if (!GetOverlappedResult(h_, &rov_, &n, TRUE) || n == 0) return -1;
            have_ = n; from_ = 0;
        }
        const DWORD n = have_ < max ? have_ : static_cast<DWORD>(max);
        std::memcpy(out, buf_ + from_, n);
        from_ += n; have_ -= n;
        return static_cast<int>(n);
    }

    void close() override {
        if (closed_.exchange(true)) return;
        SetEvent(stop_);                                        // wakes a read that waits
        CancelIoEx(h_, nullptr);                                // and a write
    }

private:
    HANDLE            h_;
    HANDLE            rd_ = nullptr, wr_ = nullptr, stop_ = nullptr;
    std::atomic<bool> closed_ { false };
    // The reading thread's own.
    OVERLAPPED        rov_ {};
    bool              reading_ = false;
    DWORD             have_ = 0, from_ = 0;
    char              buf_[16384];
};

class Listener final : public core::ILocalListener {
public:
    Listener(std::wstring path, std::wstring sddl, HANDLE first)
        : path_(std::move(path)), sddl_(std::move(sddl)), next_(first) {
        ev_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }
    ~Listener() override {
        close();
        if (next_ != INVALID_HANDLE_VALUE) { CancelIoEx(next_, nullptr); CloseHandle(next_); }
        if (ev_) CloseHandle(ev_);
    }

    static HANDLE makeInstance(const std::wstring& path, const std::wstring& sddl, bool first) {
        PSECURITY_DESCRIPTOR sd = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr))
            return INVALID_HANDLE_VALUE;
        SECURITY_ATTRIBUTES sa{}; sa.nLength = sizeof sa; sa.lpSecurityDescriptor = sd; sa.bInheritHandle = FALSE;
        const HANDLE h = CreateNamedPipeW(path.c_str(),
            PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0),
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
            PIPE_UNLIMITED_INSTANCES, 65536, 65536, 0, &sa);
        const DWORD err = GetLastError();
        LocalFree(sd);
        SetLastError(err);
        return h;
    }

    std::unique_ptr<core::ILocalConn> accept(int timeout_ms) override {
        if (closed_.load() || next_ == INVALID_HANDLE_VALUE) return nullptr;
        for (int again = 0; !pending_ && again < 64; ++again) {
            ov_ = OVERLAPPED{}; ov_.hEvent = ev_;
            ResetEvent(ev_);
            if (ConnectNamedPipe(next_, &ov_)) { SetEvent(ev_); pending_ = true; break; }       // connected at once
            const DWORD e = GetLastError();
            if (e == ERROR_PIPE_CONNECTED) { SetEvent(ev_); pending_ = true; }      // a client was already there
            else if (e == ERROR_IO_PENDING) pending_ = true;
            else if (e == ERROR_NO_DATA) DisconnectNamedPipe(next_);                // a client came and went before anybody looked: wait for the next
            else return nullptr;
        }
        if (!pending_) return nullptr;
        if (WaitForSingleObject(ev_, timeout_ms < 0 ? 0 : static_cast<DWORD>(timeout_ms)) != WAIT_OBJECT_0) return nullptr;
        if (closed_.load()) return nullptr;
        pending_ = false;
        const HANDLE got = next_;
        // The next client needs an instance of its own. If none can be made the
        // listener is at its end, but the client that came is still served.
        next_ = makeInstance(path_, sddl_, false);
        return std::make_unique<Conn>(got, /*server_end=*/true);
    }

    void close() override {
        if (closed_.exchange(true)) return;
        if (ev_) SetEvent(ev_);                                 // wakes an accept that waits
    }
    bool closed() const override { return closed_.load(); }

private:
    std::wstring      path_, sddl_;
    HANDLE            next_ = INVALID_HANDLE_VALUE;             // the instance the next client will get
    HANDLE            ev_ = nullptr;
    OVERLAPPED        ov_ {};
    bool              pending_ = false;
    std::atomic<bool> closed_ { false };
};

constexpr ULONGLONG kBusyMs = 5000;
HANDLE openClientEnd(const std::wstring& path, DWORD& err) {
    // There is one free instance at a time, and whoever is first has it. With
    // many clients at once a client can come second again and again: it is the
    // time that ends the attempts, not their number.
    const ULONGLONG until = GetTickCount64() + kBusyMs;
    for (;;) {
        const HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                     FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
        if (h != INVALID_HANDLE_VALUE) { err = 0; return h; }
        err = GetLastError();
        const ULONGLONG now = GetTickCount64();
        if (err != ERROR_PIPE_BUSY || now >= until) return INVALID_HANDLE_VALUE;
        WaitNamedPipeW(path.c_str(), static_cast<DWORD>(until - now));      // every instance is taken: wait for the next one
    }
}

} // namespace
} // namespace platform::win

namespace core {

std::string localEndpointPath(const std::string& name) {
    std::vector<BYTE> sid; std::wstring sid_text;
    if (!platform::win::currentUser(sid, sid_text)) return "\\\\.\\pipe\\" + name;
    const std::wstring w = platform::win::pipePath(name, sid_text);
    std::string out;
    for (wchar_t c : w) out += static_cast<char>(c);            // the path is ASCII by construction
    return out;
}

std::unique_ptr<ILocalListener> listenLocal(const std::string& name, ListenResult& result, std::string& why) {
    using namespace platform::win;
    result = ListenResult::Failed; why.clear();
    if (!localNameOk(name)) { why = "not a name for an endpoint"; return nullptr; }
    std::vector<BYTE> sid; std::wstring sid_text;
    if (!currentUser(sid, sid_text)) { why = "the current user can not be read"; return nullptr; }
    const std::wstring path = pipePath(name, sid_text);
    // Owner: this user. Access: this user, everything; nobody else, nothing; nothing inherited.
    const std::wstring sddl = L"O:" + sid_text + L"D:P(A;;GA;;;" + sid_text + L")";
    const HANDLE first = Listener::makeInstance(path, sddl, true);
    if (first == INVALID_HANDLE_VALUE) {
        const DWORD e = GetLastError();
        if (e == ERROR_ACCESS_DENIED || e == ERROR_PIPE_BUSY) {
            // The name is taken. By this user's engine, or by somebody else's process?
            DWORD ce = 0;
            const HANDLE probe = openClientEnd(path, ce);
            if (probe != INVALID_HANDLE_VALUE) {
                const bool mine = ownedBy(probe, sid);
                CloseHandle(probe);
                if (mine) { result = ListenResult::AlreadyRunning; return nullptr; }
            }
            why = "the name of the endpoint is taken by a process that is not this user's";
            return nullptr;
        }
        why = "the endpoint can not be made (error " + std::to_string(e) + ")";
        return nullptr;
    }
    result = ListenResult::Ok;
    return std::make_unique<Listener>(path, sddl, first);
}

std::unique_ptr<ILocalConn> connectLocal(const std::string& name, std::string& why) {
    using namespace platform::win;
    why.clear();
    if (!localNameOk(name)) { why = "not a name for an endpoint"; return nullptr; }
    std::vector<BYTE> sid; std::wstring sid_text;
    if (!currentUser(sid, sid_text)) { why = "the current user can not be read"; return nullptr; }
    DWORD err = 0;
    const HANDLE h = openClientEnd(pipePath(name, sid_text), err);
    if (h == INVALID_HANDLE_VALUE) {
        if (err == ERROR_ACCESS_DENIED) why = "what listens there is not this user's";
        if (err == ERROR_PIPE_BUSY)     why = "the engine is there, but it takes no new client";
        return nullptr;                                         // otherwise: nobody listens
    }
    if (!ownedBy(h, sid)) { CloseHandle(h); why = "what listens there is not this user's"; return nullptr; }
    return std::make_unique<Conn>(h, /*server_end=*/false);
}

} // namespace core

#endif // _WIN32
