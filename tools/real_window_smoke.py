#!/usr/bin/env python3
"""Real interactive-window QA for Lovelock (Win32 GDI and SDL2 builds).

Unlike tools/playtest.py, which feeds synthetic keys/mouse into the headless
process via SIMEARTH_*_SCRIPT, this script drives a real visible window with OS
input:

  * focus via tools/conformance.py:focus_window,
  * real OS keyboard events (keybd_event / SendInput) to dismiss the splash and
    Help, and to type a filename into File -> Save Planet,
  * real OS mouse clicks and press-drag-release menu gestures,
  * real screen captures of the window client area (GDI BitBlt) to verify the
    presented frame changes and survives window resizing,
  * window resizing with coordinate-mapped clicks at each new client size,
  * clean window close via both PostMessage(WM_CLOSE) and the OS close button,
  * per-state responsiveness probes (SendMessageTimeout WM_NULL) so a wedged
    modal/menu loop is detected immediately.

Scenarios:
  save      New Planet (real keyboard/mouse) -> setup -> running simulation ->
            File -> Save Planet typing "test" with real keys -> File -> Quit
  load      Load the saved test.pla through File -> Load Planet -> advance ->
            close with WM_CLOSE
  resize    Resize client through several sizes, map real clicks at each size,
            use a zero-delay click edge regression, run the setup, close with
            the real OS close button
  modal_close  Open the copy-protection modal loop and close via WM_CLOSE
  globe     Windows -> Globe with real mouse opens the animated Globe window
            (stays responsive), closes via its title-bar close gadget back to
            the main map, and posts WM_CLOSE for a clean exit 0

By default the guest BIOS/game timer runs at 4x wall speed
(SIMEARTH_TIME_SCALE=4) and fixed settle sleeps are shortened; use
--time-scale 1 for normal real-time pacing.

Windows interactive desktop only.  Run:
    py -3.14 tools/real_window_smoke.py [--exe PATH] [--only save,load,...]
    py -3.14 tools/real_window_smoke.py --exe build\\sdl\\Lovelock.exe
"""
from __future__ import annotations

import argparse
import ctypes
import ctypes.wintypes as wt
import hashlib
import math
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path
import test_settings  # noqa: F401  (keeps the player's settings out)

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_GAME_DIR = os.environ.get(
    "SIMEARTH_DIR",
    r"C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth")

# After a successful File -> Save Planet the game shows a "Saved correctly"
# modal with a Continue button; clicking Continue returns to the simulation.
SAVED_OK_CONTINUE = (313, 188)
# File -> Quit during a running simulation opens a "Save Changes to <planet>"
# dialog; its Discard button (guest 640x350 coordinates, calibrated from the
# real window capture) exits without saving.
QUIT_DISCARD = (408, 226)

# Automated interactive tests may run the guest game clock faster than wall
# time (SIMEARTH_TIME_SCALE) and proportionally shorten fixed settle sleeps.
# --time-scale 1 restores real-time behavior.
TIME_SCALE = 4.0
SLEEP_SCALE = 2.0


def wait(seconds: float) -> None:
    # Keep UI settle/focus margins generous enough for SDL/Win32 presentation
    # and modal transitions; the guest timer itself runs at TIME_SCALE.
    time.sleep(max(0.01, seconds / SLEEP_SCALE))


user32 = None
gdi32 = None
cf = None
pt = None

EnumWindowsProc = ctypes.WINFUNCTYPE(ctypes.c_bool, wt.HWND, wt.LPARAM)


class USEROBJECTFLAGS(ctypes.Structure):
    _fields_ = [("fInherit", wt.BOOL), ("fReserved", wt.BOOL),
                ("dwFlags", wt.DWORD)]


class BITMAPINFOHEADER(ctypes.Structure):
    _fields_ = [("biSize", wt.DWORD), ("biWidth", wt.LONG),
                ("biHeight", wt.LONG), ("biPlanes", wt.WORD),
                ("biBitCount", wt.WORD), ("biCompression", wt.DWORD),
                ("biSizeImage", wt.DWORD), ("biXPelsPerMeter", wt.LONG),
                ("biYPelsPerMeter", wt.LONG), ("biClrUsed", wt.DWORD),
                ("biClrImportant", wt.DWORD)]


class BITMAPINFO(ctypes.Structure):
    _fields_ = [("bmiHeader", BITMAPINFOHEADER), ("bmiColors", wt.DWORD * 3)]


def init_win32() -> None:
    """Load Win32/helper modules and declare prototypes used by the script."""
    global user32, gdi32, cf, pt
    # Match physical screen pixels (BitBlt from the desktop DC) with the
    # window/client/cursor coordinates used everywhere else.  Without this a
    # DPI-unaware process on a scaled display (e.g. 150%) gets virtualized
    # coordinates for user32 calls while screen BitBlt still uses physical
    # pixels, cropping the captured frame.
    try:
        ctypes.windll.shcore.SetProcessDpiAwareness(2)
    except Exception:
        try:
            ctypes.windll.user32.SetProcessDPIAware()
        except Exception:
            pass
    user32 = ctypes.windll.user32
    gdi32 = ctypes.windll.gdi32
    sys.path.insert(0, str(ROOT / "tools"))
    import conformance as cf_mod
    import playtest as pt_mod
    cf = cf_mod
    pt = pt_mod

    # conformance.py already prototypes most user32 entry points it uses.
    user32.EnumWindows.argtypes = [EnumWindowsProc, wt.LPARAM]
    user32.EnumWindows.restype = wt.BOOL
    user32.GetWindowThreadProcessId.argtypes = [wt.HWND, ctypes.POINTER(wt.DWORD)]
    user32.GetWindowThreadProcessId.restype = wt.DWORD
    user32.SendMessageTimeoutW.argtypes = [
        wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM, wt.UINT, wt.UINT,
        ctypes.POINTER(ctypes.c_size_t)]
    user32.SendMessageTimeoutW.restype = wt.LPARAM
    user32.PostMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
    user32.PostMessageW.restype = wt.BOOL
    user32.MapVirtualKeyW.argtypes = [wt.UINT, wt.UINT]
    user32.MapVirtualKeyW.restype = wt.UINT
    user32.GetProcessWindowStation.restype = wt.HWINSTA
    user32.GetUserObjectInformationW.argtypes = [
        wt.HANDLE, ctypes.c_int, ctypes.c_void_p, wt.DWORD,
        ctypes.POINTER(wt.DWORD)]
    user32.GetUserObjectInformationW.restype = wt.BOOL
    user32.GetDC.argtypes = [wt.HWND]
    user32.GetDC.restype = wt.HDC
    user32.ReleaseDC.argtypes = [wt.HWND, wt.HDC]
    user32.ReleaseDC.restype = ctypes.c_int
    user32.GetDpiForWindow.argtypes = [wt.HWND]
    user32.GetDpiForWindow.restype = wt.UINT

    gdi32.CreateCompatibleDC.argtypes = [wt.HDC]
    gdi32.CreateCompatibleDC.restype = wt.HDC
    gdi32.CreateCompatibleBitmap.argtypes = [wt.HDC, ctypes.c_int, ctypes.c_int]
    gdi32.CreateCompatibleBitmap.restype = wt.HBITMAP
    gdi32.SelectObject.argtypes = [wt.HDC, wt.HGDIOBJ]
    gdi32.SelectObject.restype = wt.HGDIOBJ
    gdi32.BitBlt.argtypes = [
        wt.HDC, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int,
        wt.HDC, ctypes.c_int, ctypes.c_int, wt.DWORD]
    gdi32.BitBlt.restype = wt.BOOL
    gdi32.GetDIBits.argtypes = [
        wt.HDC, wt.HBITMAP, wt.UINT, wt.UINT, ctypes.c_void_p,
        ctypes.c_void_p, wt.UINT]
    gdi32.GetDIBits.restype = ctypes.c_int
    gdi32.DeleteObject.argtypes = [wt.HGDIOBJ]
    gdi32.DeleteObject.restype = wt.BOOL
    gdi32.DeleteDC.argtypes = [wt.HDC]
    gdi32.DeleteDC.restype = wt.BOOL


def desktop_available() -> tuple[bool, str]:
    """Return False when running without an interactive window station/desktop."""
    try:
        hwinsta = user32.GetProcessWindowStation()
        if hwinsta:
            flags = USEROBJECTFLAGS()
            needed = wt.DWORD(0)
            if user32.GetUserObjectInformationW(
                    hwinsta, 1, ctypes.byref(flags), ctypes.sizeof(flags),
                    ctypes.byref(needed)):
                if not (flags.dwFlags & 0x0001):  # WSF_VISIBLE
                    return False, "window station is not visible/interactive"
        if user32.GetSystemMetrics(0) <= 0 or user32.GetSystemMetrics(1) <= 0:
            return False, "no screen dimensions"
        if not user32.GetDesktopWindow():
            return False, "no desktop window"
    except Exception as exc:  # pragma: no cover - defensive
        return False, f"desktop probe failed: {exc}"
    return True, ""


def find_window(pid: int) -> int | None:
    found: list[int] = []

    def cb(hwnd, _lparam):
        p = wt.DWORD(0)
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(p))
        if p.value != pid or not user32.IsWindowVisible(hwnd):
            return True
        rc = wt.RECT()
        if (user32.GetClientRect(hwnd, ctypes.byref(rc)) and
                rc.right > 100 and rc.bottom > 100):
            found.append(hwnd)
            return False
        return True

    user32.EnumWindows(EnumWindowsProc(cb), 0)
    return found[0] if found else None


class Result:
    def __init__(self, name: str, verbose: bool = False):
        self.name = name
        self.verbose = verbose
        self.failures: list[str] = []
        self.notes: list[str] = []
        self.checks = 0

    def need(self, cond: bool, msg: str) -> None:
        if not cond:
            self.failures.append(msg)

    def note(self, msg: str) -> None:
        self.notes.append(msg)


class Capture:
    """Sampled screen capture of the window client area (RGB triples)."""

    def __init__(self, w: int, h: int, raw: bytes, step: int = 4):
        self.w = w
        self.h = h
        self.step = step
        colors = set()
        nonblack = 0
        samples = bytearray()
        for y in range(0, h, step):
            base = y * w * 4
            for x in range(0, w, step):
                i = base + x * 4
                b, g, r = raw[i], raw[i + 1], raw[i + 2]
                colors.add((r, g, b))
                if r or g or b:
                    nonblack += 1
                samples += bytes((r, g, b))
        self.colors = len(colors)
        self.nonblack = nonblack
        self.total = (w // step + (1 if w % step else 0)) * (
            h // step + (1 if h % step else 0))
        self.samples = bytes(samples)
        self.hash = hashlib.sha256(self.samples).hexdigest()[:12]

    def stats(self) -> str:
        return (f"{self.w}x{self.h} colours={self.colors} "
                f"nonblack={self.nonblack}/{self.total} hash={self.hash}")


def capture_diff(a: Capture | None, b: Capture | None) -> int:
    if a is None or b is None or a.w != b.w or a.h != b.h:
        return 10 ** 9
    sa, sb = a.samples, b.samples
    n = 0
    for i in range(0, len(sa), 3):
        if sa[i] != sb[i] or sa[i + 1] != sb[i + 1] or sa[i + 2] != sb[i + 2]:
            n += 1
    return n


def capture_client(hwnd: int) -> Capture | None:
    rc = wt.RECT()
    user32.GetClientRect(hwnd, ctypes.byref(rc))
    w, h = rc.right - rc.left, rc.bottom - rc.top
    if w <= 0 or h <= 0 or w > 4096 or h > 4096:
        return None
    pt0 = wt.POINT(0, 0)
    user32.ClientToScreen(hwnd, ctypes.byref(pt0))
    sdc = user32.GetDC(None)
    if not sdc:
        return None
    mdc = gdi32.CreateCompatibleDC(sdc)
    bmp = gdi32.CreateCompatibleBitmap(sdc, w, h)
    old = gdi32.SelectObject(mdc, bmp)
    try:
        if not gdi32.BitBlt(mdc, 0, 0, w, h, sdc, pt0.x, pt0.y, 0x00CC0020):
            return None
        bmi = BITMAPINFO()
        bmi.bmiHeader.biSize = ctypes.sizeof(BITMAPINFOHEADER)
        bmi.bmiHeader.biWidth = w
        bmi.bmiHeader.biHeight = -h
        bmi.bmiHeader.biPlanes = 1
        bmi.bmiHeader.biBitCount = 32
        bmi.bmiHeader.biCompression = 0  # BI_RGB
        buf = ctypes.create_string_buffer(w * h * 4)
        if gdi32.GetDIBits(mdc, bmp, 0, h, buf, ctypes.byref(bmi), 0) == 0:
            return None
        return Capture(w, h, buf.raw)
    finally:
        gdi32.SelectObject(mdc, old)
        gdi32.DeleteObject(bmp)
        gdi32.DeleteDC(mdc)
        user32.ReleaseDC(None, sdc)


class RealWindow:
    def __init__(self, hwnd: int, result: Result):
        self.hwnd = hwnd
        self.result = result
        self.caps: dict[str, Capture] = {}

    def responsive(self) -> bool:
        if not self.hwnd or not user32.IsWindow(self.hwnd):
            return False
        res = ctypes.c_size_t(0)
        return bool(user32.SendMessageTimeoutW(
            self.hwnd, 0, 0, 0, 2, 1000, ctypes.byref(res)))

    def check(self, label: str) -> bool:
        ok = self.responsive()
        self.result.checks += 1
        self.result.need(ok, f"window unresponsive: {label}")
        return ok

    def client_size(self) -> tuple[int, int]:
        rc = wt.RECT()
        user32.GetClientRect(self.hwnd, ctypes.byref(rc))
        return rc.right - rc.left, rc.bottom - rc.top

    def screen_xy(self, gx: float, gy: float) -> tuple[int, int]:
        rc = wt.RECT()
        user32.GetClientRect(self.hwnd, ctypes.byref(rc))
        origin = wt.POINT(0, 0)
        user32.ClientToScreen(self.hwnd, ctypes.byref(origin))
        cw, ch = max(1, rc.right - rc.left), max(1, rc.bottom - rc.top)
        # ceil lands inside the guest pixel whose inverse mapping is gx.
        lx = min(cw - 1, max(0, math.ceil(gx * cw / 640.0)))
        ly = min(ch - 1, max(0, math.ceil(gy * ch / 350.0)))
        return origin.x + lx, origin.y + ly

    def move(self, gx: float, gy: float) -> None:
        sx, sy = self.screen_xy(gx, gy)
        user32.SetCursorPos(sx, sy)

    def click(self, gx: float, gy: float, hold: float = 0.07,
              label: str | None = None) -> None:
        self.move(gx, gy)
        wait(0.06)
        user32.mouse_event(2, 0, 0, 0, 0)  # left down
        if hold > 0:
            wait(hold)
        user32.mouse_event(4, 0, 0, 0, 0)  # left up
        wait(0.08)
        if label:
            self.check(label)

    def drag(self, x0: float, y0: float, x1: float, y1: float,
             probe_label: str = "header/menu drag", post_check: bool = True,
             post_label: str | None = None, steps: int = 14) -> None:
        self.move(x0, y0)
        wait(0.10)
        user32.mouse_event(2, 0, 0, 0, 0)
        wait(0.12)
        for i in range(1, steps + 1):
            self.move(x0 + (x1 - x0) * i / steps,
                      y0 + (y1 - y0) * i / steps)
            wait(0.025)
            if i == steps // 2:
                self.result.checks += 1
                if not self.responsive():
                    self.result.failures.append(
                        f"window froze while dragging ({probe_label})")
        wait(0.08)
        user32.mouse_event(4, 0, 0, 0, 0)
        wait(0.08)
        if post_check:
            self.check(post_label or f"after {probe_label}")

    def key_tap(self, vk: int, hold: float = 0.06) -> None:
        scan = user32.MapVirtualKeyW(vk, 0) & 0xFF
        user32.keybd_event(vk, scan, 0, 0)
        wait(hold)
        user32.keybd_event(vk, scan, 2, 0)

    def type_text(self, text: str) -> None:
        for ch in text:
            vk = ord(ch.upper())
            self.key_tap(vk, hold=0.05)
            wait(0.12)

    def capture(self, name: str) -> Capture | None:
        cap = capture_client(self.hwnd)
        if cap is None:
            self.result.need(False, f"failed to capture window client for {name}")
            return None
        self.caps[name] = cap
        if self.result.verbose:
            self.result.note(f"cap[{name}] {cap.stats()}")
        return cap

    def resize_client(self, cw: int, ch: int) -> tuple[int, int]:
        # Adjust the outer window size by the measured client delta (frame
        # metrics can round by a pixel after DPI scaling), then re-check once.
        for _ in range(3):
            wrc = wt.RECT()
            user32.GetWindowRect(self.hwnd, ctypes.byref(wrc))
            cur_w, cur_h = self.client_size()
            if (cur_w, cur_h) == (cw, ch):
                break
            new_w = (wrc.right - wrc.left) + (cw - cur_w)
            new_h = (wrc.bottom - wrc.top) + (ch - cur_h)
            user32.SetWindowPos(self.hwnd, None, 0, 0, new_w, new_h,
                                0x0002 | 0x0004 | 0x0010)  # NOMOVE|NOZORDER|NOACTIVATE
            wait(0.25)
        wait(0.15)
        return self.client_size()

    def click_close_button(self) -> None:
        wrc = wt.RECT()
        user32.GetWindowRect(self.hwnd, ctypes.byref(wrc))
        try:
            scale = user32.GetDpiForWindow(self.hwnd) / 96.0
        except Exception:
            scale = 1.0
        cx = wrc.right - int(20 * scale)
        cy = wrc.top + int(13 * scale)
        user32.SetCursorPos(cx, cy)
        wait(0.12)
        user32.mouse_event(2, 0, 0, 0, 0)
        wait(0.06)
        user32.mouse_event(4, 0, 0, 0, 0)

    def post_wm_close(self) -> None:
        user32.PostMessageW(self.hwnd, 0x0010, 0, 0)


class Session:
    def __init__(self, exe: Path, game_dir: str, name: str,
                 prepare=None, watchdog: int = 60, extra_args=None):
        self.exe = exe
        self.game_dir = game_dir
        self.run_dir = ROOT / "work" / "realwindow" / name
        self.prepare = prepare
        self.watchdog = watchdog
        self.extra_args = tuple(extra_args or ())
        self.proc: subprocess.Popen | None = None
        self.log = None

    def launch(self) -> int | None:
        shutil.rmtree(self.run_dir, ignore_errors=True)
        (self.run_dir / "work").mkdir(parents=True)
        if self.prepare:
            self.prepare(self.run_dir)
        env = os.environ.copy()
        for key in list(env):
            if key.upper().startswith("SIMEARTH_"):
                env.pop(key, None)
        env.update({
            "SIMEARTH_ASK_BEFORE_CLOSE": "0",   # nobody is there to answer
            "SIMEARTH_DIR": self.game_dir,
            "SIMEARTH_WATCHDOG": str(self.watchdog),
            "SIMEARTH_UI_DPI": "96",    # sizes as at 100% scaling
            "SIMEARTH_TRACE": "1",
            "SIMEARTH_PREFS": str(self.run_dir / "host.ini"),
            "SIMEARTH_TIME_SCALE": str(max(1, int(round(TIME_SCALE)))),
        })
        ucrt = Path(r"C:\msys64\ucrt64\bin")
        if ucrt.is_dir():
            env["PATH"] = str(ucrt) + os.pathsep + env.get("PATH", "")
        self.log = open(self.run_dir / "run.log", "wb")
        self.proc = subprocess.Popen(
            [str(self.exe), "--game-dir", self.game_dir, *self.extra_args],
            cwd=str(self.run_dir), stdout=self.log,
            stderr=subprocess.STDOUT, env=env)
        deadline = time.monotonic() + 10.0
        while time.monotonic() < deadline:
            if self.proc.poll() is not None:
                return None
            hwnd = find_window(self.proc.pid)
            if hwnd:
                return hwnd
            wait(0.1)
        return None

    def focus(self, win: RealWindow, result: Result) -> bool:
        logger = (lambda s: result.note(s)) if result.verbose else None
        ok = False
        for _ in range(3):
            try:
                ok = bool(cf.focus_window(win.hwnd, log=logger))
            except Exception as exc:
                result.note(f"focus helper exception: {exc}")
            if ok:
                break
            wait(0.25)
        if not ok:
            try:
                user32.ShowWindow(win.hwnd, 5)
                user32.SetForegroundWindow(win.hwnd)
                wait(0.25)
            except Exception:
                pass
            ok = user32.GetForegroundWindow() == win.hwnd
        result.need(ok, "could not focus the interactive window with OS focus")
        return ok

    def wait_exit(self, timeout: float = 10.0) -> int | None:
        if not self.proc:
            return None
        try:
            return self.proc.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            return None

    def terminate(self) -> None:
        if self.proc and self.proc.poll() is None:
            self.proc.kill()
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                pass
        if self.log and not self.log.closed:
            self.log.close()

    def log_text(self) -> str:
        path = self.run_dir / "run.log"
        if not path.is_file():
            return ""
        raw = path.read_bytes()
        if raw[:2] == b"\xff\xfe":
            return raw.decode("utf-16", errors="ignore")
        try:
            return raw.decode("utf-8")
        except UnicodeDecodeError:
            return raw.decode("latin1", errors="ignore")

    def wait_for_log(self, needle: str, timeout: float = 3.0) -> bool:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if needle in self.log_text():
                return True
            wait(0.1)
        return needle in self.log_text()


def boot_to_main(win: RealWindow, result: Result,
                 settle: float = 2.2) -> dict[str, Capture | None]:
    """Wait for boot, then dismiss splash and Help with real OS Enter keys."""
    wait(settle)
    result.need(win.responsive(), "window unresponsive during boot/splash")
    caps = {"splash": win.capture("splash")}
    win.key_tap(0x0D)  # Enter: dismiss splash
    wait(0.5)
    result.need(win.responsive(), "window unresponsive after splash Enter")
    caps["help"] = win.capture("help")
    d_splash = capture_diff(caps["splash"], caps["help"])
    result.note(f"splash -> Help capture diff {d_splash}")
    result.need(d_splash > 200,
                f"real keyboard Enter did not dismiss splash (diff {d_splash})")
    win.key_tap(0x0D)  # Enter: dismiss Help
    wait(0.5)
    result.need(win.responsive(), "window unresponsive after Help Enter")
    caps["main"] = win.capture("main")
    d_help = capture_diff(caps["help"], caps["main"])
    result.note(f"Help -> main capture diff {d_help}")
    result.need(d_help > 500,
                f"real keyboard Enter did not close Help (diff {d_help})")
    main = caps["main"]
    if main:
        result.need(main.colors >= 8,
                    f"suspiciously few colours in main window capture ({main.colors})")
        result.need(main.nonblack > 500,
                    f"main window client looks blank ({main.nonblack} samples)")
    return caps


def new_planet_to_sim(win: RealWindow, result: Result, sess: Session,
                      captures: dict[str, Capture | None] | None = None,
                      click_hold: float = 0.07) -> Capture | None:
    """Real-mouse File -> New Planet through setup into the simulation."""
    caps = captures if captures is not None else {}
    win.drag(10, 8, *pt.FILE_NEW_PLANET,
             probe_label="File header -> New Planet",
             post_label="after File->New Planet drag")
    wait(0.55)
    win.check("copy-protection dialog")
    caps["dialog"] = win.capture("dialog")
    dq = capture_diff(caps.get("main"), caps["dialog"])
    result.note(f"main -> copy-protection dialog capture diff {dq}")
    result.need(dq > 200, f"copy-protection dialog did not appear (diff {dq})")
    win.click(*pt.DLG_CONTINUE, hold=click_hold, label="Continue click")
    wait(0.45)
    sess.wait_for_log("[COPYPROT]", timeout=2.0)
    win.check("after copy-protection Continue")
    caps["setup"] = win.capture("setup")
    d_setup = capture_diff(caps.get("dialog"), caps["setup"])
    result.note(f"copy-protection -> setup capture diff {d_setup}")
    result.need(d_setup > 500,
                f"New Planet setup did not replace dialog (diff {d_setup})")

    previous = caps["setup"]
    for label, point, delay in [
        ("Easy", pt.NEW_PLANET_EASY, 0.30),
        ("Random", pt.NEW_PLANET_RANDOM, 0.35),
        ("Geologic", pt.NEW_PLANET_GEOLOGIC, 0.30),
    ]:
        win.click(*point, label=f"{label} click")
        wait(delay)
        win.check(f"after {label} selection")
        cap = win.capture(f"choice_{label.lower()}")
        d = capture_diff(previous, cap)
        result.note(f"{label} capture diff {d}")
        result.need(d > 0, f"{label} click had no visible effect (diff {d})")
        previous = cap
    caps["choices"] = previous

    win.click(*pt.NEW_PLANET_BEGIN, label="Begin click")
    wait(0.55)
    win.check("name/time dialog")
    caps["name_dialog"] = win.capture("name_dialog")
    d_begin = capture_diff(previous, caps["name_dialog"])
    result.note(f"Begin -> name/time dialog capture diff {d_begin}")
    result.need(d_begin > 500,
                f"name/time dialog did not appear (diff {d_begin})")

    win.click(*pt.NEW_PLANET_INTRO_DISMISS, label="intro dismiss click")
    wait(0.85)
    win.check("running simulation")
    caps["sim1"] = win.capture("sim1")
    d_intro = capture_diff(caps["name_dialog"], caps["sim1"])
    result.note(f"name/time dialog -> simulation capture diff {d_intro}")
    result.need(d_intro > 500,
                f"simulation did not start after intro (diff {d_intro})")
    wait(1.0)
    win.check("simulation advancing")
    caps["sim2"] = win.capture("sim2")
    d_adv = capture_diff(caps["sim1"], caps["sim2"])
    result.note(f"simulation advance capture diff {d_adv}")
    result.need(d_adv > 0,
                f"simulation did not visibly advance (diff {d_adv})")
    sim = caps["sim2"]
    if sim:
        result.need(sim.colors >= 8,
                    f"simulation frame has too few colours ({sim.colors})")
    return sim


def common_log_checks(result: Result, sess: Session, text: str,
                      expect_clean_exit: bool = True) -> None:
    result.need("booting recompiled SimEarth" in text, "missing boot banner")
    result.need("[VIDEO] mode 10" in text, "did not set EGA mode 10h")
    result.need("[OVL] load 0" in text, "overlay 0 was never loaded")
    result.need("[INPUT]" not in text,
                "scripted [INPUT] timeline present during real-window test")
    enters = text.count("[IRQ09] make scan=1C ascii=0D")
    result.need(enters >= 2,
                f"real keyboard Enter events not delivered (saw {enters})")
    result.need("run-time error" not in text and "stack overflow" not in text,
                "guest CRT reported an error/stack overflow")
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
        result.need("terminated via DOS exit code 0" in text,
                    "clean DOS exit 0 message missing")
        result.need("[DOS] terminate (4C) code=0" in text or
                    "lifted program terminated via DOS exit code 0" in text,
                    "guest did not take the clean exit path")
    result.note(f"run dir: {sess.run_dir}")


def scenario_save(args, verbose: bool = False) -> Result:
    result = Result("save", verbose)
    sess = Session(args.exe, args.game_dir, "save")
    hwnd = sess.launch()
    result.need(bool(hwnd), "interactive window did not appear")
    exit_rc = None
    save_path = sess.run_dir / "test.pla"
    size = -1
    save_waited = False
    try:
        if hwnd:
            win = RealWindow(hwnd, result)
            if sess.focus(win, result):
                caps = boot_to_main(win, result)
                new_planet_to_sim(win, result, sess, caps)

                # File -> Save Planet, type "test" with real OS keys, Save.
                win.drag(10, 8, 50, 55, probe_label="File header -> Save Planet",
                         post_label="after File->Save Planet drag")
                wait(0.65)
                win.check("Save Planet dialog")
                caps["save_dialog"] = win.capture("save_dialog")
                d_save = capture_diff(caps.get("sim2"), caps["save_dialog"])
                result.note(f"simulation -> Save dialog capture diff {d_save}")
                result.need(d_save > 200,
                            f"Save Planet dialog did not appear (diff {d_save})")
                win.click(*pt.SAVE_DIALOG_NAME, label="Save name field click")
                wait(0.3)
                win.check("Save name field focused")
                win.type_text("test")
                wait(0.4)
                win.check("after typing save filename")
                caps["typed"] = win.capture("typed")
                d_type = capture_diff(caps["save_dialog"], caps["typed"])
                result.note(f"save filename typing capture diff {d_type}")
                result.need(d_type > 0,
                            f"real typing had no visible effect (diff {d_type})")
                win.click(*pt.SAVE_DIALOG_SAVE, label="Save button click")
                deadline = time.monotonic() + 5.0
                while time.monotonic() < deadline:
                    if save_path.is_file() and save_path.stat().st_size > 40960:
                        save_waited = True
                        break
                    wait(0.1)
                win.check("after Save button")
                if save_path.is_file():
                    size = save_path.stat().st_size
                result.note(f"saved file {save_path.name}: {size} bytes")
                result.need(save_waited and size > 40960,
                            f"Save Planet did not create complete test.pla (size {size})")
                # The game confirms with a "Saved correctly" modal containing a
                # Continue button; wait for it, capture it, then dismiss it.
                wait(0.7)
                win.check("Saved correctly confirmation dialog")
                caps["saved_confirm"] = win.capture("saved_confirm")
                d_closed = capture_diff(caps["save_dialog"], caps["saved_confirm"])
                result.note(f"Save dialog -> Saved correctly capture diff {d_closed}")
                result.need(d_closed > 500,
                            f"Save confirmation did not replace dialog (diff {d_closed})")
                win.click(*SAVED_OK_CONTINUE, label="Saved correctly Continue click")
                wait(0.45)
                win.check("after dismissing Saved correctly")
                caps["after_save"] = win.capture("after_save")
                d_saved = capture_diff(caps["saved_confirm"], caps["after_save"])
                result.note(f"Saved correctly -> simulation capture diff {d_saved}")
                result.need(d_saved > 500,
                            f"Saved correctly dialog did not close (diff {d_saved})")

                # File -> Quit: the simulation has unsaved changes, so the game
                # shows a Save Changes dialog; click Discard for a clean exit.
                win.drag(10, 8, *pt.FILE_QUIT,
                         probe_label="File header -> Quit", post_check=True,
                         post_label="unsaved-changes quit dialog")
                wait(0.6)
                win.check("quit confirmation dialog")
                caps["quit_confirm"] = win.capture("quit_confirm")
                d_confirm = capture_diff(caps["after_save"], caps["quit_confirm"])
                result.note(f"quit confirmation capture diff {d_confirm}")
                result.need(d_confirm > 200,
                            f"unsaved-changes quit dialog did not appear (diff {d_confirm})")
                win.click(*QUIT_DISCARD)  # Discard: exits immediately
                exit_rc = sess.wait_exit(timeout=10.0)
                result.need(exit_rc == 0,
                            f"File -> Quit/Discard did not exit cleanly (rc {exit_rc})")
    finally:
        sess.terminate()
    text = sess.log_text()
    common_log_checks(result, sess, text)
    result.need(text.count("[COPYPROT]") >= 1 and "auto-answer" in text,
                "copy-protection auto-answer was not reached")
    result.need(text.count("[IRQ09] make scan=14 ascii=74") >= 2,
                "real typed 't' key events were not delivered")
    result.need(text.count("[IRQ09] make scan=12 ascii=65") >= 1 and
                text.count("[IRQ09] make scan=1F ascii=73") >= 1,
                "real typed 'e'/'s' key events were not delivered")
    result.need("create 'C:\\\\test.pla' -> ok" in text or
                "create 'C:\\test.pla' -> ok" in text,
                "guest did not create test.pla")
    return result


def scenario_load(args, verbose: bool = False) -> Result:
    result = Result("load", verbose)
    save_file = ROOT / "work" / "realwindow" / "save" / "test.pla"
    if not save_file.is_file():
        result.need(False, f"saved test.pla missing ({save_file}); run 'save' first")
        return result
    sess = Session(args.exe, args.game_dir, "load",
                   prepare=lambda d: shutil.copy2(save_file, d / "test.pla"))
    hwnd = sess.launch()
    result.need(bool(hwnd), "interactive window did not appear")
    exit_rc = None
    try:
        if hwnd:
            win = RealWindow(hwnd, result)
            if sess.focus(win, result):
                caps = boot_to_main(win, result)
                win.drag(10, 8, *pt.FILE_LOAD, probe_label="File header -> Load Planet",
                         post_label="after File->Load Planet drag")
                wait(0.55)
                win.check("Load Planet copy-protection dialog")
                caps["dialog"] = win.capture("load_dialog0")
                d_dlg = capture_diff(caps.get("main"), caps["dialog"])
                result.note(f"main -> Load copy-protection dialog capture diff {d_dlg}")
                result.need(d_dlg > 200,
                            f"Load Planet dialog did not appear (diff {d_dlg})")
                win.click(*pt.DLG_CONTINUE, label="Load Continue click")
                wait(0.4)
                sess.wait_for_log("[COPYPROT]", timeout=2.0)
                win.check("Load file list dialog")
                caps["list"] = win.capture("load_list")
                d_list = capture_diff(caps["dialog"], caps["list"])
                result.note(f"Load Continue -> file list capture diff {d_list}")
                result.need(d_list > 200,
                            f"Load file list did not appear (diff {d_list})")
                win.click(*pt.LOAD_DIALOG_ROW, label="Load file row click")
                wait(0.35)
                win.check("after selecting saved file row")
                win.click(*pt.LOAD_DIALOG_LOAD, label="Load button click")
                opened = sess.wait_for_log("TEST.pla' mode=0 -> ok", timeout=4.0)
                result.need(opened, "Load Planet did not open TEST.pla (timeout)")
                wait(0.8)
                win.check("loaded planet")
                caps["loaded"] = win.capture("loaded")
                d_load = capture_diff(caps["list"], caps["loaded"])
                result.note(f"Load dialog -> loaded planet capture diff {d_load}")
                result.need(d_load > 500,
                            f"loaded planet screen did not replace dialog (diff {d_load})")
                wait(1.0)
                win.check("loaded simulation advancing")
                caps["advanced"] = win.capture("advanced")
                d_adv = capture_diff(caps["loaded"], caps["advanced"])
                result.note(f"loaded simulation advance capture diff {d_adv}")
                result.need(d_adv > 0,
                            f"loaded simulation did not visibly advance (diff {d_adv})")
                # Close via WM_CLOSE (posted directly to the top-level window).
                win.check("before WM_CLOSE")
                win.post_wm_close()
                exit_rc = sess.wait_exit(timeout=10.0)
                result.need(exit_rc == 0,
                            f"WM_CLOSE did not exit cleanly (rc {exit_rc})")
    finally:
        sess.terminate()
    text = sess.log_text()
    common_log_checks(result, sess, text)
    result.need("[COPYPROT]" in text and "auto-answer" in text,
                "Load Planet copy-protection prompt was not auto-answered")
    result.need(bool(re.search(r"\[DOS\] open '[^']*TEST\.pla' mode=0 -> ok",
                               text, re.I)),
                "Load Planet did not open TEST.pla")
    return result


def scenario_resize(args, verbose: bool = False) -> Result:
    result = Result("resize", verbose)
    sess = Session(args.exe, args.game_dir, "resize")
    hwnd = sess.launch()
    result.need(bool(hwnd), "interactive window did not appear")
    exit_rc = None
    try:
        if hwnd:
            win = RealWindow(hwnd, result)
            if sess.focus(win, result):
                caps = boot_to_main(win, result)
                w0, h0 = win.client_size()
                result.note(f"initial client {w0}x{h0}")

                size = win.resize_client(480, 263)
                result.need(abs(size[0] - 480) <= 2 and abs(size[1] - 263) <= 2,
                            f"resize to 480x263 produced client {size}")
                win.check("after first resize")
                caps["small"] = win.capture("small")
                result.need(caps["small"] is not None and
                            (caps["small"].w, caps["small"].h) == size,
                            "window capture dimensions do not match resized client")
                if caps["small"]:
                    result.need(caps["small"].colors >= 8 and
                                caps["small"].nonblack > 1000,
                                "resized window client appears blank: " +
                                caps["small"].stats())
                win.drag(10, 8, *pt.FILE_NEW_PLANET,
                         probe_label="resized File header -> New Planet",
                         post_label="after resized File->New Planet drag")
                wait(0.55)
                win.check("resized copy-protection dialog")
                caps["dialog_small"] = win.capture("dialog_small")
                d_small = capture_diff(caps["small"], caps["dialog_small"])
                result.note(f"resized main -> dialog capture diff {d_small}")
                result.need(d_small > 200,
                            f"resized click mapping did not open dialog (diff {d_small})")

                size = win.resize_client(960, 525)
                result.need(abs(size[0] - 960) <= 2 and abs(size[1] - 525) <= 2,
                            f"resize to 960x525 produced client {size}")
                win.check("resize during copy-protection modal loop")
                caps["dialog_large"] = win.capture("dialog_large")
                if caps["dialog_large"]:
                    result.need(caps["dialog_large"].colors >= 8 and
                                caps["dialog_large"].nonblack > 1000,
                                "window blank after resizing modal dialog: " +
                                caps["dialog_large"].stats())
                # Zero-delay press+release (queued together between polls) must
                # still produce a click event; regression for the UI edge queue.
                win.click(*pt.DLG_CONTINUE, hold=0.0,
                          label="fast zero-delay Continue click")
                wait(0.5)
                sess.wait_for_log("[COPYPROT]", timeout=2.0)
                win.check("after fast Continue at resized coords")
                caps["setup_large"] = win.capture("setup_large")
                d_fast = capture_diff(caps["dialog_large"], caps["setup_large"])
                result.note(f"fast click at resized coords capture diff {d_fast}")
                result.need(d_fast > 300,
                            f"fast click/continue at resized coords failed (diff {d_fast})")

                size = win.resize_client(520, 285)
                result.need(abs(size[0] - 520) <= 2 and abs(size[1] - 285) <= 2,
                            f"resize to 520x285 produced client {size}")
                win.check("resize before setup clicks")
                caps["setup_small"] = win.capture("setup_small")
                if caps["setup_small"]:
                    result.need(caps["setup_small"].colors >= 8 and
                                caps["setup_small"].nonblack > 1000,
                                "window blank after third resize")
                previous = caps["setup_small"]
                for label, point in [
                    ("Easy", pt.NEW_PLANET_EASY),
                    ("Random", pt.NEW_PLANET_RANDOM),
                    ("Geologic", pt.NEW_PLANET_GEOLOGIC),
                ]:
                    win.click(*point, label=f"resized {label} click")
                    wait(0.30)
                    win.check(f"after resized {label}")
                    cap = win.capture(f"resized_{label.lower()}")
                    d = capture_diff(previous, cap)
                    result.note(f"resized {label} capture diff {d}")
                    result.need(d > 0,
                                f"resized {label} click had no visible effect (diff {d})")
                    previous = cap
                win.click(*pt.NEW_PLANET_BEGIN, label="resized Begin click")
                wait(0.5)
                win.check("resized name/time dialog")
                cap_begin = win.capture("resized_begin")
                d_begin = capture_diff(previous, cap_begin)
                result.note(f"resized Begin dialog capture diff {d_begin}")
                result.need(d_begin > 300,
                            f"resized Begin click did not open dialog (diff {d_begin})")
                win.click(*pt.NEW_PLANET_INTRO_DISMISS, label="resized intro dismiss click")
                wait(0.85)
                win.check("resized running simulation")
                caps["sim"] = win.capture("resized_sim")
                d_sim = capture_diff(cap_begin, caps["sim"])
                result.note(f"resized intro -> simulation capture diff {d_sim}")
                result.need(d_sim > 300,
                            f"resized flow did not start simulation (diff {d_sim})")
                # Close with a real click on the OS title-bar close button.
                win.check("before real close-button click")
                win.click_close_button()
                exit_rc = sess.wait_exit(timeout=10.0)
                result.need(exit_rc == 0,
                            f"real close button did not exit cleanly (rc {exit_rc})")
    finally:
        sess.terminate()
    text = sess.log_text()
    common_log_checks(result, sess, text)
    result.need("[COPYPROT]" in text and "auto-answer" in text,
                "copy-protection auto-answer not reached in resized flow")
    return result


def scenario_modal_close(args, verbose: bool = False) -> Result:
    result = Result("modal_close", verbose)
    sess = Session(args.exe, args.game_dir, "modal_close")
    hwnd = sess.launch()
    result.need(bool(hwnd), "interactive window did not appear")
    exit_rc = None
    try:
        if hwnd:
            win = RealWindow(hwnd, result)
            if sess.focus(win, result):
                caps = boot_to_main(win, result)
                win.drag(10, 8, *pt.FILE_NEW_PLANET,
                         probe_label="modal-close File header -> New Planet",
                         post_label="after modal-close File->New Planet drag")
                wait(0.55)
                win.check("copy-protection modal loop before WM_CLOSE")
                caps["dialog"] = win.capture("modal_dialog")
                d = capture_diff(caps.get("main"), caps["dialog"])
                result.note(f"modal dialog capture diff {d}")
                result.need(d > 200, f"copy-protection dialog missing (diff {d})")
                win.post_wm_close()
                exit_rc = sess.wait_exit(timeout=10.0)
                result.need(exit_rc == 0,
                            f"WM_CLOSE during modal loop did not exit cleanly (rc {exit_rc})")
    finally:
        sess.terminate()
    text = sess.log_text()
    common_log_checks(result, sess, text)
    result.need("[COPYPROT]" not in text,
                "modal_close unexpectedly clicked Continue")
    return result


def scenario_globe(args, verbose: bool = False) -> Result:
    result = Result("globe", verbose)
    sess = Session(args.exe, args.game_dir, "globe")
    hwnd = sess.launch()
    result.need(bool(hwnd), "interactive window did not appear")
    exit_rc = None
    try:
        if hwnd:
            win = RealWindow(hwnd, result)
            if sess.focus(win, result):
                caps = boot_to_main(win, result)
                win.drag(70, 8, *pt.WINDOWS_MENU_GLOBE,
                         probe_label="Windows header -> Globe",
                         post_label="after Windows->Globe drag")
                wait(0.65)
                win.check("Globe window open")
                caps["globe1"] = win.capture("globe1")
                d_open = capture_diff(caps.get("main"), caps["globe1"])
                result.note(f"main -> Globe capture diff {d_open}")
                result.need(d_open > 8000,
                            f"Windows -> Globe did not open the Globe window (diff {d_open})")
                wait(0.55)
                win.check("Globe window animating")
                caps["globe2"] = win.capture("globe2")
                d_anim = capture_diff(caps["globe1"], caps["globe2"])
                result.note(f"Globe animation frame diff {d_anim}")
                result.need(d_anim > 500,
                            f"Globe window did not animate/stay responsive (diff {d_anim})")
                win.click(*pt.GLOBE_CLOSE, label="Globe close button click")
                wait(0.55)
                win.check("after Globe close click")
                caps["closed"] = win.capture("closed")
                d_close = capture_diff(caps["globe2"], caps["closed"])
                result.note(f"Globe -> closed capture diff {d_close}")
                result.need(d_close > 8000,
                            f"Globe close gadget did not close the window (diff {d_close})")
                d_return = capture_diff(caps.get("main"), caps["closed"])
                result.note(f"main -> returned capture diff {d_return}")
                result.need(d_return < d_open and d_return < 25000,
                            f"closing Globe did not return to the main map (diff {d_return})")
                win.post_wm_close()
                exit_rc = sess.wait_exit(timeout=10.0)
                result.need(exit_rc == 0,
                            f"WM_CLOSE after closing Globe did not exit cleanly (rc {exit_rc})")
    finally:
        sess.terminate()
    text = sess.log_text()
    common_log_checks(result, sess, text)
    return result


SCENARIOS = {
    "save": scenario_save,
    "load": scenario_load,
    "resize": scenario_resize,
    "modal_close": scenario_modal_close,
    "globe": scenario_globe,
}
SCENARIO_ORDER = ["save", "load", "resize", "modal_close", "globe"]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", default=str(ROOT / "build" / "Lovelock.exe"))
    ap.add_argument("--game-dir", default=DEFAULT_GAME_DIR)
    ap.add_argument("--only", default="",
                    help="comma-separated scenarios: " + ", ".join(SCENARIO_ORDER))
    ap.add_argument("--time-scale", type=int, default=4,
                    help="guest timer accelerator (1 = normal, default 4)")
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args()
    global TIME_SCALE, SLEEP_SCALE
    TIME_SCALE = float(max(1, args.time_scale))
    SLEEP_SCALE = max(1.0, TIME_SCALE / 2.0)
    args.exe = Path(args.exe)
    if not args.exe.is_file():
        print(f"SKIP: executable not found: {args.exe}")
        return 2
    if os.name != "nt":
        print("SKIP: real-window smoke requires a Windows interactive desktop")
        return 2
    init_win32()
    ok, reason = desktop_available()
    if not ok:
        print(f"SKIP: no interactive desktop available ({reason})")
        return 2
    selected = ([s.strip() for s in args.only.split(",") if s.strip()]
                or list(SCENARIO_ORDER))
    for name in selected:
        if name not in SCENARIOS:
            print(f"FAIL: unknown scenario {name}")
            return 2
    print(f"exe={args.exe}")
    failures_total = 0
    t0 = time.time()
    for name in selected:
        print(f"== {name} ==")
        t_s = time.time()
        res = SCENARIOS[name](args, args.verbose)
        print(f"   elapsed={time.time() - t_s:.1f}s "
              f"responsiveness_checks={res.checks}")
        for note in res.notes:
            print(f"   {note}")
        if res.failures:
            failures_total += len(res.failures)
            for f in res.failures:
                print(f"   FAIL: {f}")
        else:
            print("   RESULT: PASS")
    elapsed = time.time() - t0
    print(f"\n{len(selected)} scenario(s) in {elapsed:.1f}s; failures={failures_total}")
    return 1 if failures_total else 0


if __name__ == "__main__":
    sys.exit(main())
