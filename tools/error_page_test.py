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
import test_clock
import test_settings  # noqa: F401  (keeps the player's settings out)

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
            keep_prefs: bool = False, on_line=None, **env: str) -> None:
        e = {k: v for k, v in os.environ.items()
             if not k.upper().startswith(("SIMEARTH_", "SDL_", "LOVELOCK_",
                                          "RECOMPLAUNCHER_"))}
        ucrt = Path(r"C:\msys64\ucrt64\bin")
        if ucrt.is_dir():
            e["PATH"] = str(ucrt) + os.pathsep + e.get("PATH", "")
        e.update(test_clock.env())
        e.update(SIMEARTH_HEADLESS="1", SIMEARTH_TRACE="1", SIMEARTH_WATCHDOG="1")
        if script:
            e["SIMEARTH_PREBOOT_SCRIPT"] = script
        e.update(env)
        if not keep_prefs:
            (self.dir / "host.ini").write_text(prefs, encoding="ascii")
        try:
            p = subprocess.Popen(
                [str(self.suite.exe), "--prefs", "host.ini", *args], cwd=self.dir,
                env=e, stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            if on_line:
                # The game waits for nobody here, so call back while it runs.
                lines = []
                for line in p.stdout:
                    lines.append(line)
                    on_line(line)
                p.wait(60)
                self.rc, out = p.returncode, b"".join(lines)
            else:
                out, _ = p.communicate(timeout=60)
                self.rc = p.returncode
        except subprocess.TimeoutExpired as exc:
            p.kill()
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

    def look(self, c: Case, what: str) -> None:
        """The page follows the system's contrast and text size, and the settings
        when those could be read."""
        args, prefs, env = ["--game-dir", str(self.game)], "scale = 9\n", {}
        if what == "system":
            env = {"SIMEARTH_SYSTEM_LOOK": "contrast,large"}
        else:
            args = ["--game-dir", str(c.dir / "nothing")]
            prefs = "ui_contrast = high\nui_text_size = large\n"
        c.run(args, "snap:page;close", prefs, **env)
        w, h, rgb = read_ppm(c.dir / "work" / "ui_page.ppm")
        # The panel's top edge is white and two px high, on black.
        wide = w * 3 // 4
        edges = [y for y in range(h) if b"\xff" * wide * 3 in rgb[y * w * 3:(y + 1) * w * 3]]
        c.expect(len(edges) >= 2 and edges[1] == edges[0] + 1,
                 f"no white border: rows {edges[:4]}")
        x, y = w // 2, edges[0] + 2 if edges else 0
        c.expect(rgb[(y * w + x) * 3:(y * w + x + 1) * 3] == bytes(3), "not on black")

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
                  "palette = high-contrast\ncrt_curvature = 100\nbrightness = -50\n"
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
        elif what == "code_page_folder":
            # Bytes that are text in the system code page and also valid UTF-8.
            game = c.dir / b"\xcd\xa8".decode("mbcs" if os.name == "nt" else "utf-8",
                                              "replace")
            shutil.copytree(self.game, game)
            c.run(["--game-dir", str(empty)], key,
                  SIMEARTH_FILE_DIALOG_SCRIPT=f"folder:{game}")
            c.page("game-exe-missing", 0, "choose_game_dir", boots=1)
        elif what == "foreign_letters":
            game = c.dir / "\u5730\u7403 \u0393"
            shutil.copytree(self.game, game)
            c.run(["--game-dir", str(empty)], key + ";key:ESC",
                  SIMEARTH_FILE_DIALOG_SCRIPT=f"folder:{game}")
            if os.name == "nt":     # the settings file cannot hold it
                c.page("game-exe-missing", 1)
                c.expect("status The folder name has characters" in c.text, "no reason")
                c.expect(c.prefs() == "", "prefs changed")
            else:
                c.page("game-exe-missing", 0, "choose_game_dir", boots=1)
        elif what == "prefs_unknown":
            (c.dir / "file").write_text("x")
            c.run(["--prefs", str(c.dir / "file" / "host.ini"), "--game-dir", str(empty)],
                  key + ";key:ESC", **good)
            c.page("game-exe-missing", 1)
            c.expect("status Could not check the settings file's folder" in c.text,
                     "wrong or no reason")
        elif what == "prefs_in_game_dir":
            game = c.game()
            (game / "host.ini").write_text("", encoding="ascii")
            c.run(["--prefs", str(game / "host.ini"), "--game-dir", str(empty)],
                  key + ";key:ESC", SIMEARTH_FILE_DIALOG_SCRIPT=f"folder:{game}")
            c.page("game-exe-missing", 1)
            c.expect("status The settings file is in that folder" in c.text, "no reason")
            c.expect((game / "host.ini").read_text() == "", "wrote to the game folder")

    # -- while playing ---------------------------------------------------------

    # -- the game's own file list ----------------------------------------------

    def listed(self, c: Case, what: str) -> None:
        """Saves and loads without the system's file window."""
        mine, game = c.dir / "A.PLA", c.game()
        mine.write_bytes(blank_planet(b"MINE"))
        old = mine.read_bytes()
        keys = [(1200, saves.KEY_ENTER), (2400, saves.KEY_ENTER)]
        mouse = saves.new_planet_mouse()
        saving = what.startswith("save_")
        if saving:
            keys += [(16000, "1e61")]       # a
            mouse += saves.drag_events(12800, 10, 8, *saves.FILE_SAVE)
            mouse += saves.click_events(15000, *saves.SAVE_DIALOG_NAME)
            mouse += saves.click_events(17000, *saves.SAVE_DIALOG_SAVE)
        else:
            mouse += saves.drag_events(12800, 10, 8, *FILE_LOAD)
            mouse += saves.click_events(15000, *saves.LOAD_DIALOG_ROW)
            mouse += saves.click_events(16000, *saves.LOAD_DIALOG_LOAD)
        code, cause, fault = {
            "save_online": ("save", "is stored online only", "read-online"),
            "save_released": ("save", "another program, such as a sync program", ""),
            "save_unread": ("save", "Cannot write '%s': " %
                            ("a.pla" if os.name == "nt" else "A.PLA"), "read"),
            "load_refused": ("load", "is stored online only", "read-online"),
            "load_held": ("load", "another program, such as a sync program", ""),
            "load_changed": ("", "", "load-pause"),
            "load_own": ("", "", ""),
        }[what]
        if what == "load_own":
            (game / "A.PLA").write_bytes(blank_planet(b"THEIRS"))
        held = None
        if what in ("load_held", "save_released"):
            if os.name != "nt":
                print(f"SKIP {c.name}: only Windows lets a program lock a file")
                return
            held = hold_open(mine, read=False)
        env = {"SIMEARTH_WATCHDOG": "20",
               "SIMEARTH_FILE_DIALOG_SCRIPT": "guest",
               "SIMEARTH_KEY_SCRIPT": saves.keys_script(keys)}
        if code:
            env["SIMEARTH_UI_SCRIPT"] = \
                "18000:snap:page;18200:press:CTRL+C;18500:key:ESCAPE"
        if code and not saving:             # what does Save Planet do now?
            env["SIMEARTH_WATCHDOG"] = "24"
            mouse += saves.click_events(19000, 308, 188)    # Continue
            mouse += saves.drag_events(20500, 10, 8, *saves.FILE_SAVE)
        env["SIMEARTH_MOUSE_SCRIPT"] = saves.mouse_script(mouse)
        if fault:
            env["SIMEARTH_SAVE_FAULT"] = fault

        def change(line: bytes) -> None:
            """Empty the file after the check, before the game reads."""
            if b"[LOAD] checked" in line:
                mine.write_bytes(b"")

        def let_go(line: bytes) -> None:
            """Unlock after the first of the game's two opens has failed."""
            nonlocal held
            if held and b"[DOS] open" in line and b"mode=2 -> fail" in line:
                release(held)
                held = None

        before = saves.dir_snapshot(game)
        c.run(["--game-dir", str(game)], None,
              on_line={"load_changed": change, "save_released": let_go}.get(what), **env)
        if held:
            release(held)
            c.expect(what != "save_released", "the first open did not fail")
        if code:
            c.page(code, WATCHDOG, boots=1)
            said = re.findall(r"\[ERROR\] cause (.*)", c.text)
            c.expect(any(cause in s for s in said), f"said {said}, wanted {cause!r}")
        else:
            c.expect(c.rc == WATCHDOG and "page_open" not in c.text, f"exit {c.rc}")
        c.expect(saves.dir_snapshot(game) == before, "the game folder changed")
        c.expect(mine.read_bytes() == (b"" if what == "load_changed" else old),
                 "the file changed")
        c.expect(not list(c.dir.glob("*.lvtmp")), "files left behind")
        opened = re.findall(r"\[DOS\] (open|create) '([^']*A\.PLA)' (?:mode=(\d+))?",
                            c.text, re.I)
        data = (c.dir / "work" / "dgroup.bin").read_bytes()
        name = data[0x6B5E:0x6B5E + 22].split(b"\0")[0]     # from the last file read
        c.expect(data[0xABE] != 0, "no planet is running")
        if saving:
            c.expect({o[0] for o in opened} == {"open", "create"}, f"DOS calls {opened}")
        elif code:
            c.expect(len(opened) == 1, f"DOS calls {opened}")
            c.expect(name != b"MINE", "the refused planet is running")
            now = re.findall(r"\[DIALOG\] save writer entry arg=1 default='(.*)'", c.text)
            c.expect(now == [""], f"Save Planet would write to {now}")
        else:
            c.expect(name == b"MINE", f"planet {name} is running")

    # -- the Save folder setting -----------------------------------------------

    def save_dir(self, c: Case, what: str) -> None:
        """Planets go to the Save folder and everything else stays (issue #74)."""
        mine, away, own, game = c.dir / "mine", c.dir / "away", c.dir / "data", c.game()
        mine.mkdir()
        keys = [(1200, saves.KEY_ENTER), (2400, saves.KEY_ENTER)]
        mouse = saves.new_planet_mouse()
        lost = what in ("offline", "linked", "load_offline")
        loads = what in ("load", "load_offline")
        if loads:
            (mine / "A.PLA").write_bytes(blank_planet(b"MINE"))
            (c.dir / "A.PLA").write_bytes(blank_planet(b"CURRENT"))
            mouse += saves.drag_events(12800, 10, 8, *FILE_LOAD)
            mouse += saves.click_events(15000, *saves.LOAD_DIALOG_ROW)
            mouse += saves.click_events(16000, *saves.LOAD_DIALOG_LOAD)
        else:
            keys += [(16000, "1e61")]       # a
            mouse += saves.drag_events(12800, 10, 8, *saves.FILE_SAVE)
            mouse += saves.click_events(15000, *saves.SAVE_DIALOG_NAME)
            mouse += saves.click_events(17000, *saves.SAVE_DIALOG_SAVE)
        env = {"SIMEARTH_WATCHDOG": "22", "SIMEARTH_FILE_DIALOG_SCRIPT": "guest",
               "SIMEARTH_KEY_SCRIPT": saves.keys_script(keys),
               "SIMEARTH_MOUSE_SCRIPT": saves.mouse_script(mouse)}
        if lost:
            env["SIMEARTH_UI_SCRIPT"] = "19000:snap:page;19500:key:ESCAPE"
        elif not loads:
            env["SIMEARTH_UI_SCRIPT"] = "12300:press:CTRL+1;12500:shot:save"
        args, prefs = ["--game-dir", str(game)], f"save_dir = {mine}\n"
        if what == "start_linked":
            mine.rmdir()
            (game / "saves").mkdir()
            link_folder(mine, game / "saves")
        elif what == "chosen":          # over an old save, in the system's window
            (mine / "old.pla").write_bytes(b"old")
            env["SIMEARTH_FILE_DIALOG_SCRIPT"] = f"save:{mine / 'old.pla'}"
        elif what == "data_dir":
            args += ["--data-dir", str(c.dir / "all")]
            own = c.dir / "all"
        elif what == "upgrade":         # 0.7.0 had the quick-saves in there
            (mine / "work" / "quick").mkdir(parents=True)
            (mine / "work" / "quick" / "slot_2.pla").write_bytes(blank_planet(b"TWO"))
        elif what == "first_use":       # so far they were in the start folder
            (c.dir / "work" / "quick").mkdir(parents=True)
            (c.dir / "work" / "quick" / "slot_2.pla").write_bytes(blank_planet(b"TWO"))
        moved = False

        def pull(line: bytes) -> None:
            """Take the folder away when the game opens its file window."""
            nonlocal moved
            wanted = b"[DOS] find first" if loads else b"[DIALOG] save writer entry"
            if lost and not moved and wanted in line and (not loads or b"-> 1" in line):
                moved = True
                mine.rename(away)
                if what == "linked":
                    link_folder(mine, game)

        before = saves.dir_snapshot(game)
        c.run(args, ESC if what == "start_linked" else None, prefs, on_line=pull, **env)
        c.expect(saves.dir_snapshot(game) == before, "the game folder changed")
        c.expect(c.prefs() == prefs, "prefs changed")
        if what == "start_linked":
            c.page("save-folder", 2)
            c.expect("it is in the game folder" in c.text, "wrong reason")
            return
        c.expect(c.rc == WATCHDOG, f"exit {c.rc}")
        c.expect((own / "logs" / "lovelock.log").is_file(), "no log")
        data = (own / "work" / "dgroup.bin").read_bytes()
        c.expect(data[0xABE] != 0, "no planet is running")
        name = data[0x6B5E:0x6B5E + 22].split(b"\0")[0]
        beside = {p.name for p in c.dir.iterdir()} - {
            "mine", "away", "data", "all", "game", "host.ini", "host.recents.txt",
            "run.log", "work"}
        c.expect(beside == ({"A.PLA"} if loads else set()), f"files beside: {beside}")
        c.expect(what == "first_use" or not (c.dir / "work").exists(), "a work folder in the start folder")
        if lost:
            c.expect(moved, "the folder was not taken away")
            c.expect(what == "linked" or not mine.exists(), "the folder was made again")
            c.expect({p.name for p in away.iterdir()} == ({"A.PLA"} if loads else set()),
                     "files in the lost folder")
        if what == "load_offline":      # the game says that the file is not there
            c.expect(name != b"MINE" and name != b"CURRENT", f"planet {name} was loaded")
        elif lost:
            c.page("save", WATCHDOG, boots=1)
            said = " ".join(re.findall(r"\[ERROR\] cause (.*)", c.text))
            c.expect(("is not available" if what == "offline" else
                      "in your original game folder") in said, f"said {said}")
        elif what == "load":
            c.expect(name == b"MINE", f"planet {name} was loaded")
            c.expect([p.name for p in mine.iterdir()] == ["A.PLA"], "files were added")
        else:
            where = own if what == "data_dir" else mine
            got = {p.name.lower(): p.stat().st_size for p in where.iterdir() if p.is_file()
                   and p.name != "host.ini"}
            want = "old.pla" if what == "chosen" else "a.pla"
            c.expect(got == {want: saves.SAVE_SIZE}, f"in the save folder: {got}")
            c.expect(what == "data_dir" or not (mine / "logs").exists(), "logs moved")
            c.expect(what == "upgrade" or not (mine / "work").exists(), "work moved")
            work = own / "work"
            c.expect((work / "quick" / "slot_1.pla").is_file(), "no quick-save")
            c.expect(len(list(work.glob("screenshot_*"))) == 1, "no screenshot")
            c.expect(len(list(work.glob("backups/*.pla"))) == (what == "chosen"),
                     "wrong number of backups")
            if what == "data_dir":
                c.expect(not list(mine.iterdir()), "the setting won over --data-dir")
            if what in ("upgrade", "first_use"):
                two = work / "quick" / "slot_2.pla"
                c.expect(two.is_file() and two.read_bytes() == blank_planet(b"TWO"),
                         "the old quick-save did not come along")
                two.unlink()
                c.run(args, None, prefs)
                c.expect(not two.exists(), "copied again")

    def playing(self, c: Case, what: str) -> None:
        out = c.dir / "out"
        out.mkdir()
        target = out / "\u5730\u7403.pla"       # no single code page has all names
        keys = [(1200, saves.KEY_ENTER), (2400, saves.KEY_ENTER)]
        mouse = saves.new_planet_mouse()
        if what == "snapshot":
            mouse += saves.drag_events(12800, 10, 8, 50, 97)    # File > Snapshot
            mouse += saves.click_events(14400, 280, 166)        # one PCX file
        else:
            mouse += saves.drag_events(12800, 10, 8, *saves.FILE_SAVE)
        if what == "linked":            # typed into the game's own file list
            keys += [(16000, "1e61")]       # a
            mouse += saves.click_events(15000, *saves.SAVE_DIALOG_NAME)
            mouse += saves.click_events(17000, *saves.SAVE_DIALOG_SAVE)
        copy = out / "\u5730\u7403 (conflicted copy 2024-03-01 093612).pla"
        loads = what.startswith("load_")
        if loads:
            mouse = mouse[:-len(saves.drag_events(0, 0, 0, 0, 0))]
            mouse += saves.drag_events(12800, 10, 8, *FILE_LOAD)
        env = {"SIMEARTH_WATCHDOG": "20",
               "SIMEARTH_KEY_SCRIPT": saves.keys_script(keys),
               "SIMEARTH_MOUSE_SCRIPT": saves.mouse_script(mouse),
               "SIMEARTH_UI_SCRIPT":
                   "18000:snap:page;18200:press:CTRL+C;18500:key:ESCAPE"}
        code = {"save": "save", "headless": "", "game_dir": "dialog-game-folder",
                "backup": "backup", "no_folder": "save", "linked": "save",
                "backup_refused": "backup", "backup_disk_full": "backup",
                "dialog_failed": "dialog", "dialog_name": "dialog", "snapshot": "snapshot",
                "held": "save", "copy": "sync-copy", "replace_online": "save",
                "backup_unread": "backup", "load_copy": "sync-copy"
                }.get(what, "load")
        # What the player reads, beyond the title that goes with the code.
        cause = {"save": "\u5730\u7403.pla': short write",
                 "game_dir": "is in your original game folder",
                 "backup": "No backup of '\u5730\u7403.pla': cannot use",
                 "no_folder": f"the folder '{out / 'missing'}' is not available",
                 "replace_online": "could not be backed up, so it was kept",
                 "backup_unread": "cannot read it",
                 "held": "another program, such as a sync program, is using the file",
                 "copy": f"there is '{copy.name}'",
                 "load_copy": "looks like a second version of '\u5730\u7403.pla'",
                 "load_cut": "This save is incomplete",
                 "load_online": "is stored online only and could not be downloaded",
                 "load_unread": "Cannot load",
                 "load_no_folder": f"the folder '{out / 'missing'}' is not available",
                 "load_held": "another program, such as a sync program, is using the file", "linked": "in your original game folder",
                 "backup_refused": "in your original game folder",
                 "backup_disk_full": "cannot write to",
                 "dialog_failed": "scripted dialog error",
                 "dialog_name": "cannot use 'xxx",
                 "snapshot": "Cannot write 'snap1.pcx'"}.get(what, "")
        game = self.game
        if what in ("linked", "backup_refused"):
            game = c.game()
        if what in ("save", "headless"):
            env["SIMEARTH_SAVE_FAULT"] = "full:4096"
        if what == "headless":
            del env["SIMEARTH_UI_SCRIPT"]
        if what == "game_dir":
            target = self.game / "never.pla"
        if what == "no_folder":
            target = out / "missing" / "mine.pla"
        if what.startswith("backup"):
            target.write_bytes(b"old")
        if what == "backup_refused":
            env["SIMEARTH_BACKUP_DIR"] = str(game / "backups")
        if what == "replace_online":
            target.write_bytes(b"old" * 9)
            env["SIMEARTH_SAVE_FAULT"] = "read-online"
        if what == "backup_unread":
            env["SIMEARTH_SAVE_FAULT"] = "read"
        if what == "backup_disk_full":
            env["SIMEARTH_SAVE_FAULT"] = "backup"
        if what == "linked":
            # The game names only files in the current folder, so a link has to be
            # the save itself.
            (game / "old.pla").write_bytes(b"old")
            try:
                (c.dir / "a.pla").symlink_to(game / "old.pla")
            except OSError:
                print(f"SKIP {c.name}: Windows needs Developer Mode for file links")
                return
            target = game / "a.pla"
        if what == "snapshot":
            (c.dir / "snap1.pcx").mkdir()       # nothing can be written there
        if what == "backup":
            (c.dir / "blocked").write_text("a file, not a folder")
            env["SIMEARTH_BACKUP_DIR"] = str(c.dir / "blocked")
        env["SIMEARTH_FILE_DIALOG_SCRIPT"] = {
            "linked": "guest", "dialog_failed": "error",
            "dialog_name": "save:" + "x" * 4085}.get(what, f"save:{target}")
        held = None
        if what in ("copy", "held", "load_held"):
            (copy if what == "copy" else target).write_bytes(b"old" * 9)
        if what in ("load_copy", "load_cut", "load_online", "load_unread"):
            target = copy if what == "load_copy" else target
            (out / "\u5730\u7403.pla").write_bytes(b"old" * 9)
            if what != "load_cut":
                target.write_bytes(blank_planet())
            fault = {"load_online": "read-online", "load_unread": "read"}.get(what)
            if fault:
                env["SIMEARTH_SAVE_FAULT"] = fault
        if what == "load_no_folder":
            target = out / "missing" / "mine.pla"
        if what in ("held", "load_held"):
            if os.name != "nt":
                print(f"SKIP {c.name}: only Windows lets a program lock a file")
                return
            held = hold_open(target, read=what == "held")
        if loads:
            env["SIMEARTH_FILE_DIALOG_SCRIPT"] = f"open:{target}"
        files = saves.dir_snapshot(out) if not held else {}
        before = saves.dir_snapshot(game)
        reached = "[DOS] create" if what == "snapshot" else \
            "[DIALOG] load chosen" if loads else "[DIALOG] save writer entry"
        for _ in range(2):
            c.run(["--game-dir", str(game)], None, **env)
            # The clicks come at fixed times, so a busy machine can miss the menu.
            if reached in c.text or c.rc != WATCHDOG:
                break           # reached it, or stopped early: a real failure
            print(f"NOTE {c.name}: the script never reached File > Save")
        if held:
            release(held)
        if code:
            c.page(code, WATCHDOG, boots=1)
            c.expect("action copy result=0" in c.text, "details not copied")
            said = re.findall(r"\[ERROR\] cause (.*)", c.text)
            c.expect(any(cause in s for s in said), f"said {said}, wanted {cause!r}")
        else:
            c.expect(c.rc == WATCHDOG and "[SAVE] failed" in c.text, f"exit {c.rc}")
            c.expect("page_open" not in c.text, "a page was shown")
        c.expect(saves.dir_snapshot(game) == before, "the game folder changed")
        if loads:       # nothing on the disk changed, and a planet is running
            c.expect(held or saves.dir_snapshot(out) == files, "a save changed")
            data = (c.dir / "work" / "dgroup.bin").read_bytes()
            c.expect(data[0xABE] != 0, "the running planet is gone")
        elif what == "copy":
            c.expect(target.stat().st_size == saves.SAVE_SIZE, "not saved")
            c.expect(copy.read_bytes() == b"old" * 9, "the other version changed")
        elif what in ("held", "replace_online"):
            c.expect(target.read_bytes() == b"old" * 9, "the old save changed")
            c.expect([p.name for p in out.iterdir()] == [target.name], "files left behind")
        elif what.startswith("backup"):
            c.expect(target.stat().st_size == saves.SAVE_SIZE, "save did not go on")
        else:
            c.expect(not target.exists(), "a file was left behind")


FILE_LOAD = (50, 42)


def blank_planet(name: bytes = b"") -> bytes:
    """The smallest thing the game loads: a timescale, a signature and zeros."""
    data = bytearray(saves.SAVE_SIZE)
    data[2:2 + len(name)] = name
    data[0x41:0x49] = b"CITYMCRP"
    data[39156:39158] = (1).to_bytes(2, "little")
    data[39810:39812] = (4).to_bytes(2, "little")
    return bytes(data)


def hold_open(path: Path, read: bool):
    """Open a file as a sync program does: others may read and write it, or
    nothing at all, but not replace it."""
    import ctypes
    from ctypes import wintypes
    create = ctypes.WinDLL("kernel32", use_last_error=True).CreateFileW
    create.restype = wintypes.HANDLE
    h = create(str(path), 0x80000000, 3 if read else 0, None, 3, 0, None)
    assert h != wintypes.HANDLE(-1).value, ctypes.get_last_error()
    return h


def link_folder(link: Path, target: Path) -> None:
    if os.name == "nt":
        import _winapi
        _winapi.CreateJunction(str(target), str(link))
    else:
        link.symlink_to(target, target_is_directory=True)


def release(handle) -> None:
    import ctypes
    from ctypes import wintypes
    ctypes.WinDLL("kernel32").CloseHandle(wintypes.HANDLE(handle))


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
    "look": ["system", "prefs"],
    "action": ["copy_and_open", "safe_mode", "safe_mode_keymap", "reset_display",
               "reset_display_locked"],
    "choose": ["prefs", "cli", "env", "exe", "launcher", "cancel", "wrong_folder", "incomplete",
               "prefs_in_game_dir", "prefs_unknown", "code_page_folder",
               "foreign_letters"],
    "listed": ["save_online", "save_released",
               "save_unread", "load_refused", "load_held", "load_changed",
               "load_own"],
    "save_dir": ["save", "chosen", "load", "offline", "load_offline", "linked",
                 "start_linked", "data_dir", "upgrade", "first_use"],
    "playing": ["replace_online", "backup_unread", "save", "headless", "game_dir", "backup", "no_folder", "linked",
                "backup_refused", "backup_disk_full", "dialog_failed", "dialog_name", "held", "copy",
                "load_copy", "load_cut", "load_online", "load_unread", "load_no_folder",
                "load_held", "snapshot"],
}


def main() -> int:
    sys.stdout.reconfigure(errors="replace")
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
