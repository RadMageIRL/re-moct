// build_target_test.cpp : the platform and architecture in the version text.
//
//  1. The version text of this build, which the title bar, --version and the About
//     screen share, is "v<version>-<target>".
//  2. The target of this build is the one CMake builds for (REMOCT_EXPECT_TARGET),
//     which it knows from the toolchain and not from the compiler's macros.
//  3. include/BuildTarget.h gives the right name for every target. It is read again
//     here with the macros of each, so all are checked on any computer.
//  4. With the program as argument: `remoct --version` prints exactly that text.
#include <cstdio>
#include <string>
#include "Version.h"

static const std::string kTag = REMOCT_VERSION_TAG;
static const std::string kTarget = REMOCT_TARGET;
static const std::string kVersion = REMOCT_VERSION;

#ifdef _WIN32
#define REMOCT_POPEN _popen
#define REMOCT_PCLOSE _pclose
#else
#define REMOCT_POPEN popen
#define REMOCT_PCLOSE pclose
#endif

static int failures = 0;
static void same(const char* what, const std::string& got, const std::string& want) {
    if (got == want) return;
    ++failures;
    std::printf("FAIL %s: \"%s\" instead of \"%s\"\n", what, got.c_str(), want.c_str());
}

static std::string outputOf(const std::string& program) {
#ifdef _WIN32
    const std::string command = "\"\"" + program + "\" --version\"";   // cmd.exe takes the outer pair away
#else
    const std::string command = "\"" + program + "\" --version";
#endif
    std::string out;
    if (FILE* p = REMOCT_POPEN(command.c_str(), "r")) {
        for (int c; (c = std::fgetc(p)) != EOF;) if (c != '\r') out += (char)c;
        REMOCT_PCLOSE(p);
    }
    return out;
}

// From here on the macros are not those of this compiler any more: no other header.

// win-x64, MinGW
#undef REMOCT_BUILD_TARGET_H
#undef REMOCT_PLATFORM
#undef REMOCT_ARCH
#undef REMOCT_TARGET
#undef _WIN32
#undef __APPLE__
#undef __linux__
#undef __EMSCRIPTEN__
#undef __aarch64__
#undef __x86_64__
#undef __arm__
#undef __ARM_PCS_VFP
#undef __i386__
#undef _M_ARM64
#undef _M_ARM64EC
#undef _M_X64
#undef _M_ARM
#undef _M_IX86
#define _WIN32 1
#define __x86_64__ 1
#include "BuildTarget.h"
static const char k_win_x64[] = REMOCT_TARGET;

// win-x64, MSVC
#undef REMOCT_BUILD_TARGET_H
#undef REMOCT_PLATFORM
#undef REMOCT_ARCH
#undef REMOCT_TARGET
#undef _WIN32
#undef __APPLE__
#undef __linux__
#undef __EMSCRIPTEN__
#undef __aarch64__
#undef __x86_64__
#undef __arm__
#undef __ARM_PCS_VFP
#undef __i386__
#undef _M_ARM64
#undef _M_ARM64EC
#undef _M_X64
#undef _M_ARM
#undef _M_IX86
#define _WIN32 1
#define _M_X64 1
#include "BuildTarget.h"
static const char k_win_x64_ms[] = REMOCT_TARGET;

// win-arm64, MSVC
#undef REMOCT_BUILD_TARGET_H
#undef REMOCT_PLATFORM
#undef REMOCT_ARCH
#undef REMOCT_TARGET
#undef _WIN32
#undef __APPLE__
#undef __linux__
#undef __EMSCRIPTEN__
#undef __aarch64__
#undef __x86_64__
#undef __arm__
#undef __ARM_PCS_VFP
#undef __i386__
#undef _M_ARM64
#undef _M_ARM64EC
#undef _M_X64
#undef _M_ARM
#undef _M_IX86
#define _WIN32 1
#define _M_ARM64 1
#include "BuildTarget.h"
static const char k_win_arm64[] = REMOCT_TARGET;

// win-arm64, MSVC, ARM64EC
#undef REMOCT_BUILD_TARGET_H
#undef REMOCT_PLATFORM
#undef REMOCT_ARCH
#undef REMOCT_TARGET
#undef _WIN32
#undef __APPLE__
#undef __linux__
#undef __EMSCRIPTEN__
#undef __aarch64__
#undef __x86_64__
#undef __arm__
#undef __ARM_PCS_VFP
#undef __i386__
#undef _M_ARM64
#undef _M_ARM64EC
#undef _M_X64
#undef _M_ARM
#undef _M_IX86
#define _WIN32 1
#define _M_ARM64EC 1
#define _M_X64 1
#include "BuildTarget.h"
static const char k_win_arm64ec[] = REMOCT_TARGET;

// linux-x64
#undef REMOCT_BUILD_TARGET_H
#undef REMOCT_PLATFORM
#undef REMOCT_ARCH
#undef REMOCT_TARGET
#undef _WIN32
#undef __APPLE__
#undef __linux__
#undef __EMSCRIPTEN__
#undef __aarch64__
#undef __x86_64__
#undef __arm__
#undef __ARM_PCS_VFP
#undef __i386__
#undef _M_ARM64
#undef _M_ARM64EC
#undef _M_X64
#undef _M_ARM
#undef _M_IX86
#define __linux__ 1
#define __x86_64__ 1
#include "BuildTarget.h"
static const char k_linux_x64[] = REMOCT_TARGET;

// linux-arm64
#undef REMOCT_BUILD_TARGET_H
#undef REMOCT_PLATFORM
#undef REMOCT_ARCH
#undef REMOCT_TARGET
#undef _WIN32
#undef __APPLE__
#undef __linux__
#undef __EMSCRIPTEN__
#undef __aarch64__
#undef __x86_64__
#undef __arm__
#undef __ARM_PCS_VFP
#undef __i386__
#undef _M_ARM64
#undef _M_ARM64EC
#undef _M_X64
#undef _M_ARM
#undef _M_IX86
#define __linux__ 1
#define __aarch64__ 1
#include "BuildTarget.h"
static const char k_linux_arm64[] = REMOCT_TARGET;

// linux-armhf, Debian armhf
#undef REMOCT_BUILD_TARGET_H
#undef REMOCT_PLATFORM
#undef REMOCT_ARCH
#undef REMOCT_TARGET
#undef _WIN32
#undef __APPLE__
#undef __linux__
#undef __EMSCRIPTEN__
#undef __aarch64__
#undef __x86_64__
#undef __arm__
#undef __ARM_PCS_VFP
#undef __i386__
#undef _M_ARM64
#undef _M_ARM64EC
#undef _M_X64
#undef _M_ARM
#undef _M_IX86
#define __linux__ 1
#define __arm__ 1
#define __ARM_PCS_VFP 1
#include "BuildTarget.h"
static const char k_linux_armhf[] = REMOCT_TARGET;

// linux-arm, ARM without hardware floating point calls
#undef REMOCT_BUILD_TARGET_H
#undef REMOCT_PLATFORM
#undef REMOCT_ARCH
#undef REMOCT_TARGET
#undef _WIN32
#undef __APPLE__
#undef __linux__
#undef __EMSCRIPTEN__
#undef __aarch64__
#undef __x86_64__
#undef __arm__
#undef __ARM_PCS_VFP
#undef __i386__
#undef _M_ARM64
#undef _M_ARM64EC
#undef _M_X64
#undef _M_ARM
#undef _M_IX86
#define __linux__ 1
#define __arm__ 1
#include "BuildTarget.h"
static const char k_linux_arm[] = REMOCT_TARGET;

// mac-x64, Intel
#undef REMOCT_BUILD_TARGET_H
#undef REMOCT_PLATFORM
#undef REMOCT_ARCH
#undef REMOCT_TARGET
#undef _WIN32
#undef __APPLE__
#undef __linux__
#undef __EMSCRIPTEN__
#undef __aarch64__
#undef __x86_64__
#undef __arm__
#undef __ARM_PCS_VFP
#undef __i386__
#undef _M_ARM64
#undef _M_ARM64EC
#undef _M_X64
#undef _M_ARM
#undef _M_IX86
#define __APPLE__ 1
#define __x86_64__ 1
#include "BuildTarget.h"
static const char k_mac_x64[] = REMOCT_TARGET;

// mac-arm64, Apple Silicon
#undef REMOCT_BUILD_TARGET_H
#undef REMOCT_PLATFORM
#undef REMOCT_ARCH
#undef REMOCT_TARGET
#undef _WIN32
#undef __APPLE__
#undef __linux__
#undef __EMSCRIPTEN__
#undef __aarch64__
#undef __x86_64__
#undef __arm__
#undef __ARM_PCS_VFP
#undef __i386__
#undef _M_ARM64
#undef _M_ARM64EC
#undef _M_X64
#undef _M_ARM
#undef _M_IX86
#define __APPLE__ 1
#define __aarch64__ 1
#include "BuildTarget.h"
static const char k_mac_arm64[] = REMOCT_TARGET;

// web
#undef REMOCT_BUILD_TARGET_H
#undef REMOCT_PLATFORM
#undef REMOCT_ARCH
#undef REMOCT_TARGET
#undef _WIN32
#undef __APPLE__
#undef __linux__
#undef __EMSCRIPTEN__
#undef __aarch64__
#undef __x86_64__
#undef __arm__
#undef __ARM_PCS_VFP
#undef __i386__
#undef _M_ARM64
#undef _M_ARM64EC
#undef _M_X64
#undef _M_ARM
#undef _M_IX86
#define __EMSCRIPTEN__ 1
#include "BuildTarget.h"
static const char k_web[] = REMOCT_TARGET;

// web, a browser build names no computer
#undef REMOCT_BUILD_TARGET_H
#undef REMOCT_PLATFORM
#undef REMOCT_ARCH
#undef REMOCT_TARGET
#undef _WIN32
#undef __APPLE__
#undef __linux__
#undef __EMSCRIPTEN__
#undef __aarch64__
#undef __x86_64__
#undef __arm__
#undef __ARM_PCS_VFP
#undef __i386__
#undef _M_ARM64
#undef _M_ARM64EC
#undef _M_X64
#undef _M_ARM
#undef _M_IX86
#define __EMSCRIPTEN__ 1
#define __linux__ 1
#define __x86_64__ 1
#include "BuildTarget.h"
static const char k_web_linux[] = REMOCT_TARGET;

int main(int argc, char** argv) {
    same("the version text", kTag, "v" + kVersion + "-" + kTarget);
#ifdef REMOCT_EXPECT_TARGET
    same("the target of this build", kTarget, REMOCT_EXPECT_TARGET);
#endif
    same("_WIN32 __x86_64__", k_win_x64, "win-x64");
    same("_WIN32 _M_X64", k_win_x64_ms, "win-x64");
    same("_WIN32 _M_ARM64", k_win_arm64, "win-arm64");
    same("_WIN32 _M_ARM64EC _M_X64", k_win_arm64ec, "win-arm64");
    same("__linux__ __x86_64__", k_linux_x64, "linux-x64");
    same("__linux__ __aarch64__", k_linux_arm64, "linux-arm64");
    same("__linux__ __arm__ __ARM_PCS_VFP", k_linux_armhf, "linux-armhf");
    same("__linux__ __arm__", k_linux_arm, "linux-arm");
    same("__APPLE__ __x86_64__", k_mac_x64, "mac-x64");
    same("__APPLE__ __aarch64__", k_mac_arm64, "mac-arm64");
    same("__EMSCRIPTEN__", k_web, "web");
    same("__EMSCRIPTEN__ __linux__ __x86_64__", k_web_linux, "web");
    if (argc > 1) same("--version", outputOf(argv[1]), "RE-MOCT " + kTag + "\n");
    if (failures) { std::printf("build_target_test: %d FAILURE(S)\n", failures); return 1; }
    std::printf("build_target_test: passed (%s)\n", kTag.c_str());
    return 0;
}
