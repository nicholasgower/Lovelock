#!/usr/bin/env python3
"""Build the Lovelock RecompLauncher-oriented portable release archives.

The shipped programs are setup/play bootstraps; they contain no lifted game
code.  Each archive carries pinned build tools (Python, Zig, SDL2) and
the project's MIT-licensed runtime/lift sources.  --prepare on the player's PC
lifts and compiles their own SimEarth copy under {data}.

Usage:
  py -3.14 scripts/package_builder.py [--platform windows|linux|all]
  py -3.14 scripts/package_builder.py --prepare-tools-only
  py -3.14 scripts/package_builder.py --version 0.7.0 --out out/release --force

This needs CMake and Ninja: scripts/build_sdl_windows.py and build_sdl_linux.py
build the static SDL2 that the programs link (docs/RELEASE.md).
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import urllib.request
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import make_app_icon  # noqa: E402

WORK = ROOT / "work"
TOOLS = WORK / "release_tools"
DOWNLOADS = TOOLS / "downloads"
EXTRACT = TOOLS / "extract"
STAGE = WORK / "release_builder"

# The Linux programs use the player's glibc, because SDL2 has to dlopen the X11
# and sound libraries and a static musl program cannot.  The number is the oldest
# glibc they start on; the bundled Python needs 2.17 as well.  Must match the
# target in src/setup/lovelock_setup.c.
LINUX_TARGET = "x86_64-linux-gnu.2.17"
WINDOWS_TARGET = "x86_64-windows-gnu"
SDL_MARKER = "BUNDLE_ID"

PINNED = {
    "zig-windows.zip": {
        "url": "https://ziglang.org/download/0.15.1/zig-x86_64-windows-0.15.1.zip",
        "sha256": "91e69e887ca8c943ce9a515df3af013d95a66a190a3df3f89221277ebad29e34",
    },
    "zig-linux.tar.xz": {
        "url": "https://ziglang.org/download/0.15.1/zig-x86_64-linux-0.15.1.tar.xz",
        "sha256": "c61c5da6edeea14ca51ecd5e4520c6f4189ef5250383db33d01848293bfafe05",
    },
    "python-windows.tar.gz": {
        "url": "https://github.com/astral-sh/python-build-standalone/releases/download/20261215/cpython-3.12.16%2B20261215-x86_64-pc-windows-msvc-install_only_stripped.tar.gz",
        "sha256": "51ce1061f62891598a63d3adefd55d4e6381ac82f2d2dbc7fe352511789831da",
    },
    "python-linux.tar.gz": {
        "url": "https://github.com/astral-sh/python-build-standalone/releases/download/20261215/cpython-3.12.16%2B20261215-x86_64-unknown-linux-gnu-install_only_stripped.tar.gz",
        "sha256": "482ab7e324d42b0701f9ae88a8a86e9591b84a9a89d69e91d760796474609aad",
    },
    "SDL2-2.32.10.tar.gz": {
        "url": "https://github.com/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-2.32.10.tar.gz",
        "sha256": "5f5993c530f084535c65a6879e9b26ad441169b3e25d789d83287040a9ca5165",
    },
    # Only for MSVC development builds: scripts/get_sdl_windows.py.
    "SDL2-devel-2.32.10-VC.zip": {
        "url": "https://github.com/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-devel-2.32.10-VC.zip",
        "sha256": "af347939395a58b365846aaea27391e69f9ec9d4dd650d6ac40802159b418a6e",
    },
    "appimagetool-1.9.1-x86_64.AppImage": {
        "url": "https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage",
        "sha256": "ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0",
    },
    # The program at the start of the AppImage.  Without --runtime-file,
    # appimagetool downloads whatever is newest and does not check it.  When this
    # changes, update scripts/appimage-runtime-licenses.txt.
    "appimage-runtime-20251108-x86_64": {
        "url": "https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64",
        "sha256": "2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d",
    },
}
APPIMAGE_RUNTIME = "appimage-runtime-20251108-x86_64"

# The parts of pcrecomp that lift the game on the player's PC, with LF line ends:
# upstream f7aa4db plus scripts/pcrecomp-computed-ret.patch.  Another version may
# not work with tools/lift_simearth.py, and tests without the game cannot tell.
PCRECOMP_FILES = {
    "tools/disasm/analyze.py":
        "b44e56f15971e0a8a452b43686aff0910548563e5978ff67bd0479b27dea8f5e",
    "tools/disasm/decode16.py":
        "32e768f0c2d4ee691260670569b3108ac03c21cb1d319bdd6c0e9a50a25b3cac",
    "tools/lift/lift16.py":
        "75dee337e361013cecd6a4fdfb866937d882514a69ac81e4c7f39f7e5dacc267",
    "tools/lift/__init__.py":
        "9c6ec1a46b475b2b3540a61486f978b52f37847dac89d437daa0bf1c0e811f7b",
}

# The setup bootstrap only needs the Python standard library modules below
# (direct, transitive and startup imports of the lifter).  Keep this list
# explicit so a future Python build cannot silently pull in pip, tkinter,
# tcl, the test packages, include/libs or precompiled bytecode again.
PY_STDLIB_DIRS = ("collections", "encodings", "importlib", "re", "tomllib", "urllib")
PY_STDLIB_FILES = frozenset({
    "__future__.py", "_collections_abc.py", "_compression.py",
    "_sitebuiltins.py", "_weakrefset.py", "abc.py", "argparse.py", "ast.py",
    "bisect.py", "bz2.py", "codecs.py", "contextlib.py", "copy.py",
    "copyreg.py", "dataclasses.py", "datetime.py", "dis.py", "enum.py",
    "fnmatch.py", "functools.py", "genericpath.py", "gettext.py",
    "inspect.py", "io.py", "ipaddress.py", "keyword.py", "linecache.py",
    "locale.py", "lzma.py", "ntpath.py", "opcode.py", "operator.py",
    "os.py", "pathlib.py", "pkgutil.py", "posixpath.py", "reprlib.py",
    "runpy.py", "shutil.py", "site.py", "stat.py", "string.py",
    "struct.py", "token.py", "tokenize.py", "traceback.py", "types.py",
    "typing.py", "warnings.py", "weakref.py", "zipimport.py",
})
PY_WIN_CORE_FILES = (
    "python.exe", "python312.dll", "python3.dll", "vcruntime140.dll",
    "vcruntime140_1.dll", "LICENSE.txt",
)
PY_WIN_DLLS = ("_bz2.pyd", "_lzma.pyd", "zlib1.dll")
PY_LINUX_DYNLOAD = frozenset({
    "_bisect", "_bz2", "_datetime", "_lzma", "_opcode", "_struct",
    "math", "zlib",
})
# Zig tools that zig cc needs to compile/link the C runtime for the target.
# Everything else in lib/ (other OS/arch libc headers, libc++, sanitizers,
# docs, package sources, build-web) is omitted.  The target's libc headers
# and compiler builtin headers are kept whole because Zig's own
# sub-compilation of the bundled mingw CRT/winpthreads/glibc start files includes
# additional standard headers not visible in the project sources alone.
ZIG_KEEP_LIB_DIRS = ("c", "compiler_rt", "include", "std")
ZIG_KEEP_LIBC_DIRS = {
    "windows": ("mingw",),
    "linux": ("glibc",),
}
ZIG_KEEP_LIBC_INCLUDE_DIRS = {
    "windows": ("any-windows-any",),
    "linux": ("any-linux-any", "generic-glibc", "x86-linux-any", "x86-linux-gnu"),
}


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def fetch(name: str, info: dict[str, str] | None = None) -> Path:
    info = info or PINNED[name]
    dest = DOWNLOADS / name
    DOWNLOADS.mkdir(parents=True, exist_ok=True)
    if not dest.is_file() or sha256_file(dest) != info["sha256"]:
        print(f"downloading {name} ...", flush=True)
        subprocess.run(["curl.exe" if os.name == "nt" else "curl", "-L", "--fail", "--retry", "3",
                        "-o", str(dest), info["url"]], check=True)
    got = sha256_file(dest)
    if got != info["sha256"]:
        raise SystemExit(f"checksum mismatch for {name}: {got} != {info['sha256']}")
    return dest


def extract_zip(src: Path, dest: Path) -> None:
    if dest.exists():
        shutil.rmtree(dest)
    dest.mkdir(parents=True)
    with zipfile.ZipFile(src) as zf:
        zf.extractall(dest)


def extract_linux_tar(src: Path, dest: Path) -> None:
    """Extract a Linux tar on Windows, materialising symlinks as copies."""
    if dest.exists():
        shutil.rmtree(dest)
    dest.mkdir(parents=True)
    with tarfile.open(src, "r:*") as tf:
        members = tf.getmembers()
        links = []
        for m in members:
            name = m.name.lstrip("./")
            if not name:
                continue
            out = dest / name
            if m.isdir():
                out.mkdir(parents=True, exist_ok=True)
            elif m.isfile():
                out.parent.mkdir(parents=True, exist_ok=True)
                with tf.extractfile(m) as rf, out.open("wb") as wf:
                    shutil.copyfileobj(rf, wf)
            elif m.issym() or m.islnk():
                links.append((m, out, name))
        for m, out, name in links:
            target = m.linkname
            if m.issym() and not target.startswith("/"):
                base = Path(name).parent
                # resolve normalised relative link path
                parts = []
                for part in (base / target).parts:
                    if part in ("", "."):
                        continue
                    if part == "..":
                        if parts:
                            parts.pop()
                    else:
                        parts.append(part)
                rel = Path(*parts)
            else:
                rel = Path(target.lstrip("/"))
            src_target = dest / rel
            out.parent.mkdir(parents=True, exist_ok=True)
            if src_target.is_file():
                try:
                    if out.exists() and os.path.samefile(src_target, out):
                        continue
                except OSError:
                    pass
                try:
                    shutil.copyfile(src_target, out)
                except shutil.SameFileError:
                    pass
            else:
                # Link outside the archive (e.g. /usr/lib): create a copy from
                # a previous materialised link if present; skip if unresolved.
                fallback = dest / Path(target).name
                if fallback.is_file():
                    shutil.copyfile(fallback, out)


HOST_ZIG = "zig_win" if os.name == "nt" else "zig_linux"


def ensure_tools(only: tuple[str, ...] = (), platform: str = "all") -> dict[str, Path]:
    """Download and unpack the pinned tools; `only` limits it by name.

    Building only the Linux archives does not need the Windows tools, except the
    Zig that runs here."""
    unpacked = {
        "zig_win": ("zig-windows.zip", "zig-windows", "zig-*/zig.exe"),
        "zig_linux": ("zig-linux.tar.xz", "zig-linux", "zig-*/zig"),
        "py_win": ("python-windows.tar.gz", "python-windows", "python"),
        "py_linux": ("python-linux.tar.gz", "python-linux", "python"),
    }
    EXTRACT.mkdir(parents=True, exist_ok=True)
    tools = {}
    for key, (archive, folder, inside) in unpacked.items():
        if (only and key not in only) or (
                platform == "linux" and key.endswith("_win") and key != HOST_ZIG):
            continue
        src, dest = fetch(archive), EXTRACT / folder
        if not dest.is_dir():
            (extract_zip if archive.endswith(".zip") else extract_linux_tar)(src, dest)
        tools[key] = next(dest.glob(inside))
    if "zig_linux" in tools and os.name != "nt":
        tools["zig_linux"].chmod(0o755)
    if not only:
        tools["sdl2_src"] = fetch("SDL2-2.32.10.tar.gz")
        fetch("appimagetool-1.9.1-x86_64.AppImage")
        fetch(APPIMAGE_RUNTIME)
    return tools


def host_zig(tools: dict[str, Path]) -> Path:
    """The Zig that runs on this machine; it builds for every target."""
    return tools[HOST_ZIG]


def sdl_bundle(platform: str) -> Path:
    """The static SDL2, built if it is missing or from other inputs."""
    if platform == "windows":
        import build_sdl_windows
        return build_sdl_windows.build()
    import build_sdl_linux
    return build_sdl_linux.build()


def read_version() -> str:
    text = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    m = re.search(r"project\s*\(\s*Lovelock\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)", text)
    if not m:
        raise SystemExit("cannot read Lovelock version from CMakeLists.txt")
    version = m.group(1)
    cl = (ROOT / "CHANGELOG.md").read_text(encoding="utf-8")
    if not re.search(rf"^##\s+{re.escape(version)}(?:\s|$)", cl, re.M):
        raise SystemExit(f"CHANGELOG.md has no '## {version}' heading")
    return version


def pcrecomp_dir() -> Path:
    cands = []
    env = os.environ.get("PCRECOMP_HOME") or os.environ.get("PCRECOMP")
    if env:
        cands.append(Path(env))
    cands += [Path(r"C:\Users\steph\Documents\pcrecomp"), ROOT.parent / "pcrecomp"]
    for c in cands:
        if (c / "tools" / "lift" / "lift16.py").is_file():
            return c
    raise SystemExit("cannot find pcrecomp checkout; set PCRECOMP_HOME")


def python_stdlib_keep(name: str, platform: str) -> bool:
    """Return True if a top-level Python stdlib entry is part of setup."""
    if name in PY_STDLIB_DIRS or name in PY_STDLIB_FILES:
        return True
    return platform == "linux" and name == "lib-dynload"


def copy_pruned_python(tools: dict[str, Path], platform: str, dst: Path) -> None:
    """Copy only the Python interpreter and stdlib needed by --prepare."""
    if dst.exists():
        shutil.rmtree(dst)
    dst.mkdir(parents=True)
    if platform == "windows":
        src = tools["py_win"]
        for name in PY_WIN_CORE_FILES:
            if (src / name).is_file():
                shutil.copy2(src / name, dst / name)
        lib_src, lib_dst = src / "Lib", dst / "Lib"
        lib_dst.mkdir(parents=True)
        ignore = shutil.ignore_patterns("__pycache__", "*.pyc", "*.pyo")
        for entry in sorted(lib_src.iterdir()):
            if not python_stdlib_keep(entry.name, platform):
                continue
            if entry.is_dir():
                shutil.copytree(entry, lib_dst / entry.name, ignore=ignore)
            elif entry.is_file():
                shutil.copy2(entry, lib_dst / entry.name)
        dll_dst = dst / "DLLs"
        dll_dst.mkdir()
        for name in PY_WIN_DLLS:
            if (src / "DLLs" / name).is_file():
                shutil.copy2(src / "DLLs" / name, dll_dst / name)
        return

    src = tools["py_linux"]
    (dst / "bin").mkdir()
    launcher = src / "bin" / "python3.12"
    if not launcher.is_file():
        launcher = src / "bin" / "python3"
    shutil.copy2(launcher, dst / "bin" / "python3")
    lib_src = src / "lib" / "python3.12"
    lib_dst = dst / "lib" / "python3.12"
    lib_dst.mkdir(parents=True)
    ignore = shutil.ignore_patterns("__pycache__", "*.pyc", "*.pyo")
    for entry in sorted(lib_src.iterdir()):
        if not python_stdlib_keep(entry.name, platform):
            continue
        if entry.name == "lib-dynload":
            dyn_dst = lib_dst / "lib-dynload"
            dyn_dst.mkdir()
            for so in sorted(entry.iterdir()):
                stem = so.name.split(".", 1)[0]
                if so.is_file() and stem in PY_LINUX_DYNLOAD:
                    shutil.copy2(so, dyn_dst / so.name)
        elif entry.is_dir():
            shutil.copytree(entry, lib_dst / entry.name, ignore=ignore)
        elif entry.is_file():
            shutil.copy2(entry, lib_dst / entry.name)


def zig_source_root(tools: dict[str, Path], platform: str) -> Path:
    exe = tools["zig_win"] if platform == "windows" else tools["zig_linux"]
    return exe.parent


def copy_pruned_zig(tools: dict[str, Path], platform: str, dst: Path) -> None:
    """Copy the Zig compiler plus only the target headers/libs zig cc needs."""
    if dst.exists():
        shutil.rmtree(dst)
    dst.mkdir(parents=True)
    src = zig_source_root(tools, platform)
    exe_name = "zig.exe" if platform == "windows" else "zig"
    shutil.copy2(src / exe_name, dst / exe_name)
    for name in ("LICENSE", "README.md"):
        if (src / name).is_file():
            shutil.copy2(src / name, dst / name)
    lib_src, lib_dst = src / "lib", dst / "lib"
    lib_dst.mkdir()
    for entry in sorted(lib_src.iterdir()):
        if entry.is_file():
            shutil.copy2(entry, lib_dst / entry.name)
    for name in ZIG_KEEP_LIB_DIRS:
        shutil.copytree(lib_src / name, lib_dst / name)
    for name in ZIG_KEEP_LIBC_DIRS[platform]:
        shutil.copytree(lib_src / "libc" / name, lib_dst / "libc" / name)
    for name in ZIG_KEEP_LIBC_INCLUDE_DIRS[platform]:
        include_src = lib_src / "libc" / "include" / name
        if not include_src.is_dir():
            raise SystemExit(f"missing Zig libc include directory {include_src}")
        shutil.copytree(include_src, lib_dst / "libc" / "include" / name)


def copy_app_payload(app: Path) -> Path:
    def cp(rel_src: str, rel_dst: str) -> None:
        src = ROOT / rel_src
        dst = app / rel_dst
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)

    cp("tools/lift_simearth.py", "tools/lift_simearth.py")
    cp("tools/symbol_metadata.py", "tools/symbol_metadata.py")
    cp("analysis/semantic_symbols.toml", "analysis/semantic_symbols.toml")
    cp("analysis/lift_misses.txt", "analysis/lift_misses.txt")
    cp("docs/MODULES.md", "docs/MODULES.md")
    cp("LICENSE", "LICENSE")
    cp("NOTICE", "NOTICE")
    cp("src/main.c", "src/main.c")
    recomp_root = ROOT / "src" / "recomp"
    for p in sorted(recomp_root.rglob("*")):
        if not p.is_file():
            continue
        rel = p.relative_to(recomp_root)
        if rel.parts and rel.parts[0] == "gen":
            continue
        cp(f"src/recomp/{rel.as_posix()}", f"src/recomp/{rel.as_posix()}")
    pc = pcrecomp_dir()
    for name, sha in PCRECOMP_FILES.items():
        if hashlib.sha256((pc / name).read_bytes().replace(b"\r\n", b"\n")).hexdigest() != sha:
            raise SystemExit(f"{pc / name} is not the pinned version; see PCRECOMP_FILES")
        dst = app / "vendor/pcrecomp" / name
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(pc / name, dst)
    if (pc / "LICENSE").is_file():
        shutil.copy2(pc / "LICENSE", app / "vendor/pcrecomp/LICENSE")
    return app


def write_licenses(payload: Path, tools: dict[str, Path]) -> None:
    lic = payload / "licenses"
    lic.mkdir(parents=True, exist_ok=True)
    shutil.copy2(ROOT / "LICENSE", lic / "Lovelock-LICENSE.txt")
    shutil.copy2(ROOT / "NOTICE", lic / "Lovelock-NOTICE.txt")
    pc = pcrecomp_dir()
    if (pc / "LICENSE").is_file():
        shutil.copy2(pc / "LICENSE", lic / "pcrecomp-LICENSE.txt")
    for label, key in (("zig", "zig_win"), ("zig-linux", "zig_linux")):
        if key not in tools:
            continue
        zdir = tools[key].parent
        for f in sorted(zdir.glob("LICENSE*")):
            if f.is_file():
                shutil.copy2(f, lic / f"{label}-{f.name}")
    for label, key in (("python", "py_win"), ("python-linux", "py_linux")):
        if key not in tools:
            continue
        p = tools[key]
        lic_files = sorted(p.glob("LICENSE*"))
        if not lic_files:
            lic_files = sorted(p.glob("lib/python*/LICENSE*"))
        for f in lic_files:
            if f.is_file():
                shutil.copy2(f, lic / f"{label}-{f.name}")
    with tarfile.open(tools["sdl2_src"], "r:gz") as tf:
        for m in tf.getmembers():
            if m.isfile() and Path(m.name).name == "LICENSE.txt":
                with tf.extractfile(m) as rf:
                    (lic / "SDL2-LICENSE.txt").write_bytes(rf.read())
                break


def payload_build_id(version: str, platform: str) -> str:
    h = hashlib.sha256()
    h.update(f"lovelock={version};platform={platform};".encode())
    for name in ("tools/lift_simearth.py", "tools/symbol_metadata.py",
                 "analysis/semantic_symbols.toml", "analysis/lift_misses.txt",
                 "src/main.c"):
        h.update((ROOT / name).read_bytes())
    for p in sorted((ROOT / "src" / "recomp").rglob("*")):
        if not p.is_file():
            continue
        rel = p.relative_to(ROOT / "src" / "recomp")
        if rel.parts and rel.parts[0] == "gen":
            continue
        h.update(rel.as_posix().encode())
        h.update(p.read_bytes())
    h.update(b"zig=0.15.1;python=3.12.16;SDL2=2.32.10;pcrecomp")
    h.update((sdl_bundle(platform) / SDL_MARKER).read_bytes())
    return h.hexdigest()[:24]


def run(cmd: list[str], cwd: Path | None = None) -> None:
    print("+", " ".join(str(c) for c in cmd), flush=True)
    subprocess.run([str(c) for c in cmd], cwd=cwd, check=True)


def make_icon(path: Path) -> None:
    """Write the 256x256 application icon as PNG (tools/make_app_icon.py)."""
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(make_app_icon.png(256, make_app_icon.render(256)))


def build_icon_object(tools: dict[str, Path], output: Path) -> None:
    """Compile the Win32 icon resource to a COFF object.

    The Zig bundled for players is pruned and cannot compile resources, so the
    release carries the object and lovelock_setup.c only links it."""
    output.parent.mkdir(parents=True, exist_ok=True)
    recomp = ROOT / "src" / "recomp"
    run([host_zig(tools), "rc", "/:auto-includes", "none", "/:output-format", "coff",
         "/:target", "x86_64", "/i", recomp, "/fo", output, "--",
         recomp / "host" / "lovelock.rc"])


def stage_common(stage: Path, version: str, platform: str, tools: dict[str, Path]) -> None:
    payload = stage / "payload"
    payload.mkdir(parents=True, exist_ok=True)
    copy_app_payload(payload / "app")
    if platform == "windows":
        build_icon_object(tools, payload / ICON_OBJECT)
    copy_pruned_python(tools, platform, payload / "python")
    shutil.copytree(sdl_bundle(platform), payload / "sdl", dirs_exist_ok=True)
    copy_pruned_zig(tools, platform, payload / "zig")
    write_licenses(payload, tools)
    if platform == "linux":
        for f in (payload / "sdl").glob("*-LICENSES.txt"):
            f.replace(payload / "licenses" / f.name)
    (payload / "BUILD_ID").write_text(payload_build_id(version, platform) + "\n", encoding="utf-8")


# Linked by lovelock_setup.c into the game built on the player's PC.
ICON_OBJECT = "app/res/lovelock_icon.o"

SHARED_SETUP_SOURCES = (
    "src/setup/lovelock_setup.c",
    "src/setup/builder_gui.c",
)


def build_bootstrap(version: str, platform: str, output: Path, tools: dict[str, Path]) -> None:
    if platform == "windows":
        platform_source = "src/setup/builder_gui_win32.c"
        cmd = [host_zig(tools), "cc", "-target", WINDOWS_TARGET, "-O2", "-s", "-std=c11",
               "-Wl,--subsystem,windows",
               f'-DLOVELOCK_VERSION="{version}"',
               *[ROOT / name for name in SHARED_SETUP_SOURCES],
               ROOT / platform_source,
               output.parent / "payload" / ICON_OBJECT,
               "-luser32", "-lgdi32", "-lshell32", "-lole32",
               "-o", output]
    else:
        sdl = sdl_bundle("linux")
        platform_source = "src/setup/builder_gui_sdl.c"
        cmd = [host_zig(tools), "cc", "-target", LINUX_TARGET, "-O2", "-s", "-std=c11",
               f'-DLOVELOCK_VERSION="{version}"', "-DLOVELOCK_GUI_SDL",
               "-I", sdl / "include",
               *[ROOT / name for name in SHARED_SETUP_SOURCES],
               ROOT / platform_source,
               sdl / "lib" / "libSDL2.a",
               "-ldl", "-lm", "-lpthread",
               "-o", output]
    output.parent.mkdir(parents=True, exist_ok=True)
    if output.exists():
        output.unlink()
    run(cmd)


def stage_windows(version: str, tools: dict[str, Path]) -> Path:
    stage = STAGE / f"Lovelock-v{version}-Windows-x64"
    if stage.exists():
        shutil.rmtree(stage)
    stage.mkdir(parents=True)
    stage_common(stage, version, "windows", tools)
    build_bootstrap(version, "windows", stage / "Lovelock.exe", tools)
    shutil.copy2(ROOT / "recomplauncher.json", stage / "recomplauncher.json")
    return stage


def stage_linux(version: str, tools: dict[str, Path]) -> Path:
    stage = STAGE / f"Lovelock-v{version}-Linux-x64"
    if stage.exists():
        shutil.rmtree(stage)
    stage.mkdir(parents=True)
    stage_common(stage, version, "linux", tools)
    build_bootstrap(version, "linux", stage / "Lovelock", tools)
    if os.name != "nt":
        for p, rel in iter_stage_files(stage):
            p.chmod(0o755 if linux_executable(rel) else 0o644)
    shutil.copy2(ROOT / "recomplauncher.json", stage / "recomplauncher.json")
    return stage


def iter_stage_files(stage: Path):
    for p in sorted(stage.rglob("*")):
        if p.is_file():
            yield p, p.relative_to(stage).as_posix()


def linux_executable(rel: str) -> bool:
    return rel == "Lovelock" or rel == "payload/zig/zig" or rel.startswith("payload/python/bin/")


def write_windows_zip(stage: Path, out: Path) -> None:
    if out.exists():
        out.unlink()
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        for p, rel in iter_stage_files(stage):
            zf.write(p, rel)


def write_linux_targz(stage: Path, out: Path, top: str) -> None:
    if out.exists():
        out.unlink()
    with tarfile.open(out, "w:gz", compresslevel=9) as tf:
        for p, rel in iter_stage_files(stage):
            ti = tf.gettarinfo(str(p), arcname=f"{top}/{rel}")
            ti.uid = ti.gid = 0
            ti.uname = ti.gname = "root"
            ti.mode = 0o755 if linux_executable(rel) else 0o644
            with p.open("rb") as f:
                tf.addfile(ti, f)


# A system without glibc only says "Lovelock: not found", so explain it.
APPRUN = """#!/bin/sh
HERE=$(dirname "$(readlink -f "$0")")
if [ ! -e /lib64/ld-linux-x86-64.so.2 ]; then
    msg="Lovelock needs a Linux system with glibc 2.17 or newer. This system has no glibc in the usual place, for example because it is Alpine or NixOS."
    echo "error: $msg" >&2
    [ -t 2 ] || zenity --error --text="$msg" 2>/dev/null || kdialog --error "$msg" 2>/dev/null
    exit 1
fi
exec "$HERE/usr/bin/Lovelock" "$@"
"""


def make_appimage(stage: Path, version: str, out: Path, tools: dict[str, Path]) -> None:
    appdir = STAGE / "AppDir"
    if appdir.exists():
        shutil.rmtree(appdir)
    (appdir / "usr" / "bin").mkdir(parents=True)
    (appdir / "usr" / "share" / "icons" / "hicolor" / "256x256" / "apps").mkdir(parents=True)
    # Stage files under usr/bin (Lovelock finds payload next to itself).
    shutil.copy2(stage / "Lovelock", appdir / "usr" / "bin" / "Lovelock")
    shutil.copytree(stage / "payload", appdir / "usr" / "bin" / "payload")
    shutil.copy2(ROOT / "scripts" / "appimage-runtime-licenses.txt",
                 appdir / "usr" / "bin" / "payload" / "licenses" / "AppImage-runtime-LICENSES.txt")
    shutil.copy2(ROOT / "recomplauncher.json", appdir / "recomplauncher.json")
    apprun = appdir / "AppRun"
    apprun.write_text(APPRUN, encoding="utf-8", newline="\n")
    apprun.chmod(0o755)
    desktop = appdir / "lovelock.desktop"
    desktop.write_text("[Desktop Entry]\nType=Application\nName=Lovelock\nExec=Lovelock\n"
                       "Icon=lovelock\nCategories=Game;\nTerminal=false\n", encoding="utf-8", newline="\n")
    icon = appdir / "lovelock.png"
    make_icon(icon)
    shutil.copy2(icon, appdir / "usr" / "share" / "icons" / "hicolor" / "256x256" / "apps" / "lovelock.png")
    shutil.copy2(icon, appdir / ".DirIcon")

    if os.name == "nt":
        # Create the AppImage with the pinned tool inside the working WSL distro.
        wsl_root = "/mnt/" + ROOT.drive.rstrip(":").lower() + "/" + "/".join(ROOT.parts[1:])
        script = STAGE / "make_appimage.sh"
        tool_win = DOWNLOADS / "appimagetool-1.9.1-x86_64.AppImage"
        script.write_text(
            "#!/bin/bash\nset -e\n"
            f"APPDIR='{wsl_root}/work/release_builder/AppDir'\n"
            f"OUT='{wsl_root}/{out.relative_to(ROOT).as_posix()}'\n"
            f"TOOL_WIN='{wsl_root}/work/release_tools/downloads/appimagetool-1.9.1-x86_64.AppImage'\n"
            "chmod -R u+rwX,go+rX \"$APPDIR\"\n"
            "chmod +x \"$APPDIR/AppRun\" \"$APPDIR/usr/bin/Lovelock\" \"$APPDIR/usr/bin/payload/zig/zig\"\n"
            "chmod +x \"$APPDIR\"/usr/bin/payload/python/bin/*\n"
            "cp \"$TOOL_WIN\" /tmp/appimagetool-lovelock.AppImage\n"
            "chmod +x /tmp/appimagetool-lovelock.AppImage\n"
            "rm -f \"$OUT\"\n"
            "ARCH=x86_64 /tmp/appimagetool-lovelock.AppImage --appimage-extract-and-run "
            f"--runtime-file '{wsl_root}/work/release_tools/downloads/{APPIMAGE_RUNTIME}' "
            "\"$APPDIR\" \"$OUT\"\n",
            encoding="utf-8", newline="\n")
        # Re-write with LF only (Windows text mode can introduce CRLF if edited).
        script.write_bytes(script.read_text(encoding="utf-8").replace("\r\n", "\n").encode("utf-8"))
        subprocess.run(["wsl.exe", "-d", os.environ.get("LOVELOCK_WSL_DISTRO", "Ubuntu"),
                        "--", "bash", "/mnt/" + ROOT.drive.rstrip(":").lower() + "/" +
                        "/".join(ROOT.parts[1:]) + "/work/release_builder/make_appimage.sh"], check=True)
    else:
        tool = DOWNLOADS / "appimagetool-1.9.1-x86_64.AppImage"
        if not os.access(tool, os.X_OK):
            tool.chmod(0o755)
        env = dict(os.environ, ARCH="x86_64")
        if out.exists():
            out.unlink()
        subprocess.run([str(tool), "--appimage-extract-and-run", "--runtime-file",
                        str(DOWNLOADS / APPIMAGE_RUNTIME), str(appdir), str(out)], check=True, env=env)


def verify_stage(stage: Path, platform: str) -> None:
    entries = [rel for _, rel in iter_stage_files(stage)]
    for rel in entries:
        low = rel.lower()
        if "src/recomp/gen" in low or re.search(r"recomp_\d+\.c$", low):
            raise SystemExit(f"refusing generated lifted code in {stage}: {rel}")
        if re.search(r"\.(ovl|dat|ndx|pla|pcx)$", low):
            raise SystemExit(f"refusing game file in {stage}: {rel}")
        if rel.startswith("payload/app/") and re.search(r"\.(exe|dll)$", low):
            raise SystemExit(f"refusing binary in app payload: {rel}")
        if low.endswith(".pdb"):
            raise SystemExit(f"refusing debug symbols in release stage: {rel}")
        if rel.startswith("payload/python/") and (
                "/__pycache__/" in low or "/site-packages/" in low or
                low.endswith((".pyc", ".pyo"))):
            raise SystemExit(f"refusing unpruned Python cache/package in stage: {rel}")
        if rel.startswith("payload/zig/lib/") and any(
                low.startswith(prefix) for prefix in (
                    "payload/zig/lib/compiler/", "payload/zig/lib/build-web/",
                    "payload/zig/lib/libcxx/", "payload/zig/lib/libcxxabi/",
                    "payload/zig/lib/libtsan/", "payload/zig/lib/libunwind/",
                    "payload/zig/lib/docs/")):
            raise SystemExit(f"refusing unpruned Zig toolchain directory in stage: {rel}")
    for rel in ("payload/sdl/lib/libSDL2.a", "payload/licenses/SDL2-LICENSE.txt"):
        if rel not in entries:
            raise SystemExit(f"{rel} missing from {stage}")
    if "recomplauncher.json" not in entries:
        raise SystemExit("recomplauncher.json missing from stage root")
    print(f"verified {platform} stage: {len(entries)} files")


def write_checksum(path: Path) -> None:
    digest = sha256_file(path)
    (path.parent / (path.name + ".sha256")).write_text(f"{digest}  {path.name}\n", encoding="utf-8")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--platform", choices=["windows", "linux", "all"], default="all")
    ap.add_argument("--version", default=None)
    ap.add_argument("--out", default="out/release")
    ap.add_argument("--force", action="store_true")
    ap.add_argument("--prepare-tools-only", action="store_true")
    args = ap.parse_args()

    tools = ensure_tools(platform=args.platform)
    if args.prepare_tools_only:
        print("release tools ready")
        for k, v in tools.items():
            print(f"  {k}: {v}")
        return 0

    version = args.version or read_version()
    outdir = Path(args.out)
    if not outdir.is_absolute():
        outdir = ROOT / outdir
    outdir.mkdir(parents=True, exist_ok=True)

    products: list[Path] = []
    if args.platform in ("windows", "all"):
        stage = stage_windows(version, tools)
        verify_stage(stage, "windows")
        zpath = outdir / f"Lovelock-v{version}-Windows-x64.zip"
        if zpath.exists() and not args.force:
            raise SystemExit(f"refusing to overwrite {zpath} without --force")
        write_windows_zip(stage, zpath)
        write_checksum(zpath)
        products.append(zpath)
    if args.platform in ("linux", "all"):
        stage = stage_linux(version, tools)
        verify_stage(stage, "linux")
        tpath = outdir / f"Lovelock-v{version}-Linux-x64.tar.gz"
        if tpath.exists() and not args.force:
            raise SystemExit(f"refusing to overwrite {tpath} without --force")
        write_linux_targz(stage, tpath, stage.name)
        write_checksum(tpath)
        products.append(tpath)
        apath = outdir / f"Lovelock-v{version}-Linux-x64.AppImage"
        if apath.exists() and not args.force:
            raise SystemExit(f"refusing to overwrite {apath} without --force")
        make_appimage(stage, version, apath, tools)
        write_checksum(apath)
        products.append(apath)

    manifest_lines = [f"Lovelock v{version} builder release artifacts"]
    for p in products:
        manifest_lines.append(f"{sha256_file(p)}  {p.name}  {p.stat().st_size} bytes")
    (outdir / f"Lovelock-v{version}-release-checksums.txt").write_text(
        "\n".join(manifest_lines) + "\n", encoding="utf-8")
    print("packaged:")
    for p in products:
        print(f"  {p} ({p.stat().st_size} bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
