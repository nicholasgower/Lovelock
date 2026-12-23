#!/usr/bin/env python3
"""Compare every host option's observable behavior with a recorded baseline.

The baseline (tools/golden/host_settings.json) was captured from commit e779285,
before the options moved to the descriptor table in src/recomp/host/
host_settings.c, and has been extended for each option added since.  It covers
--help, the generated prefs file, all error messages and exit codes, the early
--help/--version scan, and which of command line, environment, prefs and default
wins for each option.

Most cases need no game files: they stop at a missing SIMEARTH.EXE, after the
options were merged, and read the merged values from the trace and the crash
report.  The "boot" cases need the game and are skipped without it.

    py -3.14 tools/settings_golden_test.py
    py -3.14 tools/settings_golden_test.py --exe build\\sdl\\Lovelock.exe
    py -3.14 tools/settings_golden_test.py --capture   # rewrite the baseline

Re-capture only for an intended change, and review the diff.
"""
from __future__ import annotations

import argparse
import concurrent.futures
import difflib
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path
import test_settings  # noqa: F401  (keeps the player's settings out)

ROOT = Path(__file__).resolve().parent.parent
GOLDEN = ROOT / "tools" / "golden" / "host_settings.json"
WORK = ROOT / "work" / "settings_golden"
# Hidden in the baseline.
BUILTIN = r"C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth"
DEFAULT_GAME = os.environ.get("SIMEARTH_DIR", BUILTIN)
MISSING = ["--game-dir", "missing"]

VALUE_OPTIONS = ["--game-dir", "--exe", "--scale", "--volume", "--sound",
                 "--display-filter", "--display-aspect", "--display-scaling",
                 "--palette", "--crt-scanlines", "--gamma", "--reduce-motion",
                 "--screenshot-format", "--keymap", "--enhance",
                 "--map-inspector", "--prefs", "--data-dir", "--autosave-minutes",
                 "--autosave-years", "--autosave-slots", "--backup-keep",
                 "--backup-days", "--backup-max-mb",
                 "--pointer-speed", "--pointer-size",
                 "--speech-rate"]
FLAGS = ["--fullscreen", "--windowed", "--mute", "--no-mute", "--save-backups",
         "--no-save-backups", "--substitute-resources",
         "--no-substitute-resources", "--no-enhance",
         "--pointer-acceleration", "--no-pointer-acceleration",
         "--pointer-halo", "--no-pointer-halo"]
SOUNDS = ["auto", "default", "config", "cfg", "adlib", "opl2", "a", "sb",
          "soundblaster", "sound-blaster", "b", "pc", "speaker", "i", "covox",
          "ay", "ay8930", "c", "tandy", "sn76489", "t", "none", "silent", "n",
          "TANDY"]


class Case:
    def __init__(self, name: str, args: list[str], *, prefs: str | None = None,
                 env: dict[str, str] | None = None, boot: bool = False):
        self.name, self.args, self.prefs = name, args, prefs
        self.env, self.boot = env or {}, boot


def build_cases() -> list[Case]:
    cases = [
        Case("help", ["--help"]),
        Case("help/short", ["-h"]),
        Case("help/after-unknown", ["--bogus", "--help"]),
        Case("version", ["--version"]),
        Case("version/short", ["-V"]),
        Case("unknown", ["--bogus"]),
        Case("unknown/positional", ["game"]),
        Case("template", ["--bogus"]),
        Case("default", MISSING),
        Case("default/no-game-dir", []),
        Case("default/no-game-dir-exe", ["--exe", "missing.exe"]),
    ]
    for opt in VALUE_OPTIONS:
        cases += [
            Case(f"cli-missing/{opt}", [opt]),
            Case(f"cli-empty/{opt}", MISSING + [f"{opt}="]),
            Case(f"cli-empty-arg/{opt}", MISSING + [opt, ""]),
            Case(f"cli-bad/{opt}", MISSING + [opt, "zz"]),
            # The value of an option is never taken for --help or --version.
            Case(f"early-scan/{opt}/help", MISSING + [opt, "--help"]),
            Case(f"early-scan/{opt}/version", MISSING + [opt, "--version"]),
            Case(f"early-scan/{opt}/inline", MISSING + [f"{opt}=1", "--version"]),
            Case(f"early-scan/{opt}/typo", [opt + "x", "--version"]),
        ]
    for opt in FLAGS:
        cases += [
            Case(f"flag/{opt}", MISSING + [opt]),
            Case(f"flag-value/{opt}", MISSING + [opt + "=1"]),
            Case(f"early-scan/{opt}", [opt, "--version"]),
        ]
    cases += [
        Case("cli-last-wins", MISSING + ["--volume", "10", "--volume=20", "--mute",
                                         "--no-mute", "--scale", "1", "--scale=3"]),
        Case("cli-first-error", MISSING + ["--volume", "999", "--scale", "9"]),
        Case("enhance/off-then-on", MISSING + ["--no-enhance", "--enhance",
                                               "guest-trace"]),
        Case("enhance/on-then-off", MISSING + ["--enhance", "guest-trace",
                                               "--no-enhance"]),
        Case("enhance/long", MISSING + ["--enhance", "x" * 300]),
        Case("enhance/partly-bad", MISSING + ["--enhance", "guest-trace,nope"]),
    ]
    for v in ["-1", "101", "0", "100", "+7", " 7", "7 ", "7x", "0x10",
              "99999999999999999999"]:
        cases.append(Case(f"cli-volume/{v}", MISSING + ["--volume", v]))
        cases.append(Case(f"env-volume/{v}", MISSING, env={"SIMEARTH_VOLUME": v}))
        cases.append(Case(f"prefs-volume/{v}", MISSING, prefs=f"volume = {v}\n"))
    for v in ["24", "25", "137", "400", "401"]:
        cases.append(Case(f"cli-pointer_speed/{v}", MISSING + ["--pointer-speed", v]))
        cases.append(Case(f"prefs-pointer_speed/{v}", MISSING,
                          prefs=f"pointer_speed = {v}\n"))
    for v in ["auto", "1", "2", "3", "fit", "FIT", "Auto", "4", "1x", " 1"]:
        cases.append(Case(f"cli-scale/{v}", MISSING + ["--scale", v]))
        cases.append(Case(f"prefs-scale/{v}", MISSING, prefs=f"scale = {v}\n"))
    for v in SOUNDS:
        cases.append(Case(f"cli-sound/{v}", MISSING + ["--sound", v]))
        cases.append(Case(f"env-sound/{v}", MISSING, env={"SIMEARTH_SOUND": v}))
        cases.append(Case(f"prefs-sound/{v}", MISSING, prefs=f"sound = {v}\n"))
    for v in ["png", "bmp", "BMP", "gif", " png"]:
        cases.append(Case(f"cli-shot/{v}", MISSING + ["--screenshot-format", v]))
        cases.append(Case(f"env-shot/{v}", MISSING,
                          env={"SIMEARTH_SCREENSHOT_FORMAT": v}))
        cases.append(Case(f"prefs-shot/{v}", MISSING,
                          prefs=f"screenshot_format = {v}\n"))
    for v in ["1", "0", "2", "on", "off", "TRUE", "no", "maybe", "-1", "1 "]:
        for key, name in [("mute", "SIMEARTH_MUTE"),
                          ("save_backups", "SIMEARTH_SAVE_BACKUPS")]:
            cases.append(Case(f"env-{key}/{v}", MISSING, env={name: v}))
            cases.append(Case(f"prefs-{key}/{v}", MISSING, prefs=f"{key} = {v}\n"))
        cases.append(Case(f"prefs-fullscreen/{v}", MISSING,
                          prefs=f"fullscreen = {v}\n"))
        cases.append(Case(f"prefs-substitute/{v}", MISSING,
                          prefs=f"substitute_resources = {v}\n"))

    # Precedence: prefs, then environment, then command line, each on top.
    layers = [
        # name, prefs line, env, cli
        ("scale", "scale = 1", None, ["--scale", "3"]),
        ("fullscreen", "fullscreen = on", None, ["--windowed"]),
        ("display_filter", "display_filter = sharp",
         {"SIMEARTH_DISPLAY_FILTER": "nearest"}, ["--display-filter", "crt"]),
        ("display_aspect", "display_aspect = 4:3",
         {"SIMEARTH_DISPLAY_ASPECT": "square"}, ["--display-aspect", "stretch"]),
        ("display_scaling", "display_scaling = fit",
         {"SIMEARTH_DISPLAY_SCALING": "auto"}, ["--display-scaling", "integer"]),
        ("palette", "palette = protan", {"SIMEARTH_PALETTE": "tritanopia"},
         ["--palette", "high-contrast"]),
        ("reduce_motion", "reduce_motion = on", {"SIMEARTH_REDUCE_MOTION": "off"},
         ["--reduce-motion", "auto"]),
        ("crt_curvature", "crt_curvature = 10", {"SIMEARTH_CRT_CURVATURE": "20"},
         ["--crt-curvature", "30"]),
        ("volume", "volume = 11", {"SIMEARTH_VOLUME": "22"}, ["--volume", "33"]),
        ("mute", "mute = on", {"SIMEARTH_MUTE": "0"}, ["--mute"]),
        ("save_backups", "save_backups = off", {"SIMEARTH_SAVE_BACKUPS": "yes"},
         ["--no-save-backups"]),
        ("sound", "sound = pc", {"SIMEARTH_SOUND": "tandy"}, ["--sound", "none"]),
        ("screenshot_format", "screenshot_format = bmp",
         {"SIMEARTH_SCREENSHOT_FORMAT": "png"}, ["--screenshot-format", "bmp"]),
        ("enhance", "enhance = guest-trace", {"SIMEARTH_ENHANCE": "mute-focus"},
         ["--enhance", "guest-trace,mute-focus"]),
        ("keymap", "keymap = prefs.map", {"SIMEARTH_KEYMAP": "env.map"},
         ["--keymap", "cli.map"]),
        ("exe", "exe = prefs.exe", None, ["--exe", "cli.exe"]),
        ("pointer_speed", "pointer_speed = 50", {"SIMEARTH_POINTER_SPEED": "150"},
         ["--pointer-speed", "200"]),
        ("pointer_acceleration", "pointer_acceleration = on",
         {"SIMEARTH_POINTER_ACCELERATION": "0"}, ["--pointer-acceleration"]),
        ("pointer_halo", "pointer_halo = on", {"SIMEARTH_POINTER_HALO": "0"},
         ["--pointer-halo"]),
        ("pointer_size", "pointer_size = large", {"SIMEARTH_POINTER_SIZE": "huge"},
         ["--pointer-size", "normal"]),
    ]
    for name, line, env, cli in layers:
        body = line + "\n"
        cases.append(Case(f"precedence/{name}/prefs", MISSING, prefs=body))
        cases.append(Case(f"precedence/{name}/cli-prefs", MISSING + cli, prefs=body))
        if env:
            blank = {k: "" for k in env}
            cases.append(Case(f"precedence/{name}/env", MISSING, env=env))
            cases.append(Case(f"precedence/{name}/env-prefs", MISSING, prefs=body,
                              env=env))
            cases.append(Case(f"precedence/{name}/empty-env-prefs", MISSING,
                              prefs=body, env=blank))
            cases.append(Case(f"precedence/{name}/all", MISSING + cli, prefs=body,
                              env=env))
    # save_dir is also a prefs key; --data-dir and the variable win over it.
    data = "save_dir = prefs_data\n"
    cases += [
        Case("precedence/save_dir/prefs", MISSING, prefs=data),
        Case("precedence/save_dir/env-prefs", MISSING, prefs=data,
             env={"RECOMPLAUNCHER_DATA": "env_data"}),
        Case("precedence/save_dir/env2-prefs", MISSING, prefs=data,
             env={"LOVELOCK_DATA": "env_data"}),
        Case("precedence/save_dir/all", MISSING + ["--data-dir", "cli_data"],
             prefs=data, env={"RECOMPLAUNCHER_DATA": "env_data"}),
    ]
    dirs = {"SIMEARTH_DIR": "env_dir"}
    cases += [
        Case("precedence/game_dir/prefs", [], prefs="game_dir = prefs_dir\n"),
        Case("precedence/game_dir/env", [], env=dirs),
        Case("precedence/game_dir/env-prefs", [], prefs="game_dir = prefs_dir\n",
             env=dirs),
        Case("precedence/game_dir/all", ["--game-dir", "cli_dir"],
             prefs="game_dir = prefs_dir\n", env=dirs),
        Case("env-enhance/bad", MISSING, env={"SIMEARTH_ENHANCE": "nope"}),
        Case("env-enhance/long", MISSING, env={"SIMEARTH_ENHANCE": "x" * 300}),
        Case("env-enhance/none", MISSING, prefs="enhance = guest-trace\n",
             env={"SIMEARTH_ENHANCE": "none"}),
        Case("no-enhance/over-all", MISSING + ["--no-enhance"],
             prefs="enhance = guest-trace\n", env={"SIMEARTH_ENHANCE": "mute-focus"}),
        # Which of two errors is reported.
        Case("order/prefs-before-cli", MISSING + ["--volume", "999"],
             prefs="scale = 9\n"),
        Case("order/dir-before-sound", ["--game-dir="], env={"SIMEARTH_SOUND": "zz"}),
        Case("order/sound-before-shot", MISSING,
             env={"SIMEARTH_SOUND": "zz", "SIMEARTH_SCREENSHOT_FORMAT": "zz"}),
        Case("order/shot-before-keymap", MISSING + ["--keymap", "zz"],
             env={"SIMEARTH_SCREENSHOT_FORMAT": "zz"}),
        Case("order/keymap-before-enhance", MISSING + ["--keymap", "zz"],
             env={"SIMEARTH_ENHANCE": "x" * 300}),
    ]

    # Prefs file syntax.
    for name, body in {
        "aliases": "save-backups = off\nsound-mode = pc\nscreenshot-format = bmp\n"
                   "substitute-resources = on\ngame-dir = other\n",
        "alias-sound_mode": "sound_mode = tandy\n",
        "case": "VOLUME = 5\nScale = FIT\n",
        "colon": "volume: 5\n",
        "quotes": "scale = \"3\"\nsound = 'pc'\n",
        "bom-crlf": "\ufeffvolume = 5\r\n\r\n; note\r\nmute = on\r\n",
        "duplicates": "volume = 5\nvolume = 6\n",
        "duplicate-bad": "volume = 5\nvolume = x\n",
        "unknown": "scale = 1\ncolour = red\n",
        "no-equals": "# ok\nscale\n",
        "empty-key": " = 4\n",
        "long-line": "# " + "x" * 1100 + "\n",
        "empty-enhance": "enhance =\n",
        "bad-enhance": "enhance = nope\n",
        "long-enhance": "enhance = " + "x" * 300 + "\n",
        "empty-game_dir": "game_dir =\n",
        "empty-exe": "exe =\n",
        "empty-keymap": "keymap =\n",
        "empty-volume": "volume =\n",
        "empty-scale": "scale =\n",
        "missing-keymap": "keymap = zz\n",
        "wrong-dash": "save.backups = on\n",
    }.items():
        cases.append(Case(f"prefs-file/{name}", MISSING, prefs=body))

    sub = "SIMEARTH_SUBSTITUTE_RESOURCES"
    cases += [
        Case("boot/default", [], boot=True),
        Case("boot/substitute/prefs", [], prefs="substitute_resources = on\n",
             boot=True),
        Case("boot/substitute/env-prefs", [], prefs="substitute_resources = on\n",
             env={sub: "off"}, boot=True),
        Case("boot/substitute/env", [], env={sub: "banana"}, boot=True),
        Case("boot/substitute/cli-off", ["--no-substitute-resources"],
             env={sub: "1"}, boot=True),
        Case("boot/substitute/cli-on", ["--substitute-resources"],
             prefs="substitute_resources = off\n", boot=True),
    ]
    names = [c.name for c in cases]
    assert len(names) == len(set(names)), "duplicate case name"
    return cases


def normalize(text: str, run_dir: Path, game: str) -> list[str]:
    text = text.replace("\r\n", "\n")
    for path, tag in [(str(run_dir), "<DIR>"), (game, "<GAME>"),
                      (BUILTIN, "<GAME>")]:
        for form in {path, path.replace("\\", "/")}:
            text = text.replace(form, tag)
    text = re.sub(r"Lovelock \d+\.\d+\.\d+", "Lovelock <VERSION>", text)
    # New enhancements are added often and are not part of the option handling.
    text = re.sub(r"\(known: [^)]*\)", "(known: <NAMES>)", text)
    text = re.sub(r"(<(?:DIR|GAME)>)([^\s']*)",
                  lambda m: m[1] + m[2].replace("\\", "/"), text)
    return text.splitlines()


def run_case(case: Case, exe: Path, game: str, root: Path) -> dict:
    d = root / re.sub(r"[^A-Za-z0-9_.-]+", "_", f"{case.name}")
    # Names such as "1x" and " 1" may collapse to one folder name.
    n = 0
    while True:
        try:
            (d if not n else d.with_name(f"{d.name}~{n}")).mkdir(parents=True)
            break
        except FileExistsError:
            n += 1
    if n:
        d = d.with_name(f"{d.name}~{n}")
    for m in ("prefs.map", "env.map", "cli.map"):
        (d / m).write_text("A = 1C0D\n", encoding="ascii")
    prefs = d / "host.ini"
    if case.prefs is not None:
        prefs.write_bytes(case.prefs.encode("utf-8"))
    env = {k: v for k, v in os.environ.items()
           if not k.upper().startswith(("SIMEARTH_", "SDL_", "LOVELOCK_",
                                        "RECOMPLAUNCHER_"))}
    env.update(SIMEARTH_HEADLESS="1", SIMEARTH_TRACE="1", SIMEARTH_WATCHDOG="1",
               SIMEARTH_PREFS=str(prefs))
    ucrt = Path(r"C:\msys64\ucrt64\bin")
    if ucrt.is_dir():
        env["PATH"] = str(ucrt) + os.pathsep + env.get("PATH", "")
    env.update(case.env)
    args = (["--game-dir", game] if case.boot else []) + case.args
    p = subprocess.run([str(exe), *args], cwd=d, env=env, timeout=60,
                       stdin=subprocess.DEVNULL, capture_output=True)
    out = normalize(p.stdout.decode("utf-8", "replace"), d, game)
    err = normalize(p.stderr.decode("utf-8", "replace"), d, game)
    if case.boot:
        err = [ln for ln in err if ln.startswith(("[HOST] prefs=",
                                                  "[RES] substitute:"))]
        out = []
    result: dict = {"rc": p.returncode}
    if out and not (case.name.startswith("help/") or p.returncode == 1):
        result["stdout"] = out
    elif case.name.startswith("help/"):
        result["same_as_help"] = out[:1] == ["Lovelock <VERSION>"] and len(out) > 50
    err = [ln for ln in err if not ln.startswith("[CRASH]")]
    if err:
        result["stderr"] = err
    report = d / "work" / "crash_report.txt"
    if report.is_file():
        text = "\n".join(normalize(report.read_text("utf-8", "replace"), d, game))
        m = re.search(r"\nSettings:\n(.*?)\n\n", text, re.S)
        result["settings"] = m[1].splitlines() if m else None
    if case.name == "template":
        result["file"] = prefs.read_bytes().decode("utf-8").split("\n")
    elif case.prefs is not None and prefs.read_bytes() != case.prefs.encode("utf-8"):
        result["prefs_changed"] = True
    return result


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", default=str(ROOT / "build" / (
        "Lovelock.exe" if os.name == "nt" else "Lovelock")))
    ap.add_argument("--game-dir", default=DEFAULT_GAME)
    ap.add_argument("--capture", action="store_true", help="rewrite the baseline")
    ap.add_argument("--jobs", type=int, default=min(8, os.cpu_count() or 1))
    args = ap.parse_args()
    exe = Path(args.exe).resolve()
    if not exe.is_file():
        print(f"SKIP: executable not found: {exe}")
        return 0
    have_game = (Path(args.game_dir) / "SIMEARTH.EXE").is_file()
    cases = [c for c in build_cases() if have_game or not c.boot]
    if not have_game:
        print("SKIP boot cases: game files not found")
        if args.capture:
            return 2
    root = WORK / f"run_{os.getpid()}"
    shutil.rmtree(root, ignore_errors=True)
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as ex:
        results = dict(zip((c.name for c in cases), ex.map(
            lambda c: run_case(c, exe, args.game_dir, root), cases)))
    shutil.rmtree(root, ignore_errors=True)
    if args.capture:
        GOLDEN.parent.mkdir(exist_ok=True)
        # One case per line, so a diff names what changed.
        rows = ",\n".join(f"{json.dumps(k)}: {json.dumps(v)}"
                          for k, v in results.items())
        GOLDEN.write_text(f"{{\n{rows}\n}}\n", encoding="ascii", newline="\n")
        print(f"captured {len(results)} cases to {GOLDEN.relative_to(ROOT)}")
        return 0
    golden = json.loads(GOLDEN.read_text(encoding="ascii"))
    if have_game:
        for name in golden.keys() - results.keys():
            results[name] = {"missing": "case no longer exists"}
    failed = 0
    for name, got in results.items():
        want = golden.get(name, {"missing": "not in the baseline"})
        if got == want:
            continue
        failed += 1
        print(f"FAIL {name}")
        for line in difflib.unified_diff(
                json.dumps(want, indent=1).splitlines(),
                json.dumps(got, indent=1).splitlines(),
                "baseline", "current", lineterm="", n=1):
            print("   ", line)
    if failed:
        print(f"settings_golden_test: FAILED ({failed} of {len(results)} cases)")
        return 1
    print(f"settings_golden_test: OK ({len(results)} cases match the baseline)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
