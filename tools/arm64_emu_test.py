#!/usr/bin/env python3
"""Run the ARM64 Linux build with game files in QEMU and compare it with x64.

For machines without ARM64 hardware.  Boots a small Alpine Linux ARM64 system
in RAM (QEMU system emulation: no window, network or disk image) and runs there:

  * the architecture fixture (tools/arch_fixture.c),
  * smoke_test.py and a few playtests on the normal ARM64 program,
  * two Mars games on a program built with tools/virtual_clock.c.

The virtual clock makes a whole game run repeatable, so the same two games are
also run on this x64 machine and the saves and final frames must be identical.
Game files are read from --game-dir and stay on this machine.

    cmake --preset linux-arm64-cross
    cmake --build --preset linux-arm64-cross
    py -3.14 tools/arm64_emu_test.py --zig <zig> --qemu <qemu-system-aarch64> \\
        --game-dir <SimEarth dir>

The Alpine and Python archives are downloaded once and checked by SHA-256.
See docs/ARM64.md for what this does not cover.
"""
from __future__ import annotations

import argparse
import base64
import hashlib
import io
import json
import os
import shutil
import subprocess
import sys
import tarfile
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import arch_fixture_test  # noqa: E402
import conformance  # noqa: E402

WORK = ROOT / "work" / "arm64_emu"
DOWNLOADS = WORK / "downloads"
ALPINE = "https://dl-cdn.alpinelinux.org/alpine/v3.25/releases/aarch64/"
PINNED = {
    "alpine-netboot-3.25.1-aarch64.tar.gz": (
        ALPINE + "alpine-netboot-3.25.1-aarch64.tar.gz",
        "de48e57d6fa493c53e2da7b10ba1b6304709913895bf51afcab921d47a2c1e6d"),
    "alpine-minirootfs-3.25.1-aarch64.tar.gz": (
        ALPINE + "alpine-minirootfs-3.25.1-aarch64.tar.gz",
        "ec3045bc27d4fdb0a6f4405f7f8a71058477832225c03f853f062e949d442964"),
    "python-aarch64-musl.tar.gz": (
        "https://github.com/astral-sh/python-build-standalone/releases/download/"
        "20261215/cpython-3.12.16%2B20261215-aarch64-unknown-linux-musl-"
        "install_only_stripped.tar.gz",
        "0525034afb43d2d55d1b56c6b8067c3d9a56f66998d16112f9063ca44e220a4c"),
}
GAMES = ("mars_paused", "mars_running")
BEGIN, END = "-----BEGIN RESULTS-----", "-----END RESULTS-----"
INIT = """#!/bin/sh
export PATH=/opt/python/bin:/usr/sbin:/usr/bin:/sbin:/bin HOME=/root
mount -t devtmpfs dev /dev; mount -t proc proc /proc; mount -t sysfs sys /sys
cd /lovelock
python3 tools/arm64_emu_test.py --guest >/results/guest.log 2>&1
echo; echo '%s'
tar -cz -C /results . | base64
echo '%s'
sync; poweroff -f
""" % (BEGIN, END)


def fetch(name: str) -> Path:
    url, want = PINNED[name]
    path = DOWNLOADS / name
    DOWNLOADS.mkdir(parents=True, exist_ok=True)
    if not path.is_file():
        print(f"downloading {name}", flush=True)
        with urllib.request.urlopen(url, timeout=120) as r:
            path.write_bytes(r.read())
    if hashlib.sha256(path.read_bytes()).hexdigest() != want:
        raise SystemExit(f"checksum mismatch: {path}")
    return path


class Cpio:
    """Minimal newc writer for a kernel initramfs."""

    def __init__(self) -> None:
        self.buf = io.BytesIO()
        self.ino = 1
        self.dirs: set[str] = set()

    def add(self, name: str, mode: int, data: bytes = b"") -> None:
        raw = name.encode() + b"\0"
        fields = (self.ino, mode, 0, 0, 1, 0, len(data), 0, 0, 0, 0, len(raw), 0)
        self.ino += 1
        self.buf.write(b"070701" + b"".join(b"%08X" % f for f in fields) + raw)
        self.buf.write(b"\0" * (-self.buf.tell() % 4))
        self.buf.write(data)
        self.buf.write(b"\0" * (-self.buf.tell() % 4))

    def mkdir(self, name: str) -> None:
        parts = name.strip("/").split("/")
        for i in range(1, len(parts) + 1):
            path = "/".join(parts[:i])
            if path and path not in self.dirs:
                self.dirs.add(path)
                self.add(path, 0o040755)

    def file(self, name: str, data: bytes, mode: int = 0o644) -> None:
        if "/" in name:
            self.mkdir(name.rsplit("/", 1)[0])
        self.add(name, 0o100000 | mode, data)

    def tar(self, path: Path, prefix: str = "") -> None:
        with tarfile.open(path) as tf:
            for m in tf:
                name = (prefix + m.name.removeprefix("./")).strip("/")
                if not name or name == ".":
                    continue
                if m.isdir():
                    self.mkdir(name)
                elif m.issym():
                    self.mkdir(name.rsplit("/", 1)[0] if "/" in name else "")
                    self.add(name, 0o120777, m.linkname.encode())
                elif m.isfile() or m.islnk():
                    self.file(name, tf.extractfile(m).read(), m.mode & 0o777)

    def finish(self) -> bytes:
        self.add("TRAILER!!!", 0)
        return self.buf.getvalue()


def build_initramfs(programs: dict[str, Path], game: Path, guest: dict) -> Path:
    img = Cpio()
    img.tar(fetch("alpine-minirootfs-3.25.1-aarch64.tar.gz"))
    img.tar(fetch("python-aarch64-musl.tar.gz"), "opt/")   # opt/python/...
    img.mkdir("results")
    img.file("init", INIT.encode(), 0o755)
    img.file("lovelock/guest.json", json.dumps(guest).encode())
    for name, path in programs.items():
        img.file(f"lovelock/build/{name}", path.read_bytes(), 0o755)
    for p in sorted((ROOT / "tools").glob("*.py")):
        img.file(f"lovelock/tools/{p.name}", p.read_bytes())
    for p in sorted(game.iterdir()):
        if p.is_file():
            img.file(f"game/{p.name}", p.read_bytes(), 0o444)
    out = WORK / "initramfs.cpio"
    out.write_bytes(img.finish())
    return out


def kernel() -> Path:
    out = WORK / "vmlinuz-virt"
    with tarfile.open(fetch("alpine-netboot-3.25.1-aarch64.tar.gz")) as tf:
        member = next(m for m in tf if m.name.endswith("boot/vmlinuz-virt"))
        out.write_bytes(tf.extractfile(member).read())
    return out


def compile_zig(zig: str, target: str, out: Path, sources: list[str],
                flags: list[str]) -> Path:
    env = dict(os.environ, ZIG_GLOBAL_CACHE_DIR=str(WORK / "zig-cache"),
               ZIG_LOCAL_CACHE_DIR=str(WORK / "zig-cache"))
    print(f"building {out.name} for {target}", flush=True)
    subprocess.run([zig, "cc", "-target", target, "-O2", "-s", "-w",
                    "-ffp-contract=off", "-Isrc", "-Isrc/recomp",
                    "-DRECOMP_MEM_HOOK", *flags, *sources, "-o", str(out)],
                   cwd=ROOT, env=env, check=True)
    return out


def build_vclock(zig: str, target: str, out: Path) -> Path:
    """Build the whole program with the virtual clock."""
    recomp = ROOT / "src" / "recomp"
    files = [p for p in recomp.glob("*.c") if p.name != "dos_compat.c"]
    files += [*recomp.glob("host/*.c"), *recomp.glob("gen/recomp_*.c")]
    sources = ["src/main.c", "tools/virtual_clock.c",
               *sorted(p.relative_to(ROOT).as_posix() for p in files)]
    flags = ["-std=gnu17", "-D_GNU_SOURCE", "-DRECOMP_TRACE", "-DRECOMP_IRQ",
             "-Isrc/recomp/gen", "-Itools", "-include", "tools/virtual_clock.h"]
    if "windows" in target:
        flags += ["-luser32", "-lgdi32", "-lwinmm", "-lcomdlg32", "-lshell32"]
    return compile_zig(zig, target, out, sources, flags)


def shift_script(script: str) -> str:
    """Drop the Speed -> Pause drag and save 40 seconds later."""
    events = [e.split(":", 1) for e in script.split(";") if e]
    return ";".join(f"{int(ms) + (40000 if int(ms) >= 12000 else 0)}:{rest}"
                    for ms, rest in events if not 9600 <= int(ms) <= 10100)


def play_games(exe: Path, game: Path, out: Path) -> None:
    base = conformance.SCENARIOS["new_planet_mars_save"]
    running = dict(base, recomp=dict(
        base["recomp"], watchdog=61,
        key_script=shift_script(base["recomp"]["key_script"]),
        mouse_script=shift_script(base["recomp"]["mouse_script"])))
    conformance.SCENARIOS.update(mars_paused=base, mars_running=running)
    for name in GAMES:
        session = out / f"{name}_session"
        session.mkdir(parents=True)
        conformance.run_recomp_scenario(str(exe), game, name, session, out / name)
        shutil.rmtree(session)


def guest_main() -> int:
    """Runs inside the emulated ARM64 system."""
    cfg = json.loads(Path("guest.json").read_text())
    results, exe = Path("/results"), ROOT / "build" / "Lovelock"
    game = Path("/game")
    status: dict[str, object] = {"machine": os.uname().machine,
                                 "kernel": os.uname().release}

    def step(name: str, cmd: list[str]) -> None:
        with open(results / f"{name}.log", "wb") as log:
            status[name] = subprocess.call(cmd, stdout=log,
                                           stderr=subprocess.STDOUT)
        (results / "status.json").write_text(json.dumps(status, indent=2))

    py = [sys.executable]
    step("arch_fixture", [str(ROOT / "build" / "arch_fixture")])
    step("smoke", py + ["tools/smoke_test.py", "--exe", str(exe), "--game-dir",
                        str(game), "--seconds", str(cfg["seconds"])])
    if (ROOT / "work" / "timeout.bmp").is_file():
        shutil.copy2(ROOT / "work" / "timeout.bmp", results / "smoke.bmp")
    shutil.copy2(ROOT / "work" / "smoke.log", results / "smoke_game.log")
    try:
        play_games(ROOT / "build" / "Lovelock_vclock", game, results / "games")
        status["games"] = 0
    except Exception as exc:  # reported to the host with the other results
        status["games"] = repr(exc)
    if cfg["playtests"]:
        step("playtest", py + ["tools/playtest.py", "--exe", str(exe),
                               "--game-dir", str(game), "--only",
                               cfg["playtests"], "--jobs", "1", "--verbose"])
    (results / "status.json").write_text(json.dumps(status, indent=2))
    return 0


def boot(args, initramfs: Path) -> Path:
    serial = WORK / "serial.log"
    serial.unlink(missing_ok=True)
    cmd = [args.qemu, "-M", "virt", "-cpu", "neoverse-n1", "-smp", "4",
           "-m", "3G", "-accel", "tcg,thread=multi", "-display", "none",
           "-nic", "none", "-monitor", "none", "-no-reboot",
           "-serial", f"file:{serial}", "-kernel", str(kernel()),
           "-initrd", str(initramfs),
           "-append", "console=ttyAMA0 quiet rdinit=/init"]
    print("booting QEMU ...", flush=True)
    try:
        rc = subprocess.call(cmd, timeout=args.timeout)
    except subprocess.TimeoutExpired:
        raise SystemExit(f"QEMU timed out; see {serial}")
    text = serial.read_text("utf-8", "replace")
    if rc or BEGIN not in text or END not in text:
        raise SystemExit(f"QEMU run gave no results (exit {rc}); see {serial}")
    blob = base64.b64decode(text.split(BEGIN, 1)[1].split(END, 1)[0])
    results = WORK / "arm64"
    shutil.rmtree(results, ignore_errors=True)
    with tarfile.open(fileobj=io.BytesIO(blob), mode="r:gz") as tf:
        tf.extractall(results, filter="data")
    return results


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--guest", action="store_true", help=argparse.SUPPRESS)
    ap.add_argument("--zig", default=os.environ.get("ZIG") or shutil.which("zig"))
    ap.add_argument("--qemu", default=shutil.which("qemu-system-aarch64"))
    ap.add_argument("--exe", type=Path,
                    default=ROOT / "build" / "linux-arm64-cross" / "Lovelock")
    ap.add_argument("--game-dir", type=Path,
                    default=os.environ.get("SIMEARTH_DIR"))
    ap.add_argument("--seconds", type=int, default=8,
                    help="smoke test length in the emulator")
    ap.add_argument("--playtests", default="title_main_help,view_icons",
                    help="playtest scenarios to run (comma-separated, may be"
                         " empty); others can fail on emulation speed alone")
    ap.add_argument("--timeout", type=int, default=1800)
    args = ap.parse_args()
    if args.guest:
        return guest_main()
    for label, path in (("--zig", args.zig), ("--qemu", args.qemu),
                        ("--exe", args.exe), ("--game-dir", args.game_dir)):
        if not path or not Path(path).exists():
            raise SystemExit(f"{label} not found: {path}")
    if args.exe.read_bytes()[18:20] != b"\xb7\x00":
        raise SystemExit(f"{args.exe} is not an ARM64 ELF program")

    WORK.mkdir(parents=True, exist_ok=True)
    game = Path(args.game_dir)
    host = "x86_64-windows-gnu" if os.name == "nt" else "x86_64-linux-musl"
    guest = "aarch64-linux-musl"
    programs = {
        "Lovelock": args.exe,
        "Lovelock_vclock": build_vclock(args.zig, guest, WORK / "vclock-arm64"),
        "arch_fixture": compile_zig(args.zig, guest, WORK / "fixture-arm64",
                                    list(arch_fixture_test.SOURCES),
                                    ["-std=c11", "-DAUDIO_OFFLINE_TEST"]),
    }
    x64_exe = build_vclock(args.zig, host, WORK / (
        "vclock-x64.exe" if os.name == "nt" else "vclock-x64"))
    arm = boot(args, build_initramfs(programs, game, {
        "seconds": args.seconds, "playtests": args.playtests}))
    x64 = WORK / "x64"
    shutil.rmtree(x64, ignore_errors=True)
    play_games(x64_exe, game, x64 / "games")

    failures = 0

    def report(ok: bool, text: str) -> None:
        nonlocal failures
        failures += not ok
        print(f"{'PASS' if ok else 'FAIL'} {text}")

    status = json.loads((arm / "status.json").read_text())
    print(f"guest: {status.pop('machine')}, Linux {status.pop('kernel')}")
    for name, rc in status.items():
        report(rc == 0, f"{name} on ARM64 (exit {rc})")
    expected = arch_fixture_test.EXPECTED
    got = dict(l.split() for l in
               (arm / "arch_fixture.log").read_text().splitlines())
    bad = [n for n in expected if expected[n] != got.get(n)]
    report(not bad, f"architecture digests match x64 ({len(expected)})"
           + (f": differ {bad}" if bad else ""))

    for name in GAMES:
        a, b = arm / "games" / name, x64 / "games" / name
        for file, label in (("recomp.pla", "save"), ("recomp.bmp", "final frame")):
            pair = [(d / file).read_bytes() if (d / file).is_file() else None
                    for d in (a, b)]
            digest = hashlib.sha256(pair[0] or b"").hexdigest()[:16]
            report(pair[0] is not None and pair[0] == pair[1],
                   f"{name}: {label} identical to x64 ({digest})")
        for side in (a, b):
            rc = subprocess.call(
                [sys.executable, str(ROOT / "tools" / "save_format.py"),
                 str(side / "recomp.pla")], stdout=subprocess.DEVNULL)
            report(rc == 0, f"{name}: save_format.py accepts the "
                   + ("ARM64" if side is a else "x64") + " save")
    print(f"arm64_emu_test: {failures} failures; results in {WORK}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
