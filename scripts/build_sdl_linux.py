#!/usr/bin/env python3
"""Build the static SDL2 that the Linux release links into its programs.

    py -3.14 scripts/build_sdl_linux.py [--force]

Works on Windows and Linux; needs CMake and Ninja.  Everything else is pinned
and checked: Zig and the SDL2 source (package_builder.py) and the X11, PulseAudio
and ALSA headers below.  The result goes to work/release_tools/sdl-linux.

SDL2 itself is static, but it opens libX11, libpulse and libasound with dlopen
when the program starts.  That works only in a program that uses the player's
own glibc: dlopen in a static musl program always fails.  tools/
linux_package_test.py checks the finished package with a real display and sound
server.
"""
from __future__ import annotations

import argparse
import hashlib
import io
import re
import shutil
import sys
import tarfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import package_builder as pb  # noqa: E402

# Header packages of Debian 10, whose archive no longer changes.  The hashes are
# the ones in its signed package index.  Only headers are used, and only the few
# X11 ones that SDL_syswm.h includes are shipped.
DEBIAN = "https://archive.debian.org/debian/pool/main/"
HEADERS = {
    "x/xorgproto/x11proto-dev_2018.4-4_all.deb":
        "aa0237467fcb5ccabf6a93fc19fae4d76d8c6dfbf9e449edda5f6393e50d8674",
    "libx/libx11/libx11-dev_1.6.7-1+deb10u2_amd64.deb":
        "b73b03b5ea32d0456640486b9602593636e25a9366782b4e2e0c183d8db0c9f9",
    "libx/libxext/libxext-dev_1.3.3-1+b2_amd64.deb":
        "86ffd581902086ab0bf4381b28d8fbe66fc378de2db02a96a25705eeabee0c7b",
    "libx/libxcursor/libxcursor-dev_1.1.15-2_amd64.deb":
        "f3bf79f6a32a62d36856792792aaae7cad479d710ad90cbae1dacd02f38e93f6",
    "libx/libxi/libxi-dev_1.7.9-1_amd64.deb":
        "e111f3900ecb375d02bdcb01a93395bcf6a4f0409d56ffb140edf02d9dc1bb5d",
    "libx/libxfixes/libxfixes-dev_5.0.3-1_amd64.deb":
        "ea11a513c722e0587f4bf0d1433cb9825acbdf7a873a6fe82c7b8d9dd23ff738",
    "libx/libxrandr/libxrandr-dev_1.5.1-1_amd64.deb":
        "67d40174015e8b4e3e2fe3b6fb2990943321a168e0fbb2d12082f637914a0a2e",
    "libx/libxrender/libxrender-dev_0.9.10-1_amd64.deb":
        "135ed7c8a589e17d21718a91b5a7da48159f33c85e0b337aae9b9f484d3a4954",
    "libx/libxss/libxss-dev_1.2.3-1_amd64.deb":
        "11968b1ac7a10de3731be164b343a3c960633a003ee5629770e06927222ef36b",
    "p/pulseaudio/libpulse-dev_12.2-4+deb10u1_amd64.deb":
        "6aa5973e00ac561ee1219983d78c40fa6341fe7e4ce25acc0b047e297f9a8095",
    "a/alsa-lib/libasound2-dev_1.1.8-1_amd64.deb":
        "efcae0522800ac0f32a72d7ac240375effde06473bb5aeabbe20d2d4057c185e",
}
# SDL's CMake files take the name to dlopen from the file name they find, so
# each stand-in library is named exactly like the one players have installed.
# (A development link such as libpulse.so is absent on most players' systems.)
LIBS = {
    "X11_LIB": ("libX11.so.6", ("XNextEvent", "XGetEventData", "XFreeEventData",
                                "XkbKeycodeToKeysym")),
    "XEXT_LIB": ("libXext.so.6", ()),
    "XCURSOR_LIB": ("libXcursor.so.1", ()),
    "XI_LIB": ("libXi.so.6", ()),
    "XFIXES_LIB": ("libXfixes.so.3", ()),
    "XRANDR_LIB": ("libXrandr.so.2", ()),
    "XRENDER_LIB": ("libXrender.so.1", ()),
    "XSS_LIB": ("libXss.so.1", ()),
    "PULSE_LIB": ("libpulse.so.0", ()),
    "ASOUND_LIB": ("libasound.so.2", ()),
}
OPTIONS = {
    "SDL_SHARED": "OFF", "SDL_STATIC": "ON", "SDL_STATIC_PIC": "ON",
    "SDL_TEST": "OFF", "SDL_LIBC": "ON", "SDL_RPATH": "OFF", "SDL_CCACHE": "OFF",
    "SDL_X11": "ON", "SDL_X11_SHARED": "ON",
    "SDL_PULSEAUDIO": "ON", "SDL_PULSEAUDIO_SHARED": "ON",
    "SDL_ALSA": "ON", "SDL_ALSA_SHARED": "ON",
    # SDL falls back to its offscreen driver by itself, and then a program
    # without a display runs on unseen instead of reporting an error.
    "SDL_OFFSCREEN": "OFF",
    "SDL_WAYLAND": "OFF", "SDL_KMSDRM": "OFF", "SDL_OPENGL": "OFF",
    "SDL_OPENGLES": "OFF", "SDL_VULKAN": "OFF", "SDL_VIVANTE": "OFF",
    "SDL_RPI": "OFF", "SDL_DIRECTFB": "OFF", "SDL_PIPEWIRE": "OFF",
    "SDL_JACK": "OFF", "SDL_ESD": "OFF", "SDL_ARTS": "OFF", "SDL_NAS": "OFF",
    "SDL_SNDIO": "OFF", "SDL_FUSIONSOUND": "OFF", "SDL_OSS": "OFF",
    "SDL_LIBSAMPLERATE": "OFF", "SDL_DBUS": "OFF", "SDL_IBUS": "OFF",
    "SDL_FCITX": "OFF", "SDL_LIBUDEV": "OFF", "SDL_HIDAPI_LIBUSB": "OFF",
}
# What SDL_config.h must say, or the programs lose their window or sound.
REQUIRED = {
    "SDL_LOADSO_DLOPEN": "1",
    "SDL_VIDEO_DRIVER_X11": "1",
    "SDL_VIDEO_DRIVER_X11_DYNAMIC": '"libX11.so.6"',
    "SDL_VIDEO_DRIVER_X11_DYNAMIC_XEXT": '"libXext.so.6"',
    "SDL_VIDEO_DRIVER_X11_DYNAMIC_XCURSOR": '"libXcursor.so.1"',
    "SDL_VIDEO_DRIVER_X11_DYNAMIC_XINPUT2": '"libXi.so.6"',
    "SDL_VIDEO_DRIVER_X11_DYNAMIC_XFIXES": '"libXfixes.so.3"',
    "SDL_VIDEO_DRIVER_X11_DYNAMIC_XRANDR": '"libXrandr.so.2"',
    "SDL_VIDEO_DRIVER_X11_DYNAMIC_XSS": '"libXss.so.1"',
    "SDL_AUDIO_DRIVER_PULSEAUDIO_DYNAMIC": '"libpulse.so.0"',
    "SDL_AUDIO_DRIVER_ALSA_DYNAMIC": '"libasound.so.2"',
}
FORBIDDEN = ("SDL_VIDEO_DRIVER_OFFSCREEN",)
SHIP_X11 = ("X.h", "Xlib.h", "Xatom.h", "Xfuncproto.h", "Xosdefs.h")
SKIP_SDL = re.compile(r"SDL_(test|opengl|egl|vulkan|config_)")


def bundle_id() -> str:
    """Identifies the inputs; package_builder.py refuses any other bundle."""
    h = hashlib.sha256(Path(__file__).read_bytes().replace(b"\r\n", b"\n"))
    h.update(pb.LINUX_TARGET.encode())
    h.update(pb.PINNED["SDL2-2.32.10.tar.gz"]["sha256"].encode())
    h.update(pb.PINNED["zig-linux.tar.xz"]["sha256"].encode())
    return h.hexdigest()


def extract_headers(deb: Path, dest: Path) -> None:
    """Copy usr/include from a .deb (an ar archive holding data.tar.xz)."""
    raw = deb.read_bytes()
    if raw[:8] != b"!<arch>\n":
        raise SystemExit(f"{deb.name} is not a Debian package")
    pos = 8
    while pos + 60 <= len(raw):
        name = raw[pos:pos + 16].decode("ascii").strip().rstrip("/")
        size = int(raw[pos + 48:pos + 58])
        body = raw[pos + 60:pos + 60 + size]
        pos += 60 + size + (size & 1)
        if not name.startswith("data.tar"):
            continue
        with tarfile.open(fileobj=io.BytesIO(body), mode="r:*") as tf:
            for m in tf:
                parts = Path(m.name).parts
                if not m.isfile() or parts[:2] != ("usr", "include") or ".." in parts:
                    continue
                out = dest.joinpath(*parts[2:])
                out.parent.mkdir(parents=True, exist_ok=True)
                out.write_bytes(tf.extractfile(m).read())
        return
    raise SystemExit(f"{deb.name} has no data archive")


def check_config(text: str) -> None:
    got = dict(re.findall(r"^#define (SDL_\w+) (.+?)\s*$", text, re.M))
    bad = [f"{k} is {got.get(k)}, need {v}" for k, v in REQUIRED.items() if got.get(k) != v]
    bad += [f"{k} must be off" for k in FORBIDDEN if k in got]
    if bad:
        raise SystemExit("SDL2 was configured wrongly:\n  " + "\n  ".join(bad))


def build(force: bool = False) -> Path:
    out = pb.TOOLS / "sdl-linux"
    marker = out / pb.SDL_MARKER
    if not force and marker.is_file() and marker.read_text().strip() == bundle_id():
        print(f"SDL2 for Linux is up to date: {out}")
        return out
    zig = pb.host_zig(pb.ensure_tools((pb.HOST_ZIG,)))
    work = pb.TOOLS / "sdl-build-linux"
    for d in (work, out):
        if d.exists():
            shutil.rmtree(d)
    root, inc, lib = work / "root", work / "root" / "include", work / "root" / "lib"
    lib.mkdir(parents=True)
    for path, sha in HEADERS.items():
        extract_headers(pb.fetch(path.rsplit("/", 1)[1], {"url": DEBIAN + path, "sha256": sha}), inc)
    pb.extract_linux_tar(pb.fetch("SDL2-2.32.10.tar.gz"), work / "src")
    src = next((work / "src").glob("SDL2-*"))

    defs = dict(OPTIONS)
    for var, (soname, symbols) in LIBS.items():
        stub = work / "stub.c"
        stub.write_text("".join(f"void {s}(void) {{}}\n" for s in symbols) or "int unused;\n")
        pb.run([zig, "cc", "-target", pb.LINUX_TARGET, "-shared", "-nostdlib",
                f"-Wl,-soname,{soname}", stub, "-o", lib / soname])
        defs[var] = (lib / soname).as_posix()
    defs.update({
        "X_INCLUDEDIR": inc.as_posix(),
        "ALSA_INCLUDE_DIR": inc.as_posix(), "ALSA_LIBRARY": defs["ASOUND_LIB"],
        # Answers for pkg-config, which Windows does not have.
        "PKG_PULSEAUDIO_FOUND": "1", "__pkg_config_checked_PKG_PULSEAUDIO": "1",
        "__pkg_config_arguments_PKG_PULSEAUDIO": "libpulse>=0.9.15",
        "CMAKE_BUILD_TYPE": "Release", "CMAKE_C_FLAGS": f"-I{inc.as_posix()}",
    })
    z = zig.as_posix()
    toolchain = work / "toolchain.cmake"
    toolchain.write_text(f"""set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER "{z}" cc)
set(CMAKE_C_COMPILER_TARGET {pb.LINUX_TARGET})
set(CMAKE_AR "{z}" CACHE FILEPATH "")
set(CMAKE_RANLIB "{z}" CACHE FILEPATH "")
set(CMAKE_C_ARCHIVE_CREATE "<CMAKE_AR> ar qc <TARGET> <OBJECTS>")
set(CMAKE_C_ARCHIVE_APPEND "<CMAKE_AR> ar q <TARGET> <OBJECTS>")
set(CMAKE_C_ARCHIVE_FINISH "<CMAKE_RANLIB> ranlib <TARGET>")
set(CMAKE_FIND_ROOT_PATH "{root.as_posix()}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
""", encoding="utf-8")
    bld = work / "build"
    pb.run(["cmake", "-G", "Ninja", "-S", src, "-B", bld,
            f"-DCMAKE_TOOLCHAIN_FILE={toolchain.as_posix()}",
            *[f"-D{k}={v}" for k, v in defs.items()]])
    config = next(bld.glob("include-config-*/**/SDL_config.h"))
    check_config(config.read_text(encoding="utf-8"))
    pb.run(["cmake", "--build", bld, "--target", "SDL2-static"])

    (out / "lib").mkdir(parents=True)
    (out / "include" / "X11").mkdir(parents=True)
    shutil.copy2(bld / "libSDL2.a", out / "lib" / "libSDL2.a")
    for h in sorted((src / "include").glob("*.h")):
        if not SKIP_SDL.match(h.name):
            shutil.copy2(h, out / "include" / h.name)
    for h in config.parent.glob("*.h"):
        shutil.copy2(h, out / "include" / h.name)
    for name in SHIP_X11:
        shutil.copy2(inc / "X11" / name, out / "include" / "X11" / name)
    marker.write_text(bundle_id() + "\n", encoding="utf-8", newline="\n")
    print(f"built {out} ({(out / 'lib' / 'libSDL2.a').stat().st_size} byte library)")
    return out


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--force", action="store_true", help="rebuild even if up to date")
    build(ap.parse_args().force)
