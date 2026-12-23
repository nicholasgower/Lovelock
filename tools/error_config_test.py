#!/usr/bin/env python3
"""Error / configuration edge-case test helper for Lovelock.

Creates throw-away copies of the original game files under
``work/error_config_tests/`` (never modifying the source game directory or its
originals) and runs the headless executable against:

  * SIMEARTH.CFG variations: missing, zero-byte, truncated, bad/unknown
    Display/Sound Mode letters, missing keys, CRLF/LF/CR-only, tabs/trailing
    spaces/leading spaces/blank lines, lowercase keys, short trailing extra
    token, and the valid sound-mode letters (A/B/C/I/N/T) that this build
    accepts; overlong tokens (>29 bytes) and oversized configs (>65,536
    bytes) rejected by host pre-validation with ``[CFG] ERROR`` and exit 1.
  * Bad command lines / game dirs: missing SIMEARTH.EXE, nonexistent directory,
    empty --game-dir, missing option arguments, trailing slash.
  * Missing or short/truncated SIMEARTH.EXE, GR/GLOBE/MAP/SIM.OVL,
    SHARED.DAT/NDX and HCEGAIA.DAT/NDX; missing/truncated optional
    SIMEARTH.WIN still boots.
  * Read-only game directory + scripted New Planet -> Save Planet: the save
    file appears only in the process cwd, every game-dir file hash is
    unchanged, and the original source game directory stays byte-identical.
  * Guest-initiated DOS delete (INT 21h AH=41h) during scripted no-game
    File -> Snapshot one-file collision retry: deletes cwd ``snap1.pcx``,
    writes ``snap2.pcx``, and leaves a read-only ``snap1.pcx`` sentinel in the
    game directory and all game-dir hashes unchanged.

Expected config error text/exit status follows the lifted guest parser
(``SimEarth configuration file missing``, ``Bad 'Display Mode' in
configuration file``, ``Bad sound mode in configuration file``, DOS exit code
1) and docs/VIDEO.md.  Host-side resource/CLI errors return non-zero with no
dispatch misses, unhandled INT/ports, watchdog timeout, or guest runtime error.

Run:
  py -3.14 tools/error_config_test.py
  py -3.14 tools/error_config_test.py --verbose
"""
from __future__ import annotations

import argparse
import hashlib
import os
import re
import shutil
import stat
import struct
import subprocess
import sys
import time
from pathlib import Path

import test_clock
import test_settings  # noqa: F401  (keeps the player's settings out)

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_GAME = r"C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth"
STD_CFG = b"Display Mode: E\r\nSound Mode: I\r\n"

UNHANDLED_PATTERNS = [
    (r"\[disp\]\s+(?:ovl\d+\s+)?MISS", "dispatch miss"),
    (r"\[DOS\] unhandled INT 21h", "unhandled INT 21h"),
    (r"\[INT10\] unhandled", "unhandled INT 10h"),
    (r"\[INT16\] unhandled", "unhandled INT 16h"),
    (r"\[MOUSE\] unhandled", "unhandled INT 33h"),
    (r"\[INT [0-9A-F]{2}\].*unhandled", "unhandled INT vector"),
    (r"\[PORT\] (?:in|out)", "unhandled port I/O"),
    (r"\[chkstk\] FAIL", "stack probe failure"),
    (r"\[DIV0\]", "guest divide fault"),
    (r"run-time error", "guest runtime error"),
    (r"stack overflow", "guest stack overflow"),
]


def read_text(path: Path) -> str:
    raw = path.read_bytes()
    try:
        return raw.decode("utf-8")
    except UnicodeDecodeError:
        return raw.decode("latin-1", "replace")


def file_sha256(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def dir_snapshot(path: Path) -> dict[str, tuple[int, str]]:
    snap: dict[str, tuple[int, str]] = {}
    if not path.is_dir():
        return snap
    for f in sorted(path.iterdir(), key=lambda p: p.name.upper()):
        if f.is_file():
            snap[f.name.upper()] = (f.stat().st_size, file_sha256(f))
    return snap


def force_rmtree(path: Path) -> None:
    if not path.exists():
        return

    def onerror(func, p, exc_info):
        try:
            os.chmod(p, 0o777)
            func(p)
        except OSError:
            pass

    # First make read-only trees writable (Windows rmtree fails otherwise).
    for root, dirs, files in os.walk(path):
        for d in dirs:
            try:
                os.chmod(os.path.join(root, d), 0o777)
            except OSError:
                pass
        for name in files:
            try:
                os.chmod(os.path.join(root, name), 0o666)
            except OSError:
                pass
    try:
        os.chmod(path, 0o777)
    except OSError:
        pass
    shutil.rmtree(path, onerror=onerror)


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


def analyze(text: str) -> tuple[list[str], int]:
    issues: list[str] = []
    for pat, label in UNHANDLED_PATTERNS:
        hits = re.findall(pat, text)
        if hits:
            issues.append(f"{label} x{len(hits)}")
    misses = len(re.findall(r"\[disp\]\s+(?:ovl\d+\s+)?MISS", text))
    return issues, misses


class Suite:
    def __init__(self, exe: Path, game: Path, seconds: int, verbose: bool,
                 only: str | None = None):
        self.exe = exe
        self.src = game
        self.seconds = seconds
        self.verbose = verbose
        self.only = [s.strip() for s in only.split(",") if s.strip()] if only else None
        self.work = ROOT / "work" / "error_config_tests"
        self.failures = 0
        self.cases = 0
        self.src_snapshot = dir_snapshot(game)

    def want(self, section: str, name: str) -> bool:
        if not self.only:
            return True
        key = section + "/" + name
        return any(tok == section or tok in key for tok in self.only)

    def report(self, name: str, fails: list[str], info: str = "") -> None:
        self.cases += 1
        if fails:
            self.failures += len(fails)
            print(f"FAIL {name}" + (f": {info}" if info else ""))
            for f in fails:
                print(f"  - {f}")
        else:
            print(f"PASS {name}" + (f": {info}" if info else ""))

    def new_case(self, name: str) -> Path:
        case = self.work / name
        force_rmtree(case)
        (case / "game").mkdir(parents=True)
        (case / "run" / "work").mkdir(parents=True)
        return case

    def prepare_game(self, case: Path, skip=(), cfg: str = "copy",
                     cfg_bytes: bytes | None = None) -> Path:
        game = case / "game"
        skipu = {s.upper() for s in skip}
        if cfg in ("missing", "bytes"):
            skipu.add("SIMEARTH.CFG")
        for f in sorted(self.src.iterdir(), key=lambda p: p.name.upper()):
            if not f.is_file() or f.name.upper() in skipu:
                continue
            shutil.copyfile(f, game / f.name)
        if cfg == "bytes":
            (game / "SIMEARTH.CFG").write_bytes(cfg_bytes or b"")
        return game

    def execute(self, case: Path, args: list[str], env_extra: dict | None = None,
                seconds: int | None = None, timeout_margin: int = 10) -> dict:
        run_dir = case / "run"
        (run_dir / "work").mkdir(parents=True, exist_ok=True)
        secs = self.seconds if seconds is None else seconds
        env = os.environ.copy()
        for k in list(env):
            if k.startswith("SIMEARTH_") or k.startswith("SDL_"):
                env.pop(k, None)
        env.update({
            "SIMEARTH_HEADLESS": "1",
            "SIMEARTH_TRACE": "1",
            "SIMEARTH_WATCHDOG": str(secs),
            **test_clock.env(),
        })
        if env_extra:
            env.update(env_extra)
        log = case / "run.log"
        t0 = time.time()
        with open(log, "wb") as lf:
            try:
                rc = subprocess.run(
                    [str(self.exe)] + args, cwd=str(run_dir), stdout=lf,
                    stderr=subprocess.STDOUT, env=env,
                    timeout=secs + timeout_margin).returncode
            except subprocess.TimeoutExpired:
                rc = "TIMEOUT"
        elapsed = time.time() - t0
        text = read_text(log)
        if self.verbose:
            print(f"  log={log} rc={rc} elapsed={elapsed:.2f}s")
            for line in text.splitlines()[-12:]:
                print(f"    {line}")
        return {"rc": rc, "text": text, "log": log, "elapsed": elapsed,
                "run": run_dir, "game": case / "game"}

    # -- configuration cases --------------------------------------------

    def config_good(self, name: str, cfg_bytes: bytes, expect_pit: bool = False):
        if not self.want("config", name):
            return
        case = self.new_case("cfg_" + name)
        game = self.prepare_game(case, cfg="bytes", cfg_bytes=cfg_bytes)
        before = dir_snapshot(game)
        args = ["--game-dir", str(game)]
        if expect_pit:
            args += ["--sound", "pc"]
        r = self.execute(case, args)
        text = r["text"]
        issues, misses = analyze(text)
        fails = list(issues)
        if misses and not any("dispatch miss" in x for x in issues):
            fails.append(f"dispatch miss x{misses}")
        if r["rc"] != 3:
            fails.append(f"expected watchdog exit 3, got {r['rc']}")
        if "[watchdog]" not in text:
            fails.append("missing watchdog marker (did not stay alive)")
        for bad in ("configuration file missing", "Bad 'Display Mode'",
                    "Bad sound mode", "FATAL ERROR", "[OVL] ERROR", "[RES] ERROR"):
            if bad in text:
                fails.append(f"unexpected error text: {bad}")
        if expect_pit and not ("[PIT] port61=23" in text and "ch2 divisor=4096" in text):
            fails.append("PC speaker Sound Mode I did not initialize")
        if "[VIDEO] mode 10" not in text:
            fails.append("did not enter EGA mode 10h")
        snap = r["run"] / "work" / "timeout.bmp"
        stats = bmp_stats(snap)
        if not stats:
            fails.append("no timeout.bmp snapshot")
            detail = f"rc={r['rc']}"
        else:
            w, h, ncol, nonblack = stats
            if (w, h) != (640, 350):
                fails.append(f"snapshot size {w}x{h} != 640x350")
            if ncol < 8 or nonblack == 0:
                fails.append(f"suspicious snapshot colors={ncol} nonblack={nonblack}")
            detail = f"rc={r['rc']} {w}x{h} colors={ncol} nonblack={nonblack}"
        if dir_snapshot(game) != before:
            fails.append("game directory was modified")
        self.report("cfg/" + name, fails, detail)

    def config_error(self, name: str, cfg: str, cfg_bytes: bytes | None,
                     expected: str):
        if not self.want("config", name):
            return
        case = self.new_case("cfg_" + name)
        game = self.prepare_game(case, cfg=cfg, cfg_bytes=cfg_bytes)
        before = dir_snapshot(game)
        r = self.execute(case, ["--game-dir", str(game)])
        text = r["text"]
        issues, misses = analyze(text)
        fails = list(issues)
        if misses and not any("dispatch miss" in x for x in issues):
            fails.append(f"dispatch miss x{misses}")
        if r["rc"] != 1:
            fails.append(f"expected exit 1, got {r['rc']}")
        if expected not in text:
            fails.append(f"missing expected message: {expected}")
        if "terminated via DOS exit code 1" not in text:
            fails.append("missing DOS exit code 1 termination line")
        if "[watchdog]" in text:
            fails.append("unexpected watchdog timeout")
        if dir_snapshot(game) != before:
            fails.append("game directory was modified")
        self.report("cfg/" + name, fails, f"rc={r['rc']} msg={expected!r}")

    def config_host_error(self, name: str, cfg_bytes: bytes, expected: str):
        """Host-side pre-validation rejects buffer-overflowing config tokens."""
        if not self.want("config", name):
            return
        case = self.new_case("cfg_" + name)
        game = self.prepare_game(case, cfg="bytes", cfg_bytes=cfg_bytes)
        before = dir_snapshot(game)
        r = self.execute(case, ["--game-dir", str(game)])
        text = r["text"]
        issues, misses = analyze(text)
        fails = list(issues)
        if misses and not any("dispatch miss" in x for x in issues):
            fails.append(f"dispatch miss x{misses}")
        if r["rc"] != 1:
            fails.append(f"expected exit 1, got {r['rc']}")
        if "[CFG] ERROR:" not in text:
            fails.append("missing host [CFG] ERROR message")
        if expected not in text:
            fails.append(f"missing expected message: {expected}")
        if "booting recompiled SimEarth" in text:
            fails.append("guest boot was attempted despite config validation")
        if "[watchdog]" in text:
            fails.append("unexpected watchdog timeout")
        if dir_snapshot(game) != before:
            fails.append("game directory was modified")
        self.report("cfg/" + name, fails,
                    f"rc={r['rc']} host msg={expected!r}")

    def run_config_cases(self):
        good = [
            ("normal_crlf", STD_CFG, True),
            ("lf_only", b"Display Mode: E\nSound Mode: I\n", True),
            ("cr_only", b"Display Mode: E\rSound Mode: I\r", True),
            ("tabs", b"Display Mode:\tE\r\nSound Mode:\tI\r\n", True),
            ("trailing_space", b"Display Mode: E \r\nSound Mode: I \r\n", True),
            ("leading_space", b" Display Mode: E\r\n Sound Mode: I\r\n", True),
            ("blank_lines", b"\r\n\r\nDisplay Mode: E\r\n\r\nSound Mode: I\r\n\r\n", True),
            ("lowercase_keys", b"display mode: E\r\nsound mode: I\r\n", True),
            ("lowercase_sound_i", b"Display Mode: E\r\nSound Mode: i\r\n", True),
            ("sound_none_N", b"Display Mode: E\r\nSound Mode: N\r\n", False),
            ("sound_adlib_A", b"Display Mode: E\r\nSound Mode: A\r\n", False),
            ("sound_B", b"Display Mode: E\r\nSound Mode: B\r\n", False),
            ("sound_C", b"Display Mode: E\r\nSound Mode: C\r\n", False),
            ("sound_T", b"Display Mode: E\r\nSound Mode: T\r\n", False),
            ("trailing_short_extra", STD_CFG + b"Extra: junk\r\n", True),
        ]
        for name, cfg, pit in good:
            self.config_good(name, cfg, pit)

        errors = [
            ("missing_file", "missing", None,
             "SimEarth configuration file missing"),
            ("zero_byte", "bytes", b"",
             "Bad 'Display Mode' in configuration file"),
            ("truncated_display_key", "bytes", b"Display Mode:",
             "Bad 'Display Mode' in configuration file"),
            ("truncated_after_display", "bytes", b"Display Mode: E",
             "Bad sound mode in configuration file"),
            ("missing_display_line", "bytes", b"Sound Mode: I\r\n",
             "Bad 'Display Mode' in configuration file"),
            ("empty_display_letter", "bytes", b"Display Mode:\r\nSound Mode: I\r\n",
             "Bad 'Display Mode' in configuration file"),
            ("bad_display_C", "bytes", b"Display Mode: C\r\nSound Mode: I\r\n",
             "Bad 'Display Mode' in configuration file"),
            ("bad_display_L", "bytes", b"Display Mode: L\r\nSound Mode: I\r\n",
             "Bad 'Display Mode' in configuration file"),
            ("bad_display_Z", "bytes", b"Display Mode: Z\r\nSound Mode: I\r\n",
             "Bad 'Display Mode' in configuration file"),
            ("bad_display_digit", "bytes", b"Display Mode: 9\r\nSound Mode: I\r\n",
             "Bad 'Display Mode' in configuration file"),
            ("double_space_value", "bytes", b"Display Mode:  E\r\nSound Mode: I\r\n",
             "Bad 'Display Mode' in configuration file"),
            ("no_space_after_colon", "bytes", b"Display Mode:E\r\nSound Mode:I\r\n",
             "Bad 'Display Mode' in configuration file"),
            ("unknown_leading_key", "bytes", b"Foo: bar\r\nDisplay Mode: E\r\nSound Mode: I\r\n",
             "Bad 'Display Mode' in configuration file"),
            ("missing_sound_line", "bytes", b"Display Mode: E\r\n",
             "Bad sound mode in configuration file"),
            ("empty_sound_letter", "bytes", b"Display Mode: E\r\nSound Mode:\r\n",
             "Bad sound mode in configuration file"),
            ("bad_sound_X", "bytes", b"Display Mode: E\r\nSound Mode: X\r\n",
             "Bad sound mode in configuration file"),
            ("bad_sound_Z", "bytes", b"Display Mode: E\r\nSound Mode: Z\r\n",
             "Bad sound mode in configuration file"),
            ("bad_sound_digit", "bytes", b"Display Mode: E\r\nSound Mode: 0\r\n",
             "Bad sound mode in configuration file"),
            ("truncated_sound_key", "bytes", b"Display Mode: E\r\nSound Mod",
             "Bad sound mode in configuration file"),
        ]
        for name, cfg, data, expected in errors:
            self.config_error(name, cfg, data, expected)

        # The lifted guest config reader copies each whitespace-delimited
        # token into a 30-byte buffer; tokens >29 bytes overrun its stack and
        # can spin in text mode until watchdog.  Host pre-validation rejects
        # these (and oversized files) before guest boot with [CFG] ERROR.
        host_errors = [
            ("overlong_extra_token_30",
             STD_CFG + b"A" * 30 + b"\r\n",
             "has an overlong token"),
            ("overlong_extra_token_100",
             STD_CFG + b"A" * 100 + b"\r\n",
             "has an overlong token"),
            ("overlong_extra_token_no_newline",
             STD_CFG + b"B" * 64,
             "has an overlong token"),
            ("overlong_first_token",
             b"X" * 40 + b" Mode: E\r\nSound Mode: I\r\n",
             "has an overlong token"),
            ("overlong_display_letter_run",
             b"Display Mode: EEEEEEEEEEEEEEEEEEEEEEEEEEEEEEEE\r\nSound Mode: I\r\n",
             "has an overlong token"),
            ("oversized_config_80k",
             STD_CFG + b"\r\n" * 40000,
             "is too large"),
        ]
        for name, data, expected in host_errors:
            self.config_host_error(name, data, expected)

    # -- resource / CLI cases --------------------------------------------

    def resource_error(self, name: str, setup, args_fn, expect_texts,
                       expect_rc: int = 1):
        if not self.want("resource", name):
            return
        case = self.new_case("res_" + name)
        setup(case)
        game = case / "game"
        before = dir_snapshot(game)
        r = self.execute(case, args_fn(case))
        text = r["text"]
        issues, misses = analyze(text)
        fails = list(issues)
        if misses and not any("dispatch miss" in x for x in issues):
            fails.append(f"dispatch miss x{misses}")
        if r["rc"] != expect_rc:
            fails.append(f"expected exit {expect_rc}, got {r['rc']}")
        for want in expect_texts:
            if want not in text:
                fails.append(f"missing expected text: {want}")
        if "[watchdog]" in text:
            fails.append("unexpected watchdog timeout")
        if dir_snapshot(game) != before and game.is_dir():
            fails.append("game directory was modified")
        self.report("res/" + name, fails, f"rc={r['rc']}")

    def resource_boot_ok(self, name: str, setup, args_fn=None):
        if not self.want("resource", name):
            return
        case = self.new_case("res_" + name)
        setup(case)
        game = case / "game"
        before = dir_snapshot(game)
        args = args_fn(case) if args_fn else ["--game-dir", str(game)]
        r = self.execute(case, args)
        text = r["text"]
        issues, misses = analyze(text)
        fails = list(issues)
        if misses and not any("dispatch miss" in x for x in issues):
            fails.append(f"dispatch miss x{misses}")
        if r["rc"] != 3:
            fails.append(f"expected watchdog exit 3, got {r['rc']}")
        if "[watchdog]" not in text:
            fails.append("missing watchdog marker")
        if "[VIDEO] mode 10" not in text:
            fails.append("did not enter EGA mode 10h")
        if dir_snapshot(game) != before and game.is_dir():
            fails.append("game directory was modified")
        self.report("res/" + name, fails, f"rc={r['rc']}")

    def mutate_truncate(self, case: Path, fname: str, fraction: float = 0.5):
        p = case / "game" / fname
        b = p.read_bytes()
        p.write_bytes(b[:max(1, int(len(b) * fraction))])

    def run_resource_cases(self):
        # Missing SIMEARTH.EXE / bad --game-dir (no game copy needed for some).
        def missing_exe(case):
            self.prepare_game(case, cfg="bytes", cfg_bytes=STD_CFG, skip=("SIMEARTH.EXE",))
        self.resource_error(
            "missing_exe", missing_exe,
            lambda c: ["--game-dir", str(c / "game")],
            ["cannot open", "SIMEARTH.EXE"])

        def noop(case):
            (case / "game").mkdir(exist_ok=True)
        self.resource_error(
            "nonexistent_game_dir", noop,
            lambda c: ["--game-dir", str(c / "no_such_dir")],
            ["cannot open"])

        def normal(case):
            self.prepare_game(case, cfg="bytes", cfg_bytes=STD_CFG)
        self.resource_error(
            "empty_game_dir_arg", normal,
            lambda c: ["--game-dir", ""],
            ["game directory is empty"], expect_rc=2)
        self.resource_error(
            "missing_game_dir_value", normal,
            lambda c: ["--game-dir"],
            ["--game-dir requires a directory argument"], expect_rc=2)
        self.resource_error(
            "missing_exe_value", normal,
            lambda c: ["--exe"],
            ["--exe requires a file argument"], expect_rc=2)

        def bad_exe_offset(case):
            self.prepare_game(case, cfg="bytes", cfg_bytes=STD_CFG)
            p = case / "game" / "SIMEARTH.EXE"
            b = p.read_bytes()
            p.write_bytes(b"\x00" * 0x5200 + b[0x5200:])
        self.resource_error(
            "bad_mz_header", bad_exe_offset,
            lambda c: ["--game-dir", str(c / "game")],
            ["not an MZ file"])

        def trunc_exe(case):
            self.prepare_game(case, cfg="bytes", cfg_bytes=STD_CFG)
            self.mutate_truncate(case, "SIMEARTH.EXE")
        self.resource_error(
            "truncated_exe", trunc_exe,
            lambda c: ["--game-dir", str(c / "game")],
            ["bad MZ"])

        def zero_exe(case):
            self.prepare_game(case, cfg="bytes", cfg_bytes=STD_CFG)
            (case / "game" / "SIMEARTH.EXE").write_bytes(b"")
        self.resource_error(
            "zero_byte_exe", zero_exe,
            lambda c: ["--game-dir", str(c / "game")],
            ["not an MZ file"])

        # Missing / truncated overlays.
        for ovl in ("GR.OVL", "GLOBE.OVL", "MAP.OVL", "SIM.OVL"):
            def miss_ovl(case, ovl=ovl):
                self.prepare_game(case, cfg="bytes", cfg_bytes=STD_CFG,
                                  skip=(ovl,))
            self.resource_error(
                "missing_" + ovl, miss_ovl,
                lambda c: ["--game-dir", str(c / "game")],
                [f"missing overlay file '{ovl}'"])

            def trunc_ovl(case, ovl=ovl):
                self.prepare_game(case, cfg="bytes", cfg_bytes=STD_CFG)
                self.mutate_truncate(case, ovl)
            self.resource_error(
                "truncated_" + ovl, trunc_ovl,
                lambda c: ["--game-dir", str(c / "game")],
                [f"overlay file '{ovl}' is truncated"])

        def zero_ovl(case):
            self.prepare_game(case, cfg="bytes", cfg_bytes=STD_CFG)
            (case / "game" / "GR.OVL").write_bytes(b"")
        self.resource_error(
            "zero_byte_GR.OVL", zero_ovl,
            lambda c: ["--game-dir", str(c / "game")],
            ["overlay file 'GR.OVL' is truncated"])

        # Missing / truncated data and index pairs.
        for fname in ("SHARED.DAT", "SHARED.NDX", "HCEGAIA.DAT", "HCEGAIA.NDX"):
            def miss_data(case, fname=fname):
                self.prepare_game(case, cfg="bytes", cfg_bytes=STD_CFG,
                                  skip=(fname,))
            self.resource_error(
                "missing_" + fname, miss_data,
                lambda c: ["--game-dir", str(c / "game")],
                [f"missing resource file '{fname}'"])

            def trunc_data(case, fname=fname):
                self.prepare_game(case, cfg="bytes", cfg_bytes=STD_CFG)
                self.mutate_truncate(case, fname)
            self.resource_error(
                "truncated_" + fname, trunc_data,
                lambda c: ["--game-dir", str(c / "game")],
                [fname, "is truncated"])

        def zero_shared_dat(case):
            self.prepare_game(case, cfg="bytes", cfg_bytes=STD_CFG)
            (case / "game" / "SHARED.DAT").write_bytes(b"")
        self.resource_error(
            "zero_byte_SHARED.DAT", zero_shared_dat,
            lambda c: ["--game-dir", str(c / "game")],
            ["resource data file", "SHARED.DAT", "is empty"])

        def zero_hcega_ndx(case):
            self.prepare_game(case, cfg="bytes", cfg_bytes=STD_CFG)
            (case / "game" / "HCEGAIA.NDX").write_bytes(b"")
        self.resource_error(
            "zero_byte_HCEGAIA.NDX", zero_hcega_ndx,
            lambda c: ["--game-dir", str(c / "game")],
            ["HCEGAIA.NDX", "truncated or malformed"])

        # Missing/truncated optional SIMEARTH.WIN still boots.
        def missing_win(case):
            self.prepare_game(case, cfg="bytes", cfg_bytes=STD_CFG,
                              skip=("SIMEARTH.WIN",))
        # A folder name whose bytes in the system code page are also valid UTF-8,
        # as one Chinese character is on a Chinese system.
        if os.name == "nt":
            odd = b"\xcd\xa8".decode("mbcs")

            def odd_folder(case):
                shutil.copytree(self.prepare_game(case), case / odd)

            self.resource_boot_ok(
                "code_page_folder", odd_folder,
                lambda case: ["--game-dir", str(case / odd)])
            self.resource_boot_ok(
                "code_page_exe", odd_folder,
                lambda case: ["--game-dir", str(case / "game"),
                              "--exe", str(case / odd / "SIMEARTH.EXE")])
        self.resource_boot_ok("missing_SIMEARTH.WIN", missing_win)

        def trunc_win(case):
            self.prepare_game(case, cfg="bytes", cfg_bytes=STD_CFG)
            self.mutate_truncate(case, "SIMEARTH.WIN")
        self.resource_boot_ok("truncated_SIMEARTH.WIN", trunc_win)

        # Trailing slash in --game-dir should work normally.
        self.resource_boot_ok(
            "trailing_slash_game_dir",
            lambda c: self.prepare_game(c, cfg="bytes", cfg_bytes=STD_CFG),
            args_fn=lambda c: ["--game-dir", str(c / "game") + "/"])

    # -- read-only game dir + save/delete isolation ----------------------

    def run_readonly_save_case(self):
        name = "readonly_save_cwd"
        if not self.want("readonly", name):
            return
        case = self.new_case(name)
        game = self.prepare_game(case, cfg="bytes", cfg_bytes=STD_CFG)
        before = dir_snapshot(game)

        def set_readonly(path: Path):
            for root, dirs, files in os.walk(path, topdown=False):
                for f in files:
                    try:
                        os.chmod(os.path.join(root, f), stat.S_IREAD)
                    except OSError:
                        pass
                for d in dirs:
                    try:
                        os.chmod(os.path.join(root, d), stat.S_IREAD | stat.S_IEXEC)
                    except OSError:
                        pass
            try:
                os.chmod(path, stat.S_IREAD | stat.S_IEXEC)
            except OSError:
                pass

        def restore_writable(path: Path):
            for root, dirs, files in os.walk(path):
                for d in dirs:
                    try:
                        os.chmod(os.path.join(root, d), 0o777)
                    except OSError:
                        pass
                for f in files:
                    try:
                        os.chmod(os.path.join(root, f), 0o666)
                    except OSError:
                        pass
            try:
                os.chmod(path, 0o777)
            except OSError:
                pass

        def click(t, x, y, button=1, hold=100):
            return [f"{t}:{x}:{y}:0", f"{t+hold}:{x}:{y}:{button}",
                    f"{t+2*hold}:{x}:{y}:0"]

        def drag(t, x0, y0, x1, y1):
            return [f"{t}:{x0}:{y0}:0", f"{t+100}:{x0}:{y0}:1",
                    f"{t+300}:{x1}:{y1}:1", f"{t+500}:{x1}:{y1}:0"]

        keys = ";".join(f"{ms}:{k}" for ms, k in [
            (1200, "1c0d"), (2400, "1c0d"), (15600, "1474"), (16000, "1265"),
            (16400, "1f73"), (16800, "1474"),
        ])
        mouse = ["0:600:340:0"]
        mouse += drag(3600, 10, 8, 50, 29)      # File -> New Planet
        mouse += click(5500, 374, 153)          # copy-protection Continue
        mouse += click(6300, 199, 91)           # Easy
        mouse += click(7100, 137, 160)          # Random Planet
        mouse += click(8400, 220, 138)          # Geologic
        mouse += click(9300, 218, 308)          # Begin
        mouse += click(10900, 320, 260)         # dismiss intro
        mouse += drag(12800, 10, 8, 50, 55)     # File -> Save Planet
        mouse += click(15000, 300, 58)          # name field
        mouse += click(17700, 388, 168)         # Save
        try:
            if os.name != "nt":
                set_readonly(game)
            else:
                # On Windows chmod sets FILE_ATTRIBUTE_READONLY on files.
                for f in game.iterdir():
                    if f.is_file():
                        try:
                            os.chmod(f, stat.S_IREAD)
                        except OSError:
                            pass
            r = self.execute(
                case, ["--game-dir", str(game)],
                env_extra={
                    "SIMEARTH_KEY_SCRIPT": keys,
                    "SIMEARTH_MOUSE_SCRIPT": ";".join(mouse),
                },
                seconds=22, timeout_margin=15)
            text = r["text"]
            issues, misses = analyze(text)
            fails = list(issues)
            if misses and not any("dispatch miss" in x for x in issues):
                fails.append(f"dispatch miss x{misses}")
            if r["rc"] != 3:
                fails.append(f"expected watchdog exit 3, got {r['rc']}")
            if "[COPYPROT]" not in text or "auto-answer" not in text:
                fails.append("copy-protection auto-answer not reached")
            if "[watchdog]" not in text:
                fails.append("missing watchdog marker")
            save_path = r["run"] / "test.pla"
            if not save_path.is_file():
                fails.append("test.pla was not written in cwd")
                size = -1
            else:
                size = save_path.stat().st_size
                if size <= 40960:
                    fails.append(f"test.pla incomplete: {size} bytes")
            if (game / "test.pla").exists():
                fails.append("test.pla appeared inside the game directory")
            if dir_snapshot(game) != before:
                fails.append("read-only game directory changed during save run")
            # Non-game save/work artifacts must be inside run cwd only.
            run_entries = sorted(p.name for p in r["run"].iterdir())
            if "test.pla" not in run_entries:
                fails.append("run cwd missing test.pla")
            self.report(
                "res/" + name, fails,
                f"rc={r['rc']} test.pla={size} bytes game_dir=unchanged")
        finally:
            restore_writable(game)

    def run_delete_isolation_case(self):
        """Game-initiated DOS delete (INT 21h AH=41h) during Snapshot
        auto-numbering: a cwd collision file must be removed, a same-named
        read-only file in the original game directory must stay byte-identical.
        The one-file snapshot path selects the first free snapN.pcx by creating
        it exclusively, then opening snapNa.pcx; if snapNa.pcx exists it
        removes the cwd snapN.pcx and retries with N+1."""
        name = "delete_isolation"
        if not self.want("delete", name):
            return
        case = self.new_case(name)
        game = self.prepare_game(case, cfg="bytes", cfg_bytes=STD_CFG)
        game_sentinel = b"RECOMP-GAME-DIR-DELETE-SENTINEL\n"
        cwd_sentinel = b"RECOMP-CWD-SNAP1A-COLLISION-SENTINEL\n"
        (game / "snap1.pcx").write_bytes(game_sentinel)
        before = dir_snapshot(game)
        (case / "run" / "snap1a.pcx").write_bytes(cwd_sentinel)

        def set_readonly(path: Path):
            for root, dirs, files in os.walk(path, topdown=False):
                for f in files:
                    try:
                        os.chmod(os.path.join(root, f), stat.S_IREAD)
                    except OSError:
                        pass
                if os.name != "nt":
                    for d in dirs:
                        try:
                            os.chmod(os.path.join(root, d),
                                     stat.S_IREAD | stat.S_IEXEC)
                        except OSError:
                            pass
            if os.name != "nt":
                try:
                    os.chmod(path, stat.S_IREAD | stat.S_IEXEC)
                except OSError:
                    pass

        def restore_writable(path: Path):
            for root, dirs, files in os.walk(path):
                for d in dirs:
                    try:
                        os.chmod(os.path.join(root, d), 0o777)
                    except OSError:
                        pass
                for f in files:
                    try:
                        os.chmod(os.path.join(root, f), 0o666)
                    except OSError:
                        pass
            try:
                os.chmod(path, 0o777)
            except OSError:
                pass

        def click(t, x, y, button=1, hold=100):
            return [f"{t}:{x}:{y}:0", f"{t+hold}:{x}:{y}:{button}",
                    f"{t+2*hold}:{x}:{y}:0"]

        def drag(t, x0, y0, x1, y1):
            return [f"{t}:{x0}:{y0}:0", f"{t+100}:{x0}:{y0}:1",
                    f"{t+300}:{x1}:{y1}:1", f"{t+500}:{x1}:{y1}:0"]

        keys = ";".join(f"{ms}:{k}" for ms, k in
                        [(1200, "1c0d"), (2400, "1c0d")])
        mouse = ["0:600:340:0"]
        mouse += drag(3600, 10, 8, 50, 97)  # File -> Snapshot
        mouse += click(5200, 280, 166)      # One 1024x512 PCX
        try:
            set_readonly(game)
            r = self.execute(
                case, ["--game-dir", str(game)],
                env_extra={
                    "SIMEARTH_KEY_SCRIPT": keys,
                    "SIMEARTH_MOUSE_SCRIPT": ";".join(mouse),
                },
                seconds=25, timeout_margin=15)
            text = r["text"]
            issues, misses = analyze(text)
            fails = list(issues)
            if misses and not any("dispatch miss" in x for x in issues):
                fails.append(f"dispatch miss x{misses}")
            if r["rc"] != 3:
                fails.append(f"expected watchdog exit 3, got {r['rc']}")
            if "[watchdog]" not in text:
                fails.append("missing watchdog marker")
            if "mouse 50,97 buttons=1" not in text:
                fails.append("File -> Snapshot drag was not delivered")
            if "mouse 280,166 buttons=1" not in text:
                fails.append("Snapshot one-file click was not delivered")
            if not re.search(
                    r"\[DOS\] delete 'snap1\.pcx' \(cwd 'snap1\.pcx'\) -> ok",
                    text):
                fails.append("guest-initiated delete of cwd snap1.pcx not logged")
            run_dir = r["run"]
            if (run_dir / "snap1.pcx").exists():
                fails.append("cwd snap1.pcx still exists after guest delete")
            snap1a = run_dir / "snap1a.pcx"
            if not snap1a.is_file() or snap1a.read_bytes() != cwd_sentinel:
                fails.append("cwd snap1a.pcx collision sentinel was modified")
            snap2 = run_dir / "snap2.pcx"
            size = -1
            if not snap2.is_file():
                fails.append("retry did not create snap2.pcx in cwd")
            else:
                size = snap2.stat().st_size
                head = snap2.read_bytes()[:4]
                if size < 40000 or head[:3] != b"\x0a\x05\x01":
                    fails.append(f"snap2.pcx invalid/truncated ({size} bytes, head {head!r})")
            if not re.search(r"\[DOS\] create '[^']*snap2\.pcx' -> ok",
                             text, re.I):
                fails.append("snap2.pcx creation was not logged")
            game_snap = game / "snap1.pcx"
            if not game_snap.is_file() or game_snap.read_bytes() != game_sentinel:
                fails.append("game-dir snap1.pcx sentinel was deleted or modified")
            if (game / "snap2.pcx").exists():
                fails.append("snap2.pcx was written into the game directory")
            if dir_snapshot(game) != before:
                fails.append("read-only game directory changed during guest delete")
            self.report(
                "delete/" + name, fails,
                f"rc={r['rc']} cwd snap2.pcx={size} bytes, cwd delete=ok, "
                f"game-dir sentinel=unchanged")
        finally:
            restore_writable(game)

    def run(self):
        self.run_config_cases()
        self.run_resource_cases()
        self.run_readonly_save_case()
        self.run_delete_isolation_case()
        if dir_snapshot(self.src) != self.src_snapshot:
            self.failures += 1
            self.cases += 1
            print("FAIL source/original game directory was modified!")
        else:
            print(f"OK original game directory untouched: {self.src}")
        if self.failures:
            print(f"error_config_test: {self.failures} failure(s) across {self.cases} case(s)")
            return 1
        print(f"error_config_test: OK ({self.cases} cases)")
        return 0


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=str(ROOT / "build" / "Lovelock.exe"))
    ap.add_argument("--game-dir", default=os.environ.get("SIMEARTH_DIR", DEFAULT_GAME))
    ap.add_argument("--seconds", type=int, default=2,
                    help="watchdog seconds for normal boot/config cases")
    ap.add_argument("--only", default=None,
                    help="comma-separated section/case substrings to run "
                         "(e.g. readonly, config/bad_sound, config)")
    ap.add_argument("--verbose", action="store_true")
    test_clock.add_argument(ap)
    args = ap.parse_args()
    test_clock.configure(args)
    exe = Path(args.exe)
    game = Path(args.game_dir)
    if not exe.is_file():
        raise SystemExit(f"missing executable: {exe}")
    if not (game / "SIMEARTH.EXE").is_file():
        raise SystemExit(f"missing game files in: {game}")
    suite = Suite(exe, game, args.seconds, args.verbose, args.only)
    return suite.run()


if __name__ == "__main__":
    sys.exit(main())
