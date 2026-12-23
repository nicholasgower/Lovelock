#!/usr/bin/env python3
"""Focused checks for the opt-in Phase 6.1 enhancement/hook layer.

Game-free CLI/prefs/help checks always run.  When the user-supplied game files
are present, scripted headless boots verify:
  * default off is silent (no [ENH] lines) and boots/snapshots normally;
  * --enhance guest-trace / SIMEARTH_ENHANCE=guest-trace emits named
    guest-function diagnostics and generic hook-fire telemetry;
  * --enhance mute-focus enables the feature cleanly (focus behavior itself is
    covered game-free in tools/runtime_selftest.c);
  * CLI > SIMEARTH_ENHANCE > host prefs precedence and --no-enhance;
  * SIMEARTH_ENHANCE_GUEST selects curated symbols from generated metadata and
    rejects unknown names before boot;
  * bad CLI/prefs/env enhancement specs exit nonzero before booting.

Run:
    py -3.14 tools/enhancements_test.py
    py -3.14 tools/enhancements_test.py --verbose
"""
from __future__ import annotations

import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

import test_clock
import test_settings  # noqa: F401  (keeps the player's settings out)

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_GAME = os.environ.get(
    "SIMEARTH_DIR",
    r"C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth")

BAD_LOG_PATTERNS = [
    (r"\[disp\]\s+(?:ovl\d+\s+)?MISS", "dispatch miss"),
    (r"\[DOS\] unhandled INT 21h", "unhandled INT 21h"),
    (r"\[INT10\] unhandled", "unhandled INT 10h"),
    (r"\[INT16\] unhandled", "unhandled INT 16h"),
    (r"\[MOUSE\] unhandled", "unhandled INT 33h"),
    (r"\[INT [0-9A-F]{2}\].*unhandled", "unhandled INT vector"),
    (r"\[PORT\] (?:in|out)", "unhandled port I/O"),
    (r"\[chkstk\] FAIL", "stack probe failure"),
]


def decode(raw: bytes) -> str:
    if raw[:2] == b"\xff\xfe":
        return raw.decode("utf-16-le", errors="ignore")
    try:
        return raw.decode("utf-8")
    except UnicodeDecodeError:
        return raw.decode("latin-1", errors="replace")


def clean_env(extra: dict | None = None, game: str | None = None,
              prefs: str | None = None, seconds: int | None = None,
              trace: bool = True) -> dict:
    env = os.environ.copy()
    for k in list(env):
        if k.upper().startswith("SIMEARTH_") or k.upper().startswith("SDL_"):
            env.pop(k, None)
    env["SIMEARTH_HEADLESS"] = "1"
    if trace:
        env["SIMEARTH_TRACE"] = "1"
    if seconds is not None:
        env["SIMEARTH_WATCHDOG"] = str(seconds)
        env.update(test_clock.env())
    if game is not None:
        env["SIMEARTH_DIR"] = game
    if prefs is not None:
        env["SIMEARTH_PREFS"] = prefs
    ucrt = Path(r"C:\msys64\ucrt64\bin")
    if ucrt.is_dir():
        env["PATH"] = str(ucrt) + os.pathsep + env.get("PATH", "")
    if extra:
        env.update(extra)
    return env


def run_cli(exe: Path, args: list[str], cwd: Path, env: dict,
            timeout: float = 15.0) -> dict:
    p = subprocess.run([str(exe)] + args, cwd=str(cwd), env=env,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                       timeout=timeout)
    return {"rc": p.returncode, "text": decode(p.stdout), "args": args}


def check_bmp(path: Path) -> str | None:
    if not path.is_file():
        return "snapshot missing"
    raw = path.read_bytes()
    if raw[:2] != b"BM" or len(raw) < 54:
        return "not a BMP"
    w, h = struct.unpack_from("<ii", raw, 18)
    bpp = struct.unpack_from("<H", raw, 28)[0]
    if (w, h, bpp) != (640, 350, 24):
        return f"unexpected BMP {w}x{h}/{bpp}"
    return None


class Suite:
    def __init__(self, exe: Path, game: Path, verbose: bool = False):
        self.exe = exe
        self.game = game
        self.verbose = verbose
        self.work = ROOT / "work" / "enhancements"
        self.failures = 0
        self.cases = 0

    def check(self, name: str, fails: list[str], note: str = "") -> None:
        self.cases += 1
        if fails:
            self.failures += len(fails)
            print(f"FAIL {name}" + (f": {note}" if note else ""))
            for f in fails:
                print(f"  - {f}")
        else:
            print(f"PASS {name}" + (f": {note}" if note else ""))

    def new_dir(self, name: str) -> Path:
        d = self.work / name
        shutil.rmtree(d, ignore_errors=True)
        d.mkdir(parents=True, exist_ok=True)
        return d

    def no_boot(self, text: str) -> bool:
        return "booting recompiled SimEarth" not in text

    def cli_checks(self) -> None:
        d = self.new_dir("cli")
        env = clean_env(trace=False)
        r = run_cli(self.exe, ["--help"], d, env)
        fails = []
        if r["rc"] != 0:
            fails.append(f"--help exit {r['rc']} != 0")
        for needle in ("--enhance", "SIMEARTH_ENHANCE", "guest-trace",
                       "mute-focus", "menu-es", "reference-audio",
                       "SIMEARTH_ENHANCE_TRACE",
                       "docs/ENHANCEMENTS.md"):
            if needle not in r["text"]:
                fails.append(f"--help missing {needle!r}")
        if not self.no_boot(r["text"]):
            fails.append("--help booted the game")
        self.check("help_lists_enhancements", fails)

        invalid = [
            ("enhance_missing", ["--enhance"],
             "--enhance requires a feature list"),
            ("enhance_empty", ["--enhance="],
             "--enhance requires a feature list"),
            ("enhance_bogus", ["--enhance", "bogus"],
             "invalid --enhance"),
            ("enhance_mixed_none", ["--enhance", "none,guest-trace"],
             "invalid --enhance"),
        ]
        for name, args, needle in invalid:
            r = run_cli(self.exe, args, d, env)
            fails = []
            if r["rc"] != 2:
                fails.append(f"exit {r['rc']} != 2")
            if needle not in r["text"]:
                fails.append(f"missing {needle!r} in output")
            if not self.no_boot(r["text"]):
                fails.append("invalid CLI booted the game")
            self.check("cli_" + name, fails)

    def prefs_checks(self) -> None:
        d = self.new_dir("prefs_errors")
        env = clean_env(trace=False)
        cases = [
            ("bad_enhance", "enhance = bogus\n", "invalid value"),
            ("mixed_none", "enhance = none,mute-focus\n", "invalid value"),
        ]
        for name, body, needle in cases:
            pf = d / f"{name}.ini"
            pf.write_text(body, encoding="ascii")
            env2 = dict(env)
            env2["SIMEARTH_PREFS"] = str(pf)
            r = run_cli(self.exe, ["--game-dir", str(self.game)], d, env2)
            fails = []
            if r["rc"] == 0:
                fails.append("exit 0, expected nonzero")
            if needle not in r["text"]:
                fails.append(f"missing {needle!r}")
            if not self.no_boot(r["text"]):
                fails.append("invalid prefs booted the game")
            self.check("prefs_" + name, fails)

        # Invalid SIMEARTH_ENHANCE also fails before boot.  Without a game folder
        # that would be reported first.
        env3 = clean_env(extra={"SIMEARTH_ENHANCE": "not-a-feature"},
                         trace=False)
        r = run_cli(self.exe, ["--game-dir", str(self.game)], d, env3)
        fails = []
        if r["rc"] == 0:
            fails.append("exit 0, expected nonzero")
        if "unknown enhancement" not in r["text"]:
            fails.append("missing unknown enhancement detail")
        if not self.no_boot(r["text"]):
            fails.append("invalid SIMEARTH_ENHANCE booted the game")
        self.check("env_bad_enhance", fails)

    def boot(self, name: str, args: list[str], *, prefs_body: str | None = None,
             env_extra: dict | None = None, seconds: int = 3,
             use_cli_prefs: bool = False) -> dict:
        d = self.new_dir(name)
        if prefs_body is not None:
            pf = d / "prefs.ini"
            pf.write_text(prefs_body, encoding="ascii")
            prefs_path = str(pf)
        else:
            prefs_path = str(d / "missing.ini")
        if use_cli_prefs:
            args = list(args) + ["--prefs", prefs_path]
        extra = {
            "SIMEARTH_KEYS": "1c0d",
            "SIMEARTH_KEY_PERIOD": "400",
            "SIMEARTH_MOUSE_SCRIPT":
                "0:320:175:0;2350:190:300:0;2500:190:300:1;2650:190:300:0",
            "SIMEARTH_SNAP_MS": "1000",
        }
        if env_extra:
            extra.update(env_extra)
        env = clean_env(extra=extra, game=str(self.game),
                        prefs=prefs_path, seconds=seconds)
        log = d / "run.log"
        with open(log, "wb") as lf:
            p = subprocess.run([str(self.exe)] + args, cwd=str(d), env=env,
                               stdout=lf, stderr=subprocess.STDOUT,
                               timeout=seconds + 15)
        text = decode(log.read_bytes())
        if self.verbose:
            for line in text.splitlines():
                if "[ENH]" in line:
                    print("   ", line)
        return {"rc": p.returncode, "text": text, "dir": d}

    def boot_error_fails(self, text: str) -> list[str]:
        fails = []
        if "booting recompiled SimEarth" not in text:
            fails.append("missing boot banner")
        if "[VIDEO] mode 10" not in text:
            fails.append("did not reach EGA mode 10h")
        if "run-time error" in text or "stack overflow" in text:
            fails.append("guest CRT error/stack overflow")
        for pat, label in BAD_LOG_PATTERNS:
            if re.search(pat, text):
                fails.append(f"{label} logged")
        return fails

    def game_checks(self) -> None:
        if not (self.game / "SIMEARTH.EXE").is_file():
            print("SKIP: game files missing for enhancement boot checks")
            return
        gargs = ["--game-dir", str(self.game)]

        # Default off: identical silence (no [ENH]) + normal boot/snapshot.
        r = self.boot("default", gargs, seconds=3)
        fails = self.boot_error_fails(r["text"])
        if r["rc"] != 3:
            fails.append(f"exit {r['rc']} != 3")
        if "[ENH]" in r["text"]:
            fails.append("default-off run emitted [ENH] output")
        snap = check_bmp(r["dir"] / "work" / "snap_001.bmp")
        if snap:
            fails.append(snap)
        self.check("default_off_unchanged", fails)

        # Enabled guest-trace via env + generic hook-fire telemetry.
        r = self.boot(
            "env_guest_trace", gargs, seconds=3,
            env_extra={"SIMEARTH_ENHANCE": "guest-trace",
                       "SIMEARTH_ENHANCE_TRACE": "1"})
        fails = self.boot_error_fails(r["text"])
        if r["rc"] != 3:
            fails.append(f"exit {r['rc']} != 3")
        need = [
            "[ENH] enabled features=guest-trace",
            "[ENH] guest id=mz_entry",
            "[ENH] guest id=overlay_manager_init",
            "[ENH] guest id=crt_startup",
            "[ENH] guest id=config_file_parser",
            "[ENH] fire hook=guest-trace:mz_entry event=guest.function",
            "[ENH] summary features=guest-trace",
        ]
        for s in need:
            if s not in r["text"]:
                fails.append(f"missing {s!r}")
        snap = check_bmp(r["dir"] / "work" / "snap_001.bmp")
        if snap:
            fails.append(snap)
        self.check("enabled_guest_trace", fails)

        # Mute-focus enabled cleanly headless (focus transitions are unit-tested).
        r = self.boot("mute_focus", gargs + ["--enhance", "mute-focus"],
                      seconds=2)
        fails = self.boot_error_fails(r["text"])
        if r["rc"] != 3:
            fails.append(f"exit {r['rc']} != 3")
        for s in ("[ENH] enabled features=mute-focus",
                  "[ENH] summary features=mute-focus"):
            if s not in r["text"]:
                fails.append(f"missing {s!r}")
        if "[ENH] guest" in r["text"]:
            fails.append("mute-focus unexpectedly enabled guest hooks")
        if "[ENH] mute-focus focus=" in r["text"]:
            fails.append("headless run produced a focus transition")
        self.check("enabled_mute_focus", fails)

        # Reference synth: live AdLib run with the opt-in synth selected.
        r = self.boot("reference_audio",
                      gargs + ["--enhance", "reference-audio"], seconds=2)
        fails = self.boot_error_fails(r["text"])
        if r["rc"] != 3:
            fails.append(f"exit {r['rc']} != 3")
        for s in ("[ENH] enabled features=reference-audio",
                  "[ENH] reference-audio synth=reference"):
            if s not in r["text"]:
                fails.append(f"missing {s!r}")
        self.check("enabled_reference_audio", fails)

        # Precedence: CLI --enhance > SIMEARTH_ENHANCE > prefs.
        r = self.boot("cli_over_env", gargs + ["--enhance", "mute-focus"],
                      env_extra={"SIMEARTH_ENHANCE": "guest-trace"},
                      prefs_body="enhance = guest-trace\n", seconds=2)
        fails = self.boot_error_fails(r["text"])
        if r["rc"] != 3:
            fails.append(f"exit {r['rc']} != 3")
        if "[ENH] enabled features=mute-focus" not in r["text"]:
            fails.append("CLI --enhance did not win over env/prefs")
        if "features=guest-trace" in r["text"]:
            fails.append("guest-trace still active despite CLI override")
        self.check("cli_over_env_prefs", fails)

        r = self.boot("env_over_prefs", gargs,
                      env_extra={"SIMEARTH_ENHANCE": "guest-trace"},
                      prefs_body="enhance = mute-focus\n", seconds=2)
        fails = self.boot_error_fails(r["text"])
        if r["rc"] != 3:
            fails.append(f"exit {r['rc']} != 3")
        if "[ENH] enabled features=guest-trace" not in r["text"]:
            fails.append("SIMEARTH_ENHANCE did not win over prefs")
        if "features=mute-focus" in r["text"]:
            fails.append("prefs mute-focus leaked past env")
        self.check("env_over_prefs", fails)

        r = self.boot("prefs_only", gargs,
                      prefs_body="enhance = guest-trace\n", seconds=2)
        fails = self.boot_error_fails(r["text"])
        if r["rc"] != 3:
            fails.append(f"exit {r['rc']} != 3")
        if "[ENH] enabled features=guest-trace" not in r["text"]:
            fails.append("prefs enhance key not applied")
        self.check("prefs_enhance", fails)

        r = self.boot("no_enhance", gargs + ["--no-enhance"],
                      env_extra={"SIMEARTH_ENHANCE": "guest-trace"},
                      prefs_body="enhance = guest-trace\n", seconds=2)
        fails = self.boot_error_fails(r["text"])
        if r["rc"] != 3:
            fails.append(f"exit {r['rc']} != 3")
        if "[ENH]" in r["text"]:
            fails.append("--no-enhance still emitted [ENH] output")
        self.check("no_enhance_overrides", fails)

        # Custom named guest symbols from generated metadata.
        r = self.boot(
            "custom_guest_list", gargs + ["--enhance", "guest-trace"],
            env_extra={"SIMEARTH_ENHANCE_GUEST":
                       "config_file_parser,fn_2A0EF"}, seconds=2)
        fails = self.boot_error_fails(r["text"])
        if r["rc"] != 3:
            fails.append(f"exit {r['rc']} != 3")
        for s in ("[ENH] guest id=config_file_parser",
                  "[ENH] guest id=mz_entry",
                  "[ENH] summary features=guest-trace hooks=2"):
            if s not in r["text"]:
                fails.append(f"missing {s!r}")
        if "[ENH] guest id=crt_startup" in r["text"]:
            fails.append("default guest-trace list leaked into custom list")
        self.check("custom_guest_symbols", fails)

        r = self.boot(
            "custom_guest_bad", gargs + ["--enhance", "guest-trace"],
            env_extra={"SIMEARTH_ENHANCE_GUEST": "not_a_curated_symbol"},
            seconds=0)
        fails = []
        if r["rc"] != 2:
            fails.append(f"exit {r['rc']} != 2")
        if "not_a_curated_symbol" not in r["text"]:
            fails.append("missing bad guest symbol detail")
        if not self.no_boot(r["text"]):
            fails.append("bad SIMEARTH_ENHANCE_GUEST booted the game")
        self.check("custom_guest_bad_symbol", fails)

    def finish(self) -> int:
        if self.failures:
            print(f"enhancements_test: {self.failures} failure(s) "
                  f"across {self.cases} case(s)")
            return 1
        print(f"enhancements_test: OK ({self.cases} cases)")
        return 0


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=str(ROOT / "build" / "Lovelock.exe"))
    ap.add_argument("--game-dir", default=DEFAULT_GAME)
    ap.add_argument("--verbose", action="store_true")
    test_clock.add_argument(ap)
    args = ap.parse_args()
    test_clock.configure(args)
    exe = Path(args.exe)
    if not exe.is_file():
        print(f"missing executable: {exe}")
        return 2
    suite = Suite(exe, Path(args.game_dir), args.verbose)
    suite.cli_checks()
    suite.prefs_checks()
    suite.game_checks()
    return suite.finish()


if __name__ == "__main__":
    sys.exit(main())
