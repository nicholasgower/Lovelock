#!/usr/bin/env python3
"""Headless tests for the host OS file-dialog adapter (Save/Load Planet).

The native dialog UI itself is manual-only; these tests inject the scripted
fake provider via SIMEARTH_FILE_DIALOG_SCRIPT so no visible window/dialog is
opened.  They cover:
  * Save Planet to a host-chosen path outside cwd (complete 40,987-byte save,
    Saved correctly modal Continue, no cwd .pla);
  * Save As to a host-chosen path whose name no single code page holds;
  * Load Planet from a host-chosen path (copy protection + loaded planet);
  * Cancel for Save As and Load (no file touched, clean return);
  * Overwrite of an existing chosen file (host dialog owns confirmation;
    guest goes straight to create, prior bytes backed up);
  * SIMEARTH_SAVE_BACKUPS=0 and SIMEARTH_BACKUP_DIR with mapped paths;
  * invalid save destination directory and missing load file (guest error
    modal, clean return, no crash);
  * guest-picker fallback token ('guest') and game-directory refusal, directly
    and through a folder link;
  * original and isolated game directories remain byte-identical.
"""
from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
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

KEY_ENTER = "1c0d"
FILE_NEW_PLANET = (50, 29)
FILE_LOAD = (50, 42)
FILE_SAVE = (50, 55)
FILE_SAVE_AS = (50, 69)
DLG_CONTINUE = (374, 153)
NEW_PLANET_EASY = (199, 91)
NEW_PLANET_RANDOM = (137, 160)
NEW_PLANET_GEOLOGIC = (220, 138)
NEW_PLANET_BEGIN = (218, 308)
NEW_PLANET_INTRO_DISMISS = (320, 260)
SAVED_OK_CONTINUE = (313, 188)
SAVE_ERROR_CONTINUE = (308, 188)
# Guest picker coordinates (used by the guest fallback case only).
SAVE_DIALOG_NAME = (300, 58)
SAVE_DIALOG_SAVE = (388, 168)
LOAD_DIALOG_ROW = (170, 160)
LOAD_DIALOG_LOAD = (397, 157)
SAVE_SIZE = 40987
SENTINEL = b"FILE-DIALOG-OVERWRITE-SENTINEL-OLD\n" * 4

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


def click_events(t_ms: int, x: int, y: int, button: int = 1, hold: int = 100):
    return [
        f"{t_ms}:{x}:{y}:0",
        f"{t_ms + hold}:{x}:{y}:{button}",
        f"{t_ms + 2 * hold}:{x}:{y}:0",
    ]


def drag_events(t_ms: int, x0: int, y0: int, x1: int, y1: int,
                press_hold: int = 100, drag_hold: int = 200,
                release_hold: int = 200):
    return [
        f"{t_ms}:{x0}:{y0}:0",
        f"{t_ms + press_hold}:{x0}:{y0}:1",
        f"{t_ms + press_hold + drag_hold}:{x1}:{y1}:1",
        f"{t_ms + press_hold + drag_hold + release_hold}:{x1}:{y1}:0",
    ]


def keys_script(events):
    return ";".join(f"{ms}:{key}" for ms, key in events)


def mouse_script(events):
    return ";".join(events)


def read_text(path: Path) -> str:
    raw = path.read_bytes()
    if raw[:2] == b"\xff\xfe":
        return raw.decode("utf-16-le", errors="ignore")
    text = raw.decode("utf-8", errors="replace")
    if "booting recompiled SimEarth" not in text:
        text = raw.decode("latin-1", errors="replace")
    return text


def dir_snapshot(path: Path) -> dict[str, tuple[int, str]]:
    snap: dict[str, tuple[int, str]] = {}
    for p in sorted(path.rglob("*")):
        if p.is_file():
            data = p.read_bytes()
            snap[str(p.relative_to(path))] = (
                len(data), hashlib.sha256(data).hexdigest())
    return snap


def new_planet_mouse():
    mouse = ["0:600:340:0"]
    mouse.extend(drag_events(3600, 10, 8, *FILE_NEW_PLANET))
    mouse.extend(click_events(5500, *DLG_CONTINUE))
    mouse.extend(click_events(6300, *NEW_PLANET_EASY))
    mouse.extend(click_events(7100, *NEW_PLANET_RANDOM))
    mouse.extend(click_events(8400, *NEW_PLANET_GEOLOGIC))
    mouse.extend(click_events(9300, *NEW_PLANET_BEGIN))
    mouse.extend(click_events(10900, *NEW_PLANET_INTRO_DISMISS))
    return mouse


def save_keys():
    return keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])


def run_case(name: str, game: Path, work: Path, exe: Path, keys: str,
             mouse, seconds: int, prepare=None, extra_env=None,
             verbose: bool = False) -> dict:
    run_dir = work / name
    if run_dir.exists():
        shutil.rmtree(run_dir)
    (run_dir / "work").mkdir(parents=True)
    if prepare is not None:
        prepare(run_dir)
    env = os.environ.copy()
    for k in list(env):
        if k.startswith("SIMEARTH_") or k.startswith("SDL_"):
            env.pop(k, None)
    env.update({
        "SIMEARTH_DIR": str(game),
        "SIMEARTH_HEADLESS": "1",
        "SIMEARTH_TRACE": "1",
        "SIMEARTH_WATCHDOG": str(seconds),
        **test_clock.env(),
        "SIMEARTH_KEY_SCRIPT": keys,
        "SIMEARTH_MOUSE_SCRIPT": mouse_script(mouse),
    })
    if extra_env:
        env.update(extra_env)
    log = run_dir / "run.log"
    t0 = time.time()
    timed_out = False
    try:
        with open(log, "wb") as lf:
            rc = subprocess.run(
                [str(exe), "--game-dir", str(game)], cwd=str(run_dir),
                stdin=subprocess.DEVNULL, stdout=lf, stderr=subprocess.STDOUT,
                env=env, timeout=seconds + 30).returncode
    except subprocess.TimeoutExpired:
        rc = "TIMEOUT"
        timed_out = True
    elapsed = time.time() - t0
    text = read_text(log) if log.is_file() else ""
    if verbose:
        print(f"  [{name}] rc={rc} elapsed={elapsed:.2f}s log={log}")
        for line in text.splitlines()[-8:]:
            print(f"    {line}")
    return {"name": name, "rc": rc, "text": text, "run_dir": run_dir,
            "log": log, "elapsed": elapsed, "timed_out": timed_out}


def common_checks(fails: list[str], r: dict):
    if r["timed_out"]:
        fails.append(f"run timed out (log {r['log']})")
        return
    if r["rc"] not in (0, 3):
        fails.append(f"unexpected exit code {r['rc']}")
    if "booting recompiled SimEarth" not in r["text"]:
        fails.append("missing boot banner")
    for pat, label in BAD_LOG_PATTERNS:
        hits = re.findall(pat, r["text"])
        if hits:
            fails.append(f"{label} x{len(hits)}")
    if "run-time error" in r["text"] or "stack overflow" in r["text"]:
        fails.append("guest CRT reported an error/stack overflow")


def backup_files(run_dir: Path, rel: str = "work/backups") -> list[Path]:
    d = run_dir / rel
    if not d.is_dir():
        return []
    return sorted(p for p in d.rglob("*") if p.is_file() and p.name != "saves.index")


def save_mouse(target, click_continue_at=17500):
    mouse = new_planet_mouse()
    mouse.extend(drag_events(12800, 10, 8, *target))
    mouse.extend(click_events(click_continue_at, *SAVED_OK_CONTINUE))
    return mouse


def check_save_chosen(r: dict, chosen: Path, expect_modal=True):
    fails: list[str] = []
    common_checks(fails, r)
    if not chosen.is_file():
        fails.append(f"chosen save file not created: {chosen}")
    else:
        data = chosen.read_bytes()
        if len(data) != SAVE_SIZE:
            fails.append(f"chosen save size {len(data)} != {SAVE_SIZE}")
        if b"CITYMCRP" not in data[:128]:
            fails.append("chosen save missing CITYMCRP header signature")
    if not re.search(r"\[DIALOG\] save chosen '[^']+' -> guest alias 'LVLK[SL]\d+\.PLA'",
                     r["text"]):
        fails.append("missing [DIALOG] save chosen trace")
    if not re.search(r"\[DOS\] create 'LVLK[SL]\d+\.PLA' -> ok", r["text"]):
        fails.append("guest did not serialize through synthetic create path")
    if expect_modal and "[DIALOG] Saved correctly modal path" not in r["text"]:
        fails.append("Saved correctly modal path rewrite trace missing")
    if backup_files(r["run_dir"]):
        fails.append(f"unexpected backup for fresh save: "
                     f"{[p.name for p in backup_files(r['run_dir'])]}")
    top_plas = sorted(p.name for p in r["run_dir"].glob("*.pla"))
    if top_plas:
        fails.append(f"unexpected cwd .pla files: {top_plas}")
    info = f"chosen={chosen.stat().st_size if chosen.is_file() else -1} bytes"
    return fails, info


def check_save_cancel(r: dict, run_dir: Path):
    fails: list[str] = []
    common_checks(fails, r)
    if "[DIALOG] save cancelled" not in r["text"]:
        fails.append("missing [DIALOG] save cancelled trace")
    if re.search(r"\[DOS\] create 'LVLK[SL]\d+\.PLA'", r["text"]):
        fails.append("guest created a file despite Cancel")
    if re.search(r"\[DIALOG\] Saved correctly modal path", r["text"]):
        fails.append("Saved correctly modal appeared after Cancel")
    plas = [str(p.relative_to(run_dir)) for p in run_dir.rglob("*.pla")]
    if plas:
        fails.append(f"Cancel left .pla files: {plas}")
    info = "cancel clean, no files"
    return fails, info


def check_load_chosen(r: dict, chosen: Path):
    fails: list[str] = []
    common_checks(fails, r)
    if not re.search(r"\[DIALOG\] load chosen '[^']+' -> guest alias 'LVLK[SL]\d+\.PLA'",
                     r["text"]):
        fails.append("missing [DIALOG] load chosen trace")
    if not re.search(r"\[DOS\] open 'LVLK[SL]\d+\.PLA' mode=0 -> ok", r["text"]):
        fails.append("guest did not open synthetic load alias")
    if "[COPYPROT]" not in r["text"] or "auto-answer" not in r["text"]:
        fails.append("load copy-protection prompt was not auto-answered")
    if not chosen.is_file():
        fails.append("load source file disappeared")
    info = f"loaded alias, source={chosen.stat().st_size if chosen.is_file() else -1} bytes"
    return fails, info


def check_load_missing(r: dict):
    fails: list[str] = []
    common_checks(fails, r)
    if "[DIALOG] load chosen" not in r["text"]:
        fails.append("missing [DIALOG] load chosen trace")
    if not re.search(r"\[DOS\] open 'LVLK[SL]\d+\.PLA' mode=0 -> fail", r["text"]):
        fails.append("missing-file load did not fail guest open cleanly")
    if "[DIALOG] Saved correctly modal path" in r["text"]:
        fails.append("unexpected save modal during missing-file load")
    info = "missing load file handled with guest error path"
    return fails, info


def check_load_cancel(r: dict):
    fails: list[str] = []
    common_checks(fails, r)
    if "[DIALOG] load cancelled" not in r["text"]:
        fails.append("missing [DIALOG] load cancelled trace")
    if re.search(r"\[DOS\] open 'LVLK[SL]\d+\.PLA'", r["text"]):
        fails.append("guest opened a file despite Load Cancel")
    info = "load cancel clean"
    return fails, info


def check_overwrite(r: dict, chosen: Path, expect_backup: bool = True,
                    backup_dir: str = "work/backups"):
    fails: list[str] = []
    common_checks(fails, r)
    if not chosen.is_file():
        fails.append("overwrite target missing")
    else:
        data = chosen.read_bytes()
        if len(data) != SAVE_SIZE:
            fails.append(f"overwrite target size {len(data)} != {SAVE_SIZE}")
        if data == SENTINEL:
            fails.append("overwrite target still contains sentinel")
    if not re.search(r"\[DOS\] create 'LVLK[SL]\d+\.PLA' -> ok", r["text"]):
        fails.append("overwrite did not use mapped create path")
    if re.search(r"\[DOS\] open 'LVLK[SL]\d+\.PLA' mode=2 -> ok", r["text"]):
        fails.append("guest OVERWRITE prompt path was taken (mapped open succeeded)")
    backups = backup_files(r["run_dir"], backup_dir)
    if expect_backup:
        if len(backups) != 1:
            fails.append(f"expected 1 backup in {backup_dir}, got "
                         f"{[p.name for p in backups]}")
        else:
            b = backups[0]
            if b.read_bytes() != SENTINEL:
                fails.append("backup bytes differ from prior sentinel")
            if not re.match(r"^chosen_\d{8}-\d{6}-\d{3}-\d{3}\.pla$", b.name):
                fails.append(f"backup name unexpected: {b.name}")
        if not re.search(r"\[DOS\] backup '[^']*chosen\.pla' -> '"
                         + re.escape(backup_dir) + r"/chosen_[^']+\.pla'", r["text"]):
            fails.append("missing mapped backup log line")
        if backup_dir != "work/backups" and backup_files(r["run_dir"]):
            fails.append("default work/backups used despite override")
    else:
        if backups or backup_files(r["run_dir"]):
            fails.append("backup created despite backups disabled")
        if "[DOS] backup" in r["text"]:
            fails.append("backup log emitted despite backups disabled")
    info = (f"chosen={chosen.stat().st_size if chosen.is_file() else -1} bytes, "
            f"backups={[p.name for p in backups]}")
    return fails, info


def check_invalid_save(r: dict, bad_path: Path):
    fails: list[str] = []
    common_checks(fails, r)
    if not re.search(r"\[DIALOG\] save chosen '[^']+' -> guest alias", r["text"]):
        fails.append("missing save chosen trace for invalid destination")
    if not re.search(r"\[DOS\] create 'LVLK[SL]\d+\.PLA' -> fail", r["text"]):
        fails.append("invalid destination did not fail mapped create")
    if bad_path.exists():
        fails.append("invalid destination path unexpectedly exists")
    if re.search(r"\[DIALOG\] Saved correctly modal path", r["text"]):
        fails.append("Saved correctly modal appeared for failed save")
    info = "invalid save destination failed cleanly"
    return fails, info


def check_fallback_guest(r: dict, run_dir: Path):
    fails: list[str] = []
    common_checks(fails, r)
    if "host save dialog unavailable" not in r["text"]:
        fails.append("missing fallback trace to guest picker")
    p = run_dir / "test.pla"
    if not p.is_file() or p.stat().st_size != SAVE_SIZE:
        fails.append(f"guest picker fallback save missing/incomplete: "
                     f"{p.stat().st_size if p.is_file() else -1}")
    info = f"guest fallback test.pla={p.stat().st_size if p.is_file() else -1}"
    return fails, info


def check_refuse_game_dir(r: dict, game: Path):
    fails: list[str] = []
    common_checks(fails, r)
    if "[DIALOG] refusing to use original game directory" not in r["text"]:
        fails.append("missing game-directory refusal trace")
    leaked = sorted(p.name for p in game.glob("*.pla"))
    if leaked:
        fails.append(f"game directory received .pla: {leaked}")
    info = "game-directory save refused"
    return fails, info


def main() -> int:
    sys.stdout.reconfigure(errors="replace")
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=str(ROOT / "build" / "Lovelock.exe"))
    ap.add_argument("--game-dir", default=os.environ.get(
        "SIMEARTH_DIR",
        r"C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth"))
    ap.add_argument("--verbose", action="store_true")
    test_clock.add_argument(ap)
    args = ap.parse_args()
    test_clock.configure(args)

    exe = Path(args.exe).resolve()
    src_game = Path(args.game_dir).resolve()
    work = ROOT / "work" / "file_dialog_tests"
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)

    if not exe.is_file():
        print(f"FAIL: exe not found: {exe}")
        return 1
    if not src_game.is_dir():
        print(f"FAIL: game dir not found: {src_game}")
        return 1

    orig_before = dir_snapshot(src_game)
    game = work / "game"
    game.mkdir()
    for f in sorted(src_game.iterdir(), key=lambda p: p.name.upper()):
        if f.is_file():
            shutil.copyfile(f, game / f.name)
    game_before = dir_snapshot(game)

    failures: list[str] = []
    cases = 0

    def report(name: str, fails: list[str], info: str = ""):
        nonlocal cases
        cases += 1
        if fails:
            print(f"FAIL {name}" + (f": {info}" if info else ""))
            for f in fails:
                print(f"  - {f}")
            failures.extend(f"{name}: {f}" for f in fails)
        else:
            print(f"PASS {name}" + (f": {info}" if info else ""))

    # Chosen paths live outside each run's cwd so cwd-only assumptions are
    # visibly bypassed only through the explicit synthetic mapping.
    chosen_root = work / "chosen"
    chosen_root.mkdir()
    paths = {
        "save_planet": chosen_root / "save_planet.pla",
        "save_as": chosen_root / "Z\u00fcrich \u5730\u7403" / "save_as \u0393\u03b7.pla",
        "overwrite": chosen_root / "overwrite" / "chosen.pla",
        "disabled": chosen_root / "disabled" / "chosen.pla",
        "override": chosen_root / "override" / "chosen.pla",
        "invalid": chosen_root / "missing_dir" / "out.pla",
        "load": chosen_root / "load_planet.pla",
        "missing": chosen_root / "does_not_exist.pla",
    }
    for key, p in paths.items():
        if key == "invalid":
            continue  # parent directory deliberately does not exist
        p.parent.mkdir(parents=True, exist_ok=True)

    def prep_sentinel(path: Path):
        def _prep(run_dir: Path):
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(SENTINEL)
        return _prep

    # Phase 1: save-family and fallback cases in parallel.
    save_jobs = [
        ("save_planet_chosen", save_mouse(FILE_SAVE),
         {"SIMEARTH_FILE_DIALOG_SCRIPT": f"save:{paths['save_planet']}"},
         None, 22,
         lambda r: check_save_chosen(r, paths["save_planet"])),
        ("save_as_chosen", save_mouse(FILE_SAVE_AS),
         {"SIMEARTH_FILE_DIALOG_SCRIPT": f"save:{paths['save_as']}"},
         None, 22,
         lambda r: check_save_chosen(r, paths["save_as"])),
        ("save_cancel", new_planet_mouse() + drag_events(12800, 10, 8, *FILE_SAVE_AS),
         {"SIMEARTH_FILE_DIALOG_SCRIPT": "cancel"},
         None, 15,
         lambda r: check_save_cancel(r, r["run_dir"])),
        ("overwrite_chosen", save_mouse(FILE_SAVE),
         {"SIMEARTH_FILE_DIALOG_SCRIPT": f"save:{paths['overwrite']}"},
         prep_sentinel(paths["overwrite"]), 24,
         lambda r: check_overwrite(r, paths["overwrite"], True)),
        ("backups_disabled", save_mouse(FILE_SAVE),
         {"SIMEARTH_FILE_DIALOG_SCRIPT": f"save:{paths['disabled']}",
          "SIMEARTH_SAVE_BACKUPS": "0"},
         prep_sentinel(paths["disabled"]), 24,
         lambda r: check_overwrite(r, paths["disabled"], False)),
        ("backup_dir_override", save_mouse(FILE_SAVE),
         {"SIMEARTH_FILE_DIALOG_SCRIPT": f"save:{paths['override']}",
          "SIMEARTH_BACKUP_DIR": "work/alternate_backups"},
         prep_sentinel(paths["override"]), 24,
         lambda r: check_overwrite(r, paths["override"], True,
                                   "work/alternate_backups")),
        ("invalid_save_destination",
         new_planet_mouse() + drag_events(12800, 10, 8, *FILE_SAVE)
         + click_events(17500, *SAVE_ERROR_CONTINUE),
         {"SIMEARTH_FILE_DIALOG_SCRIPT": f"save:{paths['invalid']}"},
         None, 21,
         lambda r: check_invalid_save(r, paths["invalid"])),
        ("fallback_guest_picker",
         new_planet_mouse()
         + drag_events(12800, 10, 8, *FILE_SAVE)
         + click_events(15000, *SAVE_DIALOG_NAME)
         + click_events(17700, *SAVE_DIALOG_SAVE),
         {"SIMEARTH_FILE_DIALOG_SCRIPT": "guest"},
         None, 21,
         lambda r: check_fallback_guest(r, r["run_dir"])),
    ]
    # Guest fallback needs the guest picker to create "test" in cwd.
    fallback_keys = keys_script([
        (1200, KEY_ENTER), (2400, KEY_ENTER),
        (15600, "1474"), (16000, "1265"), (16400, "1f73"), (16800, "1474"),
    ])

    def run_save_job(job):
        name, mouse, extra_env, prepare, secs, checker = job
        keys = fallback_keys if name == "fallback_guest_picker" else save_keys()
        r = run_case(name, game, work, exe, keys, mouse, secs, prepare,
                     extra_env, args.verbose)
        fails, info = checker(r)
        return name, fails, info, r

    results = {}
    with concurrent.futures.ThreadPoolExecutor(max_workers=len(save_jobs)) as pool:
        futs = [pool.submit(run_save_job, job) for job in save_jobs]
        for fut in concurrent.futures.as_completed(futs):
            name, fails, info, r = fut.result()
            results[name] = (fails, info, r)

    saved_bytes = b""
    for name, *_ in save_jobs:
        fails, info, r = results[name]
        report(name, fails, info)
        if name == "save_planet_chosen":
            p = paths["save_planet"]
            if p.is_file():
                saved_bytes = p.read_bytes()

    # Phase 2: load cases using the save produced above.
    if len(saved_bytes) != SAVE_SIZE:
        report("load_cases", ["skipped: no complete save from save_planet_chosen"])
    else:
        paths["load"].write_bytes(saved_bytes)
        load_base_mouse = ["0:600:340:0"]
        load_base_mouse.extend(drag_events(3600, 10, 8, *FILE_LOAD))
        load_base_mouse.extend(click_events(5600, *DLG_CONTINUE))
        load_jobs = [
            ("load_chosen", load_base_mouse,
             {"SIMEARTH_FILE_DIALOG_SCRIPT": f"open:{paths['load']}"}, 10,
             lambda r: check_load_chosen(r, paths["load"])),
            ("load_cancel", load_base_mouse,
             {"SIMEARTH_FILE_DIALOG_SCRIPT": "cancel"}, 10,
             lambda r: check_load_cancel(r)),
            ("load_missing", load_base_mouse + click_events(7600, *SAVE_ERROR_CONTINUE),
             {"SIMEARTH_FILE_DIALOG_SCRIPT": f"open:{paths['missing']}"}, 11,
             lambda r: check_load_missing(r)),
        ]

        def run_load_job(job):
            name, mouse, extra_env, secs, checker = job
            keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
            r = run_case(name, game, work, exe, keys, mouse, secs, None,
                         extra_env, args.verbose)
            fails, info = checker(r)
            return name, fails, info, r

        with concurrent.futures.ThreadPoolExecutor(max_workers=len(load_jobs)) as pool:
            futs = [pool.submit(run_load_job, job) for job in load_jobs]
            for fut in concurrent.futures.as_completed(futs):
                name, fails, info, r = fut.result()
                results[name] = (fails, info, r)
        for name, *_ in load_jobs:
            fails, info, r = results[name]
            report(name, fails, info)

    # Phase 3: refusing a host-chosen path inside the game directory.
    refuse_path = game / "leaked.pla"
    r = run_case(
        "refuse_game_dir", game, work, exe, save_keys(),
        new_planet_mouse() + drag_events(12800, 10, 8, *FILE_SAVE),
        16, None,
        {"SIMEARTH_FILE_DIALOG_SCRIPT": f"save:{refuse_path}"}, args.verbose)
    fails, info = check_refuse_game_dir(r, game)
    report("refuse_game_dir", fails, info)

    link = work / "innocent"
    if os.name == "nt":     # a junction needs no privilege
        subprocess.run(["cmd", "/c", "mklink", "/J", str(link), str(game)],
                       check=True, stdout=subprocess.DEVNULL)
    else:
        link.symlink_to(game, target_is_directory=True)
    r = run_case(
        "refuse_game_dir_link", game, work, exe, save_keys(),
        new_planet_mouse() + drag_events(12800, 10, 8, *FILE_SAVE),
        16, None,
        {"SIMEARTH_FILE_DIALOG_SCRIPT": f"save:{link / 'leaked.pla'}"},
        args.verbose)
    fails, info = check_refuse_game_dir(r, game)
    report("refuse_game_dir_link", fails, info)
    os.rmdir(link) if os.name == "nt" else link.unlink()

    # Game directories must be untouched.
    game_after = dir_snapshot(game)
    orig_after = dir_snapshot(src_game)
    fails = []
    if game_after != game_before:
        fails.append("isolated game dir changed during file dialog tests")
    if orig_after != orig_before:
        fails.append("original game dir changed during file dialog tests")
    for root_name, snap in (("isolated", game_after), ("original", orig_after)):
        if any(k.lower().endswith(".pla") for k in snap):
            fails.append(f"{root_name} game dir contains leaked .pla file")
    report("game_dir_isolated", fails,
           f"{len(game_after)} files unchanged in both game dirs")

    print(f"\n{cases} cases, {len(failures)} failures")
    if failures:
        for f in failures:
            print(f"  - {f}")
        return 1
    print("FILE DIALOG OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
