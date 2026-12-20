#!/usr/bin/env python3
"""Linux/WSLg interactive-window smoke test for Lovelock.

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

Scenarios (default runs all of them in this order):
  flow         splash -> Help -> main -> File -> New Planet -> copy-protection
               Continue -> setup selections -> Begin/intro -> simulation
               advancing -> File -> Quit -> Discard -> clean guest exit 0.
  modal_close  Enter through splash/Help, open the copy-protection modal loop,
               then close the window with WM_DELETE_WINDOW and expect exit 0.
  audio        Windowed boot with real SDL2 PulseAudio output; records the
               monitor source across boot and closes cleanly with
               WM_DELETE_WINDOW, then asserts the captured PC-speaker samples
               are non-silent (Sound Mode I boot beats).
  host         Linux host CLI/prefs/env/keymap/enhancement checks (headless):
               --help/--version, invalid option/prefs/keymap exit 2 before boot,
               prefs/env/CLI precedence for scale/volume/mute/save_backups,
               keymap loading precedence, --enhance guest-trace/mute-focus,
               --no-enhance, and prefs game_dir fallback.
  save         Real X11 File -> Save Planet typed "test" -> complete 40,987-byte
               test.pla in cwd (not in the game dir) -> Saved correctly ->
               File -> Quit/Discard clean exit 0.
  load         Copy the save scenario's test.pla into a fresh cwd, drive
               File -> Load Planet through the copy-protection prompt/file list,
               dismiss the restored early-time event popup, verify the loaded
               planet advances, close with WM_DELETE_WINDOW exit 0.  Run 'save'
               first (the default run orders save before load).
  resize       Resize the X11 window (480x263 -> 960x525 -> 520x285), map XTEST
               clicks at each size through main/copy-protection modal/setup/Begin,
               include a zero-delay click edge regression, WM_DELETE close.
  qol          Real X11 --prefs scale=1 window + F12 BMP screenshot; --keymap
               remap + focus-loss held key/mouse release; --enhance mute-focus
               (unmuted and prior --mute) synthetic FocusIn/FocusOut traces; and
               --enhance guest-trace boot/Enter/summary.
  Note: F11/Alt+Enter fullscreen and --fullscreen are not exercised under
  WSLg X11: rootless WSLg Xwayland has no window manager and SDL desktop
  fullscreen drops the X connection (the display restarts at 640x480 until
  `wsl --shutdown`).  Focus-loss checks send synthetic X FocusIn/FocusOut
  events because there is no real X input focus/WM there.

Run inside WSL/Linux from the worktree root:

  GAME=/mnt/c/Users/steph/Documents/emulators/emulators/DOS/roms/SimEarth
  python3 tools/linux_window_smoke.py --exe build/wsl-sdl/Lovelock \\
      --game-dir "$GAME"
  python3 tools/linux_window_smoke.py --only flow --verbose --capture-audio
  python3 tools/linux_window_smoke.py --only audio --verbose
  python3 tools/linux_window_smoke.py --only host,qol --verbose
  python3 tools/linux_window_smoke.py --only save,load,resize --verbose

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
FILE_LOAD = (50, 42)
FILE_SAVE = (50, 54)
FILE_QUIT = (50, 122)
DLG_CONTINUE = (374, 153)
NEW_PLANET_EASY = (199, 91)
NEW_PLANET_RANDOM = (137, 160)
NEW_PLANET_GEOLOGIC = (220, 138)
NEW_PLANET_BEGIN = (218, 308)
NEW_PLANET_INTRO_DISMISS = (320, 260)
SAVE_DIALOG_NAME = (300, 58)
SAVE_DIALOG_SAVE = (388, 168)
SAVED_OK_CONTINUE = (313, 188)
LOAD_DIALOG_ROW = (170, 160)
LOAD_DIALOG_LOAD = (397, 157)
QUIT_DISCARD = (408, 226)

# File -> Save writes the complete 40,987-byte .pla into the process cwd.
SAVE_FILE_SIZE = 40987

WINDOW_TITLE = "Lovelock"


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


class XFocusChangeEvent(ctypes.Structure):
    _fields_ = [
        ("type", ctypes.c_int),
        ("serial", ctypes.c_ulong),
        ("send_event", ctypes.c_int),
        ("display", Display),
        ("window", Window),
        ("mode", ctypes.c_int),
        ("detail", ctypes.c_int),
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
        ("xfocus", XFocusChangeEvent),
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
        X.XResizeWindow.argtypes = [Display, Window, ctypes.c_uint, ctypes.c_uint]
        X.XResizeWindow.restype = ctypes.c_int
        X.XMoveResizeWindow.argtypes = [
            Display, Window, ctypes.c_int, ctypes.c_int,
            ctypes.c_uint, ctypes.c_uint,
        ]
        X.XMoveResizeWindow.restype = ctypes.c_int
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

    def _keycode(self, keysym_name: str) -> int:
        sym = self.x.XStringToKeysym(keysym_name.encode("ascii"))
        if not sym:
            raise RuntimeError(f"unknown keysym {keysym_name}")
        keycode = self.x.XKeysymToKeycode(self.dpy, sym)
        if not keycode:
            raise RuntimeError(f"no keycode for {keysym_name}")
        return int(keycode)

    def send_key_event(self, win: int, keysym_name: str, down: bool) -> int:
        keycode = self._keycode(keysym_name)
        event_type, mask = (2, 1) if down else (3, 2)  # KeyPress, KeyRelease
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
        return keycode

    def send_key(self, win: int, keysym_name: str = "Return", hold: float = 0.06) -> int:
        keycode = self.send_key_event(win, keysym_name, True)
        time.sleep(hold)
        self.send_key_event(win, keysym_name, False)
        time.sleep(hold)
        return keycode

    def send_focus(self, win: int, focused: bool) -> None:
        """Send synthetic X FocusIn/FocusOut to the SDL window.

        Rootless WSLg Xwayland has no real X input focus / window manager, so
        this is how SDL_WINDOWEVENT_FOCUS_GAINED/LOST are exercised there.
        """
        ev = XEvent()
        ev.xfocus.type = 9 if focused else 10  # FocusIn, FocusOut
        ev.xfocus.serial = 0
        ev.xfocus.send_event = 1
        ev.xfocus.display = self.dpy
        ev.xfocus.window = win
        ev.xfocus.mode = 0  # NotifyNormal
        ev.xfocus.detail = 3  # NotifyNonlinear
        self.x.XSendEvent(self.dpy, win, 0, 0, ctypes.byref(ev))
        self.x.XFlush(self.dpy)

    def resize_window(self, win: int, width: int, height: int) -> None:
        self.x.XResizeWindow(self.dpy, win, int(width), int(height))
        self.x.XSync(self.dpy, 0)

    def move_resize_window(self, win: int, x: int, y: int,
                           width: int, height: int) -> None:
        self.x.XMoveResizeWindow(self.dpy, win, int(x), int(y),
                                 int(width), int(height))
        self.x.XSync(self.dpy, 0)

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


def wait_until(predicate, timeout: float = 2.0, interval: float = 0.05) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if predicate():
            return True
        time.sleep(interval)
    return bool(predicate())


def bmp_stats(path: Path) -> tuple[int, int, int, int] | None:
    if not path.is_file():
        return None
    raw = path.read_bytes()
    if raw[:2] != b"BM" or len(raw) < 54:
        return None
    off = struct.unpack_from("<I", raw, 10)[0]
    w, h = struct.unpack_from("<ii", raw, 18)
    bpp = struct.unpack_from("<H", raw, 28)[0]
    if bpp != 24 or w <= 0 or h <= 0:
        return (w, h, 0, 0)
    stride = (w * 3 + 3) // 4 * 4
    colors = set()
    nonblack = 0
    for y in range(0, h, max(1, h // 50)):
        row = off + (h - 1 - y) * stride
        for x in range(0, w, max(1, w // 60)):
            i = row + x * 3
            b, g, r = raw[i], raw[i + 1], raw[i + 2]
            colors.add((r, g, b))
            if r or g or b:
                nonblack += 1
    return (w, h, len(colors), nonblack)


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
        if g[5] < 0 or g[6] < 0:
            # Rootless WSLg Xwayland without a window manager can leave a new
            # window at a negative root position (affects XTEST pointer
            # injection).  Move it to a positive root coordinate so mouse
            # mapping still uses the real window origin.
            x.move_resize_window(win, 80, 80, g[2], g[3])
            g = x.wait_geometry(win)
        self.width, self.height = g[2], g[3]
        self.depth = g[4]
        self.origin = (g[5], g[6])
        # Warm up XTEST pointer injection under WSLg: the very first synthetic
        # motion after a fresh WSLg/Xwayland start can be dropped, which would
        # otherwise lose the first drag/click before the edges reach SDL.
        sx, sy = self.root_xy(320, 175)
        for _ in range(2):
            x.focus_pointer(sx, sy)
            time.sleep(0.08)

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

    def key_down(self, keysym: str) -> None:
        self.x.send_key_event(self.win, keysym, True)

    def key_up(self, keysym: str) -> None:
        self.x.send_key_event(self.win, keysym, False)

    def type_text(self, text: str, hold: float = 0.05) -> None:
        for ch in text:
            self.x.send_key(self.win, ch, hold)
            time.sleep(0.08)

    def resize(self, width: int, height: int, timeout: float = 3.0) -> tuple[int, int]:
        self.x.resize_window(self.win, width, height)
        deadline = time.monotonic() + timeout
        w, h = width, height
        while time.monotonic() < deadline:
            try:
                g = self.x.geometry(self.win)
            except RuntimeError:
                g = None
            if g and (g[2], g[3]) == (width, height):
                w, h = g[2], g[3]
                break
            if g:
                w, h = g[2], g[3]
            time.sleep(0.05)
        self.width, self.height = w, h
        time.sleep(0.15)
        return w, h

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
                 time_scale: int, watchdog: int, extra_args: list[str] | None = None,
                 extra_env: dict[str, str] | None = None,
                 prepare=None):
        self.exe = exe
        self.game_dir = game_dir
        self.name = name
        self.run_dir = ROOT / "work" / "linux_smoke" / name
        self.time_scale = time_scale
        self.watchdog = watchdog
        self.extra_args = list(extra_args or [])
        if "--sound" not in self.extra_args:
            # Linux interactive smoke captures/asserts the PC-speaker path.
            self.extra_args += ["--sound", "pc"]
        self.extra_env = dict(extra_env or {})
        self.prepare = prepare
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
        if self.prepare is not None:
            self.prepare(self.run_dir)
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
        env.update(self.extra_env)
        try:
            self.log_tmp.unlink()
        except OSError:
            pass
        self.log_file = open(self.log_tmp, "wb")
        self.proc = subprocess.Popen(
            [str(self.exe), "--game-dir", self.game_dir] + self.extra_args,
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
    result.need(False, "Lovelock X11 window did not appear")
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


def new_planet_to_sim(win: XWindow, result: Result, sess: Session,
                      main_cap: Capture | None) -> Capture | None:
    """Drive File -> New Planet through the copy-protection modal, setup
    choices, Begin/name dialog, intro dismissal and into an advancing
    simulation.  Shared by the save/resize scenarios."""
    dialog, setup = open_new_planet(win, result, sess, main_cap)
    if not result.need(setup is not None, "New Planet setup missing"):
        return None
    previous = setup
    for label, point in [
        ("Easy", NEW_PLANET_EASY),
        ("Random", NEW_PLANET_RANDOM),
        ("Geologic", NEW_PLANET_GEOLOGIC),
    ]:
        win.click(*point, label=f"{label} click")
        time.sleep(0.18)
        alive = sess.alive()
        win.check(f"after {label}", alive)
        cap, d = win.wait_capture_change(
            f"choice_{label.lower()}", previous, 0, sess, timeout=2.5)
        result.note(f"{label} capture diff {d}")
        result.need(d > 0, f"{label} click had no visible effect (diff {d})")
        previous = cap
    win.click(*NEW_PLANET_BEGIN, label="Begin click")
    name_dialog, d_begin = win.wait_capture_change(
        "name_dialog", previous, 500, sess, timeout=4.0)
    alive = sess.alive()
    win.check("name/time dialog", alive)
    result.note(f"Begin -> name/time dialog capture diff {d_begin}")
    result.need(d_begin > 500,
                f"name/time dialog did not appear (diff {d_begin})")
    win.click(*NEW_PLANET_INTRO_DISMISS, label="intro dismiss click")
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
    return sim2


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


# ---------------------------------------------------------------------------
# Host CLI/prefs/keymap/enhancement and Linux interactive gap scenarios


def _host_env(extra: dict | None = None) -> dict[str, str]:
    env = os.environ.copy()
    for key in list(env):
        if key.upper().startswith("SIMEARTH_"):
            env.pop(key, None)
    env["SIMEARTH_HEADLESS"] = "1"
    env.update(extra or {})
    return env


def _run_host_cli(exe: Path, args: list[str], cwd: Path,
                  extra_env: dict | None = None,
                  timeout: float = 15.0) -> tuple[int, str]:
    cwd.mkdir(parents=True, exist_ok=True)
    proc = subprocess.run(
        [str(exe)] + list(args), cwd=str(cwd), env=_host_env(extra_env),
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
    return proc.returncode, proc.stdout.decode("utf-8", errors="replace")


def _parse_host_line(text: str) -> dict[str, str] | None:
    m = re.search(
        r"\[HOST\] prefs=(.*?) scale=(auto|fit|1|2|3) fullscreen=([01]) "
        r"volume=(\S+) mute=(\S+) save_backups=(\S+)", text)
    if not m:
        return None
    return {
        "prefs": m.group(1), "scale": m.group(2), "fullscreen": m.group(3),
        "volume": m.group(4), "mute": m.group(5), "save_backups": m.group(6),
    }


def _parse_keymap_line(text: str) -> dict[str, str | int] | None:
    m = re.search(r"\[HOST\] keymap=(.*?) entries=(\d+)", text)
    if not m:
        return None
    return {"path": m.group(1), "entries": int(m.group(2))}


def _enh_features(text: str) -> set[str]:
    m = re.search(r"\[ENH\] enabled features=(\S+)", text)
    if not m:
        return set()
    return {s for s in m.group(1).split(",") if s}


def scenario_host(args, verbose: bool = False,
                  want_audio: bool = False) -> Result:
    """Linux host CLI/prefs/keymap/enhancement checks (headless).

    Runs the real Linux executable with the same host option parsing and
    trace lines validated by tools/host_options_test.py on Windows, without
    needing a window: --help/--version, invalid options/prefs/keymap exits 2
    before boot, prefs/env/CLI precedence for volume/mute/save_backups/scale,
    keymap loading precedence, enhancement enable/precedence/--no-enhance,
    and prefs game_dir fallback.
    """
    result = Result("host", verbose)
    base = ROOT / "work" / "linux_smoke" / "host"
    shutil.rmtree(base, ignore_errors=True)
    base.mkdir(parents=True, exist_ok=True)
    exe = Path(args.exe)
    game = args.game_dir
    gargs = ["--game-dir", game]

    def check(name: str, cond: bool, detail: str = "") -> None:
        result.checks += 1
        if not cond:
            result.failures.append(f"{name}: {detail}")

    def no_boot(text: str) -> bool:
        return "booting recompiled SimEarth" not in text

    # --help / --version succeed without game files (run from an empty cwd).
    cli_dir = base / "cli"
    cli_dir.mkdir()
    rc, out = _run_host_cli(exe, ["--help"], cli_dir)
    for needle in ("--prefs", "--keymap", "--enhance", "--scale", "--volume"):
        check("help_flag", rc == 0 and needle in out and no_boot(out),
              f"rc={rc} needle={needle}")
    rc, out = _run_host_cli(exe, ["--version"], cli_dir)
    check("version_flag", rc == 0 and "Lovelock " in out and no_boot(out),
          f"rc={rc} out={out[:120]!r}")

    # Invalid CLI/prefs/keymap values fail with exit 2 before booting.
    rc, out = _run_host_cli(exe, gargs + ["--scale", "9"], base / "bad_scale")
    check("invalid_scale", rc == 2 and "invalid --scale value '9'" in out and
          no_boot(out), f"rc={rc} out={out[:160]!r}")
    rc, out = _run_host_cli(
        exe, gargs + ["--keymap", str(base / "missing.map")], base / "bad_keymap")
    check("missing_keymap", rc == 2 and "cannot read keymap file" in out and
          no_boot(out), f"rc={rc} out={out[:160]!r}")
    bad_prefs = base / "bad.ini"
    bad_prefs.write_text("enhance = bogus\n", encoding="ascii")
    rc, out = _run_host_cli(
        exe, gargs + ["--prefs", str(bad_prefs)], base / "bad_prefs")
    check("invalid_prefs", rc == 2 and "invalid value 'bogus' for 'enhance'" in out
          and no_boot(out), f"rc={rc} out={out[:160]!r}")

    # Keymap / prefs fixtures.
    k_env = base / "env.map"
    k_env.write_text("Z = 1E61\n", encoding="ascii")
    k_cli = base / "cli.map"
    k_cli.write_text("Z = 1E61\nX = 1F53\n", encoding="ascii")
    prefs = base / "host.ini"
    prefs.write_text(
        "scale = 1\nvolume = 33\nmute = on\nsave_backups = on\n"
        "enhance = guest-trace\n", encoding="ascii")

    boot_env = {"SIMEARTH_TRACE": "1", "SIMEARTH_WATCHDOG": "1"}

    # Default boot: unset host settings, empty keymap, no [ENH].
    rc, out = _run_host_cli(
        exe, gargs, base / "run_default",
        {**boot_env, "SIMEARTH_PREFS": "", "SIMEARTH_WATCHDOG": "2"})
    hl = _parse_host_line(out) or {}
    check("default_host_line",
          rc == 3 and "booting recompiled SimEarth" in out and
          hl.get("prefs") == "-" and hl.get("scale") == "auto" and
          hl.get("fullscreen") == "0" and hl.get("volume") == "unset" and
          hl.get("mute") == "unset" and hl.get("save_backups") == "unset",
          f"rc={rc} host={hl}")
    check("default_keymap", (_parse_keymap_line(out) or {}).get("path") == "-" and
          (_parse_keymap_line(out) or {}).get("entries") == 0, out[:200])
    check("default_no_enh", "[ENH]" not in out and
          "0 missed this run" in out, f"rc={rc}")

    # Prefs only: values + enhance = guest-trace from prefs.
    rc, out = _run_host_cli(
        exe, gargs + ["--prefs", str(prefs)], base / "run_prefs",
        {"SIMEARTH_TRACE": "1", "SIMEARTH_WATCHDOG": "2",
         "SIMEARTH_ENHANCE_TRACE": "1"})
    hl = _parse_host_line(out) or {}
    check("prefs_host_line",
          rc == 3 and hl.get("prefs") == str(prefs) and
          hl.get("scale") == "1" and hl.get("volume") == "33" and
          hl.get("mute") == "1" and hl.get("save_backups") == "1",
          f"rc={rc} host={hl}")
    check("prefs_enhance_guest_trace",
          _enh_features(out) == {"guest-trace"} and
          "[ENH] enabled features=guest-trace" in out, out[:300])
    check("prefs_keymap_default",
          (_parse_keymap_line(out) or {}).get("path") == "-" and
          (_parse_keymap_line(out) or {}).get("entries") == 0, out[:200])

    # Environment overrides prefs; keymap/env values win over prefs.
    env_extra = {
        "SIMEARTH_TRACE": "1", "SIMEARTH_WATCHDOG": "1",
        "SIMEARTH_VOLUME": "44", "SIMEARTH_MUTE": "0",
        "SIMEARTH_SAVE_BACKUPS": "0",
        "SIMEARTH_KEYMAP": str(k_env),
        "SIMEARTH_ENHANCE": "mute-focus",
    }
    rc, out = _run_host_cli(
        exe, gargs + ["--prefs", str(prefs)], base / "run_env", env_extra)
    hl = _parse_host_line(out) or {}
    km = _parse_keymap_line(out) or {}
    check("env_over_prefs",
          rc == 3 and hl.get("prefs") == str(prefs) and
          hl.get("scale") == "1" and hl.get("volume") == "44" and
          hl.get("mute") == "0" and hl.get("save_backups") == "0",
          f"rc={rc} host={hl}")
    check("env_keymap", km.get("path") == str(k_env) and km.get("entries") == 1,
          f"km={km}")
    check("env_enhance", _enh_features(out) == {"mute-focus"}, out[:300])

    # CLI overrides existing environment and prefs.
    rc, out = _run_host_cli(
        exe, gargs + ["--prefs", str(prefs), "--scale", "2",
                      "--volume", "70", "--mute", "--save-backups",
                      "--keymap", str(k_cli),
                      "--enhance", "guest-trace,mute-focus"],
        base / "run_cli",
        {**env_extra, "SIMEARTH_WATCHDOG": "2", "SIMEARTH_ENHANCE_TRACE": "1"})
    hl = _parse_host_line(out) or {}
    km = _parse_keymap_line(out) or {}
    check("cli_over_env_prefs",
          rc == 3 and hl.get("scale") == "2" and hl.get("volume") == "70" and
          hl.get("mute") == "1" and hl.get("save_backups") == "1",
          f"rc={rc} host={hl}")
    check("cli_keymap_entries", km.get("path") == str(k_cli) and
          km.get("entries") == 2, f"km={km}")
    check("cli_enhance_both", _enh_features(out) ==
          {"guest-trace", "mute-focus"}, out[:300])

    # --no-enhance beats SIMEARTH_ENHANCE=guest-trace; no [ENH] output.
    rc, out = _run_host_cli(
        exe, gargs + ["--no-enhance"], base / "run_no_enhance",
        {**boot_env, "SIMEARTH_ENHANCE": "guest-trace",
         "SIMEARTH_PREFS": ""})
    check("no_enhance_override", rc == 3 and "[ENH]" not in out and
          "booting recompiled SimEarth" in out, f"rc={rc}")

    # Prefs game_dir fallback (no --game-dir / SIMEARTH_DIR).
    prefs_gd = base / "game_dir.ini"
    prefs_gd.write_text(f"game_dir = {game}\nvolume = 19\n", encoding="ascii")
    rc, out = _run_host_cli(
        exe, ["--prefs", str(prefs_gd)], base / "run_game_dir",
        {**boot_env, "SIMEARTH_WATCHDOG": "1"})
    hl = _parse_host_line(out) or {}
    check("prefs_game_dir_fallback",
          rc == 3 and "booting recompiled SimEarth" in out and
          hl.get("volume") == "19", f"rc={rc} host={hl}")

    result.note(f"host checks: {result.checks} checks, base {base}")
    return result


def scenario_save(args, verbose: bool = False,
                  want_audio: bool = False) -> Result:
    """Real X11 File -> Save Planet typing 'test' -> complete test.pla ->
    Saved correctly -> File -> Quit -> Discard clean exit.  Also verifies
    cwd/game-dir isolation: the save is created in the process cwd and not in
    the read-only game directory."""
    result = Result("save", verbose)
    game_dir = Path(args.game_dir)
    game_save = game_dir / "test.pla"
    game_save_before = game_save.exists()
    sess = Session(args.exe, args.game_dir, "save", args.time_scale, args.watchdog)
    sess.prepare_dir()
    save_path = sess.run_dir / "test.pla"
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
        sim2 = new_planet_to_sim(win, result, sess, caps.get("main"))
        if not result.need(sim2 is not None, "simulation before Save missing"):
            return result

        win.drag(*FILE_HEADER, *FILE_SAVE)
        time.sleep(0.45)
        alive = sess.alive()
        win.check("File -> Save Planet", alive)
        save_dialog, d_save = win.wait_capture_change(
            "save_dialog", sim2, 200, sess, timeout=4.0)
        result.note(f"simulation -> Save dialog capture diff {d_save}")
        result.need(d_save > 200,
                    f"Save Planet dialog did not appear (diff {d_save})")
        win.click(*SAVE_DIALOG_NAME, label="Save name field click")
        time.sleep(0.2)
        win.check("Save name field focused", sess.alive())
        win.type_text("test")
        time.sleep(0.3)
        win.check("after typing save filename", sess.alive())
        typed, d_type = win.wait_capture_change(
            "typed", save_dialog, 0, sess, timeout=2.0)
        result.note(f"save filename typing capture diff {d_type}")
        result.need(d_type > 0,
                    f"real typed save filename had no visible effect (diff {d_type})")
        win.click(*SAVE_DIALOG_SAVE, label="Save button click")
        wait_until(lambda: save_path.is_file() and
                   save_path.stat().st_size >= SAVE_FILE_SIZE, timeout=5.0)
        win.check("after Save button", sess.alive())
        size = save_path.stat().st_size if save_path.is_file() else -1
        result.note(f"saved file {save_path}: {size} bytes")
        result.need(size == SAVE_FILE_SIZE,
                    f"Save Planet did not create complete test.pla "
                    f"(size {size}, expected {SAVE_FILE_SIZE})")
        result.need((game_dir / "test.pla").exists() == game_save_before,
                    "Save Planet wrote test.pla into the game directory")
        time.sleep(0.6)
        win.check("Saved correctly confirmation dialog", sess.alive())
        saved_confirm, d_closed = win.wait_capture_change(
            "saved_confirm", typed, 500, sess, timeout=4.0)
        result.note(f"Save dialog -> Saved correctly capture diff {d_closed}")
        result.need(d_closed > 500,
                    f"Save confirmation did not replace dialog (diff {d_closed})")
        win.click(*SAVED_OK_CONTINUE, label="Saved correctly Continue click")
        time.sleep(0.35)
        win.check("after dismissing Saved correctly", sess.alive())
        after_save, d_saved = win.wait_capture_change(
            "after_save", saved_confirm, 500, sess, timeout=4.0)
        result.note(f"Saved correctly -> simulation capture diff {d_saved}")
        result.need(d_saved > 500,
                    f"Saved correctly dialog did not close (diff {d_saved})")

        win.drag(*FILE_HEADER, *FILE_QUIT)
        time.sleep(0.35)
        if sess.alive():
            win.check("File -> Quit dialog", sess.alive())
            quit_confirm, d_quit = win.wait_capture_change(
                "quit_confirm", after_save, 200, sess, timeout=2.5)
            result.note(f"simulation -> quit confirmation capture diff {d_quit}")
            if sess.alive():
                result.need(d_quit > 200,
                            f"File -> Quit confirmation did not appear "
                            f"(diff {d_quit})")
                win.click(*QUIT_DISCARD, label="Quit Discard")
        else:
            # A freshly saved planet with no later edits can exit directly
            # from File -> Quit without the Save Changes confirmation modal.
            result.note("File -> Quit exited directly after Save")
        exit_rc = sess.wait_exit(timeout=10.0)
        result.note(f"exit rc={exit_rc}")
        result.need(exit_rc == 0,
                    f"File -> Quit/Discard did not exit cleanly (rc {exit_rc})")
    finally:
        if x is not None:
            x.close()
        text = sess.log_text()
        sess.terminate()
        if "booting recompiled SimEarth" in text:
            common_log_checks(result, sess, text, expect_clean_exit=True)
            result.need("[COPYPROT]" in text and "auto-answer" in text,
                        "copy-protection auto-answer was not reached")
            result.need(text.count("[IRQ09] make scan=14 ascii=74") >= 2,
                        "real typed 't' key events were not delivered")
            result.need(text.count("[IRQ09] make scan=12 ascii=65") >= 1 and
                        text.count("[IRQ09] make scan=1F ascii=73") >= 1,
                        "real typed 'e'/'s' key events were not delivered")
            result.need("create 'C:\\\\test.pla' -> ok" in text or
                        "create 'C:\\test.pla' -> ok" in text,
                        "guest did not create test.pla")
        result.note(f"run dir: {sess.run_dir}")
    return result


def scenario_load(args, verbose: bool = False,
                  want_audio: bool = False) -> Result:
    """Load the test.pla saved by the Linux 'save' scenario through File ->
    Load Planet, verify the loaded planet advances and close with
    WM_DELETE_WINDOW clean exit."""
    result = Result("load", verbose)
    save_file = ROOT / "work" / "linux_smoke" / "save" / "test.pla"
    if not save_file.is_file():
        result.failures.append(
            f"Linux saved test.pla missing ({save_file}); run 'save' first")
        result.checks += 1
        return result
    game_dir = Path(args.game_dir)
    game_save_before = (game_dir / "test.pla").exists()

    def prepare(run_dir: Path) -> None:
        shutil.copy2(save_file, run_dir / "test.pla")

    sess = Session(args.exe, args.game_dir, "load", args.time_scale,
                   args.watchdog, prepare=prepare)
    sess.prepare_dir()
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
        win.drag(*FILE_HEADER, *FILE_LOAD)
        time.sleep(0.45)
        win.check("Load Planet copy-protection dialog", sess.alive())
        dialog, d_dlg = win.wait_capture_change(
            "load_dialog0", caps.get("main"), 200, sess, timeout=4.0)
        result.note(f"main -> Load copy-protection dialog diff {d_dlg}")
        result.need(d_dlg > 200,
                    f"Load Planet dialog did not appear (diff {d_dlg})")
        win.click(*DLG_CONTINUE, label="Load Continue click")
        time.sleep(0.35)
        sess.wait_for_log("[COPYPROT]", timeout=3.0)
        win.check("Load file list dialog", sess.alive())
        load_list, d_list = win.wait_capture_change(
            "load_list", dialog, 200, sess, timeout=4.0)
        result.note(f"Load Continue -> file list capture diff {d_list}")
        result.need(d_list > 200,
                    f"Load file list did not appear (diff {d_list})")
        win.click(*LOAD_DIALOG_ROW, label="Load file row click")
        time.sleep(0.3)
        win.check("after selecting saved file row", sess.alive())
        win.click(*LOAD_DIALOG_LOAD, label="Load button click")
        opened = sess.wait_for_log("TEST.pla' mode=0 -> ok", timeout=5.0)
        result.need(opened, "Load Planet did not open TEST.pla (timeout)")
        time.sleep(0.7)
        win.check("loaded planet", sess.alive())
        loaded, d_load = win.wait_capture_change(
            "loaded", load_list, 500, sess, timeout=4.0)
        result.note(f"Load dialog -> loaded planet capture diff {d_load}")
        result.need(d_load > 500,
                    f"loaded planet screen did not replace dialog (diff {d_load})")
        # A restored save from early geologic time may pop an event window
        # ("Creation of the oceans..."): dismiss it, then require the loaded
        # simulation to visibly advance.
        win.click(320, 128, label="dismiss loaded event popup")
        time.sleep(0.25)
        alive = sess.alive()
        win.check("after loaded event dismiss", alive)
        dismissed, d_pop = win.wait_capture_change(
            "after_load_dismiss", loaded, 100, sess, timeout=3.0)
        result.note(f"loaded event popup dismiss capture diff {d_pop}")
        result.need(d_pop > 100,
                    f"loaded event popup did not dismiss (diff {d_pop})")
        time.sleep(0.8)
        advanced, d_adv = win.wait_capture_change(
            "advanced", dismissed, 0, sess, timeout=3.0)
        result.note(f"loaded simulation advance capture diff {d_adv}")
        result.need(d_adv > 0,
                    f"loaded simulation did not visibly advance (diff {d_adv})")
        win.check("before WM_DELETE_WINDOW", sess.alive())
        x.send_wm_delete(win_id)
        exit_rc = sess.wait_exit(timeout=10.0)
        result.note(f"exit rc={exit_rc}")
        result.need(exit_rc == 0,
                    f"WM_DELETE_WINDOW did not exit cleanly (rc {exit_rc})")
        result.need((game_dir / "test.pla").exists() == game_save_before,
                    "Load Planet wrote test.pla into the game directory")
    finally:
        if x is not None:
            x.close()
        text = sess.log_text()
        sess.terminate()
        if "booting recompiled SimEarth" in text:
            common_log_checks(result, sess, text, expect_clean_exit=True)
            result.need("[COPYPROT]" in text and "auto-answer" in text,
                        "Load Planet copy-protection prompt was not auto-answered")
            result.need(bool(re.search(
                r"\[DOS\] open '[^']*TEST\.pla' mode=0 -> ok", text, re.I)),
                "Load Planet did not open TEST.pla")
        result.note(f"run dir: {sess.run_dir}")
    return result


def scenario_resize(args, verbose: bool = False,
                    want_audio: bool = False) -> Result:
    """Real X11 resize path: resize through several client sizes, map XTEST
    clicks at each size (main map, copy-protection modal, setup choices,
    Begin), zero-delay click regression, and WM_DELETE_WINDOW clean exit."""
    result = Result("resize", verbose)
    sess = Session(args.exe, args.game_dir, "resize", args.time_scale,
                   args.watchdog)
    sess.prepare_dir()
    x = None
    try:
        sess.launch()
        x = X11()
        win_id = wait_for_window(x, sess, result)
        if not win_id:
            return result
        win = XWindow(x, win_id, result,
                      sess.screenshots if args.images else None)
        result.note(f"initial client {win.width}x{win.height} origin={win.origin}")
        caps = boot_to_main(win, result, sess)
        main = caps.get("main")

        size = win.resize(480, 263)
        result.need(size == (480, 263),
                    f"resize to 480x263 produced client {size}")
        win.check("after first resize", sess.alive())
        small = win.capture("small", sess.alive())
        result.need(small is not None and (small.width, small.height) == size,
                    "window capture dimensions do not match resized client")
        if small:
            result.need(small.colors >= 8 and small.nonblack > 500,
                        "resized window client appears blank: " + small.stats())
        win.drag(*FILE_HEADER, *FILE_NEW_PLANET)
        time.sleep(0.35)
        win.check("resized copy-protection dialog", sess.alive())
        dialog_small, d_small = win.wait_capture_change(
            "dialog_small", small, 80, sess, timeout=4.0)
        result.note(f"resized main -> dialog capture diff {d_small}")
        result.need(d_small > 80,
                    f"resized click mapping did not open dialog (diff {d_small})")

        size = win.resize(960, 525)
        result.need(size == (960, 525),
                    f"resize to 960x525 produced client {size}")
        win.check("resize during copy-protection modal loop", sess.alive())
        dialog_large = win.capture("dialog_large", sess.alive())
        if dialog_large:
            result.need(dialog_large.colors >= 8 and
                        dialog_large.nonblack > 1000,
                        "window blank after resizing modal dialog: " +
                        dialog_large.stats())
        # Zero-delay press+release (both edges between guest polls) must still
        # produce a click; regression for the raw mouse edge queue.
        win.click(*DLG_CONTINUE, hold=0.0, label="fast zero-delay Continue")
        time.sleep(0.35)
        sess.wait_for_log("[COPYPROT]", timeout=3.0)
        win.check("after fast Continue at resized coords", sess.alive())
        setup_large, d_fast = win.wait_capture_change(
            "setup_large", dialog_large, 300, sess, timeout=4.0)
        result.note(f"fast click at resized coords capture diff {d_fast}")
        result.need(d_fast > 300,
                    f"fast click/continue at resized coords failed (diff {d_fast})")

        size = win.resize(520, 285)
        result.need(size == (520, 285),
                    f"resize to 520x285 produced client {size}")
        win.check("resize before setup clicks", sess.alive())
        setup_small = win.capture("setup_small", sess.alive())
        if setup_small:
            result.need(setup_small.colors >= 8 and setup_small.nonblack > 500,
                        "window blank after third resize: " +
                        setup_small.stats())
        previous = setup_small
        for label, point in [
            ("Easy", NEW_PLANET_EASY),
            ("Random", NEW_PLANET_RANDOM),
            ("Geologic", NEW_PLANET_GEOLOGIC),
        ]:
            win.click(*point, label=f"resized {label} click")
            time.sleep(0.18)
            win.check(f"after resized {label}", sess.alive())
            cap, d = win.wait_capture_change(
                f"resized_{label.lower()}", previous, 0, sess, timeout=2.5)
            result.note(f"resized {label} capture diff {d}")
            result.need(d > 0,
                        f"resized {label} click had no visible effect (diff {d})")
            previous = cap
        win.click(*NEW_PLANET_BEGIN, label="resized Begin click")
        cap_begin, d_begin = win.wait_capture_change(
            "resized_begin", previous, 300, sess, timeout=4.0)
        win.check("resized name/time dialog", sess.alive())
        result.note(f"resized Begin dialog capture diff {d_begin}")
        result.need(d_begin > 300,
                    f"resized Begin click did not open dialog (diff {d_begin})")
        win.click(*NEW_PLANET_INTRO_DISMISS, label="resized intro dismiss click")
        sim, d_sim = win.wait_capture_change(
            "resized_sim", cap_begin, 300, sess, timeout=5.0)
        win.check("resized running simulation", sess.alive())
        result.note(f"resized intro -> simulation capture diff {d_sim}")
        result.need(d_sim > 300,
                    f"resized flow did not start simulation (diff {d_sim})")
        win.check("before WM_DELETE_WINDOW", sess.alive())
        x.send_wm_delete(win_id)
        exit_rc = sess.wait_exit(timeout=10.0)
        result.note(f"exit rc={exit_rc}")
        result.need(exit_rc == 0,
                    f"WM_DELETE_WINDOW did not exit cleanly (rc {exit_rc})")
    finally:
        if x is not None:
            x.close()
        text = sess.log_text()
        sess.terminate()
        if "booting recompiled SimEarth" in text:
            common_log_checks(result, sess, text, expect_clean_exit=True)
            result.need("[COPYPROT]" in text and "auto-answer" in text,
                        "copy-protection auto-answer not reached in resized flow")
        result.note(f"run dir: {sess.run_dir}")
    return result


def scenario_qol(args, verbose: bool = False,
                 want_audio: bool = False) -> Result:
    """Real X11 checks for host prefs/scale/F12, keymap remapping + focus-loss
    input release, mute-focus enhancement (unmuted and prior --mute), and
    guest-trace summary.  Focus events are synthetic X FocusIn/FocusOut sent
    to the SDL window because rootless WSLg Xwayland has no WM/real focus."""
    result = Result("qol", verbose)
    qfiles = ROOT / "work" / "linux_smoke" / "qol_files"
    shutil.rmtree(qfiles, ignore_errors=True)
    qfiles.mkdir(parents=True, exist_ok=True)
    prefs = qfiles / "prefs.ini"
    prefs.write_text("scale = 1\nvolume = 27\nmute = off\nsave_backups = off\n",
                     encoding="ascii")
    kfile = qfiles / "keys.map"
    kfile.write_text("Z = 1E61\nX = 1F53\n", encoding="ascii")

    def launch(name: str, extra_args: list[str], extra_env: dict | None = None):
        sess = Session(args.exe, args.game_dir, name, args.time_scale,
                       args.watchdog, extra_args=extra_args,
                       extra_env=extra_env)
        sess.prepare_dir()
        sess.launch()
        x = X11()
        win_id = wait_for_window(x, sess, result)
        if not win_id:
            x.close()
            sess.terminate()
            return None, None, None
        win = XWindow(x, win_id, result,
                      sess.screenshots if args.images else None)
        return sess, x, win

    # --- prefs scale=1 window + F12 host screenshot -----------------------
    sess = x = win = None
    try:
        sess, x, win = launch("qol_prefs", ["--prefs", str(prefs)],
                              {"SIMEARTH_ENHANCE_TRACE": "1"})
        if sess:
            ok = sess.wait_for_log("[VIDEO] mode 10", timeout=8.0)
            result.need(ok, "prefs scale=1 run did not reach mode 10")
            hl = _parse_host_line(sess.log_text()) or {}
            result.need(hl.get("prefs") == str(prefs) and
                        hl.get("scale") == "1" and hl.get("volume") == "27" and
                        hl.get("mute") == "0" and hl.get("save_backups") == "0",
                        f"--prefs host line mismatch: {hl}")
            km = _parse_keymap_line(sess.log_text()) or {}
            result.need(km.get("path") == "-" and km.get("entries") == 0,
                        f"default keymap line mismatch: {km}")
            g = x.geometry(win.win)
            result.need((g[2], g[3]) == (640, 350),
                        f"--prefs scale=1 window {g[2]}x{g[3]} != 640x350")
            win.key_tap("F12")
            shot = sess.run_dir / "work" / "screenshot_001.bmp"
            got = wait_until(lambda: shot.is_file(), timeout=4.0)
            st = bmp_stats(shot) if got else None
            result.need(st is not None and st[0] == 640 and st[1] == 350 and
                        st[2] >= 4 and st[3] > 0,
                        f"F12 screenshot stats unexpected: {st}")
            txt = sess.log_text()
            result.need("[IRQ09] make scan=58" not in txt,
                        "F12 leaked to guest")
            result.need("[ENH]" not in txt,
                        "default-off qol prefs run emitted [ENH]")
            result.need("snapshot work/screenshot_001.bmp" in txt,
                        "F12 screenshot not logged via video_snapshot")
            x.send_wm_delete(win.win)
            rc = sess.wait_exit(timeout=8.0)
            result.need(rc == 0,
                        f"qol_prefs WM_DELETE_WINDOW exit rc={rc}")
            text = sess.log_text()
            common_log_checks(result, sess, text, expect_clean_exit=True,
                              min_enters=0)
    finally:
        if x is not None:
            x.close()
        if sess is not None:
            sess.terminate()

    # --- keymap remap + focus-loss key/mouse release ----------------------
    sess = x = win = None
    try:
        sess, x, win = launch(
            "qol_keymap", ["--keymap", str(kfile)],
            {"SIMEARTH_ENHANCE_TRACE": "1"})
        if sess:
            caps = boot_to_main(win, result, sess)
            txt = sess.log_text()
            result.need(str(kfile) in txt and "[HOST] keymap=" in txt,
                        "--keymap path missing from host trace")
            km = _parse_keymap_line(txt) or {}
            result.need(km.get("path") == str(kfile) and km.get("entries") == 2,
                        f"keymap trace mismatch: {km}")
            # Establish focused state first so synthetic FocusOut maps to lost.
            x.send_focus(win.win, True)
            time.sleep(0.25)
            win.type_text("t")  # unmapped printable key uses pending/text path
            result.need(wait_until(
                lambda: "[IRQ09] make scan=14 ascii=74" in sess.log_text(),
                timeout=2.0), "unmapped real X11 key 't' not delivered")
            win.key_down("z")
            time.sleep(0.08)
            win.key_up("z")
            result.need(wait_until(
                lambda: "[HOST] keymap host=2C ax=1E61" in sess.log_text(),
                timeout=2.0), "keymap trace host=2C ax=1E61 missing")
            result.need(wait_until(
                lambda: "[IRQ09] make scan=1E ascii=61" in sess.log_text() and
                "[IRQ09] break scan=1E ascii=00" in sess.log_text(),
                timeout=2.0), "remapped Z make/break not delivered")
            result.need("[IRQ09] make scan=2C" not in sess.log_text(),
                        "remapped physical Z leaked as guest scan 2C")
            # Hold remapped key + mouse button, focus loss releases both with
            # a single guest break; late key-up/button-up must not duplicate.
            win.move(320, 175)
            time.sleep(0.1)
            win.key_down("z")
            time.sleep(0.12)
            x.button(True)
            time.sleep(0.15)
            x.send_focus(win.win, False)
            # SDL2 may synthesize a key-up on focus loss before delivering
            # SDL_WINDOWEVENT_FOCUS_LOST, so the guest break can arrive via
            # either path; require exactly one guest break and the mouse
            # release trace.
            got = wait_until(
                lambda: "[HOST] focus-lost release mouse buttons=0x1" in
                sess.log_text() and
                sess.log_text().count("[IRQ09] break scan=1E ascii=00") >= 2,
                timeout=2.0)
            txt = sess.log_text()
            if not got:
                result.failures.append(
                    "focus loss did not release held remapped key+mouse: "
                    f"keys={txt.count('[HOST] focus-lost release keys=1')} "
                    f"mouse={txt.count('[HOST] focus-lost release mouse')} "
                    f"breaks={txt.count('[IRQ09] break scan=1E ascii=00')}")
            result.checks += 1
            x.button(False)
            time.sleep(0.1)
            win.key_up("z")
            time.sleep(0.25)
            x.send_focus(win.win, True)
            time.sleep(0.2)
            txt = sess.log_text()
            breaks = txt.count("[IRQ09] break scan=1E ascii=00")
            result.need(txt.count("[IRQ09] make scan=1E ascii=61") == 2,
                        "expected 2 remapped Z makes (tap + held), got "
                        f"{txt.count('[IRQ09] make scan=1E ascii=61')}")
            result.need(breaks == 2,
                        f"expected 2 remapped Z breaks (tap + focus loss), got {breaks}")
            result.need("[ENH]" not in txt,
                        "keymap/default run emitted [ENH] output")
            x.send_wm_delete(win.win)
            rc = sess.wait_exit(timeout=8.0)
            result.need(rc == 0, f"qol_keymap WM_DELETE_WINDOW exit rc={rc}")
            text = sess.log_text()
            common_log_checks(result, sess, text, expect_clean_exit=True)
    finally:
        if x is not None:
            x.close()
        if sess is not None:
            sess.terminate()

    # --- mute-focus enhancement (unmuted and prior --mute) ----------------
    for name, extra_args, saved in [
        ("qol_mute_unmuted", ["--enhance", "mute-focus"], "0"),
        ("qol_mute_prior", ["--enhance", "mute-focus", "--mute"], "1"),
    ]:
        sess = x = win = None
        try:
            sess, x, win = launch(name, extra_args,
                                  {"SIMEARTH_ENHANCE_TRACE": "1"})
            if sess:
                ok = sess.wait_for_log("[VIDEO] mode 10", timeout=8.0)
                result.need(ok, f"{name} did not reach mode 10")
                wait_until(lambda: "[ENH] enabled features=mute-focus" in
                           sess.log_text(), timeout=2.0)
                result.need("[ENH] enabled features=mute-focus" in
                            sess.log_text(),
                            f"{name} missing mute-focus enabled line")
                x.send_focus(win.win, True)
                time.sleep(0.25)
                base_lost = sess.log_text().count("[ENH] mute-focus focus=lost")
                base_gained = sess.log_text().count("[ENH] mute-focus focus=gained")
                x.send_focus(win.win, False)
                lost = f"[ENH] mute-focus focus=lost muted=1 saved={saved}"
                got_lost = wait_until(lambda: lost in sess.log_text(),
                                      timeout=2.0)
                result.need(got_lost, f"{name} missing focus-lost trace {lost!r}")
                x.send_focus(win.win, True)
                gained = f"[ENH] mute-focus focus=gained muted={saved}"
                got_gained = wait_until(lambda: gained in sess.log_text(),
                                        timeout=2.0)
                result.need(got_gained, f"{name} missing focus-gain trace {gained!r}")
                txt = sess.log_text()
                result.need(txt.count("[ENH] mute-focus focus=lost") ==
                            base_lost + 1,
                            f"{name} focus-loss trace not exactly once")
                result.need(txt.count("[ENH] mute-focus focus=gained") ==
                            base_gained + 1,
                            f"{name} focus-gain trace not exactly once")
                if saved == "1":
                    result.need("[ENH] mute-focus focus=gained muted=0"
                                not in txt,
                                f"{name} prior --mute state not preserved")
                x.send_wm_delete(win.win)
                rc = sess.wait_exit(timeout=8.0)
                result.need(rc == 0, f"{name} WM_DELETE_WINDOW exit rc={rc}")
                text = sess.log_text()
                common_log_checks(result, sess, text,
                                  expect_clean_exit=True, min_enters=0)
                result.need("[ENH] summary features=mute-focus" in text,
                            f"{name} missing mute-focus summary")
                result.need("[ENH] guest" not in text,
                            f"{name} enabled unrelated guest hooks")
        finally:
            if x is not None:
                x.close()
            if sess is not None:
                sess.terminate()

    # --- guest-trace enhancement in a real X11 window ---------------------
    sess = x = win = None
    try:
        sess, x, win = launch(
            "qol_guest_trace", ["--enhance", "guest-trace"],
            {"SIMEARTH_ENHANCE_TRACE": "1"})
        if sess:
            caps = boot_to_main(win, result, sess)
            txt = sess.log_text()
            for needle in (
                "[ENH] enabled features=guest-trace",
                "[ENH] guest id=mz_entry",
                "[ENH] guest id=overlay_manager_init",
                "[ENH] fire hook=guest-trace:mz_entry event=guest.function",
            ):
                result.need(needle in txt,
                            f"missing {needle!r} in guest-trace window log")
            result.need("make scan=1C ascii=0D" in txt,
                        "guest-trace run missing real X11 Enter IRQ09")
            x.send_wm_delete(win.win)
            rc = sess.wait_exit(timeout=8.0)
            result.need(rc == 0, f"qol_guest_trace WM_DELETE_WINDOW exit rc={rc}")
            text = sess.log_text()
            common_log_checks(result, sess, text, expect_clean_exit=True)
            result.need("[ENH] summary features=guest-trace" in text,
                        "missing guest-trace summary on close")
            result.need("[ENH] events " in text,
                        "missing guest-trace event counters on close")
    finally:
        if x is not None:
            x.close()
        if sess is not None:
            sess.terminate()

    result.note(f"qol checks: {result.checks} checks")
    return result


SCENARIOS = {
    "flow": scenario_flow,
    "modal_close": scenario_modal_close,
    "audio": scenario_audio,
    "host": scenario_host,
    "save": scenario_save,
    "load": scenario_load,
    "resize": scenario_resize,
    "qol": scenario_qol,
}
SCENARIO_ORDER = ["flow", "modal_close", "audio", "host", "save", "load",
                  "resize", "qol"]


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
                                         "Lovelock"))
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
        elif name == "audio":
            res = SCENARIOS[name](args, verbose=args.verbose, want_audio=True)
        else:
            res = SCENARIOS[name](args, verbose=args.verbose)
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
