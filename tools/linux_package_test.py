#!/usr/bin/env python3
"""Check the packaged Linux build with a real X11 window and real sound.

    python3 tools/linux_package_test.py --stage <unpacked release folder>
    python3 tools/linux_package_test.py --appimage <file.AppImage>

Needs no game files.  Lovelock's own --prepare builds the program with the
bundled Python, Zig and SDL2, exactly as on a player's PC; only the lifter is
swapped for one that writes a stand-in for the lifted code, which draws 16 color
bars and plays a 440 Hz tone.  Private Xvfb and PulseAudio servers are started,
so nothing appears or sounds on this machine.  SDL's dummy drivers are never used:
they hid that v0.6.0 could open neither a window nor a sound device.

Needs Xvfb, xwininfo, xwd, xdotool, pulseaudio, pactl, parec and readelf.  With
--wayland it also opens both windows natively in Weston, which draws into the same
Xvfb; that needs weston and Mesa's EGL and GLES libraries.  Works with Python 3.6 so that it also runs inside old distributions.
"""
import argparse
import array
import os
import re
import shutil
import signal
import struct
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MAX_GLIBC = (2, 17)      # LINUX_TARGET in scripts/package_builder.py
SYSTEM_LIBS = {"libc.so.6", "libm.so.6", "libdl.so.2", "libpthread.so.0", "librt.so.1",
               "ld-linux-x86-64.so.2"}

STUB_LIFTER = r'''
import sys
from pathlib import Path
APP = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(APP / "tools"))
import symbol_metadata
opt = dict(a[2:].split("=", 1) for a in sys.argv[1:])
gen = Path(opt["out"])
gen.mkdir(parents=True, exist_ok=True)
symbol_metadata.write_catalog_metadata(Path(opt["catalog"]), gen, root=APP)
(gen / "recomp_all.h").write_text("""#include "../cpu.h"
#include "../runtime16.h"
#include "recomp_symbols.h"
""")
(gen / "recomp_stub.c").write_text("""#include "recomp_all.h"
void recomp_tick(CPU *cpu);
void fn_2A0EF(CPU *cpu)
{
    cpu->ax = 0x0010;                       /* EGA 640x350, 16 colors */
    int_handler(cpu, 0x10);
    for (int p = 0; p < 4; p++) {
        port_out8(cpu, 0x3C4, 2);
        port_out8(cpu, 0x3C5, (uint8_t)(1 << p));
        for (int y = 0; y < 350; y++)
            for (int x = 0; x < 80; x++)
                mem_write8(cpu, 0xA000, (uint16_t)(y * 80 + x),
                           (x / 5) >> p & 1 ? 0xFF : 0);
    }
    port_out8(cpu, 0x43, 0xB6);             /* speaker: 1193182 / 2712 Hz */
    port_out8(cpu, 0x42, 2712 & 0xFF);
    port_out8(cpu, 0x42, 2712 >> 8);
    port_out8(cpu, 0x61, port_in8(cpu, 0x61) | 3);
    while (!cpu->halted) {
        recomp_tick(cpu);
        platform_sleep_ms(5);
    }
}
int recomp_dispatch(CPU *cpu, unsigned seg, unsigned off)
{ (void)cpu; (void)seg; (void)off; return 0; }
void recomp_dump_misses(const char *path) { (void)path; }
""")
print("stand-in lifter: no game code")
'''


# Tests the real lift driver and pcrecomp before the stand-in replaces them:
# `push ax; ret` must continue at the pushed address.  Plain pcrecomp has no
# computed_ret, and then every player's build would fail.
LIFTER_CHECK = r'''
import sys
sys.path.insert(0, sys.argv[1])
import lift_simearth as d
code = bytes((0x50, 0xC3))
lifter = d.SmcLifter(hdr_size=0, known_funcs={}, computed_ret=True, smc_sites={})
lifter.dispatch = True
d.lift16._CODE_SEG = "0040"
body = lifter.lift_function("probe", d.Decoder(code, base_offset=0).decode_all(), 0, is_far=True)
print(body)
sys.exit("recomp_dispatch(cpu, SEG_0040, _rt)" not in body)
'''


def fake_game(folder):
    """Files that pass the setup checks.  They contain nothing but zeros."""
    folder.mkdir(parents=True)
    exe = bytearray(0x5200 + 0x70000)
    exe[0:2] = b"MZ"
    exe[8:10] = struct.pack("<H", 0x520)
    exe[0x18:0x1A] = struct.pack("<H", 0x1C)
    (folder / "SIMEARTH.EXE").write_bytes(bytes(exe))
    for name in ("GR.OVL", "GLOBE.OVL", "MAP.OVL", "SIM.OVL", "SHARED.DAT", "HCEGAIA.DAT"):
        (folder / name).write_bytes(bytes(64))
    for name in ("SHARED.NDX", "HCEGAIA.NDX"):
        (folder / name).write_bytes(bytes(36))
    (folder / "SIMEARTH.CFG").write_bytes(b"Display Mode: E\r\nSound Mode: I\r\n")


def output(cmd, env=None):
    return subprocess.run([str(c) for c in cmd], env=env, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT).stdout.decode("utf-8", "replace")


class Test:
    def __init__(self, work):
        self.work = work
        self.failures = 0
        self.procs = []
        self.env = {k: v for k, v in os.environ.items() if not k.startswith(
            ("SDL_", "SIMEARTH_", "LOVELOCK_", "RECOMPLAUNCHER_", "XDG_", "PULSE_",
             "WAYLAND_", "DISPLAY", "XAUTHORITY", "DBUS_", "ALSA_"))}
        for var, name in (("HOME", "home"), ("XDG_RUNTIME_DIR", "run")):
            (work / name).mkdir()
            (work / name).chmod(0o700)
            self.env[var] = str(work / name)

    def check(self, name, ok, detail=""):
        self.failures += not ok
        print("%s %s%s" % ("PASS" if ok else "FAIL", name,
                           ": " + detail if detail else ""), flush=True)
        return ok

    def start(self, cmd, log, env=None, **kw):
        with open(str(self.work / log), "wb") as f:
            p = subprocess.Popen([str(c) for c in cmd], env=env or self.env, stdout=f,
                                 stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
                                 start_new_session=True, **kw)
        self.procs.append(p)
        return p

    def log(self, name):
        return (self.work / name).read_text(encoding="utf-8", errors="replace")

    @staticmethod
    def stop(p):
        try:
            os.killpg(p.pid, signal.SIGKILL)
        except OSError:
            pass
        p.wait()

    def xserver(self, size="1600x1000"):
        rfd, wfd = os.pipe()
        # Without -noreset the server restarts whenever its last client leaves, and
        # refuses a program that connects just then (xwininfo runs while one starts).
        self.start(["Xvfb", "-noreset", "-displayfd", wfd, "-screen", "0", size + "x24",
                    "-nolisten", "tcp"], "xvfb.log", pass_fds=(wfd,))
        os.close(wfd)
        number = os.read(rfd, 16).decode().strip()
        os.close(rfd)
        if not number:
            raise SystemExit("Xvfb did not start:\n" + self.log("xvfb.log")[-600:])
        self.env["DISPLAY"] = ":" + number

    def servers(self):
        self.xserver()
        sock = self.work / "run" / "pulse.sock"
        self.start(["pulseaudio", "-n", "--daemonize=no", "--exit-idle-time=-1",
                    "--use-pid-file=no", "--disable-shm=yes",
                    "--load=module-null-sink sink_name=test",
                    "--load=module-native-protocol-unix auth-anonymous=1 socket=%s" % sock],
                   "pulse.log")
        self.env["PULSE_SERVER"] = "unix:%s" % sock
        for _ in range(50):
            if "test" in output(["pactl", "list", "short", "sinks"], self.env):
                return
            time.sleep(0.2)
        raise SystemExit("PulseAudio did not start:\n" + self.log("pulse.log"))

    def window(self, title, proc, seconds=20):
        """Wait for a visible window whose title matches; returns its id."""
        end = time.time() + seconds
        while time.time() < end and proc.poll() is None:
            tree = output(["xwininfo", "-root", "-tree"], self.env)
            for m in re.finditer(r'^\s+(0x[0-9a-f]+) "([^"]*)"', tree, re.M):
                if re.search(title, m.group(2)) and "IsViewable" in output(
                        ["xwininfo", "-id", m.group(1)], self.env):
                    return m.group(1)
            time.sleep(0.25)
        return None

    def click(self, wid, x, y):
        """Click a point of the 640x400 setup window with the real mouse pointer."""
        info = output(["xwininfo", "-id", wid], self.env)
        left, top, width = (int(re.search(k + r":\s+(-?\d+)", info).group(1)) for k in
                            ("Absolute upper-left X", "Absolute upper-left Y", "Width"))
        output(["xdotool", "mousemove", left + x * width // 640, top + y * width // 640,
                "sleep", "0.3", "click", "1"], self.env)

    def colors(self, wid):
        """Colors that cover at least 1% of the window, from its real pixels."""
        raw = subprocess.run(["xwd", "-silent", "-id", wid], env=self.env,
                             stdout=subprocess.PIPE).stdout
        if len(raw) < 100:
            return {}
        h = struct.unpack(">25I", raw[:100])
        header, width, height, order, bpp, stride, ncolors = (
            h[0], h[4], h[5], h[7], h[11], h[12], h[19])
        if bpp != 32:
            raise SystemExit("unexpected window format: %d bits" % bpp)
        body, seen = raw[header + ncolors * 12:], {}
        fmt = "%s%dI" % (">" if order else "<", width)
        for y in range(0, height, 4):
            for v in struct.unpack_from(fmt, body, y * stride)[::4]:
                seen[v & 0xFFFFFF] = seen.get(v & 0xFFFFFF, 0) + 1
        total = sum(seen.values())
        return {k: n for k, n in seen.items() if n * 100 >= total}

    def recorded(self, seconds):
        """Record what reaches the sound server: (peak, frequency in Hz)."""
        rate = 44100
        p = subprocess.Popen(["parec", "-d", "test.monitor", "--format=s16le", "--channels=1",
                              "--rate=%d" % rate], env=self.env, stdout=subprocess.PIPE)
        want, data = seconds * rate * 2, b""
        while len(data) < want:
            chunk = p.stdout.read(want - len(data))
            if not chunk:
                break
            data += chunk
        p.kill()
        p.wait()
        pcm = array.array("h", data[:len(data) & ~1])[rate // 2:]
        if not pcm:
            return 0, 0
        rises = sum(1 for a, b in zip(pcm, pcm[1:]) if a <= 0 < b)
        return max(abs(v) for v in pcm), rises * rate // len(pcm)


def check_binary(t, name, exe):
    dyn, versions = output(["readelf", "-d", exe]), output(["readelf", "-V", exe])
    needed = set(re.findall(r"\(NEEDED\).*\[(.+?)\]", dyn))
    t.check(name + " uses the system's glibc and nothing else",
            "libc.so.6" in needed and needed <= SYSTEM_LIBS, " ".join(sorted(needed)) or "static")
    glibc = max([tuple(int(n) for n in v.split(".")) for v in
                 re.findall(r"GLIBC_([\d.]+)", versions)] or [(99,)])
    t.check(name + " starts on glibc %d.%d" % MAX_GLIBC, glibc <= MAX_GLIBC,
            "needs " + ".".join(map(str, glibc)))


def check_no_display(t, name, cmd):
    env = {k: v for k, v in t.env.items() if k != "DISPLAY"}
    p = t.start(cmd, "nodisplay.log", env)
    try:
        code = p.wait(15)
    except subprocess.TimeoutExpired:
        code = "still running, unseen"
    t.stop(p)
    text = t.log("nodisplay.log")
    t.check(name + " without a display stops and says why",
            code == 1 and "needs a graphical desktop" in text, "exit %s" % code)
    if code != 1:
        print(text[-1500:])


def check_game(t, name, p, log):
    wid = t.window("^Lovelock$", p)
    if not t.check(name + ": the game window opens", wid is not None, t.log(log)[-1500:]):
        return
    # SDL replaces its first window when the renderer needs another kind, so the one
    # found above may be gone: look it up again for each picture.
    end, n = time.time() + 10, 0
    while n != 16 and time.time() < end and p.poll() is None:
        time.sleep(1)
        wid = t.window("^Lovelock$", p, 2)
        t.bars = set(t.colors(wid)) if wid else set()
        n = len(t.bars)
    t.check(name + ": it shows the 16 color bars", n == 16, "%d colors" % n)
    streams = output(["pactl", "list", "short", "sink-inputs"], t.env).strip()
    t.check(name + ": PulseAudio has a stream from the game", bool(streams), streams)
    peak, hz = t.recorded(3)
    t.check(name + ": the 440 Hz tone reaches the sound server",
            peak > 500 and 420 < hz < 460, "peak %d, %d Hz" % (peak, hz))


def gl_loaded(t, program):
    """Has a running program of this test opened the graphics driver?"""
    for p in Path("/proc").glob("[0-9]*"):
        try:
            if os.readlink(str(p / "exe")) == str(program):
                return "libEGL" in (p / "maps").read_text()
        except OSError:
            pass
    return None


def check_wayland(t, exe, built, play):
    """Native windows: DISPLAY is not set, so XWayland cannot be what works."""
    p = t.start(["weston", "--backend=x11-backend.so", "--renderer=pixman", "--no-config",
                 "--socket=weston", "--idle-time=0", "--width=800", "--height=500"], "weston.log")
    wid = t.window("^Weston", p)
    if not t.check("Weston starts", wid is not None, t.log("weston.log")[-800:]):
        return
    time.sleep(2)
    before = set(t.colors(wid))
    env = {k: v for k, v in t.env.items() if k != "DISPLAY"}
    env["WAYLAND_DISPLAY"] = "weston"
    for name, cmd in (("setup window", [exe, "--gui"]), ("game", play)):
        log = "wayland-%s.log" % name.split()[0]
        q = t.start(cmd, log, env)
        time.sleep(4)
        seen = set(t.colors(wid))
        shown = t.bars <= seen if name == "game" else len(seen - before) >= 3
        t.check("native Wayland: the %s is drawn" % name, q.poll() is None and shown,
                "%d new colors" % len(seen - before) if shown else t.log(log)[-1200:])
        if name == "game":
            t.check("native Wayland: the game draws with OpenGL ES", gl_loaded(t, built) is True)
        t.stop(q)
        time.sleep(1)
    t.stop(p)


def check_upgrade(t, exe, data, built):
    """Lovelock was updated and the player's original game folder is gone."""
    marker, ran = data / "build" / "ready.json", t.work / "old program ran"
    current = marker.read_text()
    marker.write_text(current.replace("build_id=", "build_id=old"))
    built.write_text('#!/bin/sh\ntouch "%s"\n' % ran)
    built.chmod(0o755)
    shutil.rmtree(str(t.work / "game"))
    code = t.start([exe, "--play", data / "build", "--data=%s" % data], "old.log").wait()
    t.check("--play refuses a build of an older version",
            code == 1 and "Run setup again" in t.log("old.log"), "exit %d" % code)
    state = t.work / "state.txt"
    t.start([exe, "--gui", "--data=%s" % data], "state.log", dict(
        t.env, LOVELOCK_BUILDER_UI_SCRIPT="dump-state:%s;quit" % state)).wait()
    text = state.read_text(errors="replace")
    t.check("setup window asks to build again and turns Play off",
            "status=Lovelock was updated. Press Build." in text
            and "play_enabled=0" in text and "build_enabled=1" in text)

    p = t.start([exe, "--gui", "--data=%s" % data], "upgrade.log")
    wid = t.window("Lovelock Builder", p)
    if not t.check("setup window opens after an update", wid is not None):
        return
    time.sleep(1)
    t.click(wid, 268, 370)              # Play, which must do nothing
    time.sleep(1)
    t.click(wid, 96, 370)               # Build
    end = time.time() + 240
    while time.time() < end and not (marker.is_file() and marker.read_text() == current):
        time.sleep(0.5)
    t.check("Build button builds from the kept game copy",
            marker.is_file() and marker.read_text() == current, t.log("upgrade.log")[-1500:])
    t.check("the old program was never started", not ran.exists())
    time.sleep(1)
    t.click(wid, 268, 370)
    check_game(t, "Play button", p, "upgrade.log")
    t.stop(p)


def check_lifter(t, stage, python=None):
    payload = stage / "payload"
    env = dict(t.env, PYTHONDONTWRITEBYTECODE="1", PYTHONHOME=str(payload / "python"),
               PCRECOMP_HOME=str(payload / "app" / "vendor" / "pcrecomp"))
    p = subprocess.run([str(python or payload / "python" / "bin" / "python3"), "-B", "-c",
                        LIFTER_CHECK, str(payload / "app" / "tools")], env=env,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    t.check("packaged lifter handles computed returns", p.returncode == 0,
            "" if p.returncode == 0 else p.stdout.decode("utf-8", "replace")[-800:])


def run(t, stage, wayland):
    exe, data = stage / "Lovelock", t.work / "data folder"
    built = data / "build" / "Lovelock"
    check_binary(t, "setup program", exe)

    p = t.start([exe], "gui.log")       # as from a desktop icon: no arguments
    wid = t.window("Lovelock Builder", p)
    if t.check("setup window opens", wid is not None, t.log("gui.log")[-800:]):
        time.sleep(1)
        n = len(t.colors(wid))
        t.check("setup window is drawn", n >= 3, "%d colors" % n)
    t.stop(p)
    p = t.start([exe, "--gui"], "gui.log", dict(t.env, SDL_VIDEODRIVER="wayland"))
    t.check("setup window opens with SDL_VIDEODRIVER=wayland",
            t.window("Lovelock Builder", p) is not None and "note: SDL_VIDEODRIVER" in t.log("gui.log"))
    t.stop(p)
    check_no_display(t, "setup program", [exe, "--gui"])

    check_lifter(t, stage)
    (stage / "payload/app/tools/lift_simearth.py").write_text(STUB_LIFTER)
    fake_game(t.work / "game")
    began = time.time()
    code = t.start([exe, "--prepare", "--game=%s" % (t.work / "game"), "--data=%s" % data],
                   "prepare.log").wait()
    if not t.check("--prepare builds the program with the bundled tools",
                   code == 0 and built.is_file(), "exit %d, %.0f s" % (code, time.time() - began)):
        print(t.log("prepare.log")[-6000:])
        return
    check_binary(t, "built program", built)

    play = [exe, "--play", data / "build", "--data=%s" % data, "--scale=1"]
    check_upgrade(t, exe, data, built)

    # Drivers this SDL2 does not have, which players may have set for other games.
    p = t.start(play, "play.log", dict(t.env, SDL_VIDEODRIVER="wayland", SDL_AUDIODRIVER="pipewire"))
    check_game(t, "--play with other SDL drivers set", p, "play.log")
    t.check("on X11 the game draws without the graphics driver", gl_loaded(t, built) is False)
    t.stop(p)
    t.check("the game says that it chose other drivers", t.log("play.log").count("note: SDL_") == 2)
    check_no_display(t, "game", play)
    if wayland:
        check_wayland(t, exe, built, play)

    # ALSA alone, for systems without PulseAudio or PipeWire.
    (t.work / "home" / ".asoundrc").write_text("pcm.!default { type null }\n")
    env = dict(t.env, SDL_AUDIODRIVER="alsa", SIMEARTH_WATCHDOG="2", SIMEARTH_TRACE="1")
    t.start(play, "alsa.log", env).wait()
    text = t.log("alsa.log")
    t.check("sound also opens through ALSA", "SDL audio opened driver=alsa" in text,
            "" if "driver=alsa" in text else text[-800:])
    (t.work / "home" / ".asoundrc").write_text("pcm.!default { type hw card 31 }\n")
    env = dict(t.env, PULSE_SERVER="unix:/nonexistent", SIMEARTH_WATCHDOG="2")
    t.start(play, "nosound.log", env).wait()
    t.check("without a sound server the game runs and says so",
            "warning: playing without sound" in t.log("nosound.log")
            and "booting" in t.log("nosound.log"))


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    src = ap.add_mutually_exclusive_group(required=True)
    src.add_argument("--stage", type=Path, help="unpacked release folder (not changed)")
    src.add_argument("--appimage", type=Path)
    ap.add_argument("--work", type=Path, default=ROOT / "work" / "linux_package_test")
    ap.add_argument("--wayland", action="store_true", help="also test native Wayland windows")
    args = ap.parse_args()
    if not sys.platform.startswith("linux"):
        print("linux_package_test: Linux only", file=sys.stderr)
        return 2
    missing = [c for c in ("Xvfb", "xwininfo", "xwd", "xdotool", "pulseaudio", "pactl", "parec", "readelf") +
               (("weston",) if args.wayland else ())
               if not shutil.which(c)]
    if missing:
        print("linux_package_test: missing " + ", ".join(missing), file=sys.stderr)
        return 2
    work = args.work.resolve()
    shutil.rmtree(str(work), ignore_errors=True)
    work.mkdir(parents=True)
    t = Test(work)
    try:
        t.servers()
        if args.appimage:
            image = args.appimage.resolve()
            p = t.start([image, "--appimage-extract-and-run"], "appimage.log")
            t.check("AppImage opens the setup window",
                    t.window("Lovelock Builder", p, 60) is not None, t.log("appimage.log")[-800:])
            t.stop(p)
            subprocess.run([str(image), "--appimage-extract"], cwd=str(work), check=True,
                           stdout=subprocess.DEVNULL)
            stage = work / "squashfs-root" / "usr" / "bin"
        else:
            stage = work / "install folder"
            shutil.copytree(str(args.stage), str(stage))
        run(t, stage, args.wayland)
    finally:
        for p in reversed(t.procs):
            t.stop(p)
    print("linux_package_test: %d failures" % t.failures)
    return 1 if t.failures else 0


if __name__ == "__main__":
    sys.exit(main())
