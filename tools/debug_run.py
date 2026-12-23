#!/usr/bin/env python3
"""Headless repro runner and artifact collector for Lovelock debugging.

Sets up an isolated ``work/debug/<name>/run`` directory, scrubs inherited
``SIMEARTH_*``/``SDL_*`` variables, forces headless mode + tracing + a bounded
watchdog, runs the built executable, and records the collected artifacts in
``artifacts.json``.  It never writes outside ``work/debug/`` and never touches
the game directory or repository files.

Usage:
  py -3.14 tools/debug_run.py --exe build/Lovelock.exe --game-dir <dir> \
      --name smoke --seconds 2
  py -3.14 tools/debug_run.py --name globe --seconds 22 \
      --mouse "13000:583:306:0;13100:583:306:1;..." --memdump
  py -3.14 tools/debug_run.py --selftest

Exit status: 0 = run completed and artifacts were collected, 2 = setup error.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TOOLS = Path(__file__).resolve().parent
if str(TOOLS) not in sys.path:
    sys.path.insert(0, str(TOOLS))
from crash_triage import decode_log  # noqa: E402
import test_settings  # noqa: F401  (keeps the player's settings out)

DEFAULT_EXE = ROOT / "build" / "Lovelock.exe"
DEFAULT_GAME = os.environ.get(
    "SIMEARTH_DIR",
    r"C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth")
PROTECTED_ENV = {
    "SIMEARTH_HEADLESS", "SIMEARTH_TRACE", "SIMEARTH_WATCHDOG",
    "SDL_VIDEODRIVER", "SDL_AUDIODRIVER",
}


def sanitize_name(name: str) -> str:
    clean = re.sub(r"[^A-Za-z0-9._-]+", "_", name.strip())
    clean = clean.strip("._-")
    if not clean:
        raise ValueError("debug run name must contain a letter or digit")
    return clean


def scrub_env(env: dict[str, str]) -> dict[str, str]:
    out = {}
    for key, value in env.items():
        upper = key.upper()
        if upper.startswith("SIMEARTH_") or upper.startswith("SDL_"):
            continue
        out[key] = value
    return out


def build_env(base: dict[str, str], seconds: int, time_scale: int | None,
              keys: str | None, mouse: str | None, snaps: str | None,
              snap_ms: str | None, memdump: bool,
              extra: list[str]) -> dict[str, str]:
    env = scrub_env(base)
    env["SIMEARTH_HEADLESS"] = "1"
    env["SIMEARTH_TRACE"] = "1"
    env["SIMEARTH_WATCHDOG"] = str(max(1, int(seconds)))
    if time_scale is not None:
        env["SIMEARTH_TIME_SCALE"] = str(time_scale)
    if keys:
        env["SIMEARTH_KEYS"] = keys
    if mouse:
        env["SIMEARTH_MOUSE_SCRIPT"] = mouse
    if snaps:
        env["SIMEARTH_SNAP_SCRIPT"] = snaps
    if snap_ms:
        env["SIMEARTH_SNAP_MS"] = snap_ms
    if memdump:
        env["SIMEARTH_MEMDUMP"] = "1"
    for item in extra:
        if "=" not in item:
            raise ValueError(f"--env expects KEY=VALUE, got {item!r}")
        key, value = item.split("=", 1)
        key = key.strip()
        if not key or not re.match(r"^[A-Za-z_][A-Za-z0-9_]*$", key):
            raise ValueError(f"invalid --env key {key!r}")
        if key.upper() in PROTECTED_ENV or key.upper().startswith("SDL_"):
            raise ValueError(f"--env cannot override protected variable {key}")
        env[key] = value
    return env


def classify_artifacts(run_dir: Path) -> dict:
    files = sorted(p for p in run_dir.rglob("*") if p.is_file())
    result = {
        "log": None,
        "crash_report": None,
        "dispatch_misses": None,
        "snapshots": [],
        "dumps": [],
        "files": [],
    }
    for p in files:
        rel = p.relative_to(run_dir).as_posix()
        name = p.name.lower()
        if name == "artifacts.json":
            continue
        size = p.stat().st_size
        result["files"].append({"path": rel, "bytes": size})
        low = rel.lower()
        if name.endswith(".log") and result["log"] is None:
            result["log"] = rel
        if name == "crash_report.txt" and result["crash_report"] is None:
            result["crash_report"] = rel
        if name == "dispatch_misses.txt" and result["dispatch_misses"] is None:
            result["dispatch_misses"] = rel
        if name.endswith((".bmp", ".pcx", ".png")):
            result["snapshots"].append(rel)
        if name in ("mem.bin", "dgroup.bin") or name.endswith(".bin"):
            result["dumps"].append(rel)
    return result


def run_debug(args: argparse.Namespace) -> int:
    exe = Path(args.exe)
    if not exe.is_absolute():
        exe = (ROOT / exe) if (ROOT / exe).exists() else Path.cwd() / exe
    if not exe.is_file():
        print(f"debug_run: executable not found: {exe}", file=sys.stderr)
        return 2
    game_dir = Path(args.game_dir)
    if not game_dir.is_dir():
        print(f"debug_run: game directory not found: {game_dir}", file=sys.stderr)
        return 2
    try:
        name = sanitize_name(args.name)
        env = build_env(os.environ, args.seconds, args.time_scale, args.keys,
                        args.mouse, args.snaps, args.snap_ms, args.memdump,
                        args.env)
    except ValueError as exc:
        print(f"debug_run: {exc}", file=sys.stderr)
        return 2

    base = (ROOT / "work" / "debug").resolve()
    run_dir = (base / name / "run").resolve()
    if base not in run_dir.parents:
        print("debug_run: refusing to write outside work/debug", file=sys.stderr)
        return 2
    if run_dir.exists():
        shutil.rmtree(run_dir)
    run_dir.mkdir(parents=True)

    cmd = [str(exe), "--game-dir", str(game_dir)]
    log_path = run_dir / "run.log"
    started = time.monotonic()
    timed_out = False
    try:
        with log_path.open("wb") as logf:
            proc = subprocess.run(cmd, cwd=str(run_dir), env=env,
                                  stdout=logf, stderr=subprocess.STDOUT,
                                  timeout=max(10, args.seconds + 30))
        child_exit = proc.returncode
    except subprocess.TimeoutExpired:
        timed_out = True
        child_exit = None
    elapsed = time.monotonic() - started

    artifacts = classify_artifacts(run_dir)
    info = {
        "name": name,
        "command": cmd,
        "cwd": str(run_dir),
        "seconds": args.seconds,
        "elapsed_seconds": round(elapsed, 3),
        "child_exit": child_exit,
        "timed_out": timed_out,
        "env": {k: v for k, v in sorted(env.items())
                if k.startswith("SIMEARTH_")},
        "artifacts": artifacts,
    }
    (run_dir / "artifacts.json").write_text(json.dumps(info, indent=2) + "\n",
                                            encoding="utf-8")
    print(f"debug_run: name={name} child_exit={child_exit} "
          f"elapsed={elapsed:.1f}s{' TIMEOUT' if timed_out else ''}")
    print(f"  run_dir={run_dir}")
    print(f"  log={artifacts['log'] or '(missing)'}")
    if artifacts["crash_report"]:
        print(f"  crash_report={artifacts['crash_report']}")
    if artifacts["dispatch_misses"]:
        print(f"  dispatch_misses={artifacts['dispatch_misses']}")
    print(f"  files={len(artifacts['files'])} "
          f"snapshots={len(artifacts['snapshots'])} dumps={len(artifacts['dumps'])}")
    return 0


def selftest() -> int:
    import tempfile
    failures = 0
    checks = 0

    def need(cond: bool, msg: str) -> None:
        nonlocal failures, checks
        checks += 1
        if not cond:
            failures += 1
            print(f"FAIL selftest: {msg}")

    need(sanitize_name("my run/1") == "my_run_1", "sanitize name")
    try:
        sanitize_name("...")
        need(False, "empty name should fail")
    except ValueError:
        need(True, "empty name rejected")

    base = {"PATH": "x", "SIMEARTH_HEADLESS": "0", "SDL_VIDEODRIVER": "windows",
            "KEEP": "1"}
    env = build_env(base, 5, 8, "1c0d", "100:1:2:0", "100:x", None, True,
                    ["EXTRA=yes"])
    need(env["SIMEARTH_HEADLESS"] == "1", "forces headless")
    need(env["SIMEARTH_TRACE"] == "1", "forces trace")
    need(env["SIMEARTH_WATCHDOG"] == "5", "forces watchdog")
    need(env["SIMEARTH_TIME_SCALE"] == "8", "time scale")
    need(env["SIMEARTH_KEYS"] == "1c0d", "keys script")
    need(env["SIMEARTH_MEMDUMP"] == "1", "memdump")
    need(env["KEEP"] == "1" and "SDL_VIDEODRIVER" not in env, "scrubs inherited env")
    try:
        build_env(base, 5, None, None, None, None, None, False,
                  ["SIMEARTH_HEADLESS=0"])
        need(False, "protected env should fail")
    except ValueError:
        need(True, "protected env rejected")

    with tempfile.TemporaryDirectory() as td:
        root = Path(td)
        (root / "work").mkdir()
        (root / "run.log").write_text("[watchdog] 2s elapsed\n", encoding="utf-8")
        (root / "work" / "crash_report.txt").write_text("Kind: host_fault\n", encoding="utf-8")
        (root / "work" / "dispatch_misses.txt").write_text("5 2C8A0\n", encoding="utf-8")
        (root / "work" / "snap_a.bmp").write_bytes(b"BM")
        (root / "work" / "mem.bin").write_bytes(b"x")
        (root / "artifacts.json").write_text("{}", encoding="utf-8")
        got = classify_artifacts(root)
        need(got["log"] == "run.log", "find log")
        need(got["crash_report"] == "work/crash_report.txt", "find report")
        need(got["dispatch_misses"] == "work/dispatch_misses.txt", "find misses")
        need("work/snap_a.bmp" in got["snapshots"], "find snapshot")
        need("work/mem.bin" in got["dumps"], "find dump")
        need(all(f["path"] != "artifacts.json" for f in got["files"]), "skip artifacts.json")

    need(decode_log("R6000".encode("utf-16-le")).startswith("R6000"), "UTF-16 log decode")
    print(f"debug_run selftest: {'OK' if failures == 0 else 'FAILED'} "
          f"({checks - failures}/{checks})")
    return 1 if failures else 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", default=str(DEFAULT_EXE), help="Lovelock executable")
    ap.add_argument("--game-dir", default=DEFAULT_GAME, help="SimEarth game directory")
    ap.add_argument("--name", default="run", help="artifact folder under work/debug/")
    ap.add_argument("--seconds", type=int, default=22, help="watchdog seconds")
    ap.add_argument("--time-scale", type=int, help="SIMEARTH_TIME_SCALE (1..32)")
    ap.add_argument("--keys", help="SIMEARTH_KEYS script")
    ap.add_argument("--mouse", help="SIMEARTH_MOUSE_SCRIPT")
    ap.add_argument("--snaps", help="SIMEARTH_SNAP_SCRIPT")
    ap.add_argument("--snap-ms", help="SIMEARTH_SNAP_MS")
    ap.add_argument("--memdump", action="store_true", help="set SIMEARTH_MEMDUMP=1")
    ap.add_argument("--env", action="append", default=[], metavar="KEY=VALUE",
                    help="extra environment variable (repeatable)")
    ap.add_argument("--selftest", action="store_true", help="run embedded checks")
    args = ap.parse_args(argv)
    if args.selftest:
        return selftest()
    if args.time_scale is not None and not (1 <= args.time_scale <= 32):
        print("debug_run: --time-scale must be 1..32", file=sys.stderr)
        return 2
    return run_debug(args)


if __name__ == "__main__":
    raise SystemExit(main())
