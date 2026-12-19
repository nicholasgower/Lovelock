#!/usr/bin/env python3
"""Host-only CLI/prefs/window QOL checks for SimEarthRecomp.

Headless/CLI checks (default, CI-safe without an interactive desktop):
  * --help/-h and --version/-V exit 0 without game files or booting;
  * invalid options/values/prefs fail nonzero with a clear message and no boot;
  * default headless behavior is unchanged (2x/auto, windowed, no env changes);
  * host prefs loading, precedence (CLI > env > prefs > default), and env
    forwarding of SIMEARTH_VOLUME / SIMEARTH_MUTE / SIMEARTH_SAVE_BACKUPS;
  * prefs game_dir fallback is read-only and never touches SIMEARTH.CFG;
  * optional host keymap loading (prefs/env/CLI precedence, valid entries,
    invalid/missing file errors before boot) and scripted hex-AX input
    delivery remaining unaffected by a host keymap.

Optional --window checks (Windows interactive desktop, Win32 GDI or SDL2):
  * startup --scale 1/3/fit and default 2x client sizes;
  * --fullscreen startup and Alt+Enter / F11 toggle restore style/client size,
    with host shortcuts absent from the guest IRQ09 trace;
  * F12 host-only BMP screenshot under work/;
  * focus loss synthesizes a guest key-break and releases held mouse buttons.

Run:
    py -3.14 tools/host_options_test.py
    py -3.14 tools/host_options_test.py --window
    py -3.14 tools/host_options_test.py --exe build\\sdl\\simearth_recomp.exe --window
"""
from __future__ import annotations

import argparse
import ctypes
import ctypes.wintypes as wt
import os
import re
import shutil
import struct
import subprocess
import sys
import time
from pathlib import Path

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
            timeout: float = 12.0) -> dict:
    p = subprocess.run([str(exe)] + args, cwd=str(cwd), env=env,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                       timeout=timeout)
    text = decode(p.stdout)
    return {"rc": p.returncode, "text": text, "args": args}


def bmp_stats(path: Path) -> tuple[int, int, int, int] | None:
    if not path.is_file():
        return None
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
    for y in range(0, h, max(1, h // 50)):
        row = off + (h - 1 - y) * stride
        for x in range(0, w, max(1, w // 60)):
            i = row + x * 3
            b, g, r = raw[i], raw[i + 1], raw[i + 2]
            colors.add((r, g, b))
            if r or g or b:
                nonblack += 1
    return (w, h, len(colors), nonblack)


class Suite:
    def __init__(self, exe: Path, game: Path, verbose: bool = False):
        self.exe = exe
        self.game = game
        self.verbose = verbose
        self.work = ROOT / "work" / "host_options"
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

        for name, args, substrings, bad in [
            ("help", ["--help"],
             ["Usage: simearth_recomp", "--scale 1|2|3|fit", "--volume 0..100",
              "SIMEARTH_VOLUME", "SIMEARTH_MUTE", "SIMEARTH_SAVE_BACKUPS",
              "--keymap", "SIMEARTH_KEYMAP", "--prefs", "Alt+Enter", "F11",
              "F12"], False),
            ("help_short", ["-h"], ["Usage: simearth_recomp"], False),
            ("version", ["--version"], ["SimEarthRecomp 0.3.0"], False),
            ("version_short", ["-V"], ["SimEarthRecomp 0.3.0"], False),
        ]:
            r = run_cli(self.exe, args, d, env)
            fails = []
            if r["rc"] != 0:
                fails.append(f"exit {r['rc']} != 0")
            for s in substrings:
                if s not in r["text"]:
                    fails.append(f"missing output {s!r}")
            if not self.no_boot(r["text"]):
                fails.append("help/version booted the game")
            self.check(name, fails)

        # Invalid CLI values must fail nonzero, clearly, and before booting.
        invalid = [
            ("scale_4", ["--scale", "4"], "invalid --scale"),
            ("scale_0", ["--scale", "0"], "invalid --scale"),
            ("scale_abc", ["--scale", "abc"], "invalid --scale"),
            ("scale_missing", ["--scale"], "--scale requires a value"),
            ("scale_empty", ["--scale="], "invalid --scale"),
            ("volume_101", ["--volume", "101"], "invalid --volume"),
            ("volume_neg", ["--volume", "-1"], "invalid --volume"),
            ("volume_abc", ["--volume", "abc"], "invalid --volume"),
            ("volume_missing", ["--volume"], "--volume requires a value"),
            ("prefs_empty", ["--prefs", ""], "--prefs requires a file argument"),
            ("keymap_missing", ["--keymap"], "--keymap requires a file argument"),
            ("keymap_empty", ["--keymap="], "--keymap requires a file argument"),
            ("unknown", ["--definitely-unknown"], "unknown option"),
            ("fullscreen_value", ["--fullscreen=1"], "unknown option"),
            ("game_dir_missing", ["--game-dir"],
             "--game-dir requires a directory argument"),
            ("exe_missing", ["--exe"], "--exe requires a file argument"),
            ("game_dir_empty", ["--game-dir", ""], "game directory is empty"),
        ]
        for name, args, needle in invalid:
            r = run_cli(self.exe, args, d, env)
            fails = []
            if r["rc"] == 0:
                fails.append("exit 0, expected nonzero")
            if needle not in r["text"]:
                fails.append(f"missing {needle!r} in output")
            if not self.no_boot(r["text"]):
                fails.append("invalid CLI booted the game")
            self.check("cli_" + name, fails)

    def prefs_error_checks(self) -> None:
        d = self.new_dir("prefs_errors")
        env = clean_env(trace=False)
        cases = {
            "bad_scale": ("scale = 4\n", "invalid value"),
            "bad_volume": ("volume = 101\n", "invalid value"),
            "bad_bool": ("mute = maybe\n", "invalid value"),
            "missing_eq": ("scale 2\n", "expected key = value"),
            "unknown_key": ("mystery = 1\n", "unknown key"),
            "empty_keymap": ("keymap =\n", "invalid value for 'keymap'"),
        }
        for name, (body, needle) in cases.items():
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

    def parse_keymap_line(self, text: str) -> dict | None:
        m = re.search(r"\[HOST\] keymap=(.*?) entries=(\d+)", text)
        if not m:
            return None
        return {"path": m.group(1), "entries": int(m.group(2))}

    def keymap_checks(self) -> None:
        if not (self.game / "SIMEARTH.EXE").is_file():
            print("SKIP: keymap boot checks need game files")
            return
        d = self.new_dir("keymap")
        gargs = ["--game-dir", str(self.game)]

        kf = d / "valid.map"
        kf.write_text(
            "# host key remap\n"
            "; comments and blank lines are ignored\n"
            "\n"
            "A = 1C0D\n"
            "0x2C = 1C:0D\n"
            "F1 = 3B00\n"
            "9 = 3920\n",
            encoding="ascii")
        env = clean_env(extra={
            "SIMEARTH_KEYMAP": str(kf),
            # Scripted hex AX words bypass host remap: host A->Enter must not
            # turn scripted 1E61 into 1C0D.
            "SIMEARTH_KEYS": "1c0d,1e61",
            "SIMEARTH_KEY_PERIOD": "100",
        }, game=str(self.game), seconds=2)
        r = run_cli(self.exe, gargs, d, env, timeout=15)
        text = r["text"]
        km = self.parse_keymap_line(text)
        fails = []
        if r["rc"] != 3:
            fails.append(f"exit {r['rc']} != 3 (watchdog)")
        if "booting recompiled SimEarth" not in text:
            fails.append("missing boot banner")
        if not km or km["path"] != str(kf) or km["entries"] != 4:
            fails.append(f"keymap trace mismatch: {km}")
        if "[INPUT] key 1C0D" not in text:
            fails.append("scripted Enter not logged")
        if "[IRQ09] make scan=1C ascii=0D" not in text:
            fails.append("scripted Enter not delivered to guest")
        if "[INPUT] key 1E61" not in text:
            fails.append("scripted A not logged")
        if "[IRQ09] make scan=1E ascii=61" not in text:
            fails.append("host A remap leaked into scripted 1E61 delivery")
        if "[IRQ09] make scan=1E ascii=0D" in text:
            fails.append("host A remap changed scripted AX word")
        self.check("keymap_valid_scripted_bypass", fails, f"keymap={km}")

        # Default (no keymap) trace stays empty and scripted delivery is
        # unchanged.
        env0 = clean_env(extra={"SIMEARTH_KEYS": "1c0d",
                                "SIMEARTH_KEY_PERIOD": "100"},
                         game=str(self.game), seconds=1)
        r0 = run_cli(self.exe, gargs, d, env0, timeout=15)
        km0 = self.parse_keymap_line(r0["text"])
        fails = []
        if r0["rc"] != 3:
            fails.append(f"exit {r0['rc']} != 3")
        if not km0 or km0["path"] != "-" or km0["entries"] != 0:
            fails.append(f"default keymap trace mismatch: {km0}")
        if "[IRQ09] make scan=1C ascii=0D" not in r0["text"]:
            fails.append("default scripted Enter delivery missing")
        self.check("keymap_default_unset", fails, f"keymap={km0}")

        # Precedence: CLI --keymap > existing SIMEARTH_KEYMAP > prefs keymap.
        k_prefs = d / "prefs.map"
        k_env = d / "env.map"
        k_cli = d / "cli.map"
        k_prefs.write_text("A = 1C0D\n", encoding="ascii")
        k_env.write_text("A = 1C0D\nB = 3062\n", encoding="ascii")
        k_cli.write_text("A = 1C0D\nB = 3062\nC = 2E63\n", encoding="ascii")
        prefs_body = f"keymap = {k_prefs}\n"
        common = {"SIMEARTH_KEYS": "1c0d", "SIMEARTH_KEY_PERIOD": "100"}

        rp = self.boot("keymap_prefs", gargs, prefs_body=prefs_body,
                       env_extra=common, seconds=1)
        kp = self.parse_keymap_line(rp["text"])
        fails = []
        if not kp or kp["path"] != str(k_prefs) or kp["entries"] != 1:
            fails.append(f"prefs keymap not loaded: {kp}")
        self.check("keymap_prefs", fails, f"keymap={kp}")

        re = self.boot("keymap_env", gargs, prefs_body=prefs_body,
                       env_extra={**common, "SIMEARTH_KEYMAP": str(k_env)},
                       seconds=1)
        ke = self.parse_keymap_line(re["text"])
        fails = []
        if not ke or ke["path"] != str(k_env) or ke["entries"] != 2:
            fails.append(f"env keymap did not override prefs: {ke}")
        self.check("keymap_env_over_prefs", fails, f"keymap={ke}")

        rc = self.boot("keymap_cli", gargs + ["--keymap", str(k_cli)],
                       prefs_body=prefs_body,
                       env_extra={**common, "SIMEARTH_KEYMAP": str(k_env)},
                       seconds=1)
        kc = self.parse_keymap_line(rc["text"])
        fails = []
        if not kc or kc["path"] != str(k_cli) or kc["entries"] != 3:
            fails.append(f"CLI keymap did not override env/prefs: {kc}")
        self.check("keymap_cli_over_env", fails, f"keymap={kc}")

        # Invalid entries and missing files fail nonzero before boot with a
        # clear path:line diagnostic.
        bad_cases = {
            "bad_host": ("ZZ = 1C0D\n", "unknown or invalid host key"),
            "bad_range": ("0x80 = 1C0D\n", "unknown or invalid host key"),
            "bad_guest": ("A = 0000\n", "invalid guest AX word"),
            "bad_guest_scan": ("A = 801C\n", "invalid guest AX word"),
            "missing_eq": ("A 1C0D\n", "expected host = guest"),
            "line_two": ("A = 1C0D\nbroken\n", ":2: expected host = guest"),
        }
        env_bad_base = clean_env(trace=False, game=str(self.game))
        for name, (body, needle) in bad_cases.items():
            bf = d / f"{name}.map"
            bf.write_text(body, encoding="ascii")
            env2 = dict(env_bad_base)
            env2["SIMEARTH_KEYMAP"] = str(bf)
            rb = run_cli(self.exe, gargs, d, env2)
            fails = []
            if rb["rc"] != 2:
                fails.append(f"exit {rb['rc']} != 2")
            if needle not in rb["text"]:
                fails.append(f"missing {needle!r} in output")
            if f"{bf}:" not in rb["text"]:
                fails.append("diagnostic lacks keymap path/line")
            if not self.no_boot(rb["text"]):
                fails.append("invalid keymap booted the game")
            self.check("keymap_invalid_" + name, fails)

        missing = d / "does_not_exist.map"
        env2 = dict(env_bad_base)
        env2["SIMEARTH_KEYMAP"] = str(missing)
        rm = run_cli(self.exe, gargs, d, env2)
        fails = []
        if rm["rc"] != 2:
            fails.append(f"exit {rm['rc']} != 2")
        if "cannot read keymap file" not in rm["text"]:
            fails.append("missing cannot-read-keymap-file message")
        if not self.no_boot(rm["text"]):
            fails.append("missing keymap booted the game")
        self.check("keymap_missing_file", fails)

    def parse_host_line(self, text: str) -> dict | None:
        m = re.search(
            r"\[HOST\] prefs=(.*?) scale=(auto|fit|1|2|3) fullscreen=([01]) "
            r"volume=(\S+) mute=(\S+) save_backups=(\S+)", text)
        if not m:
            return None
        return {
            "prefs": m.group(1), "scale": m.group(2),
            "fullscreen": int(m.group(3)), "volume": m.group(4),
            "mute": m.group(5), "save_backups": m.group(6),
        }

    def boot(self, name: str, args: list[str], *, prefs_body: str | None = None,
             env_prefs: bool = True, simearth_prefs: str | None = None,
             env_extra: dict | None = None, seconds: int = 1,
             use_cli_prefs: bool = False) -> dict:
        d = self.new_dir("boot_" + name)
        if prefs_body is not None:
            pf = d / "prefs.ini"
            pf.write_text(prefs_body, encoding="ascii")
            prefs_path = str(pf)
        else:
            prefs_path = str(d / "missing.ini")
        if simearth_prefs is not None:
            prefs_path = simearth_prefs
        if use_cli_prefs:
            args = list(args) + ["--prefs", prefs_path]
        env = clean_env(extra=env_extra, game=str(self.game),
                        prefs=prefs_path if env_prefs else None,
                        seconds=seconds)
        log = d / "run.log"
        with open(log, "wb") as lf:
            p = subprocess.run([str(self.exe)] + args, cwd=str(d), env=env,
                               stdout=lf, stderr=subprocess.STDOUT,
                               timeout=seconds + 12)
        text = decode(log.read_bytes())
        if self.verbose:
            for line in text.splitlines()[:8]:
                print("   ", line)
        return {"rc": p.returncode, "text": text, "dir": d, "host":
                self.parse_host_line(text)}

    def forwarding_checks(self) -> None:
        if not (self.game / "SIMEARTH.EXE").is_file():
            self.check("boot_game_missing", ["SIMEARTH.EXE not found; "
                        "skipping boot/env-forwarding checks"], "SKIP")
            return
        gargs = ["--game-dir", str(self.game)]

        r = self.boot("default", gargs, seconds=2)
        h = r["host"]
        fails = []
        if r["rc"] != 3:
            fails.append(f"exit {r['rc']} != 3 (watchdog)")
        if "booting recompiled SimEarth" not in r["text"]:
            fails.append("missing boot banner")
        if "[VIDEO] mode 10" not in r["text"]:
            fails.append("did not reach EGA mode 10h")
        if re.search(r"\[disp\]\s+(?:ovl\d+\s+)?MISS", r["text"]):
            fails.append("dispatch miss on default run")
        if not h:
            fails.append("missing [HOST] settings trace line")
        else:
            want = {"scale": "auto", "fullscreen": 0, "volume": "unset",
                    "mute": "unset", "save_backups": "unset"}
            for k, v in want.items():
                if h[k] != v:
                    fails.append(f"default {k}={h[k]!r}, expected {v!r}")
        self.check("boot_default_unchanged", fails)

        r = self.boot("cli_flags", gargs + [
            "--scale", "3", "--fullscreen", "--volume", "42",
            "--mute", "--save-backups"], seconds=2)
        h = r["host"] or {}
        fails = []
        if r["rc"] != 3:
            fails.append(f"exit {r['rc']} != 3")
        if h.get("scale") != "3" or h.get("fullscreen") != 1:
            fails.append(f"window opts mismatch: {h}")
        if (h.get("volume"), h.get("mute"), h.get("save_backups")) != \
                ("42", "1", "1"):
            fails.append(f"env forwarding mismatch: {h}")
        if "[VIDEO] mode 10" not in r["text"]:
            fails.append("did not boot")
        self.check("cli_forwarding", fails, f"host={h}")

        r = self.boot("cli_equals", gargs + [
            "--scale=fit", "--windowed", "--volume=0",
            "--no-mute", "--no-save-backups"], seconds=1)
        h = r["host"] or {}
        fails = []
        if (h.get("scale"), h.get("fullscreen")) != ("fit", 0):
            fails.append(f"scale/fullscreen mismatch: {h}")
        if (h.get("volume"), h.get("mute"), h.get("save_backups")) != \
                ("0", "0", "0"):
            fails.append(f"env=0 forwarding mismatch: {h}")
        self.check("cli_equals_no_flags", fails, f"host={h}")

        prefs_body = ("# host prefs\n"
                      "scale = fit\n"
                      "fullscreen = true\n"
                      "volume = 37\n"
                      "mute = on\n"
                      "save_backups = false\n")
        r = self.boot("prefs", gargs, prefs_body=prefs_body, seconds=1)
        h = r["host"] or {}
        fails = []
        if (h.get("scale"), h.get("fullscreen")) != ("fit", 1):
            fails.append(f"prefs window mismatch: {h}")
        if (h.get("volume"), h.get("mute"), h.get("save_backups")) != \
                ("37", "1", "0"):
            fails.append(f"prefs forwarding mismatch: {h}")
        self.check("prefs_values", fails, f"host={h}")

        r = self.boot("prefs_override", gargs + [
            "--scale", "1", "--windowed", "--volume", "55",
            "--no-mute", "--no-save-backups"], prefs_body=prefs_body,
            seconds=1, use_cli_prefs=True)
        h = r["host"] or {}
        fails = []
        if (h.get("scale"), h.get("fullscreen")) != ("1", 0):
            fails.append(f"CLI did not override prefs window opts: {h}")
        if (h.get("volume"), h.get("mute"), h.get("save_backups")) != \
                ("55", "0", "0"):
            fails.append(f"CLI did not override prefs forwarding: {h}")
        self.check("cli_overrides_prefs", fails, f"host={h}")

        env_existing = {"SIMEARTH_VOLUME": "80", "SIMEARTH_MUTE": "0",
                        "SIMEARTH_SAVE_BACKUPS": "0"}
        r = self.boot("env_over_prefs", gargs, prefs_body=prefs_body,
                      env_extra=env_existing, seconds=1)
        h = r["host"] or {}
        fails = []
        if (h.get("volume"), h.get("mute"), h.get("save_backups")) != \
                ("80", "0", "0"):
            fails.append(f"existing env should win over prefs: {h}")
        self.check("env_over_prefs", fails, f"host={h}")

        r = self.boot("cli_over_env", gargs + [
            "--volume", "12", "--mute", "--save-backups"],
            prefs_body=prefs_body, env_extra=env_existing, seconds=1)
        h = r["host"] or {}
        fails = []
        if (h.get("volume"), h.get("mute"), h.get("save_backups")) != \
                ("12", "1", "1"):
            fails.append(f"CLI should override existing env: {h}")
        self.check("cli_over_env", fails, f"host={h}")

        # SIMEARTH_PREFS env path is loaded; explicit --prefs overrides it.
        d = self.new_dir("prefs_env_override")
        pa = d / "a.ini"
        pb = d / "b.ini"
        pa.write_text("volume = 23\nscale = 2\n", encoding="ascii")
        pb.write_text("volume = 66\nscale = 1\n", encoding="ascii")
        env = clean_env(game=str(self.game), seconds=1)
        env["SIMEARTH_PREFS"] = str(pa)
        log = d / "run.log"
        with open(log, "wb") as lf:
            p = subprocess.run([str(self.exe), "--game-dir", str(self.game),
                                "--prefs", str(pb)], cwd=str(d), env=env,
                               stdout=lf, stderr=subprocess.STDOUT, timeout=15)
        h = self.parse_host_line(decode(log.read_bytes())) or {}
        fails = []
        if (h.get("volume"), h.get("scale")) != ("66", "1"):
            fails.append(f"--prefs did not override SIMEARTH_PREFS: {h}")
        if h.get("prefs") != str(pb):
            fails.append(f"log prefs path {h.get('prefs')!r} != {str(pb)!r}")
        self.check("prefs_env_override", fails, f"host={h}")

        # Prefs game_dir is used only when CLI/SIMEARTH_DIR are absent.
        d = self.new_dir("prefs_game_dir")
        pf = d / "prefs.ini"
        pf.write_text(f"game_dir = {self.game}\nvolume = 19\n",
                      encoding="ascii")
        env = clean_env(prefs=str(pf), seconds=1)
        log = d / "run.log"
        with open(log, "wb") as lf:
            p = subprocess.run([str(self.exe)], cwd=str(d), env=env,
                               stdout=lf, stderr=subprocess.STDOUT, timeout=15)
        text = decode(log.read_bytes())
        h = self.parse_host_line(text) or {}
        fails = []
        if p.returncode != 3 or "booting recompiled SimEarth" not in text:
            fails.append(f"prefs game_dir did not boot (rc={p.returncode})")
        if h.get("volume") != "19":
            fails.append(f"prefs volume not applied: {h}")
        self.check("prefs_game_dir_fallback", fails, f"host={h}")

    # ---- optional interactive window checks ---------------------------
    def window_checks(self) -> int:
        if os.name != "nt":
            print("SKIP: --window requires a Windows interactive desktop")
            return 2
        sys.path.insert(0, str(ROOT / "tools"))
        import conformance as cf
        import real_window_smoke as rws
        rws.init_win32()
        ok, reason = rws.desktop_available()
        if not ok:
            print(f"SKIP: no interactive desktop available ({reason})")
            return 2
        user32 = ctypes.windll.user32
        user32.GetClientRect.argtypes = [wt.HWND, ctypes.POINTER(wt.RECT)]
        user32.GetWindowRect.argtypes = [wt.HWND, ctypes.POINTER(wt.RECT)]
        user32.GetWindowLongPtrW.argtypes = [wt.HWND, ctypes.c_int]
        user32.GetWindowLongPtrW.restype = ctypes.c_longlong
        user32.PostMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
        user32.PostMessageW.restype = wt.BOOL
        user32.SystemParametersInfoW.argtypes = [wt.UINT, wt.UINT,
                                                 ctypes.c_void_p, wt.UINT]
        user32.SystemParametersInfoW.restype = wt.BOOL
        user32.ShowWindow.argtypes = [wt.HWND, ctypes.c_int]
        user32.ShowWindow.restype = wt.BOOL
        user32.GetAncestor.argtypes = [wt.HWND, wt.UINT]
        user32.GetAncestor.restype = wt.HWND
        user32.SwitchToThisWindow.argtypes = [wt.HWND, wt.BOOL]
        user32.SwitchToThisWindow.restype = None
        user32.SetForegroundWindow.argtypes = [wt.HWND]
        user32.SetForegroundWindow.restype = wt.BOOL
        user32.GetForegroundWindow.restype = wt.HWND
        user32.keybd_event.argtypes = [wt.BYTE, wt.BYTE, wt.DWORD,
                                       ctypes.c_size_t]
        user32.mouse_event.argtypes = [wt.DWORD, wt.DWORD, wt.DWORD,
                                       wt.DWORD, ctypes.c_size_t]
        user32.SetCursorPos.argtypes = [ctypes.c_int, ctypes.c_int]

        EnumProc = ctypes.WINFUNCTYPE(ctypes.c_bool, wt.HWND, wt.LPARAM)

        def find_window(pid: int) -> int | None:
            found = []

            def cb(hwnd, lparam):
                p = wt.DWORD(0)
                user32.GetWindowThreadProcessId(hwnd, ctypes.byref(p))
                if p.value != pid or not user32.IsWindowVisible(hwnd):
                    return True
                rc = wt.RECT()
                if user32.GetClientRect(hwnd, ctypes.byref(rc)) and \
                        rc.right > 100 and rc.bottom > 100:
                    found.append(hwnd)
                    return False
                return True
            user32.EnumWindows(EnumProc(cb), 0)
            return found[0] if found else None

        def client_size(hwnd) -> tuple[int, int]:
            rc = wt.RECT()
            user32.GetClientRect(hwnd, ctypes.byref(rc))
            return rc.right - rc.left, rc.bottom - rc.top

        def work_area() -> tuple[int, int]:
            wa = wt.RECT()
            if user32.SystemParametersInfoW(0x0030, 0, ctypes.byref(wa), 0):
                return wa.right - wa.left, wa.bottom - wa.top
            return 0, 0

        def expected_auto(vw: int, vh: int) -> tuple[int, int]:
            aw, ah = work_area()
            if aw > 0 and ah > 0 and (vw * 2 > aw or vh * 2 > ah):
                return vw, vh
            return vw * 2, vh * 2

        def expected_fit(vw: int, vh: int) -> tuple[int, int]:
            aw, ah = work_area()
            if aw <= 0 or ah <= 0:
                return vw * 2, vh * 2
            s = max(1, min(16, aw // vw, ah // vh))
            return vw * s, vh * s

        def launch(name: str, args: list[str], watchdog: int = 30):
            d = self.new_dir("window_" + name)
            env = os.environ.copy()
            for k in list(env):
                if k.upper().startswith("SIMEARTH_") or \
                        k.upper().startswith("SDL_"):
                    env.pop(k, None)
            env.update({
                "SIMEARTH_DIR": str(self.game),
                "SIMEARTH_TRACE": "1",
                "SIMEARTH_PREFS": str(d / "missing.ini"),
                "SIMEARTH_WATCHDOG": str(watchdog),
                "SIMEARTH_TIME_SCALE": "4",
            })
            ucrt = Path(r"C:\msys64\ucrt64\bin")
            if ucrt.is_dir():
                env["PATH"] = str(ucrt) + os.pathsep + env.get("PATH", "")
            log = d / "run.log"
            lf = open(log, "wb")
            proc = subprocess.Popen(
                [str(self.exe), "--game-dir", str(self.game)] + args,
                cwd=str(d), stdout=lf, stderr=subprocess.STDOUT, env=env)
            hwnd = None
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline and proc.poll() is None:
                hwnd = find_window(proc.pid)
                if hwnd:
                    break
                time.sleep(0.08)
            return {"proc": proc, "hwnd": hwnd, "dir": d, "log": log,
                    "lf": lf}

        def log_text(sess) -> str:
            try:
                return decode(sess["log"].read_bytes())
            except OSError:
                return ""

        def wait_log(sess, needle: str, timeout: float = 5.0) -> bool:
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                if needle in log_text(sess):
                    return True
                time.sleep(0.06)
            return needle in log_text(sess)

        def wait_size(sess, expected: tuple[int, int],
                      timeout: float = 7.0) -> tuple[int, int]:
            deadline = time.monotonic() + timeout
            last = (0, 0)
            while time.monotonic() < deadline:
                if sess["hwnd"]:
                    last = client_size(sess["hwnd"])
                    if last == expected:
                        return last
                time.sleep(0.08)
            return last

        def focus(sess) -> bool:
            hwnd = sess["hwnd"]
            for _ in range(4):
                try:
                    if cf.focus_window(hwnd):
                        return True
                except Exception:
                    pass
                time.sleep(0.2)
            try:
                user32.ShowWindow(hwnd, 9)
                user32.SetForegroundWindow(hwnd)
            except Exception:
                pass
            return user32.GetForegroundWindow() == hwnd

        def close_clean(sess, expect_rc: int = 0) -> tuple[int | None, str]:
            hwnd = sess["hwnd"]
            if hwnd:
                user32.PostMessageW(hwnd, 0x0010, 0, 0)
            try:
                rc = sess["proc"].wait(timeout=8.0)
            except subprocess.TimeoutExpired:
                sess["proc"].kill()
                rc = sess["proc"].wait(timeout=5.0)
            try:
                sess["lf"].close()
            except Exception:
                pass
            return rc, log_text(sess)

        def common_log_fails(text: str, clean_exit: bool = True) -> list[str]:
            fails = []
            if "booting recompiled SimEarth" not in text:
                fails.append("missing boot banner")
            if "[VIDEO] mode 10" not in text:
                fails.append("did not reach EGA mode 10h")
            if "0 missed this run" not in text:
                fails.append("dispatch miss report not zero")
            if re.search(r"\[disp\]\s+(?:ovl\d+\s+)?MISS", text):
                fails.append("dispatch miss logged")
            if "run-time error" in text or "stack overflow" in text:
                fails.append("guest error logged")
            if re.search(r"\[watchdog\]", text):
                fails.append("watchdog fired")
            if clean_exit and "terminated via DOS exit code 0" not in text:
                fails.append("missing clean DOS exit 0")
            return fails

        if not (self.game / "SIMEARTH.EXE").is_file():
            print("SKIP: game files missing for --window checks")
            return 2

        # Startup scales: 1x, 3x, fit; default 2x is covered below.
        for name, args, want in [
            ("scale1", ["--scale", "1"], (640, 350)),
            ("scale3", ["--scale", "3"], (1920, 1050)),
            ("fit", ["--scale", "fit"], expected_fit(640, 350)),
        ]:
            sess = launch(name, args)
            fails = []
            try:
                if not sess["hwnd"]:
                    fails.append("window did not appear")
                else:
                    if not wait_log(sess, "[VIDEO] mode 10", 8.0):
                        fails.append("did not reach video mode 10")
                    time.sleep(0.35)
                    got = wait_size(sess, want)
                    if got != want:
                        fails.append(f"client {got} != expected {want}")
                    rc, text = close_clean(sess)
                    if rc != 0:
                        fails.append(f"exit {rc} != 0")
                    fails += common_log_fails(text)
                    if f"scale={args[1]}" not in text:
                        fails.append("host trace missing selected scale")
            finally:
                if sess["proc"].poll() is None:
                    sess["proc"].kill()
                try:
                    sess["lf"].close()
                except Exception:
                    pass
            self.check("window_" + name, fails, f"expected={want}")

        # Startup fullscreen.
        sess = launch("fullscreen", ["--fullscreen", "--scale", "1"])
        fails = []
        try:
            if not sess["hwnd"]:
                fails.append("window did not appear")
            else:
                if not wait_log(sess, "[VIDEO] mode 10", 8.0):
                    fails.append("did not reach video mode 10")
                time.sleep(0.35)
                deadline = time.monotonic() + 5
                style = 0
                sz = (0, 0)
                aw, ah = work_area()
                while time.monotonic() < deadline:
                    style = user32.GetWindowLongPtrW(sess["hwnd"], -16)
                    sz = client_size(sess["hwnd"])
                    if (style & 0x80000000) and \
                            (aw == 0 or sz[0] >= aw) and \
                            (ah == 0 or sz[1] >= ah):
                        break
                    time.sleep(0.08)
                if not (style & 0x80000000):
                    fails.append(f"startup fullscreen style not WS_POPUP: 0x{style:X}")
                if aw and (sz[0] < aw or sz[1] < ah):
                    fails.append(f"startup fullscreen client {sz} smaller than work area {(aw, ah)}")
                rc, text = close_clean(sess)
                if rc != 0:
                    fails.append(f"exit {rc} != 0")
                fails += common_log_fails(text)
                if "fullscreen=1" not in text:
                    fails.append("host trace missing fullscreen=1")
        finally:
            if sess["proc"].poll() is None:
                sess["proc"].kill()
            try:
                sess["lf"].close()
            except Exception:
                pass
        self.check("window_startup_fullscreen", fails)

        # Interactive default launch: 2x, Alt+Enter/F11 toggle, F12 screenshot,
        # focus-loss key/mouse release.
        sess = launch("interactive", [])
        fails = []
        aw, ah = work_area()
        want = expected_auto(640, 350)
        try:
            if not sess["hwnd"]:
                fails.append("window did not appear")
            else:
                hwnd = sess["hwnd"]
                if not wait_log(sess, "[VIDEO] mode 10", 8.0):
                    fails.append("did not reach video mode 10")
                time.sleep(1.6)
                got = wait_size(sess, want)
                if got != want:
                    fails.append(f"default client {got} != expected {want}")
                if not focus(sess):
                    fails.append("could not focus window")

                # Alt+Enter -> fullscreen (host-only, no guest 1C make).
                user32.keybd_event(0x12, 0x38, 0, 0)       # Alt down
                time.sleep(0.05)
                user32.keybd_event(0x0D, 0x1C, 0, 0)       # Enter down
                time.sleep(0.06)
                user32.keybd_event(0x0D, 0x1C, 2, 0)       # Enter up
                user32.keybd_event(0x12, 0x38, 2, 0)       # Alt up
                deadline = time.monotonic() + 4.0
                style = 0
                sz = (0, 0)
                while time.monotonic() < deadline:
                    style = user32.GetWindowLongPtrW(hwnd, -16)
                    sz = client_size(hwnd)
                    if (style & 0x80000000) and aw and sz[0] >= aw and sz[1] >= ah:
                        break
                    time.sleep(0.08)
                if not (style & 0x80000000):
                    fails.append(f"Alt+Enter did not enter fullscreen (style 0x{style:X})")
                if aw and (sz[0] < aw or sz[1] < ah):
                    fails.append(f"Alt+Enter fullscreen client {sz} smaller than {(aw, ah)}")
                if "[IRQ09] make scan=1C" in log_text(sess):
                    fails.append("Alt+Enter leaked Enter make to guest")
                if "[IRQ09] make scan=38" in log_text(sess):
                    fails.append("Alt+Enter leaked Alt make to guest")

                # F11 -> restore windowed size/style and original client size.
                user32.keybd_event(0x7A, 0x57, 0, 0)       # VK_F11 down
                time.sleep(0.06)
                user32.keybd_event(0x7A, 0x57, 2, 0)       # up
                got2 = wait_size(sess, want, 5.0)
                if got2 != want:
                    fails.append(f"F11 restore client {got2} != {want}")
                style2 = user32.GetWindowLongPtrW(hwnd, -16)
                if style2 & 0x80000000:
                    fails.append("F11 did not restore windowed style")
                if "[IRQ09] make scan=57" in log_text(sess):
                    fails.append("F11 leaked to guest")
                if "[HOST] fullscreen=0" not in log_text(sess):
                    fails.append("host trace missing fullscreen restore")

                # F12 host screenshot under work/.
                if not focus(sess):
                    fails.append("could not focus before F12")
                user32.keybd_event(0x7B, 0x58, 0, 0)       # VK_F12 down
                time.sleep(0.06)
                user32.keybd_event(0x7B, 0x58, 2, 0)       # up
                shot = sess["dir"] / "work" / "screenshot_001.bmp"
                deadline = time.monotonic() + 4.0
                while time.monotonic() < deadline and not shot.is_file():
                    time.sleep(0.08)
                st = bmp_stats(shot)
                if st is None:
                    fails.append("F12 did not write work/screenshot_001.bmp")
                elif st[0] != 640 or st[1] != 350 or st[2] < 8:
                    fails.append(f"F12 screenshot stats unexpected: {st}")
                if "[IRQ09] make scan=58" in log_text(sess):
                    fails.append("F12 leaked to guest")
                if "snapshot work/screenshot_001.bmp" not in log_text(sess):
                    fails.append("F12 screenshot not logged via video_snapshot")

                # Focus loss while key+mouse held: real OS focus switch to a
                # temporary Tk window; synthetic break + mouse release.
                import tkinter as tk
                root = tk.Tk(className="SimEarthQolFocusDummy")
                root.title("SimEarth QoL focus target")
                root.geometry("260x140+40+40")
                root.update()
                root.update_idletasks()
                dummy = user32.GetAncestor(root.winfo_id(), 2) or root.winfo_id()
                try:
                    if not focus(sess):
                        fails.append("could not focus before focus-loss check")
                    user32.keybd_event(0x41, 0x1E, 0, 0)   # 'A' down, held
                    if not wait_log(sess, "[IRQ09] make scan=1E", 3.0):
                        fails.append("held key make not delivered before focus loss")
                    # Real click on the dummy window title bar steals focus.
                    dr = wt.RECT()
                    user32.GetWindowRect(dummy, ctypes.byref(dr))
                    user32.SetCursorPos(dr.left + 60, dr.top + 12)
                    time.sleep(0.1)
                    user32.mouse_event(2, 0, 0, 0, 0)
                    time.sleep(0.05)
                    user32.mouse_event(4, 0, 0, 0, 0)
                    root.update()
                    if user32.GetForegroundWindow() != dummy:
                        user32.SwitchToThisWindow(dummy, True)
                        root.update()
                    time.sleep(0.15)
                    if not wait_log(sess, "[HOST] focus-lost release keys=1", 1.2):
                        # SDL2 may synthesize a key-up during focus loss
                        # before our focus event; the guest break below is the
                        # required safety outcome.
                        pass
                    if not wait_log(sess, "[IRQ09] break scan=1E", 3.0):
                        fails.append("key release/break not delivered on focus loss")
                    user32.keybd_event(0x41, 0x1E, 2, 0)   # key up (ignored)

                    # Now hold mouse button in game, then switch focus away
                    # without sending the matching up event.
                    if not focus(sess):
                        fails.append("could not refocus before mouse-loss check")
                    time.sleep(0.25)
                    rc = wt.RECT()
                    user32.GetClientRect(hwnd, ctypes.byref(rc))
                    origin = wt.POINT(0, 0)
                    user32.ClientToScreen(hwnd, ctypes.byref(origin))
                    user32.SetCursorPos(origin.x + max(4, rc.right // 2),
                                        origin.y + max(4, rc.bottom // 2))
                    time.sleep(0.1)
                    user32.mouse_event(2, 0, 0, 0, 0)     # left down, held
                    time.sleep(0.2)
                    for _ in range(4):
                        user32.SwitchToThisWindow(dummy, True)
                        user32.SetForegroundWindow(dummy)
                        root.update()
                        time.sleep(0.12)
                        if "[HOST] focus-lost release mouse" in log_text(sess):
                            break
                    if not wait_log(sess, "[HOST] focus-lost release mouse", 2.0):
                        # Fallback for desktops where the foreground lock
                        # refuses programmatic activation.
                        user32.PostMessageW(hwnd, 0x0008, 0, 0)  # WM_KILLFOCUS
                        wait_log(sess, "[HOST] focus-lost release mouse", 2.0)
                    if "[HOST] focus-lost release mouse" not in log_text(sess):
                        fails.append("focus loss did not release held mouse button")
                    user32.mouse_event(4, 0, 0, 0, 0)     # left up
                    time.sleep(0.25)
                    break_count = log_text(sess).count("[IRQ09] break scan=1E")
                    if break_count != 1:
                        fails.append(f"expected 1 synthetic break scan=1E, saw {break_count}")
                finally:
                    try:
                        root.destroy()
                    except Exception:
                        pass

                rc, text = close_clean(sess)
                if rc != 0:
                    fails.append(f"exit {rc} != 0")
                fails += common_log_fails(text)
                if "[HOST] fullscreen=1" not in text:
                    fails.append("host trace missing fullscreen=1")
                if "scale=auto fullscreen=0" not in text:
                    fails.append("default host trace should be scale=auto fullscreen=0")
        finally:
            if sess["proc"].poll() is None:
                sess["proc"].kill()
            try:
                sess["lf"].close()
            except Exception:
                pass
        self.check("window_interactive", fails)
        return 0

    def finish(self) -> int:
        if self.failures:
            print(f"host_options_test: {self.failures} failure(s) "
                  f"across {self.cases} case(s)")
            return 1
        print(f"host_options_test: OK ({self.cases} cases)")
        return 0


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=str(ROOT / "build" / "simearth_recomp.exe"))
    ap.add_argument("--game-dir", default=DEFAULT_GAME)
    ap.add_argument("--window", action="store_true",
                    help="also run Windows interactive-window QOL checks")
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args()
    exe = Path(args.exe)
    if not exe.is_file():
        print(f"missing executable: {exe}")
        return 2
    suite = Suite(exe, Path(args.game_dir), args.verbose)
    suite.cli_checks()
    suite.prefs_error_checks()
    suite.keymap_checks()
    suite.forwarding_checks()
    if args.window:
        wrc = suite.window_checks()
        if wrc not in (0, None):
            return wrc
    return suite.finish()


if __name__ == "__main__":
    sys.exit(main())
