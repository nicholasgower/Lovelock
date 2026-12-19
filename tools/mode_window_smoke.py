#!/usr/bin/env python3
"""Interactive-window display-mode smoke test for SimEarthRecomp.

Headless tools/mode_test.py checks INT 10h/Hercules requests and BMP snapshots.
This script complements it by launching the real Win32 GDI or SDL2 window in
temporary mode directories under work/mode_window/ (full copies of the game
files, never hard links to or edits of the original install) and checking:

  * the interactive client area follows the active mode's native resolution
    at 2x integer scale (or 1x on a desktop too small for 2x): E 640x350,
    V 640x480, e 320x200, M 640x350, m 640x480, H 720x348;
  * real OS Enter keys dismiss the splash/Help and show the main screen;
  * real OS window resizing keeps the client dimensions, colours and nonblank
    content correct at each size, and real mouse drags/clicks map to the right
    guest controls after resizing (File -> New Planet, Continue) in each mode;
  * closing with WM_CLOSE exits cleanly with DOS code 0, zero dispatch misses
    and no unhandled ports/INT calls/watchdog.

Modes exercised (matching the headless --substitute coverage):
  E  Hires EGA mode 10h, original HCEGAIA.* resources
  V  VGA Colour mode 12h 640x480, original HCEGAIA.* resources
  e  Lores EGA mode 0Dh 320x200, fallback lcegaIA.* (runtime host option)
  M  Mono EGA (0Fh/10h 640x350), fallback monoIA.* (runtime host option)
  m  MCGA/VGA mono 11h 640x480, fallback monoIA.* (runtime host option)
  H  Hercules 720x348, fallback monoIA.* (runtime host option)
  T  Tandy mode 09h 320x200, fallback tdygaIA.* (opt-in --only T,2; runtime host option)
  2  MCGA/VGA mode 13h 320x200 linear, fallback tdygaIA.* (opt-in --only T,2; runtime host option)

The reference install only ships HCEGAIA.* and SHARED.*; lcegaIA.*, monoIA.*
and tdygaIA.* are absent.  For substitute modes the script passes
--substitute-resources, so the runtime serves documented fallback resources
from a private temp directory (never the game dir): HCEGAIA byte copies for
lcegaIA/monoIA, plus a synthetic tdygaIA with embedded BIOS 8x8 glyphs and
blank tile/placeholder palette fallbacks.  These are not authentic
mono/Hercules/lores/Tandy/mode-13h artwork or fonts, so glyph shapes/colors
are not authentic.  The default case list remains the original six modes
(E/V/e/M/m/H); Tandy (`T`) and mode 13h (`2`) are opt-in via `--only T,2`
using the same fallback mechanism (and are also covered headlessly by
mode_test.py --substitute).

Windows interactive desktop only (same prerequisites as real_window_smoke.py).
Run:
    py -3.14 tools/mode_window_smoke.py
    py -3.14 tools/mode_window_smoke.py --only V,e,M,m,H
    py -3.14 tools/mode_window_smoke.py --exe build\\sdl\\simearth_recomp.exe
"""
from __future__ import annotations

import argparse
import ctypes
import ctypes.wintypes as wt
import hashlib
import os
import re
import shutil
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_GAME_DIR = os.environ.get(
    "SIMEARTH_DIR",
    r"C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth")

# letter -> (native w, h, kind, substitute needed, int10/VIDEO expectations)
CASES = {
    "E": (640, 350, "ega", False),
    "V": (640, 480, "ega", False),
    "e": (320, 200, "ega", True),
    "M": (640, 350, "mono", True),
    "m": (640, 480, "mono", True),
    "H": (720, 348, "hercules", True),
    # Opt-in via --only T,2 (not part of the default six-mode list).
    "T": (320, 200, "ega", True),
    "2": (320, 200, "linear", True),
}
CASE_ORDER = ["E", "V", "e", "M", "m", "H"]


rws = None
pt = None
user32 = None


def expected_client_size(vw: int, vh: int) -> tuple[int, int]:
    """Mirror ui_target_client_size(): 2x, else 1x if 2x exceeds work area."""
    wa = wt.RECT()
    if user32.SystemParametersInfoW(0x0030, 0, ctypes.byref(wa), 0):
        aw, ah = wa.right - wa.left, wa.bottom - wa.top
        if aw > 0 and ah > 0 and (vw * 2 > aw or vh * 2 > ah):
            return vw, vh
    return vw * 2, vh * 2


def populate_temp_game(dest: Path, src: Path, letter: str) -> None:
    """Deep-copy the game files into dest and write CFG.

    Deliberately uses copyfile() rather than hard links so even an unexpected
    guest write can never touch the original install.  Substitute modes let
    the runtime --substitute-resources option serve fallback IA files from its
    own temp directory instead of copying HCEGAIA bytes into the game dir.
    """
    for f in src.iterdir():
        if not f.is_file() or f.name.upper() == "SIMEARTH.CFG":
            continue
        shutil.copyfile(f, dest / f.name)
    # Preserve executable timestamps? not required; game only reads them.
    (dest / "SIMEARTH.CFG").write_bytes(
        f"Display Mode: {letter}\r\nSound Mode: I\r\n".encode("ascii"))


def game_manifest(d: Path) -> dict[str, tuple[int, str]]:
    out = {}
    for f in sorted(d.iterdir()):
        if f.is_file():
            out[f.name] = (f.stat().st_size,
                           hashlib.sha256(f.read_bytes()).hexdigest())
    return out


HWND_TOPMOST = -1
SWP_NOSIZE = 0x0001
SWP_NOMOVE = 0x0002
SWP_NOACTIVATE = 0x0010
SWP_SHOWWINDOW = 0x0040


def set_topmost(win) -> None:
    # The desktop capture (BitBlt from screen DC) sees overlapping windows.
    # Other agents may run interactive tests concurrently on this desktop, so
    # keep our window above normal windows while checking its content.
    user32.SetWindowPos(win.hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE |
                        SWP_SHOWWINDOW)


def park_cursor() -> None:
    # Keep the mouse pointer out of the client capture so hardware cursor
    # pixels do not add stray colours to the 2-colour mono/Hercules checks.
    user32.SetCursorPos(0, 0)
    time.sleep(0.08)


def ensure_focus(win, result, label: str, attempts: int = 4) -> bool:
    """Bring the window to the foreground, tolerating other desktop tests."""
    for _ in range(attempts):
        set_topmost(win)
        if user32.GetForegroundWindow() == win.hwnd:
            return True
        try:
            rws.cf.focus_window(win.hwnd, log=None)
        except Exception:
            pass
        if user32.GetForegroundWindow() == win.hwnd:
            set_topmost(win)
            return True
        time.sleep(0.25)
    result.need(False, f"could not focus interactive window ({label})")
    return False


def mono_blackwhite_fraction(cap) -> float:
    sa = cap.samples
    n = len(sa) // 3
    if n <= 0:
        return 0.0
    bw = 0
    for i in range(0, len(sa), 3):
        r, g, b = sa[i], sa[i + 1], sa[i + 2]
        if r == g == b and (r == 0 or r == 255):
            bw += 1
    return bw / n


def capture_clean(win, result, name: str, kind: str):
    """Capture the client area, retrying around desktop focus/window overlap.

    Other agents share this desktop.  A screen BitBlt can catch their window
    overlapping our client, or our window can be behind it; move ours topmost
    and retry until the frame looks like a clean mode capture.
    """
    last = None
    for attempt in range(12):
        set_topmost(win)
        if (attempt >= 2 and
                user32.GetForegroundWindow() != win.hwnd):
            if ensure_focus(win, result, f"capture {name}", attempts=1):
                set_topmost(win)
        park_cursor()
        cap = rws.capture_client(win.hwnd)
        if cap is not None:
            win.caps[name] = cap
            last = cap
            is_mono = kind in ("mono", "hercules")
            bw = mono_blackwhite_fraction(cap) if is_mono else 0.0
            if is_mono:
                if (cap.colors <= 6 and bw >= 0.995 and
                        cap.nonblack > 100):
                    if result.verbose:
                        result.note(f"cap[{name}] {cap.stats()} bw={bw:.4f}"
                                    + (f" tries={attempt + 1}" if attempt else ""))
                    return cap
            else:
                # EGA/VGA modes use at most the 16-entry palette (mode 13h's
                # linear 256-colour DAC palette uses up to 256); allow a
                # little slack but reject desktop/window overlap contamination.
                max_colors = 256 if kind == "linear" else 20
                if cap.colors <= max_colors and cap.nonblack > 400:
                    if result.verbose:
                        result.note(f"cap[{name}] {cap.stats()}"
                                    + (f" tries={attempt + 1}" if attempt else ""))
                    return cap
        time.sleep(0.12)
    return last


def check_content(cap, result, label: str, kind: str, w: int, h: int) -> None:
    result.need(cap is not None, f"no capture for {label}")
    if cap is None:
        return
    result.need((cap.w, cap.h) == (w, h),
                f"{label} capture {cap.w}x{cap.h} != client {w}x{h}")
    if kind in ("mono", "hercules"):
        frac = mono_blackwhite_fraction(cap)
        result.need(frac >= 0.995 and cap.colors <= 6,
                    f"{label} not 2-colour mono output "
                    f"(colours={cap.colors}, black/white={frac:.4f})")
        result.need(cap.nonblack > 100,
                    f"{label} mono content blank ({cap.nonblack} samples)")
    else:
        result.need(cap.colors >= 8,
                    f"{label} colours {cap.colors} < 8")
        max_colors = 256 if kind == "linear" else 20
        result.need(cap.colors <= max_colors,
                    f"{label} unexpected extra colours ({cap.colors})")
        result.need(cap.nonblack > 400,
                    f"{label} content blank ({cap.nonblack} samples)")


def send_enter(sess, win, result, label: str) -> bool:
    """Send a real OS Enter and confirm the guest's INT 09 hook saw it."""
    needle = "[IRQ09] make scan=1C ascii=0D"
    before = sess.log_text().count(needle)
    for attempt in range(5):
        if not ensure_focus(win, result, label, attempts=2):
            continue
        win.key_tap(0x0D)
        time.sleep(0.35)
        if sess.log_text().count(needle) > before:
            return True
        time.sleep(0.20)
    result.need(False, f"real Enter key not delivered ({label})")
    return False


def scenario_case(args, letter: str, verbose: bool = False):
    result = rws.Result(f"mode_{letter}", verbose)
    vw, vh, kind, substitute = CASES[letter]
    exp_w, exp_h = expected_client_size(vw, vh)
    source_game = Path(args.game_dir)

    sess = rws.Session(
        args.exe, "", f"mode_{letter}",
        prepare=lambda d: populate_temp_game(d, source_game, letter),
        watchdog=60,
        extra_args=("--substitute-resources",) if substitute else ())
    sess.run_dir = ROOT / "work" / "mode_window" / f"mode_{letter}"
    sess.game_dir = str(sess.run_dir)
    before_src = game_manifest(source_game)

    hwnd = sess.launch()
    result.need(bool(hwnd), "interactive window did not appear")
    exit_rc = None
    try:
        if hwnd:
            win = rws.RealWindow(hwnd, result)
            ensure_focus(win, result, "initial window")
            # Wait for the first video-mode present to size the client.
            deadline = time.monotonic() + 8.0
            size = win.client_size()
            while time.monotonic() < deadline:
                size = win.client_size()
                text = sess.log_text()
                # Hercules (H) has no INT 10h mode set and its
                # "[VIDEO] mode=03 kind=hercules" report is printed at exit,
                # so its client size change is the mode-active signal.
                mode_seen = letter == "H" or ("[VIDEO] mode" in text and
                                              "-> " in text)
                if mode_seen and size == (exp_w, exp_h):
                    break
                rws.wait(0.10)
            result.note(f"client {size[0]}x{size[1]} "
                        f"(expected {exp_w}x{exp_h} from mode {vw}x{vh})")
            result.need(size == (exp_w, exp_h),
                        f"initial client {size} != expected "
                        f"{exp_w}x{exp_h} for mode {vw}x{vh}")
            win.check("mode-sized window")

            # Boot: splash -> Help -> main with real OS Enter keys.
            rws.wait(2.2)
            win.check("boot/splash")
            caps = {}
            caps["splash"] = capture_clean(win, result, "splash", kind)
            check_content(caps["splash"], result, "splash", kind,
                          size[0], size[1])
            send_enter(sess, win, result, "dismiss splash")
            d_splash = 0
            for attempt in range(4):
                rws.wait(0.5)
                win.check("after splash Enter")
                caps["help"] = capture_clean(win, result, "help", kind)
                d_splash = rws.capture_diff(caps["splash"], caps["help"])
                if d_splash > 100:
                    break
                time.sleep(0.25)
            result.note(f"splash -> Help capture diff {d_splash}")
            result.need(d_splash > 100,
                        f"real Enter did not dismiss splash "
                        f"(diff {d_splash})")
            check_content(caps["help"], result, "help", kind,
                          size[0], size[1])
            send_enter(sess, win, result, "dismiss Help")
            d_help = 0
            for attempt in range(4):
                rws.wait(0.5)
                win.check("after Help Enter")
                caps["main"] = capture_clean(win, result, "main", kind)
                d_help = rws.capture_diff(caps["help"], caps["main"])
                if d_help > 100:
                    break
                time.sleep(0.25)
            result.note(f"Help -> main capture diff {d_help}")
            result.need(d_help > 100,
                        f"real Enter did not close Help "
                        f"(diff {d_help})")
            check_content(caps["main"], result, "main", kind,
                          size[0], size[1])

            # Resize smaller; check content at new client size.
            small = (480, 300)
            got = win.resize_client(*small)
            result.need(abs(got[0] - small[0]) <= 2 and
                        abs(got[1] - small[1]) <= 2,
                        f"resize to {small} produced client {got}")
            win.check("after first resize")
            rws.wait(0.25)
            caps["small"] = capture_clean(win, result, "small", kind)
            check_content(caps["small"], result, "resized main", kind,
                          got[0], got[1])

            # Real mouse at resized coordinates: File -> New Planet drag.
            # Retry around transient focus loss from other desktop tests.
            dialog = None
            d_dialog = 0
            for attempt in range(4):
                if not ensure_focus(win, result,
                                    "resized File->New Planet drag"):
                    break
                win.drag(10, 8, *pt.FILE_NEW_PLANET,
                         probe_label=f"{letter} resized File->New Planet",
                         post_label="after resized File->New Planet drag")
                rws.wait(0.55)
                win.check("copy-protection dialog")
                dialog = capture_clean(win, result, "dialog", kind)
                d_dialog = rws.capture_diff(caps["small"], dialog)
                if d_dialog > 100:
                    break
                time.sleep(0.25)
            result.note(f"resized main -> dialog capture diff {d_dialog}")
            result.need(d_dialog > 100,
                        f"resized click mapping did not open "
                        f"copy-protection dialog (diff {d_dialog})")
            check_content(dialog, result, "dialog", kind, got[0], got[1])

            # Resize larger during the modal loop; content follows client.
            large = (960, 600)
            got2 = win.resize_client(*large)
            result.need(abs(got2[0] - large[0]) <= 2 and
                        abs(got2[1] - large[1]) <= 2,
                        f"resize to {large} produced client {got2}")
            win.check("resize during copy-protection modal")
            rws.wait(0.25)
            caps["dialog_large"] = capture_clean(
                win, result, "dialog_large", kind)
            check_content(caps["dialog_large"], result,
                          "resized dialog", kind, got2[0], got2[1])

            # Click Continue at the new client size; verify setup appears.
            setup = None
            d_setup = 0
            for attempt in range(4):
                if not ensure_focus(win, result, "resized Continue click"):
                    break
                before_cp = sess.log_text().count("[COPYPROT]")
                win.click(*pt.DLG_CONTINUE, hold=0.07,
                          label="resized Continue click")
                rws.wait(0.45)
                sess.wait_for_log("[COPYPROT]", timeout=1.5)
                after_cp = sess.log_text().count("[COPYPROT]")
                setup = capture_clean(win, result, "setup", kind)
                d_setup = rws.capture_diff(caps["dialog_large"], setup)
                if after_cp > before_cp and d_setup > 100:
                    break
                time.sleep(0.25)
            win.check("after resized Continue")
            caps["setup"] = setup
            result.note(f"resized dialog -> setup capture diff {d_setup}")
            result.need(d_setup > 100,
                        f"resized Continue click did not open setup "
                        f"(diff {d_setup})")
            check_content(setup, result, "setup", kind, got2[0], got2[1])

            win.post_wm_close()
            exit_rc = sess.wait_exit(timeout=10.0)
            result.need(exit_rc == 0,
                        f"WM_CLOSE did not exit cleanly (rc {exit_rc})")
    finally:
        sess.terminate()
        after_src = game_manifest(source_game)
        result.need(before_src == after_src,
                    "original game directory changed during test")

    text = sess.log_text()
    result.need("booting recompiled SimEarth" in text, "missing boot banner")
    if letter == "V":
        result.need("[INT10] set mode 12" in text and
                    "[VIDEO] mode 12 -> 640x480 planar" in text,
                    "mode 12 INT10/VIDEO lines missing")
    elif letter == "E":
        result.need("[INT10] set mode 10" in text and
                    "[VIDEO] mode 10 -> 640x350 planar" in text,
                    "mode 10 INT10/VIDEO lines missing")
    elif letter == "e":
        result.need("[INT10] set mode 0D" in text and
                    "[VIDEO] mode 0D -> 320x200 planar" in text,
                    "mode 0D INT10/VIDEO lines missing")
    elif letter == "M":
        ok = (("[INT10] set mode 0F" in text and
               "[VIDEO] mode 0F -> 640x350 planar" in text) or
              ("[INT10] set mode 10" in text and
               "[VIDEO] mode 10 -> 640x350 planar" in text))
        result.need(ok, "mode 0F/10 INT10/VIDEO lines missing")
    elif letter == "m":
        result.need("[INT10] set mode 11" in text and
                    "[VIDEO] mode 11 -> 640x480 planar" in text,
                    "mode 11 INT10/VIDEO lines missing")
    elif letter == "H":
        result.need("[INT10] set mode" not in text,
                    "Hercules unexpectedly called INT10 set mode")
        result.need("[VIDEO] mode=03 kind=hercules" in text,
                    "Hercules port report missing")
        result.need("720x348" in text, "Hercules 720x348 size missing")
    elif letter == "T":
        result.need("[INT10] set mode 09" in text and
                    "[VIDEO] mode 09 -> 320x200 tandy" in text,
                    "mode 09 INT10/VIDEO lines missing")
    elif letter == "2":
        result.need("[INT10] set mode 13" in text and
                    "[VIDEO] mode 13 -> 320x200 linear" in text,
                    "mode 13 INT10/VIDEO lines missing")
    result.need("[COPYPROT]" in text,
                "copy-protection Continue click was not reached")
    result.need("[INPUT]" not in text,
                "scripted [INPUT] timeline present during real-window test")
    result.need("run-time error" not in text and
                "stack overflow" not in text,
                "guest CRT reported an error/stack overflow")
    for pat, label in [
        (r"\[disp\]\s+(?:ovl\d+\s+)?MISS", "dispatch miss"),
        (r"\[DOS\] unhandled INT 21h", "unhandled INT 21h"),
        (r"\[INT10\] unhandled", "unhandled INT 10h"),
        (r"\[INT16\] unhandled", "unhandled INT 16h"),
        (r"\[MOUSE\] unhandled", "unhandled INT 33h"),
        (r"\[INT [0-9A-F]{2}\].*unhandled", "unhandled INT vector"),
        (r"\[PORT\] (?:in|out)\s+[0-9A-F]{4}", "unhandled port I/O"),
        (r"\[chkstk\] FAIL", "stack probe failure"),
        (r"\[watchdog\]", "watchdog fired"),
    ]:
        hits = re.findall(pat, text)
        result.need(not hits, f"{label} x{len(hits)}")
    result.need("0 missed this run" in text,
                "dispatch miss report was not zero")
    result.need("terminated via DOS exit code 0" in text,
                "clean DOS exit 0 message missing")
    result.need("[DOS] terminate (4C) code=0" in text or
                "lifted program terminated via DOS exit code 0" in text,
                "guest did not take the clean exit path")
    result.note(f"run dir: {sess.run_dir}")
    return result


def main() -> int:
    global rws, pt, user32, DEFAULT_GAME_DIR
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", default=str(ROOT / "build" / "simearth_recomp.exe"))
    ap.add_argument("--game-dir", default=DEFAULT_GAME_DIR)
    ap.add_argument("--only", default="",
                    help="comma-separated letters: E,V,e,M,m,H (default) "
                         "or opt-in T,2")
    ap.add_argument("--time-scale", type=int, default=4,
                    help="guest timer accelerator (1 = normal, default 4)")
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args()
    args.exe = Path(args.exe).resolve()
    if not args.exe.is_file():
        print(f"SKIP: executable not found: {args.exe}")
        return 2
    if not (Path(args.game_dir) / "SIMEARTH.EXE").is_file():
        print(f"SKIP: missing game files in: {args.game_dir}")
        return 2
    if os.name != "nt":
        print("SKIP: mode-window smoke requires a Windows interactive desktop")
        return 2

    sys.path.insert(0, str(ROOT / "tools"))
    import real_window_smoke as rws_mod
    import playtest as pt_mod
    rws = rws_mod
    pt = pt_mod
    rws.TIME_SCALE = float(max(1, args.time_scale))
    # Keep full real-time settle/drag intervals for interactive mode tests:
    # the 320x200 lores path needs the longer drag cadence for SDL2 to process
    # the menu motion events reliably at 4x guest clock.
    rws.SLEEP_SCALE = 1.0
    rws.init_win32()
    user32 = rws.user32
    user32.SystemParametersInfoW.argtypes = [
        wt.UINT, wt.UINT, ctypes.c_void_p, wt.UINT]
    user32.SystemParametersInfoW.restype = wt.BOOL
    ok, reason = rws.desktop_available()
    if not ok:
        print(f"SKIP: no interactive desktop available ({reason})")
        return 2

    if args.only:
        selected = [c.strip() for c in args.only.split(",") if c.strip()]
    else:
        selected = list(CASE_ORDER)
    for name in selected:
        if name not in CASES:
            print(f"FAIL: unknown mode letter '{name}' "
                  f"(known: {', '.join(CASES)})")
            return 2
    print(f"exe={args.exe}")
    failures_total = 0
    t0 = time.time()
    for name in selected:
        print(f"== {name} ==")
        t_s = time.time()
        res = scenario_case(args, name, args.verbose)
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
    print(f"\n{len(selected)} mode(s) in {elapsed:.1f}s; "
          f"failures={failures_total}")
    return 1 if failures_total else 0


if __name__ == "__main__":
    sys.exit(main())
