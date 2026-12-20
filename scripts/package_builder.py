#!/usr/bin/env python3
"""Build the Lovelock RecompLauncher-oriented portable release archives.

The shipped programs are setup/play bootstraps; they contain no lifted game
code.  Each archive carries pinned build tools (Python, Zig, Linux SDL2) and
the project's MIT-licensed runtime/lift sources.  --prepare on the player's PC
lifts and compiles their own SimEarth copy under {data}.

Usage:
  py -3.14 scripts/package_builder.py [--platform windows|linux|all]
  py -3.14 scripts/package_builder.py --prepare-tools-only
  py -3.14 scripts/package_builder.py --version 0.4.0 --out out/release --force

The Linux SDL2 static bundle is expected at
  work/release_tools/extract/sdl-linux/{include,lib/libSDL2.a}
built from the pinned SDL2 source; see docs/RELEASE.md.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import urllib.request
import zipfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
WORK = ROOT / "work"
TOOLS = WORK / "release_tools"
DOWNLOADS = TOOLS / "downloads"
EXTRACT = TOOLS / "extract"
STAGE = WORK / "release_builder"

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
    "appimagetool-1.9.1-x86_64.AppImage": {
        "url": "https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage",
        "sha256": "ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0",
    },
}


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def fetch(name: str) -> Path:
    info = PINNED[name]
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


def ensure_tools() -> dict[str, Path]:
    paths = {name: fetch(name) for name in PINNED}
    EXTRACT.mkdir(parents=True, exist_ok=True)
    zwin = EXTRACT / "zig-windows"
    zlinux = EXTRACT / "zig-linux"
    pywin = EXTRACT / "python-windows"
    pylinux = EXTRACT / "python-linux"
    if not zwin.is_dir():
        extract_zip(paths["zig-windows.zip"], zwin)
    if not pywin.is_dir():
        extract_linux_tar(paths["python-windows.tar.gz"], pywin)
    if not zlinux.is_dir():
        extract_linux_tar(paths["zig-linux.tar.xz"], zlinux)
    if not pylinux.is_dir():
        extract_linux_tar(paths["python-linux.tar.gz"], pylinux)
    return {
        "zig_win": next(zwin.glob("zig-*/zig.exe")),
        "zig_linux": next(zlinux.glob("zig-*/zig")),
        "py_win": pywin / "python",
        "py_linux": pylinux / "python",
        "sdl2_src": paths["SDL2-2.32.10.tar.gz"],
    }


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
    for p in sorted((ROOT / "src" / "recomp").iterdir()):
        if p.is_file():
            cp(f"src/recomp/{p.name}", f"src/recomp/{p.name}")
    pc = pcrecomp_dir()
    for name in ("analyze.py", "decode16.py"):
        dst = app / "vendor/pcrecomp/tools/disasm" / name
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(pc / "tools/disasm" / name, dst)
    for name in ("lift16.py", "__init__.py"):
        dst = app / "vendor/pcrecomp/tools/lift" / name
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(pc / "tools/lift" / name, dst)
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
    for label, p in (("zig", tools["zig_win"]), ("zig-linux", tools["zig_linux"])):
        zdir = p.parent
        for f in sorted(zdir.glob("LICENSE*")):
            if f.is_file():
                shutil.copy2(f, lic / f"{label}-{f.name}")
    for label, p in (("python", tools["py_win"]), ("python-linux", tools["py_linux"])):
        for f in sorted(p.glob("LICENSE*")):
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
    for p in sorted((ROOT / "src" / "recomp").iterdir()):
        if p.is_file():
            h.update(p.name.encode())
            h.update(p.read_bytes())
    h.update(b"zig=0.15.1;python=3.12.16;SDL2=2.32.10;pcrecomp")
    return h.hexdigest()[:24]


def run(cmd: list[str], cwd: Path | None = None) -> None:
    print("+", " ".join(str(c) for c in cmd), flush=True)
    subprocess.run([str(c) for c in cmd], cwd=cwd, check=True)


def make_icon(path: Path) -> None:
    """Create a simple 256x256 planet icon PNG using only stdlib."""
    w = h = 256
    rows = []
    for y in range(h):
        row = bytearray([0])
        for x in range(w):
            dx, dy = x - 127.5, y - 127.5
            r = (dx * dx + dy * dy) ** 0.5
            if r < 110:
                # blue/green globe with a pale border
                t = (x * 3 + y * 5) % 97
                if r > 101:
                    px = (120, 220, 255, 255)
                elif t < 12:
                    px = (80, 195, 120, 255)
                else:
                    px = (28, 95, 190, 255)
            else:
                px = (0, 0, 0, 0)
            row.extend(px)
        rows.append(bytes(row))
    raw = b"".join(rows)

    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff)

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 9))
    png += chunk(b"IEND", b"")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(png)


def stage_common(stage: Path, version: str, platform: str, tools: dict[str, Path]) -> None:
    payload = stage / "payload"
    payload.mkdir(parents=True, exist_ok=True)
    copy_app_payload(payload / "app")
    if platform == "windows":
        shutil.copytree(tools["py_win"], payload / "python", dirs_exist_ok=True)
        shutil.copytree(tools["zig_win"].parent, payload / "zig", dirs_exist_ok=True)
    else:
        shutil.copytree(tools["py_linux"], payload / "python", dirs_exist_ok=True)
        shutil.copytree(tools["zig_linux"].parent, payload / "zig", dirs_exist_ok=True)
        sdl = TOOLS / "sdl-linux"
        if not (sdl / "lib" / "libSDL2.a").is_file() or not (sdl / "include" / "SDL.h").is_file():
            raise SystemExit(
                "missing Linux SDL2 static bundle at work/release_tools/sdl-linux; "
                "see docs/RELEASE.md for how to build it from pinned SDL2 2.32.10 sources")
        shutil.copytree(sdl, payload / "sdl", dirs_exist_ok=True)
    write_licenses(payload, tools)
    (payload / "BUILD_ID").write_text(payload_build_id(version, platform) + "\n", encoding="utf-8")


def build_bootstrap(version: str, platform: str, output: Path, tools: dict[str, Path]) -> None:
    zig = tools["zig_win"] if platform == "windows" else None
    if platform == "windows":
        cmd = [zig, "cc", "-target", "x86_64-windows-gnu", "-O2", "-std=c11",
               f'-DLOVELOCK_VERSION="{version}"', "-o", output, ROOT / "src/setup/lovelock_setup.c"]
    else:
        cmd = [tools["zig_win"], "cc", "-target", "x86_64-linux-musl", "-O2", "-std=c11",
               f'-DLOVELOCK_VERSION="{version}"', "-o", output, ROOT / "src/setup/lovelock_setup.c"]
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


def make_appimage(stage: Path, version: str, out: Path, tools: dict[str, Path]) -> None:
    appdir = STAGE / "AppDir"
    if appdir.exists():
        shutil.rmtree(appdir)
    (appdir / "usr" / "bin").mkdir(parents=True)
    (appdir / "usr" / "share" / "icons" / "hicolor" / "256x256" / "apps").mkdir(parents=True)
    # Stage files under usr/bin (Lovelock finds payload next to itself).
    shutil.copy2(stage / "Lovelock", appdir / "usr" / "bin" / "Lovelock")
    shutil.copytree(stage / "payload", appdir / "usr" / "bin" / "payload")
    shutil.copy2(ROOT / "recomplauncher.json", appdir / "recomplauncher.json")
    apprun = appdir / "AppRun"
    apprun.write_text('#!/bin/sh\nHERE=$(dirname "$(readlink -f "$0")")\nexec "$HERE/usr/bin/Lovelock" "$@"\n',
                      encoding="utf-8", newline="\n")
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
            "ARCH=x86_64 /tmp/appimagetool-lovelock.AppImage --appimage-extract-and-run \"$APPDIR\" \"$OUT\"\n",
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
        subprocess.run([str(tool), "--appimage-extract-and-run", str(appdir), str(out)], check=True, env=env)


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

    tools = ensure_tools()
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
