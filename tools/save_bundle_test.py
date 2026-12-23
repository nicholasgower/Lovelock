#!/usr/bin/env python3
"""--export-saves and --import-saves (issue #39, docs/SAVE_BUNDLES.md), headless.

Python's own zipfile checks what Lovelock writes and makes the hostile bundles that
Lovelock must refuse.  Needs a built Lovelock but no game files: the commands end
before the game starts.  tools/host_tests/save_bundle_test.c has the cases without a
built Lovelock, and the save_bundle playtest loads an imported planet in the game.
"""
from __future__ import annotations

import argparse
import io
import os
import shutil
import stat
import subprocess
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
WORK = ROOT / "work" / "save_bundle_test"
SIZE = 40987
LIST = "lovelock-bundle.txt"


def planet(name: bytes, fill: int = 0) -> bytes:
    """The smallest thing the game loads, as in error_page_test.py."""
    data = bytearray(SIZE)
    data[2:2 + len(name)] = name
    data[0x1000:0x1040] = bytes([fill]) * 64
    data[0x41:0x49] = b"CITYMCRP"
    data[39156:39158] = (1).to_bytes(2, "little")
    data[39810:39812] = (4).to_bytes(2, "little")
    return bytes(data)


class Info(zipfile.ZipInfo):
    """Marks every name as UTF-8, as Lovelock does."""

    def _encodeFilenameFlags(self):
        return self.filename.encode(), self.flag_bits | 0x800


def bundle(files, listed=None, pack=zipfile.ZIP_STORED, first=True, version=1) -> bytes:
    """A ZIP as another program would make it.  files: (name, data[, mode])."""
    listed = [f[0] for f in files] if listed is None else listed
    text = "".join([f"Lovelock planet bundle\nversion {version}\nfiles {len(listed)}\n",
                    *(f"1700000000 {n}\n" for n in listed)])
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w", pack) as z:
        entries = [(LIST, text.encode()), *files] if first else [*files, (LIST, text.encode())]
        for name, data, *mode in entries:
            info = Info(name, (1980, 1, 1, 0, 0, 0) if name == LIST else
                        (2023, 11, 14, 22, 13, 20))
            info.compress_type = pack
            info.create_system = 3 if mode else 0
            z.writestr(info, data)
            info.external_attr = mode[0] << 16 if mode else 0   # written at the end
    return out.getvalue()


class Case:
    def __init__(self, exe: Path, name: str):
        self.dir = WORK / name
        shutil.rmtree(self.dir, ignore_errors=True)
        self.exe = exe
        self.game = self.dir / "game"
        self.game.mkdir(parents=True)
        self.errors: list[str] = []

    def expect(self, ok, text: str) -> None:
        if not ok:
            self.errors.append(text)

    def run(self, place: str, *args, rc: int = 0, **extra) -> str:
        """Run in a folder of its own, which is also the save folder."""
        cwd = self.dir / place
        cwd.mkdir(exist_ok=True)
        env = {k: v for k, v in os.environ.items()
               if not k.startswith(("SIMEARTH_", "LOVELOCK_", "RECOMPLAUNCHER_"))}
        env.update(SIMEARTH_HEADLESS="1", SIMEARTH_PREFS=str(self.dir / "host.ini"), **extra)
        p = subprocess.run([str(self.exe), "--game-dir", str(self.game), *map(str, args)],
                           cwd=cwd, env=env, capture_output=True, timeout=60)
        text = (p.stdout + p.stderr).decode("utf-8", "replace")
        self.expect(p.returncode == rc, f"{args}: exit {p.returncode}, expected {rc}\n{text}")
        self.expect("INT 21h" not in text and "[VIDEO]" not in text, "the game was started")
        self.expect(not list(self.game.iterdir()), "written to the game folder")
        return text

    def files(self, place: str) -> dict[str, bytes]:
        base = self.dir / place
        return {p.relative_to(base).as_posix(): p.read_bytes()
                for p in base.rglob("*") if p.is_file()}


def round_trip(c: Case) -> None:
    a = c.dir / "a"
    (a / "work" / "backups").mkdir(parents=True)
    mine = {"Earth.pla": planet(b"Earth", 1), "MARS.PLA": planet(b"Mars", 2),
            "Z\u00fcrich \u5730\u7403.pla": planet(b"Zurich", 3),
            "work/backups/Earth_20260101-101010-001-001.pla": planet(b"Earth", 4)}
    for name, data in mine.items():
        (a / name).write_bytes(data)
        os.utime(a / name, (1_700_000_000, 1_700_000_000))
    (a / "cut.pla").write_bytes(b"x" * 100)
    text = c.run("a", "--export-saves", "../all.zip", "--with-backups")
    c.expect("exported 4 files" in text and "cut.pla" in text, text)
    with zipfile.ZipFile(c.dir / "all.zip") as z:
        c.expect(z.testzip() is None, "zipfile finds damage")
        names = z.namelist()
        c.expect(names[0] == LIST and len(names) == 5, f"names {names}")
        c.expect(z.read("planets/MARS.PLA") == mine["MARS.PLA"], "other bytes in the bundle")
        c.expect("version 1\nfiles 4\n" in z.read(LIST).decode(), "wrong list")
    c.run("a", "--export-saves", "../all.zip", rc=1)            # not over a file

    c.expect("new" in c.run("b", "--import-saves", "../all.zip", "--dry-run"), "no list")
    c.expect(not c.files("b"), "a dry run copied something")
    c.run("b", "--import-saves", "../all.zip")
    c.expect(c.files("b") == mine, f"not the same files: {sorted(c.files('b'))}")
    c.expect((c.dir / "b" / "Earth.pla").stat().st_mtime == 1_700_000_000, "other date")

    text = c.run("a", "--export-saves", "../one.zip", "--planet", "earth.PLA",
                 "--planet=Mars")
    c.expect("exported 2 files" in text, text)
    c.run("a", "--export-saves", "../two.zip", "--planet", "../a/Earth.pla", rc=1)
    c.run("a", "--export-saves", "../two.zip", "--planet", "none", rc=1)
    c.expect(not (c.dir / "two.zip").exists(), "a bundle after an error")
    text = c.run("d", "--import-saves", "../all.zip", "--data-dir", str(c.dir / "own"))
    c.expect(c.files("own").items() >= mine.items() and not c.files("d"),
             f"--data-dir: {sorted(c.files('own'))} {sorted(c.files('d'))}\n{text}")


def taken(c: Case) -> None:
    theirs, mine = planet(b"Theirs", 1), planet(b"Mine", 2)
    (c.dir / "x").mkdir()
    (c.dir / "x" / "Earth.pla").write_bytes(theirs)
    (c.dir / "x" / "New.pla").write_bytes(theirs)
    c.run("x", "--export-saves", "../b.zip")
    for mode, rc in (("", 3), ("skip", 0), ("keep-both", 0), ("replace", 0)):
        place = mode or "stop"
        (c.dir / place).mkdir()
        (c.dir / place / "Earth.pla").write_bytes(mine)
        c.run(place, "--import-saves", "../b.zip", *(["--if-exists", mode] if mode else []),
              rc=rc)
        got = c.files(place)
        index = got.pop("work/backups/saves.index", b"")    # which files Lovelock made
        backups = [d for n, d in got.items() if n.startswith("work/backups/")]
        c.expect(("New.pla" in got) == (rc == 0), f"{place}: New.pla")
        c.expect(got["Earth.pla"] == (theirs if mode == "replace" else mine), f"{place}: Earth")
        c.expect(got.get("Earth (2).pla") == (theirs if mode == "keep-both" else None),
                 f"{place}: second file")
        c.expect(backups == ([mine] if mode == "replace" else []), f"{place}: backups")
        c.expect((b"Earth" in index) == (mode == "replace"), f"{place}: index of backups")


def hostile(c: Case) -> None:
    ok, other = planet(b"Ok"), planet(b"Other", 5)
    p = "planets/a.pla"
    good = ("planets/good.pla", ok)
    cases = {
        "up": (bundle([good, ("planets/../../up.pla", ok)]), "not allowed"),
        "up_hidden": (bundle([good, ("../up.pla", ok)], ["planets/good.pla", p]), "another file"),
        "backslash": (bundle([good, ("planets/..\\up.pla", ok)]), "not allowed"),
        "absolute": (bundle([good, ("/tmp/up.pla", ok)]), "not allowed"),
        "drive": (bundle([good, ("C:/up.pla", ok)]), "not allowed"),
        "stream": (bundle([good, ("planets/a.pla:b.pla", ok)]), "not allowed"),
        "device": (bundle([good, ("planets/NUL.pla", ok)]), "not allowed"),
        "exe": (bundle([good, ("planets/a.exe", ok)]), "not allowed"),
        "link": (bundle([good, (p, ok, stat.S_IFLNK | 0o777)]), "end of the bundle"),
        "link_text": (bundle([good, (p, b"../../up", stat.S_IFLNK | 0o777)]), "wrong size"),
        "twice": (bundle([good, ("planets/GOOD.pla", other)]), "twice"),
        "huge": (bundle([good, (p, b"\0" * 50_000_000)]), "wrong size"),
        "bomb": (bundle([good, (p, b"\0" * 50_000_000)], pack=zipfile.ZIP_DEFLATED), "not a bundle"),
        "extra_file": (bundle([good, (p, ok)], ["planets/good.pla"]), "end of the bundle"),
        "missing_file": (bundle([good], ["planets/good.pla", p]), "missing"),
        "not_a_planet": (bundle([good, (p, b"MZ" + b"\0" * (SIZE - 2))]), "damaged"),
        "short_planet": (bundle([good, (p, ok[:-1])]), "wrong size"),
        "no_list": (bundle([good], first=False), "not a bundle"),
        "newer": (bundle([good], version=2), "newer version"),
        "many": (bundle([], [f"planets/{i}.pla" for i in range(1001)]), "at most"),
        "empty": (b"", "not a bundle"),
        "text": (b"hello" * 100, "not a bundle"),
    }
    whole = bundle([good, (p, other)])
    cases["cut"] = (whole[:-30000], "incomplete")
    cases["added"] = (whole + b"x", "end of the bundle")
    bad = bytearray(whole)
    bad[60000] ^= 1
    cases["flipped"] = (bytes(bad), "damaged")
    (c.dir / "in").mkdir()
    # Unless something is wrong with it, a bundle made this way is accepted.
    (c.dir / "in" / "whole.zip").write_bytes(whole)
    c.run("fine", "--import-saves", "../in/whole.zip")
    c.expect(c.files("fine") == {"good.pla": ok, "a.pla": other}, "a good one is refused")
    for name, (data, why) in cases.items():
        (c.dir / "in" / f"{name}.zip").write_bytes(data)
        before = {q for q in c.dir.rglob("*")} | {c.dir / f"out_{name}"}
        text = c.run(f"out_{name}", "--import-saves", f"../in/{name}.zip",
                     "--if-exists", "replace", rc=1)
        c.expect("nothing was copied" in text and why in text, f"{name}: said {text!r}")
        c.expect(set(c.dir.rglob("*")) - {c.dir / "host.ini"} <= before,
                 f"{name}: files were made")


def places(c: Case) -> None:
    (c.dir / "x").mkdir()
    (c.dir / "x" / "Earth.pla").write_bytes(planet(b"Earth"))
    c.run("x", "--export-saves", "../b.zip")
    c.run("x", "--export-saves", "../game/b.zip", rc=1)
    c.run("game", "--import-saves", "../b.zip", rc=1)           # started in the game folder
    for args in (["--import-saves"], ["--export-saves", "x.zip", "--import-saves", "y.zip"],
                 ["--dry-run"], ["--import-saves", "../b.zip", "--if-exists", "ask"],
                 ["--import-saves", "../b.zip", "--planet", "a"],
                 ["--export-saves", "x.zip", "--if-exists", "skip"],
                 ["--import-saves", "../b.zip", "--bogus"]):
        c.run("y", *args, rc=2)
    c.expect(not c.files("y"), "files after bad options")


CASES = {f.__name__: f for f in (round_trip, taken, hostile, places)}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--exe", default=str(ROOT / "build" / "Lovelock.exe"))
    ap.add_argument("--only", help="comma separated: " + ", ".join(CASES))
    args = ap.parse_args()
    exe = Path(args.exe).resolve()
    if not exe.is_file():
        print(f"no program at {exe}", file=sys.stderr)
        return 2
    bad = 0
    chosen = args.only.split(",") if args.only else list(CASES)
    for name in chosen:
        c = Case(exe, name)
        CASES[name](c)
        print("FAIL" if c.errors else "PASS", name)
        for e in c.errors:
            print("  -", e.encode("ascii", "backslashreplace").decode())
        bad += bool(c.errors)
    print(f"save_bundle_test: {'FAILED' if bad else 'OK'} ({len(chosen) - bad}/{len(chosen)} cases)")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
