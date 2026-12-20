#!/usr/bin/env python3
"""Validate recomplauncher.json against the RecompLauncher schema and checks.

Usage:
  py -3.14 tools/check_recomplauncher.py [--schema PATH]

The JSON schema is fetched from https://recomplauncher.com/schema/recomplauncher.json
unless --schema points at a local copy.  jsonschema must be installed.
"""
from __future__ import annotations

import argparse
import json
import subprocess
import sys
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MANIFEST = ROOT / "recomplauncher.json"
SCHEMA_URL = "https://recomplauncher.com/schema/recomplauncher.json"


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--schema", default=None)
    ap.add_argument("--manifest", default=str(MANIFEST))
    args = ap.parse_args()
    try:
        import jsonschema
    except Exception as exc:
        print(f"error: jsonschema is required: {exc}", file=sys.stderr)
        return 2

    manifest_path = Path(args.manifest)
    data = json.loads(manifest_path.read_text(encoding="utf-8"))
    if args.schema:
        schema = json.loads(Path(args.schema).read_text(encoding="utf-8"))
    else:
        local = ROOT / "work" / "recomplauncher.schema.json"
        if local.is_file():
            schema = json.loads(local.read_text(encoding="utf-8"))
        else:
            try:
                req = urllib.request.Request(
                    SCHEMA_URL, headers={"User-Agent": "Lovelock-release-check/1.0"})
                with urllib.request.urlopen(req, timeout=30) as r:
                    schema = json.loads(r.read().decode("utf-8"))
            except Exception:
                # The site may reject CI agents with a 403; curl is available
                # on the hosted runners and sends its own User-Agent.
                raw = subprocess.check_output(
                    ["curl", "-fsSL", "-A", "Lovelock-release-check/1.0", SCHEMA_URL],
                    timeout=30)
                schema = json.loads(raw.decode("utf-8"))
    jsonschema.Draft7Validator.check_schema(schema)
    errs = sorted(jsonschema.Draft7Validator(schema).iter_errors(data),
                  key=lambda e: list(e.path))
    for e in errs:
        print(f"SCHEMA ERROR {list(e.path)}: {e.message}")

    # Project checks beyond JSON schema.
    if data.get("repo") != "nicholasgower/Lovelock":
        errs.append(f"repo is {data.get('repo')!r}, expected 'nicholasgower/Lovelock'")
    start = data.get("start", {})
    prepare = data.get("prepare", {})
    if start.get("program") != prepare.get("program"):
        errs.append("start.program and prepare.program must match")
    for prog in start.get("program", []):
        if not any(tok in prog.lower() for tok in ("lovelock", ".exe", ".appimage")):
            errs.append(f"unexpected program name {prog!r}")
    if prepare.get("keeps_copy") is not True:
        errs.append("prepare.keeps_copy must be true so updates rebuild from {data}/build/game")
    if not prepare.get("done"):
        errs.append("prepare.done must name the ready marker")
    if not data.get("inputs"):
        errs.append("Easy Setup requires a game input")
    folder_names = set(data.get("folders", {}))
    for action in data.get("actions", []):
        if action.get("open") and action["open"] not in folder_names:
            errs.append(f"action {action.get('id')} opens unknown folder {action['open']}")
    if not data.get("saves"):
        errs.append("saves must be listed for save backups")
    if data.get("looks", {}).get("allowed") is not False:
        errs.append("looks.allowed should be false for the custom EGA framebuffer")

    for msg in errs:
        if not msg.startswith("SCHEMA ERROR"):
            print(f"CHECK ERROR: {msg}")
    if errs:
        print(f"check_recomplauncher: FAILED ({len(errs)} error(s))")
        return 1
    print("check_recomplauncher: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
