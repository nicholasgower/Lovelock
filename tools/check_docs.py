#!/usr/bin/env python3
"""Documentation drift checks.

Game-free, stdlib-only companion to ``tools/check_symbols.py``.  It checks that:

  * every row of the "Current numbers" table in ``docs/STATUS.md`` matches its
    source (lift report, semantic catalog, playtest registry, save-format
    table).  Other documents link to that table instead of repeating it;
  * the version in README, RELEASE and the CHANGELOG matches ``CMakeLists.txt``;
  * relative links and heading anchors in tracked Markdown files resolve;
  * every guest function named in host code (``src/``) is in
    ``analysis/semantic_symbols.toml``.

Counts produced by running a suite (runtime selftest checks, host-options cases
and so on) cannot be derived without running it, so they are not checked.

Usage:
  py -3.14 tools/check_docs.py            # check the repository
  py -3.14 tools/check_docs.py --selftest # game-free positive/negative cases

Exit status: 0 = clean, 1 = drift found, 2 = missing/unreadable input.
"""

from __future__ import annotations

import argparse
import ast
import re
import subprocess
import sys
import tempfile
import tomllib
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


# Guest functions that host code names but the catalog does not describe yet.
# Catalogue new ones instead of adding them here.
UNCATALOGUED_OK = frozenset(
    {
        "fn_04CA4", "fn_0BA90", "fn_0BBB5", "fn_0C867", "fn_0CDC8", "fn_0D0F3",
        "fn_0D80E", "fn_0D850", "fn_16B08", "fn_16BC5", "fn_1A28C", "fn_1AF13",
        "fn_1AF6E", "fn_1B9B4", "fn_1BE62", "fn_1C858", "fn_1D564", "fn_1D950",
        "fn_1DBB2", "fn_1E6E3", "fn_1EA87", "fn_1ED68", "fn_25F0A", "ovl27_2F5D0",
        "ovl27_2FA98", "ovl27_2FE6E",
    }
)

GUEST_NAME_RE = re.compile(r"\b(?:fn|ovl\d+)_[0-9A-F]{5}\b")
FENCE_RE = re.compile(r"^\s*```.*?^\s*```[^\n]*$", re.M | re.S)
LINK_RE = re.compile(r"\]\(([^)\s]+)\)")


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
        "lifted_names": {f.get("lifted_name") for f in funcs if isinstance(f, dict)},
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
    m = re.search(r"project\s*\(\s*Lovelock\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)", text)
    if not m:
        raise InputError(f"{path}: project(Lovelock VERSION X.Y.Z) not found")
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


def build_rows(facts: dict) -> dict[str, str]:
    """Expected value for each row of the STATUS.md "Current numbers" table."""
    lift = facts["lift"]
    cat = facts["catalog"]
    save = facts["save"]
    return {
        "Lifted functions": (
            f"{lift['total']:,} ({lift['resident']:,} resident + {lift['overlay']:,} overlay)"
        ),
        "Generated chunks": str(lift["chunks"]),
        "Overlay thunks": str(lift["thunks"]),
        "Unresolved dynamic stubs": str(lift["stubs"]),
        "Catalog functions": (
            f"{cat['functions']} ({cat['resident_functions']} resident + "
            f"{cat['overlay_functions']} overlay)"
        ),
        "Catalog data entries": str(cat["data"]),
        "Host hook points": str(cat["host_hooks"]),
        "Catalog modules": str(cat["modules"]),
        "Playtest scenarios": str(facts["playtests"]),
        "Save file": f"{save['records']} table records, {save['bytes']:,} bytes",
    }


def build_markers(facts: dict) -> list[Marker]:
    ver = facts["version"]
    return [
        Marker("docs/RELEASE.md", "project version", f"Current project version: **{ver}**"),
        Marker(
            "README.md",
            "project version",
            f"Version `{ver}` (matching `CMakeLists.txt` and `CHANGELOG.md`)",
        ),
        Marker("CHANGELOG.md", "changelog heading", f"## {ver}"),
    ]


def read_doc(path: Path) -> str:
    try:
        return path.read_text(encoding="utf-8", errors="replace")
    except OSError as exc:
        raise InputError(f"cannot read {path}: {exc}") from exc


def check_numbers(root: Path, rows: dict[str, str]) -> list[str]:
    text = read_doc(root / "docs" / "STATUS.md")
    m = re.search(r"^## Current numbers\s*$(.*?)(?=^## |\Z)", text, re.M | re.S)
    if not m:
        return ["docs/STATUS.md: missing '## Current numbers' section"]
    found = {}
    for line in m.group(1).splitlines():
        cells = [c.strip() for c in line.strip().strip("|").split("|")]
        if line.lstrip().startswith("|") and len(cells) >= 2:
            found[cells[0]] = cells[1]
    errors = []
    for item, value in rows.items():
        if item not in found:
            errors.append(f"docs/STATUS.md: Current numbers has no '{item}' row (expected {value!r})")
        elif found[item] != value:
            errors.append(
                f"docs/STATUS.md: Current numbers '{item}' is {found[item]!r}, expected {value!r}"
            )
    return errors


def tracked_files(root: Path, suffixes: tuple[str, ...]) -> list[Path]:
    """Tracked files with these suffixes (all files if root is not a git checkout)."""
    if (root / ".git").exists():
        try:
            out = subprocess.run(
                ["git", "ls-files", "-z"], cwd=root, check=True, capture_output=True
            ).stdout.decode("utf-8")
        except (OSError, subprocess.CalledProcessError) as exc:
            raise InputError(f"git ls-files failed in {root}: {exc}") from exc
        paths = [root / name for name in out.split("\0") if name]
    else:
        paths = [p for p in root.rglob("*") if p.is_file()]
    return sorted(p for p in paths if p.suffix in suffixes and p.exists())


def heading_anchors(text: str) -> set[str]:
    """GitHub-style anchors for the headings in a Markdown document."""
    anchors: set[str] = set()
    seen: dict[str, int] = {}
    for m in re.finditer(r"^#{1,6}\s+(.*?)\s*#*\s*$", FENCE_RE.sub("", text), re.M):
        title = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", m.group(1))
        slug = re.sub(r"[^\w\- ]", "", title.lower()).replace(" ", "-")
        n = seen.get(slug, 0)
        seen[slug] = n + 1
        anchors.add(f"{slug}-{n}" if n else slug)
    return anchors


def check_links(root: Path) -> tuple[list[str], int]:
    errors = []
    count = 0
    for doc in tracked_files(root, (".md",)):
        text = read_doc(doc)
        rel = doc.relative_to(root).as_posix()
        prose = re.sub(r"`[^`\n]*`", "", FENCE_RE.sub("", text))
        for link in LINK_RE.findall(prose):
            if re.match(r"[A-Za-z][A-Za-z0-9+.-]*:", link):
                continue
            count += 1
            path, _, anchor = link.partition("#")
            target = doc.parent / path if path else doc
            if not target.exists():
                errors.append(f"{rel}: broken link '{link}'")
            elif anchor and target.suffix == ".md" and anchor not in heading_anchors(read_doc(target)):
                errors.append(f"{rel}: link '{link}' has no matching heading")
    return errors, count


def check_guest_names(
    root: Path, catalogued: set[str], allowed: frozenset[str] = UNCATALOGUED_OK
) -> list[str]:
    used: dict[str, str] = {}
    for src in tracked_files(root, (".c", ".h")):
        rel = src.relative_to(root).as_posix()
        if not rel.startswith("src/") or rel.startswith("src/recomp/gen/"):
            continue
        for lineno, line in enumerate(read_doc(src).splitlines(), 1):
            for name in GUEST_NAME_RE.findall(line):
                used.setdefault(name, f"{rel}:{lineno}")
    errors = [
        f"{where}: guest function {name} is not in analysis/semantic_symbols.toml; "
        "add an entry with evidence"
        for name, where in sorted(used.items())
        if name not in catalogued and name not in allowed
    ]
    errors += [
        f"tools/check_docs.py: remove {name} from UNCATALOGUED_OK "
        "(it is catalogued or no longer used)"
        for name in sorted(allowed)
        if name in catalogued or name not in used
    ]
    return errors


def check_repo(
    root: Path, allowed: frozenset[str] = UNCATALOGUED_OK
) -> tuple[list[str], dict]:
    facts = collect_facts(root)
    rows = build_rows(facts)
    errors = check_numbers(root, rows)
    for marker in build_markers(facts):
        if _norm(marker.text) not in _norm(read_doc(root / marker.path)):
            errors.append(
                f"{marker.path}: missing {marker.label} (expected \"{marker.text}\")"
            )
    link_errors, links = check_links(root)
    errors += link_errors
    errors += check_guest_names(root, facts["catalog"]["lifted_names"], allowed)
    return errors, {"numbers": len(rows), "links": links, "facts": facts}


def _write_fixture(base: Path) -> None:
    files = {
        "CMakeLists.txt": "project(Lovelock VERSION 9.8.7 LANGUAGES C)\n",
        "analysis/lift_report.txt": (
            "lifted resident=3 overlay=2 total=5\n"
            "chunks=2 overrides(thunks)=4 unresolved_stubs=1 lift_errors=0\n"
        ),
        "analysis/semantic_symbols.toml": (
            "schema = 1\n"
            '[[modules]]\nid = "m"\n'
            '[[functions]]\nid = "fr1"\noverlay = -1\nlifted_name = "fn_00001"\n'
            '[[functions]]\nid = "fo1"\noverlay = 0\nlifted_name = "ovl00_00002"\n'
            '[[data]]\nid = "d1"\n'
            '[[host_hooks]]\nid = "h1"\n'
        ),
        "tools/playtest.py": 'SCENARIOS = {"a": 1, "b": 2, "c": 3, "d": 4}\n',
        "tools/save_format.py": "EXPECTED_SIZE = 1234\nCHUNKS = ((0, 0, 1234, 1),)\n",
        "src/recomp/host.c": 'if (is("fn_00001") || is("ovl00_00002") || is("fn_0000A")) {}\n',
        "src/recomp/gen/recomp_000.c": "void fn_0FFFF(void) {}\n",
    }
    for name, text in files.items():
        (base / name).parent.mkdir(parents=True, exist_ok=True)
        (base / name).write_text(text, encoding="utf-8")
    facts = collect_facts(base)
    docs = {"README.md": "", "docs/RELEASE.md": "", "CHANGELOG.md": ""}
    for m in build_markers(facts):
        docs[m.path] += m.text + "\n"
    docs["README.md"] += (
        "[numbers](docs/STATUS.md#current-numbers) [web](https://example.com/x)\n"
        "`[code](missing.md)`\n\n```\n[fenced](missing.md)\n```\n"
    )
    docs["docs/STATUS.md"] = (
        "# Status\n\n## Current numbers\n\n| Item | Value | Source |\n|---|---|---|\n"
        + "".join(f"| {k} | {v} | x |\n" for k, v in build_rows(facts).items())
        + "\n## History\n\nOlder lift: 1,386 functions, 10 scenarios.\n"
    )
    for name, text in docs.items():
        (base / name).parent.mkdir(parents=True, exist_ok=True)
        (base / name).write_text(text, encoding="utf-8")


def run_selftest() -> int:
    allowed = frozenset({"fn_0000A"})
    # (name, file, old text, new text, expected error fragment)
    cases = [
        ("lift total drift", "analysis/lift_report.txt",
         "overlay=2 total=5", "overlay=3 total=6", "'Lifted functions'"),
        ("catalog count drift", "analysis/semantic_symbols.toml",
         '[[data]]\nid = "d1"\n', "", "'Catalog data entries'"),
        ("playtest count drift", "tools/playtest.py", '"d": 4}', '"d": 4, "e": 5}',
         "'Playtest scenarios'"),
        ("save size drift", "tools/save_format.py", "= 1234", "= 1235", "'Save file'"),
        ("missing row", "docs/STATUS.md", "| Generated chunks | 2 | x |\n", "",
         "no 'Generated chunks' row"),
        ("missing section", "docs/STATUS.md", "## Current numbers", "## Numbers",
         "missing '## Current numbers'"),
        ("version drift", "CMakeLists.txt", "9.8.7", "9.8.8", "missing project version"),
        ("changelog drift", "CHANGELOG.md", "## 9.8.7", "## 9.8.6", "missing changelog heading"),
        ("broken link", "README.md", "STATUS.md#", "GONE.md#", "broken link"),
        ("broken anchor", "README.md", "#current-numbers", "#old-numbers",
         "no matching heading"),
        ("uncatalogued guest function", "src/recomp/host.c", "fn_00001", "fn_0000B",
         "guest function fn_0000B"),
        ("stale allowlist entry", "src/recomp/host.c", "fn_0000A", "fn_00001",
         "remove fn_0000A"),
    ]
    failures: list[str] = []
    with tempfile.TemporaryDirectory(prefix="simearth_check_docs_") as tmp:
        root = Path(tmp)
        _write_fixture(root)
        errors, _ = check_repo(root, allowed)
        if errors:
            failures.append(f"clean fixture: {errors}")
        for name, rel, old, new, expected in cases:
            path = root / rel
            orig = path.read_text(encoding="utf-8")
            if old not in orig:
                failures.append(f"{name}: mutation target missing in {rel}: {old!r}")
                continue
            path.write_text(orig.replace(old, new, 1), encoding="utf-8")
            errors, _ = check_repo(root, allowed)
            path.write_text(orig, encoding="utf-8")
            if not any(expected in e for e in errors):
                failures.append(f"{name}: expected {expected!r} in {errors}")
        errors, _ = check_repo(root, allowed)
        if errors:
            failures.append(f"restored fixture: {errors}")

    total = len(cases) + 2
    if failures:
        print(f"check_docs selftest: FAILED ({len(failures)}/{total})", file=sys.stderr)
        for f in failures:
            print(f"  ERROR: {f}", file=sys.stderr)
        return 1
    print(f"check_docs selftest: ok, {total} cases")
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
            f"check_docs: OK ({stats['numbers']} numbers, {stats['links']} links; "
            f"lift={f['lift']['total']}, catalog={f['catalog']['functions']}f/"
            f"{f['catalog']['data']}d/{f['catalog']['host_hooks']}h, "
            f"playtests={f['playtests']}, save={f['save']['records']} records/"
            f"{f['save']['bytes']} bytes, version={f['version']})"
        )
    return 0


if __name__ == "__main__":
    sys.exit(main())
