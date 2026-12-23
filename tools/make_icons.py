#!/usr/bin/env python3
"""Builds the application icons from icon/remoct.svg, the artwork of re-moct.app.

    python tools/make_icons.py            writes icon/remoct.ico and icon/hicolor/
    python tools/make_icons.py --check    fails when those files are out of date

The artwork is a 16x16 grid of solid cells. Every size is drawn cell by cell on whole
pixels, never resampled, so there is no blur. Multiples of 16 give square cells. For the
sizes in between that Windows asks for (20, 24, 40), some cells are one pixel larger,
the same ones on the left and right and at the top and bottom.
"""
import pathlib
import re
import struct
import sys
import zlib

ROOT = pathlib.Path(__file__).resolve().parent.parent / "icon"
ICO_SIZES = (16, 20, 24, 32, 40, 48, 64, 128, 256)
PNG_SIZES = (16, 32, 48, 64, 128, 256)


def artwork():
    svg = (ROOT / "remoct.svg").read_text(encoding="utf-8")
    if 'viewBox="0 0 16 16"' not in svg:
        sys.exit("remoct.svg is not a 16x16 grid")
    grid = [[None] * 16 for _ in range(16)]
    for tag in re.findall(r"<rect[^>]*>", svg):
        a = dict(re.findall(r'(\w+)="([^"]*)"', tag))
        x, y, w, h = (int(a.get(k, 0)) for k in ("x", "y", "width", "height"))
        rgb = tuple(bytes.fromhex(a["fill"][1:]))
        for r in range(y, y + h):
            for c in range(x, x + w):
                grid[r][c] = rgb
    if any(c is None for r in grid for c in r):
        sys.exit("the artwork does not cover the grid")
    return grid


def spans(size):
    """Pixels per cell, symmetric about the middle."""
    base, extra = divmod(size, 16)
    half = [base] * 8
    if extra % 2:
        sys.exit(f"{size} cannot be drawn symmetrically")
    for i in range(extra // 2):
        half[(2 * i + 1) * 8 // extra] += 1
    return half + half[::-1]


def render(grid, size):
    s = spans(size)
    rows = []
    for r in range(16):
        row = [px for c in range(16) for px in [grid[r][c]] * s[c]]
        rows += [row] * s[r]
    assert len(rows) == size and all(len(r) == size for r in rows)
    return rows


def png(rows):
    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    n = len(rows)
    raw = b"".join(b"\0" + b"".join(bytes(p) + b"\xff" for p in r) for r in rows)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", n, n, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def dib(rows):
    n = len(rows)
    head = struct.pack("<IiiHHIIiiII", 40, n, n * 2, 1, 32, 0, 0, 0, 0, 0, 0)
    body = b"".join(bytes((p[2], p[1], p[0], 255)) for r in reversed(rows) for p in r)
    return head + body + b"\0" * (((n + 31) // 32) * 4 * n)       # nothing masked out


def ico(grid):
    # 256 as PNG, the rest as plain bitmaps: what every Windows component can read.
    images = [(n, png(render(grid, n)) if n == 256 else dib(render(grid, n))) for n in ICO_SIZES]
    out, at = struct.pack("<HHH", 0, 1, len(images)), 6 + 16 * len(images)
    for n, d in images:
        out += struct.pack("<BBBBHHII", n % 256, n % 256, 0, 0, 1, 32, len(d), at)
        at += len(d)
    return out + b"".join(d for _, d in images)


def main():
    grid = artwork()
    files = {ROOT / "remoct.ico": ico(grid)}
    for n in PNG_SIZES:
        files[ROOT / "hicolor" / f"{n}x{n}.png"] = png(render(grid, n))
    if "--check" in sys.argv:
        old = [str(p) for p, d in files.items() if not p.exists() or p.read_bytes() != d]
        if old:
            sys.exit("out of date: " + ", ".join(old))
        print("icons match the artwork")
        return
    for p, d in files.items():
        p.parent.mkdir(exist_ok=True)
        p.write_bytes(d)
        print(p.relative_to(ROOT.parent).as_posix(), len(d))


main()
