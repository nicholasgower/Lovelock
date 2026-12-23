#!/usr/bin/env python3
"""Headless regression test for host automatic .pla save backups.

Covers:
  * New Planet -> Save Planet creating a fresh test.pla (no prior file, so no
    backup) and producing a complete 40,987-byte save in the process cwd.
  * Save As OVERWRITE Yes over a pre-existing sentinel alt.pla: the old bytes
    are copied verbatim to work/backups/<stem>_<timestamp>-<seq>.pla before
    the guest overwrites the save, while the guest-visible save stays a
    complete 40,987-byte file.
  * Load Planet (read-only open) leaves the save byte-identical and creates
    no backup.
  * SIMEARTH_SAVE_BACKUPS=0 suppresses backups.
  * SIMEARTH_BACKUP_DIR overrides the destination directory.

All runs happen under work/save_backup_tests/<case>/ with an isolated copy of
the game files under work/save_backup_tests/game; the original game directory
is hashed before/after and must remain unchanged.  Backups must never leak
into the cwd, game dir, or tracked files.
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
FILE_SAVE = (50, 54)
FILE_SAVE_AS = (50, 69)
DLG_CONTINUE = (374, 153)
NEW_PLANET_EASY = (199, 91)
NEW_PLANET_RANDOM = (137, 160)
NEW_PLANET_GEOLOGIC = (220, 138)
NEW_PLANET_BEGIN = (218, 308)
NEW_PLANET_INTRO_DISMISS = (320, 260)
SAVE_DIALOG_NAME = (300, 58)
SAVE_DIALOG_SAVE = (388, 168)
SAVE_AS_DIALOG_NAME = (300, 62)
SAVE_AS_DIALOG_SAVE = (385, 174)
LOAD_DIALOG_ROW = (170, 160)
LOAD_DIALOG_LOAD = (397, 157)
SAVE_OVERWRITE_YES = (300, 188)
SAVED_OK_CONTINUE = (313, 188)
SAVE_SIZE = 40987
SENTINEL = b"RECOMP-SAVE-BACKUP-SENTINEL-OLD-ALT-PLA\n" * 3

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


def backup_files(run_dir: Path, rel: str = "work/backups") -> list[Path]:
    d = run_dir / rel
    if not d.is_dir():
        return []
    return sorted(p for p in d.rglob("*") if p.is_file() and p.name != "saves.index")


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


def save_as_overwrite_mouse():
    keys = keys_script([
        (1200, KEY_ENTER), (2400, KEY_ENTER),
        (15400, "1e61"), (15700, "266c"), (16000, "1474"),  # a l t
    ])
    mouse = new_planet_mouse()
    mouse.extend(drag_events(12800, 10, 8, *FILE_SAVE_AS))
    mouse.extend(click_events(15000, *SAVE_AS_DIALOG_NAME))
    mouse.extend(click_events(16200, *SAVE_AS_DIALOG_SAVE))
    mouse.extend(click_events(18000, *SAVE_OVERWRITE_YES))
    mouse.extend(click_events(22200, *SAVED_OK_CONTINUE))
    return keys, mouse


def check_create(r: dict):
    fails: list[str] = []
    common_checks(fails, r)
    rd = r["run_dir"]
    save_path = rd / "test.pla"
    saved_bytes = b""
    if not save_path.is_file():
        fails.append("Save Planet did not create cwd test.pla")
    else:
        saved_bytes = save_path.read_bytes()
        if len(saved_bytes) != SAVE_SIZE:
            fails.append(f"test.pla size {len(saved_bytes)} != {SAVE_SIZE}")
    backups = backup_files(rd)
    if backups:
        fails.append(
            f"backup created for fresh create: {[p.name for p in backups]}")
    if "[DOS] backup" in r["text"]:
        fails.append("backup log emitted for fresh create")
    top_plas = sorted(p.name for p in rd.glob("*.pla"))
    if top_plas != ["test.pla"]:
        fails.append(f"unexpected cwd .pla files: {top_plas}")
    info = f"test.pla={len(saved_bytes)} bytes, backups=0"
    return fails, info, saved_bytes


def check_overwrite_default(r: dict):
    fails: list[str] = []
    common_checks(fails, r)
    rd = r["run_dir"]
    alt = rd / "alt.pla"
    if not alt.is_file():
        fails.append("overwrite did not leave cwd alt.pla")
    else:
        data = alt.read_bytes()
        if len(data) != SAVE_SIZE:
            fails.append(
                f"overwritten alt.pla size {len(data)} != {SAVE_SIZE}")
        if data == SENTINEL:
            fails.append("overwritten alt.pla still contains sentinel")
    backups = backup_files(rd)
    if len(backups) != 1:
        fails.append(
            f"expected exactly 1 backup in work/backups, got "
            f"{[p.name for p in backups]}")
    else:
        b = backups[0]
        if not re.match(r"^alt_\d{8}-\d{6}-\d{3}-\d{3}\.pla$", b.name):
            fails.append(f"backup name not sortable/collision-safe: {b.name}")
        bdata = b.read_bytes()
        if bdata != SENTINEL:
            fails.append(
                f"backup bytes differ from prior save (got {len(bdata)} bytes, "
                f"expected {len(SENTINEL)})")
    blog = re.findall(r"\[DOS\] backup ", r["text"])
    if len(blog) != 1:
        fails.append(
            f"expected one [DOS] backup log line, got {len(blog)}")
    if not re.search(
            r"\[DOS\] backup '[^']*alt\.pla' -> "
            r"'work/backups/alt_[^']+\.pla' \("
            + str(len(SENTINEL)) + r" bytes\)", r["text"]):
        fails.append("missing clear [DOS] backup log line with default path")
    if not re.search(r"\[DOS\] open '[^']*alt\.pla' mode=2 -> ok",
                     r["text"], re.I):
        fails.append("Save As overwrite did not open existing alt.pla mode=2")
    top_plas = sorted(p.name for p in rd.glob("*.pla"))
    if top_plas != ["alt.pla"]:
        fails.append(f"unexpected cwd .pla files: {top_plas}")
    if (rd / "backups").exists():
        fails.append("backups directory leaked into cwd root")
    info = (f"alt.pla={alt.stat().st_size if alt.is_file() else -1} bytes, "
            f"backups={[p.name for p in backups]}")
    return fails, info, None


def check_disabled(r: dict):
    fails: list[str] = []
    common_checks(fails, r)
    rd = r["run_dir"]
    alt = rd / "alt.pla"
    if not alt.is_file() or alt.stat().st_size != SAVE_SIZE:
        fails.append(
            f"overwrite with backups disabled wrote alt.pla size "
            f"{alt.stat().st_size if alt.is_file() else -1} != {SAVE_SIZE}")
    if backup_files(rd):
        fails.append(
            f"SIMEARTH_SAVE_BACKUPS=0 still created backups: "
            f"{[p.name for p in backup_files(rd)]}")
    if "[DOS] backup" in r["text"]:
        fails.append("backup log emitted with SIMEARTH_SAVE_BACKUPS=0")
    info = (f"alt.pla={alt.stat().st_size if alt.is_file() else -1} bytes, "
            "backups=0")
    return fails, info, None


def check_override(r: dict):
    fails: list[str] = []
    common_checks(fails, r)
    rd = r["run_dir"]
    alt = rd / "alt.pla"
    if not alt.is_file() or alt.stat().st_size != SAVE_SIZE:
        fails.append(
            f"override overwrite wrote alt.pla size "
            f"{alt.stat().st_size if alt.is_file() else -1} != {SAVE_SIZE}")
    alt_backups = backup_files(rd, "work/alternate_backups")
    if len(alt_backups) != 1 or alt_backups[0].read_bytes() != SENTINEL:
        fails.append(
            "SIMEARTH_BACKUP_DIR override did not receive exact sentinel "
            f"backup: {[p.name for p in alt_backups]}")
    if backup_files(rd):
        fails.append("default work/backups used despite SIMEARTH_BACKUP_DIR")
    if not re.search(
            r"\[DOS\] backup '[^']*alt\.pla' -> "
            r"'work/alternate_backups/alt_[^']+\.pla'", r["text"]):
        fails.append("override backup log missing alternate path")
    info = f"backups={[p.name for p in alt_backups]}"
    return fails, info, None


def check_failure_warning(r: dict):
    fails: list[str] = []
    common_checks(fails, r)
    rd = r["run_dir"]
    alt = rd / "alt.pla"
    if not alt.is_file() or alt.stat().st_size != SAVE_SIZE:
        fails.append(
            f"overwrite with failing backup dir wrote alt.pla size "
            f"{alt.stat().st_size if alt.is_file() else -1} != {SAVE_SIZE}")
    if not re.search(r"\[DOS\] backup warning:", r["text"]):
        fails.append("missing clear [DOS] backup warning on failure")
    if re.search(r"\[DOS\] backup '", r["text"]):
        fails.append("backup success logged despite unwritable backup dir")
    if backup_files(rd):
        fails.append(
            f"backup appeared in default dir on failure: "
            f"{[p.name for p in backup_files(rd)]}")
    if not re.search(r"\[DOS\] open '[^']*alt\.pla' mode=2 -> ok",
                     r["text"], re.I):
        fails.append("save continued only after opening alt.pla mode=2")
    info = (f"alt.pla={alt.stat().st_size if alt.is_file() else -1} bytes, "
            "warning logged, save complete")
    return fails, info, None


def check_load(r: dict, saved_bytes: bytes):
    fails: list[str] = []
    common_checks(fails, r)
    rd = r["run_dir"]
    p = rd / "test.pla"
    if not p.is_file() or p.read_bytes() != saved_bytes:
        fails.append("Load Planet modified the read-only test.pla")
    if not re.search(r"\[DOS\] open '[^']*TEST\.pla' mode=0 -> ok",
                     r["text"], re.I):
        fails.append("Load Planet did not open TEST.pla mode=0")
    if backup_files(rd):
        fails.append(
            f"backup created on Load/read-only: "
            f"{[p.name for p in backup_files(rd)]}")
    if "[DOS] backup" in r["text"]:
        fails.append("backup log emitted on Load/read-only")
    info = (f"test.pla unchanged="
            f"{p.stat().st_size if p.is_file() else -1} bytes, backups=0")
    return fails, info, None


def run_with_retry(name: str, game: Path, work: Path, exe: Path, keys: str,
                   mouse, seconds: int, prepare, extra_env, checker,
                   attempts: int = 2, verbose: bool = False):
    """Run a scripted scenario, retrying once if the host was too busy and
    the scripted mouse timeline skipped an event.  Deterministic failures
    fail every attempt."""
    result = None
    for attempt in range(1, attempts + 1):
        r = run_case(name, game, work, exe, keys, mouse, seconds, prepare,
                     extra_env, verbose)
        fails, info, aux = checker(r)
        result = (fails, info, aux, r)
        if not fails or attempt == attempts:
            return result
        if verbose:
            print(f"  [{name}] attempt {attempt} failed ({fails[0]}); "
                  "retrying")


def main() -> int:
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
    work = ROOT / "work" / "save_backup_tests"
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

    # --- fresh Save Planet create (non-overwriting, no backup) ------------
    save_keys = keys_script([
        (1200, KEY_ENTER), (2400, KEY_ENTER),
        (15600, "1474"), (16000, "1265"), (16400, "1f73"), (16800, "1474"),
    ])
    save_mouse = new_planet_mouse()
    save_mouse.extend(drag_events(12800, 10, 8, *FILE_SAVE))
    save_mouse.extend(click_events(15000, *SAVE_DIALOG_NAME))
    save_mouse.extend(click_events(17700, *SAVE_DIALOG_SAVE))

    # --- Save As overwrite sentinel alt.pla ------------------------------
    ow_keys, ow_mouse = save_as_overwrite_mouse()

    def prep_alt(run_dir: Path):
        (run_dir / "alt.pla").write_bytes(SENTINEL)

    def prep_alt_blocked(run_dir: Path):
        (run_dir / "alt.pla").write_bytes(SENTINEL)
        (run_dir / "blocked").write_bytes(b"not a directory\n")

    def prep_load(run_dir: Path, saved_bytes: bytes):
        (run_dir / "test.pla").write_bytes(saved_bytes)

    jobs = [
        ("create_save", save_keys, save_mouse, 22, None, None, check_create),
        ("overwrite_sentinel", ow_keys, ow_mouse, 27, prep_alt, None,
         check_overwrite_default),
        ("backups_disabled", ow_keys, ow_mouse, 27, prep_alt,
         {"SIMEARTH_SAVE_BACKUPS": "0"}, check_disabled),
        ("backup_dir_override", ow_keys, ow_mouse, 27, prep_alt,
         {"SIMEARTH_BACKUP_DIR": "work/alternate_backups"}, check_override),
        ("backup_failure", ow_keys, ow_mouse, 27, prep_alt_blocked,
         {"SIMEARTH_BACKUP_DIR": "blocked/backups"}, check_failure_warning),
    ]
    results = {}
    with concurrent.futures.ThreadPoolExecutor(max_workers=len(jobs)) as pool:
        futs = {
            pool.submit(run_with_retry, name, game, work, exe, keys, mouse,
                        secs, prep, extra, checker, 2, args.verbose): name
            for name, keys, mouse, secs, prep, extra, checker in jobs
        }
        for fut in concurrent.futures.as_completed(futs):
            name = futs[fut]
            results[name] = fut.result()

    saved_bytes = b""
    for name in ("create_save", "overwrite_sentinel", "backups_disabled",
                 "backup_dir_override", "backup_failure"):
        fails, info, aux, _r = results[name]
        report(name, fails, info)
        if name == "create_save" and isinstance(aux, (bytes, bytearray)):
            saved_bytes = bytes(aux)

    # --- Load Planet (read-only) must not create a backup -----------------
    if not saved_bytes:
        report("load_readonly", ["skipped: no valid save from create_save"])
    else:
        load_keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
        load_mouse = ["0:600:340:0"]
        load_mouse.extend(drag_events(3600, 10, 8, *FILE_LOAD))
        load_mouse.extend(click_events(5600, *DLG_CONTINUE))
        load_mouse.extend(click_events(6600, *LOAD_DIALOG_ROW))
        load_mouse.extend(click_events(7400, *LOAD_DIALOG_LOAD))
        fails, info, _aux, _r = run_with_retry(
            "load_readonly", game, work, exe, load_keys, load_mouse, 11,
            lambda d: prep_load(d, saved_bytes), None,
            lambda r: check_load(r, saved_bytes), 2, args.verbose)
        report("load_readonly", fails, info)

    # --- game directories must be untouched ------------------------------
    game_after = dir_snapshot(game)
    orig_after = dir_snapshot(src_game)
    fails = []
    if game_after != game_before:
        fails.append("isolated game dir changed during save tests")
    if orig_after != orig_before:
        fails.append("original game dir changed during save tests")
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
    print("SAVE BACKUP OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
