# SimEarthRecomp — Roadmap

**Goal:** statically recompile the DOS release of *SimEarth: The Living Planet*
(1990, Maxis) with the pcrecomp toolbox into native C that runs on a modern
machine, with no emulator and no DOSBox — and prove the lift is faithful.

**Current position (2026-12-17):** Phase 0 is done; Phases 1 and 3 are
substantially implemented, Phase 4 boot bring-up reaches the title/planet map,
and Phases 2/5/6 are partially implemented.  The target is small by recomp
standards ? 406 KB MZ, 602 first-pass function candidates ? so the plan
favours short, verified steps and early end-to-end runs over big-bang work.
See the implementation status section below and `docs/ANATOMY.md`,
`docs/LIFT.md`, `docs/TESTING.md` for the evidence behind each item.

This document is the whole project from first recon to release. Each phase
has a concrete **exit gate**; don't move on until it's met. Check boxes as
phases/items land.

---

## Phase overview

| Phase | Outcome | Status |
|-------|---------|--------|
| 0 | Project scaffold, initial recon, vendored 16-bit runtime | done |
| 1 | Startup, memory model, interrupt/port surface and `.OVL` formats understood | done (docs/ANATOMY.md) |
| 2 | Trusted function/segment catalog with code-vs-data boundary and overlay handling | partial (live closure + promoted misses work; catalog still analyzer-based) |
| 3 | Project lift driver + first complete lift that compiles | done (tools/lift_simearth.py; 1,281 functions, 0 lift errors) |
| 4 | DOS runtime, EGA video, input and (minimal) audio bring-up ? boots to menu and planet | partial (mode E boot to title + planet map, keyboard + mouse callback; SDL2/audio/modes pending) |
| 5 | Verification suite: difftest16, state/screen conformance against DOSBox, playtests | partial (CPU selftest 217/217, difftest16 145/146 with known CS-constant harness issue, scripted smoke passes; DOSBox differential and full playtest pending) |
| 6 | Polish, optional enhancements, ports, audit, docs, release | partial (CMake/MSVC build + docs + repo hygiene; SDL2/Linux, audio, release packaging pending) |
| 7 | Ongoing upkeep: upstream generic fixes, keep docs and tests current | continuous |

## Implementation status (2026-12-17)

Delivered and verified on this branch (details and commands in
`docs/ANATOMY.md`, `docs/LIFT.md`, `docs/TESTING.md`):

- [x] MZ loader at load segment 0 (validates all 5,115 relocations), PSP/env
  setup, initial CS:IP/SS:SP; flat 1 MB guest memory.
- [x] Lifted CRT startup runs through `_chkstk`, heap init, config/resource
  loading, EGA mode 10h, INT 08/09/24/33 setup, overlay loads.
- [x] `.OVL` format decoded: 29 active sections described by the 29D9 table,
  30 descriptor slots, 78 resident far-call thunks overridden to
  `overlay_load` + lifted targets; overlay base segments and relocations
  documented.
- [x] Project lift driver `tools/lift_simearth.py`: 1,281 lifted functions
  (1,018 resident + 263 overlay), 17 generated chunks, 0 lift errors, 13
  dynamic far-dispatch stubs; computed-ret fix and extent/wrap fixes encoded.
- [x] Win32/CMake build works: `scripts/build.ps1` (MSVC) and CMake 4.3.3
  Visual Studio generator (`build/cmake/Release/simearth_recomp.exe`).
- [x] Sound Mode I (internal PC speaker): PIT ch2/speaker port model and
  square-wave synth (`src/recomp/audio.c`; winmm waveOut on Windows, SDL2
  audio callback on non-Windows SDL2 builds, silent stub without SDL2); init
  writes observed in trace and smoke test.
- [x] Runtime shims on the observed path: DOS INT 21h file/memory/console/
  vector/date/time/exit calls, INT 10h mode/chargen, INT 16h keyboard with
  scripted keys, INT 1Ah/BDA tick, INT 33h mouse including AX=0Ch user event
  callback invoked from `recomp_enter`, EGA planar video (GC modes 0/1/2,
  set/reset, rotate/logical ops, bit masks, latches, attribute palette, CRTC,
  BMP snapshots).
- [x] Reached animated title/splash and, after Enter, the main SimEarth
  map/planet interface; scripted mouse clicks on category tabs redraw the
  map view.  Scripted smoke test `tools/smoke_test.py` passes with 0 misses,
  0 unhandled INT/port calls, and a 13-colour 640x350 snapshot.
- [x] pcrecomp `cpu_selftest.c`: 217 checks, 0 failures; difftest16 on entry
  code slice: 145/146 pairs agree (remaining item is `mov ax, cs` reading
  `lift16._CODE_SEG`, a test-harness constant).
- [x] CMake project updated to actual sources/generated glob; docs added
  (`ANATOMY.md`, `LIFT.md`, `TESTING.md`), README/AGENTS updated.

Still open (honest remaining work toward the roadmap's full exit gates):

- [x] Linux runtime validation (WSL2 Ubuntu 24.04.5, gcc 13.3, CMake 3.28,
  SDL2 2.30): SDL2 and no-SDL2 builds pass headless smoke (0 misses,
  13-colour snapshot); dummy SDL video/audio runs initialize the SDL2 window
  and `backend=sdl2` audio.  Windows SDL2 (MSYS2) and MSVC Release still pass.
- [ ] Real Linux desktop display/audio validation and macOS runtime
  validation; SDL2/POSIX paths are shared but no real Linux desktop or macOS
  host was used in this session.
- [x] Non-Windows SDL2 audio backend for Sound Mode I (`src/recomp/audio.c`);
  other sound modes (Covox/Sound Blaster/AdLib paths) remain unimplemented.
- [ ] Alternate display modes (CGA/Tandy/Hercules/MCGA/VGA colour); only mode
  E / mode 10h is exercised.
- [ ] Guest-installed INT 09h keyboard ISR dispatch (INT 08h timer hook is
  dispatched at 18.2 Hz and drives the game timer/animation state; observed
  keyboard paths poll INT 16h).
- [ ] Broad playtest/scripted coverage: new-game setup, every map tab/tool,
  speed/energy controls, save/load/exit, missing/invalid config edge cases.
- [ ] Automated DOSBox golden screenshots/state differential (DOSBox 0.74-3
  is installed; harness not wired yet).
- [ ] Upstream pcrecomp generic fixes: 16-bit `computed_ret`/push-ret in
  `lift16.py` with test; difftest16 `_CODE_SEG` handling for CS reads.
- [ ] Release polish: release packaging/tag, audit re-run in CI, final manual
  QA matrix.

---

## Guiding principles

Borrowed from the pcrecomp README, `docs/PHILOSOPHY.md`, `docs/PIPELINE.md` and
the sibling recomp projects:

1. **The binary is the spec.** Trace it, don't guess; keep findings in
   `docs/` and `analysis/`.
2. **Verify every layer while it is cheap.** difftest16 catches a wrong flag
   before a play session wastes an evening. The 32-bit difftester exists
   because a wrong carry flag broke a Fury³ menu transition deterministically.
3. **Lift is a library, the driver is the project.** `tools/lift/lift16.py`
   is called from a project script, the way DinoPark's `tools/lift_full.py`
   drives `lift16.Lifter`. Per-project relocation handling, file splitting and
   import hooks belong in this repo's driver, not in lifter flags.
4. **Prefer the game's own code over reimplementations.** If the original
   parses `.OVL`/`.DAT` files, let the lifted parser do it — implement DOS file
   I/O, not a second parser. Reimplement only the machine (DOS, BIOS, devices).
5. **Generated code is disposable; fixes go in the generator or runtime.**
   Never hand-edit `src/recomp/gen/`; fix the driver/lifter or add a runtime
   hook.
6. **Fix one thing, commit one thing.** Each lift/runtime finding gets a small
   test or a note in `analysis/`, then a single-purpose commit.
7. **Upstream generic tool fixes to pcrecomp.** Project-specific runtime
   changes stay in `src/recomp/`. Many 16-bit fixes in pcrecomp — Borland
   `INT 3Eh` shortcuts, self-modified immediates, 32-bit addressing, EMS,
   VROOMM/codeblob support — came from individual game projects upstreaming
   them.
8. **Game data never enters the repo.** Run pcrecomp's `tools/audit_repo.py`
   before publishing.

---

## Phase 0 — Setup and initial reconnaissance (done, first pass)

Delivered in commit `6d9e120`:

- [x] Target located: 16-bit DOS real-mode `SIMEARTH.EXE` + data files at
  `C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth`.
- [x] pcrecomp toolchain wired in via `tools/recon.py`.
- [x] Initial recon in `docs/RECON.md` and `analysis/`: MZ header, relocation
  count, entry, first-pass function report and symbols.
- [x] `runtime/recomp16` vendored under `src/recomp/` (Civ `startup.c` omitted).
- [x] CMake scaffold (`CMakeLists.txt`, `src/main.c`) and rules in `AGENTS.md`.

Key facts to keep in view: 406,346-byte MZ, header 0x5200 bytes, 5,115
relocations, entry `29D9:035F`, Microsoft C 1990, separate non-MZ
`GLOBE.OVL`/`GR.OVL`/`MAP.OVL`/`SIM.OVL`, display mode `E`, sound mode `I`.

**Why this shape** — pcrecomp's own pipeline (Phase 0 recon first) and the
Blake Stone/Wolf3D lesson: both games shipped LZEXE-packed, and the decoder
only saw the unpacker until `tools/drm/unlzexe.py` existed. SimEarth is not
packed today, but confirm that with `pe/catalog.py` + header check (done), and
remember `tools/drm/unexepack.py` / `unlzexe.py` if a differently packaged copy
appears.

---

## Phase 1 — Anatomy: startup, memory model, I/O surface, `.OVL` files

**Question to answer:** what actually runs, in what segments, and which
machine services does it touch?

### 1.1 Loader and MZ layout

- [ ] Parse the MZ relocation table fully and apply it for a chosen load
  segment (DOS default ~`0x100`, but pick and record one).
- [ ] Determine what the 0x5200-byte header contains beyond the relocation
  table (diagnostic/symbol residue? padding?) — don't just ignore it.
- [ ] Document initial `CS:IP`, `SS:SP`, `DS`/`ES`, PSP/env expectations and
  the 1 MB memory map (DOS, PSP, EXE, video memory, free memory).

### 1.2 Compiler, memory model, startup trace

- [ ] Walk from the entry `29D9:035F` through the Microsoft C startup to `main`.
  Confirm compiler version and memory model (small/compact/large) and whether
  far calls are normal across segments.
- [ ] Identify the C `main`, DGROUP/BSS layout, initialized-data copy, stack
  init and `exit` path. Record a segment map.
- [ ] Decide startup strategy: run the *lifted CRT startup* (preferred for
  fidelity) or replace it with a hand-written `startup.c` once traced — the
  same approach Civilization used for its MSC `crt0`/`__astart` (pcrecomp's
  `runtime/recomp16/startup.c` is Civ's copy and is not vendored here).

### 1.3 Interrupts, ports, and unknown services

- [ ] Catalog every reachable `INT` with subfunction (recursive decode, not the
  linear histogram): INT 21h (file/memory/console/vector/date/time), INT 33h
  mouse services, INT 10h video calls, INT 16h keyboard, INT 1Ch/08h timer, and
  any program-installed vectors (keyboard/timer/debug).
- [ ] Explain the 33 `INT 3h`/`CD 03` sites seen in the linear sweep — real
  code, interrupt handler hook, or misdecoded data? Do not ignore them.
- [ ] Classify port I/O sites: EGA/VGA CRTC/sequencer/GC/DAC, PIT, PIC,
  keyboard controller, speaker/Covox/AdLib/Sound Blaster. List each port and
  where it is touched.
- [ ] Check for EMS/XMS/DOS-extender use (INT 67h/INT 15h/2Fh); recomp16 ships
  `ems.h` if EMS 4.0 is needed (MSSpaceSim/DinoPark precedent).

### 1.4 External files: `.OVL`, `.DAT`, `.NDX`, `.WIN`, `.CFG`

- [ ] Locate the open/read paths for `GLOBE.OVL`, `GR.OVL`, `MAP.OVL`,
  `SIM.OVL` and the `.DAT`/`.NDX` pair files. Record where each is loaded in
  memory and who consumes it.
- [ ] Decode the `.OVL` header tables (the first bytes look like word/token
  tables). Decide whether these files contain **code** that must be lifted or
  **resource data** the game parses itself.
- [ ] If code: treat them as overlay modules. Map the loader pattern against
  known mechanisms — Civ's INT 3Fh resident overlays, Borland VROOMM `FBOV`
  (`tools/drm/vroomm.py`, used by Wing Commander and Mario Is Missing) — and
  design a SimEarth overlay plan (pre-resident fixups → ordinary far calls).
- [ ] If data: no lifter work; make the DOS runtime serve these files
  unmodified and let the lifted loader run.
- [ ] Check for code written into memory at runtime (compiled blitters/scalers,
  decompression, self-modifying immediates). Wolf3D interprets its compiled
  scalers at runtime; `lift/codeblob16.py` + `recomp16/codeblob.h` lift
  runtime-unpacked code when needed; `Lifter.smc_imm` covers self-modified
  immediates/branches (Blake Stone).
- [ ] Map `SIMEARTH.CFG` parsing: display mode letters and sound mode letters
  (with the strings already visible — Hires/Lores EGA, MCGA/VGA Color, VGA
  Color, Tandy, Hercules, CGA; `Sound Mode: I` plus a Covox Sound Libraries
  copyright string in the EXE). Pick the initial supported config: **Display
  Mode E** first, then expand.

**Exit gate:** `docs/ANATOMY.md` records the loader/startup map, interrupt +
port surface, chosen startup strategy, overlay verdict, and config options; a
debug harness can load the relocated EXE and step the startup trace to the
first video/DOS call without an unexplained instruction.

**Inspiration:** Civilization (startup trace, INT 3Fh overlays, Mode 13h
framebuffer); DinoPark Tycoon (Borland large-model far-call layout,
`largemodel16.py`); Blake Stone (packed files, self-modifying code, INT 3Eh
shortcuts); Epic Pinball (hand-written asm, `67h` 32-bit addressing in 16-bit
code, `jmp reg` switches); MSSpaceSim (hand-built call trampolines, EMS 4.0);
Wing Commander / Mario Is Missing (VROOMM overlays, runtime-unpacked code).

---

## Phase 2 — A catalog worth lifting

The first-pass `analyze.py` output (602 candidates, one 213 KB span, data
decoded as `add`) is a starting point, not ground truth. The goal is a
catalog where function starts, sizes, segments and code/data boundaries are
justified.

- [ ] Replace the linear sweep with recursive descent using the entry, CRT
  starts, far-call targets, relocation-derived entries, vector tables, and
  known jump-table patterns. Split the over-long `res_02F2CA` span.
- [ ] Locate the true code/data boundary (strings and data cluster near the end
  of the image; code appears to continue past the analyzer's clusters).
  Verify every function entry with bytes.
- [ ] If the memory model is large model, use `tools/disasm/largemodel16.py`
  (`detect_code_end`, `build_call_graph`) as DinoPark did (3,609/3,611 far
  calls resolved there); otherwise keep a SimEarth-specific analyzer driver in
  `tools/`.
- [ ] If overlay files contain code, catalog those as separate modules/segments
  alongside the resident image.
- [ ] Optional ground truth: export a function catalog from IDA and score with
  `tools/disasm/score_recovery.py`; separate **split** (entry inside a known
  function) from **invented** (data decoded as code) and fix each class.
- [ ] Name/annotate the high-value routines (CRT vs. game logic vs. Maxis
  engine vs. graphics/sound) from strings and call graph; record a small
  library-vs-custom breakdown like pcrecomp's Civilization snapshot
  (482 functions: ~130 library / ~352 custom).
- [ ] Produce the machine-readable catalog the lift driver will consume
  (`analysis/catalog.json` or equivalent) plus a short `analysis/CATALOG.md`
  summary with counts, open questions, and the exact commands to regenerate.
- [ ] Mark functions that need special handling: SMC sites, overlays, runtime
  code blobs, hand-built call tricks, unresolved indirect jumps.

**Exit gate:** catalog regenerated reproducibly, no unexplained giant spans,
every entry has a reason to exist, code/data boundary documented, and
precision/recall (if IDA reference exists) recorded with remaining false
positives examined.

**Inspiration:** DinoPark (`largemodel16`), Operation Neptune/Trespasser
(score_recovery discipline — a catalog nobody scored is a catalog nobody knows
the shape of), Blake Stone/Stunts (self-modifying code discovered before
debugging gameplay), the README's "score it" step.

---

## Phase 3 — Lift driver and the first complete lift

- [ ] Write `tools/run_lift.py` around `tools/lift/lift16.py:Lifter`, using
  DinoPark's `tools/lift_full.py` as the reference driver. This repo's driver
  owns: loading the catalog, prefixing symbol names, relocation handling,
  file splitting/TUs, declarations, and the dispatch table.
- [ ] Pass the MZ-specific inputs lift16 already supports:
  `reloc_words` (file offsets of relocated words) and `load_seg` so segment
  immediates are baked in with the DOS load segment — without them globals
  land a segment-image's worth of bytes short. Set `hdr_size`, `known_funcs`,
  `overlay_bases` as Phase 1 dictates.
- [ ] Enable the Lifter features SimEarth's analysis proves it needs:
  `vectored_ints` for INTs dispatched through the IVT (program-installed
  handlers), `smc_imm` for self-modified immediates/jumps, `push_calls` for
  hand-built push/ret trampolines (MSSpaceSim), `unwind_sp` for stack-unwind
  abort functions, and 32-bit addressing/operand features if the sound driver
  or game uses them (Epic Pinball's MASI driver precedent).
- [ ] Emit generated C into `src/recomp/gen/` (gitignored) in a layout
  `cmake/pcrecomp_gen.cmake` accepts; make the build compile it unoptimised by
  default.
- [ ] Fix lift errors by extending `decode16`/`lift16` (and upstreaming to
  pcrecomp with a focused test in `tools/lift/test_*.py` style), not by
  patching generated output. Track every unhandled instruction; distinguish
  real gaps from data misdecoded as code.
- [ ] First full compile with the scaffold (`CMakeLists.txt`), record lift
  stats (functions, lines, errors, unhandled mnemonics) in
  `analysis/LIFT.md`.

**Exit gate:** `py -3.14 tools/run_lift.py` reproduces `src/recomp/gen/` from
the catalog; the project builds cleanly with CMake + SDL2; lift report shows
zero unexplained lift errors.

**Inspiration:** DinoPark (driver starts from a reference, not blank);
Civilization (16-bit lift with DOS runtime under it); pcrecomp's division of
labour ("lift16 is a library; each project drives it from its own run_lift.py
— per-project relocation handling, import bridging and file splitting belong
there"); Blake Stone (lifter bugs fixed upstream with tests).

---

## Phase 4 — Runtime bring-up: the DOS machine, video, input, audio

This is where most wall-clock time will go. Keep a short log of every new
shim/port handled and every crash fixed.

### 4.1 Loader and startup

- [ ] Implement the MZ loader in `src/main.c` (or `src/loader.c`): load
  `SIMEARTH.EXE` at the chosen segment, apply all 5,115 relocations, set up
  PSP/command tail/DOS vectors, allocate memory per INT 21h 48h/49h/4Ah, and
  map the 1 MB guest memory (`src/recomp/cpu.c` currently has only raw
  `cpu_load`). Locate game files from a CLI option/env var (default game dir
  path documented; `game_data/` ignored).
- [ ] Implement the Phase 1 startup decision: execute lifted CRT startup or
  install a SimEarth `startup.c` replacement, set `DS`/`ES`/`SS:SP`, jump into
  lifted `main`, and implement the exit path (INT 21h/4Ch / INT 20h).
- [ ] Handle the `.OVL`/`.DAT` loading scheme discovered in Phase 1; if
  overlays contain code, hook the loader to the pre-resident modules rather
  than emulating live overlay swapping (Civ/VROOMM approach).

### 4.2 DOS/BIOS shims (`src/recomp/dos_compat.c` and HALs)

Start from the vendored Civ code, but implement only subfunctions SimEarth
actually calls, logging any unexpected call loudly rather than silently
returning 0:

- [ ] **INT 21h:** file open/read/select/close/seek/create/delete (3Ch/3Dh/
  3Eh/3Fh/40h/42h/41h), memory (48h/49h/4Ah), console/keyboard, date/time
  (2Ah/2Ch), version (30h), drive/dir, vectors (25h/35h), exit (00h/4Ch).
- [ ] **INT 10h / video BIOS:** set mode, cursor, teletype/write-char, palette,
  mode queries as used; verify against real port writes.
- [ ] **INT 16h / keyboard:** blocking/non-blocking reads, shifts, extended keys;
  use `bda_kbd.h` (BIOS keyboard buffer in the BDA) if the game reads it
  directly (recent pcrecomp addition, #210).
- [ ] **INT 33h / mouse:** init/reset, show/hide, position, button state,
  motion counters, event masks; map SDL2 window coordinates to guest pixels
  and respect the game's show/hide calls.
- [ ] **INT 1Ch / 08h / PIT:** timer ticks consistent with the game's loop;
  consider deterministic virtual time for conformance tests.
- [ ] **Program-installed vectors / IRQs:** dispatch through the IVT
  (`Lifter.vectored_ints`) and runtime handler table if the game hooks
  keyboard/timer/INT 3; handle `iret` frames and `ret_ip` correctly (pcrecomp
  #209/#210).
- [ ] **Port I/O:** route `in`/`out` to video/timer/PIC/keyboard/audio handlers;
  log unhandled ports with address/writer.
- [ ] **EMS/XMS** if Phase 1 shows use: wire `ems.h`; otherwise keep a clear
  "not used" note.

### 4.3 Video HAL (start with Display Mode E)

- [ ] Determine the exact mode SimEarth's `E` configuration programs (the
  strings list Hires EGA 640×350, Lores EGA, Mono EGA, MCGA/VGA Color, VGA
  Color, plus Hercules/Tandy/CGA). Start with the default `E` path only —
  likely 640×350 16-colour EGA planar.
- [ ] Replace/adapt `hal/video.c` (currently VGA Mode 13h, 320×200 linear) and
  `platform/sdl_platform.c` (Civ title, fixed 320×200 texture): implement the
  EGA planar framebuffer (A000:0000, bitplanes/latches, read/write modes used
  by the game), palette/CRTC state, and SDL2 texture present.
- [ ] Mouse cursor handling, text/BIOS drawing, dirty tracking and scaling
  (integer scale first; widescreen/aspect options later).
- [ ] Compare screenshots against DOSBox at fixed points (title, menu, globe)
  — use them as golden images for conformance.
- [ ] Later (post-boot): add VGA color modes / Tandy / others only if wanted
  and testable; don't let config breadth block the first boot.

### 4.4 Platform, input, audio

- [ ] Replace Civ-specific window title and input assumptions; map keyboard
  scancodes/ASCII and SDL2 mouse; add fullscreen/scaling; keep a config/ini
  for window settings (optional `runtime/present` integration later if the
  existing Direct3D11/SDL2 presenter fits better than raw SDL2).
- [ ] Identify what `Sound Mode: I` selects (the EXE carries a 1989 Covox
  Sound Libraries notice; other options may include PC speaker/AdLib/Sound
  Blaster). Defer audio until the game boots: first implement a silent stub
  that accepts the init calls, then implement the selected device (port
  `runtime/dos32/opl3.cpp`, `sb.c` ideas or a small SDL2 PC-speaker/software
  mixer) and verify against DOSBox recordings.
- [ ] Diagnostics/crash tooling: portable execution trace (Civ
  `recomp_trace.c` is Win32-only — write a cross-platform equivalent or a
  conditional build); log unsupported interrupts/ports/dispatch misses and the
  call path that reached them; make crash reports readable (guest CS:IP,
  registers, last lifted function).

**Exit gate:** lifted program runs from entry through CRT startup to the title
screen, displays it correctly against DOSBox, accepts mouse/keyboard, reaches
the main menu, and starts a new game into the planet simulation with no
unhandled INT/port/call on the path.

**Inspiration:** Civilization (the base DOS machine: INT shims, startup
replacement, Mode 13h, SDL2 — plus 482 functions and overlay precedent);
DinoPark (Mode X, EMS, music); Wolf3D (runtime-interpreted generated code);
Epic Pinball (Mode X/hand asm/sound driver prefixes, host launching episodes);
Blake Stone (self-modifying code, `INT 3Eh` 8087 emulation shortcuts);
MSSpaceSim (`push_calls`, EMS, unpackers); Wing Commander (runtime code blobs,
VROOMM); Win16/DOS32 sound code in pcrecomp (`OPL3`/SB) as reference.

---

## Phase 5 — Verification, conformance, and playtest loop

The goal is not "it shows a picture once"; it is "it behaves like the original."

### 5.1 Instruction-level differential tests

- [ ] Dump/prepare the raw resident image for `tools/lift/difftest16.py --raw`
  and run it across the SimEarth code slices (optionally `-k` filters for new
  mnemonics); keep failing C for diagnosis (`--keep`).
- [ ] For every new/changed lifter feature, add or run the corresponding test
  in pcrecomp's `tools/lift/test_*.py` / `difftest16` and upstream both fix
  and test.
- [ ] Run the CPU self-test (`runtime/recomp16/cpu_selftest.c` as built in
  pcrecomp) for BCD/ADC/SBB flag logic and `cpu_selftest` checks.

### 5.2 Function-level and whole-program conformance

- [ ] Build a small project harness (if useful) that runs pure SimEarth
  functions twice — original bytes in Unicorn vs. lifted C — on seeded random
  and edge-case inputs, stubbing calls/interrupts (the 16-bit equivalent of
  the `--pe` idea). Focus on simulation routines, random-number code, and data
  decoders.
- [ ] Borrow the 32-bit projects' save/state differential idea (Civilization
  III: same state as the original for 19 turns; SimCity 2000: simulation
  matches to the dollar): run identical scripted scenarios in DOSBox and in
  the recomp, then compare:
  - screen pixels/hashes at checkpoints (title, menus, planet views),
  - in-memory game state after generated planets / simulation ticks,
  - save-file round-trips (SimEarth `GAIA`/save files) byte-for-byte or
    semantically.
- [ ] Adopt deterministic scripted input (the design idea behind
  `runtime/replay`: frame-keyed events, checkpoint screenshots/hashes) so
  tests don't depend on wall-clock timing.
- [ ] Add unit selftests for new runtime pieces (DOS file table, INT handlers,
  mouse mapping, video planar ops, timer) in the style of pcrecomp's
  `*_selftest.c` files.

### 5.3 Playtest matrix & manual QA

- [ ] Scenario checklist: each built-in scenario planet, Game and Experimental
  modes, all main tools/editing actions, speed/energy controls, save/load, exit.
- [ ] Edge cases: missing/invalid `.CFG` messages (strings show "SimEarth
  configuration file missing", "Bad 'Display Mode'", "Bad sound mode"),
  disk-full/read errors, window resize/fullscreen, long runs, mouse capture.
- [ ] Record results in `docs/TESTING.md` (or `analysis/conformance.md`) with
  pass/fail evidence and known differences.

**Exit gate:** `difftest16` clean for the observed instruction set; scripted
conformance suite passes on default config; core gameplay (new game through
saving/exiting) completes by hand with no divergences from DOSBox reference
runs that aren't documented.

**Inspiration:** Fury³ (difftest origin — flag bugs break behavior
deterministically); Civilization III and SimCity 2000 (state-vs-original
comparisons); Wolf3D/Epic Pinball/Civ (conformance checklists, e.g. 18/18,
133/133); Win16 replay/record approach as the blueprint for scripted tests.

---

## Phase 6 — Polish, enhancements, portability, release

- [ ] **Portability:** build and run on Windows (primary) and Linux/macOS via
  SDL2 + CMake; remove/guard Windows-only bits; document per-platform setup.
- [ ] **Quality of life (after conformance is locked):** scaling/filter options
  (integer/sharp-bilinear/CRT via `runtime/present` or SDL2 shaders), borderless
  fullscreen, remappable keys, volume/mixer, optional speed toggle, better
  error messages. Keep default behavior identical to the original.
- [ ] **Audio complete:** all sound modes shipped/needed for the release, mixed
  without glitches, mute/volume controls.
- [ ] **Docs:** user-facing `README` (how to supply game files, build, run,
  controls, known differences), credits, changelog, updated `AGENTS.md`.
- [ ] **Legal/hygiene:** run pcrecomp's `tools/audit_repo.py .` over the repo and
  history; confirm no game data or lifted output is tracked; verify
  `.gitignore`; add LICENSE/NOTICE consistent with pcrecomp if desired.
- [ ] **Release build:** reproducible CMake build instructions, tagged v1.0
  binaries (or build scripts), fresh-clone smoke test.

**Exit gate:** a fresh clone + user-supplied SimEarth files builds and runs to
the complete core game on at least Windows and Linux, conformance suite passes,
audit is clean, docs let someone else reproduce the build and lift.

---

## Phase 7 — Ongoing: upstreaming and knowledge capture (continuous)

- [ ] After every Phase 1–5 finding: add a note to `docs/`/`analysis/`, and if
  the fix is generic lift16/decode16/difftest16/recomp16 behaviour, send it to
  pcrecomp with a test (`tools/drm/unexepack.py`, `effects smc_imm`,
  `vectored_ints`, `ems.h` are all prior examples).
- [ ] Keep `AGENTS.md` current (paths, commands, phase state, known gotchas)
  so the next session starts with the same context.
- [ ] Periodically re-run `tools/recon.py`, `difftest16`, and the conformance
  suite after lifter/runtime updates.

---

## Definition of done (the whole project)

1. A user with the DOS SimEarth files can build this repo with CMake + SDL2
   and launch a native executable with no emulator/DOSBox and no Wine.
2. The lifted game boots through its own startup to the title, reads its
   configuration, plays through all scenarios/modes in the chosen scope, saves
   and loads, and exits cleanly.
3. The lift is demonstrably faithful: `difftest16` clean for observed code,
   scripted conformance checks match DOSBox, and documented deviations are
   intentional.
4. `src/recomp/gen/` is regenerated by `tools/run_lift.py` from the original
   binary; no generated/game files are committed; `audit_repo.py` passes.
5. Generic fixes are upstreamed to pcrecomp where applicable; project-specific
   work lives here and is documented.

---

## Risk register

| Risk | Likelihood | Mitigation | Precedent |
|------|-----------|------------|-----------|
| `.OVL` format is a custom loader or code overlays (currently unresolved) | medium | Trace file I/O in Phase 1; if code, follow Civ resident-overlay / VROOMM / codeblob patterns; keep OVL handling behind a module loader | Civ INT 3Fh overlays; Wing Commander VROOMM; `tools/lift/codeblob16.py` |
| First-pass catalog noisy; code/data boundary wrong | high (already noisy) | Recursive descent + relocation/vector seeds; `largemodel16` if large model; IDA reference + `score_recovery.py`; verify function prologues | DinoPark `largemodel16`; score-first practice |
| EGA Mode E/test config complexity (planar video, planar reads/writes) | medium | Implement only modes the default config exercises first; trace all port writes; golden screenshots from DOSBox; defer alternate modes | Civ Mode 13h; DinoPark/Epic Pinball Mode X |
| `Sound Mode: I`/Covox driver unknown; audio blocks progress | low–medium | Keep a silent stub at first; identify parser and device select in Phase 1; add audio after boot; reuse pcrecomp OPL3/SB code ideas | DinoPark music bring-up; Epic Pinball MASI discovery |
| Self-modifying or runtime-generated 16-bit code | low–medium | Scan for writes to code during Phase 2; lift with `smc_imm`, capture blobs with `codeblob.h`/`codeblob16.py`, or interpret generated routines like Wolf3D | Blake Stone `smc_imm`; Wolf3D compiled scalers |
| Unsupported interrupt/port/CPU edge found late | medium | Diff-test16 driven lifter fixes; log every unhandled interrupt/port/dispatch miss; additive handler table; add selftests | Blake Stone `INT 3Eh`, 32-bit addressing from Epic Pinball; MSSpaceSim `push_calls` |
| Scope creep (all display modes/scenarios/enhancements) | medium | Phase gates; default config first; enhancements only after Phase 5 conformance | pcrecomp project practice |
| Windows-only runtime code (vendored Civ pieces) | medium | Keep `src/recomp/` portable; replace Civ-specific window/title/input; don't vendor Win32-only `recomp_trace.c` unmodified | pcrecomp cross-platform SDL2 hosts |
| Legal/publishing issue (game files or generated output tracked) | low | `.gitignore` rules; `audit_repo.py` before release; never copy binaries into repo | pcrecomp `docs/PUBLISHING.md` |

---

## Milestone summary (quick checklist)

- [x] **M0 — Recon:** repo scaffold, recon report, symbols, runtime vendored.
- [ ] **M1 — Anatomy:** startup traced, IRQ/port/catalog map, `.OVL` verdict, config scope.
- [ ] **M2 — Catalog:** trusted function/segment map with documented boundary.
- [ ] **M3 — First lift:** `tools/run_lift.py` reproduces compiling `src/recomp/gen/`.
- [ ] **M4 — Boot:** title screen + menu shown correctly on Display Mode E; input works.
- [ ] **M5 — Playable:** new game into planet, core tools, save/load, exit.
- [ ] **M6 — Conformant:** difftest16 + scripted DOSBox conformance + playtest matrix pass.
- [ ] **M7 — Release:** audio, quality-of-life options, portability, audit clean, docs, v1.0.
