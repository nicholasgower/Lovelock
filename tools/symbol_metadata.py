#!/usr/bin/env python3
"""Plan and emit validated semantic-symbol metadata for the lifted SimEarth code.

`analysis/semantic_symbols.toml` is the hand-curated catalog.  This module
turns it into deterministic generated files under `src/recomp/gen/`:

  recomp_symbols.h   stable SIMEARTH_SYM_* / RECOMP_SYM_* constants and the
                     RecompSymbol lookup API declarations
  recomp_symbols.c   module + symbol metadata tables and lookup helpers

The lift driver (`tools/lift_simearth.py`) calls this after lifting and before
writing generated output, validating the plan against the lifted resident and
overlay entry maps.  `tools/check_symbols.py` independently validates the
catalog against the generated dispatch/prototypes/report and checks that the
emitted metadata files still match the catalog.  `tools/run_runtime_selftest.py`
also uses this module to emit metadata from the tracked catalog for the
game-free runtime selftest.

The emitted files contain only metadata derived from the tracked catalog (and
lift-validated addresses); no original game bytes are copied into them.
"""
from __future__ import annotations

import re
import tomllib
from pathlib import Path

SCHEMA = 1
ALLOWED_CONFIDENCE = {"high", "medium", "low"}
ALLOWED_FUNC_SAFETY = {"safe_hook", "observe_only", "internal_helper"}
HEADER_NAME = "recomp_symbols.h"
SOURCE_NAME = "recomp_symbols.c"

MODULE_FIELDS = ["id", "title", "summary", "doc"]
SYMBOL_FIELDS = [
    "id", "name", "module", "section", "has_addr", "has_size", "kind",
    "lifted_name", "overlay_name", "linear", "size", "segment", "offset",
    "overlay",
]


class MetadataError(Exception):
    """Catalog or metadata validation failed (with one or more messages)."""

    def __init__(self, errors: list[str]):
        self.errors = errors
        super().__init__("; ".join(errors))


def load_catalog(path: Path) -> dict:
    try:
        with path.open("rb") as fh:
            return tomllib.load(fh)
    except FileNotFoundError:
        raise MetadataError([f"catalog not found: {path}"]) from None
    except tomllib.TOMLDecodeError as exc:
        raise MetadataError([f"{path}: invalid TOML: {exc}"]) from None


def c_string(value: str) -> str:
    """Return a deterministic C string literal for value."""
    out = ['"']
    for ch in value:
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif ch == "\n":
            out.append("\\n")
        elif ch == "\r":
            out.append("\\r")
        elif ch == "\t":
            out.append("\\t")
        elif 0x20 <= ord(ch) < 0x7F:
            out.append(ch)
        else:
            out.append(f"\\x{ord(ch):02X}")
    out.append('"')
    return "".join(out)


def _comment_safe(value: str) -> str:
    return value.replace("*/", "* /").replace("\r", " ").replace("\n", " ")


def _ident_upper(value, where: str, errors: list[str]) -> str | None:
    if not isinstance(value, str) or not value:
        errors.append(f"{where}: missing string id")
        return None
    if not re.fullmatch(r"[A-Za-z][A-Za-z0-9_]*", value):
        errors.append(f"{where}: id '{value}' is not a C-identifier-safe catalog id")
        return None
    return value.upper()


def _req_str(entry: dict, field: str, where: str, errors: list[str]) -> str | None:
    value = entry.get(field)
    if not isinstance(value, str) or not value:
        errors.append(f"{where}: missing string {field}")
        return None
    return value


def _req_evidence(entry: dict, where: str, errors: list[str]) -> None:
    ev = entry.get("evidence")
    if not isinstance(ev, list) or not ev or not all(isinstance(x, str) and x for x in ev):
        errors.append(f"{where}: missing non-empty string evidence list")


def build_plan(catalog: dict, root: Path | None = None) -> dict:
    """Validate the catalog structure and return a normalized emission plan.

    Raises MetadataError with all structural problems found.  Lift-specific
    address/name/size checks happen in validate_against_lift().
    """
    errors: list[str] = []
    if catalog.get("schema") != SCHEMA:
        errors.append(f"schema must be {SCHEMA}, got {catalog.get('schema')!r}")

    modules_raw = catalog.get("modules", [])
    if not isinstance(modules_raw, list) or not modules_raw:
        errors.append("catalog has no [[modules]] entries")
        modules_raw = []
    modules: list[dict] = []
    module_ids: dict[str, int] = {}
    seen_module_up: set[str] = set()
    for i, mod in enumerate(modules_raw):
        where = f"modules[{i}]"
        if not isinstance(mod, dict):
            errors.append(f"{where}: not a table")
            continue
        mid = mod.get("id")
        if not isinstance(mid, str) or not mid:
            errors.append(f"{where}: missing string id")
            continue
        where = f"modules[{i}] '{mid}'"
        up = _ident_upper(mid, where, errors)
        if mid in module_ids:
            errors.append(f"{where}: duplicate module id")
        elif up in seen_module_up:
            errors.append(f"{where}: module macro id collides with another module")
        if up:
            seen_module_up.add(up)
        title = _req_str(mod, "title", where, errors)
        summary = _req_str(mod, "summary", where, errors)
        doc = _req_str(mod, "doc", where, errors)
        if doc and root is not None and not (root / doc).is_file():
            errors.append(f"{where}: doc file not found: {doc}")
        if mid not in module_ids:
            module_ids[mid] = len(modules)
        if not (mid and up and title and summary and doc):
            continue
        modules.append({
            "id": mid,
            "title": title,
            "summary": summary,
            "doc": doc,
            "index": len(modules),
            "macro": f"RECOMP_SYM_MODULE_{up}",
            "row_tokens": [
                c_string(mid), c_string(title), c_string(summary), c_string(doc),
            ],
        })
    if len(modules) > 255:
        errors.append(f"too many modules ({len(modules)}) for uint8_t module field")

    seen_symbol_ids: set[str] = set()
    seen_symbol_names: set[str] = set()
    seen_symbol_up: set[str] = set()
    symbols: list[dict] = []
    counts = {"functions": 0, "data": 0}

    sections = (
        ("function", "functions", "FUNCTION"),
        ("data", "data", "DATA"),
    )
    for section, section_key, enum_kind in sections:
        entries = catalog.get(section_key, [])
        if not isinstance(entries, list):
            errors.append(f"{section_key}: expected array of tables")
            continue
        for i, entry in enumerate(entries):
            raw_id = entry.get("id") if isinstance(entry, dict) else None
            where = f"{section_key}[{i}] '{raw_id}'"
            if not isinstance(entry, dict):
                errors.append(f"{where}: not a table")
                continue
            sid = entry.get("id")
            if not isinstance(sid, str) or not sid:
                errors.append(f"{where}: missing string id")
                continue
            if sid in seen_symbol_ids:
                errors.append(f"{where}: duplicate symbol id")
            else:
                seen_symbol_ids.add(sid)
            up = _ident_upper(sid, where, errors)
            if up in seen_symbol_up:
                errors.append(f"{where}: macro id SIMEARTH_SYM_{up}_* collides with another symbol")
            elif up:
                seen_symbol_up.add(up)

            name = _req_str(entry, "name", where, errors)
            if name is not None:
                if name in seen_symbol_names:
                    errors.append(f"{where}: duplicate semantic name '{name}'")
                else:
                    seen_symbol_names.add(name)

            mod = entry.get("module")
            if not isinstance(mod, str) or not mod:
                errors.append(f"{where}: missing module id")
                mod_idx = None
                mod_macro = None
            elif mod not in module_ids:
                errors.append(f"{where}: unknown module '{mod}'")
                mod_idx = None
                mod_macro = None
            else:
                # Use the emitted module index for the generated row.
                mod_idx = next((m["index"] for m in modules if m["id"] == mod), module_ids[mod])
                mod_macro = next((m["macro"] for m in modules if m["id"] == mod), None)
                if mod_macro is None:
                    errors.append(f"{where}: module '{mod}' did not emit a valid index")

            kind = _req_str(entry, "kind", where, errors)
            purpose = _req_str(entry, "purpose", where, errors)
            conf = entry.get("confidence")
            if conf not in ALLOWED_CONFIDENCE:
                errors.append(f"{where}: confidence {conf!r} not in {sorted(ALLOWED_CONFIDENCE)}")
            _req_evidence(entry, where, errors)

            linear = entry.get("linear")
            if not isinstance(linear, int) or isinstance(linear, bool) or not (0 <= linear < 0x100000):
                errors.append(f"{where}: missing/out-of-range integer linear address")
                linear = None

            segment = entry.get("segment")
            offset = entry.get("offset")
            has_addr = segment is not None or offset is not None
            if has_addr:
                if not isinstance(segment, int) or isinstance(segment, bool) or \
                   not isinstance(offset, int) or isinstance(offset, bool):
                    errors.append(f"{where}: segment and offset must both be integers")
                    has_addr = False
                    segment = offset = None
                elif not (0 <= segment <= 0xFFFF and 0 <= offset <= 0xFFFF):
                    errors.append(f"{where}: segment/offset out of 16-bit range")
                    has_addr = False
                    segment = offset = None
                elif linear is not None and segment * 16 + offset != linear:
                    errors.append(
                        f"{where}: segment:offset {segment:04X}:{offset:04X} "
                        f"!= linear 0x{linear:05X}"
                    )
                    has_addr = False
            elif section == "function":
                errors.append(f"{where}: function requires segment and offset")
                has_addr = False

            size = entry.get("size")
            has_size = size is not None
            if has_size:
                if not isinstance(size, int) or isinstance(size, bool) or size <= 0:
                    errors.append(f"{where}: size must be a positive integer")
                    has_size = False
                    size = None
                elif linear is not None and linear + size > 0x100000:
                    errors.append(f"{where}: linear+size exceeds 1 MB guest memory")
                    has_size = False

            lifted_name = None
            overlay_name = None
            overlay = -1
            if section == "function":
                lifted_name = _req_str(entry, "lifted_name", where, errors)
                if lifted_name is not None and not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", lifted_name):
                    errors.append(f"{where}: lifted_name '{lifted_name}' is not a C identifier")
                _req_str(entry, "calling_convention", where, errors)
                _req_str(entry, "entry_exit", where, errors)
                safety = entry.get("hook_safety")
                if safety not in ALLOWED_FUNC_SAFETY:
                    errors.append(
                        f"{where}: hook_safety {safety!r} not in {sorted(ALLOWED_FUNC_SAFETY)}"
                    )
                ov = entry.get("overlay")
                if not isinstance(ov, int) or isinstance(ov, bool) or ov < -1 or ov > 28:
                    errors.append(f"{where}: overlay must be -1 (resident) or 0..28")
                else:
                    overlay = ov
                if overlay >= 0 and has_size:
                    errors.append(
                        f"{where}: overlay entry has size; lift_report has no per-overlay "
                        "extents (remove size or document source)"
                    )
                if "overlay_name" in entry:
                    ov_name = entry.get("overlay_name")
                    if not isinstance(ov_name, str) or not ov_name:
                        errors.append(f"{where}: overlay_name must be a non-empty string")
                    else:
                        overlay_name = ov_name
            else:
                # Data entries are resident memory; overlay stays -1.
                if entry.get("overlay") is not None:
                    errors.append(f"{where}: data entry does not take an overlay index")

            count = entry.get("count") if section == "data" else None
            stride = entry.get("stride") if section == "data" else None
            if section == "data":
                kind_val = entry.get("kind")
                if kind_val == "thunk_table":
                    if not isinstance(count, int) or not isinstance(stride, int) or count <= 0 or stride <= 0:
                        errors.append(f"{where}: thunk_table requires positive integer count/stride")
                        count = stride = None
                    elif has_size and isinstance(size, int) and size != count * stride:
                        errors.append(
                            f"{where}: thunk_table size 0x{size:X} != count*stride 0x{count * stride:X}"
                        )
                elif kind_val == "overlay_descriptor_table":
                    if not isinstance(count, int) or not isinstance(stride, int) or count <= 0 or stride <= 0:
                        errors.append(f"{where}: overlay_descriptor_table requires positive count/stride")
                        count = stride = None
                    elif has_size and isinstance(size, int) and size != count * stride:
                        errors.append(
                            f"{where}: overlay_descriptor_table size 0x{size:X} "
                            f"!= count*stride 0x{count * stride:X}"
                        )
                else:
                    count = stride = None

            if not (sid and up and name and kind and linear is not None and
                    mod_idx is not None and mod_macro):
                continue

            macros: dict[str, str] = {}
            macros[f"SIMEARTH_SYM_{up}_ID"] = f"RECOMP_SYM_ID_{up}"
            macros[f"SIMEARTH_SYM_{up}_LINEAR"] = f"0x{linear:05X}u"
            if has_addr:
                macros[f"SIMEARTH_SYM_{up}_SEGMENT"] = f"0x{segment:04X}u"
                macros[f"SIMEARTH_SYM_{up}_OFFSET"] = f"0x{offset:04X}u"
            if has_size:
                macros[f"SIMEARTH_SYM_{up}_SIZE"] = f"0x{size:X}u"
            if section == "function":
                macros[f"SIMEARTH_SYM_{up}_OVERLAY"] = "(-1)" if overlay == -1 else str(overlay)
                macros[f"SIMEARTH_SYM_{up}_LIFTED_NAME"] = c_string(lifted_name or "")
                if overlay_name is not None:
                    macros[f"SIMEARTH_SYM_{up}_OVERLAY_NAME"] = c_string(overlay_name)

            row_tokens = [
                c_string(sid),
                c_string(name),
                mod_macro,
                f"RECOMP_SYMBOL_{enum_kind}",
                "1u" if has_addr else "0u",
                "1u" if has_size else "0u",
                c_string(kind),
                c_string(lifted_name) if lifted_name else "NULL",
                c_string(overlay_name) if overlay_name else "NULL",
                f"0x{linear:05X}u",
                f"0x{size:X}u" if has_size else "0u",
                f"0x{segment:04X}u" if has_addr else "0u",
                f"0x{offset:04X}u" if has_addr else "0u",
                "(-1)" if overlay == -1 else str(overlay),
            ]
            counts["functions" if section == "function" else "data"] += 1
            symbols.append({
                "id": sid,
                "name": name,
                "section": section,
                "section_enum": f"RECOMP_SYMBOL_{enum_kind}",
                "module": mod,
                "module_index": mod_idx,
                "module_macro": mod_macro,
                "macro_id": up,
                "kind": kind,
                "lifted_name": lifted_name,
                "overlay_name": overlay_name,
                "linear": linear,
                "size": size if has_size else None,
                "segment": segment if has_addr else None,
                "offset": offset if has_addr else None,
                "has_addr": has_addr,
                "has_size": has_size,
                "overlay": overlay,
                "count": count if section == "data" else None,
                "stride": stride if section == "data" else None,
                "macros": macros,
                "row_tokens": row_tokens,
                "index": len(symbols),
                "enum_name": f"RECOMP_SYM_ID_{up}",
            })

    if not symbols:
        errors.append("catalog has no [[functions]] or [[data]] entries to emit")
    if len(symbols) > 65535:
        errors.append(f"too many symbols ({len(symbols)}) for uint16 lookup index")

    if errors:
        raise MetadataError(errors)

    all_macros: dict[str, str] = {}
    for rec in symbols:
        all_macros.update(rec["macros"])

    linear_order = sorted(
        range(len(symbols)),
        key=lambda i: (symbols[i]["linear"], symbols[i]["overlay"], symbols[i]["id"]),
    )

    return {
        "schema": SCHEMA,
        "title": str(catalog.get("title", "")),
        "catalog_date": str(catalog.get("meta", {}).get("catalog_date", "")),
        "modules": modules,
        "module_ids": [m["id"] for m in modules],
        "module_macros": {m["id"]: m["macro"] for m in modules},
        "symbols": symbols,
        "symbol_ids": [s["id"] for s in symbols],
        "enum_ids": [s["enum_name"] for s in symbols],
        "macros": all_macros,
        "linear_order": linear_order,
        "counts": counts,
    }


def load_and_plan(path: Path, root: Path | None = None) -> dict:
    return build_plan(load_catalog(path), root=root)


def validate_against_lift(plan: dict, resident_info: dict, overlay_info: dict) -> list[str]:
    """Validate catalog addresses/names/sizes against an in-memory lift result.

    resident_info: {linear: (end_linear, cs_segment, lifted_name)}
    overlay_info: {idx: {"name": str, "entries": {linear: (cs_segment, lifted_name)}}}
    """
    errors: list[str] = []
    for rec in plan["symbols"]:
        where = f"{rec['section']} '{rec['id']}'"
        if rec["section"] == "function":
            if rec["overlay"] == -1:
                info = resident_info.get(rec["linear"])
                if info is None:
                    errors.append(
                        f"{where}: resident address 0x{rec['linear']:05X} is not a lifted entry"
                    )
                    continue
                end, cs, lifted = info
                if lifted != rec["lifted_name"]:
                    errors.append(
                        f"{where}: resident 0x{rec['linear']:05X} is lifted as '{lifted}', "
                        f"catalog says '{rec['lifted_name']}'"
                    )
                if rec["segment"] is not None and cs != rec["segment"]:
                    errors.append(
                        f"{where}: lifted cs={cs:04X} != catalog segment {rec['segment']:04X}"
                    )
                if rec["has_size"] and rec["size"] is not None and end - rec["linear"] != rec["size"]:
                    errors.append(
                        f"{where}: size 0x{rec['size']:X} != lifted extent "
                        f"0x{end - rec['linear']:X}"
                    )
            else:
                oi = overlay_info.get(rec["overlay"])
                if oi is None:
                    errors.append(f"{where}: overlay index {rec['overlay']} not lifted")
                    continue
                if rec["overlay_name"] is not None and rec["overlay_name"] != oi["name"]:
                    errors.append(
                        f"{where}: overlay_name '{rec['overlay_name']}' != lifted "
                        f"'{oi['name']}'"
                    )
                ent = oi["entries"].get(rec["linear"])
                if ent is None:
                    errors.append(
                        f"{where}: overlay {rec['overlay']} address 0x{rec['linear']:05X} "
                        "is not a lifted entry"
                    )
                    continue
                cs, lifted = ent
                if lifted != rec["lifted_name"]:
                    errors.append(
                        f"{where}: overlay {rec['overlay']} 0x{rec['linear']:05X} is lifted "
                        f"as '{lifted}', catalog says '{rec['lifted_name']}'"
                    )
                if rec["segment"] is not None and cs != rec["segment"]:
                    errors.append(
                        f"{where}: overlay {rec['overlay']} segment {rec['segment']:04X} "
                        f"!= lifted cs={cs:04X}"
                    )
                prefix = re.match(r"ovl(\d+)_", rec["lifted_name"] or "")
                if prefix and int(prefix.group(1)) != rec["overlay"]:
                    errors.append(
                        f"{where}: lifted_name '{rec['lifted_name']}' overlay prefix "
                        f"!= overlay {rec['overlay']}"
                    )
                if rec["has_size"]:
                    errors.append(
                        f"{where}: overlay entry has size; lift driver has no per-overlay extents"
                    )
        else:
            if rec["kind"] == "thunk_table" and rec.get("count") and rec.get("stride"):
                for k in range(rec["count"]):
                    addr = rec["linear"] + k * rec["stride"]
                    info = resident_info.get(addr)
                    if info is None:
                        errors.append(
                            f"{where}: resident thunk 0x{addr:05X} missing at stride {rec['stride']}"
                        )
                        break
                    _end, _cs, lifted = info
                    if lifted != f"fn_{addr:05X}":
                        errors.append(
                            f"{where}: 0x{addr:05X} lifted as '{lifted}', "
                            f"expected 'fn_{addr:05X}'"
                        )
                        break
    return errors


def render_header(plan: dict) -> str:
    lines: list[str] = []
    title = _comment_safe(plan["title"])
    lines += [
        "/* Generated by tools/lift_simearth.py from analysis/semantic_symbols.toml.",
        f" * Catalog: {title} (schema {plan['schema']}, date {plan['catalog_date']}).",
        " * Do not edit; regenerate with `py -3.14 tools/lift_simearth.py`.",
        " */",
        "#ifndef RECOMP_SYMBOLS_H",
        "#define RECOMP_SYMBOLS_H",
        "",
        "#include <stdint.h>",
        "",
        f"#define RECOMP_SYMBOLS_SCHEMA {plan['schema']}",
        f"#define RECOMP_SYMBOLS_CATALOG_DATE {c_string(plan['catalog_date'])}",
        "",
        "typedef enum {",
        "    RECOMP_SYMBOL_FUNCTION = 0,",
        "    RECOMP_SYMBOL_DATA = 1",
        "} RecompSymbolSection;",
        "",
        "enum recomp_symbol_module_id {",
    ]
    for m in plan["modules"]:
        lines.append(f"    {m['macro']} = {m['index']},")
    lines += [
        "    RECOMP_SYM_MODULE_COUNT",
        "};",
        "",
        "enum recomp_symbol_id {",
    ]
    for s in plan["symbols"]:
        lines.append(f"    {s['enum_name']} = {s['index']},")
    lines += [
        "    RECOMP_SYM_ID_COUNT",
        "};",
        "",
        "typedef struct RecompSymbolModule {",
        "    const char *id;",
        "    const char *title;",
        "    const char *summary;",
        "    const char *doc;",
        "} RecompSymbolModule;",
        "",
        "typedef struct RecompSymbol {",
        "    const char *id;           /* stable catalog id */",
        "    const char *name;         /* semantic name */",
        "    uint8_t module;           /* RECOMP_SYM_MODULE_* index */",
        "    uint8_t section;          /* RecompSymbolSection */",
        "    uint8_t has_addr;         /* segment/offset recorded */",
        "    uint8_t has_size;         /* size recorded */",
        "    const char *kind;         /* catalog kind, e.g. entry/byte */",
        "    const char *lifted_name;  /* fn_XXXXX / ovlNN_XXXXX or NULL */",
        "    const char *overlay_name; /* e.g. GR.OVL or NULL */",
        "    uint32_t linear;          /* guest linear address */",
        "    uint32_t size;            /* lifted extent or data size, 0 if unknown */",
        "    uint16_t segment;         /* CS or data segment if has_addr */",
        "    uint16_t offset;          /* IP or data offset if has_addr */",
        "    int16_t overlay;          /* -1 resident/data, 0..28 overlay */",
        "} RecompSymbol;",
        "",
        "extern const RecompSymbolModule g_recomp_symbol_modules[];",
        "extern const unsigned g_recomp_symbol_module_count;",
        "extern const RecompSymbol g_recomp_symbols[];",
        "extern const unsigned g_recomp_symbol_count;",
        "",
        "/* Exact linear lookup; overlay functions can share a linear address,",
        " * so overlay entries return the first sorted overlay address match. */",
        "const RecompSymbol *recomp_symbol_lookup_linear(uint32_t linear);",
        "const RecompSymbol *recomp_symbol_lookup_seg_off(uint16_t seg, uint16_t off);",
        "const RecompSymbol *recomp_symbol_lookup_overlay(int overlay, uint32_t linear);",
        "const RecompSymbol *recomp_symbol_lookup_id(const char *id);",
        "const RecompSymbolModule *recomp_symbol_module_at(unsigned index);",
        "const RecompSymbolModule *recomp_symbol_module_lookup(const char *id);",
        "const char *recomp_symbol_module_name(unsigned index);",
        "",
    ]
    for s in plan["symbols"]:
        lines.append(f"/* {s['section']} '{s['id']}' ({s['module']}) */")
        for name, value in s["macros"].items():
            lines.append(f"#define {name} {value}")
        lines.append("")
    lines += [
        "#endif /* RECOMP_SYMBOLS_H */",
        "",
    ]
    return "\n".join(lines)


def render_source(plan: dict) -> str:
    lines: list[str] = [
        "/* Generated by tools/lift_simearth.py from analysis/semantic_symbols.toml.",
        " * Do not edit; regenerate with `py -3.14 tools/lift_simearth.py`.",
        " */",
        '#include "recomp_symbols.h"',
        "#include <stddef.h>",
        "#include <string.h>",
        "",
        "const RecompSymbolModule g_recomp_symbol_modules[] = {",
    ]
    for m in plan["modules"]:
        lines.append("    { " + ", ".join(m["row_tokens"]) + " },")
    lines += [
        "};",
        f"const unsigned g_recomp_symbol_module_count = {len(plan['modules'])};",
        "",
        "const RecompSymbol g_recomp_symbols[] = {",
    ]
    for s in plan["symbols"]:
        lines.append("    { " + ", ".join(s["row_tokens"]) + " },")
    n = len(plan["symbols"])
    lines += [
        "};",
        f"const unsigned g_recomp_symbol_count = {n};",
        "",
    ]
    if n:
        lines.append(f"static const uint16_t g_recomp_symbol_linear_order[{n}] = {{")
        order = plan["linear_order"]
        row = []
        for idx in order:
            row.append(str(idx))
            if len(row) == 16:
                lines.append("    " + ", ".join(row) + ",")
                row = []
        if row:
            lines.append("    " + ", ".join(row) + ",")
        lines.append("};")
    else:
        lines.append("static const uint16_t g_recomp_symbol_linear_order[1] = { 0 };")
    lines += [
        "",
        "const RecompSymbol *recomp_symbol_lookup_linear(uint32_t linear)",
        "{",
        "    unsigned lo = 0, hi = g_recomp_symbol_count;",
        "    while (lo < hi) {",
        "        unsigned mid = (lo + hi) / 2;",
        "        const RecompSymbol *s =",
        "            &g_recomp_symbols[g_recomp_symbol_linear_order[mid]];",
        "        if (s->linear < linear) lo = mid + 1;",
        "        else hi = mid;",
        "    }",
        "    if (lo < g_recomp_symbol_count) {",
        "        const RecompSymbol *s =",
        "            &g_recomp_symbols[g_recomp_symbol_linear_order[lo]];",
        "        if (s->linear == linear) return s;",
        "    }",
        "    return NULL;",
        "}",
        "",
        "const RecompSymbol *recomp_symbol_lookup_seg_off(uint16_t seg, uint16_t off)",
        "{",
        "    return recomp_symbol_lookup_linear(((uint32_t)seg << 4) + (uint32_t)off);",
        "}",
        "",
        "const RecompSymbol *recomp_symbol_lookup_overlay(int overlay, uint32_t linear)",
        "{",
        "    for (unsigned i = 0; i < g_recomp_symbol_count; i++) {",
        "        const RecompSymbol *s = &g_recomp_symbols[i];",
        "        if (s->overlay == overlay && s->linear == linear) return s;",
        "    }",
        "    return NULL;",
        "}",
        "",
        "const RecompSymbol *recomp_symbol_lookup_id(const char *id)",
        "{",
        "    if (!id) return NULL;",
        "    for (unsigned i = 0; i < g_recomp_symbol_count; i++) {",
        "        const RecompSymbol *s = &g_recomp_symbols[i];",
        "        if (strcmp(s->id, id) == 0) return s;",
        "    }",
        "    return NULL;",
        "}",
        "",
        "const RecompSymbolModule *recomp_symbol_module_at(unsigned index)",
        "{",
        "    if (index >= g_recomp_symbol_module_count) return NULL;",
        "    return &g_recomp_symbol_modules[index];",
        "}",
        "",
        "const RecompSymbolModule *recomp_symbol_module_lookup(const char *id)",
        "{",
        "    if (!id) return NULL;",
        "    for (unsigned i = 0; i < g_recomp_symbol_module_count; i++) {",
        "        if (strcmp(g_recomp_symbol_modules[i].id, id) == 0)",
        "            return &g_recomp_symbol_modules[i];",
        "    }",
        "    return NULL;",
        "}",
        "",
        "const char *recomp_symbol_module_name(unsigned index)",
        "{",
        "    const RecompSymbolModule *m = recomp_symbol_module_at(index);",
        "    return m ? m->id : NULL;",
        "}",
        "",
    ]
    return "\n".join(lines)


def write_plan_metadata(plan: dict, out_dir: Path) -> tuple[Path, Path]:
    out_dir.mkdir(parents=True, exist_ok=True)
    header_path = out_dir / HEADER_NAME
    source_path = out_dir / SOURCE_NAME
    with header_path.open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(render_header(plan))
    with source_path.open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(render_source(plan))
    return header_path, source_path


def write_catalog_metadata(catalog_path: Path, out_dir: Path,
                           root: Path | None = None) -> dict:
    plan = load_and_plan(catalog_path, root=root)
    write_plan_metadata(plan, out_dir)
    return plan
