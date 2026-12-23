#!/usr/bin/env python3
"""Check Lovelock in a native Wayland window (issue #73).

    python3 tools/linux_wayland_test.py --exe <Lovelock> --game-dir <SimEarth folder>

Linux only.  Nothing appears on this machine's desktop: the Sway and Weston
compositors draw into a private Xvfb, and xdotool moves its pointer and presses its
keys, which reach the game as real Wayland input.  --exe should be the program that
the Linux package built ({data}/build/Lovelock), because it has the SDL2 that players
get.

Sway checks scaling of 100 to 200%, two monitors with different scaling, resizing,
fullscreen, focus and the file window.  Weston leaves title bars to the program, as
GNOME does, so it checks the one that libdecor draws.

Needs Xvfb, xdotool, xwininfo, sway, grim, zenity, weston and the libdecor cairo
plugin.  A real desktop, graphics driver, touchpad and monitor are not covered; see
"Manual check with scaled monitors" in docs/QOL.md.
"""
import argparse
import json
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

from linux_package_test import ROOT, Test, output
from linux_window_smoke import DLG_CONTINUE, FILE_HEADER, FILE_LOAD

OUT1, OUT2 = (1600, 1100), (1400, 900)      # monitors in px
CYAN = b"\x55\xff\xff"                      # the game's menu bar


def ppm(data):
    m = re.match(rb"P6\s+(\d+)\s+(\d+)\s+255\s", data)
    return (int(m.group(1)), int(m.group(2)), data[m.end():]) if m else (0, 0, b"")


class Game:
    """Lovelock on the compositor of t."""

    def __init__(self, t, args, name, **env):
        self.t, self.cwd = t, t.work / name
        self.cwd.mkdir()
        self.logname = name + ".log"
        # No DISPLAY: X11 cannot be what makes this work.
        env = dict({k: v for k, v in t.env.items() if k != "DISPLAY"},
                   SIMEARTH_PREFS=str(self.cwd / "host.ini"), SIMEARTH_TRACE="1",
                   SDL_AUDIODRIVER="dummy", **env)
        self.p = t.start([args.exe, "--game-dir", args.game_dir], self.logname, env,
                         cwd=str(self.cwd))

    def log(self):
        return self.t.log(self.logname)

    def wait(self, pattern, start=0, seconds=8):
        """The first match after position start of the log, or None."""
        end = time.time() + seconds
        while True:
            m = re.compile(pattern).search(self.log(), start)
            if m or time.time() > end:
                return m
            time.sleep(0.05)

    def client(self, start=0):
        """The last client size in px that the game noticed, after its scale."""
        found = re.findall(r"virtual UI \S+ physical=(\d+) client=(\d+)x(\d+)", self.log()[start:])
        return tuple(map(int, found[-1])) if found else (0, 0, 0)

    def frame(self):
        """Size of the picture in game pixels."""
        return tuple(map(int, re.findall(r"virtual UI (\d+)x(\d+)", self.log())[-1]))


class Sway:
    def __init__(self, t, scale, scale2=None):
        self.t = t
        cfg = t.work / "sway.cfg"
        cfg.write_text(
            "output * bg #204020 solid_color\n"
            "output X11-1 mode %dx%d position 0 0 scale %s\n" % (OUT1 + (scale,)) +
            ("output X11-2 mode %dx%d position 3000 0 scale %s\n" % (OUT2 + (scale2,))
             if scale2 else "") +
            'for_window [app_id=".*"] floating enable\nfocus_follows_mouse no\n')
        for old in (t.work / "run").glob("wayland-*"):
            old.unlink()
        env = dict(t.env, WLR_BACKENDS="x11", WLR_RENDERER="pixman",
                   WLR_X11_OUTPUTS="2" if scale2 else "1", LIBGL_ALWAYS_SOFTWARE="1")
        self.p = t.start(["sway", "-c", cfg], "sway.log", env)
        run = t.work / "run"
        for _ in range(100):
            sock = list(run.glob("sway-ipc.*.%d.sock" % self.p.pid))
            wl = [f for f in run.glob("wayland-*") if f.suffix != ".lock"]
            if sock and wl and self.msg("-t", "get_outputs", sock=sock[0]):
                break
            time.sleep(0.1)
        else:
            raise SystemExit("Sway did not start:\n" + t.log("sway.log")[-1500:])
        self.sock = sock[0]
        t.env["WAYLAND_DISPLAY"] = wl[0].name
        self.origins = []                   # of the outputs, on the X screen
        for i, out in enumerate((OUT1, OUT2)[:2 if scale2 else 1]):
            wid = self.x_window(i)
            left = i * OUT1[0]
            self.x("windowmove", wid, left, 0, "windowsize", wid, *out)
            self.origins.append((left, wid))
        time.sleep(0.5)
        self.focus_x(0)

    def x(self, *args):
        return output(["xdotool"] + list(args), self.t.env)

    def x_window(self, i):
        """The X window of output i.  They have no names, but ids in order."""
        for _ in range(50):
            tree = output(["xwininfo", "-root", "-tree"], self.t.env)
            ids = sorted(re.findall(r"^     (0x[0-9a-f]+) ", tree, re.M), key=lambda n: int(n, 16))
            if len(ids) > i:
                return ids[i]
            time.sleep(0.1)
        raise SystemExit("no X window for output %d" % (i + 1))

    def focus_x(self, i):
        self.x("windowfocus", self.origins[i][1])

    def msg(self, *args, sock=None):
        text = subprocess.run(["swaymsg", "-s", str(sock or self.sock), "-r"] + [str(a) for a in args],
                              env=self.t.env, stdout=subprocess.PIPE,
                              stderr=subprocess.DEVNULL).stdout.decode()
        try:
            return json.loads(text)
        except ValueError:
            return None

    def windows(self):
        found = []

        def walk(node):
            if node.get("app_id"):
                found.append(node)
            for child in node["nodes"] + node["floating_nodes"]:
                walk(child)
        walk(self.msg("-t", "get_tree"))
        return found

    def window(self, app, seconds=10):
        end = time.time() + seconds
        while time.time() < end:
            for w in self.windows():
                if app.lower() in w["app_id"].lower():
                    return w
            time.sleep(0.1)
        return None

    def content(self, app="Lovelock"):
        """Position and size of the picture, in desktop units."""
        w = self.window(app)
        r, i = w["rect"], w["window_rect"]
        return r["x"] + i["x"], r["y"] + i["y"], i["width"], i["height"]

    def align(self, i=0):
        """Put the picture at 12,36 of output i: whole px at every scaling used here."""
        self.msg('[app_id="(?i)lovelock"] move absolute position %d 11' % (3000 * i + 10))
        time.sleep(0.5)

    def shot(self, i):
        env = dict(self.t.env)
        return ppm(subprocess.run(["grim", "-t", "ppm", "-o", "X11-%d" % (i + 1), "-"], env=env,
                                  stdout=subprocess.PIPE).stdout)

    def point(self, i, x, y):
        """Move the pointer to a px of output i."""
        self.x("mousemove", self.origins[i][0] + x, y)
        time.sleep(0.12)

    def close(self):
        self.t.stop(self.p)


def picture(sway, i):
    """The picture on output i in px: left, top, width, height, and the pixels."""
    w, h, px = sway.shot(i)
    row = CYAN * 60
    top = next((y for y in range(h) if row in px[y * w * 3:(y + 1) * w * 3]), None)
    if top is None:
        return None
    line = px[top * w * 3:(top + 1) * w * 3]
    left = next(x for x in range(w) if line[x * 3:x * 3 + 180] == row)
    right = max(x for x in range(w) if line[x * 3:x * 3 + 3] == CYAN)
    return left, top, right - left + 1, (w, h, px)


def sharp(pic, scale, rows_too=True):
    """Each game pixel is a block of scale x scale equal screen pixels."""
    left, top, width, (w, h, px) = pic
    for gy in range(0, 200, 3):
        rows = [px[((top + gy * scale + k) * w + left) * 3:][:width // scale * scale * 3]
                for k in range(scale)]
        if rows_too and any(r != rows[0] for r in rows):
            return False
        points = [rows[0][x * 3:x * 3 + 3] for x in range(width // scale * scale)]
        if any(points[x] != points[x - x % scale] for x in range(len(points))):
            return False
    return True


def check_clicks(t, name, sway, game, i, output_scale):
    """Click the corners and the middle: the game must see exactly that pixel."""
    _, cw, ch = game.client()
    fw, fh = game.frame()                   # a small window shows it reduced
    x0, y0, w, h = sway.content()
    ox = 3000 if i else 0
    left, top = round((x0 - ox) * output_scale), round(y0 * output_scale)
    # Not the outermost px: a compositor's frame may cover part of it.
    wrong = []
    for x, y in ((3, 3), (cw - 4, 3), (3, ch - 4), (cw - 4, ch - 4), (cw // 2, ch // 2)):
        start = len(game.log())
        sway.point(i, left + x, top + y)
        sway.x("click", "3")                # does nothing in the menus
        m = game.wait(r"mouse button \d down at (-?\d+),(-?\d+)", start, 3)
        got = m and (int(m.group(1)), int(m.group(2)))
        # SDL2 hands on whole desktop units, which are up to output_scale px, and
        # Sway takes the screen for 1066 units wide at 150%, not 1066.67.
        slack = 0 if output_scale == 1 else 1 if output_scale in (1.25, 2) else 2
        want = x * fw // cw, y * fh // ch
        if not got or max(abs(got[0] - want[0]), abs(got[1] - want[1])) > slack:
            wrong.append("%d,%d -> %s instead of %s" % (x, y, got, want))
    t.check(name + ": clicks land where the pointer is", not wrong, "; ".join(wrong))


def check_scale(t, args, factor):
    name = "%d%%" % round(factor * 100)
    sway = Sway(t, factor)
    game = Game(t, args, "sway%d" % round(factor * 100))
    try:
        if not t.check(name + ": a native Wayland window opens",
                       sway.window("lovelock") is not None):
            return
        game.wait(r"\[HOST\] planet load")
        time.sleep(1.5)
        sway.align()
        x, y, w, h = sway.content()
        scale, cw, ch = game.client()
        t.check(name + ": the picture has the screen's own pixels",
                abs(w * factor - cw) <= factor and abs(h * factor - ch) <= factor,
                "%dx%d px in %dx%d units" % (cw, ch, w, h))
        want = {1: 2, 1.25: 2, 1.5: 2, 2: 2}[factor]    # 150 and 200% would not fit
        t.check(name + ": the window fits the monitor", scale == want and
                w * factor <= OUT1[0] and h * factor <= OUT1[1], "%dx" % scale)
        pic = picture(sway, 0)
        # At 150% the window is 467 units high.  The game draws 701 px for them, as the
        # protocol wants, and Sway fits those into 700.5: its rows are a little soft.
        t.check(name + ": every game pixel is %d screen pixels wide%s" % (
                    scale, "" if factor == 1.5 else " and high"),
                pic is not None and sharp(pic, scale, factor != 1.5),
                "" if pic else "no menu bar found")
        check_clicks(t, name, sway, game, 0, factor)

        start = len(game.log())
        sway.x("key", "F11")
        full = game.wait(r"fullscreen=1", start)
        time.sleep(1)
        _, cw, ch = game.client(start)
        t.check(name + ": F11 fills the monitor", bool(full) and
                abs(cw - OUT1[0]) <= 2 and abs(ch - OUT1[1]) <= 2, "%dx%d" % (cw, ch))
        x0, y0, w0, h0 = sway.content()
        t.check(name + ": the compositor agrees", (x0, y0) == (0, 0) and
                abs(w0 * factor - OUT1[0]) <= 2, "%s" % ((x0, y0, w0, h0),))
        start = len(game.log())
        sway.x("key", "F11")
        game.wait(r"fullscreen=0", start)
        time.sleep(1)
        t.check(name + ": F11 again gives the old size", sway.content()[2:] == (w, h),
                "%dx%d, was %dx%d" % (sway.content()[2:] + (w, h)))

        # Larger: more workspace, same pixels.  Smaller: the whole picture, reduced.
        for word, px_w, px_h in (("larger", 1500, 960), ("smaller", 900, 600)):
            start = len(game.log())
            sway.msg('[app_id="(?i)lovelock"] resize set %d %d' % (px_w / factor, px_h / factor))
            sway.align()
            time.sleep(1)
            x, y, w, h = sway.content()
            _, cw, ch = game.client(start)
            fw, fh = game.frame()
            t.check("%s: a %s window reaches the game" % (name, word),
                    abs(w * factor - cw) <= 2 and abs(h * factor - ch) <= 2 and
                    ((fw, fh) == (cw // 16 * 8, ch // 2) if word == "larger" else (fw, fh) == (640, 350)),
                    "%dx%d units, %dx%d px, %dx%d game pixels" % (w, h, cw, ch, fw, fh))
            check_clicks(t, "%s %s" % (name, word), sway, game, 0, factor)

        sway.x("key", "F12")
        end = time.time() + 5
        while time.time() < end and not list(game.cwd.rglob("*.png")):
            time.sleep(0.1)
        t.check(name + ": F12 saves a screenshot", bool(list(game.cwd.rglob("*.png"))))
    finally:
        t.stop(game.p)
        sway.close()


def check_monitors(t, args):
    sway = Sway(t, 2, 1)
    game = Game(t, args, "monitors")
    try:
        if not t.check("two monitors: the window opens", sway.window("lovelock") is not None):
            return
        game.wait(r"\[HOST\] planet load")
        time.sleep(1.5)
        # A size of its own, so that the automatic one cannot hide a mistake.
        sizes = []
        for i, factor in ((0, 2), (1, 1), (0, 2)):
            sway.msg('[app_id="(?i)lovelock"] move container to output X11-%d' % (i + 1))
            # Focusing at once makes Sway repeat the old size while the game asks for
            # a new one, and Sway wins.
            time.sleep(1)
            sway.msg('[app_id="(?i)lovelock"] focus')
            sway.focus_x(i)
            sway.align(i)
            time.sleep(1)
            scale, cw, ch = game.client()
            _, _, w, h = sway.content()
            sizes.append((scale, w, h))
            step = "two monitors, move %d to %d%%" % (len(sizes) - 1, factor * 100)
            t.check(step + ": the picture has that monitor's pixels",
                    abs(w * factor - cw) <= 2 and abs(h * factor - ch) <= 2,
                    "%dx%d px in %dx%d units, %dx" % (cw, ch, w, h, scale))
            pic = picture(sway, i)
            t.check(step + ": sharp", pic is not None and sharp(pic, scale))
            check_clicks(t, step, sway, game, i, factor)
        t.check("two monitors: back to the first size", sizes[0] == sizes[2], str(sizes))
        t.check("two monitors: the size that belongs to each",
                [n[1:] for n in sizes] == [(640, 350), (1280, 700), (640, 350)], str(sizes))
    finally:
        t.stop(game.p)
        sway.close()


def check_focus_and_files(t, args):
    sway = Sway(t, 1)
    game = Game(t, args, "focus", SIMEARTH_ENHANCE="mute-focus")
    try:
        if not t.check("focus: the window opens", sway.window("lovelock") is not None):
            return
        game.wait(r"\[HOST\] planet load")
        time.sleep(1.5)
        for _ in range(2):                  # the title picture, then Help
            sway.x("key", "Return")
            time.sleep(1)
        start = len(game.log())
        sway.x("keydown", "Left")
        time.sleep(0.2)
        sway.msg("workspace 2")
        t.check("focus: a held key is released when the window loses it",
                bool(game.wait(r"focus-lost release keys=[1-9]|break scan=4B", start)))
        t.check("focus: sound off without it", bool(game.wait(r"mute user=0 focus=1", start)))
        sway.x("keyup", "Left")
        start = len(game.log())
        sway.msg("workspace 1")
        t.check("focus: sound on with it", bool(game.wait(r"mute user=0 focus=0", start)))

        time.sleep(0.5)
        scale, _, _ = game.client()
        x0, y0, _, _ = sway.content()

        def at(p):
            return x0 + p[0] * scale, y0 + p[1] * scale
        sway.point(0, *at(FILE_HEADER))
        sway.x("mousedown", "1")
        for k in range(1, 11):
            a, b = at(FILE_HEADER), at(FILE_LOAD)
            sway.point(0, a[0] + (b[0] - a[0]) * k // 10, a[1] + (b[1] - a[1]) * k // 10)
        sway.x("mouseup", "1")
        time.sleep(1)
        if not sway.window("zenity", 1):
            sway.point(0, *at(DLG_CONTINUE))
            sway.x("click", "1")
        opened = sway.window("zenity", 10)
        if t.check("files: Load Planet opens zenity's file window on Wayland",
                   opened is not None):
            start = len(game.log())
            time.sleep(1)
            sway.msg('[app_id="(?i)zenity"] focus')
            sway.x("key", "Escape")
            t.check("files: Escape there goes back to the game",
                    bool(game.wait(r"\[DIALOG\] .*cancelled", start)))
            time.sleep(0.5)
            t.check("files: the game has the focus again",
                    bool([w for w in sway.windows() if w["focused"] and
                          "lovelock" in w["app_id"].lower()]))
        start = len(game.log())
        sway.msg('[app_id="(?i)lovelock"] kill')
        try:
            code = game.p.wait(8)
        except subprocess.TimeoutExpired:
            code = "still running"
        t.check("closing the window ends the game", code == 0, "exit %s" % code)
    finally:
        t.stop(game.p)
        sway.close()


def check_title_bar(t, args, factor):
    """Weston has no title bars of its own, like GNOME."""
    name = "Weston %d%%" % (factor * 100)
    size = (1600 // factor, 1100 // factor)
    p = t.start(["weston", "--backend=x11-backend.so", "--renderer=pixman", "--no-config",
                 "--socket=weston", "--idle-time=0", "--scale=%d" % factor,
                 "--width=%d" % size[0], "--height=%d" % size[1]], "weston.log")
    t.env["WAYLAND_DISPLAY"] = "weston"
    game = None
    try:
        for _ in range(60):
            if (t.work / "run" / "weston").exists():
                break
            time.sleep(0.1)
        time.sleep(1)
        game = Game(t, args, "weston%d" % factor)
        game.wait(r"\[HOST\] planet load")
        time.sleep(2)
        wid = re.search(r'(0x[0-9a-f]+) "Weston', output(["xwininfo", "-root", "-tree"], t.env))
        w, h, px = xwd(t, wid.group(1))
        fake = type("Shot", (), {"shot": lambda self, i: (w, h, px)})()
        pic = picture(fake, 0)
        scale, cw, ch = game.client()
        if not t.check(name + ": the game is drawn sharp", pic is not None and sharp(pic, scale),
                       "%dx, %dx%d" % (scale, cw, ch)):
            return
        left, top = pic[0], pic[1]
        above = px[((top - 12 * factor) * w + left + cw // 4) * 3:][:3]
        outside = px[((top - 12 * factor) * w + max(left - 40 * factor, 0)) * 3:][:3]
        t.check(name + ": libdecor draws a title bar", above != outside,
                "%s and %s" % (above.hex(), outside.hex()))
        xdo = lambda *a: output(["xdotool"] + list(a), t.env)   # noqa: E731
        xdo("windowfocus", wid.group(1))
        start = len(game.log())
        x, y = left + cw // 2, top + ch // 2
        xdo("mousemove", x, y, "sleep", "0.3", "click", "3")
        m = game.wait(r"mouse button \d down at (-?\d+),(-?\d+)", start, 3)
        t.check(name + ": clicks land where the pointer is", bool(m) and
                abs(int(m.group(1)) - cw // 2 // scale) <= 1 and
                abs(int(m.group(2)) - ch // 2 // scale) <= 1, m.group(0) if m else "none")
        # Drag the title bar: the window follows.
        xdo("mousemove", left + cw // 4, top - 12 * factor, "sleep", "0.3", "mousedown", "1",
            "sleep", "0.2", "mousemove_relative", "--", 20, 14, "sleep", "0.2",
            "mousemove_relative", "--", 20, 14, "sleep", "0.3", "mouseup", "1", "sleep", "0.5")
        w, h, px = xwd(t, wid.group(1))
        moved = picture(fake, 0)
        t.check(name + ": dragging the title bar moves the window", moved is not None and
                abs(moved[0] - left - 40) <= 2 * factor and abs(moved[1] - top - 28) <= 2 * factor,
                "%s -> %s" % (pic[:2], moved and moved[:2]))
        xdo("mousemove", moved[0] + cw - 18 * factor, moved[1] - 18 * factor, "sleep", "0.3",
            "click", "1")
        try:
            code = game.p.wait(8)
        except subprocess.TimeoutExpired:
            code = "still running"
        t.check(name + ": the title bar's X closes the game", code == 0, "exit %s" % code)
    finally:
        if game:
            t.stop(game.p)
        t.stop(p)
        try:
            (t.work / "run" / "weston").unlink()
        except OSError:
            pass


def xwd(t, wid):
    """A window's pixels as RGB."""
    import struct
    raw = subprocess.run(["xwd", "-silent", "-id", wid], env=t.env, stdout=subprocess.PIPE).stdout
    h = struct.unpack(">25I", raw[:100])
    body = raw[h[0] + h[19] * 12:]
    rgb = bytearray(h[4] * h[5] * 3)
    for c in range(3):                      # BGRX, no padding at 32 bits
        rgb[c::3] = body[2 - c:h[12] * h[5]:4]
    return h[4], h[5], bytes(rgb)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", type=Path, required=True)
    ap.add_argument("--game-dir", type=Path, required=True)
    ap.add_argument("--work", type=Path, default=ROOT / "work" / "linux_wayland_test")
    ap.add_argument("--only", help="part of: 100,125,150,200,monitors,focus,weston")
    args = ap.parse_args()
    if not sys.platform.startswith("linux"):
        print("linux_wayland_test: Linux only", file=sys.stderr)
        return 2
    missing = [c for c in ("Xvfb", "xdotool", "xwininfo", "xwd", "sway", "swaymsg", "grim", "zenity", "weston")
               if not shutil.which(c)]
    if missing:
        print("linux_wayland_test: missing " + ", ".join(missing), file=sys.stderr)
        return 2
    args.exe, args.game_dir = args.exe.resolve(), args.game_dir.resolve()
    work = args.work.resolve()
    shutil.rmtree(str(work), ignore_errors=True)
    work.mkdir(parents=True)
    only = args.only.split(",") if args.only else None
    t = Test(work)
    try:
        t.xserver("3000x1100")
        for name, run in (
                ("100", lambda: check_scale(t, args, 1)),
                ("125", lambda: check_scale(t, args, 1.25)),
                ("150", lambda: check_scale(t, args, 1.5)),
                ("200", lambda: check_scale(t, args, 2)),
                ("monitors", lambda: check_monitors(t, args)),
                ("focus", lambda: check_focus_and_files(t, args)),
                ("weston", lambda: [check_title_bar(t, args, f) for f in (1, 2)])):
            if not only or name in only:
                run()
    finally:
        for p in reversed(t.procs):
            t.stop(p)
    print("linux_wayland_test: %d failures" % t.failures)
    return 1 if t.failures else 0


if __name__ == "__main__":
    sys.exit(main())
