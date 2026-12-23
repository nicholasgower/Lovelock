#!/usr/bin/env python3
"""Repeatable headless CPU benchmark, and a byte-for-byte check between builds.

Each run plays a scripted New Planet game under the runtime's virtual clock
(SIMEARTH_VCLOCK_NS), so every build executes the same guest work no matter how
fast it is.  CPU time is then the cost of that work, and the final guest memory
and picture must match between builds that only differ in speed.

    py -3.14 tools/perf_bench.py --game-dir DIR --exe build/Lovelock.exe
    py -3.14 tools/perf_bench.py --game-dir DIR --exe old.exe --exe new.exe --check

See docs/PERFORMANCE.md.  Nothing here opens a window.
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

import playtest as pt
import test_settings  # noqa: F401  (keeps the player's settings out)

ROOT = Path(__file__).resolve().parent.parent
# Guest stack inside the dump: contents below the live SP are leftovers of
# finished calls, so a host replacement of a guest helper may change them.
STACK = (0x51690 + 0xD340, 0x51690 + 0xE640)


def child_cpu_seconds(p: subprocess.Popen) -> float:
    """CPU time of a finished child; steadier than wall time on a busy PC."""
    if os.name != "nt":
        import resource
        total = sum(resource.getrusage(resource.RUSAGE_CHILDREN)[:2])
        used, child_cpu_seconds.seen = total - child_cpu_seconds.seen, total
        return used
    import ctypes
    t = [ctypes.c_uint64() for _ in range(4)]
    ctypes.windll.kernel32.GetProcessTimes(ctypes.c_void_p(int(p._handle)),
                                           *[ctypes.byref(x) for x in t])
    return (t[2].value + t[3].value) / 1e7


child_cpu_seconds.seen = 0.0


def scenario_env(speed: str) -> dict[str, str]:
    keys = [(1200, pt.KEY_ENTER), (2400, pt.KEY_ENTER)]
    keys += [(ms, pt.KEY_ENTER) for ms in range(16000, 200000, 1000)]
    mouse = pt.new_world_flow_mouse(pause_ms=None)
    mouse.extend(pt.slow_drag_events(12500, *pt.SPEED_TITLE,
                                     *pt.SPEED_ITEMS[speed]))
    mouse.append("13900:600:340:0")
    return {"SIMEARTH_KEY_SCRIPT": pt.keys_script(keys),
            "SIMEARTH_MOUSE_SCRIPT": pt.mouse_script(mouse)}


def run_once(exe: Path, game_dir: str, speed: str, end_ms: int, step_ns: int,
             enter_poll: int, out: Path, timeout: int) -> tuple[float, bytes, bytes, str]:
    if out.exists():
        shutil.rmtree(out)
    (out / "work").mkdir(parents=True)
    env = {k: v for k, v in os.environ.items() if not k.startswith("SIMEARTH_")}
    env.update(scenario_env(speed))
    env.update({"SIMEARTH_HEADLESS": "1", "SIMEARTH_MEMDUMP": "1",
                "SIMEARTH_PREFS": str(out / "host.ini"),
                "SIMEARTH_ENTER_POLL": str(enter_poll),
                "SIMEARTH_VCLOCK_NS": str(step_ns),
                "SIMEARTH_VCLOCK_END_MS": str(end_ms)})
    log = out / "run.log"
    with open(log, "wb") as f:
        p = subprocess.Popen([str(exe), "--game-dir", game_dir], cwd=out, env=env,
                             stdout=f, stderr=subprocess.STDOUT)
        try:
            rc = p.wait(timeout)
        except subprocess.TimeoutExpired:
            p.kill()
            raise SystemExit(f"{exe}: still running after {timeout} s")
        cpu = child_cpu_seconds(p)
    mem, shot = out / "work" / "mem.bin", out / "work" / "exit.bmp"
    if rc != 0 or not mem.is_file() or not shot.is_file():
        raise SystemExit(f"{exe}: exit {rc}, see {log}")
    return cpu, mem.read_bytes(), shot.read_bytes(), log.read_text(errors="replace")


def diff_ranges(a: bytes, b: bytes) -> list[tuple[int, int]]:
    """Differing byte ranges outside the guest stack, merged when close."""
    out: list[tuple[int, int]] = []
    for i, (x, y) in enumerate(zip(a, b)):
        if x == y or STACK[0] <= i < STACK[1]:
            continue
        if out and i - out[-1][1] <= 16:
            out[-1] = (out[-1][0], i)
        else:
            out.append((i, i))
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", action="append", type=Path, required=True)
    ap.add_argument("--game-dir", default=os.environ.get("SIMEARTH_DIR"))
    ap.add_argument("--speed", choices=sorted(pt.SPEED_ITEMS), default="uncapped")
    ap.add_argument("--end-ms", type=int, default=40000,
                    help="virtual milliseconds to run (default 40000)")
    ap.add_argument("--step-ns", type=int, default=1000,
                    help="virtual nanoseconds per guest call (default 1000)")
    ap.add_argument("--enter-poll", type=int, default=1,
                    help="guest calls between polls: 1 (default) also matches "
                         "older builds, 16 is what players get")
    ap.add_argument("--repeat", type=int, default=3)
    ap.add_argument("--timeout", type=int, default=600)
    ap.add_argument("--check", action="store_true",
                    help="fail unless every run ends in the same guest state")
    args = ap.parse_args()
    if not args.game_dir:
        ap.error("--game-dir or SIMEARTH_DIR is required")

    first = None
    base = None
    bad = 0
    for n, exe in enumerate(args.exe):
        best = None
        for r in range(args.repeat):
            cpu, mem, shot, _ = run_once(exe.resolve(), args.game_dir, args.speed,
                                          args.end_ms, args.step_ns,
                                          args.enter_poll,
                                          ROOT / "work" / "perf" / str(n), args.timeout)
            best = cpu if best is None else min(best, cpu)
            if first is None:
                first = (mem, shot)
                continue
            ranges = diff_ranges(first[0], mem)
            if ranges or first[1] != shot:
                bad += 1
                print(f"  state differs in run {r + 1}: "
                      f"{len(ranges)} memory range(s) "
                      f"{[f'{a:05X}-{b:05X}' for a, b in ranges[:8]]}, "
                      f"picture {'differs' if first[1] != shot else 'same'}")
        base = base or best
        print(f"{exe}: best {best:.2f} CPU s of {args.repeat} ({base / best:.2f}x)")
    if args.check:
        print("perf_bench: " + ("STATE MISMATCH" if bad else "OK, identical state"))
        return 1 if bad else 0
    return 0


if __name__ == "__main__":
    sys.exit(main())
