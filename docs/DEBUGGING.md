# Debugging guest crashes, dispatch misses and stack corruption

Practical workflow for lifted SimEarth bugs involving rapid input, unlifted
targets, guest stack/register corruption or `R6000`/`R6001`.  For the full
issue #2 writeup see [TESTING.md](TESTING.md) and [PLAYTEST.md](PLAYTEST.md);
for lift mechanics see [LIFT.md](LIFT.md).

## 1. Root-cause misses vs cascading corruption

`work/dispatch_misses.txt` records deduplicated misses as
`<overlay_index_or_-1> <linear_address>` (for example `5 2C8A0` and
`-1 012F8`).  With `SIMEARTH_TRACE=1` the log also shows every occurrence:

- `[disp] ovl5 MISS 2C8A:0000 lin=2C8A0` plus a `[ctx] ovl miss:` line naming
  the recent lifted calls (`... fn_0E904 ... fn_2AD0C ovl05_2C6A9 fn_16BC5 ...`)
  is a root-cause candidate: the target is a plausible linear address in a
  loaded overlay/resident range, appears before stack failure, and has a
  coherent call context.
- Cascading garbage after stack/BP corruption looks like
  `MISS 004F:0E08 lin=012F8` (or `005F:0E08 lin=01318`),
  `MISS 6E75:5220 lin=73970` and `MISS 6668:8677 lin=6ECF7`: random-looking
  segment:offset pairs, usually after `R6000`/`R6001` or
  `[DOS] terminate (4C) code=255`, with no sensible caller.  Do **not** add
  these to `analysis/lift_misses.txt`; fix the first real miss and rerun.
- Correlate the log in order: `[disp]`/`[ctx]`/`[trace]` lines, the
  `[IRQ]` summary, final `SP=` and the guest error output.  Guest error text
  can be buffered/delayed relative to the causal miss; do not judge only from
  the final dispatch-miss list.
- `fn_24706` is guest `_chkstk`; it compares SP with `DS:B652`.  Failure
  tail-jumps to `fn_24531` (the guest runtime error/exit path), producing
  `run-time error R6000 - stack overflow`; corrupted pointer writes can then
  produce `R6001 - null pointer assignment`.  Normal main-stack SP is around
  `E4xx`-`E6xx`; issue #2 collapsed to `SP=5353`/`5345` (caller log `5345`).
- Guest internal interrupt stacks (`0x92B2` mouse callback, `0x95B2` timer
  ISR) are deliberately below the `_chkstk` limit; distinguish them from
  main-stack collapse by checking `SS:SP`/BP and the calling context.
- The trace ring records only lifted function entries (4096 entries).  A
  long-running loop can push its caller out of the ring, and a missing
  epilogue returns without any new entry; use `[disp]` context plus temporary
  `recomp_enter` instrumentation logging `SS:SP/BP` (and a short entry ring
  when SP looks low) if needed.  Revert debug code before committing.
- Inspect `analysis/lift_report.txt` (entries, promoted misses, counts),
  `src/recomp/gen/recomp_dispatch.c` (`g_disp`/`g_ovl_addr` tables),
  `recomp_all.h` prototypes and the generated function body.  Disassemble the
  original bytes with `py -3.14` + capstone; for overlays remember the section
  code offset is `file_off + ((relcnt + 3) / 4) * 16` (GLOBE section 5 code
  starts at file offset `0xF10` for linear `0x2C6A0`).

## 2. Validating and promoting a miss safely

1. Confirm the target is real code at an instruction boundary inside a loaded
   code section, reachable by a branch, fallthrough or call.  Reject zero
   bytes, data tables, relocation/sentinel values, tiny/random addresses and
   `0x3443F`/`0x0FF8A`/`0x000E0`-style bogus targets.  A valid target does not
   need a function prologue: shared epilogues and fallthrough tails are normal.
2. Check its control flow and stack contract: find the generated
   `recomp_tail_set_dispatch(...)`, `dispatch_far/near` or caller branch, and
   verify the target expects the caller's BP/frame (for example a tail that
   ends in `pop bp; retf`).
3. Add only the minimal curated line `<overlay_idx> <linear>` to
   `analysis/lift_misses.txt` (issue #2: `5 2C8A0`).  Keep formatting minimal
   and never promote cascading garbage.
4. Relift with `py -3.14 tools/lift_simearth.py`.  Verify the
   `analysis/lift_report.txt` diff contains only the expected promotion
   (`promoted ovl05 dispatch miss 2C8A0..2C8AC`) and count changes (`ovl05`
   entries 5 -> 6, overlay 310 -> 311, total 1,564 -> 1,565), with no extra
   promotions.  Inspect the new generated prototype/dispatch entry/body and
   rebuild Release.
5. Rerun the reproduction and confirm `0 missed this run`, no `R6000`/`R6001`
   and clean shutdown.  Update current-state docs counts and run
   `py -3.14 tools/check_docs.py`; `src/recomp/gen/` stays gitignored.

## 3. Fallthrough-tail pattern (issue #2)

`ovl05_2C6A9` branches to the shared epilogue `ovl05_2C8A5` on the
pending-input path, but when `ss:853F == 0` falls through to an unlifted tail
at `2C8A0`:

```asm
2C8A0: lcall 0x1692, 0x1e8   ; fn_16B08
2C8A5: dec byte ss:[0x7fcc]
2C8AA: pop bp
2C8AB: retf
```

The lifter emitted `recomp_tail_set_dispatch(cpu, 0x2C8A, 0)` for the
fallthrough.  Dispatch missed, so the `lcall`, `dec`, `pop bp` and `retf` never
ran: `ovl05_2C6A9` returned with BP still pointing at its own frame and its
pushed frame/return/argument words still live.  An ancestor later executed
`mov sp,bp`/`pop bp`/`retf` with the wrong BP, collapsing SP from ~`E4xx` to
~`5353`; the next stack-probing function (`fn_05845` -> `fn_24706`) failed
`_chkstk` and triggered `R6000`/`R6001`, followed by garbage dispatch targets.
The called helper was fine; the missing lifted fallthrough entry was the bug.
When generated code tail-dispatches to an address not in the dispatch table,
check whether it is a real fallthrough/shared tail and promote it (or fix the
driver/lifter only if the change is generic and upstream-worthy).

## 4. Headless reproduction and regression testing

Rapid-input/Globe-window reproduction (`globe_scroll` in `tools/playtest.py`):

- Start a **running** New Planet flow (`new_world_flow_mouse(pause_ms=None)`),
  click the Globe button at `(583,306)` around 13 s, then press at `(330,140)`
  and sweep the left button every ~15 ms inside the Globe display rect
  `x=275..383, y=118..169` for ~4.5 s, then release.  Run with
  `SIMEARTH_HEADLESS=1`, `SIMEARTH_TRACE=1` and a 22 s watchdog.
- Coordinates matter: this drag enters the runtime scroll/redraw path via
  `ds:4B2D:[5D24..5D2A]` (`274..384,117..170`); an earlier drag at globe
  centre `(330,210)` stayed outside the rect and did not reproduce.  Verify
  the path was entered (trace/debug entry, snapshot change), not just that
  mouse events were delivered.  Use running simulation; pausing may avoid the
  redraw/timing regime.
- Capture pre/drag snapshots (e.g. 14100 ms and 16000 ms) and assert a
  generous diff threshold rather than exact animated pixels/hashes.
- Assert: clean watchdog exit (`rc=3` plus `[watchdog]`), no `run-time error`,
  `R6000`, `R6001`, `null pointer assignment` or `stack overflow`, no
  `[disp] ... MISS` and `0 missed this run`, `parse_irq_summary` reports
  `unbalanced=0`, and `common_boot_checks` sees no `[chkstk] FAIL`/unhandled
  INT/port.  Check input delivery via `run.has_input(...)`.
- Pre-fix this scenario gives `rc=255`, 4 misses and `R6000`/`R6001`;
  post-fix it passes.  Keep tests headless; do not launch visible windows or
  drive the desktop.

## 5. Pitfalls observed

- **Pre-existing unrelated failures:** `energy_controls` fails on this baseline
  because it asserts `mouse 400,56 buttons=1` while
  `SPEED_ITEMS["moderate"]` is `(400,70)`.  Verify failures independently with
  `--only energy_controls` and report them separately rather than attributing
  them to a lift change.
- **Relift/doc bookkeeping:** relifting updates tracked
  `analysis/lift_report.txt`; current-state docs markers include lift counts,
  playtest scenario count and the CHANGELOG marker.  Update them together and
  run `check_docs.py`; never commit generated `src/recomp/gen/`, `work/` or
  temporary debug patches.
- **Do not over-promote:** a miss list is not a seed list.  Add only verified
  code targets; leave garbage/zero/data/sentinel targets out and recheck after
  the real miss is fixed.
