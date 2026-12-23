#!/usr/bin/env python3
"""Boot tests for --safe-mode and the saved-settings reset (issue #26).

Each case runs the game headlessly in its own folder under work/safe_mode_test/.
They check that prefs which stop a normal start do not stop safe mode, that the
prefs file keeps every byte until a reset is saved, what Restart game does
before and after that, and that the game folder is never written.

    py -3.14 tools/safe_mode_test.py
    py -3.14 tools/safe_mode_test.py --exe build\\sdl\\Lovelock.exe

The game-free parts are in tools/host_tests/host_settings_test.c and
settings_tabs_test.c.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

import test_clock
import test_settings  # noqa: F401  (keeps the player's settings out)

ROOT = Path(__file__).resolve().parent.parent
if str(ROOT / "tools") not in sys.path:
    sys.path.insert(0, str(ROOT / "tools"))
import overlay_rows  # noqa: E402

WORK = ROOT / "work" / "safe_mode_test"
DEFAULT_GAME = os.environ.get(
    "SIMEARTH_DIR",
    r"C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth")
BOOT = "booting recompiled SimEarth"
NEUTRAL = "scale=1 fullscreen=0 volume=100 mute=0 save_backups=1"
WATCHDOG = 3        # exit code of a run that was still going

# Ctrl+F9, then the bottom rows: Reset this tab, Reset all, Restart, Close.
RESET_ALL = "300:press:CTRL+F9;340:key:END;370:key:UP;400:key:UP;430:key:ENTER;"
RESET_TAB = "300:press:CTRL+F9;340:key:END;360:key:UP;380:key:UP;400:key:UP;430:key:ENTER;"
SAVE = "460:key:RIGHT;490:key:ENTER;"
SESSION = "460:key:LEFT;490:key:ENTER;"
CANCEL = "490:key:ENTER;"
RESTART = "560:key:END;590:key:UP;620:key:ENTER;650:key:RIGHT;680:key:ENTER"


class Run:
    def __init__(self, rc: int | None, text: str, folder: Path):
        self.rc, self.text, self.folder = rc, text, folder

    @property
    def boots(self) -> int:
        return self.text.count(BOOT)


class Suite:
    def __init__(self, exe: Path, game: Path, verbose: bool):
        self.exe, self.game, self.verbose = exe, game, verbose
        self.cases = self.failed = 0
        self.fails: list[str] = []

    def run(self, name: str, args: list[str], *, prefs: bytes | None = None,
            prefs_name: str = "host.ini", script: str | None = None,
            env: dict[str, str] | None = None, game_arg: bool = True) -> Run:
        d = WORK / name
        shutil.rmtree(d, ignore_errors=True)
        d.mkdir(parents=True)
        if prefs is not None:
            (d / prefs_name).write_bytes(prefs)
        return self.start(d, args, prefs_name, script, env, game_arg)

    def start(self, d: Path, args: list[str], prefs_name: str = "host.ini",
              script: str | None = None, env: dict[str, str] | None = None,
              game_arg: bool = True) -> Run:
        e = {k: v for k, v in os.environ.items()
             if not k.upper().startswith(("SIMEARTH_", "SDL_", "LOVELOCK_",
                                          "RECOMPLAUNCHER_"))}
        ucrt = Path(r"C:\msys64\ucrt64\bin")
        if ucrt.is_dir():
            e["PATH"] = str(ucrt) + os.pathsep + e.get("PATH", "")
        e.update(SIMEARTH_HEADLESS="1", SIMEARTH_TRACE="1", SIMEARTH_WATCHDOG="1",
                 **test_clock.env())
        if script:
            e["SIMEARTH_UI_SCRIPT"] = script
        e.update(env or {})
        cmd = [str(self.exe)]
        if prefs_name:
            cmd += ["--prefs", prefs_name]
        else:
            e["SIMEARTH_PREFS"] = ""
        if game_arg:
            cmd += ["--game-dir", str(self.game)]
        try:
            p = subprocess.run(cmd + args, cwd=d, env=e, timeout=40,
                               stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT)
            rc, out = p.returncode, p.stdout
        except subprocess.TimeoutExpired as exc:
            rc, out = None, exc.stdout or b""
        text = out.decode("utf-8", "replace")
        if self.verbose:
            for ln in text.splitlines():
                if ln.startswith(("[UI]", "[HOST]", "safe mode", "error", BOOT)):
                    print("   ", ln)
        return Run(rc, text, d)

    def expect(self, cond: bool, what: str) -> None:
        if not cond:
            self.fails.append(what)

    def has(self, r: Run, *needles: str) -> None:
        for n in needles:
            self.expect(n in r.text, f"missing {n!r}")

    def done(self, name: str) -> None:
        self.cases += 1
        print(f"{'FAIL' if self.fails else 'PASS'} {name}")
        for f in self.fails:
            print(f"  - {f}")
        self.failed += bool(self.fails)
        self.fails = []

    # -- cases ----------------------------------------------------------------

    def bad_prefs(self) -> None:
        """Stops a normal start with exit 2; safe mode boots and keeps the file."""
        bodies = {
            "unknown_key": b"colour = red\n",
            "bad_value": b"fullscreen = on\nscale = 9\nvolume = loud\n",
            "bad_enhance": b"enhance = nope\n",
            "missing_keymap": b"keymap = nowhere.map\n",
            "no_equals": b"# ok\nscale\n",
            "long_line": b"scale = 3\n" + b"x" * 5000 + b"\nfullscreen = on\n",
            "utf16": "scale = 3\r\nfullscreen = on\r\n".encode("utf-16"),
            "binary": bytes(range(256)) * 40,
        }
        for name, body in bodies.items():
            r = self.run(f"{name}_normal", [], prefs=body)
            self.expect(r.rc == 2 and not r.boots, f"normal start: exit {r.rc}, "
                        f"{r.boots} boots, wanted exit 2 before booting")
            self.expect("safe mode:" not in r.text, "normal start mentions safe mode")
            s = self.run(f"{name}_safe", ["--safe-mode"], prefs=body)
            self.expect(s.rc == WATCHDOG and s.boots == 1, f"safe start: exit {s.rc}")
            self.has(s, NEUTRAL, "[HOST] safe_mode=1", "[HOST] keymap=- entries=0",
                     "[HOST] sound=auto")
            self.expect((s.folder / "host.ini").read_bytes() == body,
                        "safe mode changed the prefs file")
            self.done(f"bad_prefs/{name}")

    def unreadable(self) -> None:
        """A folder in place of the file cannot be opened on any system."""
        d = WORK / "unreadable"
        shutil.rmtree(d, ignore_errors=True)
        (d / "host.ini").mkdir(parents=True)
        r = self.start(d, [])
        self.expect(r.rc == 2 and not r.boots, f"normal start: exit {r.rc}")
        r = self.start(d, ["--safe-mode"], script=RESET_ALL + SAVE + RESTART)
        self.expect(r.rc == 0 and r.boots == 2, f"exit {r.rc}, {r.boots} boots")
        self.has(r, NEUTRAL, "[UI] error repair: cannot ")
        # The reset was not saved, so a normal start would fail again.
        self.expect(r.text.count("[HOST] safe_mode=1") == 2,
                    "restart left safe mode after a failed reset")
        self.done("unreadable")

    def read_only(self) -> None:
        """A good file that cannot be written has nothing to repair, but its
        values would come back."""
        body = b"scale = 3\nvolume = 9\n"
        d = WORK / "read_only"
        ini = d / "host.ini"
        if ini.exists():
            ini.chmod(0o600)
        shutil.rmtree(d, ignore_errors=True)
        d.mkdir(parents=True)
        ini.write_bytes(body)
        ini.chmod(0o400)
        try:
            r = self.start(d, ["--safe-mode"], script=RESET_ALL + SAVE + RESTART)
        finally:
            ini.chmod(0o600)
        self.expect(r.rc == 0 and r.boots == 2, f"exit {r.rc}, {r.boots} boots")
        self.has(r, "[UI] safe_mode_kept unsaved=2")
        self.expect(r.text.count("[HOST] safe_mode=1") == 2,
                    "restart left safe mode although nothing was saved")
        self.expect(ini.read_bytes() == body, "prefs changed")
        self.expect(sorted(p.name for p in d.iterdir()) == ["host.ini", "work"],
                    "stray files were left")
        self.done("read_only")

    def failed_write(self) -> None:
        """A full disk keeps the file; a crash leaves nothing after a later start."""
        body = b"scale = 3\nvolume = 9\ncolour = red\n"
        r = self.run("failed_write", ["--safe-mode"], prefs=body,
                     script=RESET_ALL + SAVE + RESTART,
                     env={"SIMEARTH_PREFS_FAULT": "write"})
        self.expect(r.rc == 0 and r.text.count("[HOST] safe_mode=1") == 2,
                    "restart left safe mode after a failed write")
        self.expect((r.folder / "host.ini").read_bytes() == body, "prefs changed")
        self.expect(not list(r.folder.glob("*.lvtmp")), "a temporary file was left")

        d = WORK / "crashed_write"
        shutil.rmtree(d, ignore_errors=True)
        (d / "prefs").mkdir(parents=True)
        gone = subprocess.Popen([sys.executable, "-c", ""])
        gone.wait()
        left = d / "prefs" / f"host.ini.{gone.pid}-1.lvtmp"
        left.write_bytes(b"scale")
        two_days_ago = time.time() - 2 * 86400      # younger ones are kept
        os.utime(left, (two_days_ago, two_days_ago))
        r = self.start(d, [], "prefs/host.ini")
        self.expect(r.rc == WATCHDOG, f"exit {r.rc}")
        self.expect([p.name for p in (d / "prefs").iterdir()] == ["host.ini"],
                    "the leftover temporary file is still there")
        self.done("failed_write")

    def no_prefs(self) -> None:
        """An empty path turns the prefs file off, so nothing can come back."""
        r = self.run("no_prefs", ["--safe-mode"], prefs_name="",
                     script=RESET_ALL + SAVE + RESTART)
        self.expect(r.rc == 0 and r.boots == 2, f"exit {r.rc}, {r.boots} boots")
        self.expect(r.text.count("[HOST] safe_mode=1") == 1,
                    "restart stayed in safe mode")
        self.expect([p.name for p in r.folder.iterdir()] == ["work"],
                    "a file was created")
        self.done("no_prefs")

    def valid_prefs(self) -> None:
        """Good but unwanted settings, from the file and the environment."""
        body = (b"fullscreen = on\nscale = 3\nvolume = 5\nmute = on\nsound = pc\n"
                b"enhance = guest-trace\nsave_backups = off\n")
        r = self.run("ignored", ["--safe-mode"], prefs=body, env={
            "SIMEARTH_VOLUME": "7", "SIMEARTH_SAVE_BACKUPS": "0",
            "SIMEARTH_KEYMAP": "nowhere.map", "SIMEARTH_ENHANCE": "nope",
            "SIMEARTH_SOUND": "bad"})
        self.expect(r.rc == WATCHDOG and r.boots == 1, f"exit {r.rc}")
        self.has(r, NEUTRAL, "[HOST] sound=auto", "prefs_problems=0")
        self.expect("[ENH]" not in r.text, "an enhancement is on")
        self.done("prefs_and_env_ignored")

        r = self.run("cli_wins", ["--scale", "2", "--safe-mode", "--volume=30"],
                     prefs=body)
        self.expect(r.rc == WATCHDOG, f"exit {r.rc}")
        self.has(r, "scale=2 fullscreen=0 volume=30 mute=0")
        self.done("command_line_still_applies")

        r = self.run("normal", [], prefs=b"scale = 3\nvolume = 5\n")
        self.expect(r.rc == WATCHDOG, f"exit {r.rc}")
        self.has(r, "scale=3 fullscreen=0 volume=5 mute=unset save_backups=unset")
        self.expect("safe mode:" not in r.text and "safe_mode=" not in r.text,
                    "a normal start mentions safe mode")
        self.done("normal_start_unchanged")

    def game_files(self) -> None:
        body = b"game_dir = " + str(self.game).encode() + b"\nscale = 9\n"
        r = self.run("game_dir", ["--safe-mode"], prefs=body, game_arg=False)
        self.expect(r.rc == WATCHDOG and r.boots == 1, f"exit {r.rc}")
        self.done("saved_game_dir_is_used")

        r = self.run("exe", ["--safe-mode"],
                     prefs=b"exe = nowhere.exe\n")
        self.expect(r.rc == 1 and not r.boots and "nowhere.exe" in r.text,
                    f"a saved exe is used too: exit {r.rc}")
        r = self.run("exe_cli", ["--safe-mode", "--exe",
                                 str(self.game / "SIMEARTH.EXE")],
                     prefs=b"exe = nowhere.exe\n")
        self.expect(r.rc == WATCHDOG, f"--exe overrides it: exit {r.rc}")
        self.done("saved_exe_is_used")

        r = self.run("bad_cli", ["--safe-mode", "--volume", "999"])
        self.expect(r.rc == 2 and "invalid --volume" in r.text, f"exit {r.rc}")
        r = self.run("flag_value", ["--safe-mode=1"])
        self.expect(r.rc == 2 and "unknown option" in r.text, f"exit {r.rc}")
        self.done("command_line_errors_kept")

        r = self.run("no_file", ["--safe-mode"])
        self.expect(r.rc == WATCHDOG, f"exit {r.rc}")
        self.expect(not (r.folder / "host.ini").exists(),
                    "safe mode generated a prefs file")
        self.done("missing_prefs_not_created")

    def session_only(self) -> None:
        body = b"# mine\nscale = 3\nvolume = 9\ncolour = red\n"
        # Change Scale, reset without saving, restart: still safe mode.
        script = ("300:press:CTRL+F9;320:key:RIGHT;" + RESET_ALL.split(";", 1)[1] +
                  SESSION + RESTART)
        r = self.run("session", ["--safe-mode"], prefs=body, script=script)
        self.expect(r.rc == 0 and r.boots == 2, f"exit {r.rc}, {r.boots} boots")
        self.has(r, "[UI] set scale=2 source=session mode=live",
                 "[UI] reset id=scale value=auto mode=session",
                 "[UI] reset_session scope=all")
        self.expect(r.text.count("[HOST] safe_mode=1") == 2,
                    "restart left safe mode without a saved reset")
        self.expect((r.folder / "host.ini").read_bytes() == body, "prefs changed")
        self.done("session_changes_not_saved")

        r = self.run("cancel", ["--safe-mode"], prefs=body,
                     script=RESET_ALL + CANCEL + RESTART)
        self.has(r, "[UI] reset_cancelled")
        self.expect(r.rc == 0 and r.text.count("[HOST] safe_mode=1") == 2,
                    "restart left safe mode after Cancel")
        self.expect((r.folder / "host.ini").read_bytes() == body, "prefs changed")
        self.done("cancelled_reset_not_saved")

    def shortcuts(self) -> None:
        """The shortcuts file is not read, and a change is not written to it."""
        keys = ["press:F5", "press:F11", "press:CTRL+F9", "press:TAB", "press:TAB",
                "press:END", *["press:UP"] * overlay_rows.ups_from_end("SHORTCUTS"),
                "press:ENTER", *["press:DOWN"] * overlay_rows.shortcut_downs("fullscreen"),
                "press:ENTER", "press:CTRL+F5", "press:ESC", "press:ESC", "press:CTRL+F5"]
        script = ";".join(f"{300 + 60 * i}:{k}" for i, k in enumerate(keys))
        body = b"version = 1\nprofile = default\n\n[default]\nfullscreen = F5\n"
        for name, old in (("custom", body), ("broken", b"nonsense\n"), ("none", None)):
            d = WORK / f"shortcuts_{name}"
            shutil.rmtree(d, ignore_errors=True)
            d.mkdir(parents=True)
            (d / "host.ini").write_bytes(b"scale = 3\n")
            file = d / "host.shortcuts.ini"
            if old is not None:
                file.write_bytes(old)
            r = self.start(d, ["--safe-mode"], script=script,
                           env={"SIMEARTH_WATCHDOG": "3"})
            self.expect(r.rc == WATCHDOG, f"{name}: exit {r.rc}")
            ids = re.findall(r"\[HOST\] action id=(\w+)", r.text)
            self.expect(ids == ["fullscreen", "settings", "fullscreen"],
                        f"{name}: host actions {ids}")
            self.expect("[HOST] shortcuts:" not in r.text,
                        f"{name}: the file was read")
            self.expect((file.read_bytes() if file.exists() else None) == old,
                        f"{name}: the file changed")
            self.expect(sorted(p.name for p in d.glob("host*")) ==
                        ["host.ini"] + ["host.shortcuts.ini"] * (old is not None),
                        f"{name}: extra files")
        self.done("shortcuts_file_not_touched")

    def saved_reset(self) -> None:
        # The prefs file is called --safe-mode: a restart drops the option and
        # keeps the value.
        body = b"# mine\nscale = 9\nvolume = 9\ncolour = red\nmute = on\n"
        r = self.run("save_all", ["--safe-mode"], prefs=body,
                     prefs_name="--safe-mode", script=RESET_ALL + SAVE + RESTART)
        self.expect(r.rc == 0 and r.boots == 2, f"exit {r.rc}, {r.boots} boots")
        self.has(r, "[UI] safe_mode_done repaired=1", NEUTRAL,
                 "scale=auto fullscreen=0 volume=unset mute=unset save_backups=unset")
        self.expect(r.text.count("[HOST] safe_mode=1") == 1,
                    "restart stayed in safe mode after a saved reset")
        got = (r.folder / "--safe-mode").read_bytes()
        self.expect(got == b"# mine\n# disabled by safe mode: colour = red\n",
                    f"prefs are {got!r}")
        self.done("saved_reset_leaves_safe_mode")

        # Only the Display tab: other values stay, broken lines are disabled.
        body = (b"fullscreen = on\nvolume = loud\nkeymap = nowhere.map\n"
                b"save_backups = off\n")
        r = self.run("save_tab", ["--safe-mode"], prefs=body,
                     script=RESET_TAB + SAVE + RESTART)
        self.expect(r.rc == 0 and r.boots == 2, f"exit {r.rc}, {r.boots} boots")
        self.has(r, "[UI] reset scope=display", "[UI] safe_mode_done repaired=2",
                 "scale=auto fullscreen=0 volume=unset mute=unset save_backups=0")
        got = (r.folder / "host.ini").read_bytes()
        self.expect(got == b"# disabled by safe mode: volume = loud\n"
                           b"# disabled by safe mode: keymap = nowhere.map\n"
                           b"save_backups = off\n", f"prefs are {got!r}")
        self.done("saved_tab_reset_keeps_the_rest")

    def normal_session_reset(self) -> None:
        body = b"scale = 3\nvolume = 9\nsound = config\n"
        r = self.run("normal_session", [], prefs=body,
                     script=RESET_ALL + SESSION + RESTART)
        self.expect(r.rc == 0 and r.boots == 2, f"exit {r.rc}, {r.boots} boots")
        self.has(r, "[UI] apply id=volume value=100",
                 "[UI] reset_session scope=all changed=2 waiting=1 failed=0")
        self.expect(r.text.count("scale=3 fullscreen=0 volume=9") == 2,
                    "the restarted game lost the saved settings")
        self.expect((r.folder / "host.ini").read_bytes() == body, "prefs changed")
        self.done("normal_mode_reset_without_saving")


    def restart_with_spaces(self) -> None:
        """Every path has a space, and the data folder ends in a backslash."""
        d = WORK / "with spaces"
        shutil.rmtree(d, ignore_errors=True)
        data = d / "my data"
        data.mkdir(parents=True)
        (d / "my host.ini").write_bytes(b"scale = 3\n")
        exe = d / f"my {self.exe.name}"
        shutil.copy2(self.exe, exe)
        # A development build needs the SDL2.dll next to the original.
        os.environ["PATH"] = str(self.exe.resolve().parent) + os.pathsep + os.environ["PATH"]
        plain, self.exe = self.exe, exe
        try:
            r = self.start(d, ["--data-dir", str(data) + os.sep, "--volume", "30"],
                           "my host.ini", script="300:press:CTRL+F9;" + RESTART)
        finally:
            self.exe = plain
        self.expect(r.rc == 0 and r.boots == 2, f"exit {r.rc}, {r.boots} boots")
        self.expect("unknown option" not in r.text, "an argument was split")
        self.expect(r.text.count("scale=3 fullscreen=0 volume=30") == 2,
                    "the restarted game has other settings")
        self.expect(sorted(p.name for p in d.iterdir()) ==
                    sorted([exe.name, "my data", "my host.ini"]),
                    "the restarted game used another folder")
        self.done("restart_with_spaces")


def snapshot(game: Path) -> dict[str, tuple[int, str]]:
    return {f.name: (f.stat().st_mtime_ns, hashlib.sha256(f.read_bytes()).hexdigest())
            for f in sorted(game.iterdir()) if f.is_file()}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", default=str(ROOT / "build" / (
        "Lovelock.exe" if os.name == "nt" else "Lovelock")))
    ap.add_argument("--game-dir", default=DEFAULT_GAME)
    ap.add_argument("--verbose", action="store_true")
    test_clock.add_argument(ap)
    args = ap.parse_args()
    test_clock.configure(args)
    exe, game = Path(args.exe).resolve(), Path(args.game_dir).resolve()
    if not exe.is_file() or not (game / "SIMEARTH.EXE").is_file():
        print(f"SKIP: need {exe} and {game / 'SIMEARTH.EXE'}")
        return 0
    before = snapshot(game)
    s = Suite(exe, game, args.verbose)
    s.bad_prefs()
    s.unreadable()
    s.read_only()
    s.failed_write()
    s.no_prefs()
    s.valid_prefs()
    s.game_files()
    s.session_only()
    s.shortcuts()
    s.saved_reset()
    s.normal_session_reset()
    s.restart_with_spaces()
    s.expect(snapshot(game) == before, "a file in the game folder changed")
    saves = [p for p in WORK.rglob("*") if p.suffix.lower() in (".pla", ".cfg")]
    s.expect(not saves, f"unexpected save or config files: {saves}")
    s.done("game_folder_and_saves_untouched")
    if s.failed:
        print(f"safe_mode_test: FAILED ({s.failed} of {s.cases} cases)")
        return 1
    print(f"safe_mode_test: OK ({s.cases} cases)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
