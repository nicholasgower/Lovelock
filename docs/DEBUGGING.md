# Debugging guest crashes, dispatch misses and stack corruption

Practical guide for lifted SimEarth failures.  It combines two related but
distinct crash classes:

- **Part 1 - Dispatch misses and unlifted fallthrough tails:** a missing lift
  target skips an epilogue, corrupts guest BP/SP and produces downstream
  `R6000`/`R6001` plus cascading garbage misses (issue #2).
- **Part 2 - Guest stack exhaustion in long-running simulations:** legitimate
  recursive guest code outgrows the small DOS stack (issue #1).

For the full case studies see [TESTING.md](TESTING.md), [PLAYTEST.md](PLAYTEST.md),
[MENU_SPEED.md](MENU_SPEED.md) and [LIFT.md](LIFT.md).

## Tooling quick start

Three read-only/game-free helpers make the workflows below repeatable:

```powershell
# Run a headless repro in work/debug/<name>/run and collect artifacts
py -3.14 tools\debug_run.py --exe build\Lovelock.exe --game-dir <dir> `
    --name globe --seconds 22 --mouse "<script>" --memdump

# Summarize the log/report/misses without dumping the full trace
py -3.14 tools\crash_triage.py work\debug\globe
py -3.14 tools\crash_triage.py work\debug\globe --json

# Validate a miss target before adding it to analysis/lift_misses.txt
py -3.14 tools\inspect_miss.py 5 2C8A0 --game-dir <dir>
py -3.14 tools\inspect_miss.py -1 3443F --game-dir <dir>

# Game-free self-checks (also run in hosted CI)
py -3.14 tools\crash_triage.py --selftest
py -3.14 tools\debug_run.py --selftest
py -3.14 tools\inspect_miss.py --selftest
```

`debug_run.py` scrubs inherited `SIMEARTH_*`/`SDL_*` variables, forces
headless+trace+watchdog, writes only under `work/debug/`, and records
`artifacts.json`. `crash_triage.py` never edits anything; it classifies the
outcome, highlights stack/IRQ/trace signals and labels pre-error misses as
candidates versus post-error/cascade suspects. `inspect_miss.py` is read-only
and shows the overlay file offset, bytes, decoded instructions (Capstone when
installed, raw hints otherwise), existing seed/generated-dispatch status and a
bogus/zero/data/candidate verdict.

## Part 1 - Dispatch misses, unlifted tails and stack/register corruption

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
   and clean shutdown.  Update the numbers table in `docs/STATUS.md` and run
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
  `analysis/lift_report.txt`; lift, catalog and playtest counts live only
  in the `docs/STATUS.md` numbers table.  Update it and run `check_docs.py`; never commit generated `src/recomp/gen/`, `work/` or
  temporary debug patches.
- **Do not over-promote:** a miss list is not a seed list.  Add only verified
  code targets; leave garbage/zero/data/sentinel targets out and recheck after
  the real miss is fixed.


## Part 2 - Guest stack exhaustion and long-run failures

## 6. Guest stack model

| Item | Value / behavior |
|---|---|
| MZ initial stack | `SS:SP = 5E8D:1400` (top linear `0x5FCD0`) |
| Startup relocation | `fn_24456` sets `SS = 0x5169` (`DGROUP`) and adds `0xD23E` to SP, placing the initial main-stack SP at `~0xE63E` (linear `~0x5FCCE`, just below the DOS heap start `0x5FD00`). |
| Main-stack floor / `_chkstk` limit | Word at `DGROUP:B652` (`0x5169:B652`), normally `0xD340`. `fn_24706` (`crt_chkstk`) subtracts the function frame size from SP and if the result borrows or is below `DS:B652`, chains to `fn_24531` (CRT stack-overflow handler). |
| Main-stack space | Roughly `0xE63E - 0xD340` = ~4.8 KB. This is small enough that deep guest recursion overflows quickly. |
| Main-stack samples | `SS = 0x5169` and `SP` in the main range (`>= ~0xD340`, above `0xC000` for tracking). |
| Alternate sound stack | `5169:B272` during sound driver handlers. |
| Alternate timer stack | `5169:95B2` during the game INT 08h hook/chain (`fn_16F10` saves old SS:SP in `1692:0131/0133`). |
| Alternate mouse callback stack | `5169:92B2` during the INT 33h callback path (`fn_16DA3` switches stacks and calls sound/UI work). |
| Nested alternate-stack use | Can push below `0x92B2` (seen around `0x91C0`), still inside the same `0x5169` segment. |

**Do not confuse the DGROUP segment with one stack.**  Sound/timer/mouse code
switches SP to private stacks in the same `0x5169` segment, and those SP values
are below `DS:B652`.  A raw minimum of every `SS == 0x5169` sample will look
like a catastrophic stack overflow during ordinary gameplay.  Main-stack
tracking must filter out samples in the alternate-stack ranges (the runtime
uses `SP >= 0xC000` and also skips IRQ dispatch samples).  Conversely, a
genuine main-stack overflow shows SP just below `0xD340` (issue #1 ended at
`D31E`/`D32E`).

Other stack switches exist in guest code (for example the startup optional
alternate stack word at `29D9:0894`, and the `0x200` stack switch in
`fn_29DC5`); they are not the main DOS C stack and are not the place to look
for normal C recursion growth.

### Host C stack is not the guest stack

- Guest functions run as generated C functions; host C calls/tail jumps consume
  the **host** call stack, while guest `SS:SP`, pushes, locals and `_chkstk`
  live in emulated guest memory (`cpu->mem`).
- Guest stack exhaustion is detected/raised by guest `_chkstk` (`fn_24706`):
  the CRT prints `run-time error R6000 - stack overflow` and exits through DOS
  (`INT 21h/4Ch`, code 255).  It is not a host crash.
- Host C stack exhaustion (for example mutually tail-jumping lifted UI loops)
  manifests as a host `0xC00000FD` / access violation with no guest R6000 and
  is fixed in the lift/runtime trampoline (`recomp_tail_set`,
  `recomp_tail_set_dispatch`, `recomp_run_tail`, `recomp_tail_drain`), not
  by changing guest SP.
- If a generated function recurses directly in C into another generated C
  function (as guest recursion does), every guest frame also uses some host C
  stack in this recompiler.  A host-side override that turns the traversal
  iterative removes both the guest SP growth and the host recursion for that
  path.

## 7. Reproducing and diagnosing guest stack failures headlessly

### Repro recipe

1. Start from a clean workdir; run the existing headless harness
   (`tools/playtest.py` is the easiest way to script the full File -> New
   Planet -> simulation flow).
2. For long simulated time, select `Speed -> Uncapped` (row 28 in the patched
   menu) and dismiss evolution/event modals with timed `Enter` keys.  At
   normal host speed Uncapped reaches multi-billion-year states in tens of
   seconds; `Ultra Fast` and the original speeds use the same simulation path
   but take proportionally longer.
3. If the failure is time-dependent, `SIMEARTH_TIME_SCALE=N` (1..32) scales
   the guest BIOS/PIT timer clock and timer IRQ rate, which accelerates
   Fast/Moderate/Slow/Ultra pacing.  It does **not** accelerate scripted input
   timings (those stay wall-clock) and does not make Uncapped faster beyond
   host compute limits because Uncapped already ignores the timer wait.
   Observed at `SIMEARTH_TIME_SCALE=8`: Ultra Fast reached ~3.95B simulated
   years in 50 s and showed the same growing scan depth.
4. Set `SIMEARTH_WATCHDOG=<seconds>` and a scripted mouse/key timeline; use
   `SIMEARTH_SNAP_SCRIPT`/`SIMEARTH_SNAP_MS` for periodic evidence.
5. For memory forensics set `SIMEARTH_MEMDUMP=1`; on normal exit or guest
   `INT 21h` terminate the host still writes `work/mem.bin` (the first
   `0xA0000` bytes of guest physical memory).  `work/` is gitignored.

### Failure signatures to look for

- Log text: `run-time error R6000`, `- stack overflow`, followed by
  `[DOS] terminate (4C) code=255` (or nonzero DOS termination).  `R6001`
  (`null pointer assignment`) can also appear if the CRT exit check observes
  corrupted/null-page state; treat it as a consequence/secondary symptom when
  R6000 is present, not as the primary cause.
- Trace tail (with `SIMEARTH_TRACE=1`): repeated calls to the recursive guest
  function interleaved with `fn_24706` (`_chkstk`), then the CRT error/exit
  chain `fn_24531 -> fn_246DE -> fn_249C7/fn_2499C -> ... -> fn_26946`.
  Do not mistake a long trace of ordinary simulator/graphics calls for the
  cause; look for the repeating recursive pattern and the final stack-depth
  cap.
- Final host line: `lifted entry returned (halted=1 AX=4CFF SP=xxxx)` where
  `SP` is below the main-stack limit (`0xD340`).
- `[STACK]` report line (see below) showing negative/very small headroom.
- No `[chkstk] FAIL` line exists in the current runtime; the existing test
  patterns also reject that literal and `run-time error`/`stack overflow`.
- `[disp] 0 missed this run`: dispatch misses are **not** required for a
  stack-overflow failure.  A trace's repeated function names do not imply
  missing seeds.  Conversely, `[disp] ... MISS` lines or entries in
  `work/dispatch_misses.txt` mean control actually fell off the lifted graph;
  fix/propagate those only if they are real call targets, never promote random
  bytes from a crash trace.

### `[STACK]` reporting

`runtime_report()` appends:

```text
[STACK] main_ss_min_sp=<hex> limit=<hex> headroom=<bytes>
```

`note_guest_sp()` is called at `recomp_enter` and loop back-edges
(`recomp_tick`), records the lowest SP only while `SS == 0x5169`, not in IRQ
dispatch, and `SP >= 0xC000` (excluding the sound/timer/mouse alternate stacks
above).  `limit` is read from `DGROUP:B652`; `headroom` is
`min_sp - limit`, or `-1` if no main sample was seen or `min_sp < limit`.
Healthy long simulation keeps a positive headroom (fixed issue #1 run:
`main_ss_min_sp=E0ED limit=D340 headroom=3501`; pre-fix crash:
`D31E`/`D32E`, headroom `-1`).

Useful extra trace tools:

- `SIMEARTH_TRACE=1`: `[sp]` prints only the first 140 lifted entries; the
  recent ring is `TRACE_RING = 4096` and `recomp_trace_dump` prints the last
  4096 calls when the game exits, while `trace_recent` prints the last 24.
  Without `SIMEARTH_TRACE`, the 4096 calls are printed only for a nonzero
  exit code.
- Overrides that return early from `recomp_enter()` skip the normal body and
  do not contribute recursive entries to the trace ring, so a fixed trace
  looks much shorter than the pre-fix recursion flood.
- `SIMEARTH_MEMDUMP=1`: `work/mem.bin` can be inspected at
  `DGROUP = 0x5169` and `3B2D` grids to reconstruct chain depth, visited bits
  and chunk-1 low-bit values.

## 8. SIM.OVL recursive cell-chain scan and stack-safe override pattern

The issue #1 path is a useful template for other deep guest recursions:

- `ovl27_2F5D0` (periodic terrain/model update) calls `ovl27_2FA98`, which
  scans the 128x64 grid using the coarse chunk-5 byte at `3B2D:6EE1`
  (`64x32` rows/cols, index `(row>>1)*32 + (col>>1)`), the `DGROUP:0AC2`
  phase, and the 256-byte active table at `DGROUP:00AE` (indexed by
  `(coarse_byte & 0xF0) + phase`, with the byte/word alias conventions
  `ds:[C1B8]=3B2D`, `ds:[C1BC]=5169`, `ds:[C1BE]=ds:[C1C0]=3B2D`).
- `ovl27_2FA98` clears bit 3 (`&0xF7` on the word grid at `3B2D:76E1`) across
  all cells, then calls recursive `ovl27_2FE6E(row, col)` for active
  unvisited cells.  `2FE6E` marks bit 3 for the current cell, picks one
  neighbor direction from the coarse cell's low 3 bits through the 8-word
  delta tables at `DGROUP:01AE` (row) and `DGROUP:01BE` (col) with column
  clamp/row `+0x40` wrap and `row &= 0x7F`, tests the neighbor's visited bit,
  and recurses after checking the active table for the current high nibble.
  On unwind it merges low-5-bit elevation values in the primary chunk-1 word
  grid `3B2D:06BD` with the neighbor cell (neighbor low <= 3 copies current
  low; both > 3 writes `nb + cur - 3` into the neighbor only when
  `< hi_nibble + 16` and otherwise skips clearing the current cell; details in
  [MENU_SPEED.md](MENU_SPEED.md)).
- Exact memory-effect equivalence matters.  The traversal order determines
  which cells are marked and, because a child can modify an already-visited
  ancestor when its neighbor pointer closes a 2-cell cycle, the post-order
  updates must read current values at unwind time.  A "close enough"
  reimplementation that changes order, pre-reads values, or skips the final
  bit clears can leave subtly different elevation/flags and alter later
  simulation behavior even if it stops the crash.
- A bounded explicit host frame stack works because recursion depth is bounded
  by the distinct cells (`8192` for the 128x64 grid); the local frames only
  need the values that survive across the recursive call.

### Runtime override mechanics learned

- Generated calls place a synthetic return frame before calling the C function:
  `[SS:SP] = 0xFFFF` (sentinel IP) and `[SS:SP+2] = caller CS` (here
  `SEG_2F5D`); word arguments follow at `[SS:SP+4]`, `[SS:SP+6]`, etc.  Verify
  this exact shape before intercepting so unrelated/mis-shaped callers fall
  back to the lifted body.
- `RECOMP_ENTER(name)` returns immediately from the generated function when
  the hook returns nonzero; **no generated prologue/epilogue runs**.  An
  override must perform the ABI epilogue itself: consume the synthetic return
  frame (`cpu->sp += 4`), leave any pushed arguments for the caller's stack
  cleanup (`pop bx` pairs or `add sp, N`), and preserve callee-saved guest
  registers (`SI/DI/BP`, caller loop state) and memory effects.  Do not also
  pop arguments unless the lifted caller would not.
- The generated caller continues with its own normal code after the hook
  returns; it is the caller's job to clean arguments.  Check the caller's
  exact stack pointer before/after when adding an override.
- Host-side iterative overrides are a runtime policy, not a licence to ignore
  guest semantics: keep the same segment/offset aliases, signed/unsigned
  comparisons and masks, and add a regression that reaches the failure state.
- Manually mirroring lifted guest logic carries maintenance risk: if the lift
  changes or another call site expects a different register/return side effect,
  the override can diverge.  Keep the override targeted (exact function name +
  exact call shape + documented address contract), prefer generated metadata
  names where available, and cross-check surprise behavior against the lifted
  body (or a memory dump) rather than guessing.

## 9. Choosing a fix

- If the guest recursion is a **latent logic bug** reachable at any speed given
  enough game progress (as with `2FE6E`), fix it in the runtime with a
  stack-safe iterative override of that function.  Do not "fix" it by capping
  Uncapped pacing, slowing simulation, or merely lowering event/step rate: that
  only delays the crash, changes intended speed behavior, and leaves normal
  speeds vulnerable.  Pacing invariants are appropriate when the host timing
  itself violates guest assumptions (e.g. reentrancy, same-tick event
  delivery, or an accidental sleep/step mismatch), which must be demonstrated
  from state, not assumed from a crash title.
- Prefer host runtime changes over editing `src/recomp/gen/` (generated and
  regenerated by `tools/lift_simearth.py`).  If the defect is generic lifter
  behavior, fix it in pcrecomp with a test; if it is a missing lift entry, add
  a legitimate miss seed; if it is a guest algorithm that needs a different
  stack model, implement the smallest ABI-faithful override.
- Do not hide the bug behind a crash dialog or suppress R6000/R6001; preserve
  the guest stack limit and guest-visible exit behavior for real failures.

## 10. Regression tests for long-run failures

- Assert guest-visible failure absence (`run-time error`, `R6000`, `R6001`,
  `stack overflow`), clean shutdown/watchdog exit, `[IRQ]` `unbalanced=0`,
  no new dispatch misses, and stack headroom from `[STACK]` (`headroom >= 256`
  in `uncapped_long_run`; pre-fix was negative).
- Reach the **failure regime**, not merely a long wall-clock run: verify the
  state with a title-year OCR threshold or a state snapshot.  Extend the run
  enough for random worlds and host load variation: on this host the issue #1
  crash window is ~40-47 s, while the 62 s scenario reaches ~5.66B years;
  asserting `>= 5,000,000,000` leaves margin.  A threshold too close to the
  observed crash time/year is a flaky test waiting to happen.
- Avoid exact-frame/year equality and fixed checkpoint hashes on randomized
  worlds; use bounded OCR thresholds, positive progression, and monotonic
  state checks.  If a test needs a deterministic near-crash state, a save
  generated by the guest is acceptable, but a full 60 s scripted run is simple
  and exercises the real late simulation.
- Random event notices/modals pause simulation; timed `Enter` dismissals are
  needed.  Parallel test load and OCR timing can shift values; keep margins.
- Re-run the scenario with the fix disabled (or against the parent commit) to
  prove it actually exercises the bug.

## 11. Investigation pitfalls observed

- **Alt stacks look like overflows** if you sample raw SP across all
  `SS=0x5169` calls; see the alternate ranges above.
- **`[disp]` misses vs repeated trace calls:** repeated guest function names in
  a crash trace are normal simulation/graphics work; dispatch misses are
  explicit `[disp] ... MISS` / list entries, and a stack overflow can happen
  with zero misses (`[disp] 0 missed this run`).
- **Final SP alone can mislead:** the `SP` at DOS terminate is the CRT
  handler's stack, not necessarily the deepest recursion point; `[STACK]`
  high-water and the trace tail tell the story together.
- **Unrelated pre-existing test mismatches:** after the Uncapped menu shift,
  `energy_controls` still asserted the old Moderate row `400,56` while clicking
  the new row `400,70`; fix stale coordinate assertions when menu rows move.
  `in_game_controls` can show a small paused-idle diff (e.g. 92 px) from the
  guest software cursor appearing over the map after a drag; it is not a stack
  or simulation failure.  Check the diff bounding box before assuming your
  change broke rendering.
- **`SIMEARTH_TIME_SCALE` does not speed scripted input**; keep timed clicks
  and keys on wall-clock schedules when using time-scale for guest timer
  acceleration.
- **Huge trace logs:** long runs with `SIMEARTH_TRACE=1` produce hundreds of
  thousands of lines; use the trace ring tail/`[recent]`/`[trace]` summary or
  temporary targeted counters rather than expecting the whole log to be
  readable.
- **Override side effects:** returning early from `recomp_enter()` skips the
  lifted function body including its normal tracing and stack-frame setup;
  verify stack balance and caller registers explicitly in tests.
