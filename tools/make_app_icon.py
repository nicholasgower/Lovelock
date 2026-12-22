#!/usr/bin/env python3
"""Generate the Lovelock application icon (original project art, stdlib only).

Draws a small Gaia-style planet and writes the tracked outputs:

  src/recomp/host/lovelock.ico   Win32 icon resource (16..256 px)
  src/recomp/host/app_icon.h     64x64 ARGB pixels for SDL_SetWindowIcon

The art is computed here.  It is not derived from SimEarth's files.

    py -3.14 tools/make_app_icon.py            # rewrite the tracked outputs
    py -3.14 tools/make_app_icon.py --check    # fail if they are out of date
    python3 tools/make_app_icon.py --icns FILE # macOS icon (CMake runs this)
"""
from __future__ import annotations

import argparse
import math
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HOST = ROOT / "src" / "recomp" / "host"
ICO_PATH = HOST / "lovelock.ico"
HEADER_PATH = HOST / "app_icon.h"
ICO_SIZES = (16, 24, 32, 48, 64, 256)
SDL_SIZE = 64

# (x, y, radius) blobs in unit-disc coordinates; y grows downwards.
LAND = ((-0.42, -0.30, 0.34), (-0.18, -0.06, 0.25), (-0.30, 0.24, 0.20),
        (-0.20, 0.50, 0.17), (0.46, -0.34, 0.25), (0.62, -0.06, 0.24),
        (0.42, 0.34, 0.24), (0.60, 0.46, 0.16))
CLOUDS = ((-0.62, 0.06, 0.34, 0.050), (0.10, -0.52, 0.42, 0.055),
          (0.16, 0.18, 0.36, 0.055), (0.05, 0.66, 0.34, 0.045))


def sample(x: float, y: float) -> tuple[float, float, float, float]:
    """Color at a point of the unit square (-1..1); components are 0..1."""
    r = math.hypot(x, y)
    if r > 0.97:
        return (0.0, 0.0, 0.0, 0.0)
    if r > 0.89:
        return (0.56, 0.86, 1.0, 1.0)
    nx, ny = x / 0.89, y / 0.89
    color = (0.08, 0.33, 0.74)
    field = sum(math.exp(-(((nx - bx) ** 2 + (ny - by) ** 2) / (br * br)) * 1.6)
                for bx, by, br in LAND)
    if field > 0.42:
        color = (0.24, 0.68, 0.30) if field < 0.95 else (0.62, 0.62, 0.27)
    if ny < -0.84 or ny > 0.88:
        color = (0.95, 0.98, 1.0)
    for cx, cy, half, thick in CLOUDS:
        dx = (nx - cx) / half
        if abs(dx) < 1.0:
            wave = cy + 0.05 * math.sin(dx * 3.0)
            if abs(ny - wave) < thick * math.sqrt(1.0 - dx * dx):
                color = (0.95, 0.98, 1.0)
    nz = math.sqrt(max(0.0, 1.0 - nx * nx - ny * ny))
    light = 0.42 + 0.72 * max(0.0, -0.48 * nx - 0.52 * ny + 0.70 * nz)
    return tuple(min(1.0, c * light) for c in color) + (1.0,)


def render(size: int) -> bytes:
    """size x size RGBA image, supersampled with coverage alpha."""
    ss = 4 if size >= 128 else 8
    out = bytearray()
    step = 2.0 / (size * ss)
    for py in range(size):
        for px in range(size):
            acc = [0.0, 0.0, 0.0, 0.0]
            for sy in range(ss):
                y = -1.0 + (py * ss + sy + 0.5) * step
                for sx in range(ss):
                    c = sample(-1.0 + (px * ss + sx + 0.5) * step, y)
                    for i in range(4):
                        acc[i] += c[i]
            if acc[3] <= 0.0:
                out += b"\0\0\0\0"
            else:
                out += bytes(int(acc[i] / acc[3] * 255 + 0.5) for i in range(3))
                out.append(int(acc[3] / (ss * ss) * 255 + 0.5))
    return bytes(out)


def png(size: int, rgba: bytes) -> bytes:
    def chunk(tag: bytes, data: bytes) -> bytes:
        return (struct.pack(">I", len(data)) + tag + data +
                struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))
    raw = b"".join(b"\0" + rgba[y * size * 4:(y + 1) * size * 4]
                   for y in range(size))
    return (b"\x89PNG\r\n\x1a\n" +
            chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def dib(size: int, rgba: bytes) -> bytes:
    """32-bit icon DIB: bottom-up BGRA plus an empty AND mask."""
    head = struct.pack("<IiiHHIIiiII", 40, size, size * 2, 1, 32, 0, 0, 0, 0, 0, 0)
    rows = bytearray()
    for y in range(size - 1, -1, -1):
        for x in range(size):
            r, g, b, a = rgba[(y * size + x) * 4:(y * size + x) * 4 + 4]
            rows += bytes((b, g, r, a))
    return head + bytes(rows) + bytes(((size + 31) // 32) * 4 * size)


def ico(images: dict[int, bytes]) -> bytes:
    # Only the 256 px entry is PNG; older icon loaders need DIBs below that.
    blobs = [(s, png(s, p) if s >= 256 else dib(s, p)) for s, p in images.items()]
    out = struct.pack("<HHH", 0, 1, len(blobs))
    offset = 6 + 16 * len(blobs)
    for size, blob in blobs:
        out += struct.pack("<BBBBHHII", size & 0xFF, size & 0xFF, 0, 0, 1, 32,
                           len(blob), offset)
        offset += len(blob)
    return out + b"".join(b for _, b in blobs)


def icns() -> bytes:
    """macOS icon with PNG entries; retina types reuse the same pixel sizes."""
    out = b""
    for tag, size in ((b"ic11", 32), (b"ic12", 64), (b"ic07", 128),
                      (b"ic08", 256)):
        blob = png(size, render(size))
        out += tag + struct.pack(">I", len(blob) + 8) + blob
    return b"icns" + struct.pack(">I", len(out) + 8) + out


def header(size: int, rgba: bytes) -> str:
    px = [f"0x{a:02X}{r:02X}{g:02X}{b:02X}u"
          for r, g, b, a in struct.iter_unpack("4B", rgba)]
    lines = [f"    {', '.join(px[i:i + 8])}," for i in range(0, len(px), 8)]
    return ("/* Generated by tools/make_app_icon.py; do not edit.\n"
            " * Lovelock window icon as native-endian ARGB8888 pixels. */\n"
            "#ifndef LOVELOCK_APP_ICON_H\n#define LOVELOCK_APP_ICON_H\n\n"
            "#include <stdint.h>\n\n"
            f"#define APP_ICON_SIZE {size}\n\n"
            "static const uint32_t g_app_icon_argb[APP_ICON_SIZE * APP_ICON_SIZE] = {\n"
            + "\n".join(lines) + "\n};\n\n#endif\n")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--check", action="store_true",
                    help="compare the tracked outputs instead of writing them")
    ap.add_argument("--png", type=Path, help="also write a 256 px preview PNG")
    ap.add_argument("--icns", type=Path, help="only write a macOS icon file")
    args = ap.parse_args()
    if args.icns:
        args.icns.write_bytes(icns())
        return 0
    images = {s: render(s) for s in ICO_SIZES}
    if args.png:
        args.png.write_bytes(png(256, images[256]))
    head = header(SDL_SIZE, images[SDL_SIZE])
    if args.check:
        # Compare the DIB entries only: zlib output may differ by version.
        cut = {s: p for s, p in images.items() if s < 256}
        have = ICO_PATH.read_bytes()
        ok = all(dib(s, p) in have for s, p in cut.items())
        ok = ok and HEADER_PATH.read_text(encoding="utf-8") == head
        print("app icon: " + ("ok" if ok else "out of date; run tools/make_app_icon.py"))
        return 0 if ok else 1
    HOST.mkdir(parents=True, exist_ok=True)
    ICO_PATH.write_bytes(ico(images))
    HEADER_PATH.write_text(head, encoding="utf-8", newline="\n")
    print(f"wrote {ICO_PATH.relative_to(ROOT)} and {HEADER_PATH.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
