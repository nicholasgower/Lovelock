# SimEarth lift driver

`tools/lift_simearth.py` is the project lift driver around pcrecomp's
`lift16.Lifter`.  It discovers resident and overlay functions, lifts them into
`src/recomp/gen/` (gitignored), emits the dispatch/overlay table, and records
stats and promoted misses in `analysis/lift_report.txt`.  For diagnosing
dispatch misses, fallthrough-tail corruption and guest stack crashes, see
[DEBUGGING.md](DEBUGGING.md).

## Usage

```powershell
py -3.14 tools/lift_simearth.py
# optional: --game-dir <dir> --out src\recomp\gen --report analysis\lift_report.txt
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release
```

The driver needs `py -3.14` (capstone/unicorn) and the pcrecomp checkout
(default `C:\Users\steph\Documents\pcrecomp`, override with
`PCRECOMP_HOME`).

## What it emits

- `src/recomp/gen/recomp_000.c` ... `recomp_018.c` plus
  `recomp_dispatch.c`, `recomp_all.h` (21 chunk files + dispatch, about 20 MB
  of C text).  Unresolved far/near stub prototypes are also emitted in
  `recomp_all.h` so strict C11 compilers (gcc) accept the generated code.
- `recomp_symbols.h` / `recomp_symbols.c`: deterministic symbol metadata
  validated from `analysis/semantic_symbols.toml` against the lift (stable
  `SIMEARTH_SYM_*` constants, module/symbol tables and linear/seg:off/overlay/
  id/module lookup helpers).  `recomp_all.h` includes the header and the
  generated source compiles with the `recomp_*.c` glob.  The catalog is
  validated before any generated output is written; invalid/stale entries fail
  the lift with clear errors (override the catalog with `--catalog PATH`).
- Current stats (`analysis/lift_report.txt`): overlays parsed: 29 (from 30
  descriptor slots), thunks: 78; lifted functions: 1,254 resident + 311
  overlay = 1,565 (21 chunks); symbol metadata: 193 symbols (114 functions + 79
  data) in 11 modules; 3 unresolved dynamic stubs (2 far + 1 near); 0 lift errors.
  This includes the Sound Mode C/T ISRs, the Windows -> Globe callback /
  jump-table seeds (`2812B`, `27DA7`, `0E086`, plus `0E1B5` via closure), the
  longer-simulation seed `03F10`, the disaster-palette seed `238F4`, and the
  map/edit tail-jump fix below.

Resident entries are the analyzer's prologue functions plus explicit seeds
(`0x2A0EF` entry, `0x24456` CRT startup, `0x2A132` overlay-manager init,
`0x299AD` computed-ret continuation, and `0x16F10` INT 08h timer hook), then a closure over far call/jmp
targets, near tail-jumps and recorded dispatch misses.  Overlay entries come
from thunk targets, an MSC prologue scan (`55 8B EC` / `55 89 E5`), the same
closure inside the overlay's loaded block, and recorded overlay dispatch
misses.  Jump-table switch arms are handled by `jump_tables` inside lifted
functions.

## Bugs found and fixes encoded in the driver

1. **Flat slice branch targets need `WRAP_NEAR_TARGETS = False`.**
   `decode16` defaults to wrapping near branch targets to a 16-bit *segment*
   offset.  The driver decodes each function as a flat slice of the loaded
   image, so the driver sets `decode16.WRAP_NEAR_TARGETS = False`; a branch's
   `op1.disp` is then kept signed/slice-relative and `lift16`'s
   `func_start + disp` lands on the linear target.  The old manual
   segment-wrap adjustment was removed.  Without this, a function entry
   promoted in the middle of a segment produced tail jumps 64 KB too high
   (e.g. `fn_206F2` jumping `0x20741` behind its start to `0x30726`, which is
   zero overlay memory).

2. **Near `ret` is sometimes a computed jump.**
   SimEarth's overlay-manager helper `fn_29976` does `push si; mov bx,0x9D;
   push bx; ...; ret` and expects the `ret` at `0x299DD` to pop `0x9D` as an
   IP in segment `2991` (`2991:009D` = linear `0x299AD`), restoring `si` from
   the stack and finishing the function through the shared epilogue.
   `lift16` supports this with `Lifter(computed_ret=True)`: every near `ret`
   pops the guest stack and, unless the popped word is the `0xFFFF`
   generated-call sentinel (or zero), calls
   `recomp_dispatch(cpu, <function CS>, popped_ip)` and returns from the
   outer C frame.  `lift_simearth.py` enables the option on both resident and
   overlay lifters (the earlier local `fix_computed_rets` post-pass was
   removed once the exact behaviour was upstreamed into `lift16.py` with
   `tools/lift/test_lift16_computed_ret.py`).  `0x299AD` is forced as a
   dispatch entry.

3. **Function extents must not be clipped at the next far-call segment base.**
   The resident segment map is a set of real-mode far-call segment values, not
   linear function boundaries; segments can overlap the linear image
   arbitrarily.  Clipping analyzer/forced function ends to
   `seg_end_of(start)` cut `fn_20692`/`fn_206F2` at `0x20740` and caused the
   tail blocks at `0x20743/0x20740` to miss, plus a stack imbalance that ended
   in the guest CRT "R6000 - stack overflow" abort.  Extents are now capped
   only by `OVL_BASE_LINEAR` for resident code and `end_lin` for an overlay,
   with `flow_end` finding the real terminator/reach.

4. **Far return-address inspection and the `0xFFFF` sentinel.**
   `fn_2474E` (PSP/command-line setup) pops its far return address into
   `DS:B654:B656` and later executes `jmp far word ds:[B654]`.  Generated far
   call sites push `CS + 0xFFFF` as the C-return sentinel, so this became a
   dispatch to `seg:FFFF` and a spurious miss (`0x3443F`).  `recomp_dispatch`
   now treats `off == 0xFFFF` as the sentinel return and ignores it.

5. **Overlay switch jump tables: data base, partial bounds, decoded arms.**
   `jump_tables` originally indexed table bytes as `data[cs*16 + disp + ...]`
   even when `data` was an overlay code slice whose byte 0 is at
   `ovl["base_linear"]`, so overlay switch tables were never discovered.  It
   also rejected tables when a preceding range guard (`and ax,0xf; cmp ax,0xe`)
   gave a compare bound larger than the actual table, and required arm targets
   to appear in the single linear decode (embedded table data breaks decode
   alignment for targets after the table).  The driver now takes
   `data_base`, accepts a shorter valid arm prefix, and validates later arms
   by decoding at the target offset.  This turns `ovl19`/`ovl21`/`ovl23`
   switch dispatches into internal `switch (_t)` cases and fixed the stack
   overflows when starting Aquarium/Stag Nation/Daisyworld/etc.

6. **Promoted entries and `flow_end` reach.**
   `flow_end` follows relative branches with signed slice-relative targets and
   stops only at a real terminator no branch jumps past.  Branches that land
   exactly after a `retf` are included (needed for functions whose tail block
   follows an epilogue).

7. **Tail relative branches and jump-table arms outside `valid_addrs`.**
   Conditional branches/loops (and near jumps) whose target is outside a
   function's linear slice, and switch jump-table arms after embedded table
   bytes, are emitted as `recomp_dispatch`.  The closure now promotes those
   targets as forced entries (plus observed indirect callback misses
   `2812B`/`27DA7` in `analysis/lift_misses.txt`), so the Windows -> Globe
   MBF/GLOBE path resolves instead of spinning on dispatch misses.

8. **Self-modifying ALU instruction sites (GR.OVL graphics drivers).**
   The GR.OVL blitters patch their own code bytes at run time: `2B939`/`2B956`
   copy `22 C0`/`22 FF` (`and r,r`) or `F6 D0`/`F6 D7` (`not r`) templates
   into six instruction starts in `2B8CA`/`2B977`, and `2AE56` switches
   `2AFC6`'s three `and bh,bh` sites between `22 FF` and `F6 D7`, to choose
   whether a 1bpp mask is drawn directly or inverted for the complementary
   foreground/background pass.  `find_smc_sites` collects direct CS-absolute
   stores whose target is a supported two-byte register-only 8-bit ALU
   instruction start (AND/OR/XOR/NOT/NEG) in the same overlay/resident image;
   `SmcLifter` emits `recomp_smc_exec8(cpu, seg, off)` for those instructions
   instead of baking the original bytes.  The runtime helper (`runtime16.c`)
   re-reads the current opcode/modrm bytes from guest-loaded overlay memory
   and executes the selected operation, restoring the mask polarity and flags
   behavior.  The lift report lists the sites
   (`ovl00 GR.OVL SMC sites: 9 ...`, `ovl01 27`, `ovl02 7`, `ovl03 15`).
   Game-free coverage lives in `tools/test_lift_tables.py` (discovery/
   emission) and `tools/runtime_selftest.c:test_smc_exec8` (instruction/flag
   semantics).

9. **Mutually tail-jumping lifted loops (host stack trampoline).**
   The map/edit UI runs a mutually tail-jumping loop (`ovl26_2EA5A` <->
   `ovl26_2F12B`).  Lifted C originally emitted a guest `jmp` target as
   `target(cpu); return;`, relying on compiler sibling-call optimization; MSVC
   left one direction as `call` + epilogue while guest SP stayed unchanged, so
   the host C stack grew ~120 bytes per iteration until `0xC00000FD` (no
   dispatch misses).  `SmcLifter` now emits known tail jumps as
   `recomp_tail_set(cpu, fn); return;`, indirect/dynamic tail jumps as
   `recomp_tail_set_dispatch(cpu, seg, off); return;`, and `recomp_tail_drain`
   after direct lifted calls.  `src/recomp/cpu.h` carries pending tail state;
   `runtime16.c` runs `recomp_run_tail` as a flat loop over direct/dynamic
   targets and drains after mouse/IRQ/software-INT dispatch; `main.c` drains
   after `fn_2A0EF`; generated `dispatch_near`/`dispatch_far` drain after
   dispatch.  No pcrecomp edits or new miss seeds were needed and lift counts
   were unchanged.  Covered by `tools/test_lift_tables.py` (tail-rewrite check)
   and `tools/runtime_selftest.c` (direct mutual-tail and dynamic-dispatch
   drains).

## Dispatch misses workflow

The generated dispatcher records any indirect/far target it cannot resolve
into `work/dispatch_misses.txt` as `<overlay_index_or_-1> <linear_address>`.
The promoted entries needed for the boot/UI/scenario paths are stored in
tracked `analysis/lift_misses.txt`; the driver merges that file with the local
runtime miss log so a fresh clone reproduces the full 1,565-function lift
without needing `work/`.  The tracked seeds include `5 2C8A0`, the GLOBE
`ovl05_2C6A9` fallthrough tail (`lcall 1692:01E8; dec ss:[7FCC]; pop bp;
retf`) that rapid Globe-window scrolling reached; its miss skipped the
epilogue and corrupted BP/SP.  To promote new entries:

1. Run the executable with `SIMEARTH_TRACE=1` (or just let it exit) enough to
   exercise the new path.
2. Inspect `work/dispatch_misses.txt`.  Validate each candidate with
   `py -3.14 tools/inspect_miss.py <overlay|-1> <linear> --game-dir <dir>`:
   it is read-only and reports the overlay section/file offset, decoded
   instructions, seed/generated-dispatch status and a bogus/zero/data/candidate
   verdict.  Real code entries can be promoted as is.  Zero-filled areas, data
   pointers from a still-unlifted path, and sentinel/CRT noise must be removed:
   the driver rejects zero bytes at a candidate, but a non-zero data address
   can still be listed.  During bring-up we removed bogus entries such as
   `0x3443F`/`0x0FF8A`/`0x000E0` before re-lifting.  Also run
   `py -3.14 tools/crash_triage.py <run-dir>` first: misses after the first
   R6000/R6001 or only present in the miss file are cascade suspects, not
   seeds.
3. Re-run `py -3.14 tools/lift_simearth.py` (it reads the tracked seeds plus
   `work/dispatch_misses.txt` and logs `promoted dispatch miss ...`/
   `promoted ovlNN dispatch miss ...`), rebuild, and repeat until
   `recomp_dump_misses` reports `0 missed this run`.  For a permanent seed,
   copy the curated line into `analysis/lift_misses.txt`.

`scripts/build.ps1` now removes the old executable before linking and fails
if `cl` returns nonzero (an earlier version could report success while
`LNK1104` left a stale executable in place because the previous run was still
holding it open).

## Remaining caveats

- Generated overlapping functions can include dead tails (e.g. an analyzer
  entry spanning another function); harmless for execution, but the largest
  contributor to generated size.
- 3 unresolved dynamic far stubs remain (2 far + 1 near; see
  `analysis/lift_report.txt`); the tested boot/UI/scenario/save/snapshot paths
  never hit them unresolved, and the game's own overlay thunks are broadly
  covered by the 311 lifted overlay functions.
- `difftest16` `_CODE_SEG` for `mov ax, cs` is fixed upstream in pcrecomp;
  the entry slice now reports 146/146 agreeing (instruction, vector) pairs.
