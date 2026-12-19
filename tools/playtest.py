#!/usr/bin/env python3
"""Reproducible scripted playtest suite for SimEarthRecomp.

Each scenario boots the native recomp executable headlessly in its own
throw-away directory under ``work/playtest/<scenario>/`` with a scripted
keyboard/mouse timeline, named framebuffer snapshots and a watchdog, then
checks the trace log and snapshot pixels for meaningful state changes.

The scripted input environment variables are provided by src/main.c:

  SIMEARTH_KEY_SCRIPT="ms:key;..."    absolute-time keys (hex AX word,
                                      e.g. 1c0d = Enter; bare scancode ok)
  SIMEARTH_MOUSE_SCRIPT="ms:x:y:buttons;..."
  SIMEARTH_SNAP_SCRIPT="ms:name;..."  writes work/snap_<name>.bmp

SIMEARTH_WATCHDOG exits with code 3 for a live game (normal for automated
runs); exit code 0 would mean the guest performed a clean DOS termination.

Run:
  py -3.14 tools/playtest.py
  py -3.14 tools/playtest.py --jobs 8
  py -3.14 tools/playtest.py --only view_icons,menu_titles --verbose
"""
from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
import os
import re
import shutil
import stat
import struct
import subprocess
import sys
import time
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# Common scripted key words (scancode<<8 | ascii).
KEY_ENTER = "1c0d"
KEY_SPACE = "3920"
KEY_ESC = "011b"
KEY_F1 = "3b00"
KEY_F10 = "4400"
KEY_DOWN = "5000"
KEY_UP = "4800"
KEY_RIGHT = "4d00"
KEY_LEFT = "4b00"
KEY_TAB = "0f09"
KEY_ONE = "0231"
KEY_E = "1265"
KEY_Q = "1071"
KEY_S = "1f73"
ENTER_AFTER_BOOT = (KEY_ENTER, KEY_ENTER)

# Bottom view/toolbar icon buttons (logical 640x350 coordinates).  The icons
# are grouped under the five category captions Geosphere (1-3), Hydrosphere
# (4-6), Atmosphere (7-9), Bio (10-11), Civ (12).
BOTTOM_ICONS = [
    ("geosphere_globe", 104, 300),
    ("geosphere_terrain", 132, 300),
    ("geosphere_map", 162, 300),
    ("hydro_updown", 190, 300),
    ("hydro_thermo", 220, 300),
    ("hydro_waves", 248, 300),
    ("atmo_temp", 277, 300),
    ("atmo_clouds", 306, 300),
    ("atmo_rain", 335, 300),
    ("bio_land", 364, 300),
    ("bio_life", 394, 300),
    ("civ_people", 422, 300),
]

# Left edit-panel controls.
DATA_LAYER_BUTTONS = [
    ("oceans", 37, 144),
    ("biomes", 37, 157),
    ("cities", 37, 170),
    ("life", 37, 183),
    ("events", 37, 195),
]
CLIMATE_BUTTONS = [
    ("heat", 37, 208),
    ("rainfall", 37, 220),
    ("winds", 37, 232),
    ("seaflow", 37, 244),
    ("seaheat", 37, 256),
    ("magma", 37, 268),
]
TOOL_ICONS = [
    ("tool1", 29, 54),
    ("tool2", 52, 54),
    ("tool3", 29, 79),
    ("tool4", 52, 79),
    ("tool5", 29, 104),
    ("tool6", 52, 104),
]
RIGHT_BUTTONS = [
    ("edit", 583, 294),
    ("globe", 583, 306),
    ("info", 583, 320),
]
# Top menu bar titles (logical coordinates), calibrated against DOSBox.
MENU_TITLES = [
    ("file", 10, 8),
    ("windows", 70, 8),
    ("models", 155, 8),
    ("graphs", 225, 8),
    ("options", 305, 8),
    ("speed", 375, 8),
]
# Windows menu title -> Globe item (press-drag-release) and the red close
# gadget on the left of the Globe window title bar.
WINDOWS_MENU_GLOBE = (80, 55)
GLOBE_CLOSE = (209, 103)
# New Planet setup controls and the eight built-in scenario choices.
NEW_PLANET_EXPERIMENTAL = (198, 74)
NEW_PLANET_AVERAGE = (198, 104)
NEW_PLANET_HARD = (198, 118)
PLANET_CHOICES = [
    ("random_planet", 137, 160),
    ("aquarium", 137, 204),
    ("stag_nation", 137, 246),
    ("earth_cambrian", 137, 290),
    ("earth_modern", 373, 158),
    ("mars", 373, 200),
    ("venus", 373, 243),
    ("daisyworld", 373, 286),
]
# DOSBox 0.74-3 reference coordinates for File menu items (dropdown open).
FILE_NEW_PLANET = (50, 29)
FILE_LOAD = (50, 42)
FILE_SAVE = (50, 54)
FILE_SAVE_AS = (50, 69)
FILE_SNAPSHOT = (50, 97)
FILE_QUIT = (50, 122)
# DOSBox reference: copy-protection question "Continue" button and New Planet
# window choices.
DLG_CONTINUE = (374, 153)
NEW_PLANET_EASY = (199, 91)
NEW_PLANET_RANDOM = (137, 160)
NEW_PLANET_GEOLOGIC = (220, 138)
NEW_PLANET_BEGIN = (218, 308)
NEW_PLANET_INTRO_DISMISS = (320, 260)
# Save/Load file dialog controls (logical coordinates).
SAVE_DIALOG_NAME = (300, 58)
SAVE_DIALOG_SAVE = (388, 168)
SAVE_AS_DIALOG_NAME = (300, 62)
SAVE_AS_DIALOG_SAVE = (385, 174)
LOAD_DIALOG_ROW = (170, 160)
LOAD_DIALOG_LOAD = (397, 157)
# Speed menu item row centres (title at (375,8)): Fast 28, Moderate 42,
# Slow 56, Pause 70, Relative Date 98, Absolute Date 112.  Selecting Pause
# freezes the simulation so in-game control redraws can be measured cleanly.
SPEED_PAUSE = (375, 70)
# Planet Snapshot dialog (File -> Snapshot): one 1024x512 PCX or four
# 512x256 quadrant PCX files, plus Cancel.
SNAPSHOT_ONE = (280, 166)
SNAPSHOT_FOUR = (280, 192)
SNAPSHOT_CANCEL = (320, 228)
# Save As dialog Cancel button and the OVERWRITE prompt Yes/No buttons
# (logical 640x350 coordinates, calibrated from scripted captures).
SAVE_AS_DIALOG_CANCEL = (383, 305)
SAVE_OVERWRITE_YES = (300, 188)
SAVE_OVERWRITE_NO = (331, 188)
# "Saved correctly" confirmation modal Continue button.
SAVED_OK_CONTINUE = (313, 188)
# Error modal Continue button (e.g. Save As write failure in a work dir).
SAVE_ERROR_CONTINUE = (308, 188)

# In-game menus (item rows measured from held-menu snapshots; logical 640x350
# coordinates calibrated from scripted captures).
MODELS_TITLE = (155, 8)
MODEL_ITEMS = [
    ("geosphere", 150, 29),
    ("atmosphere", 150, 43),
    ("biosphere", 150, 57),
    ("civilization", 150, 70),
]
WINDOWS_TITLE = (70, 8)
WINDOW_VIEW_ITEMS = [
    ("gaia", 95, 71, (112, 109)),
    ("report", 95, 99, (209, 28)),
    ("tutorial", 95, 112, (248, 188)),
    ("glossary", 95, 127, (112, 124)),
]
HISTORY_ITEM = (95, 85)
HISTORY_CLOSE = (169, 38)
HISTORY_CATEGORIES = [
    ("co2", 197, 226), ("o2", 197, 242), ("ch4", 197, 258),
    ("seatemp", 253, 226), ("airtemp", 253, 242), ("rainfall", 253, 258),
    ("populate", 309, 226), ("biomass", 309, 242), ("diversity", 309, 258),
    ("fossil", 365, 226), ("atomfuel", 365, 242), ("food", 365, 258),
    ("war", 421, 226), ("plague", 421, 242), ("pollution", 421, 258),
]
GRAPHS_TITLE = (225, 8)
GRAPH_AIR_SAMPLE = (225, 29)
GRAPH_ITEMS = [
    ("biomes", 225, 42),
    ("life_forms", 225, 56),
    ("technology", 225, 71),
]
# Atmospheric Composition Graph window close gadget (red circle at top-left).
AIR_SAMPLE_CLOSE = (109, 110)
# Right-panel Edit button and the terrain-brush palette icon/row used by the
# map-painting regression.
EDIT_SOURCE_BUTTON = (583, 294)
TERRAIN_TOOL_ICON = (29, 104)
TERRAIN_ROCK_ROW = (70, 94)
OPTIONS_TITLE = (305, 8)
OPTIONS_TOGGLE_ITEMS = [
    ("update_background", 280, 43),
    ("music", 280, 70),
    ("sound_effects", 280, 84),
    ("messages", 280, 99),
    ("autoscroll", 280, 112),
]
OPTIONS_TOGGLE_ARROW_Y = {
    "update_background": 43, "music": 70, "sound_effects": 84,
    "messages": 99, "autoscroll": 112,
}
OPTIONS_COMPRESS = (280, 57)
OPTIONS_SAVE = (280, 141)
SPEED_TITLE = (375, 8)
SPEED_ITEMS = {
    "fast": (400, 28), "moderate": (400, 42), "slow": (400, 56),
    "pause": (400, 70), "relative": (400, 98), "absolute": (400, 112),
}
TOOL_TERRAIN_ICON = (29, 104)
TOOL_DISASTER_ICON = (29, 79)
TERRAIN_PALETTE_ROWS = [
    ("rock", 70, 94), ("arctic", 70, 110), ("boreal", 70, 126),
    ("desert", 70, 142), ("grass", 70, 158), ("forest", 70, 175),
    ("jungle", 70, 191), ("swamp", 70, 207),
]
DISASTER_PALETTE_ROWS = [
    ("hurricane", 70, 78), ("tidal_wave", 70, 94), ("meteor", 70, 110),
    ("volcano", 70, 126), ("atomic_test", 70, 142), ("fire", 70, 158),
    ("earthquake", 70, 174), ("plague", 70, 190),
]
DISASTER_NORTH = (155, 170)
MODEL_ENERGY_CLICKS = [
    ("philosophy", 520, 90),
    ("bioenergy", 395, 90),
    ("science", 495, 107),
    ("solar_wind", 395, 107),
]
# Left-panel controls that have no visible effect on the "No Game in
# Progress" screen (verified against DOSBox 0.74-3; they only move the cursor).
NO_GAME_NOOP_CONTROLS = {
    "data_biomes", "data_cities", "data_life", "data_events", "clim_seaflow",
}


# ---------------------------------------------------------------------------
# scripted input timeline helpers

def click_events(t_ms: int, x: int, y: int, button: int = 1, hold: int = 100):
    """Return mouse script pieces for a move+press+release click at t_ms."""
    return [
        f"{t_ms}:{x}:{y}:0",
        f"{t_ms + hold}:{x}:{y}:{button}",
        f"{t_ms + 2 * hold}:{x}:{y}:0",
    ]


def drag_events(t_ms: int, x0: int, y0: int, x1: int, y1: int,
                press_hold: int = 100, drag_hold: int = 200,
                release_hold: int = 200):
    """Return mouse script pieces for a press-drag-release menu gesture."""
    return [
        f"{t_ms}:{x0}:{y0}:0",
        f"{t_ms + press_hold}:{x0}:{y0}:1",
        f"{t_ms + press_hold + drag_hold}:{x1}:{y1}:1",
        f"{t_ms + press_hold + drag_hold + release_hold}:{x1}:{y1}:0",
    ]


def new_world_flow_mouse(pause_ms=12300):
    """Mouse script for File -> New Planet -> Easy/Random/Geologic -> intro
    dismiss, optionally selecting Speed -> Pause afterwards."""
    mouse = ["0:600:340:0"]
    mouse.extend(drag_events(3600, 10, 8, *FILE_NEW_PLANET))
    mouse.extend(click_events(5500, *DLG_CONTINUE))
    mouse.extend(click_events(6300, *NEW_PLANET_EASY))
    mouse.extend(click_events(7100, *NEW_PLANET_RANDOM))
    mouse.extend(click_events(8400, *NEW_PLANET_GEOLOGIC))
    mouse.extend(click_events(9300, *NEW_PLANET_BEGIN))
    mouse.extend(click_events(10900, *NEW_PLANET_INTRO_DISMISS))
    if pause_ms is not None:
        mouse.extend(drag_events(pause_ms, 375, 8, *SPEED_PAUSE))
    return mouse


def keys_script(events):
    return ";".join(f"{ms}:{key}" for ms, key in events)


def mouse_script(events):
    return ";".join(events)


def snaps_script(events):
    return ";".join(f"{ms}:{name}" for ms, name in events)


# ---------------------------------------------------------------------------
# BMP analysis

class Frame:
    def __init__(self, w, h, rows):
        self.w = w
        self.h = h
        self.rows = rows  # top-down rows, bytes in RGB order (3 bytes/pixel)

    def region_hash(self, box=(0, 0, 640, 350)):
        x0, y0, x1, y1 = clamp_box(box, self.w, self.h)
        hsh = hashlib.sha256()
        for y in range(y0, y1):
            hsh.update(self.rows[y][x0 * 3:x1 * 3])
        return hsh.hexdigest()

    def stats(self):
        w, h = self.w, self.h
        colors = set()
        nonblack = 0
        step_x = max(1, w // 80)
        step_y = max(1, h // 60)
        for y in range(0, h, step_y):
            row = self.rows[y]
            for x in range(0, w, step_x):
                i = x * 3
                r, g, b = row[i], row[i + 1], row[i + 2]
                colors.add((r, g, b))
                if r or g or b:
                    nonblack += 1
        return len(colors), nonblack


def clamp_box(box, w, h):
    x0, y0, x1, y1 = box
    x0 = max(0, min(w, x0))
    x1 = max(0, min(w, x1))
    y0 = max(0, min(h, y0))
    y1 = max(0, min(h, y1))
    return x0, y0, x1, y1


def load_bmp(path: Path):
    raw = path.read_bytes()
    if raw[:2] != b"BM" or len(raw) < 54:
        return None
    off = struct.unpack_from("<I", raw, 10)[0]
    w, h = struct.unpack_from("<ii", raw, 18)
    bpp = struct.unpack_from("<H", raw, 28)[0]
    if bpp != 24 or w <= 0 or h <= 0:
        return None
    stride = (w * 3 + 3) // 4 * 4
    rows = []
    for y in range(h):
        line = raw[off + (h - 1 - y) * stride: off + (h - 1 - y) * stride + w * 3]
        # Convert BGR -> RGB so diagnostic colours are intuitive.
        rgb = bytearray(w * 3)
        rgb[0::3] = line[2::3]
        rgb[1::3] = line[1::3]
        rgb[2::3] = line[0::3]
        rows.append(bytes(rgb))
    return Frame(w, h, rows)


def decode_pcx(path: Path, full_pixels: bool = True):
    """Decode a SimEarth saved PCX snapshot (PCX 5, 1bpp, planar EGA).

    Returns a dict with dimensions/origin/planes/bytes-per-line, whether the
    RLE stream decoded to exactly the expected size and consumed the file, and
    (when ``full_pixels``) the set of colour indices used.
    """
    raw = path.read_bytes()
    if len(raw) < 128 or raw[0] != 0x0A or raw[2] != 1:
        return None
    xmin, ymin, xmax, ymax = struct.unpack_from("<HHHH", raw, 4)
    planes = raw[65]
    bpl = struct.unpack_from("<H", raw, 66)[0]
    palette_info = struct.unpack_from("<H", raw, 68)[0]
    w = xmax - xmin + 1
    h = ymax - ymin + 1
    expected = planes * bpl * h
    out = bytearray()
    pos = 128
    while pos < len(raw) and len(out) < expected:
        b = raw[pos]
        pos += 1
        if b >= 0xC0:
            run = b & 0x3F
            if pos >= len(raw):
                break
            out.extend(bytes((raw[pos],)) * run)
            pos += 1
        else:
            out.append(b)
    complete = len(out) == expected and pos == len(raw)
    colors = set()
    if full_pixels and complete:
        for y in range(h):
            base = y * planes * bpl
            for x in range(w):
                idx = 0
                bit = 1 << (7 - (x & 7))
                byte = x >> 3
                for pl in range(planes):
                    if out[base + pl * bpl + byte] & bit:
                        idx |= 1 << pl
                colors.add(idx)
    return {
        "w": w, "h": h, "xmin": xmin, "ymin": ymin,
        "xmax": xmax, "ymax": ymax,
        "planes": planes, "bpl": bpl, "palette_info": palette_info,
        "size": len(raw), "data_len": len(out), "expected": expected,
        "complete": complete, "nonzero": sum(1 for b in out if b),
        "colors": sorted(colors),
        "header_palette_nonzero": any(raw[16:64]),
    }


def diff_pixels(a: Frame, b: Frame, box=(0, 60, 640, 350)):
    if a is None or b is None or a.w != b.w or a.h != b.h:
        return 10 ** 9
    x0, y0, x1, y1 = clamp_box(box, a.w, a.h)
    count = 0
    for y in range(y0, y1):
        ra = a.rows[y]
        rb = b.rows[y]
        sa = ra[x0 * 3:x1 * 3]
        sb = rb[x0 * 3:x1 * 3]
        if sa == sb:
            continue
        for x in range(0, (x1 - x0) * 3, 3):
            if sa[x:x + 3] != sb[x:x + 3]:
                count += 1
    return count


def cyan_pixel_count(frame: Frame, box) -> int:
    """Count bright cyan UI pixels (menu text/check arrows) in a region."""
    if frame is None:
        return 0
    x0, y0, x1, y1 = clamp_box(box, frame.w, frame.h)
    count = 0
    for y in range(y0, y1):
        row = frame.rows[y]
        for x in range(x0, x1):
            i = x * 3
            r, g, b = row[i], row[i + 1], row[i + 2]
            if r < 150 and g > 200 and b > 200:
                count += 1
    return count


# Digit glyphs rendered by the game's 7-row font for the available OMEGA energy
# readout (left panel, x=24..61 y=281..287, dark gray on white).  Extracted
# from calibrated snapshots of known values (5000 down to 4790 and regen).
OMEGA_DIGIT_GLYPHS = {
    "0": (
        ".#####.",
        "##...##",
        "##..###",
        "##.####",
        "####.##",
        "###..##",
        ".#####.",
    ),
    "1": (
        "..##..",
        ".###..",
        "..##..",
        "..##..",
        "..##..",
        "..##..",
        "######",
    ),
    "2": (
        ".####.",
        "##..##",
        "....##",
        "..###.",
        ".##...",
        "##..##",
        "######",
    ),
    "3": (
        ".####.",
        "##..##",
        "....##",
        "..###.",
        "....##",
        "##..##",
        ".####.",
    ),
    "4": (
        "...###.",
        "..####.",
        ".##.##.",
        "##..##.",
        "#######",
        "....##.",
        "...####",
    ),
    "5": (
        "######",
        "##....",
        "#####.",
        "....##",
        "....##",
        "##..##",
        ".####.",
    ),
    "6": (
        "..###.",
        ".##...",
        "##....",
        "#####.",
        "##..##",
        "##..##",
        ".####.",
    ),
    "7": (
        "######",
        "##..##",
        "....##",
        "...##.",
        "..##..",
        "..##..",
        "..##..",
    ),
    "8": (
        ".####.",
        "##..##",
        "##..##",
        ".####.",
        "##..##",
        "##..##",
        ".####.",
    ),
    "9": (
        ".####.",
        "##..##",
        "##..##",
        ".#####",
        "....##",
        "...##.",
        ".###..",
    ),
}


def read_omega_energy(frame: Frame):
    """OCR the four-digit available OMEGA energy readout; return int or None."""
    if frame is None:
        return None
    glyph_lookup = {bits: digit for digit, bits in OMEGA_DIGIT_GLYPHS.items()}
    cols = [
        x for x in range(24, 62)
        if any(tuple(frame.rows[y][x * 3:x * 3 + 3]) == (85, 85, 85)
               for y in range(281, 288))
    ]
    groups = []
    for x in cols:
        if groups and x == groups[-1][1] + 1:
            groups[-1][1] = x
        else:
            groups.append([x, x])
    if len(groups) != 4:
        return None
    digits = []
    for x0, x1 in groups:
        bits = tuple(
            "".join("#" if tuple(frame.rows[y][x * 3:x * 3 + 3]) == (85, 85, 85)
                    else "." for x in range(x0, x1 + 1))
            for y in range(281, 288)
        )
        digit = glyph_lookup.get(bits)
        if digit is None:
            return None
        digits.append(digit)
    return int("".join(digits))


def slow_click_events(t_ms: int, x: int, y: int, button: int = 1, hold: int = 180):
    """Click with a longer press window so parallel-load frame stalls do not
    skip the button-down state in the scripted mouse timeline."""
    return click_events(t_ms, x, y, button, hold=hold)


def slow_drag_events(t_ms: int, x0: int, y0: int, x1: int, y1: int):
    """Press-drag-release menu gesture with slightly longer hold windows."""
    return drag_events(t_ms, x0, y0, x1, y1,
                       press_hold=180, drag_hold=220, release_hold=220)


# ---------------------------------------------------------------------------
# process runner / log checks

@dataclass
class Run:
    name: str
    rc: int
    text: str
    run_dir: Path
    seconds: float

    def snap(self, name: str):
        path = self.run_dir / "work" / f"snap_{name}.bmp"
        if not path.is_file():
            return None
        return load_bmp(path)

    def has_input(self, fragment: str) -> bool:
        return fragment in self.text


def remove_tree(path: Path):
    """Delete a scenario directory, clearing Windows read-only attributes left
    by read-only-target error tests so repeated runs can reuse the name."""
    if not path.exists():
        return

    def onexc(func, p, exc):
        try:
            os.chmod(p, 0o666)
        except OSError:
            pass
        try:
            func(p)
        except OSError:
            pass

    shutil.rmtree(path, onexc=onexc)


def run_scenario(name, keys, mouse, snaps, seconds, exe, game_dir, extra=None,
                 prepare=None):
    run_dir = ROOT / "work" / "playtest" / name
    if run_dir.exists():
        remove_tree(run_dir)
    (run_dir / "work").mkdir(parents=True)
    if prepare is not None:
        prepare(run_dir)
    env = os.environ.copy()
    env.update({
        "SIMEARTH_DIR": game_dir,
        "SIMEARTH_HEADLESS": "1",
        "SIMEARTH_TRACE": "1",
        "SIMEARTH_WATCHDOG": str(seconds),
        "SIMEARTH_KEY_SCRIPT": keys,
        "SIMEARTH_MOUSE_SCRIPT": mouse,
        "SIMEARTH_SNAP_SCRIPT": snaps,
    })
    if extra:
        env.update(extra)
    for k in ("SIMEARTH_KEYS", "SIMEARTH_KEY_PERIOD"):
        env.pop(k, None)
    log_path = run_dir / "run.log"
    t0 = time.time()
    with open(log_path, "wb") as lf:
        rc = subprocess.call([str(exe), "--game-dir", game_dir],
                             cwd=str(run_dir), stdout=lf,
                             stderr=subprocess.STDOUT, env=env)
    elapsed = time.time() - t0
    raw = log_path.read_bytes()
    text = raw.decode("utf-16-le", errors="ignore") if raw[:2] == b"\xff\xfe" else raw.decode(
        "utf-8", errors="replace")
    if "booting recompiled SimEarth" not in text:
        text = raw.decode("latin-1", errors="replace")
    return Run(name, rc, text, run_dir, elapsed)


BAD_LOG_PATTERNS = [
    (r"\[disp\]\s+(?:ovl\d+\s+)?MISS", "dispatch miss"),
    (r"\[DOS\] unhandled INT 21h", "unhandled INT 21h"),
    (r"\[INT10\] unhandled", "unhandled INT 10h"),
    (r"\[INT16\] unhandled", "unhandled INT 16h"),
    (r"\[MOUSE\] unhandled", "unhandled INT 33h"),
    (r"\[INT [0-9A-F]{2}\].*unhandled", "unhandled INT vector"),
    (r"\[PORT\] (?:in|out)", "unhandled port I/O"),
    (r"\[chkstk\] FAIL", "stack probe failure"),
]


class Checker:
    def __init__(self, scenario, verbose=False):
        self.scenario = scenario
        self.verbose = verbose
        self.failures = []
        self.notes = []

    def need(self, cond, msg):
        if not cond:
            self.failures.append(msg)
        return bool(cond)

    def note(self, msg):
        self.notes.append(msg)


def common_boot_checks(c: Checker, run: Run, expect_rc=(3,), require_boot=True):
    c.need(run.rc in expect_rc, f"exit code {run.rc} not in {expect_rc}")
    if require_boot:
        c.need("booting recompiled SimEarth" in run.text, "missing boot banner")
        c.need("[VIDEO] mode 10" in run.text, "did not set EGA mode 10h")
        c.need("[OVL] load 0" in run.text, "overlay 0 was never loaded")
        c.need("[PIT] port61=23" in run.text and "ch2 divisor=4096" in run.text,
               "PC speaker driver did not initialize")
    c.need("run-time error" not in run.text and "stack overflow" not in run.text,
           "guest CRT reported an error/stack overflow")
    for pat, label in BAD_LOG_PATTERNS:
        hits = re.findall(pat, run.text)
        c.need(not hits, f"{label} x{len(hits)}")
    if run.rc == 3:
        c.need("[watchdog]" in run.text, "watchdog exit without watchdog message")


def timer_tick_count(run: Run) -> int:
    return len(re.findall(r"\[disp\] 1692:05F0", run.text))


def parse_irq_summary(run: Run):
    """Parse the runtime's final [IRQ] report line into a dict of counters."""
    keys = ("timer_dispatches", "kbd_events", "make", "break", "to_bios",
            "consumed", "kbd_from_tick", "tick_polls", "pic_eoi", "eoi_auto",
            "unbalanced")
    pat = r"\[IRQ\]\s+" + r"\s+".join(f"{k}=(\\d+)" for k in keys)
    m = re.search(pat, run.text)
    if not m:
        return None
    return {k: int(v) for k, v in zip(keys, m.groups())}


# ---------------------------------------------------------------------------
# scenarios

def scenario_title_main_help(args, verbose):
    name = "title_main_help"
    keys = keys_script([(1500, KEY_ENTER), (3800, KEY_ENTER)])
    snaps = snaps_script([
        (900, "splash"),
        (2800, "after_splash"),
        (4400, "map"),
        (5600, "map2"),
    ])
    run = run_scenario(name, keys, "0:600:340:0", snaps, 7, args.exe, args.game_dir)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    c.need(run.has_input("key 1C0D"), "first Enter key was not delivered")
    c.need(run.text.count("[INPUT] key 1C0D") >= 2, "second Enter key was not delivered")
    splash = run.snap("splash")
    after_splash = run.snap("after_splash")
    fmap = run.snap("map")
    fmap2 = run.snap("map2")
    c.need(all([splash, after_splash, fmap, fmap2]), "missing snapshots")
    if splash and after_splash:
        d = diff_pixels(splash, after_splash, (0, 0, 640, 350))
        c.note(f"splash->main screen diff {d}")
        c.need(d > 5000, f"Enter did not change the title/splash screen (diff {d})")
    if after_splash and fmap:
        d = diff_pixels(after_splash, fmap, (0, 60, 640, 350))
        c.note(f"Help close diff {d}")
        c.need(d > 10000, f"second Enter did not dismiss the Help window (diff {d})")
    if fmap:
        colors, nonblack = fmap.stats()
        c.note(f"main map: {fmap.w}x{fmap.h} colours={colors} nonblack={nonblack}")
        c.need(fmap.w == 640 and fmap.h == 350, f"unexpected snapshot size {fmap.w}x{fmap.h}")
        c.need(colors >= 8, f"too few colours on main map ({colors})")
        c.need(nonblack >= 2000, f"main map mostly black (nonblack samples {nonblack})")
    if fmap and fmap2:
        d = diff_pixels(fmap, fmap2, (0, 60, 640, 350))
        c.need(d == 0, f"main map not stable while idle (diff {d})")
    ticks = timer_tick_count(run)
    c.note(f"timer IRQ handler dispatches: {ticks}")
    c.need(ticks >= 10, f"guest INT 08h timer handler did not run enough ({ticks})")
    return c, run


def scenario_view_icons(args, verbose):
    name = "view_icons"
    keys = keys_script([(1200, KEY_ENTER), (3000, KEY_ENTER)])
    mouse = ["0:600:340:0"]
    # The default no-game view is already Geosphere/Globe, so first switch to
    # Terrain and snapshot that as the baseline; every icon click then changes
    # the visible view (including clicking Globe to return to the default).
    mouse.extend(click_events(3600, 132, 300))
    snaps = [(4700, "base")]
    t = 5100
    spacing = 1150
    for idx, (label, x, y) in enumerate(BOTTOM_ICONS, 1):
        mouse.extend(click_events(t, x, y))
        snaps.append((t + 820, f"i{idx:02d}"))
        t += spacing
    run = run_scenario(name, keys, mouse_script(mouse), snaps_script(snaps),
                       int(t / 1000) + 2, args.exe, args.game_dir)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    frames = [run.snap("base")] + [run.snap(f"i{i:02d}") for i in range(1, 13)]
    c.need(all(f is not None for f in frames), "missing view snapshot")
    if all(f is not None for f in frames):
        hashes = []
        for idx, (label, x, y) in enumerate(BOTTOM_ICONS, 1):
            d = diff_pixels(frames[idx - 1], frames[idx], (0, 60, 640, 350))
            hs = frames[idx].region_hash((0, 60, 640, 350))
            hashes.append(hs)
            c.note(f"{label:18s} x={x:3d} diff={d:6d} hash={hs[:10]}")
            c.need(d > 1500, f"view icon {label} did not change the map/UI (diff {d})")
            c.need(run.has_input(f"mouse {x},300 buttons=1"),
                   f"mouse click on {label} not delivered")
        c.need(len(set(hashes)) == len(BOTTOM_ICONS),
               f"view icon screens not all distinct ({len(set(hashes))}/12 unique)")
    return c, run


def scenario_left_controls(args, verbose):
    name = "left_controls"
    keys = keys_script([(1200, KEY_ENTER), (2800, KEY_ENTER)])
    mouse = ["0:600:340:0"]
    snaps = [(3400, "base")]
    t = 3900
    spacing = 950
    # A representative slice of each control group on the edit panel.
    actions = (
        [("data_" + n, x, y) for (n, x, y) in DATA_LAYER_BUTTONS]
        + [("clim_" + n, x, y) for (n, x, y) in CLIMATE_BUTTONS]
        + [("tool_" + n, x, y) for (n, x, y) in TOOL_ICONS]
    )
    for idx, (label, x, y) in enumerate(actions, 1):
        mouse.extend(click_events(t, x, y))
        snaps.append((t + 720, f"a{idx:02d}"))
        t += spacing
    run = run_scenario(name, keys, mouse_script(mouse), snaps_script(snaps),
                       int(t / 1000) + 2, args.exe, args.game_dir)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    prev = run.snap("base")
    c.need(prev is not None, "missing base snapshot")
    for idx, (label, x, y) in enumerate(actions, 1):
        cur = run.snap(f"a{idx:02d}")
        if prev is None or cur is None:
            c.need(False, f"missing snapshot for {label}")
            prev = cur
            continue
        d = diff_pixels(prev, cur, (0, 60, 640, 350))
        left = diff_pixels(prev, cur, (0, 60, 90, 350))
        if label in NO_GAME_NOOP_CONTROLS:
            # DOSBox also shows only the cursor change for these controls when
            # no planet is loaded; verify they stay harmless no-ops.
            c.note(f"{label:16s} ({x:2d},{y:3d}) diff={d:6d} left={left:5d} (no-game no-op)")
            c.need(d < 1500, f"disabled control {label} unexpectedly redrew the map (diff {d})")
        else:
            c.note(f"{label:16s} ({x:2d},{y:3d}) diff={d:6d} left={left:5d}")
            # Cursor movement alone changes only ~180 pixels in the left panel;
            # require a real redraw/toggle response in the map/UI region.
            c.need(d > 1500, f"control {label} had no visible effect (diff {d}, left {left})")
        c.need(run.has_input(f"mouse {x},{y} buttons=1"),
               f"mouse click on control {label} not delivered")
        prev = cur
    return c, run


def scenario_right_buttons(args, verbose):
    name = "right_buttons"
    keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
    mouse = ["0:600:340:0"]
    snaps = [(3200, "base")]
    t = 3600
    spacing = 1500
    for label, x, y in RIGHT_BUTTONS:
        mouse.extend(click_events(t, x, y))
        snaps.append((t + 1100, label))
        t += spacing
    run = run_scenario(name, keys, mouse_script(mouse), snaps_script(snaps),
                       int(t / 1000) + 1, args.exe, args.game_dir)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    prev = run.snap("base")
    c.need(prev is not None, "missing base snapshot")
    hashes = []
    for label, x, y in RIGHT_BUTTONS:
        cur = run.snap(label)
        if prev is None or cur is None:
            c.need(False, f"missing snapshot for right button {label}")
            prev = cur
            continue
        d = diff_pixels(prev, cur, (0, 60, 640, 350))
        hs = cur.region_hash((0, 60, 640, 350))
        hashes.append(hs)
        c.note(f"{label:6s} ({x},{y}) diff={d:6d} hash={hs[:10]}")
        c.need(d > 1500, f"right button {label} had no visible effect (diff {d})")
        c.need(run.has_input(f"mouse {x},{y} buttons=1"),
               f"mouse click on right button {label} not delivered")
        prev = cur
    c.need(len(set(hashes)) == len(RIGHT_BUTTONS), "right-button states not all distinct")
    return c, run


def scenario_menu_titles(args, verbose):
    name = "menu_titles"
    keys = [(1200, KEY_ENTER), (2400, KEY_ENTER)]
    mouse = ["0:600:340:0"]
    snaps = [(3400, "base")]
    t = 3800
    spacing = 2000
    # Menus are press-hold dropdowns: press the title, snapshot while held,
    # release on the title to close (matches DOSBox 0.74-3 reference).
    for label, x, y in MENU_TITLES:
        mouse += [
            f"{t}:{x}:{y}:0",
            f"{t + 100}:{x}:{y}:1",
        ]
        snaps.append((t + 850, label))
        mouse += [
            f"{t + 1000}:{x}:{y}:0",
            f"{t + 1150}:600:340:0",
        ]
        snaps.append((t + 1600, label + "_closed"))
        t += spacing
    run = run_scenario(name, keys_script(keys), mouse_script(mouse),
                       snaps_script(snaps), int(t / 1000) + 1,
                       args.exe, args.game_dir)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    base = run.snap("base")
    c.need(base is not None, "missing base snapshot")
    hashes = []
    for label, x, y in MENU_TITLES:
        opened = run.snap(label)
        closed = run.snap(label + "_closed")
        if base is None or opened is None or closed is None:
            c.need(False, f"missing snapshots for menu {label}")
            continue
        d_open = diff_pixels(base, opened, (0, 60, 640, 350))
        d_closed = diff_pixels(base, closed, (0, 60, 640, 350))
        hs = opened.region_hash((0, 60, 640, 350))
        hashes.append(hs)
        c.note(f"{label:8s} open_diff={d_open:6d} closed_diff={d_closed:4d} hash={hs[:10]}")
        # Models/Graphs have compact dropdowns in no-game state (~2k/~1.1k
        # pixels in DOSBox); the other four are larger.  All must be visible
        # and distinct, and releasing the title must dismiss them.
        c.need(d_open > 800, f"menu title {label} did not open a dropdown (diff {d_open})")
        c.need(d_closed < 300, f"releasing menu title {label} did not close it (diff {d_closed})")
        c.need(run.has_input(f"mouse {x},8 buttons=1"),
               f"mouse press on menu {label} not delivered")
    c.need(len(set(hashes)) == len(MENU_TITLES),
           f"menu dropdowns not all distinct ({len(set(hashes))}/{len(MENU_TITLES)})")
    return c, run


def scenario_window_globe(args, verbose):
    """Windows -> Globe opens the animated Globe window with no dispatch
    misses, stays responsive, and closes back to the Terrain Map."""
    name = "window_globe"
    keys = keys_script([(1200, KEY_ENTER), (2600, KEY_ENTER)])
    mouse = ["0:600:340:0"]
    mouse.extend(drag_events(4200, 70, 8, *WINDOWS_MENU_GLOBE))
    mouse.append("4800:600:340:0")
    mouse.extend(click_events(12000, *GLOBE_CLOSE))
    mouse.append("12300:600:340:0")
    snaps = snaps_script([
        (3900, "base"),
        (9000, "opened"),
        (10500, "opened2"),
        (14500, "closed"),
        (16000, "late"),
    ])
    run = run_scenario(name, keys, mouse_script(mouse), snaps, 18,
                       args.exe, args.game_dir)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    base = run.snap("base")
    opened = run.snap("opened")
    opened2 = run.snap("opened2")
    closed = run.snap("closed")
    late = run.snap("late")
    c.need(all(x is not None for x in (base, opened, opened2, closed, late)),
           "missing window_globe snapshots")
    if base and opened and opened2 and closed and late:
        d_open = diff_pixels(base, opened, (0, 60, 640, 350))
        d_anim = diff_pixels(opened, opened2, (0, 60, 640, 350))
        d_close = diff_pixels(opened, closed, (0, 60, 640, 350))
        d_return = diff_pixels(base, closed, (0, 60, 640, 350))
        d_stable = diff_pixels(closed, late, (0, 60, 640, 350))
        c.note(f"Globe open diff={d_open} frame_diff={d_anim} "
               f"close_diff={d_close} return_diff={d_return} "
               f"stable_diff={d_stable}")
        c.need(d_open > 15000,
               f"Windows -> Globe did not open the Globe window (diff {d_open})")
        c.need(d_anim > 1000,
               f"Globe window did not keep animating/responding (diff {d_anim})")
        c.need(d_close > 15000,
               f"Globe close click did not close the window (diff {d_close})")
        c.need(d_return < 20000,
               f"closing Globe did not return to the main map (diff {d_return})")
        c.need(d_stable < 500,
               f"screen unstable after closing Globe (diff {d_stable})")
    c.need(run.has_input("mouse 70,8 buttons=1"),
           "Windows menu title press not delivered")
    c.need(run.has_input(f"mouse {WINDOWS_MENU_GLOBE[0]},{WINDOWS_MENU_GLOBE[1]} buttons=1"),
           "Windows -> Globe drag not delivered")
    c.need(run.has_input(f"mouse {GLOBE_CLOSE[0]},{GLOBE_CLOSE[1]} buttons=1"),
           "Globe close button click not delivered")
    c.need("0 missed this run" in run.text,
           "dispatch miss report was not zero")
    return c, run


def scenario_keyboard_events(args, verbose):
    name = "keyboard_events"
    key_list = [
        (1200, KEY_ENTER),
        (3200, KEY_ENTER),
        (4400, KEY_ONE),
        (5000, KEY_DOWN),
        (5600, KEY_ESC),
        (6200, KEY_SPACE),
        (6800, KEY_E),
        (7400, KEY_Q),
        (8000, KEY_F1),
        (8600, KEY_TAB),
    ]
    snaps = snaps_script([(3600, "base"), (9300, "after")])
    run = run_scenario(name, keys_script(key_list), "0:600:340:0", snaps,
                       10, args.exe, args.game_dir)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    base = run.snap("base")
    after = run.snap("after")
    c.need(base is not None and after is not None, "missing keyboard snapshots")
    # Keys after closing Help should be consumed without corrupting the map.
    for ms, key in key_list:
        token = key.upper()
        c.need(f"[INPUT] key {token}" in run.text,
               f"scripted key {token} at {ms}ms was not delivered")
    # Every key edge must enter the guest-installed INT 09h hook at 1692:071A
    # (make + synthetic break per key), not just be seen by INT 16h polling.
    irq09 = [ln for ln in run.text.splitlines() if "[IRQ09]" in ln]
    c.need(len(irq09) >= 2 * len(key_list),
           f"guest INT 09h hook saw {len(irq09)} events, expected >= {2 * len(key_list)}")
    c.need(all("vec=1692:071A" in ln for ln in irq09),
           "INT 09h event did not dispatch to guest hook 1692:071A")
    s = parse_irq_summary(run)
    c.need(s is not None, "missing [IRQ] summary")
    if s:
        c.note(f"irq: events={s['kbd_events']} make={s['make']} "
               f"to_bios={s['to_bios']} consumed={s['consumed']} "
               f"pic_eoi={s['pic_eoi']} unbalanced={s['unbalanced']}")
        c.need(s["kbd_events"] >= 2 * len(key_list),
               f"IRQ summary kbd_events={s['kbd_events']}")
        c.need(s["to_bios"] + s["consumed"] == s["make"],
               "BDA key accounting mismatch (to_bios + consumed != make)")
        c.need(s["unbalanced"] == 0, "guest IRQ handler left stack unbalanced")
        c.need(s["eoi_auto"] == 0, "an IRQ handler failed to send PIC EOI")
    if base and after:
        d = diff_pixels(base, after, (0, 60, 640, 350))
        c.note(f"map diff after non-command keys {d}")
        c.need(d < 1500, f"non-command keys unexpectedly changed map (diff {d})")
    return c, run


def scenario_int09_async(args, verbose):
    """Key events delivered through the loop back-edge poll (recomp_tick)
    inside guest spin-waits, invoking the guest INT 09h hook asynchronously."""
    name = "int09_async"
    key_list = [
        (1200, KEY_ENTER),
        (3200, KEY_ENTER),
    ]
    harmless = [KEY_ONE, KEY_DOWN, KEY_ESC, KEY_SPACE,
                KEY_E, KEY_Q, KEY_F1, KEY_TAB]
    for i in range(20):
        key_list.append((4200 + i * 100, harmless[i % len(harmless)]))
    snaps = snaps_script([(3700, "base"), (7000, "after")])
    # Small loop-tick budget makes the back-edge poll frequent enough that
    # scripted key edges are deterministically caught inside lifted loops.
    run = run_scenario(name, keys_script(key_list), "0:600:340:0", snaps, 8,
                       args.exe, args.game_dir,
                       extra={"SIMEARTH_TICK_BUDGET": "1"})
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    for ms, key in key_list:
        token = key.upper()
        c.need(f"[INPUT] key {token}" in run.text,
               f"scripted key {token} at {ms}ms was not delivered")
    irq09 = [ln for ln in run.text.splitlines() if "[IRQ09]" in ln]
    c.need(len(irq09) >= 2 * len(key_list),
           f"INT 09h hook saw {len(irq09)} events, expected >= {2 * len(key_list)}")
    c.need(all("vec=1692:071A" in ln for ln in irq09),
           "INT 09h event did not dispatch to guest hook 1692:071A")
    tick_hits = [ln for ln in irq09 if "src=tick" in ln]
    c.note(f"INT 09h events={len(irq09)} from loop tick={len(tick_hits)}")
    c.need(len(tick_hits) >= 1,
           "no key event was delivered from the loop back-edge poll")
    s = parse_irq_summary(run)
    c.need(s is not None, "missing [IRQ] summary")
    if s:
        c.note(f"irq: events={s['kbd_events']} make={s['make']} "
               f"from_tick={s['kbd_from_tick']} tick_polls={s['tick_polls']} "
               f"to_bios={s['to_bios']} consumed={s['consumed']} "
               f"pic_eoi={s['pic_eoi']} eoi_auto={s['eoi_auto']} "
               f"unbalanced={s['unbalanced']}")
        c.need(s["kbd_from_tick"] >= 1,
               f"kbd_from_tick={s['kbd_from_tick']} (no loop-tick delivery)")
        c.need(s["tick_polls"] > 0, "recomp_tick loop poll never ran")
        c.need(s["to_bios"] + s["consumed"] == s["make"],
               "BDA key accounting mismatch (to_bios + consumed != make)")
        c.need(s["to_bios"] >= 1 and s["consumed"] >= 1,
               "expected both hotkey-consumed and BIOS-ring keys")
        c.need(s["pic_eoi"] >= s["kbd_events"] + s["timer_dispatches"],
               f"PIC EOI count {s['pic_eoi']} < IRQ dispatches")
        c.need(s["eoi_auto"] == 0, "an IRQ handler failed to send PIC EOI")
        c.need(s["unbalanced"] == 0, "guest IRQ handler left stack unbalanced")
    base = run.snap("base")
    after = run.snap("after")
    if base and after:
        d = diff_pixels(base, after, (0, 60, 640, 350))
        c.note(f"map diff after non-command keys {d}")
        c.need(d < 1500, f"non-command keys unexpectedly changed map (diff {d})")
    return c, run


def scenario_file_actions(args, verbose):
    """Drive File -> New Planet through the copy-protection prompt to the
    random-planet setup, intro and running simulation."""
    name = "file_actions"
    keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
    mouse = ["0:600:340:0"]
    mouse.extend(drag_events(3600, 10, 8, *FILE_NEW_PLANET))
    mouse.extend(click_events(5500, *DLG_CONTINUE))
    mouse.extend(click_events(6300, *NEW_PLANET_EASY))
    mouse.extend(click_events(7100, *NEW_PLANET_RANDOM))
    mouse.extend(click_events(8400, *NEW_PLANET_GEOLOGIC))
    mouse.extend(click_events(9300, *NEW_PLANET_BEGIN))
    mouse.extend(click_events(10900, *NEW_PLANET_INTRO_DISMISS))
    snaps = snaps_script([
        (3200, "base"),
        (5000, "question"),
        (6100, "setup"),
        (7700, "dialog"),
        (9050, "geologic"),
        (10450, "intro"),
        (12500, "sim1"),
        (14500, "sim2"),
    ])
    run = run_scenario(name, keys, mouse_script(mouse), snaps, 16,
                       args.exe, args.game_dir)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    c.need(run.has_input("mouse 50,29 buttons=1"),
           "File -> New Planet drag was not delivered")
    c.need(run.has_input("mouse 374,153 buttons=1"),
           "copy-protection Continue click was not delivered")
    c.need("[COPYPROT]" in run.text and "auto-answer" in run.text,
           "copy-protection prompt was not auto-answered")
    names = ["base", "question", "setup", "dialog", "geologic", "intro", "sim1", "sim2"]
    frames = {n: run.snap(n) for n in names}
    c.need(all(f is not None for f in frames.values()),
           "missing snapshot in New Planet flow: " +
           ", ".join(n for n, f in frames.items() if f is None))
    if all(f is not None for f in frames.values()):
        base, question = frames["base"], frames["question"]
        setup, dialog = frames["setup"], frames["dialog"]
        geologic, intro = frames["geologic"], frames["intro"]
        sim1, sim2 = frames["sim1"], frames["sim2"]
        d_q = diff_pixels(base, question, (0, 60, 640, 350))
        d_setup = diff_pixels(question, setup, (0, 60, 640, 350))
        d_dialog = diff_pixels(setup, dialog, (0, 60, 640, 350))
        d_geo = diff_pixels(dialog, geologic, (0, 60, 640, 350))
        d_intro = diff_pixels(geologic, intro, (0, 60, 640, 350))
        d_sim = diff_pixels(intro, sim1, (0, 60, 640, 350))
        d_adv = diff_pixels(sim1, sim2, (0, 60, 640, 350))
        c.note(f"copy-protection dialog diff {d_q}")
        c.note(f"New Planet setup diff {d_setup}; name/time dialog diff {d_dialog}")
        c.note(f"time-scale choice diff {d_geo}; intro diff {d_intro}")
        c.note(f"intro->simulation diff {d_sim}; sim advance diff {d_adv}")
        c.need(d_q > 1000, f"copy-protection dialog did not appear (diff {d_q})")
        c.need(d_setup > 5000, f"New Planet setup window did not appear (diff {d_setup})")
        c.need(d_dialog > 5000, f"random-planet name/time dialog did not appear (diff {d_dialog})")
        c.need(d_geo > 100, f"Geologic time-scale click did nothing (diff {d_geo})")
        c.need(d_sim > 5000, f"simulation did not start after Begin/intro (diff {d_sim})")
        c.need(d_adv > 100, f"simulation clock/map did not advance after start (diff {d_adv})")
        colors, nonblack = sim1.stats()
        c.note(f"simulation frame: colours={colors} nonblack={nonblack}")
        c.need(colors >= 8, f"too few colours in simulation frame ({colors})")
    return c, run


def scenario_planets(args, verbose):
    """Start each built-in scenario planet and verify its Help/simulation."""
    def run_one(item):
        label, x, y = item
        name = f"planets_{label}"
        keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER), (8200, KEY_ENTER)])
        mouse = ["0:600:340:0"]
        mouse.extend(drag_events(3200, 10, 8, *FILE_NEW_PLANET))
        mouse.extend(click_events(5000, *DLG_CONTINUE))
        mouse.extend(click_events(6100, x, y))
        snaps = snaps_script([(7600, "help"), (9200, "sim")])
        run = run_scenario(name, keys, mouse_script(mouse), snaps, 10,
                           args.exe, args.game_dir)
        c = Checker(name, verbose)
        common_boot_checks(c, run)
        c.need(run.has_input(f"mouse {x},{y} buttons=1"),
               f"click on scenario {label} not delivered")
        c.need(run.text.count("[INPUT] key 1C0D") >= 3,
               "Enter to close the scenario Help window was not delivered")
        help_f = run.snap("help")
        sim_f = run.snap("sim")
        c.need(help_f is not None and sim_f is not None,
               "missing scenario Help/simulation snapshot")
        if help_f is not None and sim_f is not None:
            d = diff_pixels(help_f, sim_f, (0, 60, 640, 350))
            colors, nonblack = sim_f.stats()
            c.note(f"{label:14s} help->sim diff={d:6d} colours={colors} nonblack={nonblack}")
            c.need(d > 1000, f"{label}: scenario Help did not close into simulation (diff {d})")
            c.need(colors >= 8, f"{label}: simulation frame has too few colours ({colors})")
        return label, c, run

    jobs = max(1, getattr(args, "jobs", 1))
    workers = min(len(PLANET_CHOICES), jobs)
    if workers > 1:
        with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as pool:
            results = list(pool.map(run_one, PLANET_CHOICES))
    else:
        results = [run_one(item) for item in PLANET_CHOICES]
    merged = Checker("planets", verbose)
    last_run = None
    for label, c, run in results:
        merged.failures.extend(f"{label}: {f}" for f in c.failures)
        merged.notes.extend(f"{label}: {n}" for n in c.notes)
        last_run = run
    return merged, last_run


def scenario_game_modes(args, verbose):
    """Exercise Experimental toggle plus Average/Hard/Easy difficulty radios."""
    name = "game_modes"
    keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
    mouse = ["0:600:340:0"]
    mouse.extend(drag_events(3200, 10, 8, *FILE_NEW_PLANET))
    mouse.extend(click_events(4600, *DLG_CONTINUE))
    mouse.extend(click_events(5800, *NEW_PLANET_EXPERIMENTAL))
    mouse.extend(click_events(6700, *NEW_PLANET_AVERAGE))
    mouse.extend(click_events(7600, *NEW_PLANET_HARD))
    mouse.extend(click_events(8500, *NEW_PLANET_EASY))
    mouse.extend(click_events(9400, *NEW_PLANET_RANDOM))
    mouse.extend(click_events(10800, *NEW_PLANET_GEOLOGIC))
    mouse.extend(click_events(11600, *NEW_PLANET_BEGIN))
    mouse.extend(click_events(14000, *NEW_PLANET_INTRO_DISMISS))
    snaps = snaps_script([
        (5600, "setup"),
        (6500, "experimental"),
        (7400, "average"),
        (8300, "hard"),
        (9200, "easy"),
        (10600, "dialog"),
        (13500, "intro"),
        (15800, "sim1"),
        (17800, "sim2"),
    ])
    run = run_scenario(name, keys, mouse_script(mouse), snaps, 19,
                       args.exe, args.game_dir)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    for label, x, y in [
        ("experimental", *NEW_PLANET_EXPERIMENTAL),
        ("average", *NEW_PLANET_AVERAGE),
        ("hard", *NEW_PLANET_HARD),
        ("easy", *NEW_PLANET_EASY),
    ]:
        c.need(run.has_input(f"mouse {x},{y} buttons=1"),
               f"{label} mode click was not delivered")
    names = ["setup", "experimental", "average", "hard", "easy",
             "dialog", "intro", "sim1", "sim2"]
    frames = {n: run.snap(n) for n in names}
    c.need(all(f is not None for f in frames.values()),
           "missing snapshot in game-modes flow: " +
           ", ".join(n for n, f in frames.items() if f is None))
    if all(f is not None for f in frames.values()):
        pairs = [
            ("setup", "experimental", "Experimental checkbox", 50),
            ("experimental", "average", "Average difficulty", 50),
            ("average", "hard", "Hard difficulty", 50),
            ("hard", "easy", "Easy difficulty", 50),
            ("easy", "dialog", "name/time dialog", 5000),
            ("dialog", "intro", "Dawn of Gaia intro", 5000),
            ("intro", "sim1", "running simulation", 5000),
            ("sim1", "sim2", "simulation advance", 100),
        ]
        for a, b, label, minimum in pairs:
            d = diff_pixels(frames[a], frames[b], (0, 60, 640, 350))
            c.note(f"{label}: diff {d}")
            c.need(d > minimum, f"{label} had no expected visible effect (diff {d})")
    return c, run


def scenario_dos_exit_attempt(args, verbose):
    """File -> Quit exits through the guest DOS INT 21h/AH=4Ch path (code 0)."""
    name = "dos_exit_attempt"
    keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
    mouse = ["0:600:340:0"]
    mouse.extend(drag_events(3600, 10, 8, *FILE_QUIT))
    snaps = snaps_script([(3200, "base")])
    run = run_scenario(name, keys, mouse_script(mouse), snaps, 7,
                       args.exe, args.game_dir)
    c = Checker(name, verbose)
    common_boot_checks(c, run, expect_rc=(0,))
    c.need(run.rc == 0, f"File -> Quit did not exit cleanly (rc {run.rc})")
    c.need("terminated via DOS exit code 0" in run.text,
           "missing clean DOS exit message after File -> Quit")
    c.need(run.has_input("mouse 50,122 buttons=1"),
           "File -> Quit drag was not delivered")
    if run.rc == 0 and "terminated via DOS exit code 0" in run.text:
        c.note("File->Quit worked; clean DOS exit path verified")
    return c, run


def scenario_save_load_attempts(args, verbose):
    """Save a newly started random world via File -> Save Planet, then load
    that file in a second process through File -> Load Planet."""
    # Phase 1: New Planet -> Easy/Random/Geologic -> run -> save as "test".
    save_name = "save_load_attempts_save"
    save_keys = keys_script([
        (1200, KEY_ENTER), (2400, KEY_ENTER),
        (15600, "1474"), (16000, "1265"), (16400, "1f73"), (16800, "1474"),
    ])
    mouse = ["0:600:340:0"]
    mouse.extend(drag_events(3600, 10, 8, *FILE_NEW_PLANET))
    mouse.extend(click_events(5500, *DLG_CONTINUE))
    mouse.extend(click_events(6300, *NEW_PLANET_EASY))
    mouse.extend(click_events(7100, *NEW_PLANET_RANDOM))
    mouse.extend(click_events(8400, *NEW_PLANET_GEOLOGIC))
    mouse.extend(click_events(9300, *NEW_PLANET_BEGIN))
    mouse.extend(click_events(10900, *NEW_PLANET_INTRO_DISMISS))
    mouse.extend(drag_events(12800, 10, 8, 50, 55))  # File -> Save Planet
    mouse.extend(click_events(15000, *SAVE_DIALOG_NAME))
    mouse.extend(click_events(17700, *SAVE_DIALOG_SAVE))
    save_snaps = snaps_script([
        (3200, "base"),
        (5000, "question"),
        (6100, "setup"),
        (14800, "save_dialog"),
        (17400, "typed"),
        (19800, "saved"),
    ])
    run_save = run_scenario(save_name, save_keys, mouse_script(mouse),
                            save_snaps, 22, args.exe, args.game_dir)
    c_save = Checker("save_load_attempts/save", verbose)
    common_boot_checks(c_save, run_save)
    for frag in ("mouse 50,55 buttons=1", "mouse 300,58 buttons=1",
                 "key 1474", "mouse 388,168 buttons=1"):
        c_save.need(run_save.has_input(frag), f"save input not delivered: {frag}")
    save_dialog = run_save.snap("save_dialog")
    base_save = run_save.snap("base")
    if save_dialog and base_save:
        d = diff_pixels(base_save, save_dialog, (0, 60, 640, 350))
        c_save.note(f"save dialog diff {d}")
        c_save.need(d > 5000, f"Save Planet dialog did not appear (diff {d})")
    else:
        c_save.need(False, "missing save dialog snapshots")
    save_path = run_save.run_dir / "test.pla"
    size = save_path.stat().st_size if save_path.is_file() else -1
    c_save.note(f"saved file {save_path.name}: {size} bytes")
    c_save.need(size > 40960,
                f"Save Planet did not create complete test.pla (size {size})")
    c_save.note(f"save run: {run_save.run_dir / 'run.log'}")

    merged = Checker("save_load_attempts", verbose)
    merged.failures.extend(c_save.failures)
    merged.notes.extend(c_save.notes)
    if not save_path.is_file():
        return merged, run_save

    # Phase 2: copy test.pla into a fresh run dir and Load Planet it.
    load_name = "save_load_attempts_load"
    load_keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
    mouse_load = ["0:600:340:0"]
    mouse_load.extend(drag_events(3600, 10, 8, *FILE_LOAD))
    mouse_load.extend(click_events(5600, *DLG_CONTINUE))
    mouse_load.extend(click_events(6600, *LOAD_DIALOG_ROW))
    mouse_load.extend(click_events(7400, *LOAD_DIALOG_LOAD))
    load_snaps = snaps_script([
        (3200, "base"),
        (5000, "question"),
        (6300, "load_dialog"),
        (8100, "loaded"),
        (9900, "advanced"),
    ])
    run_load = run_scenario(
        load_name, load_keys, mouse_script(mouse_load), load_snaps, 11,
        args.exe, args.game_dir,
        prepare=lambda d: shutil.copy2(save_path, d / "test.pla"))
    c_load = Checker("save_load_attempts/load", verbose)
    common_boot_checks(c_load, run_load)
    for frag in ("mouse 50,42 buttons=1", "mouse 374,153 buttons=1",
                 "mouse 170,160 buttons=1", "mouse 397,157 buttons=1"):
        c_load.need(run_load.has_input(frag), f"load input not delivered: {frag}")
    c_load.need("[COPYPROT]" in run_load.text and "auto-answer" in run_load.text,
                "load copy-protection prompt was not auto-answered")
    c_load.need(bool(re.search(r"\[DOS\] open '[^']*TEST\.pla' mode=0 -> ok",
                               run_load.text, re.I)),
                "Load Planet did not open TEST.pla")
    frames = {n: run_load.snap(n) for n in ("base", "load_dialog", "loaded", "advanced")}
    c_load.need(all(f is not None for f in frames.values()),
                "missing snapshot in Load Planet flow: " +
                ", ".join(n for n, f in frames.items() if f is None))
    if all(f is not None for f in frames.values()):
        base = frames["base"]
        dlg = frames["load_dialog"]
        loaded = frames["loaded"]
        adv = frames["advanced"]
        d_dlg = diff_pixels(base, dlg, (0, 60, 640, 350))
        d_load = diff_pixels(dlg, loaded, (0, 60, 640, 350))
        d_adv = diff_pixels(loaded, adv, (0, 60, 640, 350))
        c_load.note(f"load dialog diff {d_dlg}; loaded diff {d_load}; advance diff {d_adv}")
        c_load.need(d_dlg > 1000, f"Load Planet dialog did not appear (diff {d_dlg})")
        c_load.need(d_load > 5000, f"loaded planet screen did not replace dialog (diff {d_load})")
        c_load.need(d_adv > 100, f"loaded simulation did not continue advancing (diff {d_adv})")
    c_load.note(f"load run: {run_load.run_dir / 'run.log'}")
    merged.failures.extend(c_load.failures)
    merged.notes.extend(c_load.notes)
    return merged, run_load
def scenario_titlebar_zoom(args, verbose):
    """Clicking the Earth/Map window title bar switches to the zoomed view."""
    name = "titlebar_zoom"
    keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
    mouse = ["0:600:340:0"]
    mouse.extend(click_events(3600, 50, 29))
    snaps = snaps_script([(3200, "base"), (5000, "zoomed"), (6200, "zoomed2")])
    run = run_scenario(name, keys, mouse_script(mouse), snaps, 7,
                       args.exe, args.game_dir)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    base = run.snap("base")
    zoomed = run.snap("zoomed")
    zoomed2 = run.snap("zoomed2")
    c.need(all([base, zoomed, zoomed2]), "missing snapshots")
    if base and zoomed:
        d = diff_pixels(base, zoomed, (0, 60, 640, 350))
        c.note(f"title-bar click view diff {d} hash={zoomed.region_hash((0, 60, 640, 350))[:10]}")
        c.need(d > 5000, f"title-bar zoom did not change the map view (diff {d})")
    if zoomed and zoomed2:
        d = diff_pixels(zoomed, zoomed2, (0, 60, 640, 350))
        c.need(d < 300, f"zoomed view not stable (diff {d})")
    c.need(run.has_input("mouse 50,29 buttons=1"),
           "title-bar click was not delivered")
    return c, run


def scenario_save_as(args, verbose):
    """Start a random world, use File -> Save As, type `alt`, and verify the
    alternative file is written with the complete planet image."""
    name = "save_as"
    keys = keys_script([
        (1200, KEY_ENTER), (2400, KEY_ENTER),
        (15400, "1e61"), (15700, "266c"), (16000, "1474"),  # a l t
    ])
    mouse = ["0:600:340:0"]
    mouse.extend(drag_events(3600, 10, 8, *FILE_NEW_PLANET))
    mouse.extend(click_events(5500, *DLG_CONTINUE))
    mouse.extend(click_events(6300, *NEW_PLANET_EASY))
    mouse.extend(click_events(7100, *NEW_PLANET_RANDOM))
    mouse.extend(click_events(8400, *NEW_PLANET_GEOLOGIC))
    mouse.extend(click_events(9300, *NEW_PLANET_BEGIN))
    mouse.extend(click_events(10900, *NEW_PLANET_INTRO_DISMISS))
    mouse.extend(drag_events(12800, 10, 8, *FILE_SAVE_AS))
    mouse.extend(click_events(15000, *SAVE_AS_DIALOG_NAME))
    mouse.extend(click_events(16200, *SAVE_AS_DIALOG_SAVE))
    snaps = snaps_script([
        (3200, "base"),
        (14800, "dialog"),
        (16100, "typed"),
        (17800, "saved"),
    ])
    run = run_scenario(name, keys, mouse_script(mouse), snaps, 20,
                       args.exe, args.game_dir)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    for frag in (
        f"mouse {FILE_SAVE_AS[0]},{FILE_SAVE_AS[1]} buttons=1",
        f"mouse {SAVE_AS_DIALOG_NAME[0]},{SAVE_AS_DIALOG_NAME[1]} buttons=1",
        f"mouse {SAVE_AS_DIALOG_SAVE[0]},{SAVE_AS_DIALOG_SAVE[1]} buttons=1",
        "key 1E61", "key 266C", "key 1474",
    ):
        c.need(run.has_input(frag), f"Save As input not delivered: {frag}")
    frames = {n: run.snap(n) for n in ("base", "dialog", "typed", "saved")}
    c.need(all(f is not None for f in frames.values()),
           "missing snapshot in Save As flow: " +
           ", ".join(n for n, f in frames.items() if f is None))
    if all(f is not None for f in frames.values()):
        base, dialog, typed, saved = (
            frames["base"], frames["dialog"], frames["typed"], frames["saved"])
        d_dlg = diff_pixels(base, dialog, (0, 60, 640, 350))
        d_type = diff_pixels(dialog, typed, (0, 60, 640, 350))
        d_done = diff_pixels(typed, saved, (0, 60, 640, 350))
        c.note(f"Save As dialog diff {d_dlg}; typed diff {d_type}; close diff {d_done}")
        c.need(d_dlg > 5000, f"Save As dialog did not appear (diff {d_dlg})")
        c.need(d_type > 20, f"typing the alternate name had no visible effect (diff {d_type})")
        c.need(d_done > 5000, f"Save As dialog did not close after Save (diff {d_done})")
    alt_path = run.run_dir / "alt.pla"
    alt_size = alt_path.stat().st_size if alt_path.is_file() else -1
    c.note(f"saved file {alt_path.name}: {alt_size} bytes")
    c.need(alt_size > 40960,
           f"Save As did not create complete alt.pla (size {alt_size})")
    c.need(bool(re.search(r"\[DOS\] create '[^']*alt\.pla' -> ok",
                          run.text, re.I)),
           "Save As did not log creation of alt.pla")
    other_pla = sorted(p.name for p in run.run_dir.glob("*.pla")
                       if p.name.lower() != "alt.pla")
    c.need(not other_pla,
           f"Save As unexpectedly created other planet files: {other_pla}")
    c.note(f"save-as run: {run.run_dir / 'run.log'}")
    return c, run


def scenario_save_as_edges(args, verbose):
    """Save As edge paths: Cancel after typing must not create or modify any
    file; saving over an existing alt.pla shows the OVERWRITE prompt, where
    No keeps the sentinel and returns to the Save As dialog, and Yes replaces
    it with a complete 40,987-byte planet save (then Saved correctly ->
    Continue returns to the running simulation)."""
    merged = Checker("save_as_edges", verbose)
    sentinel = b"RECOMP-OLD-ALT-PLA-SENTINEL\n"
    sim_tail = [
        (15400, "1e61"), (15700, "266c"), (16000, "1474"),  # a l t
    ]

    def build_flow(include_save=True):
        keys = keys_script(
            [(1200, KEY_ENTER), (2400, KEY_ENTER)] + sim_tail)
        mouse = ["0:600:340:0"]
        mouse.extend(drag_events(3600, 10, 8, *FILE_NEW_PLANET))
        mouse.extend(click_events(5500, *DLG_CONTINUE))
        mouse.extend(click_events(6300, *NEW_PLANET_EASY))
        mouse.extend(click_events(7100, *NEW_PLANET_RANDOM))
        mouse.extend(click_events(8400, *NEW_PLANET_GEOLOGIC))
        mouse.extend(click_events(9300, *NEW_PLANET_BEGIN))
        mouse.extend(click_events(10900, *NEW_PLANET_INTRO_DISMISS))
        mouse.extend(drag_events(12800, 10, 8, *FILE_SAVE_AS))
        mouse.extend(click_events(15000, *SAVE_AS_DIALOG_NAME))
        if include_save:
            mouse.extend(click_events(16200, *SAVE_AS_DIALOG_SAVE))
        return keys, mouse

    def delivered(c, run, expect_save=True):
        frags = [
            f"mouse {FILE_SAVE_AS[0]},{FILE_SAVE_AS[1]} buttons=1",
            f"mouse {SAVE_AS_DIALOG_NAME[0]},{SAVE_AS_DIALOG_NAME[1]} buttons=1",
            "key 1E61", "key 266C", "key 1474",
        ]
        if expect_save:
            frags.append(
                f"mouse {SAVE_AS_DIALOG_SAVE[0]},{SAVE_AS_DIALOG_SAVE[1]} buttons=1")
        for frag in frags:
            c.need(run.has_input(frag), f"Save As input not delivered: {frag}")

    def run_cancel():
        name = "save_as_cancel"
        keys, mouse = build_flow(include_save=False)
        mouse.extend(click_events(18000, *SAVE_AS_DIALOG_CANCEL))
        snaps = snaps_script([
            (3200, "base"),
            (14800, "dialog"),
            (16100, "typed"),
            (20000, "cancelled"),
        ])
        run = run_scenario(name, keys, mouse_script(mouse), snaps, 22,
                           args.exe, args.game_dir)
        c = Checker(name, verbose)
        common_boot_checks(c, run)
        delivered(c, run, expect_save=False)
        c.need(run.has_input(
            f"mouse {SAVE_AS_DIALOG_CANCEL[0]},{SAVE_AS_DIALOG_CANCEL[1]} buttons=1"),
            "Save As Cancel click was not delivered")
        f = {n: run.snap(n) for n in ("base", "dialog", "typed", "cancelled")}
        c.need(all(v is not None for v in f.values()),
               "missing snapshot in Save As Cancel flow: " +
               ", ".join(n for n, v in f.items() if v is None))
        if all(v is not None for v in f.values()):
            d_dlg = diff_pixels(f["base"], f["dialog"], (0, 60, 640, 350))
            d_type = diff_pixels(f["dialog"], f["typed"], (0, 60, 640, 350))
            d_cancel = diff_pixels(f["typed"], f["cancelled"], (0, 60, 640, 350))
            c.note(f"Save As Cancel: dialog diff {d_dlg}; typed diff {d_type}; "
                   f"cancel close diff {d_cancel}")
            c.need(d_dlg > 5000, f"Save As dialog did not appear (diff {d_dlg})")
            c.need(d_type > 20, f"typing name had no visible effect (diff {d_type})")
            c.need(d_cancel > 5000, f"Save As Cancel did not close dialog (diff {d_cancel})")
        plas = sorted(p.name for p in run.run_dir.glob("*.pla"))
        c.need(not plas, f"Save As Cancel created .pla files: {plas}")
        c.need(not re.search(r"\[DOS\] (?:create|delete|open) '[^']*\.pla'",
                             run.text, re.I),
               "Save As Cancel touched a .pla file")
        c.note(f"cancel run: {run.run_dir / 'run.log'}")
        return c, run

    def run_overwrite(choice):
        name = "save_as_overwrite_" + choice
        keys, mouse = build_flow()
        btn = SAVE_OVERWRITE_NO if choice == "no" else SAVE_OVERWRITE_YES
        mouse.extend(click_events(18000, *btn))
        if choice == "no":
            snaps = snaps_script([
                (3200, "base"),
                (14800, "dialog"),
                (16100, "typed"),
                (17500, "prompt"),
                (19800, "after_no"),
            ])
            seconds = 22
        else:
            mouse.extend(click_events(22200, *SAVED_OK_CONTINUE))
            snaps = snaps_script([
                (3200, "base"),
                (14800, "dialog"),
                (16100, "typed"),
                (17500, "prompt"),
                (20500, "saved"),
                (24500, "continued"),
            ])
            seconds = 27

        def prepare(run_dir):
            (run_dir / "alt.pla").write_bytes(sentinel)

        run = run_scenario(name, keys, mouse_script(mouse), snaps, seconds,
                           args.exe, args.game_dir, prepare=prepare)
        c = Checker(name, verbose)
        common_boot_checks(c, run)
        delivered(c, run)
        c.need(run.has_input(f"mouse {btn[0]},{btn[1]} buttons=1"),
               f"OVERWRITE {choice} click was not delivered")
        names = (("base", "dialog", "typed", "prompt", "after_no")
                 if choice == "no" else
                 ("base", "dialog", "typed", "prompt", "saved", "continued"))
        f = {n: run.snap(n) for n in names}
        c.need(all(v is not None for v in f.values()),
               f"missing snapshot in Save As overwrite ({choice}) flow: " +
               ", ".join(n for n, v in f.items() if v is None))
        if all(v is not None for v in f.values()):
            d_prompt = diff_pixels(f["typed"], f["prompt"], (0, 60, 640, 350))
            c.need(d_prompt > 5000,
                   f"OVERWRITE prompt did not appear (diff {d_prompt})")
            if choice == "no":
                d_back = diff_pixels(f["prompt"], f["after_no"], (0, 60, 640, 350))
                c.need(d_back > 5000,
                       f"No did not return to Save As dialog (diff {d_back})")
                c.note(f"overwrite No: prompt diff {d_prompt}; return diff {d_back}")
            else:
                d_saved = diff_pixels(f["prompt"], f["saved"], (0, 60, 640, 350))
                d_cont = diff_pixels(f["saved"], f["continued"], (0, 60, 640, 350))
                c.need(d_saved > 5000,
                       f"Saved correctly modal did not appear (diff {d_saved})")
                c.need(d_cont > 5000,
                       f"Continue did not close Saved correctly modal (diff {d_cont})")
                c.note(f"overwrite Yes: prompt diff {d_prompt}; "
                       f"saved modal diff {d_saved}; continue diff {d_cont}")

        alt = run.run_dir / "alt.pla"
        size = alt.stat().st_size if alt.is_file() else -1
        if choice == "no":
            data = alt.read_bytes() if alt.is_file() else b""
            c.need(data == sentinel,
                   "OVERWRITE No modified the existing alt.pla")
            c.note(f"overwrite No kept sentinel alt.pla ({len(data)} bytes)")
        else:
            data = alt.read_bytes() if alt.is_file() else b""
            c.need(size > 40960,
                   f"OVERWRITE Yes did not write complete alt.pla (size {size})")
            c.need(data != sentinel and not data.startswith(sentinel),
                   "OVERWRITE Yes left the old sentinel content")
            c.note(f"overwrite Yes replaced alt.pla: {size} bytes")
        plas_now = sorted(p.name for p in run.run_dir.glob("*.pla"))
        c.need(plas_now == ["alt.pla"],
               f"Save As overwrite produced unexpected planet files: {plas_now}")
        c.need(not re.search(r"\[DOS\] (?:create|delete) '[^']*alt\.pla'",
                             run.text, re.I),
               "Save As overwrite unexpectedly created/deleted alt.pla "
               "(expected in-place open/write)")
        c.need(bool(re.search(r"\[DOS\] open '[^']*alt\.pla' mode=2 -> ok",
                              run.text, re.I)),
               "Save As overwrite did not log opening existing alt.pla")
        c.note(f"overwrite {choice} run: {run.run_dir / 'run.log'}")
        return c, run

    subs = [run_cancel, lambda: run_overwrite("no"),
            lambda: run_overwrite("yes")]
    jobs = min(len(subs), max(1, getattr(args, "jobs", 1)))
    if jobs > 1:
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
            results = list(pool.map(lambda fn: fn(), subs))
    else:
        results = [fn() for fn in subs]
    for c, _run in results:
        merged.failures.extend(c.failures)
        merged.notes.extend(c.notes)
    return merged, results[0][1]


def scenario_snapshot_edges(args, verbose):
    """Snapshot edge paths: Cancel leaves an existing snap1.pcx byte-identical
    and creates nothing; one-file snapshots auto-number past an existing
    snap1.pcx (writing snap2.pcx, leaving the sentinel intact); and when only
    snap1a.pcx exists the guest creates and deletes cwd snap1.pcx via INT 21h
    AH=41h before writing snap2.pcx (guest-initiated delete path)."""
    merged = Checker("snapshot_edges", verbose)
    sentinel_snap1 = b"RECOMP-SNAP1-AUTO-NUMBER-SENTINEL\n"
    sentinel_snap1a = b"RECOMP-SNAP1A-COLLISION-SENTINEL\n"

    def check_snap1_pcx(info, c, label, require_delete=False, run=None):
        c.need(info is not None, f"{label} is not a valid PCX stream")
        if not info:
            return
        c.note(
            f"{label}: {info['size']} bytes, {info['w']}x{info['h']}, "
            f"planes={info['planes']} bpl={info['bpl']} "
            f"complete={info['complete']} colours={len(info['colors'])}"
        )
        c.need((info["w"], info["h"]) == (1024, 512),
               f"{label} wrong dimensions {info['w']}x{info['h']}")
        c.need((info["xmin"], info["ymin"], info["xmax"], info["ymax"]) ==
               (0, 0, 1023, 511),
               f"{label} wrong PCX window/origin")
        c.need(info["planes"] == 4 and info["bpl"] == 128,
               f"{label} not 4-plane 1024px EGA")
        c.need(info["palette_info"] == 0 and info["header_palette_nonzero"],
               f"{label} missing 16-colour PCX header palette")
        c.need(info["complete"] and info["size"] > 100000,
               f"{label} incomplete/too small ({info['size']} bytes)")
        c.need(info["nonzero"] > 10000,
               f"{label} decoded image mostly blank ({info['nonzero']})")
        c.need(len(info["colors"]) >= 4,
               f"{label} uses too few colours ({info['colors']})")

    def base_run(name, prepare, mouse_tail, snaps, seconds):
        keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
        mouse = ["0:600:340:0"]
        mouse.extend(drag_events(3600, 10, 8, *FILE_SNAPSHOT))
        mouse.extend(mouse_tail)
        return run_scenario(name, keys, mouse_script(mouse),
                            snaps_script(snaps), seconds,
                            args.exe, args.game_dir, prepare=prepare)

    def run_cancel():
        name = "snapshot_edges_cancel"
        def prepare(run_dir):
            (run_dir / "snap1.pcx").write_bytes(sentinel_snap1)
        run = base_run(
            name, prepare,
            click_events(5200, *SNAPSHOT_CANCEL),
            [(3200, "base"), (4700, "dialog"), (7000, "cancelled"),
             (9000, "cancelled2")],
            11)
        c = Checker(name, verbose)
        common_boot_checks(c, run)
        c.need(run.has_input("mouse 50,97 buttons=1"),
               "File -> Snapshot drag was not delivered")
        c.need(run.has_input(
            f"mouse {SNAPSHOT_CANCEL[0]},{SNAPSHOT_CANCEL[1]} buttons=1"),
            "Snapshot Cancel click was not delivered")
        f = {n: run.snap(n) for n in ("base", "dialog", "cancelled", "cancelled2")}
        c.need(all(v is not None for v in f.values()),
               "missing snapshot in Snapshot Cancel flow")
        if all(v is not None for v in f.values()):
            d_dlg = diff_pixels(f["base"], f["dialog"], (0, 60, 640, 350))
            d_close = diff_pixels(f["dialog"], f["cancelled"], (0, 60, 640, 350))
            c.note(f"Snapshot Cancel: dialog diff {d_dlg}; close diff {d_close}")
            c.need(d_dlg > 5000, f"Snapshot dialog did not appear (diff {d_dlg})")
            c.need(d_close > 5000, f"Snapshot Cancel did not close dialog (diff {d_close})")
        snap1 = run.run_dir / "snap1.pcx"
        data = snap1.read_bytes() if snap1.is_file() else b""
        c.need(data == sentinel_snap1,
               "Snapshot Cancel modified existing snap1.pcx")
        pcx_now = sorted(p.name for p in run.run_dir.glob("*.pcx"))
        c.need(pcx_now == ["snap1.pcx"],
               f"Snapshot Cancel created/changed PCX files: {pcx_now}")
        c.need(not re.search(r"\[DOS\] (?:create|delete) '[^']*\.pcx'",
                             run.text, re.I),
               "Snapshot Cancel performed PCX create/delete")
        c.note(f"cancel run: {run.run_dir / 'run.log'}")
        return c, run

    def run_number():
        name = "snapshot_edges_number"
        def prepare(run_dir):
            (run_dir / "snap1.pcx").write_bytes(sentinel_snap1)
        run = base_run(
            name, prepare,
            click_events(5200, *SNAPSHOT_ONE),
            [(3200, "base"), (4700, "dialog"), (10500, "after")],
            13)
        c = Checker(name, verbose)
        common_boot_checks(c, run)
        c.need(run.has_input("mouse 50,97 buttons=1"),
               "File -> Snapshot drag was not delivered")
        c.need(run.has_input(
            f"mouse {SNAPSHOT_ONE[0]},{SNAPSHOT_ONE[1]} buttons=1"),
            "Snapshot one-file click was not delivered")
        f = {n: run.snap(n) for n in ("base", "dialog", "after")}
        c.need(all(v is not None for v in f.values()),
               "missing snapshot in Snapshot auto-number flow")
        if all(v is not None for v in f.values()):
            d_dlg = diff_pixels(f["base"], f["dialog"], (0, 60, 640, 350))
            d_ret = diff_pixels(f["dialog"], f["after"], (0, 60, 640, 350))
            c.need(d_dlg > 5000, f"Snapshot dialog did not appear (diff {d_dlg})")
            c.need(d_ret > 5000, f"Snapshot dialog did not close (diff {d_ret})")
            c.note(f"snapshot auto-number: dialog diff {d_dlg}; close diff {d_ret}")
        snap1 = run.run_dir / "snap1.pcx"
        data = snap1.read_bytes() if snap1.is_file() else b""
        c.need(data == sentinel_snap1,
               "Snapshot auto-number modified existing snap1.pcx")
        snap2 = run.run_dir / "snap2.pcx"
        c.need(snap2.is_file(), "Snapshot auto-number did not write snap2.pcx")
        if snap2.is_file():
            check_snap1_pcx(decode_pcx(snap2, full_pixels=True), c, "snap2.pcx (auto-number)")
        pcx_now = sorted(p.name for p in run.run_dir.glob("*.pcx"))
        c.need(pcx_now == ["snap1.pcx", "snap2.pcx"],
               f"Snapshot auto-number produced unexpected PCX set: {pcx_now}")
        c.need(not re.search(r"\[DOS\] delete ", run.text),
               "Snapshot auto-number unexpectedly deleted a file")
        c.need(bool(re.search(r"\[DOS\] create '[^']*snap2\.pcx' -> ok",
                              run.text, re.I)),
               "snap2.pcx creation was not logged")
        c.note(f"numbering run: {run.run_dir / 'run.log'}")
        return c, run

    def run_delete():
        name = "snapshot_edges_delete"
        def prepare(run_dir):
            (run_dir / "snap1a.pcx").write_bytes(sentinel_snap1a)
        run = base_run(
            name, prepare,
            click_events(5200, *SNAPSHOT_ONE),
            [(3200, "base"), (4700, "dialog"), (10500, "after")],
            13)
        c = Checker(name, verbose)
        common_boot_checks(c, run)
        c.need(run.has_input(
            f"mouse {SNAPSHOT_ONE[0]},{SNAPSHOT_ONE[1]} buttons=1"),
            "Snapshot one-file click was not delivered")
        snap1a = run.run_dir / "snap1a.pcx"
        data = snap1a.read_bytes() if snap1a.is_file() else b""
        c.need(data == sentinel_snap1a,
               "Snapshot collision sentinel snap1a.pcx was modified")
        c.need(not (run.run_dir / "snap1.pcx").exists(),
               "snapshot collision did not delete cwd snap1.pcx")
        c.need(bool(re.search(
            r"\[DOS\] delete 'snap1\.pcx' \(cwd 'snap1\.pcx'\) -> ok",
            run.text)),
            "guest-initiated snap1.pcx delete was not logged")
        snap2 = run.run_dir / "snap2.pcx"
        c.need(snap2.is_file(), "snapshot collision did not write snap2.pcx")
        if snap2.is_file():
            check_snap1_pcx(decode_pcx(snap2, full_pixels=True), c,
                            "snap2.pcx (collision retry)")
        pcx_now = sorted(p.name for p in run.run_dir.glob("*.pcx"))
        c.need(pcx_now == ["snap1a.pcx", "snap2.pcx"],
               f"snapshot collision produced unexpected PCX set: {pcx_now}")
        c.need(bool(re.search(r"\[DOS\] create '[^']*snap2\.pcx' -> ok",
                              run.text, re.I)),
               "snap2.pcx creation was not logged")
        c.note(f"collision/delete run: {run.run_dir / 'run.log'}")
        return c, run

    def run_number_deep():
        name = "snapshot_edges_number_deep"
        sentinels = {
            f"snap{i}.pcx": f"RECOMP-SNAP-DEEP-{i}-SENTINEL\n".encode()
            for i in range(1, 6)
        }

        def prepare(run_dir):
            for fname, payload in sentinels.items():
                (run_dir / fname).write_bytes(payload)

        run = base_run(
            name, prepare,
            click_events(5200, *SNAPSHOT_ONE),
            [(3200, "base"), (4700, "dialog"), (10500, "after")],
            14)
        c = Checker(name, verbose)
        common_boot_checks(c, run)
        c.need(run.has_input("mouse 50,97 buttons=1"),
               "File -> Snapshot drag was not delivered")
        c.need(run.has_input(
            f"mouse {SNAPSHOT_ONE[0]},{SNAPSHOT_ONE[1]} buttons=1"),
            "Snapshot one-file click was not delivered")
        f = {n: run.snap(n) for n in ("base", "dialog", "after")}
        c.need(all(v is not None for v in f.values()),
               "missing snapshot in deep Snapshot numbering flow")
        if all(v is not None for v in f.values()):
            d_dlg = diff_pixels(f["base"], f["dialog"], (0, 60, 640, 350))
            d_ret = diff_pixels(f["dialog"], f["after"], (0, 60, 640, 350))
            c.need(d_dlg > 5000, f"Snapshot dialog did not appear (diff {d_dlg})")
            c.need(d_ret > 5000, f"Snapshot dialog did not close (diff {d_ret})")
            c.note(f"deep numbering: dialog diff {d_dlg}; close diff {d_ret}")
        for fname, payload in sentinels.items():
            path = run.run_dir / fname
            data = path.read_bytes() if path.is_file() else b""
            c.need(data == payload,
                   f"deep numbering modified/deleted sentinel {fname}")
        snap6 = run.run_dir / "snap6.pcx"
        c.need(snap6.is_file(), "deep numbering did not write snap6.pcx")
        if snap6.is_file():
            check_snap1_pcx(decode_pcx(snap6, full_pixels=True), c,
                            "snap6.pcx (deep numbering)")
        pcx_now = sorted(p.name for p in run.run_dir.glob("*.pcx"))
        expected = [f"snap{i}.pcx" for i in range(1, 7)]
        c.need(pcx_now == expected,
               f"deep numbering produced unexpected PCX set: {pcx_now}")
        c.need(not re.search(r"\[DOS\] delete ", run.text),
               "deep numbering unexpectedly deleted a file")
        c.need(bool(re.search(r"\[DOS\] create '[^']*snap6\.pcx' -> ok",
                              run.text, re.I)),
               "snap6.pcx creation was not logged")
        c.note(f"deep numbering run: {run.run_dir / 'run.log'}")
        return c, run

    subs = [run_cancel, run_number, run_delete, run_number_deep]
    jobs = min(len(subs), max(1, getattr(args, "jobs", 1)))
    if jobs > 1:
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
            results = list(pool.map(lambda fn: fn(), subs))
    else:
        results = [fn() for fn in subs]
    for c, _run in results:
        merged.failures.extend(c.failures)
        merged.notes.extend(c.notes)
    return merged, results[0][1]


def scenario_snapshot(args, verbose):
    """File -> Snapshot opens a Planet Snapshot dialog: write one 1024x512
    PCX (in-game check, plus Cancel) and four 512x256 quadrant PCXs (no-game)."""
    merged = Checker("snapshot", verbose)

    # Phase 1: in-game, one 1024x512 PCX; then reopen and Cancel.
    name1 = "snapshot_one"
    keys1 = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
    mouse1 = ["0:600:340:0"]
    mouse1.extend(drag_events(3600, 10, 8, *FILE_NEW_PLANET))
    mouse1.extend(click_events(5500, *DLG_CONTINUE))
    mouse1.extend(click_events(6300, *NEW_PLANET_EASY))
    mouse1.extend(click_events(7100, *NEW_PLANET_RANDOM))
    mouse1.extend(click_events(8400, *NEW_PLANET_GEOLOGIC))
    mouse1.extend(click_events(9300, *NEW_PLANET_BEGIN))
    mouse1.extend(click_events(10900, *NEW_PLANET_INTRO_DISMISS))
    mouse1.extend(drag_events(12800, 10, 8, *FILE_SNAPSHOT))
    mouse1.extend(click_events(14800, *SNAPSHOT_ONE))
    mouse1.extend(drag_events(22000, 10, 8, *FILE_SNAPSHOT))
    mouse1.extend(click_events(24000, *SNAPSHOT_CANCEL))
    snaps1 = snaps_script([
        (12400, "sim"),
        (14500, "dialog"),
        (17000, "after1"),
        (19500, "after2"),
        (21600, "sim2"),
        (23700, "dialog2"),
        (25500, "cancelled"),
    ])
    run1 = run_scenario(name1, keys1, mouse_script(mouse1), snaps1, 28,
                        args.exe, args.game_dir)
    c1 = Checker("snapshot/one", verbose)
    common_boot_checks(c1, run1)
    c1.need(run1.text.count("[INPUT] mouse 50,97 buttons=1") >= 2,
            "File -> Snapshot drag was not delivered twice")
    c1.need(run1.has_input(f"mouse {SNAPSHOT_ONE[0]},{SNAPSHOT_ONE[1]} buttons=1"),
            "One 1024x512 PCX choice was not delivered")
    c1.need(run1.has_input(f"mouse {SNAPSHOT_CANCEL[0]},{SNAPSHOT_CANCEL[1]} buttons=1"),
            "Snapshot Cancel click was not delivered")
    names1 = ("sim", "dialog", "after1", "after2", "sim2", "dialog2", "cancelled")
    f1 = {n: run1.snap(n) for n in names1}
    c1.need(all(f is not None for f in f1.values()),
            "missing snapshot in in-game Snapshot flow: " +
            ", ".join(n for n, f in f1.items() if f is None))
    if all(f is not None for f in f1.values()):
        pairs = [
            ("sim", "dialog", 5000, "Planet Snapshot dialog"),
            ("dialog", "after1", 5000, "snapshot dialog close"),
            ("after1", "after2", 100, "simulation after snapshot"),
            ("after2", "sim2", 100, "simulation before second dialog"),
            ("sim2", "dialog2", 5000, "second Planet Snapshot dialog"),
            ("dialog2", "cancelled", 5000, "Snapshot Cancel close"),
        ]
        for a, b, minimum, label in pairs:
            d = diff_pixels(f1[a], f1[b], (0, 60, 640, 350))
            c1.note(f"{label}: diff {d}")
            c1.need(d > minimum, f"{label} had no expected visible effect (diff {d})")
    pcx_path = run1.run_dir / "snap1.pcx"
    c1.need(pcx_path.is_file(), "One 1024x512 PCX snapshot did not create snap1.pcx")
    if pcx_path.is_file():
        info = decode_pcx(pcx_path, full_pixels=True)
        c1.need(info is not None, "snap1.pcx is not a valid PCX stream")
        if info:
            c1.note(
                f"snap1.pcx: {info['size']} bytes, {info['w']}x{info['h']}, "
                f"planes={info['planes']} bpl={info['bpl']} "
                f"complete={info['complete']} colours={len(info['colors'])}"
            )
            c1.need((info["w"], info["h"]) == (1024, 512),
                    f"snap1.pcx has wrong dimensions {info['w']}x{info['h']}")
            c1.need((info["xmin"], info["ymin"], info["xmax"], info["ymax"]) ==
                    (0, 0, 1023, 511), "snap1.pcx has wrong PCX window/origin")
            c1.need(info["planes"] == 4 and info["bpl"] == 128,
                    f"snap1.pcx not 4-plane 1024px EGA (planes {info['planes']}, bpl {info['bpl']})")
            c1.need(info["palette_info"] == 0 and info["header_palette_nonzero"],
                    "snap1.pcx missing 16-colour PCX header palette")
            c1.need(info["complete"] and info["size"] > 100000,
                    f"snap1.pcx incomplete/too small (size {info['size']}, data {info['data_len']}/{info['expected']})")
            c1.need(info["nonzero"] > 10000,
                    f"snap1.pcx decoded image is mostly blank ({info['nonzero']} nonzero bytes)")
            c1.need(len(info["colors"]) >= 4,
                    f"snap1.pcx uses too few colours ({info['colors']})")
        c1.need(bool(re.search(r"\[DOS\] create '[^']*snap1\.pcx' -> ok",
                               run1.text, re.I)),
                "snap1.pcx creation was not logged")
    c1.need(sorted(p.name for p in run1.run_dir.glob("*.pcx")) == ["snap1.pcx"],
            "snapshot one-file flow produced unexpected PCX files: " +
            str(sorted(p.name for p in run1.run_dir.glob("*.pcx"))))
    c1.note(f"snapshot one run: {run1.run_dir / 'run.log'}")
    merged.failures.extend(c1.failures)
    merged.notes.extend(c1.notes)

    # Phase 2: no-game, four 512x256 quadrant PCXs.
    name2 = "snapshot_four"
    keys2 = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
    mouse2 = ["0:600:340:0"]
    mouse2.extend(drag_events(3600, 10, 8, *FILE_SNAPSHOT))
    mouse2.extend(click_events(5200, *SNAPSHOT_FOUR))
    snaps2 = snaps_script([
        (3200, "base"),
        (4600, "dialog"),
        (7000, "after"),
        (8600, "after2"),
    ])
    run2 = run_scenario(name2, keys2, mouse_script(mouse2), snaps2, 11,
                        args.exe, args.game_dir)
    c2 = Checker("snapshot/four", verbose)
    common_boot_checks(c2, run2)
    c2.need(run2.has_input("mouse 50,97 buttons=1"),
            "no-game File -> Snapshot drag was not delivered")
    c2.need(run2.has_input(f"mouse {SNAPSHOT_FOUR[0]},{SNAPSHOT_FOUR[1]} buttons=1"),
            "Four 512x256 PCX choice was not delivered")
    f2 = {n: run2.snap(n) for n in ("base", "dialog", "after", "after2")}
    c2.need(all(f is not None for f in f2.values()),
            "missing snapshot in no-game Snapshot flow")
    if all(f is not None for f in f2.values()):
        d_dlg = diff_pixels(f2["base"], f2["dialog"], (0, 60, 640, 350))
        d_ret = diff_pixels(f2["dialog"], f2["after"], (0, 60, 640, 350))
        c2.need(d_dlg > 5000, f"no-game Snapshot dialog did not appear (diff {d_dlg})")
        c2.need(d_ret > 5000, f"no-game Snapshot dialog did not close (diff {d_ret})")
        c2.note(f"no-game snapshot dialog diff {d_dlg}; close diff {d_ret}")
    expected_quadrants = {
        "snap1a.pcx": (0, 0, 511, 255),
        "snap1b.pcx": (512, 0, 1023, 255),
        "snap1c.pcx": (0, 256, 511, 511),
        "snap1d.pcx": (512, 256, 1023, 511),
    }
    total_size = 0
    for fname, origin in expected_quadrants.items():
        p = run2.run_dir / fname
        c2.need(p.is_file(), f"four-file Snapshot did not create {fname}")
        if not p.is_file():
            continue
        total_size += p.stat().st_size
        info = decode_pcx(p, full_pixels=True)
        c2.need(info is not None, f"{fname} is not a valid PCX stream")
        if not info:
            continue
        c2.note(
            f"{fname}: {info['size']} bytes origin=({info['xmin']},{info['ymin']}) "
            f"planes={info['planes']} bpl={info['bpl']} complete={info['complete']} "
            f"colours={len(info['colors'])}"
        )
        c2.need((info["w"], info["h"]) == (512, 256),
                f"{fname} wrong dimensions {info['w']}x{info['h']}")
        c2.need((info["xmin"], info["ymin"], info["xmax"], info["ymax"]) == origin,
                f"{fname} wrong quadrant origin/window {(info['xmin'], info['ymin'], info['xmax'], info['ymax'])}")
        c2.need(info["planes"] == 4 and info["bpl"] == 64,
                f"{fname} not 4-plane 512px EGA (planes {info['planes']}, bpl {info['bpl']})")
        c2.need(info["palette_info"] == 0 and info["header_palette_nonzero"],
                f"{fname} missing 16-colour PCX header palette")
        c2.need(info["complete"] and info["size"] > 5000,
                f"{fname} incomplete/too small (size {info['size']}, data {info['data_len']}/{info['expected']})")
        c2.need(info["nonzero"] > 100 and len(info["colors"]) >= 2,
                f"{fname} decoded image is blank/too sparse (nonzero {info['nonzero']}, colours {info['colors']})")
        c2.need(bool(re.search(rf"\[DOS\] create '[^']*{re.escape(fname)}' -> ok",
                               run2.text, re.I)),
                f"{fname} creation was not logged")
    c2.note(f"four snapshot files total {total_size} bytes")
    c2.need(total_size > 50000,
            f"four snapshot files total too small ({total_size} bytes)")
    c2.need(sorted(p.name for p in run2.run_dir.glob("*.pcx")) ==
            sorted(expected_quadrants),
            "four-file Snapshot produced unexpected PCX set: " +
            str(sorted(p.name for p in run2.run_dir.glob("*.pcx"))))
    c2.note(f"snapshot four run: {run2.run_dir / 'run.log'}")
    merged.failures.extend(c2.failures)
    merged.notes.extend(c2.notes)
    return merged, run1


def scenario_in_game_controls(args, verbose):
    """Click every left-panel data/climate button and tool icon in a running
    random world; the cursor is parked away from the panel before each
    snapshot so persistent active-state/palette changes are measurable even
    while the simulation animates."""
    name = "in_game_controls"
    keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
    mouse = ["0:600:340:0"]
    mouse.extend(drag_events(3600, 10, 8, *FILE_NEW_PLANET))
    mouse.extend(click_events(5500, *DLG_CONTINUE))
    mouse.extend(click_events(6300, *NEW_PLANET_EASY))
    mouse.extend(click_events(7100, *NEW_PLANET_RANDOM))
    mouse.extend(click_events(8400, *NEW_PLANET_GEOLOGIC))
    mouse.extend(click_events(9300, *NEW_PLANET_BEGIN))
    mouse.extend(click_events(10900, *NEW_PLANET_INTRO_DISMISS))
    # Pause the simulation after the world starts (Speed -> Pause); without
    # this the random world advances hundreds of millions of years during the
    # control sweep and can pop up evolution notices mid-sequence.
    mouse.extend(drag_events(12300, 375, 8, *SPEED_PAUSE))
    actions = (
        [("data_" + n, x, y) for (n, x, y) in DATA_LAYER_BUTTONS]
        + [("clim_" + n, x, y) for (n, x, y) in CLIMATE_BUTTONS]
        + [("tool_" + n, x, y) for (n, x, y) in TOOL_ICONS]
    )
    snaps = [(14000, "base"), (15000, "base2")]
    t = 15700
    spacing = 850
    for idx, (label, x, y) in enumerate(actions, 1):
        mouse.extend(click_events(t, x, y))
        mouse.append(f"{t + 300}:600:340:0")  # park cursor away from panel
        snaps.append((t + 680, f"a{idx:02d}"))
        t += spacing
    run = run_scenario(name, keys, mouse_script(mouse), snaps_script(snaps),
                       int(t / 1000) + 2, args.exe, args.game_dir)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    c.need(run.has_input(f"mouse {SPEED_PAUSE[0]},{SPEED_PAUSE[1]} buttons=1"),
           "Speed -> Pause selection was not delivered")
    base = run.snap("base")
    base2 = run.snap("base2")
    c.need(base is not None and base2 is not None,
           "missing in-game controls base snapshots")
    if base is not None and base2 is not None:
        d_pause = diff_pixels(base, base2, (0, 60, 640, 350))
        c.note(f"paused simulation idle diff {d_pause}")
        c.need(d_pause == 0,
               f"simulation did not stay paused while idle (diff {d_pause})")
    prev = base
    # Calibrated in-game semantics on a random world: every control changes
    # its left-panel active/palette state; Oceans and Heat/Rainfall/Winds
    # redraw the map/window content, and tool clicks open/close tool palettes
    # or select a brush icon.  Biomes/Cities/Life/Events/SeaFlow/SeaHeat/Magma
    # only toggle their button state in this state (no immediate map redraw),
    # so require the left-panel change for all controls and a large redraw for
    # the controls with calibrated map/palette effects, rather than trusting
    # simulation animation deltas.
    map_redraw_min = {
        "data_oceans": 5000,
        "clim_heat": 1500,
        "clim_rainfall": 1500,
        "clim_winds": 1500,
        "tool_tool1": 1500,
        "tool_tool2": 1500,
        "tool_tool3": 1500,
        "tool_tool4": 1500,
        "tool_tool5": 1500,
        "tool_tool6": 1500,
    }
    left_hashes = []
    if base is not None:
        left_hashes.append(base.region_hash((0, 43, 90, 290)))
    for idx, (label, x, y) in enumerate(actions, 1):
        cur = run.snap(f"a{idx:02d}")
        if prev is None or cur is None:
            c.need(False, f"missing snapshot for in-game control {label}")
            prev = cur
            continue
        d = diff_pixels(prev, cur, (0, 60, 640, 350))
        left = diff_pixels(prev, cur, (0, 43, 90, 290))
        mapd = diff_pixels(prev, cur, (90, 60, 640, 350))
        left_hashes.append(cur.region_hash((0, 43, 90, 290)))
        tag = ""
        if label not in map_redraw_min:
            tag = " (active-state toggle)"
        c.note(f"{label:16s} ({x:2d},{y:3d}) body={d:6d} left={left:5d} map={mapd:6d}{tag}")
        c.need(run.has_input(f"mouse {x},{y} buttons=1"),
               f"mouse click on in-game control {label} not delivered")
        c.need(left > 300,
               f"in-game control {label} did not change left-panel state (left diff {left})")
        if label in map_redraw_min:
            c.need(d > map_redraw_min[label],
                   f"in-game control {label} did not redraw map/UI (diff {d}, expected > {map_redraw_min[label]})")
        prev = cur
    c.need(len(set(left_hashes)) >= 12,
           f"in-game controls did not produce enough distinct left-panel states ({len(set(left_hashes))}/18)")
    return c, run


def scenario_model_views(args, verbose):
    """Open each of the four Models-menu diagrams on a paused random world.
    The Civilization model also exercises selecting energy investment and
    allocation rows and verifies the highlighted row changes."""
    def run_one(item):
        label, x, y = item
        name = f"model_views_{label}"
        keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
        mouse = new_world_flow_mouse()
        mouse.extend(slow_drag_events(13500, *MODELS_TITLE, x, y))
        mouse.append("14400:600:340:0")
        snaps = [(13200, "base"), (15000, "model"), (16500, "model2")]
        seconds = 18
        if label == "civilization":
            t = 17300
            for clabel, cx, cy in MODEL_ENERGY_CLICKS:
                mouse.extend(slow_click_events(t, cx, cy))
                mouse.append(f"{t + 500}:600:340:0")
                snaps.append((t + 1100, clabel))
                t += 1600
            seconds = int(t / 1000) + 2
        run = run_scenario(name, keys, mouse_script(mouse), snaps_script(snaps),
                           seconds, args.exe, args.game_dir)
        c = Checker(name, verbose)
        common_boot_checks(c, run)
        c.need(run.has_input(f"mouse {x},{y} buttons=1"),
               f"Models -> {label} selection not delivered")
        frames = {n: run.snap(n) for n in ("base", "model", "model2")}
        c.need(all(f is not None for f in frames.values()),
               f"{label}: missing model snapshots")
        if all(f is not None for f in frames.values()):
            d = diff_pixels(frames["base"], frames["model"], (0, 60, 640, 350))
            d_hold = diff_pixels(frames["model"], frames["model2"], (0, 60, 640, 350))
            c.note(f"{label:13s} model window diff={d:6d} stable_diff={d_hold}")
            c.need(d > 5000, f"{label} model window did not open (diff {d})")
            c.need(d_hold < 300, f"{label} model window not stable while paused (diff {d_hold})")
            if label == "civilization":
                prev = frames["model"]
                hashes = []
                for clabel, cx, cy in MODEL_ENERGY_CLICKS:
                    cur = run.snap(clabel)
                    c.need(run.has_input(f"mouse {cx},{cy} buttons=1"),
                           f"Civilization model click {clabel} not delivered")
                    if cur is None:
                        c.need(False, f"missing Civilization model snapshot {clabel}")
                        prev = cur
                        continue
                    d_win = diff_pixels(prev, cur, (285, 60, 600, 215))
                    hs = cur.region_hash((285, 60, 600, 215))
                    hashes.append(hs)
                    c.note(f"  energy row {clabel:11s} ({cx},{cy}) diff={d_win:5d} hash={hs[:10]}")
                    c.need(d_win > 300,
                           f"Civilization model click {clabel} did not change window (diff {d_win})")
                    prev = cur
                c.need(len(set(hashes)) == len(MODEL_ENERGY_CLICKS),
                       f"Civilization model energy-row states not distinct ({len(set(hashes))}/{len(MODEL_ENERGY_CLICKS)})")
        return label, c, run, frames.get("model")

    jobs = max(1, getattr(args, "jobs", 1))
    workers = min(len(MODEL_ITEMS), jobs)
    if workers > 1:
        with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as pool:
            results = list(pool.map(run_one, MODEL_ITEMS))
    else:
        results = [run_one(item) for item in MODEL_ITEMS]
    merged = Checker("model_views", verbose)
    model_hashes = []
    last_run = None
    for label, c, run, model_frame in results:
        merged.failures.extend(f"{label}: {f}" for f in c.failures)
        merged.notes.extend(f"{label}: {n}" for n in c.notes)
        if model_frame is not None:
            model_hashes.append(model_frame.region_hash((288, 52, 600, 220)))
        last_run = run
    merged.need(len(set(model_hashes)) == len(MODEL_ITEMS),
                f"model diagrams not all distinct ({len(set(model_hashes))}/{len(MODEL_ITEMS)})")
    return merged, last_run


def scenario_window_views(args, verbose):
    """Open and close the Windows-menu Gaia/Report/Tutorial/Glossary windows
    on a paused world, checking each window opens, is distinct, and closes
    back to the paused simulation."""
    name = "window_views"
    keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
    mouse = new_world_flow_mouse()
    snaps = [(13200, "base")]
    t = 14000
    spacing = 4200
    for label, ix, iy, (cx, cy) in WINDOW_VIEW_ITEMS:
        mouse.extend(slow_drag_events(t, *WINDOWS_TITLE, ix, iy))
        mouse.append(f"{t + 900}:600:340:0")
        snaps.append((t + 1500, label))
        mouse.extend(slow_click_events(t + 2300, cx, cy))
        mouse.append(f"{t + 2700}:600:340:0")
        snaps.append((t + 3400, label + "_closed"))
        t += spacing
    run = run_scenario(name, keys, mouse_script(mouse), snaps_script(snaps),
                       int(t / 1000) + 2, args.exe, args.game_dir)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    base = run.snap("base")
    c.need(base is not None, "missing window_views base snapshot")
    open_hashes = []
    for label, ix, iy, (cx, cy) in WINDOW_VIEW_ITEMS:
        c.need(run.has_input(f"mouse {ix},{iy} buttons=1"),
               f"Windows -> {label} selection not delivered")
        c.need(run.has_input(f"mouse {cx},{cy} buttons=1"),
               f"window {label} close click not delivered")
        opened = run.snap(label)
        closed = run.snap(label + "_closed")
        if base is None or opened is None or closed is None:
            c.need(False, f"missing snapshots for Windows window {label}")
            continue
        d_open = diff_pixels(base, opened, (0, 60, 640, 350))
        d_close = diff_pixels(opened, closed, (0, 60, 640, 350))
        d_base = diff_pixels(base, closed, (0, 60, 640, 350))
        hs = opened.region_hash((0, 60, 640, 350))
        open_hashes.append(hs)
        c.note(f"{label:8s} open_diff={d_open:6d} close_diff={d_close:6d} "
               f"closed_vs_base={d_base:5d} hash={hs[:10]}")
        c.need(d_open > 5000, f"Windows window {label} did not open (diff {d_open})")
        c.need(d_close > 5000, f"Windows window {label} did not close (diff {d_close})")
        c.need(d_base < 4000,
               f"Windows window {label} close did not return to paused screen (diff {d_base})")
    c.need(len(set(open_hashes)) == len(WINDOW_VIEW_ITEMS),
           f"Windows-menu views not all distinct ({len(set(open_hashes))}/{len(WINDOW_VIEW_ITEMS)})")
    return c, run


def scenario_history_graph(args, verbose):
    """Open the History window and toggle all 15 graph category buttons,
    verifying each click is delivered and redraws the window, then close it."""
    name = "history_graph"
    keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
    mouse = new_world_flow_mouse()
    mouse.extend(slow_drag_events(14000, *WINDOWS_TITLE, *HISTORY_ITEM))
    mouse.append("14900:600:340:0")
    snaps = [(13200, "base"), (15600, "history")]
    t = 16400
    for label, x, y in HISTORY_CATEGORIES:
        mouse.extend(slow_click_events(t, x, y))
        mouse.append(f"{t + 450}:600:340:0")
        snaps.append((t + 1000, label))
        t += 1120
    mouse.extend(slow_click_events(t + 200, *HISTORY_CLOSE))
    mouse.append(f"{t + 650}:600:340:0")
    snaps.append((t + 1400, "closed"))
    run = run_scenario(name, keys, mouse_script(mouse), snaps_script(snaps),
                       int((t + 1400) / 1000) + 2, args.exe, args.game_dir)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    c.need(run.has_input(f"mouse {HISTORY_ITEM[0]},{HISTORY_ITEM[1]} buttons=1"),
           "Windows -> History selection not delivered")
    base = run.snap("base")
    hist = run.snap("history")
    closed = run.snap("closed")
    c.need(base is not None and hist is not None and closed is not None,
           "missing History graph snapshots")
    if base is not None and hist is not None:
        d_hist = diff_pixels(base, hist, (0, 60, 640, 350))
        c.note(f"History window diff {d_hist}")
        c.need(d_hist > 5000, f"History window did not open (diff {d_hist})")
    prev = hist
    hashes = []
    for label, x, y in HISTORY_CATEGORIES:
        cur = run.snap(label)
        c.need(run.has_input(f"mouse {x},{y} buttons=1"),
               f"History category {label} click ({x},{y}) not delivered")
        if prev is None or cur is None:
            c.need(False, f"missing History snapshot for {label}")
            prev = cur
            continue
        d_win = diff_pixels(prev, cur, (160, 60, 470, 290))
        hs = cur.region_hash((160, 60, 470, 290))
        hashes.append(hs)
        c.note(f"history {label:11s} ({x},{y}) graph_diff={d_win:5d} hash={hs[:10]}")
        c.need(d_win > 200,
               f"History category {label} did not redraw graph/buttons (diff {d_win})")
        prev = cur
    c.need(len(set(hashes)) >= 12,
           f"History graph states not distinct enough ({len(set(hashes))}/15)")
    c.need(run.has_input(f"mouse {HISTORY_CLOSE[0]},{HISTORY_CLOSE[1]} buttons=1"),
           "History close click not delivered")
    if hist is not None and closed is not None:
        d_close = diff_pixels(hist, closed, (0, 60, 640, 350))
        d_base = diff_pixels(base, closed, (0, 60, 640, 350)) if base else 999999
        c.note(f"History close diff {d_close}; closed vs base diff {d_base}")
        c.need(d_close > 5000, f"History window did not close (diff {d_close})")
        c.need(d_base < 4000, f"History close did not return to paused screen (diff {d_base})")
    return c, run


def scenario_graph_views(args, verbose):
    """Open each of the Graphs-menu Biomes/Life-Forms/Technology ratio graph
    windows in fresh paused worlds and check each renders a distinct stable
    window."""
    def run_one(item):
        label, x, y = item
        name = f"graph_views_{label}"
        keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
        mouse = new_world_flow_mouse()
        mouse.extend(slow_drag_events(13500, *GRAPHS_TITLE, x, y))
        mouse.append("14400:600:340:0")
        snaps = [(13200, "base"), (15000, "graph"), (16500, "graph2")]
        run = run_scenario(name, keys, mouse_script(mouse), snaps_script(snaps),
                           18, args.exe, args.game_dir)
        c = Checker(name, verbose)
        common_boot_checks(c, run)
        c.need(run.has_input(f"mouse {x},{y} buttons=1"),
               f"Graphs -> {label} selection not delivered")
        frames = {n: run.snap(n) for n in ("base", "graph", "graph2")}
        c.need(all(f is not None for f in frames.values()),
               f"{label}: missing graph snapshots")
        if all(f is not None for f in frames.values()):
            d = diff_pixels(frames["base"], frames["graph"], (0, 60, 640, 350))
            d_hold = diff_pixels(frames["graph"], frames["graph2"], (0, 60, 640, 350))
            c.note(f"{label:11s} graph window diff={d:6d} stable_diff={d_hold}")
            c.need(d > 5000, f"Graphs window {label} did not open (diff {d})")
            c.need(d_hold < 300,
                   f"Graphs window {label} not stable while paused (diff {d_hold})")
        return label, c, run, frames.get("graph")

    jobs = max(1, getattr(args, "jobs", 1))
    workers = min(len(GRAPH_ITEMS), jobs)
    if workers > 1:
        with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as pool:
            results = list(pool.map(run_one, GRAPH_ITEMS))
    else:
        results = [run_one(item) for item in GRAPH_ITEMS]
    merged = Checker("graph_views", verbose)
    hashes = []
    last_run = None
    for label, c, run, graph_frame in results:
        merged.failures.extend(f"{label}: {f}" for f in c.failures)
        merged.notes.extend(f"{label}: {n}" for n in c.notes)
        if graph_frame is not None:
            hashes.append(graph_frame.region_hash((100, 95, 500, 260)))
        last_run = run
    merged.need(len(set(hashes)) == len(GRAPH_ITEMS),
                f"ratio graph windows not all distinct ({len(set(hashes))}/{len(GRAPH_ITEMS)})")
    return merged, last_run


def scenario_options_toggles(args, verbose):
    """Toggle the five checked Options-menu items, verifying the menu check
    arrows change one at a time; toggle Compress Edit Screen; then Save Options
    & Windows and verify the guest writes simearth.win in the cwd (never the
    original game dir)."""
    name = "options_toggles"
    game_cfg = Path(args.game_dir) / "SIMEARTH.WIN"
    before_cfg = game_cfg.read_bytes() if game_cfg.is_file() else None
    keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
    mouse = new_world_flow_mouse()
    snaps = [(13200, "base")]
    mouse += [f"{14500}:{OPTIONS_TITLE[0]}:{OPTIONS_TITLE[1]}:0",
              f"{14600}:{OPTIONS_TITLE[0]}:{OPTIONS_TITLE[1]}:1"]
    snaps.append((15300, "menu_init"))
    mouse += [f"{15700}:{OPTIONS_TITLE[0]}:{OPTIONS_TITLE[1]}:0",
              "16000:600:340:0"]
    t = 16300
    for label, ix, iy in OPTIONS_TOGGLE_ITEMS:
        mouse.extend(slow_drag_events(t, *OPTIONS_TITLE, ix, iy))
        mouse.append(f"{t + 900}:600:340:0")
        mouse += [f"{t + 1500}:{OPTIONS_TITLE[0]}:{OPTIONS_TITLE[1]}:0",
                  f"{t + 1600}:{OPTIONS_TITLE[0]}:{OPTIONS_TITLE[1]}:1"]
        snaps.append((t + 2300, "menu_" + label))
        mouse += [f"{t + 2500}:{OPTIONS_TITLE[0]}:{OPTIONS_TITLE[1]}:0",
                  f"{t + 2800}:600:340:0"]
        t += 3000
    mouse.extend(slow_drag_events(t, *OPTIONS_TITLE, *OPTIONS_COMPRESS))
    mouse.append(f"{t + 900}:600:340:0")
    snaps.append((t + 1700, "compressed"))
    t2 = t + 2000
    mouse.extend(slow_drag_events(t2, *OPTIONS_TITLE, *OPTIONS_SAVE))
    mouse.append(f"{t2 + 900}:600:340:0")
    snaps.append((t2 + 1700, "saved"))
    seconds = int((t2 + 1700) / 1000) + 2
    run = run_scenario(name, keys, mouse_script(mouse), snaps_script(snaps),
                       seconds, args.exe, args.game_dir)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    base = run.snap("base")
    init = run.snap("menu_init")
    c.need(base is not None and init is not None, "missing Options menu snapshots")
    if base is not None and init is not None:
        d_init = diff_pixels(base, init, (0, 60, 640, 350))
        c.note(f"Options menu open diff {d_init}")
        c.need(d_init > 5000, f"Options menu did not open (diff {d_init})")
    def arrow_count(frame, label):
        # The Options dropdown has a bright cyan fill; checked items draw a
        # dark-blue (0,0,170) right-pointing arrow glyph (29 px) at x=224..230
        # and unchecked items leave only cyan background (0 px).
        y = OPTIONS_TOGGLE_ARROW_Y[label]
        x0, y0, x1, y1 = clamp_box((224, y - 5, 231, y + 6),
                                   frame.w, frame.h)
        count = 0
        for yy in range(y0, y1):
            row = frame.rows[yy]
            for xx in range(x0, x1):
                i = xx * 3
                r, g, b = row[i], row[i + 1], row[i + 2]
                if r < 80 and g < 80 and 110 < b < 220:
                    count += 1
        return count
    if init is not None:
        for label, _, _ in OPTIONS_TOGGLE_ITEMS:
            n = arrow_count(init, label)
            c.need(n >= 20,
                   f"Options checkbox {label} not initially checked (arrow px {n})")
    toggled = []
    for label, ix, iy in OPTIONS_TOGGLE_ITEMS:
        toggled.append(label)
        c.need(run.has_input(f"mouse {ix},{iy} buttons=1"),
               f"Options item {label} click not delivered")
        menu_f = run.snap("menu_" + label)
        c.need(menu_f is not None, f"missing Options menu snapshot after {label}")
        if menu_f is None:
            continue
        counts = {l: arrow_count(menu_f, l) for l, _, _ in OPTIONS_TOGGLE_ITEMS}
        c.note(f"after toggling {label:17s} arrows: " +
               " ".join(f"{l}={counts[l]}" for l, _, _ in OPTIONS_TOGGLE_ITEMS))
        for l in toggled:
            c.need(counts[l] < 8,
                   f"Options checkbox {l} did not turn off after {label} (arrow px {counts[l]})")
        for l, _, _ in OPTIONS_TOGGLE_ITEMS:
            if l not in toggled:
                c.need(counts[l] >= 20,
                       f"Options checkbox {l} changed unexpectedly (arrow px {counts[l]})")
    comp = run.snap("compressed")
    saved = run.snap("saved")
    c.need(comp is not None and saved is not None,
           "missing Compress/Save Options snapshots")
    if base is not None and comp is not None:
        d_comp = diff_pixels(base, comp, (0, 60, 640, 350))
        c.note(f"Compress Edit Screen diff {d_comp}")
        c.need(d_comp > 800,
               f"Compress Edit Screen did not change the screen (diff {d_comp})")
    c.need(run.has_input(f"mouse {OPTIONS_SAVE[0]},{OPTIONS_SAVE[1]} buttons=1"),
           "Save Options & Windows click not delivered")
    win_path = run.run_dir / "simearth.win"
    win_size = win_path.stat().st_size if win_path.is_file() else -1
    c.note(f"cwd simearth.win: {win_size} bytes")
    c.need(win_size > 400,
           f"Save Options & Windows did not create complete cwd simearth.win (size {win_size})")
    c.need(bool(re.search(r"\[DOS\] create 'simearth\.win' -> ok", run.text)),
           "cwd simearth.win creation was not logged")
    if before_cfg is not None:
        after_cfg = game_cfg.read_bytes() if game_cfg.is_file() else None
        c.need(after_cfg == before_cfg,
               "Save Options & Windows modified the game-dir SIMEARTH.WIN")
    return c, run


def scenario_speed_dates(args, verbose):
    """Exercise Speed menu Slow/Pause/Moderate/Fast and Relative/Absolute
    Date.  Slow/Moderate/Fast must advance the simulation, Pause must freeze
    it, and Relative/Absolute date must change the clock text once the
    simulation ticks.  This longer-running path exercises promoted sim
    helper 03F10."""
    name = "speed_dates"
    keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
    mouse = new_world_flow_mouse()
    snaps = [(13200, "base")]

    def select_speed(item, t):
        ix, iy = SPEED_ITEMS[item]
        mouse.extend(slow_drag_events(t, *SPEED_TITLE, ix, iy))
        mouse.append(f"{t + 1000}:600:340:0")

    select_speed("relative", 13600)
    select_speed("slow", 15000)
    snaps += [(16600, "slow1"), (17900, "slow2")]
    select_speed("pause", 18500)
    snaps += [(20000, "paused1"), (21300, "paused2")]
    select_speed("absolute", 21900)
    select_speed("moderate", 23200)
    snaps += [(24800, "moderate1"), (26100, "moderate2")]
    select_speed("pause", 26700)
    snaps += [(28200, "paused_b1"), (29500, "paused_b2")]
    select_speed("fast", 30100)
    snaps += [(31700, "fast1"), (33000, "fast2")]
    run = run_scenario(name, keys, mouse_script(mouse), snaps_script(snaps),
                       35, args.exe, args.game_dir)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    for item in ("relative", "slow", "pause", "absolute", "moderate", "fast"):
        ix, iy = SPEED_ITEMS[item]
        c.need(run.has_input(f"mouse {ix},{iy} buttons=1"),
               f"Speed -> {item} selection not delivered")
    c.need(run.text.count("mouse 400,70 buttons=1") >= 2,
           "second Speed -> Pause selection not delivered")
    names = ["base", "slow1", "slow2", "paused1", "paused2",
             "moderate1", "moderate2", "paused_b1", "paused_b2",
             "fast1", "fast2"]
    frames = {n: run.snap(n) for n in names}
    c.need(all(f is not None for f in frames.values()),
           "missing speed/date snapshot: " +
           ", ".join(n for n, f in frames.items() if f is None))
    if all(f is not None for f in frames.values()):
        title_box = (90, 32, 415, 52)
        d_title_rel = diff_pixels(frames["base"], frames["slow1"], title_box)
        d_slow_start = diff_pixels(frames["base"], frames["slow1"], (0, 60, 640, 350))
        d_paused = diff_pixels(frames["paused1"], frames["paused2"], (0, 60, 640, 350))
        d_mod = diff_pixels(frames["moderate1"], frames["moderate2"], (0, 60, 640, 350))
        d_title_abs = diff_pixels(frames["slow1"], frames["moderate1"], title_box)
        d_paused_b = diff_pixels(frames["paused_b1"], frames["paused_b2"], (0, 60, 640, 350))
        d_fast = diff_pixels(frames["fast1"], frames["fast2"], (0, 60, 640, 350))
        c.note(f"Absolute->Relative clock text diff {d_title_rel}")
        c.note(f"Slow resume/update diff {d_slow_start}; paused idle diff {d_paused}")
        c.note(f"Moderate advance diff {d_mod}; Relative->Absolute clock text diff {d_title_abs}")
        c.note(f"second pause idle diff {d_paused_b}; Fast advance diff {d_fast}")
        c.need(d_title_rel > 200,
               f"Relative Date did not change the clock display (diff {d_title_rel})")
        # Slow advances on a slower cadence (ticks observed ~2-3 s apart), so
        # assert the resumed update/redraw rather than a fixed 1.3 s delta.
        c.need(d_slow_start > 5000,
               f"Slow selection did not resume/update the simulation (diff {d_slow_start})")
        c.need(d_paused == 0,
               f"simulation did not stay paused while idle (diff {d_paused})")
        c.need(d_mod > 2000, f"Moderate simulation did not advance (diff {d_mod})")
        c.need(d_title_abs > 200,
               f"Absolute Date did not restore the clock display (diff {d_title_abs})")
        c.need(d_paused_b == 0,
               f"simulation did not pause after Moderate (diff {d_paused_b})")
        c.need(d_fast > 2000, f"Fast simulation did not advance (diff {d_fast})")
    return c, run


def scenario_tool_palettes(args, verbose):
    """Open the terrain and disaster left-tool palettes on fresh paused
    worlds, select every palette entry, and verify the palette closes and the
    selected-tool preview changes each time.  The disaster subrun also opens
    the Earthquake direction submenu and selects North."""
    merged = Checker("tool_palettes", verbose)

    def run_palette(kind):
        if kind == "terrain":
            name = "tool_palettes_terrain"
            icon = TOOL_TERRAIN_ICON
            rows = TERRAIN_PALETTE_ROWS
            direct = rows
        else:
            name = "tool_palettes_disaster"
            icon = TOOL_DISASTER_ICON
            rows = DISASTER_PALETTE_ROWS
            direct = [r for r in rows if r[0] != "earthquake"]
        keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
        mouse = new_world_flow_mouse()
        snaps = [(13200, "base")]
        mouse.extend(slow_click_events(14000, *icon))
        mouse.append("14400:600:340:0")
        mouse.extend(slow_click_events(14900, *icon))
        mouse.append("15400:600:340:0")
        snaps.append((15900, "palette"))
        t = 16600
        for idx, (label, x, y) in enumerate(direct):
            mouse.extend(slow_click_events(t, x, y))
            mouse.append(f"{t + 450}:600:340:0")
            snaps.append((t + 1000, label))
            if idx < len(direct) - 1:
                mouse.extend(slow_click_events(t + 1200, *icon))
                mouse.append(f"{t + 1650}:600:340:0")
                snaps.append((t + 2150, label + "_reopen"))
            t += 2300
        if kind == "disaster":
            mouse.extend(slow_click_events(t, *icon))
            mouse.append(f"{t + 450}:600:340:0")
            snaps.append((t + 1000, "palette2"))
            t2 = t + 1200
            qx, qy = next((x, y) for l, x, y in rows if l == "earthquake")
            mouse.extend(slow_click_events(t2, qx, qy))
            mouse.append(f"{t2 + 450}:600:340:0")
            snaps.append((t2 + 1000, "earthquake_submenu"))
            t3 = t2 + 1200
            mouse.extend(slow_click_events(t3, *DISASTER_NORTH))
            mouse.append(f"{t3 + 450}:600:340:0")
            snaps.append((t3 + 1000, "earthquake_north"))
            seconds = int((t3 + 1000) / 1000) + 2
        else:
            seconds = int(t / 1000) + 2
        run = run_scenario(name, keys, mouse_script(mouse), snaps_script(snaps),
                           seconds, args.exe, args.game_dir)
        c = Checker(name, verbose)
        common_boot_checks(c, run)
        base = run.snap("base")
        palette = run.snap("palette")
        c.need(base is not None and palette is not None,
               f"{kind}: missing base/palette snapshots")
        if base is not None and palette is not None:
            d_pal = diff_pixels(base, palette, (0, 60, 640, 350))
            c.note(f"{kind} palette open diff {d_pal}")
            c.need(d_pal > 5000,
                   f"{kind} palette did not open (diff {d_pal})")
        c.need(run.text.count(f"mouse {icon[0]},{icon[1]} buttons=1") >= 2,
               f"{kind} tool icon clicks were not delivered")
        prev = palette
        first = True
        sel_hashes = []
        for idx, (label, x, y) in enumerate(direct):
            c.need(run.has_input(f"mouse {x},{y} buttons=1"),
                   f"{kind} palette item {label} click not delivered")
            cur = run.snap(label)
            if cur is None:
                c.need(False, f"{kind}: missing selected snapshot {label}")
                prev = cur
                continue
            if first:
                d_sel = diff_pixels(palette, cur, (0, 60, 640, 350))
                c.note(f"{kind} select {label:11s} palette-close diff {d_sel}")
                c.need(d_sel > 2000,
                       f"{kind} palette did not close after selecting {label} (diff {d_sel})")
                first = False
            else:
                left_d = diff_pixels(prev, cur, (0, 35, 90, 145))
                c.note(f"{kind} select {label:11s} preview diff {left_d}")
                c.need(left_d > 40,
                       f"{kind} selection {label} did not change tool preview (diff {left_d})")
                if idx < len(direct) - 1:
                    reopen = run.snap(label + "_reopen")
                    c.need(reopen is not None, f"{kind}: missing reopen snapshot for {label}")
                    if reopen is not None:
                        d_open = diff_pixels(prev, reopen, (0, 60, 640, 350))
                        d_close = diff_pixels(reopen, cur, (0, 60, 640, 350))
                        c.note(f"{kind} {label:11s} reopen diff {d_open}; next close diff {d_close}")
                        c.need(d_open > 2000,
                               f"{kind} palette did not reopen after {label} (diff {d_open})")
                        c.need(d_close > 2000,
                               f"{kind} palette did not close on {label} (diff {d_close})")
            sel_hashes.append(cur.region_hash((0, 35, 90, 145)))
            prev = cur
        c.need(len(set(sel_hashes)) >= 6,
               f"{kind} selected-tool previews not distinct enough ({len(set(sel_hashes))}/{len(sel_hashes)})")
        if kind == "disaster":
            pal2 = run.snap("palette2")
            sub = run.snap("earthquake_submenu")
            north = run.snap("earthquake_north")
            c.need(pal2 is not None and sub is not None and north is not None,
                   "missing Earthquake submenu snapshots")
            c.need(run.has_input("mouse 70,174 buttons=1"),
                   "Earthquake palette item click not delivered")
            c.need(run.has_input(f"mouse {DISASTER_NORTH[0]},{DISASTER_NORTH[1]} buttons=1"),
                   "Earthquake North direction click not delivered")
            if pal2 is not None and sub is not None and north is not None:
                d_sub = diff_pixels(pal2, sub, (0, 60, 640, 350))
                d_north = diff_pixels(sub, north, (0, 60, 640, 350))
                d_back = diff_pixels(pal2, north, (0, 60, 640, 350))
                c.note(f"Earthquake direction submenu diff {d_sub}; choose North diff {d_north}")
                c.need(d_sub > 500,
                       f"Earthquake direction submenu did not open (diff {d_sub})")
                c.need(d_north > 500,
                       f"Earthquake North direction did not close submenu/change state (diff {d_north})")
                c.need(d_back > 500,
                       f"Earthquake North selection did not change screen (diff {d_back})")
        return c, run

    subs = [lambda: run_palette("terrain"), lambda: run_palette("disaster")]
    jobs = min(len(subs), max(1, getattr(args, "jobs", 1)))
    if jobs > 1:
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
            results = list(pool.map(lambda fn: fn(), subs))
    else:
        results = [fn() for fn in subs]
    for c, _run in results:
        merged.failures.extend(c.failures)
        merged.notes.extend(c.notes)
    return merged, results[0][1]


def scenario_map_paint(args, verbose):
    """Open the right-panel Edit canvas, select the terrain Rock brush and
    drag-paint a stroke across the map.  This exercises the mutually
    tail-jumping map/edit UI loop (formerly a host stack overflow) and checks
    that the painted pixels change and then stay stable while paused."""
    name = "map_paint"
    keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
    mouse = new_world_flow_mouse(pause_ms=12300)
    snaps = [(13200, "base")]
    mouse.extend(slow_click_events(14000, *EDIT_SOURCE_BUTTON))
    mouse.append("14500:600:340:0")
    snaps.append((14900, "edit"))
    mouse.extend(slow_click_events(15400, *TERRAIN_TOOL_ICON))
    mouse.append("15900:600:340:0")
    snaps.append((16300, "palette"))
    mouse.extend(slow_click_events(16800, *TERRAIN_ROCK_ROW))
    mouse.append("17300:600:340:0")
    snaps.append((17700, "brush"))
    # Press in the edit map canvas, drag the terrain brush (moving the held
    # button out past the canvas edge commits/redraws the edit), then park the
    # cursor away before snapshots so only painted pixels are compared.
    mouse += [
        "18400:180:190:0",
        "18600:180:190:1",
        "18950:210:205:1",
        "19450:600:340:1",
        "19800:600:340:0",
        "20400:600:340:0",
    ]
    snaps += [(21000, "painted"), (22300, "painted2")]
    run = run_scenario(name, keys, mouse_script(mouse), snaps_script(snaps),
                       25, args.exe, args.game_dir)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    for label, x, y, btn in (
        ("Edit", *EDIT_SOURCE_BUTTON, 1),
        ("terrain tool", *TERRAIN_TOOL_ICON, 1),
        ("Rock row", *TERRAIN_ROCK_ROW, 1),
        ("canvas press", 180, 190, 1),
        ("canvas drag", 210, 205, 1),
        ("canvas release", 600, 340, 0),
    ):
        c.need(run.has_input(f"mouse {x},{y} buttons={btn}"),
               f"{label} input not delivered")
    frames = {n: run.snap(n) for n in
              ("base", "edit", "palette", "brush", "painted", "painted2")}
    c.need(all(f is not None for f in frames.values()),
           "missing map_paint snapshots")
    if all(f is not None for f in frames.values()):
        d_edit = diff_pixels(frames["base"], frames["edit"], (0, 60, 640, 350))
        d_pal = diff_pixels(frames["edit"], frames["palette"], (0, 60, 640, 350))
        d_brush = diff_pixels(frames["palette"], frames["brush"],
                              (0, 60, 640, 350))
        d_paint = diff_pixels(frames["brush"], frames["painted"],
                              (90, 30, 410, 290))
        d_paint_all = diff_pixels(frames["brush"], frames["painted"],
                                  (0, 60, 640, 350))
        d_stable = diff_pixels(frames["painted"], frames["painted2"],
                               (0, 60, 640, 350))
        c.note(f"edit canvas diff {d_edit}; palette open diff {d_pal}; "
               f"brush select diff {d_brush}")
        c.note(f"painted canvas diff {d_paint} (full {d_paint_all}); "
               f"stable diff {d_stable}")
        c.need(d_edit > 5000, f"Edit canvas did not open (diff {d_edit})")
        c.need(d_pal > 500, f"terrain palette did not open (diff {d_pal})")
        c.need(d_brush > 2000,
               f"terrain brush selection did not close palette (diff {d_brush})")
        c.need(d_paint > 5000,
               f"terrain brush stroke did not change map canvas (diff {d_paint})")
        c.need(d_stable < 300,
               f"painted map not stable while paused (diff {d_stable})")
    return c, run


def scenario_air_sample(args, verbose):
    """Open Graphs -> Air Sample in a paused world and from the no-game screen,
    verify the Atmospheric Composition Graph renders stably, then close it via
    its title-bar close gadget and return to the prior screen cleanly."""
    def run_one(kind):
        if kind == "paused":
            name = "air_sample_paused"
            keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
            mouse = new_world_flow_mouse()
            t = 13500
            snaps = [(13200, "base")]
        else:
            name = "air_sample_nogame"
            keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
            mouse = ["0:600:340:0"]
            t = 4200
            snaps = [(3800, "base")]
        mouse.extend(slow_drag_events(t, *GRAPHS_TITLE, *GRAPH_AIR_SAMPLE))
        mouse.append(f"{t + 900}:600:340:0")
        snaps += [(t + 1500, "graph"), (t + 3000, "graph2")]
        mouse.extend(slow_click_events(t + 3600, *AIR_SAMPLE_CLOSE))
        mouse.append(f"{t + 4200}:600:340:0")
        snaps.append((t + 4800, "closed"))
        run = run_scenario(name, keys, mouse_script(mouse), snaps_script(snaps),
                           int((t + 5200) / 1000) + 2, args.exe, args.game_dir)
        c = Checker(name, verbose)
        common_boot_checks(c, run)
        c.need(run.has_input(f"mouse {GRAPH_AIR_SAMPLE[0]},"
                             f"{GRAPH_AIR_SAMPLE[1]} buttons=1"),
               f"{kind}: Graphs -> Air Sample selection not delivered")
        c.need(run.has_input(f"mouse {AIR_SAMPLE_CLOSE[0]},"
                             f"{AIR_SAMPLE_CLOSE[1]} buttons=1"),
               f"{kind}: Air Sample close click not delivered")
        frames = {n: run.snap(n) for n in ("base", "graph", "graph2", "closed")}
        c.need(all(f is not None for f in frames.values()),
               f"{kind}: missing Air Sample snapshots")
        if all(f is not None for f in frames.values()):
            d_open = diff_pixels(frames["base"], frames["graph"],
                                 (0, 60, 640, 350))
            d_stable = diff_pixels(frames["graph"], frames["graph2"],
                                   (0, 60, 640, 350))
            d_closed = diff_pixels(frames["base"], frames["closed"],
                                   (0, 60, 640, 350))
            c.note(f"{kind}: Air Sample open diff {d_open}; "
                   f"stable diff {d_stable}; closed-vs-base diff {d_closed}")
            c.need(d_open > 5000,
                   f"{kind}: Air Sample window did not open (diff {d_open})")
            c.need(d_stable < 300,
                   f"{kind}: Air Sample window not stable (diff {d_stable})")
            c.need(d_closed < 1500,
                   f"{kind}: Air Sample window did not close cleanly "
                   f"(diff {d_closed})")
        return kind, c, run

    subs = [lambda: run_one("paused"), lambda: run_one("nogame")]
    jobs = min(len(subs), max(1, getattr(args, "jobs", 1)))
    if jobs > 1:
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
            results = list(pool.map(lambda f: f(), subs))
    else:
        results = [f() for f in subs]
    merged = Checker("air_sample", verbose)
    last_run = None
    for kind, c, run in results:
        merged.failures.extend(f"{kind}: {f}" for f in c.failures)
        merged.notes.extend(f"{kind}: {n}" for n in c.notes)
        last_run = run
    return merged, last_run


def scenario_write_error_paths(args, verbose):
    """Safe write-error edge paths in isolated work dirs: Save As to a
    directory named alt.pla fails with a guest error modal (Continue returns
    to the paused simulation, nothing written); Snapshot with a directory
    named snap1.pcx skips it and writes a complete snap2.pcx PCX."""
    merged = Checker("write_error_paths", verbose)

    def run_save_error():
        name = "write_error_save"
        keys = keys_script([
            (1200, KEY_ENTER), (2400, KEY_ENTER),
            (15600, "1e61"), (15900, "266c"), (16200, "1474"),
        ])
        mouse = new_world_flow_mouse()
        mouse.extend(slow_drag_events(13300, 10, 8, *FILE_SAVE_AS))
        mouse.append("14200:600:340:0")
        mouse.extend(slow_click_events(15000, *SAVE_AS_DIALOG_NAME))
        mouse.append("16500:600:340:0")
        mouse.extend(slow_click_events(17600, *SAVE_AS_DIALOG_SAVE))
        mouse.append("18300:600:340:0")
        mouse.extend(slow_click_events(19800, *SAVE_ERROR_CONTINUE))
        mouse.append("20500:600:340:0")
        snaps = [(13200, "base"), (14700, "dialog"), (17000, "typed"),
                 (19100, "error"), (21100, "continued")]
        def prepare(run_dir):
            (run_dir / "alt.pla").mkdir()
        run = run_scenario(name, keys, mouse_script(mouse),
                           snaps_script(snaps), 23, args.exe, args.game_dir,
                           prepare=prepare)
        c = Checker(name, verbose)
        common_boot_checks(c, run)
        for frag in (
            "mouse 50,69 buttons=1", "mouse 300,62 buttons=1",
            "key 1E61", "key 266C", "key 1474",
            "mouse 385,174 buttons=1",
            f"mouse {SAVE_ERROR_CONTINUE[0]},{SAVE_ERROR_CONTINUE[1]} buttons=1",
        ):
            c.need(run.has_input(frag), f"Save As error input not delivered: {frag}")
        f = {n: run.snap(n) for n in ("base", "dialog", "typed", "error", "continued")}
        c.need(all(v is not None for v in f.values()),
               "missing Save As error-flow snapshots: " +
               ", ".join(n for n, v in f.items() if v is None))
        if all(v is not None for v in f.values()):
            d_dlg = diff_pixels(f["base"], f["dialog"], (0, 60, 640, 350))
            d_type = diff_pixels(f["dialog"], f["typed"], (0, 60, 640, 350))
            d_err = diff_pixels(f["typed"], f["error"], (0, 60, 640, 350))
            d_cont = diff_pixels(f["error"], f["continued"], (0, 60, 640, 350))
            c.note(f"Save error flow: dialog diff {d_dlg}; typed diff {d_type}; "
                   f"error modal diff {d_err}; Continue close diff {d_cont}")
            c.need(d_dlg > 5000, f"Save As dialog did not appear (diff {d_dlg})")
            c.need(d_type > 20, f"typing alt had no visible effect (diff {d_type})")
            c.need(d_err > 5000, f"Save As write-error modal did not appear (diff {d_err})")
            c.need(d_cont > 5000, f"Save As error Continue did not close modal (diff {d_cont})")
        c.need(bool(re.search(r"\[DOS\] create '[^']*alt\.pla' -> fail", run.text, re.I)),
               "Save As directory-collision create failure was not logged")
        c.need(bool(re.search(r"\[DOS\] open '[^']*alt\.pla' mode=2 -> fail", run.text, re.I)),
               "Save As directory-collision write open failure was not logged")
        c.need(not re.search(r"\[DOS\] (?:create|delete) '[^']*alt\.pla' -> ok", run.text, re.I),
               "Save As directory collision unexpectedly created/deleted a path")
        c.need(not re.search(r"\[DOS\] open '[^']*alt\.pla' mode=2 -> ok", run.text, re.I),
               "Save As directory collision unexpectedly opened alt.pla for write")
        alt_path = run.run_dir / "alt.pla"
        c.need(alt_path.is_dir(), "prepared alt.pla directory was removed/replaced")
        pla_files = sorted(p.name for p in run.run_dir.glob("*.pla") if p.is_file())
        c.need(not pla_files,
               f"Save As error flow created planet files: {pla_files}")
        return c, run

    def run_snapshot_collision():
        name = "write_error_snapshot"
        keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
        mouse = ["0:600:340:0"]
        mouse.extend(slow_drag_events(3600, 10, 8, *FILE_SNAPSHOT))
        mouse.extend(slow_click_events(5200, *SNAPSHOT_ONE))
        mouse.append("5800:600:340:0")
        snaps = [(3200, "base"), (4900, "dialog"), (9000, "after"), (10500, "after2")]
        def prepare(run_dir):
            (run_dir / "snap1.pcx").mkdir()
        run = run_scenario(name, keys, mouse_script(mouse),
                           snaps_script(snaps), 12, args.exe, args.game_dir,
                           prepare=prepare)
        c = Checker(name, verbose)
        common_boot_checks(c, run)
        for frag in ("mouse 50,97 buttons=1", "mouse 280,166 buttons=1"):
            c.need(run.has_input(frag),
                   f"Snapshot directory-collision input not delivered: {frag}")
        f = {n: run.snap(n) for n in ("base", "dialog", "after")}
        c.need(all(v is not None for v in f.values()),
               "missing Snapshot collision snapshots")
        if all(v is not None for v in f.values()):
            d_dlg = diff_pixels(f["base"], f["dialog"], (0, 60, 640, 350))
            d_ret = diff_pixels(f["dialog"], f["after"], (0, 60, 640, 350))
            c.note(f"Snapshot collision: dialog diff {d_dlg}; close diff {d_ret}")
            c.need(d_dlg > 5000, f"Snapshot dialog did not appear (diff {d_dlg})")
            c.need(d_ret > 5000, f"Snapshot dialog did not close (diff {d_ret})")
        c.need(bool(re.search(r"\[DOS\] create 'snap1\.pcx' -> fail", run.text)),
               "Snapshot snap1.pcx directory create failure was not logged")
        c.need(bool(re.search(r"\[DOS\] create 'snap2\.pcx' -> ok", run.text, re.I)),
               "Snapshot snap2.pcx creation was not logged")
        snap1 = run.run_dir / "snap1.pcx"
        c.need(snap1.is_dir(), "prepared snap1.pcx directory was removed/replaced")
        snap2 = run.run_dir / "snap2.pcx"
        c.need(snap2.is_file(), "Snapshot directory collision did not write snap2.pcx")
        if snap2.is_file():
            info = decode_pcx(snap2, full_pixels=True)
            c.need(info is not None, "snap2.pcx is not a valid PCX stream")
            if info:
                c.note(
                    f"snap2.pcx: {info['size']} bytes {info['w']}x{info['h']} "
                    f"planes={info['planes']} bpl={info['bpl']} "
                    f"complete={info['complete']} colours={len(info['colors'])}"
                )
                c.need((info["w"], info["h"]) == (1024, 512),
                       f"snap2.pcx wrong dimensions {info['w']}x{info['h']}")
                c.need(info["planes"] == 4 and info["bpl"] == 128,
                       f"snap2.pcx not 4-plane 1024px EGA (planes {info['planes']}, bpl {info['bpl']})")
                c.need(info["complete"] and info["size"] > 100000,
                       f"snap2.pcx incomplete/too small ({info['size']} bytes)")
                c.need(len(info["colors"]) >= 4,
                       f"snap2.pcx uses too few colours ({info['colors']})")
        pcx_files = sorted(p.name for p in run.run_dir.glob("*.pcx") if p.is_file())
        c.need(pcx_files == ["snap2.pcx"],
               f"Snapshot directory collision produced unexpected PCX files: {pcx_files}")
        return c, run

    def run_save_readonly():
        name = "write_error_save_readonly"
        sentinel = b"RECOMP-READONLY-ALT-PLA-SENTINEL\n"
        keys = keys_script([
            (1200, KEY_ENTER), (2400, KEY_ENTER),
            (15600, "1e61"), (15900, "266c"), (16200, "1474"),
        ])
        mouse = new_world_flow_mouse()
        mouse.extend(slow_drag_events(13300, 10, 8, *FILE_SAVE_AS))
        mouse.append("14200:600:340:0")
        mouse.extend(slow_click_events(15000, *SAVE_AS_DIALOG_NAME))
        mouse.append("16500:600:340:0")
        mouse.extend(slow_click_events(17600, *SAVE_AS_DIALOG_SAVE))
        mouse.append("18300:600:340:0")
        # A read-only existing target fails open/create directly (no OVERWRITE
        # prompt) and shows the guest "No such file or directory" error modal.
        mouse.extend(slow_click_events(19800, *SAVE_ERROR_CONTINUE))
        mouse.append("20500:600:340:0")
        snaps = [(13200, "base"), (14700, "dialog"), (17000, "typed"),
                 (19000, "error"), (21400, "continued")]

        def prepare(run_dir):
            path = run_dir / "alt.pla"
            path.write_bytes(sentinel)
            os.chmod(path, 0o444)

        run = run_scenario(name, keys, mouse_script(mouse),
                           snaps_script(snaps), 23, args.exe, args.game_dir,
                           prepare=prepare)
        c = Checker(name, verbose)
        common_boot_checks(c, run)
        for frag in (
            "mouse 50,69 buttons=1", "mouse 300,62 buttons=1",
            "key 1E61", "key 266C", "key 1474",
            "mouse 385,174 buttons=1",
            f"mouse {SAVE_ERROR_CONTINUE[0]},{SAVE_ERROR_CONTINUE[1]} buttons=1",
        ):
            c.need(run.has_input(frag),
                   f"Save As read-only error input not delivered: {frag}")
        f = {n: run.snap(n) for n in
             ("base", "dialog", "typed", "error", "continued")}
        c.need(all(v is not None for v in f.values()),
               "missing Save As read-only snapshots: " +
               ", ".join(n for n, v in f.items() if v is None))
        if all(v is not None for v in f.values()):
            d_dlg = diff_pixels(f["base"], f["dialog"], (0, 60, 640, 350))
            d_type = diff_pixels(f["dialog"], f["typed"], (0, 60, 640, 350))
            d_err = diff_pixels(f["typed"], f["error"], (0, 60, 640, 350))
            d_cont = diff_pixels(f["error"], f["continued"], (0, 60, 640, 350))
            c.note(f"Save read-only flow: dialog diff {d_dlg}; typed diff "
                   f"{d_type}; error modal diff {d_err}; Continue close diff "
                   f"{d_cont}")
            c.need(d_dlg > 5000, f"Save As dialog did not appear (diff {d_dlg})")
            c.need(d_type > 20, f"typing alt had no visible effect (diff {d_type})")
            c.need(d_err > 5000,
                   f"Save As read-only error modal did not appear (diff {d_err})")
            c.need(d_cont > 5000,
                   f"Save As read-only Continue did not close modal (diff {d_cont})")
        c.need(bool(re.search(r"\[DOS\] open '[^']*alt\.pla' mode=2 -> fail",
                              run.text, re.I)),
               "Save As read-only write-open failure was not logged")
        c.need(bool(re.search(r"\[DOS\] create '[^']*alt\.pla' -> fail",
                              run.text, re.I)),
               "Save As read-only create failure was not logged")
        c.need(not re.search(r"\[DOS\] (?:create|delete) '[^']*alt\.pla' -> ok",
                             run.text, re.I),
               "Save As read-only collision unexpectedly created/deleted alt.pla")
        c.need(not re.search(r"\[DOS\] open '[^']*alt\.pla' mode=2 -> ok",
                             run.text, re.I),
               "Save As read-only unexpectedly opened alt.pla for write")
        alt_path = run.run_dir / "alt.pla"
        data = alt_path.read_bytes() if alt_path.is_file() else b""
        c.need(data == sentinel,
               "Save As read-only error flow modified/deleted alt.pla")
        c.need(alt_path.is_file() and
               not (alt_path.stat().st_mode & stat.S_IWRITE),
               "prepared read-only alt.pla lost its read-only attribute")
        pla_files = sorted(p.name for p in run.run_dir.glob("*.pla") if p.is_file())
        c.need(pla_files == ["alt.pla"],
               f"Save As read-only flow produced unexpected planet files: {pla_files}")
        return c, run

    subs = [run_save_error, run_snapshot_collision, run_save_readonly]
    jobs = min(len(subs), max(1, getattr(args, "jobs", 1)))
    if jobs > 1:
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
            results = list(pool.map(lambda fn: fn(), subs))
    else:
        results = [fn() for fn in subs]
    for c, _run in results:
        merged.failures.extend(c.failures)
        merged.notes.extend(c.notes)
    return merged, results[0][1]


def scenario_long_simulation(args, verbose):
    """Run a random-world simulation unpaused past its first evolution notice
    modal, dismiss notices with Enter, and verify both pre-notice and
    post-dismissal clock/map progression continues cleanly across multiple
    checkpoints with no guest errors or dispatch misses."""
    name = "long_simulation"
    enter_times = [24000, 27000, 30000, 33000, 36000, 39000]
    keys = keys_script(
        [(1200, KEY_ENTER), (2400, KEY_ENTER)] +
        [(ms, KEY_ENTER) for ms in enter_times])
    mouse = new_world_flow_mouse(pause_ms=None)
    pre_times = [13000, 14500, 16000, 17500, 19000, 20500, 22000, 23500]
    post_times = [25000, 26500, 28000, 29500, 31000, 32500, 34000, 35500,
                  37000, 38500, 40000]
    snaps = (
        [(3300, "base")] +
        [(ms, f"s{i}") for i, ms in enumerate(pre_times)] +
        [(ms, f"p{i}") for i, ms in enumerate(post_times)]
    )
    run = run_scenario(name, keys, mouse_script(mouse), snaps_script(snaps),
                       42, args.exe, args.game_dir)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    c.need(run.text.count("[INPUT] key 1C0D") >= 2 + len(enter_times),
           "evolution-notice dismiss Enter keys were not all delivered")
    base = run.snap("base")
    pre = [run.snap(f"s{i}") for i in range(len(pre_times))]
    post = [run.snap(f"p{i}") for i in range(len(post_times))]
    c.need(base is not None and all(f is not None for f in pre) and
           all(f is not None for f in post),
           "missing long_simulation snapshots")
    if base is not None and pre[0] is not None:
        d0 = diff_pixels(base, pre[0], (0, 60, 640, 350))
        colors, nonblack = pre[0].stats()
        c.note(f"no-game->simulation diff {d0}; colours={colors} nonblack={nonblack}")
        c.need(d0 > 5000, f"simulation did not start (diff {d0})")
        c.need(colors >= 8, f"simulation frame has too few colours ({colors})")
    title_box = (90, 32, 415, 52)
    if all(f is not None for f in pre):
        pre_body = []
        pre_adv = 0
        for i in range(len(pre) - 1):
            body_d = diff_pixels(pre[i], pre[i + 1], (0, 60, 640, 350))
            title_d = diff_pixels(pre[i], pre[i + 1], title_box)
            pre_body.append(body_d)
            c.note(f"long pre  {pre_times[i]}->{pre_times[i + 1]} ms: "
                   f"body_diff={body_d:6d} clock_text_diff={title_d:4d}")
            if body_d > 1000 and title_d > 20:
                pre_adv += 1
        c.need(pre_adv >= 3,
               f"pre-notice simulation did not advance enough ({pre_adv}/{len(pre) - 1})")
        # Before the first Enter dismissal at 24 s, an evolution notice modal
        # freezes the map: at least one of the last three pre-Enter intervals
        # must be an exact frozen frame while the simulation is unpaused.
        frozen_pre = sum(1 for d in pre_body[5:] if d < 200)
        c.note(f"pre-notice frozen intervals: {frozen_pre}")
        c.need(frozen_pre >= 1,
               "evolution notice modal did not freeze the map before dismissal")
    if all(f is not None for f in post):
        post_adv = 0
        post_hashes = []
        for i in range(len(post) - 1):
            body_d = diff_pixels(post[i], post[i + 1], (0, 60, 640, 350))
            title_d = diff_pixels(post[i], post[i + 1], title_box)
            post_hashes.append(post[i].region_hash((0, 60, 640, 350)))
            c.note(f"long post {post_times[i]}->{post_times[i + 1]} ms: "
                   f"body_diff={body_d:6d} clock_text_diff={title_d:4d}")
            if body_d > 1000 and title_d > 20:
                post_adv += 1
        post_hashes.append(post[-1].region_hash((0, 60, 640, 350)))
        c.need(post_adv >= 6,
               f"post-notice simulation did not keep advancing after dismissals "
               f"({post_adv}/{len(post) - 1})")
        c.need(len(set(post_hashes)) >= 7,
               f"post-notice checkpoints not distinct enough "
               f"({len(set(post_hashes))}/{len(post_hashes)})")
        total_d = diff_pixels(post[0], post[-1], (0, 60, 640, 350))
        c.note(f"post-notice first->last diff {total_d}; "
               f"distinct={len(set(post_hashes))}/{len(post_hashes)}")
        c.need(total_d > 10000,
               f"post-notice simulation state barely changed (diff {total_d})")
    ticks = timer_tick_count(run)
    c.note(f"guest timer IRQ handler dispatches: {ticks}")
    c.need(ticks >= 250,
           f"guest timer handler ran too few times over long run ({ticks})")
    return c, run


def scenario_energy_controls(args, verbose):
    """Exercise the Civilization Model vertical slider as an OMEGA-spending
    control: each click moves the slider thumb and deducts 30 energy from the
    readout (verified by OCR: 5000 -> 4970 -> 4940 -> 4910 -> 4880); cycle all
    four model diagrams with NEXT and return to Civilization; close the model;
    unpause with Speed -> Moderate and verify simulation progression plus
    energy regeneration."""
    name = "energy_controls"
    keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
    mouse = new_world_flow_mouse()
    snaps = [(13200, "base")]
    mouse.extend(slow_drag_events(13500, *MODELS_TITLE, 150, 70))
    mouse.append("14400:600:340:0")
    snaps.append((15000, "civ"))
    t = 16000
    slider_ys = [115, 115 + 30, 115 + 60, 195]
    slider_labels = []
    for idx, y in enumerate(slider_ys, 1):
        label = f"sl{idx}"
        slider_labels.append(label)
        mouse.extend(slow_click_events(t, 573, y))
        mouse.append(f"{t + 450}:600:340:0")
        snaps.append((t + 900, label))
        t += 1300
    next_labels = []
    for idx in range(1, 5):
        label = f"next{idx}"
        next_labels.append(label)
        mouse.extend(slow_click_events(t, 573, 72))
        mouse.append(f"{t + 450}:600:340:0")
        snaps.append((t + 900, label))
        t += 1300
    mouse.extend(slow_click_events(t, 292, 61))
    mouse.append(f"{t + 450}:600:340:0")
    snaps.append((t + 900, "closed"))
    t += 1300
    mouse.extend(slow_drag_events(t, *SPEED_TITLE, *SPEED_ITEMS["moderate"]))
    mouse.append(f"{t + 900}:600:340:0")
    t += 1000
    run_labels = []
    for label, delay in (("run0", 1800), ("run1", 2000), ("run2", 2000)):
        run_labels.append(label)
        snaps.append((t + delay, label))
        t += delay
    run = run_scenario(name, keys, mouse_script(mouse), snaps_script(snaps),
                       int(t / 1000) + 2, args.exe, args.game_dir)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    for frag in ("mouse 150,70 buttons=1", "mouse 292,61 buttons=1",
                 "mouse 400,42 buttons=1"):
        c.need(run.has_input(frag),
               f"energy scenario input not delivered: {frag}")
    for y in slider_ys:
        c.need(run.has_input(f"mouse 573,{y} buttons=1"),
               f"slider click at y={y} not delivered")
    c.need(run.text.count("mouse 573,72 buttons=1") >= 4,
           "four model NEXT clicks were not delivered")
    names = (["base", "civ"] + slider_labels + next_labels +
             ["closed"] + run_labels)
    frames = {n: run.snap(n) for n in names}
    c.need(all(f is not None for f in frames.values()),
           "missing energy snapshot: " +
           ", ".join(n for n, f in frames.items() if f is None))
    if not all(f is not None for f in frames.values()):
        return c, run
    c.note(f"base OMEGA energy {read_omega_energy(frames['base'])}")
    c.need(read_omega_energy(frames["base"]) == 5000,
           f"unexpected starting OMEGA energy "
           f"{read_omega_energy(frames['base'])}")
    d_civ = diff_pixels(frames["base"], frames["civ"], (0, 60, 640, 350))
    c.note(f"Civilization Model open diff {d_civ}")
    c.need(d_civ > 5000, f"Civilization Model did not open (diff {d_civ})")
    prev = frames["civ"]
    expected_energy = 5000
    window_hashes = [prev.region_hash((285, 60, 600, 215))]
    for idx, (label, y) in enumerate(zip(slider_labels, slider_ys), 1):
        cur = frames[label]
        d_win = diff_pixels(prev, cur, (285, 60, 600, 215))
        d_readout = diff_pixels(prev, cur, (15, 278, 63, 293))
        expected_energy -= 30
        got = read_omega_energy(cur)
        c.note(f"slider click {idx} y={y}: window_diff={d_win} readout_diff="
               f"{d_readout} energy={got} (expected {expected_energy})")
        c.need(d_win > 100,
               f"slider click {idx} did not move model slider (diff {d_win})")
        c.need(d_readout > 10,
               f"slider click {idx} did not update OMEGA readout (diff {d_readout})")
        c.need(got == expected_energy,
               f"slider click {idx} energy expected {expected_energy}, got {got}")
        window_hashes.append(cur.region_hash((285, 60, 600, 215)))
        prev = cur
    c.need(len(set(window_hashes)) == len(window_hashes),
           f"model slider positions not all distinct "
           f"({len(set(window_hashes))}/{len(window_hashes)})")
    prev = frames[slider_labels[-1]]
    next_hashes = []
    for label in next_labels:
        cur = frames[label]
        d_model = diff_pixels(prev, cur, (0, 60, 640, 350))
        hs = cur.region_hash((285, 60, 600, 215))
        next_hashes.append(hs)
        c.note(f"model NEXT {label}: diff={d_model} hash={hs[:10]}")
        c.need(d_model > 5000,
               f"model NEXT {label} did not switch diagram (diff {d_model})")
        prev = cur
    c.need(len(set(window_hashes[-1:] + next_hashes[:3])) == 4,
           "NEXT did not cycle through four distinct model diagrams")
    c.need(diff_pixels(frames[slider_labels[-1]], frames["next4"],
                       (0, 60, 640, 350)) <= 20,
           "NEXT x4 did not return to the Civilization Model state")
    d_close = diff_pixels(frames["next4"], frames["closed"],
                          (0, 60, 640, 350))
    c.note(f"model close diff {d_close}; closed energy "
           f"{read_omega_energy(frames['closed'])}")
    c.need(d_close > 20000, f"model window did not close (diff {d_close})")
    c.need(read_omega_energy(frames["closed"]) == expected_energy,
           "model close changed the OMEGA energy readout")
    # Paused-speed check: after unpausing, energy regenerates and the
    # simulation clock/map keep advancing across the three checkpoints.
    energies = []
    run_hashes = []
    for label in run_labels:
        energy = read_omega_energy(frames[label])
        energies.append(energy)
        run_hashes.append(frames[label].region_hash((0, 60, 640, 350)))
    c.note(f"running energy readouts: {energies}")
    c.need(all(e is not None for e in energies),
           f"could not OCR running OMEGA readouts: {energies}")
    if all(e is not None for e in energies):
        c.need(energies[0] >= expected_energy,
               f"OMEGA energy dropped after unpausing ({energies})")
        c.need(energies[2] > energies[0],
               f"OMEGA energy did not regenerate while running ({energies})")
        c.need(energies[2] - expected_energy >= 2,
               f"OMEGA energy regenerated too slowly ({energies}, "
               f"baseline {expected_energy})")
        c.need(energies[0] <= energies[1] <= energies[2],
               f"OMEGA energy readout went backwards while running ({energies})")
    advances = 0
    for a, b in zip(run_labels, run_labels[1:]):
        body_d = diff_pixels(frames[a], frames[b], (0, 60, 640, 350))
        title_d = diff_pixels(frames[a], frames[b], (90, 32, 415, 52))
        c.note(f"running {a}->{b}: body_diff={body_d} clock_text_diff={title_d}")
        if body_d > 500 and title_d > 10:
            advances += 1
    c.need(advances >= 1,
           "simulation did not visibly advance after unpausing")
    c.need(len(set(run_hashes)) == len(run_hashes),
           f"running checkpoints not distinct ({len(set(run_hashes))}/3)")
    c.need(timer_tick_count(run) >= 100,
           f"guest timer handler ran too few times ({timer_tick_count(run)})")
    return c, run


def scenario_climate_layers(args, verbose):
    """Deeper data-layer/climate toggle coverage in two parallel paused-world
    subruns: (a) random world — climate buttons are exclusive toggles while
    data-layer buttons combine independently, with exact round-trips when
    toggled back off; (b) Earth Modern — Life/Cities/Events/Biomes/Oceans/Heat
    layers draw distinct data-map states/redraws on a living world."""
    merged = Checker("climate_layers", verbose)

    def click_list_check(c, run, clicks):
        counts = {}
        for _label, x, y in clicks:
            counts[(x, y)] = counts.get((x, y), 0) + 1
        for (x, y), n in counts.items():
            got = run.text.count(f"[INPUT] mouse {x},{y} buttons=1")
            c.need(got >= n,
                   f"click ({x},{y}) delivered {got}/{n} times")

    def run_random():
        name = "climate_layers_random"
        keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
        mouse = new_world_flow_mouse()
        snaps = [(13200, "base")]
        t = 14200
        clicks = [
            ("raise_h", 37, 208), ("heat", 37, 208),
            ("heat_oceans", 37, 144), ("rain_oceans", 37, 220),
            ("oceans_off", 37, 144), ("rain_off", 37, 220),
            ("biomes", 37, 157), ("cities", 37, 170),
            ("biomes_off", 37, 157), ("cities_off", 37, 170),
        ]
        for label, x, y in clicks:
            mouse.extend(slow_click_events(t, x, y))
            mouse.append(f"{t + 450}:600:340:0")
            snaps.append((t + 900, label))
            t += 1300
        run = run_scenario(name, keys, mouse_script(mouse),
                           snaps_script(snaps), int(t / 1000) + 2,
                           args.exe, args.game_dir)
        c = Checker(name, verbose)
        common_boot_checks(c, run)
        click_list_check(c, run, clicks)
        names = ["base"] + [label for label, _, _ in clicks]
        f = {n: run.snap(n) for n in names}
        c.need(all(v is not None for v in f.values()),
               "missing climate_layers random snapshots: " +
               ", ".join(n for n, v in f.items() if v is None))
        if not all(v is not None for v in f.values()):
            return c, run

        def body(a, b):
            return diff_pixels(f[a], f[b], (0, 60, 640, 350))

        def map_region(a, b):
            return diff_pixels(f[a], f[b], (90, 60, 416, 290))

        pairs = [
            ("base", "raise_h", 20000, "global data view raise"),
            ("raise_h", "heat", 5000, "Heat layer select"),
            ("heat", "heat_oceans", 300, "Oceans data layer add"),
            ("heat_oceans", "rain_oceans", 5000,
             "Rainfall replacing Heat (climate exclusive)"),
            ("rain_oceans", "oceans_off", 300, "Oceans data layer remove"),
            ("oceans_off", "rain_off", 1000, "Rainfall active toggle off"),
            ("rain_off", "biomes", 200, "Biomes data layer add"),
            ("biomes", "cities", 200, "Cities data layer add"),
            ("cities", "biomes_off", 200, "Biomes data layer remove"),
            ("biomes_off", "cities_off", 200, "Cities data layer remove"),
        ]
        for a, b, minimum, label in pairs:
            d = body(a, b)
            c.note(f"random {label}: diff {d}")
            c.need(d > minimum,
                   f"random {label} had no expected effect (diff {d} <= {minimum})")
        c.need(diff_pixels(f["rain_oceans"], f["oceans_off"],
                           (90, 60, 416, 290)) == 0,
               "removing Oceans changed the Rainfall map pixels")
        c.need(diff_pixels(f["heat"], f["heat_oceans"],
                           (90, 60, 416, 290)) == 0,
               "adding Oceans changed the Heat map pixels")
        c.need(body("raise_h", "rain_off") == 0,
               "turning Rainfall back off did not restore the raised data view")
        c.need(body("raise_h", "cities_off") == 0,
               "toggling Biomes and Cities back off did not restore the raised view")
        hashes = [f[n].region_hash((0, 60, 640, 350))
                  for n in ("base", "raise_h", "heat", "heat_oceans",
                            "rain_oceans", "oceans_off", "biomes", "cities",
                            "biomes_off")]
        c.note(f"random distinct states: {len(set(hashes))}/{len(hashes)}")
        c.need(len(set(hashes)) >= 8,
               f"random layer states not distinct enough "
               f"({len(set(hashes))}/{len(hashes)})")
        return c, run

    def run_earth():
        name = "climate_layers_earth"
        keys = keys_script([
            (1200, KEY_ENTER), (2400, KEY_ENTER), (8200, KEY_ENTER),
        ])
        mouse = ["0:600:340:0"]
        mouse.extend(drag_events(3200, 10, 8, *FILE_NEW_PLANET))
        mouse.extend(click_events(5000, *DLG_CONTINUE))
        mouse.extend(click_events(6100, 373, 158))  # Earth Modern
        mouse.extend(slow_drag_events(10200, *SPEED_TITLE,
                                      *SPEED_ITEMS["pause"]))
        mouse.append("11200:600:340:0")
        snaps = [(11800, "base"), (13000, "base2")]
        t = 14000
        clicks = [
            ("raise_life", 37, 183), ("life", 37, 183),
            ("cities", 37, 170), ("events", 37, 195),
            ("biomes", 37, 157), ("oceans", 37, 144),
            ("heat", 37, 208), ("life_off", 37, 183),
        ]
        for label, x, y in clicks:
            mouse.extend(slow_click_events(t, x, y))
            mouse.append(f"{t + 450}:600:340:0")
            snaps.append((t + 900, label))
            t += 1300
        run = run_scenario(name, keys, mouse_script(mouse),
                           snaps_script(snaps), int(t / 1000) + 2,
                           args.exe, args.game_dir)
        c = Checker(name, verbose)
        common_boot_checks(c, run)
        c.need(run.text.count("[INPUT] key 1C0D") >= 3,
               "Earth Modern scenario Help Enter was not delivered")
        c.need(run.has_input("mouse 373,158 buttons=1"),
               "Earth Modern scenario click was not delivered")
        c.need(run.has_input("mouse 400,70 buttons=1"),
               "Speed -> Pause selection was not delivered")
        click_list_check(c, run, clicks)
        names = ["base", "base2"] + [label for label, _, _ in clicks]
        f = {n: run.snap(n) for n in names}
        c.need(all(v is not None for v in f.values()),
               "missing climate_layers Earth snapshots: " +
               ", ".join(n for n, v in f.items() if v is None))
        if not all(v is not None for v in f.values()):
            return c, run
        idle = diff_pixels(f["base"], f["base2"], (0, 60, 640, 350))
        c.note(f"Earth Modern paused idle diff {idle}")
        c.need(idle == 0, f"Earth Modern simulation did not stay paused (diff {idle})")

        def body(a, b):
            return diff_pixels(f[a], f[b], (0, 60, 640, 350))

        def map_region(a, b):
            return diff_pixels(f[a], f[b], (90, 60, 416, 290))

        pairs = [
            ("base", "raise_life", 20000, "global data view raise"),
            ("raise_life", "life", 2000, "Life layer map redraw"),
            ("life", "cities", 500, "Cities layer map redraw"),
            ("cities", "events", 200, "Events layer button/state toggle"),
            ("events", "biomes", 5000, "Biomes layer map redraw"),
            ("biomes", "oceans", 10000, "Oceans layer map redraw"),
            ("oceans", "heat", 3000, "Heat layer map redraw"),
            ("heat", "life_off", 1000, "Life layer toggle off redraw"),
        ]
        for a, b, minimum, label in pairs:
            d = body(a, b)
            md = map_region(a, b)
            c.note(f"Earth {label}: body_diff {d}, map_diff {md}")
            c.need(d > minimum,
                   f"Earth {label} had no expected effect (diff {d} <= {minimum})")
            if label != "Events layer button/state toggle":
                c.need(md > 300,
                       f"Earth {label} did not redraw map region (diff {md})")
        for a, b, min_map, label in (
            ("raise_life", "life", 1500, "Life"),
            ("life", "cities", 300, "Cities"),
            ("events", "biomes", 3000, "Biomes"),
            ("biomes", "oceans", 5000, "Oceans"),
            ("oceans", "heat", 3000, "Heat"),
            ("heat", "life_off", 1000, "Life off"),
        ):
            md = map_region(a, b)
            c.need(md > min_map,
                   f"Earth {label} map region diff too small ({md} <= {min_map})")
        body_hashes = [f[n].region_hash((0, 60, 640, 350))
                       for n in names if n != "base2"]
        map_hashes = [f[n].region_hash((90, 60, 416, 290))
                      for n in names if n != "base2"]
        c.note(f"Earth distinct body states {len(set(body_hashes))}/"
               f"{len(body_hashes)}, map states {len(set(map_hashes))}/"
               f"{len(map_hashes)}")
        c.need(len(set(body_hashes)) == len(body_hashes),
               f"Earth layer states not all distinct "
               f"({len(set(body_hashes))}/{len(body_hashes)})")
        c.need(len(set(map_hashes)) >= 7,
               f"Earth data-map states not distinct enough "
               f"({len(set(map_hashes))}/{len(map_hashes)})")
        return c, run

    subs = [run_random, run_earth]
    jobs = min(len(subs), max(1, getattr(args, "jobs", 1)))
    if jobs > 1:
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
            results = list(pool.map(lambda fn: fn(), subs))
    else:
        results = [fn() for fn in subs]
    for c, _run in results:
        merged.failures.extend(c.failures)
        merged.notes.extend(c.notes)
    return merged, results[0][1]


SCENARIOS = {
    "title_main_help": scenario_title_main_help,
    "view_icons": scenario_view_icons,
    "left_controls": scenario_left_controls,
    "right_buttons": scenario_right_buttons,
    "menu_titles": scenario_menu_titles,
    "window_globe": scenario_window_globe,
    "keyboard_events": scenario_keyboard_events,
    "int09_async": scenario_int09_async,
    "file_actions": scenario_file_actions,
    "planets": scenario_planets,
    "game_modes": scenario_game_modes,
    "titlebar_zoom": scenario_titlebar_zoom,
    "save_load_attempts": scenario_save_load_attempts,
    "save_as": scenario_save_as,
    "save_as_edges": scenario_save_as_edges,
    "snapshot": scenario_snapshot,
    "snapshot_edges": scenario_snapshot_edges,
    "in_game_controls": scenario_in_game_controls,
    "dos_exit_attempt": scenario_dos_exit_attempt,
    "model_views": scenario_model_views,
    "window_views": scenario_window_views,
    "history_graph": scenario_history_graph,
    "graph_views": scenario_graph_views,
    "options_toggles": scenario_options_toggles,
    "speed_dates": scenario_speed_dates,
    "tool_palettes": scenario_tool_palettes,
    "map_paint": scenario_map_paint,
    "air_sample": scenario_air_sample,
    "write_error_paths": scenario_write_error_paths,
    "long_simulation": scenario_long_simulation,
    "energy_controls": scenario_energy_controls,
    "climate_layers": scenario_climate_layers,
}


def default_jobs() -> int:
    cpu = os.cpu_count() or 1
    return max(1, min(8, cpu // 2))


def run_one_scenario(name, args):
    res = SCENARIOS[name](args, args.verbose)
    if len(res) == 3:
        c, run, blocked = res
    else:
        c, run = res
        blocked = []
    return name, c, run, blocked


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", default=str(ROOT / "build" / "simearth_recomp.exe"))
    ap.add_argument("--game-dir", default=os.environ.get(
        "SIMEARTH_DIR",
        r"C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth"))
    ap.add_argument("--only", default="", help="comma-separated scenario names")
    ap.add_argument("--jobs", type=int, default=default_jobs(),
                    help="parallel scenario workers (default: min(8, cpu_count//2); 1 = sequential)")
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args()
    args.jobs = max(1, args.jobs)
    args.exe = Path(args.exe)
    if not args.exe.is_file():
        print(f"FAIL: executable not found: {args.exe}")
        return 2
    selected = [s.strip() for s in args.only.split(",") if s.strip()] or list(SCENARIOS)
    for s in selected:
        if s not in SCENARIOS:
            print(f"FAIL: unknown scenario {s}")
            return 2

    failures_total = 0
    blockers_total = []
    t0 = time.time()
    jobs = min(args.jobs, max(1, len(selected)))
    if jobs > 1:
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
            results = list(pool.map(lambda s: run_one_scenario(s, args), selected))
    else:
        results = [run_one_scenario(s, args) for s in selected]
    for name, c, run, blocked in results:
        print(f"== {name} ==")
        blockers_total.extend(blocked)
        print(f"   run: rc={run.rc} elapsed={run.seconds:.1f}s log={run.run_dir / 'run.log'}")
        for note in c.notes:
            print(f"   {note}")
        if c.failures:
            failures_total += len(c.failures)
            for f in c.failures:
                print(f"   FAIL: {f}")
        elif any("blocked" in n.lower() for n in c.notes):
            print("   RESULT: PASS (with documented blocker)")
        else:
            print("   RESULT: PASS")
    elapsed = time.time() - t0
    print(f"\n{len(selected)} scenario(s) in {elapsed:.1f}s; failures={failures_total}")
    if blockers_total:
        print("Known blockers:")
        for b in blockers_total:
            print("  -", b)
    return 1 if failures_total else 0


if __name__ == "__main__":
    sys.exit(main())

