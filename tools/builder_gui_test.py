#!/usr/bin/env python3
"""Headless tests for the Lovelock graphical builder menu.

Game-free checks (run on hosted Linux CI with a gcc/SDL2 build of the
bootstrap, and locally on Windows with the GUI-subsystem bootstrap):
  * default per-user data/config paths and saved-folder persistence;
  * native folder picker wiring through the test-only `pick:` queue;
  * live required-file checklist (all files, missing file) and button states;
  * folder search (--detect and the Find panel): ranking, explanations, lowercase,
    missing/truncated/false-positive folders, limits, no result, and that
    nothing is chosen without confirmation; folder drop;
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


# Plausible sizes, so the search does not call these fixtures truncated.
DETECT_SIZES = dict(zip(REQUIRED, [
    406000, 19000, 19700, 21700, 24500, 103000, 1516, 311000, 3620, 32]))


def make_detect_game(dst: Path, *, lower: bool = False, omit: str = "",
                     truncate: dict[str, int] | None = None,
                     exe_magic: bytes = b"MZ") -> Path:
    dst.mkdir(parents=True)
    for name, size in DETECT_SIZES.items():
        if name == omit:
            continue
        data = bytearray((truncate or {}).get(name, size))
        if name == "SIMEARTH.EXE":
            data[:2] = exe_magic
        (dst / (name.lower() if lower else name)).write_bytes(data)
    return dst


def tree_state(root: Path) -> list[tuple[str, int, int]]:
    return sorted((str(p.relative_to(root)), p.stat().st_size, p.stat().st_mtime_ns)
                  for p in root.rglob("*"))


def parse_detect(text: str) -> tuple[list[dict[str, str]], dict[str, str]]:
    found: list[dict[str, str]] = []
    summary: dict[str, str] = {}
    for line in text.splitlines():
        if line.startswith("candidate "):
            _, _, status, files, path = line.split(" ", 4)
            found.append({"status": status, "files": files, "path": path, "why": ""})
        elif line.startswith("  ") and found:
            found[-1]["why"] += line.strip() + "\n"
        elif line.startswith("summary "):
            summary = dict(kv.split("=", 1) for kv in line.split()[1:])
    return found, summary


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
                k.upper().startswith("LOVELOCK_DETECT_") or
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
        "key:tab", f"dump-state:{b / 't6.txt'}",
        "click:50:75", "key:end", "key:backspace",
        f"dump-state:{b / 'edited.txt'}",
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
    focuses = [parse_state(b / f"t{i}.txt")[0]["focus"] for i in range(1, 7)]
    ok(focuses == ["8", "1", "2", "3", "4", "6"], "Tab focus order skips disabled Play",
       str(focuses))
    t6, _ = parse_state(b / "edited.txt")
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

    # ---- run F: --detect against fixture trees ---------------------------
    fx = work / "find fixtures"
    good = make_detect_game(fx / "Games" / "SimEarth")
    low = make_detect_game(fx / "docs" / "emulators" / "dos" / "roms" / "simearth",
                           lower=True)
    cut = make_detect_game(fx / "Games" / "cut", truncate={"MAP.OVL": 100})
    empty = make_detect_game(fx / "Games" / "empty", truncate={"SHARED.DAT": 0})
    part = make_detect_game(fx / "Games" / "part", omit="GR.OVL")
    notmz = make_detect_game(fx / "Games" / "notmz", exe_magic=b"XX")
    deep = make_detect_game(fx / "a" / "b" / "c" / "d")
    # False positives: a matching name, one shared file name, a folder
    # called SIMEARTH.EXE.
    (fx / "SimEarth manual").mkdir()
    (fx / "SimEarth manual" / "readme.txt").write_text("not the game")
    (fx / "other game").mkdir()
    (fx / "other game" / "MAP.OVL").write_bytes(b"x" * 30000)
    (fx / "dirs" / "SIMEARTH.EXE").mkdir(parents=True)
    before = tree_state(fx)

    def run_detect(roots: list[Path] | None, extra: dict[str, str] | None = None,
                   cli: str = "--detect"):
        env = dict(base_env)
        if roots is not None:
            env["LOVELOCK_DETECT_ROOTS"] = os.pathsep.join(map(str, roots))
        env.update(extra or {})
        p = subprocess.run([str(exe), cli], env=env, cwd=str(work), timeout=30,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        text = p.stdout.decode("utf-8", "replace")
        return p.returncode, text, *parse_detect(text)

    rc, out, found, summ = run_detect([fx])
    by_path = {Path(c["path"]): c for c in found}
    ok(rc == 0 and summ.get("ready") == "2" and summ.get("stopped") == "none",
       "detect summary", out)
    ok({Path(c["path"]) for c in found[:2]} == {good, low} and
       all(c["status"] == "ready" and c["files"] == "10/10" for c in found[:2]),
       "ready folders (uppercase, nested lowercase) rank first", out)
    ok([c["status"] for c in found] == ["ready"] * 2 + ["suspect"] * 2 +
       ["incomplete"] * 2, "suspect then incomplete folders follow", out)
    ok(set(by_path) == {good, low, cut, empty, part, notmz},
       "false positives and too-deep folders not listed", out)
    ok("Looks truncated: MAP.OVL (100 bytes)" in by_path[cut]["why"],
       "truncated file explained", out)
    ok(by_path[empty]["files"] == "9/10" and
       "Looks truncated: SHARED.DAT (0 bytes)" in by_path[empty]["why"],
       "empty file explained", out)
    ok("Missing: GR.OVL." in by_path[part]["why"], "missing file explained", out)
    ok(by_path[notmz]["status"] == "suspect" and
       "not a DOS MZ" in by_path[notmz]["why"],
       "bootstrap validation decides what is ready", out)
    ok("Nothing was selected" in out, "detect selects nothing", out)
    ok(tree_state(fx) == before, "search leaves folders untouched")

    rc, out, found, summ = run_detect(None)
    ok(rc in (0, 1) and int(summ["ms"]) < 10000, "built-in locations are bounded", out)
    home = work / "home"
    homed = make_detect_game(home / "Downloads" / "SimEarth (1990)", lower=True)
    rc, out, found, _ = run_detect(None, {"HOME": str(home), "USERPROFILE": str(home)})
    ok(any(Path(c["path"]) == homed and c["status"] == "ready" for c in found),
       "built-in Downloads location searched", out)
    rc, out, found, _ = run_detect(None, {"SIMEARTH_DIR": str(deep)})
    ok(any(Path(c["path"]) == deep and "SIMEARTH_DIR" in c["why"] for c in found),
       "SIMEARTH_DIR hint searched", out)
    rc, out, found, _ = run_detect(None, cli=f"--detect={fx / 'a' / 'b'}")
    ok(rc == 0 and [Path(c["path"]) for c in found] == [deep],
       "--detect=<folder> searches only that folder", out)
    rc, out, _, _ = run_detect(None, cli=f"--detect={fx / 'nope'}")
    ok(rc == 2 and "does not exist" in out, "--detect=<missing folder>", out)

    nothing = work / "nothing here"
    nothing.mkdir()
    rc, out, found, summ = run_detect([nothing])
    ok(rc == 1 and not found and "No SimEarth folder was found" in out and
       "Browse" in out, "no result points to Browse", out)
    for spec, stop in (("ms=0", "time"), ("folders=1", "folders"),
                       ("entries=3", "entries")):
        rc, out, found, summ = run_detect([fx], {"LOVELOCK_DETECT_LIMITS": spec})
        ok(rc == 1 and not found and summ["stopped"] == stop,
           f"search stops at its {stop} limit", out)

    # ---- run G: Find panel and folder drop -------------------------------
    g = work / "run g"
    g.mkdir()
    env_g = xdg_env(work / "cfg g", work / "data g")
    env_g["LOVELOCK_DETECT_ROOTS"] = str(fx)
    archive = work / "simearth.zip"
    archive.write_bytes(b"PK")
    script = ";".join([
        "click:456:78", "wait-idle", f"dump-state:{g / 'found.txt'}",
        f"snap:{g / 'found.bmp'}",
        "key:enter", "click:100:362", f"dump-state:{g / 'unconfirmed.txt'}",
        "key:down", f"dump-state:{g / 'selected.txt'}",
        f"snap:{g / 'selected.bmp'}",
        "key:escape", f"dump-state:{g / 'closed.txt'}",
        "click:456:78", "wait-idle", "click:100:136", "click:100:362",
        f"dump-state:{g / 'used.txt'}",
        f"drop:{archive}", f"dump-state:{g / 'archive.txt'}",
        f"drop:{good}", f"dump-state:{g / 'dropped.txt'}",
        f"drop:{low / 'simearth.exe'}", f"dump-state:{g / 'dropexe.txt'}",
        f"drop:{fx / 'a' / 'b'}", "wait-idle",
        f"dump-state:{g / 'dropparent.txt'}",
        "quit",
    ])
    rc, out = run_gui("g", script, env_g)
    ok(rc == 0, "run G exit", out[-1000:])
    st = {p.stem: parse_state(p)[0] for p in g.glob("*.txt")}
    ok(st["found"]["find_open"] == "1" and st["found"]["find_count"] == "6",
       "Find lists candidates", str(st["found"]))
    for name in ("found", "unconfirmed", "selected", "closed"):
        ok(st[name]["game"] == "", f"no folder chosen without confirmation ({name})",
           str(st[name]))
    ok(st["found"]["find_selected"] == "-1" and st["found"]["use_enabled"] == "0" and
       st["selected"]["find_selected"] == "0" and st["selected"]["use_enabled"] == "1",
       "Use needs a selection first", str(st["selected"]))
    second = Path(st["found"]["find_1"].split("|", 2)[2])
    ok(Path(st["used"]["game"]) == second and st["used"]["game_ok"] == "1" and
       st["used"]["find_open"] == "0", "Use this folder fills the field",
       str(st["used"]))
    ok("extract it first" in st["archive"]["notice"] and
       st["archive"]["game"] == st["used"]["game"], "dropped archive refused",
       str(st["archive"]))
    ok(Path(st["dropped"]["game"]) == good and st["dropped"]["game_ok"] == "1",
       "dropped folder used", str(st["dropped"]))
    ok(Path(st["dropexe"]["game"]) == low and st["dropexe"]["game_ok"] == "1",
       "dropped SIMEARTH.EXE uses its folder", str(st["dropexe"]))
    ok(st["dropparent"]["find_open"] == "1" and
       st["dropparent"]["game"] == st["dropexe"]["game"] and
       st["dropparent"]["find_count"] == "1",
       "dropped outer folder offers the inner one", str(st["dropparent"]))
    ok((g / "found.bmp").read_bytes() != (g / "selected.bmp").read_bytes(),
       "panel shows the selection")

    env_n = xdg_env(work / "cfg n", work / "data n")
    env_n["LOVELOCK_DETECT_ROOTS"] = str(nothing)
    script = ";".join([
        "click:456:78", "wait-idle", f"dump-state:{g / 'none.txt'}",
        f"snap:{g / 'none.bmp'}",
        f"pick:{good}", "key:enter", f"dump-state:{g / 'picked.txt'}", "quit",
    ])
    rc, out = run_gui("n", script, env_n)
    none, picked = (parse_state(g / f"{n}.txt")[0] for n in ("none", "picked"))
    ok(rc == 0 and none["find_count"] == "0" and none["focus"] == "11",
       "no result focuses Browse", str(none))
    ok(Path(picked["game"]) == good and picked["find_open"] == "0",
       "no result falls back to the folder picker", str(picked))
    ok(tree_state(fx) == before, "Find and drop leave folders untouched")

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
