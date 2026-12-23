#!/usr/bin/env python3
"""Headless tests for host overlays (issues #4 and #40).

Game-free C unit tests (always):
  * builds and runs tools/host_ui_test.c plus every tools/host_tests/*_test.c
    with gcc or MSVC.  Each file is its own program and names what it links:

        /* host-test-sources: src/recomp/host/host_widgets.c ... */

    (paths from the repository root; the comment may repeat).  Dropping a new
    file into tools/host_tests/ is enough to run it here and in CI.

Headless executable integration tests (when --exe and game files exist):
  * default boot unchanged (no [UI] output);
  * --help documents F9/settings overlay;
  * new prefs keys substitute_resources/exe parse and boot;
  * SIMEARTH_UI_SCRIPT drives the real HostUi state machine with no window:
    open/close, CLI-locked rows, hot changes + comment-preserving persistence,
    restart-required rows, text edit/commit, and restart confirm/cancel;
  * confirmed Restart game self-relaunches with --data-dir/original args,
    writes the new setting into data/host.ini, logs two runs under
    data/logs/lovelock.log, keeps work/ under data-dir and parent exits 0;
  * clipboard shortcuts sent through the real key handlers with an in-memory
    clipboard: they edit the field, never reach the guest while a page is open,
    reach it unchanged otherwise, and leave no modifier stuck;
  * the composed client area at 1x-3x and fullscreen geometry: exact guest
    pixels while closed, the panel and mouse hits where client px say.
  * the remembered window: ignored when headless, and on SDL's dummy video
    driver saved, restored, clamped and overridden by one-off options.

Run:
    py -3.14 tools/host_ui_test.py
    py -3.14 tools/host_ui_test.py --exe build\\sdl\\Lovelock.exe
    py -3.14 tools/host_ui_test.py --selftest-only
    py -3.14 tools/host_ui_test.py --selftest-only --only widgets
"""
from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TOOLS = ROOT / "tools"
if str(TOOLS) not in sys.path:
    sys.path.insert(0, str(TOOLS))
import host_text_catalog  # noqa: E402
import overlay_rows  # noqa: E402
import symbol_metadata  # noqa: E402
import test_clock  # noqa: E402
import test_settings  # noqa: F401  (keeps the player's settings out)
from run_runtime_selftest import decode, find_gcc, find_vcvars  # noqa: E402

from mode_test import make_game_dir

DEFAULT_GAME = os.environ.get(
    "SIMEARTH_DIR",
    r"C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth")


BASE = ROOT / "work" / "host_ui_test"
SOURCES_RE = re.compile(r"host-test-sources:([^\n]*)")


# A test that hangs must not stop the whole run.
TEST_SECONDS = 300


def discover_tests(only: str | None) -> list[Path]:
    tests = [TOOLS / "host_ui_test.c",
             *sorted((TOOLS / "host_tests").glob("*_test.c"))]
    return [t for t in tests if not only or only in t.stem]


def test_sources(test: Path) -> list[Path]:
    names = " ".join(SOURCES_RE.findall(test.read_text(encoding="utf-8")))
    names = names.replace("*/", " ").split()
    if not names:
        raise SystemExit(f"{test.name}: missing 'host-test-sources:' comment")
    paths = [ROOT / n for n in names if n != "none"]
    for p in paths:
        if not p.is_file():
            raise SystemExit(f"{test.name}: no such source {p}")
    return [test, *paths]


def compile_test(test: Path, compiler: str, verbose: bool) -> Path | None:
    """Build one test program; returns its path, or None on failure."""
    build_dir = BASE / "build" / test.stem
    shutil.rmtree(build_dir, ignore_errors=True)
    build_dir.mkdir(parents=True)
    exe = build_dir / (test.stem + (".exe" if os.name == "nt" else ""))
    src = [str(p) for p in test_sources(test)]
    # Catalog constants for readers of guest state; needs no lift.
    symbol_metadata.write_catalog_metadata(
        ROOT / "analysis" / "semantic_symbols.toml", BASE / "gen", root=ROOT)
    includes = [ROOT / "src", ROOT / "src" / "recomp", TOOLS / "host_tests",
                BASE / "gen"]
    gcc_info = find_gcc()
    vcvars = find_vcvars() if os.name == "nt" else None
    choice = compiler
    if choice == "auto":
        if not gcc_info and not vcvars:
            raise SystemExit("no C compiler found (set CC or VCVARS / install gcc)")
        choice = "gcc" if gcc_info else "msvc"
    env = os.environ.copy()
    if choice == "gcc":
        if not gcc_info:
            raise SystemExit("gcc not found (set CC or install MSYS2 ucrt64 gcc)")
        where, where_dir = gcc_info[0], gcc_info[1]
        cmd = [where, "-std=c11", "-O2", "-Wall", "-Wextra",
               "-Wno-unused-parameter"]
        for inc in includes:
            cmd += ["-I", str(inc)]
        cmd += src + ["-o", str(exe), "-lm"]
        if os.name == "nt":
            cmd.append("-lgdi32")
        elif sys.platform.startswith("linux"):
            # speech_engine_test.c looks its own functions up with dlsym().
            cmd += ["-rdynamic", "-ldl", "-lpthread"]
        if where_dir and where_dir not in env.get("PATH", "").split(os.pathsep):
            env["PATH"] = where_dir + os.pathsep + env.get("PATH", "")
        shown = " ".join(cmd)
    else:
        if not vcvars:
            raise SystemExit("MSVC vcvars64.bat not found (set VCVARS)")
        shown = ("cl /nologo /std:c11 /O2 /W3 /WX /D_CRT_SECURE_NO_WARNINGS "
                 + " ".join(f'/I "{inc}"' for inc in includes) + " "
                 + " ".join(f'"{s}"' for s in src) + f' /Fe:"{exe}" gdi32.lib shell32.lib')
        bat = build_dir / "build.bat"
        bat.write_text(
            "@echo off\r\n"
            f'call "{vcvars}" >nul 2>&1\r\n'
            "if errorlevel 1 exit /b 1\r\n"
            f"{shown}\r\n",
            encoding="ascii")
        cmd = ["cmd", "/c", str(bat)]
    if verbose:
        print("+", shown)
    p = subprocess.run(cmd, cwd=str(build_dir), env=env,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    out = decode(p.stdout)
    if out.strip() and (verbose or choice == "gcc" or p.returncode):
        print(out, end="" if out.endswith("\n") else "\n")
    return exe if p.returncode == 0 and exe.is_file() else None


def host_action_ids() -> list[str]:
    """Ids in every HostActionDef table of the program.  The reference must
    describe each of them; checking the source needs no game files."""
    files = [p for p in (ROOT / "src").rglob("*.[ch]") if "gen" not in p.parts]
    texts = [re.sub(r"/\*.*?\*/", "", p.read_text(encoding="utf-8"), flags=re.S)
             for p in files]
    macros = {m[0]: m[1] for t in texts
              for m in re.findall(r'^#define (\w+)\s+"(\w+)"', t, re.M)}
    ids = []
    for text in texts:
        for body in re.findall(r"\bHostActionDef\s+\w+(?:\[\w*\])?\s*=\s*(\{.*?\});",
                               text, re.S):
            for name in re.findall(r'\.id\s*=\s*("?\w+"?)|\{\s*("?\w+"?)\s*,', body):
                name = name[0] or name[1]
                ids.append(name.strip('"') if name[0] == '"' else macros[name])
    if "overlay" not in ids or "reference" not in ids:
        raise RuntimeError(f"cannot find the host actions, only {ids}")
    return ids


def check_pages_speak() -> bool:
    """Every modal page needs a SPEAKS() check in a C test (host_tests/speaks.h),
    so that a page speech cannot read does not go unnoticed."""
    ids = {}
    for p in (ROOT / "src").rglob("*.c"):
        if "gen" in p.parts:
            continue
        text = re.sub(r"/\*.*?\*/", "", p.read_text(encoding="utf-8"), flags=re.S)
        for body in re.findall(r"\bHostPageDef\s+\w+\s*=\s*\{(.*?)\};", text, re.S):
            if "HOST_PAGE_HUD" not in body:
                name = re.match(r'\s*(?:\.id\s*=\s*)?("?\w+"?)', body)[1]
                ids[name] = p.name
    if "HOST_PAGE_HUB" not in ids or "HOST_UI_PAGE_SETTINGS" not in ids:
        raise RuntimeError(f"cannot find the overlay pages, only {ids}")
    tested = {m for t in (TOOLS / "host_tests").glob("*_test.c")
              for m in re.findall(r"\bSPEAKS\([^,]+,\s*(\"?\w+\"?)",
                                  t.read_text(encoding="utf-8"))}
    for name in sorted(ids.keys() - tested):
        print(f"FAIL page {name} ({ids[name]}) has no SPEAKS() check in "
              "tools/host_tests/ (docs/SPEECH.md)")
    return ids.keys() <= tested


def run_test(exe: Path, catalog: Path | None = None) -> bool:
    """Run one test program.  With a catalog only the layout checks count."""
    run_dir = BASE / "run" / (exe.stem + (f"_{catalog.stem}" if catalog else ""))
    shutil.rmtree(run_dir, ignore_errors=True)
    run_dir.mkdir(parents=True)
    env = os.environ.copy()
    for k in list(env):
        if k.upper().startswith("SIMEARTH_") or k.upper().startswith("SDL_"):
            env.pop(k, None)
    env["LOVELOCK_ACTION_IDS"] = " ".join(host_action_ids())
    if catalog:
        env["SIMEARTH_LANGUAGE_FILE"] = str(catalog)
        env["LOVELOCK_LAYOUT_ONLY"] = "normal" if catalog.stem == "pseudo" else "all"
    began = time.monotonic()
    try:
        p = subprocess.run([str(exe)], cwd=str(run_dir), env=env, timeout=TEST_SECONDS,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    except subprocess.TimeoutExpired as exc:
        print(decode(exc.stdout or b"")[-2000:])
        print(f"{exe.stem} failed (still running after {TEST_SECONDS} s, probably an "
              f"endless loop{f', {catalog.stem}' if catalog else ''})", file=sys.stderr)
        return False
    took = time.monotonic() - began
    if took > TEST_SECONDS / 4:
        print(f"{exe.stem}{f', {catalog.stem}' if catalog else ''}: slow, {took:.0f} s of "
              f"at most {TEST_SECONDS}")
    text = decode(p.stdout)
    if text.strip() and (not catalog or p.returncode):
        print(text, end="" if text.endswith("\n") else "\n")
    if p.returncode != 0:
        print(f"{exe.stem} failed (exit {p.returncode}{f', {catalog.stem}' if catalog else ''})",
              file=sys.stderr)
    return p.returncode == 0


def unaudited_pages() -> list[str]:
    """Overlay pages without a layout check: tools/host_tests/layout_audit.h must
    see every page (docs/OVERLAY.md, "Accessibility")."""
    pages = [p for p in (ROOT / "src").rglob("*.c") if "gen" not in p.parts
             and re.search(r"^static const HostPageDef ", p.read_text(encoding="utf-8"),
                           re.M)]
    tests = [*(TOOLS / "host_tests").glob("*_test.c"), TOOLS / "map_inspector_test.c"]
    seen = "\n".join(t for t in (p.read_text(encoding="utf-8") for p in tests)
                     if "layout_check(" in t)
    # The inspector's test names its sources in map_inspector_test.py.
    seen += "map_inspector.c" if "map_inspector.h" in seen else ""
    if len(pages) < 13:
        raise RuntimeError(f"cannot find the overlay pages, only {pages}")
    return [str(p.relative_to(ROOT)) for p in pages if p.name not in seen]


def run_c_selftests(compiler: str, only: str | None, verbose: bool) -> bool:
    tests = discover_tests(only)
    if not tests:
        print(f"no C test matches {only!r}", file=sys.stderr)
        return False
    ok = check_pages_speak()
    for page in unaudited_pages():
        print(f"{page}: no test calls layout_check() for this page", file=sys.stderr)
        ok = False
    BASE.mkdir(parents=True, exist_ok=True)
    catalogs = [BASE / "pseudo.txt", *sorted(host_text_catalog.LANG.glob("*.txt"))]
    host_text_catalog.write_pseudo(catalogs[0])
    for test in tests:
        exe = compile_test(test, compiler, verbose)
        if exe is None:
            print(f"host_ui_test: {test.name} did not compile", file=sys.stderr)
            ok = False
        else:
            ok = run_test(exe) and ok
            if "layout_check(" in test.read_text(encoding="utf-8"):
                for catalog in catalogs:
                    ok = run_test(exe, catalog) and ok
    return ok


def read_ppm(path: Path) -> tuple[int, int, bytes]:
    data = path.read_bytes()
    parts = data.split(b"\n", 3)
    if len(parts) != 4:
        raise ValueError(f"truncated PPM {path}")
    magic, size, _maxval, px = parts
    w, h = (int(v) for v in size.split())
    if magic != b"P6" or len(px) != w * h * 3:
        raise ValueError(f"bad PPM {path}")
    return w, h, px


def colors(px: bytes) -> set[bytes]:
    return {px[i:i + 3] for i in range(0, len(px), 3)}


def pixel(img: tuple[int, int, bytes], x: int, y: int) -> bytes:
    w, _h, px = img
    return px[(y * w + x) * 3:(y * w + x) * 3 + 3]


def pure_guest(img: tuple[int, int, bytes], scale: int,
               rect: tuple[int, int, int, int]) -> list[str]:
    """Check a frame with no overlay: exact scale x scale guest pixels from at
    most the 16 EGA colors, black outside rect."""
    w, h, px = img
    x0, y0, rw, rh = rect
    fails = []
    row = w * 3
    black = bytes(row)
    for y in range(h):
        line = px[y * row:(y + 1) * row]
        if not y0 <= y < y0 + rh:
            if line != black:
                fails.append(f"letterbox row {y} is not black")
                break
            continue
        if any(line[:x0 * 3]) or any(line[(x0 + rw) * 3:]):
            fails.append(f"letterbox columns of row {y} are not black")
            break
        inner = line[x0 * 3:(x0 + rw) * 3]
        top = y0 + (y - y0) // scale * scale
        first = px[top * row + x0 * 3:top * row + (x0 + rw) * 3]
        if inner != first or any(
                inner[c::3 * scale] != inner[c + 3 * k::3 * scale]
                for c in range(3) for k in range(1, scale)):
            fails.append(f"row {y} is not an exact {scale}x guest row")
            break
    n = len(colors(px))
    if not 2 <= n <= 17:
        fails.append(f"{n} colors in a guest-only frame")
    return fails


PANEL_BORDER = bytes((0x78, 0x96, 0xD2))
WHITE = b"\xff\xff\xff"


class BootSuite:
    def __init__(self, exe: Path, game: Path, verbose: bool):
        self.exe = exe
        self.game = game
        self.verbose = verbose
        self.work = ROOT / "work" / "host_ui_test" / "boot"
        self.failures = 0
        self.cases = 0

    def new_dir(self, name: str) -> Path:
        d = self.work / name
        shutil.rmtree(d, ignore_errors=True)
        d.mkdir(parents=True)
        return d

    def check(self, name: str, fails: list[str]) -> None:
        self.cases += 1
        if fails:
            self.failures += len(fails)
            print(f"FAIL {name}")
            for f in fails:
                print(f"  - {f}")
        else:
            print(f"PASS {name}")

    def env(self, extra: dict | None = None, seconds: int = 2) -> dict:
        env = os.environ.copy()
        for k in list(env):
            if k.upper().startswith("SIMEARTH_") or k.upper().startswith("SDL_"):
                env.pop(k, None)
        env["SIMEARTH_HEADLESS"] = "1"
        env["SIMEARTH_TRACE"] = "1"
        env["SIMEARTH_WATCHDOG"] = str(seconds)
        env.update(test_clock.env())
        ucrt = Path(r"C:\msys64\ucrt64\bin")
        if ucrt.is_dir():
            env["PATH"] = str(ucrt) + os.pathsep + env.get("PATH", "")
        for k, v in (extra or {}).items():
            if v is None:
                env.pop(k, None)
            else:
                env[k] = v
        return env

    def run(self, name: str, args: list[str], *,
            prefs_body: str | None = None, ui_script: str | None = None,
            env_extra: dict | None = None, seconds: int = 2,
            timeout: float | None = None) -> dict:
        d = self.new_dir(name)
        args = list(args)
        if prefs_body is not None:
            pf = d / "prefs.ini"
            pf.write_text(prefs_body, encoding="ascii")
            args += ["--prefs", str(pf)]
        extra = dict(env_extra or {})
        if ui_script is not None:
            extra["SIMEARTH_UI_SCRIPT"] = ui_script
        env = self.env(extra, seconds=seconds)
        # Never open a real window: only an SDL build on the dummy driver may run
        # without SIMEARTH_HEADLESS.
        if not env.get("SIMEARTH_HEADLESS") and (
                env.get("SDL_VIDEODRIVER") != "dummy" or
                b"SDL_VIDEODRIVER" not in self.exe.read_bytes()):
            raise SystemExit(f"{name}: this would open a window")
        if timeout is None:
            timeout = seconds + 14
        try:
            p = subprocess.run([str(self.exe)] + args, cwd=str(d), env=env,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                               timeout=timeout)
            rc, text = p.returncode, decode(p.stdout)
        except subprocess.TimeoutExpired as exc:
            rc, text = f"timeout after {timeout} s", decode(exc.stdout or b"")
        if self.verbose:
            for line in text.splitlines():
                if any(tag in line for tag in
                       ("[UI]", "[HOST]", "booting", "watchdog", "error", "starting", "exiting")):
                    print("   ", line)
        return {"rc": rc, "text": text, "dir": d,
                "prefs": (d / "prefs.ini") if prefs_body is not None else None}

    def run_help(self) -> None:
        d = self.new_dir("help")
        p = subprocess.run([str(self.exe), "--help"], cwd=str(d),
                           env=self.env(), stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, timeout=15)
        text = decode(p.stdout)
        fails = []
        if p.returncode != 0:
            fails.append(f"exit {p.returncode} != 0")
        for needle in ("F9", "settings overlay", "Restart game",
                       "substitute_resources", "--exe"):
            if needle not in text:
                fails.append(f"help missing {needle!r}")
        if "booting recompiled" in text:
            fails.append("--help booted game")
        self.check("help_overlay", fails)

    def run_boot_cases(self) -> None:
        g = ["--game-dir", str(self.game)]

        # 1. Default boot unchanged: no UI lines even with overlay available.
        r = self.run("default", g, prefs_body="# plain\nscale = auto\n", seconds=1)
        fails = []
        if r["rc"] != 3:
            fails.append(f"exit {r['rc']} != 3")
        if "booting recompiled SimEarth" not in r["text"]:
            fails.append("missing boot banner")
        if "[VIDEO] mode 10" not in r["text"]:
            fails.append("did not reach EGA mode 10h")
        if "[UI]" in r["text"]:
            fails.append("default run emitted [UI] output")
        if re.search(r"\[disp\]\s+(?:ovl\d+\s+)?MISS", r["text"]):
            fails.append("dispatch miss on default run")
        self.check("boot_default_unchanged", fails)

        # 2. New prefs keys parse and boot (exe override + substitute_resources).
        game_exe = str(self.game / "SIMEARTH.EXE")
        prefs = f"# new keys\nexe = {game_exe}\nsubstitute_resources = on\n"
        r = self.run("new_prefs_keys", g, prefs_body=prefs, seconds=1)
        fails = []
        if r["rc"] != 3:
            fails.append(f"exit {r['rc']} != 3")
        if "booting recompiled SimEarth" not in r["text"]:
            fails.append("prefs exe/substitute_resources did not boot")
        if "error:" in r["text"]:
            fails.append("error output with valid new prefs keys")
        self.check("prefs_new_keys_boot", fails)

        for name, body, needle in [
            ("subst_bad", "substitute_resources = maybe\n", "invalid value"),
            ("exe_empty", "exe =\n", "invalid value for 'exe'"),
        ]:
            r = self.run("prefs_err_" + name, g, prefs_body=body, seconds=1)
            fails = []
            if r["rc"] != 2:
                fails.append(f"exit {r['rc']} != 2")
            if needle not in r["text"]:
                fails.append(f"missing {needle!r}")
            if "booting recompiled" in r["text"]:
                fails.append("invalid prefs booted game")
            self.check("prefs_error_" + name, fails)

        # 3. Overlay open/close via F9/Esc, prefs untouched.
        body = "# c\nscale = auto\n"
        script = "300:key:F9;450:key:ESC;600:press:CTRL+F9;750:key:F9"
        r = self.run("open_close", g, prefs_body=body, ui_script=script)
        fails = []
        if r["rc"] != 3:
            fails.append(f"exit {r['rc']} != 3")
        if "booting recompiled SimEarth" not in r["text"]:
            fails.append("missing boot banner")
        got = re.findall(r"\[UI\] (\w*(?:open|close))\b", r["text"])
        if got != ["menu_open", "menu_close", "open", "close"]:
            fails.append(f"pages opened and closed: {got}")
        if r["prefs"].read_text(encoding="ascii") != body:
            fails.append("open/close modified prefs")
        if re.search(r"\[disp\]\s+(?:ovl\d+\s+)?MISS", r["text"]):
            fails.append("dispatch miss during overlay open/close")
        self.check("overlay_open_close", fails)

        # 4. Hot settings: scale/volume/mute persisted with comments preserved,
        # applied live in the current session.
        body = "# my settings\nvolume = 40\nscale = auto\n# comment stays\n"
        script = ("300:press:CTRL+F9;340:key:HOME;380:key:RIGHT;420:key:TAB;"
                  "500:key:LEFT;540:key:DOWN;580:key:ENTER;640:key:ESC")
        r = self.run("hot_persist", g, prefs_body=body, ui_script=script)
        text = r["text"]
        pf = r["prefs"].read_text(encoding="ascii")
        fails = []
        if r["rc"] != 3:
            fails.append(f"exit {r['rc']} != 3")
        for needle in (
            "[UI] set scale=1 source=prefs mode=live",
            "[UI] apply id=scale value=1",
            "[UI] set volume=35 source=prefs mode=live",
            "[UI] apply id=volume value=35",
            "[UI] set mute=true source=prefs mode=live",
            "[UI] apply id=mute value=1",
            "[UI] close",
        ):
            if needle not in text:
                fails.append(f"missing trace {needle!r}")
        for needle in ("# my settings", "# comment stays",
                       "scale = 1\n", "volume = 35\n", "mute = true\n"):
            if needle not in pf:
                fails.append(f"prefs missing {needle!r}")
        if "volume = 40" in pf:
            fails.append("old volume value remained in prefs")
        self.check("overlay_hot_persist", fails)

        # 5. CLI-locked row cannot change effective value or prefs.
        body = "# empty\nscale = auto\n"
        # A forced sound system is traced as a Sound Mode letter; its row must
        # still show it and be locked.
        script = ("300:press:CTRL+F9;340:key:TAB;460:key:LEFT;500:key:ENTER;"
                  + overlay_rows.downs("sound", 530) + "590:key:RIGHT;640:key:ESC")
        r = self.run("cli_locked", g + ["--volume", "42", "--sound", "pc"],
                     prefs_body=body, ui_script=script)
        text = r["text"]
        fails = []
        if r["rc"] != 3:
            fails.append(f"exit {r['rc']} != 3")
        if "[UI] locked id=volume source=cli" not in text:
            fails.append("missing CLI lock trace")
        if ("[UI] locked id=sound source=cli" not in text or
                "[UI] set sound=" in text):
            fails.append("CLI sound row was not locked")
        if "[UI] set volume=" in text:
            fails.append("CLI-locked volume was edited")
        if r["prefs"].read_text(encoding="ascii") != body:
            fails.append("CLI-locked edit changed prefs")
        if "volume=42" not in text:
            fails.append("host trace missing CLI volume=42")
        self.check("overlay_cli_locked", fails)

        # 6. Restart-required rows persist but do not apply live.
        body = "# c\nsound = auto\n"
        script = ("300:press:CTRL+F9;340:key:TAB;" + overlay_rows.downs("sound", 380) +
                  "540:key:RIGHT;560:key:BACKTAB;580:key:BACKTAB;600:key:BACKTAB;"
                  "620:key:ENTER;680:key:ESC")
        r = self.run("restart_required", g, prefs_body=body, ui_script=script)
        text = r["text"]
        pf = r["prefs"].read_text(encoding="ascii")
        fails = []
        if r["rc"] != 3:
            fails.append(f"exit {r['rc']} != 3")
        for needle in (
            "[HOST] sound=auto",
            "[UI] set sound=config source=prefs mode=restart-required",
            "[UI] pending_restart id=sound value=config",
            "[UI] set substitute_resources=true source=prefs mode=restart-required",
        ):
            if needle not in text:
                fails.append(f"missing trace {needle!r}")
        for needle in ("sound = config\n", "substitute_resources = true\n", "# c"):
            if needle not in pf:
                fails.append(f"prefs missing {needle!r}")
        if "[UI] apply id=sound" in text or "[UI] apply id=substitute" in text:
            fails.append("restart-required setting was applied live")
        if text.count("booting recompiled SimEarth") != 1:
            fails.append("restart-required row unexpectedly relaunched")
        self.check("overlay_restart_required", fails)

        # 7. Text edit (enhance) with SIMEARTH_UI_SCRIPT str: and Enter commit.
        body = "# c\nenhance = none\n"
        script = ("300:press:CTRL+F9;"
                  "370:key:TAB;400:key:TAB;430:key:TAB;460:key:TAB;"
                  "590:key:ENTER;640:str:guest-trace;700:key:ENTER;"
                  "760:key:ESC")
        r = self.run("text_edit", g, prefs_body=body, ui_script=script)
        text = r["text"]
        pf = r["prefs"].read_text(encoding="ascii")
        fails = []
        if r["rc"] != 3:
            fails.append(f"exit {r['rc']} != 3")
        if "[UI] edit id=enhance" not in text:
            fails.append("missing edit trace")
        if "[UI] set enhance=guest-trace source=prefs mode=restart-required" not in text:
            fails.append("missing enhance commit trace")
        if "enhance = guest-trace\n" not in pf:
            fails.append("enhance text not persisted")
        if "# c" not in pf:
            fails.append("comment lost on text edit")
        self.check("overlay_text_edit", fails)

        # 8. Restart confirmation Cancel (default) does not relaunch.
        script = ("300:press:CTRL+F9;340:key:END;380:key:UP;420:key:ENTER;"
                  "460:key:ENTER;520:key:ESC")
        r = self.run("restart_cancel", g, prefs_body="# c\nscale = auto\n",
                     ui_script=script)
        text = r["text"]
        fails = []
        if r["rc"] != 3:
            fails.append(f"exit {r['rc']} != 3")
        if "[UI] restart_confirm" not in text:
            fails.append("missing restart_confirm")
        if "[UI] restart_cancelled" not in text:
            fails.append("missing restart_cancelled")
        if "[UI] restart_requested" in text:
            fails.append("cancel still requested restart")
        if text.count("booting recompiled SimEarth") != 1:
            fails.append("cancel relaunched game")
        self.check("overlay_restart_cancel", fails)

        # 9. Confirmed restart with --data-dir: original args/cwd/log/prefs/work
        # preserved, child picks up the restart-required setting.
        dd_name = "data_root"
        d = self.new_dir("restart_apply")
        args = ["--game-dir", str(self.game), "--data-dir", dd_name]
        script = ("300:press:CTRL+F9;340:key:TAB;" + overlay_rows.downs("sound", 370) +
                  "530:key:RIGHT;580:key:END;620:key:UP;660:key:ENTER;"
                  "700:key:RIGHT;740:key:ENTER")
        env = self.env({"SIMEARTH_UI_SCRIPT": script}, seconds=2)
        p = subprocess.run([str(self.exe)] + args, cwd=str(d), env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           timeout=18)
        text = decode(p.stdout)
        if self.verbose:
            for line in text.splitlines():
                if any(tag in line for tag in
                       ("[UI]", "[HOST]", "booting", "watchdog", "error", "starting", "exiting")):
                    print("   ", line)
        dd = d / dd_name
        fails = []
        if p.returncode != 0:
            fails.append(f"parent exit {p.returncode} != 0")
        for needle in (
            "[UI] set sound=config source=prefs mode=restart-required",
            "[UI] restart_requested",
            "[UI] host_restart_requested",
            "[UI] host_restart_spawn",
        ):
            if needle not in text:
                fails.append(f"missing trace {needle!r}")
        if text.count("booting recompiled SimEarth") != 2:
            fails.append(f"expected 2 boots (parent+child), saw "
                         f"{text.count('booting recompiled SimEarth')}")
        if text.count("[HOST] sound=auto") != 1:
            fails.append("parent boot missing sound=auto")
        if text.count("[HOST] sound=config") != 1:
            fails.append("child did not boot with persisted sound=config")
        ini = dd / "host.ini"
        if not ini.is_file() or "sound = config\n" not in ini.read_text(
                encoding="utf-8", errors="replace"):
            fails.append("data_dir host.ini missing persisted sound=config")
        log = dd / "logs" / "lovelock.log"
        if not log.is_file():
            fails.append("data_dir logs/lovelock.log missing")
        else:
            lt = log.read_text(encoding="utf-8", errors="replace")
            if lt.count("starting:") < 2:
                fails.append("log missing child start (expected 2 starting lines)")
            if "restarting child process after clean shutdown" not in lt:
                fails.append("log missing restart cleanup line")
            if "exiting: code=0" not in lt:
                fails.append("log missing clean parent exit code=0")
        if not (dd / "work" / "exit.bmp").is_file():
            fails.append("data_dir/work/exit.bmp missing")
        if not (dd / "work" / "timeout.bmp").is_file():
            fails.append("child data_dir/work/timeout.bmp missing")
        if (d / "work").exists() or (d / "host.ini").exists():
            fails.append("restart wrote outside data_dir")
        if re.search(r"\[disp\]\s+(?:ovl\d+\s+)?MISS", text):
            fails.append("dispatch miss during restart run")
        self.check("overlay_restart_apply_data_dir", fails)

        # 10. Reset all, then restart: locked rows stay, the prefs keys go, and
        # the child starts from defaults instead of variables the parent set.
        body = ("# mine\nscale = 3\nvolume = 40\nmute = off\n"
                "save-backups = off\nscreenshot_format = bmp\nsound = config\n")
        script = ("300:press:CTRL+F9;340:key:END;380:key:UP;420:key:UP;460:key:ENTER;"
                  "500:key:RIGHT;540:key:ENTER;600:key:DOWN;640:key:ENTER;"
                  "680:key:RIGHT;720:key:ENTER")
        r = self.run("reset_all", g, prefs_body=body, ui_script=script,
                     env_extra={"SIMEARTH_MUTE": "1"}, timeout=18)
        text = r["text"]
        fails = []
        if r["rc"] != 0:
            fails.append(f"parent exit {r['rc']} != 0")
        for needle in (
            "[UI] reset_confirm",
            "[UI] apply id=volume value=100",
            "[UI] apply id=screenshot_format value=png",
            "[UI] reset id=sound value=auto mode=restart-required",
            "[UI] locked id=mute source=env",
            "[UI] locked id=game_dir source=cli",
            "[UI] reset scope=all changed=5 locked=2 failed=0",
            "scale=3 fullscreen=0 volume=40 mute=1 save_backups=0",
            "scale=auto fullscreen=0 volume=unset mute=1 save_backups=unset",
            "[HOST] sound=config",
            "[HOST] sound=auto",
        ):
            if needle not in text:
                fails.append(f"missing trace {needle!r}")
        if text.count("booting recompiled SimEarth") != 2:
            fails.append("expected 2 boots")
        if r["prefs"].read_text(encoding="ascii") != "# mine\nmute = off\n":
            fails.append("prefs after reset: "
                         + repr(r["prefs"].read_text(encoding="ascii")))
        self.check("overlay_reset_all_restart", fails)

        # 11. Mouse wheel off and on again while Help is open: the same notch
        # scrolls, does nothing, then scrolls from where Help was left.
        script = ("4000:press:CTRL+F9;4060:key:TAB;4120:key:TAB;4180:key:HOME;"
                  "4240:key:ENTER;4300:key:ESC;"
                  "5600:press:CTRL+F9;5660:key:TAB;5720:key:TAB;5780:key:HOME;"
                  "5840:key:ENTER;5900:key:ESC")
        r = self.run("mouse_wheel_live", g, prefs_body="# c\n", ui_script=script,
                     env_extra={"SIMEARTH_KEY_SCRIPT": "1500:1c0d",
                                "SIMEARTH_WHEEL_SCRIPT":
                                "3400:320:180:-1;4900:320:180:-1;6600:320:180:-1"},
                     seconds=8)
        text = r["text"]
        fails = []
        events = re.findall(r"\[UI\] apply id=(mouse_wheel value=\w+)|"
                            r"\[INPUT\] (wheel) |\[HOST\] help wheel \S+ \S+ "
                            r"line (\S+)/", text)
        got = [next(filter(None, e)) for e in events]
        want = ["wheel", "0->3", "mouse_wheel value=false", "wheel",
                "mouse_wheel value=true", "wheel", "3->6"]
        if got != want:
            fails.append(f"events {got}, expected {want}")
        if r["prefs"].read_text(encoding="ascii") != "# c\nmouse_wheel = true\n":
            fails.append("prefs: " + repr(r["prefs"].read_text(encoding="ascii")))
        self.check("mouse_wheel_live", fails)

        # Reduced motion: follows the system at start, then the setting, at once.
        for name, still, want in (
                ("still", "0", ["on (system)", "off", "on (system)", "off"]),
                ("moving", "1", ["on", "off"])):     # and nothing at start
            script = ("300:press:CTRL+F9;340:key:BACKTAB;" +
                      overlay_rows.downs("reduce_motion", 380) +
                      "500:key:RIGHT;540:key:RIGHT;580:key:RIGHT;620:key:LEFT;660:key:ESC")
            r = self.run("motion_" + name, g, prefs_body="# c\n", ui_script=script,
                         env_extra={"SIMEARTH_UI_OS_MOTION": still})
            got = re.findall(r"\[HOST\] reduced motion (.+)", r["text"])
            fails = [] if r["rc"] == 3 else [f"exit {r['rc']} != 3"]
            if [x.strip() for x in got] != want:
                fails.append(f"{got}, expected {want}")
            if r["prefs"].read_text(encoding="ascii") != "# c\nreduce_motion = off\n":
                fails.append("prefs: " + repr(r["prefs"].read_text(encoding="ascii")))
            self.check("reduce_motion_" + name, fails)

    def run_gamepad_cases(self) -> None:
        """A scripted gamepad, and in an SDL2 build also one that SDL makes up,
        so that its events take the way of a real one."""
        ways = [("", {})]
        if b"SDL2" in self.exe.read_bytes():
            ways.append(("_sdl", {"SIMEARTH_HEADLESS": None,
                                  "SDL_VIDEODRIVER": "dummy",
                                  "SDL_AUDIODRIVER": "dummy"}))
        g = ["--game-dir", str(self.game)]
        line = re.compile(
            r"\[HOST\] mouse button (\d) (down|up) at |"
            r"\[HOST\] (?:action id=(\w+)|focus-lost (release) mouse)|\[UI\] (menu_open|menu_close|open|close)\b|"
            r"\[IRQ09\] (make|break) scan=([0-9A-F]{2})")

        def events(text: str) -> list[str]:
            out = []
            for m in line.finditer(text):
                if m[1]:
                    out.append(f"{m[2]}{m[1]}")
                elif m[6]:
                    out.append(("+" if m[6] == "make" else "-") +
                               f"{int(m[7], 16) & 0x7F:02X}")
                else:
                    out.append(m[3] or m[4] or m[5])
            return out

        def case(name: str, steps: list[str], want: list[str], args=(),
                 body: str = "# c\n", shortcuts: str | None = None) -> None:
            for way, env in ways:
                script = ";".join(f"{900 + 80 * i}:{e}" for i, e in enumerate(steps))
                r = self.run("gamepad_" + name + way, [*g, *args], prefs_body=body,
                             env_extra={"SIMEARTH_SOUND": "none",
                                        "SIMEARTH_SCRIPT_HOLDS": "850:window:7", **env},
                             seconds=6, ui_script=script)
                fails = [] if r["rc"] == 3 else [f"exit {r['rc']} != 3"]
                got = events(r["text"])
                if got != want:
                    fails.append(f"events {got}, expected {want}")
                if way:
                    n = r["text"].count("gamepad connected")
                    on = "--no-gamepad" not in args
                    if n != (steps.count("pad:connect") if on else 0):
                        fails.append(f"SDL connected {n} gamepads")
                saved = r["dir"] / "prefs.shortcuts.ini"
                text = saved.read_text(encoding="ascii") if saved.is_file() else ""
                if shortcuts is not None and not text.endswith(shortcuts):
                    fails.append(f"shortcuts file {text!r}")
                self.check("gamepad_" + name + way, fails)

        a = ["click", "down0", "up0"]
        case("buttons", ["pad:down:A", "pad:up:A", "pad:connect", "pad:down:A",
                         "pad:up:A", "pad:down:X", "pad:up:X", "pad:down:B",
                         "pad:up:B", "pad:axis:RX:32767", "pad:axis:RX:0"],
             [*a, "right_click", "down1", "up1", "cancel", "+01", "-01", "+1D", "+4D",
              "-4D", "-1D"])
        # Unplugged while held, and plugged in again.
        case("unplugged", ["pad:connect", "pad:down:A", "pad:down:B",
                           "pad:axis:RY:-32767", "pad:disconnect", "window:focus",
                           "pad:connect", "pad:down:A", "pad:up:A"],
             ["click", "down0", "cancel", "+01", "+1D", "+48", "up0", "-01", "-48",
              "-1D", *a])
        # The focus goes while held: up at once, and nothing until pressed anew.
        case("focus", ["pad:connect", "pad:down:A", "pad:axis:RY:32767",
                       "window:blur", "window:focus", "pad:up:A",
                       "pad:axis:RY:0", "pad:down:A", "pad:up:A"],
             ["click", "down0", "+1D", "+50", "up0", "-50", "-1D", *a])
        # Start opens the menu with A still down; A then chooses there and is not
        # a click, B goes back, and Start closes everything.
        menu = overlay_rows.menu_keys("settings")[1:-1]
        case("menu", ["pad:connect", "pad:down:A", "pad:press:Start", "pad:up:A",
                      *(f"pad:{d}:Down" for _ in menu for d in ("down", "up")),
                      "pad:down:A", "pad:up:A", "pad:down:B", "pad:up:B",
                      "pad:down:A", "pad:up:A", "pad:down:Start", "pad:up:Start",
                      "pad:down:A", "pad:up:A"],
             ["click", "down0", "overlay", "release", "menu_open", "open", "close",
              "open", "close", "menu_close", *a])
        # A mouse click and a key while the gamepad holds the button: the game
        # sees one press, which ends when both have let go.
        case("with_mouse", ["pad:connect", "pad:down:A", "click:100:100",
                            "press:RIGHT", "pad:up:A", "click:100:100"],
             ["click", "down0", "+4D", "-4D", "up0", "down0", "up0"])
        # Give Edit window's button to Toggle fullscreen on the shortcuts page,
        # with the gamepad (End has no button).  A run without a window logs the action
        # and does nothing else.
        case("rebind", ["pad:connect", "pad:press:Start",
                        *["pad:press:Down"] * len(menu), "pad:press:A",
                        "pad:press:RB", "pad:press:RB", "key:END",
                        *["pad:press:Up"] * overlay_rows.ups_from_end("SHORTCUTS"),
                        "pad:press:A",
                        *["pad:press:Down"] * overlay_rows.shortcut_downs("fullscreen"),
                        "pad:press:Left", "snap:page", "pad:press:A", "pad:press:Y",
                        "pad:press:A", "pad:press:B", "pad:press:B", "pad:press:B",
                        "pad:press:Y"],
             ["overlay", "menu_open", "open", "close", "menu_close", "fullscreen"],
             shortcuts="[default]\nedit_window = none, Pad:none\n"
                       "fullscreen = F11, Alt+Enter, Pad:Y\n")
        case("off", ["pad:connect", "pad:down:A", "pad:up:A"], [], ["--no-gamepad"])

    def run_shortcut_cases(self) -> None:
        """Key presses through ui_wndproc / the SDL event loop.  Any script
        makes the program use its in-memory clipboard, never the real one."""
        env = {"SIMEARTH_SOUND": "none"}
        g = ["--game-dir", str(self.game)]

        def guest_keys(text: str) -> list[str]:
            return [("+" if kind == "make" else "-") + f"{int(scan, 16) & 0x7F:02X}"
                    for kind, scan in re.findall(
                        r"\[IRQ09\] (make|break) scan=([0-9A-F]{2})", text)]

        def script(start: int, *events: str) -> str:
            return ";".join(f"{start + 60 * i}:{e}" for i, e in enumerate(events))

        # Any hold selects the script clock, so keys 60 ms apart never arrive
        # in one poll on a busy host.
        env = {**env, "SIMEARTH_SCRIPT_HOLDS": "850:window:7"}

        def run(name: str, events: list[str], want: list[str],
                body: str = "# c\n") -> tuple[dict, list[str]]:
            r = self.run(name, g, prefs_body=body, env_extra=env, seconds=5,
                         ui_script=script(900, *events))
            fails = []
            if r["rc"] != 3:
                fails.append(f"exit {r['rc']} != 3")
            sent = r["text"].count("[UI] native ")
            expect = sum((e.count("+") + 1) * (2 if e.startswith("press:") else 1)
                         for e in events
                         if e.startswith(("press:", "down:", "up:")))
            if sent != expect:
                fails.append(f"{sent} native key events ran, expected {expect}")
            got = guest_keys(r["text"])
            if got != want:
                fails.append(f"guest keys {got}, expected {want}")
            return r, fails

        # Alt+F4 is not for the game.  Windows leaves closing to the program; SDL
        # does it before it reports the key.
        r = self.run("alt_f4", g, prefs_body="# c\n", env_extra=env, seconds=4,
                     ui_script="2500:press:Alt+F4")
        closes = b"SDL2" not in self.exe.read_bytes()
        fails = []
        if ("[HOST] leaving: close" in r["text"], r["rc"]) != (
                (True, 0) if closes else (False, 3)):
            fails.append(f"exit {r['rc']}, closes: {closes}")
        if "+3E" in guest_keys(r["text"]):
            fails.append("the game saw F4")
        self.check("alt_f4", fails)

        # Unlike Ctrl+F9, this gives the game no Ctrl press.
        via_menu = [f"press:{k}" for k in overlay_rows.menu_keys("settings")]

        # Scan codes: 1D Ctrl, 1E A, 2D X, 2E C, 2F V, 38 Alt, 14 T, 2A Shift.
        r, fails = run("clipboard_edit", [
            "press:CTRL+F9", *["press:TAB"] * 4, "press:ENTER",
            "clip:guest-tracex", "press:CTRL+V", "press:BACKSPACE",
            "press:CTRL+A", "press:CTRL+C", "press:CTRL+X", "press:CTRL+V",
            "press:ENTER", "press:ESC"], ["+1D", "-1D"])
        if r["prefs"].read_text(encoding="ascii") != "# c\nenhance = guest-trace\n":
            fails.append("pasted value not saved")
        self.check("clipboard_edit_no_guest_keys", fails)

        # The menu: its shortcuts work in it, Esc goes back one step at a time,
        # and F9 closes everything at once.
        def pages(text: str) -> list[str]:
            return re.findall(r"\[UI\] (menu_open|menu_close|open|close|restart_\w+)",
                              text)

        entry = overlay_rows.menu_keys
        r, fails = run("menu", [
            *(f"press:{k}" for k in entry("settings")), "press:T", "press:ESC",
            "press:T", "press:CTRL+F9", "press:F9", "press:T",
            *(f"press:{k}" for k in entry("restart")), "press:ENTER",
            "press:CTRL+F2", "press:F9", "press:T"],
            ["+14", "-14", "+14", "-14"])
        want = ["menu_open", "open", "close", "open", "close", "menu_close",
                "menu_open", "open", "restart_confirm", "restart_cancelled",
                "close", "menu_close"]
        if pages(r["text"]) != want:
            fails.append(f"pages {pages(r['text'])}")
        ids = re.findall(r"\[HOST\] action id=(\w+)", r["text"])
        if ids != ["overlay", "settings", "overlay", "reference"]:
            fails.append(f"host actions {ids}")
        self.check("menu_pages", fails)

        # Clicks on where Restart will be: too soon after the question opened,
        # like the second half of a double-click, and then again.  The dialog is
        # 420x146 in the middle, its buttons 120x18 inset 12,10.
        x, y = 320 + 210 - 12 - 60, 175 + 73 - 10 - 9
        def click(t: int) -> str:
            return f"{t}:mouse:{x}:{y}:0:1;{t + 20}:mouse:{x}:{y}:0:0"

        opened = 1000 + 60 * len(entry("restart"))
        for name, last, want in (("double_click", 0, 0),
                                 ("slow_click", opened + 900, 1)):
            r = self.run("menu_restart_" + name, g, timeout=20, ui_script=script(
                1000, *(f"key:{k}" for k in entry("restart"))) + ";" +
                click(opened) +
                (";" + click(last) if last else ""), seconds=4)
            n = r["text"].count("[UI] restart_requested")
            self.check("menu_restart_" + name, [] if n == want and
                       "[UI] restart_confirm" in r["text"] else
                       [f"{n} restarts, expected {want}"])

        # No planet yet, and Help is in front: neither can be done, and the menu
        # stays open.  Then the game's own Quit, once Help is closed.
        r = self.run("menu_quit", g, env_extra={
            **env, "SIMEARTH_KEY_SCRIPT": "4200:1c0d"}, seconds=8, ui_script=script(
            1000, *(f"key:{k}" for k in entry("save")), "key:F9",
            *(f"key:{k}" for k in entry("quit"))) + ";4000:key:F9;" + script(
            5000, *(f"key:{k}" for k in entry("quit"))))
        fails = []
        if r["rc"] != 0:
            fails.append(f"exit {r['rc']} != 0")
        if pages(r["text"]) != ["menu_open", "menu_close"] * 3:
            fails.append(f"pages {pages(r['text'])}")
        said = re.findall(r"\[UI\] menu_message (\w+ \w+ \w+)", r["text"])
        if said != ["No planet is", "The game is"]:
            fails.append(f"messages {said}")
        self.check("menu_quit", fails)

        # Plain letters are typed once, and Ctrl+letter types nothing.
        r, fails = run("clipboard_type", [
            *via_menu, *["press:TAB"] * 4, "press:ENTER", "press:Z",
            "press:CTRL+V", "press:ENTER"], [])
        if "[UI] error id=enhance value=z:" not in r["text"]:
            fails.append("typed text is not exactly 'z'")
        self.check("clipboard_empty_and_typing", fails)

        r, fails = run("shortcuts_closed", [
            "clip:unused", "press:CTRL+V", "press:CTRL+C", "press:CTRL+X",
            "press:CTRL+A", "press:SHIFT+T"],
            ["+1D", "+2F", "-2F", "-1D", "+1D", "+2E", "-2E", "-1D",
             "+1D", "+2D", "-2D", "-1D", "+1D", "+1E", "-1E", "-1D",
             "+2A", "+14", "-14", "-2A"])
        if "open" in "".join(re.findall(r"\[UI\] \w+", r["text"])):
            fails.append("a guest shortcut opened the overlay")
        self.check("shortcuts_reach_guest_when_closed", fails)

        # Ctrl held across opening, released inside: one press, one release.
        _, fails = run("ctrl_open", [
            "down:CTRL", "press:F9", "press:V", "up:CTRL", "press:ESC",
            "press:T"], ["+1D", "-1D", "+14", "-14"])
        self.check("ctrl_held_while_opening", fails)

        # Ctrl pressed inside, released after closing: the guest sees neither.
        # V held across closing repeats without starting a guest press.
        _, fails = run("ctrl_close", [
            "press:F9", "down:CTRL", "down:V", "press:ESC", "down:V", "up:V",
            "up:CTRL", "press:T"], ["+14", "-14"])
        self.check("ctrl_held_while_closing", fails)

        # Held across the whole visit: released once, on opening.
        _, fails = run("ctrl_across", [
            "down:CTRL", "press:F9", "press:ESC", "up:CTRL", "press:CTRL+T"],
            ["+1D", "-1D", "+1D", "+14", "-14", "-1D"])
        self.check("ctrl_held_across_overlay", fails)

        # Alt waits for the next key; one released in the overlay must not come
        # back as a guest press without a release.
        _, fails = run("alt_open", [
            "down:ALT", "press:F9", "up:ALT", "press:ESC", "press:T",
            "press:ALT+T"],
            ["+14", "-14", "+38", "+14", "-14", "-38"])
        self.check("alt_held_while_opening", fails)

        # Default host shortcuts: one action per press, extra modifiers
        # included, and nothing but a plain Ctrl or Shift for the guest.
        r, fails = run("host_shortcuts", [
            "press:F11", "press:ALT+ENTER", "press:CTRL+F11", "press:F12",
            "press:CTRL+F12", "press:SHIFT+F12", "press:CTRL+SHIFT+F12",
            "press:ALT+F12", "down:F11", "down:F11", "up:F11",
            "press:CTRL+SHIFT+F9", "press:F11", "press:F9",
            "press:ENTER", "press:ALT+T"],
            ["+1D", "-1D", "+1D", "-1D", "+2A", "-2A",
             "+1D", "+2A", "-2A", "-1D", "+1D", "+2A", "-1D", "-2A",
             "+1C", "-1C", "+38", "+14", "-14", "-38"])
        ids = re.findall(r"\[HOST\] action id=(\w+)", r["text"])
        want = ["fullscreen"] * 3 + ["screenshot", "screenshot_copy",
                "screenshot_reveal", "screenshot_copy", "screenshot",
                "fullscreen", "overlay"]
        if ids != want:
            fails.append(f"host actions {ids}, expected {want}")
        if r["text"].count("[UI] menu_close") != 1:
            fails.append("F9 did not close the overlay")
        if (r["dir"] / "prefs.shortcuts.ini").exists():
            fails.append("wrote a shortcuts file without a change")
        self.check("default_host_shortcuts", fails)

        open_page = ["press:CTRL+F9", "press:TAB", "press:TAB", "press:END",
                     *["press:UP"] * overlay_rows.ups_from_end("SHORTCUTS"),
                     "press:ENTER"]

        # From the first shortcut, the menu's, to Toggle fullscreen.
        to_fullscreen = ["press:DOWN"] * overlay_rows.shortcut_downs("fullscreen")

        # Change two shortcuts on the Input tab and cancel a third, then use
        # them.  F11 and F9 are free now; Ctrl+Shift+F9 still opens the menu.
        r, fails = run("rebind", [
            *open_page, *to_fullscreen, "press:ENTER", "press:F5", "press:ENTER",
            *["press:UP"] * len(to_fullscreen), "press:ENTER",
            "press:F6", "press:ENTER", "press:ENTER", "press:T", "press:ESC", "press:ESC",
            "press:F6", "press:F5", "press:F11", "press:F9",
            "press:CTRL+SHIFT+F9", "press:ESC", "press:T"],
            ["+1D", "-1D", "+57", "-57", "+43", "-43", "+1D", "+2A", "-1D", "-2A",
             "+14", "-14"])
        ids = re.findall(r"\[HOST\] action id=(\w+)", r["text"])
        if ids != ["settings", "fullscreen", "overlay"]:
            fails.append(f"host actions {ids}")
        saved = r["dir"] / "prefs.shortcuts.ini"
        text = saved.read_text(encoding="ascii") if saved.is_file() else ""
        if not text.endswith("version = 1\nprofile = default\n\n[default]\n"
                             "fullscreen = F5, Alt+Enter\noverlay = F6\n"):
            fails.append(f"saved {text!r}")
        if r["prefs"].read_text(encoding="ascii") != "# c\n":
            fails.append("the prefs file changed")
        self.check("rebind_shortcuts", fails)

        # A key held after it was captured, or that opened or closed the
        # overlay, repeats without doing anything else.
        def hold(key: str) -> list[str]:
            return [f"down:{key}", f"down:{key}", f"down:{key}", f"up:{key}"]

        r2, fails = run("rebind_held", [
            *open_page, *to_fullscreen, "press:ENTER",
            "down:ALT", *hold("BACKSPACE"), "up:ALT",
            *["press:UP"] * len(to_fullscreen), "press:ENTER", *hold("F8"),
            "press:ENTER", *hold("F8"),
            "press:ALT+BACKSPACE", *hold("F8")], ["+1D", "-1D"])
        ids = re.findall(r"\[HOST\] action id=(\w+)", r2["text"])
        if ids != ["settings", "fullscreen", "overlay"]:
            fails.append(f"host actions {ids}")
        saved2 = r2["dir"] / "prefs.shortcuts.ini"
        text = saved2.read_text(encoding="ascii") if saved2.is_file() else ""
        if ("fullscreen = Alt+Backspace, Alt+Enter\n" not in text or
                "overlay = F8\n" not in text):
            fails.append(f"saved {text!r}")
        if re.findall(r"\[UI\] (\w*(?:open|close))\b", r2["text"]) != \
                ["open", "close", "menu_open"]:
            fails.append("a held key toggled the overlay more than once")
        self.check("held_keys_act_once", fails)

        # The reference takes its shortcut and everything typed in it.  Its
        # shortcut closes it too, held keys act once, and it stays shut while
        # the settings are open.  Ctrl is released once, on opening.  Plain F1
        # and F2 still go to the game.
        r2, fails = run("reference", [
            "press:CTRL+F2", "press:T", "press:SPACE", "press:ENTER",
            "press:ESC", "press:CTRL+F2",
            "down:CTRL", *hold("F2"), "up:CTRL", "press:A", "press:ESC",
            "press:T", "press:CTRL+F9", "press:CTRL+F2", "press:ESC",
            "press:F1", "press:F2"],
            ["+1D", "-1D", "+1D", "-1D", "+14", "-14", "+1D", "-1D", "+3B", "-3B",
             "+3C", "-3C"])
        ids = re.findall(r"\[HOST\] action id=(\w+)", r2["text"])
        if ids != ["reference", "reference", "settings"]:
            fails.append(f"host actions {ids}")
        if "no topic describes" in r2["text"]:
            fails.append("a shortcut is missing from the reference")
        self.check("reference_shortcut", fails)

        # Held Esc leaves the shortcuts page and not the settings under it: the
        # first T still goes to the settings, and only the second to the game.
        r2, fails = run("esc_held", [
            *open_page, *hold("ESC"), "press:T", *hold("ESC"), "press:T"],
            ["+1D", "-1D", "+14", "-14"])
        if r2["text"].count("[UI] close") != 1:
            fails.append("held Esc did not close one level per press")
        self.check("held_esc_closes_one_level", fails)

        # Typing and Backspace do repeat: 3 letters more, then 5 fewer.
        r2, fails = run("text_held", [
            *via_menu, *["press:TAB"] * 4, "press:ENTER",
            "clip:guest-tracexy", "press:CTRL+V", *hold("X"),
            *["down:BACKSPACE"] * 5, "up:BACKSPACE", "press:ENTER"], [])
        if r2["prefs"].read_text(encoding="ascii") != "# c\nenhance = guest-trace\n":
            fails.append("held keys did not repeat in a text field")
        self.check("held_keys_repeat_in_text", fails)

        def again(name: str, events: list[str]) -> tuple[dict, list[str]]:
            r2 = self.run(name, [*g, "--prefs", str(r["prefs"])], env_extra=env,
                          seconds=4, ui_script=script(900, *events))
            return r2, re.findall(r"\[HOST\] action id=(\w+)", r2["text"])

        r2, ids = again("rebind_reload", ["press:F5", "press:F11", "press:F6",
                                          "press:F6"])
        fails = []
        if ids != ["fullscreen", "overlay"] or "[UI] menu_close" not in r2["text"]:
            fails.append(f"host actions {ids}")
        if guest_keys(r2["text"]) != ["+57", "-57"]:
            fails.append(f"guest keys {guest_keys(r2['text'])}")
        self.check("saved_shortcuts_after_restart", fails)

        # On a letter, the shortcut opens the reference and then types.
        saved.write_text("version = 1\nprofile = default\n\n[default]\n"
                         "reference = H\n", encoding="ascii")
        r2, ids = again("reference_letter", [
            *hold("H"), "press:H", "press:ESC", "press:T"])
        fails = []
        if ids != ["reference"]:
            fails.append(f"host actions {ids}")
        if guest_keys(r2["text"]) != ["+14", "-14"]:
            fails.append(f"guest keys {guest_keys(r2['text'])}")
        self.check("reference_on_a_letter", fails)

        # A file from a newer version: say so, use the defaults, leave it alone.
        saved.write_text("version = 9\n", encoding="ascii")
        r2, ids = again("rebind_newer", ["press:F9", "press:F9", "press:F11"])
        fails = []
        if ids != ["overlay", "fullscreen"]:
            fails.append(f"host actions {ids}")
        if "written by a newer version" not in r2["text"]:
            fails.append("no message about the file")
        if saved.read_text(encoding="ascii") != "version = 9\n":
            fails.append("the file changed")
        self.check("newer_shortcuts_file", fails)

        # A stall makes three keys overdue at once.  On the script clock they
        # still arrive one by one, and each hold is reached and reported.
        r = self.run("script_stall", g, seconds=4, env_extra={
            **env, "SIMEARTH_SCRIPT_HOLDS": "1100:window:7;1500:window:26;1900:window:1",
            "SIMEARTH_KEY_SCRIPT": "1200:1c0d;1600:1c0d;2000:1c0d"},
            ui_script="1000:stall:2500")
        fails = []
        times = [int(t) for t in re.findall(r"key 1C0D at (\d+) ms", r["text"])]
        if len(times) != 3 or any(not 0 <= t - w < 100
                                  for t, w in zip(times, (1200, 1600, 2000))):
            fails.append(f"keys at {times} ms of script time")
        held = re.findall(r"^\[SCRIPT\] hold (\S+) \d+ms", r["text"], re.M)
        if held != ["window:7", "window:26", "window:1"]:
            fails.append(f"holds {held}")
        if r["rc"] != 3:
            fails.append(f"exit {r['rc']} != 3")
        self.check("script_clock_after_stall", fails)

        r = self.run("script_bad_hold", g, env_extra={
            **env, "SIMEARTH_SCRIPT_HOLDS": "1100:windw:7"})
        self.check("script_bad_hold", [] if r["rc"] == 2 and
                   "bad script hold '1100:windw:7'" in r["text"] else
                   [f"exit {r['rc']}: {r['text'][-200:]}"])

        # SIMEARTH_KEYS goes straight to the guest, host shortcut keys too.
        r = self.run("scripted_keys", g, seconds=4, env_extra={
            **env, "SIMEARTH_KEYS": "4300 5700 5800",
            "SIMEARTH_KEY_PERIOD": "400"})
        fails = []
        if "[HOST] action" in r["text"] or "open" in "".join(re.findall(r"\[UI\] \w+", r["text"])):
            fails.append("a scripted key ran a host action")
        got = guest_keys(r["text"])
        if got != ["+43", "-43", "+57", "-57", "+58", "-58"]:
            fails.append(f"guest keys {got}")
        self.check("scripted_keys_bypass_shortcuts", fails)

        # Held F9 opens once.  Held Up repeats, from Close past Restart to Reset
        # all.  Held Enter opens that dialog and must not go on to cancel it.
        r, fails = run("key_repeat", [
            "down:F9", "down:F9", "down:F9", "up:F9", *via_menu[1:], "press:END",
            "down:UP", "down:UP", "up:UP", "press:DOWN", "down:ENTER",
            "down:ENTER", "down:ENTER", "up:ENTER"], [])
        for needle, want in (("[UI] menu_open", 1), ("[UI] menu_close", 0),
                             ("[UI] restart_confirm", 1),
                             ("[UI] restart_cancelled", 0)):
            if r["text"].count(needle) != want:
                fails.append(f"{r['text'].count(needle)}x {needle!r}, expected {want}")
        self.check("held_keys_activate_once", fails)

    def client_script(self, scale: int, view_w: int, view_h: int) -> str:
        """Open F9, click the Audio tab and Mute, open and cancel the restart dialog and close,
        with a snapshot of each state.  Positions are client px."""
        cx = view_w // 2 * scale
        top = 10            # the panel fills the height, less its margins
        # The rows share what the title, tabs, description and footer leave, but
        # get at least 10 px; then the list scrolls.
        rows, rows_h = overlay_rows.audio_rows(), view_h - 20 - 144
        row_h = max(10, min(18, rows_h // rows))
        tab_x = ((view_w - 560) // 2 + 8 + 74 + 28) * scale     # Audio
        tab_y = (top + 22 + 9) * scale
        row0 = top + 44
        mute = (row0 + 1 * row_h + row_h // 2) * scale
        # After End, which scrolls to the bottom.
        scrolled = max(0, rows * row_h - rows_h)
        restart = (row0 - scrolled + row_h // 2 +
                   (rows - 1 - overlay_rows.ups_from_end("RESTART")) * row_h) * scale
        # Confirm dialog: 420x146 centered, buttons 120x18 inset 12,10.
        cancel_x = ((view_w - 420) // 2 + 12 + 60) * scale
        cancel_y = ((view_h - 146) // 2 + 146 - 28 + 9) * scale
        return (f"600:snap:before;900:press:CTRL+F9;950:mouse:{tab_x}:{tab_y}:0:1;"
                f"970:mouse:{tab_x}:{tab_y}:0:0;1000:move:{cx}:{mute};"
                f"1100:mouse:{cx}:{mute}:0:1;1150:mouse:{cx}:{mute}:0:0;"
                f"1250:snap:list;1400:key:END;1500:mouse:{cx}:{restart}:0:1;"
                f"1550:mouse:{cx}:{restart}:0:0;1650:snap:confirm;"
                f"2000:mouse:{cancel_x}:{cancel_y}:0:1;"
                f"2050:mouse:{cancel_x}:{cancel_y}:0:0;"
                f"2100:key:F9;2200:snap:after")

    def check_client(self, name: str, r: dict, size: tuple[int, int],
                     scale: int, guest: tuple[int, int, int]) -> None:
        """guest = (guest px scale, x offset, y offset) in the client."""
        text, fails = r["text"], []
        if r["rc"] != 3:
            fails.append(f"exit {r['rc']} != 3")
        for needle in ("[UI] open", "[UI] tab id=audio",
                       "[UI] set mute=true source=prefs mode=live",
                       "[UI] restart_confirm", "[UI] restart_cancelled",
                       "[UI] close"):
            if needle not in text:
                fails.append(f"missing trace {needle!r}")
        if "[UI] restart_requested" in text:
            fails.append("Cancel requested a restart")
        img = {}
        for snap in ("before", "list", "confirm", "after"):
            path = r["dir"] / "work" / f"ui_{snap}.ppm"
            if not path.is_file():
                fails.append(f"missing snapshot {snap}")
                continue
            try:
                img[snap] = read_ppm(path)
            except ValueError as exc:
                fails.append(str(exc))
                continue
            if img[snap][:2] != size:
                fails.append(f"{snap} is {img[snap][:2]}, expected {size}")
        if len(img) == 4 and not any("expected" in f for f in fails):
            k, gx, gy = guest
            rect = (gx, gy, size[0] - 2 * gx, size[1] - 2 * gy)
            for snap in ("before", "after"):
                fails += [f"{snap}: {f}"
                          for f in pure_guest(img[snap], k, rect)]
            view = (size[0] // scale, size[1] // scale)
            for snap, pw, ph in (("list", 560, view[1] - 20), ("confirm", 420, 146)):
                x = (view[0] - pw) // 2 * scale
                y = (view[1] - ph) // 2 * scale
                # The border is scale px thick, at the expected client px.
                for d in range(scale):
                    if pixel(img[snap], x + 40 * scale, y + d) != PANEL_BORDER:
                        fails.append(f"{snap}: panel border not at {x},{y + d}")
                if pixel(img[snap], x + 40 * scale, y + scale) == PANEL_BORDER:
                    fails.append(f"{snap}: border thicker than {scale} px")
                if WHITE not in colors(img[snap][2]):
                    fails.append(f"{snap}: no title text")
        self.check(name, fails)

    def run_assist_cases(self) -> None:
        """Input assists (issue #63) through the backend's own key and mouse
        handlers.  The game must get what ordinary input would give it."""
        g = ["--game-dir", str(self.game)]
        env = {"SIMEARTH_SOUND": "none", "SIMEARTH_SCRIPT_HOLDS": "850:window:7"}

        def run(name: str, args: list[str], events: list, body: str = "# c\n"):
            t, script = 900, []
            for e in events:
                if isinstance(e, int):
                    t += e
                else:
                    script.append(f"{t}:{e}")
                    t += 60
            r = self.run(name, g + args, prefs_body=body, env_extra=env,
                         seconds=t // 1000 + 3, ui_script=";".join(script))
            r["keys"] = [("+" if kind == "make" else "-") + scan + ascii_
                         for kind, scan, ascii_ in re.findall(
                             r"\[IRQ09\] (make|break) scan=(\w+) ascii=(\w+)",
                             r["text"])]
            r["mouse"] = [("+" if way == "down" else "-") + "LR"[int(b)]
                          for b, way in re.findall(
                              r"\[HOST\] mouse button (\d) (down|up) at", r["text"])]
            return r, [] if r["rc"] == 3 else [f"exit {r['rc']} != 3"]

        # The middle and side buttons do nothing until a shortcut has them.
        extra = [f"button:100:100:{b}:{down}" for b in (2, 3, 4) for down in (1, 0)]
        r, fails = run("extra_buttons", [], [*extra, "press:K"])
        if r["keys"] != ["+256B", "-2500"] or r["mouse"]:
            fails.append(f"keys {r['keys']}, mouse {r['mouse']}")
        if "[HOST] action" in r["text"] or "[UI] menu_open" in r["text"]:
            fails.append("a button did something")
        self.check("assist_extra_buttons", fails)

        sticky = ["--sticky-modifiers"]

        # One key after the other gives the game the same as the chord.
        for name, mods, key in (("ctrl", ["CTRL"], "K"), ("shift", ["SHIFT"], "K"),
                                ("shift_digit", ["SHIFT"], "2"), ("alt", ["ALT"], "K"),
                                ("ctrl_shift", ["CTRL", "SHIFT"], "K")):
            plain, fails = run(f"chord_{name}", [], [
                *(f"down:{m}" for m in mods), f"press:{key}",
                *(f"up:{m}" for m in reversed(mods)), "press:K"])
            r, more = run(f"sticky_{name}", sticky,
                          [*(f"press:{m}" for m in mods), f"press:{key}", "press:K"])
            fails += more
            # In SDL builds the script types "2" with Shift; a keyboard types "@".
            plain["keys"] = ["+0340" if k == "+0332" else k for k in plain["keys"]]
            if len(plain["keys"]) != 2 * len(mods) + 4 or r["keys"] != plain["keys"]:
                fails.append(f"sticky {r['keys']}, chord {plain['keys']}")
            self.check(f"assist_sticky_{name}", fails)

        # Locked until pressed again, and with a click instead of a key.
        r, fails = run("sticky_lock", sticky, [
            "press:SHIFT", "press:SHIFT", "press:K", "press:K", "press:SHIFT",
            "press:K", "press:SHIFT", "click:320:340", 200, "press:K"])
        got = [k for k in r["keys"] if k[0] == "+" or k[1:3] == "2A"]
        want = ["+2A00", "+254B", "+254B", "-2A00", "+256B", "+2A00", "-2A00", "+256B"]
        if got != want or r["mouse"] != ["+L", "-L"]:
            fails.append(f"keys {got}, want {want}; mouse {r['mouse']}")
        self.check("assist_sticky_lock_and_click", fails)

        # Lovelock's shortcuts see it too; focus loss and pages let go.
        for name, events, want in (
                ("focus", ["press:CTRL", "window:blur", "window:focus", "press:K"],
                 ["+1D00", "-1D00", "+256B", "-2500"]),
                ("alt_focus", ["press:ALT", "window:blur", "window:focus", "press:K"],
                 ["+256B", "-2500"]),
                ("page", ["press:CTRL", "press:F9", "press:ESC", "press:K"],
                 ["+1D00", "-1D00", "+256B", "-2500"])):
            r, fails = run(f"sticky_{name}", sticky, events)
            if r["keys"] != want:
                fails.append(f"keys {r['keys']}, want {want}")
            if name == "page" and "[UI] open" not in r["text"]:
                fails.append("Ctrl, then F9 did not open the settings")
            self.check(f"assist_sticky_{name}", fails)

        def btn(b, down):
            return f"button:320:340:{b}:{down}"

        right = [btn(1, 1), btn(1, 0)]
        left = [btn(0, 1), btn(0, 0)]
        for name, args, events, want in (
                ("off", [], [*right, *right, btn(0, 1), 900, btn(0, 0)],
                 "+R -R +R -R +L -L"),
                ("right", ["--toggle-right-click"], [*right, 500, *right, *left],
                 "+R -R +L -L"),
                ("right_focus", ["--toggle-right-click"],
                 [*right, "window:blur", "window:focus", *right, *right], "+R +R -R"),
                ("right_page", ["--toggle-right-click"],
                 [*right, "press:F9", "press:F9", *right, *right], "+R +R -R"),
                ("drag", ["--drag-lock", "500"],
                 [*left, btn(0, 1), 600, btn(0, 0), 500, *left, *left],
                 "+L -L +L -L +L -L")):
            r, fails = run(f"mouse_{name}", args, events)
            if " ".join(r["mouse"]) != want:
                fails.append(f"mouse {r['mouse']}, want {want}")
            if name.endswith(("focus", "page")) and \
                    r["text"].count("focus-lost release mouse buttons=0x2") != 1:
                fails.append("the held button was not released")
            self.check(f"assist_mouse_{name}", fails)

        # Repeats are presses only, with one release, as from a PC keyboard.
        r, fails = run("repeat", ["--key-repeat", "10", "--key-repeat-delay", "300"],
                       ["down:K", 900, "up:K", 500, "down:ENTER", 900, "up:ENTER"])
        k = [x for x in r["keys"] if x[1:3] == "25"]
        if not 5 <= len(k) <= 9 or k != ["+256B"] * (len(k) - 1) + ["-2500"]:
            fails.append(f"K: {k}")
        if r["keys"].count("+1C0D") != 1:
            fails.append("Enter repeated")
        self.check("assist_repeat", fails)
        r, fails = run("repeat_off", [], ["down:K", 900, "up:K"])
        if r["keys"] != ["+256B", "-2500"]:
            fails.append(f"keys {r['keys']} by default")
        self.check("assist_repeat_off", fails)

        # Settings file, then environment, then command line; quiet by default.
        body = ("sticky_modifiers = on\ntoggle_right_click = on\ndrag_lock = 400\n"
                "double_click = 700\nkey_repeat = 5\nkey_repeat_delay = 300\n")
        over = {"SIMEARTH_STICKY_MODIFIERS": "0", "SIMEARTH_DRAG_LOCK": "600",
                "SIMEARTH_KEY_REPEAT": "10"}
        cli = ["--drag-lock", "800", "--no-toggle-right-click",
               "--double-click", "1100", "--key-repeat-delay", "600"]
        fails = []
        for args, prefs, extra, want in (
                ([], "# c\n", {}, []),
                ([], body, {}, ["sticky=1 right=1 drag=400 double=700 repeat=5/300"]),
                ([], body, over,
                 ["sticky=0 right=1 drag=600 double=700 repeat=10/300"]),
                (cli, body, over,
                 ["sticky=0 right=0 drag=800 double=1100 repeat=10/600"])):
            r = self.run("assist_options", g + args, prefs_body=prefs,
                         env_extra={**env, **extra}, seconds=1)
            got = re.findall(r"\[HOST\] assists ([^\r\n]+)", r["text"])
            if got != want:
                fails.append(f"{got}, want {want}")
        self.check("assist_options", fails)

    def run_mute_cases(self) -> None:
        """Focus and minimize events through ui_wndproc / the SDL event handler."""
        g = ["--game-dir", str(self.game)]

        def run(name: str, events: list[str], want: list[str], args: list[str],
                body: str) -> tuple[dict, list[str]]:
            script = ";".join(f"{900 + 60 * i}:{e}" for i, e in enumerate(events))
            r = self.run(name, g + args, prefs_body=body, seconds=4, ui_script=script)
            fails = [] if r["rc"] == 3 else [f"exit {r['rc']} != 3"]
            count = len(events) + 3 * events.count("press:CTRL+F9")
            if f"[UI] script_events={count}" not in r["text"]:
                fails.append("not every event was accepted")
            got = ["".join(m) for m in re.findall(
                r"\[HOST\] mute user=(\d) focus=(\d) minimized=(\d)", r["text"])]
            if got != want:
                fails.append(f"user/focus/minimized {got}, expected {want}")
            return r, fails

        focus = ["--enhance", "mute-focus"]
        on = "mute_minimized = on\n"
        blur, back = "window:blur", "window:focus"
        down, up = "window:minimize", "window:restore"
        # Every order that ends active and restored, each event sent twice.
        orders = [(blur, down, back, up), (blur, down, up, back),
                  (down, blur, back, up), (down, blur, up, back)]
        codes = {blur: (1, 1), back: (1, 0), down: (2, 1), up: (2, 0)}
        events, want = [], []
        for order in orders:
            state = [0, 0, 0]
            for e in order:
                state[codes[e][0]] = codes[e][1]
                events += [e, e]
                want.append("".join(map(str, state)))
        r, fails = run("mute_orders", events, want, focus, on)
        self.check("mute_every_window_order", fails)

        _, fails = run("mute_minimized_only", [blur, down, back, up], ["001", "000"],
                       [], on)
        self.check("mute_minimized_without_mute_focus", fails)

        r, fails = run("mute_defaults", [blur, down, back, up], [], [], "# c\n")
        if "[ENH]" in r["text"]:
            fails.append("enhancement output by default")
        self.check("window_events_default_inert", fails)

        # Mute changed in F9 while unfocused: kept, saved, and never audible.
        page = ["press:CTRL+F9", "key:TAB", "key:DOWN"]
        r, fails = run("mute_user_unfocused",
                       [*page, "snap:active", blur, "snap:inactive", "key:ENTER", back,
                        blur, "key:ENTER", back],
                       ["010", "100", "110", "000"], focus, "# c\nmute = off\n")
        lines = re.findall(r"\[ENH\] mute-focus ([^\r\n]*)", r["text"])
        if lines != ["focus=lost muted=1 saved=0", "focus=gained muted=1",
                     "focus=lost muted=1 saved=1", "focus=gained muted=0"]:
            fails.append(f"mute-focus lines {lines}")
        applied = re.findall(r"\[UI\] apply id=mute value=(\d)", r["text"])
        if applied != ["1", "0"]:
            fails.append(f"applied mute {applied}")
        if r["prefs"].read_text(encoding="ascii") != "# c\nmute = false\n":
            fails.append("prefs hold something other than the user's mute")
        img = [r["dir"] / "work" / f"ui_{n}.ppm" for n in ("active", "inactive")]
        if not all(p.is_file() for p in img) or img[0].read_bytes() == img[1].read_bytes():
            fails.append("F9 does not show why it is silent")
        self.check("mute_changed_while_unfocused", fails)

        # The option itself works at once, also on a window that is minimized.
        r, fails = run("mute_option_live",
                       [*page, "key:DOWN", down, "key:ENTER", "key:ENTER", up,
                        "key:ENTER", down, up], ["001", "000", "001", "000"], [], "# c\n")
        if r["prefs"].read_text(encoding="ascii") != "# c\nmute_minimized = true\n":
            fails.append("prefs do not hold mute_minimized = true")
        self.check("mute_minimized_live", fails)

    def run_output_cases(self) -> None:
        """Output device and latency.  Headless runs open no device, so choosing
        among real ones is left to audio_mixer_test.py."""
        g = ["--game-dir", str(self.game)]
        script = ("900:press:CTRL+F9;950:key:TAB;" + overlay_rows.downs("audio_device", 1000) +
                  "1150:snap:row;1200:key:ENTER;1250:snap:page;1300:key:ENTER;"
                  "1350:key:ESC;1400:key:DOWN;1450:key:ENTER;1500:snap:latency;"
                  "1550:key:F9")
        r = self.run("output_page", g, prefs_body="# c\n", seconds=3, ui_script=script)
        fails = [] if r["rc"] == 3 else [f"exit {r['rc']} != 3"]
        text = r["text"]
        if "[UI] apply id=audio_latency value=high" not in text:
            fails.append("latency was not applied")
        if "id=audio_device" in text:
            fails.append("the unchanged device was saved, or its text field opened")
        if "[AUDIO] output" in text:
            fails.append("a headless run used an output device")
        if r["prefs"].read_text(encoding="ascii") != "# c\naudio_latency = high\n":
            fails.append("prefs do not hold just audio_latency = high")
        img = [r["dir"] / "work" / f"ui_{n}.ppm" for n in ("row", "page", "latency")]
        if not all(p.is_file() for p in img) or \
                len({p.read_bytes() for p in img}) != len(img):
            fails.append("the page or the new value was not drawn")
        self.check("output_page", fails)

        r = self.run("output_args", g + ["--audio-device", "No such device"],
                     prefs_body="audio_device = {1.2}.{3} Headphones\n"
                                "audio_latency = low\n", seconds=1)
        self.check("output_missing_device_boots",
                   [] if r["rc"] == 3 else [f"exit {r['rc']} != 3"])

    def display_case(self, name: str, opts: dict[str, str], size: tuple[int, int],
                     rect: tuple[int, int, int, int], *, env: dict,
                     args: list[str] | None = None, extra: str = "",
                     body: str = "", needles: tuple[str, ...] = (),
                     curve: int = 0) -> tuple:
        """Boot with display settings, snapshot the client area and click guest
        pixels through the backend's own mouse handler.  rect is where the
        640x350 game frame must be; everything else must be black."""
        x0, y0, rw, rh = rect
        # Guest points near all corners and in the middle -> client px.
        points = [(3, 340), (636, 340), (636, 200), (3, 200), (320, 170)]
        at = [(x0 + int((gx + .5) * rw / 640), y0 + int((gy + .5) * rh / 350))
              for gx, gy in points]
        if curve:       # where a curved screen shows them (docs/VIDEO.md)
            for i, (gx, gy) in enumerate(points):
                fu, fv = (gx + .5) / 320 - 1, (gy + .5) / 175 - 1
                u, v = fu, fv
                for _ in range(20):
                    u = fu / (1 + curve / 1000 * v * v)
                    v = fv / (1 + curve / 1000 * u * u)
                at[i] = (x0 + int((u + 1) * rw / 2), y0 + int((v + 1) * rh / 2))
            args = [*(args or []), f"--crt-curvature={curve}"]
        script = "500:snap:first;" + extra + "".join(
            f"{1500 + 40 * i}:click:{x}:{y};" for i, (x, y) in enumerate(at))
        # The border counts as the nearest edge pixel.
        script += "1800:click:0:0;1900:snap:shot;1900:shot:save"
        cli = [f"--display-{k}={v}" for k, v in opts.items()]
        r = self.run("display_" + name, ["--game-dir", str(self.game)] +
                     (args or []) + cli, prefs_body=body or "# none\n",
                     env_extra=env, ui_script=script, seconds=5)
        text, fails = r["text"], []
        if r["rc"] != 3:
            fails.append(f"exit {r['rc']} != 3")
        fails += [f"missing trace {n!r}" for n in needles if n not in text]
        clicks = [(int(a), int(b)) for a, b in re.findall(
            r"mouse button 0 down at (-?\d+),(-?\d+)", text)]
        want = points + [(0, 0)]
        tol = 0 if rw % 640 == 0 and rh % 350 == 0 else 1
        if len(clicks) != len(want) or any(
                abs(a - c) > tol or abs(b - d) > tol
                for (a, b), (c, d) in zip(clicks, want)):
            fails.append(f"clicks reached {clicks}, expected {want}")
        img = None
        try:
            img = read_ppm(r["dir"] / "work" / "ui_shot.ppm")
        except (OSError, ValueError) as exc:
            fails.append(f"snapshot: {exc}")
        if img and img[:2] != size:
            fails.append(f"client is {img[:2]}, expected {size}")
            img = None
        if img:
            w, h, px = img
            row = w * 3
            lines = [px[y * row:(y + 1) * row] for y in range(h)]
            seen_y = [y for y, line in enumerate(lines) if any(line)]
            if (seen_y[0], seen_y[-1] + 1) != (y0, y0 + rh):
                fails.append(f"picture rows {seen_y[0]}..{seen_y[-1] + 1}, "
                             f"expected {y0}..{y0 + rh}")
            used = 0                                # columns lit in any row
            for line in lines:
                used |= int.from_bytes(line, "little")
            lit = [x for x in range(w) if used >> (24 * x) & 0xFFFFFF]
            if (lit[0], lit[-1] + 1) != (x0, x0 + rw):
                fails.append(f"picture columns {lit[0]}..{lit[-1] + 1}, "
                             f"expected {x0}..{x0 + rw}")
        # F12 is taken before presentation: always the plain 640x350 frame.
        shots = list((r["dir"] / "work").glob("screenshot_*.png"))
        if len(shots) != 1 or shots[0].read_bytes()[16:24] != \
                (640).to_bytes(4, "big") + (350).to_bytes(4, "big"):
            fails.append("F12 screenshot is not the 640x350 game frame")
        return img, fails

    def run_display_cases(self) -> None:
        """Non-default filter, aspect and scaling (docs/VIDEO.md section 6)."""
        def headless(spec: str) -> dict:
            return {"SIMEARTH_UI_CLIENT": spec}

        # name, settings, client, expected frame rectangle, look
        cases = [
            ("aspect_window", {"aspect": "4:3"}, "1280x960", (0, 0, 1280, 960), "flat"),
            ("aspect_bars", {"aspect": "4:3"}, "1280x700", (173, 0, 933, 700), "flat"),
            ("aspect_full", {"aspect": "4:3"}, "1920x1080:full",
             (320, 60, 1280, 960), "flat"),
            ("aspect_full_small", {"aspect": "4:3"}, "1366x768:full",
             (171, 0, 1024, 768), "flat"),
            ("aspect_full_fit", {"aspect": "4:3", "scaling": "fit", "filter": "sharp"},
             "1920x1080:full", (240, 0, 1440, 1080), "blend"),
            ("stretch_full", {"aspect": "stretch"}, "1920x1080:full",
             (0, 0, 1920, 1080), "flat"),
            ("integer_window", {"scaling": "integer"}, "1285x703",
             (2, 1, 1280, 700), "exact"),
            ("fit_full", {"scaling": "fit"}, "1366x768:full", (0, 10, 1366, 747), "flat"),
            ("sharp_exact", {"filter": "sharp"}, "1280x700", (0, 0, 1280, 700), "exact"),
            ("sharp_uneven", {"filter": "sharp"}, "1000x600", (0, 0, 1000, 600), "blend"),
            ("crt_window", {"filter": "crt"}, "1280x700", (0, 0, 1280, 700), "scan"),
            ("crt_full", {"filter": "crt", "aspect": "4:3"}, "2560x1440:full",
             (320, 0, 1920, 1440), "scan"),
            ("crt_curved", {"filter": "crt", "aspect": "4:3"}, "2560x1440:full",
             (320, 0, 1920, 1440), "curved"),
            ("crt_all_off", {"filter": "crt"}, "1280x700", (0, 0, 1280, 700), "exact"),
            ("gamma", {}, "1280x700", (0, 0, 1280, 700), "gamma"),
            ("palette", {}, "1280x700", (0, 0, 1280, 700), "palette"),
        ]
        off = [f"--crt-{k}=0" for k in ("scanlines", "mask", "softness")]
        extra = {"crt_all_off": off, "gamma": ["--gamma=50"],
                 "palette": ["--palette=deuteranopia"]}
        table = (ROOT / "src/recomp/host/host_palette.c").read_text("utf-8")
        sets = [{bytes.fromhex(v) for v in re.findall(r"0x(\w{6})", part)} for part in
                re.findall(r"\n    \{ +/\*.*?\n    \}", table, re.S)]
        for name, opts, spec, rect, look in cases:
            w, h = (int(v) for v in spec.split(":")[0].split("x"))
            img, fails = self.display_case(name, opts, (w, h), rect,
                                           env=headless(spec), args=extra.get(name),
                                           curve=100 if look == "curved" else 0)
            if img:
                n = len(colors(img[2]))
                if look == "exact":
                    fails += pure_guest(img, 2, rect)
                elif look == "flat" and n > 17:
                    fails.append(f"nearest made {n} colors")
                elif look == "gamma":
                    # The same few colors, but light grey (170) is lighter now.
                    levels = {v for c in colors(img[2]) for v in c}
                    if n > 17 or 170 in levels or 195 not in levels:
                        fails.append(f"{n} colors, levels {sorted(levels)}")
                elif look == "palette":
                    extra_colors = {bytes(c) for c in colors(img[2])} - sets[2]
                    if len(sets) != 5 or extra_colors or n < 8:
                        fails.append(f"{n} colors, not of the set: {extra_colors}")
                elif look == "curved":
                    corners = [(x, y) for x in (rect[0], rect[0] + rect[2] - 1)
                               for y in (0, h - 1)]
                    if any(any(pixel(img, x, y)) for x, y in corners):
                        fails.append("the corners are not black")
                elif look == "blend" and n <= 17:
                    fails.append("no blended pixels")
                elif look == "scan":
                    # Grey desktop at the right edge of the frame, one game row
                    # below the menu bar: bright and dark output rows.
                    x = rect[0] + rect[2] - 9
                    k = rect[3] // 350
                    y = rect[1] + 20 * rect[3] // 350
                    lum = [sum(sum(pixel(img, x + d, y + j)) for d in range(3))
                           for j in range(k)]
                    if max(lum) - min(lum) < 60:
                        fails.append(f"no scanlines: {lum}")
            self.check("display_" + name, fails)

        if b"SDL2" not in self.exe.read_bytes():
            print("SKIP display_sdl_*: not an SDL2 build")
            return
        # Real window code on SDL's dummy driver: the window opens at the 4:3
        # size, and changing the setting with F9 resizes it at once.
        env = {"SIMEARTH_HEADLESS": None, "SDL_VIDEODRIVER": "dummy",
               "SDL_AUDIODRIVER": "dummy", "SIMEARTH_SOUND": "none"}
        img, fails = self.display_case(
            "sdl_open", {"aspect": "4:3", "filter": "crt"}, (640, 480),
            (0, 0, 640, 480), env=env, args=["--scale", "1"],
            needles=("virtual UI 640x350 physical=1 client=640x480",))
        self.check("display_sdl_open", fails)
        # Right = next value; Shift+Tab goes from Display, the first tab, to
        # Picture, the last.
        down = overlay_rows.downs
        keys = (["DOWN"] * down("display_aspect", 0).count("DOWN") + ["RIGHT", "BACKTAB"] +
                ["DOWN"] * down("display_filter", 0).count("DOWN") + ["RIGHT"] +
                ["DOWN"] * down("gamma", 0).count("DOWN") + ["RIGHT", "F9"])
        img, fails = self.display_case(
            "sdl_live", {}, (1280, 960), (0, 0, 1280, 960), env=env,
            args=["--scale", "2"], body="# mine\n",
            extra="670:press:CTRL+F9;" + "".join(f"{700 + 30 * i}:key:{k};" for i, k in enumerate(keys)),
            needles=("client=1280x700", "client=1280x960",
                     "[UI] set display_filter=sharp source=prefs mode=live",
                     "[UI] set display_aspect=4:3 source=prefs mode=live",
                     "[UI] set gamma=10 source=prefs mode=live"))
        saved = (self.work / "display_sdl_live" / "prefs.ini").read_text("ascii")
        if saved != "# mine\ndisplay_aspect = 4:3\ndisplay_filter = sharp\ngamma = 10\n":
            fails.append(f"prefs are {saved!r}")
        if img and len(colors(img[2])) <= 17:
            fails.append("sharp filter was not applied live")
        self.check("display_sdl_live", fails)
        # The game switches to 320x200 while fullscreen (1024x768 here): the
        # canvas must be chosen again for that mode's pixels.
        mode_dir = self.work / "display_mode_game"
        make_game_dir(mode_dir, self.game, "e", True)
        r = self.run("display_sdl_mode",
                     ["--game-dir", str(mode_dir), "--substitute-resources",
                      "--fullscreen", "--display-aspect=4:3"],
                     prefs_body="# none\n", env_extra=env, ui_script="500:snap:a",
                     seconds=4)
        want = "virtual UI 512x320 physical=2 client=1024x768 native=320x200"
        self.check("display_sdl_mode", [] if want in r["text"] else
                   [f"missing {want!r}; have " + ", ".join(sorted(set(
                       re.findall(r"virtual UI .*", r["text"]))))])

    def run_look_cases(self) -> None:
        """Menu contrast and text size: from the settings, live, from the system
        and never in the game's own picture."""
        g = ["--game-dir", str(self.game)]

        def border(img: tuple[int, int, bytes], scale: int) -> bytes | None:
            """The color of the settings panel's top edge if it is where a view
            of this scale has it."""
            w, h, _px = img
            v = (w // scale, h // scale)
            small = v[0] < 380 or v[1] < 240
            pw = min(560, v[0] - (8 if small else 20))
            x, y = (v[0] - pw) // 2 * scale + 40 * scale, (4 if small else 10) * scale
            edge = {pixel(img, x, y + d) for d in range(scale)}
            inside = pixel(img, x, y + scale)
            return edge.pop() if len(edge) == 1 and inside not in edge | {WHITE} else None

        def look(name: str, script: str, wants: dict[str, tuple[int, bytes]],
                 text: list[str], body: str = "# none\n", args: list[str] = [],
                 env: dict | None = None) -> None:
            r = self.run("look_" + name, g + args, prefs_body=body, ui_script=script,
                         env_extra={"SIMEARTH_UI_CLIENT": "1280x700", **(env or {})},
                         seconds=5)
            fails = [] if r["rc"] == 3 else [f"exit {r['rc']} != 3"]
            for snap, (scale, color) in wants.items():
                img = read_ppm(r["dir"] / "work" / f"ui_{snap}.ppm")
                got = border(img, scale)
                if got != color:
                    fails.append(f"{snap}: panel edge {got} at {scale}x, wanted {color}")
            for t in text:
                if t not in r["text"]:
                    fails.append(f"missing {t!r}")
            if not text and "[UI] look " in r["text"]:
                fails.append("the default look left a trace")
            after = r["dir"] / "work" / "ui_after.ppm"
            if after.is_file():
                fails += pure_guest(read_ppm(after), 2, (0, 0, 1280, 700))
            self.check("look_" + name, fails)

        shot = "900:press:CTRL+F9;1000:snap:page"
        look("default", shot, {"page": (2, PANEL_BORDER)}, [])
        both = "[UI] look high_contrast=1 large_text=1"
        look("prefs", shot, {"page": (4, WHITE)}, [both],
             body="ui_contrast = high\nui_text_size = large\n")
        look("system", shot, {"page": (4, WHITE)}, [both],
             env={"SIMEARTH_SYSTEM_LOOK": "contrast,large"})
        look("normal_beats_system", shot, {"page": (4, PANEL_BORDER)},
             ["[UI] look high_contrast=0 large_text=1"],
             args=["--ui-contrast", "normal"],
             env={"SIMEARTH_SYSTEM_LOOK": "contrast,large"})
        # Live, one after the other, and back; the game looks the same afterwards.
        contrast = overlay_rows.downs("ui_contrast", 1000)
        look("live", "900:press:CTRL+F9;" + contrast +
             "1200:key:LEFT;1250:snap:high;1300:key:DOWN;1320:key:LEFT;1350:snap:both;"
             "1400:key:RIGHT;1450:snap:contrast;1500:press:CTRL+F9;1700:snap:after",
             {"high": (2, WHITE), "both": (4, WHITE), "contrast": (2, WHITE)},
             ["[UI] set ui_contrast=high source=prefs mode=live",
              "[UI] set ui_text_size=large source=prefs mode=live", both,
              "[UI] look high_contrast=1 large_text=0"])

    def run_language_cases(self) -> None:
        """Lovelock's language (#75): the setting, the system's, live, and what the
        voice says.  The game's own picture never changes."""
        def lang(name: str, script: str, wants: list[str], never: list[str] = [],
                 body: str = "", args: list[str] = [], env: dict | None = None) -> Path:
            r = self.run("lang_" + name, ["--game-dir", str(self.game), *args],
                         prefs_body="speech = on\n" + body, ui_script=script,
                         env_extra={"SIMEARTH_UI_CLIENT": "1280x700", **(env or {})},
                         seconds=5)
            said = "\n".join(x for x in r["text"].splitlines() if "[SPEECH] say" in x)
            fails = [] if r["rc"] == 3 else [f"exit {r['rc']} != 3"]
            fails += [f"not said: {t!r}" for t in wants if t not in said]
            fails += [f"said: {t!r}" for t in never if t in said]
            after = r["dir"] / "work" / "ui_after.ppm"
            if after.is_file():
                fails += pure_guest(read_ppm(after), 2, (0, 0, 1280, 700))
            self.check("lang_" + name, fails)
            return r["dir"] / "work"

        shot = "900:press:CTRL+F9;1000:snap:page"
        english, german = ["Settings", ", tab"], ["Einstellungen", ", Seite"]
        en = lang("default", shot, english, german)
        de = lang("prefs", shot, german, english, body="language = de\n")
        if (en / "ui_page.ppm").read_bytes() == (de / "ui_page.ppm").read_bytes():
            self.check("lang_drawn", ["the page looks the same in German"])
        system = {"SIMEARTH_SYSTEM_LANGUAGE": "de_AT.UTF-8"}
        lang("system", shot, german, english, body="language = auto\n", env=system)
        lang("default_not_system", shot, english, german, env=system)
        lang("other_system", shot, english, german, body="language = auto\n",
             env={"SIMEARTH_SYSTEM_LANGUAGE": "fr_FR.UTF-8"})
        lang("cli_beats_prefs", shot, english, german, args=["--language", "en"],
             body="language = de\n")
        # Live: en, then de, then back to en.
        lang("live", "900:press:CTRL+F9;" + overlay_rows.downs("language", 1000) +
             "1200:key:RIGHT;1300:key:UP;1350:key:DOWN;1450:key:LEFT;1550:key:UP;"
             "1650:press:CTRL+F9;1850:snap:after",
             ["Language", "Sprache", "Menu text size", "Menüschrift"])

    def run_pointer_cases(self) -> None:
        """Pointer speed, ring and size (issue #50), with a simulated system
        pointer that the backend's own motion handler reads and sets."""
        g = ["--game-dir", str(self.game)]
        client = {"SIMEARTH_UI_CLIENT": "1280x700"}

        def run(name: str, args: list[str], events: list[str], body: str = "# c\n"):
            script = ";".join(f"{1500 + 60 * i}:{e}" for i, e in enumerate(events))
            r = self.run(name, g + args, prefs_body=body, seconds=5,
                         env_extra=client, ui_script=script)
            moves = [tuple(map(int, m)) for m in re.findall(
                r"\[HOST\] pointer (-?\d+),(-?\d+) -> (-?\d+),(-?\d+)", r["text"])]
            return r, moves, [] if r["rc"] == 3 else [f"exit {r['rc']} != 3"]

        # Fractions add up; without the focus or behind a page nothing is scaled.
        _, moves, fails = run("pointer_speed", ["--pointer-speed", "50"], [
            "motion:-101:0", "motion:-1:0", "motion:-10:40", "window:blur",
            "motion:20:0", "window:focus", "motion:20:0", "motion:20:0",
            "press:CTRL+F9", "motion:30:0", "key:F9", "motion:0:9", "motion:0:10"])
        want = [(640, 350, 640, 350), (539, 350, 590, 350), (589, 350, 589, 350),
                (579, 390, 584, 370), (624, 370, 624, 370), (644, 370, 634, 370),
                (664, 379, 664, 379), (664, 389, 664, 384)]
        if moves != want:
            fails.append(f"moves {moves}, expected {want}")
        self.check("pointer_speed", fails)

        # The aids are drawn at the game's pointer, and only for the player.
        events = ["motion:41:30", "motion:0:0", "motion:0:0", "motion:0:0",
                  "snap:shot", "shot:save"]
        img, shots = {}, {}
        for name, args in (("off", []), ("ring", ["--pointer-halo"]),
                           ("huge", ["--pointer-size", "huge"])):
            r, moves, fails = run("pointer_" + name, args, events)
            if moves:
                fails.append("the default speed touched the system pointer")
            png = list((r["dir"] / "work").glob("screenshot_*.png"))
            try:
                img[name] = read_ppm(r["dir"] / "work" / "ui_shot.ppm")
                shots[name] = png[0].read_bytes()
            except (OSError, ValueError, IndexError) as exc:
                fails.append(f"no picture: {exc}")
            if name != "off" and name in shots and "off" in shots:
                if shots[name] != shots["off"]:
                    fails.append("the screenshot differs")
                a, b, w = img["off"][2], img[name][2], img["off"][0]
                diff = [i // 3 for i in range(0, len(a), 3) if a[i:i + 3] != b[i:i + 3]]
                box = (min(i % w for i in diff), diff[0] // w,
                       max(i % w for i in diff), diff[-1] // w) if diff else None
                # The game's pointer: client px / 2, and its 4 px margin.
                x, y = 681 // 2 * 2, 380 // 2 * 2
                near = box and (abs((box[0] + box[2]) / 2 - x) <= 8 and
                                abs((box[1] + box[3]) / 2 - y) <= 8 and
                                50 <= box[2] - box[0] <= 64
                                if name == "ring" else
                                abs(box[0] - x) <= 8 and abs(box[1] - y) <= 8 and
                                60 <= box[2] - box[0] <= 96)
                if not near:
                    fails.append(f"drawn at {box}, pointer at {x},{y}")
            self.check("pointer_" + name, fails)

        # Switched on in the settings: works at once and is saved.
        r, _, fails = run("pointer_live", [], [
            "motion:41:30", "snap:before", "press:CTRL+F9", "key:TAB", "key:TAB",
            *["key:DOWN"] * overlay_rows.downs("pointer_halo", 0).count(";"), "key:ENTER", "key:ESC",
            "motion:0:0", "snap:after"])
        pics = [r["dir"] / "work" / f"ui_{n}.ppm" for n in ("before", "after")]
        if not all(p.is_file() for p in pics) or \
                pics[0].read_bytes() == pics[1].read_bytes():
            fails.append("no ring after switching it on")
        if r["prefs"].read_text(encoding="ascii") != "# c\npointer_halo = true\n":
            fails.append("prefs: " + repr(r["prefs"].read_text(encoding="ascii")))
        self.check("pointer_live", fails)

    def run_client_cases(self) -> None:
        """The backend compositor at several client areas."""
        g = ["--game-dir", str(self.game)]
        body = "mute = off\n"

        # Without a window: GDI memory DCs in a Win32 build, the software
        # stand-in elsewhere.
        for label, spec, size, scale, guest in [
            ("640x350", None, (640, 350), 1, (1, 0, 0)),
            ("1280x700", "1280x700", (1280, 700), 2, (2, 0, 0)),
            ("1920x1050", "1920x1050", (1920, 1050), 3, (3, 0, 0)),
            ("fullscreen_1920x1080", "1920x1080:full", (1920, 1080), 3,
             (3, 0, 15)),
            ("fullscreen_2560x1440", "2560x1440:full", (2560, 1440), 4,
             (4, 0, 20)),
        ]:
            env = {"SIMEARTH_UI_CLIENT": spec} if spec else {}
            view = (size[0] // scale, size[1] // scale)
            r = self.run("client_" + label, g, prefs_body=body, env_extra=env,
                         ui_script=self.client_script(scale, *view), seconds=8)
            self.check_client("client_" + label, r, size, scale, guest)

        # An SDL2 build can also run its real window code on SDL's dummy video
        # driver, which never shows anything.  Never do this with a Win32 build:
        # it would ignore SDL_VIDEODRIVER and open a window.
        if b"SDL2" not in self.exe.read_bytes():
            print("SKIP sdl_dummy_*: not an SDL2 build")
            return
        env = {"SIMEARTH_HEADLESS": None, "SDL_VIDEODRIVER": "dummy",
               "SDL_AUDIODRIVER": "dummy", "SIMEARTH_SOUND": "none"}
        for k in (1, 2, 3):
            size = (640 * k, 350 * k)
            # Above 2x a larger window grows the guest canvas instead.
            r = self.run(f"sdl_dummy_{k}x", g + ["--scale", str(k)],
                         prefs_body=body, env_extra=env, seconds=8,
                         ui_script=self.client_script(k, 640, 350))
            self.check_client(f"sdl_dummy_{k}x", r, size, k, (min(k, 2), 0, 0))
        # A game that starts behind another window is silent until it gets focus.
        # SDL may also report focus changes of its own while the window opens, so
        # only the last lines count.
        for name, later, want in (
                ("sdl_starts_unfocused", "", ["focus=lost muted=1 saved=0"]),
                ("sdl_starts_unfocused_then_focus", ";2500:window:focus",
                 ["focus=lost muted=1 saved=0", "focus=gained muted=0"])):
            r = self.run(name, g + ["--enhance", "mute-focus"], prefs_body=body,
                         env_extra=env, seconds=4,
                         ui_script="0:window:start-unfocused" + later)
            lines = re.findall(r"\[ENH\] mute-focus ([^\r\n]*)", r["text"])
            self.check(name, [] if lines[-len(want):] == want and r["rc"] == 3
                       else [f"exit {r['rc']}, {lines}"])
        # Closing the window goes through the check for unsaved progress; the
        # system ending the program does not.
        for name, event, want in (("sdl_close_asks", "close", 1),
                                  ("sdl_quit_ends", "quit", 0)):
            r = self.run(name, g, prefs_body=body, seconds=6,
                         env_extra={**env, "SIMEARTH_ASK_BEFORE_CLOSE": "1"},
                         ui_script=f"2500:{event}")
            got = r["text"].count("[HOST] leaving: close")
            self.check(name, [] if got == want and r["rc"] == 0
                       else [f"exit {r['rc']}, {got} checks, expected {want}"])
        # The start check must agree with SDL when the window does have focus.
        r = self.run("sdl_starts_focused", g + ["--enhance", "mute-focus"],
                     prefs_body=body, env_extra=env, seconds=2)
        lines = re.findall(r"\[ENH\] mute-focus focus=(\w+)", r["text"])
        self.check("sdl_starts_focused",
                   [] if lines[-1:] in ([], ["gained"]) and r["rc"] == 3
                   else [f"exit {r['rc']}, {lines}"])
        r = self.run("headless_starts_focused", g + ["--enhance", "mute-focus"],
                     prefs_body=body, seconds=2)
        self.check("headless_starts_focused",
                   ["focus was reported"] if "[ENH] mute-focus" in r["text"] else [])

    def run_dpi_cases(self) -> None:
        """Monitor scaling (#73) with real window code on SDL's dummy driver:
        size, picture and clicks, opened at a scaling and changed while running."""
        if b"SDL2" not in self.exe.read_bytes():
            print("SKIP dpi_sdl_*: not an SDL2 build")
            return
        for name, start, later, px in (
                ("100", 96, 0, 2), ("125", 120, 0, 2), ("150", 144, 0, 3),
                ("200", 192, 0, 4), ("300", 288, 0, 6),
                ("100_to_150", 96, 144, 3), ("200_to_100", 192, 96, 2)):
            w, h = 640 * px, 350 * px
            env = {"SIMEARTH_HEADLESS": None, "SDL_VIDEODRIVER": "dummy",
                   "SDL_AUDIODRIVER": "dummy", "SIMEARTH_SOUND": "none",
                   "SIMEARTH_UI_DPI": str(start)}
            img, fails = self.display_case(
                "dpi_" + name, {}, (w, h), (0, 0, w, h), env=env,
                args=["--scale", "2"], extra=f"900:dpi:{later};" if later else "",
                needles=(f"virtual UI 640x350 physical={px} client={w}x{h}",))
            if img:
                fails += pure_guest(img, px, (0, 0, w, h))
            self.check("dpi_sdl_" + name, fails)

    def run_monitor_cases(self) -> None:
        """Two simulated monitors with different scaling: each change happens
        once, and the window stays on the monitor it was moved to."""
        if b"SDL2" not in self.exe.read_bytes():
            print("SKIP monitor_sdl_*: not an SDL2 build")
            return

        def case(name: str, monitors: str, args: list[str], script: str,
                 want: list[str], body: str = "# x\n") -> None:
            env = {"SIMEARTH_HEADLESS": None, "SDL_VIDEODRIVER": "dummy",
                   "SDL_AUDIODRIVER": "dummy", "SIMEARTH_SOUND": "none",
                   "SIMEARTH_UI_MONITORS": monitors}
            r = self.run("monitor_" + name, ["--game-dir", str(self.game)] + args,
                         prefs_body=body, env_extra=env, ui_script=script, seconds=4)
            got = re.findall(r"\[HOST\] ((?:dpi=\d+|moved to|placed at|window restore)[^\r\n]*)", r["text"])
            fails = [] if r["rc"] == 3 else [f"exit {r['rc']} != 3"]
            if len(got) != len(want) or not all(map(str.startswith, got, want)):
                fails.append(f"changes {got}, expected {want}")
            self.check("monitor_sdl_" + name, fails)

        # Only Windows places a first window itself and makes an automatic size
        # smaller (docs/QOL.md, "Monitor scaling"); elsewhere the system does.
        windows = os.name == "nt"
        placed = ["placed at 0,"] if windows else []

        # First window: 3x with title bar and borders does not fit 1920x1200 at
        # 150%, and the window opens inside the monitor.
        case("first_fits", "0,0,1920,1200,144", [], "", ["dpi=144"] + placed)

        # Both at 100%: the automatic size is for the monitor the window is on,
        # here a small second one, not for the primary one.
        case("small_second", "0,0,1920,1080,96;1920,0,1200,700,96", [], "",
             ["window restore at=2000,100 size=640x350" if windows else
              "window restore at=1920,40 size=1280x700"],
             "window_state = at=2000,100 size=800x500 max=0 full=0 "
             "screen=1920,0,1200,700 mode=640x350 set=2,square/0 dpi=96 name=SIM2\n")

        # As on macOS: the scaling is only known once the window is open, and
        # is 100% now while the size was saved at 200%.
        case("known_late", "0,0,1920,1080,-96", [], "",
             ["window restore at=200,100 size=800x600", "dpi=96 client=400x300"],
             "window_state = at=200,100 size=800x600 max=0 full=0 "
             "screen=0,0,1920,1080 mode=640x350 set=auto,square/0 dpi=192 name=SIM1\n")

        # Dropped with its center just left of the edge, where the grown window
        # would have its center on the right again; then back.
        case("drop_near_edge", "2880,0,1920,1080,96;0,0,2880,1800,144",
             ["--scale", "2"], "900:winpos:3000:200;1500:winpos:2112:300;2100:winpos:2600:200",
             ["dpi=144 client=1920x1050", *placed,          # opened on the left
              "dpi=96 client=1280x700", "moved to 3320,375",
              "dpi=144 client=1920x1050", "moved to 960,125",
              "dpi=96 client=1280x700", "moved to 2920,375"])

    def run_window_cases(self) -> None:
        """Remembering the window (#43): saved on a clean close, restored by
        the next start, which here is the child of Restart game."""
        g = ["--game-dir", str(self.game)]
        key = "window_state = "
        saved = ("at=40,60 size=800x500 max=0 full=0 screen=0,0,1024,768 "
                 "mode=640x350 set=auto,square/0 dpi=96 name=")

        def restart(at: int) -> str:
            names = ("END", "UP", "ENTER", "RIGHT", "ENTER")
            return f"{at}:press:CTRL+F9;" + ";".join(
                f"{at + 40 + i * 40}:key:{n}" for i, n in enumerate(names))

        def state(r: dict) -> str | None:
            lines = [x for x in r["prefs"].read_text(encoding="utf-8").splitlines()
                     if x.startswith(key)]
            return lines[0][len(key):] if len(lines) == 1 else None

        # Headless: neither restored nor saved, whatever the file says.
        for label, text in (("saved", saved + "X"), ("damaged", "at=1,2 size=")):
            body = f"# mine\n{key}{text}\n"
            r = self.run("window_headless_" + label, g, prefs_body=body,
                         ui_script=restart(400), timeout=18)
            fails = []
            if r["rc"] != 0:
                fails.append(f"exit {r['rc']} != 0")
            if "[HOST] window" in r["text"]:
                fails.append("headless run used the window state")
            if r["prefs"].read_text(encoding="utf-8") != body:
                fails.append("headless run changed the prefs file")
            self.check("window_headless_" + label, fails)

        if b"SDL2" not in self.exe.read_bytes():
            print("SKIP window_sdl_*: not an SDL2 build")
            return
        env = {"SIMEARTH_HEADLESS": None, "SDL_VIDEODRIVER": "dummy",
               "SDL_AUDIODRIVER": "dummy", "SIMEARTH_SOUND": "none"}
        # The Fullscreen row, then close the page.
        toggle = "1600:press:CTRL+F9;1640:key:DOWN;1680:key:ENTER;1720:key:F9;"

        def case(name: str, args: list[str], body: str, want: list[str],
                 restores: int, after: str | None, script: str = "") -> None:
            r = self.run("window_sdl_" + name, g + args, prefs_body=body,
                         env_extra=env, ui_script=script + restart(2400),
                         seconds=5, timeout=25)
            fails = []
            if r["rc"] != 0 or r["text"].count("booting recompiled") != 2:
                fails.append(f"no clean restart (exit {r['rc']})")
            fails += [f"missing {w!r}" for w in want if w not in r["text"]]
            n = r["text"].count("[HOST] window restore")
            if n != restores:
                fails.append(f"{n} restores, expected {restores}")
            got = state(r)
            if (got is None) != (after is None) or \
                    (after is not None and not got.startswith(after)):
                fails.append(f"saved {got!r}, expected {after!r}")
            if not args and "scale = " not in body and \
                    "scale=auto fullscreen=0" not in r["text"]:
                fails.append("the settings line reports remembered values")
            self.check("window_sdl_" + name, fails)

        place = "[HOST] window restore at=40,60 size=800x500 max=0 full="
        # First start: the usual size, then the child opens in the same place.
        case("first", [], "# x\n", ["client=1280x700"], 1, "at=")
        case("restore", [], f"{key}{saved}\n",
             [place + "0", "client=800x500"], 2, saved)
        # A client above 640x350 at 1x grows the guest canvas like a resize does.
        big = saved.replace("size=800x500", "size=800x600").replace(
            "auto,", "1,")
        case("canvas", [], f"scale = 1\n{key}{big}\n",
             ["virtual UI 800x600 physical=1 client=800x600"], 2, big)
        case("damaged", [], f"{key}at=1,2 size=\n",
             ["window_state ignored", "client=1280x700"], 1, "at=")
        case("disabled", ["--no-remember-window"], f"{key}{saved}\n",
             ["client=1280x700"], 0, saved)
        case("offscreen", [], key + saved.replace("at=40,60", "at=9000,60") + "\n",
             ["window restore at=224,60 size=800x500"], 2, "at=224,60 size=800x500")
        # Another scaling (#73): the size follows it; without one it stays.
        small = saved.replace("800x500", "400x300")
        env["SIMEARTH_UI_DPI"] = "192"
        case("dpi", [], f"{key}{small}\n", ["window restore at=40,60 size=800x600"],
             2, small.replace("400x300", "800x600").replace("dpi=96", "dpi=192"))
        case("dpi_unknown", [], key + small.replace("dpi=96 ", "") + "\n",
             ["window restore at=40,60 size=400x300"], 2,
             small.replace("dpi=96", "dpi=192"))
        del env["SIMEARTH_UI_DPI"]
        # One-off options win and leave the remembered state alone.
        case("one_off_fullscreen", ["--fullscreen"], f"{key}{saved}\n",
             [place + "1", "[HOST] fullscreen=1"], 2, saved)
        case("one_off_windowed", ["--windowed"],
             key + saved.replace("full=0", "full=1") + "\n", [place + "0"], 2,
             saved.replace("full=0", "full=1"))
        case("one_off_scale", ["--scale", "1"], f"{key}{saved}\n",
             ["window restore at=40,60 size=640x350"], 2, saved)
        # So does an aspect given as an option; one edited since drops the size.
        case("one_off_aspect", ["--display-aspect", "4:3"], f"scale = 1\n{key}{big}\n",
             ["window restore at=40,60 size=640x480"], 2, big)
        case("aspect_edited", [], f"scale = 1\ndisplay_aspect = 4:3\n{key}{big}\n",
             ["window restore at=40,60 size=640x480"], 2,
             "at=40,60 size=640x480 max=0 full=0 screen=0,0,1024,768 "
             "mode=640x350 set=1,4:3/0")
        case("one_off_unsaved", ["--fullscreen"], "# x\n",
             ["[HOST] fullscreen=1"], 0, None)
        # Reset all forgets the window; closing it does not save it again.
        reset = "1600:press:CTRL+F9;" + ";".join(
            f"{1640 + i * 40}:key:{n}" for i, n in enumerate(("END", 
             "UP", "UP", "ENTER", "RIGHT", "ENTER", "F9"))) + ";"
        case("reset", [], f"{key}{saved}\n",
             [place + "0", "[UI] reset id=window_state", "client=1280x700"], 1,
             None, reset)
        # Don't save: the saved state is still there for the next start, even
        # though the window was moved to its default size in this session.
        case("reset_session", [], f"scale = 1\n{key}{big}\n",
             ["[UI] reset_session scope=all"], 2, big,
             reset.replace("key:RIGHT;", "key:LEFT;"))
        # Safe mode neither uses nor replaces it; its saved reset clears it.
        case("safe_mode", ["--safe-mode"], f"{key}{saved}\n",
             ["[HOST] safe_mode=1", "client=640x350"], 0, saved)
        case("safe_mode_reset", ["--safe-mode"], f"{key}{saved}\n",
             ["[UI] safe_mode_done", "client=1280x700"], 0, None, reset)
        # The same on the first start, when nothing has been saved yet.
        case("reset_first", [], "# x\n",
             ["[UI] apply id=window_state", "client=1280x700"], 0, None,
             reset.replace("key:ENTER;", "key:ENTER;", 1))
        # Fullscreen chosen while running comes back, and the normal size stays.
        case("fullscreen", [], f"{key}{saved}\n",
             [place + "0", "[HOST] fullscreen=1", place + "1"], 2,
             saved.replace("full=0", "full=1").replace("square/0", "square/1"),
             toggle)


def main() -> int:
    # Test programs print UTF-8 names that a Windows console may not have.
    sys.stdout.reconfigure(errors="replace")
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", default=str(ROOT / "build" /
                        ("Lovelock.exe" if os.name == "nt" else "Lovelock")))
    ap.add_argument("--game-dir", default=DEFAULT_GAME)
    ap.add_argument("--compiler", choices=["auto", "gcc", "msvc"],
                    default="auto")
    ap.add_argument("--selftest-only", action="store_true",
                    help="only compile/run the game-free C unit tests")
    ap.add_argument("--only", help="run only C tests whose name contains this")
    ap.add_argument("--skip-selftest", action="store_true",
                    help="skip the game-free C unit tests")
    ap.add_argument("--verbose", action="store_true")
    test_clock.add_argument(ap)
    args = ap.parse_args()
    test_clock.configure(args)

    if not args.skip_selftest:
        if not run_c_selftests(args.compiler, args.only, args.verbose):
            return 1

    if args.selftest_only:
        print("host_ui_test: selftest-only OK")
        return 0

    exe = Path(args.exe)
    game = Path(args.game_dir)
    if not exe.is_file():
        print(f"SKIP: executable not found: {exe}")
        return 0
    if not (game / "SIMEARTH.EXE").is_file():
        print(f"SKIP: game files not found: {game}")
        return 0

    suite = BootSuite(exe, game, args.verbose)
    suite.run_help()
    suite.run_boot_cases()
    suite.run_shortcut_cases()
    suite.run_gamepad_cases()
    suite.run_assist_cases()
    suite.run_mute_cases()
    suite.run_output_cases()
    suite.run_client_cases()
    suite.run_look_cases()
    suite.run_language_cases()
    suite.run_pointer_cases()
    suite.run_window_cases()
    suite.run_display_cases()
    suite.run_dpi_cases()
    suite.run_monitor_cases()
    if suite.failures:
        print(f"host_ui_test: FAILED ({suite.failures} failures across "
              f"{suite.cases} boot cases)", file=sys.stderr)
        return 1
    print(f"host_ui_test: OK ({suite.cases} boot cases + C selftest)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
