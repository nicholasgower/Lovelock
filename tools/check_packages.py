#!/usr/bin/env python3
"""Check that finished release packages hold no game files or lifted code.

    py -3.14 tools/check_packages.py <zip, tar.gz or unpacked AppImage> ... [--game-dir DIR]

Every file must be explained: Lovelock's own files must equal the ones in this
checkout (and in pcrecomp), and the Python and Zig files must equal the ones in
the pinned downloads in work/release_tools.  With --game-dir, the packages are
also searched for pieces of the real game files.
"""
import argparse
import hashlib
import re
import sys
import tarfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))
import package_builder as pb  # noqa: E402

BAD_NAME = re.compile(r"simearth\.(exe|win|cfg)$|\.(ovl|dat|ndx|pla|pcx|pdb)$|"
                      r"(^|/)gen/|(^|/)recomp_(\d+|all|dispatch|symbols)\.[ch]$", re.I)
OURS = re.compile(r"(payload/app/res/lovelock_icon\.o|Lovelock(\.exe)?|recomplauncher\.json|payload/BUILD_ID|payload/licenses/.+|"
                  r"payload/sdl/(BUNDLE_ID|lib/libSDL2\.a|include/.+\.h))$")
APPDIR = re.compile(r"(AppRun|\.DirIcon|lovelock\.(desktop|png)|recomplauncher\.json|"
                    r"usr/share/icons/.+\.png)$")


def files(package):
    """(name, bytes) of every file, named as in the Windows zip."""
    if package.is_dir():
        for p in sorted(package.rglob("*")):
            if p.is_file() and not p.is_symlink():
                yield p.relative_to(package).as_posix(), p.read_bytes()
    elif package.name.endswith(".zip"):
        with zipfile.ZipFile(package) as z:
            for i in z.infolist():
                if not i.is_dir():
                    yield i.filename, z.read(i)
    else:
        with tarfile.open(package) as t:
            for m in t:
                if m.isfile():
                    yield m.name.split("/", 1)[1], t.extractfile(m).read()


def text(data):
    return data.replace(b"\r\n", b"\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("packages", nargs="+", type=Path)
    ap.add_argument("--game-dir", type=Path)
    args = ap.parse_args()
    known = {hashlib.sha256(p.read_bytes()).digest() for d in pb.EXTRACT.iterdir()
             if d.name.startswith(("python-", "zig-")) for p in d.rglob("*") if p.is_file()}
    pieces = []
    for p in sorted(args.game_dir.iterdir()) if args.game_dir else []:
        data = p.read_bytes() if p.is_file() else b""
        found = [data[i:i + 48] for i in range(0, len(data) - 48, max(48, len(data) // 40))]
        pieces += [(p.name, c) for c in found if len(set(c)) > 20]
    failed = False
    for package in args.packages:
        count, bad = 0, []
        for name, data in files(package):
            count += 1
            short = name[len("usr/bin/"):] if name.startswith("usr/bin/") else name
            if BAD_NAME.search(name):
                bad.append(f"{name}: name of a game or generated file")
            elif short.startswith("payload/app/") and not OURS.match(short):
                rel = short[len("payload/app/"):]
                vendor = rel.startswith("vendor/pcrecomp/")
                src = pb.pcrecomp_dir() / rel[len("vendor/pcrecomp/"):] if vendor else ROOT / rel
                if not src.is_file() or text(src.read_bytes()) != text(data):
                    bad.append(f"{name}: differs from the source")
            elif short.startswith(("payload/python/", "payload/zig/")):
                if hashlib.sha256(data).digest() not in known:
                    bad.append(f"{name}: not in the pinned downloads")
            elif not OURS.match(short) and not (package.is_dir() and APPDIR.match(name)):
                bad.append(f"{name}: unexpected file")
            bad += [f"{name}: contains a piece of {game}" for game, c in pieces if c in data]
        failed |= bool(bad) or count < 100
        print(f"{'FAIL' if bad or count < 100 else 'PASS'} {package.name}: {count} files"
              + (f", {len(pieces)} game pieces searched" if pieces else ""))
        for b in bad[:20]:
            print("  " + b)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
