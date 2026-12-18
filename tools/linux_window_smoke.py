#!/usr/bin/env python3
"""Linux/WSLg interactive-window smoke test for SimEarthRecomp.

This is the Linux counterpart to tools/real_window_smoke.py.  It drives the
real SDL2 X11 window through a fuller interactive flow using only tools that
are present in a stock WSL2/Ubuntu WSLg session:

  * window discovery, geometry, screenshots and key events through libX11
    (ctypes; no python-xlib package needed),
  * keyboard events via XSendEvent KeyPress/KeyRelease to the SDL window,
    because rootless WSLg Xwayland has no X input focus so XTEST key injection
    is not delivered to clients,
  * mouse motion/buttons via XTEST (libXtst) at root coordinates derived from
    XTranslateCoordinates + the guest 640x350 -> window coordinate mapping,
  * clean close via a WM_DELETE_WINDOW ClientMessage and via File -> Quit ->
    Discard,
  * optional PulseAudio capture from the monitor source (typically
    ``RDPSink.monitor`` on WSLg) using ``parec`` (pulseaudio-utils), to measure
    the Sound Mode I PC-speaker output (peak/RMS/duration/estimated
    square-wave frequencies).

Scenarios:
  flow         splash -> Help -> main -> File -> New Planet -> copy-protection
               Continue -> setup selections -> Begin/intro -> simulation
               advancing -> File -> Quit -> Discard -> clean guest exit 0.
  modal_close  Enter through splash/Help, open the copy-protection modal loop,
               then close the window with WM_DELETE_WINDOW and expect exit 0.
  audio        Windowed boot with real SDL2 PulseAudio output; records the
               monitor source across boot and closes cleanly with
               WM_DELETE_WINDOW, then asserts the captured PC-speaker samples
               are non-silent (Sound Mode I boot beats).

Run inside WSL/Linux from the worktree root:

  GAME=/mnt/c/Users/steph/Documents/emulators/emulators/DOS/roms/SimEarth
  python3 tools/linux_window_smoke.py --exe build/wsl-sdl/simearth_recomp \\
      --game-dir "$GAME"
  python3 tools/linux_window_smoke.py --only flow --verbose --capture-audio
  python3 tools/linux_window_smoke.py --only audio --verbose

``pulseaudio-utils`` provides ``parec`` (and ``pactl``/``paplay``); on this
WSLg image none of those tools were installed by default, so install the
package once for the audio scenario / --capture-audio:

  sudo apt-get update && sudo apt-get install -y pulseaudio-utils

The ``flow`` and ``modal_close`` window scenarios work without parec; the
``audio`` scenario requires it and fails with a clear message if missing.

Exit codes: 0 all selected scenarios pass, 1 failure, 2 skipped (no X11
display/SDL2 window support or missing executable prerequisites).
"""
from __future__ import annotations

import argparse
import array
import ctypes
import ctypes.util
import math
import os
import re
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time
import wave
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# Guest 640x350 coordinates calibrated against DOSBox and tools/playtest.py
# (the same coordinates tools/real_window_smoke.py uses on Windows).
FILE_HEADER = (10, 8)
FILE_NEW_PLANET = (50, 29)
FILE_QUIT = (50, 122)
DLG_CONTINUE = (374, 153)
NEW_PLANET_EASY = (199, 91)
NEW_PLANET_RANDOM = (137, 160)
NEW_PLANET_GEOLOGIC = (220, 138)
NEW_PLANET_BEGIN = (218, 308)
NEW_PLANET_INTRO_DISMISS = (320, 260)
QUIT_DISCARD = (408, 226)

WINDOW_TITLE = "SimEarthRecomp"


# ---------------------------------------------------------------------------
# X11 / XTest ctypes bindings

Display = ctypes.c_void_p
Window = ctypes.c_ulong


class XKeyEvent(ctypes.Structure):
    _fields_ = [
        ("type", ctypes.c_int),
        ("serial", ctypes.c_ulong),
        ("send_event", ctypes.c_int),
        ("display", Display),
        ("window", Window),
        ("root", Window),
        ("subwindow", Window),
        ("time", ctypes.c_ulong),
        ("x", ctypes.c_int),
        ("y", ctypes.c_int),
        ("x_root", ctypes.c_int),
        ("y_root", ctypes.c_int),
        ("state", ctypes.c_uint),
        ("keycode", ctypes.c_uint),
        ("same_screen", ctypes.c_int),
    ]


class XClientMessageEvent(ctypes.Structure):
    _fields_ = [
        ("type", ctypes.c_int),
        ("serial", ctypes.c_ulong),
        ("send_event", ctypes.c_int),
        ("display", Display),
        ("window", Window),
        ("message_type", ctypes.c_ulong),
        ("format", ctypes.c_int),
        ("data", ctypes.c_long * 5),
    ]


class XEvent(ctypes.Union):
    _fields_ = [
        ("type", ctypes.c_int),
        ("pad", ctypes.c_long * 24),
        ("xkey", XKeyEvent),
        ("xclient", XClientMessageEvent),
    ]


class XImage(ctypes.Structure):
    # Prefix of the public XImage structure up to the channel masks.
    _fields_ = [
        ("width", ctypes.c_int),
        ("height", ctypes.c_int),
        ("xoffset", ctypes.c_int),
        ("format", ctypes.c_int),
        ("data", ctypes.c_void_p),
        ("byte_order", ctypes.c_int),
        ("bitmap_unit", ctypes.c_int),
        ("bitmap_bit_order", ctypes.c_int),
        ("bitmap_pad", ctypes.c_int),
        ("depth", ctypes.c_int),
        ("bytes_per_line", ctypes.c_int),
        ("bits_per_pixel", ctypes.c_int),
        ("red_mask", ctypes.c_ulong),
        ("green_mask", ctypes.c_ulong),
        ("blue_mask", ctypes.c_ulong),
    ]


class X11:
    def __init__(self):
        libname = ctypes.util.find_library("X11") or "libX11.so.6"
        xtstname = ctypes.util.find_library("Xtst") or "libXtst.so.6"
        try:
            self.x = ctypes.CDLL(libname)
            self.xtst = ctypes.CDLL(xtstname)
        except OSError as exc:
            raise RuntimeError(f"libX11/libXtst unavailable: {exc}") from exc
        X = self.x
        X.XOpenDisplay.argtypes = [ctypes.c_char_p]
        X.XOpenDisplay.restype = Display
        X.XCloseDisplay.argtypes = [Display]
        X.XDefaultScreen.argtypes = [Display]
        X.XDefaultScreen.restype = ctypes.c_int
        X.XRootWindow.argtypes = [Display, ctypes.c_int]
        X.XRootWindow.restype = Window
        X.XQueryTree.argtypes = [
            Display, Window, ctypes.POINTER(Window), ctypes.POINTER(Window),
            ctypes.POINTER(ctypes.POINTER(Window)), ctypes.POINTER(ctypes.c_uint),
        ]
        X.XQueryTree.restype = ctypes.c_int
        X.XFetchName.argtypes = [Display, Window, ctypes.POINTER(ctypes.c_char_p)]
        X.XFetchName.restype = ctypes.c_int
        X.XFree.argtypes = [ctypes.c_void_p]
        X.XFree.restype = ctypes.c_int
        X.XGetGeometry.argtypes = [
            Display, Window, ctypes.POINTER(Window), ctypes.POINTER(ctypes.c_int),
            ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_uint),
            ctypes.POINTER(ctypes.c_uint), ctypes.POINTER(ctypes.c_uint),
            ctypes.POINTER(ctypes.c_uint),
        ]
        X.XGetGeometry.restype = ctypes.c_int
        X.XTranslateCoordinates.argtypes = [
            Display, Window, Window, ctypes.c_int, ctypes.c_int,
            ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int),
            ctypes.POINTER(Window),
        ]
        X.XTranslateCoordinates.restype = ctypes.c_int
        X.XGetImage.argtypes = [
            Display, Window, ctypes.c_int, ctypes.c_int, ctypes.c_uint,
            ctypes.c_uint, ctypes.c_ulong, ctypes.c_int,
        ]
        X.XGetImage.restype = ctypes.c_void_p
        X.XGetPixel.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int]
        X.XGetPixel.restype = ctypes.c_ulong
        X.XDestroyImage.argtypes = [ctypes.c_void_p]
        X.XDestroyImage.restype = ctypes.c_int
        X.XFlush.argtypes = [Display]
        X.XFlush.restype = ctypes.c_int
        X.XSync.argtypes = [Display, ctypes.c_int]
        X.XSync.restype = ctypes.c_int
        X.XStringToKeysym.argtypes = [ctypes.c_char_p]
        X.XStringToKeysym.restype = ctypes.c_ulong
        X.XKeysymToKeycode.argtypes = [Display, ctypes.c_ulong]
        X.XKeysymToKeycode.restype = ctypes.c_uint
        X.XSendEvent.argtypes = [
            Display, Window, ctypes.c_int, ctypes.c_long, ctypes.POINTER(XEvent),
        ]
        X.XSendEvent.restype = ctypes.c_int
        X.XInternAtom.argtypes = [Display, ctypes.c_char_p, ctypes.c_int]
        X.XInternAtom.restype = ctypes.c_ulong
        T = self.xtst
        T.XTestFakeMotionEvent.argtypes = [
            Display, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_ulong,
        ]
        T.XTestFakeMotionEvent.restype = ctypes.c_int
        T.XTestFakeButtonEvent.argtypes = [
            Display, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong,
        ]
        T.XTestFakeButtonEvent.restype = ctypes.c_int

        # Ignore non-fatal X errors (e.g. a race where the window disappears
        # mid-capture); capture calls report failure via a NULL XImage instead
        # of letting Xlib abort the whole script.
        self._xerror_cb = ctypes.CFUNCTYPE(
            ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p)(
                lambda _dpy, _err: 0)
        X.XSetErrorHandler.argtypes = [ctypes.c_void_p]
        X.XSetErrorHandler.restype = ctypes.c_void_p
        X.XSetErrorHandler(ctypes.cast(self._xerror_cb, ctypes.c_void_p))

        self.dpy = X.XOpenDisplay(None)
        if not self.dpy:
            raise RuntimeError("XOpenDisplay failed (DISPLAY is not usable)")
        self.screen = X.XDefaultScreen(self.dpy)
        self.root = X.XRootWindow(self.dpy, self.screen)

    def close(self) -> None:
        if self.dpy:
            self.x.XCloseDisplay(self.dpy)
            self.dpy = None

    def _children(self, win: int) -> list[int]:
        r = Window()
        p = Window()
        children = ctypes.POINTER(Window)()
        n = ctypes.c_uint()
        if not self.x.XQueryTree(self.dpy, win, ctypes.byref(r), ctypes.byref(p),
                                 ctypes.byref(children), ctypes.byref(n)):
            return []
        try:
            return [children[i] for i in range(n.value)]
        finally:
            if children:
                self.x.XFree(children)

    def window_name(self, win: int) -> str | None:
        s = ctypes.c_char_p()
        if self.x.XFetchName(self.dpy, win, ctypes.byref(s)) and s.value:
            try:
                return s.value.decode("latin1", errors="replace")
            finally:
                self.x.XFree(s)
        return None

    def find_window(self, title: str = WINDOW_TITLE) -> int | None:
        stack = [self.root]
        while stack:
            win = stack.pop()
            if self.window_name(win) == title:
                return win
            stack.extend(self._children(win))
        return None

    def geometry(self, win: int) -> tuple[int, int, int, int, int, int, int]:
        """Return (geom_x, geom_y, w, h, depth, root_x, root_y)."""
        root_ret = Window()
        gx = ctypes.c_int()
        gy = ctypes.c_int()
        w = ctypes.c_uint()
        h = ctypes.c_uint()
        border = ctypes.c_uint()
        depth = ctypes.c_uint()
        if not self.x.XGetGeometry(
                self.dpy, win, ctypes.byref(root_ret), ctypes.byref(gx),
                ctypes.byref(gy), ctypes.byref(w), ctypes.byref(h),
                ctypes.byref(border), ctypes.byref(depth)):
            raise RuntimeError("XGetGeometry failed")
        dx = ctypes.c_int()
        dy = ctypes.c_int()
        child = Window()
        self.x.XTranslateCoordinates(
            self.dpy, win, self.root, 0, 0, ctypes.byref(dx), ctypes.byref(dy),
            ctypes.byref(child))
        return gx.value, gy.value, w.value, h.value, depth.value, dx.value, dy.value

    def wait_geometry(self, win: int, timeout: float = 5.0) -> tuple[int, int, int, int, int, int, int]:
        deadline = time.monotonic() + timeout
        last = None
        while time.monotonic() < deadline:
            try:
                g = self.geometry(win)
            except RuntimeError:
                g = None
            if g and g[2] > 0 and g[3] > 0 and g[5] >= 0 and g[6] >= 0:
                return g
            last = g
            time.sleep(0.05)
        if last:
            return last
        raise RuntimeError("window geometry never became valid")

    def focus_pointer(self, x: int, y: int) -> None:
        self.xtst.XTestFakeMotionEvent(self.dpy, -1, x, y, 0)
        self.x.XFlush(self.dpy)

    def button(self, down: bool) -> None:
        self.xtst.XTestFakeButtonEvent(self.dpy, 1, 1 if down else 0, 0)
        self.x.XFlush(self.dpy)

    def send_key(self, win: int, keysym_name: str = "Return", hold: float = 0.06) -> int:
        sym = self.x.XStringToKeysym(keysym_name.encode("ascii"))
        if not sym:
            raise RuntimeError(f"unknown keysym {keysym_name}")
        keycode = self.x.XKeysymToKeycode(self.dpy, sym)
        if not keycode:
            raise RuntimeError(f"no keycode for {keysym_name}")
        for event_type, mask in ((2, 1), (3, 2)):  # KeyPress, KeyRelease
            ev = XEvent()
            ev.xkey.type = event_type
            ev.xkey.serial = 0
            ev.xkey.display = self.dpy
            ev.xkey.window = win
            ev.xkey.root = self.root
            ev.xkey.subwindow = 0
            ev.xkey.time = 0
            ev.xkey.x = 10
            ev.xkey.y = 10
            ev.xkey.x_root = 10
            ev.xkey.y_root = 10
            ev.xkey.state = 0
            ev.xkey.keycode = keycode
            ev.xkey.same_screen = 1
            self.x.XSendEvent(self.dpy, win, 0, mask, ctypes.byref(ev))
            self.x.XFlush(self.dpy)
            time.sleep(hold)
        return int(keycode)

    def send_wm_delete(self, win: int) -> None:
        wm_protocols = self.x.XInternAtom(self.dpy, b"WM_PROTOCOLS", 0)
        wm_delete = self.x.XInternAtom(self.dpy, b"WM_DELETE_WINDOW", 0)
        ev = XEvent()
        ev.xclient.type = 33  # ClientMessage
        ev.xclient.serial = 0
        ev.xclient.send_event = 1
        ev.xclient.display = self.dpy
        ev.xclient.window = win
        ev.xclient.message_type = wm_protocols
        ev.xclient.format = 32
        ev.xclient.data[0] = wm_delete
        ev.xclient.data[1] = 0
        self.x.XSendEvent(self.dpy, win, 0, 0, ctypes.byref(ev))
        self.x.XFlush(self.dpy)

    @staticmethod
    def _mask_info(mask: int) -> tuple[int, int]:
        if not mask:
            return 0, 0
        shift = (mask & -mask).bit_length() - 1
        return shift, mask >> shift

    def capture(self, win: int, width: int, height: int) -> tuple[list[int], int, int]:
        """Capture the window and return (sampled RGB grid, colors, nonblack)."""
        ptr = self.x.XGetImage(self.dpy, win, 0, 0, width, height, 0xFFFFFFFF, 2)
        if not ptr:
            raise RuntimeError("XGetImage failed")
        try:
            img = ctypes.cast(ptr, ctypes.POINTER(XImage)).contents
            raw = ctypes.string_at(img.data, img.bytes_per_line * height)
            bpp = img.bits_per_pixel
            rsh, rmax = self._mask_info(img.red_mask)
            gsh, gmax = self._mask_info(img.green_mask)
            bsh, bmax = self._mask_info(img.blue_mask)
            grid: list[int] = []
            colors = set()
            nonblack = 0
            step = 10
            use_mv = (bpp == 32 and img.byte_order == 0 and
                      raw_len_ok(raw, img.bytes_per_line, width))
            pixels = memoryview(raw).cast("I") if use_mv else None
            stride_words = img.bytes_per_line // 4 if use_mv else 0
            for yy in range(0, height, step):
                for xx in range(0, width, step):
                    if pixels is not None:
                        px = pixels[yy * stride_words + xx]
                    else:
                        px = self.x.XGetPixel(ptr, xx, yy)
                    r = ((px & img.red_mask) >> rsh) * 255 // rmax if rmax else 0
                    g = ((px & img.green_mask) >> gsh) * 255 // gmax if gmax else 0
                    b = ((px & img.blue_mask) >> bsh) * 255 // bmax if bmax else 0
                    rgb = (r << 16) | (g << 8) | b
                    grid.append(rgb)
                    colors.add(rgb)
                    if rgb:
                        nonblack += 1
            return grid, len(colors), nonblack
        finally:
            self.x.XDestroyImage(ptr)

    def save_png(self, win: int, width: int, height: int, path: Path) -> None:
        ptr = self.x.XGetImage(self.dpy, win, 0, 0, width, height, 0xFFFFFFFF, 2)
        if not ptr:
            raise RuntimeError("XGetImage failed")
        try:
            img = ctypes.cast(ptr, ctypes.POINTER(XImage)).contents
            raw = ctypes.string_at(img.data, img.bytes_per_line * height)
            bpp = img.bits_per_pixel
            rsh, rmax = self._mask_info(img.red_mask)
            gsh, gmax = self._mask_info(img.green_mask)
            bsh, bmax = self._mask_info(img.blue_mask)
            use_mv = (bpp == 32 and img.byte_order == 0 and
                      raw_len_ok(raw, img.bytes_per_line, width))
            pixels = memoryview(raw).cast("I") if use_mv else None
            stride_words = img.bytes_per_line // 4 if use_mv else 0
            rows: list[bytes] = []
            for yy in range(height):
                row = bytearray(width * 3)
                if pixels is not None:
                    base = yy * stride_words
                    for xx in range(width):
                        px = pixels[base + xx]
                        r = ((px & img.red_mask) >> rsh) * 255 // rmax if rmax else 0
                        g = ((px & img.green_mask) >> gsh) * 255 // gmax if gmax else 0
                        b = ((px & img.blue_mask) >> bsh) * 255 // bmax if bmax else 0
                        i = xx * 3
                        row[i] = r
                        row[i + 1] = g
                        row[i + 2] = b
                else:
                    for xx in range(width):
                        px = self.x.XGetPixel(ptr, xx, yy)
                        r = ((px & img.red_mask) >> rsh) * 255 // rmax if rmax else 0
                        g = ((px & img.green_mask) >> gsh) * 255 // gmax if gmax else 0
                        b = ((px & img.blue_mask) >> bsh) * 255 // bmax if bmax else 0
                        i = xx * 3
                        row[i] = r
                        row[i + 1] = g
                        row[i + 2] = b
                rows.append(bytes(row))
        finally:
            self.x.XDestroyImage(ptr)

        def chunk(tag: bytes, data: bytes) -> bytes:
            return (struct.pack(">I", len(data)) + tag + data +
                    struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))

        scan = b"".join(b"\x00" + row for row in rows)
        png = (b"\x89PNG\r\n\x1a\n" +
               chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)) +
               chunk(b"IDAT", zlib.compress(scan, 6)) +
               chunk(b"IEND", b""))
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(png)


def raw_len_ok(raw: bytes, bytes_per_line: int, width: int) -> bool:
    return bytes_per_line >= width * 4 and len(raw) >= bytes_per_line


# ---------------------------------------------------------------------------
# Result/reporting and window wrapper


class Result:
    def __init__(self, name: str, verbose: bool = False):
        self.name = name
        self.verbose = verbose
        self.failures: list[str] = []
        self.notes: list[str] = []
        self.checks = 0

    def need(self, cond: bool, msg: str) -> bool:
        if not cond:
            self.failures.append(msg)
        return bool(cond)

    def note(self, msg: str) -> None:
        self.notes.append(msg)
        if self.verbose:
            print(f"  [{self.name}] {msg}")


class Capture:
    def __init__(self, width: int, height: int, grid: list[int],
                 colors: int, nonblack: int):
        self.width = width
        self.height = height
        self.grid = grid
        self.colors = colors
        self.nonblack = nonblack
        self.samples = len(grid)

    def stats(self) -> str:
        return (f"{self.width}x{self.height} colours={self.colors} "
                f"nonblack={self.nonblack}/{self.samples}")


def capture_diff(a: Capture | None, b: Capture | None) -> int:
    if a is None or b is None:
        return 0
    return sum(1 for x, y in zip(a.grid, b.grid) if x != y)


class XWindow:
    def __init__(self, x: X11, win: int, result: Result,
                 screenshots: Path | None):
        self.x = x
        self.win = win
        self.result = result
        self.screenshots = screenshots
        self.caps: dict[str, Capture] = {}
        g = x.wait_geometry(win)
        self.width, self.height = g[2], g[3]
        self.depth = g[4]
        self.origin = (g[5], g[6])

    def check(self, label: str, alive: bool) -> bool:
        self.result.checks += 1
        return self.result.need(alive, f"window/process not alive: {label}")

    def root_xy(self, gx: float, gy: float) -> tuple[int, int]:
        g = self.x.geometry(self.win)
        w, h, ox, oy = g[2], g[3], g[5], g[6]
        lx = min(w - 1, max(0, math.ceil(gx * w / 640.0)))
        ly = min(h - 1, max(0, math.ceil(gy * h / 350.0)))
        return ox + lx, oy + ly

    def move(self, gx: float, gy: float) -> None:
        sx, sy = self.root_xy(gx, gy)
        self.x.focus_pointer(sx, sy)

    def click(self, gx: float, gy: float, hold: float = 0.07,
              label: str | None = None) -> None:
        self.move(gx, gy)
        time.sleep(0.06)
        self.x.button(True)
        if hold > 0:
            time.sleep(hold)
        self.x.button(False)
        time.sleep(0.12)
        if label and self.result.verbose:
            self.result.note(f"click {label} at guest ({gx},{gy})")

    def drag(self, x0: float, y0: float, x1: float, y1: float,
             steps: int = 14) -> None:
        self.move(x0, y0)
        time.sleep(0.10)
        self.x.button(True)
        time.sleep(0.12)
        for i in range(1, steps + 1):
            self.move(x0 + (x1 - x0) * i / steps,
                      y0 + (y1 - y0) * i / steps)
            time.sleep(0.025)
        time.sleep(0.08)
        self.x.button(False)
        time.sleep(0.12)

    def key_tap(self, keysym: str = "Return", hold: float = 0.06) -> None:
        self.x.send_key(self.win, keysym, hold)

    def capture(self, name: str, alive: bool = True,
                save: bool = True) -> Capture | None:
        if not alive:
            self.caps[name] = None  # type: ignore[assignment]
            return None
        try:
            grid, colors, nonblack = self.x.capture(self.win, self.width,
                                                    self.height)
            cap = Capture(self.width, self.height, grid, colors, nonblack)
            self.caps[name] = cap
            if save and self.screenshots is not None:
                try:
                    self.x.save_png(self.win, self.width, self.height,
                                    self.screenshots / f"{name}.png")
                except Exception as exc:
                    self.result.note(f"screenshot {name} save failed: {exc}")
            if self.result.verbose and save:
                self.result.note(f"cap[{name}] {cap.stats()}")
            return cap
        except Exception as exc:
            self.result.note(f"capture {name} failed: {exc}")
            self.result.need(False, f"failed to capture window for {name}: {exc}")
            return None

    def save_capture_png(self, name: str) -> None:
        if self.screenshots is None:
            return
        try:
            self.x.save_png(self.win, self.width, self.height,
                            self.screenshots / f"{name}.png")
        except Exception as exc:
            self.result.note(f"screenshot {name} save failed: {exc}")

    def wait_capture_change(self, name: str, base: Capture | None,
                            threshold: int, sess: "Session",
                            timeout: float = 5.0) -> tuple[Capture | None, int]:
        """Poll the window until its sampled frame differs from base."""
        deadline = time.monotonic() + timeout
        last = base
        d = 0
        while time.monotonic() < deadline:
            alive = sess.alive()
            if not alive:
                break
            cap = self.capture(name, alive, save=False)
            if cap is None:
                break
            last = cap
            d = capture_diff(base, cap)
            if d > threshold:
                break
            time.sleep(0.15)
        if last is not None:
            self.caps[name] = last
            self.save_capture_png(name)
            if self.result.verbose:
                self.result.note(f"cap[{name}] {last.stats()} (diff {d})")
        return last, d


# ---------------------------------------------------------------------------
# Session process management


class Session:
    def __init__(self, exe: Path, game_dir: str, name: str,
                 time_scale: int, watchdog: int):
        self.exe = exe
        self.game_dir = game_dir
        self.name = name
        self.run_dir = ROOT / "work" / "linux_smoke" / name
        self.time_scale = time_scale
        self.watchdog = watchdog
        self.proc: subprocess.Popen | None = None
        self.log_file = None
        self.log_path = self.run_dir / "run.log"
        # Keep the live trace on Linux tmpfs (fast, no drvfs EAGAIN) and copy
        # it into the worktree run directory when the session ends.
        self.log_tmp = Path(tempfile.gettempdir()) / (
            f"simearth_linux_smoke_{os.getpid()}_{name}.log")
        self.screenshots = self.run_dir / "screenshots"
        self.run_dir_ready = False

    def prepare_dir(self) -> None:
        shutil.rmtree(self.run_dir, ignore_errors=True)
        self.run_dir.mkdir(parents=True, exist_ok=True)
        # The runtime creates work/ itself for exit.bmp/dispatch_misses.txt.
        self.run_dir_ready = True

    def launch(self) -> None:
        if not self.run_dir_ready:
            self.prepare_dir()
        env = os.environ.copy()
        for key in list(env):
            if key.upper().startswith("SIMEARTH_"):
                env.pop(key, None)
        env.update({
            "SIMEARTH_DIR": self.game_dir,
            "SIMEARTH_TRACE": "1",
            "SIMEARTH_TIME_SCALE": str(max(1, self.time_scale)),
            "SIMEARTH_WATCHDOG": str(self.watchdog),
            "SDL_VIDEODRIVER": "x11",
            "SDL_VIDEO_X11_NET_WM_BYPASS_COMPOSITOR": "0",
        })
        try:
            self.log_tmp.unlink()
        except OSError:
            pass
        self.log_file = open(self.log_tmp, "wb")
        self.proc = subprocess.Popen(
            [str(self.exe), "--game-dir", self.game_dir],
            cwd=str(self.run_dir), stdout=self.log_file,
            stderr=subprocess.STDOUT, env=env)

    def alive(self) -> bool:
        return self.proc is not None and self.proc.poll() is None

    def log_text(self) -> str:
        path = self.log_tmp if self.log_tmp.is_file() else self.log_path
        raw = b""
        for _ in range(5):
            if not path.is_file():
                return ""
            try:
                raw = path.read_bytes()
                break
            except OSError:
                time.sleep(0.02)
        if raw[:2] == b"\xff\xfe":
            return raw.decode("utf-16", errors="ignore")
        try:
            return raw.decode("utf-8")
        except UnicodeDecodeError:
            return raw.decode("latin1", errors="replace")

    def wait_for_log(self, needle: str, timeout: float = 3.0) -> bool:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if needle in self.log_text():
                return True
            time.sleep(0.05)
        return needle in self.log_text()

    def wait_exit(self, timeout: float = 10.0) -> int | None:
        if self.proc is None:
            return None
        try:
            return self.proc.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            return None

    def terminate(self) -> None:
        if self.proc is not None and self.proc.poll() is None:
            self.proc.kill()
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                pass
        if self.log_file is not None and not self.log_file.closed:
            self.log_file.close()
        try:
            if self.log_tmp.is_file():
                self.run_dir.mkdir(parents=True, exist_ok=True)
                self.log_path.write_bytes(self.log_tmp.read_bytes())
                self.log_tmp.unlink()
        except OSError:
            pass


class PulseMonitorRecorder:
    """Record raw S16LE stereo 44.1 kHz frames from a PulseAudio monitor."""

    SR = 44100
    CHANNELS = 2

    def __init__(self, device: str, out_path: Path):
        self.device = device
        self.out_path = out_path
        self.out_path.parent.mkdir(parents=True, exist_ok=True)
        self.fout = open(self.out_path, "wb")
        self.parec: subprocess.Popen | None = None
        self.parec_err = None
        self.backend = ""

    def start(self) -> None:
        parec = shutil.which("parec")
        if not parec:
            raise RuntimeError(
                "parec not found; install pulseaudio-utils "
                "(sudo apt-get update && sudo apt-get install -y pulseaudio-utils)")
        err_path = self.out_path.with_suffix(".parec.log")
        self.parec_err = open(err_path, "wb")
        self.parec = subprocess.Popen(
            [parec, f"--device={self.device}", "--format=s16le",
             "--rate=44100", "--channels=2", "--raw"],
            stdout=self.fout, stderr=self.parec_err)
        self.backend = "parec"
        time.sleep(0.35)
        if self.parec.poll() is not None:
            err = err_path.read_text(errors="replace") if err_path.is_file() else ""
            raise RuntimeError(
                f"parec exited immediately (rc={self.parec.returncode}): {err.strip()}")

    def stop(self) -> None:
        if self.parec is not None:
            if self.parec.poll() is None:
                self.parec.send_signal(signal.SIGTERM)
                try:
                    self.parec.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    self.parec.kill()
                    self.parec.wait(timeout=3)
        if not self.fout.closed:
            self.fout.close()
        if self.parec_err is not None and not self.parec_err.closed:
            self.parec_err.close()

    def analyze(self) -> dict:
        raw = self.out_path.read_bytes()
        frame_bytes = 4
        nframes = len(raw) // frame_bytes
        usable = raw[:nframes * frame_bytes]
        samples = array.array("h")
        samples.frombytes(usable)
        if sys.byteorder != "little":
            samples.byteswap()
        left = samples[0::2]
        right = samples[1::2]
        stereo_equal = (left == right)
        if nframes == 0:
            return {"frames": 0, "duration": 0.0, "peak": 0, "rms": 0.0,
                    "nonzero_frames": 0, "active_seconds": 0.0,
                    "active_rms": 0.0, "stereo_equal": stereo_equal,
                    "runs": [], "wav": None, "raw_bytes": len(raw)}
        peak = max(max(left), -min(left))
        total_energy = sum(int(x) * int(x) for x in left)
        rms = math.sqrt(total_energy / nframes)
        nz = [i for i, x in enumerate(left) if x != 0]
        nonzero = len(nz)
        active_seconds = nonzero / float(self.SR)
        active_rms = (math.sqrt(
            sum(int(left[i]) * int(left[i]) for i in nz) / nonzero)
            if nonzero else 0.0)

        runs: list[dict] = []
        if nz:
            groups: list[tuple[int, int]] = []
            start = prev = nz[0]
            gap = int(self.SR * 0.010)
            for idx in nz[1:]:
                if idx - prev > gap:
                    groups.append((start, prev))
                    start = idx
                prev = idx
            groups.append((start, prev))
            for a, b in groups:
                seg = left[a:b + 1]
                seg_dur = len(seg) / float(self.SR)
                seg_peak = max(max(seg), -min(seg))
                seg_rms = math.sqrt(
                    sum(int(x) * int(x) for x in seg) / max(1, len(seg)))
                signs = [1 if x > 0 else -1 for x in seg if x != 0]
                trans = [i for i in range(1, len(signs))
                         if signs[i] != signs[i - 1]]
                deltas = [trans[i] - trans[i - 1]
                          for i in range(1, len(trans))]
                segments: list[dict] = []
                if deltas:
                    cur = [deltas[0]]
                    for delta in deltas[1:]:
                        mean = sum(cur) / len(cur)
                        if abs(delta - mean) > max(3.0, mean * 0.15):
                            segments.append({
                                "mean_half_period": sum(cur) / len(cur),
                                "freq": self.SR / (2.0 * (sum(cur) / len(cur))),
                                "transitions": len(cur) + 1,
                            })
                            cur = [delta]
                        else:
                            cur.append(delta)
                    segments.append({
                        "mean_half_period": sum(cur) / len(cur),
                        "freq": self.SR / (2.0 * (sum(cur) / len(cur))),
                        "transitions": len(cur) + 1,
                    })
                runs.append({
                    "start": a / float(self.SR),
                    "end": b / float(self.SR),
                    "duration": seg_dur,
                    "peak": seg_peak,
                    "rms": round(seg_rms, 2),
                    "transitions": len(trans),
                    "segments": segments,
                })

        wav_path = self.out_path.with_suffix(".wav")
        with wave.open(str(wav_path), "wb") as wf:
            wf.setnchannels(self.CHANNELS)
            wf.setsampwidth(2)
            wf.setframerate(self.SR)
            wf.writeframes(usable)
        return {
            "frames": nframes,
            "duration": nframes / float(self.SR),
            "peak": peak,
            "rms": round(rms, 2),
            "nonzero_frames": nonzero,
            "active_seconds": round(active_seconds, 4),
            "active_rms": round(active_rms, 2),
            "stereo_equal": stereo_equal,
            "runs": runs,
            "wav": str(wav_path),
            "raw_bytes": len(raw),
        }


def format_audio_summary(stats: dict) -> str:
    if not stats.get("frames"):
        return "audio: no frames captured"
    parts = [
        f"frames={stats['frames']}",
        f"duration={stats['duration']:.3f}s",
        f"peak={stats['peak']}",
        f"rms={stats['rms']}",
        f"active_rms={stats.get('active_rms', 0.0)}",
        f"nonzero={stats['nonzero_frames']}",
        f"active={stats['active_seconds']:.3f}s",
        f"stereo_equal={stats['stereo_equal']}",
    ]
    line = "audio: " + " ".join(parts)
    for i, run in enumerate(stats["runs"]):
        # Short 1-3 transition fragments are note-change transients; show the
        # stable square-wave tone segments (>= 6 transitions), largest first.
        stable = [s for s in run["segments"] if s["transitions"] >= 6]
        stable.sort(key=lambda s: s["transitions"], reverse=True)
        omitted = len(run["segments"]) - len(stable)
        shown = stable[:10]
        segs = ", ".join(
            f"{s['freq']:.1f}Hz({s['transitions']}trans)"
            for s in shown)
        if len(stable) > len(shown):
            segs += f", ... +{len(stable) - len(shown)} more"
        if omitted:
            segs += f" [{omitted} short transients omitted]"
        line += (f"\n  run{i}: {run['start']:.3f}-{run['end']:.3f}s "
                 f"dur={run['duration']:.3f}s peak={run['peak']} "
                 f"rms={run['rms']} tones=[{segs}]")
    return line


# ---------------------------------------------------------------------------
# Shared interactive helpers


def wait_for_window(x: X11, sess: Session, result: Result,
                    timeout: float = 10.0) -> int | None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if not sess.alive():
            result.need(False, "game process exited before creating the window")
            return None
        win = x.find_window()
        if win:
            return win
        time.sleep(0.08)
    result.need(False, "SimEarthRecomp X11 window did not appear")
    return None


def boot_to_main(win: XWindow, result: Result, sess: Session,
                 settle: float = 2.5) -> dict[str, Capture | None]:
    """Wait for boot, then dismiss splash and Help with XSendEvent Return."""
    time.sleep(settle)
    alive = sess.alive()
    win.check("boot/splash", alive)
    caps: dict[str, Capture | None] = {}
    caps["splash"] = win.capture("splash", alive)
    win.key_tap("Return")
    caps["help"], d_splash = win.wait_capture_change(
        "help", caps["splash"], 200, sess, timeout=5.0)
    alive = sess.alive()
    win.check("after splash Enter", alive)
    result.note(f"splash -> Help capture diff {d_splash}")
    result.need(d_splash > 200,
                f"XSendEvent Enter did not dismiss splash (diff {d_splash})")
    win.key_tap("Return")
    caps["main"], d_help = win.wait_capture_change(
        "main", caps["help"], 500, sess, timeout=5.0)
    alive = sess.alive()
    win.check("after Help Enter", alive)
    result.note(f"Help -> main capture diff {d_help}")
    result.need(d_help > 500,
                f"XSendEvent Enter did not close Help (diff {d_help})")
    main = caps["main"]
    if main:
        result.need(main.colors >= 8,
                    f"suspiciously few colours in main capture ({main.colors})")
        result.need(main.nonblack > 500,
                    f"main window client looks blank ({main.nonblack} samples)")
    return caps


def open_new_planet(win: XWindow, result: Result, sess: Session,
                    main_cap: Capture | None) -> tuple[Capture | None, Capture | None]:
    win.drag(*FILE_HEADER, *FILE_NEW_PLANET)
    time.sleep(0.25)
    alive = sess.alive()
    win.check("File -> New Planet", alive)
    dialog, dq = win.wait_capture_change(
        "copyprotect_dialog", main_cap, 200, sess, timeout=4.0)
    result.note(f"main -> copy-protection dialog capture diff {dq}")
    result.need(dq > 200,
                f"File -> New Planet did not open copy-protection dialog (diff {dq})")
    win.click(*DLG_CONTINUE, label="copy-protection Continue")
    setup, d_setup = win.wait_capture_change(
        "setup", dialog, 500, sess, timeout=4.0)
    sess.wait_for_log("[COPYPROT]", timeout=3.0)
    alive = sess.alive()
    win.check("after copy-protection Continue", alive)
    result.note(f"copy-protection -> setup capture diff {d_setup}")
    result.need(d_setup > 500,
                f"New Planet setup did not appear after Continue (diff {d_setup})")
    return dialog, setup


def common_log_checks(result: Result, sess: Session, text: str,
                      expect_clean_exit: bool = True,
                      min_enters: int = 2) -> None:
    result.need("booting recompiled SimEarth" in text, "missing boot banner")
    result.need("[VIDEO] mode 10" in text, "did not set EGA mode 10h")
    result.need("[OVL] load 0" in text, "overlay 0 was never loaded")
    enters = text.count("[IRQ09] make scan=1C ascii=0D")
    result.need(enters >= min_enters,
                f"XSendEvent Enter events not delivered (saw {enters}, "
                f"expected >= {min_enters})")
    result.need("[INPUT]" not in text,
                "scripted [INPUT] timeline present during X11 real-input test")
    result.need("run-time error" not in text and "stack overflow" not in text,
                "guest CRT reported an error/stack overflow")
    result.need("[AUDIO] SDL audio opened driver=pulseaudio" in text,
                "SDL audio did not open PulseAudio (driver=pulseaudio)")
    result.need("backend=sdl2 driver=pulseaudio" in text,
                "runtime report did not confirm SDL2/PulseAudio backend")
    for pat, label in [
        (r"\[disp\]\s+(?:ovl\d+\s+)?MISS", "dispatch miss"),
        (r"\[DOS\] unhandled INT 21h", "unhandled INT 21h"),
        (r"\[INT10\] unhandled", "unhandled INT 10h"),
        (r"\[INT16\] unhandled", "unhandled INT 16h"),
        (r"\[MOUSE\] unhandled", "unhandled INT 33h"),
        (r"\[INT [0-9A-F]{2}\].*unhandled", "unhandled INT vector"),
        (r"\[PORT\] (?:in|out)", "unhandled port I/O"),
        (r"\[chkstk\] FAIL", "stack probe failure"),
        (r"\[watchdog\]", "watchdog fired"),
    ]:
        hits = re.findall(pat, text)
        result.need(not hits, f"{label} x{len(hits)}")
    if expect_clean_exit:
        result.need("0 missed this run" in text,
                    "dispatch miss report was not zero")
        result.need("terminated via DOS exit code 0" in text or
                    "[DOS] terminate (4C) code=0" in text,
                    "clean DOS exit 0 message missing")


def finish_audio(result: Result, recorder: PulseMonitorRecorder | None,
                 require_signal: bool, verbose: bool) -> None:
    if recorder is None:
        return
    # Let the monitor stream drain after the guest closes its SDL audio device:
    # libpulse-simple in particular can still have the last notes buffered in
    # the PulseAudio pipeline when the process exits.
    time.sleep(2.5)
    try:
        recorder.stop()
    except Exception as exc:
        result.need(False, f"PulseAudio recorder stop failed: {exc}")
        return
    try:
        stats = recorder.analyze()
    except Exception as exc:
        result.need(False, f"PulseAudio capture analysis failed: {exc}")
        return
    print(format_audio_summary(stats))
    result.note(
        f"audio capture backend={recorder.backend} frames={stats['frames']} "
        f"peak={stats['peak']} active={stats['active_seconds']}s "
        f"wav={stats['wav']}")
    if require_signal:
        result.need(stats["frames"] > 0, "PulseAudio monitor capture is empty")
        result.need(stats["peak"] >= 4000,
                    f"captured PC-speaker output peak too low ({stats['peak']})")
        result.need(stats["active_seconds"] >= 0.08,
                    f"captured PC-speaker active duration too short "
                    f"({stats['active_seconds']}s)")
        result.need(stats["nonzero_frames"] >= 3000,
                    f"too few non-silent samples ({stats['nonzero_frames']})")
        result.need(stats.get("active_rms", 0.0) >= 1000,
                    f"active PC-speaker RMS too low ({stats.get('active_rms')})")
        result.need(bool(stats["runs"]),
                    "no active PC-speaker tone runs in capture")
        if stats["runs"]:
            freqs = [seg["freq"] for run in stats["runs"]
                     for seg in run["segments"]]
            result.need(any(100 <= f <= 4000 for f in freqs),
                        f"no plausible square-wave frequency in capture {freqs}")


# ---------------------------------------------------------------------------
# Scenarios


def prepare_session_and_recorder(args, name: str, want_audio: bool,
                                 result: Result):
    sess = Session(args.exe, args.game_dir, name, args.time_scale,
                   args.watchdog)
    sess.prepare_dir()
    recorder = None
    if want_audio:
        try:
            recorder = PulseMonitorRecorder(
                args.audio_monitor,
                sess.run_dir / "audio_capture.raw")
            recorder.start()
            result.note(f"recording PulseAudio monitor {args.audio_monitor} "
                        f"via {recorder.backend}")
        except Exception as exc:
            result.need(False, f"PulseAudio capture unavailable: {exc}")
            if recorder is not None:
                try:
                    recorder.stop()
                except Exception:
                    pass
            recorder = None
    return sess, recorder


def scenario_flow(args, verbose: bool = False,
                  want_audio: bool = False) -> Result:
    result = Result("flow", verbose)
    sess, recorder = prepare_session_and_recorder(args, "flow", want_audio,
                                                  result)
    x = None
    try:
        sess.launch()
        x = X11()
        win_id = wait_for_window(x, sess, result)
        if not win_id:
            return result
        win = XWindow(x, win_id, result,
                      sess.screenshots if args.images else None)
        result.note(f"window 0x{win_id:x} {win.width}x{win.height} "
                    f"depth={win.depth} origin={win.origin}")

        caps = boot_to_main(win, result, sess)
        main = caps.get("main")

        dialog, setup = open_new_planet(win, result, sess, main)
        if not result.need(setup is not None, "New Planet setup missing"):
            return result

        previous = setup
        for label, point in [
            ("Easy", NEW_PLANET_EASY),
            ("Random", NEW_PLANET_RANDOM),
            ("Geologic", NEW_PLANET_GEOLOGIC),
        ]:
            win.click(*point, label=f"{label}")
            cap, d = win.wait_capture_change(
                f"choice_{label.lower()}", previous, 0, sess, timeout=2.5)
            alive = sess.alive()
            win.check(f"after {label}", alive)
            result.note(f"{label} capture diff {d}")
            result.need(d > 0, f"{label} click had no visible effect (diff {d})")
            previous = cap

        win.click(*NEW_PLANET_BEGIN, label="Begin")
        name_dialog, d_begin = win.wait_capture_change(
            "name_dialog", previous, 500, sess, timeout=4.0)
        alive = sess.alive()
        win.check("name/time dialog", alive)
        result.note(f"Begin -> name/time dialog capture diff {d_begin}")
        result.need(d_begin > 500,
                    f"name/time dialog did not appear (diff {d_begin})")

        win.click(*NEW_PLANET_INTRO_DISMISS, label="intro dismiss")
        sim1, d_intro = win.wait_capture_change(
            "sim1", name_dialog, 500, sess, timeout=5.0)
        alive = sess.alive()
        win.check("running simulation", alive)
        result.note(f"name/time dialog -> simulation capture diff {d_intro}")
        result.need(d_intro > 500,
                    f"simulation did not start after intro (diff {d_intro})")
        time.sleep(0.8)
        sim2, d_adv = win.wait_capture_change(
            "sim2", sim1, 0, sess, timeout=3.0)
        alive = sess.alive()
        win.check("simulation advancing", alive)
        result.note(f"simulation advance capture diff {d_adv}")
        result.need(d_adv > 0,
                    f"simulation did not visibly advance (diff {d_adv})")
        if sim2:
            result.need(sim2.colors >= 8,
                        f"simulation frame has too few colours ({sim2.colors})")

        # File -> Quit from a running simulation -> Discard exits cleanly.
        win.drag(*FILE_HEADER, *FILE_QUIT)
        time.sleep(0.25)
        alive = sess.alive()
        win.check("File -> Quit dialog", alive)
        quit_cap, d_quit = win.wait_capture_change(
            "quit_confirm", sim2, 200, sess, timeout=4.0)
        result.note(f"simulation -> quit confirmation capture diff {d_quit}")
        result.need(d_quit > 200,
                    f"File -> Quit confirmation did not appear (diff {d_quit})")
        win.click(*QUIT_DISCARD, label="Quit Discard")
        exit_rc = sess.wait_exit(timeout=10.0)
        result.note(f"exit rc={exit_rc}")
        result.need(exit_rc == 0,
                    f"File -> Quit/Discard did not exit cleanly (rc {exit_rc})")
    finally:
        if x is not None:
            x.close()
        finish_audio(result, recorder, require_signal=want_audio,
                     verbose=verbose)
        text = sess.log_text()
        sess.terminate()
        if "booting recompiled SimEarth" in text:
            common_log_checks(result, sess, text, expect_clean_exit=True)
            result.need("[PIT] port61=23" in text,
                        "PC speaker init not observed in flow log")
        result.note(f"run dir: {sess.run_dir}")
    return result


def scenario_modal_close(args, verbose: bool = False,
                         want_audio: bool = False) -> Result:
    result = Result("modal_close", verbose)
    sess, recorder = prepare_session_and_recorder(args, "modal_close",
                                                  want_audio, result)
    x = None
    try:
        sess.launch()
        x = X11()
        win_id = wait_for_window(x, sess, result)
        if not win_id:
            return result
        win = XWindow(x, win_id, result,
                      sess.screenshots if args.images else None)
        caps = boot_to_main(win, result, sess)
        win.drag(*FILE_HEADER, *FILE_NEW_PLANET)
        time.sleep(0.25)
        alive = sess.alive()
        win.check("copy-protection modal loop before WM_DELETE_WINDOW", alive)
        dialog, dq = win.wait_capture_change(
            "copyprotect_dialog", caps.get("main"), 200, sess, timeout=4.0)
        result.note(f"main -> copy-protection dialog capture diff {dq}")
        result.need(dq > 200,
                    f"copy-protection dialog did not appear (diff {dq})")
        x.send_wm_delete(win_id)
        exit_rc = sess.wait_exit(timeout=8.0)
        result.note(f"exit rc={exit_rc}")
        result.need(exit_rc == 0,
                    f"WM_DELETE_WINDOW did not exit cleanly (rc {exit_rc})")
    finally:
        if x is not None:
            x.close()
        finish_audio(result, recorder, require_signal=want_audio,
                     verbose=verbose)
        text = sess.log_text()
        sess.terminate()
        if "booting recompiled SimEarth" in text:
            common_log_checks(result, sess, text, expect_clean_exit=True)
            result.need("[COPYPROT]" not in text,
                        "modal_close unexpectedly clicked Continue")
        result.note(f"run dir: {sess.run_dir}")
    return result


def scenario_audio(args, verbose: bool = False,
                   want_audio: bool = True) -> Result:
    result = Result("audio", verbose)
    sess, recorder = prepare_session_and_recorder(args, "audio", True, result)
    x = None
    try:
        sess.launch()
        x = X11()
        win_id = wait_for_window(x, sess, result)
        if not win_id:
            return result
        win = XWindow(x, win_id, result,
                      sess.screenshots if args.images else None)
        # Wait for the boot PC-speaker sequence to be programmed (the driver
        # programs divisor 4096 then 5752 for the two boot beats).
        if not sess.wait_for_log("[PIT] ch2 divisor=5752", timeout=6.0):
            result.need(False, "PC speaker boot beat sequence not observed in log")
        time.sleep(1.0)
        alive = sess.alive()
        win.check("after boot beats", alive)
        win.capture("audio_main", alive)
        x.send_wm_delete(win_id)
        exit_rc = sess.wait_exit(timeout=8.0)
        result.note(f"exit rc={exit_rc}")
        result.need(exit_rc == 0,
                    f"WM_DELETE_WINDOW after boot did not exit cleanly (rc {exit_rc})")
    finally:
        if x is not None:
            x.close()
        finish_audio(result, recorder, require_signal=True, verbose=True)
        text = sess.log_text()
        sess.terminate()
        if "booting recompiled SimEarth" in text:
            common_log_checks(result, sess, text, expect_clean_exit=True,
                              min_enters=0)
            result.need("[PIT] port61=23" in text,
                        "PC speaker gate init missing from log")
            result.need("[PIT] ch2 divisor=4096" in text,
                        "PC speaker divisor 4096 missing from log")
            result.need("[PIT] ch2 divisor=5752" in text,
                        "PC speaker divisor 5752 missing from log")
            result.need("[AUDIO] backend=sdl2 driver=pulseaudio speaker=" in text,
                        "runtime audio report missing backend/speaker state")
        result.note(f"run dir: {sess.run_dir}")
    return result


SCENARIOS = {
    "flow": scenario_flow,
    "modal_close": scenario_modal_close,
    "audio": scenario_audio,
}
SCENARIO_ORDER = ["flow", "modal_close", "audio"]


def main() -> int:
    if os.name == "nt":
        print("linux_window_smoke.py: Linux/X11 only; run inside WSL2/Linux "
              "(use tools/real_window_smoke.py on Windows)", file=sys.stderr)
        return 2

    default_game = os.environ.get("SIMEARTH_DIR")
    if not default_game:
        default_game = ("/mnt/c/Users/steph/Documents/emulators/emulators/"
                        "DOS/roms/SimEarth")
    ap = argparse.ArgumentParser(
        description="Linux/WSLg interactive-window and PulseAudio smoke test")
    ap.add_argument("--exe", default=str(ROOT / "build" / "wsl-sdl" /
                                         "simearth_recomp"))
    ap.add_argument("--game-dir", default=default_game)
    ap.add_argument("--only", default=",".join(SCENARIO_ORDER),
                    help="comma-separated subset of: " +
                         ",".join(SCENARIO_ORDER))
    ap.add_argument("--verbose", action="store_true")
    ap.add_argument("--time-scale", type=int, default=4)
    ap.add_argument("--watchdog", type=int, default=90)
    ap.add_argument("--audio-monitor", default=os.environ.get(
        "SIMEARTH_PULSE_MONITOR", "RDPSink.monitor"))
    ap.add_argument("--capture-audio", action="store_true",
                    help="also capture/measure PulseAudio audio in flow/modal_close")
    ap.add_argument("--no-images", dest="images", action="store_false",
                    help="do not save PNG screenshots under work/linux_smoke")
    ap.set_defaults(images=True)
    args = ap.parse_args()
    args.exe = str(Path(args.exe).resolve())
    args.game_dir = str(Path(args.game_dir).resolve())

    if not os.path.isfile(args.exe):
        print(f"FAIL: executable not found: {args.exe}", file=sys.stderr)
        return 2
    if not sys.platform.startswith("linux"):
        print("linux_window_smoke.py: requires Linux X11 (WSLg); skipping",
              file=sys.stderr)
        return 2
    if not os.environ.get("DISPLAY"):
        print("linux_window_smoke.py: DISPLAY is not set; skipping",
              file=sys.stderr)
        return 2
    if not os.path.isdir(args.game_dir):
        print(f"FAIL: game dir not found: {args.game_dir}", file=sys.stderr)
        return 2

    try:
        probe = X11()
        probe.close()
    except Exception as exc:
        print(f"linux_window_smoke.py: X11 unavailable ({exc}); skipping",
              file=sys.stderr)
        return 2

    selected = [s.strip() for s in args.only.split(",") if s.strip()]
    unknown = [s for s in selected if s not in SCENARIOS]
    if unknown:
        print(f"unknown scenario(s): {', '.join(unknown)}", file=sys.stderr)
        return 1
    selected = [s for s in SCENARIO_ORDER if s in selected]

    results: list[Result] = []
    for name in selected:
        print(f"=== {name} ===")
        if name in ("flow", "modal_close"):
            res = SCENARIOS[name](args, verbose=args.verbose,
                                  want_audio=args.capture_audio)
        else:
            res = SCENARIOS[name](args, verbose=args.verbose, want_audio=True)
        results.append(res)
        if args.verbose:
            for note in res.notes:
                if not note.startswith("cap["):
                    print(f"  note: {note}")
        if res.failures:
            for failure in res.failures:
                print(f"FAIL: {failure}")
        else:
            print(f"PASS {name} ({res.checks} checks)")

    failed = [r for r in results if r.failures]
    print(f"summary: {len(results) - len(failed)}/{len(results)} scenarios "
          f"passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
