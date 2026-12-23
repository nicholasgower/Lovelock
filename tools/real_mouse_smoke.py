#!/usr/bin/env python3
"""Interactive-window regression test for real mouse message pumping.

Headless playtests feed `platform_mouse()` directly from SIMEARTH_MOUSE_SCRIPT,
so they never exercise the Win32/SDL message pump.  In an interactive window
the guest's modal menu loop can spin inside lifted functions without calling
INT 16h/33h; if `platform_ui_poll()` is not called from `recomp_enter`, mouse
messages stop being consumed and pressing a top header button (File/Windows/...)
wedges the window.  This script launches the real window, drags File -> New
Planet with OS mouse events, clicks the copy-protection Continue button, and
verifies both window responsiveness and the `[COPYPROT]` auto-answer log.

Windows + interactive desktop only; run:
    py -3.14 tools/real_mouse_smoke.py [--exe PATH] [--game-dir DIR]
"""
from __future__ import annotations

import argparse
import ctypes
import ctypes.wintypes as wt
import os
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
user32 = ctypes.windll.user32

EnumWindowsProc = ctypes.WINFUNCTYPE(ctypes.c_bool, wt.HWND, wt.LPARAM)


def find_window(pid: int) -> int | None:
    found: list[int] = []

    def cb(hwnd, lparam):
        p = wt.DWORD(0)
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(p))
        if p.value != pid or not user32.IsWindowVisible(hwnd):
            return True
        rc = wt.RECT()
        if user32.GetClientRect(hwnd, ctypes.byref(rc)) and rc.right > 100 and rc.bottom > 100:
            found.append(hwnd)
            return False
        return True

    user32.EnumWindows(EnumWindowsProc(cb), 0)
    return found[0] if found else None


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=str(ROOT / "build" / "Lovelock.exe"))
    ap.add_argument("--game-dir", default=DEFAULT_GAME_DIR)
    args = ap.parse_args()
    if not Path(args.exe).is_file():
        print(f"SKIP: executable not found: {args.exe}")
        return 2

    run_dir = ROOT / "work" / "realmouse_smoke"
    shutil.rmtree(run_dir, ignore_errors=True)
    (run_dir / "work").mkdir(parents=True)
    env = os.environ.copy()
    for k in ("SIMEARTH_HEADLESS", "SIMEARTH_TRACE", "SIMEARTH_KEYS",
              "SIMEARTH_MOUSE_SCRIPT", "SIMEARTH_KEY_SCRIPT",
              "SIMEARTH_SNAP_SCRIPT", "SIMEARTH_SNAP_MS"):
        env.pop(k, None)
    env.update({
        "SIMEARTH_DIR": args.game_dir,
        "SIMEARTH_WATCHDOG": "9",
        "SIMEARTH_UI_DPI": "96",    # sizes as at 100% scaling
        "SIMEARTH_PREFS": str(run_dir / "host.ini"),
        "SIMEARTH_TRACE": "1",
        "SIMEARTH_KEY_SCRIPT": "1200:1c0d;2400:1c0d",
    })
    log_path = run_dir / "run.log"
    log = open(log_path, "wb")
    proc = subprocess.Popen([args.exe, "--game-dir", args.game_dir],
                            cwd=str(run_dir), stdout=log,
                            stderr=subprocess.STDOUT, env=env)
    failures: list[str] = []
    hwnd = None
    for _ in range(100):
        hwnd = find_window(proc.pid)
        if hwnd:
            break
        time.sleep(0.1)
    if not hwnd:
        failures.append("interactive window did not appear")

    def responsive() -> bool:
        if not hwnd:
            return False
        res = ctypes.c_size_t(0)
        return bool(user32.SendMessageTimeoutW(hwnd, 0, 0, 0, 2, 1000,
                                               ctypes.byref(res)))

    def xy(gx: float, gy: float) -> tuple[int, int]:
        rc = wt.RECT()
        user32.GetClientRect(hwnd, ctypes.byref(rc))
        pt = wt.POINT(0, 0)
        user32.ClientToScreen(hwnd, ctypes.byref(pt))
        return (pt.x + int(rc.right * gx / 640.0),
                pt.y + int(rc.bottom * gy / 350.0))

    if hwnd:
        # Use the same focus helper as the DOSBox conformance harness (Windows
        # foreground lock refuses plain SetForegroundWindow).
        sys.path.insert(0, str(ROOT / "tools"))
        try:
            import conformance as cf
            cf.focus_window(hwnd, log=print if os.environ.get("SIMEARTH_VERBOSE") else None)
        except Exception as exc:
            print(f"[focus] helper failed: {exc}")
            user32.ShowWindow(hwnd, 5)
            user32.SetForegroundWindow(hwnd)
            time.sleep(0.2)
        time.sleep(3.6)
        if not responsive():
            failures.append("window unresponsive before real mouse drag")
        # File title (10,8) -> New Planet (50,29)
        sx, sy = xy(10, 8)
        user32.SetCursorPos(sx, sy)
        time.sleep(0.2)
        user32.mouse_event(2, 0, 0, 0, 0)  # left down
        time.sleep(0.15)
        for i in range(1, 15):
            sx, sy = xy(10 + (50 - 10) * i / 14, 8 + (29 - 8) * i / 14)
            user32.SetCursorPos(sx, sy)
            time.sleep(0.02)
        if not responsive():
            failures.append("window froze while dragging File header button")
        user32.mouse_event(4, 0, 0, 0, 0)  # left up
        time.sleep(0.5)
        if not responsive():
            failures.append("window unresponsive after File menu drag")
        # Real click on copy-protection Continue (374,153)
        sx, sy = xy(374, 153)
        user32.SetCursorPos(sx, sy)
        time.sleep(0.2)
        user32.mouse_event(2, 0, 0, 0, 0)
        time.sleep(0.12)
        user32.mouse_event(4, 0, 0, 0, 0)
        time.sleep(0.8)
        if not responsive():
            failures.append("window unresponsive after Continue click")
    if proc.poll() is None:
        try:
            proc.wait(timeout=15)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=5)
    log.close()
    raw = log_path.read_bytes()
    text = raw.decode("utf-16", errors="ignore") if raw[:2] == b"\xff\xfe" else raw.decode(
        "latin1", errors="ignore")
    if "[COPYPROT]" not in text or "auto-answer" not in text:
        failures.append("real mouse clicks did not reach copy-protection auto-answer")
    if "run-time error" in text or "MISS" in text:
        failures.append("guest error/dispatch miss during real mouse test")
    if failures:
        for f in failures:
            print("FAIL:", f)
        print("log:", log_path)
        return 1
    print("REAL MOUSE SMOKE OK (menu drag + click, window responsive, copy-protect reached)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
