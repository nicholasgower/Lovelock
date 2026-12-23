#!/usr/bin/env python3
"""Headless tests for atomic .pla saves (src/recomp/host/).

``--selftest-only`` is game-free: it compiles tools/pla_file_check.c and checks
that the C validator and metadata agree with tools/save_format.py.

The full run also drives the lifted Save writer with SIMEARTH_SAVE_FAULT set
and checks that the previous save survives byte-identical, that the guest took
its own error path, and that no temp file is left:

  * short write, disk full and failed rename while overwriting (Save As);
  * disk full on a new Save Planet and on a host-dialog destination;
  * process killed mid-write, then the next start removing the temp file;
  * a successful overwrite as the control case.

Game-free DOS-level coverage is test_atomic_saves in tools/runtime_selftest.c.
"""
from __future__ import annotations

import argparse
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
if str(ROOT / "tools") not in sys.path:
    sys.path.insert(0, str(ROOT / "tools"))
import run_runtime_selftest as toolchain  # noqa: E402
import save_backup_test as flows  # noqa: E402
import save_format  # noqa: E402
import test_clock  # noqa: E402
import test_settings  # noqa: F401  (keeps the player's settings out)

SAVE_SIZE = save_format.EXPECTED_SIZE
SAVE_ERROR_CONTINUE = (308, 188)
# PlaMeta fields after the name, in the order pla_file_check.c prints them.
META_CHUNKS = (94, 93, 92, 90, 91, 23, 12, 24, 27, 39, 51, 52, 53, 54, 55, 56,
               95, 96, 98)
NO_META = ["", *[0] * len(META_CHUNKS)]
ERR_SIZE, ERR_SIGNATURE, ERR_NAME, ERR_IO = 1, 2, 4, 8
OLD = b"SAVE-ATOMIC-TEST-PREVIOUS-SAVE\n" * 5


def build_checker(out_dir: Path) -> Path:
    exe = out_dir / ("pla_file_check.exe" if os.name == "nt" else "pla_file_check")
    srcs = [ROOT / "tools" / "pla_file_check.c",
            ROOT / "src" / "recomp" / "host" / "pla_file.c",
            ROOT / "src" / "recomp" / "host" / "host_path.c",
            ROOT / "src" / "recomp" / "host" / "host_text.c"]
    gcc = toolchain.find_gcc()
    if gcc:
        env = os.environ.copy()
        env["PATH"] = gcc[1] + os.pathsep + env.get("PATH", "")
        subprocess.run([gcc[0], "-std=c11", "-Wall", "-Wextra", "-Werror",
                        "-I", str(ROOT / "src"), *map(str, srcs),
                        "-o", str(exe)], check=True, env=env)
        return exe
    vcvars = toolchain.find_vcvars() if os.name == "nt" else None
    if not vcvars:
        raise SystemExit("no C compiler found (set CC or VCVARS / install gcc)")
    bat = out_dir / "build.bat"
    bat.write_text(
        f'@call "{vcvars}" >nul 2>&1\r\n'
        f'@cl /nologo /std:c11 /D_CRT_SECURE_NO_WARNINGS /I "{ROOT / "src"}" '
        + " ".join(f'"{s}"' for s in srcs) + f' /Fe:"{exe}"\r\n', encoding="ascii")
    subprocess.run(["cmd", "/c", str(bat)], cwd=out_dir, check=True)
    return exe


def python_view(data: bytes) -> tuple[int, list]:
    """save_format.py errors and metadata in pla_file.c terms."""
    errors = 0
    for msg in save_format.validate_save(data)["errors"]:
        if "signature" in msg:
            errors |= ERR_SIGNATURE
        elif "NUL-terminated" in msg:
            errors |= ERR_NAME
        else:
            errors |= ERR_SIZE
    if errors & (ERR_SIZE | ERR_SIGNATURE):
        return errors, NO_META
    at = {c["id"]: c for c in save_format._layout(list(save_format.CHUNKS))}

    def value(chunk: int) -> int:
        c = at[chunk]
        return int.from_bytes(
            data[c["file_offset"]:c["file_offset"] + c["size"]], "little")

    name = data[2:24].split(b"\0")[0].decode("ascii")
    return errors, [name] + [value(c) for c in META_CHUNKS]


def selftest(work: Path) -> int:
    work.mkdir(parents=True, exist_ok=True)
    exe = build_checker(work)
    # Distinct bytes everywhere, so a wrong metadata offset cannot match.
    good = bytearray((i * 7 + (i >> 8)) & 0xFF for i in range(SAVE_SIZE))
    good[2:24] = b"Test World".ljust(22, b"\0")
    good[0x41:0x49] = b"CITYMCRP"
    unsigned = bytearray(good)
    unsigned[0x41] = 0
    unterminated = bytearray(good)
    unterminated[2:24] = b"A" * 22
    files = {
        "good": bytes(good), "short": bytes(good[:-1]),
        "long": bytes(good) + b"X", "unsigned": bytes(unsigned),
        "unterminated": bytes(unterminated), "tiny": bytes(good[:50]),
        "empty": b"",
    }
    paths = []
    for name, data in files.items():
        paths.append(work / f"{name}.pla")
        paths[-1].write_bytes(data)
    paths.append(work / "absent.pla")
    out = subprocess.run([str(exe), *map(str, paths)], check=True,
                         capture_output=True, text=True).stdout.splitlines()
    failures = 0
    for name, line in zip([*files, "absent"], out, strict=True):
        cols = line.split("|")
        got = (int(cols[0]), [cols[1]] + [int(v) for v in cols[2:]])
        want = (python_view(files[name]) if name in files
                else (ERR_IO, NO_META))
        ok = got == want
        failures += not ok
        print(f"{'PASS' if ok else 'FAIL'} validator_{name}: C={got}"
              + ("" if ok else f" Python={want}"))
    print(f"save_atomic selftest: {len(out)} cases, {failures} failures")
    return 1 if failures else 0


def temps(folder: Path) -> list[str]:
    return sorted(p.name for p in folder.glob("*.lvtmp"))


def run_game_cases(args) -> int:
    exe, src_game = Path(args.exe).resolve(), Path(args.game_dir).resolve()
    if not exe.is_file() or not src_game.is_dir():
        print(f"FAIL: missing exe or game dir: {exe}, {src_game}")
        return 1
    work = ROOT / "work" / "save_atomic_tests"
    if work.exists():
        shutil.rmtree(work)
    game = work / "game"
    game.mkdir(parents=True)
    for f in src_game.iterdir():
        if f.is_file():
            shutil.copyfile(f, game / f.name)
    game_before = flows.dir_snapshot(game)

    # Save As -> "alt" -> OVERWRITE Yes, then Continue on either modal.
    ow_keys, ow_mouse = flows.save_as_overwrite_mouse()
    ow_mouse = ow_mouse[:-3] + flows.click_events(20500, *SAVE_ERROR_CONTINUE)
    # Save Planet -> "test" (new file).
    new_keys = flows.keys_script([
        (1200, flows.KEY_ENTER), (2400, flows.KEY_ENTER),
        (15600, "1474"), (16000, "1265"), (16400, "1f73"), (16800, "1474")])
    new_mouse = flows.new_planet_mouse()
    new_mouse += flows.drag_events(12800, 10, 8, *flows.FILE_SAVE)
    new_mouse += flows.click_events(15000, *flows.SAVE_DIALOG_NAME)
    new_mouse += flows.click_events(17700, *flows.SAVE_DIALOG_SAVE)
    new_mouse += flows.click_events(20500, *SAVE_ERROR_CONTINUE)
    # Save Planet through the scripted host dialog.
    dlg_keys = flows.keys_script([(1200, flows.KEY_ENTER), (2400, flows.KEY_ENTER)])
    dlg_mouse = flows.new_planet_mouse()
    dlg_mouse += flows.drag_events(12800, 10, 8, *flows.FILE_SAVE)
    dlg_mouse += flows.click_events(17500, *SAVE_ERROR_CONTINUE)
    chosen = work / "chosen" / "picked.pla"
    chosen.parent.mkdir()
    chosen.write_bytes(OLD)

    def with_old(run_dir: Path):
        (run_dir / "alt.pla").write_bytes(OLD)

    def expect_failed(r, target: Path, old: bytes | None):
        fails: list[str] = []
        flows.common_checks(fails, r)
        now = target.read_bytes() if target.is_file() else None
        if now != old:
            fails.append(f"{target.name} changed or appeared after a failed save")
        if "[SAVE] failed" not in r["text"]:
            fails.append("no [SAVE] failed line")
        # The guest deletes by name only in its write-error path.
        if not re.search(r"\[DOS\] delete '[^']*' -> ignored after failed save",
                         r["text"]):
            fails.append("guest did not reach its write-error path")
        if "Saved correctly" in r["text"]:
            fails.append("guest reported success")
        return fails + leftovers(r, target)

    def leftovers(r, target: Path):
        found = temps(r["run_dir"]) + temps(target.parent)
        return [f"temp files left: {found}"] if found else []

    def expect_saved(r):
        fails: list[str] = []
        flows.common_checks(fails, r)
        target = r["run_dir"] / "alt.pla"
        report = save_format.validate_save(target.read_bytes())
        if not report["ok"]:
            fails.append(f"published save invalid: {report['errors']}")
        if r["text"].count("[SAVE] published") != 1:
            fails.append("expected one [SAVE] published line")
        if not re.search(r"\[DOS\] close save h=\d+ -> ok", r["text"]):
            fails.append("guest close after Continue was not seen")
        backups = flows.backup_files(r["run_dir"])
        if len(backups) != 1 or backups[0].read_bytes() != OLD:
            fails.append("expected exactly one backup of the old save")
        return fails + leftovers(r, target)

    def expect_killed(r):
        fails = []
        if r["rc"] != 9:
            fails.append(f"exit code {r['rc']}, expected 9 from the kill fault")
        if (r["run_dir"] / "alt.pla").read_bytes() != OLD:
            fails.append("alt.pla changed although the save never finished")
        left = temps(r["run_dir"])
        if len(left) != 1:
            fails.append(f"expected one marked temp file, got {left}")
        return fails

    def fault(spec: str, **extra):
        return {"SIMEARTH_SAVE_FAULT": spec, **extra}

    def alt(r):
        return r["run_dir"] / "alt.pla"

    jobs = [
        ("overwrite_ok", ow_keys, ow_mouse, with_old, None, expect_saved),
        ("overwrite_short_write", ow_keys, ow_mouse, with_old,
         fault("short:20000"), lambda r: expect_failed(r, alt(r), OLD)),
        ("overwrite_disk_full", ow_keys, ow_mouse, with_old,
         fault("full:40900"), lambda r: expect_failed(r, alt(r), OLD)),
        ("overwrite_rename_fails", ow_keys, ow_mouse, with_old,
         fault("publish"), lambda r: expect_failed(r, alt(r), OLD)),
        ("new_save_disk_full", new_keys, new_mouse, None, fault("full:100"),
         lambda r: expect_failed(r, r["run_dir"] / "test.pla", None)),
        ("dialog_disk_full", dlg_keys, dlg_mouse, None,
         fault("full:20000", SIMEARTH_FILE_DIALOG_SCRIPT=f"save:{chosen}"),
         lambda r: expect_failed(r, chosen, OLD)),
        ("killed_mid_write", ow_keys, ow_mouse, with_old, fault("kill:20000"),
         expect_killed),
    ]

    failures = 0

    def report(name: str, fails: list[str]):
        nonlocal failures
        failures += bool(fails)
        print(f"{'FAIL' if fails else 'PASS'} {name}")
        for f in fails:
            print(f"  - {f}")

    def run_job(job):
        name, keys, mouse, prepare, env, check = job
        # One retry, as in save_backup_test.py: a busy host can skip an event.
        for _ in range(2):
            r = flows.run_case(name, game, work, exe, keys, mouse, 24, prepare,
                               env, args.verbose)
            fails = check(r)
            if not fails:
                break
        return fails, r

    with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
        results = list(pool.map(run_job, jobs))
    for job, (fails, _) in zip(jobs, results):
        report(job[0], fails)

    # A start two days later: the marked temp goes, the save stays.
    killed_dir = results[-1][1]["run_dir"]
    kept = {p.name: p.read_bytes() for p in killed_dir.iterdir() if p.is_file()
            and p.suffix in (".pla", ".lvtmp")}

    def restore(run_dir: Path):
        for name, data in kept.items():
            (run_dir / name).write_bytes(data)
            two_days_ago = time.time() - 2 * 86400  # younger ones are kept
            os.utime(run_dir / name, (two_days_ago, two_days_ago))

    r = flows.run_case("restart_cleans_temp", game, work, exe, "", ["0:600:340:0"],
                       4, restore, None, args.verbose)
    fails = []
    flows.common_checks(fails, r)
    if len(kept) != 2 or "[SAVE] removed unfinished save" not in r["text"]:
        fails.append("stale temp was not reported as removed")
    if alt(r).read_bytes() != OLD:
        fails.append("previous save changed during cleanup")
    report("restart_cleans_temp", fails + leftovers(r, alt(r)))

    report("game_dir_isolated",
           [] if flows.dir_snapshot(game) == game_before
           else ["game directory changed"])
    print(f"\n{len(jobs) + 2} cases, {failures} failures")
    return 1 if failures else 0


def main() -> int:
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", default=str(ROOT / "build" / "Lovelock.exe"))
    ap.add_argument("--game-dir", default=os.environ.get(
        "SIMEARTH_DIR",
        r"C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth"))
    ap.add_argument("--jobs", type=int, default=7)
    ap.add_argument("--selftest-only", action="store_true",
                    help="game-free validator parity check only")
    ap.add_argument("--verbose", action="store_true")
    test_clock.add_argument(ap)
    args = ap.parse_args()
    test_clock.configure(args)
    rc = selftest(ROOT / "work" / "save_atomic_selftest")
    if args.selftest_only or rc:
        return rc
    return run_game_cases(args)


if __name__ == "__main__":
    sys.exit(main())
