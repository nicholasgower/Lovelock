#!/usr/bin/env python3
"""Check that every guest function a host hook compares by name is registered.

recomp_enter_site() skips all hooks for functions missing from g_hooked_fns in
src/recomp/runtime16.c, so a forgotten entry would silently disable a feature.

    python tools/check_hook_names.py
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

SRC = Path(__file__).resolve().parent.parent / "src"
COMPARE = re.compile(r'\bstrcmp\(\s*fn\s*,\s*("(?:fn|ovl\d+)_[0-9A-F]+"|[A-Z][A-Z0-9_]+)\s*\)')
# Compare the current function for other reasons, not from recomp_enter().
EXEMPT_FILES = {"video.c"}


def main() -> int:
    runtime = (SRC / "recomp" / "runtime16.c").read_text(encoding="utf-8")
    table = re.search(r"g_hooked_fns\[\]\s*=\s*\{(.*?)\};", runtime, re.S)
    if not table:
        print("check_hook_names: g_hooked_fns not found in runtime16.c")
        return 1
    listed = set(re.findall(r'"[^"]+"|\b[A-Z][A-Z0-9_]+\b', table[1]))
    missing = []
    used = set()
    for path in sorted(SRC.rglob("*.c")):
        if "gen" in path.parts or path.name in EXEMPT_FILES:
            continue
        text = path.read_text(encoding="utf-8")
        for m in COMPARE.finditer(text):
            used.add(m[1])
            if m[1] not in listed:
                line = text.count("\n", 0, m.start()) + 1
                missing.append(f"{path.relative_to(SRC.parent)}:{line}: {m[1]}")
    for item in missing:
        print(f"not in g_hooked_fns: {item}")
    if not used:
        print("check_hook_names: found no hooks; the pattern needs updating")
        return 1
    print(f"check_hook_names: {'FAILED' if missing else 'OK'} "
          f"({len(used)} hooked functions)")
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main())
