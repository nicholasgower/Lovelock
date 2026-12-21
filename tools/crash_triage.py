#!/usr/bin/env python3
"""Read-only triage for Lovelock crash logs and artifacts.

This is the first stop after a hard-to-read crash report: it correlates a run
log, ``crash_report.txt`` and ``dispatch_misses.txt`` without dumping the
entire trace.  It never edits the repository, generated code, miss lists or
run artifacts, and it needs no game files.

Usage:
  py -3.14 tools/crash_triage.py work/debug/smoke
  py -3.14 tools/crash_triage.py work/playtest/globe_scroll --json
  py -3.14 tools/crash_triage.py --log work/run.log --report work/crash_report.txt
  py -3.14 tools/crash_triage.py --selftest

Exit status: 0 = analyzed (or selftest passed), 2 = missing/unreadable input.
"""
from __future__ import annotations

import argparse
import json
import re
import sys
from collections import Counter
from pathlib import Path

MAX_MISSES = 24
MAX_TRACE_REPEATS = 8
MAX_REPORT_LINES = 16

RE_MISS = re.compile(
    r"\[disp\]\s+(?:ovl(\d+)\s+)?MISS\s+([0-9A-Fa-f]{4}):([0-9A-Fa-f]{4})\s+lin=([0-9A-Fa-f]+)"
)
RE_MISS_SUMMARY = re.compile(
    r"\[disp\]\s+(\d+)\s+missed this run,\s+(\d+)\s+on the list"
)
RE_STACK = re.compile(
    r"\[STACK\]\s+main_ss_min_sp=([0-9A-Fa-f]{4})\s+limit=([0-9A-Fa-f]{4})\s+headroom=(-?\d+)"
)
RE_IRQ = re.compile(r"\[IRQ\]\s+(.*)")
RE_DOS_EXIT = re.compile(r"lifted program terminated via DOS exit code\s+(\d+)", re.I)
RE_DOS_TERM = re.compile(r"\[DOS\]\s+terminate \(4C\) code=(\d+)")
RE_REPORT_KIND = re.compile(r"^Kind:\s*(.+)$", re.M)
RE_REPORT_SUMMARY = re.compile(r"^Summary:\s*(.+)$", re.M)
RE_REPORT_EXIT = re.compile(r"^Exit code:\s*(-?\d+)$", re.M)


def decode_log(data: bytes) -> str:
    """Decode Lovelock logs, which may be UTF-8 or Windows UTF-16."""
    if data.startswith(b"\xff\xfe"):
        return data[2:].decode("utf-16-le", "replace")
    if data.startswith(b"\xfe\xff"):
        return data[2:].decode("utf-16-be", "replace")
    if data.startswith(b"\xef\xbb\xbf"):
        return data[3:].decode("utf-8", "replace")
    sample = data[:4096]
    if sample.count(b"\x00") > len(sample) // 8:
        try:
            return data.decode("utf-16-le", "replace")
        except UnicodeError:
            pass
    return data.decode("utf-8", "replace")


def read_text(path: Path) -> str:
    return decode_log(path.read_bytes())


def find_first(root: Path, names: list[str], patterns: list[str]) -> Path | None:
    for name in names:
        candidate = root / name
        if candidate.is_file():
            return candidate
    for pattern in patterns:
        matches = sorted(root.glob(pattern))
        if matches:
            return matches[0]
    return None


def _is_error_line(line: str) -> bool:
    low = line.lower()
    if "run-time error" in low or "r6000" in low or "r6001" in low:
        return True
    if "stack overflow" in low or "null pointer assignment" in low:
        return True
    if "[crash]" in low and "nested crash ignored" not in low:
        return True
    if "fatal" in low and "fatal error" not in low:
        return True
    return False


def parse_misses_text(text: str) -> list[dict]:
    """Parse dispatch_misses.txt lines (``<overlay|-1> <hex-linear>``)."""
    out = []
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        if len(parts) < 2:
            continue
        try:
            ovl = int(parts[0], 10)
            lin = int(parts[1], 16)
        except ValueError:
            continue
        out.append({"overlay": ovl, "linear": lin})
    return out


def parse_crash_report(text: str) -> dict:
    kind = RE_REPORT_KIND.search(text)
    summary = RE_REPORT_SUMMARY.search(text)
    exit_code = RE_REPORT_EXIT.search(text)
    lines = [ln.rstrip() for ln in text.splitlines() if ln.strip()]
    return {
        "kind": kind.group(1).strip() if kind else None,
        "summary": summary.group(1).strip() if summary else None,
        "exit_code": int(exit_code.group(1)) if exit_code else None,
        "head": lines[:MAX_REPORT_LINES],
    }


def analyze_text(log_text: str, report_text: str = "",
                 miss_file_text: str = "") -> dict:
    lines = log_text.splitlines()
    first_error_idx = None
    first_error_line = None
    errors = []
    stack = None
    irq = {}
    miss_events: list[dict] = []
    last_ctx = None
    trace_line = ""
    miss_summary = None
    watchdog = False
    dos_exit = None
    r6000 = False
    r6001 = False
    crash_markers = []
    for idx, line in enumerate(lines):
        low = line.lower()
        if _is_error_line(line):
            if first_error_idx is None:
                first_error_idx = idx
                first_error_line = line.strip()[:240]
            if len(errors) < 8:
                errors.append(line.strip()[:240])
        if "run-time error r6000" in low or "r6000" in low or "stack overflow" in low:
            r6000 = True
        if "run-time error r6001" in low or "r6001" in low or "null pointer assignment" in low:
            r6001 = True
        if line.startswith("[ctx] "):
            last_ctx = line.strip()[:300]
        m = RE_MISS.search(line)
        if m:
            ovl = int(m.group(1)) if m.group(1) is not None else -1
            miss_events.append({
                "overlay": ovl,
                "seg": m.group(2).upper(),
                "off": m.group(3).upper(),
                "linear": int(m.group(4), 16),
                "line": idx,
                "ctx": last_ctx,
            })
        m = RE_MISS_SUMMARY.search(line)
        if m:
            miss_summary = {"missed_this_run": int(m.group(1)),
                            "on_list": int(m.group(2))}
        m = RE_STACK.search(line)
        if m:
            stack = {
                "main_ss_min_sp": m.group(1).upper(),
                "limit": m.group(2).upper(),
                "headroom": int(m.group(3)),
            }
        m = RE_IRQ.search(line)
        if m:
            irq = {}
            for key, val in re.findall(r"([A-Za-z0-9_]+)=(-?\d+)", m.group(1)):
                try:
                    irq[key] = int(val)
                except ValueError:
                    pass
        if line.startswith("[trace] "):
            trace_line = line
        if "[watchdog]" in low:
            watchdog = True
        m = RE_DOS_EXIT.search(line) or RE_DOS_TERM.search(line)
        if m:
            dos_exit = int(m.group(1))
        if line.startswith("[CRASH]"):
            crash_markers.append(line.strip()[:240])

    # Aggregate unique miss targets, preserving first-seen order.
    grouped: dict[tuple[int, int], dict] = {}
    for ev in miss_events:
        key = (ev["overlay"], ev["linear"])
        if key not in grouped:
            grouped[key] = {
                "overlay": ev["overlay"],
                "linear": ev["linear"],
                "count": 0,
                "first_line": ev["line"],
                "context": ev["ctx"],
                "cascade_suspect": False,
            }
        grouped[key]["count"] += 1
        if not grouped[key]["context"] and ev["ctx"]:
            grouped[key]["context"] = ev["ctx"]
        if first_error_idx is not None and ev["line"] > first_error_idx:
            grouped[key]["cascade_suspect"] = True
    # File-only misses (for example when trace lines were not enabled).
    for item in parse_misses_text(miss_file_text):
        key = (item["overlay"], item["linear"])
        if key not in grouped:
            grouped[key] = {
                "overlay": item["overlay"],
                "linear": item["linear"],
                "count": 0,
                "first_line": None,
                "context": None,
                "cascade_suspect": bool(first_error_idx is not None),
                "from_miss_file": True,
            }
    misses = list(grouped.values())
    for m in misses:
        if m["first_line"] is None:
            m["verdict"] = "cascade-suspect" if m["cascade_suspect"] else "candidate"
        elif first_error_idx is None:
            m["verdict"] = "unexplained"
        elif m["first_line"] < first_error_idx:
            m["verdict"] = "candidate"
        else:
            m["verdict"] = "cascade-suspect"

    # Trace analysis: keep only bounded counters, never the raw 4096-name tail.
    trace_names = []
    if trace_line:
        body = trace_line.split(":", 1)[1] if ":" in trace_line else ""
        trace_names = body.split()
    trace_counts = Counter(trace_names)
    trace_repeats = [
        {"name": name, "count": count}
        for name, count in trace_counts.most_common(MAX_TRACE_REPEATS)
        if count > 1
    ]
    report = parse_crash_report(report_text) if report_text else {
        "kind": None, "summary": None, "exit_code": None, "head": []
    }

    outcome = "unknown"
    if r6000:
        outcome = "guest_stack_overflow"
    elif r6001:
        outcome = "guest_null_pointer"
    elif report.get("kind"):
        kind_low = str(report["kind"]).lower()
        if "host" in kind_low or "fault" in kind_low or "signal" in kind_low:
            outcome = "host_fault"
        elif "fatal" in kind_low or "validation" in kind_low:
            outcome = "fatal_validation"
        elif "r6000" in kind_low or "stack" in kind_low:
            outcome = "guest_stack_overflow"
        elif "r6001" in kind_low:
            outcome = "guest_null_pointer"
    elif crash_markers:
        outcome = "host_fault" if any("fault" in x.lower() for x in crash_markers) else "crash_marker"
    elif dos_exit not in (None, 0):
        outcome = "guest_fatal_exit"
    elif watchdog and not errors:
        outcome = "clean_watchdog"
    elif dos_exit == 0 and not errors:
        outcome = "clean_exit"

    warnings = []
    if r6000 and r6001:
        warnings.append("R6001 is secondary when R6000 is present; diagnose the stack overflow first")
    candidates = [m for m in misses if m["verdict"] == "candidate"]
    cascades = [m for m in misses if m["verdict"] == "cascade-suspect"]
    if cascades:
        warnings.append(f"{len(cascades)} miss(es) occurred after the first error or only in the miss file; treat as cascade suspects, not promotion candidates")
    if r6000 and not misses:
        warnings.append("guest stack overflow with no dispatch misses: inspect recursive guest paths and main-stack headroom, not the lift table")
    if stack and stack["headroom"] < 0:
        warnings.append("negative main-stack headroom: guest _chkstk overflow is confirmed")
    if stack:
        try:
            min_sp = int(stack["main_ss_min_sp"], 16)
            if min_sp < 0xC000:
                warnings.append("min SP is below the main-stack sampling threshold (0xC000); check for alternate-stack samples or host-side instrumentation")
        except ValueError:
            pass
    if trace_counts.get("fn_24706", 0) or trace_counts.get("fn_24531", 0):
        warnings.append("trace contains fn_24706 (_chkstk) / fn_24531 (CRT runtime-error path)")
    if report.get("kind") and outcome == "guest_stack_overflow" and "host" in str(report["kind"]).lower():
        warnings.append("crash_report kind says host fault while console has R6000; verify report provenance")

    return {
        "outcome": outcome,
        "errors": errors,
        "first_error_line": first_error_line,
        "first_error_index": first_error_idx,
        "stack": stack,
        "irq": irq,
        "misses": misses[:MAX_MISSES],
        "miss_count": len(misses),
        "candidate_count": len(candidates),
        "cascade_count": len(cascades),
        "miss_summary": miss_summary,
        "trace_entries": len(trace_names),
        "trace_repeats": trace_repeats,
        "trace_has_chkstk": bool(trace_counts.get("fn_24706")),
        "trace_has_runtime_error": bool(trace_counts.get("fn_24531")),
        "watchdog": watchdog,
        "dos_exit": dos_exit,
        "report": report,
        "crash_markers": crash_markers,
        "warnings": warnings,
    }


def analyze_paths(run_dir: Path | None, log_path: Path | None,
                  report_path: Path | None, misses_path: Path | None) -> tuple[dict, dict]:
    paths = {"log": log_path, "report": report_path, "misses": misses_path}
    if run_dir is not None:
        if run_dir.is_file():
            if paths["log"] is None:
                paths["log"] = run_dir
        else:
            if paths["log"] is None:
                paths["log"] = find_first(run_dir, ["run.log", "console.log"],
                                          ["*.log", "**/run.log"])
            if paths["report"] is None:
                paths["report"] = find_first(run_dir, ["crash_report.txt"],
                                             ["**/crash_report.txt"])
            if paths["misses"] is None:
                paths["misses"] = find_first(run_dir, ["dispatch_misses.txt"],
                                             ["**/dispatch_misses.txt"])
    if paths["log"] is None or not paths["log"].is_file():
        raise FileNotFoundError("no run log found (pass a run directory or --log FILE)")
    log_text = read_text(paths["log"])
    report_text = read_text(paths["report"]) if paths["report"] and paths["report"].is_file() else ""
    miss_text = read_text(paths["misses"]) if paths["misses"] and paths["misses"].is_file() else ""
    result = analyze_text(log_text, report_text, miss_text)
    result["sources"] = {k: (str(v) if v else None) for k, v in paths.items()}
    return result, paths


def print_summary(result: dict) -> None:
    print(f"CRASH TRIAGE outcome={result['outcome']}")
    src = result.get("sources", {})
    print(f"  log={src.get('log')}")
    if src.get("report"):
        print(f"  report={src['report']}")
    if src.get("misses"):
        print(f"  misses={src['misses']}")
    if result["first_error_line"]:
        print(f"  first error (line {result['first_error_index']}): {result['first_error_line']}")
    for line in result["errors"][:4]:
        if line != result["first_error_line"]:
            print(f"  error: {line}")
    stack = result["stack"]
    if stack:
        print(f"  stack: min_sp={stack['main_ss_min_sp']} limit={stack['limit']} "
              f"headroom={stack['headroom']}")
    if result["irq"]:
        irq = " ".join(f"{k}={v}" for k, v in sorted(result["irq"].items())
                       if k in ("unbalanced", "eoi_auto", "pic_eoi", "kbd_events"))
        if irq:
            print(f"  irq: {irq}")
    print(f"  misses: {result['miss_count']} unique "
          f"({result['candidate_count']} candidate, {result['cascade_count']} cascade-suspect)")
    for m in result["misses"][:12]:
        where = f"ovl{m['overlay']}" if m["overlay"] >= 0 else "resident"
        ctx = f" ctx={m['context']}" if m.get("context") else ""
        print(f"    [{m['verdict']}] {where} {m['linear']:05X} count={m['count']}{ctx}")
    if result["miss_count"] > 12:
        print(f"    ... {result['miss_count'] - 12} more (see --json)")
    if result["trace_entries"]:
        reps = ", ".join(f"{r['name']}x{r['count']}" for r in result["trace_repeats"][:5])
        print(f"  trace: {result['trace_entries']} entries; repeats: {reps or '(none)'}; "
              f"chkstk={result['trace_has_chkstk']} runtime_error={result['trace_has_runtime_error']}")
    if result["report"].get("kind"):
        print(f"  report: kind={result['report']['kind']} summary={result['report']['summary']}")
    for w in result["warnings"]:
        print(f"  WARN: {w}")


def selftest() -> int:
    failures = 0
    checks = 0

    def need(cond: bool, msg: str) -> None:
        nonlocal failures, checks
        checks += 1
        if not cond:
            failures += 1
            print(f"FAIL selftest: {msg}")

    r6000_log = "\n".join([
        "[ctx] ovl miss: fn_1C8BD fn_24706 ovl00_2B0DC",
        "[disp] ovl5 MISS 2C8A:0000 lin=2C8A0",
        "run-time error R6000 - stack overflow",
        "run-time error R6001 - null pointer assignment",
        "[disp] MISS 004F:0E08 lin=012F8",
        "[trace] dos terminate: last 4 lifted calls (oldest first): fn_05845 fn_24706 fn_24531 fn_26946",
        "[STACK] main_ss_min_sp=D31E limit=D340 headroom=-2",
        "[IRQ] timer_dispatches=10 kbd_events=0 unbalanced=0 eoi_auto=0",
        "[disp] 2 missed this run, 2 on the list -> work/dispatch_misses.txt",
    ])
    r = analyze_text(r6000_log, miss_file_text="5 2C8A0\n-1 012F8\n")
    need(r["outcome"] == "guest_stack_overflow", "R6000 classification")
    need(r["candidate_count"] == 1 and r["misses"][0]["verdict"] == "candidate", "pre-error miss candidate")
    need(any(m["verdict"] == "cascade-suspect" for m in r["misses"]), "post-error miss cascade")
    need(any("R6001 is secondary" in w for w in r["warnings"]), "R6001 warning")
    need(r["trace_has_chkstk"] and r["trace_has_runtime_error"], "trace markers")

    host_log = "\n".join([
        "[CRASH] host fault: access violation",
        "Kind: host_fault",
        "Summary: access violation",
        "[STACK] main_ss_min_sp=E000 limit=D340 headroom=3264",
    ])
    r = analyze_text(host_log)
    need(r["outcome"] == "host_fault", "host fault classification")
    need(not any("R6001 is secondary" in w for w in r["warnings"]), "no R6001 warning for host fault")

    clean_log = "\n".join([
        "[watchdog] 2s elapsed - exiting",
        "[STACK] main_ss_min_sp=E0ED limit=D340 headroom=3501",
        "[IRQ] timer_dispatches=20 kbd_events=0 unbalanced=0 eoi_auto=0",
        "[disp] 0 missed this run, 0 on the list -> work/dispatch_misses.txt",
    ])
    r = analyze_text(clean_log)
    need(r["outcome"] == "clean_watchdog", "clean watchdog classification")
    need(r["miss_count"] == 0 and not r["warnings"], "clean run has no warnings")

    alt_log = "\n".join([
        "run-time error R6000 - stack overflow",
        "[STACK] main_ss_min_sp=92B2 limit=D340 headroom=-16526",
    ])
    r = analyze_text(alt_log)
    need(any("below the main-stack sampling threshold" in w for w in r["warnings"]), "alternate-stack warning")

    # UTF-16 log decoding.
    need(decode_log("R6000".encode("utf-16-le")).startswith("R6000"), "UTF-16 decode")
    need(parse_misses_text("5 2C8A0\n-1 012F8\n")[0]["linear"] == 0x2C8A0, "miss file parse")

    print(f"crash_triage selftest: {'OK' if failures == 0 else 'FAILED'} "
          f"({checks - failures}/{checks})")
    return 1 if failures else 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("run_dir", nargs="?", help="run directory (or log file)")
    ap.add_argument("--log", type=Path, help="explicit run log path")
    ap.add_argument("--report", type=Path, help="explicit crash_report.txt path")
    ap.add_argument("--misses", type=Path, help="explicit dispatch_misses.txt path")
    ap.add_argument("--json", action="store_true", help="print machine-readable JSON")
    ap.add_argument("--selftest", action="store_true", help="run embedded fixtures")
    args = ap.parse_args(argv)
    if args.selftest:
        return selftest()
    run_dir = Path(args.run_dir) if args.run_dir else None
    if run_dir is None and args.log is None:
        ap.error("give a run directory, --log FILE, or --selftest")
    try:
        result, _ = analyze_paths(run_dir, args.log, args.report, args.misses)
    except (OSError, FileNotFoundError) as exc:
        print(f"crash_triage: {exc}", file=sys.stderr)
        return 2
    if args.json:
        print(json.dumps(result, indent=2, sort_keys=True))
    else:
        print_summary(result)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
