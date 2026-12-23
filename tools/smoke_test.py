#!/usr/bin/env python3
"""Scripted headless smoke test for Lovelock.

Runs the built native executable with a short scripted input sequence (Enter to
leave the splash screen, then a mouse click on a map category), captures a
snapshot, and checks that:
  * the DOS/BIOS overlay boot path reached video mode 10h and overlay loads,
  * no dispatch misses, unhandled DOS/BIOS/mouse services or ports occurred,
  * no runtime stack-overflow/abort message was printed,
  * a non-trivial EGA image reached the framebuffer snapshot.

The process is expected to exit via the watchdog (exit code 3) because a game
window stays alive until the host closes it.
"""
from __future__ import annotations

import argparse
import os
import re
import struct
import subprocess
import sys
from pathlib import Path
import test_settings  # noqa: F401  (keeps the player's settings out)

ROOT = Path(__file__).resolve().parent.parent


def bmp_stats(path: Path):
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
    step = max(1, w // 80)
    for y in range(0, h, max(1, h // 60)):
        row = off + (h - 1 - y) * stride
        for x in range(0, w, step):
            i = row + x * 3
            b, g, r = raw[i], raw[i + 1], raw[i + 2]
            colors.add((r, g, b))
            if r or g or b:
                nonblack += 1
    return (w, h, len(colors), nonblack)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=str(ROOT / "build" / "Lovelock.exe"))
    ap.add_argument("--game-dir", default=os.environ.get(
        "SIMEARTH_DIR",
        r"C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth"))
    ap.add_argument("--seconds", type=int, default=4)
    args = ap.parse_args()

    work = ROOT / "work"
    work.mkdir(exist_ok=True)
    log_path = work / "smoke.log"
    for old in (work / "timeout.bmp", work / "exit.bmp"):
        try:
            old.unlink()
        except FileNotFoundError:
            pass
    env = os.environ.copy()
    env.update({
        "SIMEARTH_DIR": args.game_dir,
        "SIMEARTH_TRACE": "1",
        "SIMEARTH_HEADLESS": "1",
        "SIMEARTH_WATCHDOG": str(args.seconds),
        "SIMEARTH_KEYS": "1c0d",
        "SIMEARTH_KEY_PERIOD": "400",
        # Click a real view-mode icon (bottom toolbar, Hydrosphere group)
        # rather than the non-interactive category caption text.
        "SIMEARTH_MOUSE_SCRIPT": "0:320:175:0;2350:190:300:0;2500:190:300:1;2650:190:300:0",
        "SIMEARTH_SNAP_MS": "1000",
    })
    with open(log_path, "wb") as lf:
        rc = subprocess.call([args.exe, "--game-dir", args.game_dir],
                             cwd=str(ROOT), stdout=lf, stderr=subprocess.STDOUT,
                             env=env)
    raw = log_path.read_bytes()
    text = raw.decode("utf-16-le", errors="ignore") if raw[:2] == b"\xff\xfe" else raw.decode(
        "utf-8", errors="replace")
    # PowerShell-less runs write UTF-8/ANSI; accept either.
    if "booting recompiled SimEarth" not in text:
        text = raw.decode("latin-1", errors="replace")

    failures = []
    def need(cond, msg):
        if not cond:
            failures.append(msg)

    need(rc in (0, 3), f"unexpected exit code {rc}")
    need("booting recompiled SimEarth" in text, "missing boot banner")
    need("[VIDEO] mode 10" in text, "did not set EGA mode 10h")
    need("[OVL] load 0" in text, "overlay 0 was never loaded")
    # Default sound system upgrades original Sound Mode I to AdLib/OPL2.
    need(("[CFG] sound mode I -> A" in text and
          "[disp] 22C9:0596 -> (resident)" in text and
          "[AUDIO] ports: adlib=" in text),
         "default AdLib/OPL2 sound driver did not initialize")
    need("[INPUT] key 1C0D" in text, "scripted Enter key was not delivered")
    need("[IRQ09] make scan=1C ascii=0D vec=1692:071A" in text,
         "scripted Enter did not invoke guest INT 09h hook")
    need("[IRQ] " in text and "unbalanced=0" in text and "eoi_auto=0" in text,
         "IRQ summary missing guest-handler stack/EOI consistency")
    need("[INPUT] mouse 190,300 buttons=1" in text,
         "scripted mouse click on view icon was not delivered")
    need("run-time error" not in text and "stack overflow" not in text,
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
    ]:
        hits = re.findall(pat, text)
        need(not hits, f"{label} x{len(hits)}")

    import time as _time
    snap = work / "timeout.bmp"
    for _ in range(20):
        if snap.is_file():
            break
        _time.sleep(0.05)
    if not snap.is_file():
        snap = work / "exit.bmp"
    stats = bmp_stats(snap) if snap.is_file() else None
    need(stats is not None, "no BMP snapshot produced")
    if stats:
        w, h, ncolors, nonblack = stats
        need(w == 640 and h == 350, f"unexpected snapshot size {w}x{h}")
        need(ncolors >= 8, f"suspiciously few colours in snapshot ({ncolors})")

    print(f"exe={args.exe} exit={rc}")
    print(f"log={log_path} ({len(text)} chars)")
    if stats:
        print(f"snapshot={snap.name} {stats[0]}x{stats[1]} colours={stats[2]} nonblack_samples={stats[3]}")
    if failures:
        for f in failures:
            print("FAIL:", f)
        return 1
    print("SMOKE OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
