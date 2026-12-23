#!/usr/bin/env python3
"""Scripted sound-mode probe for Lovelock.

Creates temporary game directories under work/audio_tests/ (hard-linked copies
of the installed game files, never editing the original install), writes a
SIMEARTH.CFG with each SimEarth sound-mode letter, runs the recompiled
executable headlessly with tracing, and checks the lifted config/driver
behaviour documented in docs/AUDIO.md.

Accepted Sound Mode letters (parser fn_03BD3 / fn_037E4, upper or lower case):
  I  internal PC speaker (PIT ch2 + port 61)
  N  no sound
  A  AdLib (OPL2 at 0x388/0x389)
  B  Sound Blaster (same OPL2 path as A in this build)
  C  Covox Sound Master (AY-3-8910/8930 at 0x220/0x240/0x280/0x2C0)
  T  Tandy (SN76489 at 0xC0)
Other letters print "Bad sound mode in configuration file" and exit 1.
"""
from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

import test_clock
import test_settings  # noqa: F401  (keeps the player's settings out)

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_GAME = r"C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth"

# expected timer-ISR entry, port-model signature, description
CASES = [
    ("I", "internal PC speaker", "22C9:0473", "pit", None),
    ("N", "no sound",          None,         "none", None),
    ("A", "AdLib OPL2",        "22C9:0596", "adlib", None),
    ("B", "Sound Blaster",     "22C9:0596", "adlib", None),
    ("C", "Covox Sound Master", "22C9:06F8", "covox", "0220"),
    ("T", "Tandy SN76489",     "22C9:0840", "tandy", None),
]
LOWER = {"i": "I", "n": "N", "a": "A", "b": "B", "c": "C", "t": "T"}
INVALID = ["D", "x"]
# The game exits by itself after its 15 s boot limit or the measured time; one
# that has not by then is stuck beyond the reach of its own watchdog.
HANG_SECONDS = 15 + 15


def log_path(tag: str) -> Path:
    return ROOT / "work" / "audio_tests" / f"log_{tag}.txt"


def launch(exe: Path, game: Path, log: Path, env_extra: dict[str, str],
           seconds: int, ready: str, args: tuple[str, ...] = ()):
    """Run the game for `seconds`; on the wall clock they start when `ready`
    ("sound" or "video") is, because a busy PC boots slowly.

    Returns (exit code or None if it hung, log text)."""
    env = {k: v for k, v in os.environ.items() if k != "SIMEARTH_SOUND"}
    env.update({"SIMEARTH_TRACE": "1", "SIMEARTH_HEADLESS": "1",
                "SIMEARTH_WATCHDOG": str(seconds), **test_clock.env()})
    env.update(env_extra)
    if test_clock.REAL_TIME.items() <= env.items():
        env["SIMEARTH_WATCHDOG_FROM"] = ready
    with open(log, "wb") as lf:
        try:
            rc = subprocess.run([str(exe), "--game-dir", str(game), *args],
                                cwd=str(ROOT), stdout=lf,
                                stderr=subprocess.STDOUT, env=env,
                                timeout=seconds + HANG_SECONDS).returncode
        except subprocess.TimeoutExpired:
            rc = None
    return rc, read_log(log)


def boot_failure(rc: int | None, text: str) -> str | None:
    """Why the game never got to the part under test, or None."""
    stalled = re.search(r"\[watchdog\] boot stalled: ([^\r\n]*)", text)
    if rc is not None and not stalled:
        return None
    before = text.split("[watchdog]")[0].rstrip().splitlines()
    why = f"boot stalled: {stalled.group(1)}" if stalled else "hung"
    return f"{why}; {len(text)} bytes of log, last line: {before[-1] if before else '(empty)'}"


def report(log: Path, label: str, fails: list[str]) -> int:
    """Print the result.  The log of a failure is kept: reruns use new names."""
    print(f"{'PASS' if not fails else 'FAIL'} Sound Mode {label}")
    for f in fails:
        print("    FAIL:", f)
    if fails:
        kept = log.parent / "failed" / f"{time.strftime('%Y%m%d-%H%M%S')}_{log.name}"
        kept.parent.mkdir(exist_ok=True)
        shutil.copyfile(log, kept)
        print("    log:", kept.relative_to(ROOT))
    return len(fails)


def make_game_dir(base: Path, src: Path, sound: str) -> None:
    if base.exists():
        shutil.rmtree(base)
    base.mkdir(parents=True)
    for f in src.iterdir():
        if not f.is_file() or f.name.upper() == "SIMEARTH.CFG":
            continue
        dst = base / f.name
        try:
            os.link(f, dst)
        except OSError:
            shutil.copyfile(f, dst)
    (base / "SIMEARTH.CFG").write_bytes(
        f"Display Mode: E\r\nSound Mode: {sound}\r\n".encode("ascii"))


def read_log(path: Path) -> str:
    raw = path.read_bytes()
    try:
        return raw.decode("utf-8")
    except UnicodeDecodeError:
        return raw.decode("latin-1", "replace")


def parse_ports(text: str):
    m = re.search(
        r"\[AUDIO\] ports: adlib=(\d+)/(\d+)\(c([0-9A-F]{2})\) "
        r"covox=(\d+)/(\d+)@([0-9A-F]{4}) tandy=(\d+)\(last=([0-9A-F]{2})\)",
        text)
    if not m:
        return None
    return {
        "adlib_w": int(m.group(1)), "adlib_r": int(m.group(2)),
        "adlib_status": m.group(3),
        "covox_w": int(m.group(4)), "covox_r": int(m.group(5)),
        "covox_base": m.group(6),
        "tandy_w": int(m.group(7)), "tandy_last": m.group(8),
    }


def parse_timer_dispatches(text: str):
    """INT 08h calls, on the wall clock only those after the driver (or video
    mode) was ready."""
    end = re.search(r"\[IRQ\] timer_dispatches=(\d+)", text)
    start = re.search(r"\[watchdog\] \w+ ready at \d+ ms timer_dispatches=(\d+)", text)
    return int(end.group(1)) - (int(start.group(1)) if start else 0) if end else None


def check_run(sound: str, kind: str, isr: str | None,
              covox_base: str | None, text: str, rc: int | None,
              seconds: int = 2, time_scale: int = 1):
    stalled = boot_failure(rc, text)
    if stalled:
        return [stalled]        # everything else would only repeat it
    fails = []
    if rc != 3:
        fails.append(f"exit code {rc}, expected watchdog 3")
    if "booting recompiled SimEarth" not in text:
        fails.append("missing boot banner")
    if "[VIDEO] mode 10" not in text:
        fails.append("did not reach EGA mode 10h")
    if "Bad sound mode" in text or "Bad 'Display Mode'" in text:
        fails.append("config parser rejected the mode")
    if "[AUDIO] master volume=100% mute=0" not in text:
        fails.append("missing/default master volume log line")
    for pat, label in [
        (r"\[disp\]\s+(?:ovl\d+\s+)?MISS", "dispatch miss"),
        (r"\[DOS\] unhandled INT 21h", "unhandled INT 21h"),
        (r"\[INT10\] unhandled", "unhandled INT 10h"),
        (r"\[INT16\] unhandled", "unhandled INT 16h"),
        (r"\[MOUSE\] unhandled", "unhandled INT 33h"),
        (r"\[INT [0-9A-F]{2}\].*unhandled", "unhandled INT vector"),
        (r"\[PORT\] (?:in|out)", "unhandled port I/O"),
        (r"\[chkstk\] FAIL", "stack probe failure"),
        (r"run-time error", "guest runtime error"),
        (r"stack overflow", "guest stack overflow"),
    ]:
        if re.search(pat, text):
            fails.append(label)
    if isr and f"[disp] {isr} -> (resident)" not in text:
        fails.append(f"sound timer ISR {isr} not dispatched")
    if not isr and "[disp] 22C9:" in text:
        fails.append("silent mode dispatched a sound timer ISR")
    if kind == "pit":
        if "[PIT] port61=23" not in text or "[PIT] ch2 divisor=4096" not in text:
            fails.append("PC speaker init sequence missing")
        if parse_ports(text) is not None:
            fails.append("unexpected sound-card port activity")
    elif kind == "none":
        if "[PIT] ch2 divisor=" in text:
            fails.append("silent mode programmed PIT channel 2")
        if parse_ports(text) is not None:
            fails.append("unexpected sound-card port activity")
    else:
        ports = parse_ports(text)
        if ports is None:
            fails.append("missing sound-card port summary")
        else:
            if kind == "adlib":
                ok = (ports["adlib_w"] > 0 and ports["adlib_r"] > 0 and
                      ports["covox_w"] == 0 and ports["tandy_w"] == 0)
            elif kind == "covox":
                ok = (ports["covox_w"] > 0 and ports["covox_r"] > 0 and
                      ports["adlib_w"] == 0 and ports["tandy_w"] == 0 and
                      ports["covox_base"] == covox_base)
            else:  # tandy
                ok = (ports["tandy_w"] > 0 and
                      ports["adlib_w"] == 0 and ports["covox_w"] == 0)
            if not ok:
                fails.append(f"port model mismatch: {ports}")
    # PIT channel 0 / INT 08h scheduling: sound drivers reprogram channel 0 to
    # divisor 0x4800 (~64.7 Hz) and chain to the old 18.2 Hz timer hook on a
    # 0x4800 carry; mode N leaves the BIOS default 18.2 Hz rate alone.
    has_sound_driver = kind in ("pit", "adlib", "covox", "tandy")
    if has_sound_driver:
        if "[PIT] ch0 divisor=18432" not in text:
            fails.append("sound driver did not program PIT0 divisor 0x4800")
        expected = 64.73 * seconds * time_scale
    else:
        if "[PIT] ch0 divisor=18432" in text:
            fails.append("silent mode N changed PIT0 from the BIOS rate")
        expected = 18.2065 * seconds * time_scale
    dispatches = parse_timer_dispatches(text)
    if dispatches is None:
        fails.append("missing timer_dispatches report")
    else:
        # Lower bound catches the old bug of dispatching at the fixed BIOS
        # 18.2 Hz rate when a sound driver programmed PIT0 to 64.7 Hz.  The
        # upper bound is loose because headless trace/watchdog teardown runs
        # while the main thread is still dispatching timer ticks.
        low = (0.45 if has_sound_driver else 0.65) * expected
        high = (2.0 if has_sound_driver else 1.5) * expected
        if not (low <= dispatches <= high):
            fails.append(
                f"timer_dispatches={dispatches} outside expected ~{expected:.0f} "
                f"({low:.0f}..{high:.0f}, PIT0 rate "
                f"{64.73 if has_sound_driver else 18.2065:.2f} Hz "
                f"x {seconds}s x {time_scale})")
    return fails


def run_case(exe: Path, game: Path, sound: str, kind: str, isr: str | None,
             covox_base: str | None, seconds: int, verbose: bool):
    tag = f"{ord(sound):02X}"
    d = ROOT / "work" / "audio_tests" / f"case_{tag}"
    log = log_path(tag)
    make_game_dir(d, game, sound)
    # Both timer rates are also checked against the wall clock.
    clock = test_clock.REAL_TIME if sound in "IN" else {}
    rc, text = launch(
        exe, d, log, {"SIMEARTH_SNAP_MS": "800", "SIMEARTH_VOLUME": "100",
                      "SIMEARTH_MUTE": "0", **clock},
        seconds, "video" if kind == "none" else "sound",
        ("--sound", "pc") if sound.upper() == "I" else ())
    fails = check_run(sound, kind, isr, covox_base, text, rc, seconds)
    if verbose or fails:
        for line in text.splitlines():
            if any(k in line for k in ("[AUDIO]", "[PIT]", "[disp] 22C9",
                                       "Bad sound", "unhandled")):
                print(f"    {line}")
    return fails


def run_scale_case(exe: Path, game: Path, sound: str, kind: str,
                   isr: str | None, covox_base: str | None, seconds: int,
                   time_scale: int, verbose: bool):
    """Run a live sound-mode case with SIMEARTH_TIME_SCALE set and validate
    that the PIT0/INT08 rate scales consistently with the guest clock."""
    tag = f"scale{time_scale}_{ord(sound):02X}"
    d = ROOT / "work" / "audio_tests" / f"case_{tag}"
    log = log_path(tag)
    make_game_dir(d, game, sound)
    rc, text = launch(
        exe, d, log, {"SIMEARTH_SNAP_MS": "800", "SIMEARTH_VOLUME": "100",
                      "SIMEARTH_MUTE": "0", "SIMEARTH_TIME_SCALE": str(time_scale)},
        seconds, "video" if kind == "none" else "sound",
        ("--sound", "pc") if sound.upper() == "I" else ())
    fails = check_run(sound, kind, isr, covox_base, text, rc,
                      seconds, time_scale)
    if verbose or fails:
        for line in text.splitlines():
            if any(k in line for k in ("[AUDIO]", "[PIT] ch0", "[IRQ]",
                                       "Bad sound", "unhandled")):
                print(f"    {line}")
    return fails


def run_volume_case(exe: Path, game: Path, tag: str, volume: str, mute: str,
                    expect_vol: int, expect_mute: int,
                    seconds: int, verbose: bool):
    """Live standalone SIMEARTH_VOLUME/SIMEARTH_MUTE env path with clamp."""
    d = ROOT / "work" / "audio_tests" / f"case_{tag}"
    log = log_path(tag)
    make_game_dir(d, game, "I")
    rc, text = launch(exe, d, log, {
        "SIMEARTH_SNAP_MS": "800",
        "SIMEARTH_VOLUME": volume, "SIMEARTH_MUTE": mute,
        "SIMEARTH_GAIN_SPEAKER": "150", "SIMEARTH_GAIN_ADLIB": "999",
        "SIMEARTH_BALANCE": "-40", "SIMEARTH_MONO": "1",
        "SIMEARTH_LIMITER": "1",
    }, seconds, "sound", ("--sound", "pc"))
    expected = f"[AUDIO] master volume={expect_vol}% mute={expect_mute}"
    fails = check_run("I", "pit", "22C9:0473", None, text, rc, seconds)
    fails = [f for f in fails if f != "missing/default master volume log line"]
    if expected not in text:
        fails.append(f"missing expected log line '{expected}'")
    if ("[AUDIO] mixer speaker=150 adlib=200 covox=100 tandy=100 balance=-40 "
            "mono=1 limiter=1") not in text:
        fails.append("missing expected mixer log line")
    if verbose or fails:
        for line in text.splitlines():
            if any(k in line for k in ("[AUDIO]", "[PIT] ch0", "unhandled")):
                print(f"    {line}")
    return fails


def run_invalid(exe: Path, game: Path, sound: str, seconds: int, verbose: bool):
    tag = f"inv_{ord(sound):02X}"
    d = ROOT / "work" / "audio_tests" / f"case_{tag}"
    log = log_path(tag)
    make_game_dir(d, game, sound)
    rc, text = launch(exe, d, log, {}, seconds, "video")
    fails = []
    if rc != 1:
        fails.append(f"exit code {rc}, expected 1")
    if "Bad sound mode in configuration file" not in text:
        fails.append("missing Bad sound mode message")
    if verbose or fails:
        for line in text.splitlines():
            if "Bad sound" in line or "configuration" in line:
                print(f"    {line}")
    return fails


def find_vcvars() -> Path | None:
    cands = [
        Path(os.environ.get("ProgramFiles", "")) /
        r"Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat",
        Path(os.environ.get("ProgramFiles(x86)", "")) /
        r"Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat",
        Path(os.environ.get("ProgramFiles", "")) /
        r"Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat",
        Path(os.environ.get("ProgramFiles", "")) /
        r"Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat",
        Path(os.environ.get("ProgramFiles", "")) /
        r"Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat",
        Path(os.environ.get("ProgramFiles(x86)", "")) /
        r"Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat",
    ]
    vc = os.environ.get("VCVARS")
    if vc and Path(vc).exists():
        return Path(vc)
    for c in cands:
        if c.is_file():
            return c
    return None


def run_unit_checks(verbose: bool) -> tuple[int, int]:
    """Compile tools/audio_unit.c against src/recomp/audio.c offline and run it."""
    work = ROOT / "work" / "audio_tests"
    obj = work / "obj"
    obj.mkdir(parents=True, exist_ok=True)
    exe = work / "audio_unit.exe"
    vcvars = find_vcvars()
    if vcvars is not None:
        bat = work / "build_audio_unit.bat"
        bat.write_text(
            "@echo off\r\n"
            f'call "{vcvars}" >nul 2>&1\r\n'
            "if errorlevel 1 exit /b 1\r\n"
            "cl /nologo /std:c11 /DAUDIO_OFFLINE_TEST "
            "/I src /I src\\recomp "
            "/Fe:work\\audio_tests\\audio_unit.exe "
            "/Fo:work\\audio_tests\\obj\\ "
            "tools\\audio_unit.c src\\recomp\\audio.c\r\n",
            encoding="ascii")
        cp = subprocess.run(["cmd", "/c", str(bat)], cwd=str(ROOT),
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if cp.returncode != 0 or not exe.exists():
            print("FAIL audio_unit build")
            print(cp.stdout.decode("latin-1", "replace"))
            return 0, 1
    else:
        # Fallback for MSYS2 gcc environments without the MSVC toolchain.
        gcc = shutil.which("gcc") or (
            r"C:\msys64\ucrt64\bin\gcc.exe"
            if Path(r"C:\msys64\ucrt64\bin\gcc.exe").is_file() else None)
        if not gcc:
            print("FAIL audio_unit build: no MSVC vcvars64.bat or gcc found")
            return 0, 1
        cp = subprocess.run(
            [gcc, "-std=c11", "-O2", "-ffp-contract=off", "-DAUDIO_OFFLINE_TEST",
             "-I", "src", "-I", "src/recomp",
             "-o", str(exe), "tools/audio_unit.c", "src/recomp/audio.c"],
            cwd=str(ROOT), stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if cp.returncode != 0:
            print("FAIL audio_unit build")
            print(cp.stdout.decode("latin-1", "replace"))
            return 0, 1
    cp = subprocess.run([str(exe), "work/audio_tests"], cwd=str(ROOT),
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    text = cp.stdout.decode("latin-1", "replace")
    for line in text.splitlines():
        if verbose or not line.startswith("PASS "):
            print("    " + line)
    checks = fails = 0
    m = re.search(r"audio_unit: (\d+) checks, (\d+) failures", text)
    if m:
        checks, fails = int(m.group(1)), int(m.group(2))
    else:
        fails = 1
    if cp.returncode != 0 and fails == 0:
        fails = 1
    if not verbose and fails == 0:
        print(f"PASS audio_unit offline synthesis ({checks} checks)")
    return checks, fails


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=str(ROOT / "build" / "Lovelock.exe"))
    ap.add_argument("--game-dir", default=os.environ.get(
        "SIMEARTH_DIR", DEFAULT_GAME))
    ap.add_argument("--seconds", type=int, default=2)
    ap.add_argument("--only", help="comma-separated sound-mode letters")
    ap.add_argument("--no-unit", action="store_true",
                    help="skip the offline synthesis unit checks")
    ap.add_argument("--verbose", action="store_true")
    test_clock.add_argument(ap)
    args = ap.parse_args()
    test_clock.configure(args)

    exe = Path(args.exe)
    game = Path(args.game_dir)
    (ROOT / "work" / "audio_tests").mkdir(parents=True, exist_ok=True)
    only = set(args.only) if args.only else None

    failures = 0
    ran = 0
    for letter, desc, isr, kind, covox_base in CASES:
        variants = [letter]
        if letter in LOWER.values():
            variants.append(letter.lower())
        for sound in variants:
            if only is not None and sound not in only:
                continue
            fails = run_case(exe, game, sound, kind, isr, covox_base,
                             args.seconds, args.verbose)
            ran += 1
            failures += report(log_path(f"{ord(sound):02X}"), f"{sound} ({desc})",
                               fails)
    for sound in INVALID:
        if only is not None and sound not in only:
            continue
        fails = run_invalid(exe, game, sound, args.seconds, args.verbose)
        ran += 1
        failures += report(log_path(f"inv_{ord(sound):02X}"),
                           f"{sound} (invalid, rejected)", fails)

    auto_ok = True
    if only is None or "I" in only:
        # Default sound system: original Sound Mode I is upgraded to AdLib/OPL2
        # (highest-fidelity original option) unless --sound config/pc is given.
        d = ROOT / "work" / "audio_tests" / "case_auto"
        log = log_path("auto")
        make_game_dir(d, game, "I")
        rc, text = launch(exe, d, log, {"SIMEARTH_SNAP_MS": "800"}, 2, "sound")
        fails = check_run("A", "adlib", "22C9:0596", None, text, rc, 2)
        if "[CFG] sound mode I -> A" not in text:
            fails.append("missing default sound mode I -> A upgrade log")
        if "[PIT] ch2 divisor=4096" in text:
            fails.append("default sound path stayed on PC speaker")
        ran += 1
        failures += report(log, "I (default auto -> AdLib/OPL2)", fails)
        auto_ok = not fails

    if only is None or "I" in only:
        # Focused normal-speed scheduling regression: scale 4 must be a clean
        # ~4x fast-forward of the sound timer (1 s keeps the driver active).
        fails = run_scale_case(exe, game, "I", "pit", "22C9:0473", None,
                               1, 4, args.verbose)
        ran += 1
        failures += report(log_path(f"scale4_{ord('I'):02X}"),
                           "I (TIME_SCALE=4 fast-forward PIT0/INT08 rate)", fails)

    if only is None or "I" in only:
        for tag, vol, mute, ev, em in [
            ("vol_clamp_hi", "250", "0", 100, 0),
            ("vol_clamp_lo", "-5", "0", 0, 0),
            ("vol_mute", "50", "1", 50, 1),
        ]:
            fails = run_volume_case(exe, game, tag, vol, mute, ev, em, 1,
                                    args.verbose)
            ran += 1
            failures += report(log_path(tag),
                               f"I (env SIMEARTH_VOLUME={vol} SIMEARTH_MUTE={mute} "
                               f"-> {ev}% mute={em})", fails)

    unit_checks = unit_fails = 0
    if not args.no_unit:
        unit_checks, unit_fails = run_unit_checks(args.verbose)

    print(f"audio_test: {ran} cases, {failures} failures")
    if not args.no_unit:
        print(f"audio_unit: {unit_checks} checks, {unit_fails} failures")
    return 1 if (failures or unit_fails) else 0


if __name__ == "__main__":
    sys.exit(main())
