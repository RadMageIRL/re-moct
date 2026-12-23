// private_temp.h - gives a test its own temp, config and state folders.
//
// The station cache, the logs and the app's config all live in folders the user's
// real RE-MOCT uses. A test that links code touching them declares one PrivateTemp
// first thing in main(), so it can neither read nor change the user's files, also
// when it is started by hand. The folder is new for each run and removed at the end.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <random>
#include <string>
#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

struct PrivateTemp {
    std::filesystem::path dir;

    PrivateTemp() {
        namespace fs = std::filesystem;
        std::random_device rd;
        const fs::path base = fs::temp_directory_path();
        for (int i = 0; i < 20 && dir.empty(); ++i) {
            const fs::path d = base / ("remoct-test-" + std::to_string(rd()));
            std::error_code ec;
            if (fs::create_directory(d, ec)) dir = d;      // false when it already exists
        }
        if (dir.empty()) { std::printf("FAIL: no private temp folder under %s\n", base.string().c_str()); std::exit(1); }
        for (const char* v : { "TMP", "TEMP", "TMPDIR", "APPDATA", "HOME", "XDG_STATE_HOME", "XDG_CONFIG_HOME" }) {
#ifdef _WIN32
            SetEnvironmentVariableA(v, dir.string().c_str());
            _putenv_s(v, dir.string().c_str());
#else
            setenv(v, dir.c_str(), 1);
#endif
        }
    }
    ~PrivateTemp() { std::error_code ec; std::filesystem::remove_all(dir, ec); }
    PrivateTemp(const PrivateTemp&)            = delete;
    PrivateTemp& operator=(const PrivateTemp&) = delete;

    bool holds(const std::string& path) const {
        std::error_code ec;
        return std::filesystem::equivalent(std::filesystem::path(path).parent_path(), dir, ec);
    }
};
