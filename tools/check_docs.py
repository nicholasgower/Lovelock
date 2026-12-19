#!/usr/bin/env python3
"""Lightweight current-state documentation / test-count drift checks.

This is a game-free, stdlib-only companion to ``tools/check_symbols.py``.  It
checks a curated set of *current-state* marker strings in the main docs
against tracked source-of-truth inputs where those values are cheap to derive:

  * ``analysis/lift_report.txt`` -> lifted resident/overlay/total functions,
    chunks, overlay thunks and unresolved stub count;
  * ``analysis/semantic_symbols.toml`` -> curated function/data/host-hook/module
    counts, resident vs overlay catalog split and emitted symbol total;
  * ``tools/playtest.py`` -> the number of registered ``SCENARIOS`` entries;
  * ``tools/save_format.py`` -> the ``CHUNKS`` table record count and
    ``EXPECTED_SIZE`` bytes;
  * ``CMakeLists.txt`` -> project version (cross-checked in README, RELEASE and
    the CHANGELOG heading).

Only explicitly anchored markers are required: historical sections may keep
older intermediate counts (for example dated workstream results in
``docs/TESTING.md`` or older changelog releases).  Counts produced by compiled
or loop-driven test suites (runtime selftest checks, audio/host-options case
counts, etc.) are not statically derivable without building/running them and
are intentionally left to those suites' real test runs and the docs review.

Usage:
  py -3.14 tools/check_docs.py            # check the repository
  py -3.14 tools/check_docs.py --selftest # game-free positive/negative cases

Exit status: 0 = clean, 1 = drift found, 2 = missing/unreadable input.
"""

from __future__ import annotations

import argparse
import ast
import re
import sys
import tempfile
import tomllib
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


class InputError(Exception):
    pass


@dataclass(frozen=True)
class Marker:
    path: str
    label: str
    text: str


def _norm(text: str) -> str:
    return re.sub(r"\s+", " ", text).strip()


def load_lift_report(root: Path) -> dict:
    path = root / "analysis" / "lift_report.txt"
    try:
        text = path.read_text(encoding="utf-8", errors="replace")
    except OSError as exc:
        raise InputError(f"cannot read {path}: {exc}") from exc
    m = re.search(r"lifted resident=(\d+) overlay=(\d+) total=(\d+)", text)
    m2 = re.search(
        r"chunks=(\d+) overrides\(thunks\)=(\d+) unresolved_stubs=(\d+) lift_errors=(\d+)",
        text,
    )
    if not m or not m2:
        raise InputError(f"{path}: missing lift stats lines")
    resident, overlay, total = (int(m.group(i)) for i in (1, 2, 3))
    chunks, thunks, stubs, errors = (int(m2.group(i)) for i in (1, 2, 3, 4))
    if total != resident + overlay:
        raise InputError(
            f"{path}: lifted total {total} != resident {resident} + overlay {overlay}"
        )
    if errors != 0:
        raise InputError(f"{path}: lift_errors={errors} (expected 0)")
    return {
        "resident": resident,
        "overlay": overlay,
        "total": total,
        "chunks": chunks,
        "thunks": thunks,
        "stubs": stubs,
        "errors": errors,
    }


def load_catalog(root: Path) -> dict:
    path = root / "analysis" / "semantic_symbols.toml"
    try:
        with path.open("rb") as fh:
            catalog = tomllib.load(fh)
    except (OSError, tomllib.TOMLDecodeError) as exc:
        raise InputError(f"cannot load {path}: {exc}") from exc
    funcs = catalog.get("functions", [])
    data = catalog.get("data", [])
    hooks = catalog.get("host_hooks", [])
    modules = catalog.get("modules", [])
    if not all(isinstance(x, list) for x in (funcs, data, hooks, modules)):
        raise InputError(f"{path}: expected array-of-table catalog sections")
    resident = sum(1 for f in funcs if isinstance(f, dict) and f.get("overlay") == -1)
    overlay = sum(
        1
        for f in funcs
        if isinstance(f, dict) and isinstance(f.get("overlay"), int) and f["overlay"] >= 0
    )
    return {
        "functions": len(funcs),
        "resident_functions": resident,
        "overlay_functions": overlay,
        "data": len(data),
        "host_hooks": len(hooks),
        "modules": len(modules),
        "symbols": len(funcs) + len(data),
    }


def load_playtest_count(root: Path) -> int:
    path = root / "tools" / "playtest.py"
    try:
        tree = ast.parse(path.read_text(encoding="utf-8", errors="replace"), filename=str(path))
    except (OSError, SyntaxError) as exc:
        raise InputError(f"cannot parse {path}: {exc}") from exc
    for node in tree.body:
        target = None
        value = None
        if isinstance(node, ast.Assign) and len(node.targets) == 1:
            target, value = node.targets[0], node.value
        elif isinstance(node, ast.AnnAssign):
            target, value = node.target, node.value
        if isinstance(target, ast.Name) and target.id == "SCENARIOS" and isinstance(value, ast.Dict):
            return len(value.keys)
    raise InputError(f"{path}: SCENARIOS dict not found")


def load_save_format(root: Path) -> dict:
    path = root / "tools" / "save_format.py"
    try:
        tree = ast.parse(path.read_text(encoding="utf-8", errors="replace"), filename=str(path))
    except (OSError, SyntaxError) as exc:
        raise InputError(f"cannot parse {path}: {exc}") from exc
    records = None
    expected_size = None
    for node in tree.body:
        target = None
        value = None
        if isinstance(node, ast.Assign) and len(node.targets) == 1:
            target, value = node.targets[0], node.value
        elif isinstance(node, ast.AnnAssign):
            target, value = node.target, node.value
        if not isinstance(target, ast.Name):
            continue
        if target.id == "CHUNKS" and isinstance(value, (ast.Tuple, ast.List)):
            records = len(value.elts)
        if target.id == "EXPECTED_SIZE" and isinstance(value, ast.Constant) and isinstance(value.value, int):
            expected_size = value.value
    if records is None or expected_size is None:
        raise InputError(f"{path}: CHUNKS/EXPECTED_SIZE not found")
    return {"records": records, "bytes": expected_size}


def load_version(root: Path) -> str:
    path = root / "CMakeLists.txt"
    try:
        text = path.read_text(encoding="utf-8", errors="replace")
    except OSError as exc:
        raise InputError(f"cannot read {path}: {exc}") from exc
    m = re.search(r"project\s*\(\s*SimEarthRecomp\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)", text)
    if not m:
        raise InputError(f"{path}: project(SimEarthRecomp VERSION X.Y.Z) not found")
    return m.group(1)


def collect_facts(root: Path) -> dict:
    facts = {
        "lift": load_lift_report(root),
        "catalog": load_catalog(root),
        "playtests": load_playtest_count(root),
        "save": load_save_format(root),
        "version": load_version(root),
    }
    return facts


def build_markers(facts: dict) -> list[Marker]:
    lift = facts["lift"]
    cat = facts["catalog"]
    play = facts["playtests"]
    save = facts["save"]
    ver = facts["version"]

    rf = lift["resident"]
    of = lift["overlay"]
    tot = lift["total"]
    ch = lift["chunks"]
    th = lift["thunks"]
    st = lift["stubs"]
    cf = cat["functions"]
    cr = cat["resident_functions"]
    co = cat["overlay_functions"]
    cd = cat["data"]
    hh = cat["host_hooks"]
    mods = cat["modules"]
    sym = cat["symbols"]
    rec = save["records"]
    size = save["bytes"]
    size_comma = f"{size:,}"

    lift_m = f"{tot:,}"
    res_m = f"{rf:,}"
    ovl_m = f"{of:,}"

    markers = [
        # --- lift stats ---
        Marker(
            "README.md",
            "lift stats",
            f"- Latest lift: {lift_m} functions ({res_m} resident + {ovl_m} overlay), {ch} chunks, "
            f"0 lift errors, {st} unresolved dynamic far stubs never hit on tested paths.",
        ),
        Marker(
            "AGENTS.md",
            "lift stats",
            f"Lifts resident + overlay code: {lift_m} functions ({res_m} resident + {ovl_m} overlay) "
            f"across {ch} chunks, 0 lift errors, {th} overlay thunks overridden, "
            f"{st} unresolved dynamic far stubs",
        ),
        Marker(
            "docs/STATUS.md",
            "lift stats",
            f"**Lift:** {lift_m} lifted functions ({res_m} resident + {ovl_m} overlay), {ch} chunks, "
            f"{th} overlay thunks overridden, 0 lift errors, {st} unresolved dynamic far stubs",
        ),
        Marker(
            "docs/ROADMAP.md",
            "lift stats",
            f"Project lift driver `tools/lift_simearth.py`: **{lift_m} lifted functions** "
            f"({res_m} resident + {ovl_m} overlay), {ch} generated chunks, 0 lift errors, "
            f"{st} unresolved dynamic far stubs",
        ),
        Marker(
            "docs/TESTING.md",
            "lift stats",
            f"Lift (`tools/lift_simearth.py`) | {lift_m} functions ({res_m} resident + {ovl_m} overlay), "
            f"{ch} chunks, 0 lift errors, {th} overlay thunks, {st} unresolved dynamic far stubs",
        ),
        Marker(
            "docs/LIFT.md",
            "lift + catalog stats",
            f"lifted functions: {res_m} resident + {ovl_m} overlay = {lift_m} ({ch} chunks); "
            f"symbol metadata: {sym} symbols ({cf} functions + {cd} data) in {mods} modules; "
            f"{st} unresolved dynamic stubs (3 far + 1 near); 0 lift errors.",
        ),
        Marker(
            "docs/PLAYTEST.md",
            "lift stats",
            f"**{lift_m} lifted functions** ({res_m} resident + {ovl_m} overlay), {ch} chunks, "
            f"{th} overridden overlay thunks, 0 lift errors and {st} unresolved dynamic far stubs.",
        ),
        Marker(
            "docs/RELEASE.md",
            "lift stats",
            f"Current baseline: {lift_m} functions ({res_m} resident + {ovl_m} overlay), {ch} chunks, "
            f"{th} overlay thunks, {st} unresolved dynamic far stubs, 0 lift errors.",
        ),
        # --- catalog stats ---
        Marker(
            "README.md",
            "catalog counts",
            f"({cf} functions = {cr} resident + {co} overlay, {cd} data/global entries, "
            f"{hh} host hook symbols, {mods} modules, {sym} emitted symbols; 19 selftest cases)",
        ),
        Marker(
            "AGENTS.md",
            "catalog counts",
            f"{cf} functions + {cd} data/global entries + {hh} host hook points across {mods} modules",
        ),
        Marker(
            "docs/STATUS.md",
            "catalog counts",
            f"({cf} of {lift_m} lifted functions + {cd} data/global entries + {hh} host hooks in {mods} modules)",
        ),
        Marker(
            "docs/ROADMAP.md",
            "catalog counts",
            f"({cf} functions, {cd} data/global entries, {hh} host hook points, {mods} modules; "
            f"validated by `tools/check_symbols.py`",
        ),
        Marker(
            "docs/ROADMAP.md",
            "catalog curates counts",
            f"curates {cf} functions and {cd} data/global entries",
        ),
        Marker(
            "docs/TESTING.md",
            "catalog counts",
            f"`OK`: {cf}/{cf} functions ({cr} resident + {co} overlay), 78/78 thunks, "
            f"41 lift-extent sizes, {hh}/{hh} host symbols, {sym} emitted symbols in {mods} modules",
        ),
        Marker(
            "docs/MODULES.md",
            "lifted overlay count",
            f"SIM.OVL/MAP.OVL/GLOBE.OVL contain {of} lifted overlay functions",
        ),
        # --- playtest count ---
        Marker(
            "README.md",
            "playtest scenarios",
            f"playtest.py # {play} scenarios, parallel by default (~100 s at --jobs 8)",
        ),
        Marker(
            "README.md",
            "playtest tool layout",
            f"playtest.py {play}-scenario parallel scripted UI/gameplay/planets/modes/save/snapshot/IRQ/quit suite",
        ),
        Marker(
            "AGENTS.md",
            "playtest scenarios",
            f"All {play} scenarios pass in ~100 s with 8 workers",
        ),
        Marker(
            "docs/STATUS.md",
            "playtest scenarios",
            f"UI / gameplay flows ({play}-scenario parallel playtest suite, all passing in ~100 s with 8 workers)",
        ),
        Marker(
            "docs/STATUS.md",
            "playtest tool count",
            f"playtest.py` ({play} scenarios)",
        ),
        Marker(
            "docs/TESTING.md",
            "playtest scenarios",
            f"Playtest (`tools/playtest.py`) | {play} scenarios, 0 failures in ~100 s with `--jobs 8`",
        ),
        Marker(
            "docs/PLAYTEST.md",
            "playtest scenarios",
            f"Full suite: **{play} scenarios, 0 failures** (~100 s with `--jobs 8`)",
        ),
        Marker(
            "docs/PLAYTEST.md",
            "playtest timing",
            f"all **{play} scenarios** pass in **~100 s** with `--jobs 8`",
        ),
        Marker(
            "docs/ROADMAP.md",
            "playtest overview",
            f"{play}/{play} scripted playtests",
        ),
        Marker(
            "docs/ROADMAP.md",
            "playtest scenarios",
            f"Playtest suite `tools/playtest.py`: {play} scenarios, 0 failures in ~100 s (`--jobs 8`)",
        ),
        Marker(
            "docs/RELEASE.md",
            "playtest scenarios",
            f"`playtest.py` ({play} scenarios)",
        ),
        Marker(
            "docs/RELEASE.md",
            "playtest checklist",
            f"{play}-scenario `playtest.py`",
        ),
        Marker(
            "CHANGELOG.md",
            "playtest scenarios",
            f"`tools/playtest.py` now has {play} parallel scenarios",
        ),
        # --- save-format table/bytes ---
        Marker(
            "docs/TESTING.md",
            "save-format selftest",
            f"selftest ok: {rec} table records, {size} bytes, save + PCX checks passed",
        ),
        Marker(
            "AGENTS.md",
            "save-format selftest",
            f"save_format.py --selftest {rec} table records/{size_comma} bytes OK",
        ),
        Marker(
            "docs/STATUS.md",
            "save-format selftest",
            f"save_format.py` ({rec} table records/{size_comma} bytes selftest)",
        ),
        Marker(
            "docs/RELEASE.md",
            "save-format selftest",
            f"{rec} table records, {size} bytes",
        ),
        Marker(
            "docs/RELEASE.md",
            "save-format selftest full",
            f"game-free {rec}-record/{size_comma}-byte save/PCX table selftest",
        ),
        # --- version ---
        Marker(
            "docs/RELEASE.md",
            "project version",
            f"Current project version: **{ver}**",
        ),
        Marker(
            "README.md",
            "project version",
            f"Version `{ver}` (matching `CMakeLists.txt` and `CHANGELOG.md`)",
        ),
        Marker(
            "CHANGELOG.md",
            "changelog heading",
            f"## {ver}",
        ),
    ]
    return markers


def check_repo(root: Path) -> tuple[list[str], dict]:
    facts = collect_facts(root)
    markers = build_markers(facts)
    errors: list[str] = []
    cache: dict[str, str] = {}
    for marker in markers:
        doc = root / marker.path
        if marker.path not in cache:
            try:
                raw = doc.read_text(encoding="utf-8", errors="replace")
            except OSError as exc:
                errors.append(f"docs drift: cannot read {marker.path}: {exc}")
                cache[marker.path] = ""
            else:
                cache[marker.path] = _norm(raw)
        text = cache[marker.path]
        if not text:
            continue
        if _norm(marker.text) not in text:
            errors.append(
                f"docs drift: {marker.path}: missing current-state marker '{marker.label}' "
                f"(expected \"{_norm(marker.text)}\")"
            )
    return errors, {
        "markers_checked": len(markers),
        "facts": facts,
    }


_FIXTURE_DOCS = {
    "README.md",
    "AGENTS.md",
    "docs/STATUS.md",
    "docs/ROADMAP.md",
    "docs/TESTING.md",
    "docs/LIFT.md",
    "docs/PLAYTEST.md",
    "docs/RELEASE.md",
    "docs/MODULES.md",
    "CHANGELOG.md",
}


def _write_fixture(base: Path) -> None:
    (base / "analysis").mkdir(parents=True, exist_ok=True)
    (base / "tools").mkdir(parents=True, exist_ok=True)
    (base / "docs").mkdir(parents=True, exist_ok=True)
    (base / "CMakeLists.txt").write_text(
        "project(SimEarthRecomp VERSION 9.8.7 LANGUAGES C)\n", encoding="utf-8"
    )
    (base / "analysis" / "lift_report.txt").write_text(
        "lifted resident=3 overlay=2 total=5\n"
        "chunks=2 overrides(thunks)=4 unresolved_stubs=1 lift_errors=0\n",
        encoding="utf-8",
    )
    (base / "analysis" / "semantic_symbols.toml").write_text(
        'schema = 1\n'
        '[[modules]]\nid = "m"\n'
        '[[functions]]\nid = "fr1"\noverlay = -1\n'
        '[[functions]]\nid = "fr2"\noverlay = -1\n'
        '[[functions]]\nid = "fo1"\noverlay = 0\n'
        '[[data]]\nid = "d1"\n'
        '[[host_hooks]]\nid = "h1"\n',
        encoding="utf-8",
    )
    (base / "tools" / "playtest.py").write_text(
        'SCENARIOS = {"a": 1, "b": 2, "c": 3, "d": 4}\n', encoding="utf-8"
    )
    (base / "tools" / "save_format.py").write_text(
        "EXPECTED_SIZE = 1234\nCHUNKS = ((0, 0, 1234, 1),)\n", encoding="utf-8"
    )
    facts = collect_facts(base)
    markers = build_markers(facts)
    by_doc: dict[str, list[str]] = {name: [] for name in _FIXTURE_DOCS}
    for m in markers:
        by_doc.setdefault(m.path, []).append(m.text)
    for name, texts in by_doc.items():
        hist = (
            "\nHistorical note: 1,386 functions (1,088 resident + 298 overlay), "
            "19 chunks, 7 unresolved stubs; 10 scenarios; 100 table records.\n"
        )
        (base / name).parent.mkdir(parents=True, exist_ok=True)
        (base / name).write_text(
            "\n".join(texts) + "\n" + hist,
            encoding="utf-8",
        )


def run_selftest() -> int:
    failures: list[str] = []
    cases = 0

    def expect(name: str, cond: bool, detail: str = "") -> None:
        nonlocal cases
        cases += 1
        if not cond:
            failures.append(f"{name}: {detail}")

    with tempfile.TemporaryDirectory(prefix="simearth_check_docs_") as tmp:
        root = Path(tmp)
        _write_fixture(root)
        errors, stats = check_repo(root)
        expect(
            "baseline fixture passes (and historical counts ignored)",
            not errors,
            "; ".join(errors),
        )
        expect(
            "baseline checks markers",
            stats["markers_checked"] == len(build_markers(collect_facts(root))),
            str(stats),
        )

        def mutate(rel: str, old: str, new: str) -> None:
            p = root / rel
            t = p.read_text(encoding="utf-8")
            if old not in t:
                raise AssertionError(f"fixture mutation target missing in {rel}: {old!r}")
            p.write_text(t.replace(old, new, 1), encoding="utf-8")

        # 1. Lift source changes but docs are not updated.
        orig = (root / "analysis" / "lift_report.txt").read_text(encoding="utf-8")
        mutate("analysis/lift_report.txt", "resident=3 overlay=2 total=5", "resident=3 overlay=3 total=6")
        errors, _ = check_repo(root)
        expect(
            "lift total drift detected",
            any("lift stats" in e and "README.md" in e for e in errors),
            str(errors),
        )
        (root / "analysis" / "lift_report.txt").write_text(orig, encoding="utf-8")

        # 2. Catalog count changes but docs are not updated.
        orig = (root / "analysis" / "semantic_symbols.toml").read_text(encoding="utf-8")
        mutate("analysis/semantic_symbols.toml", '[[data]]\nid = "d1"\n', "")
        errors, _ = check_repo(root)
        expect(
            "catalog count drift detected",
            any("catalog counts" in e and "docs/STATUS.md" in e for e in errors),
            str(errors),
        )
        (root / "analysis" / "semantic_symbols.toml").write_text(orig, encoding="utf-8")

        # 3. Playtest scenario registry changes.
        orig = (root / "tools" / "playtest.py").read_text(encoding="utf-8")
        mutate("tools/playtest.py", '"d": 4}', '"d": 4, "e": 5}')
        errors, _ = check_repo(root)
        expect(
            "playtest count drift detected",
            any("playtest" in e and "docs/PLAYTEST.md" in e for e in errors),
            str(errors),
        )
        (root / "tools" / "playtest.py").write_text(orig, encoding="utf-8")

        # 4. Save-format table/size changes.
        orig = (root / "tools" / "save_format.py").read_text(encoding="utf-8")
        mutate("tools/save_format.py", "EXPECTED_SIZE = 1234", "EXPECTED_SIZE = 1235")
        errors, _ = check_repo(root)
        expect(
            "save-format size drift detected",
            any("save-format selftest" in e and "docs/TESTING.md" in e for e in errors),
            str(errors),
        )
        (root / "tools" / "save_format.py").write_text(orig, encoding="utf-8")

        # 5. Version changes in CMake without docs/changelog alignment.
        orig = (root / "CMakeLists.txt").read_text(encoding="utf-8")
        mutate("CMakeLists.txt", "9.8.7", "9.8.8")
        errors, _ = check_repo(root)
        expect(
            "version drift detected",
            any("project version" in e and "docs/RELEASE.md" in e for e in errors)
            and any("changelog heading" in e for e in errors),
            str(errors),
        )
        (root / "CMakeLists.txt").write_text(orig, encoding="utf-8")

        # 6. Clean again after all mutations restored.
        errors, _ = check_repo(root)
        expect("restored fixture passes", not errors, "; ".join(errors))

    if failures:
        print(f"check_docs selftest: FAILED ({len(failures)}/{cases})", file=sys.stderr)
        for f in failures:
            print(f"  ERROR: {f}", file=sys.stderr)
        return 1
    print(f"check_docs selftest: ok, {cases} cases")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--selftest", action="store_true", help="run game-free fixture drift cases")
    ap.add_argument("--quiet", action="store_true", help="print only errors")
    args = ap.parse_args(argv)
    if args.selftest:
        return run_selftest()
    try:
        errors, stats = check_repo(ROOT)
    except InputError as exc:
        print(f"check_docs: {exc}", file=sys.stderr)
        return 2
    if errors:
        print(f"check_docs: FAILED ({len(errors)} error(s))", file=sys.stderr)
        for e in errors:
            print(f"  ERROR: {e}", file=sys.stderr)
        return 1
    if not args.quiet:
        f = stats["facts"]
        print(
            f"check_docs: OK ({stats['markers_checked']} current-state markers; "
            f"lift={f['lift']['total']}, catalog={f['catalog']['functions']}f/"
            f"{f['catalog']['data']}d/{f['catalog']['host_hooks']}h, "
            f"playtests={f['playtests']}, save={f['save']['records']} records/"
            f"{f['save']['bytes']} bytes, version={f['version']})"
        )
    return 0


if __name__ == "__main__":
    sys.exit(main())
