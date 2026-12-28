# Building RE-MOCT

RE-MOCT builds on **Windows** (MSYS2 UCRT64) and **Linux** (Debian Trixie) with
**CMake + Ninja**. The GitHub Actions matrix in [`.github/workflows/ci.yml`](.github/workflows/ci.yml)
- a `debian:trixie` container job and a `windows` MSYS2 UCRT64 job, both required green -
is the **canonical source of truth** for dependencies and build steps. If this file and
CI ever disagree, CI wins.

Reference environments:
- Windows 11 · MSYS2 UCRT64 · GCC 16.1
- Debian Trixie · GCC 14.2

The single-header dependencies **miniaudio** (`lib/miniaudio.h`, 0.11.26 with one small
local patch, see [`lib/MINIAUDIO.md`](lib/MINIAUDIO.md)) and **nlohmann/json**
(`lib/json.hpp`), plus the vendored public-domain MD5 (`lib/md5.{c,h}`), are checked into
the repo - no separate download step.

---

## Windows (MSYS2 UCRT64)

1. Install [MSYS2](https://www.msys2.org/) and open a **UCRT64** shell.
2. Install the toolchain and libraries:

   ```bash
   pacman -S --needed \
     mingw-w64-ucrt-x86_64-gcc \
     mingw-w64-ucrt-x86_64-cmake \
     mingw-w64-ucrt-x86_64-ninja \
     mingw-w64-ucrt-x86_64-pkgconf \
     mingw-w64-ucrt-x86_64-ncurses \
     mingw-w64-ucrt-x86_64-taglib \
     mingw-w64-ucrt-x86_64-flac \
     mingw-w64-ucrt-x86_64-lame \
     mingw-w64-ucrt-x86_64-libebur128 \
     mingw-w64-ucrt-x86_64-fdk-aac \
     mingw-w64-ucrt-x86_64-opus \
     mingw-w64-ucrt-x86_64-opusfile \
     mingw-w64-ucrt-x86_64-libopusenc \
     mingw-w64-ucrt-x86_64-wavpack \
     mingw-w64-ucrt-x86_64-libvorbis
   ```

3. Configure and build from the repo root:

   ```bash
   cmake -S . -B build -G Ninja
   cmake --build build
   ```

   This is the console build. The release is configured differently, see
   [The Windows release build](#the-windows-release-build).

4. Run: `build/bin/remoct.exe`. The streaming plugin is built beside it at
   `build/bin/plugins/remoct_stream.dll`.

If you run the binary outside the UCRT64 shell, its runtime DLLs
(`libFLAC`, `libmp3lame`, `libebur128`, `libtag`, `libfdk-aac-2`, `libncursesw`, …) must
be reachable - either keep `C:\msys64\ucrt64\bin` on `PATH` or copy them next to
`remoct.exe`.

> **VSCode note:** IntelliSense may resolve headers against an unrelated project and
> report bogus diagnostics. The Ninja/GCC build is the only ground truth.

### Two Windows render backends

RE-MOCT renders on Windows two ways. Both build from the same source; pick one at
configure time:

- **ncursesw (default)** - the console build. Runs in any terminal (Windows Terminal,
  conhost); this is what the commands above produce. It keeps a ConPTY size-poll +
  repaint heartbeat so live resize works under Windows Terminal.
- **PDCursesMod wingui** (`-DREMOCT_PDCURSES=ON`) - draws the TUI in its own GDI
  window instead of a terminal, guaranteeing truecolor for Awesome mode. Adds an
  OS-matched dark title bar, process-private bundled-font loading (drop a `.ttf`/`.otf`
  in `<exeDir>/fonts/`), a remembered window size, and **Alt+Enter** borderless
  fullscreen. The wingui/GDI port is vendored (`lib/pdcursesmod/`) and compiled by
  CMake when the option is on - no extra packages needed.

  ```bash
  cmake -S . -B build-wingui -G Ninja -DCMAKE_BUILD_TYPE=Release -DREMOCT_PDCURSES=ON
  cmake --build build-wingui
  ```

  The `ncurses` package is still needed for the default build; the wingui build does
  not use it. Everything else (TagLib, FLAC, LAME, libebur128, FDK-AAC, opus/opusfile/
  opusenc, vorbis, wavpack) is common to both. The two configs use separate build
  directories, so you can keep both around.

### The Windows release build

The `re-moct-v<version>-win-x64.zip` attached to each GitHub release is the wingui
build, linked statically, configured exactly like this from the release tag:

```bash
cmake -S . -B build-release -G Ninja -DREMOCT_PDCURSES=ON -DREMOCT_STATIC_PROBE=ON -DREMOCT_BUILD_TESTS=OFF
cmake --build build-release
```

`CMAKE_BUILD_TYPE` is left empty on purpose, so assertions stay on. The build is optimized with
`-O2` all the same, and the checks of the standard library stay on as well. The configure output
must say `optimized (-O2), with assertions`, `curses: PDCursesMod wingui (vendored, static) - Option C` and
`STATIC PROBE: preferring .a archives`; without all three it is a different build.
`REMOCT_STATIC_PROBE` folds TagLib, LAME, FLAC, the Xiph codecs, WavPack, zlib and the
GCC runtime into `remoct.exe`, so the only DLLs it loads besides Windows' own are
`libfdk-aac-2.dll` and `libebur128.dll` ([THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md)
says why those two stay shared). To relink the release against your own build of one of
the static libraries, install it into the UCRT64 prefix in place of the MSYS2 package
and run the same two commands.

**Fonts differ by backend.** The wingui build sets its own GDI font (config key
`wingui_font`, default a bundled JetBrains Mono Nerd Font); the ncursesw build - like
the Linux build - renders with the terminal emulator's font. See the README section
"Fonts and Nerd Font icons" for the per-platform details.

---

## Linux (Debian Trixie)

1. **Enable non-free** - `libfdk-aac-dev` lives in the `non-free` component. In the
   deb822 sources (`/etc/apt/sources.list.d/*.sources`), add `non-free` (and
   `non-free-firmware`) to the `Components:` line. The exact one-liner CI uses:

   ```bash
   sed -i 's/^Components: main.*/Components: main contrib non-free non-free-firmware/' \
     /etc/apt/sources.list.d/*.sources
   apt-get update
   ```

2. Install the toolchain and libraries:

   ```bash
   sudo apt-get install --no-install-recommends \
     build-essential g++ cmake ninja-build pkg-config git ca-certificates \
     libflac-dev libmp3lame-dev libebur128-dev libfdk-aac-dev \
     libopus-dev libopusfile-dev libopusenc-dev libwavpack-dev libvorbis-dev \
     libncurses-dev libtag-dev libcurl4-openssl-dev libnotify-dev \
     libasound2-dev libpulse-dev libsystemd-dev
   ```

   `libcurl` backs the HTTP seam. It has to be the OpenSSL variant: with the headers of
   OpenSSL, which come with `libcurl4-openssl-dev`, RE-MOCT completes certificate chains that a
   server sent incompletely. CMake says "Certificate chains: OpenSSL" and its version. Without
   them it warns and builds a player that refuses such servers. `libnotify` backs desktop notifications;
   `libasound2`/`libpulse` are miniaudio's runtime audio backends (loaded via `dlopen`);
   `libsystemd` (sd-bus) backs MPRIS OS media control. The opus/vorbis/wavpack
   `-dev` packages back the extra playback decoders and the Opus/WavPack rip and
   convert encoders.

3. Configure and build:

   ```bash
   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
   cmake --build build
   ```

   The configure output names `ncursesw`, which is right here: `REMOCT_PDCURSES` applies to
   Windows only.

4. Run: `build/bin/remoct` (plugin at `build/bin/plugins/remoct_stream.so`). A running
   PulseAudio/PipewWire (or ALSA) server is needed for audio; a notification daemon for
   toasts.

### The Linux release build

The `re-moct-v<version>-linux-x86_64-debian13.tar.gz` attached to a release is built on
Debian 13 (Trixie) from the release tag:

```bash
tools/package-linux.sh <output folder>
```

It configures with `-DCMAKE_BUILD_TYPE=Release -DREMOCT_BUILD_TESTS=OFF`, installs into
the package folder, adds the licenses and an `INSTALL.txt` with the packages the program
needs, and writes the archive, its SHA-256 and a `.buildinfo` with the compiler and library
versions. The program uses the system's shared libraries, so it runs where those have the
same versions as on Debian 13.

The same source and the same package versions produce the same archive, byte for byte. The
files in it carry the date of the commit. When building from a source tree without git, set
`SOURCE_DATE_EPOCH`.

### Linux on ARM

The source is the same for every architecture. On an ARM system, the script names the archive
after it:

| Archive | Debian | Processor |
|---|---|---|
| `...-linux-aarch64-debian13.tar.gz` | `arm64` | ARMv8-A, 64-bit |
| `...-linux-armhf-debian13.tar.gz` | `armhf` | ARMv7 with hardware floating point |

ARMv6 (Raspberry Pi 1 and Zero) is not supported: Debian's `armhf` does not run on it.

To cross-compile on Debian 13 x86_64, add the architecture and install the same packages as
above for it, with the compiler:

```bash
sudo dpkg --add-architecture arm64 && sudo apt update
sudo apt install g++-aarch64-linux-gnu libflac-dev:arm64 ...
cmake -S . -B build-arm64 -G Ninja -DCMAKE_BUILD_TYPE=Release -DREMOCT_BUILD_TESTS=OFF \
      -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
      -DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc -DCMAKE_CXX_COMPILER=aarch64-linux-gnu-g++
```

For 32-bit ARM, use `armhf`, `g++-arm-linux-gnueabihf`, `armv7l` and the
`arm-linux-gnueabihf-` compilers. `.github/workflows/ci.yml` has the full package list.

### The application icon

`icon/remoct.svg` is the artwork. `python tools/make_icons.py` builds
`icon/remoct.ico` and `icon/hicolor/` from it; the results are checked in, so an ordinary
build needs neither Python nor any image tool. On Linux, `cmake --install` puts the icons
and a menu entry under the prefix.

---

## Tests

```bash
ctest --test-dir build --no-tests=error --output-on-failure
```

`--no-tests=error` matters: plain `ctest` **exits 0 when it finds no tests at all**, so a
build configured without them reports success having run nothing. The flag turns that
into the failure it is. CI builds only; the suite is run locally on both platforms.

On Windows, put `/c/msys64/ucrt64/bin` on `PATH` in the same shell before running `ctest`.
Without it, tests that need a UCRT64 DLL find none, or another version of it, and fail to
start (`0xc0000139` is the usual sign). That looks like broken code and is not.

`xfade_handoff_test` self-skips (ctest `SKIP_RETURN_CODE 77`) when the machine has no
audio device - expected on a headless machine. Some tests are Windows-only or Linux-only by
design (platform seam impls); the suite count differs per platform accordingly.

### Building without the test tools

`REMOCT_BUILD_TESTS` controls whether the test executables are defined at all. It
defaults to **ON**, so the `cmake` commands above build and run the suite as they always
have. Turn it off to build only the player and its plugin:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DREMOCT_BUILD_TESTS=OFF
```

On Linux, `./install.sh` builds and installs to a prefix (default `/usr/local`) and asks
for elevation only when the destination needs it:

| Command | Builds |
|---|---|
| `./install.sh` | the player and its streaming plugin, and installs them |
| `./install.sh --with-tests` | the above plus the test tools |
| `./install.sh --tests-only` | only the test tools, installing nothing |

`--tests-only` leaves the player unbuilt and never touches the prefix, so it is the
quickest way to get a test tree on a machine where you are not installing anything.
`cmake --build build --target remoct_tests` is the equivalent for a build tree you
configured yourself.

## CD ripping on Linux (note)

CD access uses SG_IO on `/dev/sr*` and needs read access to the device. Under WSL2 a
physical USB drive must be attached with `usbipd` - a virtual VM CD drive reports the
wrong read offset and will not match AccurateRip.
