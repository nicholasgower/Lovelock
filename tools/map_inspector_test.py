#!/usr/bin/env python3
"""Game-free tests for the map-cell inspector (issue #53).

Builds tools/map_inspector_test.c and runs its checks: decoder bounds, pointer
mapping for moved, scrolled, zoomed and resized windows, cell text, legends, the
overlay page, and that guest memory never changes.

It then compares the C decoder with the save layout in tools/save_format.py.  A
fixed pseudo-random planet is written as .pla bytes, loaded into a memory image
the way the game does it, and all 8,192 cells are decoded both ways.  --save adds
a real save file to that comparison.

    py -3.14 tools/map_inspector_test.py
    py -3.14 tools/map_inspector_test.py --compiler msvc
    py -3.14 tools/map_inspector_test.py --save path\\to\\test.pla
"""
from __future__ import annotations

import argparse
import os
import random
import shutil
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TOOLS = ROOT / "tools"
if str(TOOLS) not in sys.path:
    sys.path.insert(0, str(TOOLS))
import save_format  # noqa: E402
import symbol_metadata  # noqa: E402
from run_runtime_selftest import decode, find_gcc, find_vcvars  # noqa: E402
import test_settings  # noqa: F401  (keeps the player's settings out)

BUILD = ROOT / "work" / "map_inspector_test"
# Save chunks of the coarse layers, in GuestCoarse order.
COARSE_CHUNKS = (3, 4, 5, 6, 7, 8, 9)
MARS = 9


def build(compiler: str) -> Path | None:
    shutil.rmtree(BUILD, ignore_errors=True)
    BUILD.mkdir(parents=True)
    symbol_metadata.write_catalog_metadata(
        ROOT / "analysis" / "semantic_symbols.toml", BUILD / "gen", root=ROOT)
    exe = BUILD / ("map_inspector_test" + (".exe" if os.name == "nt" else ""))
    recomp = ROOT / "src" / "recomp"
    srcs = [TOOLS / "map_inspector_test.c",
            *(recomp / "host" / f"{n}.c" for n in
              ("guest_grid", "guest_map_view", "map_legend", "map_inspector",
               "guest_state", "host_pages", "host_text", "host_widgets"))]
    incs = [TOOLS, TOOLS / "host_tests", recomp, ROOT / "src", BUILD / "gen"]
    gcc = find_gcc()
    vcvars = find_vcvars() if os.name == "nt" else None
    if compiler == "auto":
        compiler = "gcc" if gcc else "msvc"
    env = os.environ.copy()
    if compiler == "gcc":
        if not gcc:
            raise SystemExit("gcc not found (set CC)")
        env["PATH"] = gcc[1] + os.pathsep + env.get("PATH", "")
        cmd = [gcc[0], "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
               *(a for i in incs for a in ("-I", str(i))),
               *map(str, srcs), "-o", str(exe), "-lm"]
    else:
        if not vcvars:
            raise SystemExit("MSVC vcvars64.bat not found (set VCVARS)")
        bat = BUILD / "build.bat"
        bat.write_text(
            f'@echo off\ncall "{vcvars}" >nul 2>&1\nif errorlevel 1 exit /b 1\n'
            "cl /nologo /std:c11 /O2 /W3 /WX /D_CRT_SECURE_NO_WARNINGS "
            + " ".join(f'/I "{i}"' for i in incs) + " "
            + " ".join(f'"{s}"' for s in srcs) + f' /Fe:"{exe}"\n',
            encoding="ascii")
        cmd = ["cmd", "/c", str(bat)]
    p = subprocess.run(cmd, cwd=BUILD, env=env, stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT)
    if p.returncode != 0 or not exe.is_file():
        print(decode(p.stdout))
        print("map_inspector_test: compile failed", file=sys.stderr)
        return None
    return exe


def layout() -> list[dict]:
    return save_format._layout(list(save_format.CHUNKS))


def synthetic_save() -> bytes:
    """Fixed made-up planet: random grids, plausible settings."""
    data = bytearray(random.Random(53).randbytes(save_format.EXPECTED_SIZE))
    lay = layout()
    for chunk, value in ((39, 11), (90, 8)):    # sea level, scenario id
        struct.pack_into("<H", data, lay[chunk]["file_offset"], value)
    return bytes(data)


def memory_image(save: bytes) -> bytes:
    mem = bytearray(0xA0000)
    for c in layout():
        blob = save[c["file_offset"]:c["file_offset"] + c["size"]]
        mem[c["linear"]:c["linear"] + c["size"]] = blob
    return bytes(mem)


def decode_save(save: bytes) -> list[list[int]]:
    """All cells straight from the file, by the documented layout."""
    at = [c["file_offset"] for c in layout()]
    sea = struct.unpack_from("<h", save, at[39])[0]
    step = 900 if struct.unpack_from("<H", save, at[90])[0] == MARS else 500
    out = []
    for row in range(128):
        for col in range(64):
            primary = struct.unpack_from("<H", save, at[1] + 2 * (row * 64 + col))[0]
            coarse = (row >> 1) * 32 + (col >> 1)
            out.append([row, col, primary, save[at[2] + row * 64 + col],
                        *(save[at[c] + coarse] for c in COARSE_CHUNKS),
                        ((primary & 0x1F) - sea) * step])
    return out


def compare(exe: Path, name: str, save: bytes) -> bool:
    if len(save) != save_format.EXPECTED_SIZE:
        print(f"FAIL {name}: {len(save)} bytes, not a complete save")
        return False
    image = BUILD / "mem.bin"
    image.write_bytes(memory_image(save))
    p = subprocess.run([str(exe), "cells", str(image)], cwd=BUILD,
                       stdout=subprocess.PIPE)
    got = [[int(v) for v in line.split()] for line in decode(p.stdout).splitlines()]
    want = decode_save(save)
    bad = sum(a != b for a, b in zip(got, want)) + abs(len(got) - len(want))
    ok = p.returncode == 0 and bad == 0
    print(f"{'PASS' if ok else 'FAIL'} {name}: {len(want)} cells, {bad} differ "
          "from the save_format.py layout")
    return ok


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--compiler", choices=["auto", "gcc", "msvc"], default="auto")
    ap.add_argument("--save", type=Path, action="append", default=[],
                    help="also compare this .pla file (repeatable)")
    args = ap.parse_args()
    exe = build(args.compiler)
    if exe is None:
        return 1
    p = subprocess.run([str(exe)], cwd=BUILD, stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT)
    print(decode(p.stdout).rstrip())
    ok = p.returncode == 0
    ok = compare(exe, "synthetic planet", synthetic_save()) and ok
    for path in args.save:
        ok = compare(exe, path.name, path.read_bytes()) and ok
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
