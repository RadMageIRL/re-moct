// linux_session_test - the player and the account it runs in (Linux).
//
//   1. the log folder is made in an account that has not even ~/.local
//   2. what notify-send writes does not reach the terminal
//   3. SIGTERM, SIGHUP and SIGINT ask the player to end; a second one ends it at once;
//      what the caller ignores (nohup) stays ignored
#include "Leave.h"
#include "PortUtil.h"
#include "core/INotify.h"
#include "private_temp.h"

#include <cstdio>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

// The signal a child ends with after what body does, or -1 if it comes to its end.
template <class F> static int endsWith(F body) {
    std::fflush(stdout);
    const pid_t c = fork();
    if (c == 0) { body(); _exit(0); }
    int st = 0;
    waitpid(c, &st, 0);
    return WIFSIGNALED(st) ? WTERMSIG(st) : -1;
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    PrivateTemp temp;

    unsetenv("XDG_STATE_HOME");
    CHECK(!fs::exists(temp.dir / ".local"));
    const std::string logs = port::logDir();
    CHECK(logs == (temp.dir / ".local/state" / REMOCT_STATE_DIR).string() + "/");
    CHECK(fs::is_directory(logs));
    std::ofstream(logs + "x") << "x";
    CHECK(fs::exists(logs + "x"));

    {   // a notify-send that complains, as the real one does where no service answers
        const fs::path bin = temp.dir / "bin", mark = temp.dir / "ran", said = temp.dir / "said";
        fs::create_directory(bin);
        std::ofstream(bin / "notify-send") << "#!/bin/sh\necho to stdout\necho to stderr >&2\n: > '" << mark.string() << "'\n";
        chmod((bin / "notify-send").c_str(), 0755);
        setenv("PATH", (bin.string() + ":" + std::getenv("PATH")).c_str(), 1);
        const int out = dup(1), err = dup(2), f = open(said.c_str(), O_CREAT | O_RDWR | O_TRUNC, 0600);
        dup2(f, 1); dup2(f, 2);
        core::notifier().notify("title", "body");
        for (int i = 0; i < 500 && !fs::exists(mark); ++i) port::sleepMs(10);
        port::sleepMs(100);
        dup2(out, 1); dup2(err, 2);
        CHECK(fs::exists(mark));                               // it did run
        std::ifstream in(said);
        const std::string t((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (!t.empty()) std::printf("on the terminal: %s\n", t.c_str());
        CHECK(t.empty());
    }

    for (const int sig : { SIGTERM, SIGHUP, SIGINT }) {
        CHECK(endsWith([&] { leave::listen(); raise(sig); if (!leave::asked().load()) raise(SIGKILL); }) == -1);
        CHECK(endsWith([&] { leave::listen(); raise(sig); raise(sig); }) == sig);
        CHECK(endsWith([&] { std::signal(sig, SIG_IGN); leave::listen(); raise(sig); raise(sig); if (leave::asked().load()) raise(SIGKILL); }) == -1);
    }
    CHECK(!leave::asked().load());

    std::printf(g_fail ? "linux_session_test: %d FAILURE(S)\n" : "linux_session_test: ALL PASS\n", g_fail);
    return g_fail ? 1 : 0;
}
