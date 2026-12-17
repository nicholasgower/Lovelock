#!/usr/bin/env python3
"""Compile and run the standalone video HAL selftest (tools/video_selftest.c).

Uses gcc from PATH or the MSYS2 ucrt64 toolchain documented in AGENTS.md.
The test links src/recomp/video.c with small trace stubs and drives the video
HAL directly (no lifted game or original game files required).
"""
from __future__ import annotations

import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def find_gcc() -> tuple[str, str | None]:
    for cand in (os.environ.get("CC"), shutil.which("gcc"),
                 r"C:\msys64\ucrt64\bin\gcc.exe"):
        if cand and Path(cand).is_file():
            return cand, str(Path(cand).parent)
    raise SystemExit("gcc not found (set CC or install MSYS2 ucrt64 gcc)")


def main() -> int:
    gcc, gcc_dir = find_gcc()
    work = ROOT / "work"
    work.mkdir(exist_ok=True)
    exe = work / ("video_selftest.exe" if os.name == "nt" else "video_selftest")
    cmd = [
        gcc, "-std=c11", "-O2", "-Wall", "-DRECOMP_MEM_HOOK",
        "-I", str(ROOT / "src"), "-I", str(ROOT / "src" / "recomp"),
        str(ROOT / "tools" / "video_selftest.c"),
        str(ROOT / "src" / "recomp" / "video.c"),
        "-o", str(exe),
    ]
    env = os.environ.copy()
    if gcc_dir and gcc_dir not in env.get("PATH", "").split(os.pathsep):
        env["PATH"] = gcc_dir + os.pathsep + env.get("PATH", "")
    print("+", " ".join(cmd))
    rc = subprocess.call(cmd, cwd=str(ROOT), env=env)
    if rc != 0:
        return rc
    return subprocess.call([str(exe)], cwd=str(ROOT), env=env)


if __name__ == "__main__":
    sys.exit(main())
