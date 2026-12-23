#!/usr/bin/env python3
"""Headless crash-window/report regression tests for Lovelock.

Runs the executable with SIMEARTH_HEADLESS=1 and the test-only fault-injection
hook SIMEARTH_CRASH_TEST to exercise synthetic host faults, fatal guest exits,
fatal runtime validation failures, the recursion guard and report formatting.
No visible window or desktop input is used.

Run:
    py -3.14 tools/crash_report_test.py
    py -3.14 tools/crash_report_test.py --exe build\\sdl\\Lovelock.exe
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path
import test_settings  # noqa: F401  (keeps the player's settings out)

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_GAME = os.environ.get(
    "SIMEARTH_DIR",
    r"C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth")


def decode(raw: bytes) -> str:
    if raw[:2] == b"\xff\xfe":
        return raw.decode("utf-16-le", errors="ignore")
    try:
        return raw.decode("utf-8")
    except UnicodeDecodeError:
        return raw.decode("latin-1", "replace")


class Suite:
    def __init__(self, exe: Path, game: Path, verbose: bool = False):
        self.exe = exe
        self.game = game
        self.verbose = verbose
        self.work = ROOT / "work" / "crash_report_test"
        self.failures = 0
        self.cases = 0
        if self.work.exists():
            shutil.rmtree(self.work)
        self.work.mkdir(parents=True)

    def check(self, name: str, fails: list[str], note: str = "") -> None:
        self.cases += 1
        if fails:
            self.failures += len(fails)
            print(f"FAIL {name}" + (f": {note}" if note else ""))
            for f in fails:
                print(f"  - {f}")
        else:
            print(f"PASS {name}" + (f": {note}" if note else ""))

    def run(self, name: str, crash_test: str | None,
            extra_args: list[str] | None = None,
            seconds: int = 8, timeout: float = 25.0) -> dict:
        case = self.work / name
        if case.exists():
            shutil.rmtree(case)
        run_dir = case / "run"
        (run_dir / "work").mkdir(parents=True)
        env = os.environ.copy()
        for k in list(env):
            if k.upper().startswith("SIMEARTH_") or k.upper().startswith("SDL_"):
                env.pop(k, None)
        env.update({
            "SIMEARTH_HEADLESS": "1",
            "SIMEARTH_TRACE": "1",
            "SIMEARTH_WATCHDOG": str(seconds),
            "SIMEARTH_PREFS": str(run_dir / "host.ini"),
            "SIMEARTH_DIR": str(self.game),
        })
        if crash_test is not None:
            env["SIMEARTH_CRASH_TEST"] = crash_test
        args = [str(self.exe), "--game-dir", str(self.game)]
        if extra_args:
            args += extra_args
        log_path = run_dir / "run.log"
        t0 = time.time()
        with open(log_path, "wb") as lf:
            try:
                rc = subprocess.run(args, cwd=str(run_dir), stdout=lf,
                                    stderr=subprocess.STDOUT, env=env,
                                    timeout=timeout).returncode
            except subprocess.TimeoutExpired:
                rc = "TIMEOUT"
        elapsed = time.time() - t0
        log = decode(log_path.read_bytes())
        report_path = run_dir / "work" / "crash_report.txt"
        report = report_path.read_bytes() if report_path.is_file() else b""
        if self.verbose:
            print(f"  {name}: rc={rc} elapsed={elapsed:.2f}s log={log_path}")
        return {"rc": rc, "log": log, "report": report,
                "report_path": report_path, "elapsed": elapsed,
                "run": run_dir}

    def expect(self, name: str, crash_test: str | None, rc, kind: str,
               summary_needles: list[str], log_needles: list[str],
               report_needles: list[str] | None = None,
               extra_args: list[str] | None = None,
               expect_report: bool = True, seconds: int = 8) -> dict:
        r = self.run(name, crash_test, extra_args=extra_args, seconds=seconds)
        fails: list[str] = []
        if r["rc"] != rc:
            fails.append(f"exit code {r['rc']} != expected {rc}")
        for needle in log_needles:
            if needle not in r["log"]:
                fails.append(f"log missing {needle!r}")
        if expect_report:
            if not r["report_path"].is_file():
                fails.append("work/crash_report.txt not written")
            text = decode(r["report"])
            for needle in [
                "Lovelock crash report",
                f"Kind: {kind}",
                "Platform: ",
                "Version: ",
                "Time: ",
                "Exit code:",
                "Report metadata:",
                "report_file=work/crash_report.txt",
                "privacy=host metadata and console output only",
                "Settings:",
                "----- BEGIN CONSOLE OUTPUT -----",
                "----- END CONSOLE OUTPUT -----",
            ]:
                if needle not in text:
                    fails.append(f"report missing {needle!r}")
            if f"Kind: {kind}" not in text:
                fails.append(f"report kind mismatch (wanted {kind})")
            for needle in summary_needles:
                if not any(alt in text for alt in needle.split("|")):
                    fails.append(f"report summary/output missing {needle!r}")
            if "Platform: unknown" in text:
                fails.append("report platform was unknown")
            for needle in report_needles or []:
                if not any(alt in text for alt in needle.split("|")):
                    fails.append(f"report missing {needle!r}")
            if len(r["report"]) > 140_000:
                fails.append(f"report unexpectedly large ({len(r['report'])} bytes)")
        else:
            if r["report_path"].is_file():
                fails.append("unexpected work/crash_report.txt written")
        self.check(name, fails, f"rc={r['rc']} elapsed={r['elapsed']:.2f}s")
        return r

    def run_all(self) -> int:
        # Host faults caught by SEH (MSVC) / signal handlers (POSIX).
        self.expect(
            "host_segv", "segv", 139, "host-fault",
            ["Summary: Access violation|Summary: Segmentation fault",
             "Detail: exception=|Detail: signal="],
            ["booting recompiled SimEarth",
             "lifted entry aborted by host fault",
             "[CRASH] host-fault:",
             "report written to work/crash_report.txt"],
            ["console_capture_bytes=", "console_truncated=no",
             "booting recompiled SimEarth"])
        self.expect(
            "host_recursion", "recursion", 139, "host-fault",
            ["Summary: Access violation|Summary: Segmentation fault"],
            ["[CRASH] nested crash ignored (recursion guard)",
             "[CRASH] host-fault:"],
            ["[CRASH] nested crash ignored (recursion guard)"])
        # CRT/POSIX raised signals.
        self.expect(
            "host_abort", "abort", 134, "host-fault",
            ["SIGABRT"], ["[CRASH] host-fault:"])
        self.expect(
            "host_fpe", "fpe", 136, "host-fault",
            ["SIGFPE"], ["[CRASH] host-fault:"])
        self.expect(
            "host_ill", "ill", 132, "host-fault",
            ["SIGILL"], ["[CRASH] host-fault:"])
        # Fatal guest outcomes (nonzero DOS termination / guest CRT errors).
        self.expect(
            "guest_r6000", "r6000", 255, "guest-runtime",
            ["Guest runtime error R6000 - stack overflow",
             "run-time error R6000 - stack overflow"],
            ["run-time error R6000 - stack overflow",
             "lifted program terminated via DOS exit code 255",
             "[CRASH] guest-runtime:"])
        self.expect(
            "guest_r6001", "r6001", 255, "guest-runtime",
            ["Guest runtime error R6001 - null pointer assignment",
             "run-time error R6001 - null pointer assignment"],
            ["run-time error R6001 - null pointer assignment",
             "[CRASH] guest-runtime:"])
        self.expect(
            "guest_exit_9", "guest_exit:9", 9, "guest-exit",
            ["Guest terminated with DOS exit code 9"],
            ["synthetic guest DOS exit 9",
             "lifted program terminated via DOS exit code 9",
             "[CRASH] guest-exit:"])
        # Fatal runtime validation failure after successful pre-boot validation.
        r = self.expect(
            "fatal_validation_hook", "fatal_validation", 1, "runtime-validation",
            ["Synthetic fatal runtime validation failure",
             "[RES] ERROR: synthetic fatal runtime validation failure"],
            ["[RES] ERROR: synthetic fatal runtime validation failure",
             "[CRASH] runtime-validation:"],
            ["[RES] ERROR: synthetic fatal runtime validation failure"])
        if "booting recompiled SimEarth" in r["log"]:
            self.check("fatal_validation_no_boot",
                       ["guest boot started despite fatal validation failure"])
        else:
            self.check("fatal_validation_no_boot", [], "no guest boot")
        # Real pre-boot validation failure (missing --exe image) still writes a
        # report, keeps exit 1 and prints the original console error.
        self.expect(
            "real_load_validation_failure", None, 1, "runtime-validation",
            ["Failed to load SIMEARTH.EXE image", "cannot open"],
            ["cannot open", "[CRASH] runtime-validation:"],
            ["cannot open"],
            extra_args=["--exe", str(self.work / "no_such_file.exe")])
        # Normal watchdog exit is not a crash and must not write a report.
        self.expect(
            "no_crash_on_watchdog", None, 3, "unused",
            [], ["[watchdog]", "booting recompiled SimEarth"],
            expect_report=False, seconds=1)
        return 1 if self.failures else 0


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=str(ROOT / "build" / "Lovelock.exe"))
    ap.add_argument("--game-dir", default=DEFAULT_GAME)
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args()
    game = Path(args.game_dir)
    if not game.is_dir():
        print(f"crash_report_test: game dir not found: {game}", file=sys.stderr)
        return 2
    exe = Path(args.exe)
    if not exe.is_file():
        print(f"crash_report_test: exe not found: {exe}", file=sys.stderr)
        return 2
    suite = Suite(exe, game, args.verbose)
    rc = suite.run_all()
    if rc:
        print(f"crash_report_test: {suite.failures} failure(s) / {suite.cases} cases")
        return 1
    print(f"crash_report_test: OK ({suite.cases} cases)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
