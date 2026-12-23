#!/usr/bin/env python3
"""Lift the DOS release of SimEarth (SIMEARTH.EXE + *.OVL) to C with pcrecomp.

Run from anywhere with the Python that has capstone (py -3.14):

    py -3.14 tools/lift_simearth.py [--game-dir DIR] [--out DIR]

The output goes to src/recomp/gen/ (gitignored):
  recomp_all.h        declarations + SEG_<XXXX> constants
  recomp_symbols.h    validated catalog constants + symbol lookup API
  recomp_symbols.c    symbol/module metadata tables + lookup helpers
  recomp_*.c          lifted function bodies (chunked)
  recomp_dispatch.c   resident + overlay dispatch tables and miss logger

The curated catalog analysis/semantic_symbols.toml is validated against the
lift and emitted as generated symbol metadata under src/recomp/gen/
(recomp_symbols.h/.c); generated output stays deterministic and gitignored.

SimEarth's overlays are custom "*.OVL" sections (GR/GLOBE/MAP/SIM).  Their
descriptor table lives in resident segment 0x29D9; the overlay manager normally
loads a section at runtime into a fixed segment and applies 4-byte relocation
records.  Here every section is lifted at the linear address the loader gives
it (base_seg*16), with unique C names, and the resident far-call thunks at
0x2AA14..0x2AD16 are emitted as ``overlay_load(cpu, idx); ovlI_fn(cpu)`` so
dispatch follows whichever overlay is currently loaded in that segment.

A project-specific driver is required because lift16 is a library, not a CLI
(the pcrecomp README says the same; DinoPark's lift_full.py is the reference).
"""
from __future__ import annotations

import argparse
import bisect
import contextlib
import io
import os
import re
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TOOLS_DIR = ROOT / "tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))
import symbol_metadata  # noqa: E402


def _pcrecomp_home() -> Path:
    env = os.environ.get("PCRECOMP_HOME") or os.environ.get("PCRECOMP")
    cands = [Path(env)] if env else []
    cands += [
        Path(r"C:\Users\steph\Documents\pcrecomp"),
        ROOT.parent / "pcrecomp",
        Path("/usr/local/pcrecomp"),
    ]
    for c in cands:
        if (c / "tools" / "disasm").is_dir():
            return c
    raise SystemExit("cannot find pcrecomp; set PCRECOMP_HOME")


TOOLS = _pcrecomp_home()
sys.path.insert(0, str(TOOLS / "tools" / "disasm"))
sys.path.insert(0, str(TOOLS / "tools" / "lift"))
import analyze as an  # noqa: E402
import decode16  # noqa: E402
from decode16 import Decoder, OpType  # noqa: E402

# We decode each function as a flat slice of the loaded image; relative branch
# targets must stay slice-relative (signed) so the lifter adds func_start and
# lands on the linear target, not on a 64K-wrapped offset.
decode16.WRAP_NEAR_TARGETS = False
import lift16  # noqa: E402
from lift16 import Lifter  # noqa: E402

HDR = 0x5200
OVL_BASE_LINEAR = 0x2AD20      # resident code ends here; overlay 0 GR loads at 0x2AD20
OVL_DESC_SEG = 0x29D9
OVL_DESC_BASE = OVL_DESC_SEG * 16
OVL_COUNT_OFF = 0x89E
OVL_TABLE_OFF = 0x8A2
THUNK_START = 0x2AA14
THUNK_END = 0x2AD20
HELPER_AT = 0x2A0CA
ENTRY_LINEAR = 0x2A0EF
STARTUP_LINEAR = 0x24456
HELPER_WRAP_LINEAR = 0x2A132
# 2991:009D: `push 0x9D; ...; ret` inside fn_29976 computes a mid-function
# continuation; promote the popped offset as a dispatch entry.
COMPUTED_RET_SEEDS = (0x299AD,)
CHUNK = 80


def jump_tables(data: bytes, insns, cs: int, offs: set,
                data_base: int = 0) -> dict:
    """Arms of each `jmp word cs:[bx+table]` (MSC/Borland switch).

    Copied from DinoPark's lift_full.py, with HDR folded to 0 since ``data`` is
    the loaded module image (linear offset 0).  Returns
    {jmp instruction linear address: [absolute arm addresses]}.
    """
    out = {}
    base = cs * 16
    for idx, ins in enumerate(insns):
        o = ins.op1
        if ins.mnemonic != "jmp" or not o or o.type != OpType.MEM:
            continue
        if o.base != "bx" or o.seg != "cs":
            continue
        bound = bx_imm = cx_imm = None
        for j in insns[max(0, idx - 10):idx]:
            if not (j.op1 and j.op1.type == OpType.REG16 and j.op2
                    and j.op2.type in (OpType.IMM8, OpType.IMM16)):
                continue
            reg = repr(j.op1)
            if j.mnemonic == "cmp":
                bound = j.op2.disp + 1
            elif j.mnemonic == "mov" and reg == "bx":
                bx_imm = j.op2.disp
            elif j.mnemonic == "mov" and reg == "cx":
                cx_imm = j.op2.disp
        if bx_imm is not None and cx_imm and o.disp == cx_imm * 2:
            bound, start_lin = cx_imm, base + bx_imm + o.disp
        else:
            start_lin = base + o.disp
        # Table bytes are indexed relative to `data` (0 for the resident image,
        # overlay base_linear for overlay code slices), while table entries and
        # decoded instruction offsets are linear addresses.
        start = start_lin - data_base
        arms, tbl = [], start
        for k in range(bound if bound else 256):
            a = tbl + k * 2
            if a < 0 or a + 2 > len(data):
                break
            t = base + int.from_bytes(data[a:a + 2], "little")
            if t not in offs:
                # A jump table embedded in the instruction stream breaks the
                # single linear decode, so targets after the table may not be
                # in `offs`; accept a target that decodes as a real instruction
                # at its own offset (and stop at the first invalid word).
                rel = t - data_base
                if rel < 0 or rel >= len(data):
                    break
                try:
                    probe = Decoder(data[rel:rel + 16], base_offset=t).decode_one()
                except Exception:
                    break
                if probe is None or probe.mnemonic == "db" or probe.length == 0:
                    break
            arms.append(t)
        # A preceding compare can be a range guard for a subset of the table
        # (e.g. `and ax, 0xf; cmp ax, 0xe` before an 8-entry table), so a
        # shorter run of valid decoded targets is still this switch's table.
        if arms:
            out[ins.address] = arms
    return out


def flow_end(data: bytes, base_lin: int, start_lin: int, cap_lin: int) -> int:
    """Tightest end for a function starting at start_lin (relative to data[0]=base_lin).

    Follow one linear decode to cap_lin, track the furthest forward branch, and
    finish after the first terminator no known branch jumps past.  This mirrors
    Dinopark's flow_end; cap_lin is a segment end / upper bound, not an entry.
    """
    if cap_lin <= start_lin:
        return start_lin
    srel = start_lin - base_lin
    crel = cap_lin - base_lin
    try:
        insns = Decoder(data[srel:crel], base_offset=start_lin).decode_all()
    except Exception:
        return min(cap_lin, start_lin + 4)
    reach = start_lin
    last_end = start_lin
    for ins in insns:
        o = ins.op1
        nxt = ins.offset + ins.length
        last_end = max(last_end, nxt)
        if ins.mnemonic.startswith(("j", "loop")) and o and o.type in (OpType.REL8, OpType.REL16):
            # decode16 stores a relative branch target already resolved against
            # the slice position (func_start + disp).  Adding nxt again made
            # every reach overshoot and turned small helpers into 100KB blobs.
            t = start_lin + o.disp
            if start_lin <= t <= cap_lin:
                reach = max(reach, t)
        # Only a real end-of-flow terminates the span.  A near `jmp` loop is
        # internal control flow, not a function end; `jmp far` is a tail call
        # and does terminate the lifted body (the CRT entry ends on one).
        if ins.mnemonic in ("ret", "ret far", "retf", "iret", "hlt", "jmp far"):
            if ins.offset >= reach:
                return nxt
    return min(cap_lin, max(last_end, start_lin + 4))


def decode_func(data: bytes, base_lin: int, start_lin: int, end_lin: int):
    srel = start_lin - base_lin
    erel = end_lin - base_lin
    if erel <= srel:
        return []
    try:
        return Decoder(data[srel:erel], base_offset=start_lin).decode_all()
    except Exception:
        return []


# --- self-modifying code ---------------------------------------------------
# Some graphics drivers copy a two-byte ALU instruction (usually `and r, r`
# or `not r`) over an instruction in their own code segment to select how a
# mask byte is combined with plane data.  The lifted C is compiled ahead of
# time, so writes to the guest code bytes alone would not change the running
# operation.  Find direct CS-absolute writes whose target is a supported
# two-byte register-only instruction of the same overlay/resident image, and
# have the lifter emit a runtime dispatch for those instruction addresses.
#
# The runtime helper (recomp_smc_exec8 in runtime16.c) re-reads the two bytes
# from guest memory each time the instruction executes.  Only the small ALU
# subset actually used for these patches is decoded there; the original
# instruction bytes remain the baseline and produce the same result/flags.
_SMC_ALU8_OPCODES = {0x08, 0x0A, 0x20, 0x22, 0x30, 0x32, 0xF6}


def _is_smc_alu_instruction(ins) -> bool:
    if ins.length != 2:
        return False
    raw = ins.raw
    if len(raw) != 2 or raw[0] not in _SMC_ALU8_OPCODES:
        return False
    modrm = raw[1]
    if (modrm >> 6) != 3:          # register-only (mod == 11)
        return False
    if raw[0] == 0xF6:
        return ((modrm >> 3) & 7) in (2, 3)   # NOT / NEG r/m8
    return True


def find_smc_sites(entries, code: bytes, base_lin: int) -> dict:
    """Return {absolute_linear_address: (cs_segment, offset)} for SMC sites."""
    insns_by_entry = {}
    starts = {}
    owner = {}
    for s, ent in sorted(entries.items()):
        insns = decode_func(code, base_lin, ent.start, ent.end)
        insns_by_entry[s] = (ent, insns)
        for ins in insns:
            starts[ins.offset] = ins
            for k in range(ins.length):
                owner.setdefault(ins.offset + k, ins.offset)
    sites = {}
    for s, (ent, insns) in insns_by_entry.items():
        csbase = ent.cs * 16
        for ins in insns:
            o = ins.op1
            if not o or o.type not in (OpType.MOFFS, OpType.MEM):
                continue
            if getattr(o, "seg", None) != "cs":
                continue
            if getattr(o, "base", "") or getattr(o, "index", ""):
                continue
            if ins.mnemonic in ("cmp", "test", "lea"):
                continue
            lin = csbase + o.disp
            if lin not in owner:
                continue
            if owner[lin] != lin:
                continue
            target = starts.get(lin)
            if target is None:
                continue
            if not _is_smc_alu_instruction(target):
                continue
            sites[lin] = (ent.cs, (lin - csbase) & 0xFFFF)
    return sites


class SmcLifter(Lifter):
    """Lifter that dispatches self-modified ALU instructions at run time and
    routes guest tail jumps through the host trampoline.

    A lifted guest `jmp` to another function is a tail transfer, not a nested
    call: the target must run in the caller's guest frame after the current
    host frame unwinds.  Relying on C compiler sibling-call optimization is
    not safe (MSVC leaves some mid-function tail calls as call+return), and
    SimEarth's main map/edit UI is a mutually tail-jumping loop, so host C
    stack would grow every frame until it overflowed.  Known tail jumps set a
    pending absolute target/function on the CPU and return; every non-tail
    direct call drains the pending target in a loop.  Indirect tail jumps set
    the pending seg:off target and are dispatched by the same trampoline.
    """

    _DIRECT_CALL_RE = re.compile(r'^([A-Za-z_][A-Za-z0-9_]*)\(cpu\);$')
    _TAIL_CALL_RE = re.compile(r'^([A-Za-z_][A-Za-z0-9_]*)\(cpu\); return;(.*)$')

    def __init__(self, *args, smc_sites=None, **kwargs):
        super().__init__(*args, **kwargs)
        self.smc_sites = smc_sites or {}
        if isinstance(self.known_funcs, dict):
            self.lifted_names = set(self.known_funcs.values())
        else:
            self.lifted_names = set(self.known_funcs or ())

    def _emit(self, code: str, comment: str = ''):
        m = self._TAIL_CALL_RE.match(code)
        if m and m.group(1) in self.lifted_names:
            code = f'recomp_tail_set(cpu, {m.group(1)}); return;{m.group(2)}'
        else:
            m = self._DIRECT_CALL_RE.match(code)
            if m and m.group(1) in self.lifted_names:
                # A normal guest call: run any tail chain of the callee before
                # resuming this function's own C body.
                code = f'{m.group(1)}(cpu); recomp_tail_drain(cpu);'
            elif ('far-jmp' in code or comment.lower().startswith('jmp far')) \
                    and 'recomp_dispatch(cpu,' in code and 'return;' in code:
                code = code.replace('recomp_dispatch(cpu,',
                                    'recomp_tail_set_dispatch(cpu,')
        return super()._emit(code, comment)

    def _tail_jump(self, abs_t: int) -> str:
        if abs_t in self.known_funcs:
            fn = self.known_funcs[abs_t]
            self.func_calls.add(fn)
            return f'recomp_tail_set(cpu, {fn}); return;'
        return (f'recomp_tail_set_dispatch(cpu, 0x{abs_t >> 4:X}, '
                f'0x{abs_t & 0xF:X}); return;')

    def lift_instruction(self, inst, func_start):
        site = self.smc_sites.get(inst.offset) if self.smc_sites else None
        if site is not None:
            seg, off = site
            self._emit_label(inst.address)
            self._emit(f"recomp_smc_exec8(cpu, 0x{seg:04X}, 0x{off:04X});",
                       f"smc {inst.raw.hex()} @ {inst.offset:05X}")
            return
        return super().lift_instruction(inst, func_start)


def parse_overlays(img: bytes, game_dir: Path, log):
    """Parse the resident descriptor table and the four .OVL files."""
    def dmem(off, n):
        return img[OVL_DESC_BASE + off: OVL_DESC_BASE + off + n]

    count = struct.unpack_from("<H", dmem(OVL_COUNT_OFF, 2))[0]
    raw_entries = []
    for k in range(count):
        w = struct.unpack("<8H", dmem(OVL_TABLE_OFF + k * 16, 16))
        if w[0] == 0:
            break
        raw_entries.append(w)

    files = {}
    overlays = []
    for k, w in enumerate(raw_entries):
        seg, p2, w4, fl, size, relcnt, field_c, oid = w
        name_bytes = dmem(p2 + 1, 16).split(b"\0", 1)[0]
        name = name_bytes.decode("ascii", "replace")
        if name not in files:
            path = game_dir / name
            if not path.is_file():
                raise SystemExit(f"overlay file missing: {path}")
            files[name] = path.read_bytes()
        blob = files[name]
        foff = w4 * 16
        rel_paras = (relcnt + 3) // 4
        code_off = foff + rel_paras * 16
        code_len = size * 16
        code = blob[code_off: code_off + code_len]
        if len(code) != code_len:
            # The last section of some files ends a few bytes short of a whole
            # paragraph; DOS reads/returns what exists and the rest is zero.
            log.write(f"NOTE ovl{k} {name}: padding short section {len(code)}/{code_len} with zeros\n")
            code = code + b"\0" * (code_len - len(code))
        relocs = []
        for i in range(relcnt):
            if foff + i * 4 + 4 <= len(blob):
                ro, rs = struct.unpack_from("<HH", blob, foff + i * 4)
                relocs.append((ro, rs))
        # 24-bit word offset field: byte6 is the high byte, byte7 is flags.
        flag = (fl >> 8) & 0xFF
        overlays.append({
            "idx": k, "id": oid, "name": name, "seg": seg,
            "file_off": foff, "code_off": code_off, "code_len": code_len,
            "code": code, "relocs": relocs, "flags": flag,
            "w4": w4, "size": size, "relcnt": relcnt,
            "base_linear": seg * 16,
        })
    return overlays


def parse_thunks(img: bytes, overlays, log):
    thunks = []
    t = THUNK_START
    while t + 10 <= THUNK_END:
        b = img[t:t + 10]
        if not (b[0] == 0xE8 and b[3] == 0xEA):
            break
        call_rel = struct.unpack_from("<h", b, 1)[0]
        call_tgt = ((t - OVL_DESC_BASE + 3 + call_rel) & 0xFFFF) + OVL_DESC_BASE
        tgt_off, tgt_seg, arg = struct.unpack_from("<HHH", b, 4)
        tgt_lin = ((tgt_seg * 16) + tgt_off) & 0xFFFFF
        ok = (call_tgt == HELPER_AT and arg < len(overlays)
              and overlays[arg]["base_linear"] <= tgt_lin
              < overlays[arg]["base_linear"] + overlays[arg]["code_len"])
        if not ok:
            log.write(f"WARN thunk at {t:05X} unexpected: call->{call_tgt:05X} "
                      f"{tgt_seg:04X}:{tgt_off:04X} arg={arg}\n")
        thunks.append({
            "linear": t, "tgt_seg": tgt_seg, "tgt_off": tgt_off,
            "tgt_linear": tgt_lin, "arg": arg,
        })
        t += 10
    return thunks


class Entry:
    __slots__ = ("start", "end", "kind", "name", "cs")
    def __init__(self, start, end, kind, name, cs):
        self.start = start
        self.end = end
        self.kind = kind
        self.name = name
        self.cs = cs


def load_dispatch_misses():
    """Curated lift seeds plus any runtime-discovered misses.

    analysis/lift_misses.txt is tracked so a fresh clone reproduces the full
    lift (the boot path needs those promoted entries); work/dispatch_misses.txt
    is the local runtime miss log and is merged when present.
    """
    out = []
    seen = set()
    for path in (ROOT / "analysis" / "lift_misses.txt",
                 ROOT / "work" / "dispatch_misses.txt"):
        if not path.is_file():
            continue
        for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
            parts = line.split()
            if len(parts) != 2:
                continue
            try:
                ov = int(parts[0], 10)
                t = int(parts[1], 16)
            except ValueError:
                continue
            if (ov, t) in seen:
                continue
            seen.add((ov, t))
            out.append((ov, t))
    return out


def discover_resident(img, seg_bases, log, thunk_map):
    """Resident function entries: analyzer prologues + direct call/jmp closure."""
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        a = an.Analyzer(raw_exe)
        a.find_overlays()
        a.detect_all_functions()
    detected = []
    for f in a.functions:
        if f.size > 0x10000:
            continue
        s = f.start - HDR
        e = min(f.end - HDR, len(img))
        if s < 0 or s >= OVL_BASE_LINEAR:
            continue
        detected.append((s, e))

    def seg_base_of(lin):
        i = bisect.bisect_right(seg_bases, lin) - 1
        return seg_bases[max(0, i)]

    def seg_end_of(lin):
        i = bisect.bisect_right(seg_bases, lin) - 1
        if i + 1 < len(seg_bases):
            return seg_bases[i + 1]
        return OVL_BASE_LINEAR

    entries = {}

    def add_entry(start, end, kind):
        if start in entries:
            return False
        if not (0 <= start < OVL_BASE_LINEAR):
            return False
        if end <= start:
            end = min(seg_end_of(start), start + 0x40)
        entries[start] = Entry(start, end, kind, f"fn_{start:05X}", seg_base_of(start) // 16)
        return True

    for s, e in detected:
        e = min(e, len(img), OVL_BASE_LINEAR)
        if e > s:
            entries[s] = Entry(s, e, "prologue", f"fn_{s:05X}", seg_base_of(s) // 16)

    # Explicit seeds in the CRT/overlay-manager segment 0x29D9.
    for seed in (ENTRY_LINEAR, STARTUP_LINEAR, HELPER_WRAP_LINEAR) + COMPUTED_RET_SEEDS:
        if seed not in entries:
            end = flow_end(img, 0, seed, min(OVL_BASE_LINEAR, len(img)))
            entries[seed] = Entry(seed, end, "seed", f"fn_{seed:05X}", seg_base_of(seed) // 16)

    # Remove analyzer functions that have no actual bytes or got capped to zero.
    thunk_starts = set(thunk_map)
    queue = list(entries.keys())
    scanned = set()
    added_forced = 0
    added_seed = 0

    # Dispatch misses recorded by a previous boot (work/dispatch_misses.txt):
    # entries the runtime actually jumped to that no static call named.  Promote
    # them to forced entries and let the closure scan their calls too.
    for oidx, t in load_dispatch_misses():
        if oidx != -1 or t in entries or t in thunk_starts:
            continue
        if not (0 <= t < OVL_BASE_LINEAR):
            continue
        if not any(img[t:min(len(img), t + 8)]):
            continue  # zero-filled data or unused overlay area, not code
        try:
            probe = Decoder(img[t:min(len(img), t + 16)], base_offset=t).decode_one()
        except Exception:
            probe = None
        if probe is None or probe.mnemonic == "db" or probe.length == 0:
            continue
        cap = min(OVL_BASE_LINEAR, len(img))
        end = flow_end(img, 0, t, cap)
        if end <= t:
            end = min(cap, t + 0x40)
        entries[t] = Entry(t, end, "miss", f"fn_{t:05X}", seg_base_of(t) // 16)
        queue.append(t)
        log.write(f"promoted dispatch miss {t:05X}..{end:05X}\n")

    while queue:
        s = queue.pop()
        if s in scanned:
            continue
        scanned.add(s)
        ent = entries[s]
        if s in thunk_starts:
            continue
        insns = decode_func(img, 0, ent.start, ent.end)
        offsets = {ins.address for ins in insns}
        csbase = ent.cs * 16
        targets = []
        # Switch arms hidden after embedded jump-table data in the linear
        # decode are not in valid_addrs; Lifter falls back to dispatch for
        # them, so make sure each is a lifted entry.
        for arms in jump_tables(img, insns, ent.cs,
                                {i.offset for i in insns}).values():
            for t in arms:
                if t - ent.start not in offsets:
                    targets.append((t, "switch-arm"))
        for ins in insns:
            o = ins.op1
            if not o:
                continue
            if ins.mnemonic in ("call", "call far") and o.type == OpType.FAR:
                targets.append(((o.far_seg * 16 + o.disp) & 0xFFFFF, "callfar"))
            elif ins.mnemonic == "call" and o.type == OpType.REL16:
                t = ent.start + o.disp
                targets.append((t, "callnear"))
            elif ins.mnemonic == "jmp" and o.type == OpType.FAR:
                targets.append(((o.far_seg * 16 + o.disp) & 0xFFFFF, "jmpfar"))
            elif ((ins.mnemonic == "jmp" or ins.mnemonic.startswith("j")
                   or ins.mnemonic.startswith("loop"))
                  and o.type in (OpType.REL8, OpType.REL16)):
                if o.disp not in offsets:
                    t = ent.start + o.disp
                    targets.append((t, "relbranch-tail"))
        for t, why in targets:
            if t in entries or t in thunk_starts:
                continue
            if not (0 <= t < OVL_BASE_LINEAR):
                continue
            # The overlay manager proper (0x29D90..0x2AA14) is bypassed by
            # generated thunk overrides; don't pull it in from stale scans.
            if ENTRY_LINEAR <= t < HELPER_WRAP_LINEAR:
                continue
            if OVL_BASE_LINEAR - 0x1000 <= t < OVL_BASE_LINEAR and t >= THUNK_START:
                if t in thunk_starts:
                    continue
            if t in thunk_starts:
                continue
            # Must decode as at least one instruction.
            try:
                probe = Decoder(img[t:min(len(img), t + 16)], base_offset=t).decode_one()
            except Exception:
                probe = None
            if probe is None or probe.mnemonic == "db" or probe.length == 0:
                continue
            cap = min(OVL_BASE_LINEAR, len(img))
            end = flow_end(img, 0, t, cap)
            if end <= t:
                end = min(cap, t + 0x40)
            entries[t] = Entry(t, end, "forced", f"fn_{t:05X}", seg_base_of(t) // 16)
            added_forced += 1
            queue.append(t)

    # Any uncovered thunk should already be in thunk_map; make sure a thunk function
    # exists in the symbol table (the generated body is an overlay call).
    for th in thunk_map:
        if th not in entries:
            entries[th] = Entry(th, th + 10, "thunk", f"fn_{th:05X}", 0x29D9)
    log.write(f"resident entries: {len(entries)} (detected {len(detected)}, "
              f"forced {added_forced}, seeds {added_seed})\n")
    return entries, seg_base_of, seg_end_of


def overlay_entries_for(ovl, thunks_for_arg, log):
    """Discover function entries in one overlay's loaded code block."""
    code = ovl["code"]
    base_lin = ovl["base_linear"]
    code_len = len(code)
    end_lin = base_lin + code_len
    if end_lin > base_lin + 0x10000:
        log.write(f"WARN ovl{ovl['idx']} code spans >64K ({code_len:#x})\n")

    # Logical code segments inside the loaded block: base descriptor segment plus
    # every segment named by a relocation record or a thunk target in this block.
    subsegs = {ovl["seg"]}
    for ro, rs in ovl["relocs"]:
        lin = rs * 16 + ro
        if base_lin <= lin < end_lin:
            subsegs.add(rs)
    for th in thunks_for_arg:
        if base_lin <= th["tgt_linear"] < end_lin:
            subsegs.add(th["tgt_seg"])
    subsegs = sorted(s for s in subsegs if base_lin <= s * 16 < end_lin)
    if not subsegs:
        subsegs = [ovl["seg"]]
    sub_bases = [s * 16 for s in subsegs]

    def seg_base_of(lin):
        i = bisect.bisect_right(sub_bases, lin) - 1
        return sub_bases[max(0, i)]

    def seg_end_of(lin):
        i = bisect.bisect_right(sub_bases, lin) - 1
        if i + 1 < len(sub_bases):
            return sub_bases[i + 1]
        return end_lin

    entries = {}

    def add(start_lin, kind):
        if not (base_lin <= start_lin < end_lin):
            return False
        if start_lin in entries:
            return False
        try:
            probe = Decoder(code[start_lin - base_lin:start_lin - base_lin + 16],
                            base_offset=start_lin).decode_one()
        except Exception:
            probe = None
        if probe is None or probe.mnemonic == "db" or probe.length == 0:
            return False
        cap = min(seg_end_of(start_lin), end_lin)
        end = flow_end(code, base_lin, start_lin, cap)
        if end <= start_lin:
            end = min(cap, start_lin + 0x40)
        entries[start_lin] = Entry(start_lin, end, kind,
                                   f"ovl{ovl['idx']:02d}_{start_lin:05X}",
                                   seg_base_of(start_lin) // 16)
        return True

    for th in thunks_for_arg:
        add(th["tgt_linear"], "thunk-target")

    # Prologue scan: MSC functions start with push bp; mov bp,sp.  This catches
    # functions only reached by data function pointers in this overlay.
    pat = b"\x55\x8b\xec"
    pos = code.find(pat)
    while pos >= 0:
        add(base_lin + pos, "prologue")
        pos = code.find(pat, pos + 1)
    pat2 = b"\x55\x89\xe5"
    pos = code.find(pat2)
    while pos >= 0:
        add(base_lin + pos, "prologue")
        pos = code.find(pat2, pos + 1)

    # Overlay dispatch misses from a previous boot: promote addresses that the
    # runtime actually jumped to inside this overlay's loaded block.
    for oidx, t in load_dispatch_misses():
        if oidx != ovl["idx"]:
            continue
        if not (base_lin <= t < end_lin) or t in entries:
            continue
        if not any(code[t - base_lin:min(len(code), t - base_lin + 8)]):
            continue  # zero padding, not code
        try:
            probe = Decoder(code[t - base_lin:min(len(code), t - base_lin + 16)],
                            base_offset=t).decode_one()
        except Exception:
            probe = None
        if probe is None or probe.mnemonic == "db" or probe.length == 0:
            continue
        cap = end_lin
        end = flow_end(code, base_lin, t, cap)
        if end <= t:
            end = min(cap, t + 0x40)
        entries[t] = Entry(t, end, "miss",
                           f"ovl{ovl['idx']:02d}_{t:05X}",
                           seg_base_of(t) // 16)
        log.write(f"promoted ovl{ovl['idx']:02d} dispatch miss {t:05X}..{end:05X}\n")

    queue = list(entries.keys())
    scanned = set()
    while queue:
        s = queue.pop()
        if s in scanned:
            continue
        scanned.add(s)
        ent = entries[s]
        insns = decode_func(code, base_lin, ent.start, ent.end)
        offsets = {ins.address for ins in insns}
        csbase = ent.cs * 16
        targets = []
        for arms in jump_tables(code, insns, ent.cs,
                                {i.offset for i in insns},
                                data_base=base_lin).values():
            for t in arms:
                if t - ent.start not in offsets:
                    targets.append((t, "switch-arm"))
        for ins in insns:
            o = ins.op1
            if not o:
                continue
            if ins.mnemonic in ("call", "call far") and o.type == OpType.FAR:
                targets.append(((o.far_seg * 16 + o.disp) & 0xFFFFF, "callfar"))
            elif ins.mnemonic == "call" and o.type == OpType.REL16:
                t = ent.start + o.disp
                targets.append((t, "callnear"))
            elif ins.mnemonic == "jmp" and o.type == OpType.FAR:
                targets.append(((o.far_seg * 16 + o.disp) & 0xFFFFF, "jmpfar"))
            elif ((ins.mnemonic == "jmp" or ins.mnemonic.startswith("j")
                   or ins.mnemonic.startswith("loop"))
                  and o.type in (OpType.REL8, OpType.REL16)):
                if o.disp not in offsets:
                    t = ent.start + o.disp
                    targets.append((t, "relbranch-tail"))
        for t, why in targets:
            if not (base_lin <= t < end_lin):
                continue
            if t not in entries:
                if add(t, "forced"):
                    queue.append(t)
    return entries, seg_base_of, seg_end_of


# Guest code that addresses EGA/VGA planar memory with a hardcoded 80-byte row.
# The host can widen the canvas, so these sites must follow the live row stride.
# recomp_row_bytes(n) (video.c) returns n unchanged on a native-width canvas.
# Counts are exact so a changed lift fails here instead of drawing garbage.
STRIDE_ROW_STEPS = {  # [reg + k*0x50] row steps in the tile/point blitters
    "ovl05_2C6A9": 12, "ovl11_2D583": 48, "ovl12_2D549": 31,
    "ovl14_2D566": 40, "ovl17_2D588": 66,
}
STRIDE_TILE_ROW = (  # di += cl * 80, computed as cx*16 + cx*64
    "ovl11_2D490", "ovl12_2D490", "ovl14_2D490", "ovl17_2D490")
STRIDE_MAP_BASE = ("fn_0F8EA", "fn_0F909")  # row * 80 (or * 480/640) by shifts
STRIDE_MAP_STEP = ("fn_0F542", "fn_0F707", "fn_0F8EA", "fn_0FC59")
STRIDE_GLOBE_CLIP = "ovl05_2CE2F"  # offset / 80, plus an 80-column stack mask

_ROW_STEP_RE = re.compile(
    r"(\(cpu->di \+ )(0x(?:50|A0|F0|140|190|1E0|230))\)")


def _patch_count(name: str, what: str, got: int, want: int) -> None:
    if got != want:
        raise ValueError(f"{name}: expected {want} {what}, found {got}")


def patch_row_stride(name: str, body: str) -> str:
    """Rewrite one lifted body's hardcoded 80-byte rows to the live stride."""
    if name in STRIDE_ROW_STEPS:
        body, n = _ROW_STEP_RE.subn(r"\1recomp_row_bytes(\2))", body)
        _patch_count(name, "row steps", n, STRIDE_ROW_STEPS[name])
    if name in STRIDE_TILE_ROW:
        lines = body.split("\n")
        adds = [i for i, l in enumerate(lines) if l.endswith("/* add di, cx */")]
        _patch_count(name, "tile row adds", len(adds), 2)
        lines.insert(adds[1] + 1,
                     "    cpu->di = (uint16_t)(cpu->di - (cpu->cx >> 6) * 80 + "
                     "recomp_row_bytes((uint16_t)((cpu->cx >> 6) * 80)));"
                     " /* live row stride */")
        body = "\n".join(lines)
    if name in STRIDE_MAP_BASE:
        # Each branch is "shl r,1; shl r,1; add r,r2; shl r,1 x4 ..; jmp".
        out, tail, n = [], [], 0
        for line in body.split("\n"):
            m = re.search(r"/\* (.*?) \*/$", line)
            op = m.group(1) if m else ""
            if op.startswith("jmp "):
                shifts = [o for o in tail if o.startswith("shl ")]
                if len(shifts) >= 6:
                    reg = shifts[-1][4:6]
                    out.append(f"    cpu->{reg} = recomp_row_bytes(cpu->{reg});"
                               " /* live row stride */")
                    n += 1
            if re.match(r"(shl|add) (di|ax), |mov bx, ax$", op):
                tail.append(op)
            else:
                tail = []
            out.append(line)
        _patch_count(name, "row bases", n, 3)
        body = "\n".join(out)
    if name in STRIDE_MAP_STEP:
        step = "mem_read16(cpu, cpu->ss, 0x67E2)"
        _patch_count(name, "tile row steps", body.count(step), 2)
        body = body.replace(step, f"recomp_row_bytes({step})")
    if name == STRIDE_GLOBE_CLIP:
        div = "cpu->cx = (uint16_t)(0x50);"
        _patch_count(name, "stride divisors", body.count(div), 2)
        body = body.replace(div, "cpu->cx = recomp_row_bytes(0x50);")
        # One mask byte per column: move the 80-byte array below the other
        # locals and give it 256 bytes, the widest stride the host allows.
        for old, new, want in (("0x6A)", "0x170)", 5),
                               ("cpu->ax = (uint16_t)(0x6E);",
                                "cpu->ax = (uint16_t)(0x170);", 1),
                               ("cpu->ax = (uint16_t)(0x50);",
                                "cpu->ax = (uint16_t)(0x100);", 1)):
            _patch_count(name, old, body.count(old), want)
            body = body.replace(old, new)
    return body


# Every indexed read of the guest's scanline offset table goes through
# recomp_row_start (runtime16.c): the table has room for 480 rows only, and a
# taller canvas must not spill into the fill patterns stored behind it.
LINE_TABLE_READS = 74
_LINE_TABLE_RE = re.compile(
    r"mem_read16\(cpu, (cpu->\w\w), \(uint16_t\)\((cpu->\w\w) \+ 0x7FF4\)\)")


STRIDE_PATCHED = (set(STRIDE_ROW_STEPS) | set(STRIDE_TILE_ROW)
                  | set(STRIDE_MAP_BASE) | set(STRIDE_MAP_STEP)
                  | {STRIDE_GLOBE_CLIP})


def main():
    global raw_exe
    ap = argparse.ArgumentParser()
    ap.add_argument("--game-dir", default=os.environ.get(
        "SIMEARTH_DIR",
        r"C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth"))
    ap.add_argument("--out", default=str(ROOT / "src" / "recomp" / "gen"))
    ap.add_argument("--report", default=str(ROOT / "analysis" / "lift_report.txt"))
    ap.add_argument("--catalog", default=str(ROOT / "analysis" / "semantic_symbols.toml"),
                    help="curated semantic symbol catalog TOML emitted as recomp_symbols.h/.c")
    args = ap.parse_args()

    try:
        symbol_plan = symbol_metadata.load_and_plan(Path(args.catalog), root=ROOT)
    except symbol_metadata.MetadataError as exc:
        print("lift: symbol metadata error:", file=sys.stderr)
        for msg in exc.errors:
            print(f"  ERROR: {msg}", file=sys.stderr)
        return 1

    game_dir = Path(args.game_dir)
    exe_path = game_dir / "SIMEARTH.EXE"
    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)
    rep_path = Path(args.report)
    rep_path.parent.mkdir(parents=True, exist_ok=True)
    log = io.StringIO()

    raw_exe = exe_path.read_bytes()
    if raw_exe[:2] != b"MZ":
        raise SystemExit(f"not MZ: {exe_path}")
    hdr_paras = struct.unpack_from("<H", raw_exe, 8)[0]
    if hdr_paras * 16 != HDR:
        raise SystemExit(f"unexpected MZ header size {hdr_paras*16:#x}, expected {HDR:#x}")
    img = raw_exe[HDR:]

    overlays = parse_overlays(img, game_dir, log)
    thunks = parse_thunks(img, overlays, log)
    log.write(f"overlays: {len(overlays)}, thunks: {len(thunks)}\n")
    thunk_map = {t["linear"]: t for t in thunks}

    # Resident code segments: every far target segment in the module image, plus
    # segment 0 (functions reached through relocated data pointers) and the
    # CRT/overlay-manager segment 0x29D9.  Invalid targets (past resident code)
    # and the overlay segment 0x2AD2 are excluded.
    segs = {0, 0x29D9}
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        a0 = an.Analyzer(raw_exe)
        a0.find_overlays()
        a0.detect_all_functions()
    for f in a0.functions:
        if f.size > 0x10000:
            continue
        s = f.start - HDR
        e = min(f.end - HDR, len(img))
        if s < 0 or s >= OVL_BASE_LINEAR:
            continue
        for ins in decode_func(img, 0, s, min(e, OVL_BASE_LINEAR)):
            o = ins.op1
            if ins.mnemonic in ("call", "call far", "jmp", "jmp far") and o and o.type == OpType.FAR:
                if (o.far_seg * 16) < OVL_BASE_LINEAR:
                    segs.add(o.far_seg)
    # Only keep segment bases that look like paragraph boundaries inside the code.
    segs = sorted(s for s in segs if s * 16 < OVL_BASE_LINEAR)
    seg_bases = [s * 16 for s in segs]
    log.write(f"resident segments: {len(segs)}\n")

    resident, seg_base_of, seg_end_of = discover_resident(img, seg_bases, log, thunk_map)
    for s, ent in sorted(resident.items()):
        if ent.kind != "prologue":
            log.write(f"  entry {s:05X}..{ent.end:05X} cs={ent.cs:04X} {ent.kind}\n")

    # Overlay entries.
    overlay_entries = {}
    overlay_meta = []
    for ovl in overlays:
        tf = [t for t in thunks if t["arg"] == ovl["idx"]]
        ents, sb, se = overlay_entries_for(ovl, tf, log)
        overlay_entries[ovl["idx"]] = ents
        overlay_meta.append((ovl, ents, sb, se))
        log.write(f"ovl{ovl['idx']:02d} {ovl['name']:9} seg={ovl['seg']:04X} "
                  f"code={len(ovl['code']):#06x} entries={len(ents)} "
                  f"(prologue={sum(1 for e in ents.values() if e.kind=='prologue')}, "
                  f"forced={sum(1 for e in ents.values() if e.kind=='forced')}, "
                  f"thunk={sum(1 for e in ents.values() if e.kind=='thunk-target')})\n")

    # Build resident known_funcs (including thunk symbols).
    known_resident = {s: ent.name for s, ent in resident.items()}
    names_resident = [ent.name for s, ent in sorted(resident.items())]

    # Lift resident functions.
    bodies = []
    overrides = []
    all_calls = set()
    lift_errors = []
    n_res_lifted = 0
    resident_smc = find_smc_sites(resident, img, 0)
    if resident_smc:
        log.write(f"resident SMC sites: {len(resident_smc)}\n")
    for s, ent in sorted(resident.items()):
        if s in thunk_map:
            th = thunk_map[s]
            arg = th["arg"]
            target = th["tgt_linear"]
            tgt_name = None
            for es, eent in overlay_entries[arg].items():
                if es == target:
                    tgt_name = eent.name
                    break
            if tgt_name is None:
                lift_errors.append(f"thunk {s:05X}: no target function at {target:05X} for ovl{arg}")
                tgt_name = "0"
            body = (f"void {ent.name}(CPU *cpu)\n{{\n"
                    f"    RECOMP_ENTER(\"{ent.name}\");\n"
                    f"    overlay_load(cpu, {arg});\n"
                    f"    {tgt_name}(cpu);\n}}")
            # Replace the declaration later: body is emitted here, all_calls knows tgt.
            all_calls.add(tgt_name) if tgt_name != "0" else None
            bodies.append(body)
            overrides.append((s, ent.name, arg, tgt_name))
            continue
        insns = decode_func(img, 0, ent.start, ent.end)
        cs = ent.cs
        csbase = cs * 16
        try:
            lifter = SmcLifter(hdr_size=0, known_funcs=known_resident,
                               computed_ret=True, smc_sites=resident_smc)
            lifter.dispatch = True
            lifter.iret_frame = True
            lifter.far_base = 0
            lift16._CODE_SEG = f"{cs:04X}"
            lifter.jump_tables = jump_tables(img, insns, cs, {x.offset for x in insns})
            body = lifter.lift_function(ent.name, insns, ent.start, is_far=True)
            body = body.replace("(CPU *cpu)\n{",
                                f"(CPU *cpu)\n{{\n    cpu->cs = SEG_{cs:04X};", 1)
            all_calls |= lifter.func_calls
            bodies.append(body)
            n_res_lifted += 1
        except Exception as e:
            lift_errors.append(f"resident {ent.name} @ {ent.start:05X}: {e}")
            bodies.append(f"/* {ent.name}: lift failed: {e} */\nvoid {ent.name}(CPU *cpu){{(void)cpu;}}")

    # Lift overlay functions separately, with overlay-local known_funcs overlaying
    # the resident map for addresses inside that overlay's block.
    n_ovl_lifted = 0
    for ovl, ents, sb, se in overlay_meta:
        known = dict(known_resident)
        for es, eent in ents.items():
            known[es] = eent.name
        smc_sites = find_smc_sites(ents, ovl["code"], ovl["base_linear"])
        if smc_sites:
            log.write(f"ovl{ovl['idx']:02d} {ovl['name']} SMC sites: "
                      f"{len(smc_sites)} ("
                      + ", ".join(f"0x{a:05X}" for a in sorted(smc_sites))
                      + ")\n")
        for es, ent in sorted(ents.items()):
            insns = decode_func(ovl["code"], ovl["base_linear"], ent.start, ent.end)
            cs = ent.cs
            csbase = cs * 16
            for ins in insns:
                o = ins.op1
                if ins.mnemonic in ("call", "jmp") and o and o.type == OpType.REL16:
                    t = ent.start + o.disp
                    if t != ent.start + o.disp:
                        o.disp = t - ent.start
            try:
                lifter = SmcLifter(hdr_size=0, known_funcs=known,
                                   computed_ret=True, smc_sites=smc_sites)
                lifter.dispatch = True
                lifter.iret_frame = True
                lifter.far_base = 0
                lift16._CODE_SEG = f"{cs:04X}"
                lifter.jump_tables = jump_tables(ovl["code"], insns, cs,
                                                  {x.offset for x in insns},
                                                  data_base=ovl["base_linear"])
                body = lifter.lift_function(ent.name, insns, ent.start, is_far=True)
                body = body.replace("(CPU *cpu)\n{",
                                    f"(CPU *cpu)\n{{\n    cpu->cs = SEG_{cs:04X};", 1)
                all_calls |= lifter.func_calls
                bodies.append(body)
                n_ovl_lifted += 1
            except Exception as e:
                lift_errors.append(f"ovl{ovl['idx']} {ent.name} @ {ent.start:05X}: {e}")
                bodies.append(f"/* {ent.name}: lift failed: {e} */\nvoid {ent.name}(CPU *cpu){{(void)cpu;}}")

    names = set(names_resident) | {e.name for ovl, ents, sb, se in overlay_meta for e in ents.values()}
    for s, ent in sorted(resident.items()):
        names.add(ent.name)
    stubs = sorted(c for c in all_calls if c not in names)

    # Validate the curated semantic catalog against the in-memory lift before
    # writing any generated output (including recomp_symbols.h/.c).
    resident_info = {
        s: (ent.end, ent.cs, ent.name) for s, ent in resident.items()
    }
    overlay_info = {}
    for ovl in overlays:
        idx = ovl["idx"]
        overlay_info[idx] = {
            "name": ovl["name"],
            "entries": {
                es: (ent.cs, ent.name)
                for es, ent in overlay_entries.get(idx, {}).items()
            },
        }
    sym_errors = symbol_metadata.validate_against_lift(
        symbol_plan, resident_info, overlay_info)
    if sym_errors:
        print("lift: symbol metadata validation failed:", file=sys.stderr)
        for msg in sym_errors:
            print(f"  ERROR: {msg}", file=sys.stderr)
        return 1

    # Wrap every lifted entry in a thin current-function stack bracket so the
    # host runtime can tell which guest function is executing even after a
    # callee returns (used by video HAL helpers for legacy VGA memory layout).
    def _wrap_body(body: str) -> str:
        m = re.search(r'(?m)^(?:/\*[^\n]*\*/\n)?void (\w+)\(CPU \*cpu\)', body)
        if not m:
            return body
        name = m.group(1)
        if name in STRIDE_PATCHED:
            body = patch_row_stride(name, body)
            stride_patched.add(name)
        sig = f"void {name}(CPU *cpu)"
        pos = body.find(sig, m.start())
        if pos < 0:
            return body
        impl = body[:pos] + body[pos:].replace(sig, f"static void {name}_impl(CPU *cpu)", 1)
        wrapper = (
            f"\nvoid {name}(CPU *cpu)\n{{\n"
            f"    if (g_recomp_track_fn) {{\n"
            f"        int recomp_depth = g_recomp_fn_depth;\n"
            f"        if (recomp_depth < RECOMP_FN_STACK_MAX)\n"
            f"            g_recomp_fn_stack[recomp_depth] = \"{name}\";\n"
            f"        g_recomp_fn_depth = recomp_depth + 1;\n"
            f"        {name}_impl(cpu);\n"
            f"        g_recomp_fn_depth = recomp_depth;\n"
            f"    }} else {{\n"
            f"        {name}_impl(cpu);\n"
            f"    }}\n"
            f"}}"
        )
        return impl.rstrip() + "\n" + wrapper

    stride_patched = set()
    line_table_reads = 0
    for i, body in enumerate(bodies):
        bodies[i], n = _LINE_TABLE_RE.subn(
            r"recomp_row_start(cpu, \1, \2)", body)
        line_table_reads += n
    if line_table_reads != LINE_TABLE_READS:
        print(f"lift: expected {LINE_TABLE_READS} line-table reads, "
              f"found {line_table_reads}", file=sys.stderr)
        return 1
    bodies = [_wrap_body(b) for b in bodies]
    if stride_patched != STRIDE_PATCHED:
        print("lift: missing row-stride functions: "
              + ", ".join(sorted(STRIDE_PATCHED - stride_patched)),
              file=sys.stderr)
        return 1

    # Write chunks.
    for old in out_dir.glob("recomp_*.c"):
        old.unlink()
    nchunks = 0
    for i in range(0, len(bodies), CHUNK):
        with open(out_dir / f"recomp_{i//CHUNK:03d}.c", "w", encoding="utf-8") as f:
            f.write('#include "recomp_all.h"\n\n')
            f.write("\n\n".join(bodies[i:i + CHUNK]) + "\n")
        nchunks += 1
    symbol_metadata.write_plan_metadata(symbol_plan, out_dir)

    # Header.
    segs_used = {e.cs for e in resident.values()} | {
        e.cs for ovl, ents, sb, se in overlay_meta for e in ents.values()}
    with open(out_dir / "recomp_all.h", "w", encoding="utf-8") as f:
        f.write("#ifndef RECOMP_ALL_H\n#define RECOMP_ALL_H\n")
        f.write('#include "../cpu.h"\n#include "../runtime16.h"\n#include "recomp_symbols.h"\n\n')
        for sg in sorted(segs_used):
            f.write(f"#define SEG_{sg:04X} 0x{sg:04X}\n")
        f.write("\n")
        for n in sorted(names):
            f.write(f"void {n}(CPU *cpu);\n")
        # Unresolved far/near dispatch stubs live in recomp_dispatch.c; C11
        # compilers (gcc) require prototypes here, not implicit declarations.
        for st in stubs:
            f.write(f"void {st}(CPU *cpu);\n")
        f.write("\n#endif\n")

    # Dispatch table + overlay lookup tables.
    with open(out_dir / "recomp_dispatch.c", "w", encoding="utf-8") as f:
        f.write('#include "recomp_all.h"\n#include "../log_line.h"\n#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n\n')
        f.write("typedef void (*recomp_fn)(CPU *);\n")
        f.write("typedef struct { unsigned addr; recomp_fn fn; } DispEntry;\n")
        res_list = sorted(resident.items())
        f.write(f"static const DispEntry g_disp[{len(res_list)}] = {{\n")
        for s, ent in res_list:
            f.write(f"  {{0x{s:05X}, {ent.name}}},\n")
        f.write("};\n")
        f.write(f"#define N_DISP {len(res_list)}\n\n")

        ovl_rows = []
        for ovl, ents, sb, se in overlay_meta:
            for es, ent in sorted(ents.items()):
                ovl_rows.append((ovl["idx"], es, ent.name))
        ovl_rows.sort()
        f.write(f"static const unsigned char g_ovl_idx[{len(ovl_rows)}] = {{"
                + ",".join(str(r[0]) for r in ovl_rows) + "};\n")
        f.write(f"static const unsigned g_ovl_addr[{len(ovl_rows)}] = {{"
                + ",".join(f"0x{r[1]:05X}u" for r in ovl_rows) + "};\n")
        f.write(f"static const recomp_fn g_ovl_fn[{len(ovl_rows)}] = {{"
                + ",".join(r[2] for r in ovl_rows) + "};\n")
        f.write(f"#define N_OVL_FN {len(ovl_rows)}\n")
        f.write("static recomp_fn overlay_lookup(int idx, unsigned addr) {\n"
                "    int lo = 0, hi = N_OVL_FN;\n"
                "    while (lo < hi) {\n"
                "        int mid = (lo + hi) >> 1;\n"
                "        if (g_ovl_idx[mid] < idx || (g_ovl_idx[mid] == idx && g_ovl_addr[mid] < addr)) lo = mid + 1;\n"
                "        else hi = mid;\n"
                "    }\n"
                "    if (lo < N_OVL_FN && g_ovl_idx[lo] == idx && g_ovl_addr[lo] == addr) return g_ovl_fn[lo];\n"
                "    return 0;\n"
                "}\n\n")
        f.write("""
static int g_disp_trace = -1;
static int g_disp_depth = 0;
#define MAXMISS 4096
static unsigned g_miss[MAXMISS]; static int g_nmiss;
static int g_miss_ovl[MAXMISS];
static void note_miss(int ovl, unsigned addr) {
    for (int i = 0; i < g_nmiss; i++) if (g_miss[i] == addr && g_miss_ovl[i] == ovl) return;
    if (g_nmiss < MAXMISS) { g_miss[g_nmiss] = addr; g_miss_ovl[g_nmiss] = ovl; g_nmiss++; }
}
void recomp_dump_misses(const char *path) {
    int seen_here = g_nmiss;
    FILE *r = fopen(path, "r");
    if (r) {
        int ov; unsigned a; char line[128];
        while (fgets(line, sizeof line, r)) {
            if (sscanf(line, "%d %x", &ov, &a) == 2) note_miss(ov, a);
        }
        fclose(r);
    }
    FILE *f = fopen(path, "w"); if (!f) return;
    for (int i = 0; i < g_nmiss; i++) fprintf(f, "%d %05X\\n", g_miss_ovl[i], g_miss[i]);
    fclose(f);
    fprintf(stderr, "[disp] %d missed this run, %d on the list -> %s\\n",
            seen_here, g_nmiss, path);
}
int recomp_dispatch(CPU *cpu, unsigned seg, unsigned off) {
    unsigned addr = ((seg << 4) + off) & 0xFFFFF;
    if (g_disp_trace < 0) g_disp_trace = getenv("SIMEARTH_TRACE") ? 1 : 0;
    if (addr == 0) return 0;
    /* Generated far-call sites push 0xFFFF as their return sentinel; code
       that inspects its own far return address and jumps to it must not be
       treated as a real dispatch target. */
    if (off == 0xFFFF) return 0;
    if (runtime_dispatch_builtin(cpu, seg, off)) return 1;
    if (g_disp_trace && seg == 0xFFFF) { static int _c; if (_c++ < 3) recomp_debug_recent("disp FFFF"); }
    if (g_disp_depth > 400) { if (g_disp_trace) log_printf("[disp] depth cap\\n"); return 0; }
    int oidx = recomp_overlay_active(addr);
    if (oidx >= 0) {
        recomp_fn fn = overlay_lookup(oidx, addr);
        if (fn) {
            if (g_disp_trace) log_printf("[disp] ovl%d %05X -> %s\\n", oidx, addr, "(overlay)");
            g_disp_depth++; fn(cpu); g_disp_depth--; return 1;
        }
        note_miss(oidx, addr);
        if (g_disp_trace) { if (g_nmiss < 60) recomp_debug_recent("ovl miss"); log_printf("[disp] ovl%d MISS %04X:%04X lin=%05X\\n", oidx, seg, off, addr); }
        return 0;
    }
    for (int i = 0; i < N_DISP; i++)
        if (g_disp[i].addr == addr) {
            if (g_disp_trace) log_printf("[disp] %04X:%04X -> %s\\n", seg, off, "(resident)");
            g_disp_depth++; g_disp[i].fn(cpu); g_disp_depth--; return 1;
        }
    note_miss(-1, addr);
    if (g_disp_trace) { if (g_nmiss < 60) recomp_debug_recent("miss"); log_printf("[disp] MISS %04X:%04X lin=%05X\\n", seg, off, addr); }
    return 0;
}
void dispatch_near(CPU *cpu, unsigned seg, unsigned off) {
    if (recomp_dispatch(cpu, seg, off)) recomp_tail_drain(cpu);
    else cpu->sp += 2;
}
void dispatch_far(CPU *cpu, unsigned seg, unsigned off) {
    if (recomp_dispatch(cpu, seg, off)) recomp_tail_drain(cpu);
    else cpu->sp += 4;
}
""")
        for s in stubs:
            if s.startswith("far_"):
                parts = s.split("_")
                if len(parts) == 3:
                    try:
                        fs, fo = int(parts[1], 16), int(parts[2], 16)
                        f.write(f"void {s}(CPU *cpu) {{ dispatch_far(cpu, 0x{fs:X}, 0x{fo:X}); }}   /* dynamic far dispatch */\n")
                        continue
                    except ValueError:
                        pass
                f.write(f"void {s}(CPU *cpu) {{ cpu->sp += 4; }}\n")
            else:
                f.write(f"void {s}(CPU *cpu) {{ cpu->sp += 2; }}   /* unresolved near stub */\n")

    log.write(f"lifted resident={n_res_lifted} overlay={n_ovl_lifted} total={n_res_lifted+n_ovl_lifted}\n")
    log.write(f"symbols: {len(symbol_plan['symbols'])} "
              f"({symbol_plan['counts']['functions']} functions + "
              f"{symbol_plan['counts']['data']} data) in "
              f"{len(symbol_plan['modules'])} modules -> recomp_symbols.h/.c\n")
    log.write(f"chunks={nchunks} overrides(thunks)={len(overrides)} unresolved_stubs={len(stubs)} "
              f"lift_errors={len(lift_errors)}\n")
    for e in lift_errors:
        log.write(f"ERROR {e}\n")
    if stubs:
        log.write("stubs:\n" + "\n".join("  " + s for s in stubs[:80]) + "\n")
    rep_path.write_text(log.getvalue(), encoding="utf-8")
    print(log.getvalue())
    if lift_errors:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
