#!/usr/bin/env python3
"""Read-only validator for a dispatch-miss candidate.

Shows where a miss target lives (resident image or overlay section), the raw
bytes and decoded instructions (Capstone when available, raw hints otherwise),
whether it is already seeded in ``analysis/lift_misses.txt`` and a plausible
code vs data/bogus verdict.  It never edits miss lists, generated C, reports
or runs a lift/build.

Usage:
  py -3.14 tools/inspect_miss.py 5 2C8A0 --game-dir <SimEarth dir>
  py -3.14 tools/inspect_miss.py -1 3443F --game-dir <SimEarth dir> --json
  py -3.14 tools/inspect_miss.py --selftest

Exit status: 0 = inspected (even for a bad candidate), 2 = input error.
"""
from __future__ import annotations

import argparse
import json
import re
import struct
import sys
from pathlib import Path

HDR = 0x5200
OVL_DESC_SEG = 0x29D9
OVL_DESC_BASE = OVL_DESC_SEG * 16
OVL_COUNT_OFF = 0x89E
OVL_TABLE_OFF = 0x8A2
OVL_BASE_LINEAR = 0x2AD20
ROOT = Path(__file__).resolve().parent.parent
DEFAULT_MISSES = ROOT / "analysis" / "lift_misses.txt"
DEFAULT_GEN = ROOT / "src" / "recomp" / "gen" / "recomp_dispatch.c"


def _u16(data: bytes, off: int) -> int:
    return struct.unpack_from("<H", data, off)[0]


def parse_overlays(game_dir: Path) -> list[dict]:
    exe = game_dir / "SIMEARTH.EXE"
    if not exe.is_file():
        raise FileNotFoundError(f"SIMEARTH.EXE not found in {game_dir}")
    raw = exe.read_bytes()
    if len(raw) < 0x40:
        raise ValueError("SIMEARTH.EXE is too small")
    hdr = _u16(raw, 8) * 16
    if hdr != HDR:
        raise ValueError(f"unexpected MZ header size {hdr:#x} (expected {HDR:#x})")
    img = raw[hdr:]
    count = _u16(img, OVL_DESC_BASE + OVL_COUNT_OFF)
    if count > 128:
        raise ValueError(f"implausible overlay count {count}")
    out = []
    for k in range(count):
        off = OVL_DESC_BASE + OVL_TABLE_OFF + k * 16
        if off + 16 > len(img):
            break
        seg, p2, w4, _fl, size, relcnt, _field_c, oid = struct.unpack_from(
            "<8H", img, off)
        if seg == 0:
            break
        name_start = OVL_DESC_BASE + p2 + 1
        name_bytes = img[name_start:name_start + 16].split(b"\0", 1)[0]
        name = name_bytes.decode("ascii", "replace")
        path = game_dir / name
        if not path.is_file():
            raise FileNotFoundError(f"overlay file missing: {path}")
        blob = path.read_bytes()
        foff = w4 * 16
        rel_paras = (relcnt + 3) // 4
        code_off = foff + rel_paras * 16
        code_len = size * 16
        out.append({
            "idx": k, "id": oid, "name": name, "seg": seg,
            "base_linear": seg * 16, "file_off": foff,
            "code_off": code_off, "code_len": code_len,
            "blob_len": len(blob), "path": path,
        })
    return out


def locate_target(ovl_idx: int, linear: int, game_dir: Path) -> dict:
    info = {"overlay": ovl_idx, "linear": linear, "valid": False,
            "reason": None, "bytes": b"", "file_offset": None,
            "file": None, "section": None}
    if linear < 0 or linear > 0xFFFFF:
        info["reason"] = "linear address outside 20-bit guest memory"
        return info
    if ovl_idx < 0:
        exe = game_dir / "SIMEARTH.EXE"
        raw = exe.read_bytes()
        img_len = len(raw) - HDR
        limit = min(img_len, OVL_BASE_LINEAR)
        info["file"] = "SIMEARTH.EXE"
        info["file_offset"] = HDR + linear
        if linear >= limit:
            info["reason"] = f"resident address outside code range 0x00000..0x{limit:05X}"
            return info
        info["bytes"] = raw[HDR + linear:HDR + linear + 64]
        info["valid"] = True
        info["section"] = "resident"
        return info
    overlays = parse_overlays(game_dir)
    match = next((o for o in overlays if o["idx"] == ovl_idx), None)
    if match is None:
        info["reason"] = f"overlay index {ovl_idx} not found (have {len(overlays)})"
        return info
    info["section"] = f"{match['name']} section {ovl_idx} (seg 0x{match['seg']:04X})"
    info["file"] = match["name"]
    base = match["base_linear"]
    end = base + match["code_len"]
    if not (base <= linear < end):
        info["reason"] = (f"linear 0x{linear:05X} outside {match['name']} section "
                          f"{ovl_idx} code 0x{base:05X}..0x{end:05X}")
        return info
    off = match["code_off"] + (linear - base)
    info["file_offset"] = off
    blob = match["path"].read_bytes()
    info["bytes"] = blob[off:off + 64]
    info["valid"] = True
    return info


def decode_bytes(raw: bytes, linear: int, count: int = 32) -> dict:
    raw = raw[:max(1, count)]
    try:
        from capstone import Cs, CS_ARCH_X86, CS_MODE_16  # type: ignore
        md = Cs(CS_ARCH_X86, CS_MODE_16)
        insns = []
        for ins in md.disasm(raw, linear):
            insns.append({
                "address": f"0x{ins.address:05X}",
                "bytes": ins.bytes.hex(),
                "mnemonic": ins.mnemonic,
                "op_str": ins.op_str,
            })
        return {"backend": "capstone", "instructions": insns,
                "hex": raw.hex(), "raw_bytes": raw}
    except Exception:
        return {"backend": "raw", "instructions": [], "hex": raw.hex(),
                "raw_bytes": raw}


def heuristic_hints(raw: bytes, decoded: dict) -> list[str]:
    hints = []
    for ins in decoded.get("instructions", []):
        mn = ins["mnemonic"].lower()
        if mn in ("retf", "ret", "iret", "hlt"):
            hints.append(f"terminator: {ins['mnemonic']} {ins['op_str']}".strip())
        if mn in ("pop", "lcall", "call", "jmp") and ins["op_str"]:
            hints.append(f"control/epilogue: {ins['mnemonic']} {ins['op_str']}")
    if decoded.get("backend") == "raw" and raw:
        if 0xCB in raw[:16]:
            hints.append("raw hint: retf (CB)")
        if 0x5D in raw[:16]:
            hints.append("raw hint: pop bp (5D)")
        if 0x9A in raw[:16]:
            hints.append("raw hint: lcall (9A)")
        if raw[:1] in (b"\xE8", b"\xE9", b"\xEB"):
            hints.append("raw hint: call/jmp opcode")
    # Keep the summary bounded and de-duplicated.
    seen = set()
    out = []
    for h in hints:
        if h not in seen:
            seen.add(h)
            out.append(h)
    return out[:8]


def read_miss_seeds(path: Path) -> list[tuple[int, int]]:
    seeds = []
    if not path.is_file():
        return seeds
    for raw in path.read_text(encoding="utf-8", errors="replace").splitlines():
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        parts = line.split()
        if len(parts) < 2:
            continue
        try:
            seeds.append((int(parts[0], 10), int(parts[1], 16)))
        except ValueError:
            continue
    return seeds


def generated_has_target(path: Path, linear: int) -> bool | None:
    if not path.is_file():
        return None
    text = path.read_text(encoding="utf-8", errors="replace")
    needles = (f"0x{linear:05X}", f"0x{linear:05x}", f"{linear:05X}", f"{linear:05x}")
    return any(n in text for n in needles)


def inspect_target(ovl_idx: int, linear: int, game_dir: Path,
                   misses_path: Path = DEFAULT_MISSES,
                   gen_path: Path = DEFAULT_GEN, count: int = 32) -> dict:
    located = locate_target(ovl_idx, linear, game_dir)
    decoded = decode_bytes(located["bytes"], linear, count) if located["valid"] else {
        "backend": "none", "instructions": [], "hex": "", "raw_bytes": b""}
    raw = decoded.get("raw_bytes", b"")
    hints = heuristic_hints(raw, decoded) if located["valid"] else []
    seeds = read_miss_seeds(misses_path)
    seeded = (ovl_idx, linear) in seeds
    generated = generated_has_target(gen_path, linear)
    verdict = "bogus/invalid"
    reasons = []
    if not located["valid"]:
        verdict = "bogus/invalid"
        reasons.append(located["reason"] or "target outside loaded code")
    elif not raw:
        verdict = "zero/data"
        reasons.append("no bytes at target")
    elif all(b == 0 for b in raw):
        verdict = "zero/data"
        reasons.append("target bytes are all zero")
    elif raw[0] in (0x00, 0xFF) and all(b in (0x00, 0xFF) for b in raw[:8]):
        verdict = "data-suspect"
        reasons.append("leading bytes look like padding/data, not code")
    else:
        verdict = "candidate-code"
        reasons.append("target is inside a loaded code range and has non-zero bytes")
    if seeded:
        reasons.append("already present in analysis/lift_misses.txt")
    if generated is True:
        reasons.append("address appears in generated dispatch table")
    elif generated is False:
        reasons.append("address not found in generated dispatch table")
    return {
        "overlay": ovl_idx, "linear": linear, "verdict": verdict,
        "located": {k: v for k, v in located.items() if k != "bytes"},
        "bytes_hex": raw.hex(), "decoded": decoded, "hints": hints,
        "seeded": seeded, "generated_dispatch": generated,
        "reasons": reasons,
    }


def print_result(result: dict) -> None:
    loc = result["located"]
    print(f"MISS candidate: overlay={result['overlay']} linear=0x{result['linear']:05X}")
    print(f"  verdict: {result['verdict']}")
    print(f"  location: {loc.get('section') or loc.get('reason')}")
    if loc.get("valid"):
        print(f"  file: {loc.get('file')} offset=0x{loc.get('file_offset'):X}")
        print(f"  bytes: {result['bytes_hex'] or '(none)'}")
        if result["decoded"]["instructions"]:
            for ins in result["decoded"]["instructions"][:12]:
                print(f"    {ins['address']}: {ins['bytes']:<20} "
                      f"{ins['mnemonic']} {ins['op_str']}".rstrip())
        else:
            print(f"  decode: raw fallback ({result['decoded']['backend']})")
        if result["hints"]:
            print("  hints: " + "; ".join(result["hints"]))
    print(f"  seeded={result['seeded']} generated_dispatch={result['generated_dispatch']}")
    for r in result["reasons"]:
        print(f"  - {r}")


def selftest() -> int:
    import tempfile
    failures = 0
    checks = 0

    def need(cond: bool, msg: str) -> None:
        nonlocal failures, checks
        checks += 1
        if not cond:
            failures += 1
            print(f"FAIL selftest: {msg}")

    code = bytes.fromhex("9a e8 01 92 16 fe 0e cc 7f 5d cb")
    dec = decode_bytes(code, 0x2C8A0)
    hints = heuristic_hints(code, dec)
    need(any("retf" in h.lower() or "CB" in h for h in hints), "retf hint")
    need(any("pop bp" in h.lower() or "5D" in h for h in hints), "pop bp hint")
    need(any("lcall" in h.lower() or "9A" in h for h in hints), "lcall hint")

    with tempfile.TemporaryDirectory() as td:
        game = Path(td)
        image = bytearray(HDR + 0x5E000)
        struct.pack_into("<H", image, 0, 0x5A4D)
        struct.pack_into("<H", image, 8, HDR // 16)
        struct.pack_into("<H", image, HDR + OVL_DESC_BASE + OVL_COUNT_OFF, 1)
        name_off = 0x1000
        image[HDR + OVL_DESC_BASE + name_off + 1:HDR + OVL_DESC_BASE + name_off + 11] = b"GLOBE.OVL\0"
        struct.pack_into("<8H", image, HDR + OVL_DESC_BASE + OVL_TABLE_OFF,
                         0x2C6A, name_off, 0x100, 0, 0x30, 1, 0, 5)
        (game / "SIMEARTH.EXE").write_bytes(bytes(image))
        blob = bytearray(0x1010 + 0x300)
        blob[0x1010 + 0x200:0x1010 + 0x200 + len(code)] = code
        (game / "GLOBE.OVL").write_bytes(bytes(blob))
        res = inspect_target(0, 0x2C8A0, game, misses_path=Path(td) / "none.txt",
                             gen_path=Path(td) / "none.c")
        need(res["verdict"] == "candidate-code", "synthetic overlay target candidate")
        need(res["located"]["valid"] and res["located"]["file_offset"] == 0x1210,
             "synthetic overlay file offset")
        need(res["seeded"] is False and res["generated_dispatch"] is None,
             "missing seed/generated files are reported")
        bad = inspect_target(-1, 0x3443F, game,
                             misses_path=Path(td) / "none.txt",
                             gen_path=Path(td) / "none.c")
        need(bad["verdict"] == "bogus/invalid", "resident bogus target rejected")
        zero = inspect_target(0, 0x2C6A0, game,
                              misses_path=Path(td) / "none.txt",
                              gen_path=Path(td) / "none.c")
        need(zero["verdict"] == "zero/data", "zero-filled target flagged")

    print(f"inspect_miss selftest: {'OK' if failures == 0 else 'FAILED'} "
          f"({checks - failures}/{checks})")
    return 1 if failures else 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("overlay", nargs="?", type=int, help="overlay index, or -1 for resident")
    ap.add_argument("linear", nargs="?", help="linear address (hex, e.g. 2C8A0)")
    ap.add_argument("--game-dir", default=__import__("os").environ.get("SIMEARTH_DIR", ""),
                    help="SimEarth game directory")
    ap.add_argument("--file", type=Path, default=None,
                    help="optional dispatch_misses.txt to cross-check")
    ap.add_argument("--gen-dir", type=Path, default=DEFAULT_GEN,
                    help="generated dispatch source (default: src/recomp/gen/recomp_dispatch.c)")
    ap.add_argument("--bytes", type=int, default=32, help="bytes to decode (1..64)")
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--selftest", action="store_true")
    args = ap.parse_args(argv)
    if args.selftest:
        return selftest()
    if args.overlay is None or args.linear is None:
        ap.error("give OVERLAY LINEAR, or --selftest")
    if not args.game_dir:
        ap.error("--game-dir is required (or set SIMEARTH_DIR)")
    try:
        linear = int(args.linear, 16)
    except ValueError:
        ap.error(f"invalid hex linear address: {args.linear!r}")
    if not (1 <= args.bytes <= 64):
        ap.error("--bytes must be 1..64")
    game_dir = Path(args.game_dir)
    try:
        result = inspect_target(args.overlay, linear, game_dir,
                                misses_path=DEFAULT_MISSES,
                                gen_path=args.gen_dir,
                                count=args.bytes)
        if args.file:
            listed = (args.overlay, linear) in parse_misses_file(args.file)
            result["in_miss_file"] = listed
            result["miss_file"] = str(args.file)
    except (OSError, ValueError, FileNotFoundError) as exc:
        print(f"inspect_miss: {exc}", file=sys.stderr)
        return 2
    if args.json:
        print(json.dumps(result, indent=2, sort_keys=True))
    else:
        print_result(result)
        if args.file:
            print(f"  in {args.file}: {result.get('in_miss_file')}")
    return 0


def parse_misses_file(path: Path) -> list[tuple[int, int]]:
    return read_miss_seeds(path)


if __name__ == "__main__":
    raise SystemExit(main())
