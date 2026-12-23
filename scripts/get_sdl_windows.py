#!/usr/bin/env python3
"""Download the pinned SDL2 for MSVC development builds.

    py -3.14 scripts/get_sdl_windows.py

scripts/build.ps1 and CMake find it in work/release_tools/sdl-msvc.  It is the
official SDL2-devel package for x64 and x86; there is none for ARM64.
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import package_builder as pb  # noqa: E402

if __name__ == "__main__":
    out = pb.TOOLS / "sdl-msvc"
    pb.extract_zip(pb.fetch("SDL2-devel-2.32.10-VC.zip"), out)
    print(f"SDL2 for MSVC: {next(out.glob('SDL2-*'))}")
