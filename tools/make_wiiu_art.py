#!/usr/bin/env python3
"""Generate deterministic Wii U / Aroma artwork (icon, TV and DRC splashes).

Pure stdlib PNG writer so CI and all build hosts can regenerate the assets
without Pillow or committed binaries.  Output defaults to work/wiiu/assets.
"""
from __future__ import annotations

import argparse
import struct
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

FONT = {
    "A": ("01110", "10001", "10001", "11111", "10001", "10001", "10001"),
    "B": ("11110", "10001", "10001", "11110", "10001", "10001", "11110"),
    "C": ("01110", "10001", "10000", "10000", "10000", "10001", "01110"),
    "D": ("11110", "10001", "10001", "10001", "10001", "10001", "11110"),
    "E": ("11111", "10000", "10000", "11110", "10000", "10000", "11111"),
    "F": ("11111", "10000", "10000", "11110", "10000", "10000", "10000"),
    "G": ("01110", "10001", "10000", "10111", "10001", "10001", "01110"),
    "H": ("10001", "10001", "10001", "11111", "10001", "10001", "10001"),
    "I": ("11111", "00100", "00100", "00100", "00100", "00100", "11111"),
    "J": ("00111", "00010", "00010", "00010", "00010", "10010", "01100"),
    "K": ("10001", "10010", "10100", "11000", "10100", "10010", "10001"),
    "L": ("10000", "10000", "10000", "10000", "10000", "10000", "11111"),
    "M": ("10001", "11011", "10101", "10101", "10001", "10001", "10001"),
    "N": ("10001", "11001", "10101", "10011", "10001", "10001", "10001"),
    "O": ("01110", "10001", "10001", "10001", "10001", "10001", "01110"),
    "P": ("11110", "10001", "10001", "11110", "10000", "10000", "10000"),
    "Q": ("01110", "10001", "10001", "10001", "10101", "10010", "01101"),
    "R": ("11110", "10001", "10001", "11110", "10100", "10010", "10001"),
    "S": ("01111", "10000", "10000", "01110", "00001", "00001", "11110"),
    "T": ("11111", "00100", "00100", "00100", "00100", "00100", "00100"),
    "U": ("10001", "10001", "10001", "10001", "10001", "10001", "01110"),
    "V": ("10001", "10001", "10001", "10001", "10001", "01010", "00100"),
    "W": ("10001", "10001", "10001", "10101", "10101", "11011", "10001"),
    "X": ("10001", "10001", "01010", "00100", "01010", "10001", "10001"),
    "Y": ("10001", "10001", "01010", "00100", "00100", "00100", "00100"),
    "Z": ("11111", "00001", "00010", "00100", "01000", "10000", "11111"),
    "0": ("01110", "10001", "10011", "10101", "11001", "10001", "01110"),
    "2": ("01110", "10001", "00001", "00110", "01000", "10000", "11111"),
    " ": ("00000",) * 7,
    "|": ("00100",) * 7,
    "-": ("00000", "00000", "00000", "11111", "00000", "00000", "00000"),
    ",": ("00000", "00000", "00000", "00000", "00110", "00100", "01000"),
    ".": ("00000", "00000", "00000", "00000", "00000", "00110", "00110"),
}


class Canvas:
    def __init__(self, w: int, h: int):
        self.w = w
        self.h = h
        self.px = bytearray(w * h * 3)

    def blend(self, x: int, y: int, rgb: tuple[int, int, int], a: int) -> None:
        if x < 0 or y < 0 or x >= self.w or y >= self.h or a <= 0:
            return
        o = (y * self.w + x) * 3
        if a >= 255:
            self.px[o:o + 3] = bytes(rgb)
        else:
            inv = 255 - a
            self.px[o] = (self.px[o] * inv + rgb[0] * a) // 255
            self.px[o + 1] = (self.px[o + 1] * inv + rgb[1] * a) // 255
            self.px[o + 2] = (self.px[o + 2] * inv + rgb[2] * a) // 255

    def gradient_bg(self, top=(5, 10, 28), bottom=(12, 42, 74)) -> None:
        for y in range(self.h):
            t = y / max(1, self.h - 1)
            c = tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(3))
            row = bytes(c) * self.w
            self.px[y * self.w * 3:(y + 1) * self.w * 3] = row

    def stars(self, seed: int, count: int) -> None:
        state = seed & 0xFFFFFFFF
        for i in range(count):
            state = (state * 1103515245 + 12345) & 0x7FFFFFFF
            x = state % self.w
            state = (state * 1103515245 + 12345) & 0x7FFFFFFF
            y = state % self.h
            size = 2 if i % 17 == 0 else 1
            self.blend(x, y, (235, 245, 255), 230)
            for dx in range(size):
                for dy in range(size):
                    self.blend(x + dx, y + dy, (235, 245, 255), 230)

    def planet(self, cx: float, cy: float, r: float) -> None:
        # Soft glow.
        gr = r * 1.35
        for y in range(max(0, int(cy - gr)), min(self.h, int(cy + gr) + 1)):
            for x in range(max(0, int(cx - gr)), min(self.w, int(cx + gr) + 1)):
                d = ((x - cx) ** 2 + (y - cy) ** 2) ** 0.5
                if r * 0.88 < d < gr:
                    a = int(95 * (1.0 - (d - r * 0.88) / (gr - r * 0.88)))
                    self.blend(x, y, (60, 170, 230), max(0, a))
        # Sphere shading.
        for y in range(max(0, int(cy - r)), min(self.h, int(cy + r) + 1)):
            for x in range(max(0, int(cx - r)), min(self.w, int(cx + r) + 1)):
                dx, dy = x - cx, y - cy
                if dx * dx + dy * dy > r * r:
                    continue
                t = max(0.0, min(1.0, (dx * 0.5 + dy * 0.7 + r) / (2 * r)))
                c = (int(96 - 76 * t), int(216 - 136 * t), int(240 - 70 * t))
                self.blend(x, y, c, 255)
        # Abstract land patches.
        for ex, ey, rx, ry in ((-0.28, -0.30, 0.36, 0.22),
                               (0.20, 0.12, 0.38, 0.24),
                               (-0.08, 0.36, 0.26, 0.14)):
            x0, y0 = cx + ex * r, cy + ey * r
            for y in range(max(0, int(y0 - ry * r)), min(self.h, int(y0 + ry * r) + 1)):
                for x in range(max(0, int(x0 - rx * r)), min(self.w, int(x0 + rx * r) + 1)):
                    if ((x - x0) / (rx * r)) ** 2 + ((y - y0) / (ry * r)) ** 2 <= 1.0:
                        if (x - cx) ** 2 + (y - cy) ** 2 <= r * r:
                            self.blend(x, y, (86, 190, 115), 225)
        # Thin orbital ring.
        rx, ry = r * 1.55, r * 0.30
        for y in range(max(0, int(cy - ry - 2)), min(self.h, int(cy + ry) + 3)):
            for x in range(max(0, int(cx - rx - 2)), min(self.w, int(cx + rx) + 3)):
                v = ((x - cx) / rx) ** 2 + ((y - cy) / ry) ** 2
                if 0.86 <= v <= 1.0:
                    self.blend(x, y, (150, 232, 255), 160)

    def text(self, x: int, y: int, text: str, scale: int,
             color=(245, 250, 255), alpha: int = 255) -> None:
        for ch in text.upper():
            glyph = FONT.get(ch, FONT[" "])
            for gy, row in enumerate(glyph):
                for gx, bit in enumerate(row):
                    if bit == "1":
                        for sy in range(scale):
                            for sx in range(scale):
                                self.blend(x + (gx + 1) * scale + sx,
                                           y + (gy + 1) * scale + sy,
                                           color, alpha)
            x += 6 * scale

    def png(self) -> bytes:
        raw = bytearray()
        stride = self.w * 3
        for y in range(self.h):
            raw.append(0)
            raw.extend(self.px[y * stride:(y + 1) * stride])

        def chunk(tag: bytes, data: bytes) -> bytes:
            return (struct.pack(">I", len(data)) + tag + data +
                    struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))

        ihdr = struct.pack(">IIBBBBB", self.w, self.h, 8, 2, 0, 0, 0)
        return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) +
                chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b""))


def make_banner(w: int, h: int, title: int, sub: int, line2: int) -> Canvas:
    c = Canvas(w, h)
    c.gradient_bg()
    c.stars(1990, max(80, w * h // 4200))
    c.planet(w * 0.73, h * 0.52, h * 0.30)
    x = int(w * 0.075)
    y = int(h * 0.32)
    c.text(x, y, "LOVELOCK", title)
    c.text(x, y + title * 8 + 10, "SIMEARTH RECOMPILED FOR WII U", sub,
           (160, 220, 245), 235)
    c.text(x, y + title * 8 + 10 + sub * 10, "AROMA HOMEBREW | GAMEPAD MOUSE", line2,
           (150, 205, 235), 220)
    return c


def make_icon() -> Canvas:
    c = Canvas(128, 128)
    c.gradient_bg((6, 14, 38), (14, 52, 92))
    c.stars(42, 40)
    c.planet(64, 60, 38)
    # Centered "L".
    scale = 5
    tw = 6 * scale
    c.text((128 - tw) // 2, 36, "L", scale)
    return c


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out", default=str(ROOT / "work" / "wiiu" / "assets"))
    args = ap.parse_args(argv)
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    (out / "icon.png").write_bytes(make_icon().png())
    (out / "tv.png").write_bytes(make_banner(1280, 720, 15, 3, 2).png())
    (out / "drc.png").write_bytes(make_banner(854, 480, 10, 2, 2).png())
    for name in ("icon.png", "tv.png", "drc.png"):
        print(f"wrote {out / name}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
