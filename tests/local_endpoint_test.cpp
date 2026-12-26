// local_endpoint_test - core::ILocalEndpoint, the engine's own endpoint, on the
// system it is built for (a named pipe on Windows, a Unix socket on Linux).
//
// One listener per name; a second is told that one is running. Bytes go both
// ways in pieces of any size. Nothing waits for ever: a recv has a limit, a
// close from another thread wakes whoever waits, a client that does not read
// does not hold a sender. A name that was given up can be taken again. On
// Linux also: a socket left behind by an engine that died is no running engine,
// and a folder that is not ours alone is not used.
//
// Every name used here is the test's own (with its process number), never the
// program's, so a running engine is not touched.

#include "core/ILocalEndpoint.h"

#include <mutex>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <process.h>
#define getpid _getpid
#else
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

static int g_fail = 0, g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } } while (0)

using namespace core;
using Clock = std::chrono::steady_clock;
static long msSince(Clock::time_point t0) { return (long)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count(); }

// Reads exactly n bytes, or as many as come before the other side is gone.
static std::string readAll(ILocalConn& c, std::size_t n, int limit_ms = 5000) {
    std::string got; char buf[4096];
    const auto t0 = Clock::now();
    while (got.size() < n && msSince(t0) < limit_ms) {
        const int r = c.recv(buf, sizeof buf < n - got.size() ? sizeof buf : n - got.size(), 100);
        if (r < 0) break;
        got.append(buf, (std::size_t)r);
    }
    return got;
}

int main() {
#ifndef _WIN32
    // A runtime folder of the test's own, so that the user's is never touched.
    char tmpl[] = "/tmp/rmx-endpoint-test-XXXXXX";
    const char* base = mkdtemp(tmpl);
    if (!base) { std::printf("local_endpoint_test: no temporary folder\n"); return 1; }
    setenv("XDG_RUNTIME_DIR", base, 1);
#endif
    const std::string NAME = "rmx-test-" + std::to_string((long)getpid());

    // Names.
    CHECK(localNameOk("remoct-x") && localNameOk("a_B-9") && !localNameOk("") && !localNameOk("a/b") && !localNameOk("a b")
          && !localNameOk("..") && !localNameOk(std::string(41, 'a')) && localNameOk(std::string(40, 'a')));
    { ListenResult res; std::string why; CHECK(!listenLocal("../x", res, why) && res == ListenResult::Failed && why == "not a name for an endpoint"); }
    { std::string why; CHECK(!connectLocal("a\\b", why) && why == "not a name for an endpoint"); }
    CHECK(localEndpointPath(NAME).find(NAME) != std::string::npos);

    // Nobody listens yet.
    { std::string why; CHECK(!connectLocal(NAME, why) && why.empty()); }

    ListenResult res = ListenResult::Failed; std::string why;
    std::unique_ptr<ILocalListener> lis = listenLocal(NAME, res, why);
    CHECK(lis && res == ListenResult::Ok && why.empty());
    if (!lis) { std::printf("local_endpoint_test: can not listen (%s)\n", why.c_str()); return 1; }

    // A second listener under the same name: told, and the first is not harmed.
    { ListenResult r2; std::string w2; CHECK(!listenLocal(NAME, r2, w2) && r2 == ListenResult::AlreadyRunning); }

    // Nobody came: accept gives up in time.
    { const auto t0 = Clock::now(); CHECK(!lis->accept(150)); const long ms = msSince(t0); CHECK(ms >= 100 && ms < 2000); }

    // One client; bytes both ways, small and large, in whatever pieces.
    {
        std::unique_ptr<ILocalConn> cli = connectLocal(NAME, why);
        CHECK(cli && why.empty());
        std::unique_ptr<ILocalConn> srv = lis->accept(2000);
        CHECK(srv != nullptr);
        if (cli && srv) {
            CHECK(cli->send("hello", 5) && readAll(*srv, 5) == "hello");
            CHECK(srv->send("and back", 8) && readAll(*cli, 8) == "and back");
            { char b[8]; const auto t0 = Clock::now(); CHECK(cli->recv(b, sizeof b, 120) == 0); CHECK(msSince(t0) >= 80); }   // nothing came: 0, in time
            std::string big(300000, 'x');
            for (std::size_t i = 0; i < big.size(); ++i) big[i] = (char)('a' + (i * 7 + i / 251) % 26);
            std::string got;
            std::thread reader([&] { got = readAll(*srv, big.size(), 10000); });
            CHECK(cli->send(big.data(), big.size()));
            reader.join();
            CHECK(got == big);
            // The client goes away: the listener's end finds out, and a send to it fails.
            cli.reset();
            { char b[8]; int r = 0; const auto t0 = Clock::now(); while ((r = srv->recv(b, sizeof b, 100)) == 0 && msSince(t0) < 3000) {} CHECK(r == -1); }
            bool send_failed = false;
            for (int i = 0; i < 50 && !send_failed; ++i) send_failed = !srv->send("x", 1);
            CHECK(send_failed);
        }
    }

    // The last words before a goodbye are not lost: what one end wrote before it
    // closed is still read by the other, which is told only afterwards that it is over.
    {
        std::unique_ptr<ILocalConn> cli = connectLocal(NAME, why);
        std::unique_ptr<ILocalConn> srv = lis->accept(2000);
        CHECK(cli && srv);
        if (cli && srv) {
            CHECK(srv->send("goodbye, and why", 16));
            srv.reset();                                                               // closed at once, nothing waited for
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            CHECK(readAll(*cli, 16) == "goodbye, and why");
            char b[8]; int r = 0; const auto t0 = Clock::now(); while ((r = cli->recv(b, sizeof b, 100)) == 0 && msSince(t0) < 3000) {} CHECK(r == -1);
        }
    }

    // Three clients at once, each talks to its own end.
    {
        std::vector<std::unique_ptr<ILocalConn>> cl, sv;
        for (int i = 0; i < 3; ++i) { cl.push_back(connectLocal(NAME, why)); sv.push_back(lis->accept(2000)); }
        bool all = true; for (int i = 0; i < 3; ++i) all = all && cl[i] && sv[i];
        CHECK(all);
        if (all) {
            for (int i = 0; i < 3; ++i) { const std::string m = "client " + std::to_string(i); CHECK(cl[i]->send(m.data(), m.size())); }
            for (int i = 2; i >= 0; --i) CHECK(readAll(*sv[i], 8) == "client " + std::to_string(i));
            // The listener's end goes away: the client finds out.
            sv[1].reset();
            { char b[8]; int r = 0; const auto t0 = Clock::now(); while ((r = cl[1]->recv(b, sizeof b, 100)) == 0 && msSince(t0) < 3000) {} CHECK(r == -1); }
            CHECK(cl[0]->send("still", 5) && readAll(*sv[0], 5) == "still");          // the others are not disturbed
        }
    }

    // close() from another thread wakes a recv that waits ...
    {
        std::unique_ptr<ILocalConn> cli = connectLocal(NAME, why);
        std::unique_ptr<ILocalConn> srv = lis->accept(2000);
        CHECK(cli && srv);
        if (cli && srv) {
            std::atomic<int> r { 99 }; std::atomic<long> took { 0 };
            std::thread waiter([&] { char b[8]; const auto t0 = Clock::now(); int x; while ((x = srv->recv(b, sizeof b, 10000)) == 0) {} r = x; took = msSince(t0); });
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            srv->close();
            waiter.join();
            CHECK(r.load() == -1 && took.load() < 3000);
            CHECK(!srv->send("x", 1));                                                 // and a closed end sends nothing
        }
    }
    // ... and a client that does not read does not hold a sender for ever.
    {
        std::unique_ptr<ILocalConn> cli = connectLocal(NAME, why);
        std::unique_ptr<ILocalConn> srv = lis->accept(2000);
        CHECK(cli && srv);
        if (cli && srv) {
            const std::string chunk(65536, 'q');
            const auto t0 = Clock::now();
            bool failed = false; std::size_t sent = 0;
            while (!failed && msSince(t0) < 20000) { failed = !srv->send(chunk.data(), chunk.size()); if (!failed) sent += chunk.size(); }
            std::printf("   a client that reads nothing: %zu bytes were taken, then the sender gave up after %ld ms\n", sent, msSince(t0));
            CHECK(failed && msSince(t0) < 15000);
        }
    }
    // ... and an accept that waits.
    {
        std::atomic<bool> got { true }; std::atomic<long> took { 0 };
        std::thread waiter([&] { const auto t0 = Clock::now(); got = (lis->accept(10000) != nullptr); took = msSince(t0); });
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        lis->close();
        waiter.join();
        CHECK(!got.load() && took.load() < 3000 && lis->closed());
        CHECK(!lis->accept(100));
    }

    // The name was given up: nobody listens, and it can be taken again.
    lis.reset();
    { std::string w; CHECK(!connectLocal(NAME, w)); }
    lis = listenLocal(NAME, res, why);
    CHECK(lis && res == ListenResult::Ok);
    { std::unique_ptr<ILocalConn> cli = connectLocal(NAME, why); std::unique_ptr<ILocalConn> srv = lis ? lis->accept(2000) : nullptr;
      CHECK(cli && srv); if (cli && srv) CHECK(cli->send("again", 5) && readAll(*srv, 5) == "again"); }
    lis.reset();

    // A crowd: many clients at the same moment. Every one gets in; none is told
    // that nobody listens.
    {
        ListenResult r4; std::string w4; auto crowd = listenLocal(NAME + "-crowd", r4, w4); CHECK(crowd && r4 == ListenResult::Ok);
        std::atomic<bool> over { false }; std::atomic<int> in { 0 }, out { 0 }, served { 0 };
        std::thread host([&] { while (!over.load()) if (auto c = crowd->accept(50)) ++served; });
        std::vector<std::thread> v; std::mutex wm; std::string first_why;
        for (int k = 0; k < 16; ++k) v.emplace_back([&] { for (int i = 0; i < 100; ++i) { std::string w; if (connectLocal(NAME + "-crowd", w)) ++in; else { ++out; std::lock_guard<std::mutex> l(wm); if (first_why.empty()) first_why = w.empty() ? "nobody listens" : w; } } });
        for (auto& t : v) t.join();
        over.store(true); host.join(); crowd->close();
        std::printf("a crowd of 16: %d of 1600 got in%s%s\n", in.load(), out.load() ? ", the first other was told: " : "", first_why.c_str());
        CHECK(in.load() == 1600 && out.load() == 0);
    }

#ifndef _WIN32
    // Linux only. A socket left behind by an engine that died: no lock is held,
    // so it is nobody's. A client gets no answer from it, and a new listener
    // takes its place.
    {
        const std::string dir = std::string(base) + "/" + NAME, sock = dir + "/engine.sock";
        const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
        sockaddr_un a{}; a.sun_family = AF_UNIX; std::strncpy(a.sun_path, sock.c_str(), sizeof a.sun_path - 1);
        ::unlink(sock.c_str());
        CHECK(::bind(fd, (sockaddr*)&a, sizeof a) == 0);
        ::close(fd);                                                                    // the file stays, nobody is behind it
        struct stat st{}; CHECK(::stat(sock.c_str(), &st) == 0);
        { std::string w; CHECK(!connectLocal(NAME, w)); }
        lis = listenLocal(NAME, res, why);
        CHECK(lis && res == ListenResult::Ok);
        { std::unique_ptr<ILocalConn> cli = connectLocal(NAME, why); CHECK(cli != nullptr); }
        // What it made is closed to everyone else.
        CHECK(::stat(dir.c_str(), &st) == 0 && (st.st_mode & 0777) == 0700);
        CHECK(::stat(sock.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);
        lis.reset();
        CHECK(::stat(sock.c_str(), &st) != 0);                                          // a closed engine leaves no socket
    }
    // A folder that others can enter is not used, by a listener or by a client.
    {
        const std::string name2 = NAME + "-open", dir = std::string(base) + "/" + name2;
        CHECK(::mkdir(dir.c_str(), 0755) == 0);
        ::chmod(dir.c_str(), 0755);
        ListenResult r2; std::string w2;
        CHECK(!listenLocal(name2, r2, w2) && r2 == ListenResult::Failed && w2.find("open to other users") != std::string::npos);
        std::string w3; CHECK(!connectLocal(name2, w3) && w3.find("open to other users") != std::string::npos);
        ::rmdir(dir.c_str());
    }
    // A link in the place of the folder is not followed.
    {
        const std::string name3 = NAME + "-link", dir = std::string(base) + "/" + name3, target = std::string(base) + "/elsewhere";
        CHECK(::mkdir(target.c_str(), 0700) == 0 && ::symlink(target.c_str(), dir.c_str()) == 0);
        ListenResult r3; std::string w3;
        CHECK(!listenLocal(name3, r3, w3) && r3 == ListenResult::Failed && w3.find("is not a folder") != std::string::npos);
        ::unlink(dir.c_str()); ::rmdir(target.c_str());
    }
    // Without XDG_RUNTIME_DIR the folder is under /tmp and carries the user's number.
    {
        unsetenv("XDG_RUNTIME_DIR");
        CHECK(localEndpointPath("rmx-name") == "/tmp/rmx-name-" + std::to_string((unsigned long)geteuid()) + "/engine.sock");
        setenv("XDG_RUNTIME_DIR", "relative/path", 1);                                  // not absolute: not trusted
        CHECK(localEndpointPath("rmx-name") == "/tmp/rmx-name-" + std::to_string((unsigned long)geteuid()) + "/engine.sock");
        setenv("XDG_RUNTIME_DIR", base, 1);
    }
    {   // tidy: the test's own folder and what is left in it
        const std::string dir = std::string(base) + "/" + NAME;
        ::unlink((dir + "/engine.lock").c_str()); ::unlink((dir + "/engine.sock").c_str()); ::rmdir(dir.c_str());
        ::rmdir(base);
    }
#endif

    if (g_fail == 0) std::printf("local_endpoint_test: ALL PASS (%d checks)\n", g_checks);
    else             std::printf("local_endpoint_test: %d FAILURE(S) of %d checks\n", g_fail, g_checks);
    return g_fail != 0;
}
