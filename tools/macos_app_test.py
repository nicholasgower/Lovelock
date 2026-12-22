#!/usr/bin/env python3
"""Check Lovelock.app and its file panels on a Mac (docs/MACOS.md).

    python3 tools/macos_app_test.py              # check build/macos/Lovelock.app
    python3 tools/macos_app_test.py --stub       # first build it without game code

Checks the bundle contents, --version/--help, a start without game files from a
folder and from "/" as Finder does, and the settings of the save and open
panels.  No window appears unless you pass --modal, which opens the panels for
a second each and answers them.

--stub is for machines without game files, such as CI: it writes a stand-in for
the lifted code to src/recomp/gen, builds, and removes it again.  The result
links every host source but cannot run the game.
"""
from __future__ import annotations

import argparse
import os
import plistlib
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
GEN = ROOT / "src" / "recomp" / "gen"
WORK = ROOT / "work" / "macos_app_test"
sys.path.insert(0, str(ROOT / "tools"))
import symbol_metadata  # noqa: E402

STUB_HEADER = """#include "../cpu.h"
#include "../runtime16.h"
#include "recomp_symbols.h"
"""
STUB_SOURCE = """#include "recomp_all.h"
void fn_2A0EF(CPU *cpu) { (void)cpu; }
int recomp_dispatch(CPU *cpu, unsigned seg, unsigned off)
{ (void)cpu; (void)seg; (void)off; return 0; }
void recomp_dump_misses(const char *path) { (void)path; }
"""


def build_stub() -> None:
    if any(GEN.glob("recomp_*")):
        raise SystemExit(f"{GEN} already has lifted code; build it normally "
                         "and run this without --stub")
    GEN.mkdir(parents=True, exist_ok=True)
    try:
        symbol_metadata.write_catalog_metadata(
            ROOT / "analysis" / "semantic_symbols.toml", GEN, root=ROOT)
        (GEN / "recomp_all.h").write_text(STUB_HEADER, encoding="utf-8")
        (GEN / "recomp_stub.c").write_text(STUB_SOURCE, encoding="utf-8")
        for cmd in (["cmake", "--preset", "macos", "--fresh"],
                    ["cmake", "--build", "--preset", "macos"]):
            subprocess.run(cmd, cwd=ROOT, check=True)
    finally:
        for f in GEN.glob("recomp_*"):
            f.unlink()


class Checks:
    def __init__(self) -> None:
        self.failures = 0

    def check(self, name: str, ok: bool, detail: str = "") -> None:
        self.failures += not ok
        print(f"{'PASS' if ok else 'FAIL'} {name}"
              + (f": {detail}" if detail and not ok else ""))


def run(exe: Path, *args: str, cwd: Path, home: Path) -> tuple[int, str]:
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("SIMEARTH_", "LOVELOCK_", "RECOMPLAUNCHER_", "XDG_"))}
    # CFFIXED_USER_HOME moves the folders Foundation reports, HOME the prefs.
    env.update(SIMEARTH_HEADLESS="1", HOME=str(home), CFFIXED_USER_HOME=str(home))
    p = subprocess.run([str(exe), *args], cwd=cwd, env=env, timeout=60,
                       stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT)
    return p.returncode, p.stdout.decode("utf-8", "replace")


def check_app(c: Checks, app: Path) -> None:
    version = re.search(r"project\(Lovelock VERSION ([\d.]+)",
                        (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")).group(1)
    exe = app / "Contents" / "MacOS" / "Lovelock"
    plist = app / "Contents" / "Info.plist"
    lint = subprocess.run(["plutil", "-lint", str(plist)], capture_output=True, text=True)
    c.check("Info.plist is valid", lint.returncode == 0, lint.stdout)
    info = plistlib.loads(plist.read_bytes())
    want = {"CFBundleExecutable": "Lovelock", "CFBundleName": "Lovelock",
            "CFBundleShortVersionString": version, "CFBundlePackageType": "APPL",
            "CFBundleIdentifier": "io.github.nicholasgower.lovelock"}
    got = {k: info.get(k) for k in want}
    c.check("Info.plist values", got == want, str(got))
    c.check("minimum macOS version",
            re.fullmatch(r"\d+(\.\d+)*", info.get("LSMinimumSystemVersion", "")) is not None)

    icon = app / "Contents" / "Resources" / info.get("CFBundleIconFile", "missing")
    iconset = WORK / "icon.iconset"
    p = subprocess.run(["iconutil", "-c", "iconset", str(icon), "-o", str(iconset)],
                       capture_output=True, text=True)
    c.check("icon is readable", p.returncode == 0 and len(list(iconset.glob("*.png"))) == 4,
            p.stderr)
    libs = subprocess.run(["otool", "-L", str(exe)], capture_output=True, text=True).stdout
    c.check("links SDL2 and AppKit", "SDL2" in libs and "AppKit.framework" in libs, libs)

    home, cwd = WORK / "home", WORK / "cwd"
    home.mkdir()
    cwd.mkdir()
    rc, text = run(exe, "--version", cwd=cwd, home=home)
    c.check("--version", rc == 0 and text.strip() == f"Lovelock {version}", text)
    rc, text = run(exe, "--help", cwd=cwd, home=home)
    c.check("--help", rc == 0 and "--game-dir" in text, text)
    support = home / "Library" / "Application Support" / "Lovelock"
    rc, text = run(exe, cwd=cwd, home=home)
    c.check("no game files: clear error in the current folder",
            rc == 1 and "cannot open" in text and (cwd / "work").is_dir()
            and not support.exists(), f"exit {rc}\n{text}")
    rc, text = run(exe, cwd=Path("/"), home=home)
    c.check('started in "/": files go to Application Support',
            rc == 1 and "cannot open" in text and (support / "work").is_dir(),
            f"exit {rc}\n{text}")


def check_panels(c: Checks, modal: bool) -> None:
    exe, folder = WORK / "mac_dialog_test", WORK / "saves"
    folder.mkdir()
    p = subprocess.run(
        [os.environ.get("CC", "cc"), "-fobjc-arc", "-Wall", "-Wextra", "-Werror",
         "-Wno-unused-function", "-I", str(ROOT / "src" / "recomp"),
         str(ROOT / "tools" / "mac_dialog_test.m"), "-framework", "AppKit",
         "-framework", "UniformTypeIdentifiers", "-o", str(exe)])
    if p.returncode:
        c.check("panel test compiles", False)
        return
    p = subprocess.run([str(exe), str(folder), *(["--modal"] if modal else [])])
    c.check("save and open panels" + (" (shown)" if modal else ""),
            p.returncode == 0, f"exit {p.returncode}")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--app", type=Path, default=ROOT / "build" / "macos" / "Lovelock.app")
    ap.add_argument("--stub", action="store_true", help="build without game code first")
    ap.add_argument("--modal", action="store_true", help="also show and answer the panels")
    args = ap.parse_args()
    if sys.platform != "darwin":
        print("macos_app_test: macOS only", file=sys.stderr)
        return 2
    if args.stub:
        build_stub()
    if not args.app.is_dir():
        print(f"macos_app_test: {args.app} not found; build it first", file=sys.stderr)
        return 2
    shutil.rmtree(WORK, ignore_errors=True)
    WORK.mkdir(parents=True)
    c = Checks()
    check_app(c, args.app.resolve())
    check_panels(c, args.modal)
    print(f"macos_app_test: {c.failures} failures")
    return 1 if c.failures else 0


if __name__ == "__main__":
    sys.exit(main())
