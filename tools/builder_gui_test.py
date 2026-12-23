#!/usr/bin/env python3
"""Headless tests for the Lovelock graphical builder menu.

Game-free checks (run on hosted Linux CI with a gcc/SDL2 build of the
bootstrap, and locally on Windows with the GUI-subsystem bootstrap):
  * default per-user data/config paths and saved-folder persistence;
  * native folder picker wiring through the test-only `pick:` queue;
  * live required-file checklist (all files, missing file) and button states;
  * text editing, Tab focus order, Quit button and script auto-exit;
  * framebuffer BMP snapshots are 640x400 24-bit and change with UI state;
  * --help documents --gui; Linux no-args/no-TTY opens the GUI.

When --game-dir points at a real SimEarth DOS folder and the bootstrap has a
payload beside it (staged release), also runs the full graphical flow:
  * Build Lovelock in a worker thread, progress/log pane, ready state;
  * Play hides the menu, launches the built game headlessly, restores the menu
    when the game exits, and shows Play immediately on a later launch.

Run:
    py -3.14 tools/builder_gui_test.py --exe <bootstrap> [--game-dir <dir>]
"""
from __future__ import annotations

import argparse
import os
import shutil
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REQUIRED = [
    "SIMEARTH.EXE", "GR.OVL", "GLOBE.OVL", "MAP.OVL", "SIM.OVL",
    "SHARED.DAT", "SHARED.NDX", "HCEGAIA.DAT", "HCEGAIA.NDX",
    "SIMEARTH.CFG",
]


def make_fake_game(dst: Path, omit: str | None = None) -> None:
    if dst.exists():
        shutil.rmtree(dst)
    dst.mkdir(parents=True)
    for name in REQUIRED:
        low = name.lower()
        if omit and low == omit.lower():
            continue
        if name == "SIMEARTH.EXE":
            data = b"MZ" + b"\0" * (0x5200 - 2)
        else:
            data = (name + "\n").encode("ascii")
        (dst / low).write_bytes(data)


def parse_state(path: Path) -> tuple[dict[str, str], list[str]]:
    if not path.is_file():
        raise AssertionError(f"state file missing: {path}")
    text = path.read_text(encoding="utf-8", errors="replace")
    fields: dict[str, str] = {}
    log: list[str] = []
    in_log = False
    for line in text.splitlines():
        if line == "---LOG---":
            in_log = True
            continue
        if in_log:
            log.append(line)
        elif "=" in line:
            key, value = line.split("=", 1)
            fields[key] = value
    return fields, log


def read_bmp(path: Path) -> tuple[int, int, int, int]:
    data = path.read_bytes()
    if len(data) < 54 or data[:2] != b"BM":
        raise AssertionError(f"not a BMP: {path}")
    offset = struct.unpack_from("<I", data, 10)[0]
    w, h = struct.unpack_from("<ii", data, 18)
    bpp = struct.unpack_from("<H", data, 28)[0]
    colors = len(set(data[offset:offset + w * abs(h) * (bpp // 8)]))
    return w, h, bpp, colors


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True, help="Lovelock bootstrap executable")
    ap.add_argument("--game-dir", default=None,
                    help="real SimEarth DOS folder for the full build/play test")
    ap.add_argument("--work", default=str(ROOT / "work" / "builder_gui_test"))
    args = ap.parse_args()

    exe = Path(args.exe).resolve()
    if not exe.is_file():
        print(f"bootstrap not found: {exe}")
        return 2
    work = Path(args.work).resolve()
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    checks = 0

    def ok(cond: bool, label: str, detail: str = "") -> None:
        nonlocal checks
        checks += 1
        if not cond:
            raise SystemExit(f"FAIL {label}: {detail}")

    base_env = os.environ.copy()
    for k in list(base_env):
        if (k.upper().startswith("LOVELOCK_BUILDER_") or
                k.upper().startswith("SIMEARTH_") or
                k.upper().startswith("SDL_")):
            base_env.pop(k, None)
    base_env["SDL_VIDEODRIVER"] = "dummy"
    base_env["SDL_AUDIODRIVER"] = "dummy"

    def run_gui(name: str, script: str, extra_env: dict[str, str],
                extra_args: list[str] | None = None, timeout: int = 60):
        env = dict(base_env)
        env.update(extra_env)
        env["LOVELOCK_BUILDER_UI_SCRIPT"] = script
        cmd = [str(exe)] + (extra_args if extra_args is not None else ["--gui"])
        p = subprocess.run(cmd, env=env, cwd=str(work), timeout=timeout,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        out = p.stdout.decode("utf-8", "replace")
        return p.returncode, out

    def xdg_env(cfg_root: Path, data_root: Path) -> dict[str, str]:
        # Default per-user config/data locations come from the OS env.
        if os.name == "nt":
            return {"APPDATA": str(cfg_root), "LOCALAPPDATA": str(data_root)}
        return {"XDG_CONFIG_HOME": str(cfg_root), "XDG_DATA_HOME": str(data_root)}

    # ---- run A: defaults, picker, checklist, snapshots -------------------
    cfg_root = work / "cfg a"
    data_root = work / "data a"
    env_a = xdg_env(cfg_root, data_root)
    good_game = work / "fake game good"
    missing_game = work / "fake game missing"
    custom_data = work / "custom data folder"
    make_fake_game(good_game)
    make_fake_game(missing_game, omit="gr.ovl")
    a = work / "run a"
    a.mkdir()
    script = ";".join([
        f"snap:{a / 'initial.bmp'}",
        f"dump-state:{a / 's0.txt'}",
        f"pick:{missing_game}",
        "click:564:78",
        f"dump-state:{a / 's1.txt'}",
        f"snap:{a / 'missing.bmp'}",
        f"pick:{good_game}",
        "click:564:78",
        f"dump-state:{a / 's2.txt'}",
        f"snap:{a / 'valid.bmp'}",
        "click:50:220",
        f"pick:{custom_data}",
        "click:564:220",
        f"dump-state:{a / 's3.txt'}",
        "quit",
    ])
    rc, out = run_gui("a", script, env_a)
    ok(rc == 0, "run A exit", out[-1000:])
    s0, _ = parse_state(a / "s0.txt")
    default_data = (data_root / "Lovelock" if os.name != "nt"
                    else data_root / "Lovelock")
    ok(Path(s0["data"]) == default_data, "per-user default data folder",
       f"{s0['data']} != {default_data}")
    ok(s0["game_ok"] == "0" and s0["build_enabled"] == "0" and
       s0["play_enabled"] == "0", "initial buttons disabled", str(s0))
    ok(s0["window_visible"] == "1", "logical window visible", str(s0))
    s1, _ = parse_state(a / "s1.txt")
    ok(s1["game_ok"] == "0" and s1["build_enabled"] == "0",
       "missing gr.ovl disables build", str(s1))
    ok("GR.OVL" in s1["game_msg"], "missing gr.ovl named in message",
       s1.get("game_msg", ""))
    ok((int(s1["game_mask"]) & (1 << 1)) == 0 and
       (int(s1["game_mask"]) & 1) == 1, "checklist mask missing bit", s1["game_mask"])
    s2, _ = parse_state(a / "s2.txt")
    ok(s2["game_ok"] == "1" and int(s2["game_mask"]) == 1023,
       "valid lowercase dump accepted", str(s2))
    ok("All 10 required files found" in s2["game_msg"], "all files message",
       s2.get("game_msg", ""))
    ok(s2["build_enabled"] == "1" and s2["play_enabled"] == "0",
       "build enabled, play disabled before build", str(s2))
    ok(s2["focus"] == "0", "browse returns focus to field", s2["focus"])
    s3, _ = parse_state(a / "s3.txt")
    ok(Path(s3["data"]) == custom_data, "data browse picker applied",
       s3["data"])
    ok(s3["data_ok"] == "1" and s3["build_enabled"] == "1",
       "custom data path valid", str(s3))
    cfg_file = cfg_root / "Lovelock" / "builder.ini"
    ok(cfg_file.is_file(), "builder.ini created", str(cfg_file))
    cfg_text = cfg_file.read_text(encoding="utf-8", errors="replace") \
        if cfg_file.is_file() else ""
    ok(f"game_dir={good_game}" in cfg_text and
       f"data_dir={custom_data}" in cfg_text, "config persisted folders", cfg_text)
    for bmp_name in ("initial.bmp", "missing.bmp", "valid.bmp"):
        p = a / bmp_name
        ok(p.is_file(), f"snapshot {bmp_name} exists")
        w, h, bpp, colors = read_bmp(p)
        ok((w, h, bpp) == (640, 400, 24), f"snapshot {bmp_name} dimensions",
           f"{w}x{h} {bpp}bpp")
        ok(colors >= 4, f"snapshot {bmp_name} has multiple colors", str(colors))
    ok((a / "initial.bmp").read_bytes() != (a / "valid.bmp").read_bytes(),
       "snapshot reflects checklist state")
    ok((a / "missing.bmp").read_bytes() != (a / "valid.bmp").read_bytes(),
       "missing/valid snapshots differ")

    # ---- run B: persistence, Tab focus, text edit, cancel picker, Quit ---
    b = work / "run b"
    b.mkdir()
    script = ";".join([
        f"dump-state:{b / 't0.txt'}",
        "key:tab", f"dump-state:{b / 't1.txt'}",
        "key:tab", f"dump-state:{b / 't2.txt'}",
        "key:tab", f"dump-state:{b / 't3.txt'}",
        "key:tab", f"dump-state:{b / 't4.txt'}",
        "key:tab", f"dump-state:{b / 't5.txt'}",
        "click:50:75", "key:end", "key:backspace",
        f"dump-state:{b / 't6.txt'}",
        "text:x", f"dump-state:{b / 't7.txt'}",
        "pick:", "click:564:78", f"dump-state:{b / 't8.txt'}",
        f"pick:{good_game}", "click:564:78",
        f"pick:{custom_data}", "click:564:220",
        f"dump-state:{b / 't9.txt'}",
        "click:574:370",
    ])
    rc, out = run_gui("b", script, env_a)
    ok(rc == 0, "run B exit (Quit button)", out[-1000:])
    t0, _ = parse_state(b / "t0.txt")
    ok(Path(t0["game"]) == good_game and Path(t0["data"]) == custom_data,
       "saved folders reloaded", f"{t0['game']} / {t0['data']}")
    ok(t0["build_enabled"] == "1", "reloaded build enabled", str(t0))
    focuses = [parse_state(b / f"t{i}.txt")[0]["focus"] for i in range(1, 6)]
    ok(focuses == ["1", "2", "3", "4", "6"], "Tab focus order skips disabled Play",
       str(focuses))
    t6, _ = parse_state(b / "t6.txt")
    ok(t6["game_ok"] == "0" and t6["build_enabled"] == "0",
       "backspace invalidates game path", str(t6))
    t7, _ = parse_state(b / "t7.txt")
    ok(t7["game"] == t0["game"][:-1] + "x", "typed character appended",
       t7["game"])
    t8, _ = parse_state(b / "t8.txt")
    ok(t8["game"] == t7["game"], "cancelled picker keeps field", t8["game"])
    t9, _ = parse_state(b / "t9.txt")
    ok(Path(t9["game"]) == good_game and Path(t9["data"]) == custom_data and
       t9["build_enabled"] == "1", "recovered valid state", str(t9))

    # ---- run C: --help and no-args/no-TTY Linux GUI launch --------------
    p = subprocess.run([str(exe), "--help"], env=base_env, cwd=str(work),
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    help_text = p.stdout.decode("utf-8", "replace")
    ok(p.returncode == 0 and "--gui" in help_text and
       "graphical builder" in help_text, "--help documents graphical builder",
       help_text[-800:])
    c = work / "run c"
    c.mkdir()
    env_c = xdg_env(work / "cfg c", work / "data c")
    if os.name != "nt":
        rc, out = run_gui("c", f"dump-state:{c / 'c0.txt'};quit", env_c,
                          extra_args=[], timeout=30)
        ok(rc == 0 and (c / "c0.txt").is_file(),
           "Linux no-args/no-TTY opens GUI", f"rc={rc} {out[-500:]}")
        c0, _ = parse_state(c / "c0.txt")
        ok(c0["game_ok"] == "0" and c0["play_enabled"] == "0",
           "no-args GUI initial state", str(c0))

    # ---- run U: a program built by another version must be built again -----
    u = work / "run u"
    env_u = xdg_env(work / "cfg u", work / "data u")
    old_data = work / "old build"
    make_fake_game(old_data / "build" / "game")
    built_name = "Lovelock.exe" if os.name == "nt" else "Lovelock"
    (old_data / "build" / built_name).write_bytes(b"old program")
    marker = old_data / "build" / "ready.json"
    u.mkdir()
    version = subprocess.run([str(exe), "--version"], env=base_env, stdout=subprocess.PIPE
                             ).stdout.decode().split()[-1]
    id_file = exe.parent / "payload" / "BUILD_ID"
    build_id = id_file.read_text().strip() if id_file.is_file() else version
    for name, ver, ident, ready in (("current", version, build_id, "1"),
                                    ("version", "0.6.0-old", build_id, "0"),
                                    ("build id", version, "0123456789abcdef", "0")):
        marker.write_bytes(f"version={ver}\nbuild_id={ident}\ngame_signature=x\n".encode())
        state = u / f"{name}.txt"
        rc, out = run_gui("u", f"dump-state:{state};quit", env_u,
                          ["--gui", f"--data={old_data}", f"--game={work / 'gone'}"])
        ok(rc == 0, f"outdated ({name}) exit", out[-500:])
        st, _ = parse_state(state)
        ok(st["play_enabled"] == ready, f"outdated ({name}): Play button", str(st))
        if ready == "0":
            ok(st["status"] == "Lovelock was updated. Press Build.",
               f"outdated ({name}): message", st["status"])
            ok(st["build_enabled"] == "1" and "kept from your last build" in st["game_msg"],
               f"outdated ({name}): builds from the kept copy", str(st))
            p = subprocess.run([str(exe), "--play", f"--data={old_data}"], env=base_env,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            ok(p.returncode == 1 and b"Run setup again" in p.stdout,
               f"outdated ({name}): --play refuses", f"{p.returncode} {p.stdout!r}")

    # ---- runs D/E: full build + play with a real game copy and payload ---
    if args.game_dir:
        game_dir = Path(args.game_dir).resolve()
        ok(game_dir.is_dir(), "game dir exists", str(game_dir))
        d = work / "run d"
        d.mkdir()
        data_dir = work / "built data with spaces"
        env_d = xdg_env(work / "cfg d", work / "data d")
        env_d["LOVELOCK_BUILDER_DATA"] = str(data_dir)
        env_d["SIMEARTH_HEADLESS"] = "1"
        env_d["SIMEARTH_WATCHDOG"] = "1"
        script = ";".join([
            "click:50:75",
            f"text:{game_dir}",
            "click:96:370",
            "wait-idle",
            f"dump-state:{d / 'built.txt'}",
            f"snap:{d / 'built.bmp'}",
            "click:268:370",
            "wait-job",
            f"dump-state:{d / 'playing.txt'}",
            "wait-idle",
            f"dump-state:{d / 'after.txt'}",
            f"snap:{d / 'after.bmp'}",
            "quit",
        ])
        rc, out = run_gui("d", script, env_d, timeout=600)
        ok(rc == 0, "full build/play exit", out[-1500:])
        built, built_log = parse_state(d / "built.txt")
        ok(built["job"] == "idle" and built["job_result"] == "0",
           "build job succeeded", str(built))
        ok(built["build_ready"] == "1" and built["play_enabled"] == "1" and
           built["build_enabled"] == "1", "built state buttons", str(built))
        ok(built["progress"] == "1000", "build progress complete", built["progress"])
        ok("ready to play" in built["status"], "built status", built["status"])
        ok(len(built_log) > 0 and
           any("Built Lovelock" in line for line in built_log),
           "log pane captured build", str(built_log[-5:]))
        ok((data_dir / "build" / "ready.json").is_file(), "ready.json written")
        built_bin = data_dir / "build" / ("Lovelock.exe" if os.name == "nt"
                                          else "Lovelock")
        ok(built_bin.is_file() and built_bin.stat().st_size > 0,
           "built player binary exists")
        game_files = sorted(p.name for p in (data_dir / "build" / "game").iterdir())
        ok(len(game_files) >= 10 and all(n == n.upper() for n in game_files),
           "game copy normalized to uppercase", str(game_files))
        w, h, bpp, colors = read_bmp(d / "built.bmp")
        ok((w, h, bpp) == (640, 400, 24) and colors >= 4,
           "built snapshot valid", f"{w}x{h}/{bpp}/{colors}")
        playing, _ = parse_state(d / "playing.txt")
        ok(playing["job"] == "play" and playing["window_visible"] == "0",
           "menu hidden while game runs", str(playing))
        ok(playing["build_enabled"] == "0" and playing["play_enabled"] == "0",
           "buttons disabled while game runs", str(playing))
        after, after_log = parse_state(d / "after.txt")
        ok(after["job"] == "idle" and after["window_visible"] == "1",
           "menu restored after game exits", str(after))
        ok(after["play_exit"] == "3", "headless game watchdog exit", after.get("play_exit", ""))
        ok(after["play_enabled"] == "1" and after["build_enabled"] == "1",
           "buttons restored after play", str(after))
        ok(any("Lovelock exited (status 3)" in line for line in after_log),
           "play exit logged", str(after_log[-4:]))
        ok((data_dir / "work" / "timeout.bmp").is_file(),
           "game wrote timeout snapshot under data")

        # Run E: reopening with the saved config shows Play immediately.
        e = work / "run e"
        e.mkdir()
        script_e = ";".join([
            f"dump-state:{e / 'prebuilt.txt'}",
            "click:268:370",
            "wait-job",
            f"dump-state:{e / 'playing.txt'}",
            "wait-idle",
            f"dump-state:{e / 'after.txt'}",
            "quit",
        ])
        rc, out = run_gui("e", script_e, env_d, timeout=120)
        ok(rc == 0, "already-built launch exit", out[-1000:])
        prebuilt, _ = parse_state(e / "prebuilt.txt")
        ok(prebuilt["build_ready"] == "1" and prebuilt["play_enabled"] == "1" and
           prebuilt["build_enabled"] == "1", "already-built state", str(prebuilt))
        ok("already built" in prebuilt["status"], "already-built status",
           prebuilt["status"])
        ok(prebuilt["focus"] == "0", "fresh run focus", prebuilt["focus"])

    print(f"builder_gui_test OK: {checks} checks")
    return 0


if __name__ == "__main__":
    sys.exit(main())
