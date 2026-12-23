#!/usr/bin/env python3
"""Compile and link both Windows backends, also on Linux, without game files.

    python tools/windows_backends_test.py --stage <unpacked Windows release folder>

Uses the sources, SDL2 and link libraries of the release folder and the pinned
Zig, like the build on a player's PC, once with SDL2 and once with the Win32 GDI
window.  A stand-in replaces the lifted code.  Nothing is started.
"""
import argparse
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(ROOT / "scripts"), str(ROOT / "tools")]
import package_builder as pb  # noqa: E402
from linux_package_test import STUB_LIFTER  # noqa: E402

SETUP = (ROOT / "src/setup/lovelock_setup.c").read_text(encoding="utf-8")
LIBS = [n for n in re.findall(r'"(-l\w+)"', SETUP) if n not in ("-ldl", "-lm", "-lpthread")]


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--stage", required=True, type=Path)
    ap.add_argument("--work", type=Path, default=ROOT / "work" / "windows_backends_test")
    args = ap.parse_args()
    shutil.rmtree(args.work, ignore_errors=True)
    app, sdl = args.work / "app", args.stage / "payload" / "sdl"
    shutil.copytree(args.stage / "payload" / "app", app)
    lifter = app / "tools" / "lift_simearth.py"
    lifter.write_text(STUB_LIFTER, encoding="utf-8")
    src = app / "src"
    subprocess.run([sys.executable, str(lifter), f"--out={src / 'recomp/gen'}",
                    f"--catalog={app / 'analysis/semantic_symbols.toml'}"], check=True)
    zig = pb.host_zig(pb.ensure_tools((pb.HOST_ZIG,)))
    files = [src / "main.c", *sorted((src / "recomp").glob("*.c")),
             *sorted((src / "recomp/host").glob("*.c")), *sorted((src / "recomp/gen").glob("*.c"))]
    files = [f for f in files if f.name != "dos_compat.c"]
    failed = False
    for name, extra in (("sdl2", ["-DSIMEARTH_USE_SDL2", "-DSDL_MAIN_HANDLED",
                                  "-I", sdl / "include", sdl / "lib/libSDL2.a"]), ("gdi", [])):
        exe = args.work / f"{name}.exe"
        cmd = [zig, "cc", "-target", pb.WINDOWS_TARGET, "-std=gnu11", "-O1", "-s", "-w",
               "-DRECOMP_MEM_HOOK", "-DRECOMP_TRACE", "-DRECOMP_IRQ",
               '-DSIMEARTH_VERSION="test"', "-I", src, "-I", src / "recomp",
               "-I", src / "recomp/gen", *files, *extra,
               app / "res/lovelock_icon.o", *LIBS, "-o", exe]
        ok = subprocess.run([str(c) for c in cmd]).returncode == 0 and exe.is_file()
        data = exe.read_bytes() if ok else b""
        # Static SDL2, so the program must not ask for a DLL; and other tests tell
        # the two backends apart by this text.
        ok = ok and b"SDL2.dll" not in data and (b"SDL2" in data) == (name == "sdl2")
        failed |= not ok
        print(f"{'PASS' if ok else 'FAIL'} {name}: {len(data)} bytes", flush=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
