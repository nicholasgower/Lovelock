#!/usr/bin/env python3
"""Headless tests for host screenshots (issue #44).

Game-free (always): builds tools/screenshot_test.c with the PNG encoder, the
screenshot module and video.c, then decodes every PNG with the Python standard
library (chunk CRCs, zlib Adler-32, dimensions) and compares it with the
source pixels or with the video_snapshot() BMP of the same frame, in every
display mode.  Also covers names, collisions, unwritable directories and the
clipboard/reveal providers.

With the executable and game files: SIMEARTH_UI_SCRIPT "shot:" events run the
F12 / Ctrl+F12 / Shift+F12 actions in a headless boot, including a larger
virtual canvas (the frame fullscreen uses) and an open settings overlay.

Run:
    py -3.14 tools/screenshot_test.py
    py -3.14 tools/screenshot_test.py --exe build\\sdl\\Lovelock.exe
    py -3.14 tools/screenshot_test.py --selftest-only
"""
from __future__ import annotations

import argparse
import getpass
import os
import re
import shutil
import struct
import subprocess
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TOOLS = ROOT / "tools"
if str(TOOLS) not in sys.path:
    sys.path.insert(0, str(TOOLS))
import test_clock  # noqa: E402
import test_settings  # noqa: F401  (keeps the player's settings out)
from run_runtime_selftest import decode, find_gcc, find_vcvars  # noqa: E402

WORK = ROOT / "work" / "screenshot_test"
DEFAULT_GAME = os.environ.get(
    "SIMEARTH_DIR",
    r"C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth")
NAME_RE = re.compile(r"screenshot_\d{8}_\d{6}(_\d{2,3})?\.(png|bmp)")


def read_png(path: Path) -> tuple[int, int, bytes]:
    """Decode the PNG subset the encoder writes; raise ValueError if invalid."""
    raw = path.read_bytes()
    if raw[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("bad signature")
    pos, chunks = 8, []
    while pos < len(raw):
        n, kind = struct.unpack_from(">I4s", raw, pos)
        body = raw[pos + 8:pos + 8 + n]
        (crc,) = struct.unpack_from(">I", raw, pos + 8 + n)
        if len(body) != n or crc != zlib.crc32(kind + body):
            raise ValueError(f"bad {kind!r} chunk")
        chunks.append((kind, body))
        pos += 12 + n
    if [k for k, _ in chunks] != [b"IHDR", b"IDAT", b"IEND"]:
        raise ValueError(f"unexpected chunks {[k for k, _ in chunks]}")
    w, h, *rest = struct.unpack(">IIBBBBB", chunks[0][1])
    if rest != [8, 2, 0, 0, 0]:
        raise ValueError(f"unexpected IHDR {rest}")
    z = zlib.decompressobj()
    data = z.decompress(chunks[1][1]) + z.flush()  # verifies Adler-32
    if not z.eof or z.unused_data:
        raise ValueError("incomplete or trailing zlib data")
    stride = w * 3 + 1
    if len(data) != stride * h or any(data[::stride]):
        raise ValueError("bad scanline data")
    return w, h, b"".join(data[y * stride + 1:(y + 1) * stride] for y in range(h))


def read_bmp(path: Path) -> tuple[int, int, bytes]:
    raw = path.read_bytes()
    (off,) = struct.unpack_from("<I", raw, 10)
    w, h = struct.unpack_from("<ii", raw, 18)
    stride = (w * 3 + 3) & ~3
    out = bytearray()
    for y in range(h - 1, -1, -1):
        row = bytearray(raw[off + y * stride:off + y * stride + w * 3])
        row[0::3], row[2::3] = row[2::3], row[0::3]
        out += row
    return w, h, bytes(out)


def build(compiler: str) -> Path:
    shutil.rmtree(WORK / "build", ignore_errors=True)
    (WORK / "build").mkdir(parents=True)
    exe = WORK / "build" / ("screenshot_test.exe" if os.name == "nt" else "screenshot_test")
    src = [str(TOOLS / "screenshot_test.c")] + [
        str(ROOT / "src" / "recomp" / p)
        for p in ("video.c", "host/png_write.c", "host/export_file.c", "host/host_path.c",
                  "host/host_text.c", "host/screenshot.c")]
    inc = [str(ROOT / "src"), str(ROOT / "src" / "recomp")]
    gcc = find_gcc()
    vcvars = find_vcvars() if os.name == "nt" else None
    if compiler == "auto":
        compiler = "gcc" if gcc else "msvc"
    if compiler == "gcc":
        if not gcc:
            raise SystemExit("gcc not found (set CC or install MSYS2 ucrt64 gcc)")
        env = os.environ.copy()
        env["PATH"] = str(gcc[1]) + os.pathsep + env.get("PATH", "")
        cmd = [gcc[0], "-std=gnu11", "-O2", "-Wall", "-Wextra",
               "-Wno-unused-parameter", "-Wno-format-truncation",
               "-DRECOMP_MEM_HOOK"]
        cmd += [f"-I{i}" for i in inc] + src + ["-o", str(exe)]
        if os.name == "nt":
            cmd += ["-luser32", "-lshell32"]
        p = subprocess.run(cmd, cwd=WORK / "build", env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    else:
        if not vcvars:
            raise SystemExit("MSVC vcvars64.bat not found (set VCVARS)")
        bat = WORK / "build" / "build.bat"
        bat.write_text(
            "@echo off\r\n"
            f'call "{vcvars}" >nul 2>&1\r\n'
            "cl /nologo /std:c11 /O2 /W3 /D_CRT_SECURE_NO_WARNINGS /DRECOMP_MEM_HOOK "
            + " ".join(f'/I "{i}"' for i in inc) + " "
            + " ".join(f'"{s}"' for s in src)
            + f' /Fe:"{exe}" user32.lib shell32.lib\r\n', encoding="ascii")
        p = subprocess.run(["cmd", "/c", str(bat)], cwd=WORK / "build",
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    print(decode(p.stdout), end="")
    if p.returncode != 0:
        raise SystemExit("screenshot_test: compile failed")
    return exe


class Suite:
    def __init__(self) -> None:
        self.cases = self.failures = 0

    def check(self, name: str, fails: list[str]) -> None:
        self.cases += 1
        self.failures += bool(fails)
        print(f"{'FAIL' if fails else 'PASS'} {name}")
        for f in fails:
            print(f"  - {f}")

    def selftest(self, exe: Path) -> None:
        out = WORK / "out"
        shutil.rmtree(out, ignore_errors=True)
        out.mkdir(parents=True)
        p = subprocess.run([str(exe), str(out)], stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, timeout=120)
        text = decode(p.stdout)
        print(text, end="")
        self.check("c_selftest", [] if p.returncode == 0 else [f"exit {p.returncode}"])

        fails = []
        encoded = sorted(out.glob("enc_*.png"))
        for png in encoded:
            try:
                w, h, rgb = read_png(png)
                if f"_{w}x{h}.png" not in png.name:
                    fails.append(f"{png.name}: decoded size {w}x{h}")
                if rgb != png.with_suffix(".raw").read_bytes():
                    fails.append(f"{png.name}: pixels differ")
            except ValueError as exc:
                fails.append(f"{png.name}: {exc}")
        if len(encoded) != 9:
            fails.append(f"{len(encoded)} encoder samples, expected 9")
        self.check("png_decodes_to_source", fails)

        fails = []
        frames = re.findall(r"^FRAME (\S+) (\d+) (\d+) (.*\.png) (.*\.bmp)\r?$", text, re.M)
        for mode, w, h, png, bmp in frames:
            try:
                got = read_png(Path(png))
                if got[:2] != (int(w), int(h)) or got != read_bmp(Path(bmp)):
                    fails.append(f"mode {mode}: PNG differs from video_snapshot BMP")
                if Path(png).stat().st_size >= Path(bmp).stat().st_size:
                    fails.append(f"mode {mode}: PNG is not smaller than BMP")
            except ValueError as exc:
                fails.append(f"mode {mode}: {exc}")
        if len(frames) != 10:
            fails.append(f"{len(frames)} mode frames, expected 10")
        self.check("png_equals_snapshot_all_modes", fails)
        self.read_only_dir(exe)

    def read_only_dir(self, exe: Path) -> None:
        d = WORK / "readonly"
        user = getpass.getuser()

        def lock(on: bool) -> bool:
            if os.name != "nt":
                d.chmod(0o555 if on else 0o755)
                return os.geteuid() != 0  # root ignores permissions
            args = ["/deny", f"{user}:(WD)"] if on else ["/remove:d", user]
            return subprocess.run(["icacls", str(d)] + args,
                                  stdout=subprocess.DEVNULL).returncode == 0

        if d.exists():
            lock(False)
            shutil.rmtree(d)
        d.mkdir()
        try:
            if not lock(True):
                print("SKIP read_only_dir: cannot make a read-only directory here")
                return
            p = subprocess.run([str(exe), "--save-into", str(d)],
                               stdout=subprocess.PIPE, timeout=30)
            text = decode(p.stdout)
            fails = []
            if p.returncode != 1 or "cannot create" not in text:
                fails.append(f"exit {p.returncode}: {text.strip()}")
            if any(d.iterdir()):
                fails.append("left a file behind")
            self.check("read_only_dir", fails)
        finally:
            lock(False)

    # ---- real executable, headless ------------------------------------
    def boot(self, exe: Path, game: Path, name: str, script: str,
             args: tuple[str, ...] = (), extra: dict | None = None,
             inside_game: bool = False) -> tuple[str, Path]:
        d = WORK / "boot" / name
        shutil.rmtree(d, ignore_errors=True)
        d.mkdir(parents=True)
        if inside_game:         # run from a copy of the game folder
            for f in game.iterdir():
                if f.is_file():
                    shutil.copyfile(f, d / f.name)
            game = Path(str(d).upper()) if os.name == "nt" else d
        env = {k: v for k, v in os.environ.items()
               if not k.upper().startswith(("SIMEARTH_", "SDL_"))}
        ucrt = Path(r"C:\msys64\ucrt64\bin")
        if ucrt.is_dir():
            env["PATH"] = str(ucrt) + os.pathsep + env.get("PATH", "")
        env.update({"SIMEARTH_HEADLESS": "1", "SIMEARTH_TRACE": "1",
                    "SIMEARTH_WATCHDOG": "5", "SIMEARTH_UI_SCRIPT": script,
                    "SIMEARTH_PREFS": str(d / "host.ini"), **test_clock.env()})
        env.update(extra or {})
        p = subprocess.run([str(exe), "--game-dir", str(game), *args], cwd=d,
                           env=env, stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, timeout=30)
        text = decode(p.stdout)
        if p.returncode != 3:
            raise SystemExit(f"{name}: exit {p.returncode} != 3 (watchdog)\n{text[-2000:]}")
        return text, d / "work"

    @staticmethod
    def compare_static(got: tuple[int, int, bytes], work: Path) -> list[str]:
        a, b = read_bmp(work / "snap_a.bmp"), read_bmp(work / "snap_b.bmp")
        if not got[:2] == a[:2] == b[:2]:
            return [f"sizes differ: {got[:2]} {a[:2]} {b[:2]}"]
        n = a[0] * 3
        rows = [[f[2][y * n:(y + 1) * n] for y in range(a[1])] for f in (got, a, b)]
        moving = sum(x != y for x, y in zip(rows[1], rows[2]))
        if moving > 20:
            return [f"{moving} animated rows; cannot compare"]
        bad = [y for y, (g, x, z) in enumerate(zip(*rows)) if x == z and g != x]
        return [f"PNG differs from the scripted BMP in rows {bad[:5]}"] if bad else []

    def boot_cases(self, exe: Path, game: Path) -> None:
        # Scripted SIMEARTH_SNAP_* BMPs before and after the shot show which
        # rows are animated (the title ticker); every other row must match.
        snap = {"SIMEARTH_KEY_SCRIPT": "1000:1c0d",
                "SIMEARTH_SNAP_SCRIPT": "3500:a;4500:b"}
        for name, args, extra, size in (
                ("native", (), {}, (640, 350)),
                ("virtual_canvas", (), {"SIMEARTH_VIRTUAL_RES": "960x540"}, (960, 540))):
            text, work = self.boot(exe, game, name, "4000:shot:save", args,
                                   {**snap, **extra})
            shots = list(work.glob("screenshot_*"))
            fails = []
            if len(shots) != 1 or not NAME_RE.fullmatch(shots[0].name) or \
                    shots[0].suffix != ".png":
                fails.append(f"unexpected files {[s.name for s in shots]}")
            else:
                got = read_png(shots[0])
                if got[:2] != size:
                    fails.append(f"size {got[:2]} != {size}")
                if len(set(zip(*[iter(got[2])] * 3))) < 8:
                    fails.append("frame is nearly blank")
                fails += self.compare_static(got, work)
                if f"[HOST] screenshot saved work/{shots[0].name}" not in text:
                    fails.append("save not logged")
            self.check(f"boot_{name}", fails)

        # Overlay open: the capture must still be the bare guest frame.
        text, work = self.boot(exe, game, "overlay_open", "3800:key:F9;4000:shot:save", (), snap)
        shots = list(work.glob("screenshot_*.png"))
        fails = [] if "[UI]" in text else ["overlay did not open"]
        fails += self.compare_static(read_png(shots[0]), work) if len(shots) == 1 \
            else ["no PNG"]
        self.check("boot_overlay_not_captured", fails)

        text, work = self.boot(
            exe, game, "bmp_and_fallback",
            "1000:shot:copy;1000:shot:reveal;2000:shot:save;2000:shot:save;"
            "2000:shot:copy;2000:shot:reveal", ("--screenshot-format", "bmp"))
        names = sorted(s.name for s in work.glob("screenshot_*"))
        fails = []
        if len(names) != 2 or not all(n.endswith(".bmp") and NAME_RE.fullmatch(n)
                                      for n in names):
            fails.append(f"expected two distinct BMP files, got {names}")
        elif read_bmp(work / names[0])[:2] != (640, 350):
            fails.append("BMP size is not 640x350")
        for action in ("copy", "reveal"):
            for why in ("no screenshot taken yet", "not available in headless mode"):
                if f"[HOST] screenshot {action} failed: {why}" not in text:
                    fails.append(f"missing {action} message: {why}")
        self.check("boot_bmp_and_fallback_messages", fails)

        # Never into the game folder, also when its name differs in letter case.
        text, work = self.boot(exe, game, "inside_game", "2000:shot:save",
                               inside_game=True)
        fails = [f"wrote {p.name}" for p in work.parent.rglob("screenshot_*")]
        if "[HOST] screenshot failed: Not saved: output is in the game folder." \
                not in text:
            fails.append("missing refusal message")
        self.check("boot_refused_in_game_folder", fails)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--exe", type=Path, default=ROOT / "build" /
                    ("Lovelock.exe" if os.name == "nt" else "Lovelock"))
    ap.add_argument("--game-dir", type=Path, default=Path(DEFAULT_GAME))
    ap.add_argument("--compiler", choices=("auto", "gcc", "msvc"), default="auto")
    ap.add_argument("--selftest-only", action="store_true")
    test_clock.add_argument(ap)
    a = ap.parse_args()
    test_clock.configure(a)
    suite = Suite()
    suite.selftest(build(a.compiler))
    if not a.selftest_only:
        if not a.exe.is_file() or not (a.game_dir / "SIMEARTH.EXE").is_file():
            print("screenshot_test: executable or game files missing "
                  "(use --selftest-only)", file=sys.stderr)
            return 2
        suite.boot_cases(a.exe.resolve(), a.game_dir.resolve())
    print(f"screenshot_test: {suite.cases - suite.failures}/{suite.cases} cases passed")
    return 1 if suite.failures else 0


if __name__ == "__main__":
    sys.exit(main())
