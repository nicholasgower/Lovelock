#!/usr/bin/env python3
"""Tests for the window title and the application icon (issue #45).

Always, without game files: checks the tracked icon against its generator, then
builds and runs tools/host_title_test.c (guest state snapshot, clock rules,
CP437 names, truncation, change detection).

With --exe on Windows it also checks, without starting the program, that the
executable carries the icon resource, and that the window icons load in their own
sizes.

    py -3.14 tools/host_title_test.py
    py -3.14 tools/host_title_test.py --compiler msvc
    py -3.14 tools/host_title_test.py --exe build\\Lovelock.exe
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TOOLS = ROOT / "tools"
if str(TOOLS) not in sys.path:
    sys.path.insert(0, str(TOOLS))
import make_app_icon  # noqa: E402
import symbol_metadata  # noqa: E402
from run_runtime_selftest import decode, find_gcc, find_vcvars  # noqa: E402
import test_settings  # noqa: F401  (keeps the player's settings out)

RT_ICON, RT_GROUP_ICON, IDI_APPICON = 3, 14, 1


def build_and_run(compiler: str) -> bool:
    build = ROOT / "work" / "host_title_test"
    shutil.rmtree(build, ignore_errors=True)
    build.mkdir(parents=True)
    symbol_metadata.write_catalog_metadata(
        ROOT / "analysis" / "semantic_symbols.toml", build / "gen", root=ROOT)
    exe = build / ("host_title_test.exe" if os.name == "nt" else "host_title_test")
    recomp = ROOT / "src" / "recomp"
    srcs = [TOOLS / "host_title_test.c", recomp / "host" / "guest_state.c",
            recomp / "host" / "window_title.c", recomp / "host" / "host_text.c"]
    incs = [recomp, build / "gen"]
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
               *map(str, srcs), "-o", str(exe),
               *(("-luser32", "-lgdi32") if os.name == "nt" else ())]
    else:
        if not vcvars:
            raise SystemExit("MSVC vcvars64.bat not found (set VCVARS)")
        bat = build / "build.bat"
        bat.write_text(
            f'@echo off\ncall "{vcvars}" >nul 2>&1\nif errorlevel 1 exit /b 1\n'
            "cl /nologo /std:c11 /O2 /W3 /WX /D_CRT_SECURE_NO_WARNINGS "
            + " ".join(f'/I "{i}"' for i in incs) + " "
            + " ".join(f'"{s}"' for s in srcs) + f' /Fe:"{exe}" user32.lib gdi32.lib\n',
            encoding="ascii")
        cmd = ["cmd", "/c", str(bat)]
    p = subprocess.run(cmd, cwd=build, env=env, stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT)
    if p.returncode != 0 or not exe.is_file():
        print(decode(p.stdout))
        print("host_title_test: compile failed", file=sys.stderr)
        return False
    p = subprocess.run([str(exe)], cwd=build, env=env, stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT)
    print(decode(p.stdout).rstrip())
    return p.returncode == 0


def icon_sizes_in_exe(exe: Path) -> list[int]:
    """Sizes in the executable's application icon group (loaded as data)."""
    import ctypes
    from ctypes import wintypes as w
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.LoadLibraryExW.restype = w.HMODULE
    k.LoadLibraryExW.argtypes = [w.LPCWSTR, w.HANDLE, w.DWORD]
    k.FindResourceW.restype = w.HANDLE
    k.FindResourceW.argtypes = [w.HMODULE, ctypes.c_void_p, ctypes.c_void_p]
    k.LoadResource.restype = w.HANDLE
    k.LoadResource.argtypes = [w.HMODULE, w.HANDLE]
    k.LockResource.restype = ctypes.c_void_p
    k.LockResource.argtypes = [w.HANDLE]
    k.SizeofResource.restype = w.DWORD
    k.SizeofResource.argtypes = [w.HMODULE, w.HANDLE]
    k.FreeLibrary.argtypes = [w.HMODULE]
    mod = k.LoadLibraryExW(str(exe), None, 0x22)  # datafile | image resource
    if not mod:
        raise OSError(f"cannot open {exe}: {ctypes.get_last_error()}")
    try:
        res = k.FindResourceW(mod, IDI_APPICON, RT_GROUP_ICON)
        if not res:
            return []
        size = k.SizeofResource(mod, res)
        data = ctypes.string_at(k.LockResource(k.LoadResource(mod, res)), size)
        sizes = []
        for i in range(int.from_bytes(data[4:6], "little")):
            entry = data[6 + 14 * i:20 + 14 * i]
            if not k.FindResourceW(mod, int.from_bytes(entry[12:14], "little"),
                                   RT_ICON):
                return []
            sizes.append(entry[0] or 256)
        return sizes
    finally:
        k.FreeLibrary(mod)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--compiler", choices=["auto", "gcc", "msvc"], default="auto")
    ap.add_argument("--exe", type=Path, action="append", default=[],
                    help="Windows executable whose icon to check (repeatable)")
    args = ap.parse_args()
    ok = subprocess.run([sys.executable, str(TOOLS / "make_app_icon.py"),
                         "--check"]).returncode == 0
    ok = build_and_run(args.compiler) and ok
    for exe in args.exe:
        if os.name != "nt":
            print(f"SKIP {exe}: icon resources are checked on Windows only")
            continue
        sizes = icon_sizes_in_exe(exe.resolve())
        good = sizes == list(make_app_icon.ICO_SIZES)
        print(f"{'PASS' if good else 'FAIL'} {exe}: icon sizes {sizes}")
        test = ROOT / "work" / "host_title_test" / "host_title_test.exe"
        good = good and subprocess.run([str(test), str(exe.resolve())]).returncode == 0
        ok = ok and good
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
