#!/usr/bin/env python3
"""Reference-conformance harness: SimEarthRecomp vs DOSBox 0.74-3.

This tool automates the Windows-side reference run that was previously manual:

  * copies the user's game directory into a temporary work dir (the original
    game files are never modified or committed),
  * generates a minimal DOSBox 0.74-3 config that mounts the copy and runs
    SIMEARTH.EXE,
  * launches DOSBox, locates its SDL window, moves it into an uncovered screen
    area, focuses it with a title-bar click, drives keyboard/mouse input and
    grabs frames via DOSBox's Ctrl+F5 PNG screenshot hotkey,
  * runs the recompiled executable headlessly with the equivalent scripted
    input (SIMEARTH_KEYS / SIMEARTH_MOUSE_SCRIPT / SIMEARTH_WATCHDOG) and
    collects its BMP snapshot,
  * decodes both images (indexed PNG and 24-bit BMP, pure stdlib) and reports
    pixel/palette comparison metrics.

The DOSBox side is inherently real-time: scenarios wait fixed settle times
after the SDL window reports ``Program: SIMEARTH`` / after each input event.
See docs/CONFORMANCE.md for the scenarios, manual fallback procedure and the
current known divergences.

Typical use::

    py -3.14 tools/conformance.py run --scenario main_map
    py -3.14 tools/conformance.py run --scenario all
    py -3.14 tools/conformance.py compare path/a.png path/b.bmp
"""
from __future__ import annotations

import argparse
import ctypes
import ctypes.wintypes as wt
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

DEFAULT_GAME_DIR = os.environ.get(
    "SIMEARTH_DIR",
    r"C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth")
DEFAULT_DOSBOX = os.environ.get(
    "SIMEARTH_DOSBOX",
    r"C:\Users\steph\Documents\emulators\emulators\DOS\DOSBox-0.74-3\DOSBox.exe")
DEFAULT_RECOMP = str(ROOT / "build" / "simearth_recomp.exe")


# ---------------------------------------------------------------------------
# Frame codecs / comparison (pure Python 3.14 stdlib, no PIL/numpy needed)
# ---------------------------------------------------------------------------

class Frame:
    __slots__ = ("w", "h", "rgb", "name")

    def __init__(self, w: int, h: int, rgb: bytes, name: str = ""):
        self.w = w
        self.h = h
        self.rgb = rgb            # row-major top-down RGB24
        self.name = name

    def color_counts(self) -> dict[tuple[int, int, int], int]:
        counts: dict[tuple[int, int, int], int] = {}
        rgb = self.rgb
        for i in range(0, len(rgb), 3):
            c = (rgb[i], rgb[i + 1], rgb[i + 2])
            counts[c] = counts.get(c, 0) + 1
        return counts

    def stats(self) -> dict:
        counts = self.color_counts()
        top = sorted(counts.items(), key=lambda kv: -kv[1])[:12]
        return {
            "w": self.w,
            "h": self.h,
            "colors": len(counts),
            "top_colors": [[list(c), n] for c, n in top],
        }


def decode_bmp(raw: bytes) -> Frame:
    if raw[:2] != b"BM" or len(raw) < 54:
        raise ValueError("not a BMP file")
    off = struct.unpack_from("<I", raw, 10)[0]
    w, h = struct.unpack_from("<ii", raw, 18)
    bpp = struct.unpack_from("<H", raw, 28)[0]
    comp = struct.unpack_from("<I", raw, 30)[0]
    if bpp == 24:
        if comp not in (0, 3):
            raise ValueError(f"unsupported BMP compression {comp}")
        top_down = h < 0
        h = abs(h)
        stride = (w * 3 + 3) // 4 * 4
        out = bytearray(w * h * 3)
        for y in range(h):
            sy = y if top_down else h - 1 - y
            src = off + sy * stride
            dst = y * w * 3
            for x in range(w):
                b, g, r = raw[src + x * 3], raw[src + x * 3 + 1], raw[src + x * 3 + 2]
                out[dst + x * 3] = r
                out[dst + x * 3 + 1] = g
                out[dst + x * 3 + 2] = b
        return Frame(w, h, bytes(out))
    if bpp == 32 and comp in (0, 3):
        top_down = h < 0
        h = abs(h)
        stride = w * 4
        out = bytearray(w * h * 3)
        for y in range(h):
            sy = y if top_down else h - 1 - y
            src = off + sy * stride
            dst = y * w * 3
            for x in range(w):
                b, g, r = raw[src + x * 4], raw[src + x * 4 + 1], raw[src + x * 4 + 2]
                out[dst + x * 3] = r
                out[dst + x * 3 + 1] = g
                out[dst + x * 3 + 2] = b
        return Frame(w, h, bytes(out))
    if bpp == 8:
        stride = (w + 3) // 4 * 4
        pal_off = 14 + struct.unpack_from("<I", raw, 14)[0]
        ncolors = struct.unpack_from("<I", raw, 46)[0] or 256
        palette = []
        for i in range(ncolors):
            b, g, r = raw[pal_off + i * 4:pal_off + i * 4 + 3]
            palette.append((r, g, b))
        top_down = h < 0
        h = abs(h)
        out = bytearray(w * h * 3)
        for y in range(h):
            sy = y if top_down else h - 1 - y
            src = off + sy * stride
            dst = y * w * 3
            for x in range(w):
                r, g, b = palette[raw[src + x]]
                out[dst + x * 3] = r
                out[dst + x * 3 + 1] = g
                out[dst + x * 3 + 2] = b
        return Frame(w, h, bytes(out))
    raise ValueError(f"unsupported BMP bpp {bpp}")


def decode_png(raw: bytes) -> Frame:
    if raw[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG file")
    pos = 8
    idat = bytearray()
    palette: list[tuple[int, int, int]] | None = None
    w = h = depth = ctype = interlace = None
    while pos < len(raw):
        n = struct.unpack_from(">I", raw, pos)[0]
        tag = raw[pos + 4:pos + 8]
        data = raw[pos + 8:pos + 8 + n]
        if tag == b"IHDR":
            w, h, depth, ctype, _comp, _filt, interlace = struct.unpack(">IIBBBBB", data)
        elif tag == b"PLTE":
            palette = [tuple(data[i:i + 3]) for i in range(0, len(data), 3)]
        elif tag == b"IDAT":
            idat += data
        elif tag == b"IEND":
            break
        pos += 12 + n
    if depth != 8 or interlace != 0 or ctype not in (2, 3, 6):
        raise ValueError(f"unsupported PNG format depth={depth} type={ctype} interlace={interlace}")
    bpp = {2: 3, 3: 1, 6: 4}[ctype]
    stride = w * bpp
    dec = zlib.decompress(bytes(idat))
    out = bytearray(h * stride)
    prev = bytearray(stride)
    p = 0
    for y in range(h):
        f = dec[p]
        p += 1
        row = bytearray(dec[p:p + stride])
        p += stride
        if f == 1:
            for i in range(bpp, stride):
                row[i] = (row[i] + row[i - bpp]) & 0xFF
        elif f == 2:
            for i in range(stride):
                row[i] = (row[i] + prev[i]) & 0xFF
        elif f == 3:
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + ((a + prev[i]) >> 1)) & 0xFF
        elif f == 4:
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                pa = abs(b - c)
                pb = abs(a - c)
                pc = abs(a + b - 2 * c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                row[i] = (row[i] + pr) & 0xFF
        prev = row
        out[y * stride:(y + 1) * stride] = row
    rgb = bytearray(w * h * 3)
    if ctype == 3:
        if palette is None:
            raise ValueError("indexed PNG without palette")
        for y in range(h):
            base = y * stride
            dst = y * w * 3
            for x in range(w):
                r, g, b = palette[out[base + x]]
                rgb[dst + x * 3] = r
                rgb[dst + x * 3 + 1] = g
                rgb[dst + x * 3 + 2] = b
    elif ctype == 2:
        rgb[:] = out
    else:
        for y in range(h):
            base = y * stride
            dst = y * w * 3
            for x in range(w):
                i = base + x * 4
                rgb[dst + x * 3] = out[i]
                rgb[dst + x * 3 + 1] = out[i + 1]
                rgb[dst + x * 3 + 2] = out[i + 2]
    return Frame(w, h, bytes(rgb))


def load_frame(path: Path) -> Frame:
    raw = path.read_bytes()
    frame = decode_png(raw) if raw[:8] == b"\x89PNG\r\n\x1a\n" else decode_bmp(raw)
    frame.name = str(path)
    return frame


# Non-overlapping frame regions used for reporting.  UI chrome should match
# pixel-for-pixel for a static screen; the central area contains the randomly
# generated "typical planet" terrain map and animated overlays.
REGIONS = {
    "top_chrome": (0, 0, 640, 100),
    "left_chrome": (0, 100, 68, 300),
    "center_map": (68, 100, 640, 300),
    "bottom_chrome": (68, 300, 640, 350),
}

# Static UI chrome used for the meaningful conformance metric.  The no-game
# screen contains a procedurally drawn "typical planet" backdrop (deterministic
# per binary here, but different between DOSBox and the recomp, and documented
# as not pixel-comparable), a scrolling "No Game in Progress" banner in the
# Earth window, and the software mouse cursor.  Those dynamic areas are
# excluded; these non-overlapping rectangles cover the fixed menu bar, window
# title bars, caption strip, left edit panel, bottom dock and footer.
CHROME_REGIONS = {
    "menu_bar": (0, 0, 640, 18),
    "earth_title": (0, 18, 640, 36),
    "left_panel": (0, 36, 64, 294),
    "terrain_title": (88, 76, 640, 92),
    "terrain_caption": (160, 92, 528, 106),
    "bottom_dock": (90, 290, 640, 333),
    "footer": (0, 333, 640, 350),
}


def _compare_metrics(a: Frame, b: Frame, box: tuple[int, int, int, int] | None,
                     include_swaps: bool) -> dict:
    w, h = a.w, a.h
    x0, y0, x1, y1 = (0, 0, w, h) if box is None else box
    ra, rb = a.rgb, b.rgb
    same = 0
    near = 0
    sum_abs = 0
    max_channel_diff = 0
    n = 0
    diff_pixels_by_swap: dict[tuple[tuple[int, int, int], tuple[int, int, int]], int] = {}
    for y in range(y0, y1):
        row = y * w * 3
        for x in range(x0, x1):
            n += 1
            i = row + x * 3
            ar, ag, ab = ra[i], ra[i + 1], ra[i + 2]
            br, bg, bb = rb[i], rb[i + 1], rb[i + 2]
            if ar == br and ag == bg and ab == bb:
                same += 1
                continue
            d0 = abs(ar - br)
            d1 = abs(ag - bg)
            d2 = abs(ab - bb)
            sum_abs += d0 + d1 + d2
            if d0 <= 16 and d1 <= 16 and d2 <= 16:
                near += 1
            m = max(d0, d1, d2)
            if m > max_channel_diff:
                max_channel_diff = m
            if include_swaps and len(diff_pixels_by_swap) < 4096:
                key = ((ar, ag, ab), (br, bg, bb))
                diff_pixels_by_swap[key] = diff_pixels_by_swap.get(key, 0) + 1
    out = {
        "pixels": n,
        "exact_match_pixels": same,
        "near_match_pixels": same + near,
        "exact_match_pct": round(100.0 * same / n, 3) if n else 100.0,
        "near_match_pct": round(100.0 * (same + near) / n, 3) if n else 100.0,
        "mean_abs_error": round(sum_abs / (3.0 * n), 4) if n else 0.0,
        "max_channel_diff": max_channel_diff,
    }
    if include_swaps:
        top = sorted(diff_pixels_by_swap.items(), key=lambda kv: -kv[1])[:8]
        out["top_swaps"] = [
            {"a": list(ka), "b": list(kb), "pixels": cnt} for (ka, kb), cnt in top
        ]
    return out


def _chrome_metrics(a: Frame, b: Frame) -> dict:
    """Compare only the fixed UI chrome rectangles (random map excluded)."""
    regions = {}
    total = exact = near = 0
    total_abs = 0.0
    max_channel_diff = 0
    for name, box in CHROME_REGIONS.items():
        if box[0] >= a.w or box[1] >= a.h:
            continue
        m = _compare_metrics(a, b, box, False)
        regions[name] = {
            k: m[k] for k in (
                "pixels", "exact_match_pixels", "exact_match_pct",
                "near_match_pct", "mean_abs_error",
            )
        }
        regions[name]["exact_match_pct"] = round(m["exact_match_pct"], 3)
        total += m["pixels"]
        exact += m["exact_match_pixels"]
        near += m["near_match_pixels"]
        total_abs += m["mean_abs_error"] * 3.0 * m["pixels"]
        if m["max_channel_diff"] > max_channel_diff:
            max_channel_diff = m["max_channel_diff"]
    return {
        "pixels": total,
        "exact_match_pixels": exact,
        "exact_match_pct": round(100.0 * exact / total, 3) if total else 100.0,
        "near_match_pct": round(100.0 * near / total, 3) if total else 100.0,
        "mean_abs_error": round(total_abs / (3.0 * total), 4) if total else 0.0,
        "max_channel_diff": max_channel_diff,
        "regions": regions,
    }


def compare_frames(a: Frame, b: Frame) -> dict:
    if (a.w, a.h) != (b.w, b.h):
        raise ValueError(f"frame size mismatch: {a.w}x{a.h} vs {b.w}x{b.h}")
    m = _compare_metrics(a, b, None, True)
    ca = a.color_counts()
    cb = b.color_counts()
    set_a, set_b = set(ca), set(cb)
    common = set_a & set_b
    m.update({
        "size": [a.w, a.h],
        "colors_a": len(set_a),
        "colors_b": len(set_b),
        "common_colors": len(common),
        "only_a_colors": len(set_a - common),
        "only_b_colors": len(set_b - common),
        "palette_jaccard_pct": round(100.0 * len(common) / len(set_a | set_b), 2) if set_a | set_b else 100.0,
        "regions": {
            name: {k: v for k, v in _compare_metrics(a, b, box, False).items()
                   if k in ("exact_match_pct", "near_match_pct", "mean_abs_error")}
            for name, box in REGIONS.items()
            if box[0] < a.w and box[1] < a.h
        },
        "chrome": _chrome_metrics(a, b),
    })
    return m


def write_diff_ascii(a: Frame, b: Frame, path: Path, block: int = 8) -> None:
    """Write a coarse 80x44-style difference map (useful without an image viewer)."""
    lines = []
    for y0 in range(0, a.h, block):
        line = []
        for x0 in range(0, a.w, block):
            diff = 0
            total = 0
            for y in range(y0, min(y0 + block, a.h)):
                base = (y * a.w + x0) * 3
                for x in range(x0, min(x0 + block, a.w)):
                    i = base + (x - x0) * 3
                    total += 1
                    if (a.rgb[i:i + 3] != b.rgb[i:i + 3]):
                        diff += 1
            frac = diff / total if total else 0
            line.append("#" if frac > 0.5 else ("+" if frac > 0.125 else ("." if frac > 0 else " ")))
        lines.append("".join(line))
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


# ---------------------------------------------------------------------------
# Minimal Win32 window/mouse/keyboard automation via ctypes
# ---------------------------------------------------------------------------

user32 = ctypes.WinDLL("user32", use_last_error=True)
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
EnumWindowsProc = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)

user32.EnumWindows.argtypes = [EnumWindowsProc, wt.LPARAM]
user32.EnumWindows.restype = wt.BOOL
user32.GetWindowThreadProcessId.argtypes = [wt.HWND, ctypes.POINTER(wt.DWORD)]
user32.GetWindowThreadProcessId.restype = wt.DWORD
user32.GetClassNameW.argtypes = [wt.HWND, wt.LPWSTR, ctypes.c_int]
user32.GetClassNameW.restype = ctypes.c_int
user32.GetWindowTextW.argtypes = [wt.HWND, wt.LPWSTR, ctypes.c_int]
user32.GetWindowTextW.restype = ctypes.c_int
user32.IsWindowVisible.argtypes = [wt.HWND]
user32.IsWindowVisible.restype = wt.BOOL
user32.IsWindow.argtypes = [wt.HWND]
user32.IsWindow.restype = wt.BOOL
user32.GetWindowRect.argtypes = [wt.HWND, ctypes.POINTER(wt.RECT)]
user32.GetWindowRect.restype = wt.BOOL
user32.GetClientRect.argtypes = [wt.HWND, ctypes.POINTER(wt.RECT)]
user32.GetClientRect.restype = wt.BOOL
user32.ClientToScreen.argtypes = [wt.HWND, ctypes.POINTER(wt.POINT)]
user32.ClientToScreen.restype = wt.BOOL
user32.SetWindowPos.argtypes = [wt.HWND, wt.HWND, ctypes.c_int, ctypes.c_int,
                                ctypes.c_int, ctypes.c_int, wt.UINT]
user32.SetWindowPos.restype = wt.BOOL
user32.GetForegroundWindow.restype = wt.HWND
user32.SetForegroundWindow.argtypes = [wt.HWND]
user32.SetForegroundWindow.restype = wt.BOOL
user32.BringWindowToTop.argtypes = [wt.HWND]
user32.BringWindowToTop.restype = wt.BOOL
user32.ShowWindow.argtypes = [wt.HWND, ctypes.c_int]
user32.ShowWindow.restype = wt.BOOL
user32.LockSetForegroundWindow.argtypes = [wt.UINT]
user32.LockSetForegroundWindow.restype = wt.BOOL
user32.AllowSetForegroundWindow.argtypes = [wt.DWORD]
user32.AllowSetForegroundWindow.restype = wt.BOOL
user32.SwitchToThisWindow.argtypes = [wt.HWND, wt.BOOL]
user32.SwitchToThisWindow.restype = None
user32.WindowFromPoint.argtypes = [wt.POINT]
user32.WindowFromPoint.restype = wt.HWND
user32.GetAncestor.argtypes = [wt.HWND, wt.UINT]
user32.GetAncestor.restype = wt.HWND
user32.SetCursorPos.argtypes = [ctypes.c_int, ctypes.c_int]
user32.SetCursorPos.restype = wt.BOOL
user32.GetCursorPos.argtypes = [ctypes.POINTER(wt.POINT)]
user32.GetCursorPos.restype = wt.BOOL
user32.mouse_event.argtypes = [wt.DWORD, wt.DWORD, wt.DWORD, wt.DWORD, ctypes.c_size_t]
user32.keybd_event.argtypes = [wt.BYTE, wt.BYTE, wt.DWORD, ctypes.c_size_t]
user32.GetSystemMetrics.argtypes = [ctypes.c_int]
user32.GetSystemMetrics.restype = ctypes.c_int
user32.AttachThreadInput.argtypes = [wt.DWORD, wt.DWORD, wt.BOOL]
user32.AttachThreadInput.restype = wt.BOOL
kernel32.GetCurrentThreadId.restype = wt.DWORD

SWP_NOSIZE = 0x0001
SWP_SHOWWINDOW = 0x0040
SW_RESTORE = 9
KEYEVENTF_KEYUP = 0x0002
KEYEVENTF_SCANCODE = 0x0008
MOUSEEVENTF_LEFTDOWN = 0x0002
MOUSEEVENTF_LEFTUP = 0x0004
MOUSEEVENTF_RIGHTDOWN = 0x0008
MOUSEEVENTF_RIGHTUP = 0x0010
HWND_TOPMOST = -1
HWND_TOP = 0


def _window_text(hwnd: int) -> str:
    buf = ctypes.create_unicode_buffer(512)
    user32.GetWindowTextW(hwnd, buf, len(buf))
    return buf.value


def _window_class(hwnd: int) -> str:
    buf = ctypes.create_unicode_buffer(256)
    user32.GetClassNameW(hwnd, buf, len(buf))
    return buf.value


def _window_pid(hwnd: int) -> int:
    pid = wt.DWORD(0)
    user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
    return pid.value


def enum_windows() -> list[int]:
    found: list[int] = []

    @EnumWindowsProc
    def cb(hwnd, _lparam):
        found.append(hwnd)
        return True

    user32.EnumWindows(cb, 0)
    return found


def find_windows(pid: int, class_name: str | None = None,
                 title_contains: str | None = None) -> list[int]:
    result = []
    for hwnd in enum_windows():
        if _window_pid(hwnd) != pid:
            continue
        if class_name is not None and _window_class(hwnd) != class_name:
            continue
        if title_contains is not None and title_contains.lower() not in _window_text(hwnd).lower():
            continue
        result.append(hwnd)
    return result


def wait_for_window(pid: int, class_name: str | None = None,
                    title_contains: str | None = None,
                    timeout: float = 20.0, visible: bool = True) -> int | None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        for hwnd in find_windows(pid, class_name, title_contains):
            if visible and not user32.IsWindowVisible(hwnd):
                continue
            l, t, r, b = get_rect(hwnd)
            if r - l <= 0 or b - t <= 0:
                continue
            return hwnd
        time.sleep(0.1)
    return None


def get_rect(hwnd: int) -> tuple[int, int, int, int]:
    r = wt.RECT()
    user32.GetWindowRect(hwnd, ctypes.byref(r))
    return r.left, r.top, r.right, r.bottom


def get_client_size(hwnd: int) -> tuple[int, int]:
    r = wt.RECT()
    user32.GetClientRect(hwnd, ctypes.byref(r))
    return r.right - r.left, r.bottom - r.top


def client_to_screen(hwnd: int, x: int, y: int) -> tuple[int, int]:
    pt = wt.POINT(x, y)
    user32.ClientToScreen(hwnd, ctypes.byref(pt))
    return pt.x, pt.y


def _click_screen(x: int, y: int, hold: float = 0.05) -> None:
    user32.SetCursorPos(int(x), int(y))
    time.sleep(0.05)
    user32.mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0)
    time.sleep(hold)
    user32.mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0)


def _activate_via_api(hwnd: int) -> bool:
    """Ask Windows to activate hwnd (used as a fallback / complement to clicks)."""
    fg = user32.GetForegroundWindow()
    tid_fg = user32.GetWindowThreadProcessId(fg, None) if fg else 0
    tid_w = user32.GetWindowThreadProcessId(hwnd, None)
    tid_me = kernel32.GetCurrentThreadId()
    user32.LockSetForegroundWindow(2)  # LSFW_UNLOCK
    user32.AllowSetForegroundWindow(0xFFFFFFFF)  # ASFW_ANY
    if tid_fg:
        user32.AttachThreadInput(tid_me, tid_fg, True)
    if tid_w:
        user32.AttachThreadInput(tid_me, tid_w, True)
    user32.ShowWindow(hwnd, SW_RESTORE)
    user32.BringWindowToTop(hwnd)
    user32.SetForegroundWindow(hwnd)
    try:
        user32.SwitchToThisWindow(hwnd, True)
    except Exception:
        pass
    time.sleep(0.15)
    if tid_fg:
        user32.AttachThreadInput(tid_me, tid_fg, False)
    if tid_w:
        user32.AttachThreadInput(tid_me, tid_w, False)
    return user32.GetForegroundWindow() == hwnd


def focus_window(hwnd: int, log=None) -> bool:
    """Move an SDL/DOSBox window into an uncovered screen area and activate it.

    On this machine the automation runs behind a large foreground window, so a
    plain SetForegroundWindow is refused by Windows' foreground lock.  Moving
    the DOSBox window to the free right-hand side of the desktop (and, if
    needed, marking it topmost) and clicking its title bar works reliably.
    """
    if user32.GetForegroundWindow() == hwnd:
        return True
    sw = user32.GetSystemMetrics(0)
    sh = user32.GetSystemMetrics(1)
    left, top, right, bottom = get_rect(hwnd)
    w, h = max(right - left, 1), max(bottom - top, 1)
    x_candidates = []
    for x in (sw - w - 60, sw - w - 160, 60, 0):
        if x >= 0 and x not in x_candidates:
            x_candidates.append(x)
    y_candidates = [60, 140, 40]
    for attempt in range(2):
        for topmost in (False, True):
            insert_after = HWND_TOPMOST if topmost else HWND_TOP
            for x in x_candidates:
                for y in y_candidates:
                    if user32.SetWindowPos(hwnd, insert_after, x, y, 0, 0,
                                           SWP_NOSIZE | SWP_SHOWWINDOW) == 0:
                        continue
                    time.sleep(0.25)
                    l, t, r, b = get_rect(hwnd)
                    click_x = l + (r - l) // 2
                    click_y = t + min(10, max(2, (b - t) // 6))
                    # Only click if the point really belongs to our window.
                    pt = wt.POINT(click_x, click_y)
                    hit = user32.WindowFromPoint(pt)
                    if hit and user32.GetAncestor(hit, 2) != hwnd:  # GA_ROOT
                        if log:
                            log(f"[focus] point {(click_x, click_y)} hit 0x{hit:X}, "
                                f"moving window")
                    for _click in range(2):
                        _click_screen(click_x, click_y)
                        time.sleep(0.3)
                        if user32.GetForegroundWindow() == hwnd:
                            return True
                    if _activate_via_api(hwnd):
                        return True
        time.sleep(0.2)
    if log:
        fg = user32.GetForegroundWindow()
        log(f"[focus] failed: hwnd=0x{hwnd:X} rect={get_rect(hwnd)} "
            f"fg=0x{fg:X} {_window_text(fg)!r}")
    return False


# Virtual-key / scan-code pairs used by the scenarios.
VK_SCAN = {
    "enter": (0x0D, 0x1C),
    "escape": (0x1B, 0x01),
    "space": (0x20, 0x39),
    "ctrl": (0x11, 0x1D),
    "f5": (0x74, 0x3F),
}
# Lowercase letters (VK, set-1 scancode), used by the save-differential
# scenario to type the planet file name.
_ALPHA_SCAN = [
    0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26,
    0x32, 0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D,
    0x15, 0x2C,
]
for _i, _ch in enumerate("abcdefghijklmnopqrstuvwxyz"):
    VK_SCAN[_ch] = (ord(_ch.upper()), _ALPHA_SCAN[_i])


# ---------------------------------------------------------------------------
# Scenarios
# ---------------------------------------------------------------------------

# DOSBox steps: list of actions after the "Program: SIMEARTH" window appears
# and is focused.  Coordinates are EGA guest pixels in the 640x350 mode-10h
# screen; "move" only moves the pointer (no buttons).
#   ("wait", seconds) ("key", "enter") ("click", x, y) ("move", x, y)
#   ("capture", name)
#
# Input model observed in both DOSBox 0.74-3 and the recomp:
#   * The game boots into the main map/terrain window with a Help dialog open
#     and then overlays a Maxis/SimEarth splash animation until a key/click
#     dismisses it.
#   * Start is slow in DOSBox (~2-3 s at the default cycles setting), so the
#     scenarios wait before sending the first key.
#   * After the splash is dismissed the automatic Help dialog is still open.
#     A left click outside that dialog (guest 320,318) closes it.  The recomp
#     currently does not consume a second Enter there, so the scenarios use
#     the same click sequence on both sides.
#   * With the Help dialog closed, clicking guest (320,318) selects the
#     Atmosphere tab and opens its "Atmosphere Model" window in DOSBox.
SCENARIOS = {
    "splash": {
        "description": "Boot splash overlay on the initial main map/Help screen",
        "dosbox": [
            ("wait", 4.0),
            ("move", 320, 175),
            ("wait", 0.3),
            ("capture", "dosbox.png"),
        ],
        "recomp": {
            "keys": "",
            "key_period": 400,
            # First poll latches the initial pointer position without
            # dispatching a motion callback, so move once after boot to
            # place the guest cursor at the same spot as DOSBox.
            "mouse_script": "0:100:100:0;700:320:175:0",
            "watchdog": 2,
        },
    },
    "boot_help": {
        "description": "Dismiss splash with Enter: main map + automatic Help dialog",
        "dosbox": [
            ("wait", 4.0),
            ("key", "enter"),
            ("wait", 1.5),
            ("move", 320, 175),
            ("wait", 0.3),
            ("capture", "dosbox.png"),
        ],
        "recomp": {
            "keys": "1c0d",
            "key_period": 1200,
            "mouse_script": "0:100:100:0;700:320:175:0",
            "watchdog": 4,
        },
    },
    "main_map": {
        "description": "Close splash and Help with Enter: clean main map/terrain view",
        "dosbox": [
            ("wait", 4.0),
            ("key", "enter"),
            ("wait", 1.0),
            ("key", "enter"),
            ("wait", 1.0),
            ("move", 320, 175),
            ("wait", 0.4),
            ("capture", "dosbox.png"),
        ],
        "recomp": {
            "keys": "1c0d,1c0d",
            "key_period": 1200,
            "mouse_script": "0:100:100:0;700:320:175:0",
            "watchdog": 4,
        },
    },
    "tab_click": {
        "description": "From clean main map, click Atmosphere tab (guest 320,318)",
        "dosbox": [
            ("wait", 4.0),
            ("key", "enter"),
            ("wait", 1.0),
            ("key", "enter"),
            ("wait", 1.0),
            ("click", 320, 318),
            ("wait", 1.5),
            ("capture", "dosbox.png"),
        ],
        "recomp": {
            "keys": "1c0d,1c0d",
            "key_period": 1200,
            "mouse_script": (
                "0:100:100:0;700:320:175:0;"
                "3200:320:318:1;3300:320:318:0"
            ),
            "watchdog": 5,
        },
    },
    "new_planet_mars_save": {
        "description": "Built-in Mars New Planet -> Speed Pause -> Save Planet "
                       "(deterministic state/save differential)",
        "dosbox": [
            ("wait", 4.0),
            ("key", "enter"),
            ("wait", 1.5),
            ("key", "enter"),
            ("wait", 1.0),
            ("drag", 10, 8, 50, 29),      # File -> New Planet
            ("wait", 1.4),
            ("click", 374, 153),           # copy-protection Continue
            ("wait", 1.4),
            ("click", 373, 200),           # Mars built-in scenario
            ("wait", 1.8),
            ("key", "enter"),              # close scenario Help
            ("wait", 1.6),
            ("drag", 375, 8, 375, 70),     # Speed -> Pause (original menu)
            ("wait", 1.2),
            ("drag", 10, 8, 50, 55),       # File -> Save Planet
            ("wait", 1.6),
            ("click", 300, 58),            # File Name field
            ("wait", 0.7),
            ("type", "mars"),
            ("wait", 0.5),
            ("click", 388, 168),           # Save
            ("wait", 2.5),
            ("capture", "dosbox.png"),
            ("click", 313, 188),           # Saved correctly -> Continue
            ("wait", 1.5),
        ],
        "dosbox_save": {
            "file": "mars.pla",
            "artifact": "dosbox.pla",
            "min_size": 40960,
            "timeout": 8.0,
        },
        "recomp": {
            "key_script": (
                "1200:1c0d;2400:1c0d;8200:1c0d;"
                "15600:326d;16000:1e61;16400:1372;16800:1f73"
            ),
            "mouse_script": (
                "0:100:100:0;700:320:175:0;"
                "3200:10:8:0;3300:10:8:1;3500:50:29:1;3700:50:29:0;"
                "5000:374:153:0;5100:374:153:1;5200:374:153:0;"
                "6100:373:200:0;6200:373:200:1;6300:373:200:0;"
                "9600:375:8:0;9700:375:8:1;9900:375:84:1;10100:375:84:0;"
                "12800:10:8:0;12900:10:8:1;13100:50:55:1;13300:50:55:0;"
                "15000:300:58:0;15100:300:58:1;15200:300:58:0;"
                "17700:388:168:0;17800:388:168:1;17900:388:168:0"
            ),
            "watchdog": 21,
        },
        "recomp_save": {
            "file": "mars.pla",
            "artifact": "recomp.pla",
        },
        "repeat_recomp": True,
        "save_check": {
            "planet_name": "Mars",
            # Header + scenario/terrain/initial state up to the first
            # time-evolving climate table (observed at 0x8080 for Mars).
            "static_prefix_len": 0x8080,
            "expected_size": 40987,
        },
    },
}


# ---------------------------------------------------------------------------
# DOSBox session
# ---------------------------------------------------------------------------

def make_dosbox_conf(game_dir: Path, captures_dir: Path) -> str:
    def dos_path(p: Path) -> str:
        return str(p.resolve())
    return f"""[sdl]
fullscreen=false
windowresolution=original
output=surface
autolock=false
sensitivity=100
waitonerror=false
priority=normal,normal

[dosbox]
machine=svga_s3
captures={dos_path(captures_dir)}

[render]
aspect=false
scaler=normal2x

[cpu]
core=auto
cycles=auto

[mixer]
nosound=true

[autoexec]
@echo off
mount c "{dos_path(game_dir)}"
c:
cd \\
SIMEARTH.EXE
"""


class DosBoxSession:
    def __init__(self, dosbox_exe: str, game_src: Path, session_dir: Path,
                 log=print, verbose: bool = False):
        self.dosbox_exe = Path(dosbox_exe)
        self.game_src = game_src
        self.session_dir = session_dir
        self.game_dir = session_dir / "game"
        self.captures_dir = session_dir / "captures"
        self.conf_path = session_dir / "dosbox.conf"
        self.log_path = session_dir / "dosbox.log"
        self.log = log
        self.verbose = verbose
        self.proc: subprocess.Popen | None = None
        self.hwnd: int | None = None
        self._log_file = None
        self._capture_index = 0

    def __enter__(self) -> "DosBoxSession":
        self.session_dir.mkdir(parents=True, exist_ok=True)
        self.captures_dir.mkdir(parents=True, exist_ok=True)
        if not self.game_dir.exists():
            shutil.copytree(self.game_src, self.game_dir)
        self.conf_path.write_text(make_dosbox_conf(self.game_dir, self.captures_dir),
                                  encoding="ascii")
        self._log_file = open(self.log_path, "wb")
        self.proc = subprocess.Popen(
            [str(self.dosbox_exe), "-conf", str(self.conf_path), "-noconsole"],
            stdout=self._log_file, stderr=subprocess.STDOUT,
            cwd=str(self.session_dir))
        hwnd = wait_for_window(self.proc.pid, class_name="SDL_app",
                               title_contains="SIMEARTH", timeout=25.0)
        if hwnd is None:
            if self.proc.poll() is not None:
                raise RuntimeError(f"DOSBox exited early rc={self.proc.returncode} "
                                   f"(see {self.log_path})")
            # Fall back to any visible SDL window for this process (title may
            # still be the generic DOSBox one at the moment we poll).
            hwnd = wait_for_window(self.proc.pid, class_name="SDL_app",
                                   timeout=2.0)
        if hwnd is None:
            raise RuntimeError(f"DOSBox SDL window not found (see {self.log_path})")
        self.hwnd = hwnd
        if not focus_window(hwnd, log=self.log if self.verbose else None):
            raise RuntimeError("could not bring DOSBox window to the foreground")
        if self.verbose:
            self.log(f"[dosbox] window hwnd=0x{hwnd:X} title={_window_text(hwnd)!r}")
        return self

    def __exit__(self, exc_type, exc, tb) -> None:
        if self.proc is not None and self.proc.poll() is None:
            subprocess.run(["taskkill", "/F", "/T", "/PID", str(self.proc.pid)],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=5)
        if self._log_file is not None:
            self._log_file.close()

    def refresh_window(self) -> int:
        """Re-locate this session's visible SDL window (handles handle changes)."""
        if self.proc is None:
            raise RuntimeError("session not started")
        if self.proc.poll() is not None:
            raise RuntimeError(f"DOSBox process exited unexpectedly "
                               f"rc={self.proc.returncode} (see {self.log_path})")
        if self.hwnd and user32.IsWindow(self.hwnd):
            l, t, r, b = get_rect(self.hwnd)
            if r - l > 0 and b - t > 0:
                return self.hwnd
        candidates = []
        for hwnd in find_windows(self.proc.pid, class_name="SDL_app"):
            if not user32.IsWindowVisible(hwnd):
                continue
            l, t, r, b = get_rect(hwnd)
            if r - l > 0 and b - t > 0:
                candidates.append(hwnd)
        if not candidates:
            raise RuntimeError(f"DOSBox SDL window disappeared (process "
                               f"{self.proc.pid} alive; see {self.log_path})")
        titled = [h for h in candidates if "SIMEARTH" in _window_text(h)]
        self.hwnd = (titled or candidates)[0]
        return self.hwnd

    def _foreground_ours(self) -> bool:
        return self.hwnd is not None and user32.GetForegroundWindow() == self.hwnd

    def ensure_foreground(self) -> None:
        if self.hwnd is None:
            raise RuntimeError("session not started")
        last_fg = None
        for attempt in range(2):
            hwnd = self.refresh_window()
            if user32.GetForegroundWindow() == hwnd:
                return
            log = self.log if self.verbose and attempt == 1 else None
            if focus_window(hwnd, log=log):
                return
            last_fg = user32.GetForegroundWindow()
            time.sleep(0.25)
        raise RuntimeError(
            f"DOSBox window lost foreground and could not be refocused "
            f"(hwnd=0x{self.hwnd:X}, fg=0x{last_fg or 0:X} "
            f"{_window_text(last_fg) if last_fg else ''!r})")

    def _key(self, vk: int, scan: int, down: bool) -> None:
        flags = KEYEVENTF_SCANCODE | (0 if down else KEYEVENTF_KEYUP)
        user32.keybd_event(vk, scan, flags, 0)

    def tap(self, name: str) -> None:
        vk, scan = VK_SCAN[name]
        for _ in range(6):
            try:
                self.ensure_foreground()
            except RuntimeError:
                time.sleep(0.25)
                continue
            if not self._foreground_ours():
                time.sleep(0.15)
                continue
            self._key(vk, scan, True)
            time.sleep(0.07)
            self._key(vk, scan, False)
            time.sleep(0.09)
            if self._foreground_ours():
                return
            time.sleep(0.2)
        raise RuntimeError("could not keep DOSBox foreground for key press")

    def guest_to_screen(self, gx: float, gy: float) -> tuple[int, int]:
        if self.hwnd is None:
            raise RuntimeError("session not started")
        cw, ch = get_client_size(self.hwnd)
        cx = int(round(gx * cw / 640.0))
        cy = int(round(gy * ch / 350.0))
        return client_to_screen(self.hwnd, cx, cy)

    def move(self, gx: float, gy: float) -> None:
        sx, sy = self.guest_to_screen(gx, gy)
        # Move in small steps so SDL/DOSBox see mouse-motion events.
        cur = wt.POINT()
        user32.GetCursorPos(ctypes.byref(cur))
        steps = 6
        for i in range(1, steps + 1):
            nx = cur.x + (sx - cur.x) * i // steps
            ny = cur.y + (sy - cur.y) * i // steps
            user32.SetCursorPos(nx, ny)
            time.sleep(0.025)
        time.sleep(0.12)

    def click(self, gx: float, gy: float, button: str = "left") -> None:
        down, up = ((MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP) if button == "left"
                    else (MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP))
        for _ in range(4):
            self.ensure_foreground()
            self.move(gx, gy)
            # Refocus/retry if another window stole activation while moving.
            if user32.GetForegroundWindow() != self.hwnd:
                continue
            sx, sy = self.guest_to_screen(gx, gy)
            cur = wt.POINT()
            user32.GetCursorPos(ctypes.byref(cur))
            if abs(cur.x - sx) > 2 or abs(cur.y - sy) > 2:
                continue
            user32.mouse_event(down, 0, 0, 0, 0)
            time.sleep(0.14)
            user32.mouse_event(up, 0, 0, 0, 0)
            time.sleep(0.08)
            return
        raise RuntimeError("could not keep DOSBox foreground for mouse click")

    def drag(self, gx0: float, gy0: float, gx1: float, gy1: float) -> None:
        """Press at (gx0,gy0), drag with the button held, release at (gx1,gy1).

        Used for SimEarth's press-drag-release menus.  Every step rechecks
        focus because other interactive test runs on the shared desktop can
        steal the foreground; a lost drag is released and retried cleanly.
        """
        sx0, sy0 = self.guest_to_screen(gx0, gy0)
        sx1, sy1 = self.guest_to_screen(gx1, gy1)
        for attempt in range(6):
            try:
                self.ensure_foreground()
            except RuntimeError:
                time.sleep(0.25)
                continue
            self.move(gx0, gy0)
            if not self._foreground_ours():
                time.sleep(0.2)
                continue
            user32.mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0)
            time.sleep(0.2)
            ok = True
            for i in range(1, 11):
                if not self._foreground_ours():
                    ok = False
                    break
                user32.SetCursorPos(sx0 + (sx1 - sx0) * i // 10,
                                    sy0 + (sy1 - sy0) * i // 10)
                time.sleep(0.04)
            if ok:
                time.sleep(0.2)
                if not self._foreground_ours():
                    ok = False
            user32.mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0)
            if ok:
                time.sleep(0.15)
                return
            time.sleep(0.35)
        raise RuntimeError("could not keep DOSBox foreground for mouse drag")

    def screenshot(self, dest: Path, timeout: float = 4.0) -> None:
        """Trigger DOSBox's Ctrl+F5 screenshot and copy the new PNG to dest."""
        before = {p.name for p in self.captures_dir.glob("*.png")}
        for attempt in range(3):
            self.ensure_foreground()
            vk_c, sc_c = VK_SCAN["ctrl"]
            vk_f5, sc_f5 = VK_SCAN["f5"]
            self._key(vk_c, sc_c, True)
            time.sleep(0.05)
            self._key(vk_f5, sc_f5, True)
            time.sleep(0.05)
            self._key(vk_f5, sc_f5, False)
            self._key(vk_c, sc_c, False)
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                new = [p for p in self.captures_dir.glob("*.png") if p.name not in before]
                if new:
                    newest = max(new, key=lambda p: p.stat().st_mtime)
                    # Let DOSBox finish flushing the file.
                    size = -1
                    for _ in range(20):
                        ns = newest.stat().st_size
                        if ns == size and ns > 0:
                            break
                        size = ns
                        time.sleep(0.05)
                    shutil.copy2(newest, dest)
                    return
                time.sleep(0.05)
        raise RuntimeError(f"DOSBox Ctrl+F5 screenshot was not created in {self.captures_dir}")


def run_dosbox_scenario(dosbox_exe: str, game_src: Path, scenario_name: str,
                        session_dir: Path, out_dir: Path, verbose: bool = False,
                        attempts: int = 2) -> list[Path]:
    scenario = SCENARIOS[scenario_name]
    out_dir.mkdir(parents=True, exist_ok=True)
    last_err: Exception | None = None
    for attempt in range(1, attempts + 1):
        if attempt > 1:
            if verbose:
                print(f"[dosbox] retrying scenario (attempt {attempt}/{attempts}) "
                      f"after: {last_err}")
            time.sleep(1.0)
        shutil.rmtree(session_dir, ignore_errors=True)
        for p in out_dir.glob("dosbox*.png"):
            try:
                p.unlink()
            except OSError:
                pass
        captured: list[Path] = []
        try:
            with DosBoxSession(dosbox_exe, game_src, session_dir,
                               verbose=verbose) as ses:
                for step in scenario["dosbox"]:
                    action = step[0]
                    if action == "wait":
                        time.sleep(float(step[1]))
                    elif action == "key":
                        ses.tap(step[1])
                    elif action == "click":
                        ses.click(float(step[1]), float(step[2]))
                    elif action == "drag":
                        ses.drag(float(step[1]), float(step[2]),
                                 float(step[3]), float(step[4]))
                    elif action == "type":
                        for ch in str(step[1]):
                            ses.tap(ch)
                            time.sleep(0.12)
                    elif action == "move":
                        ses.ensure_foreground()
                        ses.move(float(step[1]), float(step[2]))
                    elif action == "capture":
                        dest = out_dir / step[1]
                        ses.screenshot(dest)
                        captured.append(dest)
                        if verbose:
                            print(f"[dosbox] captured {dest}")
                    else:
                        raise ValueError(f"unknown DOSBox step {action!r}")
                save_cfg = scenario.get("dosbox_save")
                if save_cfg:
                    filename = save_cfg["file"].lower()
                    saved_path = None
                    deadline = time.monotonic() + float(save_cfg.get("timeout", 8.0))
                    last_size = -1
                    stable_since = None
                    while time.monotonic() < deadline:
                        matches = [p for p in ses.game_dir.iterdir()
                                   if p.is_file() and p.name.lower() == filename]
                        if matches:
                            candidate = matches[0]
                            try:
                                size = candidate.stat().st_size
                            except OSError:
                                size = -1
                            if size >= int(save_cfg.get("min_size", 1)):
                                if size == last_size:
                                    if stable_since is None:
                                        stable_since = time.monotonic()
                                    elif time.monotonic() - stable_since >= 0.4:
                                        saved_path = candidate
                                        break
                                else:
                                    last_size = size
                                    stable_since = None
                        time.sleep(0.15)
                    if saved_path is None:
                        raise RuntimeError(
                            f"DOSBox save file {save_cfg['file']} was not "
                            f"written to {ses.game_dir}")
                    dest = out_dir / save_cfg["artifact"]
                    shutil.copy2(saved_path, dest)
                    if verbose:
                        print(f"[dosbox] saved {dest} ({dest.stat().st_size} bytes)")
            # Keep the generated config and DOSBox log alongside artifacts.
            shutil.copy2(session_dir / "dosbox.conf", out_dir / "dosbox.conf")
            if (session_dir / "dosbox.log").is_file():
                shutil.copy2(session_dir / "dosbox.log", out_dir / "dosbox.log")
            return captured
        except RuntimeError as exc:
            last_err = exc
            if attempt >= attempts:
                raise
    assert last_err is not None
    raise last_err


# ---------------------------------------------------------------------------
# Recomp session
# ---------------------------------------------------------------------------

def run_recomp_scenario(recomp_exe: str, game_dir: Path, scenario_name: str,
                        session_dir: Path, out_dir: Path, verbose: bool = False) -> Path:
    scenario = SCENARIOS[scenario_name]
    out_dir.mkdir(parents=True, exist_ok=True)
    work_dir = session_dir / "work"
    work_dir.mkdir(parents=True, exist_ok=True)
    cfg = scenario["recomp"]
    env = os.environ.copy()
    for key in ("SIMEARTH_KEYS", "SIMEARTH_MOUSE_SCRIPT", "SIMEARTH_MOUSE",
                "SIMEARTH_SNAP_MS", "SIMEARTH_KEY_SCRIPT"):
        env.pop(key, None)
    env.update({
        "SIMEARTH_DIR": str(game_dir),
        "SIMEARTH_TRACE": "1",
        "SIMEARTH_HEADLESS": "1",
        "SIMEARTH_WATCHDOG": str(cfg["watchdog"]),
        "SIMEARTH_KEY_PERIOD": str(cfg.get("key_period", 1200)),
    })
    if cfg.get("key_script"):
        env["SIMEARTH_KEY_SCRIPT"] = cfg["key_script"]
    elif cfg.get("keys"):
        env["SIMEARTH_KEYS"] = cfg["keys"]
    if cfg.get("mouse_script"):
        env["SIMEARTH_MOUSE_SCRIPT"] = cfg["mouse_script"]
    log_path = out_dir / "recomp.log"
    with open(log_path, "wb") as lf:
        rc = subprocess.call([recomp_exe, "--game-dir", str(game_dir)],
                             cwd=str(session_dir), stdout=lf,
                             stderr=subprocess.STDOUT, env=env)
    snap = work_dir / "timeout.bmp"
    if not snap.is_file():
        snap = work_dir / "exit.bmp"
    if not snap.is_file():
        raise RuntimeError(f"recomp produced no BMP snapshot (rc={rc}, log={log_path})")
    dest = out_dir / "recomp.bmp"
    shutil.copy2(snap, dest)
    save_cfg = scenario.get("recomp_save")
    if save_cfg:
        saved = session_dir / save_cfg["file"]
        if saved.is_file():
            sdest = out_dir / save_cfg["artifact"]
            shutil.copy2(saved, sdest)
            if verbose:
                print(f"[recomp] saved {sdest} ({sdest.stat().st_size} bytes)")
        elif verbose:
            print(f"[recomp] WARNING: expected save file missing: {saved}")
    if verbose:
        print(f"[recomp] rc={rc} captured {dest} ({log_path.stat().st_size} byte log)")
    return dest


def inspect_recomp_log(log_path: Path) -> dict:
    raw = log_path.read_bytes()
    text = raw.decode("utf-16-le", errors="ignore") if raw[:2] == b"\xff\xfe" else raw.decode(
        "utf-8", errors="replace")
    if "booting recompiled SimEarth" not in text:
        text = raw.decode("latin-1", errors="replace")
    patterns = {
        "dispatch_misses": r"\[disp\]\s+(?:ovl\d+\s+)?MISS",
        "unhandled_int21": r"\[DOS\] unhandled INT 21h",
        "unhandled_int10": r"\[INT10\] unhandled",
        "unhandled_int16": r"\[INT16\] unhandled",
        "unhandled_int33": r"\[MOUSE\] unhandled",
        "unhandled_vector": r"\[INT [0-9A-F]{2}\].*unhandled",
        "unhandled_port": r"\[PORT\] (?:in|out)",
        "chkstk_fail": r"\[chkstk\] FAIL",
        "guest_runtime_error": r"run-time error",
        "stack_overflow": r"stack overflow",
    }
    counts = {name: len(re.findall(pat, text)) for name, pat in patterns.items()}
    return {
        "log_chars": len(text),
        "boot_banner": "booting recompiled SimEarth" in text,
        "video_mode_10": "[VIDEO] mode 10" in text,
        "overlay0_loaded": "[OVL] load 0" in text,
        "issues": {k: v for k, v in counts.items() if v},
    }


# ---------------------------------------------------------------------------
# Save-file differential (deterministic built-in scenario state)
# ---------------------------------------------------------------------------

def _parse_save_planet_name(data: bytes) -> str:
    """Extract the NUL-terminated planet name from the saved .pla header.

    Observed header for a built-in scenario: byte 0 = 0x00, byte 1 = field
    length (0x0d), then the ASCII planet name at offset 2.
    """
    if len(data) < 4 or data[1] == 0:
        return ""
    end = data.find(b"\x00", 2, 64)
    if end < 0:
        return ""
    try:
        return data[2:end].decode("ascii")
    except UnicodeDecodeError:
        return ""


def _diff_ranges(a: bytes, b: bytes, limit: int = 12) -> tuple[int, list[list[int]]]:
    end = min(len(a), len(b))
    ranges: list[list[int]] = []
    count = 0
    start = None
    for i in range(end):
        if a[i] != b[i]:
            count += 1
            if start is None:
                start = i
        elif start is not None:
            if len(ranges) < limit:
                ranges.append([start, i - 1])
            start = None
    if start is not None and len(ranges) < limit:
        ranges.append([start, end - 1])
    return count, ranges


def compare_save_files(dos_path: Path, rec_path: Path, spec: dict) -> dict:
    dos = dos_path.read_bytes() if dos_path.is_file() else None
    rec = rec_path.read_bytes() if rec_path.is_file() else None
    expected_name = spec.get("planet_name", "")
    prefix_len = int(spec.get("static_prefix_len", 0))
    expected_size = spec.get("expected_size")
    out: dict = {
        "dosbox_file": str(dos_path),
        "recomp_file": str(rec_path),
        "expected_planet_name": expected_name,
        "static_prefix_bytes": prefix_len,
        "expected_size": expected_size,
        "dosbox_exists": dos is not None,
        "recomp_exists": rec is not None,
    }
    if dos is None or rec is None:
        out["ok"] = False
        out["error"] = "missing save file (DOSBox or recomp)"
        return out
    dos_name = _parse_save_planet_name(dos)
    rec_name = _parse_save_planet_name(rec)
    common_len = min(len(dos), len(rec))
    first_mismatch = next(
        (i for i in range(common_len) if dos[i] != rec[i]), None)
    diff_count_common, diff_ranges = _diff_ranges(dos, rec)
    suffix_len = max(0, common_len - prefix_len)
    suffix_equal = 0
    for i in range(prefix_len, common_len):
        if dos[i] == rec[i]:
            suffix_equal += 1
    prefix_equal = (
        len(dos) >= prefix_len and len(rec) >= prefix_len
        and dos[:prefix_len] == rec[:prefix_len])
    if prefix_len > 0:
        prefix_sha_dos = hashlib.sha256(dos[:prefix_len]).hexdigest()
        prefix_sha_rec = hashlib.sha256(rec[:prefix_len]).hexdigest()
    else:
        prefix_sha_dos = prefix_sha_rec = ""
    tail_note = None
    size_ok = expected_size is None or (
        len(rec) == expected_size and len(dos) == expected_size)
    if expected_size is not None and len(dos) != len(rec):
        longer, shorter = (dos, rec) if len(dos) > len(rec) else (rec, dos)
        if (len(rec) == expected_size and len(shorter) < expected_size
                and all(b == 0 for b in longer[len(shorter):expected_size])):
            tail_note = (
                f"shorter file is {len(shorter)} bytes; missing "
                f"{expected_size - len(shorter)} bytes are all zero in the "
                f"longer file (unflushed zero tail)")
            # A zero-only unflushed tail is semantically identical; report
            # it but do not fail on it.
            size_ok = len(shorter) >= int(spec.get("min_dosbox_size", 40960))
    names_ok = (
        dos_name == expected_name and rec_name == expected_name
        and dos_name == rec_name)
    out.update({
        "dosbox_size": len(dos),
        "recomp_size": len(rec),
        "dosbox_sha256": hashlib.sha256(dos).hexdigest(),
        "recomp_sha256": hashlib.sha256(rec).hexdigest(),
        "dosbox_planet_name": dos_name,
        "recomp_planet_name": rec_name,
        "names_ok": names_ok,
        "size_ok": size_ok,
        "size_note": tail_note,
        "whole_file_equal": dos == rec,
        "common_length": common_len,
        "common_bytes_equal": common_len - diff_count_common,
        "common_bytes_diff": diff_count_common,
        "whole_file_equal_pct": round(
            100.0 * (common_len - diff_count_common) / common_len, 3)
        if common_len else 100.0,
        "first_mismatch_offset": first_mismatch,
        "diff_ranges_first": diff_ranges,
        "stable_prefix_equal": prefix_equal,
        "stable_prefix_sha256_dosbox": prefix_sha_dos,
        "stable_prefix_sha256_recomp": prefix_sha_rec,
        "dynamic_suffix_common_bytes": suffix_len,
        "dynamic_suffix_equal_bytes": suffix_equal,
        "dynamic_suffix_exact_pct": round(
            100.0 * suffix_equal / suffix_len, 3) if suffix_len else 100.0,
    })
    out["ok"] = bool(names_ok and size_ok and prefix_equal)
    return out


def compare_recomp_repeat(a_path: Path, b_path: Path) -> dict:
    a = a_path.read_bytes() if a_path.is_file() else None
    b = b_path.read_bytes() if b_path.is_file() else None
    if a is None or b is None:
        return {"ok": False, "error": "missing repeat save file"}
    diff_count, ranges = _diff_ranges(a, b)
    return {
        "ok": a == b,
        "runs": 2,
        "size": [len(a), len(b)],
        "same_size": len(a) == len(b),
        "diff_bytes": diff_count,
        "diff_ranges_first": ranges,
    }


# ---------------------------------------------------------------------------
# Driver / reporting
# ---------------------------------------------------------------------------

def default_temp_root() -> Path:
    base = Path(os.environ.get("LOCALAPPDATA", tempfile.gettempdir())) / "Temp" / "opencode"
    if base.is_dir():
        return base / "simearth_conformance"
    return Path(tempfile.gettempdir()) / "simearth_conformance"


def finish_report(scenario_name: str, out_dir: Path, dosbox_dest: Path,
                  recomp_dest: Path, log_path: Path | None, extra: dict) -> tuple[dict, bool]:
    a = load_frame(dosbox_dest)
    b = load_frame(recomp_dest)
    metrics = compare_frames(a, b)
    write_diff_ascii(a, b, out_dir / "diff.txt")
    report = {
        "scenario": scenario_name,
        "description": SCENARIOS[scenario_name]["description"],
        "dosbox_frame": str(dosbox_dest),
        "recomp_frame": str(recomp_dest),
        "dosbox_stats": a.stats(),
        "recomp_stats": b.stats(),
        "metrics": metrics,
    }
    report.update(extra)
    if log_path is not None and log_path.is_file():
        report["recomp_log"] = inspect_recomp_log(log_path)
    (out_dir / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    ok = True
    issues = report.get("recomp_log", {}).get("issues")
    if issues:
        ok = False
    save = report.get("save_differential")
    if save is not None and not save.get("ok"):
        ok = False
    repeat = report.get("recomp_determinism")
    if repeat is not None and not repeat.get("ok"):
        ok = False
    return report, ok


def print_report(report: dict, stream=sys.stdout) -> None:
    m = report["metrics"]
    print(f"scenario: {report['scenario']} ({report['description']})", file=stream)
    print(f"  DOSBox frame: {report['dosbox_frame']} "
          f"({report['dosbox_stats']['w']}x{report['dosbox_stats']['h']}, "
          f"{report['dosbox_stats']['colors']} colours)", file=stream)
    print(f"  recomp frame: {report['recomp_frame']} "
          f"({report['recomp_stats']['w']}x{report['recomp_stats']['h']}, "
          f"{report['recomp_stats']['colors']} colours)", file=stream)
    print(f"  exact pixel match: {m['exact_match_pct']:.2f}%  "
          f"(near<=16: {m['near_match_pct']:.2f}%)  "
          f"mean abs error: {m['mean_abs_error']:.3f}", file=stream)
    chrome = m.get("chrome") or {}
    if chrome:
        print(f"  static chrome exact: {chrome['exact_match_pct']:.2f}% "
              f"({chrome['exact_match_pixels']}/{chrome['pixels']} px)  "
              f"MAE {chrome['mean_abs_error']:.3f}", file=stream)
        parts = [f"{name}={r['exact_match_pct']:.1f}%"
                 for name, r in chrome.get("regions", {}).items()]
        if parts:
            print(f"  chrome regions (exact): {'  '.join(parts)}", file=stream)
    print(f"  palette: {m['colors_a']} vs {m['colors_b']} colours; "
          f"{m['common_colors']} shared; "
          f"jaccard {m['palette_jaccard_pct']:.1f}%", file=stream)
    regions = m.get("regions") or {}
    if regions:
        parts = [f"{name}={r['exact_match_pct']:.1f}%"
                 for name, r in regions.items()]
        print(f"  regions (exact): {'  '.join(parts)}", file=stream)
    save = report.get("save_differential")
    if save is not None:
        if not save.get("dosbox_exists") or not save.get("recomp_exists"):
            print(f"  save differential: FAIL - {save.get('error', 'missing file')}",
                  file=stream)
        else:
            print(f"  save differential: {'PASS' if save['ok'] else 'FAIL'}  "
                  f"planet-name={save['recomp_planet_name']!r} "
                  f"names_ok={save['names_ok']} sizes="
                  f"{save['dosbox_size']}/{save['recomp_size']} "
                  f"size_ok={save['size_ok']}", file=stream)
            print(f"    stable prefix [0,{save['static_prefix_bytes']}): "
                  f"{'EXACT MATCH' if save['stable_prefix_equal'] else 'DIFF'} "
                  f"sha256={save['stable_prefix_sha256_recomp'][:16]}...",
                  file=stream)
            print(f"    whole-file exact: {save['whole_file_equal_pct']:.2f}%  "
                  f"common diff bytes: {save['common_bytes_diff']}  "
                  f"first mismatch: {save['first_mismatch_offset']}",
                  file=stream)
            print(f"    dynamic suffix exact: "
                  f"{save['dynamic_suffix_exact_pct']:.2f}% "
                  f"({save['dynamic_suffix_equal_bytes']}/"
                  f"{save['dynamic_suffix_common_bytes']} bytes, "
                  f"simulation-time dependent)", file=stream)
            if save.get("diff_ranges_first"):
                print(f"    first diff ranges: {save['diff_ranges_first'][:6]}",
                      file=stream)
            if save.get("size_note"):
                print(f"    size note: {save['size_note']}", file=stream)
    repeat = report.get("recomp_determinism")
    if repeat is not None:
        if repeat.get("ok"):
            print(f"  recomp save determinism: PASS "
                  f"({repeat.get('runs', 2)} identical runs, "
                  f"{repeat.get('size', ['?'])[0]} bytes)", file=stream)
        else:
            print(f"  recomp save determinism: FAIL "
                  f"diff={repeat.get('diff_bytes', repeat.get('error'))}",
                  file=stream)
    if report.get("recomp_log"):
        rl = report["recomp_log"]
        issues = rl.get("issues") or {}
        print(f"  recomp log: {rl['log_chars']} chars; boot={rl['boot_banner']} "
              f"mode10={rl['video_mode_10']} ovl0={rl['overlay0_loaded']}; "
              f"issues={issues if issues else 'none'}", file=stream)
    print(f"  diff map: {Path(report['dosbox_frame']).parent / 'diff.txt'}", file=stream)


def run_scenarios(args) -> int:
    out_root = Path(args.out)
    game_src = Path(args.game_dir)
    if not (game_src / "SIMEARTH.EXE").is_file():
        print(f"error: SIMEARTH.EXE not found under {game_src}", file=sys.stderr)
        return 2
    if not Path(args.dosbox_exe).is_file():
        print(f"error: DOSBox executable not found: {args.dosbox_exe}", file=sys.stderr)
        return 2
    names = list(SCENARIOS) if args.scenario == "all" else [args.scenario]
    if args.scenario != "all" and args.scenario not in SCENARIOS:
        print(f"error: unknown scenario {args.scenario!r}; choose from {', '.join(SCENARIOS)} or all",
              file=sys.stderr)
        return 2
    if not args.recomp_exe:
        print("error: recomp executable not given/found (use --recomp-exe)", file=sys.stderr)
        return 2
    if not Path(args.recomp_exe).is_file():
        print(f"error: recomp executable not found: {args.recomp_exe}", file=sys.stderr)
        return 2

    temp_root = Path(args.temp_dir) if args.temp_dir else default_temp_root()
    temp_root.mkdir(parents=True, exist_ok=True)
    stamp = time.strftime("%Y%m%d_%H%M%S")
    summary = {"timestamp": stamp, "scenarios": {}, "ok": True}
    for name in names:
        out_dir = out_root / name
        out_dir.mkdir(parents=True, exist_ok=True)
        scenario = SCENARIOS[name]
        # Clean old artifacts from a previous run of the same scenario.
        old_files = ["dosbox.png", "dosbox_before_click.png", "recomp.bmp",
                     "report.json", "diff.txt", "dosbox.conf", "dosbox.log",
                     "recomp.log"]
        for cfg_key in ("dosbox_save", "recomp_save"):
            if scenario.get(cfg_key):
                old_files.append(scenario[cfg_key]["artifact"])
        for old in old_files:
            try:
                (out_dir / old).unlink()
            except FileNotFoundError:
                pass
        shutil.rmtree(out_dir / "repeat", ignore_errors=True)
        session_root = temp_root / f"{stamp}_{name}"
        dosbox_session = session_root / "dosbox"
        recomp_session = session_root / "recomp"
        recomp_session.mkdir(parents=True, exist_ok=True)
        # Recomp reads the original game dir; DOSBox gets its own copy.
        report_extra: dict = {}
        print(f"=== scenario {name}: {scenario['description']} ===")
        print(f"  running DOSBox reference...")
        run_dosbox_scenario(args.dosbox_exe, game_src, name, dosbox_session,
                            out_dir, verbose=args.verbose)
        dos_img = out_dir / "dosbox.png"
        if not dos_img.is_file():
            # Scenarios that only have a differently named capture.
            candidates = sorted(out_dir.glob("dosbox*.png"))
            dos_img = candidates[-1] if candidates else dos_img
        print(f"  running recomp...")
        run_recomp_scenario(args.recomp_exe, game_src, name, recomp_session,
                            out_dir, verbose=args.verbose)
        if scenario.get("repeat_recomp"):
            print(f"  repeating recomp save for determinism check...")
            repeat_out = out_dir / "repeat"
            repeat_out.mkdir(parents=True, exist_ok=True)
            repeat_session = session_root / "recomp_repeat"
            repeat_session.mkdir(parents=True, exist_ok=True)
            run_recomp_scenario(args.recomp_exe, game_src, name, repeat_session,
                                repeat_out, verbose=args.verbose)
            if scenario.get("recomp_save"):
                art = scenario["recomp_save"]["artifact"]
                report_extra["recomp_determinism"] = compare_recomp_repeat(
                    out_dir / art, repeat_out / art)
        if scenario.get("save_check") and scenario.get("dosbox_save") \
                and scenario.get("recomp_save"):
            report_extra["save_differential"] = compare_save_files(
                out_dir / scenario["dosbox_save"]["artifact"],
                out_dir / scenario["recomp_save"]["artifact"],
                scenario["save_check"])
        report, ok = finish_report(name, out_dir, dos_img, out_dir / "recomp.bmp",
                                   out_dir / "recomp.log", report_extra)
        exact = report["metrics"]["exact_match_pct"]
        frame_match = exact >= args.min_exact
        chrome = report["metrics"]["chrome"]
        chrome_match = chrome["exact_match_pct"] >= args.min_chrome
        report["ok"] = ok and chrome_match
        report["frame_match"] = frame_match
        report["min_exact"] = args.min_exact
        report["chrome_match"] = chrome_match
        report["min_chrome"] = args.min_chrome
        (out_dir / "report.json").write_text(json.dumps(report, indent=2) + "\n",
                                             encoding="utf-8")
        summary_entry = {
            "ok": report["ok"],
            "frame_match": frame_match,
            "chrome_match": chrome_match,
            "min_chrome": args.min_chrome,
            "metrics": report["metrics"],
            "recomp_issues": report.get("recomp_log", {}).get("issues", {}),
            "dosbox_frame": str(dos_img),
            "recomp_frame": str(out_dir / "recomp.bmp"),
        }
        if "save_differential" in report:
            summary_entry["save_differential"] = report["save_differential"]
        if "recomp_determinism" in report:
            summary_entry["recomp_determinism"] = report["recomp_determinism"]
        summary["scenarios"][name] = summary_entry
        if report.get("recomp_log", {}).get("issues"):
            summary["ok"] = False
        if args.check and not report["ok"]:
            summary["ok"] = False
        print_report(report)
        print(f"  whole-frame threshold ({args.min_exact}%, informational): "
              f"{'MATCH' if frame_match else 'DIFF'}", file=sys.stdout)
        print(f"  static chrome threshold ({args.min_chrome}%): "
              f"{'MATCH' if chrome_match else 'DIFF'}", file=sys.stdout)
        if args.check and not report["ok"]:
            failures = []
            if report.get("recomp_log", {}).get("issues"):
                failures.append("recomp log issues")
            if "save_differential" in report and not report["save_differential"].get("ok"):
                failures.append("save differential")
            if "recomp_determinism" in report and not report["recomp_determinism"].get("ok"):
                failures.append("recomp save determinism")
            if not chrome_match:
                failures.append(f"static chrome < {args.min_chrome}%")
            print("  check failures: " + ", ".join(failures), file=sys.stdout)
        if not args.keep_temp:
            shutil.rmtree(session_root, ignore_errors=True)
        else:
            print(f"  temp session kept at {session_root}")
    (out_root / "summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    print(f"summary: {out_root / 'summary.json'}")
    if not summary["ok"]:
        print("RESULT: conformance issues detected (see summary/report.json)")
        return 1
    return 0


def cmd_reference(args) -> int:
    """Capture DOSBox-only reference frames for the scenarios."""
    game_src = Path(args.game_dir)
    if not (game_src / "SIMEARTH.EXE").is_file():
        print(f"error: SIMEARTH.EXE not found under {game_src}", file=sys.stderr)
        return 2
    names = list(SCENARIOS) if args.scenario == "all" else [args.scenario]
    out_root = Path(args.out)
    temp_root = Path(args.temp_dir) if args.temp_dir else default_temp_root()
    temp_root.mkdir(parents=True, exist_ok=True)
    stamp = time.strftime("%Y%m%d_%H%M%S")
    for name in names:
        out_dir = out_root / name
        out_dir.mkdir(parents=True, exist_ok=True)
        session_root = temp_root / f"{stamp}_{name}_dosbox"
        print(f"=== DOSBox reference {name} ===")
        run_dosbox_scenario(args.dosbox_exe, game_src, name,
                            session_root / "dosbox", out_dir, verbose=args.verbose)
        if not args.keep_temp:
            shutil.rmtree(session_root, ignore_errors=True)
    return 0


def cmd_compare(args) -> int:
    a = load_frame(Path(args.a))
    b = load_frame(Path(args.b))
    metrics = compare_frames(a, b)
    print(f"A: {args.a} {a.stats()['w']}x{a.stats()['h']} colours={a.stats()['colors']}")
    print(f"B: {args.b} {b.stats()['w']}x{b.stats()['h']} colours={b.stats()['colors']}")
    print(json.dumps(metrics, indent=2))
    if args.diff_map:
        write_diff_ascii(a, b, Path(args.diff_map))
        print(f"diff map written to {args.diff_map}")
    return 0


def cmd_conf(args) -> int:
    """Write a DOSBox conf (useful for manual reference runs)."""
    out = Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(make_dosbox_conf(Path(args.game_dir), Path(args.captures)),
                   encoding="ascii")
    print(out)
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd")

    def common(p):
        p.add_argument("--game-dir", default=DEFAULT_GAME_DIR)
        p.add_argument("--dosbox-exe", default=DEFAULT_DOSBOX)
        p.add_argument("--out", default=str(ROOT / "work" / "conformance"))
        p.add_argument("--temp-dir", default=None,
                       help="temp root for game copies/configs "
                            "(default: %%LOCALAPPDATA%%/Temp/opencode/simearth_conformance)")
        p.add_argument("--verbose", action="store_true")
        p.add_argument("--keep-temp", action="store_true")

    p_run = sub.add_parser("run", help="capture DOSBox + recomp and compare a scenario")
    common(p_run)
    p_run.add_argument("--scenario", default="all",
                       choices=list(SCENARIOS) + ["all"])
    p_run.add_argument("--recomp-exe", default=DEFAULT_RECOMP)
    p_run.add_argument("--check", action="store_true",
                       help="return nonzero when the static-chrome metric is below "
                            "--min-chrome, the save differential/recomp determinism "
                            "fails, or the recomp log has runtime issues")
    p_run.add_argument("--min-exact", type=float, default=85.0,
                       help="whole-frame exact-match reference threshold (informational "
                            "only; the random no-game map makes it non-actionable) "
                            "(default 85%%)")
    p_run.add_argument("--min-chrome", type=float, default=98.0,
                       help="static UI chrome exact-match threshold for --check "
                            "(default 98%%)")

    p_ref = sub.add_parser("reference", help="capture DOSBox reference frames only")
    common(p_ref)
    p_ref.add_argument("--scenario", default="all",
                       choices=list(SCENARIOS) + ["all"])

    p_cmp = sub.add_parser("compare", help="compare two frames (PNG/BMP)")
    p_cmp.add_argument("a")
    p_cmp.add_argument("b")
    p_cmp.add_argument("--diff-map", default=None)

    p_conf = sub.add_parser("conf", help="generate a manual DOSBox conf")
    p_conf.add_argument("--game-dir", default=DEFAULT_GAME_DIR)
    p_conf.add_argument("--captures", default=str(ROOT / "work" / "conformance" / "manual_captures"))
    p_conf.add_argument("--out", default=str(ROOT / "work" / "conformance" / "manual_dosbox.conf"))

    args = ap.parse_args()
    if args.cmd == "run":
        return run_scenarios(args)
    if args.cmd == "reference":
        return cmd_reference(args)
    if args.cmd == "compare":
        return cmd_compare(args)
    if args.cmd == "conf":
        return cmd_conf(args)
    ap.print_help()
    return 2


if __name__ == "__main__":
    sys.exit(main())
