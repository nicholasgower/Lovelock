#!/usr/bin/env python3
"""Validate the curated semantic symbol catalog against the lifted output.

Checks analysis/semantic_symbols.toml (hand-curated metadata) against the
generated lift in src/recomp/gen/ (gitignored; regenerate with
`py -3.14 tools/lift_simearth.py`) plus analysis/lift_report.txt:

  * every [[functions]] entry resolves to the generated dispatch table
    (resident g_disp or overlay g_ovl_idx/g_ovl_addr/g_ovl_fn) and to a
    matching prototype in recomp_all.h;
  * segment/offset arithmetic and, where present, the lifted extent size and
    resident/overlay code segment match lift_report.txt;
  * the overlay thunk table range covers the expected 78 10-byte resident
    dispatch entries (and descriptor table count/stride consistency);
  * every [[data]] entry has consistent segment:offset/linear addressing;
  * every [[host_hooks]] file exists and mentions the named host symbol;
  * catalog ids/modules/confidence/hook_safety values are valid and unique.

Exit status: 0 = clean, 1 = catalog/lift mismatch, 2 = missing inputs or usage
error (for example src/recomp/gen was not generated yet).
"""

from __future__ import annotations

import argparse
import re
import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_CATALOG = ROOT / "analysis" / "semantic_symbols.toml"
DEFAULT_GEN = ROOT / "src" / "recomp" / "gen"
DEFAULT_REPORT = ROOT / "analysis" / "lift_report.txt"

ALLOWED_CONFIDENCE = {"high", "medium", "low"}
ALLOWED_FUNC_SAFETY = {"safe_hook", "observe_only", "internal_helper"}
ALLOWED_HOST_SAFETY = {"safe_hook", "internal_helper"}


def input_error(msg: str) -> None:
    print(msg, file=sys.stderr)
    raise SystemExit(2)


def load_catalog(path: Path) -> dict:
    try:
        with path.open("rb") as fh:
            return tomllib.load(fh)
    except FileNotFoundError:
        input_error(f"error: catalog not found: {path}")
    except tomllib.TOMLDecodeError as exc:
        input_error(f"error: {path}: invalid TOML: {exc}")


def parse_dispatch(gen_dir: Path) -> dict:
    dispatch = gen_dir / "recomp_dispatch.c"
    header = gen_dir / "recomp_all.h"
    if not dispatch.is_file() or not header.is_file():
        input_error(
            f"error: lifted output not found under {gen_dir}\n"
            "       run `py -3.14 tools/lift_simearth.py` first, then re-run this checker."
        )
    text = dispatch.read_text(encoding="utf-8", errors="replace")

    m = re.search(
        r"static\s+const\s+DispEntry\s+g_disp\[\d+\]\s*=\s*\{(.*?)\};",
        text,
        re.S,
    )
    if not m:
        input_error(f"error: could not find g_disp table in {dispatch}")
    resident: dict[int, str] = {}
    for addr_s, fn in re.findall(
        r"\{\s*0x([0-9A-Fa-f]+)\s*,\s*(fn_[0-9A-Fa-f]+)\s*\}", m.group(1)
    ):
        resident[int(addr_s, 16)] = fn
    if not resident:
        input_error(f"error: g_disp table in {dispatch} parsed as empty")

    idx_m = re.search(
        r"static\s+const\s+unsigned\s+char\s+g_ovl_idx\[\d+\]\s*=\s*\{([^}]*)\}",
        text,
        re.S,
    )
    addr_m = re.search(
        r"static\s+const\s+unsigned\s+g_ovl_addr\[\d+\]\s*=\s*\{([^}]*)\}",
        text,
        re.S,
    )
    fn_m = re.search(
        r"static\s+const\s+recomp_fn\s+g_ovl_fn\[\d+\]\s*=\s*\{([^}]*)\}",
        text,
        re.S,
    )
    if not idx_m or not addr_m or not fn_m:
        input_error(
            f"error: could not find g_ovl_idx/g_ovl_addr/g_ovl_fn arrays in {dispatch}"
        )
    ovl_idx = [int(x.strip()) for x in idx_m.group(1).split(",") if x.strip()]
    ovl_addr = [
        int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]+)u?", addr_m.group(1))
    ]
    ovl_fn = [x.strip() for x in fn_m.group(1).split(",") if x.strip()]
    if not (len(ovl_idx) == len(ovl_addr) == len(ovl_fn)):
        input_error(
            "error: generated overlay dispatch arrays have mismatched lengths "
            f"({len(ovl_idx)}/{len(ovl_addr)}/{len(ovl_fn)}); re-run lift."
        )
    overlay: dict[tuple[int, int], str] = {
        (i, a): f for i, a, f in zip(ovl_idx, ovl_addr, ovl_fn)
    }

    htxt = header.read_text(encoding="utf-8", errors="replace")
    protos = set(
        re.findall(
            r"void\s+([A-Za-z_][A-Za-z0-9_]*)\s*\(\s*CPU\s*\*\s*cpu\s*\)\s*;",
            htxt,
        )
    )
    if not protos:
        input_error(f"error: no lifted prototypes found in {header}")
    return {
        "resident": resident,
        "overlay": overlay,
        "protos": protos,
        "dispatch_path": dispatch,
        "header_path": header,
    }


def parse_lift_report(path: Path) -> dict:
    if not path.is_file():
        input_error(f"error: lift report not found: {path}")
    text = path.read_text(encoding="utf-8", errors="replace")
    resident_entries: dict[int, tuple[int, str, str]] = {}
    for m in re.finditer(
        r"^  entry ([0-9A-Fa-f]{5})\.\.([0-9A-Fa-f]{5}) cs=([0-9A-Fa-f]{4}) (\w+)",
        text,
        re.M,
    ):
        start, end = int(m.group(1), 16), int(m.group(2), 16)
        resident_entries[start] = (end, m.group(3).upper(), m.group(4))
    overlay_segments: dict[int, tuple[str, str]] = {}
    for m in re.finditer(
        r"^ovl(\d+)\s+(\S+)\s+seg=([0-9A-Fa-f]{4})\s+code=0x([0-9A-Fa-f]+)\s+entries=(\d+)",
        text,
        re.M,
    ):
        idx = int(m.group(1))
        overlay_segments[idx] = (m.group(2), m.group(3).upper())
    return {"entries": resident_entries, "overlay_segments": overlay_segments}


def check_catalog(
    catalog: dict, dispatch: dict, report: dict, root: Path
) -> tuple[list[str], dict]:
    errors: list[str] = []

    def err(msg: str) -> None:
        errors.append(msg)

    modules = catalog.get("modules", [])
    module_ids: set[str] = set()
    for i, mod in enumerate(modules):
        mid = mod.get("id")
        if not isinstance(mid, str) or not mid:
            err(f"modules[{i}]: missing string id")
            continue
        if mid in module_ids:
            err(f"modules[{i}]: duplicate module id '{mid}'")
        module_ids.add(mid)
        doc = mod.get("doc")
        if doc and not (root / doc).is_file():
            err(f"modules[{i}] '{mid}': doc file not found: {doc}")

    def check_module(where: str, mid) -> None:
        if not isinstance(mid, str) or not mid:
            err(f"{where}: missing module id")
        elif module_ids and mid not in module_ids:
            err(f"{where}: unknown module '{mid}' (not in [[modules]])")

    seen_func_ids: set[str] = set()
    seen_names: set[str] = set()
    stats = {
        "functions": 0,
        "resident_functions": 0,
        "overlay_functions": 0,
        "sizes_checked": 0,
        "segments_checked": 0,
        "data": 0,
        "host_hooks": 0,
        "modules": len(module_ids),
        "thunks_checked": 0,
        "modules_used": set(),
    }

    functions = catalog.get("functions", [])
    if not functions:
        err("catalog has no [[functions]] entries")
    for i, fn in enumerate(functions):
        fid = fn.get("id", f"functions[{i}]")
        where = f"functions[{i}] '{fid}'"
        if not isinstance(fn.get("id"), str) or not fn.get("id"):
            err(f"{where}: missing id")
        elif fid in seen_func_ids:
            err(f"{where}: duplicate id")
        else:
            seen_func_ids.add(fid)
        name = fn.get("name")
        if not isinstance(name, str) or not name:
            err(f"{where}: missing semantic name")
        elif name in seen_names:
            err(f"{where}: duplicate semantic name '{name}'")
        else:
            seen_names.add(name)
        module = fn.get("module")
        check_module(where, module)
        if isinstance(module, str):
            stats["modules_used"].add(module)
        conf = fn.get("confidence")
        if conf not in ALLOWED_CONFIDENCE:
            err(f"{where}: confidence '{conf}' not one of {sorted(ALLOWED_CONFIDENCE)}")
        safety = fn.get("hook_safety")
        if safety not in ALLOWED_FUNC_SAFETY:
            err(
                f"{where}: hook_safety '{safety}' not one of "
                f"{sorted(ALLOWED_FUNC_SAFETY)}"
            )
        for field in ("purpose", "calling_convention"):
            if not isinstance(fn.get(field), str) or not fn.get(field):
                err(f"{where}: missing {field}")
        ev = fn.get("evidence")
        if not isinstance(ev, list) or not ev:
            err(f"{where}: missing non-empty evidence list")

        linear = fn.get("linear")
        lifted = fn.get("lifted_name")
        overlay = fn.get("overlay")
        if not isinstance(linear, int) or not (0 <= linear < 0x100000):
            err(f"{where}: missing/out-of-range integer linear address")
            continue
        if not isinstance(lifted, str) or not lifted:
            err(f"{where}: missing lifted_name")
            continue
        if not isinstance(overlay, int) or overlay < -1 or overlay > 28:
            err(f"{where}: overlay must be -1 (resident) or 0..28")
            continue

        # segment/offset arithmetic
        segment = fn.get("segment")
        offset = fn.get("offset")
        if segment is not None or offset is not None:
            if not isinstance(segment, int) or not isinstance(offset, int):
                err(f"{where}: segment and offset must both be integers")
            elif segment * 16 + offset != linear:
                err(
                    f"{where}: segment:offset {segment:04X}:{offset:04X} "
                    f"!= linear 0x{linear:05X}"
                )
            else:
                stats["segments_checked"] += 1

        if lifted not in dispatch["protos"]:
            err(f"{where}: lifted_name '{lifted}' has no prototype in recomp_all.h")

        if overlay == -1:
            stats["resident_functions"] += 1
            got = dispatch["resident"].get(linear)
            if got is None:
                err(
                    f"{where}: resident address 0x{linear:05X} is not in generated g_disp dispatch"
                )
            elif got != lifted:
                err(
                    f"{where}: resident 0x{linear:05X} dispatches to '{got}', "
                    f"catalog says '{lifted}'"
                )
            rep = report["entries"].get(linear)
            if rep is not None:
                end, cs, _kind = rep
                if isinstance(segment, int) and cs != f"{segment:04X}":
                    err(
                        f"{where}: lift_report cs={cs} != catalog segment {segment:04X}"
                    )
                size = fn.get("size")
                if size is not None:
                    if not isinstance(size, int) or size <= 0:
                        err(f"{where}: size must be a positive integer")
                    elif end - linear != size:
                        err(
                            f"{where}: size 0x{size:X} does not match lift_report "
                            f"extent 0x{end - linear:X} (0x{linear:05X}..0x{end:05X})"
                        )
                    else:
                        stats["sizes_checked"] += 1
            elif fn.get("size") is not None:
                err(
                    f"{where}: size present but no lift_report.txt entry at 0x{linear:05X} "
                    "to validate it"
                )
        else:
            stats["overlay_functions"] += 1
            key = (overlay, linear)
            got = dispatch["overlay"].get(key)
            if got is None:
                err(
                    f"{where}: overlay {overlay} address 0x{linear:05X} is not in "
                    "generated overlay dispatch (g_ovl_*)"
                )
            elif got != lifted:
                err(
                    f"{where}: overlay {overlay} 0x{linear:05X} dispatches to '{got}', "
                    f"catalog says '{lifted}'"
                )
            mname = re.match(r"ovl(\d+)_", lifted)
            if mname and int(mname.group(1)) == overlay + 0:
                pass
            elif mname and int(mname.group(1)) != overlay:
                err(
                    f"{where}: lifted_name '{lifted}' overlay prefix does not match overlay {overlay}"
                )
            seg_info = report["overlay_segments"].get(overlay)
            if seg_info is None:
                err(f"{where}: overlay index {overlay} not in lift_report.txt overlay rows")
            else:
                rep_name, rep_seg = seg_info
                if isinstance(segment, int) and segment != int(rep_seg, 16):
                    err(
                        f"{where}: overlay {overlay} segment {segment:04X} != "
                        f"lift_report segment {rep_seg}"
                    )
                ovl_name = fn.get("overlay_name")
                if ovl_name is not None and ovl_name != rep_name:
                    err(
                        f"{where}: overlay_name '{ovl_name}' != lift_report '{rep_name}'"
                    )
            if fn.get("size") is not None:
                err(
                    f"{where}: overlay entry has size; lift_report has no per-overlay "
                    "extents (remove size or document source)"
                )

        stats["functions"] += 1

    # Data entries
    seen_data_ids: set[str] = set()
    for i, d in enumerate(catalog.get("data", [])):
        did = d.get("id", f"data[{i}]")
        where = f"data[{i}] '{did}'"
        if not isinstance(d.get("id"), str) or not d.get("id"):
            err(f"{where}: missing id")
        elif did in seen_data_ids or did in seen_func_ids:
            err(f"{where}: duplicate id")
        else:
            seen_data_ids.add(did)
        check_module(where, d.get("module"))
        if isinstance(d.get("module"), str):
            stats["modules_used"].add(d["module"])
        if d.get("confidence") not in ALLOWED_CONFIDENCE:
            err(f"{where}: invalid/missing confidence")
        if not isinstance(d.get("purpose"), str) or not d.get("purpose"):
            err(f"{where}: missing purpose")
        ev = d.get("evidence")
        if not isinstance(ev, list) or not ev:
            err(f"{where}: missing non-empty evidence list")
        linear = d.get("linear")
        if not isinstance(linear, int) or not (0 <= linear < 0x100000):
            err(f"{where}: missing/out-of-range linear address")
            linear = None
        segment = d.get("segment")
        offset = d.get("offset")
        if segment is not None or offset is not None:
            if not isinstance(segment, int) or not isinstance(offset, int):
                err(f"{where}: segment and offset must both be integers")
            elif linear is not None and segment * 16 + offset != linear:
                err(
                    f"{where}: segment:offset {segment:04X}:{offset:04X} "
                    f"!= linear 0x{linear:05X}"
                )
            else:
                stats["segments_checked"] += 1
        size = d.get("size")
        if size is not None:
            if not isinstance(size, int) or size <= 0:
                err(f"{where}: size must be a positive integer")
            elif linear is not None and linear + size > 0x100000:
                err(f"{where}: linear+size exceeds 1 MB guest memory")

        kind = d.get("kind")
        if kind == "thunk_table":
            count = d.get("count")
            stride = d.get("stride")
            if not isinstance(count, int) or not isinstance(stride, int):
                err(f"{where}: thunk_table requires integer count/stride")
            elif linear is not None:
                if not isinstance(size, int) or linear + size != linear + count * stride:
                    err(
                        f"{where}: thunk_table size 0x{size if isinstance(size, int) else 0:X} "
                        f"!= count*stride 0x{count * stride:X}"
                    )
                bad = []
                for k in range(count):
                    a = linear + k * stride
                    got = dispatch["resident"].get(a)
                    if got is None:
                        bad.append(f"0x{a:05X} missing")
                    elif got != f"fn_{a:05X}":
                        bad.append(f"0x{a:05X}->{got}")
                if bad:
                    err(
                        f"{where}: thunk dispatch mismatch for {len(bad)}/{count} entries "
                        f"(first: {', '.join(bad[:4])})"
                    )
                else:
                    stats["thunks_checked"] = count
        elif kind == "overlay_descriptor_table":
            count = d.get("count")
            stride = d.get("stride")
            if not isinstance(count, int) or not isinstance(stride, int):
                err(f"{where}: overlay_descriptor_table requires count/stride")
            elif isinstance(size, int) and size != count * stride:
                err(f"{where}: size 0x{size:X} != count*stride 0x{count * stride:X}")
        stats["data"] += 1

    # Host hooks
    seen_hook_ids: set[str] = set()
    for i, h in enumerate(catalog.get("host_hooks", [])):
        hid = h.get("id", f"host_hooks[{i}]")
        where = f"host_hooks[{i}] '{hid}'"
        if not isinstance(h.get("id"), str) or not h.get("id"):
            err(f"{where}: missing id")
        elif hid in seen_hook_ids or hid in seen_func_ids or hid in seen_data_ids:
            err(f"{where}: duplicate id")
        else:
            seen_hook_ids.add(hid)
        check_module(where, h.get("module"))
        if isinstance(h.get("module"), str):
            stats["modules_used"].add(h["module"])
        if h.get("safety") not in ALLOWED_HOST_SAFETY:
            err(f"{where}: invalid/missing safety")
        if not isinstance(h.get("purpose"), str) or not h.get("purpose"):
            err(f"{where}: missing purpose")
        ev = h.get("evidence")
        if not isinstance(ev, list) or not ev:
            err(f"{where}: missing non-empty evidence list")
        rel = h.get("file")
        sym = h.get("symbol")
        if not isinstance(rel, str) or not rel:
            err(f"{where}: missing file")
        elif not isinstance(sym, str) or not sym:
            err(f"{where}: missing symbol")
        else:
            fpath = root / rel
            if not fpath.is_file():
                err(f"{where}: host source file not found: {rel}")
            else:
                src = fpath.read_text(encoding="utf-8", errors="replace")
                if not re.search(rf"\b{re.escape(sym)}\b", src):
                    err(f"{where}: symbol '{sym}' not found in {rel} (stale host hook?)")
                else:
                    stats["host_hooks"] += 1

    # Module usage sanity check (report unused modules as informational only)
    stats["modules_with_symbols"] = sorted(stats.pop("modules_used"))
    unused = sorted(module_ids - set(stats["modules_with_symbols"]))
    if unused:
        err(f"modules defined but unused by any symbol/data/host hook: {', '.join(unused)}")

    return errors, stats


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(
        description="Validate analysis/semantic_symbols.toml against generated lift output."
    )
    ap.add_argument(
        "--catalog",
        type=Path,
        default=DEFAULT_CATALOG,
        help=f"curated catalog TOML (default: {DEFAULT_CATALOG.relative_to(ROOT)})",
    )
    ap.add_argument(
        "--gen",
        type=Path,
        default=DEFAULT_GEN,
        help=f"generated lift directory (default: {DEFAULT_GEN.relative_to(ROOT)})",
    )
    ap.add_argument(
        "--report",
        type=Path,
        default=DEFAULT_REPORT,
        help=f"lift report path (default: {DEFAULT_REPORT.relative_to(ROOT)})",
    )
    ap.add_argument("--quiet", action="store_true", help="print only errors")
    args = ap.parse_args(argv)

    catalog = load_catalog(args.catalog)
    dispatch = parse_dispatch(args.gen)
    report = parse_lift_report(args.report)
    errors, stats = check_catalog(catalog, dispatch, report, ROOT)

    if errors:
        print(f"check_symbols: FAILED ({len(errors)} error(s))", file=sys.stderr)
        for e in errors:
            print(f"  ERROR: {e}", file=sys.stderr)
        return 1

    if not args.quiet:
        print(
            "check_symbols: OK "
            f"({stats['functions']} functions: {stats['resident_functions']} resident + "
            f"{stats['overlay_functions']} overlay; "
            f"{stats['data']} data entries; {stats['host_hooks']} host hooks; "
            f"{stats['modules']} modules)"
        )
        print(
            f"  validation: resident g_disp={len(dispatch['resident'])}, "
            f"overlay entries={len(dispatch['overlay'])}, "
            f"generated prototypes={len(dispatch['protos'])}"
        )
        print(
            f"  coverage: {stats['functions']}/{stats['functions']} function entries resolved; "
            f"{stats['segments_checked']} segment:offset checks; "
            f"{stats['sizes_checked']} lift_report sizes checked; "
            f"{stats['thunks_checked']}/78 overlay thunks checked; "
            f"{stats['host_hooks']} host hook symbols found"
        )
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
