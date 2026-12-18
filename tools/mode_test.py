#!/usr/bin/env python3
"""Scripted display-mode test helper for SimEarthRecomp.

Creates temporary game directories under work/mode_tests/ (hard-linked copies
of the installed game files, never editing the original install), writes a
SIMEARTH.CFG for each SimEarth display-mode letter, runs the recompiled
executable headlessly with tracing, and checks the INT 10h mode / Hercules
ports and snapshot dimensions that the lifted game requests.

Display letters accepted by this SimEarth build (parser fn_03BD3 / fn_037E4):
  E  Hires EGA         INT 10h 10h  640x350x16 planar   hcegaIA.*
  T  Tandy             INT 10h 09h  320x200x16 Tandy    tdygaIA.*
  H  Hercules          ports 3BF/3B8/3B4/3B5, 720x348   monoIA.*
  e  Lores EGA         INT 10h 0Dh  320x200x16 planar   lcegaIA.*
  M  Mono EGA          INT 10h 0Fh  640x350 mono EGA    monoIA.*
  V  VGA Colour        INT 10h 12h  640x480x16 planar   hcegaIA.*
  2  MCGA/VGA Colour   INT 10h 13h  320x200x256 linear  tdygaIA.*
  m  MCGA/VGA mono     INT 10h 11h  640x480 mono VGA    monoIA.*
  C/L are rejected by this build with "Bad 'Display Mode' ...".

The only resource files shipped with the reference install are hcegaIA.* and
shared.*; other modes request lcega/mono/tdyga IA files that the game creates as
empty placeholders and later stops on ("Could not find fonts!" for Tandy/mode
13) or leaves blank.  --substitute copies the available hcegaIA.* bytes to the
expected prefixed name inside each temp directory so the lifted drivers can be
exercised.  With current lift seeds all substituted E/V/e/M/m/H paths run with
zero dispatch misses; Tandy and mode 13 still abort at the font loader even
with the hcegaIA bytes because those are not valid tdygaIA font resources.
Default mono/Hercules runs with empty monoIA placeholders stay blank and log a
few non-code addresses from the empty resource data; those are tolerated as
warnings, while unexpected misses on any other path fail the test.
"""
from __future__ import annotations

import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_GAME = r"C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth"

CASES = [
    # letter, expected kind/mode description, expected snapshot (w,h)
    ("E", "mode10"),
    ("V", "mode12"),
    ("e", "mode0d"),
    ("M", "mode0f"),
    ("m", "mode11"),
    ("H", "hercules"),
    ("T", "mode09"),
    ("2", "mode13"),
]

# (int10 mode or None, VIDEO kind, width, height, requires snapshot colours)
EXPECT = {
    "mode10":   ("10", "planar",   640, 350, 8),
    "mode12":   ("12", "planar",   640, 480, 8),
    "mode0d":   ("0D", "planar",   320, 200, 1),   # >=8 colours with --substitute
    "mode0f":   ("0F", "planar",   640, 350, 1),
    "mode11":   ("11", "planar",   640, 480, 1),
    "hercules": (None, "hercules", 720, 348, 1),
    "mode09":   ("09", "tandy",    320, 200, 1),
    "mode13":   ("13", "linear",   320, 200, 1),
}


def bmp_stats(path: Path):
    if not path.is_file():
        return None
    raw = path.read_bytes()
    if raw[:2] != b"BM" or len(raw) < 54:
        return None
    off = struct.unpack_from("<I", raw, 10)[0]
    w, h = struct.unpack_from("<ii", raw, 18)
    if w <= 0 or h <= 0:
        return (w, h, 0, 0)
    stride = (w * 3 + 3) // 4 * 4
    colors = set()
    nonblack = 0
    stepx = max(1, w // 80)
    stepy = max(1, h // 60)
    for y in range(0, h, stepy):
        row = off + (h - 1 - y) * stride
        for x in range(0, w, stepx):
            i = row + x * 3
            b, g, r = raw[i], raw[i + 1], raw[i + 2]
            colors.add((r, g, b))
            if r or g or b:
                nonblack += 1
    return (w, h, len(colors), nonblack)


def make_game_dir(base: Path, src: Path, letter: str, substitute: bool):
    if base.exists():
        shutil.rmtree(base)
    (base / "work").mkdir(parents=True)
    for f in src.iterdir():
        if not f.is_file() or f.name.upper() == "SIMEARTH.CFG":
            continue
        dst = base / f.name
        try:
            os.link(f, dst)
        except OSError:
            shutil.copyfile(f, dst)
    (base / "SIMEARTH.CFG").write_bytes(
        f"Display Mode: {letter}\r\nSound Mode: I\r\n".encode("ascii"))
    if substitute:
        prefix = {"E": "hcega", "V": "hcega", "e": "lcega", "M": "mono",
                  "m": "mono", "H": "mono", "T": "tdyga", "2": "tdyga"}[letter]
        if prefix != "hcega":
            for ext in ("DAT", "NDX"):
                srcf = src / f"HCEGAIA.{ext}"
                if not srcf.is_file():
                    continue
                for dstname in (f"{prefix}IA.{ext.lower()}",):
                    dst = base / dstname
                    if dst.exists():
                        dst.unlink()
                    shutil.copyfile(srcf, dst)


def read_log(path: Path) -> str:
    raw = path.read_bytes()
    try:
        return raw.decode("utf-8")
    except UnicodeDecodeError:
        return raw.decode("latin-1", "replace")


def run_case(exe: Path, game: Path, letter: str, key: str, substitute: bool,
             seconds: int, verbose: bool):
    d = ROOT / "work" / "mode_tests" / f"case_{ord(letter):02X}"
    make_game_dir(d, game, letter, substitute)
    env = os.environ.copy()
    env.update({
        "SIMEARTH_TRACE": "1", "SIMEARTH_HEADLESS": "1",
        "SIMEARTH_WATCHDOG": str(seconds), "SIMEARTH_SNAP_MS": "1000",
    })
    log = ROOT / "work" / "mode_tests" / f"log_{ord(letter):02X}.log"
    with open(log, "wb") as lf:
        rc = subprocess.call([str(exe), "--game-dir", str(d)],
                             cwd=str(d), stdout=lf, stderr=subprocess.STDOUT,
                             env=env)
    text = read_log(log)
    fails: list[str] = []
    warnings: list[str] = []
    int10, kind, ew, eh, mincolors = EXPECT[key]

    def need(cond: bool, msg: str):
        if not cond:
            fails.append(msg)

    need(rc in (0, 3), f"unexpected exit code {rc}")
    has_tdyga = any(
        f.is_file() and f.name.upper().startswith("TDYGAIA.")
        and f.stat().st_size > 0
        for f in game.iterdir())
    if letter in ("T", "2") and (substitute or not has_tdyga):
        # Reference install and --substitute both lack valid tdygaIA fonts.
        need("Could not find fonts!" in text,
             "expected font-loader abort with missing tdygaIA resources")
    if key == "mode0f":
        # With the virtual BDA populated (0040:0463=0xD4 for the EGA colour
        # CRTC) the driver picks 10h; an unpopulated BDA previously yielded
        # 0Fh.  Both are planar 640x350 and acceptable for Mono EGA.
        ok_0f = ("[INT10] set mode 0F" in text and
                 "[VIDEO] mode 0F -> 640x350 planar" in text)
        ok_10 = ("[INT10] set mode 10" in text and
                 "[VIDEO] mode 10 -> 640x350 planar" in text)
        need(ok_0f or ok_10,
             "missing INT10/VIDEO mode 0F or 10 planar 640x350")
    elif int10 is not None:
        need(f"[INT10] set mode {int10}" in text,
             f"missing INT10 set mode {int10}")
        need(f"[VIDEO] mode {int10} -> {ew}x{eh} {kind}" in text,
             f"missing VIDEO mode line {int10} -> {ew}x{eh} {kind}")
    else:
        need("[INT10] set mode" not in text, "Hercules should not call INT10 set mode")
        for port in ("03BF", "03B8"):
            need(f"[PORT] out {port}" not in text, f"{port} not routed to video HAL")
        need("[VIDEO] mode=03 kind=hercules" in text,
             "missing hercules port report")
    # Video ports must all be routed (no runtime PORT fallback traces).
    for m in re.findall(r"\[PORT\] (?:in|out)\s+[0-9A-F]{4}", text):
        fails.append(f"unhandled port {m}")
    for pat, label in [
        (r"\[INT10\] unhandled", "unhandled INT 10h"),
        (r"\[DOS\] unhandled INT 21h", "unhandled INT 21h"),
        (r"\[INT16\] unhandled", "unhandled INT 16h"),
        (r"\[MOUSE\] unhandled", "unhandled INT 33h"),
        (r"\[chkstk\] FAIL", "chkstk failure"),
    ]:
        if re.search(pat, text):
            fails.append(label)
    misses = len(re.findall(r"\[disp\]\s+(?:ovl\d+\s+)?MISS", text))
    # Default (unsubstituted) M/m/H run with empty monoIA placeholders and
    # still log a handful of bogus non-code addresses from the missing data;
    # every other mode/path is expected to be dispatch-miss free now.
    if misses and not substitute and letter in ("M", "m", "H"):
        warnings.append(f"missing-resource dispatch misses x{misses}")
    elif misses:
        fails.append(f"dispatch miss x{misses}")

    snap = d / "work" / "timeout.bmp"
    if not snap.is_file():
        snap = d / "work" / "exit.bmp"
    stats = bmp_stats(snap)
    need(stats is not None, "no BMP snapshot produced")
    if stats:
        w, h, ncolors, nonblack = stats
        need(w == ew and h == eh, f"snapshot size {w}x{h} != {ew}x{eh}")
        if letter in ("E", "V"):
            need(ncolors >= mincolors, f"colours {ncolors} < {mincolors}")
            need(nonblack > 0, "snapshot is all black")
        if substitute and letter in ("e", "M", "m", "H"):
            need(ncolors >= 2 and nonblack > 0,
                 f"substituted rendering blank ({ncolors} colours, {nonblack} samples)")
        if substitute and letter == "e":
            need(ncolors >= 8, f"lores EGA colours {ncolors} < 8")
    return {
        "letter": letter, "key": key, "rc": rc, "stats": stats,
        "misses": misses, "fails": fails, "warnings": warnings,
        "int10_line": next((l for l in text.splitlines()
                            if "[INT10] set mode" in l), None),
        "video_line": next((l for l in text.splitlines()
                            if l.startswith("[VIDEO] mode")), None),
    }


def run_invalid(exe: Path, game: Path, letter: str, seconds: int):
    d = ROOT / "work" / "mode_tests" / f"invalid_{ord(letter):02X}"
    make_game_dir(d, game, letter, False)
    env = os.environ.copy()
    env.update({
        "SIMEARTH_TRACE": "1", "SIMEARTH_HEADLESS": "1",
        "SIMEARTH_WATCHDOG": str(seconds),
    })
    log = ROOT / "work" / "mode_tests" / f"log_invalid_{ord(letter):02X}.log"
    with open(log, "wb") as lf:
        rc = subprocess.call([str(exe), "--game-dir", str(d)],
                             cwd=str(d), stdout=lf, stderr=subprocess.STDOUT,
                             env=env)
    text = read_log(log)
    # The guest prints the bad-display message and exits via DOS with code 1;
    # main.c now propagates the DOS exit code to the host process.
    ok = ("Bad 'Display Mode' in configuration file" in text and rc == 1)
    return ok, rc


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=str(ROOT / "build" / "simearth_recomp.exe"))
    ap.add_argument("--game-dir", default=os.environ.get("SIMEARTH_DIR", DEFAULT_GAME))
    ap.add_argument("--seconds", type=int, default=2)
    ap.add_argument("--substitute", action="store_true",
                    help="copy hcegaIA.* to the mode's expected IA filename")
    ap.add_argument("--only", help="comma-separated letters to run")
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args()
    exe = Path(args.exe)
    game = Path(args.game_dir)
    if not exe.is_file():
        raise SystemExit(f"missing executable: {exe}")
    if not (game / "SIMEARTH.EXE").is_file():
        raise SystemExit(f"missing game files in: {game}")
    letters = [c.strip() for c in args.only.split(",")] if args.only else None

    failures = 0
    cases = [c for c in CASES if letters is None or c[0] in letters]
    for letter, key in cases:
        r = run_case(exe, game, letter, key, args.substitute,
                     args.seconds, args.verbose)
        status = "PASS" if not r["fails"] else "FAIL"
        if r["fails"]:
            failures += len(r["fails"])
        stats = r["stats"]
        stat_s = f"{stats[0]}x{stats[1]} colors={stats[2]} nonblack={stats[3]}" if stats else "no snapshot"
        print(f"{status} {letter} ({key}): rc={r['rc']} {stat_s}"
              + (f" [{' ; '.join(r['warnings'])}]" if r["warnings"] else ""))
        for f in r["fails"]:
            print(f"  FAIL: {f}")

    # Invalid config letters: this build's parser rejects CGA 'C' and 'L'.
    if letters is None or "C" in letters or "L" in letters:
        for letter in ("C", "L"):
            if letters is not None and letter not in letters:
                continue
            ok, rc = run_invalid(exe, game, letter, args.seconds)
            print(("PASS" if ok else "FAIL")
                  + f" {letter} (invalid): rc={rc} expected Bad Display Mode")
            if not ok:
                failures += 1
    if failures:
        print(f"mode_test: {failures} failure(s)")
        return 1
    print("mode_test: OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
