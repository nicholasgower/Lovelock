#!/usr/bin/env python3
"""End-to-end check for the shipped Lovelock setup/play bootstrap.

Uses a staged release folder (the directory containing Lovelock.exe or
Lovelock and payload/) and a user-supplied SimEarth DOS folder.  Verifies:

  * a lowercase-only SimEarth dump is accepted and copied as uppercase;
  * --prepare builds under a data path containing spaces;
  * a second --prepare prints "progress 1 Already built";
  * build-only scratch/cache/PDB output is removed after prepare and rebuild;
  * a missing required file reports "wrong-input game ...";
  * --play starts the built program headlessly and writes only under data.

Requires the game files; not part of hosted game-free CI.
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REQUIRED = [
    "SIMEARTH.EXE", "GR.OVL", "GLOBE.OVL", "MAP.OVL", "SIM.OVL",
    "SHARED.DAT", "SHARED.NDX", "HCEGAIA.DAT", "HCEGAIA.NDX",
    "SIMEARTH.CFG",
]
ALLOWED_SUFFIXES = (".ovl", ".dat", ".ndx", ".win", ".cfg")


def make_lower_copy(src: Path, dst: Path, omit: str | None = None) -> None:
    if dst.exists():
        shutil.rmtree(dst)
    dst.mkdir(parents=True)
    for p in sorted(src.iterdir()):
        if not p.is_file():
            continue
        low = p.name.lower()
        if low == "simearth.exe" or low.endswith(ALLOWED_SUFFIXES):
            if omit and low == omit.lower():
                continue
            shutil.copy2(p, dst / low)


def run(cmd, **kw):
    print("+", " ".join(str(c) for c in cmd[:1]), "...", flush=True)
    r = subprocess.run([str(c) for c in cmd], stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT, text=True, **kw)
    return r


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--stage", required=True, help="staged release folder")
    ap.add_argument("--game-dir", required=True, help="user SimEarth DOS folder")
    ap.add_argument("--work", default=str(ROOT / "work" / "builder_test"))
    ap.add_argument("--skip-play", action="store_true")
    ap.add_argument("--old-stage", help="unpacked older release: also test upgrading from it")
    args = ap.parse_args()

    stage = Path(args.stage).resolve()
    game_src = Path(args.game_dir).resolve()
    work = Path(args.work).resolve()
    if not stage.is_dir():
        print(f"stage not found: {stage}")
        return 2
    if not game_src.is_dir():
        print(f"game dir not found: {game_src}")
        return 2
    exe = stage / ("Lovelock.exe" if os.name == "nt" else "Lovelock")
    if not exe.is_file():
        print(f"bootstrap not found: {exe}")
        return 2
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    lower = work / "lower case game"
    data = work / "data with spaces"
    make_lower_copy(game_src, lower)

    checks = 0

    def ok(cond: bool, label: str, detail: str = "") -> None:
        nonlocal checks
        checks += 1
        if not cond:
            raise SystemExit(f"FAIL {label}: {detail}")

    r = run([exe, "--prepare", f"--game={lower}", f"--data={data}"])
    ok(r.returncode == 0, "lowercase prepare exit", r.stdout[-2000:])
    ok("progress 1 Built Lovelock" in r.stdout, "lowercase prepare progress", r.stdout[-1000:])
    ready = data / "build" / "ready.json"
    ok(ready.is_file(), "ready.json exists")
    built = data / "build" / ("Lovelock.exe" if os.name == "nt" else "Lovelock")
    ok(built.is_file() and built.stat().st_size > 0, "built program exists")
    for name in REQUIRED:
        p = data / "build" / "game" / name
        ok(p.is_file() and p.stat().st_size > 0, f"normalised game file {name}")
    game_names = os.listdir(data / "build" / "game")
    ok(all(n == n.upper() for n in game_names), "copied game files normalised to uppercase",
       str(sorted(game_names)))

    def check_build_cleaned(label: str) -> None:
        bdir = data / "build"
        for name in ("src", ".cache", "tmp", "lift_report.txt"):
            ok(not (bdir / name).exists(), f"{label}: scratch {name} removed")
        pdbs = list(bdir.rglob("*.pdb"))
        ok(not pdbs, f"{label}: no pdb files left", str(pdbs[:3]))
        total = sum(p.stat().st_size for p in bdir.rglob("*") if p.is_file())
        ok(total < 64 * 1024 * 1024, f"{label}: build dir compact", f"{total} bytes")

    check_build_cleaned("fresh prepare")

    r = run([exe, "--prepare", f"--game={lower}", f"--data={data}"])
    ok(r.returncode == 0 and "progress 1 Already built" in r.stdout,
       "already built", r.stdout[-1000:])

    # Rebuild from the kept copy without selecting the original folder again
    # (the launcher does this after an update).
    ready.unlink()
    r = run([exe, "--prepare", f"--data={data}"])
    ok(r.returncode == 0 and "progress 1 Built Lovelock" in r.stdout,
       "kept-copy rebuild", r.stdout[-1500:])
    check_build_cleaned("kept-copy rebuild")

    bad_game = work / "missing game"
    bad_data = work / "missing data"
    make_lower_copy(game_src, bad_game, omit="gr.ovl")
    r = run([exe, "--prepare", f"--game={bad_game}", f"--data={bad_data}"])
    ok(r.returncode != 0 and "wrong-input game" in r.stdout,
       "wrong-input missing file", r.stdout[-1000:])

    if not args.skip_play:
        env = dict(os.environ)
        env.update({
            "SIMEARTH_HEADLESS": "1",
            "SIMEARTH_WATCHDOG": "1",
            "SDL_VIDEODRIVER": "dummy",
            "SDL_AUDIODRIVER": "dummy",
        })
        r = run([exe, "--play", str(data / "build"), f"--data={data}"], env=env)
        ok(r.returncode == 3, "headless play watchdog exit", r.stdout[-1500:])
        ok("booting recompiled SimEarth" in r.stdout, "built program booted", r.stdout[-1500:])
        ok((data / "work" / "timeout.bmp").is_file(), "headless snapshot under data")
        ok((data / "logs" / "lovelock.log").is_file(), "run log under data")
        ok(not any((stage / "work").glob("*")) if (stage / "work").is_dir() else True,
           "no work files written into install")

    if args.old_stage:
        up = work / "upgraded data"
        r = run([Path(args.old_stage).resolve() / exe.name, "--prepare", f"--game={lower}",
                 f"--data={up}"])
        ok(r.returncode == 0 and "progress 1 Built Lovelock" in r.stdout,
           "older release builds", r.stdout[-1500:])
        old_marker = (up / "build" / "ready.json").read_text()
        save = up / "mine.pla"
        save.write_bytes(b"a save")
        old_program = (up / "build" / built.name).read_bytes()
        r = run([exe, "--play", str(up / "build"), f"--data={up}"])
        ok(r.returncode == 1 and "Run setup again" in r.stdout, "old build is not started",
           f"{r.returncode} {r.stdout[-800:]}")
        env = {k: v for k, v in os.environ.items() if not k.startswith(("SIMEARTH_", "SDL_"))}
        env.update({"SDL_VIDEODRIVER": "dummy", "SDL_AUDIODRIVER": "dummy",
                    "SIMEARTH_HEADLESS": "1", "SIMEARTH_WATCHDOG": "1",
                    "LOVELOCK_BUILDER_CONFIG": str(work / "upgrade.ini"),
                    "LOVELOCK_BUILDER_UI_SCRIPT": ";".join([
                        f"dump-state:{work / 'u0.txt'}", "click:96:370", "wait-idle",
                        f"dump-state:{work / 'u1.txt'}", "click:268:370", "wait-job", "wait-idle",
                        f"dump-state:{work / 'u2.txt'}", "quit"])})
        r = run([exe, "--gui", f"--data={up}"], env=env)
        states = [(work / f"u{i}.txt").read_text(errors="replace") for i in range(3)]
        ok("play_enabled=0" in states[0] and "build_enabled=1" in states[0] and
           "status=Lovelock was updated. Press Build." in states[0],
           "window asks for a new build", states[0][:900])
        ok("job_result=0" in states[1] and "play_enabled=1" in states[1],
           "window rebuilds from the kept copy", states[1][-1500:])
        ok("play_exit=3" in states[2], "window starts the new build", states[2][:900])
        ok((up / "build" / "ready.json").read_text() != old_marker and
           (up / "build" / built.name).read_bytes() != old_program, "program was replaced")
        ok(save.read_bytes() == b"a save", "save kept")

    print(f"builder_test OK: {checks} checks")
    return 0


if __name__ == "__main__":
    sys.exit(main())
