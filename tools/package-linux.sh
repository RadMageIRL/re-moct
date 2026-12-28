#!/usr/bin/env bash
# Builds the Linux release archive. Run it on Debian 13, the system it is made for:
#
#   tools/package-linux.sh <output folder>
#
# Leaves re-moct-v<version>-linux-<architecture>-debian13.tar.gz, its .sha256 and its
# .buildinfo there, and never replaces an existing one. The architecture is that of the
# system it runs on: x86_64, aarch64 or armhf (ARMv7).
#
# The same source and the same packages give the same archive, byte for byte. Its files
# carry the date of the commit; for a source tree without git, set SOURCE_DATE_EPOCH.
set -euo pipefail

[ $# -eq 1 ] || { echo "usage: $0 <output folder>" >&2; exit 2; }
src="$(cd "$(dirname "$0")/.." && pwd)"
mkdir -p "$1"; out="$(cd "$1" && pwd)"
. /etc/os-release
# The packages decide, not the kernel: a 32-bit Debian can run on a 64-bit kernel.
hardware=""
case "$(dpkg --print-architecture)" in
  amd64) arch=x86_64 ;;
  arm64) arch=aarch64
         hardware="It needs a 64-bit ARM processor (ARMv8-A) and a 64-bit system, such as Debian arm64 or
Raspberry Pi OS (64-bit)." ;;
  armhf) arch=armhf
         hardware="It needs an ARMv7 processor with hardware floating point (Debian's armhf).
ARMv6, as in the Raspberry Pi 1 and Zero, is not supported." ;;
  *)     arch="" ;;
esac
[ "$ID" = debian ] && [ "$VERSION_ID" = 13 ] && [ -n "$arch" ] || {
  echo "this archive is for Debian 13 on x86_64, aarch64 or armhf, and this is $PRETTY_NAME $(dpkg --print-architecture)" >&2
  exit 1
}
SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-$(git -C "$src" log -1 --format=%ct 2>/dev/null || true)}"
[ -n "$SOURCE_DATE_EPOCH" ] || { echo "no git history here: set SOURCE_DATE_EPOCH" >&2; exit 1; }
export SOURCE_DATE_EPOCH

version="$(sed -n 's/^#define REMOCT_VERSION "\([^"]*\)".*/\1/p' "$src/include/Version.h")"
[ -n "$version" ] || { echo "no version in include/Version.h" >&2; exit 1; }
name="re-moct-v$version-linux-$arch-debian13"
[ ! -e "$out/$name.tar.gz" ] || { echo "$out/$name.tar.gz is already there" >&2; exit 1; }
work="$(mktemp -d "$out/work-$name-XXXXXX")"

paths="-ffile-prefix-map=$work=. -ffile-prefix-map=$src=."      # no folder of this computer in the program
cmake -S "$src" -B "$work/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_C_FLAGS="$paths" -DCMAKE_CXX_FLAGS="$paths" \
      -DREMOCT_BUILD_TESTS=OFF -DCMAKE_INSTALL_PREFIX="$work/$name"
cmake --build "$work/build" -j "${JOBS:-$(nproc)}"
cmake --install "$work/build" --strip

pkg="$work/$name"
for f in README.md CHANGELOG.md THIRD-PARTY-NOTICES.md LICENSE; do
  tr -d '\r' < "$src/$f" > "$pkg/$f"
done
chmod 755 "$pkg/bin/remoct"
find "$pkg" -type f ! -path "$pkg/bin/remoct" -exec chmod 644 {} +
find "$pkg" -type d -exec chmod 755 {} +
# A Windows drive under /mnt takes no rights: every file would go out as 777, as in 1.6.5.
[ -z "$(find "$pkg" ! -type l -perm /022 -print -quit)" ] || {
  echo "$out does not keep file rights; use a folder of the Linux file system" >&2
  exit 1
}

# The packages that own the libraries the program asks for, plus the ones it opens while
# running: the two sound systems, and the certificates for https.
owner() {   # owner <library name>: the Debian package it comes from
  local lib
  lib="$(ldd "$pkg/bin/remoct" "$pkg/bin/plugins/remoct_stream.so" |
         awk -v n="$1" '$1 == n && $3 ~ /^\// { print $3; exit }')"
  [ -n "$lib" ] || { echo "$1 is not on this system" >&2; return 1; }
  lib="$(readlink -f "$lib")"
  dpkg -S "$lib" 2>/dev/null || dpkg -S "${lib#/usr}"
}
needed="$(objdump -p "$pkg/bin/remoct" "$pkg/bin/plugins/remoct_stream.so" |
          awk '$1 == "NEEDED" && $2 !~ /^ld-linux/ { print $2 }' | sort -u)"
for f in bin/remoct bin/plugins/remoct_stream.so; do      # see "Certificate chains" in CMakeLists.txt
  objdump -p "$pkg/$f" | grep 'NEEDED.*libssl' > /dev/null || { echo "$f was built without OpenSSL" >&2; exit 1; }
done
found=""
for n in $needed; do found+="$(owner "$n" | head -1 | cut -d: -f1)"$'\n'; done
install_list="$(printf '%s\n' "$found" libpulse0 libasound2t64 ca-certificates |
                grep -vxE '|libc6|libgcc-s1|libstdc\+\+6' | sort -u | tr '\n' ' ')"

cat > "$pkg/INSTALL.txt" <<EOF
RE-MOCT $version for Linux $arch
Built and tested on Debian 13 (Trixie). It uses the system's own libraries, so another
distribution needs the same library versions. If it does not start there, build from
source: https://github.com/RadMageIRL/re-moct/blob/$version/BUILD.md${hardware:+
$hardware}

1. Turn on Debian's "non-free" section. The AAC library is there.
   In /etc/apt/sources.list.d/debian.sources, or whichever file lists your sources, the
   Components line should read:

       Components: main contrib non-free non-free-firmware

2. Install the libraries:

       sudo apt update
       sudo apt install ${install_list% }

3. Run it from this folder, in a UTF-8 terminal:

       ./bin/remoct

   or install it, with its menu entry and icon:

       sudo cp -r bin share /usr/local/

   Keep bin/plugins next to the program: internet radio is in there.

Over SSH, the terminal on your side draws the screen. "echo \$TERM" should print
xterm-256color: the color themes need it. PuTTY has it under Connection > Data >
Terminal-type string. README.md has more under "Over SSH".

Sound goes through PulseAudio or PipeWire's PulseAudio service, or straight to ALSA.
Desktop notifications need the libnotify-bin package.
Playing and ripping CDs needs read access to the drive: add yourself to the "cdrom" group.
Settings are in ~/.config/RE-MOCT/. Press ? in the program for its keys.

To remove an installed copy:

       sudo rm /usr/local/bin/remoct /usr/local/bin/remoct_logo.jpg /usr/local/bin/plugins/remoct_stream.so \\
                  /usr/local/share/applications/remoct.desktop
       sudo rm /usr/local/share/icons/hicolor/*/apps/remoct.png /usr/local/share/icons/hicolor/scalable/apps/remoct.svg
EOF

tar -C "$work" --sort=name --owner=0 --group=0 --numeric-owner --mtime="@$SOURCE_DATE_EPOCH" \
    --format=gnu -cf - "$name" | gzip -9n > "$out/$name.tar.gz"
(cd "$out" && sha256sum "$name.tar.gz" > "$name.tar.gz.sha256")
# What a second build needs to be the same: the compiler and the packages it was built with.
{ echo "SOURCE_DATE_EPOCH=$SOURCE_DATE_EPOCH"
  "${CXX:-c++}" --version | head -1
  dpkg-query -W -f '${Package} ${Version}\n' cmake ninja-build libc6-dev 2>/dev/null || true
  for n in $needed; do owner "$n" | head -1 | cut -d: -f1; done | sort -u |
    xargs dpkg-query -W -f '${Package} ${Version}\n'
} > "$out/$name.buildinfo"
echo "made $out/$name.tar.gz"
echo "the build is still in $work"
