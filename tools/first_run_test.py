#!/usr/bin/env python3
"""Headless tests of first-run setup in the real executable (issue #21).

SIMEARTH_PREBOOT_SCRIPT stands in for the window and SIMEARTH_FILE_DIALOG_SCRIPT
for the folder window, so nothing opens.  Checked are a first start, leaving on
either page, wrong, incomplete and damaged folders, dropped folders, the save
folder, copying old saves, later starts that skip setup, and that runs without a
script or with a named folder never see it.  Every case uses its own copy of the
game, which must not change; the original is only read.

    py -3.14 tools/first_run_test.py
    py -3.14 tools/first_run_test.py --exe build\\sdl\\Lovelock.exe --only drop

The game-free parts are in tools/host_tests/page_setup_test.c.
"""
from __future__ import annotations

import argparse
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import overlay_rows  # noqa: E402
import test_clock  # noqa: E402
import test_settings  # noqa: F401  (keeps the player's settings out)

ROOT = Path(__file__).resolve().parent.parent
WORK = ROOT / "work" / "first_run_test"
DEFAULT_GAME = os.environ.get(
    "SIMEARTH_DIR",
    r"C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth")
NATIVE = "mbcs" if os.name == "nt" else "utf-8"     # of the settings file
BOOT = "booting recompiled SimEarth"
WATCHDOG = 3        # exit code of a run that was still going
PLA_SIZE = 40987
FILES = ["SIMEARTH.EXE", "GR.OVL", "GLOBE.OVL", "MAP.OVL", "SIM.OVL", "SHARED.DAT",
         "SHARED.NDX", "HCEGAIA.DAT", "HCEGAIA.NDX", "SIMEARTH.CFG"]
ENTER, TAB = "key:ENTER;", "key:TAB;"
# Choose has the focus, then Next, then Start.
ALL = ENTER * 3


def pla(fill: int) -> bytes:
    b = bytearray(PLA_SIZE)
    b[0x41:0x49] = b"CITYMCRP"
    b[-1] = fill
    return bytes(b)


def tree(d: Path, skip: Path | None = None) -> dict[str, tuple[int, bytes]]:
    """What is in d, except for a save folder skip that is there on purpose."""
    return {str(p.relative_to(d)): (p.stat().st_mtime_ns,
                                    p.read_bytes() if p.is_file() else b"")
            for p in d.rglob("*") if skip is None or not p.is_relative_to(skip)}


class Case:
    def __init__(self, exe: Path, source: Path, name: str):
        self.exe, self.name = exe, name
        self.dir = WORK / name.replace("/", "_")
        shutil.rmtree(self.dir, ignore_errors=True)
        self.cwd = self.dir / "start here"
        self.cwd.mkdir(parents=True)
        self.prefs = self.dir / "settings" / "host.ini"
        self.game = self.dir / "my game"
        self.game.mkdir()
        lower = name == "folder/lowercase"
        for f in source.iterdir():
            if f.is_file():
                shutil.copyfile(f, self.game / (f.name.lower() if lower else f.name.upper()))
        self.skip: Path | None = None
        # With a Save folder, everything but the planets is here.
        self.own: Path | None = self.prefs.parent / "data"
        self.fails: list[str] = []
        self.text, self.rc = "", None

    def run(self, script: str | None = None, dialog: str | None = None,
            args: list[str] | None = None, **env: str) -> None:
        e = {k: v for k, v in os.environ.items()
             if not k.upper().startswith(("SIMEARTH_", "SDL_", "LOVELOCK_",
                                          "RECOMPLAUNCHER_"))}
        ucrt = Path(r"C:\msys64\ucrt64\bin")
        if ucrt.is_dir():
            e["PATH"] = str(ucrt) + os.pathsep + e.get("PATH", "")
        e.update(SIMEARTH_HEADLESS="1", SIMEARTH_TRACE="1", SIMEARTH_WATCHDOG="1",
                 SIMEARTH_PREFS=str(self.prefs), **test_clock.env())
        if script is not None:
            e["SIMEARTH_PREBOOT_SCRIPT"] = script
        if dialog is not None:
            e["SIMEARTH_FILE_DIALOG_SCRIPT"] = dialog
        e.update(env)
        before = tree(self.game, self.skip)
        try:
            p = subprocess.run([str(self.exe), *(args or [])], cwd=self.cwd, env=e,
                               timeout=60, stdin=subprocess.DEVNULL,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            self.rc, out = p.returncode, p.stdout
        except subprocess.TimeoutExpired as exc:
            self.rc, out = None, exc.stdout or b""
            self.fails.append("timed out")
        self.text = out.decode("utf-8", "replace")
        with open(self.dir / "run.log", "a", encoding="utf-8") as f:
            f.write(self.text + "\n========\n")
        self.expect(tree(self.game, self.skip) == before, "the game folder changed")

    def expect(self, cond: bool, what: str) -> None:
        if not cond:
            self.fails.append(what)

    def says(self, *texts: str) -> None:
        for t in texts:
            self.expect(t in self.text, f"no {t!r}")

    def saved(self) -> dict[str, str]:
        body = self.prefs.read_text(encoding=NATIVE) if self.prefs.is_file() else ""
        return dict(re.findall(r"^(\w+) = (.*)$", body, re.M))

    def played(self, data: Path | None = None) -> None:
        data = data or self.own
        self.expect(self.rc == WATCHDOG and self.text.count(BOOT) == 1,
                    f"did not start the game: exit {self.rc}")
        self.expect((data / "logs" / "lovelock.log").is_file(), f"no log in {data}")
        self.expect((data / "work").is_dir(), f"no work folder in {data}")

    def left(self) -> None:
        self.expect(self.rc == 0 and BOOT not in self.text, f"exit {self.rc}")
        self.says("[SETUP] page_open", "[SETUP] page_close done=0", "setup was closed")
        self.expect(self.saved() == {}, f"saved {self.saved()}")
        self.expect(not list(self.cwd.iterdir()), "files were made")
        self.expect("[CRASH]" not in self.text and "page_open code" not in self.text,
                    "an error was reported")

    def planets(self, saves: Path) -> None:
        """The game started with the planets, and nothing else, in saves."""
        self.played()
        self.says(f"save_dir={saves} data_dir={self.own}")
        self.expect(saves == self.own or not (saves / "logs").exists() and
                    not (saves / "work").exists(), f"more than planets in {saves}")

    def later(self, saves: Path) -> None:
        """The next start, from another folder: no setup, same places."""
        self.cwd = self.dir / "elsewhere"
        self.cwd.mkdir(exist_ok=True)
        shutil.rmtree(self.own / "logs")
        self.run()
        self.planets(saves)
        self.expect("[SETUP]" not in self.text, "setup came back")
        self.expect(not list(self.cwd.iterdir()), "files outside the save folder")


def first(c: Case, what: str) -> None:
    if what == "choose":
        c.run("snap:empty;" + ENTER + "snap:chosen;" + ENTER + "snap:saves;" + ENTER,
              f"folder:{c.game}")
        c.says("[SETUP] page_open", "[SETUP] check usable=1", "[SETUP] page_close done=1")
        for n in ("empty", "chosen", "saves"):      # made before there is a data folder
            c.expect((c.cwd / "work" / f"ui_{n}.ppm").is_file(), f"no picture {n}")
        shutil.rmtree(c.cwd / "work")
        c.planets(c.cwd)
        c.expect(c.saved() == {"game_dir": str(c.game), "save_dir": str(c.cwd)},
                 f"saved {c.saved()}")
        c.later(c.cwd)
    elif what == "type":
        # Shift the focus from Choose back to the field.
        c.run(f'key:BACKTAB;str:"{c.game}";' + ALL)
        c.planets(c.cwd)
        c.later(c.cwd)
    elif what == "no_prefs_file":
        c.run(ALL, f"folder:{c.game}", SIMEARTH_PREFS="")
        c.own = c.cwd
        c.planets(c.cwd)
        c.expect(not c.prefs.exists(), "a settings file was made")
    elif what == "safe_mode":
        c.run(ALL, f"folder:{c.game}", ["--safe-mode"])
        c.planets(c.cwd)
        c.says("[HOST] safe_mode=1")
        c.later(c.cwd)
    elif what == "keeps_prefs":
        c.prefs.parent.mkdir()
        c.prefs.write_text("# mine\nvolume = 40\nexe = gone.exe\n", encoding="utf-8")
        c.run(ALL, f"folder:{c.game}")
        c.planets(c.cwd)
        c.says("volume=40")
        c.expect(c.prefs.read_text(encoding="utf-8").startswith("# mine\nvolume = 40\n") and
                 "exe" not in c.saved(), f"saved {c.saved()}")


def leave(c: Case, what: str) -> None:
    c.run({"escape": "key:ESC", "quit": TAB + ENTER, "close": "close", "end": "tick",
           "second_quit": f"drop:{c.game};" + ENTER + TAB + ENTER,
           "second_close": f"drop:{c.game};" + ENTER + "close",
           "dialog": ENTER + "key:ESC"}[what], "cancel" if what == "dialog" else None)
    c.left()
    if what == "dialog":
        c.says("[SETUP] choose what=0 result=0")
    if what.startswith("second"):
        c.says("[SETUP] screen=2")


def folder(c: Case, what: str) -> None:
    fix = None
    script = f"drop:{c.game};" + ENTER * 2 + "close"
    if what == "wrong":
        other = c.dir / "photos"
        other.mkdir()
        script = f"drop:{other};" + ENTER + "close"
        c.run(script, "cancel")
        c.says("missing=10", "SimEarth is not in this folder")
    elif what == "gone":
        c.run(f"drop:{c.dir / 'nowhere'};close")
        # A dropped path that is not a folder stands for the folder it is in.
        c.says(f"[SETUP] drop {c.dir}")
        c.run(f"key:BACKTAB;str:{c.dir / 'nowhere'};key:ENTER;close")
        c.says("This folder does not exist")
    elif what == "missing":
        for n in ("SIM.OVL", "SHARED.NDX"):
            (c.game / n).unlink()
        c.run(script, "cancel")
        c.says("missing=2 damaged=0", "SIM.OVL missing", "SHARED.NDX missing")
    elif what.startswith("short_"):
        name = {"short_exe": "SIMEARTH.EXE", "short_overlay": "SIM.OVL",
                "short_data": "SHARED.DAT", "short_index": "HCEGAIA.NDX"}[what]
        body = (c.game / name).read_bytes()
        (c.game / name).write_bytes(body[:len(body) // 2 // 8 * 8 + 1])
        c.run(script, "cancel")
        c.says("missing=0 damaged=1", f"{name} damaged")
        fix = lambda: (c.game / name).write_bytes(body)  # noqa: E731
    elif what == "config":
        (c.game / "SIMEARTH.CFG").write_bytes(b"x" * 99)
        c.run(script, "cancel")
        c.says("SIMEARTH.CFG damaged", "overlong token")
    elif what == "prefs_inside":
        c.prefs = c.game / "host.ini"
        c.prefs.write_text("", encoding="ascii")
        c.run(script, "cancel")
        c.says("The settings file is in that folder")
    elif what == "lowercase":
        c.run(ALL, f"folder:{c.game}")
        c.planets(c.cwd)
        return
    c.left()
    if fix:
        fix()
        c.run(f"drop:{c.game};" + ENTER * 2)
        c.planets(c.cwd)


def drop(c: Case, what: str) -> None:
    dropped = {"folder": c.game, "exe": c.game / "SIMEARTH.EXE",
               "second_try": c.game}[what]
    before = f"drop:{c.dir};" if what == "second_try" else ""
    c.run(before + f"drop:{dropped};" + ENTER * 2)
    c.says(f"[SETUP] drop {c.game}")
    c.planets(c.cwd)
    c.expect(c.saved().get("game_dir") == str(c.game), f"saved {c.saved()}")
    c.later(c.cwd)


def data(c: Case, what: str) -> None:
    mine = c.dir / "my saves" / "deep"
    back = "key:BACKTAB;"
    # On the second page Start has the focus: Back, Quit, Copy, Choose before it.
    pick = back * 4 + ENTER
    start = TAB * 4 + ENTER
    copy = back * 3 + ENTER
    begin = f"drop:{c.game};" + ENTER
    if what == "chosen":
        c.run(begin + pick + start, f"folder:{mine}")
        c.planets(mine)
        c.expect(c.saved().get("save_dir") == str(mine), f"saved {c.saved()}")
        c.expect(not list(c.cwd.iterdir()), "files in the start folder")
        c.expect(c.prefs.is_file() and not (mine / "host.ini").exists(),
                 "another settings file is used")
        c.later(mine)
        c.expect(not (mine / "host.ini").exists(), "another settings file is used")
    elif what == "in_game":
        c.run(begin + pick + start + "close", f"folder:{c.game / 'saves'}")
        c.says("[SETUP] finish result=0", "keeps your SimEarth folder unchanged")
        c.left()
    elif what == "start_in_game":
        c.cwd = c.game          # Lovelock was put next to the game
        # Elsewhere the current folder is known to be the game's, so only the
        # second page opens.
        c.run(begin + ENTER if os.name == "nt" else ENTER)
        c.played(c.prefs.parent / "data")
    elif what == "unwritable":
        (c.dir / "file").write_text("x")
        c.run(begin + pick + start + "close", f"folder:{c.dir / 'file' / 'saves'}")
        c.says("[SETUP] finish result=0", f"cannot write to {c.dir / 'file' / 'saves'}")
        c.left()
    elif what == "share":
        # The same folder by its network name, if this account may use that.
        unc = Path(rf"\\localhost\{str(mine)[0]}$" + str(mine)[2:])
        if os.name != "nt" or not Path(str(unc.anchor)).is_dir():
            print("NOTE data/share: no administrative share here")
            return
        c.run(begin + pick + start, f"folder:{unc}")
        c.planets(unc)
        c.expect(c.saved().get("save_dir") == str(unc), f"saved {c.saved()}")
        c.later(unc)
    elif what in ("cli", "env"):
        args = ["--data-dir", str(mine)] if what == "cli" else None
        env = {"RECOMPLAUNCHER_DATA": str(mine)} if what == "env" else {}
        c.run(begin + ENTER, None, args, **env)
        c.played(mine)
        c.expect("save_dir" not in c.saved(), "a fixed folder was saved")
    elif what in ("import", "import_cancel"):
        old = c.dir / "old saves"
        (old / "sub").mkdir(parents=True)
        mine.mkdir(parents=True)
        for n, b in {"GAIA.PLA": pla(1), "mars.pla": pla(2), "TAKEN.PLA": pla(3),
                     "BROKEN.PLA": b"x" * 99, "notes.txt": b"x"}.items():
            (old / n).write_bytes(b)
        os.utime(old / "GAIA.PLA", (900000000, 900000000))
        (mine / "TAKEN.PLA").write_bytes(pla(9))
        (old / "work" / "quick").mkdir(parents=True)
        (old / "work" / "quick" / "slot_3.pla").write_bytes(pla(4))
        was = tree(old)
        go = "drop:" + str(old) + ";" + TAB * 4 + ENTER
        if what == "import_cancel":
            c.run(begin + copy + "close", f"folder:{old}")
            c.says("[SETUP] saves=4")
            c.left()
            c.expect(len(list(mine.iterdir())) == 1, "saves were copied")
        else:
            c.run(begin + pick + go, f"folder:{mine}")
            c.says("[SETUP] saves=3", "1 already there, 1 damaged")
            c.planets(mine)
            got = {p.name: p.read_bytes()[-1] for p in mine.glob("*") if p.is_file()}
            c.expect(got == {"GAIA.PLA": 1, "mars.pla": 2, "TAKEN.PLA": 9}, f"saves {got}")
            c.expect((c.own / "work" / "quick" / "slot_3.pla").is_file(),
                     "the quick-save is not with the quick-saves")
            c.expect(int((mine / "GAIA.PLA").stat().st_mtime) == 900000000, "date lost")
        c.expect(tree(old) == was, "the old saves changed")
    elif what in ("import_one", "import_fails", "import_fails_quit", "import_locked"):
        old = c.dir / "old saves"
        old.mkdir()
        for n in ("a.pla", "b.pla", "c.pla"):
            (old / n).write_bytes(pla(1))
        dropped = old / "b.pla" if what == "import_one" else old
        script = begin + f"drop:{dropped};" + TAB * 4 + ENTER
        env, want = {}, {"a.pla", "c.pla"}
        if what == "import_one":
            want = {"b.pla"}
        elif what == "import_locked":       # the page says so before Start
            if os.name != "nt":
                return
            import ctypes
            k32 = ctypes.WinDLL("kernel32")
            k32.CreateFileW.restype = ctypes.c_void_p
            k32.CloseHandle.argtypes = [ctypes.c_void_p]
            handle = k32.CreateFileW(str(old / "b.pla"), 0x80000000, 0, None, 3, 0, None)
        else:
            env["SIMEARTH_IMPORT_FAULT"] = "b.pla"
            script += "close" if what == "import_fails_quit" else ENTER
        c.run(script, None, None, **env)
        if what == "import_locked":
            k32.CloseHandle(handle)
            c.says("[SETUP] saves=2", "such as b.pla")
        got = {p.name for p in c.cwd.glob("*") if p.is_file()}
        c.expect(got == want, f"saves {got}")
        if what.startswith("import_fails"):
            c.says("status Not copied: b.pla.")
        if what == "import_fails_quit":
            c.says(f"setup was closed; saves already copied to '{c.cwd}': 2")
            c.expect(c.rc == 0 and BOOT not in c.text and not c.saved(), f"exit {c.rc}")
        else:
            c.planets(c.cwd)
    elif what == "game_moved":      # after setup: the error page, not setup
        c.run(begin + pick + start, f"folder:{mine}")
        c.planets(mine)
        moved = c.game.rename(c.dir / "moved")
        c.game.mkdir()
        c.run("key:ESC")
        c.expect(c.rc == 1 and "[SETUP]" not in c.text, f"exit {c.rc}")
        c.says("page_open code=game-exe-missing")
        c.game.rmdir()
        c.run("key:ESC")
        c.says("page_open code=game-exe-missing")
        c.run("key:BACKTAB;key:ENTER", f"folder:{moved}")
        c.expect(BOOT in c.text and c.saved() == {"game_dir": str(moved),
                                                  "save_dir": str(mine)},
                 f"not repaired: {c.saved()}")
    elif what == "fixed_in_game":
        inside = c.skip = c.game / "saves"
        inside.mkdir()
        c.run(begin + "close", None, ["--data-dir", str(inside)])
        c.says("Saves go to a folder in there", "usable=0")
        c.expect(c.rc == 0 and BOOT not in c.text and not c.saved(), f"exit {c.rc}")


def letters(c: Case, what: str) -> None:
    """Folder names that are not ASCII."""
    jose, earth = "Jos\u00e9 \u00fc", "\u5730\u7403 \u0393"  # no code page has all of these
    pick = "key:BACKTAB;" * 4 + ENTER
    if what == "folders":           # the game, the saves and the old saves
        c.game = c.game.rename(c.dir / f"game {jose}")
        mine, old = c.dir / f"saves {jose}", c.dir / earth
        old.mkdir()
        (old / f"{earth}.pla").write_bytes(pla(7))
        c.run(ENTER * 2 + pick + TAB + ENTER + TAB * 4 + ENTER,
              f"folder:{c.game};folder:{mine};folder:{old}")
        c.says(f"usable=1 missing=0 damaged=0 folder={c.game}", "[SETUP] saves=1")
        c.planets(mine)
        c.expect(c.saved() == {"game_dir": str(c.game), "save_dir": str(mine)},
                 f"saved {c.saved()}")
        c.expect([p.name for p in mine.glob("*.pla")] == [f"{earth}.pla"], "not copied")
        c.later(mine)
        shutil.rmtree(mine)
        c.run("key:ESC")
        c.says(f"the save folder '{mine}' cannot be used", "page_open code=save-folder")
        new = c.dir / f"new {jose}"
        c.run("key:BACKTAB;" * 3 + ENTER, f"folder:{new}")
        c.expect(c.saved().get("save_dir") == str(new) and BOOT in c.text,
                 f"saved {c.saved()}")
    elif what == "outside":         # the settings file cannot hold this name
        c.game = c.game.rename(c.dir / earth)
        c.run(ENTER * 2 + "close", f"folder:{c.game};cancel")
        if os.name == "nt":
            c.says("usable=0", "The folder name has characters that Lovelock cannot use")
            c.left()
        else:
            c.says("usable=1")


def lost(c: Case, what: str) -> None:
    """The saved save folder cannot be used."""
    back = "key:BACKTAB;"           # Close has the focus
    safe, retry, choose = (back * n + ENTER for n in (1, 2, 3))
    bad, new = c.dir / "drive" / "saves", c.dir / "new"
    if what in ("in_game", "safe_in_game"):
        bad = c.game / "saves"
    elif what == "read_only":
        c.dir.joinpath("drive").write_text("x")
    elif what in ("retry", "safe_good"):
        bad.mkdir(parents=True)
    c.prefs.parent.mkdir()
    body = f"game_dir = {c.game}\nsave_dir = {bad}\n"
    c.prefs.write_text(body, encoding="utf-8")
    kept = True
    if what == "headless":
        c.run()
        c.says(f"the save folder '{bad}' cannot be used")
        c.expect("page_open" not in c.text, "a page was shown")
    elif what in ("page", "in_game", "read_only"):
        c.run("key:ESC")
        c.says("page_open code=save-folder", f"set by save_dir in {c.prefs}",
               "in the game folder" if what == "in_game" else "it does not exist")
    elif what == "retry_fails":
        c.run(retry + "key:ESC")
        c.says(f"status {bad} still cannot be used: it does not exist")
    elif what == "choose_cancel":
        c.run(choose + "key:ESC", "cancel")
        c.says("action choose_save_dir result=0")
    elif what == "choose_in_game":
        c.run(choose + "key:ESC", f"folder:{c.game / 'x'}")
        c.says("status That is in the game folder")
    elif what in ("choose", "retry", "safe"):
        # The page starts Lovelock again and exits with 0.
        env = {"SIMEARTH_SAVE_DIR_FAULT": "1"} if what == "retry" else {}
        c.run({"choose": choose, "retry": retry, "safe": safe}[what],
              f"folder:{new}" if what == "choose" else None, **env)
        if what != "safe":
            c.says(f"save_dir={new if what == 'choose' else bad} data_dir={c.own}")
        c.expect(c.rc == 0 and c.text.count(BOOT) == 1, f"exit {c.rc}")
        c.expect((c.own / "logs" / "lovelock.log").is_file(), "no log")
        if what == "choose":
            c.expect(c.saved() == {"game_dir": str(c.game), "save_dir": str(new)},
                     f"saved {c.saved()}")
            kept = False
            c.later(new)
        c.expect(not list(c.dir.joinpath("start here").iterdir()),
                 "files in the start folder")
        c.expect(what == "retry" or not bad.exists(), "the lost folder was made again")
        c.expect(not kept or c.prefs.read_text(encoding="utf-8") == body, "prefs changed")
        return
    elif what in ("safe_page", "safe_in_game", "safe_good"):
        if what == "safe_in_game":
            c.cwd = c.game
        c.run(None, None, ["--safe-mode"], SIMEARTH_UI_SCRIPT="500:key:ESC")
        if what == "safe_good":
            c.planets(bad)
            c.expect("save-folder" not in c.text, "a warning without a reason")
        else:
            c.played()
            c.says(f"planets are saved in '{c.own}'", "page_open code=save-folder-safe",
                   "page_close")
    if not what.startswith("safe"):
        c.expect(c.rc == 2 and BOOT not in c.text, f"exit {c.rc}")
        c.expect(not list(c.cwd.iterdir()), "files in the start folder")
    c.expect(what == "safe_good" or not bad.exists(), "the lost folder was made again")
    c.expect(c.prefs.read_text(encoding="utf-8") == body, "prefs changed")


def pair(c: Case, what: str) -> None:
    """The game folder changes to one that has the save folder in it."""
    game2, new = c.dir / "game two", c.dir / "new"
    shutil.copytree(c.game, game2)
    mine = game2 / "saves"
    mine.mkdir()
    before = tree(game2, mine)      # which starts as a good save folder
    first = c.dir / "gone" if what.startswith("page") else c.game
    c.prefs.parent.mkdir()
    prefs_dir = c.dir / "mine" if what == "f9_save_dir" else mine
    prefs_dir.mkdir(exist_ok=True)
    fixed = what == "page_fixed"
    body = f"game_dir = {first}\n" + ("" if fixed else f"save_dir = {prefs_dir}\n")
    c.prefs.write_text(body, encoding="utf-8")
    choose = "key:BACKTAB;key:ENTER;"
    if what == "f9_game_dir":
        c.run(SIMEARTH_UI_SCRIPT=ui(*GAME_ROW, f"str:{game2}", "key:ENTER"))
        c.says("[UI] error id=game_dir", "your save folder is in there")
    elif what == "f9_save_dir":     # with the other change still waiting for a restart
        c.run(SIMEARTH_UI_SCRIPT=ui(
            *GAME_ROW, f"str:{game2}", "key:ENTER", "key:HOME",
            *["key:BACKTAB"] * 2, "key:HOME", *SAVE_DOWNS, *EMPTIED, f"str:{mine}",
            "key:ENTER"), SIMEARTH_WATCHDOG="5")
        c.says("[UI] set game_dir=", "[UI] error id=save_dir",
               "use a folder outside the game folder")
        body = body.replace(str(first), str(game2))
    elif what == "page":
        c.run(choose, f"folder:{game2};folder:{new}")
        c.expect(c.rc == 0 and c.text.count(BOOT) == 1, f"exit {c.rc}")
        body = f"game_dir = {game2}\nsave_dir = {new}\n"
    elif what == "page_cancel":
        c.run(choose + "key:ESC", f"folder:{game2};cancel")
        c.says("Not changed: your save folder is in that game folder")
    elif what == "page_fixed":
        c.run(choose + "key:ESC", f"folder:{game2}", ["--data-dir", str(mine)])
        c.says("Saves go to a folder in there")
    c.expect(c.prefs.read_text(encoding="utf-8") == body, f"saved {c.saved()}")
    c.expect(tree(game2, mine) == before, "the other game folder changed")


def inside(c: Case, what: str) -> None:
    """Started in the game folder without a save folder: only that is asked for."""
    ask, back = "[SETUP] only saves: Lovelock was started in your SimEarth folder", "key:BACKTAB;"
    used, mine = c.prefs.parent / "data", c.dir / "mine"
    cwd = c.cwd = c.game
    named = ["--game-dir", str(c.game)]
    c.prefs.parent.mkdir()
    c.prefs.write_text("volume = 40\n", encoding="utf-8")
    want = {"volume": "40", "save_dir": str(used)}
    if what == "cli":
        c.run(ENTER, None, named)
        c.says("[SETUP] screen=2")
    elif what == "env":
        c.run(ENTER, None, None, SIMEARTH_DIR=str(c.game))
    elif what == "prefs":
        c.prefs.write_text(f"game_dir = {c.game}\n", encoding="utf-8")
        c.run(ENTER)
        want = {"game_dir": str(c.game), "save_dir": str(used)}
    elif what == "safe_mode":
        c.run(ENTER, None, [*named, "--safe-mode"])
    elif what == "below":           # in a folder of the game folder
        c.cwd = c.game / "Lovelock"
        c.cwd.mkdir()
        c.run(ENTER, None, named)
    elif what == "choose":
        c.run(back * 3 + ENTER + TAB * 3 + ENTER, f"folder:{mine}", named)
        used = mine
        want["save_dir"] = str(mine)
    elif what in ("error_page", "f9"):
        # The restarted program asks; its script comes from the variable.
        env = {"SIMEARTH_PREBOOT_SCRIPT_RESTART": ENTER}
        other = c.dir / "gone"
        if what == "f9":            # so far another copy was used
            shutil.copytree(c.game, other)
            c.skip = c.game / "work"        # until then this is an ordinary folder
            env["SIMEARTH_UI_SCRIPT"] = ui(
                *GAME_ROW, f"str:{c.game}", "key:ENTER", "key:END", "key:UP",
                "key:ENTER", "key:RIGHT", "key:ENTER")
            env["SIMEARTH_WATCHDOG"] = "5"
        c.prefs.write_text(f"game_dir = {other}\n", encoding="utf-8")
        c.run(None if what == "f9" else back + ENTER, f"folder:{c.game}", **env)
        c.expect(c.rc == 0 and c.text.count(BOOT) == (2 if what == "f9" else 1),
                 f"exit {c.rc}, {c.text.count(BOOT)} boots")
        c.expect((used / "logs" / "lovelock.log").is_file() and
                 (used / "work" / "timeout.bmp").is_file(), "not in the save folder")
        c.expect(not (c.game / "work" / "timeout.bmp").exists(), "written to the game")
        want = {"game_dir": str(c.game), "save_dir": str(used)}
    elif what in ("old_saves", "old_saves_kept"):
        (c.game / "mars.pla").write_bytes(pla(1))
        (c.game / "work" / "quick").mkdir(parents=True)
        (c.game / "work" / "quick" / "slot_1.pla").write_bytes(pla(2))
        copy = what == "old_saves"
        c.run((back * 2 + ENTER + TAB * 3 if copy else "") +
              ENTER, f"folder:{c.game}", named)
        c.says(f"There are saves in it, which stay there: {c.game} (1), "
               f"{c.game / 'work' / 'quick'} (1)")
        got = {str(p.relative_to(used)): p.read_bytes()[-1] for p in used.rglob("*.pla")}
        c.expect(got == ({"mars.pla": 1, str(Path("work/quick/slot_1.pla")): 2}
                         if copy else {}), f"copied {got}")
        if copy:
            c.says("[SETUP] saves=2", "[SETUP] copied 2 saves")
    elif what in ("quit", "escape", "close"):
        c.run({"quit": back + ENTER, "escape": "key:ESC", "close": "close"}[what],
              None, named)
        c.says(ask, "setup was closed; nothing was changed")
        c.expect(c.rc == 0 and BOOT not in c.text and c.saved() == {"volume": "40"} and
                 not used.exists(), f"exit {c.rc}, saved {c.saved()}")
        return
    elif what == "refused":         # the page insists on a folder outside
        c.run(back * 3 + ENTER + TAB * 3 + ENTER + "close", f"folder:{c.game / 'saves'}",
              named)
        c.says("[SETUP] finish result=0", "keeps your SimEarth folder unchanged")
        c.expect(c.rc == 0 and BOOT not in c.text, f"exit {c.rc}")
        return
    elif what == "prefs_inside":    # that file is in the game folder: for this start
        c.prefs = c.game / "host.ini"
        c.prefs.write_text("volume = 40\n", encoding="utf-8")
        c.run(back * 3 + ENTER + TAB * 3 + ENTER, f"folder:{mine}", named)
        c.says("this is asked at every start")
        c.expect(c.saved() == {"volume": "40"}, f"saved {c.saved()}")
        c.own = mine        # no other folder is known
        c.planets(mine)
        return
    elif what in ("headless", "data_dir", "launcher"):      # never asked
        if what == "headless":
            c.skip = c.game / "work"
            c.run(None, None, named)
            c.played_plain()
        elif what == "data_dir":
            c.run("key:ESC", None, [*named, "--data-dir", str(mine)])
            c.played(mine)
        else:
            c.run("key:ESC", None, named, RECOMPLAUNCHER_DATA=str(mine))
            c.played(mine)
        c.expect("[SETUP]" not in c.text, "setup came up")
        return
    elif what == "incomplete":      # belongs to the error page
        (c.game / "SIMEARTH.EXE").unlink()
        c.run("key:ESC", None, named)
        c.says("page_open code=game-exe-missing")
        c.expect(c.rc == 1 and "[SETUP]" not in c.text, f"exit {c.rc}")
        c.expect((used / "work" / "crash_report.txt").is_file(), "no crash report")
        return
    c.says(ask, "[SETUP] page_close done=1")
    if what not in ("error_page", "f9"):
        c.planets(used)
    c.expect(c.saved() == want, f"saved {c.saved()}")
    if what in ("cli", "error_page"):       # and never again
        c.cwd = cwd
        c.run(None, None, named)
        c.played(used)
        c.run("key:ESC", None, named)
        c.expect("[SETUP]" not in c.text, "asked again")


def ui(*steps: str) -> str:
    """SIMEARTH_UI_SCRIPT for Ctrl+F9 and then these steps."""
    return ";".join(f"{300 + 40 * i}:{s}" for i, s in enumerate(["press:CTRL+F9", *steps]))


# From the settings: the Save folder and Game dir rows, open for editing and emptied.
EMPTIED = ["key:ENTER", "press:CTRL+A", "key:BACKSPACE"]
SAVE_DOWNS = ["key:DOWN"] * overlay_rows.row_in_tab("save_dir")
SAVE_ROW = ["key:TAB"] * 3 + [*SAVE_DOWNS, *EMPTIED]
GAME_ROW = ["key:TAB"] * 5 + [*["key:DOWN"] * overlay_rows.row_in_tab("game_dir"), *EMPTIED]


def f9(c: Case, what: str) -> None:
    """The save folder and the settings page."""
    mine = c.dir / "mine"
    mine.mkdir()
    c.prefs.parent.mkdir()
    body = f"game_dir = {c.game}\nsave_dir = {mine}\n"
    c.prefs.write_text(body + "volume = 40\n", encoding="utf-8")
    if what in ("reset_all", "reset_tab"):
        ups = ["key:UP"] * (2 if what == "reset_all" else 3)
        first = ["key:TAB"] * 3 if what == "reset_tab" else []
        c.run(SIMEARTH_UI_SCRIPT=ui(*first, "key:END", *ups, "key:ENTER", "key:RIGHT",
                                    "key:ENTER"))
        c.planets(mine)
        c.says("[UI] error id=save_dir reset: it has your planets")
        c.expect(c.prefs.read_text(encoding="utf-8") ==
                 body + ("volume = 40\n" if what == "reset_tab" else ""),
                 f"saved {c.saved()}")
        c.later(mine)
    elif what == "clear":
        c.run(SIMEARTH_UI_SCRIPT=ui(*SAVE_ROW, "key:ENTER"))
        c.says("[UI] cleared save_dir")
        c.expect("save_dir" not in c.saved(), f"saved {c.saved()}")
    elif what == "clear_in_game":
        c.cwd = c.game
        c.run(SIMEARTH_UI_SCRIPT=ui(*SAVE_ROW, "key:ENTER"))
        c.says("[UI] error id=save_dir", "Lovelock starts in the game folder")
        c.expect(c.saved().get("save_dir") == str(mine), f"saved {c.saved()}")


def skipped(c: Case, what: str) -> None:
    """Setup must not come up."""
    empty = c.dir / "empty"
    empty.mkdir()
    if what == "headless":
        c.run()
        c.expect(c.rc == 1, f"exit {c.rc}")
        c.says("no game folder is set")
    elif what == "bad_folder":      # belongs to the error page
        c.run("key:ESC", None, ["--game-dir", str(empty)])
        c.expect(c.rc == 1, f"exit {c.rc}")
        c.says("page_open code=game-exe-missing")
    elif what == "cli":
        c.run("key:ESC", None, ["--game-dir", str(c.game)])
        c.played_plain()
    elif what == "env":
        c.run("key:ESC", None, None, SIMEARTH_DIR=str(c.game))
        c.played_plain()
    elif what == "launcher":        # the arguments of the setup program's --play
        d = c.dir / "data"
        c.run("key:ESC", None, [f"--game-dir={c.game}", f"--prefs={d / 'host.ini'}",
                                f"--data-dir={d}"])
        c.played(d)
        c.expect(not c.prefs.exists(), "another settings file is used")
    c.expect("[SETUP]" not in c.text, "setup came up")


def played_plain(c: Case) -> None:
    c.expect(c.rc == WATCHDOG and c.text.count(BOOT) == 1, f"exit {c.rc}")
    c.expect(not (c.cwd / "logs").exists(), "a log without a save folder")


Case.played_plain = played_plain

CASES = {
    "first": (first, ["choose", "type", "no_prefs_file", "safe_mode", "keeps_prefs"]),
    "leave": (leave, ["escape", "quit", "close", "end", "second_quit", "second_close",
                      "dialog"]),
    "folder": (folder, ["wrong", "gone", "missing", "short_exe", "short_overlay",
                        "short_data", "short_index", "config", "prefs_inside",
                        "lowercase"]),
    "drop": (drop, ["folder", "exe", "second_try"]),
    "data": (data, ["chosen", "in_game", "start_in_game", "unwritable", "share", "cli", "env",
                    "import", "import_cancel", "game_moved", "import_one", "import_fails",
                      "import_fails_quit", "import_locked", "fixed_in_game"]),
    "letters": (letters, ["folders", "outside"]),
    "lost": (lost, ["headless", "page", "in_game", "read_only", "retry", "retry_fails",
                    "choose", "choose_cancel", "choose_in_game", "safe", "safe_page",
                    "safe_in_game", "safe_good"]),
    "pair": (pair, ["f9_game_dir", "f9_save_dir", "page", "page_cancel", "page_fixed"]),
    "inside": (inside, ["cli", "env", "prefs", "safe_mode", "below", "choose",
                        "error_page", "f9", "old_saves", "old_saves_kept", "quit",
                        "escape", "close", "refused", "prefs_inside", "headless",
                        "data_dir", "launcher", "incomplete"]),
    "f9": (f9, ["reset_all", "reset_tab", "clear", "clear_in_game"]),
    "skipped": (skipped, ["headless", "bad_folder", "cli", "env", "launcher"]),
}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", default=str(ROOT / "build" / (
        "Lovelock.exe" if os.name == "nt" else "Lovelock")))
    ap.add_argument("--game-dir", default=DEFAULT_GAME)
    ap.add_argument("--only", default="", help="run cases whose name contains this")
    ap.add_argument("--jobs", type=int, default=4)
    test_clock.add_argument(ap)
    args = ap.parse_args()
    test_clock.configure(args)
    exe, game = Path(args.exe).resolve(), Path(args.game_dir).resolve()
    if not exe.is_file() or not game.is_dir():
        print(f"missing {exe if not exe.is_file() else game}", file=sys.stderr)
        return 2
    before = tree(game)
    todo = [(fn, g, n) for g, (fn, names) in CASES.items() for n in names
            if args.only in f"{g}/{n}"]

    def one(item) -> Case:
        fn, group, name = item
        c = Case(exe, game, f"{group}/{name}")
        try:
            fn(c, name)
        except Exception as exc:  # noqa: BLE001  (one case must not stop the rest)
            c.fails.append(f"{type(exc).__name__}: {exc}")
        return c

    failed = 0
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        for c in pool.map(one, todo):
            print(f"{'FAIL' if c.fails else 'PASS'} {c.name}")
            for f in c.fails:
                print(f"  - {f}")
            failed += bool(c.fails)
    # A path from one developer's PC once hid the first start there.
    for p in (ROOT / "src").rglob("*.[ch]"):
        if "gen" not in p.parts and re.search(r"[A-Z]:\\+Users\\+\w", p.read_text(
                encoding="utf-8", errors="replace")):
            print(f"FAIL {p.relative_to(ROOT)} names a folder of one PC")
            failed += 1
    if tree(game) != before:
        print("FAIL the original game folder changed")
        failed += 1
    print(f"first_run_test: {'FAILED' if failed else 'OK'} ({len(todo)} cases, "
          f"{failed} failures)")
    return 1 if failed or not todo else 0


if __name__ == "__main__":
    sys.exit(main())
