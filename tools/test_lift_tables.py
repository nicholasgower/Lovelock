#!/usr/bin/env python3
"""Unit checks for tools/lift_simearth.py:jump_tables.

Run with the project tool Python (needs pcrecomp/decode16 on sys.path):
    py -3.14 tools/test_lift_tables.py
"""
from __future__ import annotations

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

import lift_simearth as ldr  # noqa: E402
from decode16 import Decoder  # noqa: E402


def main() -> int:
    base = 0x1000
    cs = base // 16
    code = bytearray()
    # cmp ax, 0x11 (range guard larger than the actual 3-entry table)
    code += bytes([0x3D, 0x11, 0x00])
    code += bytes([0xD1, 0xE0])          # shl ax, 1
    code += bytes([0x93])                # xchg bx, ax
    # jmp word cs:[bx+0x0B]; table starts immediately after this instruction
    jmp_off = len(code)
    code += bytes([0x2E, 0xFF, 0xA7, 0x0B, 0x00])
    table_off = len(code)
    assert table_off == 0x0B
    for target in (0x20, 0x24, 0x28):
        code += target.to_bytes(2, "little")
    code += bytes([0xFF, 0xFF])          # invalid sentinel stops table scan
    code += bytes([0x90]) * (0x20 - len(code))
    for target in (0x20, 0x24, 0x28):
        while len(code) < target:
            code.append(0x90)
        code.append(0xCB)                # retf at each arm

    insns = Decoder(bytes(code), base_offset=base).decode_all()
    offs = {x.offset for x in insns}
    tables = ldr.jump_tables(bytes(code), insns, cs, offs, data_base=base)
    jmp_ins = next(x for x in insns if x.mnemonic == "jmp" and x.address == jmp_off)
    arms = tables.get(jmp_ins.address)
    expect = [base + t for t in (0x20, 0x24, 0x28)]
    if arms != expect:
        print(f"FAIL: jump table arms {arms!r} != {expect!r}")
        return 1
    print(f"ok: {len(arms)} overlay switch arms discovered with data_base")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
