#!/usr/bin/env python3
"""Read-only validation/inspection for SimEarth ``.pla`` saves and ``.pcx`` snapshots.

The layout documented in ``docs/SAVE_FORMAT.md`` comes from the lifted save/load
code plus the fixed chunk table at ``DGROUP:6BDC`` (segment ``0x5169``) in the
1990 DOS SimEarth image.  A ``.pla`` save is a flat concatenation of the memory
slices listed in that table: a 128-byte header (chunk 0) followed by 99 body
chunks (chunk 32 is zero-length).  There are no per-chunk headers, IDs or
checksums in the file; chunk boundaries are implied by the table below.

This helper only reads files.  If ``--exe`` is supplied it also reads the
user-supplied ``SIMEARTH.EXE`` image to cross-check the embedded chunk table
and header template; it never writes to the game directory.

Examples (from the repository root, with ``py -3.14`` on Windows)::

    py -3.14 tools/save_format.py work/playtest/save_load_attempts_save/test.pla
    py -3.14 tools/save_format.py test.pla --exe "C:/.../SIMEARTH.EXE" --json
    py -3.14 tools/save_format.py test.pla --dump-chunk 0 --dump-chunk 1
    py -3.14 tools/save_format.py --pcx work/playtest/snapshot_one/snap1.pcx
    py -3.14 tools/save_format.py --selftest
"""
from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

HEADER_SIZE = 128
EXPECTED_SIZE = 40987
DGROUP_SEG = 0x5169
DGROUP_LIN = DGROUP_SEG << 4
HEADER_DGROUP_OFF = 0x6B5C
TABLE_DGROUP_OFF = 0x6BDC
HEADER_SIGNATURE_OFF = 0x41
HEADER_SIGNATURE = b"CITYMCRP"
HEADER_NAME_OFF = 0x02
HEADER_NAME_LEN = 0x16  # 22 bytes copied to/from 3B2D:FF3D by ovl24_2E747/2E550
MZ_HEADER_SIZE = 0x5200

# (segment, offset, count, element_size) parsed from DGROUP:6BDC, terminated by
# a count==0 record at DGROUP:6EFC.  Entry 0 is the 128-byte save header; entry
# 32 has count=2, size=0 (zero bytes); the remaining 98 body chunks plus the
# header total 40,987 bytes.
CHUNKS: tuple[tuple[int, int, int, int], ...] = (
    (0x5169, 0x6B5C, 128, 1), (0x3B2D, 0x06BD, 8192, 2), (0x3B2D, 0xBF08, 8192, 1), (0x3B2D, 0x4EC2, 2048, 1),
    (0x3B2D, 0xDF08, 2048, 1), (0x3B2D, 0x6EE1, 2048, 1), (0x3B2D, 0xB706, 2048, 1), (0x3B2D, 0x56C2, 2048, 1),
    (0x3B2D, 0x46C2, 2048, 1), (0x3B2D, 0xF4EB, 2048, 1), (0x3B2D, 0xFF97, 40, 2), (0x5169, 0x0AB4, 5, 2),
    (0x3B2D, 0x5EC6, 1, 1), (0x3B2D, 0x06B4, 1, 1), (0x3B2D, 0xFD03, 1, 1), (0x3B2D, 0x0684, 1, 16),
    (0x3B2D, 0xFD00, 1, 1), (0x3B2D, 0xFCFD, 1, 1), (0x3B2D, 0x46BD, 1, 1), (0x3B2D, 0xB6E3, 1, 1),
    (0x3B2D, 0xEC6C, 1, 1), (0x3B2D, 0xEC6B, 1, 1), (0x3B2D, 0xE730, 1, 1), (0x5169, 0x0ABE, 1, 2),
    (0x5169, 0x0AC0, 1, 2), (0x3B2D, 0xFD22, 1, 2), (0x5169, 0x0AC2, 1, 2), (0x3B2D, 0xB6E4, 1, 2),
    (0x5169, 0x0AC4, 1, 2), (0x5169, 0x0AC6, 1, 2), (0x3B2D, 0x46C0, 1, 2), (0x3B2D, 0x46BE, 1, 2),
    (0x3B2D, 0x06B5, 2, 0), (0x5169, 0x0AC8, 1, 2), (0x3B2D, 0x06B7, 1, 2), (0x5169, 0x0ACA, 1, 2),
    (0x3B2D, 0x0694, 16, 2), (0x3B2D, 0x0460, 80, 2), (0x5169, 0x0ACC, 1, 2), (0x5169, 0x0ACE, 1, 2),
    (0x5169, 0x0AD0, 1, 2), (0x3B2D, 0xEC5F, 1, 2), (0x3B2D, 0xFCF7, 1, 2), (0x3B2D, 0xFCF5, 1, 2),
    (0x3B2D, 0xEC5D, 1, 2), (0x3B2D, 0xFCFB, 1, 2), (0x3B2D, 0xFCF9, 1, 2), (0x3B2D, 0xFD20, 1, 2),
    (0x3B2D, 0xEC4D, 8, 2), (0x3B2D, 0x05C8, 6, 4), (0x3B2D, 0x06B9, 1, 4), (0x3B2D, 0x05EC, 1, 4),
    (0x3B2D, 0x05E8, 1, 4), (0x3B2D, 0x05E0, 1, 4), (0x3B2D, 0x05E4, 1, 4), (0x3B2D, 0x05A2, 1, 4),
    (0x3B2D, 0x05FC, 1, 4), (0x3B2D, 0x0620, 1, 4), (0x3B2D, 0xEC77, 8, 4), (0x3B2D, 0x05A8, 8, 4),
    (0x3B2D, 0x0600, 8, 4), (0x3B2D, 0x0500, 40, 4), (0x3B2D, 0xE718, 5, 4), (0x3B2D, 0x5EC2, 1, 2),
    (0x3B2D, 0x05A0, 1, 2), (0x3B2D, 0x5EC7, 1, 2), (0x3B2D, 0x5EC4, 1, 2), (0x3B2D, 0xB6E1, 1, 2),
    (0x3B2D, 0xBF06, 1, 2), (0x3B2D, 0xF4E9, 1, 2), (0x3B2D, 0xECE3, 1, 2), (0x3B2D, 0xECE5, 1, 2),
    (0x3B2D, 0xECE7, 1, 2), (0x3B2D, 0xFD01, 1, 2), (0x3B2D, 0xFCEB, 1, 2), (0x3B2D, 0xFD1E, 1, 2),
    (0x3B2D, 0xECE1, 1, 2), (0x3B2D, 0xFCF3, 1, 2), (0x3B2D, 0x05A6, 1, 2), (0x3B2D, 0xFCF1, 1, 2),
    (0x3B2D, 0xFCEF, 1, 2), (0x3B2D, 0xFCED, 1, 2), (0x3B2D, 0xEC6D, 5, 2), (0x3B2D, 0xEC61, 5, 2),
    (0x3B2D, 0xE72E, 1, 2), (0x3B2D, 0xE714, 1, 2), (0x3B2D, 0xEC4B, 1, 2), (0x3B2D, 0xE72C, 1, 2),
    (0x3B2D, 0xE716, 1, 2), (0x3B2D, 0xEC49, 1, 2), (0x5169, 0x0CF4, 1, 2), (0x5169, 0x0CF6, 1, 2),
    (0x3B2D, 0xFF26, 1, 2), (0x5169, 0x0CF8, 1, 4), (0x5169, 0x0CFC, 1, 4), (0x5169, 0x0D00, 1, 4),
    (0x5169, 0x0D04, 1, 4), (0x5169, 0x0D08, 1, 1), (0x4B2D, 0x1F2B, 1, 2), (0x3B2D, 0xE731, 576, 2),
)

# Verified grid/state geometry and selector contracts (see docs/SAVE_FORMAT.md
# section 3 and docs/GUEST_ABI.md section 2A).  These constants are cross-checked
# against analysis/semantic_symbols.toml by tools/check_symbols.py.
PRIMARY_GRID = {
    "chunk": 1,
    "width": 128,
    "height": 64,
    "count": 8192,
    "elem_size": 2,
    "index": "row * 64 + col (row 0..127, col 0..63)",
}
CELL_BYTE_GRID = {
    "chunk": 2,
    "width": 128,
    "height": 64,
    "count": 8192,
    "elem_size": 1,
    "index": "row * 64 + col (row 0..127, col 0..63)",
}
COARSE_GRID_CHUNKS: tuple[int, ...] = (3, 4, 5, 6, 7, 8, 9)
COARSE_GRID = {
    "width": 64,
    "height": 32,
    "count": 2048,
    "elem_size": 1,
    "index": "(row >> 1) * 32 + (col >> 1)",
}
# DGROUP:0D16 selects the rendered coarse map layer (1..6) in MAP.OVL
# ovl25_2E977 / fn_05CA7 / fn_06022; 0 or >6 uses the generic terrain path.
MAP_LAYER_SELECTOR = {"segment": 0x5169, "offset": 0x0D16}
MAP_LAYER_CHUNKS: dict[int, int] = {1: 7, 2: 8, 3: 9, 4: 4, 5: 3, 6: 5}
MAP_HIDE_OCEAN = {"segment": 0x5169, "offset": 0x0D14}
SEA_LEVEL_WORD = {"segment": 0x5169, "offset": 0x0ACE, "chunk": 39}
GRAPH_VIEW_INDEX = {"segment": 0x5169, "offset": 0x0D2C}
GRAPH_VIEW_TABLE = {"segment": 0x5169, "offset": 0x19D6, "count": 12, "stride": 4}
PRNG_STATE = {"segment": 0x5169, "offset": 0x0AB4, "words": 5, "chunk": 11}
POPULATION_COUNTER = {"segment": 0x3B2D, "offset": 0x05E4, "size": 4, "chunk": 54}
BIOMASS_COUNTER = {"segment": 0x3B2D, "offset": 0x05FC, "size": 4, "chunk": 56}

# Verified sea-level derivation (ovl27_2FF85): chunk39 is the signed sum of
# chunk38 (base), chunk31 (signed offset) and chunk27 (mean low-5-bit chunk1
# height), clamped to 0..31.  Chunk40 is the active/displayed threshold copied
# from chunk39, or 0xFFFF sentinel when the sea-level display is disabled.
SEA_LEVEL_FORMULA = "clamp(chunk38 + chunk31 + chunk27, 0, 31)"
SEA_LEVEL_MIN = 0
SEA_LEVEL_MAX = 31
DISPLAYED_SEA_LEVEL_SENTINEL = 0xFFFF
SEA_LEVEL_BASE_WORD = {"segment": 0x5169, "offset": 0x0ACC, "chunk": 38}
SEA_LEVEL_OFFSET_WORD = {"segment": 0x3B2D, "offset": 0x46BE, "chunk": 31}
SEA_MEAN_ELEVATION_WORD = {"segment": 0x3B2D, "offset": 0xB6E4, "chunk": 27}
DISPLAYED_SEA_LEVEL_WORD = {"segment": 0x5169, "offset": 0x0AD0, "chunk": 40}

# Verified status/counter and scenario/clock anchors.
TERRAIN_DIRTY_FLAG = {"segment": 0x3B2D, "offset": 0xB6E3, "chunk": 19}
LAND_CELL_COUNT = {"segment": 0x3B2D, "offset": 0x05A2, "size": 4, "chunk": 55}
FOSSILS_COUNTER = {"segment": 0x3B2D, "offset": 0x05EC, "size": 4, "chunk": 51}
ATOMIC_FUEL_COUNTER = {"segment": 0x3B2D, "offset": 0x05E8, "size": 4, "chunk": 52}
FOOD_COUNTER = {"segment": 0x3B2D, "offset": 0x05E0, "size": 4, "chunk": 53}
SCENARIO_ID_WORD = {"segment": 0x5169, "offset": 0x0CF4, "chunk": 90}
RANDOM_WORLD_FLAG = {"segment": 0x5169, "offset": 0x0CF6, "chunk": 91}
SCENARIO_TIME_DIGIT = {"segment": 0x3B2D, "offset": 0xFF26, "chunk": 92}
SCENARIO_TIME_FRACTION = {"segment": 0x5169, "offset": 0x0CF8, "chunk": 93}
SCENARIO_TIME_AGE = {"segment": 0x5169, "offset": 0x0CFC, "chunk": 94}
OMEGA_ENERGY_USED = {"segment": 0x5169, "offset": 0x0D00, "chunk": 95}
OMEGA_ENERGY_BUDGET = {"segment": 0x5169, "offset": 0x0D04, "chunk": 96}

# Verified history buffer (chunk99, fn_0D9A2 / fn_0D850) and category->row
# table DGROUP:1D34 used by graph renderers (0..14 label index -> row).
HISTORY_SAMPLE_COUNT = {"segment": 0x4B2D, "offset": 0x1F2B, "chunk": 98}
HISTORY_SAMPLE_BUFFER = {"segment": 0x3B2D, "offset": 0xE731, "chunk": 99}
HISTORY_CATEGORY_ROWS = {"segment": 0x5169, "offset": 0x1D34, "count": 15, "stride": 2}
HISTORY_SAMPLE_ROWS = 18
HISTORY_SAMPLE_WORDS = 32
HISTORY_SAMPLE_MAX = 0xEF
HISTORY_CATEGORY_NAMES: tuple[str, ...] = (
    "CO2", "O2", "CH4", "Sea Temperature", "Air Temperature", "Rainfall",
    "Population", "BioMass", "Diversity", "Fossils", "Atomic fuel", "Food",
    "War", "Plague", "Pollution",
)
HISTORY_CATEGORY_ROWS_VALUE: tuple[int, ...] = (15, 16, 17, 4, 6, 7, 9, 10, 11, 12, 13, 14, 1, 2, 3)

# Chunk 10 word-index -> runtime mirror chunk transforms written by fn_159B9.
# Transform names: copy, shl4, plus1, div4 (signed trunc toward zero / 4),
# sub8_half (8 - signed trunc toward zero(v / 2)).
PARAM_MIRROR_SPECS: dict[int, tuple[int, str]] = {
    63: (0, "copy"), 64: (1, "copy"), 65: (2, "copy"), 66: (3, "copy"),
    67: (4, "copy"), 68: (5, "copy"), 69: (6, "copy"), 70: (10, "copy"),
    71: (11, "shl4"), 72: (12, "copy"), 73: (13, "plus1"), 74: (14, "copy"),
    75: (16, "copy"), 76: (17, "div4"), 77: (19, "copy"), 78: (20, "copy"),
    79: (22, "sub8_half"), 80: (23, "sub8_half"), 81: (24, "sub8_half"),
}

# Verified chunk roles (see docs/SAVE_FORMAT.md and docs/GUEST_ABI.md).
# Every chunk has at least its structural role documented; fields whose exact
# physical/gameplay meaning is still open say so explicitly.
CHUNK_ROLES: dict[int, str] = {
    0: "128-byte header template: name at +0x02..+0x17, CITYMCRP signature at +0x41; bytes 0x00/0x01/0x49 and 0x4A..0x7F opaque",
    1: "primary 128x64 per-cell word grid (8192 words; low 5 bits elevation 1..30, other bits used as flags/categories by map/scenario code)",
    2: "128x64 per-cell byte grid (8192 bytes; cleared by scenario reset; high nibble indexes chunk36 slots/categories; exact per-byte semantics open)",
    3: "64x32 coarse byte layer at 3B2D:4EC2 (D16 mode 5; filled from chunk7 bands/updated from chunk1 by ovl27_2FF85)",
    4: "64x32 coarse byte layer at 3B2D:DF08 (D16 mode 4; derived from chunk1 minus sea-level threshold by ovl27_31C18 via dirty flag chunk19)",
    5: "64x32 coarse byte layer at 3B2D:6EE1 (D16 mode 6; renderer uses high nibble mask and low nibble +0x28 category; map helpers write)",
    6: "64x32 coarse byte layer at 3B2D:B706 (cleared by scenario reset; read/written by map/tool helpers; physical identity open)",
    7: "64x32 coarse byte layer at 3B2D:56C2 (D16 mode 1; scenario reset fills latitude-like symmetric bands; renderer uses value>>5)",
    8: "64x32 coarse byte layer at 3B2D:46C2 (D16 mode 2; latitude-like bands halved over flagged terrain; tool helpers write 0xC8/shift)",
    9: "64x32 coarse byte layer at 3B2D:F4EB (D16 mode 3; cleared by scenario reset and written by map climate/simulation helpers)",
    10: "40-word planet parameter block (3B2D:FF97..FFE6); feeds fn_159B9 runtime mirrors (chunks 63..83); individual units open",
    11: "5-word PRNG state (5169:0AB4..0ABD) mutated/read by random helper fn_06EA1",
    12: "byte (3B2D:5EC6) Earth-scenario flag: set 1 by Earth branches in fn_0BEF5/fn_0C1B6, cleared by new/load/tool setup, read by ovl27_2F5D0",
    13: "byte (3B2D:06B4) runtime operation flag set by fn_00000/ovl22_2D9C0 and cleared by fn_11438/115D0/11606/1160E; exact feature open",
    14: "byte (3B2D:FD03) runtime evolution/civilization flag set by ovl20_2D9C0/ovl21_2D9C0 and cleared by fn_117E0/11827; scenario-sensitive",
    15: "16-byte per-category first-seen/notification flag array (3B2D:0684); fn_00000 scans slots 0..14 setting 1 and emitting notice; slot 15 use open",
    16: "byte (3B2D:FD00) runtime change/dirty flag set by ovl18_2DA75/ovl26_* helpers, cleared/scenario reset, read by fn_15E2C; exact feature open",
    17: "byte (3B2D:FCFD) runtime change/dirty flag set by fn_0278B, cleared by ovl23_2E97A, checked by ovl18/23 paths; exact feature open",
    18: "byte (3B2D:46BD) scenario/event flag (1 in most scenarios/random, 0 in Mars/Venus saves); tested by cell event helpers; exact meaning open",
    19: "byte (3B2D:B6E3) terrain/coarse-layer dirty flag: set by ovl27_2FF85 and ovl26_2E7CB/2E901/2E92C/2EA5A; cleared by ovl27_31C18 refreshing chunk4",
    20: "byte (3B2D:EC6C) one-shot World War event latch checked/set/cleared by ovl27_3029D (World War Erupts!/Ends) and used by ovl27_30C02; reset 0",
    21: "byte (3B2D:EC6B) one-shot Nuclear War event latch checked/set/cleared by ovl27_3029D (Nuclear War Erupts!/Ends) and ovl27_30C02; reset 0",
    22: "byte (3B2D:E730) event/evolution notice latch set by ovl27_3027C and toggled/cleared in ovl27_3029D/30C02/fn_02052; exact event open",
    23: "scenario selector word (5169:0ABE; observed Random=1, Aquarium=2, Stag=3, Earth Cambrian=2, Earth Modern=4, Daisy=5, Mars/Venus=6)",
    24: "word (5169:0AC0) simulation tick/iteration counter incremented by fn_0D850/0D93F; reset 0/-1 by scenario init; low bits used by tools/events",
    25: "word (3B2D:FD22) unclassified runtime state; all observed saves 0; no verified lifted access pattern",
    26: "word (5169:0AC2) nibble counter (val+1)&0xF in ovl27_2FA98 used as palette/color index offset in map cell update",
    27: "word (3B2D:B6E4) mean low-5-bit elevation of all 8192 chunk1 cells computed by ovl27_300DE; added into sea-level formula",
    28: "word (5169:0AC4) map/edit operation counter incremented per paint/update, tested &0x1FF; exact operation phase open",
    29: "word (5169:0AC6) accumulated counter incremented alongside chunk28 by model overlays; exact unit/meaning open",
    30: "word (3B2D:46C0) counter incremented by cell-event helpers fn_00AFB/00BDE/00E0B; exact use open",
    31: "word (3B2D:46BE) signed additive sea-level offset (reset 0 or -15=0xFFF1, adjusted by scenario/tool code); enters chunk39 formula",
    32: "zero-length table record (count=2, elem_size=0); occupies no file bytes",
    33: "word (5169:0AC8) status/UI category selector reset 0, updated by ovl27_3029D from status category index; status panels compare it",
    34: "word (3B2D:06B7) status/temperature-like scalar computed by fn_007E8, reset 0x19 in some scenarios, compared in status panels (unit open)",
    35: "word (5169:0ACA) status/UI category/counter reset 0, set 1/4 by ovl23 arms and ovl27_3029D, compared <=3; exact enum open",
    36: "16-word per-category/slot table (3B2D:0694) reset/initialized by scenario reset, incremented by cell/event helpers; slots 0..14 match chunk15 flags",
    37: "80-word table at 3B2D:0460 = 16 slots x 5 word history ring entries (160 B); scenario reset zeroes all; fn_00000/ovl22_2D9C0 shift samples",
    38: "word (5169:0ACC) signed sea-level base offset/reset seed (reset 3/5/8 or computed); enters chunk39 formula",
    39: "word (5169:0ACE) sea-level threshold = clamp(chunk38 + chunk31 + chunk27, 0, 31) in ovl27_2FF85; compared with chunk1 heights",
    40: "word (5169:0AD0) active/displayed sea-level threshold copied from chunk39 or 0xFFFF sentinel; adjusted +/- by sea-level UI controls",
    41: "word (3B2D:EC5F) last-edited/selected cell high-nibble value from chunk2 (0..15), stored by fn_02311/023CE; also compared in UI/map code",
    42: "word (3B2D:FCF7) row coordinate of last edited/selected cell (stored by fn_02311/023CE; paired with chunk43)",
    43: "word (3B2D:FCF5) column coordinate of last edited/selected cell (stored by fn_02311/023CE; paired with chunk42)",
    44: "word (3B2D:EC5D) incrementing model/work counter accumulated by ovl20/21 and used modulo 4/16 to pick neighbor direction in ovl27_30EC9",
    45: "word (3B2D:FCFB) row coordinate of last edited/selected cell for fn_0278B path (paired with chunk46/chunk17)",
    46: "word (3B2D:FCF9) column coordinate of last edited/selected cell for fn_0278B path (paired with chunk45/chunk17)",
    47: "word (3B2D:FD20) unclassified runtime state; all observed saves 0; no verified lifted access pattern",
    48: "8-word per-category level table (3B2D:EC4D) initialized by ovl27_3015C from DGROUP:814 table /3 clamped 0..3; slot semantics open",
    49: "6-dword slot array (3B2D:05C8) updated by simulation/ovl23; fn_10DFC/fn_10E52 render values/percentages against chunk50 total; slot identities open",
    50: "dword (3B2D:06B9) denominator/total paired with chunk49 in fn_10DFC/fn_10E52 and updated by sim/ovl23; exact quantity open",
    51: "dword (3B2D:05EC) Fossils series counter sampled to history row 12; also used in war/nuclear-war threshold logic in ovl27_3029D",
    52: "dword (3B2D:05E8) Atomic fuel series counter sampled to history row 13; also used in nuclear-war threshold logic in ovl27_3029D",
    53: "dword (3B2D:05E0) Food series counter sampled to history row 14; computed in ovl27_3029D from land count/params; exact units open",
    54: "32-bit Population counter (3B2D:05E4) printed by status panel fn_128C1; sampled to history row 9",
    55: "32-bit land-cell count (3B2D:05A2; 0..8192 cells above active sea level) computed by ovl27_2FF85/ovl22_2D9C0, used in food/Empty Space",
    56: "32-bit BioMass counter (3B2D:05FC) printed by status panel fn_128C1; sampled to history row 10",
    57: "dword (3B2D:0620) transient sum of chunk36[2..14] sampled as Diversity history row 11 then cleared; stale/zero in saves (no invariant)",
    58: "8-dword scenario/civilization event-state counters (3B2D:EC77..EC97); slot1 initialized 0/2/5 by scenario paths; per-slot semantics open",
    59: "8-dword per-model event/counter array (3B2D:05A8) incremented by ovl18/19/20/21/22 helpers; zeroed by scenario reset and fn_00000 after use",
    60: "8-dword per-model event/counter array (3B2D:0600) incremented by ovl19/20/21/22; folded into BioMass and chunk61 then cleared",
    61: "8x5 dword history ring (3B2D:0500, 20-byte slot stride): old entries shift right and newest 100*chunk60[si]/sum(chunk60[1..7]+1) at slot offset 0",
    62: "5 dwords (3B2D:E718..E728) per-category event/time coefficients used in ovl27_3029D formulas and fn_02052/ovl27_30C02 thresholds; observed equal per save",
    63: "mirror chunk of chunk10 word0 (FF97 -> 5EC2, copy)",
    64: "mirror chunk of chunk10 word1 (FF99 -> 05A0, copy)",
    65: "mirror chunk of chunk10 word2 (FF9B -> 5EC7, copy)",
    66: "mirror chunk of chunk10 word3 (FF9D -> 5EC4, copy)",
    67: "mirror chunk of chunk10 word4 (FF9F -> B6E1, copy)",
    68: "mirror chunk of chunk10 word5 (FFA1 -> BF06, copy)",
    69: "mirror chunk of chunk10 word6 (FFA3 -> F4E9, copy)",
    70: "mirror chunk of chunk10 word10 (FFAB -> ECE3, copy)",
    71: "mirror chunk of chunk10 word11 (FFAD -> ECE5, value<<4)",
    72: "mirror chunk of chunk10 word12 (FFAF -> ECE7, copy)",
    73: "mirror chunk of chunk10 word13 (FFB1 -> FD01, value+1)",
    74: "mirror chunk of chunk10 word14 (FFB3 -> FCEB, copy)",
    75: "mirror chunk of chunk10 word16 (FFB5 -> FD1E, copy)",
    76: "mirror chunk of chunk10 word17 (FFB7 -> ECE1, signed trunc toward zero /4)",
    77: "mirror chunk of chunk10 word19 (FFBF -> FCF3, copy)",
    78: "mirror chunk of chunk10 word20 (FFC1 -> 05A6, copy)",
    79: "mirror chunk of chunk10 word22 (FFC3 -> FCF1, 8 - signed trunc toward zero /2)",
    80: "mirror chunk of chunk10 word23 (FFC5 -> FCEF, 8 - signed trunc toward zero /2)",
    81: "mirror chunk of chunk10 word24 (FFC7 -> FCED, 8 - signed trunc toward zero /2)",
    82: "derived 5-word mirror = 2 * chunk 10 words 30..34 (3B2D:EC6D..EC77)",
    83: "derived 5-word per-mille mirror of chunk 10 words 35..39 (3B2D:EC61..EC6B, 1000*w/sum)",
    84: "word (3B2D:E72E) scenario/civilization event-state counter initialized 0x400 by ovl27_3015C; cyclic formula updates it; compared <300 in fn_02052",
    85: "word (3B2D:E714) scenario/civilization event-state counter initialized 4 by ovl27_3015C; formula from population totals; compared >8 in fn_02052",
    86: "word (3B2D:EC4B) scenario/civilization event-state counter initialized 16; updated as trunc(chunk87/16)+1; used as random threshold in ovl27_30C02",
    87: "word (3B2D:E72C) scenario/civilization event-state counter initialized 0x200; updated by ovl27_3029D formula; compared >=90 in fn_02052",
    88: "word (3B2D:E716) scenario/civilization scalar initialized/computed as min(8, formula) in ovl27_3029D; compared in status panels/fn_02052",
    89: "word (3B2D:EC49) map color/tile base index initialized by ovl27_3015C as arg*16+0x16F; read by MAP.OVL fn_05CA7/fn_06022",
    90: "scenario ID word (5169:0CF4): observed Random/long=4, Aquarium=5, Stag=6, Earth Cambrian=7, Earth Modern=8, Mars=9, Venus=10, Daisy=11",
    91: "random-world selection flag (5169:0CF6): copied from new-planet UI choice in fn_0BEF5; observed 1 Random/long, 0 built-in scenarios; checked fn_05603",
    92: "word (3B2D:FF26) scenario clock sub-digit 0..9 incremented by fn_03D96; wrap 9->0 carries +1 into chunk93; reset 0 by fn_03D4C",
    93: "dword (5169:0CF8) scenario clock fractional accumulator: reset from scenario arg2 by fn_03D4C; delta added and rollover 1,000,000 carries into chunk94",
    94: "dword (5169:0CFC) scenario clock whole-age/time counter: reset from scenario arg1 by fn_03D4C; >10000 triggers 'Planet dead of old age'; incremented on chunk93 rollover",
    95: "dword (5169:0D00) OMEGA energy spent/accumulated counter reset 0 on scenario start; ovl26_2E626 adds cost and rejects when exceeding chunk96",
    96: "dword (5169:0D04) OMEGA energy budget/cap: initialized 0xFFFF/0x1388(5000)/0x7D0(2000) by fn_0BEF5 branch; checked by energy spend/regenerate code",
    97: "byte (5169:0D08) special-planet/event flag cleared by setup/load/fn_02311; observed 1 only Mars/Venus; read in fn_1563D branch; exact meaning open",
    98: "word (4B2D:1F2B) history sample count/window: reset 31 by fn_0D9A2, decremented when history row 10 is sampled, also below 0; signed, at most 31, bounds graph plotting",
    99: "18x32 word history sample buffer (3B2D:E731, 64-byte row stride): fn_0D9A2 shifts row left and appends scaled sample clamped 0..0xEF; 1D34 maps 15 categories to rows",
}


def _s16(v: int) -> int:
    v &= 0xFFFF
    return v - 0x10000 if v & 0x8000 else v


def _trunc_div(v: int, d: int) -> int:
    """Signed integer division truncating toward zero (x86 cwd/sub/sar)."""
    return v // d if v >= 0 else -((-v) // d)


def _apply_param_mirror_transform(v: int, transform: str) -> int:
    if transform == "copy":
        return v & 0xFFFF
    if transform == "shl4":
        return (v << 4) & 0xFFFF
    if transform == "plus1":
        return (v + 1) & 0xFFFF
    if transform == "div4":
        return _trunc_div(_s16(v), 4) & 0xFFFF
    if transform == "sub8_half":
        return (8 - _trunc_div(_s16(v), 2)) & 0xFFFF
    raise ValueError(f"unknown param mirror transform {transform!r}")


def check_layout_contract() -> list[str]:
    """Validate grid/layer/state geometry constants against CHUNKS."""
    errors: list[str] = []
    by_id = {c["id"]: c for c in _layout(list(CHUNKS))}
    pg = PRIMARY_GRID
    c = by_id.get(pg["chunk"])
    if (c is None or c["seg"] != 0x3B2D or c["off"] != 0x06BD
            or c["count"] != pg["count"] or c["elem_size"] != pg["elem_size"]
            or c["count"] != pg["width"] * pg["height"]):
        errors.append("PRIMARY_GRID does not match CHUNKS[1] geometry")
    bg = CELL_BYTE_GRID
    c = by_id.get(bg["chunk"])
    if (c is None or c["seg"] != 0x3B2D or c["off"] != 0xBF08
            or c["count"] != bg["count"] or c["elem_size"] != bg["elem_size"]
            or c["count"] != bg["width"] * bg["height"]):
        errors.append("CELL_BYTE_GRID does not match CHUNKS[2] geometry")
    cg = COARSE_GRID
    for cid in COARSE_GRID_CHUNKS:
        c = by_id.get(cid)
        if (c is None or c["seg"] != 0x3B2D or c["elem_size"] != cg["elem_size"]
                or c["count"] != cg["count"]
                or c["count"] != cg["width"] * cg["height"]):
            errors.append(f"coarse grid chunk {cid} does not match COARSE_GRID geometry")
    if set(MAP_LAYER_CHUNKS.values()) - set(COARSE_GRID_CHUNKS):
        errors.append("MAP_LAYER_CHUNKS references a non-coarse chunk")
    if set(MAP_LAYER_CHUNKS) != {1, 2, 3, 4, 5, 6}:
        errors.append("MAP_LAYER_CHUNKS keys must be D16 modes 1..6")
    if by_id[PRNG_STATE["chunk"]]["off"] != PRNG_STATE["offset"] or by_id[PRNG_STATE["chunk"]]["seg"] != PRNG_STATE["segment"]:
        errors.append("PRNG_STATE does not match chunk 11")
    if by_id[SEA_LEVEL_WORD["chunk"]]["off"] != SEA_LEVEL_WORD["offset"] or by_id[SEA_LEVEL_WORD["chunk"]]["seg"] != SEA_LEVEL_WORD["segment"]:
        errors.append("SEA_LEVEL_WORD does not match chunk 39")
    if by_id[POPULATION_COUNTER["chunk"]]["off"] != POPULATION_COUNTER["offset"] or by_id[POPULATION_COUNTER["chunk"]]["size"] != POPULATION_COUNTER["size"]:
        errors.append("POPULATION_COUNTER does not match chunk 54")
    if by_id[BIOMASS_COUNTER["chunk"]]["off"] != BIOMASS_COUNTER["offset"] or by_id[BIOMASS_COUNTER["chunk"]]["size"] != BIOMASS_COUNTER["size"]:
        errors.append("BIOMASS_COUNTER does not match chunk 56")

    single_chunk_consts = (
        ("SEA_LEVEL_BASE_WORD", SEA_LEVEL_BASE_WORD),
        ("SEA_LEVEL_OFFSET_WORD", SEA_LEVEL_OFFSET_WORD),
        ("SEA_MEAN_ELEVATION_WORD", SEA_MEAN_ELEVATION_WORD),
        ("DISPLAYED_SEA_LEVEL_WORD", DISPLAYED_SEA_LEVEL_WORD),
        ("TERRAIN_DIRTY_FLAG", TERRAIN_DIRTY_FLAG),
        ("LAND_CELL_COUNT", LAND_CELL_COUNT),
        ("FOSSILS_COUNTER", FOSSILS_COUNTER),
        ("ATOMIC_FUEL_COUNTER", ATOMIC_FUEL_COUNTER),
        ("FOOD_COUNTER", FOOD_COUNTER),
        ("SCENARIO_ID_WORD", SCENARIO_ID_WORD),
        ("RANDOM_WORLD_FLAG", RANDOM_WORLD_FLAG),
        ("SCENARIO_TIME_DIGIT", SCENARIO_TIME_DIGIT),
        ("SCENARIO_TIME_FRACTION", SCENARIO_TIME_FRACTION),
        ("SCENARIO_TIME_AGE", SCENARIO_TIME_AGE),
        ("OMEGA_ENERGY_USED", OMEGA_ENERGY_USED),
        ("OMEGA_ENERGY_BUDGET", OMEGA_ENERGY_BUDGET),
        ("HISTORY_SAMPLE_COUNT", HISTORY_SAMPLE_COUNT),
        ("HISTORY_SAMPLE_BUFFER", HISTORY_SAMPLE_BUFFER),
    )
    for label, spec in single_chunk_consts:
        c = by_id.get(spec["chunk"])
        if c is None or c["seg"] != spec["segment"] or c["off"] != spec["offset"]:
            errors.append(f"{label} does not match CHUNKS[{spec['chunk']}] source")
        elif "size" in spec and c["size"] != spec["size"]:
            errors.append(f"{label} size does not match CHUNKS[{spec['chunk']}]")
    if (len(PARAM_MIRROR_SPECS) != 19
            or set(PARAM_MIRROR_SPECS) != set(range(63, 82))
            or 82 in PARAM_MIRROR_SPECS or 83 in PARAM_MIRROR_SPECS):
        errors.append("PARAM_MIRROR_SPECS must map chunks 63..81")
    seen_sources: set[int] = set()
    for cid, (src_word, transform) in PARAM_MIRROR_SPECS.items():
        c = by_id.get(cid)
        if c is None or c["count"] != 1 or c["elem_size"] != 2:
            errors.append(f"PARAM_MIRROR_SPECS chunk {cid} is not a single word")
        if not (0 <= src_word < 40):
            errors.append(f"PARAM_MIRROR_SPECS word index {src_word} out of chunk 10 range")
        if src_word in seen_sources:
            errors.append(f"PARAM_MIRROR_SPECS duplicate source word {src_word}")
        seen_sources.add(src_word)
        if transform not in {"copy", "shl4", "plus1", "div4", "sub8_half"}:
            errors.append(f"PARAM_MIRROR_SPECS unknown transform {transform!r}")
    hb = by_id.get(HISTORY_SAMPLE_BUFFER["chunk"])
    if (hb is None or hb["count"] != HISTORY_SAMPLE_ROWS * HISTORY_SAMPLE_WORDS
            or hb["elem_size"] != 2
            or HISTORY_SAMPLE_BUFFER["offset"] != hb["off"]
            or HISTORY_SAMPLE_BUFFER["segment"] != hb["seg"]):
        errors.append("HISTORY_SAMPLE_BUFFER does not match 18x32 word chunk 99")
    if len(HISTORY_CATEGORY_ROWS_VALUE) != len(HISTORY_CATEGORY_NAMES):
        errors.append("HISTORY_CATEGORY_ROWS_VALUE and HISTORY_CATEGORY_NAMES length mismatch")
    if (len(HISTORY_CATEGORY_ROWS_VALUE) != 15
            or sorted(HISTORY_CATEGORY_ROWS_VALUE) != [1, 2, 3, 4, 6, 7, 9, 10, 11, 12, 13, 14, 15, 16, 17]):
        errors.append("HISTORY_CATEGORY_ROWS_VALUE must map 15 categories into rows 1..17")
    if HISTORY_CATEGORY_ROWS["count"] != len(HISTORY_CATEGORY_ROWS_VALUE):
        errors.append("HISTORY_CATEGORY_ROWS count mismatch")
    return errors


def check_derived_relations(data: bytes, layout: list[dict]) -> list[dict]:
    """Check verified derived-mirror and constraint relations between chunks.

    Returns a list of {name, ok, expected, actual} entries.  These are
    warnings rather than hard failures because a save captured mid-update or
    an external edit could legitimately break a relation; the game recomputes
    derivations such as fn_159B9 mirrors on load.
    """
    by_id = {c["id"]: c for c in layout}
    out: list[dict] = []
    required = {10, 27, 31, 38, 39, 40, 55, 63, 81, 82, 83}
    if not required <= set(by_id):
        return out
    total = sum(c["size"] for c in layout)
    if len(data) < total:
        return out

    def words(cid: int) -> tuple[int, ...]:
        c = by_id[cid]
        start = c["file_offset"]
        size = c["size"]
        blob = data[start:start + size]
        if c["elem_size"] == 1:
            return tuple(blob)
        if c["elem_size"] == 2:
            return tuple(int.from_bytes(blob[i:i + 2], "little")
                         for i in range(0, size - (size % 2), 2))
        return tuple(int.from_bytes(blob[i:i + 4], "little")
                     for i in range(0, size - (size % 4), 4))

    w10 = words(10)
    if len(w10) >= 40:
        exp82 = tuple((2 * w10[30 + i]) & 0xFFFF for i in range(5))
        act82 = words(82)
        out.append({
            "name": "chunk82 == 2*chunk10_words30..34",
            "ok": act82 == exp82,
            "expected": list(exp82),
            "actual": list(act82),
        })
        weights = w10[35:40]
        s = sum(weights)
        exp83 = tuple((1000 * w // s) & 0xFFFF for w in weights) if s else (0,) * 5
        act83 = words(83)
        out.append({
            "name": "chunk83 == permille(chunk10_words35..39)",
            "ok": act83 == exp83,
            "expected": list(exp83),
            "actual": list(act83),
        })
        for cid in sorted(PARAM_MIRROR_SPECS):
            src_word, transform = PARAM_MIRROR_SPECS[cid]
            exp = _apply_param_mirror_transform(w10[src_word], transform)
            act = words(cid)[0]
            out.append({
                "name": f"chunk{cid} == fn_159B9(chunk10_word{src_word}, {transform})",
                "ok": act == exp,
                "expected": exp,
                "actual": act,
            })

    # Sea-level threshold derivation and displayed-threshold copy.
    w38 = _s16(words(38)[0])
    w31 = _s16(words(31)[0])
    w27 = _s16(words(27)[0])
    exp39 = max(SEA_LEVEL_MIN, min(SEA_LEVEL_MAX, w38 + w31 + w27))
    act39 = words(39)[0]
    out.append({
        "name": "chunk39 == clamp(chunk38 + chunk31 + chunk27, 0, 31)",
        "ok": act39 == exp39,
        "expected": exp39,
        "actual": act39,
    })
    act40 = words(40)[0]
    out.append({
        "name": "chunk40 in (chunk39, 0xFFFF)",
        "ok": act40 in (act39, DISPLAYED_SEA_LEVEL_SENTINEL),
        "expected": [act39, DISPLAYED_SEA_LEVEL_SENTINEL],
        "actual": [act40],
    })
    land = words(55)[0]
    out.append({
        "name": "chunk55 (land-cell count) in 0..8192",
        "ok": 0 <= land <= 8192,
        "expected": [0, 8192],
        "actual": [land],
    })
    # Starts at 31 and keeps falling after 31 samples, so it can be negative.
    hist_count = _s16(words(98)[0]) if 98 in by_id else None
    if hist_count is not None:
        out.append({
            "name": "chunk98 (signed history sample count) at most 31",
            "ok": hist_count <= 31,
            "expected": [-0x8000, 31],
            "actual": [hist_count],
        })
    return out


def history_samples(data: bytes) -> dict[str, list[int]]:
    """Recorded graph samples of a save by category, oldest first (0..239).

    Follows the native graph: indexes 1..31 above the signed chunk 98 count."""
    by_id = {c["id"]: c["file_offset"] for c in _layout(list(CHUNKS))}
    first = max(_s16(_u16le(data, by_id[HISTORY_SAMPLE_COUNT["chunk"]])) + 1, 1)
    base = by_id[HISTORY_SAMPLE_BUFFER["chunk"]]
    return {name: [_u16le(data, base + 2 * (row * HISTORY_SAMPLE_WORDS + i))
                   for i in range(first, HISTORY_SAMPLE_WORDS)]
            for name, row in zip(HISTORY_CATEGORY_NAMES, HISTORY_CATEGORY_ROWS_VALUE)}


def _u16le(buf: bytes | bytearray, off: int) -> int:
    return int.from_bytes(buf[off:off + 2], "little")


def parse_exe_table(exe_path: Path) -> tuple[list[tuple[int, int, int, int]], bytes]:
    """Read the chunk table and 128-byte header template from SIMEARTH.EXE."""
    raw = exe_path.read_bytes()
    if len(raw) < 0x1C or raw[:2] != b"MZ":
        raise ValueError("not an MZ executable")
    hdr_para = _u16le(raw, 8)
    img_off = hdr_para * 16
    if img_off >= len(raw):
        raise ValueError("bad MZ header_paragraphs")
    img = raw[img_off:]
    header_lin = DGROUP_LIN + HEADER_DGROUP_OFF
    if header_lin + HEADER_SIZE > len(img):
        raise ValueError("image too short for save header template")
    header = img[header_lin:header_lin + HEADER_SIZE]
    table: list[tuple[int, int, int, int]] = []
    for idx in range(200):
        lin = DGROUP_LIN + TABLE_DGROUP_OFF + idx * 8
        if lin + 8 > len(img):
            raise ValueError("image too short for chunk table")
        seg = _u16le(img, lin + 2)
        off = _u16le(img, lin)
        count = _u16le(img, lin + 4)
        elem = _u16le(img, lin + 6)
        if count == 0:
            break
        table.append((seg, off, count, elem))
    else:
        raise ValueError("chunk table has no terminator")
    return table, header


def _layout(chunks: list[tuple[int, int, int, int]]) -> list[dict]:
    out = []
    pos = 0
    for idx, (seg, off, count, elem) in enumerate(chunks):
        size = count * elem
        out.append({
            "id": idx,
            "seg": seg,
            "off": off,
            "source": f"{seg:04X}:{off:04X}",
            "linear": seg * 16 + off,
            "count": count,
            "elem_size": elem,
            "size": size,
            "file_offset": pos,
        })
        pos += size
    return out


def validate_save(data: bytes, *, exe_path: Path | None = None,
                  exe_table: list[tuple[int, int, int, int]] | None = None,
                  exe_header: bytes | None = None) -> dict:
    errors: list[str] = []
    warnings: list[str] = []
    table = list(CHUNKS)
    if exe_path is not None and exe_table is None:
        exe_table, exe_header = parse_exe_table(exe_path)
    if exe_table is not None:
        if list(exe_table) != table:
            errors.append("embedded chunk table differs from SIMEARTH.EXE DGROUP:6BDC table")
        else:
            warnings.append("chunk table cross-checked against SIMEARTH.EXE: identical (100 records)")
    layout = _layout(table)
    total = sum(c["size"] for c in layout)
    if total != EXPECTED_SIZE:
        errors.append(f"internal table total {total} != expected {EXPECTED_SIZE}")
    if len(data) != total:
        errors.append(f"file size {len(data)} != expected {total}")
        if len(data) < total:
            errors.append(f"save is truncated by {total - len(data)} bytes")
        else:
            warnings.append(f"save has {len(data) - total} trailing byte(s); loader reads only the first {total}")
    header = data[:min(len(data), HEADER_SIZE)]
    header_info: dict = {}
    if len(header) < HEADER_SIZE:
        errors.append("file shorter than 128-byte header")
    else:
        if header[0] != 0x00:
            warnings.append(f"header byte 0 is 0x{header[0]:02X} (template has 0x00)")
        if header[1] != 0x0D:
            warnings.append(f"header byte 1 is 0x{header[1]:02X} (template has 0x0D)")
        name_raw = bytes(header[HEADER_NAME_OFF:HEADER_NAME_OFF + HEADER_NAME_LEN])
        nul = name_raw.find(b"\0")
        if nul < 0:
            errors.append("planet name field (0x02..0x17) is not NUL-terminated")
            name = name_raw.decode("ascii", "replace")
        else:
            name = name_raw[:nul].decode("ascii", "replace")
        if header[HEADER_SIGNATURE_OFF:HEADER_SIGNATURE_OFF + len(HEADER_SIGNATURE)] != HEADER_SIGNATURE:
            errors.append("missing fixed 0x41..0x48 signature 'CITYMCRP'")
        if header[0x49] != 1:
            warnings.append(f"header byte 0x49 is 0x{header[0x49]:02X} (template has 0x01)")
        reserved = bytes(header[0x18:0x40])
        if any(reserved):
            warnings.append("header bytes 0x18..0x3F are normally zero in the template/observed saves")
        tail_static = bytes(header[0x4A:0x80])
        if exe_header is not None and len(exe_header) >= HEADER_SIZE:
            template_diff = [i for i in range(HEADER_SIZE)
                             if not (HEADER_NAME_OFF <= i < HEADER_NAME_OFF + HEADER_NAME_LEN)
                             and header[i] != exe_header[i]]
            if template_diff:
                warnings.append("header bytes differ from SIMEARTH.EXE template outside name field at: " +
                                ", ".join(f"0x{i:02X}" for i in template_diff[:16]))
            else:
                warnings.append("header bytes outside planet-name field match SIMEARTH.EXE template")
        else:
            # Without the EXE, check known static bytes from the template.
            expected_tail = bytes.fromhex(
                "000000000000008800000069f0000000009fe5e4009ff269"
                "000000000000000000000000000000000000000000000000000000000000"
            )
            if tail_static != expected_tail:
                warnings.append("header bytes 0x4A..0x7F differ from the known template bytes")
        header_info = {
            "bytes0_1": [header[0], header[1]],
            "planet_name": name,
            "planet_name_raw_hex": name_raw.hex(),
            "signature": header[HEADER_SIGNATURE_OFF:HEADER_SIGNATURE_OFF + 8].decode("latin-1"),
            "byte_0x49": header[0x49],
            "reserved_0x18_0x40_all_zero": not any(reserved),
            "hex": bytes(header).hex(),
        }
    chunks_info = []
    for c in layout:
        start = c["file_offset"]
        end = start + c["size"]
        blob = data[start:end] if end <= len(data) else b""
        chunks_info.append({
            **c,
            "role": CHUNK_ROLES.get(c["id"]),
            "nonzero_bytes": sum(1 for b in blob if b),
            "first_hex": blob[:min(16, len(blob))].hex(),
        })
    relations = check_derived_relations(data, layout)
    for rel in relations:
        if not rel["ok"]:
            warnings.append(
                f"derived state relation mismatch: {rel['name']} "
                f"(expected {rel['expected']}, got {rel['actual']})"
            )
    return {
        "ok": not errors,
        "errors": errors,
        "warnings": warnings,
        "size": len(data),
        "expected_size": total,
        "header": header_info,
        "chunks": chunks_info,
        "derived_relations": relations,
    }


def _pcx_colors(decoded: bytes, planes: int, bpl: int, h: int, w: int) -> list[int]:
    colors: set[int] = set()
    for y in range(h):
        base = y * planes * bpl
        for x in range(w):
            bit = 1 << (7 - (x & 7))
            byte = x >> 3
            idx = 0
            for p in range(planes):
                if decoded[base + p * bpl + byte] & bit:
                    idx |= 1 << p
            colors.add(idx)
    return sorted(colors)


def validate_pcx(data: bytes, name: str = "") -> dict:
    errors: list[str] = []
    warnings: list[str] = []
    info: dict = {"name": name, "ok": False, "errors": errors, "warnings": warnings}
    if len(data) < 128:
        errors.append("file shorter than 128-byte PCX header")
        return info
    if data[0] != 0x0A:
        errors.append(f"PCX manufacturer byte is 0x{data[0]:02X}, expected 0x0A")
    if data[1] != 5:
        warnings.append(f"PCX version byte is {data[1]} (observed SimEarth files use 5)")
    if data[2] != 1:
        errors.append(f"PCX encoding byte is {data[2]}, expected 1 (RLE)")
    if data[3] != 1:
        errors.append(f"PCX bits-per-pixel is {data[3]}, expected 1")
    xmin, ymin, xmax, ymax = (_u16le(data, 4), _u16le(data, 6), _u16le(data, 8), _u16le(data, 10))
    hres, vres = _u16le(data, 12), _u16le(data, 14)
    planes = data[65]
    bpl = _u16le(data, 66)
    palinfo = _u16le(data, 68)
    w = xmax - xmin + 1
    h = ymax - ymin + 1
    if planes != 4:
        errors.append(f"PCX planes={planes}, expected 4")
    if bpl < (w + 7) // 8:
        errors.append(f"PCX bytes-per-line {bpl} too small for width {w}")
    expected = planes * bpl * h
    out = bytearray()
    pos = 128
    truncated_run = False
    while pos < len(data) and len(out) < expected:
        b = data[pos]
        pos += 1
        if b >= 0xC0:
            run = b & 0x3F
            if pos >= len(data):
                truncated_run = True
                break
            out.extend(bytes((data[pos],)) * run)
            pos += 1
        else:
            out.append(b)
    complete = (not truncated_run) and len(out) == expected and pos == len(data)
    if len(out) != expected:
        errors.append(f"PCX RLE decoded {len(out)} bytes, expected {expected}")
    if pos != len(data):
        warnings.append(f"PCX RLE ended at byte {pos} of {len(data)}")
    colors: list[int] = []
    if complete:
        colors = _pcx_colors(bytes(out), planes, bpl, h, w)
    palette = [list(data[16 + i * 3:19 + i * 3]) for i in range(16)]
    rel = Path(name).name if name else ""
    m = re.fullmatch(r"snap([1-9][0-9]?)([a-d])?\.pcx", rel, re.IGNORECASE)
    name_ok = bool(m)
    if rel and not name_ok:
        warnings.append(f"filename {rel!r} does not match snapN.pcx / snapNa..d.pcx naming")
    if m and m.group(2):
        expected_origin = {"a": (0, 0), "b": (512, 0), "c": (0, 256), "d": (512, 256)}[m.group(2).lower()]
        if w == 512 and h == 256 and (xmin, ymin) != expected_origin:
            warnings.append(f"quadrant {m.group(2)} origin is ({xmin},{ymin}), expected {expected_origin} for 512x256 split")
    if palinfo != 0:
        warnings.append(f"PCX palette_info field is {palinfo} (observed SimEarth files use 0)")
    info.update({
        "version": data[1], "encoding": data[2], "bpp": data[3],
        "xmin": xmin, "ymin": ymin, "xmax": xmax, "ymax": ymax,
        "width": w, "height": h, "hres": hres, "vres": vres,
        "planes": planes, "bpl": bpl, "palette_info": palinfo,
        "palette_header_16": palette,
        "rle_complete": complete, "decoded_bytes": len(out), "expected_bytes": expected,
        "colors": colors, "used_color_count": len(colors),
        "size": len(data), "name_pattern_ok": name_ok,
    })
    info["ok"] = not errors
    return info


def _print_save_report(path: Path, result: dict, dump_chunks: list[int]) -> None:
    print(f"{path}: {result['size']} bytes (expected {result['expected_size']}) -> "
          f"{'OK' if result['ok'] else 'FAIL'}")
    for msg in result["errors"]:
        print(f"  ERROR: {msg}")
    for msg in result["warnings"]:
        print(f"  note: {msg}")
    hdr = result.get("header", {})
    if hdr:
        print(f"  header: name={hdr['planet_name']!r} signature={hdr['signature']!r} "
              f"bytes0_1={hdr['bytes0_1']} byte0x49=0x{hdr['byte_0x49']:02X}")
    chunks = result["chunks"]
    print(f"  chunks: {len(chunks)} table records "
          f"({sum(1 for c in chunks if c['size'] > 0)} non-empty, "
          f"{sum(1 for c in chunks if c['size'] == 0)} zero-length)")
    if dump_chunks:
        for idx in dump_chunks:
            if not (0 <= idx < len(chunks)):
                print(f"  chunk {idx}: out of range (0..{len(chunks) - 1})")
                continue
            c = chunks[idx]
            print(f"  chunk {idx}: file=0x{c['file_offset']:05X}..+{c['size']} "
                  f"source={c['source']} linear=0x{c['linear']:05X} "
                  f"{c['count']}x{c['elem_size']} nonzero={c['nonzero_bytes']} "
                  f"first={c['first_hex'] or '-'}")
            if c.get("role"):
                print(f"    role: {c['role']}")
    for rel in result.get("derived_relations", []):
        print(f"  derived relation: {rel['name']} -> {'OK' if rel['ok'] else 'MISMATCH'} "
              f"(expected={rel['expected']} actual={rel['actual']})")


def _print_fields() -> None:
    print("Verified chunk roles (unknown physical meanings explicitly marked):")
    for idx in sorted(CHUNK_ROLES):
        seg, off, count, elem = CHUNKS[idx]
        print(f"  {idx:3d}  {seg:04X}:{off:04X}  {count}x{elem}  "
              f"{CHUNK_ROLES[idx]}")
    print("Verified derived relations:")
    print("  chunk 82 == 2 * chunk10 words 30..34 (3B2D:FFD3..FFDB)")
    print("  chunk 83 == permille(chunk 10 words 35..39) (3B2D:FFDD..FFE5)")
    print("  chunks 63..81 == fn_159B9 transforms of chunk10 words: "
          + ", ".join(f"{cid}<-w{src}:{tr}" for cid, (src, tr) in sorted(PARAM_MIRROR_SPECS.items())))
    print(f"  chunk39 == {SEA_LEVEL_FORMULA}; chunk40 copy of chunk39 or 0xFFFF")
    print("  chunk55 land-cell count in 0..8192; chunk98 signed history count at most 31")
    print("Verified grid/layout contracts:")
    print(f"  primary grid: chunk 1 3B2D:06BD {PRIMARY_GRID['width']}x{PRIMARY_GRID['height']}"
          f" words, {PRIMARY_GRID['index']}")
    print(f"  byte grid:    chunk 2 3B2D:BF08 {CELL_BYTE_GRID['width']}x{CELL_BYTE_GRID['height']}"
          f" bytes, {CELL_BYTE_GRID['index']}")
    print(f"  coarse grids: chunks {COARSE_GRID_CHUNKS} 3B2D each {COARSE_GRID['width']}x{COARSE_GRID['height']}"
          f" bytes, {COARSE_GRID['index']}")
    print("  map-layer selector DGROUP:0D16 modes -> chunk: "
          + ", ".join(f"{k}->{v}" for k, v in sorted(MAP_LAYER_CHUNKS.items())))
    print("  sea-level inputs: base DGROUP:0ACC (chunk38), offset 3B2D:46BE (chunk31), "
          "mean elevation 3B2D:B6E4 (chunk27), result DGROUP:0ACE (chunk39), displayed DGROUP:0AD0 (chunk40)")
    print("  hide-ocean flag DGROUP:0D14; graph view index DGROUP:0D2C, titles DGROUP:19D6 x12")
    print("  PRNG state DGROUP:0AB4 x5 words (chunk 11); "
          "Population 3B2D:05E4 dword (chunk 54); BioMass 3B2D:05FC dword (chunk 56)")
    print("  land count 3B2D:05A2 dword (chunk 55); "
          "Fossils 05EC / Atomic fuel 05E8 / Food 05E0 dwords (chunks 51/52/53)")
    print("  scenario id DGROUP:0CF4 (chunk90), random-world flag DGROUP:0CF6 (chunk91); "
          "clock digit 3B2D:FF26 (chunk92), fraction DGROUP:0CF8 (chunk93), age DGROUP:0CFC (chunk94)")
    print("  OMEGA energy DGROUP:0D00 used (chunk95), DGROUP:0D04 budget (chunk96)")
    print(f"  history buffer chunk99 3B2D:E731 {HISTORY_SAMPLE_ROWS}x{HISTORY_SAMPLE_WORDS} words; "
          f"DGROUP:1D34 maps 15 categories -> rows {HISTORY_CATEGORY_ROWS_VALUE}; "
          "count chunk98 4B2D:1F2B")


def _print_pcx_report(result: dict) -> None:
    name = result.get("name") or "<memory>"
    if "width" not in result:
        print(f"{name}: FAIL")
    else:
        print(f"{name}: {result['size']} bytes -> {'OK' if result['ok'] else 'FAIL'}; "
              f"PCX v{result['version']} enc={result['encoding']} bpp={result['bpp']} "
              f"planes={result['planes']} bpl={result['bpl']} "
              f"{result['width']}x{result['height']} origin=({result['xmin']},{result['ymin']}) "
              f"complete={result['rle_complete']} colors={result['used_color_count']} "
              f"name_pattern_ok={result['name_pattern_ok']}")
    for msg in result.get("errors", []):
        print(f"  ERROR: {msg}")
    for msg in result.get("warnings", []):
        print(f"  note: {msg}")


def _strip_json_payload(result: dict) -> dict:
    out = dict(result)
    if "header" in out and isinstance(out["header"], dict):
        out["header"] = {k: v for k, v in out["header"].items() if k != "hex"}
    if "chunks" in out:
        out["chunks"] = [{k: v for k, v in c.items() if k != "first_hex"} for c in out["chunks"]]
    return out


def _selftest() -> int:
    layout = _layout(list(CHUNKS))
    total = sum(c["size"] for c in layout)
    assert total == EXPECTED_SIZE, (total, EXPECTED_SIZE)
    hdr = bytearray(HEADER_SIZE)
    hdr[0] = 0x00
    hdr[1] = 0x0D
    hdr[2:2 + len(b"Test World")] = b"Test World"
    hdr[HEADER_SIGNATURE_OFF:HEADER_SIGNATURE_OFF + len(HEADER_SIGNATURE)] = HEADER_SIGNATURE
    hdr[0x49] = 1
    hdr[0x51] = 0x88
    hdr[0x55] = 0x69
    hdr[0x56] = 0xF0
    hdr[0x5B] = 0x9F
    hdr[0x5C] = 0xE5
    hdr[0x5D] = 0xE4
    hdr[0x5F] = 0x9F
    hdr[0x60] = 0xF2
    hdr[0x61] = 0x69
    save = bytes(hdr) + bytes(total - HEADER_SIZE)
    ok = validate_save(save)
    assert ok["ok"] and ok["header"]["planet_name"] == "Test World", ok
    assert not validate_save(save[:-1])["ok"], "truncated save should fail"
    assert not validate_save(save + b"X")["ok"], "oversized save should fail"
    bad = bytearray(save)
    bad[HEADER_SIGNATURE_OFF] = ord("X")
    assert not validate_save(bytes(bad))["ok"], "bad signature should fail"
    bad = bytearray(save)
    bad[2:2 + HEADER_NAME_LEN] = b"A" * HEADER_NAME_LEN
    assert not validate_save(bytes(bad))["ok"], "unterminated name should fail"

    # Derived mirror relations: synthetic parameter block + derived chunks.
    rel_save = bytearray(save)
    by_id = {c["id"]: c for c in layout}

    # Graph history: Population is row 9; count 29 leaves indexes 30 and 31.
    hist = bytearray(save)
    c98, c99 = by_id[98]["file_offset"], by_id[99]["file_offset"]
    hist[c98:c98 + 2] = (29).to_bytes(2, "little")
    for i in range(32):
        hist[c99 + 2 * (9 * 32 + i)] = 100 + i
    assert history_samples(hist)["Population"] == [130, 131]
    assert history_samples(hist)["War"] == [0, 0]
    hist[c98:c98 + 2] = (0xFFFE).to_bytes(2, "little")
    assert history_samples(hist)["Population"] == list(range(101, 132))
    hist[c98:c98 + 2] = (31).to_bytes(2, "little")
    assert history_samples(hist)["Population"] == []
    # The count is signed: real saves have values such as -9 and -412.
    for count, good in ((31, True), (0, True), (-9, True), (-412, True),
                        (32, False), (239, False)):
        hist[c98:c98 + 2] = (count & 0xFFFF).to_bytes(2, "little")
        rel = [r for r in validate_save(bytes(hist))["derived_relations"]
               if r["name"].startswith("chunk98")]
        assert len(rel) == 1 and rel[0]["ok"] == good, (count, rel)
        assert rel[0]["actual"] == [count], rel
    c10 = by_id[10]["file_offset"]
    c82 = by_id[82]["file_offset"]
    c83 = by_id[83]["file_offset"]
    w10 = [0] * 40
    for i, v in enumerate((3, 2, 1, 0, 0)):
        w10[30 + i] = v
    for i in range(5):
        w10[35 + i] = 4
    # Nonzero signed transform inputs so div4/sub8_half negative/positive
    # behavior is exercised (including negative values).
    w10[0] = 9      # chunk63 copy
    w10[11] = 3     # chunk71 shl4 -> 48
    w10[13] = 0x7C6  # chunk73 plus1
    w10[17] = 0xFFFC  # -4 -> chunk76 div4 = -1 (0xFFFF)
    w10[22] = 8     # chunk79 8-trunc(8/2)=4
    w10[23] = 0xFFFE  # -2 -> chunk80 8-(-1)=9
    w10[24] = 5     # chunk81 8-trunc(5/2)=6
    for i, v in enumerate(w10):
        rel_save[c10 + 2 * i:c10 + 2 * i + 2] = v.to_bytes(2, "little")
    for cid, (src_word, transform) in PARAM_MIRROR_SPECS.items():
        v = _apply_param_mirror_transform(w10[src_word], transform)
        off = by_id[cid]["file_offset"]
        rel_save[off:off + 2] = v.to_bytes(2, "little")
    for i, v in enumerate((6, 4, 2, 0, 0)):
        rel_save[c82 + 2 * i:c82 + 2 * i + 2] = v.to_bytes(2, "little")
    for i in range(5):
        rel_save[c83 + 2 * i:c83 + 2 * i + 2] = (200).to_bytes(2, "little")
    # Sea-level relation: chunk38=8, chunk31=-1, chunk27=2 -> chunk39=9,
    # chunk40=9; chunk55/98 within bounds; fill history count 31.
    for cid, val in ((38, 8), (31, 0xFFFF), (27, 2), (39, 9), (40, 9), (98, 31)):
        off = by_id[cid]["file_offset"]
        rel_save[off:off + 2] = val.to_bytes(2, "little")
    land_off = by_id[55]["file_offset"]
    rel_save[land_off:land_off + 4] = (2251).to_bytes(4, "little")
    rel_ok = validate_save(bytes(rel_save))
    assert rel_ok["ok"], rel_ok
    bad_rel = [r for r in rel_ok["derived_relations"] if not r["ok"]]
    assert not bad_rel, bad_rel
    rel_bad = bytearray(rel_save)
    rel_bad[c82] ^= 0x01
    rel_res = validate_save(bytes(rel_bad))
    assert rel_res["ok"], rel_res
    assert not rel_res["derived_relations"][0]["ok"], rel_res["derived_relations"]
    assert any("derived state relation mismatch" in w for w in rel_res["warnings"])
    # Negative param-mirror and sea-level relation checks.
    mirror_bad = bytearray(rel_save)
    mirror_bad[by_id[76]["file_offset"] + 1] ^= 0x01
    mirror_res = validate_save(bytes(mirror_bad))
    assert mirror_res["ok"] and any(
        not r["ok"] and r["name"].startswith("chunk76 ")
        for r in mirror_res["derived_relations"])
    sea_bad = bytearray(rel_save)
    sea_off = by_id[39]["file_offset"]
    sea_bad[sea_off:sea_off + 2] = (10).to_bytes(2, "little")
    sea_res = validate_save(bytes(sea_bad))
    assert sea_res["ok"] and any(
        not r["ok"] and r["name"].startswith("chunk39 ")
        for r in sea_res["derived_relations"])
    disp_bad = bytearray(rel_save)
    disp_off = by_id[40]["file_offset"]
    disp_bad[disp_off:disp_off + 2] = (7).to_bytes(2, "little")
    disp_res = validate_save(bytes(disp_bad))
    assert disp_res["ok"] and any(
        not r["ok"] and r["name"].startswith("chunk40 ")
        for r in disp_res["derived_relations"])
    assert set(CHUNK_ROLES) == set(range(len(CHUNKS))), "CHUNK_ROLES must cover all chunks 0..99"
    layout_errors = check_layout_contract()
    assert not layout_errors, layout_errors
    # Negative selftest for layout contract drift.
    saved_primary = dict(PRIMARY_GRID)
    try:
        PRIMARY_GRID["width"] = 64
        assert check_layout_contract(), "layout drift not detected"
    finally:
        PRIMARY_GRID.clear()
        PRIMARY_GRID.update(saved_primary)
    saved_specs = dict(PARAM_MIRROR_SPECS)
    try:
        PARAM_MIRROR_SPECS[63] = (999, "copy")
        assert check_layout_contract(), "param mirror drift not detected"
    finally:
        PARAM_MIRROR_SPECS.clear()
        PARAM_MIRROR_SPECS.update(saved_specs)
    saved_rows = HISTORY_CATEGORY_ROWS_VALUE
    try:
        globals()["HISTORY_CATEGORY_ROWS_VALUE"] = saved_rows[:-1]
        assert check_layout_contract(), "history row drift not detected"
    finally:
        globals()["HISTORY_CATEGORY_ROWS_VALUE"] = saved_rows

    # Synthetic 512x256 1bpp 4-plane PCX, bpl=64, all zeros (2 x RLE run of 32).
    pcx_hdr = bytearray(128)
    pcx_hdr[0] = 0x0A
    pcx_hdr[1] = 5
    pcx_hdr[2] = 1
    pcx_hdr[3] = 1
    for off, val in ((4, 0), (6, 0), (8, 511), (10, 255), (12, 512), (14, 256)):
        pcx_hdr[off:off + 2] = val.to_bytes(2, "little")
    pcx_hdr[65] = 4
    pcx_hdr[66:68] = (64).to_bytes(2, "little")
    pcx_hdr[68:70] = (0).to_bytes(2, "little")
    run32 = bytes((0xC0 | 32, 0))
    rle = (run32 * 2 * 4) * 256
    pcx = bytes(pcx_hdr) + rle
    pres = validate_pcx(pcx, "snap1a.pcx")
    assert pres["ok"] and pres["rle_complete"] and pres["width"] == 512 and pres["height"] == 256, pres
    assert pres["colors"] == [0], pres["colors"]
    assert not validate_pcx(pcx[:-1], "snap1a.pcx")["ok"], "truncated PCX should fail"
    print(f"selftest ok: {len(CHUNKS)} table records, {total} bytes, save + PCX checks passed")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("save", nargs="?", help="SimEarth .pla save file to validate")
    ap.add_argument("--exe", type=Path, help="optional SIMEARTH.EXE to cross-check table/header template")
    ap.add_argument("--dump-chunk", type=int, action="append", default=[], metavar="ID",
                    help="dump metadata for chunk ID (repeatable)")
    ap.add_argument("--json", action="store_true", help="emit machine-readable JSON")
    ap.add_argument("--pcx", action="append", type=Path, default=[], metavar="FILE",
                    help="validate a SimEarth snapshot PCX file (repeatable)")
    ap.add_argument("--fields", action="store_true",
                    help="print verified chunk field roles and derived relations")
    ap.add_argument("--selftest", action="store_true", help="run game-free self-tests")
    args = ap.parse_args(argv)

    if args.selftest:
        return _selftest()
    if args.fields and not args.save and not args.pcx:
        _print_fields()
        return 0

    if not args.save and not args.pcx:
        ap.error("provide a .pla save path, --pcx FILE, --fields, or --selftest")

    rc = 0
    if args.save:
        try:
            data = Path(args.save).read_bytes()
            exe_table = exe_header = None
            if args.exe is not None:
                exe_table, exe_header = parse_exe_table(args.exe)
            result = validate_save(data, exe_path=args.exe, exe_table=exe_table, exe_header=exe_header)
        except (OSError, ValueError) as exc:
            print(f"error: {exc}", file=sys.stderr)
            return 2
        if not result["ok"]:
            rc = 1
        if args.json:
            print(json.dumps(_strip_json_payload(result), indent=2))
        else:
            _print_save_report(Path(args.save), result, args.dump_chunk)

    for pcx in args.pcx:
        try:
            data = pcx.read_bytes()
        except OSError as exc:
            print(f"error: {exc}", file=sys.stderr)
            return 2
        result = validate_pcx(data, str(pcx))
        if not result["ok"]:
            rc = 1
        if args.json:
            print(json.dumps(result, indent=2))
        else:
            _print_pcx_report(result)
    return rc


if __name__ == "__main__":
    raise SystemExit(main())
