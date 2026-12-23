#!/usr/bin/env python3
"""Build the static SDL2 that the game in the Windows release links.

    py -3.14 scripts/build_sdl_windows.py [--force]

Works on Windows and Linux; needs CMake and Ninja.  Zig and the SDL2 source are
the pinned ones of package_builder.py.  The result goes to
work/release_tools/sdl-windows.

The parts Lovelock does not use on Windows are left out: sound goes through winmm
(src/recomp/audio.c) and the picture through Direct3D or SDL's software renderer.
"""
from __future__ import annotations

import argparse
import hashlib
import re
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import package_builder as pb  # noqa: E402

SOURCE = "SDL2-2.32.10.tar.gz"
OPTIONS = {
    "SDL_SHARED": "OFF", "SDL_STATIC": "ON", "SDL_TEST": "OFF", "SDL_LIBC": "ON",
    "SDL_CCACHE": "OFF",
    "CMAKE_C_FLAGS": "-s",  # Zig adds debug data otherwise, 8 of 10 MB
    "SDL_AUDIO": "OFF", "SDL_HAPTIC": "OFF", "SDL_SENSOR": "OFF",
    "SDL_OPENGL": "OFF", "SDL_OPENGLES": "OFF", "SDL_VULKAN": "OFF",
    # See OPTIONS in build_sdl_linux.py.
    "SDL_OFFSCREEN": "OFF",
}
# What SDL_config.h must say, or the game loses its picture or gamepads.
REQUIRED = (
    "SDL_VIDEO_DRIVER_WINDOWS", "SDL_VIDEO_DRIVER_DUMMY", "SDL_VIDEO_RENDER_D3D",
    "SDL_VIDEO_RENDER_D3D11", "SDL_JOYSTICK_DINPUT", "SDL_JOYSTICK_XINPUT",
    "SDL_JOYSTICK_RAWINPUT", "SDL_JOYSTICK_HIDAPI",
)
FORBIDDEN = ("SDL_VIDEO_DRIVER_OFFSCREEN", "SDL_JOYSTICK_DISABLED")
SKIP_SDL = re.compile(r"SDL_(test|opengl|egl|vulkan|config_)")


def bundle_id() -> str:
    """Identifies the inputs; package_builder.py refuses any other bundle."""
    h = hashlib.sha256(Path(__file__).read_bytes().replace(b"\r\n", b"\n"))
    h.update(pb.WINDOWS_TARGET.encode())
    h.update(pb.PINNED[SOURCE]["sha256"].encode())
    h.update(pb.PINNED["zig-windows.zip"]["sha256"].encode())
    return h.hexdigest()


def check_config(text: str) -> None:
    on = set(re.findall(r"^#define (SDL_\w+) 1\s*$", text, re.M))
    bad = [f"{k} must be on" for k in REQUIRED if k not in on]
    bad += [f"{k} must be off" for k in FORBIDDEN if k in on]
    if bad:
        raise SystemExit("SDL2 was configured wrongly:\n  " + "\n  ".join(bad))


def build(force: bool = False) -> Path:
    out = pb.TOOLS / "sdl-windows"
    marker = out / pb.SDL_MARKER
    if not force and marker.is_file() and marker.read_text().strip() == bundle_id():
        print(f"SDL2 for Windows is up to date: {out}")
        return out
    zig = pb.host_zig(pb.ensure_tools((pb.HOST_ZIG,))).as_posix()
    work = pb.TOOLS / "sdl-build-windows"
    for d in (work, out):
        if d.exists():
            shutil.rmtree(d)
    pb.extract_linux_tar(pb.fetch(SOURCE), work / "src")
    src = next((work / "src").glob("SDL2-*"))
    # CMake's own Windows rules replace archive rules set in the toolchain file.
    rules = work / "rules.cmake"
    rules.write_text("""set(CMAKE_C_ARCHIVE_CREATE "<CMAKE_AR> ar qc <TARGET> <OBJECTS>")
set(CMAKE_C_ARCHIVE_APPEND "<CMAKE_AR> ar q <TARGET> <OBJECTS>")
set(CMAKE_C_ARCHIVE_FINISH "<CMAKE_RANLIB> ranlib <TARGET>")
""", encoding="utf-8")
    toolchain = work / "toolchain.cmake"
    toolchain.write_text(f"""set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER "{zig}" cc)
set(CMAKE_C_COMPILER_TARGET {pb.WINDOWS_TARGET})
set(CMAKE_RC_COMPILER "{zig}")
set(CMAKE_AR "{zig}" CACHE FILEPATH "")
set(CMAKE_RANLIB "{zig}" CACHE FILEPATH "")
set(CMAKE_USER_MAKE_RULES_OVERRIDE "{rules.as_posix()}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
""", encoding="utf-8")
    bld = work / "build"
    pb.run(["cmake", "-G", "Ninja", "-S", src, "-B", bld, "-DCMAKE_BUILD_TYPE=Release",
            f"-DCMAKE_TOOLCHAIN_FILE={toolchain.as_posix()}",
            *[f"-D{k}={v}" for k, v in OPTIONS.items()]])
    config = next(bld.glob("include-config-*/**/SDL_config.h"))
    check_config(config.read_text(encoding="utf-8"))
    pb.run(["cmake", "--build", bld, "--target", "SDL2-static"])

    (out / "lib").mkdir(parents=True)
    (out / "include").mkdir()
    shutil.copy2(bld / "libSDL2.a", out / "lib" / "libSDL2.a")
    for h in sorted((src / "include").glob("*.h")):
        if not SKIP_SDL.match(h.name):
            shutil.copy2(h, out / "include" / h.name)
    for h in config.parent.glob("*.h"):
        shutil.copy2(h, out / "include" / h.name)
    marker.write_text(bundle_id() + "\n", encoding="utf-8", newline="\n")
    print(f"built {out} ({(out / 'lib' / 'libSDL2.a').stat().st_size} byte library)")
    return out


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--force", action="store_true", help="rebuild even if up to date")
    build(ap.parse_args().force)
