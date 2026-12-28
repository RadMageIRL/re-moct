#ifndef REMOCT_BUILD_TARGET_H
#define REMOCT_BUILD_TARGET_H

// ─── What this build is for: platform and architecture ───────────────────────
// REMOCT_TARGET is "win-x64", "linux-x64", "linux-arm64", "linux-armhf", "mac-x64",
// "mac-arm64" or "web". It comes only from the macros the compiler defines for its
// TARGET, so a cross-compiled program names the computer it runs on and not the one
// that built it. No other header is included here: tests/build_target_test.cpp reads
// this file once for each target.
//
// Package names are a matter of tools/package-linux.sh and do not use this.

#if defined(__EMSCRIPTEN__)
#  define REMOCT_TARGET "web"
#else
#  if defined(_WIN32)
#    define REMOCT_PLATFORM "win"
#  elif defined(__APPLE__)
#    define REMOCT_PLATFORM "mac"
#  elif defined(__linux__)
#    define REMOCT_PLATFORM "linux"
#  else
#    define REMOCT_PLATFORM "other"
#  endif
   // ARM64 before x64: Microsoft's ARM64EC defines _M_X64 as well.
#  if defined(__aarch64__) || defined(_M_ARM64) || defined(_M_ARM64EC)
#    define REMOCT_ARCH "arm64"
#  elif defined(__x86_64__) || defined(_M_X64)
#    define REMOCT_ARCH "x64"
#  elif defined(__arm__) && defined(__ARM_PCS_VFP)
#    define REMOCT_ARCH "armhf"
#  elif defined(__arm__) || defined(_M_ARM)
#    define REMOCT_ARCH "arm"
#  elif defined(__i386__) || defined(_M_IX86)
#    define REMOCT_ARCH "x86"
#  else
#    define REMOCT_ARCH "unknown"
#  endif
#  define REMOCT_TARGET REMOCT_PLATFORM "-" REMOCT_ARCH
#endif

#endif // REMOCT_BUILD_TARGET_H
