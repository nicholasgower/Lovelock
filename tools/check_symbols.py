#!/usr/bin/env python3
"""Validate the curated semantic symbol catalog and generated metadata.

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
  * generated recomp_symbols.h/.c exist, are integrated via recomp_all.h and
    match the catalog (symbol/module IDs, macros, addresses, sizes, modules);
  * runtime-referenced SIMEARTH_SYM_* constants resolve to catalog symbols;
  * catalog ids/modules/confidence/hook_safety values are valid and unique.

`--selftest` runs focused negative/positive drift checks in temporary
directories (no game files or lift output needed): stale catalog, stale
generated header/table, missing generated metadata, and unresolvable required
runtime-referenced symbols.

Exit status: 0 = clean, 1 = catalog/lift/metadata mismatch, 2 = missing inputs
or usage error (for example src/recomp/gen was not generated yet).
"""

from __future__ import annotations

import argparse
import contextlib
import io
import re
import sys
import tempfile
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TOOLS = Path(__file__).resolve().parent
if str(TOOLS) not in sys.path:
    sys.path.insert(0, str(TOOLS))
import symbol_metadata  # noqa: E402

DEFAULT_CATALOG = ROOT / "analysis" / "semantic_symbols.toml"
DEFAULT_GEN = ROOT / "src" / "recomp" / "gen"
DEFAULT_REPORT = ROOT / "analysis" / "lift_report.txt"

ALLOWED_CONFIDENCE = {"high", "medium", "low"}
ALLOWED_FUNC_SAFETY = {"safe_hook", "observe_only", "internal_helper"}
ALLOWED_HOST_SAFETY = {"safe_hook", "internal_helper"}

# Generated symbol constants that the host runtime relies on.  They must exist
# in the catalog/emitted macro set and still be referenced by host sources.
REQUIRED_RUNTIME_REFS = (
    ("mz_entry", "SEGMENT"),
    ("mz_entry", "OFFSET"),
    ("copyprotect_question_builder", "SEGMENT"),
    ("copyprotect_answer_compare", "LIFTED_NAME"),
    ("overlay_descriptor_count", "OFFSET"),
    ("overlay_descriptor_table", "SEGMENT"),
    ("overlay_descriptor_table", "OFFSET"),
)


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
    # Collect each lifted function's actual entry CS segment from generated C
    # bodies (multi-segment overlays such as SIM.OVL contain functions whose CS
    # differs from the overlay file section-load base reported in lift_report).
    function_cs: dict[str, int] = {}
    for src in sorted(gen_dir.glob("recomp_*.c")):
        if src.name in ("recomp_dispatch.c", "recomp_symbols.c"):
            continue
        stext = src.read_text(encoding="utf-8", errors="replace")
        for fm in re.finditer(
            r"void\s+([A-Za-z_][A-Za-z0-9_]*)\s*\(\s*CPU\s*\*\s*cpu\s*\)\s*\{\s*\n"
            r"\s*cpu->cs\s*=\s*(?:SEG_([0-9A-Fa-f]+)|0x([0-9A-Fa-f]+))\s*;",
            stext,
        ):
            hex_cs = fm.group(2) or fm.group(3)
            name = fm.group(1)
            # lift_simearth wraps public entries around a static *_impl body;
            # accept both the wrapped and legacy direct-body forms.
            if name.endswith("_impl") and name[:-5] in protos:
                name = name[:-5]
            function_cs[name] = int(hex_cs, 16)
    return {
        "resident": resident,
        "overlay": overlay,
        "protos": protos,
        "function_cs": function_cs,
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
                actual_cs = dispatch.get("function_cs", {}).get(lifted)
                if actual_cs is not None:
                    if isinstance(segment, int) and segment != actual_cs:
                        err(
                            f"{where}: overlay {overlay} segment {segment:04X} != "
                            f"generated lifted cs {actual_cs:04X}"
                        )
                elif isinstance(segment, int) and segment != int(rep_seg, 16):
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


_C_TOKEN_RE = re.compile(
    r'"(?:\\.|[^"\\])*"|\(-?\d+\)|0x[0-9A-Fa-f]+[uUlL]*|'
    r'[A-Za-z_][A-Za-z0-9_]*|-?\d+[uUlL]*'
)


def _tokenize_c_row(content: str) -> tuple[list[str], str]:
    tokens = _C_TOKEN_RE.findall(content)
    leftover = _C_TOKEN_RE.sub("", content)
    leftover = leftover.replace(",", "").strip()
    return tokens, leftover


def _extract_table_rows(text: str, pattern: str, what: str,
                        errors: list[str]) -> list[list[str]]:
    m = re.search(pattern, text, re.S)
    if not m:
        errors.append(
            f"generated recomp_symbols.c is missing the {what} table "
            "(catalog/generated metadata mismatch; re-run lift)"
        )
        return []
    rows: list[list[str]] = []
    for line in m.group(1).splitlines():
        s = line.strip()
        if not s:
            continue
        if not (s.startswith("{") and (s.endswith("},") or s.endswith("}"))):
            errors.append(f"generated recomp_symbols.c {what} row {len(rows)} is malformed")
            return rows
        content = s[1:].strip()
        if content.endswith(","):
            content = content[:-1].strip()
        if content.endswith("}"):
            content = content[:-1].strip()
        tokens, leftover = _tokenize_c_row(content)
        if leftover:
            errors.append(
                f"generated recomp_symbols.c {what} row {len(rows)} has unparsed text: {leftover!r}"
            )
            return rows
        rows.append(tokens)
    return rows


def _check_table_rows(actual: list[list[str]], expected: list[list[str]],
                      field_names: list[str], what: str,
                      errors: list[str]) -> None:
    if len(actual) != len(expected):
        errors.append(
            f"generated recomp_symbols.c {what} table has {len(actual)} rows, "
            f"catalog has {len(expected)} (stale/missing generated metadata)"
        )
    for i in range(min(len(actual), len(expected))):
        if actual[i] == expected[i]:
            continue
        label = expected[i][0] if expected[i] else f"row {i}"
        if len(actual[i]) != len(expected[i]):
            errors.append(
                f"generated recomp_symbols.c {what} row {label} has "
                f"{len(actual[i])} fields, expected {len(expected[i])}"
            )
            continue
        for field, av, ev in zip(field_names, actual[i], expected[i]):
            if av != ev:
                errors.append(
                    f"generated recomp_symbols.c {what} row {label} field "
                    f"'{field}': catalog expects {ev}, generated has {av}"
                )


def _parse_enum(text: str, name: str):
    m = re.search(r"enum\s+" + re.escape(name) + r"\s*\{(.*?)\}", text, re.S)
    if not m:
        return None
    entries = []
    for raw in m.group(1).split(","):
        s = raw.strip()
        if not s:
            continue
        mm = re.match(r"([A-Za-z_][A-Za-z0-9_]*)(?:\s*=\s*(-?\d+))?$", s)
        if not mm:
            return None
        entries.append((mm.group(1), int(mm.group(2)) if mm.group(2) is not None else None))
    return entries


def check_generated_metadata(gen_dir: Path, plan: dict, root: Path) -> tuple[list[str], dict]:
    errors: list[str] = []
    header_path = gen_dir / symbol_metadata.HEADER_NAME
    source_path = gen_dir / symbol_metadata.SOURCE_NAME
    if not header_path.is_file():
        input_error(
            f"error: generated symbol metadata missing: {header_path}\n"
            "       run `py -3.14 tools/lift_simearth.py` to regenerate recomp_symbols.h/.c"
        )
    if not source_path.is_file():
        input_error(
            f"error: generated symbol metadata missing: {source_path}\n"
            "       run `py -3.14 tools/lift_simearth.py` to regenerate recomp_symbols.h/.c"
        )
    header_text = header_path.read_text(encoding="utf-8", errors="replace")
    source_text = source_path.read_text(encoding="utf-8", errors="replace")

    all_defines: dict[str, str] = {}
    for m in re.finditer(r"^#define\s+([A-Za-z_][A-Za-z0-9_]*)\s+(.+?)\s*$",
                         header_text, re.M):
        all_defines[m.group(1)] = m.group(2).strip()
    actual_macros = {
        k: v for k, v in all_defines.items() if k.startswith("SIMEARTH_SYM_")
    }
    expected_macros = plan["macros"]
    for name in sorted(set(expected_macros) - set(actual_macros)):
        errors.append(
            f"generated recomp_symbols.h is missing catalog macro {name} "
            "(stale generated metadata)"
        )
    for name in sorted(set(actual_macros) - set(expected_macros)):
        errors.append(
            f"generated recomp_symbols.h has unexpected macro {name} not in catalog"
        )
    for name in sorted(set(expected_macros) & set(actual_macros)):
        if actual_macros[name] != expected_macros[name]:
            errors.append(
                f"generated recomp_symbols.h macro {name}: catalog expects "
                f"{expected_macros[name]}, generated has {actual_macros[name]}"
            )
    if all_defines.get("RECOMP_SYMBOLS_SCHEMA") != str(plan["schema"]):
        errors.append(
            "generated recomp_symbols.h RECOMP_SYMBOLS_SCHEMA mismatch: "
            f"expected {plan['schema']}, got {all_defines.get('RECOMP_SYMBOLS_SCHEMA')!r}"
        )
    expected_date = symbol_metadata.c_string(plan["catalog_date"])
    if all_defines.get("RECOMP_SYMBOLS_CATALOG_DATE") != expected_date:
        errors.append(
            "generated recomp_symbols.h RECOMP_SYMBOLS_CATALOG_DATE mismatch: "
            f"expected {expected_date}, got {all_defines.get('RECOMP_SYMBOLS_CATALOG_DATE')!r}"
        )

    expected_mod_enum = [(m["macro"], m["index"]) for m in plan["modules"]] + [
        ("RECOMP_SYM_MODULE_COUNT", None)
    ]
    actual_mod_enum = _parse_enum(header_text, "recomp_symbol_module_id")
    if actual_mod_enum is None:
        errors.append("generated recomp_symbols.h missing/invalid enum recomp_symbol_module_id")
    elif actual_mod_enum != expected_mod_enum:
        diff = next(
            ((i, a, e) for i, (a, e) in enumerate(zip(actual_mod_enum, expected_mod_enum)) if a != e),
            (min(len(actual_mod_enum), len(expected_mod_enum)), None, None),
        )
        errors.append(
            "generated recomp_symbols.h enum recomp_symbol_module_id mismatch "
            f"at index {diff[0]}: expected {diff[2]}, generated {diff[1]}"
        )

    expected_sym_enum = [(s["enum_name"], s["index"]) for s in plan["symbols"]] + [
        ("RECOMP_SYM_ID_COUNT", None)
    ]
    actual_sym_enum = _parse_enum(header_text, "recomp_symbol_id")
    if actual_sym_enum is None:
        errors.append("generated recomp_symbols.h missing/invalid enum recomp_symbol_id")
    elif actual_sym_enum != expected_sym_enum:
        diff = next(
            ((i, a, e) for i, (a, e) in enumerate(zip(actual_sym_enum, expected_sym_enum)) if a != e),
            (min(len(actual_sym_enum), len(expected_sym_enum)), None, None),
        )
        errors.append(
            "generated recomp_symbols.h enum recomp_symbol_id mismatch "
            f"at index {diff[0]}: expected {diff[2]}, generated {diff[1]}"
        )

    actual_modules = _extract_table_rows(
        source_text,
        r"const\s+RecompSymbolModule\s+g_recomp_symbol_modules\[\]\s*=\s*\{(.*?)\n\};",
        "module",
        errors,
    )
    _check_table_rows(
        actual_modules,
        [m["row_tokens"] for m in plan["modules"]],
        symbol_metadata.MODULE_FIELDS,
        "module",
        errors,
    )
    actual_symbols = _extract_table_rows(
        source_text,
        r"const\s+RecompSymbol\s+g_recomp_symbols\[\]\s*=\s*\{(.*?)\n\};",
        "symbol",
        errors,
    )
    _check_table_rows(
        actual_symbols,
        [s["row_tokens"] for s in plan["symbols"]],
        symbol_metadata.SYMBOL_FIELDS,
        "symbol",
        errors,
    )

    for count_name, expected_count in (
        ("g_recomp_symbol_module_count", len(plan["modules"])),
        ("g_recomp_symbol_count", len(plan["symbols"])),
    ):
        m = re.search(
            rf"const\s+unsigned\s+{count_name}\s*=\s*(\d+)\s*;", source_text
        )
        if not m:
            errors.append(f"generated recomp_symbols.c missing {count_name}")
        elif int(m.group(1)) != expected_count:
            errors.append(
                f"generated recomp_symbols.c {count_name} is {m.group(1)}, "
                f"catalog expects {expected_count}"
            )

    all_h = gen_dir / "recomp_all.h"
    if not all_h.is_file() or not re.search(
        r'#include\s+"recomp_symbols\.h"', all_h.read_text(encoding="utf-8", errors="replace")
    ):
        errors.append(
            "generated recomp_all.h does not include recomp_symbols.h "
            "(run lift to regenerate build-integrated metadata)"
        )

    runtime_c = root / "src" / "recomp" / "runtime16.c"
    if runtime_c.is_file():
        rt_text = runtime_c.read_text(encoding="utf-8", errors="replace")
        if not re.search(r'#include\s+"recomp_symbols\.h"', rt_text):
            errors.append(
                "src/recomp/runtime16.c does not include generated recomp_symbols.h"
            )

    refs: dict[str, set[str]] = {}
    src_root = root / "src"
    if src_root.is_dir():
        for path in sorted(src_root.rglob("*")):
            if path.suffix not in (".c", ".h") or not path.is_file():
                continue
            rel = path.relative_to(root).as_posix()
            if rel.startswith("src/recomp/gen/"):
                continue
            text = path.read_text(encoding="utf-8", errors="replace")
            for name in re.findall(r"\bSIMEARTH_SYM_[A-Za-z0-9_]+\b", text):
                refs.setdefault(name, set()).add(rel)
    for name in sorted(refs):
        if name not in expected_macros:
            errors.append(
                f"runtime reference {name} in {', '.join(sorted(refs[name]))} "
                "does not resolve to generated symbol metadata"
            )
    for sid, field in REQUIRED_RUNTIME_REFS:
        macro = f"SIMEARTH_SYM_{sid.upper()}_{field}"
        if macro not in expected_macros:
            errors.append(
                f"required runtime symbol {macro} is missing from catalog/generated metadata"
            )
        elif macro not in refs:
            errors.append(
                f"required runtime symbol {macro} is no longer referenced by src/ host sources"
            )

    return errors, {
        "metadata_symbols": len(plan["symbols"]),
        "metadata_modules": len(plan["modules"]),
        "runtime_symbol_refs": len(refs),
        "required_runtime_refs": len(REQUIRED_RUNTIME_REFS),
    }


def check_save_contract(catalog: dict) -> tuple[list[str], dict]:
    """Cross-check catalog save_format/data entries against tools/save_format.py."""
    errors: list[str] = []

    def err(msg: str) -> None:
        errors.append(msg)

    try:
        import save_format as sf  # type: ignore
    except Exception as exc:  # pragma: no cover - import failure is a real drift
        return [f"could not import tools/save_format.py: {exc}"], {"save_contract_checks": 0}

    contract = catalog.get("save_format")
    if not isinstance(contract, dict):
        return ["catalog has no [save_format] section to cross-check"], {"save_contract_checks": 0}

    checks = 0

    def eq(label: str, actual, expected) -> None:
        nonlocal checks
        checks += 1
        if actual != expected:
            err(f"save contract drift: {label}: catalog/helper {actual!r} != expected {expected!r}")

    table = list(sf.CHUNKS)
    total = sum(c * e for _seg, _off, c, e in table)
    zero_ids = [i for i, (_s, _o, c, e) in enumerate(table) if c * e == 0]
    eq("save_format.py total", total, sf.EXPECTED_SIZE)
    eq("complete_size_bytes", contract.get("complete_size_bytes"), sf.EXPECTED_SIZE)
    eq("chunk_count (body records after header)", contract.get("chunk_count"), len(table) - 1)
    eq("table_records", contract.get("table_records"), len(table))
    eq("table_record_bytes", contract.get("table_record_bytes"), 8)
    eq("zero_length_chunk_ids", contract.get("zero_length_chunk_ids"), zero_ids)
    eq("header_size_bytes", contract.get("header_size_bytes"), sf.HEADER_SIZE)
    eq("header_segment", contract.get("header_segment"), sf.DGROUP_SEG)
    eq("header_offset", contract.get("header_offset"), sf.HEADER_DGROUP_OFF)
    eq("header_linear", contract.get("header_linear"), sf.DGROUP_LIN + sf.HEADER_DGROUP_OFF)
    eq("header_signature_offset", contract.get("header_signature_offset"), sf.HEADER_SIGNATURE_OFF)
    eq("header_signature", contract.get("header_signature"),
       sf.HEADER_SIGNATURE.decode("ascii"))
    eq("planet_name_offset", contract.get("planet_name_offset"), sf.HEADER_NAME_OFF)
    eq("planet_name_bytes", contract.get("planet_name_bytes"), sf.HEADER_NAME_LEN)
    eq("table_segment", contract.get("table_segment"), sf.DGROUP_SEG)
    eq("table_offset", contract.get("table_offset"), sf.TABLE_DGROUP_OFF)
    eq("table_linear", contract.get("table_linear"), sf.DGROUP_LIN + sf.TABLE_DGROUP_OFF)
    eq("first table record", table[0], (sf.DGROUP_SEG, sf.HEADER_DGROUP_OFF, 128, 1))
    eq("header template size", contract.get("header_size_bytes"), len(table) and 128)
    checks += 1
    if not table:
        err("save_format.py CHUNKS table is empty")

    data_by_id = {d.get("id"): d for d in catalog.get("data", []) if isinstance(d, dict)}
    fn_ids = {f.get("id") for f in catalog.get("functions", []) if isinstance(f, dict)}
    for field, fid in (("writer_function", contract.get("writer_function")),
                       ("loader_function", contract.get("loader_function"))):
        checks += 1
        if fid not in fn_ids:
            err(f"save contract drift: save_format.{field} '{fid}' is not a catalog function")

    header_entry = data_by_id.get("save_header_template")
    if header_entry is None:
        err("save contract drift: catalog missing data entry 'save_header_template'")
    else:
        eq("save_header_template linear", header_entry.get("linear"),
           sf.DGROUP_LIN + sf.HEADER_DGROUP_OFF)
        eq("save_header_template segment", header_entry.get("segment"), sf.DGROUP_SEG)
        eq("save_header_template offset", header_entry.get("offset"), sf.HEADER_DGROUP_OFF)
        eq("save_header_template size", header_entry.get("size"), sf.HEADER_SIZE)

    table_entry = data_by_id.get("save_chunk_table")
    if table_entry is None:
        err("save contract drift: catalog missing data entry 'save_chunk_table'")
    else:
        eq("save_chunk_table linear", table_entry.get("linear"),
           sf.DGROUP_LIN + sf.TABLE_DGROUP_OFF)
        eq("save_chunk_table segment", table_entry.get("segment"), sf.DGROUP_SEG)
        eq("save_chunk_table offset", table_entry.get("offset"), sf.TABLE_DGROUP_OFF)
        eq("save_chunk_table size", table_entry.get("size"), len(table) * 8)
        eq("save_chunk_table count", table_entry.get("count"), len(table))

    # Verified grid/layout/state contract (save_format.py constants).
    pg = sf.PRIMARY_GRID
    bg = sf.CELL_BYTE_GRID
    cg = sf.COARSE_GRID
    eq("primary_grid_chunk", contract.get("primary_grid_chunk"), pg["chunk"])
    eq("primary_grid_width", contract.get("primary_grid_width"), pg["width"])
    eq("primary_grid_height", contract.get("primary_grid_height"), pg["height"])
    eq("cell_byte_grid_chunk", contract.get("cell_byte_grid_chunk"), bg["chunk"])
    eq("cell_byte_grid_width", contract.get("cell_byte_grid_width"), bg["width"])
    eq("cell_byte_grid_height", contract.get("cell_byte_grid_height"), bg["height"])
    eq("coarse_grid_chunks", contract.get("coarse_grid_chunks"), list(sf.COARSE_GRID_CHUNKS))
    eq("coarse_grid_width", contract.get("coarse_grid_width"), cg["width"])
    eq("coarse_grid_height", contract.get("coarse_grid_height"), cg["height"])
    eq("map_layer_selector_segment", contract.get("map_layer_selector_segment"), sf.MAP_LAYER_SELECTOR["segment"])
    eq("map_layer_selector_offset", contract.get("map_layer_selector_offset"), sf.MAP_LAYER_SELECTOR["offset"])
    eq("map_layer_chunk_map", contract.get("map_layer_chunk_map"),
       {str(k): v for k, v in sf.MAP_LAYER_CHUNKS.items()})
    eq("map_hide_ocean_offset", contract.get("map_hide_ocean_offset"), sf.MAP_HIDE_OCEAN["offset"])
    eq("sea_level_word_offset", contract.get("sea_level_word_offset"), sf.SEA_LEVEL_WORD["offset"])
    eq("sea_level_base_offset", contract.get("sea_level_base_offset"), sf.SEA_LEVEL_BASE_WORD["offset"])
    eq("sea_level_offset_offset", contract.get("sea_level_offset_offset"), sf.SEA_LEVEL_OFFSET_WORD["offset"])
    eq("sea_mean_elevation_offset", contract.get("sea_mean_elevation_offset"), sf.SEA_MEAN_ELEVATION_WORD["offset"])
    eq("displayed_sea_level_offset", contract.get("displayed_sea_level_offset"), sf.DISPLAYED_SEA_LEVEL_WORD["offset"])
    eq("displayed_sea_level_sentinel", contract.get("displayed_sea_level_sentinel"), sf.DISPLAYED_SEA_LEVEL_SENTINEL)
    eq("sea_level_formula", contract.get("sea_level_formula"), sf.SEA_LEVEL_FORMULA)
    eq("sea_level_min", contract.get("sea_level_min"), sf.SEA_LEVEL_MIN)
    eq("sea_level_max", contract.get("sea_level_max"), sf.SEA_LEVEL_MAX)
    eq("terrain_dirty_flag_offset", contract.get("terrain_dirty_flag_offset"), sf.TERRAIN_DIRTY_FLAG["offset"])
    eq("land_cell_count_offset", contract.get("land_cell_count_offset"), sf.LAND_CELL_COUNT["offset"])
    eq("fossils_counter_offset", contract.get("fossils_counter_offset"), sf.FOSSILS_COUNTER["offset"])
    eq("atomic_fuel_counter_offset", contract.get("atomic_fuel_counter_offset"), sf.ATOMIC_FUEL_COUNTER["offset"])
    eq("food_counter_offset", contract.get("food_counter_offset"), sf.FOOD_COUNTER["offset"])
    eq("scenario_id_offset", contract.get("scenario_id_offset"), sf.SCENARIO_ID_WORD["offset"])
    eq("new_planet_mode_offset", contract.get("new_planet_mode_offset"), sf.NEW_PLANET_MODE["offset"])
    eq("scenario_time_digit_offset", contract.get("scenario_time_digit_offset"), sf.SCENARIO_TIME_DIGIT["offset"])
    eq("scenario_time_fraction_offset", contract.get("scenario_time_fraction_offset"), sf.SCENARIO_TIME_FRACTION["offset"])
    eq("scenario_time_age_offset", contract.get("scenario_time_age_offset"), sf.SCENARIO_TIME_AGE["offset"])
    eq("omega_energy_used_offset", contract.get("omega_energy_used_offset"), sf.OMEGA_ENERGY_USED["offset"])
    eq("omega_energy_budget_offset", contract.get("omega_energy_budget_offset"), sf.OMEGA_ENERGY_BUDGET["offset"])
    eq("history_sample_count_offset", contract.get("history_sample_count_offset"), sf.HISTORY_SAMPLE_COUNT["offset"])
    eq("history_sample_buffer_offset", contract.get("history_sample_buffer_offset"), sf.HISTORY_SAMPLE_BUFFER["offset"])
    eq("history_sample_rows", contract.get("history_sample_rows"), sf.HISTORY_SAMPLE_ROWS)
    eq("history_sample_words", contract.get("history_sample_words"), sf.HISTORY_SAMPLE_WORDS)
    eq("history_sample_max", contract.get("history_sample_max"), sf.HISTORY_SAMPLE_MAX)
    eq("history_category_rows_offset", contract.get("history_category_rows_offset"), sf.HISTORY_CATEGORY_ROWS["offset"])
    eq("history_category_rows", contract.get("history_category_rows"), list(sf.HISTORY_CATEGORY_ROWS_VALUE))
    eq("param_mirror_chunk_sources", contract.get("param_mirror_chunk_sources"),
       {str(cid): src for cid, (src, _tr) in sf.PARAM_MIRROR_SPECS.items()})
    eq("param_mirror_chunk_transforms", contract.get("param_mirror_chunk_transforms"),
       {str(cid): tr for cid, (_src, tr) in sf.PARAM_MIRROR_SPECS.items()})
    eq("graph_view_index_offset", contract.get("graph_view_index_offset"), sf.GRAPH_VIEW_INDEX["offset"])
    eq("graph_view_table_offset", contract.get("graph_view_table_offset"), sf.GRAPH_VIEW_TABLE["offset"])
    eq("graph_view_table_count", contract.get("graph_view_table_count"), sf.GRAPH_VIEW_TABLE["count"])
    eq("prng_state_offset", contract.get("prng_state_offset"), sf.PRNG_STATE["offset"])
    eq("prng_state_words", contract.get("prng_state_words"), sf.PRNG_STATE["words"])
    eq("population_counter_offset", contract.get("population_counter_offset"), sf.POPULATION_COUNTER["offset"])
    eq("biomass_counter_offset", contract.get("biomass_counter_offset"), sf.BIOMASS_COUNTER["offset"])

    layout = {c["id"]: c for c in sf._layout(table)}

    def check_data_addr(did: str, seg: int, off: int, size: int) -> None:
        nonlocal checks
        entry = data_by_id.get(did)
        if entry is None:
            err(f"save contract drift: catalog missing data entry '{did}'")
            return
        eq(f"{did} linear", entry.get("linear"), seg * 16 + off)
        eq(f"{did} segment", entry.get("segment"), seg)
        eq(f"{did} offset", entry.get("offset"), off)
        eq(f"{did} size", entry.get("size"), size)

    c1, c2 = layout[pg["chunk"]], layout[bg["chunk"]]
    check_data_addr("planet_primary_cell_grid", c1["seg"], c1["off"], c1["size"])
    check_data_addr("planet_cell_byte_grid", c2["seg"], c2["off"], c2["size"])
    for cid in sf.COARSE_GRID_CHUNKS:
        c = layout[cid]
        check_data_addr(f"planet_coarse_grid_{c['off']:04x}", c["seg"], c["off"], c["size"])
    check_data_addr("map_layer_selector_word", sf.MAP_LAYER_SELECTOR["segment"],
                    sf.MAP_LAYER_SELECTOR["offset"], 2)
    check_data_addr("map_hide_ocean_flag", sf.MAP_HIDE_OCEAN["segment"],
                    sf.MAP_HIDE_OCEAN["offset"], 2)
    check_data_addr("sea_level_word", sf.SEA_LEVEL_WORD["segment"],
                    sf.SEA_LEVEL_WORD["offset"], 2)
    check_data_addr("graph_view_index_word", sf.GRAPH_VIEW_INDEX["segment"],
                    sf.GRAPH_VIEW_INDEX["offset"], 2)
    check_data_addr("graph_view_title_table", sf.GRAPH_VIEW_TABLE["segment"],
                    sf.GRAPH_VIEW_TABLE["offset"],
                    sf.GRAPH_VIEW_TABLE["count"] * sf.GRAPH_VIEW_TABLE["stride"])
    check_data_addr("prng_state", sf.PRNG_STATE["segment"], sf.PRNG_STATE["offset"],
                    sf.PRNG_STATE["words"] * 2)
    check_data_addr("population_counter", sf.POPULATION_COUNTER["segment"],
                    sf.POPULATION_COUNTER["offset"], sf.POPULATION_COUNTER["size"])
    check_data_addr("biomass_counter", sf.BIOMASS_COUNTER["segment"],
                    sf.BIOMASS_COUNTER["offset"], sf.BIOMASS_COUNTER["size"])
    for did, spec in (
        ("sea_level_base_word", sf.SEA_LEVEL_BASE_WORD),
        ("sea_level_offset_word", sf.SEA_LEVEL_OFFSET_WORD),
        ("sea_mean_elevation_word", sf.SEA_MEAN_ELEVATION_WORD),
        ("displayed_sea_level_word", sf.DISPLAYED_SEA_LEVEL_WORD),
        ("terrain_layer_dirty_flag", sf.TERRAIN_DIRTY_FLAG),
        ("land_cell_count", sf.LAND_CELL_COUNT),
        ("fossils_counter", sf.FOSSILS_COUNTER),
        ("atomic_fuel_counter", sf.ATOMIC_FUEL_COUNTER),
        ("food_counter", sf.FOOD_COUNTER),
        ("scenario_id_word", sf.SCENARIO_ID_WORD),
        ("new_planet_mode", sf.NEW_PLANET_MODE),
        ("scenario_time_digit", sf.SCENARIO_TIME_DIGIT),
        ("scenario_time_fraction", sf.SCENARIO_TIME_FRACTION),
        ("scenario_time_age", sf.SCENARIO_TIME_AGE),
        ("omega_energy_used", sf.OMEGA_ENERGY_USED),
        ("omega_energy_budget", sf.OMEGA_ENERGY_BUDGET),
        ("history_sample_count", sf.HISTORY_SAMPLE_COUNT),
        ("history_sample_buffer", sf.HISTORY_SAMPLE_BUFFER),
    ):
        size = layout[spec["chunk"]]["size"]
        check_data_addr(did, spec["segment"], spec["offset"], size)
    check_data_addr(
        "history_category_rows", sf.HISTORY_CATEGORY_ROWS["segment"],
        sf.HISTORY_CATEGORY_ROWS["offset"],
        sf.HISTORY_CATEGORY_ROWS["count"] * sf.HISTORY_CATEGORY_ROWS["stride"],
    )

    return errors, {"save_contract_checks": checks}


def check_doc_refs(catalog: dict, root: Path) -> tuple[list[str], dict]:
    """Lightweight drift checks for docs/MODULES.md and evidence doc paths."""
    errors: list[str] = []
    stats = {"doc_ids_checked": 0}

    docs_path = root / "docs" / "MODULES.md"
    if not docs_path.is_file():
        errors.append(f"docs drift: missing {docs_path}")
        return errors, stats
    text = docs_path.read_text(encoding="utf-8", errors="replace")
    for section in ("functions", "data"):
        for entry in catalog.get(section, []):
            if not isinstance(entry, dict):
                continue
            sid = entry.get("id")
            if not isinstance(sid, str) or not sid:
                continue
            stats["doc_ids_checked"] += 1
            if f"`{sid}`" not in text:
                errors.append(
                    f"docs drift: catalog {section} id '{sid}' is not referenced "
                    "as a backticked id in docs/MODULES.md"
                )
    for mod in catalog.get("modules", []):
        mid = mod.get("id") if isinstance(mod, dict) else None
        if isinstance(mid, str) and mid:
            stats["doc_ids_checked"] += 1
            if f"`{mid}`" not in text:
                errors.append(
                    f"docs drift: catalog module id '{mid}' is not referenced in docs/MODULES.md"
                )

    for section in ("functions", "data", "host_hooks"):
        for entry in catalog.get(section, []):
            if not isinstance(entry, dict):
                continue
            sid = entry.get("id", "?")
            for ev in entry.get("evidence", []):
                if not isinstance(ev, str):
                    continue
                for path_s in re.findall(r"docs/[A-Za-z0-9_./-]+\.md", ev):
                    stats_docs = root / path_s
                    if not stats_docs.is_file():
                        errors.append(
                            f"docs drift: {section} '{sid}' evidence references "
                            f"missing document {path_s}"
                        )
    return errors, stats


_SYNTHETIC_CATALOG = r'''
schema = 1
title = "Synthetic symbol metadata selftest"
baseline = "selftest"
lift_report = "lift_report.txt"
checker = "tools/check_symbols.py"

[save_format]
extension = ".pla"
complete_size_bytes = 40987
chunk_count = 99
table_records = 100
header_size_bytes = 128
header_segment = 0x5169
header_offset = 0x6B5C
header_linear = 0x581EC
header_signature_offset = 0x41
header_signature = "CITYMCRP"
planet_name_offset = 0x02
planet_name_bytes = 22
table_segment = 0x5169
table_offset = 0x6BDC
table_linear = 0x5826C
table_record_bytes = 8
zero_length_chunk_ids = [32]
writer_function = "mz_entry"
loader_function = "mz_entry"
primary_grid_chunk = 1
primary_grid_width = 128
primary_grid_height = 64
cell_byte_grid_chunk = 2
cell_byte_grid_width = 128
cell_byte_grid_height = 64
coarse_grid_chunks = [3, 4, 5, 6, 7, 8, 9]
coarse_grid_width = 64
coarse_grid_height = 32
map_layer_selector_segment = 0x5169
map_layer_selector_offset = 0x0D16
map_layer_chunk_map = { 1 = 7, 2 = 8, 3 = 9, 4 = 4, 5 = 3, 6 = 5 }
map_hide_ocean_offset = 0x0D14
sea_level_word_offset = 0x0ACE
graph_view_index_offset = 0x0D2C
graph_view_table_offset = 0x19D6
graph_view_table_count = 12
prng_state_offset = 0x0AB4
prng_state_words = 5
population_counter_offset = 0x05E4
biomass_counter_offset = 0x05FC

[meta]
catalog_date = "2026-12-18"

[[modules]]
id = "startup"
title = "Synthetic startup"
summary = "Synthetic selftest module"
doc = "docs/MODULES.md"

[[functions]]
id = "mz_entry"
name = "mz_entry"
module = "startup"
linear = 0x2A0EF
segment = 0x29D9
offset = 0x035F
overlay = -1
lifted_name = "fn_2A0EF"
size = 0x187
kind = "entry"
calling_convention = "synthetic"
purpose = "Synthetic entry for metadata selftest."
entry_exit = "synthetic"
hook_safety = "safe_hook"
confidence = "high"
evidence = ["selftest"]

[[functions]]
id = "copyprotect_question_builder"
name = "copyprotect_question_builder"
module = "startup"
linear = 0x1676C
segment = 0x1676
offset = 0x000C
overlay = -1
lifted_name = "fn_1676C"
kind = "ui_flow"
calling_convention = "synthetic"
purpose = "Synthetic question builder."
entry_exit = "synthetic"
hook_safety = "observe_only"
confidence = "high"
evidence = ["selftest"]

[[functions]]
id = "copyprotect_answer_compare"
name = "copyprotect_answer_compare"
module = "startup"
linear = 0x261CC
segment = 0x2444
offset = 0x1D8C
overlay = -1
lifted_name = "fn_261CC"
kind = "ui_flow"
calling_convention = "synthetic"
purpose = "Synthetic answer compare."
entry_exit = "synthetic"
hook_safety = "safe_hook"
confidence = "high"
evidence = ["selftest"]

[[functions]]
id = "ui_event_loop"
name = "ui_event_loop"
module = "startup"
linear = 0x04CA4
segment = 0x048D
offset = 0x03D4
overlay = -1
lifted_name = "fn_04CA4"
kind = "ui_flow"
calling_convention = "synthetic"
purpose = "Synthetic event loop."
entry_exit = "synthetic"
hook_safety = "safe_hook"
confidence = "high"
evidence = ["selftest"]

[[functions]]
id = "ui_menu_command"
name = "ui_menu_command"
module = "startup"
linear = 0x0BBB5
segment = 0x0BA9
offset = 0x0125
overlay = -1
lifted_name = "fn_0BBB5"
kind = "ui_flow"
calling_convention = "synthetic"
purpose = "Synthetic menu command."
entry_exit = "synthetic"
hook_safety = "safe_hook"
confidence = "high"
evidence = ["selftest"]

[[data]]
id = "overlay_descriptor_count"
name = "overlay_descriptor_count"
module = "startup"
kind = "word"
linear = 0x2A62E
segment = 0x29D9
offset = 0x089E
size = 2
purpose = "Synthetic descriptor count."
confidence = "high"
evidence = ["selftest"]

[[data]]
id = "overlay_descriptor_table"
name = "overlay_descriptor_table"
module = "startup"
kind = "overlay_descriptor_table"
linear = 0x2A632
segment = 0x29D9
offset = 0x08A2
size = 0x1E0
count = 30
stride = 16
purpose = "Synthetic descriptor table."
confidence = "high"
evidence = ["selftest"]

[[data]]
id = "save_header_template"
name = "save_header_template"
module = "startup"
kind = "structure"
linear = 0x581EC
segment = 0x5169
offset = 0x6B5C
size = 128
purpose = "Synthetic save header template."
confidence = "high"
evidence = ["selftest"]

[[data]]
id = "save_chunk_table"
name = "save_chunk_table"
module = "startup"
kind = "table"
linear = 0x5826C
segment = 0x5169
offset = 0x6BDC
size = 0x320
count = 100
stride = 8
purpose = "Synthetic save chunk table."
confidence = "high"
evidence = ["selftest"]

[[data]]
id = "planet_primary_cell_grid"
name = "planet_primary_cell_grid"
module = "startup"
kind = "grid"
linear = 0x3B98D
segment = 0x3B2D
offset = 0x06BD
size = 16384
count = 8192
stride = 2
purpose = "Synthetic data entry."
confidence = "high"
evidence = ["selftest"]


[[data]]
id = "planet_cell_byte_grid"
name = "planet_cell_byte_grid"
module = "startup"
kind = "grid"
linear = 0x471D8
segment = 0x3B2D
offset = 0xBF08
size = 8192
count = 8192
stride = 1
purpose = "Synthetic data entry."
confidence = "high"
evidence = ["selftest"]


[[data]]
id = "planet_coarse_grid_4ec2"
name = "planet_coarse_grid_4ec2"
module = "startup"
kind = "grid"
linear = 0x40192
segment = 0x3B2D
offset = 0x4EC2
size = 2048
count = 2048
stride = 1
purpose = "Synthetic data entry."
confidence = "high"
evidence = ["selftest"]


[[data]]
id = "planet_coarse_grid_df08"
name = "planet_coarse_grid_df08"
module = "startup"
kind = "grid"
linear = 0x491D8
segment = 0x3B2D
offset = 0xDF08
size = 2048
count = 2048
stride = 1
purpose = "Synthetic data entry."
confidence = "high"
evidence = ["selftest"]


[[data]]
id = "planet_coarse_grid_6ee1"
name = "planet_coarse_grid_6ee1"
module = "startup"
kind = "grid"
linear = 0x421B1
segment = 0x3B2D
offset = 0x6EE1
size = 2048
count = 2048
stride = 1
purpose = "Synthetic data entry."
confidence = "high"
evidence = ["selftest"]


[[data]]
id = "planet_coarse_grid_b706"
name = "planet_coarse_grid_b706"
module = "startup"
kind = "grid"
linear = 0x469D6
segment = 0x3B2D
offset = 0xB706
size = 2048
count = 2048
stride = 1
purpose = "Synthetic data entry."
confidence = "high"
evidence = ["selftest"]


[[data]]
id = "planet_coarse_grid_56c2"
name = "planet_coarse_grid_56c2"
module = "startup"
kind = "grid"
linear = 0x40992
segment = 0x3B2D
offset = 0x56C2
size = 2048
count = 2048
stride = 1
purpose = "Synthetic data entry."
confidence = "high"
evidence = ["selftest"]


[[data]]
id = "planet_coarse_grid_46c2"
name = "planet_coarse_grid_46c2"
module = "startup"
kind = "grid"
linear = 0x3F992
segment = 0x3B2D
offset = 0x46C2
size = 2048
count = 2048
stride = 1
purpose = "Synthetic data entry."
confidence = "high"
evidence = ["selftest"]


[[data]]
id = "planet_coarse_grid_f4eb"
name = "planet_coarse_grid_f4eb"
module = "startup"
kind = "grid"
linear = 0x4A7BB
segment = 0x3B2D
offset = 0xF4EB
size = 2048
count = 2048
stride = 1
purpose = "Synthetic data entry."
confidence = "high"
evidence = ["selftest"]


[[data]]
id = "map_layer_selector_word"
name = "map_layer_selector_word"
module = "startup"
kind = "word"
linear = 0x523A6
segment = 0x5169
offset = 0x0D16
size = 2
purpose = "Synthetic data entry."
confidence = "high"
evidence = ["selftest"]


[[data]]
id = "map_hide_ocean_flag"
name = "map_hide_ocean_flag"
module = "startup"
kind = "word"
linear = 0x523A4
segment = 0x5169
offset = 0x0D14
size = 2
purpose = "Synthetic data entry."
confidence = "high"
evidence = ["selftest"]


[[data]]
id = "sea_level_word"
name = "sea_level_word"
module = "startup"
kind = "word"
linear = 0x5215E
segment = 0x5169
offset = 0x0ACE
size = 2
purpose = "Synthetic data entry."
confidence = "high"
evidence = ["selftest"]


[[data]]
id = "graph_view_index_word"
name = "graph_view_index_word"
module = "startup"
kind = "word"
linear = 0x523BC
segment = 0x5169
offset = 0x0D2C
size = 2
purpose = "Synthetic data entry."
confidence = "high"
evidence = ["selftest"]


[[data]]
id = "graph_view_title_table"
name = "graph_view_title_table"
module = "startup"
kind = "table"
linear = 0x53066
segment = 0x5169
offset = 0x19D6
size = 48
count = 12
stride = 4
purpose = "Synthetic data entry."
confidence = "high"
evidence = ["selftest"]


[[data]]
id = "prng_state"
name = "prng_state"
module = "startup"
kind = "array"
linear = 0x52144
segment = 0x5169
offset = 0x0AB4
size = 10
count = 5
stride = 2
purpose = "Synthetic data entry."
confidence = "high"
evidence = ["selftest"]


[[data]]
id = "population_counter"
name = "population_counter"
module = "startup"
kind = "dword"
linear = 0x3B8B4
segment = 0x3B2D
offset = 0x05E4
size = 4
purpose = "Synthetic data entry."
confidence = "high"
evidence = ["selftest"]


[[data]]
id = "biomass_counter"
name = "biomass_counter"
module = "startup"
kind = "dword"
linear = 0x3B8CC
segment = 0x3B2D
offset = 0x05FC
size = 4
purpose = "Synthetic data entry."
confidence = "high"
evidence = ["selftest"]



[[host_hooks]]
id = "host_recomp_enter"
name = "recomp_enter"
module = "startup"
file = "src/recomp/runtime16.c"
symbol = "recomp_enter"
safety = "safe_hook"
purpose = "Synthetic host hook check."
evidence = ["selftest"]
'''

_SYNTHETIC_ALL_H = '''#ifndef RECOMP_ALL_H
#define RECOMP_ALL_H
#include "recomp_symbols.h"
void fn_2A0EF(CPU *cpu);
void fn_1676C(CPU *cpu);
void fn_261CC(CPU *cpu);
void fn_04CA4(CPU *cpu);
void fn_0BBB5(CPU *cpu);
#endif
'''

_SYNTHETIC_DISPATCH_C = '''#include "recomp_all.h"
typedef void (*recomp_fn)(CPU *);
typedef struct { unsigned addr; recomp_fn fn; } DispEntry;
static const DispEntry g_disp[5] = {
  {0x2A0EF, fn_2A0EF},
  {0x1676C, fn_1676C},
  {0x261CC, fn_261CC},
  {0x04CA4, fn_04CA4},
  {0x0BBB5, fn_0BBB5},
};
#define N_DISP 5
static const unsigned char g_ovl_idx[1] = {0};
static const unsigned g_ovl_addr[1] = {0x00000u};
static const recomp_fn g_ovl_fn[1] = {0};
#define N_OVL_FN 1
'''

_SYNTHETIC_LIFT_REPORT = '''  entry 2A0EF..2A276 cs=29D9 seed
  entry 1676C..16800 cs=1676 cs
  entry 261CC..26211 cs=2444 cs
  entry 04CA4..04E5B cs=048D cs
  entry 0BBB5..0BE60 cs=0BA9 cs
ovl00 GR.OVL seg=2AD2 code=0x2AD20 entries=1
'''


def _run_check(catalog: Path, gen: Path, report: Path) -> tuple[int, str]:
    out = io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
        try:
            rc = main([
                "--catalog", str(catalog), "--gen", str(gen),
                "--report", str(report), "--quiet",
            ])
        except SystemExit as exc:
            rc = exc.code if isinstance(exc.code, int) else 2
    return rc, out.getvalue()


_SYNTHETIC_EXTRA_CONTRACT_KEYS = """\
sea_level_base_offset = 0x0ACC
sea_level_offset_offset = 0x46BE
sea_mean_elevation_offset = 0xB6E4
displayed_sea_level_offset = 0x0AD0
displayed_sea_level_sentinel = 0xFFFF
sea_level_formula = "clamp(chunk38 + chunk31 + chunk27, 0, 31)"
sea_level_min = 0
sea_level_max = 31
terrain_dirty_flag_offset = 0xB6E3
land_cell_count_offset = 0x05A2
fossils_counter_offset = 0x05EC
atomic_fuel_counter_offset = 0x05E8
food_counter_offset = 0x05E0
scenario_id_offset = 0x0CF4
new_planet_mode_offset = 0x0CF6
scenario_time_digit_offset = 0xFF26
scenario_time_fraction_offset = 0x0CF8
scenario_time_age_offset = 0x0CFC
omega_energy_used_offset = 0x0D00
omega_energy_budget_offset = 0x0D04
history_sample_count_offset = 0x1F2B
history_sample_buffer_offset = 0xE731
history_sample_rows = 18
history_sample_words = 32
history_sample_max = 239
history_category_rows_offset = 0x1D34
history_category_rows = [15, 16, 17, 4, 6, 7, 9, 10, 11, 12, 13, 14, 1, 2, 3]
param_mirror_chunk_sources = { 63 = 0, 64 = 1, 65 = 2, 66 = 3, 67 = 4, 68 = 5, 69 = 6, 70 = 10, 71 = 11, 72 = 12, 73 = 13, 74 = 14, 75 = 16, 76 = 17, 77 = 19, 78 = 20, 79 = 22, 80 = 23, 81 = 24 }
param_mirror_chunk_transforms = { 63 = "copy", 64 = "copy", 65 = "copy", 66 = "copy", 67 = "copy", 68 = "copy", 69 = "copy", 70 = "copy", 71 = "shl4", 72 = "copy", 73 = "plus1", 74 = "copy", 75 = "copy", 76 = "div4", 77 = "copy", 78 = "copy", 79 = "sub8_half", 80 = "sub8_half", 81 = "sub8_half" }
"""

_SYNTHETIC_EXTRA_DATA_SPECS = (
    ("sea_level_base_word", "word", 0x5215C, 0x5169, 0x0ACC, 2),
    ("sea_level_offset_word", "word", 0x3F98E, 0x3B2D, 0x46BE, 2),
    ("sea_mean_elevation_word", "word", 0x469B4, 0x3B2D, 0xB6E4, 2),
    ("displayed_sea_level_word", "word", 0x52160, 0x5169, 0x0AD0, 2),
    ("terrain_layer_dirty_flag", "byte", 0x469B3, 0x3B2D, 0xB6E3, 1),
    ("land_cell_count", "dword", 0x3B872, 0x3B2D, 0x05A2, 4),
    ("fossils_counter", "dword", 0x3B8BC, 0x3B2D, 0x05EC, 4),
    ("atomic_fuel_counter", "dword", 0x3B8B8, 0x3B2D, 0x05E8, 4),
    ("food_counter", "dword", 0x3B8B0, 0x3B2D, 0x05E0, 4),
    ("scenario_id_word", "word", 0x52384, 0x5169, 0x0CF4, 2),
    ("new_planet_mode", "word", 0x52386, 0x5169, 0x0CF6, 2),
    ("scenario_time_digit", "word", 0x4B1F6, 0x3B2D, 0xFF26, 2),
    ("scenario_time_fraction", "dword", 0x52388, 0x5169, 0x0CF8, 4),
    ("scenario_time_age", "dword", 0x5238C, 0x5169, 0x0CFC, 4),
    ("omega_energy_used", "dword", 0x52390, 0x5169, 0x0D00, 4),
    ("omega_energy_budget", "dword", 0x52394, 0x5169, 0x0D04, 4),
    ("history_sample_count", "word", 0x4D1FB, 0x4B2D, 0x1F2B, 2),
    ("history_sample_buffer", "array", 0x49A01, 0x3B2D, 0xE731, 1152),
    ("history_category_rows", "table", 0x533C4, 0x5169, 0x1D34, 30),
    # Read by src/recomp/host/guide_checklist.c.
    ("world_dirty_flag", "byte", 0x52A1E, 0x5169, 0x138E, 1),
    # Read by src/recomp/host/guest_state.c.
    ("planet_name_field", "string", 0x4B20D, 0x3B2D, 0xFF3D, 22),
    ("scenario_selector_word", "word", 0x5214E, 0x5169, 0x0ABE, 2),
    ("speed_mode", "word", 0x523C2, 0x5169, 0x0D32, 2),
    ("sim_pause_flag", "byte", 0x523B3, 0x5169, 0x0D23, 1),
    ("relative_date_flag", "byte", 0x531E4, 0x5169, 0x1B54, 1),
    # Logged with the scripted snapshots in src/main.c.
    ("sim_step_counter", "word", 0x52150, 0x5169, 0x0AC0, 2),
    # Read by src/main.c for shortcut conflict warnings.
    ("hotkey_lookup_table", "table", 0x5ACD3, 0x5169, 0x9643, 18),
    ("menu_key_table", "table", 0x526E2, 0x5169, 0x1052, 128),
    # Used by the queued commands in src/recomp/runtime16.c; functions in the
    # real catalog.
    ("main_loop", "word", 0x0D850, 0x0D85, 0x0000, 2),
    ("new_planet_start_flow", "word", 0x0BEF5, 0x0BA9, 0x0465, 2),
    ("load_planet_reader", "word", 0x2E550, 0x2E55, 0x0000, 2),
    # Used by the assists in src/recomp/host/guest_assist.c; functions too.
    ("map_event_start", "word", 0x00F08, 0x00F0, 0x0008, 2),
    ("omega_readout_refresh", "word", 0x055DD, 0x054B, 0x012D, 2),
    ("omega_energy_spend", "word", 0x2E626, 0x2E55, 0x00D6, 2),
    # Read by the map-cell inspector in src/recomp/host/.
    ("biome_name_table", "table", 0x4B1D2, 0x3B2D, 0xFF02, 32),
    ("display_mode_code", "byte", 0x5B2F5, 0x5169, 0x9C65, 1),
    ("edit_tile_height_word", "word", 0x52A18, 0x5169, 0x1388, 2),
    ("edit_tile_width_word", "word", 0x52A1A, 0x5169, 0x138A, 2),
    ("edit_compress_flag", "byte", 0x523B1, 0x5169, 0x0D21, 1),
    ("edit_view_origin_col_word", "word", 0x523C0, 0x5169, 0x0D30, 2),
    ("edit_view_origin_row_word", "word", 0x523BE, 0x5169, 0x0D2E, 2),
    ("life_class_name_table", "table", 0x3B914, 0x3B2D, 0x0644, 64),
    ("map_color_tables", "table", 0x52C7A, 0x5169, 0x15EA, 498),
    ("map_event_icon_index_table", "table", 0x53098, 0x5169, 0x1A08, 16),
    ("map_event_icon_table", "table", 0x4D157, 0x4B2D, 0x1E87, 44),
    ("map_event_name_table", "table", 0x4B152, 0x3B2D, 0xFE82, 64),
    ("map_tile_height_word", "word", 0x57E70, 0x5169, 0x67E0, 2),
    ("sapient_species_name_table", "table", 0x4B192, 0x3B2D, 0xFEC2, 64),
    ("sapient_species_word", "word", 0x49F2F, 0x3B2D, 0xEC5F, 2),
    ("tech_level_name_table", "table", 0x4B10E, 0x3B2D, 0xFE3E, 32),
    ("terraformer_name_table", "table", 0x528C8, 0x5169, 0x1238, 32),
    ("ui_open_menu_index", "word", 0x5BA6A, 0x5169, 0xA3DA, 2),
    ("ui_window_stack", "word_array", 0x5AFBC, 0x5169, 0x992C, 64),
    ("ui_window_table", "table", 0x4BAD0, 0x4B2D, 0x0800, 1015),
    # Read by src/recomp/host/guest_wheel.c, along with some of the above.  The
    # first two are functions in the real catalog; only their addresses matter here.
    ("ui_event_post", "word", 0x16CC7, 0x1692, 0x03A7, 2),
    ("ui_scrollbar_set_line", "word", 0x1ED68, 0x1ECC, 0x00A8, 2),
    ("ui_event_queue_count", "word", 0x5B9B0, 0x5169, 0xA320, 2),
    ("ui_event_waiting_flag", "byte", 0x5BAB4, 0x5169, 0xA424, 1),
    ("ui_line_height", "byte", 0x59664, 0x5169, 0x7FD4, 1),
    ("mouse_buttons_held", "byte", 0x5E5F0, 0x5169, 0xCF60, 1),
    ("update_background_flag", "byte", 0x523AE, 0x5169, 0x0D1E, 1),
)


def _synthetic_extra_data_toml() -> str:
    parts = []
    for did, kind, linear, seg, off, size in _SYNTHETIC_EXTRA_DATA_SPECS:
        parts.append(
            "\n[[data]]\n"
            f'id = "{did}"\n'
            f'name = "{did}"\n'
            'module = "startup"\n'
            f'kind = "{kind}"\n'
            f"linear = 0x{linear:X}\n"
            f"segment = 0x{seg:04X}\n"
            f"offset = 0x{off:04X}\n"
            f"size = {size}\n"
            'purpose = "Synthetic data entry."\n'
            'confidence = "high"\n'
            'evidence = ["selftest"]\n'
        )
    return "".join(parts)


def run_selftest() -> int:
    import shutil

    failures: list[str] = []
    cases = 0

    def expect(name: str, cond: bool, detail: str = "") -> None:
        nonlocal cases
        cases += 1
        if not cond:
            failures.append(f"{name}: {detail}")

    with tempfile.TemporaryDirectory(prefix="simearth_check_symbols_") as td:
        base = Path(td) / "base"
        gen = base / "gen"
        gen.mkdir(parents=True)
        catalog = base / "semantic_symbols.toml"
        synthetic_text = _SYNTHETIC_CATALOG.replace(
            "biomass_counter_offset = 0x05FC\n",
            "biomass_counter_offset = 0x05FC\n" + _SYNTHETIC_EXTRA_CONTRACT_KEYS,
            1,
        ) + _synthetic_extra_data_toml()
        catalog.write_text(synthetic_text, encoding="utf-8")
        (base / "lift_report.txt").write_text(_SYNTHETIC_LIFT_REPORT, encoding="utf-8")
        (gen / "recomp_all.h").write_text(_SYNTHETIC_ALL_H, encoding="utf-8")
        (gen / "recomp_dispatch.c").write_text(_SYNTHETIC_DISPATCH_C, encoding="utf-8")
        try:
            plan = symbol_metadata.load_and_plan(catalog, root=ROOT)
            symbol_metadata.write_plan_metadata(plan, gen)
        except symbol_metadata.MetadataError as exc:
            print(f"check_symbols selftest: synthetic catalog failed: {exc}", file=sys.stderr)
            return 1

        def fresh(name: str) -> Path:
            dst = Path(td) / name
            shutil.copytree(base, dst)
            return dst

        # 1. Clean synthetic metadata/catalog/lift.
        d = fresh("clean")
        rc, out = _run_check(d / "semantic_symbols.toml", d / "gen", d / "lift_report.txt")
        expect("clean", rc == 0, f"rc={rc} out={out}")

        # 2. Missing generated lift directory (input error exit 2).
        rc, out = _run_check(catalog, Path(td) / "missing_gen", base / "lift_report.txt")
        expect("missing_gen", rc == 2 and "lifted output not found" in out, f"rc={rc} out={out}")

        # 3. Missing generated header.
        d = fresh("missing_header")
        (d / "gen" / "recomp_symbols.h").unlink()
        rc, out = _run_check(d / "semantic_symbols.toml", d / "gen", d / "lift_report.txt")
        expect("missing_header", rc == 2 and "recomp_symbols.h" in out, f"rc={rc} out={out}")

        # 4. Missing generated table source.
        d = fresh("missing_source")
        (d / "gen" / "recomp_symbols.c").unlink()
        rc, out = _run_check(d / "semantic_symbols.toml", d / "gen", d / "lift_report.txt")
        expect("missing_source", rc == 2 and "recomp_symbols.c" in out, f"rc={rc} out={out}")

        # 5. Stale generated header macro (linear address mismatch).
        d = fresh("stale_header")
        hp = d / "gen" / "recomp_symbols.h"
        htxt = hp.read_text(encoding="utf-8")
        hp.write_text(htxt.replace(
            "#define SIMEARTH_SYM_MZ_ENTRY_LINEAR 0x2A0EFu",
            "#define SIMEARTH_SYM_MZ_ENTRY_LINEAR 0x2A0F0u"), encoding="utf-8")
        rc, out = _run_check(d / "semantic_symbols.toml", d / "gen", d / "lift_report.txt")
        expect("stale_header", rc == 1 and "SIMEARTH_SYM_MZ_ENTRY_LINEAR" in out,
               f"rc={rc} out={out}")

        # 6. Stale generated symbol table row (size mismatch).
        d = fresh("stale_source_size")
        sp = d / "gen" / "recomp_symbols.c"
        stxt = sp.read_text(encoding="utf-8")
        old_row = ('    { "mz_entry", "mz_entry", RECOMP_SYM_MODULE_STARTUP, '
                   'RECOMP_SYMBOL_FUNCTION, 1u, 1u, "entry", "fn_2A0EF", NULL, '
                   '0x2A0EFu, 0x187u, 0x29D9u, 0x035Fu, (-1) },')
        new_row = old_row.replace("0x187u", "0x188u")
        expect("stale_source_size_setup", old_row in stxt, "synthetic row not found")
        sp.write_text(stxt.replace(old_row, new_row), encoding="utf-8")
        rc, out = _run_check(d / "semantic_symbols.toml", d / "gen", d / "lift_report.txt")
        expect("stale_source_size",
               rc == 1 and "mz_entry" in out and "'size'" in out, f"rc={rc} out={out}")

        # 7. Generated table row module mismatch.
        d = fresh("stale_source_module")
        sp = d / "gen" / "recomp_symbols.c"
        stxt = sp.read_text(encoding="utf-8")
        new_row = old_row.replace("RECOMP_SYM_MODULE_STARTUP", "RECOMP_SYM_MODULE_COUNT", 1)
        sp.write_text(stxt.replace(old_row, new_row), encoding="utf-8")
        rc, out = _run_check(d / "semantic_symbols.toml", d / "gen", d / "lift_report.txt")
        expect("stale_source_module",
               rc == 1 and "mz_entry" in out and "'module'" in out, f"rc={rc} out={out}")

        # 8. Stale catalog (metadata no longer matches generated table).
        d = fresh("stale_catalog")
        cp = d / "semantic_symbols.toml"
        ctext = cp.read_text(encoding="utf-8")
        cp.write_text(ctext.replace('name = "mz_entry"', 'name = "mz_entry_renamed"', 1),
                      encoding="utf-8")
        rc, out = _run_check(cp, d / "gen", d / "lift_report.txt")
        expect("stale_catalog",
               rc == 1 and "mz_entry" in out and "'name'" in out, f"rc={rc} out={out}")

        # 9. Required runtime-referenced symbol unresolved after id rename.
        d = fresh("runtime_ref_drift")
        cp = d / "semantic_symbols.toml"
        ctext = cp.read_text(encoding="utf-8")
        cp.write_text(ctext.replace("id = \"copyprotect_answer_compare\"",
                                    "id = \"copyprotect_answer_compare_x\""),
                      encoding="utf-8")
        try:
            plan2 = symbol_metadata.load_and_plan(cp, root=ROOT)
            symbol_metadata.write_plan_metadata(plan2, d / "gen")
        except symbol_metadata.MetadataError as exc:
            expect("runtime_ref_drift_setup", False, str(exc))
        else:
            rc, out = _run_check(cp, d / "gen", d / "lift_report.txt")
            expect("runtime_ref_drift",
                   rc == 1 and "SIMEARTH_SYM_COPYPROTECT_ANSWER_COMPARE_LIFTED_NAME" in out,
                   f"rc={rc} out={out}")

        # 10-12. Save contract drift checks against tools/save_format.py.
        import copy
        base_cat = load_catalog(catalog)
        errs, stats = check_save_contract(base_cat)
        expect("save_contract_clean", not errs and stats["save_contract_checks"] > 0,
               f"errs={errs} stats={stats}")
        bad = copy.deepcopy(base_cat)
        bad["save_format"]["complete_size_bytes"] = 40988
        errs, _ = check_save_contract(bad)
        expect("save_contract_size_drift",
               any("complete_size_bytes" in e for e in errs), f"errs={errs}")
        bad = copy.deepcopy(base_cat)
        bad["save_format"]["table_offset"] = 0x6BDE
        errs, _ = check_save_contract(bad)
        expect("save_contract_table_offset_drift",
               any("table_offset" in e for e in errs), f"errs={errs}")
        bad = copy.deepcopy(base_cat)
        bad["data"] = [d for d in bad["data"] if d.get("id") != "save_chunk_table"]
        errs, _ = check_save_contract(bad)
        expect("save_contract_missing_data",
               any("save_chunk_table" in e for e in errs), f"errs={errs}")
        bad = copy.deepcopy(base_cat)
        bad["save_format"]["map_layer_chunk_map"] = {1: 7}
        errs, _ = check_save_contract(bad)
        expect("save_contract_map_layer_drift",
               any("map_layer_chunk_map" in e for e in errs), f"errs={errs}")
        bad = copy.deepcopy(base_cat)
        bad["data"] = [d for d in bad["data"] if d.get("id") != "population_counter"]
        errs, _ = check_save_contract(bad)
        expect("save_contract_missing_population_data",
               any("population_counter" in e for e in errs), f"errs={errs}")
        bad = copy.deepcopy(base_cat)
        bad["save_format"]["param_mirror_chunk_sources"]["76"] = 18
        errs, _ = check_save_contract(bad)
        expect("save_contract_param_mirror_source_drift",
               any("param_mirror_chunk_sources" in e for e in errs), f"errs={errs}")
        bad = copy.deepcopy(base_cat)
        bad["save_format"]["param_mirror_chunk_transforms"]["76"] = "copy"
        errs, _ = check_save_contract(bad)
        expect("save_contract_param_mirror_transform_drift",
               any("param_mirror_chunk_transforms" in e for e in errs), f"errs={errs}")
        bad = copy.deepcopy(base_cat)
        bad["save_format"]["history_category_rows"] = [15, 16, 17]
        errs, _ = check_save_contract(bad)
        expect("save_contract_history_rows_drift",
               any("history_category_rows" in e for e in errs), f"errs={errs}")
        bad = copy.deepcopy(base_cat)
        bad["save_format"]["sea_level_formula"] = "chunk38 + chunk31"
        errs, _ = check_save_contract(bad)
        expect("save_contract_sea_level_formula_drift",
               any("sea_level_formula" in e for e in errs), f"errs={errs}")
        bad = copy.deepcopy(base_cat)
        bad["data"] = [d for d in bad["data"] if d.get("id") != "history_sample_buffer"]
        errs, _ = check_save_contract(bad)
        expect("save_contract_missing_history_buffer_data",
               any("history_sample_buffer" in e for e in errs), f"errs={errs}")

        # 13-14. Docs reference drift checks (synthetic doc in temp dir).
        docroot = Path(td) / "doc_root"
        (docroot / "docs").mkdir(parents=True)
        doc_text = "\n".join(
            [f"`{m['id']}`" for m in base_cat.get("modules", [])]
            + [f"`{e['id']}`" for e in base_cat.get("functions", [])]
            + [f"`{e['id']}`" for e in base_cat.get("data", [])]
        )
        md = docroot / "docs" / "MODULES.md"
        md.write_text(doc_text, encoding="utf-8")
        errs, stats = check_doc_refs(base_cat, docroot)
        expect("doc_refs_clean", not errs and stats["doc_ids_checked"] > 0,
               f"errs={errs} stats={stats}")
        md.write_text(doc_text.replace("`mz_entry`", "`mz_entry_renamed`"), encoding="utf-8")
        errs, _ = check_doc_refs(base_cat, docroot)
        expect("doc_refs_missing_id", any("mz_entry" in e for e in errs), f"errs={errs}")
        bad = copy.deepcopy(base_cat)
        bad["functions"][0]["evidence"] = ["docs/NO_SUCH_DOC.md section 1"]
        errs, _ = check_doc_refs(bad, docroot)
        expect("doc_refs_missing_evidence_doc",
               any("docs/NO_SUCH_DOC.md" in e for e in errs), f"errs={errs}")

    if failures:
        print(f"check_symbols selftest: FAILED ({len(failures)}/{cases})", file=sys.stderr)
        for f in failures:
            print(f"  ERROR: {f}", file=sys.stderr)
        return 1
    print(f"check_symbols selftest: ok, {cases} cases")
    return 0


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
    ap.add_argument(
        "--selftest",
        action="store_true",
        help="run game-free synthetic positive/negative metadata drift checks",
    )
    args = ap.parse_args(argv)
    if args.selftest:
        return run_selftest()

    catalog = load_catalog(args.catalog)
    dispatch = parse_dispatch(args.gen)
    report = parse_lift_report(args.report)
    errors, stats = check_catalog(catalog, dispatch, report, ROOT)

    if not errors:
        try:
            plan = symbol_metadata.build_plan(catalog, root=ROOT)
        except symbol_metadata.MetadataError as exc:
            errors.extend(f"catalog metadata: {msg}" for msg in exc.errors)
        else:
            meta_errors, meta_stats = check_generated_metadata(args.gen, plan, ROOT)
            errors.extend(meta_errors)
            stats.update(meta_stats)
    save_errors, save_stats = check_save_contract(catalog)
    doc_errors, doc_stats = check_doc_refs(catalog, ROOT)
    errors.extend(save_errors)
    errors.extend(doc_errors)
    stats.update(save_stats)
    stats.update(doc_stats)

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
        print(
            f"  metadata: {stats['metadata_symbols']} generated symbols in "
            f"{stats['metadata_modules']} modules (recomp_symbols.h/.c); "
            f"{stats['runtime_symbol_refs']} runtime SIMEARTH_SYM_* references resolved; "
            f"{stats['required_runtime_refs']} required runtime refs"
        )
        print(
            f"  drift checks: save_format contract checks={stats.get('save_contract_checks', 0)}; "
            f"docs/MODULES.md ids/evidence checked={stats.get('doc_ids_checked', 0)}"
        )
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
