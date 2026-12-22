#!/usr/bin/env python3
"""Check that CPU, video, PNG and audio results match the recorded x64 values.

Builds tools/arch_fixture.c and compares its digests with EXPECTED.  Run it on
each host CPU; it needs no game files.

    py -3.14 tools/arch_fixture_test.py [--compiler gcc|msvc] [--print]
"""
from __future__ import annotations

import argparse
import os
import platform
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from run_runtime_selftest import decode, find_gcc, find_vcvars  # noqa: E402

# Recorded on x64.  Change a value only for an intended behavior change, and
# only after x64 GCC and MSVC agree on the new one.
EXPECTED = {
    "cpu_flags8": "ea3185c9a123d6c5",
    "cpu_flags_wide": "e399b418c4104c6b",
    "cpu_bcd": "f434d72c6b3320d0",
    "cpu_memory": "b1b53465833ffd7f",
    "video_planar": "7443fea382b36d2a",
    "png_snapshot": "d4b3d9ac219c870a",
    "video_linear": "f3807afa7c3b1c11",
    "audio_speaker": "eec58515c26047b0",
    "audio_opl2": "966640a15ea7b309",
    "audio_ay8930": "99d03fa483c5f98a",
    "audio_sn76489": "26454bab28063c31",
}

SOURCES = ("tools/arch_fixture.c", "src/recomp/video.c", "src/recomp/audio.c",
           "src/recomp/host/png_write.c")
DEFINES = ("RECOMP_MEM_HOOK", "AUDIO_OFFLINE_TEST")


def build(compiler: str, out: Path) -> Path:
    exe = out / ("arch_fixture.exe" if os.name == "nt" else "arch_fixture")
    exe.unlink(missing_ok=True)
    env = os.environ.copy()
    if compiler == "gcc":
        gcc = find_gcc()
        if not gcc:
            raise SystemExit("gcc not found (set CC)")
        env["PATH"] = str(gcc[1]) + os.pathsep + env.get("PATH", "")
        cmd = [gcc[0], "-std=c11", "-O2", "-Wall", "-ffp-contract=off",
               *[f"-D{d}" for d in DEFINES], "-I", str(ROOT / "src"),
               "-I", str(ROOT / "src" / "recomp"),
               *[str(ROOT / s) for s in SOURCES], "-o", str(exe)]
    else:
        vcvars = find_vcvars()
        if not vcvars:
            raise SystemExit("MSVC vcvars64.bat not found (set VCVARS)")
        bat = out / "build_arch_fixture.bat"
        bat.write_text(
            f'@echo off\r\ncall "{vcvars}" >nul 2>&1\r\n'
            f'cl /nologo /std:c11 /O2 /W3 /D_CRT_SECURE_NO_WARNINGS '
            + " ".join(f"/D{d}" for d in DEFINES)
            + f' /I "{ROOT / "src"}" /I "{ROOT / "src" / "recomp"}" '
            + " ".join(f'"{ROOT / s}"' for s in SOURCES)
            + f' /Fe:"{exe}"\r\n', encoding="ascii")
        cmd = ["cmd", "/c", str(bat)]
    p = subprocess.run(cmd, cwd=out, env=env, stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT)
    if p.returncode or not exe.is_file():
        raise SystemExit(f"arch_fixture: compile failed\n{decode(p.stdout)}")
    return exe


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--compiler", choices=("auto", "gcc", "msvc"), default="auto")
    ap.add_argument("--print", action="store_true", help="print digests only")
    args = ap.parse_args()
    compiler = args.compiler
    if compiler == "auto":
        compiler = "gcc" if find_gcc() else "msvc"
    out = ROOT / "work" / "arch_fixture" / compiler
    out.mkdir(parents=True, exist_ok=True)
    text = decode(subprocess.run([str(build(compiler, out))], check=True,
                                 stdout=subprocess.PIPE).stdout)
    got = dict(line.split() for line in text.splitlines() if line.strip())
    if args.print:
        print(text, end="")
        return 0
    failures = 0
    for name in sorted(EXPECTED.keys() | got.keys()):
        ok = EXPECTED.get(name) == got.get(name)
        failures += not ok
        print(f"{'PASS' if ok else 'FAIL'} {name}"
              + ("" if ok else f": got {got.get(name)}, x64 {EXPECTED.get(name)}"))
    print(f"arch_fixture: {len(EXPECTED)} digests, {failures} failures "
          f"({compiler}, {platform.machine()})")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
