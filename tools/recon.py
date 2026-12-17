"""Run the pcrecomp 16-bit reconnaissance tools against the SimEarth DOS files.

Usage (from anywhere; run with an interpreter that has capstone, e.g. py -3.14):

    py -3.14 tools/recon.py

Paths can be overridden with the PCRECOMP and SIMEARTH_DIR environment
variables. Outputs are written under analysis/:

    analysis/report.txt    catalog + analyze.py report
    analysis/symbols.toml  first-pass 16-bit function symbol table
"""
from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PCRECOMP = Path(os.environ.get("PCRECOMP", r"C:\Users\steph\Documents\pcrecomp"))
SIMEARTH_DIR = Path(
    os.environ.get(
        "SIMEARTH_DIR",
        r"C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth",
    )
)
EXE = SIMEARTH_DIR / "SIMEARTH.EXE"
ANALYSIS = ROOT / "analysis"


def run(cmd: list[str], *, cwd: Path) -> subprocess.CompletedProcess[str]:
    print("+", " ".join(cmd))
    return subprocess.run(
        cmd,
        cwd=str(cwd),
        capture_output=True,
        text=True,
        errors="replace",
    )


def main() -> int:
    if not EXE.is_file():
        print(f"SIMEARTH.EXE not found: {EXE}", file=sys.stderr)
        return 1
    if not (PCRECOMP / "tools" / "disasm" / "analyze.py").is_file():
        print(f"pcrecomp checkout not found: {PCRECOMP}", file=sys.stderr)
        return 1

    try:
        import capstone  # noqa: F401
    except ImportError:
        print(
            "capstone is not available to this interpreter "
            f"({sys.executable}). Try: py -3.14 tools/recon.py",
            file=sys.stderr,
        )
        return 1

    ANALYSIS.mkdir(exist_ok=True)
    report = ANALYSIS / "report.txt"
    symbols = ANALYSIS / "symbols.toml"

    sections: list[tuple[str, subprocess.CompletedProcess[str]]] = []

    catalog = run(
        [sys.executable, "tools/pe/catalog.py", str(SIMEARTH_DIR)],
        cwd=PCRECOMP,
    )
    sections.append(("catalog.py", catalog))

    analyze = run(
        [sys.executable, "tools/disasm/analyze.py", str(EXE)],
        cwd=PCRECOMP,
    )
    sections.append(("analyze.py", analyze))

    analyze_syms = run(
        [sys.executable, "tools/disasm/analyze.py", str(EXE), "-symbols", str(symbols)],
        cwd=PCRECOMP,
    )
    if analyze_syms.returncode != 0:
        sections.append(("analyze.py -symbols", analyze_syms))

    failed = False
    with report.open("w", encoding="utf-8") as out:
        out.write(f"SimEarth DOS recon\n")
        out.write(f"pcrecomp: {PCRECOMP}\n")
        out.write(f"target:   {EXE}\n")
        out.write(f"python:   {sys.executable}\n\n")
        for title, proc in sections:
            out.write(f"================ {title} (exit {proc.returncode}) ================\n")
            out.write(proc.stdout)
            if proc.stderr.strip():
                out.write("\n--- stderr ---\n")
                out.write(proc.stderr)
            out.write("\n")
            if proc.returncode != 0:
                failed = True
                print(f"{title} failed (exit {proc.returncode})", file=sys.stderr)
                if proc.stderr.strip():
                    print(proc.stderr, file=sys.stderr)

    print(f"wrote {report.relative_to(ROOT)}")
    if symbols.is_file():
        print(f"wrote {symbols.relative_to(ROOT)}")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
