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

# Verified chunk roles (see docs/SAVE_FORMAT.md and docs/GUEST_ABI.md).
# Chunks not listed here are intentionally unclassified: only their source
# address/count/elem_size and any concrete-save observations are documented.
CHUNK_ROLES: dict[int, str] = {
    0: "128-byte header template: name at +0x02..+0x17, CITYMCRP signature at +0x41",
    1: "primary 128x64 per-cell word grid (8192 words; low 5 bits value, high-byte flags used by map/scenario code)",
    2: "128x64 per-cell byte grid (8192 bytes; cleared by scenario grid reset; read/written by map/tool helpers; exact semantics open)",
    3: "64x32 coarse byte layer at 3B2D:4EC2 (MAP.OVL D16 layer 5; initialized by scenario grid reset)",
    4: "64x32 coarse byte layer at 3B2D:DF08 (MAP.OVL D16 layer 4; derived from chunk 1 and sea-level word via ovl27_31C18)",
    5: "64x32 coarse byte layer at 3B2D:6EE1 (MAP.OVL D16 layer 6; low-nibble categories with high-nibble mask in renderer)",
    6: "64x32 coarse byte layer at 3B2D:B706 (cleared by scenario grid reset; read/written by map/tool helpers; exact semantics open)",
    7: "64x32 coarse byte layer at 3B2D:56C2 (MAP.OVL D16 layer 1; scenario grid reset fills latitude-like bands)",
    8: "64x32 coarse byte layer at 3B2D:46C2 (MAP.OVL D16 layer 2; scenario grid reset fills latitude-like bands)",
    9: "64x32 coarse byte layer at 3B2D:F4EB (MAP.OVL D16 layer 3; cleared by scenario grid reset)",
    10: "40-word planet parameter block (3B2D:FF97..FFE6); feeds fn_159B9 runtime mirrors",
    11: "5-word PRNG state (5169:0AB4..0ABD) mutated/read by random helper fn_06EA1",
    12: "byte (3B2D:5EC6) cleared to 0 by load reader and new-planet setup",
    23: "scenario selector word (5169:0ABE; Random World=1, Mars=6 observed; full enum unknown)",
    32: "zero-length table record (count=2, elem_size=0); occupies no file bytes",
    33: "status/UI helper word (5169:0AC8; read in fn_128C1 status panel path; exact semantics open)",
    35: "status/UI helper word (5169:0ACA; read in fn_128C1 status panel path; exact semantics open)",
    36: "16-word slot table (3B2D:0694) reset to 0..4 per slot by scenario reset; incremented by map tool helpers",
    37: "40-word grouped table (3B2D:0460) zeroed in 16x5 groups by scenario reset; exact semantics open",
    39: "sea-level threshold word (5169:0ACE) compared with chunk 1 height in terrain derive/render code",
    49: "6-dword slot array (3B2D:05C8) reset by scenario init; read as 32-bit values by fn_10DFC; exact meaning open",
    54: "32-bit Population counter (3B2D:05E4) printed by status panel fn_128C1",
    56: "32-bit BioMass counter (3B2D:05FC) printed by status panel fn_128C1",
    82: "derived 5-word mirror = 2 * chunk 10 words 30..34 (3B2D:EC6D..EC77)",
    83: "derived 5-word per-mille mirror of chunk 10 words 35..39 (3B2D:EC61..EC6B)",
    93: "dword at 5169:0CF8 written by scenario_state_init fn_03D4C from scenario arg",
    94: "dword at 5169:0CFC written by scenario_state_init fn_03D4C from scenario arg",
}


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
    return errors


def check_derived_relations(data: bytes, layout: list[dict]) -> list[dict]:
    """Check verified derived-mirror relations between body chunks.

    Returns a list of {name, ok, expected, actual} entries.  These are
    warnings rather than hard failures because a save captured mid-update or
    an external edit could legitimately break a relation; the game recomputes
    them on load via fn_159B9.
    """
    by_id = {c["id"]: c for c in layout}
    out: list[dict] = []
    if not (10 in by_id and 82 in by_id and 83 in by_id):
        return out
    total = sum(c["size"] for c in layout)
    if len(data) < total:
        return out

    def words(cid: int) -> tuple[int, ...]:
        c = by_id[cid]
        start = c["file_offset"]
        size = c["size"]
        blob = data[start:start + size]
        return tuple(int.from_bytes(blob[i:i + 2], "little")
                     for i in range(0, size - (size % 2), 2))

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
    return out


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
    print("Verified chunk roles (other chunks intentionally unclassified):")
    for idx in sorted(CHUNK_ROLES):
        seg, off, count, elem = CHUNKS[idx]
        print(f"  {idx:3d}  {seg:04X}:{off:04X}  {count}x{elem}  "
              f"{CHUNK_ROLES[idx]}")
    print("Verified derived relations:")
    print("  chunk 82 == 2 * chunk10 words 30..34 (3B2D:FFD3..FFDB)")
    print("  chunk 83 == permille(chunk 10 words 35..39) (3B2D:FFDD..FFE5)")
    print("Verified grid/layout contracts:")
    print(f"  primary grid: chunk 1 3B2D:06BD {PRIMARY_GRID['width']}x{PRIMARY_GRID['height']}"
          f" words, {PRIMARY_GRID['index']}")
    print(f"  byte grid:    chunk 2 3B2D:BF08 {CELL_BYTE_GRID['width']}x{CELL_BYTE_GRID['height']}"
          f" bytes, {CELL_BYTE_GRID['index']}")
    print(f"  coarse grids: chunks {COARSE_GRID_CHUNKS} 3B2D each {COARSE_GRID['width']}x{COARSE_GRID['height']}"
          f" bytes, {COARSE_GRID['index']}")
    print("  map-layer selector DGROUP:0D16 modes -> chunk: "
          + ", ".join(f"{k}->{v}" for k, v in sorted(MAP_LAYER_CHUNKS.items())))
    print("  sea-level word DGROUP:0ACE (chunk 39); hide-ocean flag DGROUP:0D14; "
          "graph view index DGROUP:0D2C, titles DGROUP:19D6 x12")
    print("  PRNG state DGROUP:0AB4 x5 words (chunk 11); "
          "Population 3B2D:05E4 dword (chunk 54); BioMass 3B2D:05FC dword (chunk 56)")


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
    c10 = by_id[10]["file_offset"]
    c82 = by_id[82]["file_offset"]
    c83 = by_id[83]["file_offset"]
    w10 = [0] * 40
    for i, v in enumerate((3, 2, 1, 0, 0)):
        w10[30 + i] = v
    for i in range(5):
        w10[35 + i] = 4
    for i, v in enumerate(w10):
        rel_save[c10 + 2 * i:c10 + 2 * i + 2] = v.to_bytes(2, "little")
    for i, v in enumerate((6, 4, 2, 0, 0)):
        rel_save[c82 + 2 * i:c82 + 2 * i + 2] = v.to_bytes(2, "little")
    for i in range(5):
        rel_save[c83 + 2 * i:c83 + 2 * i + 2] = (200).to_bytes(2, "little")
    rel_ok = validate_save(bytes(rel_save))
    assert rel_ok["ok"] and all(r["ok"] for r in rel_ok["derived_relations"]), rel_ok
    rel_bad = bytearray(rel_save)
    rel_bad[c82] ^= 0x01
    rel_res = validate_save(bytes(rel_bad))
    assert rel_res["ok"], rel_res
    assert not rel_res["derived_relations"][0]["ok"], rel_res["derived_relations"]
    assert any("derived state relation mismatch" in w for w in rel_res["warnings"])
    assert set(CHUNK_ROLES) <= set(range(len(CHUNKS))), "CHUNK_ROLES id out of range"
    assert set(CHUNK_ROLES) >= {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 23,
                                32, 36, 37, 39, 49, 54, 56, 82, 83, 93, 94}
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
