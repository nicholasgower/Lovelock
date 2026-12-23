#!/usr/bin/env python3
"""Mixer checks for src/recomp/audio.c (docs/AUDIO.md section 7).

Builds tools/audio_mixer_test.c and runs it: the mixer offline, the winmm
backend on a fake device (Windows only), and the SDL2 backend on SDL's dummy
audio driver when SDL2 is installed.  tools/audio_output_test.c covers choosing
and losing the output device (section 9).  Needs no game files and makes no sound.

    py -3.14 tools/audio_mixer_test.py
    python tools/audio_mixer_test.py --require-sdl     # fail if SDL2 is missing
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from audio_test import find_vcvars  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
WORK = ROOT / "work" / "audio_mixer"
MSYS = Path(r"C:\msys64\ucrt64")
INCLUDES = ["src", "src/recomp", "tools/host_tests"]
SOURCE = "tools/audio_mixer_test.c"


def find_gcc() -> str | None:
    msys = MSYS / "bin" / "gcc.exe"
    return shutil.which("gcc") or shutil.which("cc") or (
        str(msys) if msys.is_file() else None)


def sdl_flags() -> list[str] | None:
    if os.name == "nt":
        if not (MSYS / "include" / "SDL2" / "SDL.h").is_file():
            return None
        return [f"-I{MSYS / 'include' / 'SDL2'}", f"-L{MSYS / 'lib'}", "-lSDL2"]
    if not shutil.which("pkg-config"):
        return None
    cp = subprocess.run(["pkg-config", "--cflags", "--libs", "sdl2"],
                        stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    return cp.stdout.decode().split() if cp.returncode == 0 else None


def build_and_run(name: str, defs: list[str], libs: list[str], msvc: Path | None,
                  gcc: str | None, source: str = SOURCE) -> bool:
    exe = WORK / (f"{name}_msvc" if msvc else name)
    if os.name == "nt":
        exe = exe.with_suffix(".exe")
    exe.unlink(missing_ok=True)
    env = os.environ.copy()
    for k in list(env):
        if k.upper().startswith(("SIMEARTH_", "SDL_")):
            env.pop(k)
    if msvc:
        bat = exe.with_suffix(".bat")
        bat.write_text(
            f'@echo off\r\ncall "{msvc}" >nul 2>&1\r\n'
            "cl /nologo /std:c11 /O2 /W3 /WX /D_CRT_SECURE_NO_WARNINGS "
            + " ".join(f"/D{d}" for d in defs) + " "
            + " ".join(f"/I {i}" for i in INCLUDES)
            + f' "/Fe:{exe}" "/Fo:{exe.with_suffix(".obj")}" {source}\r\n',
            encoding="ascii")
        cmd = ["cmd", "/c", str(bat)]
    else:
        cmd = [gcc, "-std=gnu11", "-O2", "-ffp-contract=off", "-Wall", "-Wextra",
               "-Werror", "-Wno-unused",
               *[f"-D{d}" for d in defs], *[f"-I{i}" for i in INCLUDES],
               "-o", str(exe), source, *libs, "-lm"]
        env["PATH"] = str(Path(gcc).parent) + os.pathsep + env.get("PATH", "")
    cp = subprocess.run(cmd, cwd=ROOT, env=env, stdout=subprocess.PIPE,
                        stderr=subprocess.STDOUT)
    if cp.returncode or not exe.exists():
        print(f"FAIL {exe.stem}: build\n" + cp.stdout.decode("latin-1", "replace"))
        return False
    cp = subprocess.run([str(exe)], cwd=WORK, env=env, timeout=120,
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    print(cp.stdout.decode("latin-1", "replace").rstrip()
          + (f"  [{'msvc' if msvc else 'gcc'}]"))
    return cp.returncode == 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--require-sdl", action="store_true",
                    help="fail instead of skipping when SDL2 is not installed")
    args = ap.parse_args()
    WORK.mkdir(parents=True, exist_ok=True)
    gcc = find_gcc()
    vc = find_vcvars() if os.name == "nt" else None
    if not gcc and not vc:
        print("FAIL no C compiler found")
        return 1
    ok = True
    for msvc in ([vc] if vc else []) + ([None] if gcc else []):
        ok &= build_and_run("offline", ["AUDIO_OFFLINE_TEST"], [], msvc, gcc)
        ok &= build_and_run("output", [], [], msvc, gcc, "tools/audio_output_test.c")
        if os.name == "nt":
            ok &= build_and_run("winmm", ["MIXER_TEST_WINMM"], [], msvc, gcc)
    sdl = sdl_flags() if gcc else None
    if sdl is not None:
        ok &= build_and_run("sdl", ["MIXER_TEST_SDL", "SIMEARTH_USE_SDL2",
                                    "AUDIO_FORCE_SDL"], sdl, None, gcc)
    else:
        print("SKIP SDL2 backend: gcc or SDL2 not found")
        ok &= not args.require_sdl
    print("audio_mixer_test:", "OK" if ok else "FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())