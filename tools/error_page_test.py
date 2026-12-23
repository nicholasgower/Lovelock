#!/usr/bin/env python3
"""Headless tests of the error page in the real executable (issue #27).

SIMEARTH_PREBOOT_SCRIPT stands in for the window of a startup error and
SIMEARTH_UI_SCRIPT for the game window, so nothing opens.  Checked are the page
for each kind of failure, closing it by key, mouse and window close, every
action, the exit codes, that a crash window never comes on top, and that runs
without a script never show a page.  Game files are copied to
work/error_page_test/; the originals are only read.

    py -3.14 tools/error_page_test.py
    py -3.14 tools/error_page_test.py --exe build\\sdl\\Lovelock.exe --only choose

The game-free parts are in tools/host_tests/error_page_test.c.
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
import save_backup_test as saves  # noqa: E402  (menu positions and scripts)

ROOT = Path(__file__).resolve().parent.parent
WORK = ROOT / "work" / "error_page_test"
DEFAULT_GAME = os.environ.get(
    "SIMEARTH_DIR",
    r"C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth")
BOOT = "booting recompiled SimEarth"
WATCHDOG = 3        # exit code of a run that was still going
ESC = "key:ESC"
BACK = "key:BACKTAB;"       # Close has the focus; the others are before it


class Case:
    def __init__(self, suite: "Suite", name: str):
        self.suite, self.name = suite, name
        self.dir = WORK / name.replace("/", "_")
        self.fails: list[str] = []
        self.text, self.rc = "", None
        shutil.rmtree(self.dir, ignore_errors=True)
        self.dir.mkdir(parents=True)

    def game(self, skip: str = "", **replace: bytes) -> Path:
        """A copy of the game; replace maps names with _ for . to new bytes."""
        d = self.dir / "game"
        d.mkdir()
        for f in self.suite.game.iterdir():
            if f.is_file() and f.name.upper() != skip:
                shutil.copyfile(f, d / f.name.upper())
        for name, data in replace.items():
            (d / name.replace("_", ".")).write_bytes(data)
        return d

    def run(self, args: list[str], script: str | None = ESC, prefs: str = "",
            keep_prefs: bool = False, **env: str) -> None:
        e = {k: v for k, v in os.environ.items()
             if not k.upper().startswith(("SIMEARTH_", "SDL_", "LOVELOCK_",
                                          "RECOMPLAUNCHER_"))}
        ucrt = Path(r"C:\msys64\ucrt64\bin")
        if ucrt.is_dir():
            e["PATH"] = str(ucrt) + os.pathsep + e.get("PATH", "")
        e.update(SIMEARTH_HEADLESS="1", SIMEARTH_TRACE="1", SIMEARTH_WATCHDOG="1")
        if script:
            e["SIMEARTH_PREBOOT_SCRIPT"] = script
        e.update(env)
        if not keep_prefs:
            (self.dir / "host.ini").write_text(prefs, encoding="ascii")
        try:
            p = subprocess.run(
                [str(self.suite.exe), "--prefs", "host.ini", *args], cwd=self.dir,
                env=e, timeout=60, stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            self.rc, out = p.returncode, p.stdout
        except subprocess.TimeoutExpired as exc:
            self.rc, out = None, exc.stdout or b""
            self.fails.append("timed out")
        self.text = out.decode("utf-8", "replace")
        (self.dir / "run.log").write_text(self.text, encoding="utf-8")

    def prefs(self) -> str:
        return (self.dir / "host.ini").read_text(encoding="ascii")

    def expect(self, cond: bool, what: str) -> None:
        if not cond:
            self.fails.append(what)

    def page(self, code: str, rc: int, closed_by: str = "close", boots: int = 0) -> None:
        opened = re.findall(r"\[ERROR\] page_open code=(\S+)", self.text)
        self.expect(opened == [code], f"pages {opened}, wanted [{code!r}]")
        self.expect(f"[ERROR] page_close by={closed_by}" in self.text,
                    f"page not closed by {closed_by}")
        self.expect(self.rc == rc, f"exit {self.rc}, wanted {rc}")
        n = self.text.count(BOOT)
        self.expect(n == boots, f"{n} boots, wanted {boots}")
        # The crash reporter prints this when it had to do without a page.
        self.expect("[CRASH]" not in self.text, "crash reporter ran as well")


class Suite:
    def __init__(self, exe: Path, game: Path):
        self.exe, self.game = exe, game

    # -- startup errors --------------------------------------------------------

    def startup(self, c: Case, what: str) -> None:
        g = lambda **k: ["--game-dir", str(c.game(**k))]  # noqa: E731
        if what == "no_exe":
            c.run(g(skip="SIMEARTH.EXE"))
            c.page("game-exe-missing", 1)
            c.expect("SIMEARTH.EXE" in c.text, "path not named")
        elif what == "bad_exe":
            c.run(g(SIMEARTH_EXE=b"not a program" * 9))
            c.page("game-exe-bad", 1)
        elif what == "no_overlay":
            c.run(g(skip="SIM.OVL"))
            c.page("game-file-missing", 1)
        elif what == "short_resource":
            c.run(g(SHARED_NDX=b"x" * 40))
            c.page("game-file-bad", 1)
        elif what == "no_config":
            c.run(g(skip="SIMEARTH.CFG"), SIMEARTH_WATCHDOG="20")
            c.page("config-missing", 1, boots=1)
        elif what == "bad_display_mode":
            c.run(g(SIMEARTH_CFG=b"Display Mode: Q\r\nSound Mode: I\r\n"),
                  SIMEARTH_WATCHDOG="20")
            c.page("config-display-mode", 1, boots=1)
        elif what == "long_config":
            c.run(g(SIMEARTH_CFG=b"x" * 99))
            c.page("config-bad", 1)
        elif what == "bad_prefs":
            c.run(["--game-dir", str(self.game)], prefs="scale = 9\n")
            c.page("prefs", 2)
        elif what == "long_prefs_line":
            c.run(["--game-dir", str(self.game)],
                  prefs="volume = 40\nkeymap = " + "x" * 2000 + "\n")
            c.page("prefs", 2)
            c.expect(":2: line too long" in c.text, "line not named")
        elif what == "bad_env":
            c.run(["--game-dir", str(self.game)], SIMEARTH_MOUSE_WHEEL="perhaps",
                  SIMEARTH_ENHANCE="nope")
            c.page("environment", 2)
        elif what == "no_keymap":
            c.run(["--game-dir", str(self.game), "--keymap", "nowhere.map"])
            c.page("keymap", 2)
        elif what == "bad_data_dir":
            (c.dir / "file").write_text("x")
            c.run(["--game-dir", str(self.game), "--data-dir", "file/data"])
            c.page("data-dir", 2)
        elif what == "display":
            c.run(["--game-dir", str(self.game)], SIMEARTH_DISPLAY_FAULT="1")
            c.page("display", 1)

    def quiet(self, c: Case, what: str) -> None:
        """No script: nothing is shown, and the crash reporter works as before."""
        if what == "bad_prefs":
            c.run(["--game-dir", str(self.game)], None, "scale = 9\n")
            c.expect(c.rc == 2, f"exit {c.rc}")
        elif what == "no_exe":
            c.run(["--game-dir", str(c.game(skip="SIMEARTH.EXE"))], None)
            c.expect(c.rc == 1 and "[CRASH] report written" in c.text, f"exit {c.rc}")
        elif what == "display":
            c.run(["--game-dir", str(self.game)], None, SIMEARTH_DISPLAY_FAULT="1")
            c.expect(c.rc == 1 and BOOT not in c.text,
                     f"exit {c.rc}: ran on without its window")
            c.expect("[UI] window failed" in c.text, "no reason on the console")
        elif what == "bad_option":
            c.run(["--no-such-option"])     # a typing error belongs on the console
            c.expect(c.rc == 2, f"exit {c.rc}")
        c.expect("page_open" not in c.text, "a page was shown")

    def dismiss(self, c: Case, what: str) -> None:
        args = ["--game-dir", str(self.game)]
        script = {"key": "key:ENTER", "close": "close", "end": "key:TAB"}.get(what)
        if what == "mouse":
            # Close is the last button of a page centred in 640x350.
            c.run(args, "snap:page;close", "scale = 9\n")
            w, h, rgb = read_ppm(c.dir / "work" / "ui_page.ppm")
            script = "click:%d:%d" % close_button(w, h, rgb)
        c.run(args, script, "scale = 9\n")
        c.page("prefs", 2)

    # -- actions ---------------------------------------------------------------

    def action(self, c: Case, what: str) -> None:
        args = ["--game-dir", str(self.game)]
        if what == "copy_and_open":
            c.run(args, "key:COPY;" + BACK * 2 + "key:ENTER;key:ESC", "scale = 9\n")
            c.page("prefs", 2)
            c.expect("action copy result=0" in c.text, "not copied")
            c.expect(f"[ERROR] open_folder {c.dir}" in c.text, "wrong folder")
        elif what == "safe_mode":
            c.run(args, BACK + "key:ENTER", "scale = 9\n")
            c.page("prefs", 0, "safe_mode", boots=1)
            c.expect("[HOST] safe_mode=1" in c.text, "not in safe mode")
            c.expect(c.prefs() == "scale = 9\n", "prefs changed")
        elif what == "safe_mode_keymap":
            c.run(args + ["--keymap", "nowhere.map", "--volume", "40"],
                  BACK + "key:ENTER")
            c.page("keymap", 0, "safe_mode", boots=1)
            c.expect("[HOST] keymap=- entries=0" in c.text, "keymap kept")
            c.expect("volume=40" in c.text, "another option was lost")
        elif what == "reset_display":
            c.run(args, BACK + "key:ENTER",
                  "# mine\nscale = 3\nfullscreen = on\ndisplay_filter = crt\n"
                  "display_aspect = 4:3\ndisplay_scaling = fit\n"
                  "window_state = at=1,2\nvolume = 40\n"
                  "screenshot_format = bmp\n", SIMEARTH_DISPLAY_FAULT="1",
                  SIMEARTH_SCREENSHOT_FORMAT="png")
            c.page("display", 0, "reset_display", boots=1)
            c.expect(c.prefs() == "# mine\nvolume = 40\nscreenshot_format = bmp\n", f"prefs {c.prefs()!r}")
            c.expect("scale=1 fullscreen=0 volume=40" in c.text or
                     "scale=auto fullscreen=0 volume=40" in c.text, "values not reset")
        elif what == "reset_display_locked":
            # Resetting the file would not change a value from the command line.
            c.run(args + ["--scale", "2"], BACK + "key:ENTER", "scale = 3\n",
                  SIMEARTH_DISPLAY_FAULT="1")
            c.page("display", 0, "safe_mode", boots=1)

    def choose(self, c: Case, what: str) -> None:
        empty = c.dir / "empty"
        empty.mkdir()
        key = BACK + "key:ENTER"
        good = {"SIMEARTH_FILE_DIALOG_SCRIPT": f"folder:{self.game}"}
        if what in ("prefs", "cli", "env", "exe"):
            args, prefs, env = [], f"game_dir = {empty}\nvolume = 40\n", dict(good)
            if what == "cli":
                args, prefs = ["--game-dir", str(empty)], ""
            elif what == "env":
                prefs = ""
                env["SIMEARTH_DIR"] = str(empty)
            elif what == "exe":
                prefs = f"game_dir = {self.game}\nexe = {empty / 'other.exe'}\n"
            c.run(args, key, prefs, **env)
            c.page("game-exe-missing", 0, "choose_game_dir", boots=1)
            c.expect(f"game_dir = {self.game}" in c.prefs(), f"prefs {c.prefs()!r}")
            c.expect("exe =" not in c.prefs(), "old exe kept")
        elif what == "launcher":
            # The arguments of the setup program's --play.
            data = c.dir / "data"
            (data / "build" / "game").mkdir(parents=True)
            c.run([f"--game-dir={data / 'build' / 'game'}", f"--data-dir={data}"],
                  key, **good)
            c.page("game-exe-missing", 0, "choose_game_dir", boots=1)
            c.expect("[ERROR] note Setup made this copy" in c.text, "setup not named")
        elif what == "cancel":
            c.run(["--game-dir", str(empty)], key + ";key:ESC",
                  SIMEARTH_FILE_DIALOG_SCRIPT="cancel")
            c.page("game-exe-missing", 1)
            c.expect(c.prefs() == "", "prefs changed")
        elif what == "wrong_folder":
            c.run(["--game-dir", str(empty)], key + ";key:ESC",
                  SIMEARTH_FILE_DIALOG_SCRIPT=f"folder:{c.dir}")
            c.page("game-exe-missing", 1)
            c.expect("action choose_game_dir result=-1" in c.text, "accepted")
            c.expect(c.prefs() == "", "prefs changed")
        elif what == "incomplete":
            game = c.game(skip="SIM.OVL")
            (game / "SHARED.NDX").unlink()
            c.run(["--game-dir", str(empty)], key + ";snap:page;key:ESC",
                  SIMEARTH_FILE_DIALOG_SCRIPT=f"folder:{game}")
            c.page("game-exe-missing", 1)
            c.expect("status Missing there: SIM.OVL, SHARED.NDX" in c.text,
                     "missing files not named")
            c.expect(c.prefs() == "", "prefs changed")
        elif what == "prefs_in_game_dir":
            game = c.game()
            (game / "host.ini").write_text("", encoding="ascii")
            c.run(["--prefs", str(game / "host.ini"), "--game-dir", str(empty)],
                  key + ";key:ESC", SIMEARTH_FILE_DIALOG_SCRIPT=f"folder:{game}")
            c.page("game-exe-missing", 1)
            c.expect((game / "host.ini").read_text() == "", "wrote to the game folder")

    # -- while playing ---------------------------------------------------------

    def playing(self, c: Case, what: str) -> None:
        out = c.dir / "out"
        out.mkdir()
        target = out / "mine.pla"
        env = {"SIMEARTH_WATCHDOG": "20",
               "SIMEARTH_KEY_SCRIPT": saves.keys_script(
                   [(1200, saves.KEY_ENTER), (2400, saves.KEY_ENTER)]),
               "SIMEARTH_MOUSE_SCRIPT": saves.mouse_script(
                   saves.new_planet_mouse() +
                   saves.drag_events(12800, 10, 8, *saves.FILE_SAVE)),
               "SIMEARTH_UI_SCRIPT":
                   "18000:snap:page;18200:press:CTRL+C;18500:key:ESCAPE"}
        code = {"save": "save", "headless": "", "game_dir": "dialog-game-folder",
                "backup": "backup", "no_folder": "save"}[what]
        if what in ("save", "headless"):
            env["SIMEARTH_SAVE_FAULT"] = "full:4096"
        if what == "headless":
            del env["SIMEARTH_UI_SCRIPT"]
        if what == "game_dir":
            target = self.game / "never.pla"
        if what == "no_folder":
            target = out / "missing" / "mine.pla"
        if what == "backup":
            target.write_bytes(b"old")
            (c.dir / "blocked").write_text("a file, not a folder")
            env["SIMEARTH_BACKUP_DIR"] = str(c.dir / "blocked")
        env["SIMEARTH_FILE_DIALOG_SCRIPT"] = f"save:{target}"
        for _ in range(2):
            c.run(["--game-dir", str(self.game)], None, **env)
            # The clicks come at fixed times, so a busy machine can miss the menu.
            if "[DIALOG] save writer entry" in c.text or c.rc != WATCHDOG:
                break           # reached it, or stopped early: a real failure
            print(f"NOTE {c.name}: the script never reached File > Save")
        if code:
            c.page(code, WATCHDOG, boots=1)
            c.expect("action copy result=0" in c.text, "details not copied")
        else:
            c.expect(c.rc == WATCHDOG and "[SAVE] failed" in c.text, f"exit {c.rc}")
            c.expect("page_open" not in c.text, "a page was shown")
        if what == "backup":
            c.expect(target.stat().st_size == saves.SAVE_SIZE, "save did not go on")
        else:
            c.expect(not target.exists(), "a file was left behind")


def read_ppm(path: Path) -> tuple[int, int, bytes]:
    head, size, _, rgb = path.read_bytes().split(b"\n", 3)
    assert head == b"P6"
    w, h = map(int, size.split())
    return w, h, rgb


def close_button(w: int, h: int, rgb: bytes) -> tuple[int, int]:
    """A point in the Close button: just above the lowest long run of one colour
    that is as wide as that button."""
    best = (0, 0, 0)
    for y in range(h - 1, h // 2, -1):
        x = 0
        while x < w:
            px = rgb[(y * w + x) * 3:(y * w + x) * 3 + 3]
            n = 1
            while x + n < w and rgb[(y * w + x + n) * 3:(y * w + x + n) * 3 + 3] == px:
                n += 1
            if 40 <= n <= 90 and n > best[0]:
                best = (n, x + n // 2, y - 6)
            x += n
    return best[1], best[2]


CASES = {
    "startup": ["no_exe", "bad_exe", "no_overlay", "short_resource", "no_config",
                "bad_display_mode", "long_config", "bad_prefs", "long_prefs_line", "bad_env",
                "no_keymap", "bad_data_dir", "display"],
    "quiet": ["bad_prefs", "no_exe", "display", "bad_option"],
    "dismiss": ["key", "mouse", "close", "end"],
    "action": ["copy_and_open", "safe_mode", "safe_mode_keymap", "reset_display",
               "reset_display_locked"],
    "choose": ["prefs", "cli", "env", "exe", "launcher", "cancel", "wrong_folder", "incomplete",
               "prefs_in_game_dir"],
    "playing": ["save", "headless", "game_dir", "backup", "no_folder"],
}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", default=str(ROOT / "build" / (
        "Lovelock.exe" if os.name == "nt" else "Lovelock")))
    ap.add_argument("--game-dir", default=DEFAULT_GAME)
    ap.add_argument("--only", default="", help="run cases whose name contains this")
    ap.add_argument("--jobs", type=int, default=6)
    args = ap.parse_args()
    exe, game = Path(args.exe).resolve(), Path(args.game_dir).resolve()
    if not exe.is_file() or not game.is_dir():
        print(f"missing {exe if not exe.is_file() else game}", file=sys.stderr)
        return 2
    suite = Suite(exe, game)
    before = saves.dir_snapshot(game)
    todo = [(g, n) for g, names in CASES.items() for n in names
            if args.only in f"{g}/{n}"]

    def one(item: tuple[str, str]) -> Case:
        c = Case(suite, "/".join(item))
        try:
            getattr(suite, item[0])(c, item[1])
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
    if saves.dir_snapshot(game) != before:
        print("FAIL the original game folder changed")
        failed += 1
    print(f"error_page_test: {'FAILED' if failed else 'OK'} "
          f"({len(todo) - failed}/{len(todo)} cases)")
    return 1 if failed or not todo else 0


if __name__ == "__main__":
    sys.exit(main())
