#!/usr/bin/env python3
"""Reproducible scripted playtest suite for Lovelock.

Each scenario boots the native recomp executable headlessly in its own
throw-away directory under ``work/playtest/<scenario>/`` with a scripted
keyboard/mouse timeline, named framebuffer snapshots and a watchdog, then
checks the trace log and snapshot pixels for meaningful state changes.

The scripted input environment variables are provided by src/main.c:

  SIMEARTH_KEY_SCRIPT="ms:key;..."    absolute-time keys (hex AX word,
                                      e.g. 1c0d = Enter; bare scancode ok)
  SIMEARTH_MOUSE_SCRIPT="ms:x:y:buttons;..."
  SIMEARTH_WHEEL_SCRIPT="ms:x:y:delta;..."  mouse-wheel notches at x,y
                                      (positive = wheel up, negative = down)
  SIMEARTH_SNAP_SCRIPT="ms:name;..."  writes work/snap_<name>.bmp

SIMEARTH_WATCHDOG exits with code 3 for a live game (normal for automated
runs); exit code 0 would mean the guest performed a clean DOS termination.

Run:
  py -3.14 tools/playtest.py
  py -3.14 tools/playtest.py --all
  py -3.14 tools/playtest.py --only view_icons,menu_titles --verbose
"""
from __future__ import annotations

import argparse
import concurrent.futures
import csv
import hashlib
import os
import re
import shutil
import stat
import struct
import subprocess
import sys
import threading
import time
import traceback
from dataclasses import dataclass
from pathlib import Path

import overlay_rows
import save_format
import test_clock
import test_settings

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
HELP_CLOSE_BOX = (111, 124)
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
# Speed menu item row centres (title at (375,8)), fastest first: Uncapped 28,
# Ultra Fast 42, Fast 56, Moderate 70, Slow 84, Pause 98, separator 112,
# Relative Date 126, Absolute Date 140.  Selecting Pause freezes the
# simulation so in-game control redraws can be measured cleanly.
SPEED_PAUSE = (375, 98)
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
    "uncapped": (400, 28), "ultra": (400, 42), "fast": (400, 56),
    "moderate": (400, 70), "slow": (400, 84), "pause": (400, 98),
    "relative": (400, 126), "absolute": (400, 140),
}
# Expected top-to-bottom order of the six speed rows in the Speed menu.
SPEED_MENU_ORDER = ["Uncapped", "Ultra Fast", "Fast", "Moderate", "Slow", "Pause"]
# 9-row dark-blue glyph-mask SHA-256 signatures for the text area of each
# speed menu row (x=336..438) at row tops y=24+14*slot, calibrated from a
# rendered Speed menu snapshot.  Used to assert the menu displays the speed
# options fastest-first; the check-mark prefix at x=329..334 is excluded.
SPEED_LABEL_SIGNATURES = {
    "99c136c5c01edebb6381829c18b7dfa3aa1cf1683caa7747087a4d8db35b9fcc":
        "Fast",
    "f7ed13f392a22a548ad905ebe99ec010359cf6aea9d1d918fb6f4704d0098d47":
        "Moderate",
    "c05d4a9481dbf2df637a64dcb5a26cc9146b232fcc175d3f0e534836a6a2aca3":
        "Slow",
    "5f672972e9b4f1224fa2b7bfbd2dca1a0830053e1c3eae7e3ea89bd814159484":
        "Pause",
    "cc6b6e05fbacf67c748f07d93a76f32adf64ee1a6dadc1d15fcfacefd8cda1a5":
        "Ultra Fast",
    "82940da48c454cc7c985435edba94030cad8695c60a217b89944597150e9fa6e":
        "Uncapped",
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


# Script holds (docs/TESTING.md, "Script holds"): (ms, condition) pairs for
# run_scenario(holds=...).  Script time stops at ms until the condition is true.
# These cover the start: title page, Help, then the map after the two Enters.
BOOT_HOLDS = [(1100, "window:7"), (2300, "window:26"), (3100, "window:1")]


def holds_script(holds):
    return ";".join(f"{t}:{name}" for t, name in sorted(holds, key=lambda h: h[0]))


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


# Holds that go with new_world_flow_mouse(), up to the running planet.
NEW_WORLD_HOLDS = [*BOOT_HOLDS, (5400, "window:30"), (6200, "window:6"),
                   (7600, "window:12"), (10800, "intro"), (12200, "planet")]


def snap_steps(run: "Run"):
    """sim_step_counter at each scripted snapshot."""
    return {n: int(s) for n, s in
            re.findall(r"^\[SNAP\] (\w+) step=(\d+)", run.text, re.M)}


def keys_script(events):
    return ";".join(f"{ms}:{key}" for ms, key in events)


def mouse_script(events):
    return ";".join(events)


def snaps_script(events):
    return ";".join(f"{ms}:{name}" for ms, name in events)


def wheel_script(events):
    return ";".join(f"{ms}:{x}:{y}:{delta}"
                    for ms, x, y, delta in events)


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


def read_speed_menu_order(frame: Frame):
    """Match the six speed-option rows of an open Speed menu snapshot.

    Returns the recognised labels top-to-bottom (or None for an unmatched row).
    The menu draws rows at y=24+14*slot using dark-blue (0,0,170) 9-row text;
    the leading 0x10/0x20 check-mark prefix at x=329..334 is excluded."""
    if frame is None:
        return None
    labels = []
    for slot in range(len(SPEED_MENU_ORDER)):
        y0 = 24 + 14 * slot
        h = hashlib.sha256()
        for y in range(y0, y0 + 9):
            row = frame.rows[y]
            h.update(bytes(
                1 if tuple(row[x * 3:x * 3 + 3]) == (0, 0, 170) else 0
                for x in range(336, 439)))
        labels.append(SPEED_LABEL_SIGNATURES.get(h.hexdigest()))
    return labels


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


# 9-row UI font digit glyphs (trimmed ink boxes) shared by the title-bar
# world clock and the Technology Report status panel (fn_128C1).  Calibrated
# from paused snapshots with known dates ("4,500,001,993.0 Years") and report
# labels ("Population: 385 million"); the '1' glyph is narrower in the report
# panel than in the title bar, so both trimmed patterns map to "1".
_NINE_ROW_DIGIT_GLYPHS = {
    "0": (".#####.", "##...##", "##..###", "##.####", "####.##",
          "###..##", "##...##", "##...##", ".#####."),
    "1_report": ("..##", ".###", "####", "..##", "..##", "..##",
                 "..##", "..##", "####"),
    "1_title": ("..##..", ".###..", "####..", "..##..", "..##..",
                "..##..", "..##..", "..##..", "######"),
    "2": (".#####.", "##...##", ".....##", "....##.", "...##..",
          "..##...", ".##....", "##...##", "#######"),
    "3": (".#####.", "##...##", ".....##", ".....##", "..####.",
          ".....##", ".....##", "##...##", ".#####."),
    "4": ("....##.", "...###.", "..####.", ".##.##.", "##..##.",
          "#######", "....##.", "....##.", "...####"),
    "5": ("#######", "##.....", "##.....", "##.....", "######.",
          ".....##", ".....##", "##...##", ".#####."),
    "6": ("..###..", ".##....", "##.....", "##.....", "######.",
          "##...##", "##...##", "##...##", ".#####."),
    "7": ("#######", "##...##", ".....##", "....##.", "...##..",
          "..##...", "..##...", "..##...", "..##..."),
    "8": (".#####.", "##...##", "##...##", "##...##", ".#####.",
          "##...##", "##...##", "##...##", ".#####."),
    "9": (".#####.", "##...##", "##...##", "##...##", ".######",
          ".....##", ".....##", "....##.", ".####.."),
}
_GLYPH_LOOKUP = {}
for _key, _pat in _NINE_ROW_DIGIT_GLYPHS.items():
    _GLYPH_LOOKUP[_pat] = _key[0]
# Title-bar punctuation (trimmed ink boxes from the calibrated clock).
_TITLE_PUNCT = {
    (".##", ".##", ".##", "##."): ",",
    ("##", "##"): ".",
    ("##", "##", "..", "..", "..", "##", "##"): ":",
}
_GLYPH_LOOKUP.update(_TITLE_PUNCT)


def _glyph_pattern(frame: Frame, x0: int, x1: int, y0: int, y1: int, match):
    """Return a trimmed tuple of '#'/'.' rows for one x-column glyph group."""
    rows = []
    for y in range(y0, y1 + 1):
        line = []
        for x in range(x0, x1 + 1):
            i = x * 3
            line.append("#" if match(frame.rows[y][i], frame.rows[y][i + 1],
                                     frame.rows[y][i + 2]) else ".")
        rows.append("".join(line))
    while rows and set(rows[0]) == {"."}:
        rows.pop(0)
    while rows and set(rows[-1]) == {"."}:
        rows.pop()
    while rows and all(r[0] == "." for r in rows):
        rows = [r[1:] for r in rows]
    while rows and all(r[-1] == "." for r in rows):
        rows = [r[:-1] for r in rows]
    return tuple(rows)


def read_title_year(frame: Frame):
    """OCR the floating-point year value from the title bar clock text.

    Works on the 9-row UI font used for the world title line (e.g.
    ``Random World : 75,000,000.0 Years`` or ``Earth : 4,500,001,993.0
    Years``).  Returns a float (or None when the title is not legible)."""
    if frame is None:
        return None

    def white(r, g, b):
        return r >= 240 and g >= 240 and b >= 240

    x_limit = min(450, frame.w)
    y_limit = min(39, frame.h)
    cols = [x for x in range(0, x_limit)
            if any(white(frame.rows[y][x * 3], frame.rows[y][x * 3 + 1],
                         frame.rows[y][x * 3 + 2]) for y in range(28, y_limit))]
    groups = []
    for x in cols:
        if groups and x == groups[-1][1] + 1:
            groups[-1][1] = x
        else:
            groups.append([x, x])
    tokens = []
    prev_end = None
    for a, b in groups:
        p = _glyph_pattern(frame, a, b, 28, 38, white)
        ch = _GLYPH_LOOKUP.get(p)
        if ch is None:
            ch = "W" if b - a + 1 > 2 else "?"
        if prev_end is not None and a - prev_end >= 8:
            tokens.append(" ")
        tokens.append(ch)
        prev_end = b
    text = "".join(tokens)
    m = re.search(r":\s*([0-9][0-9,]*(?:\.[0-9]+)?)", text)
    if not m:
        return None
    try:
        return float(m.group(1).replace(",", ""))
    except ValueError:
        return None


def read_status_population(frame: Frame):
    """OCR the Technology Report status-panel Population line (millions).

    fn_128C1 draws the report in blue (85,85,255) 9-row text; the Population
    value digits sit after the ``Population:`` label on rows y=91..99 of the
    report window.  Returns the integer million count or None."""
    if frame is None:
        return None

    def blue(r, g, b):
        return r == 85 and g == 85 and b == 255

    x1 = min(560, frame.w)
    y1 = min(100, frame.h)
    if frame.h <= 99:
        return None
    cols = [x for x in range(300, x1)
            if any(blue(frame.rows[y][x * 3], frame.rows[y][x * 3 + 1],
                         frame.rows[y][x * 3 + 2]) for y in range(91, y1))]
    groups = []
    for x in cols:
        if groups and x == groups[-1][1] + 1:
            groups[-1][1] = x
        else:
            groups.append([x, x])
    runs = []
    cur = []
    prev_digit_end = None
    for a, b in groups:
        p = _glyph_pattern(frame, a, b, 91, 99, blue)
        ch = _GLYPH_LOOKUP.get(p)
        if ch is not None and ch.isdigit():
            if cur and prev_digit_end is not None and a - prev_digit_end <= 2:
                cur.append(ch)
            else:
                if cur:
                    runs.append(cur)
                cur = [ch] if a > 312 else []
            prev_digit_end = b
        else:
            if cur:
                runs.append(cur)
                cur = []
            prev_digit_end = b
    if cur:
        runs.append(cur)
    for run in runs:
        if run:
            return int("".join(run))
    return None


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
    holds: int = 0
    game_seconds: float = 0.0   # length on the game's clock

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


HANG_SECONDS = 300      # allowance for slow hosts before a run is killed


def run_scenario(name, keys, mouse, snaps, seconds, exe, game_dir, extra=None,
                 prepare=None, holds=(), options=()):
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
    env.update(test_clock.env())
    env.update(test_settings.env(name))
    env.pop("SIMEARTH_SCRIPT_HOLDS", None)
    if holds:
        env["SIMEARTH_SCRIPT_HOLDS"] = holds_script(holds)
    if extra:
        env.update(extra)
    for k in ("SIMEARTH_KEYS", "SIMEARTH_KEY_PERIOD"):
        env.pop(k, None)
    log_path = run_dir / "run.log"
    t0 = time.time()
    with open(log_path, "wb") as lf:
        try:
            rc = subprocess.call([str(exe), "--game-dir", game_dir, *options],
                                 cwd=str(run_dir), stdout=lf,
                                 stderr=subprocess.STDOUT, env=env,
                                 timeout=seconds + HANG_SECONDS)
        except subprocess.TimeoutExpired:
            rc = -1     # hung without polling, so its own watchdog never ran
    elapsed = time.time() - t0
    raw = log_path.read_bytes()
    text = raw.decode("utf-16-le", errors="ignore") if raw[:2] == b"\xff\xfe" else raw.decode(
        "utf-8", errors="replace")
    if "booting recompiled SimEarth" not in text:
        text = raw.decode("latin-1", errors="replace")
    return Run(name, rc, text, run_dir, elapsed, len(holds),
               max(elapsed, seconds))


BAD_LOG_PATTERNS = [
    (r"\[disp\]\s+(?:ovl\d+\s+)?MISS", "dispatch miss"),
    (r"\[DOS\] unhandled INT 21h", "unhandled INT 21h"),
    (r"\[INT10\] unhandled", "unhandled INT 10h"),
    (r"\[INT16\] unhandled", "unhandled INT 16h"),
    (r"\[MOUSE\] unhandled", "unhandled INT 33h"),
    (r"\[INT [0-9A-F]{2}\].*unhandled", "unhandled INT vector"),
    (r"\[PORT\] (?:in|out)", "unhandled port I/O"),
    (r"\[chkstk\] FAIL", "stack probe failure"),
    (r"\[HOST\] shortcut default .* key of the game", "game key as shortcut"),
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


def check_holds(c: Checker, run: Run):
    """Every script hold must have been reached and come true."""
    done = re.findall(r"^\[SCRIPT\] hold (\S+) (\d+)ms\r?$", run.text, re.M)
    stuck = re.findall(r"^\[SCRIPT\] (?:hold \S+ never came true.*|still waiting.*)",
                       run.text, re.M)
    c.need(not stuck, f"{run.name}: {'; '.join(x.strip() for x in stuck)}")
    c.need(len(done) == run.holds,
           f"{run.name}: {len(done)} of {run.holds} script holds came true")
    slow = [f"{name} {ms}ms" for name, ms in done if int(ms) >= 1000]
    if slow:
        c.note(f"{run.name} waited for " + ", ".join(slow))


def common_boot_checks(c: Checker, run: Run, expect_rc=(3,), require_boot=True):
    check_holds(c, run)
    c.need(run.rc in expect_rc, f"exit code {run.rc} not in {expect_rc}")
    if require_boot:
        c.need("booting recompiled SimEarth" in run.text, "missing boot banner")
        c.need("[VIDEO] mode 10" in run.text, "did not set EGA mode 10h")
        c.need("[OVL] load 0" in run.text, "overlay 0 was never loaded")
        c.need(("[PIT] port61=23" in run.text and "ch2 divisor=4096" in run.text) or
               "[disp] 22C9:0596 -> (resident)" in run.text,
               "sound driver did not initialize")
    c.need("run-time error" not in run.text and "stack overflow" not in run.text,
           "guest CRT reported an error/stack overflow")
    for pat, label in BAD_LOG_PATTERNS:
        hits = re.findall(pat, run.text)
        c.need(not hits, f"{label} x{len(hits)}")
    if run.rc == 3:
        c.need("[watchdog]" in run.text, "watchdog exit without watchdog message")


def window_titles(run: Run) -> list[str]:
    """Host window titles in order, from the traced title updates."""
    return re.findall(r'^\[HOST\] title="(.*)"\r?$', run.text, re.M)


def check_window_titles(c: Checker, run: Run) -> list[str]:
    """Common title rules: static first, then only real changes, no paths."""
    titles = window_titles(run)
    c.need(titles[:1] == ["Lovelock"],
           f"title was not static before a planet existed: {titles[:1]}")
    c.need(len(titles) > 1, "title never showed the planet")
    c.need(all(a != b for a, b in zip(titles, titles[1:])),
           "title was set again without a change")
    c.need(not any("\\" in t or "/" in t for t in titles),
           "title contains a path separator")
    # Sampled at 4 Hz, so it can never track the frame rate.
    c.need(len(titles) <= run.game_seconds * 4 + 2,
           f"{len(titles)} title updates in {run.game_seconds:.1f}s")
    return titles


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


def scenario_help_wheel(args, verbose):
    """Host mouse wheel scrolls the open Help window only while the pointer
    hovers over it: outside/top-clamped/bottom-clamped/hidden wheels are
    ignored, 3-line down/up steps round-trip, and huge deltas clamp to the
    first/last page without writing the guest's 0xFFFF unscrollable marker."""
    name = "help_wheel"
    help_box = (103, 116, 513, 287)
    keys = keys_script([(1500, KEY_ENTER), (7500, KEY_ENTER)])
    wheels = wheel_script([
        (3200, 600, 180, -1),   # outside Help to the right: ignored
        (3500, 320, 60, -1),    # above Help (menu bar area): ignored
        (4000, 320, 180, 1),    # inside at top: clamps to 0, no call
        (4400, 320, 180, -1),   # line 0 -> 3
        (4900, 320, 180, -1),   # line 3 -> 6
        (5400, 320, 180, 1),    # line 6 -> 3 (round trip)
        (5900, 504, 180, -10),  # scrollbar column: clamp to last page 16
        (6400, 320, 180, -1),   # already at bottom: no call
        (6900, 320, 180, 20),   # back to line 0 in one step
        (9400, 320, 180, -1),   # Help hidden/closed after Enter: ignored
        (9700, 150, 130, -1),   # same, inside old Help rect: ignored
    ])
    snaps = snaps_script([
        (2900, "base"),
        (3900, "outside"),
        (4300, "top_noop"),
        (4750, "down1"),
        (5250, "down2"),
        (5750, "up1"),
        (6250, "bottom"),
        (6750, "bottom_noop"),
        (7250, "top"),
        (9100, "closed"),
        (10100, "closed_after"),
    ])
    run = run_scenario(name, keys, "0:600:340:0", snaps, 12,
                       args.exe, args.game_dir,
                       extra={"SIMEARTH_WHEEL_SCRIPT": wheels})
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    c.need(run.text.count("[INPUT] key 1C0D") >= 2,
           "Enter keys to open/close Help were not both delivered")
    for x, y, d in ((600, 180, -1), (320, 60, -1), (320, 180, 1),
                    (504, 180, -10), (320, 180, 20), (150, 130, -1)):
        c.need(run.has_input(f"[INPUT] wheel {x},{y} delta={d}"),
               f"scripted wheel {x},{y} delta={d} was not delivered")

    steps = [(int(a), int(b)) for a, b in re.findall(
        r"\[HOST\] help wheel \d+,\d+ delta=-?\d+ line (\d+)->(\d+)/\d+",
        run.text)]
    c.note(f"help wheel transitions: {steps}")
    c.need(steps == [(0, 3), (3, 6), (6, 3), (3, 16), (16, 0)],
           f"unexpected Help wheel scroll transitions: {steps}")
    c.need(len(re.findall(r"\[HOST\] help wheel ", run.text)) ==
           len(steps),
           "malformed [HOST] help wheel trace line")

    frames = {n: run.snap(n) for n in (
        "base", "outside", "top_noop", "down1", "down2", "up1",
        "bottom", "bottom_noop", "top", "closed", "closed_after")}
    c.need(all(v is not None for v in frames.values()),
           "missing Help wheel snapshot")
    if all(v is not None for v in frames.values()):
        def d(a, b, box=help_box):
            return diff_pixels(frames[a], frames[b], box)
        d_outside = d("base", "outside")
        d_top_noop = d("base", "top_noop")
        d_down1 = d("base", "down1")
        d_down2 = d("down1", "down2")
        d_up1 = d("down1", "up1")
        d_bottom = d("up1", "bottom")
        d_bottom_noop = d("bottom", "bottom_noop")
        d_top = d("base", "top")
        d_close = d("base", "closed", (0, 60, 640, 350))
        d_closed_after = d("closed", "closed_after")
        c.note(
            "Help wheel diffs: outside={} top_noop={} down1={} down2={} "
            "up1_roundtrip={} bottom={} bottom_noop={} top_roundtrip={} "
            "close={} hidden_wheel={}".format(
                d_outside, d_top_noop, d_down1, d_down2, d_up1, d_bottom,
                d_bottom_noop, d_top, d_close, d_closed_after))
        c.need(d_outside == 0, f"wheel outside Help changed Help ({d_outside})")
        c.need(d_top_noop == 0,
               f"wheel up at top changed Help ({d_top_noop})")
        c.need(d_down1 > 1000,
               f"wheel down did not scroll Help ({d_down1})")
        c.need(d_down2 > 1000,
               f"second wheel down did not scroll further ({d_down2})")
        c.need(d_up1 == 0,
               f"wheel up did not round-trip to line 3 ({d_up1})")
        c.need(d_bottom > 1000,
               f"large wheel delta did not reach last page ({d_bottom})")
        c.need(d_bottom_noop == 0,
               f"wheel down at bottom changed Help ({d_bottom_noop})")
        c.need(d_top == 0,
               f"large wheel up did not return to top ({d_top})")
        c.need(d_close > 10000,
               f"second Enter did not close Help ({d_close})")
        c.need(d_closed_after < 1000,
               f"wheel after Help closed changed screen ({d_closed_after})")
        hashes = {n: frames[n].region_hash(help_box)
                  for n in ("base", "down1", "down2", "bottom")}
        c.need(len(set(hashes.values())) == 4,
               f"Help scroll states are not distinct: {hashes}")
    return c, run


def scenario_wheel_windows(args, verbose):
    """The wheel zooms the Edit map through Compress Edit Screen and scrolls
    the Tutorial, Save and Load lists.  Repeated notches never toggle back,
    windows without a wheel action ignore it, and clicks still work after."""
    name = "wheel_windows"
    c = Checker(name, verbose)

    def many_saves(run_dir):
        for i in range(20):
            (run_dir / f"wheel{i:02d}.pla").write_bytes(b"")

    def list_steps(run, win):
        return [(int(a), int(b), int(m)) for a, b, m in re.findall(
            rf"\[HOST\] list wheel win={win} \S+ delta=-?\d+ "
            r"line (\d+)->(\d+)/(\d+)", run.text)]

    edit = (64, 42, 416, 76)            # the strip above the Map window
    whole = (66, 60, 414, 316)
    tutorial = (240, 196, 624, 350)
    files = (137, 156, 327, 302)

    mouse = new_world_flow_mouse()
    mouse.extend(click_events(15000, 300, 34))          # raise the Edit window
    mouse.append("15400:620:30:0")
    mouse.extend(click_events(20500, 520, 84))          # raise the Map window
    mouse.append("20900:620:30:0")
    mouse.extend(drag_events(21600, 70, 8, 95, 112))    # Windows -> Tutorial
    mouse.append("22300:20:340:0")
    mouse.extend(click_events(26000, 520, 84))          # Map over Tutorial
    mouse.append("26400:20:340:0")
    mouse.extend(drag_events(28000, 10, 8, *FILE_SAVE_AS))
    mouse.append("29000:620:30:0")
    mouse.extend(click_events(32500, *SAVE_AS_DIALOG_CANCEL))
    wheels = wheel_script([
        (13800, 200, 60, -1),                       # Edit, behind the Map
        (16500, 200, 150, -1),                      # already zoomed out
        (16700, 200, 150, 1), (16700, 200, 150, 1), (16700, 200, 150, 1),
        (17800, 200, 150, -1), (17820, 200, 150, -1),
        (19000, 200, 150, 1),
        (19400, 200, 150, -1), (19400, 200, 150, 1),    # there and back
        (20000, 40, 150, -1),                       # Edit tool panel
        (21200, 300, 200, -1), (21250, 300, 200, 1),    # Map window
        (23200, 400, 260, -1), (23700, 400, 260, -1),   # Tutorial
        (24200, 400, 260, 2), (24700, 400, 260, -200),
        (25200, 400, 260, 200),
        (27000, 612, 260, -1),                      # Tutorial, overlapped
        (30000, 200, 220, -1), (30500, 200, 220, -50),  # Save list
        (31000, 200, 220, 50),
    ])
    snaps = snaps_script([
        (13600, "near"), (14800, "far"), (16300, "far_front"),
        (17600, "near_front"), (18800, "far_again"), (19900, "near_again"),
        (20400, "panel"), (21150, "map"), (21500, "map_wheel"),
        (23100, "tut0"), (23600, "tut3"), (24600, "tut_top"),
        (25100, "tut_end"), (25800, "tut_back"),
        (26900, "under"), (27500, "under_wheel"),
        (29900, "save0"), (30400, "save3"), (30900, "save_end"),
        (31400, "save_back"), (33500, "closed"),
    ])
    run = run_scenario(name, keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)]),
                       mouse_script(mouse), snaps, 34, args.exe, args.game_dir,
                       extra={"SIMEARTH_WHEEL_SCRIPT": wheels},
                       prepare=many_saves,
                       holds=[*BOOT_HOLDS, (5400, "window:30"), (6200, "window:6"),
                              (7600, "window:12"), (10800, "intro"),
                              (12200, "planet"), (12450, "menu-open"),
                              (13500, "paused"), (16200, "window:0"),
                              (21100, "window:1"), (21750, "menu-open"),
                              (23000, "window:20"), (26800, "window:1"),
                              (28150, "menu-open"), (29800, "window:24"),
                              (33400, "window:1")])
    common_boot_checks(c, run)
    zooms = re.findall(r"\[HOST\] edit wheel \S+ delta=-?\d+ "
                       r"compress (\d)->(\d)", run.text)
    c.note(f"edit zoom steps: {zooms}")
    c.need(zooms == [("0", "1"), ("1", "0")] * 3,
           f"unexpected Edit zoom steps: {zooms}")
    for win, label in ((20, "Tutorial"), (24, "Save")):
        steps = list_steps(run, win)
        c.note(f"{label} steps: {steps}")
        end = steps[-1][2] if steps else 0
        want = [(0, 3, end), (3, 6, end), (6, 0, end), (0, end, end),
                (end, 0, end)] if win == 20 else \
               [(0, 3, end), (3, end, end), (end, 0, end)]
        c.need(end > 3 and steps == want,
               f"unexpected {label} scroll steps: {steps}")

    f = {n: run.snap(n) for n in (
        "near", "far", "far_front", "near_front", "far_again", "near_again",
        "panel", "map", "map_wheel", "tut0", "tut3", "tut_top", "tut_end",
        "tut_back", "under", "under_wheel", "save0", "save3", "save_end", "save_back", "closed")}
    missing = [n for n, v in f.items() if v is None]
    c.need(not missing, "missing snapshot: " + ", ".join(missing))
    if not missing:
        for a, b, box, changed in (
                ("near", "far", edit, True),
                ("far_front", "near_front", whole, True),
                ("far_front", "far_again", whole, False),
                ("near_front", "near_again", whole, False),
                ("near_again", "panel", whole, False),
                ("near_again", "map", whole, True),
                ("map", "map_wheel", whole, False),
                ("tut0", "tut3", tutorial, True),
                ("tut0", "tut_top", tutorial, False),
                ("tut3", "tut_end", tutorial, True),
                ("tut0", "tut_back", tutorial, False),
                ("under", "under_wheel", (66, 60, 640, 350), False),
                ("save0", "save3", files, True),
                ("save3", "save_end", files, True),
                ("save0", "save_back", files, False),
                ("save_back", "closed", files, True)):
            d = diff_pixels(f[a], f[b], box)
            c.note(f"{a} -> {b}: {d} px")
            c.need(d > 100 if changed else d < 60,
                   f"{a} -> {b} should {'' if changed else 'not '}change ({d})")

    # Load Planet on a 960x528 canvas, where dialogs move by 208 and 63 pixels
    # (126 for the question), with the pointer below the native 350 rows.
    mouse = ["0:600:340:0"]
    mouse.extend(drag_events(3600, 10, 8, *FILE_LOAD))
    mouse.extend(click_events(5600, DLG_CONTINUE[0] + 208,
                              DLG_CONTINUE[1] + 126))
    mouse.append("6000:620:30:0")
    files = tuple(v + d for v, d in zip(files, (208, 63, 208, 63)))
    load = run_scenario(
        name + "_load", keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)]),
        mouse_script(mouse),
        snaps_script([(7400, "load0"), (8000, "load3"), (8600, "load_back")]),
        10, args.exe, args.game_dir,
        extra={"SIMEARTH_VIRTUAL_SCRIPT": "3000:960x528",
               "SIMEARTH_WHEEL_SCRIPT": wheel_script(
                   [(7600, 408, 360, -1), (8200, 408, 360, 1)])},
        prepare=many_saves,
        holds=[*BOOT_HOLDS, (5500, "window:30"), (7300, "window:23")])
    common_boot_checks(c, load)
    steps = list_steps(load, 23)
    c.note(f"Load steps: {steps}")
    c.need(load.has_input("[INPUT] wheel 408,360 delta=-1"),
           "wheel position was cut to the native 640x350 screen")
    c.need([s[:2] for s in steps] == [(0, 3), (3, 0)],
           f"unexpected Load scroll steps: {steps}")
    f = [load.snap(n) for n in ("load0", "load3", "load_back")]
    c.need(all(f), "missing Load snapshot")
    if all(f):
        moved, back = diff_pixels(f[0], f[1], files), diff_pixels(f[0], f[2], files)
        c.note(f"Load list moved {moved} px, back {back} px")
        c.need(moved > 100 and back < 60,
               f"Load list did not scroll and return ({moved}, {back})")

    # Help partly behind the Edit window, then brought back to the front.
    mouse = ["0:600:340:0"]
    mouse.extend(click_events(3000, 300, 34))           # raise Edit
    mouse.append("3400:620:30:0")
    mouse.extend(click_events(5400, 460, 124))          # raise Help
    mouse.append("5800:620:30:0")
    cover = run_scenario(
        name + "_help", keys_script([(1500, KEY_ENTER)]), mouse_script(mouse),
        snaps_script([(2800, "open"), (4200, "covered"),
                      (5100, "covered_wheel"), (6500, "raised"),
                      (7300, "scrolled")]),
        8, args.exe, args.game_dir,
        extra={"SIMEARTH_WHEEL_SCRIPT": wheel_script(
            [(4500, 460, 200, -1), (6700, 460, 200, -1)])},
        holds=[(1400, "window:7"), (2700, "window:26"), (4100, "window:0"),
               (6400, "window:26")])
    common_boot_checks(c, cover)
    steps = re.findall(r"\[HOST\] help wheel (\S+) delta=-1 line (\d+)->(\d+)",
                       cover.text)
    f = {n: cover.snap(n) for n in ("open", "covered", "covered_wheel",
                                    "raised", "scrolled")}
    c.need(all(f.values()), "missing covered Help snapshot")
    if all(f.values()):
        front, pane = (66, 60, 416, 316), (104, 132, 496, 286)
        raised = diff_pixels(f["open"], f["covered"], front)
        # The Edit map turns by itself without a planet, so look for the white
        # background of Help text where Edit covers the pane.
        before, painted = (
            sum(f[n].rows[y][x * 3:x * 3 + 3] == b"\xff\xff\xff"
                for y in range(132, 286) for x in range(104, 416))
            for n in ("covered", "covered_wheel"))
        same = diff_pixels(f["open"], f["raised"], pane)
        moved = diff_pixels(f["raised"], f["scrolled"], pane)
        c.note(f"covered Help: steps {steps}, Edit raised {raised} px, painted "
               f"over {before} -> {painted} px, Help changed {same} px, scrolled {moved} px")
        c.need(raised > 5000, f"Edit did not cover Help ({raised})")
        c.need(before < 1000 and painted < 1000,
               f"covered Help painted over Edit ({before} -> {painted})")
        c.need(same < 60, f"covered Help did not stay at the top ({same})")
        c.need(moved > 1000, f"raised Help did not scroll ({moved})")
    c.need(steps == [("460,200", "0", "3")],
           f"unexpected Help steps while covered and raised: {steps}")

    # Notches while Help is dragged, first with the button held, then with the
    # move left running by a quick click; last, with a menu open over Help.
    mouse = ["0:600:340:0", "3000:300:124:0", "3200:300:124:1",
             "3500:320:140:1", "4500:320:140:0", "5600:320:140:1",
             "5640:320:140:0", "6000:300:124:0", "7500:300:124:1",
             "7700:300:124:0", "9000:70:8:0", "9200:70:8:1", "9400:80:40:1",
             "11200:600:8:1", "11400:600:8:0", "11600:600:340:0"]
    busy = run_scenario(
        name + "_busy", keys_script([(1500, KEY_ENTER)]), mouse_script(mouse),
        snaps_script([(8900, "before"), (12200, "after")]), 13,
        args.exe, args.game_dir,
        extra={"SIMEARTH_WHEEL_SCRIPT": wheel_script(
            [(t, 320, 200, -1) for t in (2500, 4000, 5000, 6800, 8500, 10400)])},
        holds=[(1400, "window:7"), (2400, "window:26"), (9350, "menu-open"),
               (12100, "menu-closed")])
    common_boot_checks(c, busy)
    events = re.findall(r"\[HOST\] (?:help wheel .* line (\d+->\d+)|"
                        r"window drag (begin|end))|\[INPUT\] (wheel) ", busy.text)
    events = ["".join(e) for e in events]
    c.note(f"wheel during window moves: {events}")
    c.need(events == ["wheel", "0->3", "begin", "wheel", "end", "wheel", "3->6",
                      "begin", "wheel", "end", "wheel", "6->9", "wheel"],
           f"unexpected wheel steps around moves and menus: {events}")
    f = [busy.snap(n) for n in ("before", "after")]
    c.need(all(f), "missing menu snapshot")
    if all(f):
        d = diff_pixels(f[0], f[1], (100, 134, 480, 284))
        c.note(f"Help after a menu closed over it: {d} px changed")
        c.need(d < 60, f"Help changed under the menu ({d})")

    # A notch over the exposed Edit map must not answer the open question.
    mouse = ["0:600:340:0"]
    mouse.extend(drag_events(3600, 10, 8, *FILE_NEW_PLANET))
    mouse.append("4600:600:340:0")
    mouse.extend(click_events(7400, *DLG_CONTINUE))
    ask = run_scenario(
        name + "_question", keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)]),
        mouse_script(mouse), snaps_script([(5600, "ask"), (6900, "still")]),
        9, args.exe, args.game_dir,
        extra={"SIMEARTH_WHEEL_SCRIPT": wheel_script([(6000, 200, 60, -1)])},
        holds=[*BOOT_HOLDS, (5500, "window:30"), (8500, "window:6")])
    common_boot_checks(c, ask)
    c.need(ask.has_input("[INPUT] wheel 200,60 delta=-1"), "no notch at the question")
    c.need("[HOST] edit wheel" not in ask.text, "zoomed behind the question")
    c.need("[COPYPROT]" in ask.text, "Continue did not answer the question")
    f = [ask.snap(n) for n in ("ask", "still")]
    c.need(all(f), "missing question snapshot")
    if all(f):
        d = diff_pixels(f[0], f[1], (100, 100, 453, 177))
        c.note(f"question after a notch: {d} px changed")
        c.need(d < 300, f"the notch closed the question ({d})")  # caret blinks
    return c, run


def scenario_window_drag(args, verbose):
    """Dragging a window by its title bar moves the whole window image with
    the pointer, repaints what it uncovers, and drops to the same screen as
    the original outline drag (SIMEARTH_WINDOW_DRAG=outline)."""
    name = "window_drag"
    dx, dy = 32, 16
    map_rect = (87, 76, 601, 331)

    def drag(t, a, b):
        (x0, y0), (x1, y1) = a, b
        return ([f"{t}:{x0}:{y0}:0", f"{t + 150}:{x0}:{y0}:1"] +
                [f"{t + 200 + i * 50}:{x0 + (x1 - x0) * i // 10}:"
                 f"{y0 + (y1 - y0) * i // 10}:1" for i in range(1, 11)] +
                [f"{t + 2600}:{x1}:{y1}:0"])

    # Snapshots sit well clear of the presses/releases around them: a loaded
    # host can deliver either several hundred ms late.
    mouse = new_world_flow_mouse()
    mouse.extend(drag(15000, (300, 84), (300 + dx, 84 + dy)))   # map window
    mouse.extend(slow_drag_events(19500, 70, 8, 80, 55))        # open Globe
    mouse.extend(drag(21500, (300, 103), (560, 300)))           # off screen
    mouse.extend(drag(26000, (560, 300), (300, 140)))           # and back
    snaps = snaps_script([
        (14000, "base"), (16500, "map_held"), (18700, "map_drop"),
        (23000, "off_held"), (25200, "off_drop"),
        (27500, "back_held"), (29700, "back_drop")])

    def one(mode):
        return run_scenario(f"{name}_{mode}", "", ";".join(mouse), snaps, 31,
                            args.exe, args.game_dir,
                            extra={"SIMEARTH_WINDOW_DRAG": mode})

    if args.jobs > 1:
        with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
            live, outline = pool.map(one, ("live", "outline"))
    else:
        live, outline = one("live"), one("outline")

    c = Checker(name, verbose)
    common_boot_checks(c, live)
    common_boot_checks(c, outline)
    begins = re.findall(r"window drag begin id=(\d+) .*onscreen=(-?\d+),(-?\d+)",
                        live.text)
    ends = re.findall(r"window drag end (-?\d+),(-?\d+) -> (-?\d+),(-?\d+)",
                      live.text)
    c.note(f"live drags: {begins} {ends}")
    c.need(len(begins) == 3 and len(ends) == 3,
           f"expected 3 live drags, saw {len(begins)}/{len(ends)}")
    c.need("window drag" not in outline.text,
           "SIMEARTH_WINDOW_DRAG=outline still used live dragging")
    if len(begins) == 3 and len(ends) == 3:
        c.need(ends[0] == ("87", "76", str(87 + dx), str(76 + dy)),
               f"map window moved to an unexpected position: {ends[0]}")
        c.need(begins[2][1:] != ("0", "0"),
               "off-screen Globe was not captured from an on-screen position")

    names = ("base", "map_held", "map_drop", "off_held", "off_drop",
             "back_held", "back_drop")
    L = {n: live.snap(n) for n in names}
    O = {n: outline.snap(n) for n in names}
    if not c.need(all(L.values()) and all(O.values()),
                  "missing window drag snapshot"):
        return c, live

    def shifted_diff(frames):
        """Map-window pixels that did not travel with the drag."""
        x0, y0, x1, y1 = map_rect
        bad = 0
        for y in range(y0, y1):
            a = frames["base"].rows[y]
            b = frames["map_held"].rows[y + dy]
            bad += sum(a[x * 3:x * 3 + 3] != b[(x + dx) * 3:(x + dx) * 3 + 3]
                       for x in range(x0, x1))
        return bad

    live_shift, outline_shift = shifted_diff(L), shifted_diff(O)
    c.note(f"map pixels not following the pointer: live={live_shift} "
           f"outline={outline_shift}")
    # Only the two software-cursor images may differ in the live frame.
    c.need(live_shift < 1500,
           f"held window is not the full window image ({live_shift})")
    c.need(outline_shift > 20000,
           f"outline mode moved the window contents ({outline_shift})")
    full = (0, 0, 640, 350)
    held_drop = diff_pixels(L["map_held"], L["map_drop"], full)
    c.note(f"live map held-vs-drop: {held_drop}")
    c.need(held_drop < 1500,
           f"held frame differs from the dropped window ({held_drop})")
    for n in ("map_drop", "off_drop", "back_drop"):
        d = diff_pixels(L[n], O[n], full)
        c.note(f"{n} live-vs-outline: {d}")
        # The Globe keeps spinning, so allow its animation phase to differ.
        c.need(d < 5000, f"{n}: live drag left a different screen ({d})")
    return c, live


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
    key_list = [(1200, KEY_ENTER), (2400, KEY_ENTER)]
    mouse = ["0:600:340:0"]
    t = 3800
    # With the Terrain Map on top, the guest (fn_04CA4) repaints it every 18
    # timer ticks (~990ms), counted from the repaint that closes a menu.  The
    # view rectangle is missing for part of each repaint (up to ~650 pixels),
    # and snapshots are taken from another thread.  So sample the closed state
    # at several points of that cycle and use the one closest to the base:
    # a menu that stayed open covers all of them.  The base comes after an
    # Enter that has the same effect, so it must match a second sample.
    spacing = 3000
    closed_delays = (500, 750, 1250)
    # Script time must not pass Help before the base snapshots at 2900.
    holds = [*BOOT_HOLDS[:2], (2850, "window:1")]
    snaps = [(2400 + delay, f"base{delay}") for delay in closed_delays]
    # Click/press a title to open its dropdown; releasing the mouse must leave
    # it open (same sticky behavior as keyboard Space), and Escape closes it.
    for label, x, y in MENU_TITLES:
        mouse += [
            f"{t}:{x}:{y}:0",
            f"{t + 100}:{x}:{y}:1",
        ]
        holds.append((t + 700, "menu-open"))
        snaps.append((t + 750, label))
        mouse += [
            f"{t + 1000}:{x}:{y}:0",
        ]
        snaps.append((t + 1500, label + "_released"))
        key_list.append((t + 1650, KEY_ESC))
        holds.append((t + 2100, "menu-closed"))
        for delay in closed_delays:
            snaps.append((t + 1650 + delay, f"{label}_closed{delay}"))
        t += spacing
    # After the Speed dropdown order snap above, select the new top
    # Uncapped item (press-drag-release from the Speed title) and verify
    # the host enters uncapped speed mode.
    mouse += slow_drag_events(t + 200, *SPEED_TITLE, *SPEED_ITEMS["uncapped"])
    mouse.append(f"{t + 1400}:600:340:0")
    run = run_scenario(name, keys_script(key_list), mouse_script(mouse),
                       snaps_script(snaps), int(t / 1000) + 3,
                       args.exe, args.game_dir, holds=holds)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    bases = [run.snap(f"base{delay}") for delay in closed_delays]
    base = next((a for i, a in enumerate(bases) for b in bases[i + 1:]
                 if diff_pixels(a, b) == 0), None)
    c.need(base is not None, "no two base snapshots match (missing or not settled)")
    hashes = []
    for label, x, y in MENU_TITLES:
        opened = run.snap(label)
        released = run.snap(label + "_released")
        closed = [run.snap(f"{label}_closed{delay}") for delay in closed_delays]
        if base is None or opened is None or released is None or None in closed:
            c.need(False, f"missing snapshots for menu {label}")
            continue
        d_open = diff_pixels(base, opened, (0, 60, 640, 350))
        d_stays = diff_pixels(base, released, (0, 60, 640, 350))
        closed_diffs = [diff_pixels(base, f, (0, 60, 640, 350)) for f in closed]
        d_closed = min(closed_diffs)
        hs = opened.region_hash((0, 60, 640, 350))
        hashes.append(hs)
        c.note(f"{label:8s} open_diff={d_open:6d} released_diff={d_stays:6d} "
               f"closed_diffs={closed_diffs} hash={hs[:10]}")
        # Models/Graphs have compact dropdowns in no-game state (~2k/~1.1k
        # pixels in DOSBox); the other four are larger.  All must be visible,
        # stay visible after releasing the mouse, and close on Escape.
        c.need(d_open > 800, f"menu title {label} did not open a dropdown (diff {d_open})")
        c.need(d_stays > 800,
               f"releasing menu title {label} closed the dropdown (diff {d_stays})")
        c.need(d_closed < 300,
               f"closing menu title {label} with Escape failed (diffs {closed_diffs})")
        c.need(run.has_input(f"mouse {x},8 buttons=1"),
               f"mouse press on menu {label} not delivered")
    c.need(len(set(hashes)) == len(MENU_TITLES),
           f"menu dropdowns not all distinct ({len(set(hashes))}/{len(MENU_TITLES)})")
    speed_order = read_speed_menu_order(run.snap("speed"))
    c.note(f"Speed menu top-to-bottom order: {speed_order}")
    c.need(speed_order == SPEED_MENU_ORDER,
           f"Speed menu must list fastest option first "
           f"({speed_order} != {SPEED_MENU_ORDER})")
    c.need(run.has_input("mouse 400,28 buttons=1"),
           "Speed -> Uncapped selection not delivered")
    c.need("[HOST] speed=uncapped" in run.text,
           "Uncapped selection did not engage the host speed code")
    return c, run


def bios_font_8x14() -> bytes:
    """The ROM glyph table the guest draws with in Mode E."""
    src = (ROOT / "src" / "recomp" / "bios_font.h").read_text(encoding="utf-8")
    body = re.search(r"bios_font_8x14\[[^\]]*\]\s*=\s*\{(.*?)\}\s*;", src, re.S)
    body = re.sub(r"/\*.*?\*/|//[^\n]*", "", body.group(1), flags=re.S)
    return bytes(int(v, 0) for v in re.findall(r"0x[0-9A-Fa-f]+|\d+", body))


def text_drawn_at(frame: Frame, text: str, x: int, y: int) -> bool:
    """True when `text` (CP437) is drawn at x,y in one ink on one background."""
    font = bios_font_8x14()
    ink, paper = set(), set()
    for col, ch in enumerate(text.encode("cp437")):
        for r in range(14):
            bits = font[ch * 14 + r]
            row = frame.rows[y + r]
            for b in range(8):
                px = (x + col * 8 + b) * 3
                (ink if bits & (0x80 >> b) else paper).add(bytes(row[px:px + 3]))
    return len(ink) == 1 and len(paper) == 1 and ink != paper


# Positions the guest itself computes for the Spanish labels: fn_0CE0D packs
# titles with a 3-column gap; fn_0D0F3 centres each list under its title.
MENU_ES_TITLES = [("Archivo", 0), ("Ventanas", 80), ("Modelos", 168),
                  ("Gráficos", 248), ("Opciones", 336), ("Velocidad", 424),
                  ("Sonido", 520)]
MENU_ES_FILE = ["Nuevo planeta", "Cargar planeta", "Guardar planeta",
                "Guardar como...", None, "Instantánea", None, "Salir"]
MENU_ES_OPTIONS = ["Ir a los eventos", "Actualizar en segundo plano",
                   "Comprimir pantalla de edición", "Música",
                   "Efectos de sonido", "Mensajes",
                   "Desplazamiento automático", None,
                   "Guardar opciones y ventanas"]


def scenario_menu_spanish(args, verbose):
    """--enhance menu-es: Spanish menu bar, File and Options drawn, laid out,
    clicked, check-marked and keyboard-selected by the guest's own menu code;
    menus without a translation stay English."""
    name = "menu_spanish"
    keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER),
                        (7600, KEY_ESC), (10600, KEY_ESC), (18600, KEY_ESC),
                        (21000, "1f73"), (22500, KEY_ENTER)])
    mouse = ["0:600:340:0"]
    for t, x in ((6000, 10), (9000, 180), (17000, 346), (19800, 10)):
        mouse += [f"{t}:{x}:8:0", f"{t + 200}:{x}:8:1", f"{t + 700}:{x}:8:0"]
    # Opciones -> Música (row 3): press the title, drag, release.
    mouse += ["12000:346:8:0", "12200:346:8:1", "13800:300:71:1",
              "14600:300:71:0", "15200:600:340:0"]
    mouse.sort(key=lambda ev: int(ev.split(":")[0]))
    snaps = snaps_script([(5000, "base"), (7300, "file"), (8600, "closed"),
                          (10300, "models"), (13000, "options"),
                          (18300, "options2")])
    run = run_scenario(name, keys, mouse_script(mouse), snaps, 27,
                       args.exe, args.game_dir,
                       extra={"SIMEARTH_ENHANCE": "menu-es"})
    c = Checker(name, verbose)
    common_boot_checks(c, run, expect_rc=(0,))
    c.need("[ENH] menu-es translated 21 labels" in run.text,
           "menu-es did not report its translation")
    shots = {s: run.snap(s) for s in ("base", "file", "closed", "models",
                                      "options", "options2")}
    missing = [s for s, f in shots.items() if f is None]
    c.need(not missing, f"missing snapshots {missing}")
    if missing:
        return c, run

    for label, x in MENU_ES_TITLES:
        c.need(text_drawn_at(shots["base"], label, x, 1),
               f"title {label!r} not drawn at x={x}")

    def rows(shot, labels, x, marks=None):
        for i, label in enumerate(labels):
            if label is None:
                continue
            mark = "\x10" if marks and i in marks else " "
            c.need(text_drawn_at(shots[shot], label, x + 8, 22 + 14 * i),
                   f"{shot}: row {i} {label!r} not drawn")
            if marks is not None:
                drawn = any(
                    shots[shot].rows[22 + 14 * i + r][(x + b) * 3:(x + b) * 3 + 3]
                    != shots[shot].rows[22 + 14 * i][x * 3:x * 3 + 3]
                    for r in range(14) for b in range(8))
                c.need(drawn == (mark == "\x10"),
                       f"{shot}: row {i} {label!r} check mark is {drawn}")

    rows("file", MENU_ES_FILE, 8)
    rows("options", MENU_ES_OPTIONS, 256, {1, 3, 4, 5, 6})
    rows("options2", MENU_ES_OPTIONS, 256, {1, 4, 5, 6})  # Música toggled off
    c.need(diff_pixels(shots["base"], shots["closed"], (0, 60, 640, 350)) < 300,
           "Escape did not close the translated File menu")
    # Models is not translated: English items under the Spanish title.
    c.need(any(text_drawn_at(shots["models"], "Geosphere", x, 22)
               for x in range(120, 260, 8)),
           "untranslated Models menu did not keep its English items")
    c.need("terminated via DOS exit code 0" in run.text,
           "S + Enter in the Archivo menu did not choose Salir")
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


def scenario_globe_scroll(args, verbose):
    """Issue #2 regression: rapidly drag inside the open Globe window.

    The unlifted ovl05_2C8A0 fallthrough at the end of ovl05_2C6A9 used to
    miss dispatch, skip its pop bp/retf epilogue, corrupt BP/SP and end in
    guest R6000 stack overflow + R6001 null pointer assignment with
    cascading garbage dispatch misses."""
    name = "globe_scroll"
    keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
    mouse = new_world_flow_mouse(pause_ms=None)
    mouse.extend(click_events(13000, 583, 306))
    t = 14200
    mouse.append(f"{t}:330:140:0")
    t += 50
    mouse.append(f"{t}:330:140:1")
    t += 50
    for i in range(300):
        x = 275 + (i * 17) % 109
        y = 118 + (i * 11) % 52
        mouse.append(f"{t}:{x}:{y}:1")
        t += 15
    mouse.append(f"{t}:330:140:0")
    snaps = snaps_script([(14100, "pre"), (16000, "drag")])
    run = run_scenario(name, keys, mouse_script(mouse), snaps, 22,
                       args.exe, args.game_dir)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    c.need(run.has_input("mouse 583,306 buttons=1"),
           "Globe button click not delivered")
    c.need("mouse 330,140 buttons=1" in run.text or
           "buttons=1 at 1" in run.text,
           "rapid Globe drag input not delivered")
    c.need("run-time error" not in run.text and
           "R6000" not in run.text and "R6001" not in run.text and
           "null pointer assignment" not in run.text and
           "stack overflow" not in run.text,
           "guest stack overflow or null pointer error during Globe drag")
    c.need("0 missed this run" in run.text,
           "dispatch miss report was not zero")
    c.need(not re.search(r"\[disp\]\s+(?:ovl\d+\s+)?MISS", run.text),
           "unexplained dispatch miss during Globe drag")
    irq = parse_irq_summary(run)
    c.need(irq is not None, "missing [IRQ] summary")
    if irq is not None:
        c.need(irq["unbalanced"] == 0,
               f"guest interrupt stack imbalance ({irq['unbalanced']})")
    pre = run.snap("pre")
    drag = run.snap("drag")
    c.need(pre is not None and drag is not None,
           "missing globe_scroll snapshots")
    if pre is not None and drag is not None:
        d_drag = diff_pixels(pre, drag, (0, 60, 640, 350))
        c.note(f"Globe drag frame diff={d_drag}")
        c.need(d_drag > 1000,
               f"Globe drag had no visible effect (diff {d_drag})")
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
                       extra={"SIMEARTH_TICK_BUDGET": "1",
                              # so a loop poll is a single iteration
                              "SIMEARTH_VCLOCK_LOOP_NS": "1000"})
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
        (14200, "sim1"),
        (16200, "sim2"),
    ])
    run = run_scenario(name, keys, mouse_script(mouse), snaps, 18,
                       args.exe, args.game_dir,
                       holds=[*BOOT_HOLDS, (4900, "window:30"), (6000, "window:6"),
                              (7600, "window:12"), (10400, "intro"),
                              (14100, "planet"), (16100, "planet")])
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
        (17300, "sim1"),
        (19300, "sim2"),
    ])
    run = run_scenario(name, keys, mouse_script(mouse), snaps, 21,
                       args.exe, args.game_dir,
                       holds=[*BOOT_HOLDS, (4500, "window:30"), (5500, "window:6"),
                              (10500, "window:12"), (13400, "intro"),
                              (17200, "planet"), (19200, "planet")])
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
    c.need("[trace] dos terminate: last " in run.text,
           "a traced run did not print the lifted call trace")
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
    saved_titles = check_window_titles(c_save, run_save)
    merged.failures.extend(f for f in c_save.failures if f not in merged.failures)
    load_titles = check_window_titles(c_load, run_load)
    c_load.need(len(load_titles) > 2 and
                load_titles[1].startswith("Lovelock - Random World, ") and
                not load_titles[1].startswith("Lovelock - Random World, 0,000,000"),
                f"title did not show the loaded planet's clock: {load_titles[:2]}")
    c_load.note(f"titles: saved at {saved_titles[-1:]}, loaded as {load_titles[1:2]}")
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

    def run_number_wide():
        name = "snapshot_edges_number_wide"
        sentinels = {
            f"snap{i}.pcx": f"RECOMP-SNAP-WIDE-{i}-SENTINEL\n".encode()
            for i in range(1, 10)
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
        c.need(run.has_input(
            f"mouse {SNAPSHOT_ONE[0]},{SNAPSHOT_ONE[1]} buttons=1"),
            "Snapshot one-file click was not delivered")
        for fname, payload in sentinels.items():
            data = (run.run_dir / fname).read_bytes() \
                if (run.run_dir / fname).is_file() else b""
            c.need(data == payload,
                   f"wide numbering modified/deleted sentinel {fname}")
        snap10 = run.run_dir / "snap10.pcx"
        c.need(snap10.is_file(), "wide numbering did not write snap10.pcx")
        if snap10.is_file():
            info = decode_pcx(snap10, full_pixels=True)
            check_snap1_pcx(info, c, "snap10.pcx (wide numbering)")
            if info:
                c.need(info["size"] > 100000 and info["complete"],
                       f"snap10.pcx incomplete/too small ({info['size']} bytes)")
        pcx_now = sorted(p.name for p in run.run_dir.glob("*.pcx"))
        expected = sorted([f"snap{i}.pcx" for i in range(1, 11)])
        c.need(pcx_now == expected,
               f"wide numbering produced unexpected PCX set: {pcx_now}")
        c.need(not re.search(r"\[DOS\] delete ", run.text),
               "wide numbering unexpectedly deleted a file")
        c.need(bool(re.search(r"\[DOS\] create '[^']*snap10\.pcx' -> ok",
                              run.text, re.I)),
               "snap10.pcx creation was not logged")
        c.note(f"wide numbering run: {run.run_dir / 'run.log'}")
        return c, run

    def run_number_bound():
        name = "snapshot_edges_number_bound"
        sentinels = {
            f"snap{i}.pcx": f"RECOMP-SNAP-BOUND-{i}-SENTINEL\n".encode()
            for i in range(1, 98)
        }

        def prepare(run_dir):
            for fname, payload in sentinels.items():
                (run_dir / fname).write_bytes(payload)

        run = base_run(
            name, prepare,
            click_events(5200, *SNAPSHOT_ONE),
            [(3200, "base"), (4700, "dialog"), (13000, "after")],
            16)
        c = Checker(name, verbose)
        common_boot_checks(c, run)
        for fname, payload in sentinels.items():
            data = (run.run_dir / fname).read_bytes() \
                if (run.run_dir / fname).is_file() else b""
            c.need(data == payload,
                   f"bound numbering modified/deleted sentinel {fname}")
        snap98 = run.run_dir / "snap98.pcx"
        c.need(snap98.is_file(),
               "bound numbering did not write snap98.pcx")
        if snap98.is_file():
            info = decode_pcx(snap98, full_pixels=True)
            check_snap1_pcx(info, c, "snap98.pcx (bound numbering)")
        pcx_now = sorted(p.name for p in run.run_dir.glob("*.pcx"))
        expected = sorted([f"snap{i}.pcx" for i in range(1, 99)])
        c.need(pcx_now == expected,
               "bound numbering produced unexpected PCX set "
               f"({len(pcx_now)} files, last {pcx_now[-3:] if pcx_now else []})")
        c.need(not re.search(r"\[DOS\] delete ", run.text),
               "bound numbering unexpectedly deleted a file")
        c.need(bool(re.search(r"\[DOS\] create '[^']*snap98\.pcx' -> ok",
                              run.text, re.I)),
               "snap98.pcx creation was not logged")
        c.note(f"bound numbering run: {run.run_dir / 'run.log'}")
        return c, run

    def run_readonly_target():
        name = "snapshot_edges_readonly_target"
        sentinel = b"RECOMP-READONLY-SNAP1-SENTINEL\n"

        def prepare(run_dir):
            path = run_dir / "snap1.pcx"
            path.write_bytes(sentinel)
            os.chmod(path, 0o444)

        run = base_run(
            name, prepare,
            click_events(5200, *SNAPSHOT_ONE),
            [(3200, "base"), (4700, "dialog"), (10500, "after")],
            14)
        c = Checker(name, verbose)
        common_boot_checks(c, run)
        c.need(run.has_input(
            f"mouse {SNAPSHOT_ONE[0]},{SNAPSHOT_ONE[1]} buttons=1"),
            "Snapshot one-file click was not delivered")
        snap1 = run.run_dir / "snap1.pcx"
        data = snap1.read_bytes() if snap1.is_file() else b""
        c.need(data == sentinel,
               "Snapshot read-only target modified/deleted snap1.pcx")
        c.need(snap1.is_file() and not (snap1.stat().st_mode & stat.S_IWRITE),
               "Snapshot read-only target lost its read-only attribute")
        c.need(bool(re.search(r"\[DOS\] create '[^']*snap1\.pcx' -> fail",
                              run.text, re.I)),
               "Snapshot read-only snap1.pcx create failure was not logged")
        c.need(bool(re.search(r"\[DOS\] create '[^']*snap2\.pcx' -> ok",
                              run.text, re.I)),
               "Snapshot read-only target retry did not create snap2.pcx")
        snap2 = run.run_dir / "snap2.pcx"
        c.need(snap2.is_file(),
               "Snapshot read-only target did not write snap2.pcx")
        if snap2.is_file():
            info = decode_pcx(snap2, full_pixels=True)
            check_snap1_pcx(info, c, "snap2.pcx (read-only target retry)")
        pcx_now = sorted(p.name for p in run.run_dir.glob("*.pcx"))
        c.need(pcx_now == ["snap1.pcx", "snap2.pcx"],
               f"Snapshot read-only target produced unexpected PCX set: {pcx_now}")
        c.need(not re.search(r"\[DOS\] delete ", run.text),
               "Snapshot read-only target unexpectedly deleted a file")
        c.note(f"read-only target run: {run.run_dir / 'run.log'}")
        return c, run

    subs = [run_cancel, run_number, run_delete, run_number_deep,
            run_number_wide, run_number_bound, run_readonly_target]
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
    mouse.append("13300:600:340:0")  # park cursor off the menu/cursor box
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


def read_dashboard_csv(path: Path) -> dict[str, list[int]]:
    """Graph-unit columns of a dashboard CSV export, oldest sample first."""
    with open(path, newline="", encoding="ascii") as f:
        rows = list(csv.DictReader(f))
    suffix = " graph units (0-239)"
    out = {k[:-len(suffix)]: [int(r[k]) for r in rows]
           for k in rows[0] if k.endswith(suffix)}
    out["samples_ago"] = [int(r["samples_ago"]) for r in rows]
    return out


def scenario_planet_dashboard(args, verbose):
    """The host dashboard charts the native graph history: it follows a running
    planet, stays still while paused, and its CSV equals the history in the
    planet saved next.  Then load that save and export again."""
    import overlay_rows

    def open_page(t):
        return [f"{t + 15 * i}:key:{k}" for i, k in
                enumerate(overlay_rows.menu_keys("dashboard"))]

    def show(t, *extra):
        # Open, show CO2 and Sea Temperature too, then focus Export CSV.
        return [*open_page(t),
                f"{t + 200}:key:HOME", f"{t + 210}:key:SPACE",
                f"{t + 220}:key:DOWN", f"{t + 230}:key:DOWN",
                f"{t + 240}:key:DOWN", f"{t + 250}:key:SPACE",
                f"{t + 260}:key:TAB", *extra]

    # An event notice blocks the game's main loop and takes the next click.
    # Enter closes one and does nothing else; the window:1 hold checks that.
    keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER), (17200, KEY_ENTER),
                        (24000, "1474"), (24400, "1265"),
                        (24800, "1f73"), (25200, "1474")])
    mouse = new_world_flow_mouse(pause_ms=17500)
    mouse.extend(drag_events(21500, 10, 8, 50, 55))    # File -> Save Planet
    mouse.extend(click_events(23400, *SAVE_DIALOG_NAME))
    mouse.extend(click_events(26000, *SAVE_DIALOG_SAVE))
    ui = show(13500, "14000:snap:live1", "16800:snap:live2", "17000:key:ESC",
              "17100:key:ESC")
    ui += [*open_page(18800), "19000:key:TAB",   # then time for a first sample
           "19700:key:ENTER", "19800:snap:paused1", "20600:snap:paused2", "20700:key:ENTER",
           "20800:key:TAB", "20900:key:ENTER", "21000:snap:exported",
           "21200:key:ESC", "21300:key:ESC"]
    run = run_scenario("planet_dashboard", keys, mouse_script(mouse), "", 28,
                       args.exe, args.game_dir,
                       extra={"SIMEARTH_UI_SCRIPT": ";".join(ui)},
                       holds=[*BOOT_HOLDS, (5400, "window:30"), (6200, "window:6"),
                              (7600, "window:12"), (10800, "intro"),
                              (13400, "planet"), (13900, "sampled"),
                              (16700, "planet"), (17450, "window:1"), (17750, "menu-open"),
                              (18700, "paused"),
                              (19600, "sampled"), (21750, "menu-open"),
                              (23300, "window:24")])
    c = Checker("planet_dashboard", verbose)
    common_boot_checks(c, run)
    work = run.run_dir / "work"
    csvs = sorted(work.glob("dashboard_*.csv"))
    pngs = sorted(work.glob("dashboard_*.png"))
    shots = {}
    for name in ("live1", "live2", "paused1", "paused2", "exported"):
        p = work / f"ui_{name}.ppm"
        shots[name] = p.read_bytes() if p.is_file() else None
    c.need(all(shots.values()), "missing dashboard snapshots")
    c.need(shots["live1"] != shots["live2"], "dashboard did not follow the game")
    c.need(shots["paused1"] == shots["paused2"], "dashboard changed while paused")
    c.need(len(csvs) == 2 and len(pngs) == 1,
           f"exports: {len(csvs)} CSV, {len(pngs)} PNG")
    save = run.run_dir / "test.pla"
    if not c.need(save.is_file(), "planet was not saved") or len(csvs) != 2:
        return c, run
    c.need(csvs[0].read_bytes() == csvs[1].read_bytes(), "paused CSVs differ")
    c.need(pngs[0].read_bytes()[:8] == b"\x89PNG\r\n\x1a\n", "bad PNG export")
    saved = save_format.history_samples(save.read_bytes())
    shown = read_dashboard_csv(csvs[0])
    ago = shown.pop("samples_ago")
    n = len(ago)
    c.note(f"{n} samples of {', '.join(shown)}")
    c.note(f"Air Temperature {shown.get('Air Temperature')}")
    c.need(len(shown) == 6, f"exported series: {sorted(shown)}")
    c.need(n >= 3 and ago == list(range(n - 1, -1, -1)), f"sample column {ago}")
    for name, values in shown.items():
        c.need(values == saved[name], f"{name}: {values} != saved {saved[name]}")
    c.need(any(shown["Air Temperature"]), "Air Temperature is all zero")

    # Export waits for the first sample, which needs a finished game step.
    keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER), (8800, KEY_ENTER),
                        (9600, KEY_ENTER), (10300, KEY_ENTER)])
    mouse = ["0:600:340:0"]
    mouse.extend(drag_events(3600, 10, 8, *FILE_LOAD))
    mouse.extend(click_events(5600, *DLG_CONTINUE))
    mouse.extend(click_events(6600, *LOAD_DIALOG_ROW))
    mouse.extend(click_events(7400, *LOAD_DIALOG_LOAD))
    load_holds = [*BOOT_HOLDS, (5500, "window:30"), (6500, "window:23"),
                  (8200, "planet"), (10450, "window:1"), (12000, "sampled")]
    run2 = run_scenario("planet_dashboard_load", keys, mouse_script(mouse), "",
                        14, args.exe, args.game_dir,
                        extra={"SIMEARTH_UI_SCRIPT":
                               ";".join(show(10500, "12100:key:ENTER"))},
                        prepare=lambda d: shutil.copy2(save, d / "test.pla"),
                        holds=load_holds)
    common_boot_checks(c, run2)
    csvs = sorted((run2.run_dir / "work").glob("dashboard_*.csv"))
    if c.need(len(csvs) == 1, f"{len(csvs)} CSV exports after loading"):
        loaded = read_dashboard_csv(csvs[0])
        new = len(loaded.pop("samples_ago")) - n
        full = n == 31
        c.note(f"{new} new samples after loading")
        c.need(new >= 0, "history was lost on load")
        for name, values in loaded.items():
            c.need(full or values[:n] == saved[name],
                   f"{name} after loading: {values[:n]} != {saved[name]}")

    # Run from inside a copy of the game folder: the page must refuse.
    def inside_game(d):
        for f in Path(args.game_dir).iterdir():
            if f.is_file():
                shutil.copyfile(f, d / f.name)
        shutil.copyfile(save, d / "test.pla")

    game = ROOT / "work" / "playtest" / "planet_dashboard_in_game"
    run3 = run_scenario(game.name, keys, mouse_script(mouse), "", 14, args.exe,
                        str(game).upper() if os.name == "nt" else str(game),
                        extra={"SIMEARTH_UI_SCRIPT":
                               ";".join(show(10500, "12100:key:ENTER"))},
                        prepare=inside_game, holds=load_holds)
    common_boot_checks(c, run3)
    c.need("[UI] dashboard export refused: Not saved: output is in the game "
           "folder." in run3.text, "export into the game folder not refused")
    c.need(not list(game.rglob("dashboard_*")), "exported into the game folder")
    return c, run


EVENT_LINE = re.compile(r'^\[HOST\] event (\d+) planet=(\d+) kind=(\d) id=(\w+) '
                        r'date="([\d,]+\.\d) Years" text="(.*?)"\r?$', re.M)


def logged_events(run: Run) -> list[dict]:
    """New event log entries from the trace, oldest first."""
    return [{"serial": int(s), "planet": int(p), "kind": int(k), "id": int(i, 16),
             "year": float(d.replace(",", "")), "text": t}
            for s, p, k, i, d, t in EVENT_LINE.findall(run.text)]


def check_events(c: Checker, run: Run, boxes: bool) -> list[dict]:
    """Dates fit the title clock.  With boxes, also compare the story entries with
    the notice windows the game really showed, one by one."""
    name, events = run.name, logged_events(run)
    c.need([e["serial"] for e in events] == list(range(1, len(events) + 1)),
           f"{name}: event numbers have gaps, or an entry has no date")
    clock = [float(m.replace(",", "")) for m in
             re.findall(r'^\[HOST\] title=".*?, ([\d,]+\.\d) Years', run.text, re.M)]
    at = pos = 0
    # Each entry lies between the clock before it and the next one after it.
    for m in re.finditer(r'^\[HOST\] (?:title=".*?, ([\d,]+\.\d) Years|event (\d+) |'
                         r'planet )', run.text, re.M):
        if not m[1] and not m[2]:
            at = 0
        elif m[1]:
            at, pos = float(m[1].replace(",", "")), pos + 1
        elif at:
            e = events[int(m[2]) - 1]
            top = clock[pos] if pos < len(clock) and clock[pos] >= at else float("inf")
            c.need(at <= e["year"] <= top,
                   f"{name}: {e['text']!r} dated {e['year']}, clock {at} to {top}")
    if boxes:
        def window(e):
            return 11 if e["id"] < 0x40 else 5 if e["id"] in (0x6A, 0xAE2) else \
                8 if e["id"] == 0x510 else 10
        want = [window(e) for e in events if e["kind"] == 0]
        shown = [int(w) for w in re.findall(r"^\[SCRIPT\] window (\d+) in front", run.text,
                                            re.M) if int(w) in (5, 8, 10, 11)]
        c.need(want == shown, f"{name}: logged windows {want}, the game showed {shown}")
    c.note(f"{name}: {len(events)} entries, {sum(e['kind'] == 0 for e in events)} stories")
    return events


def chunk_bytes(data: bytes, chunk: int) -> bytes:
    """One chunk of a saved planet."""
    size = [n * s for _, _, n, s in save_format.CHUNKS]
    at = sum(size[:chunk])
    return data[at:at + size[chunk]]


def edited_save(data: bytes, words=(), cell=None) -> bytes:
    """A copy of a saved planet with some chunk values and map cells changed.
    words: (chunk, index, value)."""
    out, offset = bytearray(data), []
    for _, _, n, size in save_format.CHUNKS:
        offset.append((offset[-1][0] + offset[-1][1] if offset else 0, n * size))
    for chunk, i, value in words:
        size = save_format.CHUNKS[chunk][3]
        at = offset[chunk][0] + i * size
        out[at:at + size] = value.to_bytes(size, "little")
    for i in range(8192 if cell else 0):
        at = offset[1][0] + 2 * i
        old = int.from_bytes(out[at:at + 2], "little")
        out[at:at + 2] = cell(old).to_bytes(2, "little")
    return bytes(out)


def scenario_event_log(args, verbose):
    """The event log with real notices: a random planet from its first day at
    Uncapped speed, then an edited Earth at Turbo and at Ultra Fast.  Every story
    page and box must be there once, with the date of the game's clock.  The same
    run without the log must leave the same memory and picture."""
    import overlay_rows
    c = Checker("event_log", verbose)
    boot = [(1200, KEY_ENTER), (2400, KEY_ENTER)]

    # 1. A whole planet.  Enter closes the notices, which stop the game.
    keys = boot + [(t, KEY_ENTER) for t in range(14500, 58000, 300)]
    mouse = new_world_flow_mouse(pause_ms=None)
    mouse.extend(slow_drag_events(12500, *SPEED_TITLE, *SPEED_ITEMS["uncapped"]))
    mouse.append("13900:600:340:0")
    run = run_scenario("event_log_life", keys_script(keys), mouse_script(mouse), "", 60,
                       args.exe, args.game_dir, holds=NEW_WORLD_HOLDS)
    common_boot_checks(c, run)
    events = check_events(c, run, True)
    texts = [e["text"] for e in events]
    for once in ("THE DAWN OF GAIA", "LIFE HAS FORMED", "EVOLUTION TIME SCALE",
                 "Prokaryotes have evolved.", "Eukaryotes have evolved."):
        c.need(texts.count(once) == 1, f"{once!r} logged {texts.count(once)} times")
    for some in ("Meteor", "Volcano", "Earthquake"):
        c.need(some in texts, f"no {some}")

    # 2. A planet to edit.
    x, y = next(p[1:] for p in PLANET_CHOICES if p[0] == "earth_modern")
    mouse = ["0:600:340:0"]
    mouse.extend(drag_events(3600, 10, 8, *FILE_NEW_PLANET))
    for t, spot in ((5500, DLG_CONTINUE), (6300, NEW_PLANET_EASY), (7100, (x, y)),
                    (9300, NEW_PLANET_BEGIN), (10900, NEW_PLANET_INTRO_DISMISS)):
        mouse.extend(click_events(t, *spot))
    mouse.extend(drag_events(12800, 10, 8, 50, 55))
    mouse.extend(click_events(15000, *SAVE_DIALOG_NAME))
    mouse.extend(click_events(17700, *SAVE_DIALOG_SAVE))
    typed = [(15600, "1474"), (16000, "1265"), (16400, "1f73"), (16800, "1474")]
    run = run_scenario("event_log_save", keys_script(boot + typed), mouse_script(mouse),
                       "", 22, args.exe, args.game_dir)
    common_boot_checks(c, run)
    save = run.run_dir / "test.pla"
    if not c.need(save.is_file(), "planet was not saved"):
        return c, run
    earth = save.read_bytes()

    def load(name, data, seconds, ui=(), extra=None, more_mouse=(), more_keys=(),
             holds=()):
        m = ["0:600:340:0"]
        m.extend(drag_events(3600, 10, 8, *FILE_LOAD))
        for t, spot in ((5600, DLG_CONTINUE), (6600, LOAD_DIALOG_ROW),
                        (7400, LOAD_DIALOG_LOAD)):
            m.extend(click_events(t, *spot))
        r = run_scenario(name, keys_script(sorted(boot + list(more_keys))),
                         mouse_script(m + list(more_mouse)), "", seconds, args.exe,
                         args.game_dir,
                         extra={"SIMEARTH_UI_SCRIPT": ";".join(ui), **(extra or {})},
                         prepare=lambda d: (d / "test.pla").write_bytes(data),
                         holds=holds)
        common_boot_checks(c, r)
        return r

    # 3. Turbo.  Its cities reach the last level of technology: the exodus begins.
    exodus = edited_save(earth, [(62, 1, 2000000)],
                         lambda v: v | 0x1C00 if v >> 10 & 7 > 3 else v)
    run = load("event_log_turbo", exodus, 40, ["8600:down:F10", "38000:up:F10"],
               more_keys=[(t, KEY_ENTER) for t in range(8700, 39000, 300)],
               holds=BOOT_HOLDS)
    texts = [e["text"] for e in check_events(c, run, True)]
    c.need('[HOST] osd "Turbo"' in run.text, "turbo did not start")
    for once in ("THE EXODUS", "The planetary exodus is complete Your planet is declared "
                 "a preserve and once again evolves naturally."):
        c.need(texts.count(once) == 1, f"{once!r} logged {texts.count(once)} times")

    # 4. Ultra Fast.  Atomic fuel runs out: a war, which the game shows only as an
    # icon.  Then another planet, and the page.
    war = edited_save(earth, [(52, 0, 100), (10, 34, 15)])
    more = slow_drag_events(9000, *SPEED_TITLE, *SPEED_ITEMS["ultra"])
    more += ["10400:600:340:0"]
    enters = [(t, KEY_ENTER) for t in range(10500, 39000, 300)]
    saving = drag_events(40000, 10, 8, *FILE_SAVE)
    saving += click_events(43000, *SAVE_OVERWRITE_YES)
    runs = [load(f"event_log_war_{n}", war, 47, extra=e, more_mouse=more + saving,
                 more_keys=enters)
            for n, e in (("on", {"SIMEARTH_EVENT_TOAST": "1"}),
                         ("off", {"SIMEARTH_EVENT_LOG": "0"}),
                         ("calm", {"SIMEARTH_EVENT_TOAST": "1",
                                   "SIMEARTH_REDUCE_MOTION": "on"}))]
    events = check_events(c, runs[0], False)
    for text, kind in (("Nuclear War Erupts!", 2), ("Atomic Bomb", 3),
                       ("ALERT: Atomic fuels are running out!", 1)):
        found = [e for e in events if e["text"] == text]
        c.need(found and all(e["kind"] == kind for e in found), f"no {text!r}")
        c.need((f'[HOST] osd "{text}"' in runs[0].text) == (kind != 3),
               f"wrong toast for {text!r}")
    c.need([e["text"] for e in events].count("Nuclear War Erupts!") == 1,
           "the war is not listed once")
    c.need(not logged_events(runs[1]) and "[HOST] osd" not in runs[1].text,
           "the log was not off")
    saves = [{f.name: f.read_bytes() for f in r.run_dir.glob("*.[pP][lL][aA]")}
             for r in runs]
    c.note(f"saved {sorted(saves[0])}")
    c.need(any(s != war for s in saves[0].values()), "the war planet was not saved")
    c.need(saves[0] == saves[1], "the log changes the saved planet")
    c.need(saves[0] == saves[2], "reduced motion changes the saved planet")
    a, b, calm = ([(r.run_dir / "work" / f).read_bytes()
                   for f in ("dgroup.bin", "timeout.bmp")] for r in runs)
    c.need(a == b, "the log changes the game's data or picture")
    # Reduced motion (issue #64): at most one new event in 30 of the 47 seconds.
    c.need(a == calm, "reduced motion changes the game's data or picture")
    shown = [r.text.count('[HOST] osd "') for r in runs]
    c.note(f"toasts {shown}")
    c.need(shown[0] > 2 >= shown[2] > 0, f"toasts {shown}")
    # The log is traced as it is written: nothing waits, with the same dates.
    c.need(check_events(c, runs[2], False) == events, "reduced motion changes the log")

    # 5. The page, then a new planet in the same session.
    def page(t, *extra):
        return [f"{t + 20 * i}:key:{k}" for i, k in
                enumerate([*overlay_rows.menu_keys("events"), *extra])]
    more = more + drag_events(20000, 10, 8, *FILE_NEW_PLANET)
    for t, spot in ((22700, NEW_PLANET_EASY), (23500, NEW_PLANET_RANDOM),
                    (24700, NEW_PLANET_GEOLOGIC), (25700, NEW_PLANET_BEGIN)):
        more += click_events(t, *spot)
    ui = page(16000) + ["16800:snap:page", "16900:key:RIGHT", "16920:key:RIGHT",
                        "16940:key:RIGHT", "17000:snap:wars", "17100:key:DELETE",
                        "17200:snap:dismissed", "17300:key:ESC", "17400:key:ESC"]
    ui += page(30000, "LEFT", "LEFT", "LEFT") + ["30800:snap:two", "30900:key:ESC", "31000:key:ESC"]
    run = load("event_log_page", war, 32, ui, more_mouse=more,
               more_keys=[t for t in enters if t[0] < 15500 or 27500 < t[0] < 29500])
    events = check_events(c, run, False)
    planets = {e["planet"] for e in events}
    c.need(len(planets) == 2, f"entries of {len(planets)} planets, not 2")
    c.need(all((e["year"] < 4e9) == (e["planet"] == max(planets)) for e in events),
           "an entry is in the wrong planet's section")
    shots = {}
    for name in ("page", "wars", "dismissed", "two"):
        f = run.run_dir / "work" / f"ui_{name}.ppm"
        shots[name] = f.read_bytes() if f.is_file() else name
    c.need(len(set(shots.values())) == 4 and all(isinstance(s, bytes) for s in
                                                  shots.values()),
           "the page did not change with its filter, Dismiss or a new planet")
    return c, run


def scenario_map_viewer(args, verbose):
    """The host map viewer follows a running planet and stays still while paused.
    Two exported layers must then match the planet saved next, cell by cell."""
    import map_inspector_test
    import overlay_rows
    from screenshot_test import read_png

    def open_page(t):
        return [f"{t + 15 * i}:key:{k}" for i, k in
                enumerate(overlay_rows.menu_keys("mapview"))]

    def press(t, *names):
        return [f"{t + 20 * i}:key:{k}" for i, k in enumerate(names)]

    # Enter closes an event notice; the window:1 hold checks that.
    keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER), (17200, KEY_ENTER),
                        (24000, "1474"), (24400, "1265"),
                        (24800, "1f73"), (25200, "1474")])
    mouse = new_world_flow_mouse(pause_ms=17500)
    mouse.extend(drag_events(21900, 10, 8, 50, 55))    # File -> Save Planet
    mouse.extend(click_events(23400, *SAVE_DIALOG_NAME))
    mouse.extend(click_events(26000, *SAVE_DIALOG_SAVE))
    ui = [*open_page(13500), "14200:snap:live1", "16500:snap:live2",
          *press(16700, "ESC", "ESC")]
    # Paused: export the first layer, then Rainfall, six rows down.
    ui += [*open_page(18800), *press(19500, "HOME"),
           "19700:snap:paused1", "20300:snap:paused2",
           *press(20400, "BACKTAB", "BACKTAB", "ENTER"),
           *press(20800, "TAB", "TAB", *["DOWN"] * 6, "BACKTAB", "BACKTAB", "ENTER"),
           *press(21500, "ESC", "ESC")]
    run = run_scenario("map_viewer", keys, mouse_script(mouse), "", 28, args.exe,
                       args.game_dir, extra={"SIMEARTH_UI_SCRIPT": ";".join(ui)},
                       holds=[*BOOT_HOLDS, (5400, "window:30"), (6200, "window:6"),
                              (7600, "window:12"), (10800, "intro"),
                              (13400, "planet"), (14100, "sampled"),
                              (16400, "planet"), (17450, "window:1"),
                              (17750, "menu-open"), (18700, "paused"),
                              (19400, "sampled"), (22150, "menu-open"),
                              (23300, "window:24")])
    c = Checker("map_viewer", verbose)
    common_boot_checks(c, run)
    shots = {}
    for name in ("live1", "live2", "paused1", "paused2"):
        p = run.run_dir / "work" / f"ui_{name}.ppm"
        shots[name] = p.read_bytes() if p.is_file() else None
    c.need(all(shots.values()), "missing map viewer snapshots")
    c.need(shots["live1"] != shots["live2"], "map viewer did not follow the game")
    c.need(shots["paused1"] == shots["paused2"], "map viewer changed while paused")
    c.need("[UI] map view layer=Rainfall" in run.text, "Rainfall was not chosen")
    files = re.findall(r"^\[UI\] map view export saved: (.*?)\r?$", run.text, re.M)
    save = run.run_dir / "test.pla"
    if not c.need(len(files) == 2 and save.is_file(),
                  f"{len(files)} exports, saved: {save.is_file()}"):
        return c, run
    data = save.read_bytes()
    cells = map_inspector_test.decode_save(data)

    def terrain(r):
        level = r[11] // 500                    # above or below the sea
        if r[2] & 0x8000:
            return "shelf" if level > -3 else "ocean" if level > -6 else "deep"
        return min(max(level, 0) // 3, 4)

    header = (ROOT / "src/recomp/host/page_mapview.h").read_text(encoding="utf-8")
    size, left, top = (int(re.search(rf"define MAPVIEW_PNG_{n} (\d+)", header)[1])
                       for n in ("CELL", "X", "Y"))
    for layer, path, key in (("Terrain", files[0], terrain),
                             ("Rainfall", files[1], lambda r: r[9] // 32)):
        w, _, rgb = read_png(run.run_dir / path)
        colors: dict = {}
        for r in cells:
            # Inside the cell, clear of grid lines and coasts.  Only letters are
            # pure black or white.
            for dy in range(3, size - 3):
                at = ((top + r[1] * size + dy) * w + left + r[0] * size + 3) * 3
                row = rgb[at:at + (size - 6) * 3]
                colors.setdefault(key(r), set()).update(
                    {row[i:i + 3] for i in range(0, len(row), 3)}
                    - {b"\0\0\0", b"\xff\xff\xff"})
        c.note(f"{layer}: {len(colors)} kinds of cell")
        c.need(len(colors) >= 3, f"{layer}: only {len(colors)} kinds of cell")
        c.need(all(len(v) <= 2 for v in colors.values()),
               f"{layer}: some cells of a kind differ from the saved planet")
        c.need(len(set().union(*colors.values())) == sum(map(len, colors.values())),
               f"{layer}: two kinds of cell share a color")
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
    helper 03F10.

    It says nothing about how fast each speed is: these are wall-clock windows,
    which a busy host stretches.  test_speed_menu in runtime_selftest.c checks
    the pacing with a fake timer."""
    name = "speed_dates"
    key_events = [(1200, KEY_ENTER), (2400, KEY_ENTER)]
    # Ultra Fast can reach event notices inside its measurement window; Enter
    # dismisses any such notice so the clock keeps advancing.
    key_events += [(t, KEY_ENTER) for t in range(34450, 36700, 100)]
    keys = keys_script(key_events)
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
    # Pausing in the menu lets the current step finish, as in the original; the
    # paused hold waits for that.
    snaps += [(20500, "paused1"), (21400, "paused2")]
    select_speed("absolute", 21900)
    select_speed("moderate", 23200)
    snaps += [(24800, "moderate1"), (26100, "moderate2")]
    select_speed("pause", 26700)
    snaps += [(28700, "paused_b1"), (29600, "paused_b2")]
    select_speed("fast", 30100)
    snaps += [(31700, "fast1"), (33000, "fast2")]
    select_speed("ultra", 33700)
    snaps += [(35300, "ultra1"), (36600, "ultra2")]
    run = run_scenario(name, keys, mouse_script(mouse), snaps_script(snaps),
                       41, args.exe, args.game_dir,
                       holds=[*NEW_WORLD_HOLDS, (13100, "paused"),
                              (16500, "planet"), (20400, "paused"),
                              (24700, "planet"), (28600, "paused"),
                              (31600, "planet"), (35200, "planet")])
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    for item in ("relative", "slow", "pause", "absolute", "moderate", "fast",
                 "ultra"):
        ix, iy = SPEED_ITEMS[item]
        c.need(run.has_input(f"mouse {ix},{iy} buttons=1"),
               f"Speed -> {item} selection not delivered")
    c.need(run.text.count("mouse 400,98 buttons=1") >= 2,
           "second Speed -> Pause selection not delivered")
    c.need("[HOST] speed menu: Uncapped+Ultra Fast added" in run.text,
           "Ultra Fast menu item was not installed")
    c.need("[HOST] speed=ultra-fast" in run.text,
           "Ultra Fast selection did not engage the host speed code")
    # The host window title follows the same guest state as the title bar.
    titles = check_window_titles(c, run)
    c.note(f"{len(titles)} window titles; last: {titles[-1] if titles else None}")
    order = iter(titles)
    for want in (r", 0,000,000\.0 Years - Fast$", r", [\d,]+\.\d Years - Paused$",
                 r", 0\.\d Billion Years - Slow$",
                 r", 0\.\d Billion Years - Paused$",
                 r", [\d,]+\.\d Years - Moderate$",
                 r", [\d,]+\.\d Years - Paused$",
                 r", [\d,]+\.\d Years - Fast$",
                 r", [\d,]+\.\d Years - Ultra Fast$"):
        c.need(any(re.search(want, t) for t in order),
               f"window title never reached {want!r} in order")
    names = ["base", "slow1", "slow2", "paused1", "paused2",
             "moderate1", "moderate2", "paused_b1", "paused_b2",
             "fast1", "fast2", "ultra1", "ultra2"]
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
        d_ultra = diff_pixels(frames["ultra1"], frames["ultra2"], (0, 60, 640, 350))
        c.note(f"Absolute->Relative clock text diff {d_title_rel}")
        c.note(f"Slow resume/update diff {d_slow_start}; paused idle diff {d_paused}")
        c.note(f"Moderate advance diff {d_mod}; Relative->Absolute clock text diff {d_title_abs}")
        c.note(f"second pause idle diff {d_paused_b}; Fast advance diff {d_fast}")
        c.note(f"Ultra Fast advance diff {d_ultra}")
        c.need(d_title_rel > 200,
               f"Relative Date did not change the clock display (diff {d_title_rel})")
        # Slow advances on a slower cadence (ticks observed ~2-3 s apart), so
        # assert the resumed update/redraw rather than a fixed 1.3 s delta.
        c.need(d_slow_start > 0,
               f"Slow selection did not resume/update the simulation (diff {d_slow_start})")
        # The step counter decides, not the picture: a late redraw is fine.
        steps = snap_steps(run)
        c.note(f"sim_step_counter at the snapshots: {steps}")
        for a, b in (("paused1", "paused2"), ("paused_b1", "paused_b2")):
            c.need(a in steps and steps[a] == steps.get(b),
                   f"the simulation ran while paused: step {steps.get(a)} at {a}, "
                   f"{steps.get(b)} at {b}")
        c.need(d_mod > 0, f"Moderate simulation did not advance (diff {d_mod})")
        c.need(d_title_abs > 200,
               f"Absolute Date did not restore the clock display (diff {d_title_abs})")
        c.need(d_fast > 0, f"Fast simulation did not advance (diff {d_fast})")
        c.need(d_ultra > 0,
               f"Ultra Fast simulation did not advance (diff {d_ultra})")
        years = {n: read_title_year(frames[n]) for n in names}
        c.note("title clock year OCR: " +
               ", ".join(f"{n}={years[n]}" for n in names))
        c.need(all(v is not None for v in years.values()),
               f"could not OCR title clock years: {years}")
        if all(v is not None for v in years.values()):
            c.need(years["base"] != years["slow1"],
                   "Relative Date did not change the displayed year")
            c.need(years["moderate2"] > years["moderate1"],
                   f"Moderate did not advance absolute year "
                   f"({years['moderate1']} -> {years['moderate2']})")
            c.need(years["fast2"] > years["fast1"],
                   f"Fast did not advance absolute year "
                   f"({years['fast1']} -> {years['fast2']})")
            c.need(years["fast1"] > years["paused_b1"],
                   "absolute year did not advance after resuming Fast")
            c.need(years["ultra2"] > years["ultra1"],
                   f"Ultra Fast did not advance absolute year "
                   f"({years['ultra1']} -> {years['ultra2']})")
    return c, run


def scenario_speed_digits(args, verbose):
    """The game's own speed keys: 0 Pause, 1 Slow, 2 Moderate, 3 Fast."""
    name = "speed_digits"
    keys = [(1200, KEY_ENTER), (2400, KEY_ENTER), (15000, "0b30"), (16500, "0231"),
            (18000, "0332"), (19500, "0433"), (21000, "0b30")]
    run = run_scenario(name, keys_script(keys),
                       mouse_script(new_world_flow_mouse(pause_ms=None)),
                       snaps_script([(14500, "base")]), 23, args.exe,
                       args.game_dir,
                       holds=[*NEW_WORLD_HOLDS, (16400, "paused"),
                              (17900, "planet"), (19400, "planet"),
                              (20900, "planet"), (22000, "paused")])
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    modes = [t.rsplit(" - ", 1)[-1] for t in check_window_titles(c, run)[1:]]
    modes = [m for i, m in enumerate(modes) if i == 0 or m != modes[i - 1]]
    want = ["Fast", "Paused", "Slow", "Moderate", "Fast", "Paused"]
    c.need(modes == want, f"speeds {modes}, expected {want}")
    return c, run


def scenario_speed_hotkeys(args, verbose):
    """Pause, faster, slower and hold-turbo shortcuts, sent as native keys.
    Checks what turbo returns to, a menu choice made while it is held, a key
    press during a dialog, loading while paused, and that the status text
    stays out of guest frames."""
    name = "speed_hotkeys"
    # Enter dismisses event notices, which freeze the clock.  It is also the
    # game's Ctrl+M, which redraws the Map window, so not too often.  None while
    # the Save and Load dialogs are open.
    key_events = [(1200, KEY_ENTER), (2400, KEY_ENTER)]
    key_events += [(t, KEY_ENTER) for t in range(18050, 32000, 600)
                   if not 28400 < t < 30800]     # the Speed menu is open
    slow_picks = (28500, 29300, 30100)
    key_events += [(t + 80, KEY_ENTER) for t in slow_picks]
    key_events.sort()                          # events are sent in list order
    key_events += [(37600, "1474"), (38000, "1265"), (38400, "1f73"),
                   (38800, "1474")]
    mouse = new_world_flow_mouse(pause_ms=None)
    # Speed -> Slow while turbo is held.  An event notice takes the click if it is
    # open, and turbo brings one about every half second, so Enter closes it first
    # and the pick is repeated.  Picking Slow again changes nothing.
    for t in slow_picks:
        mouse.extend(slow_drag_events(t, *SPEED_TITLE, *SPEED_ITEMS["slow"]))
        mouse.append(f"{t + 720}:600:340:0")
    mouse.extend(drag_events(34800, 10, 8, 50, 55))     # File -> Save Planet
    mouse.extend(click_events(37000, *SAVE_DIALOG_NAME))
    mouse.extend(click_events(39700, *SAVE_DIALOG_SAVE))
    mouse.extend(click_events(41800, 308, 188))         # "Saved correctly"
    mouse.extend(drag_events(43000, 10, 8, *FILE_LOAD))
    mouse.extend(click_events(45600, *LOAD_DIALOG_ROW))
    mouse.extend(click_events(46400, *LOAD_DIALOG_LOAD))
    ui = [
        (3200, "press:PAUSE"),                             # no planet yet
        (14000, "press:PAUSE"), (14700, "snap:osd_on"), (16300, "snap:osd_off"),
        (16700, "press:PAUSE"),
        (17700, "press:CTRL+F7"), (18700, "press:CTRL+F6"),
        (19700, "press:CTRL+F6"),
        (20700, "down:F10"), (22200, "up:F10"),           # back to Moderate
        (23200, "press:PAUSE"),
        (24200, "down:F10"), (25700, "up:F10"),           # back to Pause
        (26700, "press:PAUSE"),
        (27700, "down:F10"), (30900, "up:F10"),           # the menu chose Slow
        (31200, "press:PAUSE"), (32400, "press:CTRL+F7"),
        (35900, "press:PAUSE"),                            # Save dialog is open
        (50000, "press:PAUSE"),
        (52000, "press:F7"), (52600, "snap:menu"),      # still the game's own
    ]
    snaps = [(14700, "osd_on"), (16300, "osd_off"), (32200, "paused"),
             (36800, "save_dialog"), (41600, "saved"), (45400, "load_dialog"),
             (48000, "loaded1"), (49700, "loaded2"), (51800, "resumed"), (52600, "menu")]
    run = run_scenario(name, keys_script(key_events), mouse_script(mouse),
                       snaps_script(snaps), 54, args.exe, args.game_dir,
                       extra={"SIMEARTH_UI_SCRIPT": snaps_script(ui)},
                       # None during turbo: its event notices follow each other,
                       # and the Enter keys that close them stop during a hold.
                       holds=[*NEW_WORLD_HOLDS, (13900, "planet"),
                              (14600, "paused"), (17600, "planet"),
                              (18600, "planet"), (19600, "planet"),
                              (20600, "planet"), (23100, "planet"),
                              (24100, "paused"), (26600, "paused"),
                              (27600, "planet"), (31100, "planet"),
                              (32100, "paused"), (35800, "window:24"),
                              (45300, "window:23"), (47900, "paused"),
                              (51700, "planet"), (52500, "menu-open")])
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    osd = re.findall(r'^\[HOST\] osd "(.*)"\r?$', run.text, re.M)
    want = ["No planet is loaded", "Paused (Fast)", "Speed: Fast",
            "Speed: Ultra Fast", "Speed: Fast", "Speed: Moderate",
            "Turbo", "Speed: Moderate", "Paused (Moderate)",
            "Turbo", "Paused (Moderate)", "Speed: Moderate",
            "Turbo", "Speed: Slow", "Paused (Slow)", "Paused (Moderate)",
            "Not available right now", "Speed: Moderate"]
    c.need(osd == want, f"status texts {osd}, expected {want}")
    # What the game itself reports.
    modes = [t.rsplit(" - ", 1)[-1] for t in check_window_titles(c, run)[1:]]
    modes = [m for i, m in enumerate(modes) if i == 0 or m != modes[i - 1]]
    # Turbo leaves Pause through Fast, which the title rarely catches.
    modes = [m for i, m in enumerate(modes)
             if modes[max(i - 1, 0):i + 2] != ["Paused", "Fast", "Uncapped"]]
    c.note(f"speeds in the title: {modes}")
    want = ["Fast", "Paused", "Fast", "Ultra Fast", "Fast", "Moderate",
            "Uncapped", "Moderate", "Paused", "Uncapped", "Paused", "Moderate",
            "Uncapped", "Slow", "Paused", "Moderate"]
    c.need(modes == want, f"speeds {modes}, expected {want}")
    posted = re.findall(r"\[HOST\] command (\w+) posted", run.text)
    c.need(len(posted) == run.text.count("[HOST] command delivered"),
           "a posted command was not delivered")
    c.note(f"commands: {' '.join(posted)}")
    c.need((run.run_dir / "test.pla").is_file(), "planet was not saved")
    c.need(bool(re.search(r"\[DOS\] open '[^']*TEST\.pla' mode=0 -> ok",
                          run.text, re.I)), "planet was not loaded")
    frames = {n: run.snap(n) for _, n in snaps}
    if not c.need(all(frames.values()), "missing snapshot"):
        return c, run
    # Where the text is drawn; the game may still be printing "Game Paused".
    corner = (230, 16, 410, 41)
    d = diff_pixels(frames["osd_on"], frames["osd_off"], corner)
    c.need(d == 0, f"status text changed the guest frame ({d} pixels)")
    shown = [(run.run_dir / "work" / f"ui_{n}.ppm").read_bytes()
             for n in ("osd_on", "osd_off")]
    c.need(shown[0] != shown[1], "status text was not drawn")
    steps = snap_steps(run)
    c.need("loaded1" in steps and steps["loaded1"] == steps.get("loaded2"),
           f"a planet loaded while paused is running: {steps}")
    d = diff_pixels(frames["loaded2"], frames["resumed"])
    c.need(d > 500, f"it did not resume (diff {d})")
    planets = re.findall(r"^\[HOST\] planet (\w+)", run.text, re.M)
    # The first is the game setting itself up at boot.
    c.need(planets == ["load", "start", "load"], f"planet changes seen: {planets}")
    order = read_speed_menu_order(frames["menu"])
    c.need(order == SPEED_MENU_ORDER, f"F7 did not open the Speed menu: {order}")
    marks = [sum(tuple(frames["menu"].rows[y][x * 3:x * 3 + 3]) == (0, 0, 170)
                 for y in range(24 + 14 * i, 33 + 14 * i) for x in range(326, 336))
             for i in range(len(SPEED_MENU_ORDER))]
    marked = SPEED_MENU_ORDER[marks.index(max(marks))]
    c.need(max(marks) > min(marks) and marks.count(max(marks)) == 1 and
           marked == "Moderate", f"the check mark is on {marked}: {marks}")
    return c, run

# Where the simulation is.  The date's tenths (chunk 92, 39814) differ after any
# load, also the game's own.
def same_planet(a: bytes, b: bytes) -> bool:
    return len(a) == len(b) == 40987 and \
        a[:39814] + a[39816:] == b[:39814] + b[39816:]


def quick_slot(run: Run, slot: int) -> bytes:
    path = run.run_dir / "work" / "quick" / f"slot_{slot}.pla"
    return path.read_bytes() if path.is_file() else b""


def osd_texts(run: Run) -> list[str]:
    return re.findall(r'^\[HOST\] osd "(.*)"\r?$', run.text, re.M)


def service_results(run: Run) -> list[tuple[str, int]]:
    return [(op, int(r)) for op, r in re.findall(
        r"\[SERVICE\] (save|load) '.*' result=(\d+)", run.text)]


SAVE_FAIL_READ = 7         # SaveResult in save_service.h


def quick_run(name, seconds, ui, args, mouse=(), keys=(), snaps=(), prepare=None,
              extra=None, planet=True, options=()):
    """A run driven by quick-save and quick-load shortcuts."""
    env = {"SIMEARTH_UI_SCRIPT": snaps_script(ui)}
    env.update(extra or {})
    base = new_world_flow_mouse(pause_ms=None) if planet else ["0:600:340:0"]
    return run_scenario(
        name, keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER), *keys]),
        mouse_script(base + list(mouse)), snaps_script(snaps), seconds,
        args.exe, args.game_dir, extra=env, prepare=prepare, options=options)


def scenario_assists(args, verbose):
    """The assists of the F9 menu, through the game's own state: fewer or no random
    disasters, energy that comes back, ordinary saves, and nothing left behind by
    switching them off or by another planet."""
    import overlay_rows
    c = Checker("assists", verbose)

    def page(t, *keys):
        """Open the page from the game, press keys on it and go back to the game."""
        return [(t + 20 * i, f"key:{k}") for i, k in enumerate(
            [*overlay_rows.menu_keys("assist"), *keys, "F9"])]

    def energy(data):
        return tuple(int.from_bytes(chunk_bytes(data, n), "little") for n in (95, 96))

    # 1. The same young planet at Uncapped speed with each setting.  Enter closes
    # the notices, which stop the game.
    seen = {}
    for mode, keys in (("normal", ("RIGHT", "LEFT")), ("fewer", ("RIGHT",)),
                       ("off", ("LEFT",))):
        run = quick_run(
            f"assists_{mode}", 34, page(14000, *keys), args,
            slow_drag_events(12500, *SPEED_TITLE, *SPEED_ITEMS["uncapped"]) +
            ["13900:600:340:0"],
            keys=[(t, KEY_ENTER) for t in range(14900, 32000, 300)])
        common_boot_checks(c, run)
        text = run.text.split("[ASSIST] on: ")[-1]
        done = re.findall(r"^\[ASSIST\] event type=(\d+) from=(\w+) (\w+)", text, re.M)
        natural = re.findall(r"^\[HOST\] event .* kind=3 .*text=\"(.*)\"", text, re.M)
        count = {w: sum(d[2] == w for d in done) for w in ("kept", "skipped")}
        seen[mode] = count, natural
        c.note(f"{mode}: {count}, on the map {len(natural)}")
        c.need(not {d[1] for d in done} & {"2E55", "00F0"},
               f"{mode}: stopped a tool or a running event")
    c.need(not any(seen["normal"][0].values()) and len(seen["normal"][1]) > 20,
           f"normal: {seen['normal']}")
    kept, skipped = seen["fewer"][0].values()
    c.need(kept > 3 and kept == (kept + skipped) // 4 and seen["fewer"][1],
           f"fewer: kept {kept}, skipped {skipped}")
    c.need(seen["off"][0]["skipped"] > 20 and not seen["off"][0]["kept"] and
           not seen["off"][1], f"off: {seen['off']}")

    # 2. Paused, with both on: a city costs 2000 of 5000, and comes back at once.
    # A disaster tool still works.  Then both off: the city costs its price again.
    mouse = ["0:600:340:0"]
    mouse += drag_events(3600, 10, 8, *FILE_NEW_PLANET)
    for t, spot in ((5500, DLG_CONTINUE), (6300, NEW_PLANET_EASY),
                    (7100, NEW_PLANET_RANDOM), (8300, (260, 261)),
                    (9300, NEW_PLANET_BEGIN), (10900, NEW_PLANET_INTRO_DISMISS)):
        mouse += click_events(t, *spot)
    mouse += drag_events(12300, 375, 8, *SPEED_PAUSE)
    mouse += slow_click_events(14500, *EDIT_SOURCE_BUTTON)

    def paint(t, icon, row, x, y):
        out = slow_click_events(t, *icon) + [f"{t + 450}:600:340:0"]
        out += slow_click_events(t + 900, *row) + [f"{t + 1350}:600:340:0"]
        return out + [f"{t + 2100}:{x}:{y}:0", f"{t + 2250}:{x}:{y}:1",
                      f"{t + 2550}:{x + 20}:{y + 4}:1", f"{t + 2850}:600:340:1",
                      f"{t + 3050}:600:340:0"]
    city, volcano = (155, 102), next(r[1:] for r in DISASTER_PALETTE_ROWS
                                     if r[0] == "volcano")
    mouse += paint(15800, (29, 54), city, 140, 120)
    mouse += paint(20000, TOOL_DISASTER_ICON, volcano, 180, 180)
    mouse += paint(25000, (29, 54), city, 240, 240)
    ui = page(13600, "LEFT", "DOWN", "ENTER") + [(19400, "press:Ctrl+1")]
    ui += page(24300, "DOWN", "DOWN", "ENTER") + [(28800, "press:Ctrl+2")]
    run = run_scenario(
        "assists_energy", keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)]),
        mouse_script(mouse), snaps_script([(15400, "start"), (19300, "free"),
                                           (23500, "volcano"), (28700, "paid")]),
        31, args.exe, args.game_dir, extra={"SIMEARTH_UI_SCRIPT": snaps_script(ui)})
    common_boot_checks(c, run)
    shown = {n: read_omega_energy(run.snap(n)) for n in
             ("start", "free", "volcano", "paid")}
    refunds = [int(n) for n in re.findall(r"\[ASSIST\] energy refunded=(\d+)", run.text)]
    tools = re.findall(r'\[HOST\] event .* text="Volcano"', run.text)
    c.note(f"energy {shown}, refunds {refunds}, volcanoes {len(tools)}")
    c.need(shown == {"start": 5000, "free": 5000, "volcano": 5000, "paid": 3000},
           f"energy shown {shown}")
    c.need(2000 in refunds and len(refunds) > 1, f"refunds {refunds}")
    c.need(tools, "the volcano tool did nothing")
    a, b = quick_slot(run, 1), quick_slot(run, 2)
    if c.need(len(a) == len(b) == 40987, "a quick save is missing"):
        c.need(energy(a) == (0, 5000) and energy(b) == (2000, 5000),
               f"saved energy {energy(a)} and {energy(b)}")
        problems = save_format.validate_save(a)["errors"]
        c.need(not problems, f"not an ordinary save: {problems}")

    # 3. The menu, the title, and what ends the assists: a load and a new planet.
    both = ("LEFT", "DOWN", "ENTER")
    ui = [(12900, "key:F9"), (13100, "snap:menu_off"), (13200, "key:F9"),
          *page(13400, *both), (14300, "key:F9"), (14500, "snap:menu_on"),
          (14600, "key:F9"), (14800, "press:Ctrl+1"),
          (16500, "press:Ctrl+Shift+1"), (16900, "key:TAB"), (17100, "key:ENTER"),
          *page(24000, *both), (24600, "key:F9"),
          *[(24620 + 20 * i, f"key:{k}") for i, k in
            enumerate(overlay_rows.menu_keys("assist")[1:])],
          (24950, "snap:page"), (24970, "key:F9")]
    mouse = drag_events(26000, 10, 8, *FILE_NEW_PLANET)
    for t, spot in ((28700, NEW_PLANET_EASY), (29500, NEW_PLANET_RANDOM),
                    (30700, NEW_PLANET_GEOLOGIC), (31700, NEW_PLANET_BEGIN)):
        mouse += click_events(t, *spot)
    # Enter closes a notice that would keep the menu shut.
    run = quick_run("assists_planets", 37, ui, args, mouse,
                    keys=[(t, KEY_ENTER) for t in (23000, 25000, 25600)])
    common_boot_checks(c, run)
    shots = [(run.run_dir / "work" / f"ui_{n}.ppm") for n in ("menu_off", "menu_on")]
    c.need(all(f.is_file() for f in shots) and
           shots[0].read_bytes() != shots[1].read_bytes(), "the menu does not show it")
    states = [t.startswith("Lovelock (assisted) - ") for t in check_window_titles(c, run)]
    states = [s for i, s in enumerate(states) if i == 0 or s != states[i - 1]]
    c.need(states == [False, True, False, True, False], f"assisted titles {states}")
    c.need(run.text.count("[ASSIST] ended by another planet") == 2,
           "another planet did not end the assists")
    c.need(osd_texts(run).count("Loaded: Slot 1 (Random World)") == 1, "nothing loaded")

    # 4. On and off again while paused leaves no trace: the planet then runs exactly
    # like one whose player only moved about on the page.
    last = []
    for name, keys in (("touched", ("RIGHT", "RIGHT", "RIGHT")),
                       ("looked", ("UP", "DOWN", "DOWN"))):
        run = quick_run(
            f"assists_{name}", 22, page(14000, *keys) + [(20000, "press:Ctrl+1")], args,
            slow_drag_events(12500, *SPEED_TITLE, *SPEED_ITEMS["pause"]) +
            slow_drag_events(15000, *SPEED_TITLE, *SPEED_ITEMS["fast"]))
        common_boot_checks(c, run)
        last.append((quick_slot(run, 1), "[ASSIST] on: nothing" in run.text))
    c.need([x[1] for x in last] == [True, False], "the page got the wrong keys")
    c.need(len(last[0][0]) == 40987 and last[0][0] == last[1][0],
           "switching an assist on and off changed the planet")
    return c, run


def scenario_lovelock_menu(args, verbose):
    """The F9 menu in a running game, with pause_while_open: time stops while it is
    open, the player's speed and pause come back, and Save, Load (with the
    unsaved-progress question) and Quit go through to the game."""
    import overlay_rows
    name = "lovelock_menu"

    def menu(t, entry):
        return [(t + 40 * i, f"key:{k}") for i, k in
                enumerate(overlay_rows.menu_keys(entry))]

    ui = [
        (13000, "press:CTRL+F6"),                       # Moderate
        (14000, "key:F9"), (14700, "snap:menu"), (15900, "key:F9"),
        (17000, "press:PAUSE"),                         # the player's own pause
        (17700, "key:F9"), (18000, "key:F9"),
        # Unpaused and paused again in the menu, which holds its own pause.
        (18300, "key:F9"), (18500, "press:PAUSE"), (18900, "press:PAUSE"),
        (19200, "key:F9"),
        *menu(20000, "save"), *menu(23500, "load"),
        (25500, "press:PAUSE"),
        *menu(27500, "load"), (29000, "snap:ask"), (29100, "key:TAB"),
        (29200, "key:ENTER"),
        *menu(31500, "quit"),
    ]
    snaps = [(14700, "menu1"), (15700, "menu2"), (17650, "user1"), (19500, "user2"),
             (21800, "saved"), (25300, "loaded"), (33000, "quit")]
    # Enter closes "Saved correctly" and, before a command, an event notice.
    keys = [(t, KEY_ENTER) for t in (1200, 2400, 22500, 27300, 31300)]
    mouse = new_world_flow_mouse(pause_ms=None) + click_events(33300, 408, 226)
    run = run_scenario(
        name, keys_script(keys), mouse_script(mouse), snaps_script(snaps), 38,
        args.exe, args.game_dir,
        extra={"SIMEARTH_UI_SCRIPT": snaps_script(ui),
               "SIMEARTH_PAUSE_WHILE_OPEN": "1",
               "SIMEARTH_FILE_DIALOG_SCRIPT": "save:menu.pla;open:menu.pla;"
                                              "open:menu.pla"},
        holds=[*NEW_WORLD_HOLDS, (13900, "planet"), (14600, "paused"),
               (16600, "planet"), (17600, "paused"), (26300, "planet")])
    c = Checker(name, verbose)
    common_boot_checks(c, run, expect_rc=(0,))
    modes = [t.rsplit(" - ", 1)[-1] for t in check_window_titles(c, run)[1:]]
    modes = [m for i, m in enumerate(modes) if i == 0 or m != modes[i - 1]]
    want = ["Fast", "Moderate", "Paused", "Moderate", "Paused", "Moderate"]
    c.need(modes[:6] == want, f"speeds {modes}, expected {want}")
    steps = snap_steps(run)
    c.note(f"steps {steps}, speeds {modes}")
    c.need(steps["menu1"] == steps["menu2"], "time passed while the menu was open")
    c.need(steps["user1"] > steps["menu2"], "time did not go on afterwards")
    c.need(steps["user1"] == steps["user2"],
           "closing the menu ended the player's own pause")
    told = re.findall(r'\[HOST\] osd "((?:Paused|Time runs)[^"]*)"', run.text)
    c.need(told[:3] == ["Paused (Moderate)", "Time runs again when this menu closes.",
                        "Paused (Moderate)"], f"told {told}")
    save = run.run_dir / "menu.pla"
    c.need(save.is_file() and save.stat().st_size == 40987, "no complete save file")
    loads = [r for op, r in service_results(run) if op == "load"]
    c.need(loads == [0, 4, 0], f"load results {loads}")     # 4: unsaved progress
    posted = re.findall(r"\[HOST\] command (\w+) posted", run.text)
    c.need([p for p in posted if int(p, 16) < 8] == ["02", "07"],
           f"menu commands {posted}")
    pages = re.findall(r"\[UI\] (menu_\w+)", run.text)
    c.need(pages == ["menu_open", "menu_close"] * 7, f"menu {pages}")

    # Without a file window: the question first, then the game's own Load Planet.
    ui = [*menu(13500, "load"), (14600, "key:ENTER"),
          *menu(15500, "load"), (16600, "snap:ask"), (16700, "key:TAB"),
          (16800, "key:ENTER")]
    run2 = run_scenario(
        name + "_no_window", keys_script([(t, KEY_ENTER) for t in (1200, 2400)]),
        mouse_script(new_world_flow_mouse(pause_ms=None)),
        snaps_script([(16500, "asking"), (18500, "picker")]), 20,
        args.exe, args.game_dir, extra={"SIMEARTH_UI_SCRIPT": snaps_script(ui)},
        holds=[*NEW_WORLD_HOLDS, (13400, "planet")])
    asked = re.findall(r"\[HOST\] load question: (\w+)", run2.text)
    c.need(asked == ["open", "cancel", "open", "load"], f"load question {asked}")
    posted = re.findall(r"\[HOST\] command (\w+) posted", run2.text)
    c.need([x for x in posted if int(x, 16) < 8] == ["01"],
           f"without a file window: menu commands {posted}")
    return c, run


def saves_page(t, *extra):
    """UI script: F9 > Saved planets at t, then keys or script commands."""
    import overlay_rows
    keys = [*overlay_rows.menu_keys("saves"), *extra]
    return [(t + 50 * i, k if ":" in k else f"key:{k}") for i, k in enumerate(keys)]


def wait_for_text(run, text, count=1, seconds=60):
    """The log of a run that started Lovelock again, once text is in it."""
    end = time.time() + seconds
    while True:
        log = (run.run_dir / "run.log").read_bytes().decode("utf-8", errors="replace")
        if log.count(text) >= count or time.time() > end:
            return log
        time.sleep(0.2)


def scenario_crash_recovery(args, verbose):
    """Offering copies after a crash (issue #33): an autosave after a crash and after
    a kill, in the same run and at the next start; a backup after a save that was cut
    short; nothing after a normal end, with the option off, or for damaged copies."""
    c = Checker("crash_recovery", verbose)
    enter = [(t, KEY_ENTER) for t in range(5400, 80000, 3000)]
    load = [*saves_page(3000, "ENTER"), (4500, "press:CTRL+F6")]
    auto = {"SIMEARTH_AUTOSAVE": "1", "SIMEARTH_AUTOSAVE_MINUTES": "1",
            "SIMEARTH_AUTOSAVE_QUIT": "0"}

    def sessions(run):
        d = run.run_dir / "work" / "sessions"
        return sorted(d.glob("*")) if d.is_dir() else []

    def autosaves(run):
        return sorted((run.run_dir / "work" / "autosaves").glob("*.pla"))

    def again(name, before, seconds=8, options=(), **env):
        """Start in what another run left behind."""
        def seed(d):
            shutil.copytree(before.run_dir, d, dirs_exist_ok=True)
            (d / "run.log").unlink()
            (d / "host.recents.txt").write_text(f"{d / 'mars.pla'}\n", encoding="utf-8")
        return quick_run(f"crash_recovery_{name}", seconds, [], args,
                         extra={"SIMEARTH_PREFS": "host.ini", **env},
                         prepare=seed, planet=False, options=options)

    # A planet to begin with, saved by the game.
    first = quick_run("crash_recovery_planet", 16, [(13000, "press:Ctrl+1")], args)
    common_boot_checks(c, first)
    good = quick_slot(first, 1)
    c.need(not sessions(first), "the watchdog left a session")

    def seed(d):
        (d / "mars.pla").write_bytes(good)

    def ended(run):
        """The log of a run that started again, once that one ended too."""
        text = wait_for_text(run, "[watchdog]")
        for _ in range(50):             # it prints that just before it cleans up
            if not sessions(run):
                break
            time.sleep(0.1)
        return text

    def play(name, end, seconds=80, **env):
        return quick_run(f"crash_recovery_{name}", seconds, [*load, *end], args,
                         keys=enter, extra={**auto, **env}, prepare=seed, planet=False)

    # 1. A crash after an autosave.  This run cannot ask, so the next one does, after
    # one that cannot either.
    crash = play("crash", [(75000, "crash:segv")])
    common_boot_checks(c, crash, expect_rc=(139, 3221225477))
    made = autosaves(crash)
    if not c.need(len(made) == 1, f"autosaves {made}\n{crash.text[-600:]}"):
        return c, crash
    c.need("this run cannot ask" in crash.text and "copies to offer: 1" in crash.text,
           "the crash was not noticed")
    c.need(len(sessions(crash)) == 1, f"sessions {sessions(crash)}")
    report = crash.run_dir / "work" / "crash_report.txt"
    c.need(report.is_file() and b"host-fault" in report.read_bytes(), "no crash report")
    data = made[0].read_bytes()
    silent = again("silent", crash)
    common_boot_checks(c, silent)
    c.need("this run cannot ask" in silent.text and len(sessions(silent)) == 1 and
           not service_results(silent), "a run without a window decided something")

    def files(run):
        return {p.relative_to(run.run_dir): p.read_bytes()
                for p in run.run_dir.rglob("*.pla")}
    was = files(crash)
    yes = again("yes", silent, SIMEARTH_PREBOOT_SCRIPT="snap:recover;key:ENTER")
    common_boot_checks(c, yes)
    c.need("[RECOVER] page_open copies=1" in yes.text, "no question")
    c.need(service_results(yes) == [("load", 0)], f"loads {service_results(yes)}")
    c.need(osd_texts(yes) == ["Loaded: Random World (autosave) (Random World)"],
           f"texts {osd_texts(yes)}")
    c.need(files(yes) == was, "recovering changed planets")
    c.need(not sessions(yes), f"sessions left {sessions(yes)}")
    c.need((yes.run_dir / "work" / "ui_recover.ppm").is_file(), "no picture")

    # The page follows the look and is read aloud, before the start and after a crash.
    def said(text):
        return re.findall(r'^\[SPEECH\] (?:say|then) "(.*)"\r?$', text, re.M)
    look = again("look", crash, SIMEARTH_UI_CONTRAST="high", SIMEARTH_UI_TEXT_SIZE="large",
                 SIMEARTH_SPEECH="1", SIMEARTH_PREBOOT_SCRIPT="tick;snap:recover;"
                 "key:TAB;key:TAB;key:ENTER")
    common_boot_checks(c, look)

    def shot(run, tag):
        return (run.run_dir / "work" / f"ui_{tag}.ppm").read_bytes()
    c.need(shot(look, "recover") != shot(yes, "recover"), "the look was ignored")
    c.need("[SPEECH]" not in yes.text, "speech left output while off")
    heard = said(look.text)
    c.need(heard and heard[0].startswith("Recover your planet? Random World, ") and
           "Autosave from" in heard[0] and "did not close normally" in heard[0],
           f"said {heard[:2]}")
    c.need(not service_results(look) and not sessions(look), "Not now did something")

    # A planet opened from outside or by Start with waits for the answer, and Recover
    # replaces it.
    for name, key, opt, want in (
            ("open_yes", "ENTER", ("--open", "mars.pla"), "Random World (autosave)"),
            ("open_no", "ESC", ("--open", "mars.pla"), "mars.pla"),
            ("last_yes", "ENTER", ("--start-with", "last"), "Random World (autosave)"),
            ("last_no", "ESC", ("--start-with", "last"), "mars.pla")):
        r = again(name, crash, options=opt,
                  SIMEARTH_PREBOOT_SCRIPT=f"key:{key}")
        c.need(osd_texts(r) == [f"Loaded: {want} (Random World)"], f"{name}: {osd_texts(r)}")

    # Not now is final; closing the window is not.
    no = again("no", crash, SIMEARTH_PREBOOT_SCRIPT="key:ESC")
    common_boot_checks(c, no)
    c.need(not sessions(no) and files(no) == was and not service_results(no),
           "Not now did something")
    close = again("close", crash, SIMEARTH_PREBOOT_SCRIPT="close")
    c.need(close.rc == 0 and "booting" not in close.text and len(sessions(close)) == 1,
           f"closing: rc {close.rc}, sessions {sessions(close)}")

    # Damaged and gone copies, and the option.
    def broken(name, change, want, **env):
        def seed(d):
            shutil.copytree(crash.run_dir, d, dirs_exist_ok=True)
            (d / "run.log").unlink()
            change(d / "work" / "autosaves" / made[0].name)
        r = quick_run(f"crash_recovery_{name}", 8, [], args, prepare=seed, planet=False,
                      extra={"SIMEARTH_PREBOOT_SCRIPT": "key:ENTER", **env})
        common_boot_checks(c, r)
        c.need("page_open" not in r.text and not service_results(r), f"{name}: asked")
        c.need(want in r.text, f"{name}: no {want!r}")
        return r
    r = broken("damaged", lambda p: p.write_bytes(data[:30000]), "[RECOVER] not offered")
    c.need("incomplete" in r.text and not sessions(r), "damaged: reason or sessions")
    broken("gone", lambda p: p.unlink(), "it is gone")
    r = broken("off", lambda p: None, "booting", SIMEARTH_SAVE_RECOVERY="0")
    c.need("[RECOVER]" not in r.text and len(sessions(r)) == 1, "off: not off")

    # 2. The same run asks after the crash window and starts Lovelock again.
    here = play("here", [(75000, "crash:segv")], SIMEARTH_SPEECH="1",
                SIMEARTH_PREBOOT_SCRIPT="tick;key:ENTER")
    c.need(here.rc == 0, f"exit code {here.rc} after recovering")
    text = ended(here)
    c.need(text.count("booting recompiled SimEarth") == 2, "Lovelock was not started again")
    c.need(text.count("[RECOVER] page_open") == 1, "asked twice")
    c.need(any("Recover your planet?" in s and "stopped because of an error" in s
               for s in said(text)), f"not read after the crash: {said(text)[-4:]}")
    c.need(re.findall(r"\[SERVICE\] load '([^']*)' result=(\d+)", text)[1:] ==
           [(f"work/autosaves/{autosaves(here)[0].name}", "0")], "not loaded")
    c.need((here.run_dir / "work" / "crash_report.txt").is_file(), "no crash report")
    c.need(not sessions(here), f"sessions left {sessions(here)}")

    # 3. Killed, then nothing newer than the player's own save.
    kill = play("kill", [(75000, "crash:kill")])
    c.need(kill.rc == 9 and len(sessions(kill)) == 1, f"kill: rc {kill.rc}")
    r = again("kill_yes", kill, SIMEARTH_PREBOOT_SCRIPT="key:ENTER")
    c.need(service_results(r) == [("load", 0)], f"after a kill {service_results(r)}")
    saved = play("saved", [(73000, "press:Ctrl+1"), (75000, "crash:kill")])
    c.need(len(autosaves(saved)) == 1 and len(sessions(saved)) == 1, "saved: no autosave")
    r = again("saved_no", saved, SIMEARTH_PREBOOT_SCRIPT="key:ENTER")
    c.need("copies to offer: 0" in r.text and "page_open" not in r.text and
           not sessions(r), "offered something older than the last save")

    # 4. A normal end and Restart leave nothing to ask.
    done = play("quit", [(75000, "quit")])
    common_boot_checks(c, done, expect_rc=(0,))
    c.need(len(autosaves(done)) == 1 and not sessions(done), "a session after Quit")
    import overlay_rows
    keys = [*overlay_rows.menu_keys("restart"), "TAB", "ENTER"]
    back = play("restart", [(75000 + 100 * i, f"key:{k}") for i, k in enumerate(keys)],
                SIMEARTH_PREBOOT_SCRIPT="key:ENTER")
    text = ended(back)
    c.need(text.count("booting recompiled SimEarth") == 2, "Restart game did not restart")
    c.need(len(autosaves(back)) == 1 and "[RECOVER]" not in text and not sessions(back),
           "took Restart game for a crash")

    # Another Lovelock that is still running is not a crash.
    held = []

    def running(d):
        shutil.copytree(crash.run_dir, d, dirs_exist_ok=True)
        (d / "run.log").unlink()
        held.append(open(next((d / "work" / "sessions").glob("*")), "r+b"))
        if os.name != "nt":                 # on Windows, an open file is enough
            import fcntl
            fcntl.flock(held[0], fcntl.LOCK_EX)
    r = quick_run("crash_recovery_running", 8, [], args, planet=False, prepare=running,
                  extra={"SIMEARTH_PREBOOT_SCRIPT": "key:ENTER"})
    held[0].close()
    common_boot_checks(c, r)
    c.need("[RECOVER]" not in r.text and len(sessions(r)) == 1,
           "took a running Lovelock for a crash")

    # 5. Killed while a quick save replaces the slot: the backup is offered, and the
    # slot is as it was.
    def slot(d):
        seed(d)
        (d / "work" / "quick").mkdir(parents=True)
        (d / "work" / "quick" / "slot_1.pla").write_bytes(good)
    cut = quick_run("crash_recovery_cut", 12, [*load, (6500, "press:Ctrl+1")], args,
                    keys=enter[:2], extra={"SIMEARTH_SAVE_FAULT": "publish-kill"},
                    prepare=slot, planet=False)
    c.need(cut.rc == 9 and len(sessions(cut)) == 1 and quick_slot(cut, 1) == good,
           f"cut: rc {cut.rc}, sessions {sessions(cut)}")
    r = again("cut_yes", cut, SIMEARTH_PREBOOT_SCRIPT="snap:cut;key:ENTER")
    c.need(service_results(r) == [("load", 0)] and "(backup)" in "".join(osd_texts(r)),
           f"backup: {service_results(r)} {osd_texts(r)}")

    # The overwrite finished, but its file is damaged when Lovelock starts again.
    lost = quick_run("crash_recovery_lost", 12,
                     [*load, (6500, "press:Ctrl+1"), (9000, "crash:kill")], args,
                     keys=enter[:2], prepare=slot, planet=False)
    c.need(quick_slot(lost, 1) != good, "lost: the slot was not replaced")
    r = again("lost_fine", lost, SIMEARTH_PREBOOT_SCRIPT="key:ENTER")
    c.need("copies to offer: 0" in r.text, "lost: offered a backup of a good save")
    slot_file = lost.run_dir / "work" / "quick" / "slot_1.pla"
    slot_file.write_bytes(slot_file.read_bytes()[:20000])
    r = again("lost_yes", lost, SIMEARTH_PREBOOT_SCRIPT="snap:lost;key:ENTER")
    c.need("is gone or damaged" in r.text and service_results(r) == [("load", 0)],
           f"lost: {service_results(r)}")
    return c, crash


def scenario_backup_restore(args, verbose):
    """F9 > Saved planets > Backups: put a backup that the game's save made back in
    its place and load it, then load it as a new file.  Custom backup folder."""
    c = Checker("backup_restore", verbose)
    env = {"SIMEARTH_BACKUP_DIR": "my backups"}

    # 1. The first quick save becomes a backup; restore it over the second one.
    ui = [
        (13000, "press:Ctrl+1"), (15000, "press:Ctrl+1"), (16000, "press:PAUSE"),
        *saves_page(17000, "LEFT", "snap:backups", *["TAB"] * 6, "ENTER", "snap:restore",
                    "LEFT", "LEFT", "ENTER"),
        (19500, "snap:ask"), (19600, "key:TAB"), (19700, "key:ENTER"),
        *saves_page(21500, "LEFT", "snap:after"), (22500, "key:F9"),
    ]
    run = quick_run("backup_restore", 24, ui, args, extra=env)
    common_boot_checks(c, run)
    did = re.findall(r"\[UI\] saves_(\w+) '([^'\n]*)'", run.text)
    c.need([d[0] for d in did] == ["restored", "load"] and
           all(p.replace("\\", "/").endswith("/work/quick/slot_1.pla") for _, p in did),
           f"actions {did}")
    loads = [r for op, r in service_results(run) if op == "load"]
    c.need(loads == [4, 0], f"load results {loads}")        # 4: unsaved progress
    folder = run.run_dir / "my backups"
    index = folder / "saves.index"
    rows = [x.split(" ", 4) for x in index.read_text(encoding="utf-8").splitlines()[1:]] \
        if index.is_file() else []                  # date, size, reason, name, origin
    c.need([r[2] for r in rows] == ["save", "restore"], f"index {rows}")
    c.need(sorted(r[3] for r in rows) == sorted(p.name for p in folder.glob("*.pla")),
           "the index does not match the backups")
    c.need({p.name for p in folder.iterdir()} == {"saves.index", *(r[3] for r in rows)},
           "other files in the backup folder")
    if len(rows) != 2:
        return c, run
    first, second = ((folder / r[3]).read_bytes() for r in rows)
    c.need(first != second, "both backups are the same planet")
    c.need(quick_slot(run, 1) == first, "the slot is not what the backup holds")
    c.need(not (run.run_dir / "work" / "backups").exists(), "used the default folder")

    # 2. From the title screen: a backup without an index line, as a new file, beside
    # a damaged one that is not offered.
    def seed(d):
        (d / "my backups").mkdir()
        (d / "my backups" / "earth_20260102-030405-006-001.pla").write_bytes(first)
        (d / "my backups" / "earth_20270102-030405-006-001.pla").write_bytes(first[:9000])
    ui = saves_page(3000, "LEFT", *["TAB"] * 6, "ENTER", "snap:damaged", "DOWN",
                    *["TAB"] * 6, "ENTER", "snap:new", "ENTER")
    run2 = quick_run("backup_restore_new", 9, ui, args, extra=env, prepare=seed,
                     planet=False)
    common_boot_checks(c, run2)
    c.need(re.findall(r"\[UI\] saves_(\w+) '([^'\n]*)'", run2.text) ==
           [("restored", "earth.pla"), ("load", "earth.pla")], "new file: wrong actions")
    c.need(service_results(run2) == [("load", 0)], f"loads {service_results(run2)}")
    new = run2.run_dir / "earth.pla"
    c.need(new.is_file() and new.read_bytes() == first, "earth.pla is not the backup")
    return c, run


def scenario_save_manager(args, verbose):
    """F9 > Saved planets: files the game wrote itself are listed with what is in
    them, copied, renamed, deleted and loaded through the game's own reader, with
    the question about unsaved progress.  A damaged file cannot be loaded."""
    c = Checker("save_manager", verbose)
    page = saves_page

    # 1. Two quick saves, so that the first one becomes a backup.  Copy the slot to
    # the planets, rename the copy, load the backup, then delete the copy.
    ui = [
        (13000, "press:Ctrl+1"), (14000, "press:Ctrl+1"), (15000, "press:PAUSE"),
        *page(16500, "RIGHT", "snap:quick", *["TAB"] * 6, "ENTER", "snap:copied",
              "TAB", "ENTER", "str:My world", "snap:name", "ENTER", "snap:renamed"),
        (18000, "key:F9"),
        *page(18500, "RIGHT", "RIGHT", "RIGHT", "snap:backup", "ENTER"),
        (20500, "snap:ask"), (20600, "key:TAB"), (20700, "key:ENTER"),
        *page(22500, "DELETE", "snap:trash", "TAB", "ENTER", "snap:delete", "TAB",
              "ENTER", "snap:deleted", "BACKTAB", *["TAB"] * 5, "ENTER", "snap:grid"),
        (24000, "key:F9"),
    ]
    run = quick_run("save_manager", 26, ui, args)
    common_boot_checks(c, run)
    did = re.findall(r"\[UI\] saves_(\w+) '([^'\n]*)'", run.text)
    backups = sorted((run.run_dir / "work" / "backups").glob("*.pla"))
    c.need(len(backups) == 1, f"backups {backups}")
    want = [("copied", "Random World.pla"), ("renamed", "My world.pla"),
            ("load", f"work/backups/{backups[0].name if backups else ''}"),
            ("deleted", "My world.pla")]
    c.need(did == want, f"actions {did}, want {want}")
    loads = [r for op, r in service_results(run) if op == "load"]
    c.need(loads == [4, 0], f"load results {loads}")        # 4: unsaved progress
    answers = re.findall(r"\[HOST\] load question: (\w+)", run.text)
    c.need(answers == ["open", "load"], f"question {answers}")
    c.need(len(quick_slot(run, 1)) == 40987, "the quick save changed")
    c.need(not list(run.run_dir.glob("*.pla")), "the deleted copy is still there")
    if not backups:
        return c, run
    good = backups[0].read_bytes()

    # 2. From the title screen: a damaged file, then a good one.
    def seed(d):
        (d / "broken.pla").write_bytes(good[:30000])
        os.utime(d / "broken.pla", (1.8e9, 1.8e9))
        (d / "fine.pla").write_bytes(good)
    ui = [*page(3000, "ENTER", "snap:broken"), *page(5000, "str:fine", "ENTER", "ENTER")]
    ui.insert(-len(page(0, "", "", "")), (4500, "key:F9"))
    run2 = quick_run("save_manager_title", 9, ui, args, prepare=seed, planet=False)
    common_boot_checks(c, run2)
    c.need(service_results(run2) == [("load", 0)], f"loads {service_results(run2)}")
    c.need(osd_texts(run2) == ["Loaded: fine.pla (Random World)"], f"{osd_texts(run2)}")
    c.need((run2.run_dir / "fine.pla").read_bytes() == good, "loading changed the file")
    return c, run


def scenario_auto_pause(args, verbose):
    """pause_unfocused and pause_minimized (issue #29): time stops while the window is
    away and goes on afterwards, but not if the player paused it; also when both
    reasons overlap and when a planet is loaded meanwhile."""
    import overlay_rows
    name = "auto_pause"
    away = [
        (14000, "window:blur"), (15900, "window:focus"),
        # Both reasons: time goes on only after the last one has ended.
        (17200, "window:blur"), (17300, "window:minimize"), (18000, "window:focus"),
        (19200, "window:restore"),
        # The player had paused before.
        (20500, "press:PAUSE"), (21200, "window:blur"), (21300, "window:minimize"),
        (21700, "window:restore"), (21800, "window:focus"), (23000, "press:PAUSE"),
        # The player pauses while the window is minimized.
        (24000, "window:minimize"), (24700, "press:PAUSE"), (25200, "window:restore"),
        (26700, "press:PAUSE"),
        # A planet is loaded while the window is in the background.
        (28000, "window:blur"), (28700, "press:Ctrl+1"), (29400, "press:Ctrl+Shift+1"),
        (31600, "window:focus"),
    ]
    snaps = [(14700, "blur1"), (15700, "blur2"), (17100, "back"),
             (17900, "both1"), (19100, "both2"), (20400, "both_back"),
             (21100, "user1"), (22800, "user2"), (23900, "user_back"),
             (25100, "hand1"), (26500, "hand2"), (27800, "hand_back"),
             (30600, "load1"), (31500, "load2"), (33500, "load_back")]
    # Enter closes an event notice, which would stop time by itself.
    keys = [(t, KEY_ENTER) for t in (1200, 2400, 16500, 19800, 23500, 27300, 32500, 33000)]
    mouse = mouse_script(new_world_flow_mouse(pause_ms=None))

    def play(run_name, ui, extra, holds=()):
        # Its own settings file: one run changes a setting, which is saved.
        extra = {"SIMEARTH_PREFS": str(ROOT / "work" / "playtest" / run_name / "host.ini"),
                 "SIMEARTH_UI_SCRIPT": snaps_script([(13000, "press:CTRL+F6"), *ui]),
                 **extra}
        return run_scenario(run_name, keys_script(keys), mouse, snaps_script(snaps), 35,
                            args.exe, args.game_dir, extra=extra,
                            holds=[*NEW_WORLD_HOLDS, (13900, "planet"), *holds])

    run = play(name, away, {"SIMEARTH_PAUSE_UNFOCUSED": "1", "SIMEARTH_PAUSE_MINIMIZED": "1"},
               [(t, "paused") for t in (14600, 17850, 21050, 24600, 28600)])
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    titles = check_window_titles(c, run)[1:]
    modes = [t.rsplit(" - ", 1)[-1] for t in titles]
    modes = [m for i, m in enumerate(modes) if i == 0 or m != modes[i - 1]]
    steps = snap_steps(run)
    c.note(f"steps {steps}, speeds {modes}, last title {titles[-1]!r}")
    c.need(modes == ["Fast"] + ["Moderate", "Paused"] * 5 + ["Moderate"],
           f"speeds {modes}")
    if not c.need(len(steps) == len(snaps), "missing snapshots: the game never paused"):
        return c, run
    for a, b in (("blur1", "blur2"), ("both1", "both2"), ("user1", "user2"),
                 ("hand1", "hand2"), ("load1", "load2")):
        c.need(steps[a] == steps[b], f"time passed between {a} and {b}")
    for a, b in (("blur2", "back"), ("both2", "both_back"), ("user2", "user_back"),
                 ("hand2", "hand_back"), ("load2", "load_back")):
        c.need(steps[b] > steps[a], f"time stood still between {a} and {b}")
    c.need(service_results(run) == [("save", 0), ("load", 0)],
           f"save and load {service_results(run)}")
    # The game's own clock in its title bar, which stands still with the steps.
    frames = {n: run.snap(n) for n in ("blur1", "blur2", "back")}
    if c.need(all(frames.values()), "missing snapshot"):
        bar = (0, 0, 640, 14)
        c.need(diff_pixels(frames["blur1"], frames["blur2"], bar) == 0,
               "the clock in the game moved")

    # Turned on and off in the settings, from the keyboard, while minimized.
    live = [(14000, "window:minimize"), (14200, "press:CTRL+F9"),
            *[(14300 + 5 * i, "key:TAB") for i in range(4)],
            *[(int(t), e) for t, e in (s.split(":", 1) for s in overlay_rows.downs(
                "pause_minimized", 14350).rstrip(";").split(";"))],
            (14500, "key:ENTER"), (16200, "key:ENTER"), (18000, "key:F9")]
    run3 = play(name + "_live", live, {})
    applied = re.findall(r"\[UI\] apply id=pause_minimized value=(\w+)", run3.text)
    posted = re.findall(r"\[HOST\] command (\w+) posted", run3.text)
    c.need(applied == ["true", "false"] and posted == ["51", "53", "51"],
           f"changed while minimized: applied {applied}, commands {posted}")

    # Both settings off: the same window events change nothing.
    ui = [e for e in away if e[1].startswith("window:")]
    run2 = play(name + "_off", ui, {})
    posted = re.findall(r"\[HOST\] command (\w+) posted", run2.text)
    c.need(posted == ["51"], f"commands with the settings off: {posted}")
    steps = [n for _, n in sorted(snap_steps(run2).items(),
                                  key=lambda kv: [s for _, s in snaps].index(kv[0]))]
    c.need(all(a < b for a, b in zip(steps, steps[1:])),
           f"time stopped with the settings off: {steps}")
    return c, run


def scenario_first_planet(args, verbose):
    """The first-planet checklist: each step is ticked off by really doing it, the
    panel steps aside for menus and dialogs, its Close button turns the setting
    off, and the game runs exactly as without it."""
    import overlay_rows
    name = "first_planet"
    mouse = new_world_flow_mouse(pause_ms=13200)
    mouse.extend(slow_click_events(15000, *EDIT_SOURCE_BUTTON))
    mouse.extend(slow_click_events(16000, *TERRAIN_TOOL_ICON))
    mouse.extend(slow_click_events(17000, *TERRAIN_ROCK_ROW))
    mouse += ["18000:300:80:0", "18150:300:80:1", "18450:420:86:1", "18750:600:340:1",
              "18950:600:340:0"]
    mouse.extend(slow_drag_events(20000, *GRAPHS_TITLE, *GRAPH_AIR_SAMPLE))
    mouse.append("20900:600:340:0")
    mouse.extend(slow_drag_events(22000, 10, 8, *FILE_SAVE))
    keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER), (24000, KEY_ENTER)])
    snaps = snaps_script([(12900, "start"), (19500, "painted"), (21500, "graph"),
                          (25500, "end")])
    ui = snaps_script([(4500, "snap:none"), (12900, "snap:planet"), (13450, "snap:menu"),
                       (21500, "snap:graph"), (25500, "snap:done"),
                       (25800, "mouse:390:123:0:1"), (25850, "mouse:390:123:0:0"),
                       (26300, "snap:closed"),
                       *((26400 + 20 * i, f"key:{k}") for i, k in
                         enumerate(overlay_rows.menu_keys("guide"))),
                       (26900, "snap:page")])

    def go(tag, body):
        return run_scenario(
            f"{name}_{tag}", keys, mouse_script(mouse), snaps, 28, args.exe,
            args.game_dir,
            extra={"SIMEARTH_UI_SCRIPT": ui, "SIMEARTH_PREFS": "host.ini",
                   "SIMEARTH_FILE_DIALOG_SCRIPT": "save:first.pla"},
            prepare=lambda d: (d / "host.ini").write_text(body, encoding="utf-8"),
            holds=[*NEW_WORLD_HOLDS, (13400, "menu-open"), (14500, "paused")])

    run = go("on", "checklist = on\n")
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    done = re.findall(r"^\[HOST\] guide done (\S+)\r?$", run.text, re.M)
    c.note(f"steps in order: {done}")
    c.need(done == ["step.planet", "step.speed", "step.land", "step.graph", "step.save"],
           f"steps {done}")
    prefs = (run.run_dir / "host.ini").read_text(encoding="utf-8")
    c.need(re.search(r"^checklist = (false|off)\r?$", prefs, re.M),
           f"Close was not saved: {prefs!r}")
    c.need("guide_seen = step.planet,step.speed,step.land,step.graph,step.save" in prefs,
           f"progress was not saved: {prefs!r}")

    off = go("off", "# nothing\n")
    common_boot_checks(c, off)
    c.need("guide" not in off.text, "the guide left output while off")
    c.need((off.run_dir / "host.ini").read_text(encoding="utf-8") == "# nothing\n",
           "the guide wrote settings while off")
    for snap in ("start", "painted", "graph", "end"):
        a, b = run.snap(snap), off.snap(snap)
        c.need(a and b and a.rows == b.rows, f"game picture {snap} differs with the guide")

    def shot(r, tag):
        return (r.run_dir / "work" / f"ui_{tag}.ppm").read_bytes()
    for tag in ("planet", "graph", "done"):
        c.need(shot(run, tag) != shot(off, tag), f"no panel at {tag}")
    for tag in ("menu", "closed"):
        c.need(shot(run, tag) == shot(off, tag), f"panel still shown at {tag}")
    return c, run


def scenario_save_bundle(args, verbose):
    """A planet the game wrote goes into a bundle through the F9 page, comes out of it
    in an empty folder with the same bytes, and the game loads it."""
    import overlay_rows
    c = Checker("save_bundle", verbose)

    def keys(t, *names):
        return [(t + 40 * i, f"key:{k}") for i, k in enumerate(names)]

    ui = [*keys(13500, *overlay_rows.menu_keys("save")),
          *keys(18000, *overlay_rows.menu_keys("bundle")),
          (19300, "snap:export"), *keys(19400, "TAB", "TAB", "TAB", "ENTER"),
          (20300, "snap:exported")]
    run = run_scenario(
        "save_bundle_export", keys_script([(t, KEY_ENTER) for t in (1200, 2400, 16500)]),
        mouse_script(new_world_flow_mouse(pause_ms=None)), "", 22,
        args.exe, args.game_dir,
        extra={"SIMEARTH_UI_SCRIPT": snaps_script(ui),
               "SIMEARTH_FILE_DIALOG_SCRIPT": "save:gaia.pla;save:planets.zip"},
        holds=[*NEW_WORLD_HOLDS, (13400, "planet")])
    common_boot_checks(c, run)
    saved, packed = run.run_dir / "gaia.pla", run.run_dir / "planets.zip"
    c.need("[UI] bundle: Files exported: 1" in run.text, "nothing was exported")
    if not c.need(saved.is_file() and packed.is_file(), "no planet or no bundle"):
        return c, run
    data = saved.read_bytes()

    def prepare(d):
        (d / "planets.zip").write_bytes(packed.read_bytes())

    ui = [*keys(4000, *overlay_rows.menu_keys("bundle")),
          *keys(5300, "TAB", "TAB", "ENTER"), (6200, "snap:import"), (6300, "key:ENTER"),
          (7300, "snap:imported"), (7400, "key:F9"),
          *keys(8500, *overlay_rows.menu_keys("load"))]
    run2 = run_scenario(
        "save_bundle_import", keys_script([(t, KEY_ENTER) for t in (1200, 2400)]),
        mouse_script(["0:600:340:0"]), "", 14, args.exe, args.game_dir, prepare=prepare,
        extra={"SIMEARTH_UI_SCRIPT": snaps_script(ui),
               "SIMEARTH_FILE_DIALOG_SCRIPT": "open:planets.zip;open:gaia.pla"})
    common_boot_checks(c, run2)
    c.need("[UI] bundle: Files imported: 1." in run2.text, "nothing was imported")
    got = run2.run_dir / "gaia.pla"
    c.need(got.is_file() and got.read_bytes() == data, "not the same bytes")
    loads = [r for op, r in service_results(run2) if op == "load"]
    c.need(loads == [0], f"load results {loads}")
    return c, run


def scenario_screen_cards(args, verbose):
    """The cards that explain a game window: each comes up when the window is first
    opened, never again in the next run, and the game runs as without them."""
    name = "screen_cards"
    mouse = new_world_flow_mouse(pause_ms=13200)
    mouse.extend(slow_click_events(15000, *EDIT_SOURCE_BUTTON))
    opens = [(GRAPHS_TITLE, GRAPH_AIR_SAMPLE), (GRAPHS_TITLE, GRAPH_ITEMS[0][1:]),
             (GRAPHS_TITLE, GRAPH_ITEMS[2][1:]), (MODELS_TITLE, MODEL_ITEMS[0][1:]),
             (WINDOWS_TITLE, HISTORY_ITEM), (WINDOWS_TITLE, WINDOW_VIEW_ITEMS[1][1:3]),
             (WINDOWS_TITLE, WINDOWS_MENU_GLOBE)]
    tags = ["edit", "air", "biomes", "technology", "models", "history", "report", "globe"]
    for i, (title, item) in enumerate(opens):
        mouse.extend(slow_drag_events(17000 + 2000 * i, *title, *item))
        mouse.append(f"{17900 + 2000 * i}:600:340:0")
    times = [16500 + 2000 * i for i in range(len(tags))]
    keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
    snaps = snaps_script(list(zip(times, tags)))
    ui = snaps_script([(t, f"snap:{tag}") for t, tag in zip(times, tags)])
    seen = "card.edit,card.graphs,card.technology,card.models,card.history,card.report,card.globe"

    def go(tag, body):
        return run_scenario(
            f"{name}_{tag}", keys, mouse_script(mouse), snaps, 32, args.exe,
            args.game_dir,
            extra={"SIMEARTH_UI_SCRIPT": ui, "SIMEARTH_PREFS": "host.ini"},
            prepare=lambda d: (d / "host.ini").write_text(body, encoding="utf-8"),
            holds=[*NEW_WORLD_HOLDS, (14500, "paused")])

    def shown(r):
        return re.findall(r"^\[HOST\] guide shows (\S+)\r?$", r.text, re.M)

    def shot(r, tag):
        return (r.run_dir / "work" / f"ui_{tag}.ppm").read_bytes()

    c = Checker(name, verbose)
    first = go("first", "screen_cards = on\n")
    prefs = (first.run_dir / "host.ini").read_text(encoding="utf-8")
    second = go("second", prefs)
    off = go("off", "# nothing\n")
    for r in (first, second, off):
        common_boot_checks(c, r)
    c.note(f"cards in order: {shown(first)}")
    c.need(",".join(shown(first)) == seen, f"cards {shown(first)}")
    c.need(f"guide_seen = {seen}" in prefs, f"cards were not saved as seen: {prefs!r}")
    c.need(not shown(second), f"shown again in the next run: {shown(second)}")
    c.need("guide" not in off.text, "the cards left output while off")
    c.need((off.run_dir / "host.ini").read_text(encoding="utf-8") == "# nothing\n",
           "the cards wrote settings while off")
    for tag in tags:
        a, b, d = first.snap(tag), second.snap(tag), off.snap(tag)
        c.need(a and b and d and a.rows == d.rows and b.rows == d.rows,
               f"game picture {tag} differs with cards")
        c.need(shot(first, tag) != shot(off, tag), f"no card in the picture at {tag}")
        c.need(shot(second, tag) == shot(off, tag), f"something shown again at {tag}")
    return c, first


def scenario_goals(args, verbose):
    """The guided goals, played through on a Random World by letting time run at
    Uncapped speed: each is reached by the game's own values, and the planet is the
    same, byte for byte, as in a run without them."""
    name = "goals"
    end = 98
    keys = [(1200, KEY_ENTER), (2400, KEY_ENTER)]
    keys += [(t, KEY_ENTER) for t in range(14500, 93000, 300)]     # closes notices
    mouse = new_world_flow_mouse(pause_ms=None)
    mouse.extend(slow_drag_events(12500, *SPEED_TITLE, *SPEED_ITEMS["uncapped"]))
    mouse.append("13900:600:340:0")
    ui = snaps_script([(12000, "snap:start"), (92000, "press:PAUSE"),
                       (94000, "press:Ctrl+1"), (97000, "snap:done")])

    def go(tag, body):
        return run_scenario(
            f"{name}_{tag}", keys_script(keys), mouse_script(mouse), "", end, args.exe,
            args.game_dir,
            extra={"SIMEARTH_UI_SCRIPT": ui, "SIMEARTH_PREFS": "host.ini"},
            prepare=lambda d: (d / "host.ini").write_text(body, encoding="utf-8"),
            holds=NEW_WORLD_HOLDS)

    with concurrent.futures.ThreadPoolExecutor(2) as pool:
        run, off = pool.map(lambda a: go(*a), [("on", "goals = on\n"), ("off", "# nothing\n")])
    c = Checker(name, verbose)
    for r in (run, off):
        common_boot_checks(c, r)
    got = re.findall(r"^\[HOST\] guide goal (\S+) age=(\d+) biomass=(\d+) population=(\d+)\r?$",
                     run.text, re.M)
    for g in got:
        c.note("%s at %s million years, BioMass %s, Population %s" % g)
    c.need([g[0] for g in got] ==
           ["goal.random.life", "goal.random.evolution", "goal.random.civilization"],
           f"goals {got}")
    # The game's own notices tell the same story.
    ages = {text: int(age.replace(",", "")) for age, text in re.findall(
        r'^\[HOST\] event .* date="([\d,]+),\d{3},\d{3}\.\d Years" text="(LIFE HAS FORMED|'
        r'EVOLUTION TIME SCALE|CIVILIZATION TIME SCALE)"', run.text, re.M)}
    if len(got) == 3:
        c.need(int(got[0][1]) > ages.get("LIFE HAS FORMED", 9999), "BioMass before life")
        c.need(abs(int(got[1][1]) - ages.get("EVOLUTION TIME SCALE", -999)) <= 30,
               f"Evolution at {got[1][1]}, but the game says {ages}")
        c.need(int(got[0][2]) >= 1000 and int(got[2][3]) >= 10 and
               int(got[2][1]) >= ages.get("CIVILIZATION TIME SCALE", 9999),
               f"goals {got} do not fit the game: {ages}")
    prefs = (run.run_dir / "host.ini").read_text(encoding="utf-8")
    c.need("guide_seen = goal.random.life,goal.random.evolution,goal.random.civilization"
           in prefs, f"goals were not saved: {prefs!r}")

    def data(r, file):
        return (r.run_dir / "work" / file).read_bytes()
    for file in ("dgroup.bin", "timeout.bmp"):
        c.need(data(run, file) == data(off, file), f"the goals changed {file}")
    saves = [quick_slot(r, 1) for r in (run, off)]
    c.need(len(saves[0]) == 40987, "the planet was not saved")
    c.need(saves[0] == saves[1], "the goals changed the save")
    c.need("guide" not in off.text, "the goals left output while off")
    c.need((off.run_dir / "host.ini").read_text(encoding="utf-8") == "# nothing\n",
           "the goals wrote settings while off")
    for tag in ("start", "done"):
        c.need(data(run, f"ui_{tag}.ppm") != data(off, f"ui_{tag}.ppm"), f"no panel at {tag}")
    return c, run


def scenario_speech(args, verbose):
    """Self-voicing by keyboard alone: menu, settings, reference and guide are read
    when they open and as the focus moves; the log stands in for the voice.  Turned
    on by its shortcut, and without it nothing is said."""
    import overlay_rows
    name = "speech"

    def menu(t, entry):
        return [(t + 100 * i, f"key:{k}") for i, k in
                enumerate(overlay_rows.menu_keys(entry))]

    ui = [
        (13500, "press:Ctrl+F10"), (13800, "press:Ctrl+Shift+F10"),
        *menu(14200, "settings"), (16500, "key:DOWN"), (16700, "key:TAB"),
        (16900, "press:Ctrl+Shift+F10"), (17200, "key:F9"),
        *menu(17600, "reference"), (20000, "str:speech"), (20300, "key:ENTER"),
        (20500, "key:F9"),
        *menu(21000, "guide"), (23500, "key:DOWN"), (23800, "key:F9"),
        (24200, "press:Ctrl+F10"), (24500, "key:F9"), (24800, "key:F9"),
    ]
    run = quick_run(name, 27, ui, args, prepare=lambda d: None,
                    extra={"SIMEARTH_PREFS": "host.ini"})
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    said = re.findall(r'^\[SPEECH\] (?:say|then) "(.*)"\r?$', run.text, re.M)
    c.note(f"said {said}")
    want = ["Speech on", "picture cannot be read", "Lovelock menu. Back to the game",
            "Settings. Display, tab. Scale, choice", "Settings. ", "Back in the game",
            "Lovelock menu", "Reference. edit, empty", "Reading menus aloud",
            "Text. Reading menus aloud. Display and sound",
            "Back in the game", "Guide. ", "Back in the game"]
    at = 0
    for text in want:
        found = next((i for i in range(at, len(said)) if text in said[i]), None)
        c.need(found is not None, f"{text!r} was not said after {said[at - 1:at]}")
        at = found + 1 if found is not None else at
    c.need(said and "Back in the game" in said[-1], "something was said while off")
    c.need("cannot be read:" not in run.text, "a page cannot be read")
    c.need("no speech" not in run.text, "the real voice was tried")

    off = quick_run(name + "_off", 16, [(13500, "key:F9"), (14000, "key:F9")], args)
    common_boot_checks(c, off)
    c.need("[SPEECH]" not in off.text, "speech left output while off")
    return c, run


def scenario_quick_slots(args, verbose):
    """Quick-save and quick-load: the state right after a load at each speed and
    paused, the unsaved-progress question, busy moments, the player's own save,
    bad files, a full disk, and loading from the title screen."""
    c = Checker("quick_slots", verbose)

    # 1. Paused: save, load without a question, save again.  Then edit the
    # slot's contents by letting time pass, and answer the question.
    ui = [
        (13800, "press:Ctrl+1"), (14300, "press:Ctrl+Shift+1"),
        (15600, "press:Ctrl+Shift+1"),
        (16600, "press:Ctrl+2"), (18300, "press:Ctrl+Shift+1"), # time passed
        (18700, "snap:ask"), (18800, "key:ENTER"),              # = Cancel
        (19300, "press:Ctrl+Shift+1"), (19700, "press:Ctrl+3"), # ignored: open
        (19900, "key:ESC"),
        (20400, "press:Ctrl+Shift+1"), (20800, "key:TAB"), (21000, "key:ENTER"),
    ]
    run = quick_run("quick_slots", 24, ui, args,
                    slow_drag_events(12500, *SPEED_TITLE, *SPEED_ITEMS["pause"]) +
                    slow_drag_events(17100, *SPEED_TITLE, *SPEED_ITEMS["fast"]),
                    snaps=[(13700, "ready"), (15500, "before"), (16500, "after")])
    common_boot_checks(c, run)
    want = ["Saved: Slot 1 (Random World)", "Loaded: Slot 1 (Random World)", "Loaded: Slot 1 (Random World)", "Saved: Slot 2 (Random World)",
            "Loaded: Slot 1 (Random World)"]
    c.need(osd_texts(run) == want, f"status texts {osd_texts(run)}, want {want}")
    want = [("save", 0), ("load", 0), ("load", 0), ("save", 0),
            ("load", 4), ("load", 4), ("load", 4), ("load", 0)]
    c.need(service_results(run) == want, f"results {service_results(run)}")
    answers = re.findall(r"\[HOST\] load question: (\w+)", run.text)
    c.need(answers == ["open", "cancel", "open", "cancel", "open", "load"],
           f"question answers {answers}")
    c.need(run.text.count("[SERVICE] new planet") == 1,
           "a new Random World was not noticed")
    one, two = quick_slot(run, 1), quick_slot(run, 2)
    c.need(same_planet(one, two), "a planet changed by saving and loading it")
    c.need(not quick_slot(run, 3), "saved while the question was open")
    a, b = run.snap("before"), run.snap("after")
    if c.need(bool(a and b), "missing snapshot"):
        # Compare two loads: before the first one, the paused game may not have
        # finished redrawing its maps.
        d = diff_pixels(a, b, (0, 110, 640, 350))
        c.need(d == 0, f"two loads of a paused planet look different ({d})")
    if len(one) != 40987:
        return c, run

    def seed(d, slot=1, data=one):
        (d / "work" / "quick").mkdir(parents=True, exist_ok=True)
        (d / "work" / "quick" / f"slot_{slot}.pla").write_bytes(data)

    # 2. Each running speed: load and save in the same pass of the main loop.
    ui, mouse, order = [], [], ["Moderate", "Slow", "Fast", "Ultra Fast", "Uncapped"]
    items = ("moderate", "slow", "fast", "ultra", "uncapped")
    for i, item in enumerate(items):
        t = 13000 + 4500 * i
        mouse += slow_drag_events(t, *SPEED_TITLE, *SPEED_ITEMS[item])
        ui += [(t + 1500, "press:Ctrl+Shift+1"), (t + 2900, "key:TAB"),
               (t + 3000, "key:ENTER")]
    # An Uncapped planet soon has an event to report; Enter closes the notice.
    run = quick_run("quick_slots_speeds", 37, ui, args, mouse, prepare=seed,
                    keys=[(t, KEY_ENTER) for t in range(32200, 36800, 400)])
    common_boot_checks(c, run)
    loads = [r for op, r in service_results(run)]
    c.need(loads == [4, 0] * 5, f"loads at each speed {loads}")
    # The speed named in the title after each load.
    after = re.findall(r"\[SERVICE\] load '[^'\n]*' result=0.*?"
                       r'\[HOST\] title="[^"]* - ([^"-]+)"', run.text, re.S)
    c.need(after == order, f"speeds after loading {after}, want {order}")

    # 3. Busy moments: an open menu, the Save dialog, a dragged window and the
    # overlay.  Then the player's own save, which must still show its prompts.
    mouse = click_events(13000, 10, 8)                          # File menu
    mouse += click_events(16500, 600, 340)
    mouse += ["17500:330:84:0", "17600:330:84:1", "17900:340:100:1",
              "18200:350:120:1", "18900:350:120:0", "19000:600:340:0"]
    mouse += drag_events(20500, 10, 8, *FILE_SAVE)
    mouse += click_events(22700, *SAVE_DIALOG_NAME)
    mouse += click_events(27200, *SAVE_DIALOG_SAVE)
    ui = [(14000, "press:Ctrl+1"),                              # gives up
          (18000, "press:Ctrl+2"),                              # waits
          (19500, "key:F9"), (19700, "press:Ctrl+3"), (19900, "key:F9"),
          (22300, "press:Ctrl+3"),                              # gives up
          (29500, "press:Ctrl+3"),                              # "Saved" is up
          (32500, "press:Ctrl+Shift+3"), (33500, "press:Ctrl+3")]
    keys = [(25000, "1474"), (25400, "1265"), (25800, "1f73"), (26200, "1474"),
            (31500, KEY_ENTER)]
    run = quick_run("quick_slots_busy", 36, ui, args, mouse, keys,
                    snaps=[(22200, "dialog"), (29300, "saved"), (32000, "closed")])
    common_boot_checks(c, run)
    want = ["Not available right now", "Saved: Slot 2 (Random World)", "Not available right now",
            "Not available right now", "Slot 3: There is no save here.",
            "Saved: Slot 3 (Random World)"]
    c.need(osd_texts(run) == want, f"busy texts {osd_texts(run)}, want {want}")
    own = run.run_dir / "test.pla"
    c.need(own.is_file() and own.stat().st_size == 40987,
           "the player's own save is missing")
    a, b = run.snap("saved"), run.snap("closed")
    if c.need(bool(a and b), "missing snapshot"):
        d = diff_pixels(a, b, (200, 140, 440, 210))
        c.need(d > 2000, f"no 'Saved correctly' box after the player's save ({d})")
    # Loading a slot must not make it the file that Save Planet reuses.
    c.need(not quick_slot(run, 1), "slot 1 was written")

    # 4. Bad files and a full disk leave the running planet alone.
    bad = bytearray(one)
    bad[39156] = 99

    def damaged(d):
        seed(d, 1, one[:30000])
        seed(d, 2, bytes(bad))
        seed(d, 3, one)
    ui = [(13500, "press:Ctrl+Shift+1"), (15000, "press:Ctrl+Shift+2"),
          (16500, "press:Ctrl+3")]
    run = quick_run("quick_slots_bad", 20, ui, args, prepare=damaged,
                    extra={"SIMEARTH_SAVE_FAULT": "full:20000"})
    common_boot_checks(c, run)
    want = ["Slot 1: This save is incomplete or has extra data.",
            "Slot 2: This save is damaged: its time scale is not valid.",
            "Slot 3: Not saved: the disk may be full. The old save is unchanged."]
    c.need(osd_texts(run) == want, f"error texts {osd_texts(run)}, want {want}")
    c.need(quick_slot(run, 3) == one, "a failed save changed the old file")
    c.need("load question" not in run.text, "asked before reporting a bad file")
    titles = check_window_titles(c, run)
    c.need(len(set(titles)) > 4, f"the planet stopped running: {titles[-3:]}")

    # 5. From the title screen, then Save Planet must ask for a name.
    run = quick_run("quick_slots_title", 13, [(2800, "press:Ctrl+2"), (4000, "press:Ctrl+Shift+1")], args,
                    mouse=drag_events(8000, 10, 8, *FILE_SAVE), prepare=seed,
                    planet=False, snaps=[(7500, "running"), (10500, "dialog")])
    common_boot_checks(c, run)
    c.need(osd_texts(run) == ["No planet is loaded",
                              "Loaded: Slot 1 (Random World)"], f"texts {osd_texts(run)}")
    c.need("[COPYPROT]" not in run.text, "the copy-protection question came up")
    a, b = run.snap("running"), run.snap("dialog")
    if c.need(bool(a and b), "missing snapshot"):
        d = diff_pixels(a, b, (130, 40, 420, 310))
        c.need(d > 20000, f"Save Planet did not ask for a name ({d})")
    c.need(quick_slot(run, 1) == one, "Save Planet wrote to the slot")

    # 6. Saves that must not happen, through the real program: no backup of the
    # old file, a read-only file, a file that cannot be read, two at once.
    def awkward(d):
        seed(d, 1, one)
        seed(d, 2, one)
        (d / "work" / "quick" / "slot_2.pla").chmod(0o444)
        (d / "work" / "quick" / "slot_3.pla").mkdir()
    ui = [(13500, "press:Ctrl+1"), (15000, "press:Ctrl+2"),
          (16500, "press:Ctrl+Shift+3"), (18000, "press:Ctrl+1"),
          (18000, "press:Ctrl+3")]
    run = quick_run("quick_slots_refused", 24, ui, args, prepare=awkward,
                    extra={"SIMEARTH_SAVE_FAULT": "backup"})
    (run.run_dir / "work" / "quick" / "slot_2.pla").chmod(0o666)
    common_boot_checks(c, run)
    kept = ("Slot 1: Not saved: the old save could not be backed up, so it was "
            "kept.")
    texts = osd_texts(run)
    c.need(texts[:2] == [kept, "Slot 2: Not saved: the file or folder is "
                         "read-only."] and
           texts[2:3] and texts[2].startswith("Slot 3: ") and
           sorted(texts[3:5]) == sorted([kept, "Slot 3: not saved, Lovelock is "
                                         "busy"]), f"refused: texts {texts}")
    c.need(service_results(run)[2:3] == [("load", SAVE_FAIL_READ)],
           f"refused: results {service_results(run)}")
    c.need(quick_slot(run, 1) == one and quick_slot(run, 2) == one,
           "refused: an old slot changed")
    c.need(not list((run.run_dir / "work" / "backups").glob("*")),
           "refused: half a backup was left")

    # 7. The slot folder leads into the game folder (a copy of it).
    game = ROOT / "work" / "playtest" / "quick_slots_game_copy"
    if game.exists():
        remove_tree(game)
    shutil.copytree(args.game_dir, game)
    before = sorted(x.name for x in game.iterdir())
    links = []

    def linked(d):
        link = d / "work" / "quick"
        if os.name == "nt":
            subprocess.run(["cmd", "/c", "mklink", "/J", str(link), str(game)],
                           check=True, stdout=subprocess.DEVNULL)
        else:
            link.symlink_to(game, target_is_directory=True)
        links.append(link)
    copy = argparse.Namespace(**{**vars(args), "game_dir": str(game)})
    try:
        run = quick_run("quick_slots_game", 16, [(13500, "press:Ctrl+1")], copy,
                        prepare=linked)
    finally:
        for link in links:      # the link only, not what it leads to
            os.rmdir(link) if os.name == "nt" else link.unlink()
    common_boot_checks(c, run)
    c.need(osd_texts(run) == ["Slot 1: Not saved: Lovelock does not write to the "
                              "original game folder."], f"game: {osd_texts(run)}")
    c.need(sorted(x.name for x in game.iterdir()) == before,
           "game: something was written to the game folder")
    remove_tree(game)

    # 8. An edited planet, then the player's own Load.  A quick-save asked for
    # just before it must not write the loaded planet into the slot.
    def own_file(d):
        seed(d, 1, one)
        (d / "TEST.PLA").write_bytes(one)
    mouse = slow_drag_events(12500, *SPEED_TITLE, *SPEED_ITEMS["pause"])
    mouse += slow_click_events(14000, *EDIT_SOURCE_BUTTON)
    mouse += slow_click_events(15800, *TERRAIN_TOOL_ICON)
    mouse += slow_click_events(16700, *TERRAIN_PALETTE_ROWS[0][1:])
    mouse += ["17900:110:80:0", "18050:110:80:1", "18350:330:86:1",
              "18650:600:340:1", "18850:600:340:0"]
    mouse += drag_events(22500, 10, 8, *FILE_LOAD)
    mouse += click_events(25000, *LOAD_DIALOG_ROW)
    mouse += click_events(26000, *LOAD_DIALOG_LOAD)
    ui = [(20000, "press:Ctrl+Shift+1"), (20600, "key:TAB"), (20700, "key:ENTER"),
          (25900, "press:Ctrl+1")]
    run = quick_run("quick_slots_own_load", 29, ui, args, mouse, prepare=own_file,
                    snaps=[(19500, "edited"), (24800, "dialog"), (28000, "loaded")])
    common_boot_checks(c, run)
    want = ["Loaded: Slot 1 (Random World)", "Slot 1: Not saved: another planet "
            "was started or loaded first."]
    c.need(osd_texts(run) == want, f"own load: texts {osd_texts(run)}, want {want}")
    c.need(quick_slot(run, 1) == one, "own load: the slot changed")

    # Every guest function that save_service.c compares has done its work in one of
    # these runs.  One missing from g_hooked_fns would be skipped in silence.
    source = (ROOT / "src/recomp/host/save_service.c").read_text(encoding="utf-8")
    hooks = {(kind, fn)
             for kind, start in (("answer", "static int answer("),
                                 ("watch", "static void watch("))
             for fn in re.findall(r'strcmp\(fn, "(\w+)"\)', source[
                 source.index(start):source.index("\n}\n", source.index(start))])}
    seen = set()
    for name in ("", "_speeds", "_busy", "_bad", "_title", "_refused", "_own_load"):
        log = ROOT / "work" / "playtest" / f"quick_slots{name}" / "run.log"
        seen |= set(re.findall(r"\[SERVICE\] hook (\w+) (\w+)", log.read_text(
            encoding="utf-8", errors="replace")))
    c.need(len(hooks) > 10 and hooks == seen,
           f"hooks that never fired: {sorted(hooks - seen)}")
    return c, run


def scenario_autosaves(args, verbose):
    """Rolling autosaves: while running, paused, next to the player's own Save
    dialog, when the game ends, after a failure or a crash, and switched off."""
    import save_format
    c = Checker("autosaves", verbose)
    on = {"SIMEARTH_AUTOSAVE": "1", "SIMEARTH_AUTOSAVE_QUIT": "0"}
    old_name = "Random_World_20200101-000000-000-001.pla"

    def files(run):
        d = run.run_dir / "work" / "autosaves"
        found = sorted(d.glob("*.pla")) if d.is_dir() else []
        for p in found:
            r = subprocess.run([sys.executable, save_format.__file__, str(p)],
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            c.need(r.returncode == 0, f"{run.name}: {p.name}: {r.stdout[-200:]}")
        return found

    def dismiss(start, end):
        """Enter closes the game's notices, which an autosave waits for."""
        return [(t, KEY_ENTER) for t in range(start, end, 3000)]

    # 1. By the planet's years, so once a minute here, keeping two.
    run = quick_run("autosaves", 200, [(198000, "quit")], args, extra={
        **on, "SIMEARTH_AUTOSAVE_YEARS": "10", "SIMEARTH_AUTOSAVE_MINUTES": "0",
        "SIMEARTH_AUTOSAVE_SLOTS": "2"},
        keys=dismiss(20000, 197000))
    common_boot_checks(c, run, expect_rc=(0,))
    saves = files(run)
    made = service_results(run)
    c.need(len(saves) == 2 and made == [("save", 0)] * 3, f"kept {saves} of {made}")
    c.need(osd_texts(run) == ["Autosaved"] * 3, f"texts {osd_texts(run)}")
    c.need(all(p.name.startswith("Random_World_") for p in saves), f"names {saves}")
    c.need(not (run.run_dir / "work" / "backups").exists(), "an autosave was backed up")
    c.need(not list(run.run_dir.glob("*.pla")), "a save beside the player's")
    if not saves:
        return c, run
    good = saves[-1].read_bytes()
    c.need(good != saves[0].read_bytes(), "both autosaves are the same")

    # The game's own loader takes one.
    def own_file(d):
        (d / "TEST.PLA").write_bytes(good)
    mouse = drag_events(14000, 10, 8, *FILE_LOAD)
    mouse += click_events(16500, *LOAD_DIALOG_ROW)
    mouse += click_events(17500, *LOAD_DIALOG_LOAD)
    run = quick_run("autosaves_load", 22, [(13000, "press:CTRL+F6")], args, mouse,
                    prepare=own_file)
    common_boot_checks(c, run)
    c.need("[SERVICE] hook watch fn_094B3" in run.text, "the game did not load one")

    def seed(d):
        (d / "work" / "autosaves").mkdir(parents=True)
        (d / "work" / "autosaves" / old_name).write_bytes(good)
        then = int(time.mktime((2020, 1, 1, 0, 0, 0, 0, 0, -1)))
        os.utime(d / "work" / "autosaves" / old_name, (then, then))
        (d / "work" / "autosaves" / "saves.index").write_text(
            f"lovelock-saves 1\n{then} {len(good)} - {old_name} \n", newline="\n")

    # 2. Paused: one autosave of what was not saved yet, then nothing to do.
    run = quick_run("autosaves_paused", 230, [(14000, "press:PAUSE"), (228000, "quit")],
                    args, extra={**on, "SIMEARTH_AUTOSAVE_MINUTES": "1"})
    common_boot_checks(c, run, expect_rc=(0,))
    c.need(len(files(run)) == 1, f"paused: {len(files(run))} autosaves")

    # 3. Due while the player's own Save dialog is open: it waits, the typed name
    # arrives whole, and the player's file is written first.
    mouse = drag_events(60000, 10, 8, *FILE_SAVE)
    mouse += click_events(62000, *SAVE_DIALOG_NAME)
    mouse += click_events(100000, *SAVE_DIALOG_SAVE)
    keys = [*dismiss(17000, 59000),
            (90000, "1474"), (90400, "1265"), (90800, "1f73"), (91200, "1474"),
            *dismiss(110000, 122000)]
    run = quick_run("autosaves_dialog", 125, [(14000, "press:CTRL+F6"),
                                              (123000, "quit")], args, mouse, keys,
                    extra={**on, "SIMEARTH_AUTOSAVE_MINUTES": "1"})
    common_boot_checks(c, run, expect_rc=(0,))
    c.need((run.run_dir / "test.pla").is_file(), "dialog: the player's save is missing")
    order = [run.text.find(s) for s in ("[SAVE] published 'test.pla'",
                                        "[SAVE] autosaved")]
    c.need(0 <= order[0] < order[1], f"dialog: order {order}")

    # 4. Leaving: the game's own Quit, and the close button with Don't save.  After
    # Save there is nothing left to keep.
    quit_on = {"SIMEARTH_AUTOSAVE": "1"}
    mouse = drag_events(14000, 10, 8, *FILE_QUIT) + click_events(16500, 408, 226)
    run = quick_run("autosaves_quit", 22, [], args, mouse, extra=quit_on)
    common_boot_checks(c, run, expect_rc=(0,))
    c.need(len(files(run)) == 1, f"quit: {len(files(run))} autosaves")
    ui = [(14000, "close"), (14400, "key:TAB"), (14500, "key:TAB"),
          (14600, "key:ENTER")]
    run = quick_run("autosaves_close", 22, ui, args, prepare=seed, extra={
        **quit_on, "SIMEARTH_ASK_BEFORE_CLOSE": "1", "SIMEARTH_AUTOSAVE_SLOTS": "1"})
    common_boot_checks(c, run, expect_rc=(0,))
    left = files(run)
    c.need(len(left) == 1 and left[0].name != old_name, f"close: {left}")
    ui = [(14000, "close"), (14400, "key:TAB"), (14500, "key:ENTER")]
    run = quick_run("autosaves_saved", 22, ui, args, extra={
        **quit_on, "SIMEARTH_ASK_BEFORE_CLOSE": "1",
        "SIMEARTH_FILE_DIALOG_SCRIPT": "save:kept.pla"})
    common_boot_checks(c, run, expect_rc=(0,))
    c.need((run.run_dir / "kept.pla").is_file() and not files(run),
           "saved: an autosave although the planet was just saved")

    # 5. A full disk, and a crash in the middle of the write: the previous
    # autosave stays as it was, even when only one is kept.
    for name, fault, rc in (("full", "full:20000", 0), ("killed", "kill:20000", 9)):
        run = quick_run(f"autosaves_{name}", 80, [(78000, "quit")], args, prepare=seed,
                        keys=dismiss(20000, 77000),
                        extra={**on, "SIMEARTH_AUTOSAVE_MINUTES": "1",
                               "SIMEARTH_AUTOSAVE_SLOTS": "1",
                               "SIMEARTH_SAVE_FAULT": fault})
        common_boot_checks(c, run, expect_rc=(rc,))
        left = files(run)
        c.need([p.name for p in left] == [old_name] and left[0].read_bytes() == good,
               f"{name}: {left}")
        want = ["Autosave: Not saved: the disk may be full. The old save is unchanged."]
        c.need(rc or osd_texts(run) == want, f"{name}: texts {osd_texts(run)}")

    # 6. Off is the default: no file, folder or message.
    run = quick_run("autosaves_off", 200, [(198000, "close")], args)
    common_boot_checks(c, run, expect_rc=(0,))
    c.need(not (run.run_dir / "work" / "autosaves").exists() and
           not service_results(run) and not osd_texts(run),
           "off: something was done")
    return c, run


def scenario_backup_retention(args, verbose):
    """Old backups go after a new one if there is a limit, and only those that Lovelock
    made.  With the default settings none goes, however old."""
    c = Checker("backup_retention", verbose)
    ui = [(t, "press:Ctrl+1") for t in range(14000, 19000, 900)]

    def own(d):
        (d / "work" / "backups").mkdir(parents=True)
        (d / "work" / "backups" / "mine.pla").write_bytes(b"x")
        (d / "slot_1.pla").write_bytes(b"y")

    for name, extra, want in (
            ("backup_retention_default", {"SIMEARTH_BACKUP_DAYS": "0"}, 5),
            ("backup_retention", {"SIMEARTH_BACKUP_KEEP": "2",
                                  "SIMEARTH_BACKUP_DAYS": "0"}, 2)):
        run = quick_run(name, 30, ui, args, extra=extra, prepare=own)
        common_boot_checks(c, run)
        c.need(service_results(run) == [("save", 0)] * 6,
               f"{name}: saves {service_results(run)}")
        d = run.run_dir / "work" / "backups"
        left = sorted(p.name for p in d.glob("slot_1_*.pla"))
        made = re.findall(r"\[SAVE\] backup '[^'\n]*' -> '[^'\n]*?([^'/\\\n]+)'", run.text)
        c.need(len(made) == 5 and left == sorted(made)[-want:],
               f"{name}: left {left} of {made}")
        lines = (d / "saves.index").read_text(encoding="utf-8").splitlines()
        c.need(lines[0] == "lovelock-saves 1" and
               sorted(x.split()[3] for x in lines[1:]) == left, f"{name}: index {lines}")
        c.need(run.text.count("[SAVE] cleaned up: 1 old removed") == 5 - want,
               f"{name}: wrong reports")
        c.need((d / "mine.pla").read_bytes() == b"x" and
               (run.run_dir / "slot_1.pla").read_bytes() == b"y",
               f"{name}: a file of the player was touched")
    return c, run


def scenario_backup_cleanup(args, verbose):
    """F9 > Saved planets > Backups > Clean up: without a limit it only explains that;
    with one, by gamepad, Cancel keeps all and Delete removes what was shown."""
    c = Checker("backup_cleanup", verbose)
    first = quick_run("backup_cleanup_make", 30,
                      [(t, "press:Ctrl+1") for t in range(14000, 19000, 900)], args)
    common_boot_checks(c, first)

    def backups(run):
        d = run.run_dir / "work" / "backups"
        return {p.name: p.read_bytes() for p in d.glob("*.pla")}

    def seed(d):
        shutil.copytree(first.run_dir / "work" / "backups", d / "work" / "backups")
        (d / "work" / "backups" / "mine.pla").write_bytes(b"x")

    made = sorted(backups(first))
    c.need(len(made) == 5, f"backups {made}")
    to_button = ["LEFT", *["TAB"] * 7]

    def shot(run, tag):
        return (run.run_dir / "work" / f"ui_{tag}.ppm").read_bytes()

    # 1. No limit, as by default.
    run = quick_run("backup_cleanup_none", 7, saves_page(
        3000, *to_button, "snap:page", "ENTER", "snap:none", "ENTER", "snap:closed"),
        args, prepare=seed, planet=False, extra={"SIMEARTH_BACKUP_DAYS": "0"})
    common_boot_checks(c, run)
    c.need(sorted(backups(run)) == sorted([*made, "mine.pla"]), "removed without a limit")
    c.need(shot(run, "page") != shot(run, "none"), "no explanation")
    c.need(shot(run, "page") == shot(run, "closed"), "the explanation did not close")
    c.need("[SAVE] cleaned up" not in run.text, "cleaned up without a limit")

    # 2. Two of each planet file: Cancel, then Delete, and what is said about it.
    pad, _, end = pad_script([
        ("press", "A"), ("snap", "ask"), ("press", "A"), ("snap", "cancelled"),
        ("press", "A"), ("press", "Left"), ("snap", "delete"), ("press", "A"),
        ("snap", "done")], 4500)
    ui = snaps_script(saves_page(3000, *to_button, "snap:before")) + ";" + pad
    run = quick_run("backup_cleanup", end // 1000 + 3, [], args, prepare=seed, planet=False,
                    extra={"SIMEARTH_BACKUP_DAYS": "0", "SIMEARTH_BACKUP_KEEP": "2",
                           "SIMEARTH_SPEECH": "1", "SIMEARTH_UI_SCRIPT": ui})
    common_boot_checks(c, run)
    c.need(shot(run, "ask") != shot(run, "before") == shot(run, "cancelled"),
           "Cancel did not go back")
    said = re.findall(r'^\[SPEECH\] (?:say|then) "(.*)"\r?$', run.text, re.M)
    asked = [s for s in said if s.startswith("Clean up?")]
    c.need(len(asked) >= 2 and all("Cancel, button" in s and "To delete for good: 3" in s and
                                   "These stay: 2" in s for s in asked[:1]), f"said {asked}")
    c.need(any("Old saves removed: 3" in s for s in said), f"no result: {said[-3:]}")
    c.need(run.text.count("[SAVE] cleaned up: 3 old removed") == 1, "wrong report")
    left = backups(run)
    c.need(sorted(left) == sorted([*made[-2:], "mine.pla"]), f"left {sorted(left)}")
    c.need(all(left.get(n) == backups(first)[n] for n in made[-2:]) and
           left.get("mine.pla") == b"x", "a file that stays was changed")
    return c, run


def scenario_open_files(args, verbose):
    """Planets from outside: dropped on the window, --open from the title with the
    copy-protection question, refused files, recent planets, and a file handed to a
    game that is already running."""
    import overlay_rows
    c = Checker("open_files", verbose)
    base = ROOT / "work" / "playtest"

    def prefs(name, **more):
        return {"SIMEARTH_PREFS": str(base / name / "host.ini"), **more}

    def recents(run):
        path = run.run_dir / "host.recents.txt"
        if not path.is_file():
            return []
        return [Path(x).name for x in path.read_text(encoding="utf-8").splitlines()
                if not x.startswith("#")]

    def answers(run):
        return re.findall(r"\[HOST\] load question: (\w+)", run.text)

    def menu(t, entry):
        return [(t + 40 * i, f"key:{k}") for i, k in
                enumerate(overlay_rows.menu_keys(entry))]

    # 1. Drops on a running planet, first saved with the game's own Save Planet.
    ui = [*menu(13500, "save"), (16000, "drop:gone.pla"), (17000, "drop:notes.txt"),
          (18000, "key:F9"), (18200, "drop:own.pla"), (19100, "key:ENTER"),  # = Cancel
          (20000, "drop:own.pla"), (20900, "key:TAB"), (21000, "key:ENTER")]
    # Enter closes "Saved correctly" and the game's notice about the first oceans.
    run = quick_run("open_files", 26, ui, args,
                    extra=prefs("open_files", SIMEARTH_FILE_DIALOG_SCRIPT="save:own.pla"),
                    keys=[(t, KEY_ENTER) for t in (15300, 22500, 24000)],
                    prepare=lambda d: (d / "notes.txt").write_text("x"))
    common_boot_checks(c, run)
    texts = [x for x in osd_texts(run) if "game's message" not in x]
    c.need(texts == ["gone.pla: This file is not there.",
                     "notes.txt: Lovelock opens only planet files (.pla).",
                     "Loaded: own.pla (Random World)"], f"drop texts {texts}")
    c.need(answers(run) == ["open", "cancel", "open", "load"], f"question {answers(run)}")
    c.need(recents(run) == ["own.pla"], f"recent planets {recents(run)}")
    own = run.run_dir / "own.pla"
    planet = own.read_bytes() if own.is_file() else b""
    if not c.need(len(planet) == 40987, "no planet file to go on with"):
        return c, run

    def seed(d):
        (d / "mars.pla").write_bytes(planet)
        (d / "cut.pla").write_bytes(planet[:30000])

    # 2. From the title: the game's question comes up, and is answered as for the game's
    # own Load Planet.  Restart must not open the file again, so it is not in argv.
    run = quick_run("open_files_title", 13, [], args, planet=False, prepare=seed,
                    extra=prefs("open_files_title"), options=("--open", "mars.pla"),
                    mouse=click_events(5500, *DLG_CONTINUE),
                    snaps=[(5000, "question"), (9000, "running")])
    common_boot_checks(c, run)
    c.need(run.text.count("[COPYPROT]") == 1, "the copy-protection question was skipped")
    c.need(osd_texts(run)[-1:] == ["Loaded: mars.pla (Random World)"],
           f"texts {osd_texts(run)}")
    c.need(recents(run) == ["mars.pla"], f"recent planets {recents(run)}")
    a, b = run.snap("question"), run.snap("running")
    if c.need(bool(a and b), "missing snapshot"):
        c.need(diff_pixels(a, b) > 20000, "the planet did not come up")

    # 3. Files that cannot be opened: a normal start, with the reason.
    for name, options, want in (
            ("missing", ("--open", "gone.pla"), "gone.pla: This file is not there."),
            ("cut", ("cut.pla",), "cut.pla: This save is incomplete or has extra data."),
            ("off", ("--no-open-files", "--open", "mars.pla"), "mars.pla: Opening files is "
             "turned off in the settings, on the Saves tab.")):
        full = f"open_files_{name}"
        run = quick_run(full, 16, [], args, prepare=seed, extra=prefs(full),
                        options=options)
        common_boot_checks(c, run)
        c.need(want in osd_texts(run), f"{name}: texts {osd_texts(run)}")
        c.need(not any(op == "load" and r == 0 for op, r in service_results(run)),
               f"{name}: something was loaded")
        c.need("[SERVICE] new planet" in run.text, f"{name}: the game did not go on")

    # 4. Recent planets in the F9 menu: a file that is gone, then one that is there.
    def listed(d):
        seed(d)
        (d / "host.recents.txt").write_text(f"{d / 'gone.pla'}\n{d / 'mars.pla'}\n",
                                            encoding="utf-8")
    ui = [*menu(13500, "recents"),
          (14300, "key:ENTER"), (14600, "snap:gone"), (14700, "key:DOWN"),
          (15000, "snap:recents"), (15100, "key:ENTER"),
          (16000, "key:TAB"), (16100, "key:ENTER")]
    run = quick_run("open_files_recent", 20, ui, args, prepare=listed,
                    extra=prefs("open_files_recent"))
    common_boot_checks(c, run)
    c.need(osd_texts(run) == ["Loaded: mars.pla (Random World)"], f"texts {osd_texts(run)}")
    c.need(recents(run) == ["mars.pla", "gone.pla"], f"recent planets {recents(run)}")

    # 5. A second start hands its file over and ends.  Two processes, so real time.
    name = "open_files_handoff"
    instance = f"playtest-{os.getpid()}-{time.time_ns() % 10**9}"
    more = prefs(name, SIMEARTH_INSTANCE=instance, **test_clock.REAL_TIME)
    second = {}

    def start_second():
        log = base / name / "run.log"
        end = time.time() + 60
        while time.time() < end and not (log.is_file() and
                                         b"[HOST] title=" in log.read_bytes()):
            time.sleep(0.2)
        env = {**os.environ, "SIMEARTH_HEADLESS": "1", "SIMEARTH_WATCHDOG": "5", **more}
        t0 = time.time()
        r = subprocess.run([str(args.exe), "--game-dir", args.game_dir, "mars.pla"],
                           cwd=base / name, env=env, capture_output=True, timeout=60)
        second.update(rc=r.returncode, seconds=time.time() - t0,
                      out=r.stdout.decode("utf-8", "replace"))

    helper = threading.Thread(target=start_second)

    def prepare(d):
        seed(d)
        helper.start()
    run = quick_run(name, 16, [], args, planet=False, prepare=prepare, extra=more,
                    keys=[(t, KEY_ENTER) for t in range(5000, 14000, 1000)])
    helper.join()
    common_boot_checks(c, run)
    c.need(second.get("rc") == 0 and "already running" in second.get("out", "") and
           "booting" not in second.get("out", ""), f"second start: {second}")
    c.need("[OPEN] other_start" in run.text and
           "Loaded: mars.pla (Random World)" in osd_texts(run),
           f"not handed over: {osd_texts(run)}")
    return c, run


def scenario_start_with(args, verbose):
    """Starting with the last planet or the list of recent ones; bad entries and the
    default reach the title as usual."""
    import overlay_rows
    import save_format
    c = Checker("start_with", verbose)
    base = ROOT / "work" / "playtest"

    def go(name, seconds, mode=None, prepare=None, ui=(), **more):
        name = f"start_with_{name}"
        env = {"SIMEARTH_PREFS": str(base / name / "host.ini"),
               **({"SIMEARTH_START_WITH": mode} if mode else {}), **more.pop("env", {})}
        run = quick_run(name, seconds, list(ui), args, prepare=prepare, extra=env, **more)
        common_boot_checks(c, run)
        return run

    # A planet file, saved with the game's own Save Planet.  The next start with the
    # same settings file would find it, so the list is copied along below.
    run = go("save", 17, ui=[(13500 + 40 * i, f"key:{k}") for i, k in
                             enumerate(overlay_rows.menu_keys("save"))],
             keys=[(15300, KEY_ENTER)], env={"SIMEARTH_FILE_DIALOG_SCRIPT": "save:own.pla"})
    own = run.run_dir / "own.pla"
    if not c.need(own.is_file() and (run.run_dir / "host.recents.txt").is_file(),
                  "no planet file to go on with"):
        return c, run
    planet = own.read_bytes()

    def listed(*names, content=planet):
        def prepare(d):
            (d / "own.pla").write_bytes(content)
            (d / "host.recents.txt").write_text(
                "".join(f"{d / n}\n" for n in names), encoding="utf-8")
        return prepare

    title = dict(planet=False, mouse=click_events(5500, *DLG_CONTINUE))
    loaded = "Loaded: own.pla (Random World)"

    # 1. Last: through the title, Help and the copy-protection question.
    run = go("last", 12, "last", listed("own.pla", "gone.pla"), **title)
    c.need(osd_texts(run)[-1:] == [loaded], f"last: texts {osd_texts(run)}")
    c.need(run.text.count("[COPYPROT]") == 1, "last: the question was skipped")
    # What it says about the file is what tools/save_format.py reads.
    at = {e["id"]: e for e in save_format._layout(save_format.CHUNKS)}

    def number(where):
        e = at[where["chunk"]]
        return int.from_bytes(planet[e["file_offset"]:e["file_offset"] + e["size"]], "little")
    info = {"id": number(save_format.SCENARIO_ID_WORD),
            "age": number(save_format.SCENARIO_TIME_AGE),
            "fraction": number(save_format.SCENARIO_TIME_FRACTION),
            "digit": number(save_format.SCENARIO_TIME_DIGIT)}
    want = f'{info["age"] * 1000000 + info["fraction"]:,}.{info["digit"]} Years'
    shown = re.findall(r"\[START\] last .* state=0 .* type=\"(.*?)\" date=\"(.*?)\"", run.text)
    c.need(shown == [("Random World", want)] and info["id"] == 4,
           f"last: shown {shown}, in the file {info}")

    # 2. The default, an empty list, a missing and a damaged planet: a normal start.
    for name, mode, prepare, want in (
            ("default", None, listed("own.pla"), None),
            ("empty", "last", None, None),
            ("empty_list", "recent", None, None),
            ("missing", "last", listed("gone.pla", "own.pla"), "gone.pla: File not found."),
            ("cut", "last", listed("own.pla", content=planet[:30000]),
             "own.pla: Damaged or not a planet.")):
        run = go(name, 14, mode, prepare)
        texts = osd_texts(run)
        c.need([want] == [t[:len(want)] for t in texts] if want else not texts,
               f"{name}: texts {texts}")
        c.need("[SERVICE] new planet" in run.text and not service_results(run),
               f"{name}: the usual start did not work")

    # 3. The list: remove a missing planet, then load the one below.
    run = go("recent", 14, "recent", listed("gone.pla", "own.pla"),
             ui=[(600, "snap:list"), (700, "key:DELETE"), (900, "key:ENTER")], **title)
    c.need(osd_texts(run)[-1:] == [loaded], f"recent: texts {osd_texts(run)}")
    left = (run.run_dir / "host.recents.txt").read_text(encoding="utf-8")
    c.need("gone.pla" not in left and "own.pla" in left, f"recent: list {left!r}")
    # Closed without a choice: the title.
    run = go("recent_closed", 14, "recent", listed("own.pla"), ui=[(700, "key:ESC")])
    c.need("[SERVICE] new planet" in run.text and not service_results(run),
           "recent: closing the list did not lead to the title")

    # 4. A file on the command line wins.
    run = go("open", 12, "last", listed("gone.pla"), options=("--open", "own.pla"), **title)
    c.need(osd_texts(run)[-1:] == [loaded] and "gone.pla:" not in run.text,
           f"open: texts {osd_texts(run)}")
    return c, run


def scenario_extension_packs(args, verbose):
    """The sample pack in the F9 menu, next to a broken one: turn it on, take over its
    shortcuts and picture, and find all that again after a new start."""
    import overlay_rows
    c = Checker("extension_packs", verbose)
    base = ROOT / "work" / "playtest"
    sample = ROOT / "extras" / "extensions" / "evening"
    files = ("host.ini", "host.shortcuts.ini")

    def go(name, seconds, ui, prepare=None):
        run = quick_run(name, seconds, ui, args, prepare=prepare,
                        extra={"SIMEARTH_PREFS": str(base / name / "host.ini")})
        common_boot_checks(c, run)
        return run

    def packs(d):
        shutil.copytree(sample, d / "extensions" / "evening")
        (d / "extensions" / "broken").mkdir()
        (d / "extensions" / "broken" / "pack.ini").write_text(
            "format = 1\nname = X\nversion = 1\nauthor = X\ncapabilities = guide\n"
            "guide = ../../secret.txt\n")

    keys = [*overlay_rows.menu_keys("packs"), "DOWN", "ENTER",  # evening: on
            "LEFT", "LEFT", "ENTER", "LEFT", "ENTER"]           # picture, shortcuts
    ui = [(13500 + 40 * i, f"key:{k}") for i, k in enumerate(keys)]
    ui += [(14900, "snap:page"), (15000, "key:F9"), (15500, "press:Ctrl+F11")]
    run = go("extension_packs", 18, ui, packs)
    c.need("[PACK] 'broken' cannot be used: pack.ini, line 6:" in run.text,
           "no reason for the broken pack")
    c.need("[PACK] 'evening'" not in run.text.split("[UI]", 1)[0], "a new pack was not off")
    ini = {f: (run.run_dir / f).read_text(encoding="utf-8")
           if (run.run_dir / f).is_file() else "" for f in files}
    lines = [x for x in ini["host.ini"].splitlines()
             if x.startswith(("extensions", "display_"))]
    c.need(len(lines) == 3 and "display_filter = crt" in lines and
           "display_aspect = 4:3" in lines and
           any(re.fullmatch(r"extensions = evening:[0-9a-f]{8}", x) for x in lines),
           f"settings {lines}")
    c.need("profile = Evening" in ini["host.shortcuts.ini"], "the profile is not in use")
    saved = "Saved: Slot 1 (Random World)"
    c.need(osd_texts(run) == [saved], f"the pack's shortcut: {osd_texts(run)}")

    def again(d):
        packs(d)
        for f in files:
            (d / f).write_text(ini[f], encoding="utf-8")
    run = go("extension_packs_again", 17, [
        (13500, "press:Ctrl+F2"), (13600, "str:sample"), (13900, "snap:topic"),
        (14000, "key:F9"), (15000, "press:Ctrl+F11")], again)
    c.need("[PACK] 'evening' is on" in run.text, "off after a new start")
    c.need(osd_texts(run) == [saved], f"after a new start: {osd_texts(run)}")

    run = go("extension_packs_none", 14, [])
    c.need("[PACK]" not in run.text and not (run.run_dir / "extensions").exists(),
           "something happened without packs")
    return c, run


def scenario_ask_before_close(args, verbose):
    """Closing or restarting with unsaved progress: Save, Don't save, Cancel."""
    c = Checker("ask_before_close", verbose)
    ask = {"SIMEARTH_ASK_BEFORE_CLOSE": "1"}

    def answers(run):
        return re.findall(r"\[HOST\] leave question: (\w+)", run.text)

    # 1. Cancel with Enter and Esc, cancel the Save dialog, restart from the
    # settings without its own confirmation, then save under a new name.
    ui = [(14000, "close"), (14400, "snap:leave"), (14600, "key:ENTER"),
          (15000, "close"), (15400, "key:ESC"),
          (15800, "close"), (16200, "key:TAB"), (16300, "key:ENTER"),
          (17000, "press:CTRL+F9"), (17100, "key:END"), (17200, "key:UP"),
          (17300, "key:ENTER"), (17900, "key:ESC"),
          (18400, "close"), (18800, "key:TAB"), (18900, "key:ENTER")]
    run = quick_run("ask_before_close", 24, ui, args, extra={
        **ask, "SIMEARTH_FILE_DIALOG_SCRIPT": "cancel;save:kept"})
    common_boot_checks(c, run, expect_rc=(0,))
    want = ["open", "cancel"] * 2 + ["open", "save", "open", "cancel",
                                     "open", "save"]
    c.need(answers(run) == want, f"answers {answers(run)}, want {want}")
    c.need(osd_texts(run) == ["Not saved, so the game stays open."],
           f"texts {osd_texts(run)}")
    c.need("[UI] restart_requested" in run.text and
           "[UI] restart_confirm" not in run.text, "restart asked twice")
    c.need(run.text.count("booting recompiled") == 1, "Cancel still restarted")
    c.need("suggest='Random World.pla'" in run.text, "planet name not suggested")
    kept = run.run_dir / "kept.pla"
    c.need(kept.is_file() and kept.stat().st_size == 40987, "kept.pla is missing")

    # 2. A planet with a file: saved there without a dialog, and backed up.
    mouse = drag_events(13500, 10, 8, *FILE_SAVE)
    ui = [(19000, "close"), (19400, "key:TAB"), (19500, "key:ENTER")]
    run = quick_run("ask_before_close_named", 24, ui, args, mouse,
                    keys=[(15500, KEY_ENTER)],
                    extra={**ask, "SIMEARTH_FILE_DIALOG_SCRIPT": "save:own.pla"})
    common_boot_checks(c, run, expect_rc=(0,))
    c.need(answers(run) == ["open", "save"], f"named: answers {answers(run)}")
    c.need("[DIALOG] host save" not in run.text, "asked for a known name")
    c.need(service_results(run) == [("save", 0)], f"named: {service_results(run)}")
    old = list((run.run_dir / "work" / "backups").glob("own_*.pla"))
    own = run.run_dir / "own.pla"
    c.need(len(old) == 1 and own.is_file() and
           old[0].read_bytes() != own.read_bytes(), f"named: backups {old}")

    # The same after a load, but another computer changed or removed the file: ask
    # for a name and say why.  "load-pause" stops the game between opening the file
    # and using it, so that the change comes at a known moment.
    for name, words in (("changed", "was changed outside this game"),
                        ("gone", "is no longer there")):
        newer = b"a newer planet from another computer"
        target = ROOT / "work" / "playtest" / f"ask_before_close_{name}"

        def meddle(d, name=name):
            def wait():
                end = time.time() + 120
                while time.time() < end:
                    log = d / "run.log"
                    if log.exists() and b"[LOAD] checked" in log.read_bytes():
                        if name == "gone":
                            (d / "own.pla").unlink()
                        else:
                            (d / "own.pla").write_bytes(newer)
                        return
                    time.sleep(0.05)
            threading.Thread(target=wait, daemon=True).start()
        mouse = (drag_events(13500, 10, 8, *FILE_SAVE) +
                 drag_events(17000, 10, 8, *FILE_LOAD))
        ui = [(22000, "close"), (22400, "key:TAB"), (22500, "key:ENTER")]
        run = quick_run(target.name, 27, ui, args, mouse, keys=[(15500, KEY_ENTER)],
                        prepare=meddle, extra={
                            **ask, "SIMEARTH_SAVE_FAULT": "load-pause",
                            "SIMEARTH_FILE_DIALOG_SCRIPT":
                            "save:own.pla;open:own.pla;save:mine.pla"})
        common_boot_checks(c, run, expect_rc=(0,))
        own, mine = run.run_dir / "own.pla", run.run_dir / "mine.pla"
        c.need(answers(run) == ["open", "save"], f"{name}: {answers(run)}")
        c.need(f"host save title='own.pla {words}" in run.text, f"{name}: no reason")
        c.need(mine.is_file() and mine.stat().st_size == 40987, f"{name}: not saved")
        c.need(not own.exists() if name == "gone" else own.read_bytes() == newer,
               f"{name}: own.pla was replaced")

    # A name without .pla never replaces a .pla file unasked.
    def mars(d):
        (d / "mars.pla").write_bytes(b"old")
    ui = [(14000, "close"), (14400, "key:TAB"), (14500, "key:ENTER")]
    for name, script, rc in (("cancel", "save:mars;cancel", 3),
                             ("replace", "save:mars;save:mars.pla", 0)):
        run = quick_run(f"ask_before_close_{name}", 18, ui, args, prepare=mars,
                        extra={**ask, "SIMEARTH_FILE_DIALOG_SCRIPT": script})
        common_boot_checks(c, run, expect_rc=(rc,))
        c.need("mars.pla' exists; asking again" in run.text, f"{name}: not asked")
        size = (run.run_dir / "mars.pla").stat().st_size
        c.need(size == (3 if rc else 40987), f"{name}: mars.pla has {size} bytes")

    # 3. A full disk keeps the game open; the system may still end it while the
    # question is up.
    ui = [(14000, "close"), (14400, "key:TAB"), (14500, "key:ENTER"),
          (16500, "close"), (17000, "quit")]
    run = quick_run("ask_before_close_full", 22, ui, args, extra={
        **ask, "SIMEARTH_FILE_DIALOG_SCRIPT": "save:kept.pla",
        "SIMEARTH_SAVE_FAULT": "full:20000"})
    common_boot_checks(c, run, expect_rc=(0,))
    c.need(answers(run) == ["open", "save", "open"], f"full: {answers(run)}")
    c.need(osd_texts(run) == ["kept.pla: Not saved: the disk may be full. "
                              "The old save is unchanged."],
           f"full: texts {osd_texts(run)}")
    c.need(not (run.run_dir / "kept.pla").exists(), "full: a file was left")

    # From the F9 menu: a cancelled and a failed Save leave no page open that
    # would cover the reason.  Quit asks the same.
    import overlay_rows

    def menu(t, entry):
        return [(t + 40 * i, f"key:{k}") for i, k in
                enumerate(overlay_rows.menu_keys(entry))]
    save = ("key:TAB", "key:ENTER")
    ui = [*menu(14000, "restart"), *zip((15400, 15500), save), (16300, "snap:cancel"),
          *menu(17000, "restart"), *zip((18400, 18500), save), (19500, "snap:full"),
          *menu(20500, "quit"), (21900, "key:ESC"), (22600, "quit")]
    run = quick_run("ask_before_close_menu", 26, ui, args, extra={
        **ask, "SIMEARTH_FILE_DIALOG_SCRIPT": "cancel;save:kept.pla",
        "SIMEARTH_SAVE_FAULT": "full:20000"})
    common_boot_checks(c, run, expect_rc=(0,))
    c.need(answers(run) == ["open", "save"] * 2 + ["open", "cancel"],
           f"menu: {answers(run)}")
    c.need(osd_texts(run) == ["Not saved, so the game stays open.",
                              "kept.pla: Not saved: the disk may be full. "
                              "The old save is unchanged."],
           f"menu: texts {osd_texts(run)}")
    pages = re.findall(r"\[UI\] (?:menu_)?(open|close)\b", run.text)
    c.need(pages.count("open") == pages.count("close") == 5, f"menu: pages {pages}")
    c.need(run.text.count("booting recompiled") == 1, "menu: restarted anyway")

    # 4. Don't save; no planet; and a scripted run, which never asks.
    ui = [(14000, "close"), (14400, "key:TAB"), (14500, "key:TAB"),
          (14600, "key:ENTER")]
    run = quick_run("ask_before_close_discard", 22, ui, args, extra=ask)
    common_boot_checks(c, run, expect_rc=(0,))
    c.need(answers(run) == ["open", "discard"], f"discard: {answers(run)}")
    c.need(not service_results(run), "discard: saved anyway")
    run = quick_run("ask_before_close_title", 8, [(3500, "close")], args,
                    extra=ask, planet=False)
    c.need(run.rc == 0 and not answers(run), f"no planet: rc {run.rc}")
    run = quick_run("ask_before_close_script", 22, [(14000, "close")], args)
    common_boot_checks(c, run, expect_rc=(0,))
    c.need(not answers(run), "a scripted run was asked")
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
    """Edit-canvas painting breadth, in parallel paused-world subruns:
    (a) all 8 terrain brush rows across two runs with per-stroke OMEGA cost
    OCR and repeated-stroke/multi-stroke coverage; (b) civilization/life/
    terraforming palette rows (Stone/Bronze/Iron Age cities, Biome Factory,
    Mammal) on a Civilized-timescale world; (c) a Geologic-timescale
    civilization-tool rejection status message.  Also checks the Edit-layout
    energy readout click is inert and that the paused canvas stays stable."""
    merged = Checker("map_paint", verbose)

    def edit_entry_mouse(mouse, snaps, t, label, rx, ry):
        mouse.extend(slow_click_events(t, *TERRAIN_TOOL_ICON))
        mouse.append(f"{t + 450}:600:340:0")
        snaps.append((t + 800, f"pal_{label}"))
        mouse.extend(slow_click_events(t + 900, rx, ry))
        mouse.append(f"{t + 1350}:600:340:0")
        snaps.append((t + 1700, f"sel_{label}"))

    def add_stroke(mouse, snaps, s, x0, y0, x1, y1):
        # Press in the edit map canvas, drag the selected brush, move the held
        # button out past the canvas edge (the commit/apply/redraw gesture),
        # then park the cursor away so only painted pixels are compared.
        mouse += [
            f"{s}:{x0}:{y0}:0",
            f"{s + 150}:{x0}:{y0}:1",
            f"{s + 450}:{x1}:{y1}:1",
            f"{s + 750}:600:340:1",
            f"{s + 950}:600:340:0",
            f"{s + 1100}:600:340:0",
        ]

    def run_terrain(tag, rows, multi_count=0):
        name = f"map_paint_{tag}"
        keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
        mouse = new_world_flow_mouse(pause_ms=12300)
        snaps = [(13200, "base")]
        mouse.extend(slow_click_events(14000, *EDIT_SOURCE_BUTTON))
        mouse.append("14500:600:340:0")
        snaps.append((14900, "edit"))
        if tag == "terrain_a":
            # Clicking the omega readout inside the Edit layout must not edit
            # the value or change the screen.
            mouse.extend(slow_click_events(15200, 40, 284))
            mouse.append("15700:600:340:0")
            snaps.append((16200, "readout_click"))
            t = 16800
        else:
            t = 15800
        entries = []
        for idx, (label, rx, ry) in enumerate(rows):
            edit_entry_mouse(mouse, snaps, t, label, rx, ry)
            s = t + 2100
            y = 80 + idx * 30
            add_stroke(mouse, snaps, s, 110, y, 330, y + 6)
            snaps.append((s + 1450, f"paint_{label}"))
            snaps.append((s + 2400, f"stable_{label}"))
            entries.append({
                "label": label, "pal": f"pal_{label}", "sel": f"sel_{label}",
                "paint": f"paint_{label}", "stable": f"stable_{label}",
                "cost": 50, "row_click": (rx, ry),
                "box": (100, y - 10, 340, y + 18),
            })
            t = s + 2700
        for k in range(multi_count):
            label = f"{rows[-1][0]}_again{k + 1}"
            s = t
            y = 80 + (len(rows) + k) * 30
            add_stroke(mouse, snaps, s, 130, y, 340, y + 6)
            snaps.append((s + 1450, f"paint_{label}"))
            snaps.append((s + 2400, f"stable_{label}"))
            entries.append({
                "label": label, "pal": None, "sel": None,
                "paint": f"paint_{label}", "stable": f"stable_{label}",
                "cost": 50, "row_click": None,
                "box": (120, y - 10, 350, y + 18),
            })
            t = s + 2700
        run = run_scenario(name, keys, mouse_script(mouse),
                           snaps_script(snaps), int(t / 1000) + 3,
                           args.exe, args.game_dir)
        c = Checker(name, verbose)
        common_boot_checks(c, run)
        c.need(run.has_input(f"mouse {EDIT_SOURCE_BUTTON[0]},"
                             f"{EDIT_SOURCE_BUTTON[1]} buttons=1"),
               "Edit button click not delivered")
        tool_clicks = sum(1 for _ in rows)
        c.need(run.text.count(f"mouse {TERRAIN_TOOL_ICON[0]},"
                              f"{TERRAIN_TOOL_ICON[1]} buttons=1") >= tool_clicks,
               f"terrain tool clicks delivered "
               f"{run.text.count(f'mouse {TERRAIN_TOOL_ICON[0]},{TERRAIN_TOOL_ICON[1]} buttons=1')}"
               f"/{tool_clicks}")
        for label, rx, ry in rows:
            c.need(run.has_input(f"mouse {rx},{ry} buttons=1"),
                   f"terrain palette {label} click not delivered")
        names = ["base", "edit"]
        if tag == "terrain_a":
            names.append("readout_click")
        for e in entries:
            names += [e["paint"], e["stable"]]
            if e["pal"]:
                names += [e["pal"], e["sel"]]
        frames = {n: run.snap(n) for n in names}
        c.need(all(f is not None for f in frames.values()),
               "missing map_paint terrain snapshots: " +
               ", ".join(n for n, f in frames.items() if f is None))
        if not all(f is not None for f in frames.values()):
            return c, run
        d_edit = diff_pixels(frames["base"], frames["edit"], (0, 60, 640, 350))
        c.note(f"{tag}: Edit canvas diff {d_edit}")
        c.need(d_edit > 5000, f"Edit canvas did not open (diff {d_edit})")
        base_energy = read_omega_energy(frames["base"])
        c.note(f"{tag}: base OMEGA energy {base_energy}")
        c.need(base_energy == 5000,
               f"unexpected starting OMEGA energy {base_energy}")
        if tag == "terrain_a":
            c.need(run.has_input("mouse 40,284 buttons=1"),
                   "energy readout click not delivered")
            c.need(diff_pixels(frames["edit"], frames["readout_click"],
                               (0, 60, 640, 350)) < 100,
                   "clicking the Edit-layout energy readout changed the screen")
            c.need(read_omega_energy(frames["readout_click"]) == 5000,
                   "clicking the energy readout changed its value")
        expected = 5000
        prev_state = frames["edit"]
        prev_sel = frames["edit"]
        preview_hashes = []
        canvas_hashes = []
        for e in entries:
            label = e["label"]
            if e["pal"]:
                pal = frames[e["pal"]]
                sel = frames[e["sel"]]
                d_pal = diff_pixels(prev_state, pal, (0, 60, 640, 350))
                d_close = diff_pixels(pal, sel, (0, 60, 640, 350))
                d_preview = diff_pixels(prev_sel, sel, (0, 35, 90, 145))
                c.note(f"{tag} {label}: palette open diff {d_pal}; select "
                       f"close diff {d_close}; preview diff {d_preview}")
                c.need(d_pal > 1500,
                       f"{tag} {label}: terrain palette did not open (diff {d_pal})")
                c.need(d_close > 2000,
                       f"{tag} {label}: brush selection did not close palette (diff {d_close})")
                c.need(d_preview > 40,
                       f"{tag} {label}: selected brush preview did not change (diff {d_preview})")
                preview_hashes.append(sel.region_hash((0, 35, 90, 145)))
                prev_sel = sel
            paint = frames[e["paint"]]
            stable = frames[e["stable"]]
            expected -= e["cost"]
            got = read_omega_energy(paint)
            got_stable = read_omega_energy(stable)
            d_canvas = diff_pixels(prev_state, paint, (90, 58, 410, 290))
            d_local = diff_pixels(prev_state, paint, e["box"])
            d_full = diff_pixels(prev_state, paint, (0, 60, 640, 350))
            d_stable = diff_pixels(paint, stable, (0, 60, 640, 350))
            c.note(f"{tag} {label}: canvas diff {d_canvas} (local "
                   f"{d_local}, full {d_full}); stable diff {d_stable}; "
                   f"energy {got} (expected {expected})")
            c.need(d_canvas > 100,
                   f"{tag} {label}: brush stroke did not change map canvas (diff {d_canvas})")
            c.need(d_local > 40,
                   f"{tag} {label}: brush stroke did not change local stroke area (diff {d_local})")
            c.need(d_stable < 300,
                   f"{tag} {label}: painted map not stable while paused (diff {d_stable})")
            c.need(got == expected,
                   f"{tag} {label}: energy expected {expected}, got {got}")
            c.need(got_stable == expected,
                   f"{tag} {label}: stable energy expected {expected}, got {got_stable}")
            canvas_hashes.append(paint.region_hash((0, 60, 640, 350)))
            prev_state = stable
        if preview_hashes:
            c.need(len(set(preview_hashes)) == len(preview_hashes),
                   f"{tag}: selected brush previews not all distinct "
                   f"({len(set(preview_hashes))}/{len(preview_hashes)})")
        c.need(len(set(canvas_hashes)) == len(canvas_hashes),
               f"{tag}: painted canvas states not all distinct "
               f"({len(set(canvas_hashes))}/{len(canvas_hashes)})")
        c.need(read_title_year(frames["base"]) is not None and
               read_title_year(frames["base"]) ==
               read_title_year(prev_state),
               f"{tag}: paused title year changed during painting")
        return c, run

    def run_civilized():
        name = "map_paint_civilized"
        keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
        mouse = ["0:600:340:0"]
        mouse.extend(drag_events(3600, 10, 8, *FILE_NEW_PLANET))
        mouse.extend(click_events(5500, *DLG_CONTINUE))
        mouse.extend(click_events(6300, *NEW_PLANET_EASY))
        mouse.extend(click_events(7100, *NEW_PLANET_RANDOM))
        mouse.extend(click_events(8300, 260, 219))  # Civilized TimeScale
        mouse.append("8900:600:340:0")
        mouse.extend(click_events(9300, *NEW_PLANET_BEGIN))
        mouse.extend(click_events(10900, *NEW_PLANET_INTRO_DISMISS))
        mouse.extend(drag_events(12300, 375, 8, *SPEED_PAUSE))
        snaps = [(13200, "base")]
        mouse.extend(slow_click_events(14000, *EDIT_SOURCE_BUTTON))
        mouse.append("14500:600:340:0")
        snaps.append((14900, "edit"))
        # (row label, palette column x, row y, OMEGA cost)
        rows = [
            ("stone_age", 155, 54, 500),
            ("bronze_age", 155, 70, 1000),
            ("iron_age", 155, 86, 1500),
            ("biome_factory", 155, 166, 500),
            ("mammal", 75, 262, 490),
        ]
        t = 15800
        entries = []
        for idx, (label, rx, ry, cost) in enumerate(rows):
            mouse.extend(slow_click_events(t, 29, 54))
            mouse.append(f"{t + 450}:600:340:0")
            snaps.append((t + 800, f"pal_{label}"))
            mouse.extend(slow_click_events(t + 900, rx, ry))
            mouse.append(f"{t + 1350}:600:340:0")
            snaps.append((t + 1700, f"sel_{label}"))
            s = t + 2100
            y = 90 + idx * 30
            add_stroke(mouse, snaps, s, 140, y, 260, y + 6)
            snaps.append((s + 1450, f"paint_{label}"))
            snaps.append((s + 2400, f"stable_{label}"))
            entries.append({"label": label, "cost": cost, "row": (rx, ry),
                            "box": (130, y - 8, 270, y + 18)})
            t = s + 2700
        run = run_scenario(name, keys, mouse_script(mouse),
                           snaps_script(snaps), int(t / 1000) + 3,
                           args.exe, args.game_dir)
        c = Checker(name, verbose)
        common_boot_checks(c, run)
        c.need(run.text.count("mouse 29,54 buttons=1") >= len(rows),
               "life/civilization palette icon clicks were not all delivered")
        for label, rx, ry, _cost in rows:
            c.need(run.has_input(f"mouse {rx},{ry} buttons=1"),
                   f"civilization/life palette {label} click not delivered")
        names = ["base", "edit"]
        for e in entries:
            names += [f"pal_{e['label']}", f"sel_{e['label']}",
                      f"paint_{e['label']}", f"stable_{e['label']}"]
        frames = {n: run.snap(n) for n in names}
        c.need(all(f is not None for f in frames.values()),
               "missing map_paint civilized snapshots: " +
               ", ".join(n for n, f in frames.items() if f is None))
        if not all(f is not None for f in frames.values()):
            return c, run
        d_edit = diff_pixels(frames["base"], frames["edit"], (0, 60, 640, 350))
        c.need(d_edit > 5000, f"Civilized Edit canvas did not open (diff {d_edit})")
        base_energy = read_omega_energy(frames["base"])
        c.note(f"civilized: base OMEGA energy {base_energy}")
        c.need(base_energy == 5000,
               f"unexpected starting OMEGA energy {base_energy}")
        expected = 5000
        prev_state = frames["edit"]
        prev_sel = frames["edit"]
        preview_hashes = []
        canvas_hashes = []
        for e in entries:
            label = e["label"]
            pal = frames[f"pal_{label}"]
            sel = frames[f"sel_{label}"]
            paint = frames[f"paint_{label}"]
            stable = frames[f"stable_{label}"]
            d_pal = diff_pixels(prev_state, pal, (0, 60, 640, 350))
            d_close = diff_pixels(pal, sel, (0, 60, 640, 350))
            d_preview = diff_pixels(prev_sel, sel, (0, 35, 90, 145))
            expected -= e["cost"]
            got = read_omega_energy(paint)
            got_stable = read_omega_energy(stable)
            d_canvas = diff_pixels(sel, paint, (90, 58, 410, 290))
            d_local = diff_pixels(sel, paint, e["box"])
            d_full = diff_pixels(sel, paint, (0, 60, 640, 350))
            d_stable = diff_pixels(paint, stable, (0, 60, 640, 350))
            c.note(f"civilized {label}: palette open diff {d_pal}; preview "
                   f"diff {d_preview}; canvas diff {d_canvas} (local "
                   f"{d_local}, full {d_full}); stable diff {d_stable}; "
                   f"energy {got} (expected {expected})")
            c.need(d_pal > 1500,
                   f"civilized {label}: palette did not open (diff {d_pal})")
            c.need(d_close > 2000,
                   f"civilized {label}: selecting row did not close palette (diff {d_close})")
            c.need(d_preview > 40,
                   f"civilized {label}: selected tool preview did not change (diff {d_preview})")
            c.need(d_canvas > 80,
                   f"civilized {label}: placement did not change map canvas (diff {d_canvas})")
            c.need(d_local > 40,
                   f"civilized {label}: placement did not change local sprite area (diff {d_local})")
            c.need(d_stable < 300,
                   f"civilized {label}: placed state not stable while paused (diff {d_stable})")
            c.need(got == expected,
                   f"civilized {label}: energy expected {expected}, got {got}")
            c.need(got_stable == expected,
                   f"civilized {label}: stable energy expected {expected}, got {got_stable}")
            preview_hashes.append(sel.region_hash((0, 35, 90, 145)))
            canvas_hashes.append(paint.region_hash((0, 60, 640, 350)))
            prev_state = stable
            prev_sel = sel
        c.need(len(set(preview_hashes)) == len(preview_hashes),
               f"civilized: selected brush previews not all distinct "
               f"({len(set(preview_hashes))}/{len(preview_hashes)})")
        c.need(len(set(canvas_hashes)) == len(canvas_hashes),
               f"civilized: placed canvas states not all distinct "
               f"({len(set(canvas_hashes))}/{len(canvas_hashes)})")
        c.need(read_title_year(frames["base"]) is not None and
               read_title_year(frames["base"]) ==
               read_title_year(prev_state),
               "civilized: paused title year changed during placement")
        return c, run

    def run_reject():
        name = "map_paint_reject"
        keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
        mouse = new_world_flow_mouse(pause_ms=12300)
        snaps = [(13200, "base")]
        mouse.extend(slow_click_events(14000, *EDIT_SOURCE_BUTTON))
        mouse.append("14500:600:340:0")
        snaps.append((14900, "edit"))
        t = 15800
        mouse.extend(slow_click_events(t, 29, 54))
        mouse.append(f"{t + 450}:600:340:0")
        snaps.append((t + 800, "pal"))
        mouse.extend(slow_click_events(t + 900, 155, 54))
        mouse.append(f"{t + 1350}:600:340:0")
        snaps.append((t + 1700, "sel"))
        s = t + 2100
        add_stroke(mouse, snaps, s, 140, 100, 260, 106)
        snaps.append((s + 1450, "rejected"))
        run = run_scenario(name, keys, mouse_script(mouse),
                           snaps_script(snaps), int((s + 2200) / 1000) + 2,
                           args.exe, args.game_dir)
        c = Checker(name, verbose)
        common_boot_checks(c, run)
        c.need(run.has_input("mouse 155,54 buttons=1"),
               "Stone Age palette row click not delivered")
        frames = {n: run.snap(n) for n in ("base", "edit", "pal", "sel", "rejected")}
        c.need(all(f is not None for f in frames.values()),
               "missing map_paint rejection snapshots: " +
               ", ".join(n for n, f in frames.items() if f is None))
        if not all(f is not None for f in frames.values()):
            return c, run
        d_edit = diff_pixels(frames["base"], frames["edit"], (0, 60, 640, 350))
        d_pal = diff_pixels(frames["edit"], frames["pal"], (0, 60, 640, 350))
        d_close = diff_pixels(frames["pal"], frames["sel"], (0, 60, 640, 350))
        d_msg = diff_pixels(frames["sel"], frames["rejected"], (70, 34, 415, 58))
        d_map = diff_pixels(frames["sel"], frames["rejected"], (90, 58, 410, 290))
        energy = read_omega_energy(frames["rejected"])
        c.note(f"reject: edit diff {d_edit}; palette open {d_pal}; select "
               f"close {d_close}; status message diff {d_msg}; map diff "
               f"{d_map}; energy {energy}")
        c.need(d_edit > 5000, f"reject: Edit canvas did not open (diff {d_edit})")
        c.need(d_pal > 1500, f"reject: palette did not open (diff {d_pal})")
        c.need(d_close > 2000,
               f"reject: palette selection did not close palette (diff {d_close})")
        c.need(d_msg > 300,
               f"reject: timescale rejection status message not shown (diff {d_msg})")
        c.need(d_map == 0,
               f"reject: rejected civilization tool changed map pixels (diff {d_map})")
        c.need(energy == 5000,
               f"reject: rejected civilization tool changed OMEGA energy ({energy})")
        return c, run

    def run_budget_reject():
        name = "map_paint_budget_reject"
        keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
        mouse = ["0:600:340:0"]
        mouse.extend(drag_events(3600, 10, 8, *FILE_NEW_PLANET))
        mouse.extend(click_events(5500, *DLG_CONTINUE))
        mouse.extend(click_events(6300, *NEW_PLANET_EASY))
        mouse.extend(click_events(7100, *NEW_PLANET_RANDOM))
        mouse.extend(click_events(8300, 260, 261))  # Technology TimeScale
        mouse.append("8900:600:340:0")
        mouse.extend(click_events(9300, *NEW_PLANET_BEGIN))
        mouse.extend(click_events(10900, *NEW_PLANET_INTRO_DISMISS))
        mouse.extend(drag_events(12300, 375, 8, *SPEED_PAUSE))
        snaps = [(13200, "base")]
        mouse.extend(slow_click_events(14000, *EDIT_SOURCE_BUTTON))
        mouse.append("14500:600:340:0")
        snaps.append((14900, "edit"))
        t = 15800
        # Industrial Age city costs 2000 OMEGA (5000 -> 3000).
        mouse.extend(slow_click_events(t, 29, 54))
        mouse.append(f"{t + 450}:600:340:0")
        snaps.append((t + 800, "pal_industrial"))
        mouse.extend(slow_click_events(t + 900, 155, 102))
        mouse.append(f"{t + 1350}:600:340:0")
        snaps.append((t + 1700, "sel_industrial"))
        s = t + 2100
        add_stroke(mouse, snaps, s, 140, 120, 260, 126)
        snaps += [(s + 1450, "paint_industrial"),
                  (s + 2400, "stable_industrial")]
        t = s + 2700
        # Nanotech Age costs 3500 > remaining 3000: rejected with the dark
        # "This action exceeds your energy budget" modal, no energy spent.
        mouse.extend(slow_click_events(t, 29, 54))
        mouse.append(f"{t + 450}:600:340:0")
        snaps.append((t + 800, "pal_nano"))
        mouse.extend(slow_click_events(t + 900, 155, 150))
        mouse.append(f"{t + 1350}:600:340:0")
        snaps.append((t + 1700, "sel_nano"))
        s2 = t + 2100
        add_stroke(mouse, snaps, s2, 180, 180, 300, 186)
        snaps += [(s2 + 1450, "budget_reject"),
                  (s2 + 2400, "budget_stable")]
        run = run_scenario(name, keys, mouse_script(mouse),
                           snaps_script(snaps), int((s2 + 2800) / 1000) + 2,
                           args.exe, args.game_dir)
        c = Checker(name, verbose)
        common_boot_checks(c, run)
        for frag in ("mouse 155,102 buttons=1", "mouse 155,150 buttons=1"):
            c.need(run.has_input(frag),
                   f"budget-reject palette click not delivered: {frag}")
        frames = {n: run.snap(n) for n in
                  ("base", "edit", "pal_industrial", "sel_industrial",
                   "paint_industrial", "stable_industrial", "pal_nano",
                   "sel_nano", "budget_reject", "budget_stable")}
        c.need(all(f is not None for f in frames.values()),
               "missing map_paint budget-reject snapshots: " +
               ", ".join(n for n, f in frames.items() if f is None))
        if not all(f is not None for f in frames.values()):
            return c, run
        d_edit = diff_pixels(frames["base"], frames["edit"], (0, 60, 640, 350))
        d_pal = diff_pixels(frames["edit"], frames["pal_industrial"],
                            (0, 60, 640, 350))
        d_close = diff_pixels(frames["pal_industrial"], frames["sel_industrial"],
                              (0, 60, 640, 350))
        d_city = diff_pixels(frames["sel_industrial"], frames["paint_industrial"],
                             (90, 58, 410, 290))
        e_city = read_omega_energy(frames["paint_industrial"])
        d_nano_sel = diff_pixels(frames["stable_industrial"], frames["pal_nano"],
                                 (0, 60, 640, 350))
        d_msg = diff_pixels(frames["sel_nano"], frames["budget_reject"],
                            (0, 35, 640, 350))
        d_stable = diff_pixels(frames["budget_reject"],
                               frames["budget_stable"], (0, 60, 640, 350))
        e_reject = read_omega_energy(frames["budget_reject"])
        c.note(f"budget: edit diff {d_edit}; palette open {d_pal}; close "
               f"{d_close}; Industrial city canvas diff {d_city}, energy "
               f"{e_city}; Nanotech palette diff {d_nano_sel}; budget rejection "
               f"modal diff {d_msg}, stable diff {d_stable}, energy {e_reject}")
        c.need(d_edit > 5000, f"budget: Edit canvas did not open (diff {d_edit})")
        c.need(d_pal > 1500, f"budget: palette did not open (diff {d_pal})")
        c.need(d_close > 2000,
               f"budget: palette did not close after Industrial row (diff {d_close})")
        c.need(d_city > 80,
               f"budget: Industrial Age placement did not change canvas (diff {d_city})")
        c.need(e_city == 3000,
               f"budget: Industrial Age energy expected 3000, got {e_city}")
        c.need(d_nano_sel > 1500,
               f"budget: Nanotech palette did not open (diff {d_nano_sel})")
        c.need(d_msg > 5000,
               f"budget: insufficient-energy modal did not appear (diff {d_msg})")
        c.need(d_stable < 300,
               f"budget: insufficient-energy modal not stable (diff {d_stable})")
        c.need(e_reject == 3000,
               f"budget: rejected Nanotech placement changed energy ({e_reject})")
        return c, run

    subs = [
        lambda: run_terrain("terrain_a", TERRAIN_PALETTE_ROWS[:4]),
        lambda: run_terrain("terrain_b", TERRAIN_PALETTE_ROWS[4:],
                            multi_count=2),
        run_civilized,
        run_reject,
        run_budget_reject,
    ]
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
        pre_years = [read_title_year(f) for f in pre]
        post_years = [read_title_year(f) for f in post]
        c.note(f"title year OCR pre={pre_years}; post={post_years}")
        c.need(all(v is not None for v in pre_years + post_years),
               f"could not OCR long-run title years: "
               f"pre={pre_years} post={post_years}")
        if all(v is not None for v in pre_years + post_years):
            c.need(post_years[-1] > post_years[0],
                   f"post-notice title year did not advance "
                   f"({post_years[0]} -> {post_years[-1]})")
    ticks = timer_tick_count(run)
    c.note(f"guest timer IRQ handler dispatches: {ticks}")
    c.need(ticks >= 250,
           f"guest timer handler ran too few times over long run ({ticks})")
    return c, run


def scenario_uncapped_long_run(args, verbose):
    """Run a random world at Uncapped speed past the ~5 billion simulated-year
    regime where the SIM.OVL recursive cell-chain scan (ovl27_2FE6E) used to
    exhaust the guest stack (CRT R6000 stack overflow).  Assert no R6000/R6001,
    bounded guest main-stack usage, no new dispatch misses, and clean shutdown."""
    name = "uncapped_long_run"
    keys = [(1200, KEY_ENTER), (2400, KEY_ENTER)]
    keys += [(ms, KEY_ENTER) for ms in range(20000, 90000, 500)]
    mouse = new_world_flow_mouse(pause_ms=None)
    mouse.extend(slow_drag_events(12500, *SPEED_TITLE, *SPEED_ITEMS["uncapped"]))
    mouse.append("13900:600:340:0")
    snaps = snaps_script([(12000, "base"), (40000, "mid"),
                          (84250, "late1"), (86250, "late2"), (88250, "late3")])
    run = run_scenario(name, keys_script(keys), mouse_script(mouse), snaps, 90,
                       args.exe, args.game_dir)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    c.need("[HOST] speed=uncapped" in run.text,
           "Uncapped speed was not engaged")
    c.need("R6000" not in run.text and "R6001" not in run.text,
           "guest CRT reported R6000/R6001")
    c.need("lifted program terminated via DOS exit code" not in run.text,
           "guest terminated abnormally instead of watchdog shutdown")
    irq = parse_irq_summary(run)
    c.need(irq is not None, "missing [IRQ] summary")
    if irq is not None:
        c.need(irq["unbalanced"] == 0,
               "guest IRQ handler left stack unbalanced")
    m = re.search(r"\[STACK\] main_ss_min_sp=([0-9A-F]{4}) "
                  r"limit=([0-9A-F]{4}) headroom=(-?\d+)", run.text)
    c.need(m is not None, "missing [STACK] summary")
    if m is not None:
        min_sp = int(m.group(1), 16)
        limit = int(m.group(2), 16)
        headroom = int(m.group(3))
        c.note(f"guest main stack min SP={min_sp:04X} limit={limit:04X} "
               f"headroom={headroom}")
        c.need(headroom >= 256,
               f"guest main stack headroom too small ({headroom} bytes)")
    years = []
    for label in ("late1", "late2", "late3"):
        snap = run.snap(label)
        if snap is not None:
            year = read_title_year(snap)
            if year is not None:
                years.append(year)
    c.need(bool(years), "no late snapshot had an OCR-readable title year "
                        "(all missing or covered by a modal)")
    best_year = max(years) if years else None
    c.note(f"late title year OCR samples: {years} (best {best_year})")
    c.need(best_year is not None and best_year >= 5_000_000_000,
           f"did not reach 5-billion-year failure regime (best year {best_year})")
    return c, run


def scenario_energy_controls(args, verbose):
    """Exercise the Civilization Model vertical slider as an OMEGA-spending
    control: each click moves the slider thumb and deducts 30 energy from the
    readout (verified by OCR: 5000 -> 4970 -> 4940 -> 4910 -> 4880), and a
    continuous thumb drag spends in multiples of 30; row/bar clicks only
    change model selection highlight (no energy/bar value edit); cycle all four
    model diagrams with NEXT and return to Civilization; close the model;
    unpause with Speed -> Moderate and verify simulation progression plus
    energy regeneration and OCR'd title-clock year progression."""
    name = "energy_controls"
    keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
    mouse = new_world_flow_mouse()
    snaps = [(13200, "base")]
    mouse.extend(slow_drag_events(13500, *MODELS_TITLE, 150, 70))
    mouse.append("14400:600:340:0")
    snaps.append((15000, "civ"))
    t = 15600
    # Energy allocation/investment rows only select/highlight; clicking a row
    # or dragging a bar must not change energy or the bar values.
    mouse.extend(slow_click_events(t, 495, 107))
    mouse.append(f"{t + 500}:600:340:0")
    snaps.append((t + 1000, "row_science"))
    t += 1600
    mouse.extend(slow_click_events(t, 395, 90))
    mouse.append(f"{t + 500}:600:340:0")
    snaps.append((t + 1000, "row_bio"))
    t += 1600
    mouse += [f"{t}:370:90:0", f"{t + 150}:370:90:1",
              f"{t + 450}:450:90:1", f"{t + 750}:450:90:0",
              f"{t + 900}:600:340:0"]
    snaps.append((t + 1400, "bar_drag"))
    t += 1900
    slider_ys = [115, 115 + 30, 115 + 60, 195]
    slider_labels = []
    for idx, y in enumerate(slider_ys, 1):
        label = f"sl{idx}"
        slider_labels.append(label)
        mouse.extend(slow_click_events(t, 573, y))
        mouse.append(f"{t + 450}:600:340:0")
        snaps.append((t + 900, label))
        t += 1300
    # Continuous slider drag: spend per thumb step (multiple of 30).
    slider_drag_label = "sl_drag"
    mouse += [f"{t}:573:195:0", f"{t + 150}:573:195:1",
              f"{t + 450}:573:135:1", f"{t + 750}:573:135:0",
              f"{t + 900}:600:340:0"]
    snaps.append((t + 1500, slider_drag_label))
    t += 1900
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
                 f"mouse {SPEED_ITEMS['moderate'][0]},{SPEED_ITEMS['moderate'][1]} buttons=1",
                 "mouse 495,107 buttons=1",
                 "mouse 395,90 buttons=1", "mouse 370,90 buttons=1",
                 "mouse 450,90 buttons=1", "mouse 573,135 buttons=1"):
        c.need(run.has_input(frag),
               f"energy scenario input not delivered: {frag}")
    for y in slider_ys:
        c.need(run.has_input(f"mouse 573,{y} buttons=1"),
               f"slider click at y={y} not delivered")
    c.need(run.text.count("mouse 573,72 buttons=1") >= 4,
           "four model NEXT clicks were not delivered")
    names = (["base", "civ", "row_science", "row_bio", "bar_drag"] +
             slider_labels + [slider_drag_label] + next_labels +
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
    # Row selection highlight and bar drag do not edit values.
    d_sel = diff_pixels(frames["civ"], frames["row_science"],
                        (280, 55, 610, 220))
    d_sel_back = diff_pixels(frames["row_science"], frames["row_bio"],
                             (280, 55, 610, 220))
    d_bar = diff_pixels(frames["row_bio"], frames["bar_drag"],
                        (0, 60, 640, 350))
    for label in ("row_science", "row_bio", "bar_drag"):
        c.need(read_omega_energy(frames[label]) == 5000,
               f"{label} changed OMEGA energy "
               f"({read_omega_energy(frames[label])})")
    c.note(f"model row/bar probe: select highlight diff {d_sel}; "
           f"reselect highlight diff {d_sel_back}; bar drag diff {d_bar}")
    c.need(d_sel > 100,
           f"selecting Science row did not change highlight (diff {d_sel})")
    c.need(d_sel_back > 100,
           f"clicking BioEnergy bar did not change highlight (diff {d_sel_back})")
    c.need(d_bar < 100,
           f"dragging allocation bar changed screen/values (diff {d_bar})")
    prev = frames["bar_drag"]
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
    drag_frame = frames[slider_drag_label]
    d_drag_win = diff_pixels(prev, drag_frame, (285, 60, 600, 215))
    d_drag_readout = diff_pixels(prev, drag_frame, (15, 278, 63, 293))
    drag_energy = read_omega_energy(drag_frame)
    drag_delta = (expected_energy - drag_energy
                  if drag_energy is not None else None)
    c.note(f"slider drag: window_diff={d_drag_win} readout_diff="
           f"{d_drag_readout} energy={drag_energy} delta={drag_delta} "
           f"(from {expected_energy})")
    c.need(d_drag_win > 100,
           f"slider drag did not move thumb (diff {d_drag_win})")
    c.need(d_drag_readout > 10,
           f"slider drag did not update OMEGA readout (diff {d_drag_readout})")
    c.need(drag_delta is not None and drag_delta >= 30 and
           drag_delta % 30 == 0,
           f"slider drag spend not a positive multiple of 30 "
           f"(delta {drag_delta}, energy {drag_energy})")
    if drag_energy is not None:
        expected_energy = drag_energy
    window_hashes.append(drag_frame.region_hash((285, 60, 600, 215)))
    c.need(len(set(window_hashes)) == len(window_hashes),
           f"model slider positions not all distinct "
           f"({len(set(window_hashes))}/{len(window_hashes)})")
    prev = drag_frame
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
    c.need(diff_pixels(drag_frame, frames["next4"],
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
    years = []
    for label in run_labels:
        energy = read_omega_energy(frames[label])
        energies.append(energy)
        years.append(read_title_year(frames[label]))
        run_hashes.append(frames[label].region_hash((0, 60, 640, 350)))
    c.note(f"running energy readouts: {energies}; OCR title years: {years}")
    c.need(all(y is not None for y in years),
           f"could not OCR running title years: {years}")
    if all(y is not None for y in years):
        c.need(years[2] > years[0],
               f"title clock year did not advance while running ({years})")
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
        # Open Windows -> Report on the paused Earth Modern world; the
        # Technology Report status panel (fn_128C1) shows real cumulative
        # Population/tech/life values and must stay stable while paused.
        mouse.extend(slow_drag_events(t, *WINDOWS_TITLE, 95, 99))
        mouse.append(f"{t + 900}:600:340:0")
        snaps += [(t + 1500, "report"), (t + 2800, "report2")]
        t += 3300
        run = run_scenario(name, keys, mouse_script(mouse),
                           snaps_script(snaps), int(t / 1000) + 3,
                           args.exe, args.game_dir)
        c = Checker(name, verbose)
        common_boot_checks(c, run)
        c.need(run.text.count("[INPUT] key 1C0D") >= 3,
               "Earth Modern scenario Help Enter was not delivered")
        c.need(run.has_input("mouse 373,158 buttons=1"),
               "Earth Modern scenario click was not delivered")
        c.need(run.has_input("mouse 400,98 buttons=1"),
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
        c.need(run.has_input("mouse 95,99 buttons=1"),
               "Windows -> Report drag was not delivered")
        rep = run.snap("report")
        rep2 = run.snap("report2")
        c.need(rep is not None and rep2 is not None,
               "missing Technology Report snapshots on Earth Modern")
        if rep is not None and rep2 is not None:
            d_open = diff_pixels(f["life_off"], rep, (0, 60, 640, 350))
            d_stable = diff_pixels(rep, rep2, (0, 60, 640, 350))
            pop1 = read_status_population(rep)
            pop2 = read_status_population(rep2)
            c.note(f"Earth Technology Report open diff {d_open}; paused "
                   f"stable diff {d_stable}; OCR population {pop1}/"
                   f"{pop2} million")
            c.need(d_open > 5000,
                   f"Technology Report did not open (diff {d_open})")
            c.need(d_stable < 300,
                   f"Technology Report not stable while paused (diff {d_stable})")
            c.need(pop1 is not None and pop1 > 0,
                   f"could not OCR a positive Technology Report population "
                   f"({pop1})")
            c.need(pop1 == pop2,
                   f"paused Technology Report population changed "
                   f"({pop1} -> {pop2})")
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


ALTITUDE_TOOL = (52, 54)      # each click changes between raise and lower


def changed_chunks(a: bytes, b: bytes) -> list[int]:
    """Save chunks that differ between two .pla files."""
    import save_format
    return [i for i, c in enumerate(save_format._layout(save_format.CHUNKS))
            if a[c["file_offset"]:c["file_offset"] + c["size"]] !=
            b[c["file_offset"]:c["file_offset"] + c["size"]]]


def scenario_map_undo(args, verbose):
    """Undo and redo of land edits (docs/MAP_UNDO.md), in parallel runs.  Paused:
    undoing every stroke gives back the exact save and picture, redoing gives the
    edited ones.  On Earth Modern the same script with the option off gives the
    same planet.  Running: only cells that nothing changed since are restored.
    Placing something and loading a planet end the history."""
    c = Checker("map_undo", verbose)
    UNDO, REDO = "press:Ctrl+Backspace", "press:Ctrl+Shift+Backspace"

    def stroke(t, x0, y0, x1, y1):
        return [f"{t}:{x0}:{y0}:0", f"{t + 150}:{x0}:{y0}:1",
                f"{t + 450}:{(x0 + x1) // 2}:{(y0 + y1) // 2}:1",
                f"{t + 700}:{x1}:{y1}:1", f"{t + 900}:{x1}:{y1}:0",
                f"{t + 1050}:600:340:0"]

    def paint(t, x0, y0, x1, y1):       # forest; ends at t + 2250
        return [*slow_click_events(t, *TERRAIN_TOOL_ICON), f"{t + 400}:600:340:0",
                *slow_click_events(t + 700, 70, 175), f"{t + 1100}:600:340:0",
                *stroke(t + 1200, x0, y0, x1, y1)]

    def edits():
        """Raise, lower and paint; the last ends at 21600."""
        return [*slow_click_events(15600, *ALTITUDE_TOOL),
                *stroke(16200, 150, 100, 200, 120),
                *slow_click_events(17500, *ALTITUDE_TOOL),
                *stroke(18000, 260, 180, 300, 200),
                *paint(19300, 110, 90, 330, 96)]

    def random_world(pause=True):
        return [*new_world_flow_mouse(pause_ms=12300 if pause else None),
                *slow_click_events(14000, *EDIT_SOURCE_BUTTON), "14500:600:340:0"]

    def earth():
        return ["0:600:340:0", *drag_events(3200, 10, 8, *FILE_NEW_PLANET),
                *click_events(5000, *DLG_CONTINUE), *click_events(6100, 373, 158),
                *slow_drag_events(10200, *SPEED_TITLE, *SPEED_ITEMS["pause"]),
                *slow_click_events(14000, *EDIT_SOURCE_BUTTON), "14500:600:340:0"]

    earth_holds = [*BOOT_HOLDS, (4900, "window:30"), (6000, "window:6"),
                   (8100, "window:26"), (10100, "planet"), (11200, "paused")]
    saves = [(15000, "press:Ctrl+1"), (22000, "press:Ctrl+2"),
             (26500, "press:Ctrl+3")]
    snaps = [(15400, "before"), (21900, "edited"), (26300, "last")]
    undo4 = [(t, UNDO) for t in (23000, 23400, 23800, 24200)]
    enter = [(1200, KEY_ENTER), (2400, KEY_ENTER)]
    # The same with another layer shown in the Edit window.
    layers = {"heat": [(37, 208)], "rainfall": [(37, 220)],
              "earth_biomes_life": [(37, 157), (37, 181)]}

    def with_layers(name, buttons):
        clicks = [e for i, at in enumerate(buttons)
                  for e in slow_click_events(14600 + 350 * i, *at)]
        on_earth = name.startswith("earth")
        return ((earth() if on_earth else random_world()) + clicks +
                ["15350:600:340:0"] + edits(),
                [(15500, "press:Ctrl+1"), *saves[1:], *undo4], 28, 1,
                [*enter, (8200, KEY_ENTER)] if on_earth else enter,
                earth_holds if on_earth else NEW_WORLD_HOLDS)

    # name: mouse, shortcuts, seconds, option, keys, holds
    runs = {
        **{name: with_layers(name, at) for name, at in layers.items()},
        "undo": (random_world() + edits(), saves + undo4, 28, 1, enter,
                 NEW_WORLD_HOLDS),
        # Slot 1 now holds the edited planet.
        "redo": (random_world() + edits(),
                 [(22000, "press:Ctrl+1"), *[(t, UNDO) for t in (22600, 22900, 23200)],
                  (23600, "press:Ctrl+2"),
                  *[(t, REDO) for t in (24200, 24600, 25000, 25400)],
                  (26500, "press:Ctrl+3")], 28, 1, enter, NEW_WORLD_HOLDS),
        "earth_on": (earth() + edits(), saves + undo4, 28, 1,
                     [*enter, (8200, KEY_ENTER)], earth_holds),
        "earth_off": (earth() + edits(), saves + undo4, 28, 0,
                      [*enter, (8200, KEY_ENTER)], earth_holds),
        # The planet runs on for a while before the undo.
        "running": (random_world(pause=False) + edits(),
                    [(23000, UNDO), (23600, UNDO), (24200, UNDO)],
                    27, 1, [*enter, *((t, KEY_ENTER) for t in      # story boxes
                                      (22200, 22600, 23300, 23900))],
                    NEW_WORLD_HOLDS),
        # A paint stroke, then a hurricane; a paint stroke, then a load.
        "cleared": (random_world() + paint(15600, 110, 90, 330, 96) +
                    [*slow_click_events(18600, *TOOL_DISASTER_ICON),
                     "19000:600:340:0", *slow_click_events(19400, 70, 78),
                     "19800:600:340:0", *slow_click_events(20200, 200, 150),
                     "20700:600:340:0"] + paint(23000, 110, 120, 330, 126),
                    [(15000, "press:Ctrl+1"), (22000, UNDO), (25600, "press:Ctrl+2"),
                     (26400, "press:Ctrl+Shift+1"), (27600, UNDO)],
                    30, 1, enter, NEW_WORLD_HOLDS),
    }

    def go(item):
        name, (mouse, ui, seconds, on, keys, holds) = item
        return name, run_scenario(
            f"map_undo_{name}", keys_script(keys), mouse_script(mouse),
            snaps_script(snaps), seconds, args.exe, args.game_dir,
            extra={"SIMEARTH_UI_SCRIPT": snaps_script(sorted(ui)),
                   "SIMEARTH_MAP_UNDO": str(on)}, holds=holds)

    with concurrent.futures.ThreadPoolExecutor(max_workers=min(3, args.jobs)) as pool:
        done = dict(pool.map(go, runs.items()))
    told = {}
    for name, run in done.items():
        common_boot_checks(c, run)
        told[name] = [t for t in osd_texts(run) if not t.startswith(("Saved", "Loaded"))]
        c.note(f"{name}: {told[name]}")

    def slots(name):
        s = [quick_slot(done[name], i) for i in (1, 2, 3)]
        c.need(all(len(x) == 40987 for x in s), f"{name}: a quick-save is missing")
        return s

    undone = ["Undone: Paint land", "Undone: Lower land", "Undone: Raise land"]
    # Cells, random numbers, coast flag and energy; nothing else.
    allowed = {1, 2, 11, 19, 95}
    for name in ("undo", "earth_on", *layers):
        base, edited, last = slots(name)
        parts = set(changed_chunks(base, edited))
        c.note(f"{name}: the strokes changed save chunks {sorted(parts)}")
        c.need({1, 11, 95} <= parts <= allowed, f"{name}: strokes changed {parts}")
        c.need(last == base, f"{name}: undo left chunks {changed_chunks(base, last)}")
        c.need(told[name] == [*undone, "Nothing to undo"], f"{name}: {told[name]}")
        before, after, end = (done[name].snap(n) for n in ("before", "edited", "last"))
        if c.need(before and after and end, f"{name}: missing pictures"):
            # Not the selected tool, nor the "Game Paused" text that any edit ends.
            box = (85, 58, 640, 350)
            c.need(diff_pixels(before, after, box) > 300, f"{name}: no edit to see")
            c.need(diff_pixels(before, end, box) == 0,
                   f"{name}: {diff_pixels(before, end, box)} px differ after undo")
            c.need(read_omega_energy(end) == read_omega_energy(before),
                   f"{name}: energy readout {read_omega_energy(end)}")

    seen = [done[n].snap("before") for n in ("undo", "earth_on", *layers)]
    if c.need(all(seen), "layers: missing pictures"):
        for i, a in enumerate(seen):
            for other in seen[i + 1:]:
                c.need(diff_pixels(a, other, (85, 58, 640, 350)) > 300,
                       "layers: two layers look the same")

    edited, base, last = slots("redo")
    c.need(base != edited and last == edited,
           f"redo: chunks {changed_chunks(edited, last)} differ")
    c.need(told["redo"] == [*undone, *(t.replace("Undone", "Redone")
                                       for t in reversed(undone)), "Nothing to redo"],
           f"redo: {told['redo']}")
    after, end = done["redo"].snap("edited"), done["redo"].snap("last")
    c.need(after and end and diff_pixels(after, end, (0, 20, 640, 350)) == 0,
           "redo: the picture differs from the one after the edits")

    on, off = slots("earth_on"), slots("earth_off")
    c.need(on[:2] == off[:2], "the option changed what the strokes did: chunks "
           f"{changed_chunks(on[1], off[1])}")
    c.need(off[2] == off[1], "undo changed the planet while off")
    c.need(set(told["earth_off"]) == {"Undo is off (settings, Enhancements)"},
           f"off: {told['earth_off']}")
    c.need(not re.search(r"\[HOST\] map (edit|undo|redo)", done["earth_off"].text),
           "the option left traces while off")

    cells = re.findall(r"\[HOST\] map undo cells=(\d+) of (\d+)", done["running"].text)
    c.note(f"running: restored {cells}")
    c.need(len(cells) == 3, f"running: {len(cells)} undos")
    for (n, of), text in zip(cells, told["running"]):
        want = "Undone:" if n == of else "Cannot undo:" if n == "0" else "Partly undone:"
        c.need(text.startswith(want), f"running: {n} of {of} cells, but {text!r}")
    c.need(any(n != of for n, of in cells), "running: the planet changed no cell")

    c.need(told["cleared"] == ["Cannot undo placing, moving or events",
                               "Nothing to undo: this is another planet"],
           f"cleared: {told['cleared']}")
    return c, done["undo"]


def scenario_map_inspector(args, verbose):
    """Point the map-cell inspector at the running game (issue #53): Map window
    at two places, two layers and the Edit view, then save the planet and compare
    every reported cell with the .pla file.  While paused, the inspector is
    switched on, off and on again: the guest frame must not change at all, and the
    window picture must change only where the panel is."""
    import host_ui_test
    import map_inspector_test
    import save_format

    def drag_window(t, x0, y0, x1, y1):
        steps = [f"{t}:{x0}:{y0}:0", f"{t + 150}:{x0}:{y0}:1"]
        steps += [f"{t + 200 + i * 60}:{x0 + (x1 - x0) * i // 8}:"
                  f"{y0 + (y1 - y0) * i // 8}:1" for i in range(1, 9)]
        return steps + [f"{t + 900}:{x1}:{y1}:0"]

    keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER), (8200, KEY_ENTER),
                        (30600, "1474"), (31000, "1265"), (31400, "1f73"),
                        (31800, "1474")])
    mouse = ["0:600:340:0"]
    mouse.extend(drag_events(3200, 10, 8, *FILE_NEW_PLANET))
    mouse.extend(click_events(5000, *DLG_CONTINUE))
    mouse.extend(click_events(6100, 373, 158))          # Earth Modern
    mouse.extend(slow_drag_events(10200, *SPEED_TITLE, *SPEED_ITEMS["pause"]))
    # The game parks the Map window at the lower left; its area then starts at
    # 88,92 and after the second drag at 101,80 (cells from x = 96).
    mouse.extend(drag_window(12000, 100, 298, 517, 84))
    mouse.append("13400:300:200:0")                     # Map 53,36
    mouse.extend(click_events(16000, 104 + 29 * 6, 300))    # Air Temperature
    mouse.append("17600:420:119:0")                     # Map 83,9
    mouse.extend(drag_window(19000, 517, 84, 530, 72))
    mouse.append("22000:300:201:0")                     # Map 51,40
    mouse.extend(click_events(23500, 300, 34))          # raise the Edit view
    mouse.append("24500:200:117:0")                     # Edit 8,4
    mouse.append("26000:600:340:0")
    mouse.extend(drag_events(27500, 10, 8, *FILE_SAVE))
    mouse.extend(click_events(29800, *SAVE_DIALOG_NAME))
    mouse.extend(click_events(32700, *SAVE_DIALOG_SAVE))
    snaps = [(14100, "on"), (14900, "off")]

    def switch(ms, *steps):     # Ctrl+F9, Enhancements, Map inspector
        return [f"{ms}:press:CTRL+F9", *(
            f"{ms + 40 + 40 * i}:key:{k}" for i, k in enumerate(
                ("TAB", "TAB", "TAB", "TAB", "DOWN", *steps, "ESC")))]

    ui = switch(11300, "RIGHT", "RIGHT") + ["14100:snap:on"]
    ui += switch(14300, "LEFT", "LEFT") + ["14900:snap:off"]
    ui += switch(15100, "RIGHT", "RIGHT") + ["25600:snap:edit"]
    name = "map_inspector"
    extra = {"SIMEARTH_UI_CLIENT": "1280x700",
             "SIMEARTH_UI_SCRIPT": ";".join(ui),
             "SIMEARTH_PREFS": str(ROOT / "work" / "playtest" / name / "host.ini")}
    on = run_scenario(name, keys, mouse_script(mouse), snaps_script(snaps),
                      36, args.exe, args.game_dir, extra=extra,
                      holds=[*BOOT_HOLDS, (4900, "window:30"), (6000, "window:6"),
                             (8100, "window:26"), (10100, "planet"), (11200, "paused"),
                             (29700, "window:24")])
    c = Checker(name, verbose)
    common_boot_checks(c, on)

    # The log in parts: default, on, off, on.
    parts = re.split(r"^\[UI\] apply id=map_inspector value=(\w+).*$", on.text, flags=re.M)
    states = [v for v in parts[1::2]]
    c.need([s for s in states if s != "pointer"] == ["pinned", "off", "pinned"],
           f"F9 switched the inspector through {states}")
    c.need("[HOST] inspector" not in parts[0], "inspector ran by default")
    for state, text in zip(states, parts[2::2]):
        if state == "off":
            c.need("[HOST] inspector" not in text, "inspector ran while off")
    seen = re.findall(r"^\[HOST\] inspector (map|edit) (\d+),(\d+) ([^|]*?) \| (.*?)\r?$",
                      on.text, re.M)
    c.note(f"{len(seen)} inspector updates")
    got = {(view, int(x), int(y), layer) for view, x, y, layer, _ in seen}
    targets = (("map", 53, 36, "Terrain Map"), ("map", 83, 9, "Air Temperature"),
               ("map", 51, 40, "Air Temperature"), ("edit", 8, 4, "No data layer"))
    for want in targets:
        c.need(want in got, f"inspector never reported {want}")
    c.need("[HOST] inspector held map 53,36 Air Temperature |" in on.text,
           "the pinned panel did not follow the layer button")

    # The planet was paused by then, so the save holds the values shown.
    save_path = on.run_dir / "test.pla"
    data = save_path.read_bytes() if save_path.is_file() else b""
    if c.need(len(data) == save_format.EXPECTED_SIZE, "planet was not saved"):
        cells = {(r[0], r[1]): r for r in map_inspector_test.decode_save(data)}
        last = {(v, int(x), int(y), layer): dict(f.split("=", 1) for f in text.split(" | "))
                for v, x, y, layer, text in seen
                if (v, int(x), int(y), layer) in targets}
        for key, shown in last.items():
            r = cells[key[1], key[2]]
            air, rain, meters = r[8], r[9], r[11]
            heat = int((air - 70) / 4)
            want = {"Heat": f"{heat} \u00b0C", "Rain": f"{rain // 10}.{rain % 10} cm/yr",
                    "Altitude" if meters > 0 else "Depth": f"{abs(meters)} m"}
            for label, text in want.items():
                c.need(shown.get(label) == text,
                       f"{key}: {label} is {shown.get(label)!r}, save says {text!r}")
            c.need((shown.get("Life") == "No Animals") == (r[3] == 0),
                   f"{key}: life {shown.get('Life')!r} but byte {r[3]}")
        c.note(f"{len(last)} cells match the save")

    # The panel's own rectangle, logged once the "on" picture was drawn.
    m = re.search(r"\[UI\] snap work/ui_on\.ppm.*?"
                  r"\[HOST\] inspector box (\d+),(\d+) (\d+)x(\d+)", on.text, re.S)
    guest = on.snap("on"), on.snap("off")
    client = [on.run_dir / "work" / f"ui_{n}.ppm" for n in ("on", "off")]
    if c.need(m and all(guest) and all(p.is_file() for p in client),
              "missing pictures with the inspector on and off"):
        x, y, w, h = (int(v) for v in m.groups())
        shown = [Frame(cw, ch, [px[i:i + cw * 3] for i in range(0, len(px), cw * 3)])
                 for cw, ch, px in map(host_ui_test.read_ppm, client)]
        inside = diff_pixels(*shown, (x, y, x + w, y + h))
        total = diff_pixels(*shown, (0, 0, shown[0].w, shown[0].h))
        c.need(inside > w * h // 2, f"panel not visible: {inside} of {w * h} px")
        # The game blinks its pointer (at 300,200) while it redraws; nothing
        # else may change.
        k = shown[0].w // guest[0].w
        arrow = (296, 196, 316, 216)
        rest = total - inside - diff_pixels(*shown, tuple(k * v for v in arrow))
        c.need(rest == 0, f"{rest} px changed outside the panel")
        box = (x // k, y // k, (x + w) // k, (y + h) // k)
        c.need(diff_pixels(*guest, box) == 0, "the panel is in the guest frame")
        c.need(diff_pixels(*guest, (0, 0, guest[0].w, guest[0].h)) ==
               diff_pixels(*guest, arrow),
               "the inspector changed the guest frame")
        c.note(f"panel {w}x{h} at {x},{y}: {inside} px in the window, 0 in the game")
    return c, on


def scenario_virtual_resize(args, verbose):
    """Grow/shrink live virtual EGA canvas through SIMEARTH_VIRTUAL_SCRIPT
    (headless stand-in for interactive window resizes): the initial frame
    stays 640x350 DOS scale, larger clients expand the virtual canvas to
    960x525 while keeping the top-left UI/window pixels unchanged, extend the
    cyan header bar across the top and fill new workspace with desktop gray.
    Shrinking back crops to 640x350, re-expanding preserves content, and a
    menu opened after crossing the 64 KiB plane boundary still renders text
    (relocated font/UI cache)."""
    name = "virtual_resize"
    keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER),
                        (8100, KEY_ESC)])
    mouse = ["0:600:340:0"]
    mouse.extend(click_events(7100, 10, 8))
    snaps = snaps_script([
        (3000, "native"),
        (4000, "wide"),
        (5500, "shrunk"),
        (6800, "wide2"),
        (7800, "menu"),
        (9000, "closed"),
    ])
    virtual = "3200:960x525;4700:640x350;6000:960x525"
    run = run_scenario(name, keys, mouse_script(mouse), snaps, 10,
                       args.exe, args.game_dir,
                       extra={"SIMEARTH_VIRTUAL_SCRIPT": virtual})
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    c.need(run.has_input("mouse 10,8 buttons=1"),
           "File menu click after resize was not delivered")

    def px(frame, x, y):
        row = frame.rows[y]
        i = x * 3
        return (row[i], row[i + 1], row[i + 2])

    native = run.snap("native")
    wide = run.snap("wide")
    shrunk = run.snap("shrunk")
    wide2 = run.snap("wide2")
    menu = run.snap("menu")
    closed = run.snap("closed")
    frames = [("native", native), ("wide", wide), ("shrunk", shrunk),
              ("wide2", wide2), ("menu", menu), ("closed", closed)]
    c.need(all(f is not None for _, f in frames),
           "missing virtual_resize snapshot: " +
           ", ".join(n for n, f in frames if f is None))
    if any(f is None for _, f in frames):
        return c, run
    sizes = [(n, f.w, f.h) for n, f in frames]
    c.note("snapshot sizes: " + ", ".join(f"{n}={w}x{h}"
                                          for n, w, h in sizes))
    c.need(native.w == 640 and native.h == 350,
           f"initial virtual canvas was not native 640x350 "
           f"({native.w}x{native.h})")
    c.need(wide.w == 960 and wide.h == 525,
           f"expanded virtual canvas is not 960x525 ({wide.w}x{wide.h})")
    c.need(shrunk.w == 640 and shrunk.h == 350,
           f"shrunk virtual canvas is not native 640x350 "
           f"({shrunk.w}x{shrunk.h})")
    c.need(wide2.w == 960 and wide2.h == 525,
           f"re-expanded virtual canvas is not 960x525 "
           f"({wide2.w}x{wide2.h})")
    # Existing UI/window pixels stay in place (same physical size/positions)
    # while only the new right/bottom area becomes desktop workspace.  Compare
    # static chrome boxes (header, left button panel, right map panel) because
    # the centered "No Game in Progress" title line blinks over time.
    def shared_diff(a, b, box):
        x0, y0, x1, y1 = box
        count = 0
        for y in range(y0, min(y1, a.h, b.h)):
            ra, rb = a.rows[y], b.rows[y]
            for x in range(x0, min(x1, a.w, b.w)):
                i = x * 3
                if ra[i:i + 3] != rb[i:i + 3]:
                    count += 1
        return count

    fixed_boxes = [(0, 0, 640, 18), (0, 18, 80, 290), (440, 60, 640, 290)]
    d_keep = sum(shared_diff(native, wide, box) for box in fixed_boxes)
    d_re = sum(shared_diff(wide, wide2, box) for box in fixed_boxes)
    c.note(f"static UI/window chrome preserved diff native->wide {d_keep}, "
           f"wide->wide2 {d_re}")
    c.need(d_keep < 100,
           f"expanding changed existing top-left UI chrome (diff {d_keep})")
    c.need(d_re < 100,
           f"shrink/re-expand changed existing top-left UI chrome "
           f"(diff {d_re})")
    # Cyan header stretches across the new full top width; new workspace is
    # desktop gray.
    hdr = px(wide, 900, 5)
    wrk = px(wide, 900, 200)
    bot = px(wide, 300, 500)
    right = px(wide, 940, 450)
    c.note(f"wide pixels header={hdr} workspace={wrk} bottom={bot} "
           f"right={right}")
    c.need(hdr == (85, 255, 255),
           f"cyan header did not stretch to full width ({hdr})")
    c.need(wrk == (170, 170, 170) and bot == (170, 170, 170) and
           right == (170, 170, 170),
           f"expanded workspace not desktop gray ({wrk}, {bot}, {right})")
    c.need(px(wide, 10, 200) == px(native, 10, 200),
           "existing left-side window pixel moved/changed on resize")
    # Menu opened after resize draws readable dark-blue text from the
    # relocated font cache over the new canvas; Escape restores the frame.
    menu_diff = diff_pixels(wide2, menu, (0, 18, 140, 140))
    closed_diff = (diff_pixels(wide2, closed, (0, 18, 140, 38)) +
                   diff_pixels(wide2, closed, (0, 60, 140, 140)))
    dark_blue = 0
    for y in range(18, 140):
        row = menu.rows[y]
        for x in range(0, 130):
            i = x * 3
            if (row[i], row[i + 1], row[i + 2]) == (0, 0, 170):
                dark_blue += 1
    c.note(f"post-resize File menu diff {menu_diff}, dark-blue text pixels "
           f"{dark_blue}, closed diff {closed_diff}")
    c.need(menu_diff > 1000,
           f"File menu did not open after virtual resize (diff {menu_diff})")
    c.need(dark_blue > 500,
           f"File menu text missing/garbled after virtual resize "
           f"(dark-blue pixels {dark_blue})")
    c.need(closed_diff < 500,
           f"File menu did not close cleanly after virtual resize "
           f"(diff {closed_diff})")
    return c, run


def scenario_virtual_workspace(args, verbose):
    """Use the expanded workspace after a live resize (PR #12 follow-up): the
    cursor and a dragged window draw there, the tile-info popup matches the
    native one, a cropped window comes back after shrink/regrow, nothing wraps
    around the edges, and an open globe follows the new row stride."""
    name = "virtual_workspace"
    keys = keys_script([(1200, KEY_ENTER), (2400, KEY_ENTER)])
    tile = (250, 150)

    def drag_path(t, x0, y0, x1, y1):
        path = [f"{t}:{x0}:{y0}:0", f"{t + 150}:{x0}:{y0}:1"]
        path += [f"{t + 200 + i * 60}:{x0 + (x1 - x0) * i // 8}:"
                 f"{y0 + (y1 - y0) * i // 8}:1" for i in range(1, 9)]
        return path + [f"{t + 900}:{x1}:{y1}:0"]

    mouse = new_world_flow_mouse()
    mouse.extend(click_events(13800, 300, 34))          # raise the edit window
    mouse.extend(click_events(14800, *tile, hold=900))  # tile info, native
    mouse.extend(click_events(18000, *tile, hold=900))  # tile info, expanded
    mouse.extend(click_events(20500, 520, 84))          # raise the map window
    mouse.extend(drag_path(21000, 520, 84, 800, 300))   # map past x=640
    mouse.append("22100:920:100:0")
    mouse.append("24000:300:34:0")
    mouse.extend(drag_events(26200, 70, 8, *WINDOWS_MENU_GLOBE))
    mouse.append("26900:20:340:0")
    snaps = snaps_script([
        (16300, "popup_native"), (17300, "closed_native"),
        (19500, "popup_wide"), (20300, "closed_wide"),
        (22700, "moved"), (23700, "shrunk"), (25700, "regrown"),
        (28300, "globe_wide"), (30300, "globe_resized"),
    ])
    run = run_scenario(name, keys, mouse_script(mouse), snaps, 31,
                       args.exe, args.game_dir,
                       extra={"SIMEARTH_VIRTUAL_SCRIPT":
                              "17500:960x528;22900:640x350;24500:960x528;"
                              "28600:1200x436"})
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    names = ("popup_native", "closed_native", "popup_wide", "closed_wide",
             "moved", "shrunk", "regrown", "globe_wide", "globe_resized")
    f = {n: run.snap(n) for n in names}
    missing = [n for n in names if f[n] is None]
    c.need(not missing, "missing snapshot: " + ", ".join(missing))
    if missing:
        return c, run
    want = {"shrunk": (640, 350), "popup_native": (640, 350),
            "closed_native": (640, 350), "globe_resized": (1200, 436)}
    for n in names:
        c.need((f[n].w, f[n].h) == want.get(n, (960, 528)),
               f"{n} canvas is {f[n].w}x{f[n].h}")
    if c.failures:
        return c, run

    def crop(frame, x0, y0, x1, y1):
        return [frame.rows[y][x0 * 3:x1 * 3] for y in range(y0, y1)]

    def differing(a, b):
        return sum(ra[i:i + 3] != rb[i:i + 3]
                   for ra, rb in zip(a, b) for i in range(0, len(ra), 3))

    def not_gray(frame, x0, y0, x1, y1):
        return sum(r[i:i + 3] != b"\xaa\xaa\xaa"
                   for r in crop(frame, x0, y0, x1, y1)
                   for i in range(0, len(r), 3))

    # The popup is 351x178, anchored 9/6 pixels off the bottom-right corner.
    def popup(frame):
        return crop(frame, frame.w - 360, frame.h - 184,
                    frame.w - 9, frame.h - 6)

    opened = differing(popup(f["popup_native"]), popup(f["closed_native"]))
    same = differing(popup(f["popup_native"]), popup(f["popup_wide"]))
    left = not_gray(f["closed_wide"], 610, 20, 960, 528)
    c.note(f"tile popup native diff {opened}, native vs expanded {same}, "
           f"left behind {left}")
    c.need(opened > 20000, f"native tile popup did not open ({opened})")
    c.need(same < 100, f"expanded tile popup differs from native ({same})")
    c.need(left == 0, f"tile popup left {left} pixels behind")
    # Lower-left panel: a two-colour fill pattern stored behind the line table.
    panel = differing(crop(f["closed_native"], 18, 298, 60, 326),
                      crop(f["closed_wide"], 18, 298, 60, 326))
    c.need(panel == 0, f"fill pattern changed on the tall canvas ({panel})")

    # Map window dragged to 360..872 x 292..; pointer parked at 920,100.
    window = not_gray(f["moved"], 640, 294, 878, 526)
    pointer = not_gray(f["moved"], 912, 92, 944, 124)
    stray = (not_gray(f["moved"], 884, 130, 960, 528) +
             not_gray(f["moved"], 0, 334, 356, 528))
    c.note(f"expanded area: window {window}, pointer {pointer}, stray {stray}")
    c.need(window > 20000, f"dragged window missing past x=640 ({window})")
    c.need(pointer > 30, f"pointer missing in expanded area ({pointer})")
    c.need(stray == 0, f"{stray} stray pixels around the dragged window")
    wrapped = (not_gray(f["shrunk"], 0, 20, 14, 350) +
               not_gray(f["shrunk"], 0, 334, 356, 350))
    c.need(wrapped == 0, f"cropped window wrapped to the left ({wrapped})")
    regrown = differing(crop(f["moved"], 640, 310, 878, 526),
                        crop(f["regrown"], 640, 310, 878, 526))
    c.note(f"shrink wrap {wrapped}, regrown window diff {regrown}")
    c.need(regrown < 3000,
           f"cropped window was not repainted after regrow ({regrown})")

    # Globe: solid terrain lines at both strides, nothing outside its window.
    for n in ("globe_wide", "globe_resized"):
        lines = crop(f[n], 260, 140, 400, 260)
        empty = sum(not any(r) for r in lines)
        out = not_gray(f[n], 890, 20, 960, 290)
        c.note(f"{n}: empty lines {empty}/120, stray {out}")
        c.need(empty < 12, f"{n}: globe has {empty}/120 empty lines")
        c.need(out == 0, f"{n}: globe drew {out} pixels outside its window")
    c.need("0 missed this run" in run.text,
           "dispatch miss report was not zero")
    return c, run


def scenario_virtual_dialogs(args, verbose):
    """Dialogs on an expanded canvas: they open in the middle with the same
    pixels as the native ones, their buttons and text fields work there, a
    resize waits for an open dialog, and a window can be grabbed anywhere on
    its title bar past x=640."""
    c = Checker("virtual_dialogs", verbose)
    # Native frame of each dialog, and its offset when centered on 960x528.
    protect = (100, 100, 453, 177), (208, 126)
    planet = (105, 59, 568, 333), (144, 68)
    scale = (158, 54, 404, 324), (200, 76)
    intro = (103, 102, 513, 296), (176, 66)
    save_as = (127, 32, 425, 313), (208, 92)

    def flow(wide):
        def at(point, dialog):
            dx, dy = dialog[1] if wide else (0, 0)
            return point[0] + dx, point[1] + dy
        mouse = ["0:600:340:0"]
        mouse.extend(drag_events(3600, 10, 8, *FILE_NEW_PLANET))
        mouse.extend(click_events(5500, *at(DLG_CONTINUE, protect)))
        mouse.extend(click_events(6300, *at(NEW_PLANET_EASY, planet)))
        mouse.extend(click_events(7100, *at(NEW_PLANET_RANDOM, planet)))
        mouse.extend(click_events(8400, *at(NEW_PLANET_GEOLOGIC, scale)))
        mouse.extend(click_events(9300, *at(NEW_PLANET_BEGIN, scale)))
        mouse.extend(click_events(10900, *at(NEW_PLANET_INTRO_DISMISS, intro)))
        mouse.extend(drag_events(12800, 10, 8, *FILE_SAVE_AS))
        mouse.extend(click_events(15000, *at(SAVE_AS_DIALOG_NAME, save_as)))
        return mouse, at

    def drag_path(t, x0, y0, x1, y1):
        path = [f"{t}:{x0}:{y0}:0", f"{t + 150}:{x0}:{y0}:1"]
        path += [f"{t + 200 + i * 60}:{x0 + (x1 - x0) * i // 8}:"
                 f"{y0 + (y1 - y0) * i // 8}:1" for i in range(1, 9)]
        return path + [f"{t + 900}:{x1}:{y1}:0"]

    keys = keys_script([
        (1200, KEY_ENTER), (2400, KEY_ENTER),
        (15400, "1e61"), (15700, "266c"), (16000, "1474"),  # a l t
    ])
    dialogs = [(5300, "protect"), (6950, "planet"), (9100, "scale"),
               (10700, "intro"), (16500, "typed")]
    mouse, _ = flow(False)
    native = run_scenario("virtual_dialogs_native", keys, mouse_script(mouse),
                          snaps_script(dialogs), 18, args.exe, args.game_dir)
    mouse, at = flow(True)
    mouse.extend(click_events(16700, *at(SAVE_AS_DIALOG_SAVE, save_as)))
    # The message box centers itself on the live canvas.
    mouse.extend(click_events(18700, SAVED_OK_CONTINUE[0] + 160,
                              SAVED_OK_CONTINUE[1] + 89))
    mouse.extend(drag_events(19600, 10, 8, *FILE_SAVE_AS))
    mouse.extend(click_events(22000, *at(SAVE_AS_DIALOG_CANCEL, save_as)))
    mouse.extend(click_events(23800, 520, 84))           # raise the map
    mouse.extend(drag_path(24400, 520, 84, 900, 250))
    mouse.extend(drag_path(25800, 900, 250, 1000, 150))  # grab past x=640
    run = run_scenario(
        "virtual_dialogs", keys, mouse_script(mouse),
        snaps_script(dialogs + [(21700, "held"), (23600, "applied"),
                                (25600, "dragged"), (27400, "regrabbed")]),
        29, args.exe, args.game_dir,
        extra={"SIMEARTH_VIRTUAL_SCRIPT": "3000:960x528;21100:1200x436"})
    common_boot_checks(c, native)
    common_boot_checks(c, run)
    names = [n for _, n in dialogs]
    want = {n: (960, 528) for n in names + ["held"]}
    want.update({n: (1200, 436) for n in ("applied", "dragged", "regrabbed")})
    f = {n: run.snap(n) for n in want}
    g = {n: native.snap(n) for n in names}
    missing = [n for n in want if f[n] is None]
    missing += [n + " (native)" for n in names if g[n] is None]
    c.need(not missing, "missing snapshot: " + ", ".join(missing))
    if missing:
        return c, run
    for n, size in want.items():
        c.need((f[n].w, f[n].h) == size, f"{n} canvas is {f[n].w}x{f[n].h}")
    if c.failures:
        return c, run

    def crop(frame, x0, y0, x1, y1):
        return [frame.rows[y][x0 * 3:x1 * 3] for y in range(y0, y1)]

    def differing(a, b):
        return sum(ra[i:i + 3] != rb[i:i + 3]
                   for ra, rb in zip(a, b) for i in range(0, len(ra), 3))

    def not_gray(frame, x0, y0, x1, y1):
        return sum(r[i:i + 3] != b"\xaa\xaa\xaa"
                   for r in crop(frame, x0, y0, x1, y1)
                   for i in range(0, len(r), 3))

    # The question is random, so compare that dialog's border and button only.
    checks = [("protect", protect, (360, 142, 453, 177)),
              ("planet", planet, planet[0]), ("scale", scale, scale[0]),
              ("intro", intro, intro[0]), ("typed", save_as, save_as[0])]
    for n, (frame, (dx, dy)), (x0, y0, x1, y1) in checks:
        cx, cy = (frame[0] + frame[2]) / 2 + dx, (frame[1] + frame[3]) / 2 + dy
        c.need(abs(cx - 480) <= 8 and abs(cy - 264) <= 2,
               f"{n} dialog is not centered ({cx},{cy})")
        diff = differing(crop(g[n], x0, y0, x1, y1),
                         crop(f[n], x0 + dx, y0 + dy, x1 + dx, y1 + dy))
        c.note(f"{n}: native vs centered diff {diff}")
        # The pointer may be resting on the control that was just clicked.
        c.need(diff < 120, f"{n} dialog differs from the native one ({diff})")
    alt = run.run_dir / "alt.pla"
    size = alt.stat().st_size if alt.is_file() else -1
    c.need(size == 40987, f"Save As dialog did not save alt.pla ({size})")
    before = not_gray(f["dragged"], 984, 150, 1078, 240)
    after = not_gray(f["regrabbed"], 984, 150, 1078, 240)
    c.note(f"map window right of x=984: {before} -> {after}")
    c.need(before == 0 and after > 5000,
           f"title bar past x=640 did not drag ({before} -> {after})")
    c.need("0 missed this run" in run.text,
           "dispatch miss report was not zero")
    return c, run


def pad_script(steps, t):
    """SIMEARTH_UI_SCRIPT, holds and end time for a gamepad, starting at t ms.
    Steps: ("home",) puts the pointer in the top left corner, ("to", x, y) moves it
    from there with the left stick, ("drag", x, y) does that with A down, ("press",
    button), ("tilt", axis, value, ms), ("until", hold), ("wait", ms), ("snap",
    name)."""
    out, holds, at = [f"{t}:pad:connect"], [], [0, 0]
    t += 100

    def tilt(axis, value, ms):
        nonlocal t
        out.append(f"{t}:pad:axis:{axis}:{value}")
        out.append(f"{t + ms}:pad:axis:{axis}:0")
        t += ms + 60

    def move(x, y):
        for i, (axis, to) in enumerate((("LX", x), ("LY", y))):
            if to != at[i]:         # 400 px per second at full tilt
                tilt(axis, 32767 if to > at[i] else -32767,
                     round(abs(to - at[i]) * 2.5))
            at[i] = to

    def button(name, down):
        nonlocal t
        out.append(f"{t}:pad:{'down' if down else 'up'}:{name}")
        t += 150

    for op, *a in steps:
        if op == "home":
            tilt("LX", -32767, 1800)
            tilt("LY", -32767, 1000)
            at = [0, 0]
        elif op == "to":
            move(*a)
        elif op == "drag":
            button("A", True)
            move(*a)
            button("A", False)
        elif op == "press":
            button(a[0], True)
            button(a[0], False)
        elif op == "tilt":
            tilt(*a)
        elif op == "until":
            holds.append((t, a[0]))
            t += 100
        elif op == "wait":
            t += a[0]
        elif op == "snap":
            out.append(f"{t}:snap:{a[0]}")
            t += 60
    return ";".join(out), holds, t


def scenario_gamepad(args, verbose):
    """Only a gamepad: from the title page through New Planet to a running planet,
    then the Map and Edit windows, scrolling, pause and speed."""
    name = "gamepad"

    def click(at):
        return [("to", *at), ("press", "A")]

    steps = [
        ("until", "window:7"), ("press", "A"), ("until", "window:26"),
        ("home",), *click(HELP_CLOSE_BOX), ("until", "window:1"),
        ("to", 10, 8), ("drag", *FILE_NEW_PLANET), ("until", "window:30"),
        *click(DLG_CONTINUE), ("until", "window:6"),
        *click(NEW_PLANET_EASY), *click(NEW_PLANET_RANDOM), ("until", "window:12"),
        *click(NEW_PLANET_GEOLOGIC), *click(NEW_PLANET_BEGIN), ("until", "intro"),
        *click(NEW_PLANET_INTRO_DISMISS), ("until", "planet"),
        ("press", "RB"), ("until", "paused"),
        ("press", "Y"), ("until", "window:0"), ("wait", 800), ("snap", "edit"),
        ("tilt", "RX", 32767, 1500), ("wait", 800), ("snap", "scrolled"),
        ("press", "Back"), ("until", "window:1"),
        ("press", "Back"), ("until", "window:0"),
        ("press", "LB"), ("until", "window:1"),
        ("press", "RB"), ("until", "planet"), ("press", "RT"), ("wait", 800),
        ("press", "LT"), ("wait", 800),
    ]
    script, holds, end = pad_script(steps, 600)
    run = run_scenario(name, "", "", "", end // 1000 + 3, args.exe, args.game_dir,
                       extra={"SIMEARTH_UI_SCRIPT": script}, holds=holds)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    want = ["Paused (Fast)", "Speed: Fast", "Speed: Ultra Fast", "Speed: Fast"]
    c.need(osd_texts(run) == want, f"status texts {osd_texts(run)}, want {want}")
    shots = [run.run_dir / "work" / f"ui_{s}.ppm" for s in ("edit", "scrolled")]
    if c.need(all(p.is_file() for p in shots), "missing snapshots"):
        c.need(shots[0].read_bytes() != shots[1].read_bytes(),
               "the right stick did not scroll the map")
    return c, run


def profile_script(steps, t=600):
    """SIMEARTH_UI_SCRIPT, holds and end time, as from a real keyboard and mouse.
    Steps: ("press", chord), ("chord", mod..., key) one key after the other, for sticky
    modifiers, ("go", x, y) moves the game's pointer there with the arrow keys, ("click",
    (x, y), button), ("pick", (x, y)) a click on a Lovelock page,
    ("drag", from, to), ("menu", title, item) with drag lock, ("until", hold), ("wait", ms),
    ("snap", name)."""
    out, holds, at = [], [], [320, 175]

    def ev(what, wait=100):
        nonlocal t
        out.append(f"{t}:{what}")
        t += wait

    def until(what):
        nonlocal t
        holds.append((t, what))
        t += 100

    def button(x, y, b, down, wait):
        ev(f"button:{x}:{y}:{b}:{down}", wait)

    for op, *a in steps:
        if op == "press":
            ev(f"press:{a[0]}", 200)
        elif op == "chord":
            for k in a:
                ev(f"press:{k}", 200)
        elif op == "go":
            # Past it first, where the pointer is fast, and then back in small steps.
            for i, (axis, more, less) in enumerate((("x", "RIGHT", "LEFT"),
                                                    ("y", "DOWN", "UP"))):
                ways = [(more, ">="), (less, "<=")]
                for key, way in ways if a[i] >= at[i] else ways[::-1]:
                    ev(f"down:{key}")
                    holds.append((t, f"{axis}{way}{a[i]}"))
                    ev(f"up:{key}")     # at once
                at[i] = a[i]
        elif op == "click":
            (x, y), b = a[0], a[1] if len(a) > 1 else 0
            button(x, y, b, 1, 100)
            button(x, y, b, 0, 300)
        elif op == "pick":      # without a window, "button" only reaches the game
            for down in (1, 0):
                ev(f"mouse:{a[0][0]}:{a[0][1]}:0:{down}", 150)
        elif op == "drag":
            (x, y), (x2, y2) = a
            button(x, y, 0, 1, 200)
            button(x2, y2, -1, 0, 200)
            button(x2, y2, 0, 0, 300)
        elif op == "menu":
            (x, y), (x2, y2) = a
            button(x, y, 0, 1, 700)
            button(x, y, 0, 0, 400)
            button(x2, y2, -1, 0, 300)
            button(x2, y2, 0, 1, 100)
            button(x2, y2, 0, 0, 300)
        elif op == "until":
            until(a[0])
        elif op == "wait":
            t += a[0]
        elif op == "snap":
            ev(f"snap:{a[0]}")
    return ";".join(out), holds, t


def run_profile(args, verbose, name, row, steps, may_use):
    """Take ready-made profile number row, start again, and play steps with it.  may_use
    has the keys, and "mouse" if there is one."""
    pick = [("until", "window:7"),
            *(("press", k) for k in overlay_rows.menu_keys("settings")),
            ("press", "TAB"), ("press", "TAB"), ("press", "END"),
            *[("press", "UP")] * overlay_rows.ups_from_end("SHORTCUTS"),
            ("press", "ENTER"), ("press", "UP"), ("press", "ENTER"),
            ("press", "TAB"), ("press", "TAB"), ("press", "ENTER"),
            *[("press", "DOWN")] * row, ("snap", "profile"), ("press", "ENTER"),
            ("press", "F9")]
    script, holds, end = profile_script(pick)
    first = run_scenario(name + "_setup", "", "", "", end // 1000 + 2, args.exe,
                         args.game_dir, extra={"SIMEARTH_UI_SCRIPT": script}, holds=holds,
                         options=("--prefs", "p.ini"))

    def same_player(run_dir):
        for f in ("p.ini", "p.shortcuts.ini"):
            if (first.run_dir / f).is_file():
                shutil.copy(first.run_dir / f, run_dir / f)

    script, holds, end = profile_script(steps)
    run = run_scenario(name, "", "", "", end // 1000 + 3, args.exe, args.game_dir,
                       extra={"SIMEARTH_UI_SCRIPT": script}, holds=holds,
                       prepare=same_player, options=("--prefs", "p.ini"))
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    used = {k for chord in re.findall(r":(?:press|down|up):([^;]+)", script)
            for k in chord.split("+")}
    if re.search(r":(?:button|mouse|click|motion):", script):
        used.add("mouse")
    c.need(used <= may_use, f"used {sorted(used - may_use)}")
    return c, run


# From the title page to a running planet, with clicks only.
PROFILE_MOUSE_START = [
    ("until", "window:7"), ("click", (320, 340)), ("until", "window:26"), ("wait", 500),
    ("click", HELP_CLOSE_BOX), ("until", "window:1"),
    ("menu", (10, 8), FILE_NEW_PLANET), ("until", "window:30"), ("wait", 500),
    ("click", DLG_CONTINUE), ("until", "window:6"), ("wait", 500),
    ("click", NEW_PLANET_EASY), ("click", NEW_PLANET_RANDOM), ("until", "window:12"),
    ("wait", 500), ("click", NEW_PLANET_GEOLOGIC), ("click", NEW_PLANET_BEGIN),
    ("until", "intro"), ("wait", 500), ("click", NEW_PLANET_INTRO_DISMISS),
    ("until", "planet"),
]
# The same menus without drag lock: press, move, let go.
PROFILE_DRAG_START = [("drag", *s[1:]) if s[0] == "menu" else s for s in PROFILE_MOUSE_START]


def hub_row(entry):
    """Where to click this entry of the Lovelock menu over the 640 x 350 game."""
    return 200, 78 + 10 * (len(overlay_rows.menu_keys(entry)) - 2)


SETTINGS_INPUT_TAB = (207, 41)


def profile_pages(run):
    return re.findall(r"\[UI\] (menu_open|menu_close|open|close|tab id=input)(?!\w)", run.text)


def profile_actions(run):
    return re.findall(r"\[HOST\] action id=(\w+)", run.text)


def scenario_profile_keyboard(args, verbose):
    """Only a keyboard, with the ready-made profile: New Planet, dragging the Map
    window, the game's help and the Lovelock menu."""
    c, run = run_profile(args, verbose, "profile_keyboard", 0, [
        ("until", "window:7"), ("press", "ENTER"), ("until", "window:26"),
        ("press", "ENTER"), ("until", "window:1"),
        ("press", "F2"), ("until", "menu-open"), ("press", "DOWN"), ("press", "ENTER"),
        ("until", "window:30"),
        # The question has a text field, which beeps for these.
        ("press", "LEFT"), ("press", "RIGHT"),
        ("press", "ENTER"), ("until", "window:6"),
        ("go", *NEW_PLANET_EASY), ("press", "SPACE"),
        ("go", *NEW_PLANET_RANDOM), ("press", "SPACE"), ("until", "window:12"),
        ("go", *NEW_PLANET_GEOLOGIC), ("press", "SPACE"),
        ("go", *NEW_PLANET_BEGIN), ("press", "SPACE"), ("until", "intro"),
        ("press", "ENTER"), ("until", "planet"), ("press", "PAUSE"), ("until", "paused"),
        ("go", 180, 84), ("wait", 2500), ("snap", "before"),
        ("press", "CTRL+SHIFT+4"), ("go", 180, 124), ("press", "CTRL+SHIFT+4"),
        ("wait", 2500), ("snap", "moved"),
        *(("press", k) for k in overlay_rows.menu_keys("settings")),
        ("press", "TAB"), ("press", "ESC"), ("press", "F9"),
        ("go", 300, 200), ("press", "CTRL+5"), ("until", "window:26"), ("press", "ENTER"),
        ("until", "window:1"), ("press", "PAUSE"), ("until", "planet"),
    ], {"ENTER", "F2", "DOWN", "UP", "LEFT", "RIGHT", "SPACE", "PAUSE", "CTRL", "SHIFT",
        "4", "5", "F9", "TAB", "ESC"})
    beeps = run.text.count("[DOS] char out 07")
    c.need(beeps == 2, f"{beeps} beeps in the text field, not 2")
    want = ["pause", "hold_click", "hold_click", "overlay", "right_click", "pause"]
    c.need(profile_actions(run) == want, f"actions {profile_actions(run)}")
    c.need(profile_pages(run) == ["menu_open", "open", "close", "menu_close"],
           f"pages {profile_pages(run)}")
    shots = [run.run_dir / "work" / f"ui_{s}.ppm" for s in ("before", "moved")]
    if c.need(all(p.is_file() for p in shots), "missing snapshots"):
        a, b = (p.read_bytes()[-640 * 350 * 3:] for p in shots)
        d = sum(a[i:i + 3] != b[i:i + 3] for i in range(0, len(a), 3))
        c.note(f"{d} pixels changed by dragging")
        c.need(d > 30000, f"the Map window did not move ({d} pixels changed)")
    return c, run


def scenario_profile_left_hand(args, verbose):
    """The mouse and keys on the left of the keyboard, one after the other."""
    c, run = run_profile(args, verbose, "profile_left_hand", 1, [
        *PROFILE_DRAG_START, ("chord", "CTRL", "4"), ("until", "paused"),
        ("chord", "CTRL", "F4"), ("chord", "CTRL", "F3"),
        ("chord", "CTRL", "F5"), ("pick", hub_row("settings")),
        ("pick", SETTINGS_INPUT_TAB), ("press", "ESC"), ("press", "ESC"),
        ("chord", "CTRL", "SHIFT", "4"),
        ("chord", "CTRL", "4"), ("until", "planet"),
    ], {"CTRL", "SHIFT", "TAB", "ESC", "1", "2", "3", "4", "5", "F3", "F4", "F5", "mouse"})
    want = ["pause", "speed_up", "speed_down", "overlay", "screenshot", "pause"]
    c.need(profile_actions(run) == want, f"actions {profile_actions(run)}")
    want = ["menu_open", "open", "tab id=input", "close", "menu_close"]
    c.need(profile_pages(run) == want, f"pages {profile_pages(run)}")
    return c, run


def scenario_profile_right_hand(args, verbose):
    """The mouse and keys on the right of the keyboard, one after the other."""
    c, run = run_profile(args, verbose, "profile_right_hand", 2, [
        *PROFILE_DRAG_START, ("press", "PAUSE"), ("until", "paused"),
        ("chord", "CTRL", "6"), ("until", "window:0"),
        ("chord", "CTRL", "8"), ("wait", 1500),
        ("press", "F9"), ("pick", hub_row("settings")), ("pick", SETTINGS_INPUT_TAB),
        ("press", "F9"),
        ("chord", "CTRL", "F8"), ("press", "F9"),
        ("press", "PAUSE"), ("until", "planet"),
    ], {"CTRL", "SHIFT", "6", "7", "8", "9", "0", "F6", "F7", "F8", "F9", "F10", "F11",
        "F12", "PAUSE", "ENTER", "BACKSPACE", "UP", "DOWN", "LEFT", "RIGHT", "mouse"})
    want = ["pause", "edit_window", "quick_save_1", "overlay", "reference", "pause"]
    c.need(profile_actions(run) == want, f"actions {profile_actions(run)}")
    want = ["menu_open", "open", "tab id=input", "close", "menu_close"]
    c.need(profile_pages(run) == want, f"pages {profile_pages(run)}")
    c.need((run.run_dir / "work" / "quick" / "slot_1.pla").is_file(), "no quick-save")
    return c, run


def scenario_profile_mouse(args, verbose):
    """Only a mouse: the game's menus by drag lock, its help, and the Lovelock menu with
    the middle button."""
    c, run = run_profile(args, verbose, "profile_mouse", 3, [
        *PROFILE_MOUSE_START, ("menu", (375, 8), SPEED_PAUSE), ("until", "paused"),
        ("click", (400, 150), 1), ("wait", 500), ("click", (400, 150), 1),
        ("until", "window:26"), ("wait", 500), ("click", HELP_CLOSE_BOX),
        ("until", "window:1"),
        ("click", (320, 200), 2), ("pick", hub_row("settings")),
        ("pick", SETTINGS_INPUT_TAB), ("click", (320, 200), 2), ("wait", 500),
        ("click", (320, 200), 2), ("pick", hub_row("pause")), ("wait", 500),
        ("click", (320, 200), 2), ("until", "planet"),
    ], {"mouse"})
    c.need(set(profile_actions(run)) == {"overlay"}, f"actions {profile_actions(run)}")
    want = ["menu_open", "open", "tab id=input", "close", "menu_close",
            "menu_open", "menu_close"]
    c.need(profile_pages(run) == want, f"pages {profile_pages(run)}")
    edges = re.findall(r"\[HOST\] mouse button (\d) (down|up) at", run.text)
    for b in "01":
        ways = [w for x, w in edges if x == b]
        c.need(ways and ways == ["down", "up"] * (len(ways) // 2),
               f"button {b} events are not pairs: {ways}")
    return c, run


def scenario_input_assists(args, verbose):
    """Input assists (issue #63) in the game: menus by drag lock, a slow
    double-click on a Map icon, and a right click that holds its button."""
    name = "input_assists"
    # The whole flow starts with real clicks, 900 ms apart where it matters.
    t = 600
    script, holds = [], []

    def button(at, b, down, wait=150):
        nonlocal t
        script.append(f"{t}:button:{at[0]}:{at[1]}:{b}:{down}")
        t += wait

    def click(at, b=0, wait=150):
        button(at, b, 1, 100)
        button(at, b, 0, wait)

    def until(what):
        nonlocal t
        holds.append((t, what))
        t += 150

    def menu(title, item):
        """Press for 0.6 s and let go: the menu stays, a click picks the item."""
        button(title, 0, 1, 600)
        button(title, 0, 0, 600)
        button(item, -1, 0, 300)
        click(item, wait=300)

    until("window:7")
    click((320, 340))
    until("window:26")
    t += 500
    click(HELP_CLOSE_BOX)
    until("window:1")
    menu((10, 8), FILE_NEW_PLANET)
    until("window:30")
    t += 500
    click(DLG_CONTINUE)
    until("window:6")
    t += 500
    click(NEW_PLANET_EASY)
    t += 500
    click(NEW_PLANET_RANDOM)
    until("window:12")
    t += 500
    click(NEW_PLANET_GEOLOGIC)
    t += 500
    click(NEW_PLANET_BEGIN)
    until("intro")
    t += 500
    click(NEW_PLANET_INTRO_DISMISS)
    until("planet")
    menu((375, 8), SPEED_PAUSE)
    until("paused")
    click((400, 150), 1, 900)               # holds the right button
    click((400, 150), 1)
    until("window:26")                      # the game's help
    t += 500
    click(HELP_CLOSE_BOX)
    until("window:1")
    click((104, 300), wait=900)             # too slow for the game by itself
    click((104, 300))
    until("window:28")
    t += 500
    menu((70, 8), WINDOWS_MENU_GLOBE)
    until("window:9")
    t += 500
    click((320, 170), wait=900)
    click((320, 170))
    until("window:0")
    menu((10, 8), FILE_SAVE_AS)
    until("window:24")
    t += 500
    click(SAVE_AS_DIALOG_NAME)
    for what, wait in (("down:K", 1250), ("up:K", 300), ("snap:typed", 300)):
        script.append(f"{t}:{what}")
        t += wait
    run = run_scenario(name, "", "", "", t // 1000 + 3, args.exe, args.game_dir,
                       extra={"SIMEARTH_UI_SCRIPT": ";".join(script),
                              "SIMEARTH_TOGGLE_RIGHT_CLICK": "1",
                              "SIMEARTH_DRAG_LOCK": "500",
                              "SIMEARTH_DOUBLE_CLICK": "1500",
                              "SIMEARTH_KEY_REPEAT": "5"}, holds=holds)
    c = Checker(name, verbose)
    common_boot_checks(c, run)
    edges = [(int(b), way) for b, way in
             re.findall(r"\[HOST\] mouse button (\d) (down|up) at", run.text)]
    for b in (0, 1):
        ways = [w for x, w in edges if x == b]
        c.need(ways and ways == ["down", "up"] * (len(ways) // 2),
               f"button {b} events are not pairs: {ways}")
    c.need([e for e in edges if e[0]] == [(1, "down"), (1, "up")],
           "two right clicks must be one press and one release")
    held = ["Left button held", "Button released"]
    want = [*held, *held, "Right button held", "Button released", *held, *held]
    got = osd_texts(run)
    c.need(got == want, f"status texts {got}, want {want}")
    repeats = run.text.count("[HOST] key repeat 256B")
    c.need(3 <= repeats <= 5, f"{repeats} repeats of a key held for 1.25 s")
    return c, run


SCENARIOS = {
    "gamepad": scenario_gamepad,
    "input_assists": scenario_input_assists,
    "profile_keyboard": scenario_profile_keyboard,
    "profile_left_hand": scenario_profile_left_hand,
    "profile_right_hand": scenario_profile_right_hand,
    "profile_mouse": scenario_profile_mouse,
    "title_main_help": scenario_title_main_help,
    "help_wheel": scenario_help_wheel,
    "wheel_windows": scenario_wheel_windows,
    "window_drag": scenario_window_drag,
    "view_icons": scenario_view_icons,
    "left_controls": scenario_left_controls,
    "right_buttons": scenario_right_buttons,
    "menu_titles": scenario_menu_titles,
    "menu_spanish": scenario_menu_spanish,
    "window_globe": scenario_window_globe,
    "globe_scroll": scenario_globe_scroll,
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
    "planet_dashboard": scenario_planet_dashboard,
    "event_log": scenario_event_log,
    "map_viewer": scenario_map_viewer,
    "graph_views": scenario_graph_views,
    "options_toggles": scenario_options_toggles,
    "speed_dates": scenario_speed_dates,
    "speed_digits": scenario_speed_digits,
    "speed_hotkeys": scenario_speed_hotkeys,
    "quick_slots": scenario_quick_slots,
    "save_manager": scenario_save_manager,
    "backup_restore": scenario_backup_restore,
    "crash_recovery": scenario_crash_recovery,
    "autosaves": scenario_autosaves,
    "backup_retention": scenario_backup_retention,
    "backup_cleanup": scenario_backup_cleanup,
    "open_files": scenario_open_files,
    "start_with": scenario_start_with,
    "save_bundle": scenario_save_bundle,
    "extension_packs": scenario_extension_packs,
    "ask_before_close": scenario_ask_before_close,
    "lovelock_menu": scenario_lovelock_menu,
    "auto_pause": scenario_auto_pause,
    "first_planet": scenario_first_planet,
    "speech": scenario_speech,
    "screen_cards": scenario_screen_cards,
    "goals": scenario_goals,
    "assists": scenario_assists,
    "tool_palettes": scenario_tool_palettes,
    "map_paint": scenario_map_paint,
    "map_inspector": scenario_map_inspector,
    "map_undo": scenario_map_undo,
    "air_sample": scenario_air_sample,
    "write_error_paths": scenario_write_error_paths,
    "long_simulation": scenario_long_simulation,
    "uncapped_long_run": scenario_uncapped_long_run,
    "energy_controls": scenario_energy_controls,
    "climate_layers": scenario_climate_layers,
    "virtual_resize": scenario_virtual_resize,
    "virtual_workspace": scenario_virtual_workspace,
    "virtual_dialogs": scenario_virtual_dialogs,
}


# Too slow for everyday runs: only with --all (release checks) or --only.
RELEASE_ONLY = {"uncapped_long_run"}


def default_jobs(real_time: bool) -> int:
    # Real-time runs mostly sleep; virtual-clock runs keep a core busy.
    cpu = os.cpu_count() or 1
    return max(1, min(8 if real_time else 4, cpu // 2))


def run_one_scenario(name, args):
    try:
        res = SCENARIOS[name](args, args.verbose)
    except Exception:   # one broken scenario must not hide the results of the others
        c = Checker(name, args.verbose)
        c.failures.append("stopped by an exception\n" + traceback.format_exc())
        res = c, Run(name, -1, "", ROOT / "work" / "playtest" / name, 0.0)
    if len(res) == 3:
        c, run, blocked = res
    else:
        c, run = res
        blocked = []
    return name, c, run, blocked


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", default=str(ROOT / "build" / "Lovelock.exe"))
    ap.add_argument("--game-dir", default=os.environ.get(
        "SIMEARTH_DIR",
        r"C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth"))
    ap.add_argument("--only", default="", help="comma-separated scenario names")
    ap.add_argument("--all", action="store_true",
                    help="also run the release-only scenarios: "
                         + ", ".join(sorted(RELEASE_ONLY)))
    ap.add_argument("--jobs", type=int,
                    help="parallel scenario workers (default: 4, or 8 with "
                         "--real-time, at most cpu_count//2; 1 = sequential)")
    ap.add_argument("--verbose", action="store_true")
    test_clock.add_argument(ap)
    args = ap.parse_args()
    test_clock.configure(args)
    args.jobs = max(1, args.jobs or default_jobs(args.real_time))
    args.exe = Path(args.exe)
    if not args.exe.is_file():
        print(f"FAIL: executable not found: {args.exe}")
        return 2
    selected = [s.strip() for s in args.only.split(",") if s.strip()]
    skipped = []
    if not selected:
        skipped = [] if args.all else sorted(RELEASE_ONLY)
        selected = [s for s in SCENARIOS if s not in skipped]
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
    if skipped:
        print(f"Not run (release only, use --all): {', '.join(skipped)}")
    if blockers_total:
        print("Known blockers:")
        for b in blockers_total:
            print("  -", b)
    return 1 if failures_total else 0


if __name__ == "__main__":
    sys.exit(main())

