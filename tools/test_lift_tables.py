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
    test_smc_sites()
    test_tail_jump_rewrites()
    return 0


def test_smc_sites() -> None:
    """Self-modifying code discovery/emission (game-free synthetic image)."""
    base = 0x1000
    code = bytearray(0x60)
    # writer at 0x1000: mov word cs:[0x20/0x30/0x40], ax; ret
    writer = bytes([
        0x2E, 0xA3, 0x20, 0x00,
        0x2E, 0xA3, 0x30, 0x00,
        0x2E, 0xA3, 0x40, 0x00,
        0xC3,
    ])
    code[0:len(writer)] = writer
    # supported 2-byte ALU sites: and al,al / and bh,bh
    code[0x20:0x23] = bytes([0x22, 0xC0, 0xC3])
    code[0x30:0x33] = bytes([0x22, 0xFF, 0xC3])
    # unsupported site: add [bx+si], al
    code[0x40:0x43] = bytes([0x00, 0x00, 0xC3])
    # data bytes that look like code but are not an entry
    code[0x50:0x52] = bytes([0x22, 0xC0])

    cs = base // 16
    entries = {
        base + 0x00: ldr.Entry(base + 0x00, base + len(writer), "test", "writer", cs),
        base + 0x20: ldr.Entry(base + 0x20, base + 0x23, "test", "and_al", cs),
        base + 0x30: ldr.Entry(base + 0x30, base + 0x33, "test", "and_bh", cs),
        base + 0x40: ldr.Entry(base + 0x40, base + 0x43, "test", "bad", cs),
    }
    sites = ldr.find_smc_sites(entries, bytes(code), base)
    expect = {
        base + 0x20: (cs, 0x20),
        base + 0x30: (cs, 0x30),
    }
    if sites != expect:
        raise AssertionError(f"SMC sites {sites!r} != {expect!r}")

    insns = ldr.decode_func(bytes(code), base, base + 0x20, base + 0x23)
    lifter = ldr.SmcLifter(hdr_size=0, smc_sites=sites)
    body = lifter.lift_function("smc_fn", insns, base + 0x20, is_far=False)
    needle = f"recomp_smc_exec8(cpu, 0x{cs:04X}, 0x0020);"
    if needle not in body:
        raise AssertionError(f"missing SMC dispatch {needle!r} in:\n{body}")
    print(f"ok: {len(sites)} SMC sites discovered/emitted (unsupported ignored)")


def test_tail_jump_rewrites() -> None:
    """Tail jumps must use the host trampoline instead of relying on the C
    compiler to eliminate mutual sibling calls; direct calls must drain it."""
    lifter = ldr.SmcLifter(hdr_size=0, known_funcs={0x2000: "fn_target"})
    tail = lifter._tail_jump(0x2000)
    if tail != "recomp_tail_set(cpu, fn_target); return;":
        raise AssertionError(f"unexpected known tail jump: {tail!r}")
    dyn = lifter._tail_jump(0x12345)
    if dyn != "recomp_tail_set_dispatch(cpu, 0x1234, 0x5); return;":
        raise AssertionError(f"unexpected dynamic tail jump: {dyn!r}")
    lines = []
    lifter.output = lines
    lifter._emit("fn_target(cpu);", "call")
    lifter._emit("fn_target(cpu); return; /* far-jmp 2000:0000 */", "jmp far")
    if not lines[0].strip().startswith(
            "fn_target(cpu); recomp_tail_drain(cpu);"):
        raise AssertionError(f"direct call not drained: {lines[0]!r}")
    if "recomp_tail_set(cpu, fn_target); return;" not in lines[1]:
        raise AssertionError(f"far-jmp tail not trampolined: {lines[1]!r}")
    print("ok: tail jumps use trampoline and direct calls drain it")


if __name__ == "__main__":
    raise SystemExit(main())
