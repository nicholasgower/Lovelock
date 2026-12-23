#!/usr/bin/env python3
"""Compile and run the game-free runtime unit selftest (tools/runtime_selftest.c).

Links src/recomp/runtime16.c, src/recomp/video.c and src/recomp/enhancements.c
with minimal platform stubs from a fresh sandbox under work/runtime_selftest/ (cwd=run/, synthetic
read-only game files in game/).  Supports MSVC (cl via vcvars64.bat) and gcc
(MSYS2 ucrt64 / PATH / CC).  No lifted game code or original game files are
needed.

    py -3.14 tools/run_runtime_selftest.py
    py -3.14 tools/run_runtime_selftest.py --compiler msvc
    py -3.14 tools/run_runtime_selftest.py --compiler gcc --verbose
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SANDBOX = ROOT / "work" / "runtime_selftest"
TOOLS = ROOT / "tools"
if str(TOOLS) not in sys.path:
    sys.path.insert(0, str(TOOLS))
import symbol_metadata  # noqa: E402

# Fixtures the harness expects in its synthetic game directory; verified
# unchanged after the run so isolation tests prove nothing touched them.
GAME_FIXTURES = {
    "GAMEDATA.DAT": b"FROMGAME-CONTENT",
    "GAMEONLY.TXT": b"GAME-ONLY-SENTINEL",
    "DELME.TXT": b"GAME-DELETE-SENTINEL",
    "snap1.pcx": b"SNAP1-GAME-SENTINEL",
}


def find_gcc() -> tuple[str, str | None] | None:
    for cand in (os.environ.get("CC"), shutil.which("gcc"),
                 r"C:\msys64\ucrt64\bin\gcc.exe"):
        if cand and Path(cand).is_file():
            return cand, str(Path(cand).parent)
    return None


def find_vcvars() -> str | None:
    vcvars = os.environ.get("VCVARS")
    if vcvars and Path(vcvars).is_file():
        return vcvars
    cands = [
        Path(os.environ.get("ProgramFiles", "")) / r"Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat",
        Path(os.environ.get("ProgramFiles(x86)", "")) / r"Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat",
        Path(os.environ.get("ProgramFiles", "")) / r"Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat",
        Path(os.environ.get("ProgramFiles", "")) / r"Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat",
        Path(os.environ.get("ProgramFiles", "")) / r"Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat",
        Path(os.environ.get("ProgramFiles(x86)", "")) / r"Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat",
    ]
    for c in cands:
        if c.is_file():
            return str(c)
    return None


def make_sandbox() -> tuple[Path, Path, Path]:
    if SANDBOX.exists():
        shutil.rmtree(SANDBOX)
    run_dir = SANDBOX / "run"
    game_dir = SANDBOX / "game"
    build_dir = SANDBOX / "build"
    run_dir.mkdir(parents=True)
    game_dir.mkdir(parents=True)
    build_dir.mkdir(parents=True)
    for name, data in GAME_FIXTURES.items():
        (game_dir / name).write_bytes(data)
    return run_dir, game_dir, build_dir


def decode(raw: bytes) -> str:
    return raw.decode("utf-8", "replace")


def compile_gcc(gcc: str, gcc_dir: str | None, exe: Path,
                build_dir: Path, verbose: bool) -> tuple[int, str]:
    gen_dir = build_dir / "gen"
    cmd = [
        gcc, "-std=c11", "-O2", "-Wall",
        "-Wno-unused-variable", "-Wno-unused-function",
        "-Wno-stringop-truncation",
        "-DRECOMP_MEM_HOOK", "-DRECOMP_TRACE", "-DSIMEARTH_SELFTEST",
        "-I", str(ROOT / "src"), "-I", str(ROOT / "src" / "recomp"),
        "-I", str(gen_dir),
        str(ROOT / "tools" / "runtime_selftest.c"),
        str(ROOT / "src" / "recomp" / "runtime16.c"),
        str(ROOT / "src" / "recomp" / "video.c"),
        str(ROOT / "src" / "recomp" / "enhancements.c"),
        str(ROOT / "src" / "recomp" / "file_dialog.c"),
        str(ROOT / "src" / "recomp" / "crash_report.c"),
        str(ROOT / "src" / "recomp" / "host" / "host_text.c"),
        str(ROOT / "src" / "recomp" / "host" / "export_file.c"),
        str(ROOT / "src" / "recomp" / "host" / "guest_state.c"),
        str(ROOT / "src" / "recomp" / "host" / "guest_notice.c"),
        str(ROOT / "src" / "recomp" / "host" / "assist.c"),
        str(ROOT / "src" / "recomp" / "host" / "guest_assist.c"),
        str(ROOT / "src" / "recomp" / "host" / "event_log.c"),
        str(ROOT / "src" / "recomp" / "host" / "map_undo.c"),
        str(ROOT / "src" / "recomp" / "host" / "host_path.c"),
        str(ROOT / "src" / "recomp" / "host" / "save_backup.c"),
        str(ROOT / "src" / "recomp" / "host" / "save_index.c"),
        str(ROOT / "src" / "recomp" / "host" / "save_paths.c"),
        str(ROOT / "src" / "recomp" / "host" / "save_sync.c"),
        str(ROOT / "src" / "recomp" / "host" / "guest_command.c"),
        str(ROOT / "src" / "recomp" / "host" / "guest_speed.c"),
        str(ROOT / "src" / "recomp" / "host" / "pla_file.c"),
        str(ROOT / "src" / "recomp" / "host" / "save_service.c"),
        str(ROOT / "src" / "recomp" / "host" / "save_txn.c"),
        str(ROOT / "src" / "recomp" / "host" / "host_error.c"),
        str(ROOT / "src" / "recomp" / "host" / "guest_wheel.c"),
        str(gen_dir / symbol_metadata.SOURCE_NAME),
        "-o", str(exe),
    ]
    if os.name == "nt":
        cmd += ["-lcomdlg32", "-luser32", "-lgdi32", "-lshell32"]
    else:
        cmd += ["-lpthread"]
    env = os.environ.copy()
    if gcc_dir and gcc_dir not in env.get("PATH", "").split(os.pathsep):
        env["PATH"] = gcc_dir + os.pathsep + env.get("PATH", "")
    if verbose:
        print("+", " ".join(cmd))
    p = subprocess.run(cmd, cwd=str(build_dir), env=env,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    return p.returncode, decode(p.stdout)


def compile_msvc(vcvars: str, exe: Path, build_dir: Path,
                 verbose: bool) -> tuple[int, str]:
    src = ROOT / "src"
    gen_dir = build_dir / "gen"
    cl = (
        f'cl /nologo /std:c11 /O2 /W3 /D_CRT_SECURE_NO_WARNINGS /wd4267 '
        f'/DRECOMP_MEM_HOOK /DRECOMP_TRACE /DSIMEARTH_SELFTEST '
        f'/I "{src}" /I "{src / "recomp"}" /I "{gen_dir}" '
        f'"{ROOT / "tools" / "runtime_selftest.c"}" '
        f'"{src / "recomp" / "runtime16.c"}" '
        f'"{src / "recomp" / "video.c"}" '
        f'"{src / "recomp" / "enhancements.c"}" '
        f'"{src / "recomp" / "file_dialog.c"}" '
        f'"{src / "recomp" / "crash_report.c"}" '
        f'"{src / "recomp" / "host" / "host_text.c"}" '
        f'"{src / "recomp" / "host" / "export_file.c"}" '
        f'"{src / "recomp" / "host" / "guest_state.c"}" '
        f'"{src / "recomp" / "host" / "guest_notice.c"}" '
        f'"{src / "recomp" / "host" / "assist.c"}" '
        f'"{src / "recomp" / "host" / "guest_assist.c"}" '
        f'"{src / "recomp" / "host" / "event_log.c"}" '
        f'"{src / "recomp" / "host" / "map_undo.c"}" '
        f'"{src / "recomp" / "host" / "host_path.c"}" '
        f'"{src / "recomp" / "host" / "save_backup.c"}" '
        f'"{src / "recomp" / "host" / "save_index.c"}" '
        f'"{src / "recomp" / "host" / "save_paths.c"}" '
        f'"{src / "recomp" / "host" / "save_sync.c"}" '
        f'"{src / "recomp" / "host" / "guest_command.c"}" '
        f'"{src / "recomp" / "host" / "guest_speed.c"}" '
        f'"{src / "recomp" / "host" / "pla_file.c"}" '
        f'"{src / "recomp" / "host" / "save_service.c"}" '
        f'"{src / "recomp" / "host" / "save_txn.c"}" '
        f'"{src / "recomp" / "host" / "host_error.c"}" '
        f'"{src / "recomp" / "host" / "guest_wheel.c"}" '
        f'"{gen_dir / symbol_metadata.SOURCE_NAME}" '
        f'/Fe:"{exe}" /link comdlg32.lib'
        + (" user32.lib gdi32.lib shell32.lib" if os.name == "nt" else "")
    )
    bat = build_dir / "build_runtime_selftest.bat"
    bat.write_text(
        "@echo off\r\n"
        f'call "{vcvars}" >nul 2>&1\r\n'
        "if errorlevel 1 exit /b 1\r\n"
        f"{cl}\r\n",
        encoding="ascii",
    )
    if verbose:
        print("+", cl)
    p = subprocess.run(["cmd", "/c", str(bat)], cwd=str(build_dir),
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    return p.returncode, decode(p.stdout)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--compiler", choices=["auto", "gcc", "msvc"],
                    default="auto", help="compiler toolchain (default: auto)")
    ap.add_argument("--verbose", action="store_true",
                    help="print compiler command lines")
    args = ap.parse_args()

    gcc_info = find_gcc()
    vcvars = find_vcvars() if os.name == "nt" else None
    choice = args.compiler
    if choice == "auto":
        if gcc_info:
            choice = "gcc"
        elif vcvars:
            choice = "msvc"
        else:
            raise SystemExit("no C compiler found (set CC or VCVARS / install gcc)")

    run_dir, game_dir, build_dir = make_sandbox()
    exe = build_dir / ("runtime_selftest.exe" if os.name == "nt" else "runtime_selftest")
    # Emit the catalog-derived symbol metadata into the sandbox so the
    # game-free runtime selftest exercises the same generated header/table
    # without needing original game files or a full lift.
    try:
        symbol_metadata.write_catalog_metadata(
            ROOT / "analysis" / "semantic_symbols.toml",
            build_dir / "gen", root=ROOT)
    except symbol_metadata.MetadataError as exc:
        for msg in exc.errors:
            print(f"runtime_selftest: symbol metadata error: {msg}", file=sys.stderr)
        return 1

    if choice == "gcc":
        if not gcc_info:
            raise SystemExit("gcc not found (set CC or install MSYS2 ucrt64 gcc)")
        rc, out = compile_gcc(gcc_info[0], gcc_info[1], exe, build_dir, args.verbose)
    else:
        if not vcvars:
            raise SystemExit("MSVC vcvars64.bat not found (set VCVARS)")
        rc, out = compile_msvc(vcvars, exe, build_dir, args.verbose)

    if out.strip():
        print(out, end="" if out.endswith("\n") else "\n")
    if rc != 0 or not exe.is_file():
        print(f"runtime_selftest: compile failed (exit {rc})", file=sys.stderr)
        return rc or 1

    env = os.environ.copy()
    # Tests set/clear SIMEARTH_TIME_SCALE themselves; keep ambient trace off.
    env.pop("SIMEARTH_TRACE", None)
    env.pop("SIMEARTH_TIME_SCALE", None)
    env.pop("SIMEARTH_ENHANCE", None)
    for name in ("SIMEARTH_SAVE_FAULT", "SIMEARTH_SAVE_BACKUPS",
                 "SIMEARTH_BACKUP_DIR"):
        env.pop(name, None)
    env.pop("SIMEARTH_ENHANCE_TRACE", None)
    env.pop("SIMEARTH_ENHANCE_GUEST", None)
    env["RUNTIME_SELFTEST_GAME_DIR"] = str(game_dir)
    if choice == "gcc" and gcc_info and gcc_info[1]:
        if gcc_info[1] not in env.get("PATH", "").split(os.pathsep):
            env["PATH"] = gcc_info[1] + os.pathsep + env.get("PATH", "")

    p = subprocess.run([str(exe)], cwd=str(run_dir), env=env,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    text = decode(p.stdout)
    if text:
        print(text, end="" if text.endswith("\n") else "\n")
    if p.returncode != 0:
        print(f"runtime_selftest: failed (exit {p.returncode})", file=sys.stderr)
        return p.returncode

    # Verify the synthetic game directory was untouched by all DOS writes and
    # deletes (the harness also checks the known sentinels internally).
    actual = {f.name: f.read_bytes() for f in sorted(game_dir.iterdir())}
    if actual != GAME_FIXTURES:
        print("runtime_selftest: game-dir sentinel files changed!", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
