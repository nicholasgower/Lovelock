# Lovelock — Roadmap

**Goal:** statically recompile the DOS release of *SimEarth: The Living Planet*
(1990, Maxis) with the pcrecomp toolbox into native C that runs on a modern
machine, with no emulator and no DOSBox — and prove the lift is faithful.

**Current position (2026-12-20):** Phase 0, 1 and 3 are complete; Phases 4, 5,
6, 7 are substantially implemented for the EGA mode 10h core game.  The lifted
game boots, plays through New Planet setup and a running simulation, saves/loads
planets and exits cleanly through DOS.  Release `0.5.0` is prepared on `nicholasgower/Lovelock` with
source and portable setup/play archives (on-device builder; no lifted code or
game files); v0.4.0 was the first Lovelock release and historical tag `v0.3.0`
remains on its original commit.  Remaining open items are physical Linux desktop/audio hardware and macOS
validation, authentic alternate-display-mode resources/full playthroughs,
synthesized-audio fidelity/listening, deeper save/planet layouts and gameplay
effects, and broader manual/scripted QA.  See the implementation
status section below and `docs/STATUS.md`,
`docs/ANATOMY.md`, `docs/LIFT.md`, `docs/MODULES.md`, `docs/GUEST_ABI.md`,
`docs/SAVE_FORMAT.md`, `docs/TESTING.md`, `docs/PLAYTEST.md`,
`docs/CONFORMANCE.md` for the evidence behind each item.

This document is the whole project from first recon to release. Each phase
has a concrete **exit gate**; don't move on until it's met. Check boxes as
phases/items land.  (The detailed per-phase checklists below are the original
planning record; where they differ from the dated status summary here, the
summary and docs/STATUS.md are current.)

---

## Phase overview

| Phase | Outcome | Status |
|-------|---------|--------|
| 0 | Project scaffold, initial recon, vendored 16-bit runtime | done |
| 1 | Startup, memory model, interrupt/port surface and `.OVL` formats understood | done (docs/ANATOMY.md) |
| 2 | Trusted function/segment catalog with code-vs-data boundary and overlay handling | partial (live closure + promoted misses work; catalog still analyzer-based) |
| 3 | Project lift driver + first complete lift that compiles | done (tools/lift_simearth.py; 1,565 functions, 0 lift errors) |
| 4 | DOS runtime, EGA video, input and (minimal) audio bring-up ? boots to menu and planet | done for mode E / Sound Mode I core flows; alternate display/audio modes partial |
| 5 | Verification suite: difftest16, state/screen conformance against DOSBox, playtests | substantially complete: CPU selftest 217/217, difftest16 146/146, smoke, 36/36 scripted playtests, runtime selftest 874 checks, video selftest 204 checks, 5 headless dosbox-automation conformance scenarios with issues=none and scanline-aligned 99.85-99.95% static chrome gated at 98%; broader manual QA and deterministic whole-frame/state samples remain |
| 6 | Polish, optional enhancements, ports, audit, docs, release | mostly done: CMake/MSVC/SDL2/Linux-WSL builds, all sound modes have deterministic synthesis (improving fidelity; still approximate), docs, LICENSE/NOTICE/CHANGELOG, audit clean; host QOL/keymap, WSLg interactive Save/Load/resize/QOL tests, Phase 6.1 semantic catalog (114 functions + 79 data + 22 host hooks), ABI/save contract with classified `.pla` chunks/mirrors/sea-level/history/clock/OMEGA/counters, lift symbol metadata, opt-in enhancement hook layer with two pilots and docs/test-count drift checks landed; explicit `--substitute-resources` fallback lets T/2 boot headlessly with non-authentic assets; physical Linux/macOS validation, authentic alternate-mode assets, deeper catalog/UI layouts and release push remain |
| 7 | Ongoing upkeep: upstream generic fixes, keep docs and tests current | continuous; upstream computed-ret and difftest16 `_CODE_SEG` fixes done locally |

## Implementation status (2026-12-18)

Delivered and verified (details/commands in `docs/STATUS.md`,
`docs/TESTING.md`, `docs/PLAYTEST.md`, `docs/CONFORMANCE.md`):

- [x] MZ loader at load segment 0 (validates all 5,115 relocations), PSP/env
  setup, initial CS:IP/SS:SP; flat 1 MB guest memory.
- [x] Lifted CRT startup runs through `_chkstk`, heap init, config/resource
  loading, EGA mode 10h, INT 08/09/24/33 setup, overlay loads.
- [x] `.OVL` format decoded: 29 active sections described by the 29D9 table,
  30 descriptor slots, 78 resident far-call thunks overridden to
  `overlay_load` + lifted targets; overlay base segments and relocations
  documented.
- [x] Project lift driver `tools/lift_simearth.py`: **1,565 lifted functions**
  (1,254 resident + 311 overlay), 21 generated chunks, 0 lift errors, 3
  unresolved dynamic far stubs (never hit on tested paths); `computed_ret=True`
  from upstream pcrecomp and seed list in `analysis/lift_misses.txt` (including
  Globe callback/table seeds `2812B`/`27DA7`/`0E086`, `03F10` for longer
  simulation ticks and `238F4` for the disaster palette).
- [x] Win32/CMake builds: `scripts/build.ps1` (MSVC Release), CMake Visual
  Studio generator, MSYS2 gcc + Ninja + SDL2, and WSL2 Ubuntu 24.04 SDL2 and
  no-SDL2 builds all compile; smoke passes on each (0 misses, 13 colours).
- [x] Sound Mode I (internal PC speaker): PIT ch2/speaker model and square-wave
  synth (`audio.c`: winmm waveOut on Windows, SDL2 audio callback on
  non-Windows SDL2 builds, silent stub without SDL2); init traced and checked.
- [x] Runtime shims: DOS INT 21h file create/open/read/write/seek/close/
  delete/chdir/find-first/find-next + memory/console/vector/date/time/exit,
  safe cwd-only writes/deletes, unbuffered writes/close-on-exit; INT 10h
  mode/chargen/font-info with IBM VGA ROM glyphs; INT 16h keyboard with
  scripted keys; INT 1Ah/BDA tick; INT 33h mouse AX=0Ch user handler; EGA mode
  10h planar video (GC modes 0/1/2, set/reset, rotate/logical ops, bit masks,
  latches, palette, CRTC, BMP snapshots).
- [x] Rendering/text: BIOS `INT 10h AH=11h AL=30h` implemented with embedded
  fonts; top menus, window titles, status lines, Help, dialogs and Atmosphere
  Model diagram render legibly and match DOSBox layout.
- [x] UI/input: animated splash, Help dialog (closes with Enter), press-drag-
  release menus, left/right/bottom controls, titlebar zoom, view icons;
  no-game disabled left controls calibrated against DOSBox.
- [x] New Planet end-to-end: copy-protection prompt (auto-answered from the
  public Appendix C Venus/Earth/Mars fact table so empty Continue works even
  on unmodified EXE copies), difficulty/planet choices, name/time dialog,
  Dawn of Gaia intro, running simulation; verified on supplied pre-patched EXE
  and a temporary copy with the original reject branch restored.
- [x] Save Planet writes complete `test.pla` (40,987 bytes) in process cwd;
  Load Planet enumerates `.PLA` files, opens and resumes simulation; File ->
  Quit exits cleanly through DOS with code 0.
- [x] Playtest suite `tools/playtest.py`: 36 scenarios, 0 failures in ~100 s
  (`--jobs 8`), including New Planet, all 8 built-in scenario planets,
  Experimental/Average/Hard/Easy controls, Save/Save As/Load round-trips, PCX
  Snapshot (one/four files plus Cancel/auto-number/collision-delete/deep
  `snap6`, wide `snap10`, bound `snap98` numbering and read-only target skip),
  in-game control/tool sweep, Models diagrams + Civilization energy-row
  selection + NEXT four-diagram cycling + model slider OMEGA click/drag spend
  and regeneration OCR readout + row/bar highlight-only probes, Windows
  Gaia/Report/Tutorial/Glossary/History windows (all 15 History graph
  categories), Graphs ratio windows plus Air Sample open/close, Options toggle
  arrows/Compress Edit Screen/`simearth.win` save, Speed Relative/Absolute Date
  and Slow/Moderate/Fast/Pause with title-clock OCR, terrain/disaster palette
  selection plus Earthquake direction submenu, all 8 terrain brush rows plus
  repeat multi-strokes, Civilized timescale Stone/Bronze/Iron Age + Biome
  Factory + Mammal placements, Geologic timescale rejection and Technology
  energy-budget modal on the Edit canvas (`map_paint`, exercising the host
  tail-jump trampoline), Save As directory/read-only write-error modals and
  Snapshot collision skip, climate/data-layer combinations, Earth Modern data
  maps and Technology Report Population OCR, 42 s simulation progression with
  evolution-notice dismissal/post-notice checkpoints and OCR year checks,
  keyboard/INT 09h async dispatch, Globe window and clean Quit.  Real OS input
  on Win32/SDL2 windows is covered by `real_window_smoke.py`/
  `real_mouse_smoke.py`, config/resource errors by `error_config_test.py`, and
  sound modes by `audio_test.py`.
- [x] DOSBox conformance harness `tools/conformance.py` (headless
  dosbox-automation 0.85.1 via SDL dummy + REST API): all 5 scenarios captured
  and compared; all recomp logs report `issues=none`; scanline-aligned static
  chrome 99.85-99.95% (raw exact 97.59-98.33%; cursor/year-digit overlays and
  one-row Staging text baseline) gated at 98%; Mars save stable-prefix
  differential and repeated-recomp determinism pass; whole-frame exact
  ~71.4-97.9% due randomized no-game terrain (palette 14/14 shared, 100%
  Jaccard).
- [x] Selftests/audit: pcrecomp CPU selftest 217/217; difftest16 entry slice
  146/146 agree; `video_selftest` 204 checks; `runtime_selftest` 874 checks
  (DOS file table/isolation, INT/vector handlers, mouse mapping, INT 10h/video
  routing, timer/time-scale/PIT, keymap, SMC, tail-jump trampoline,
  enhancement hooks, `audio.pcm` bridge) on MSVC + MSYS2 gcc; `test_lift_tables.py`
  jump-table/SMC/tail-rewrite checks; `save_format.py --selftest` 100 table
  records/40,987 bytes (with chunk63..83 mirror, sea-level formula/displayed-copy
  and range-relation checks); `check_symbols.py --selftest` 24 drift cases;
  `check_docs.py` (+ `--selftest`) current-state docs/test-count drift checks;
  `enhancements_test.py` 17 cases; `host_options_test.py` 53 headless + 58
  real-window cases; `audio_test.py` 19 live + 88 offline cases;
  `error_config_test.py` 72 cases; `save_backup_test.py` 7 cases;
  `mode_test.py` default + `--substitute` E/V/e/M/m/H/T/2/C/L cases;
  `mode_window_smoke.py` 6/6 default modes plus opt-in T/2 on Win32 GDI;
  `audit_repo.py .` clean.
- [x] Upstream pcrecomp generic fixes: `lift16` `computed_ret` opt-in + test,
  `difftest16` `_CODE_SEG` fix (local main at `cecbac4`, 2 commits ahead of
  public origin; push upstream when publishing).
- [x] Docs/release polish: README/AGENTS/STATUS/TESTING/PLAYTEST/CONFORMANCE
  refreshed, LICENSE (MIT), NOTICE and CHANGELOG added; reproducible lift/build
  instructions and fresh-clone verification documented.

Still open (honest remaining work toward full exit gates):

- [ ] Physical Linux desktop/GPU/audio hardware validation and macOS runtime
  validation (WSL2 headless, WSLg X11/Wayland + PulseAudio monitor capture and
  dummy SDL2 drivers validated; WSLg X11 Save/Load/resize, host CLI/prefs/
  keymap/enhancement checks now scripted; native Wayland input, WSLg
  fullscreen/F11 and physical playback listening not done).
- [ ] Alternate display modes: HAL/headless smoke tests pass for
  E/V/e/M/m/H/T/2/C/L; explicit `--substitute-resources` fallback resources
  (private temp dir: HCEGAIA copies + synthetic tdygaIA with embedded BIOS 8x8
  fonts, blank 16 KiB tile fallback and placeholder palette) give Tandy `T`
  and mode-13h `2` clean 320x200 frames with 0 misses/ports and keep
  E/V/e/M/m/H clean, while default reference-resource behavior remains the
  original blank/font-loader abort.  Interactive window/input/resize coverage
  passes for the default six modes E/V/e/M/m/H on both Windows builds and for
  opt-in `T`/`2` on Win32 GDI with `--substitute-resources` (SDL2 T/2 not
  re-run); coverage uses non-authentic fallback resources where `lcegaIA`/
  `monoIA`/`tdygaIA` are missing.  Reference install lacks those resources, so
  authentic alternate-mode art/full playthroughs and unsubstituted
  mono/Hercules placeholder dispatch-noise cleanup remain open.
- [ ] Audio fidelity/hardware verification: Sound Modes A/B/C/T have
  deterministic OPL2/AY8930/SN76489 synthesis and Mode I PC speaker (18 live
  + 87 offline checks pass), with OPL2 log-domain envelopes/KSR/KSL/EG-type
  and read-driven timers, AY8930 banking/duty/envelopes/LFSR noise and
  SN76489 LFSR/volume/noise rates; remaining approximations (rhythm mode, AY
  noise masks/IO, exact DAC/analog timing), DOSBox/real-hardware comparison
  and interactive listening remain unverified, and host volume/mute is
  env/API-only (no in-game mixer UI).
- [ ] Broader manual/scripted playtest: long-term simulation effects of
  painted terrain/civilization edits and direct non-palette Edit tool icons
  remain lightly covered (all 8 terrain palette rows, repeat Swamp
  multi-strokes, Civilized Stone/Bronze/Iron Age + Biome Factory + Mammal
  placements, Geologic timescale rejection and Technology insufficient-energy
  modal are scripted in `map_paint`; no undo/erase toolbar exists and there is
  no Water terrain-palette row); direct numeric energy value/allocation editing
  was not found to exist (readout clicks do not change the value; row/bar
  clicks only highlight; model slider clicks/drags at 30 per step and
  regeneration are asserted, and insufficient-energy rejection is scripted);
  detailed quantitative climate/biology/civilization evolution outcomes beyond
  title-clock OCR, energy readout OCR and paused Technology Report Population
  OCR remain open; Save As disk-full/arbitrary permission write errors and
  torn-mid-write saves remain unscripted; snapshot 9..10/97..98 numbering and
  read-only target skip are scripted while the manual-probed 98-existing empty
  `snap99.pcx`/99-existing no-op limit and 100+ wrap are documented; and
  physical non-US keyboard layout hardware validation remains open
  (layout/shift/remap helpers and US Shift/remap real-window checks are
  covered).  Scenario planets, difficulty/Experimental toggles, Save As/Snapshot
  plus directory-collision, read-only-target and deep/wide/bound snapshot
  numbering paths, Models/Windows/History/Graphs windows (including Air
  Sample), Options toggles, Speed/Date controls with OCR clock years,
  terrain/disaster palette selection, map painting (`map_paint`),
  climate/data-layer combinations and Earth Modern data maps plus Technology
  Report OCR, evolution-notice dismissal/post-event long runs, in-game control
  sweep, config/resource errors and real Win32/SDL2 window input (including
  keymap, mute-focus and guest-trace checks) are scripted in the 36-scenario
  playtest suite and supporting tests.
- [x] Guest-installed INT 09h keyboard ISR asynchronous dispatch: virtual
  IVT/BDA model, guest hook `1692:071A` invoked as a hardware IRQ with a real
  IRET stack frame, PIC EOI accounting and chaining to built-in `F000:E009`;
  delivered from `recomp_enter`, blocking waits and `recomp_tick` loop
  back-edges (`RECOMP_IRQ`/`RECOMP_TICK`) so spin-waits still poll key/timer
  IRQs and pump `platform_ui_poll`.  Covered by `keyboard_events` and
  `int09_async` in `tools/playtest.py` plus `tools/smoke_test.py` (see
  `docs/IRQ.md`).
- [ ] Deterministic state/save coverage beyond the current Mars stable-prefix
  differential/repeat-run determinism and 98% static-chrome gate: whole-frame
  exact comparison is still dominated by randomized no-game terrain and the
  time-dependent save suffix/other built-in scenarios are not diffed.
- [ ] Public CI cannot lift/build/smoke without user-supplied game files; local
  fresh-clone verification is documented instead and hosted `repo-hygiene.yml`
  runs only game-free checks (including `check_symbols.py --selftest` and
  `check_docs.py`).
- [ ] Long-term enhancement readiness (Phase 6.1, partial): semantic
  symbol/data catalog (`analysis/semantic_symbols.toml`, 114 curated functions
  + 79 data/global entries + 22 host hooks), module map (`docs/MODULES.md`),
  symbol checker (`tools/check_symbols.py` with save-contract/docs-ref drift
  checks), guest ABI/save contract and generated symbol metadata
  (`recomp_symbols.h/.c` emitted by `tools/lift_simearth.py` and used by
  runtime16.c) landed; save/load/snapshot functions, planet parameter block,
  chunks 63..83 mirrors, 128x64/64x32 grid geometry, DGROUP:0D16 map-layer
  mapping, sea-level derivation, history buffer/category mapping, scenario
  ID/clock/random flag/OMEGA energy, history-series counters, event
  tables/counters/flags, PRNG/status fields and view-title table are
  documented; the opt-in hook layer (`src/recomp/enhancements.c/.h`,
  `docs/ENHANCEMENTS.md`) and pilot features (`guest-trace`, `mute-focus`) are
  implemented; `tools/check_docs.py` adds lightweight current-state
  docs/test-count drift checks with `--selftest` negative cases.  Remaining
  work: deeper chunk/grid/climate/biology/civ
  layouts and physical meaning of unclassified fields.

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
- [x] Add unit selftests for new runtime pieces (DOS file table, INT handlers,
  mouse mapping, video planar ops, timer) in the style of pcrecomp's
  `*_selftest.c` files: `tools/run_runtime_selftest.py` builds/runs
  `tools/runtime_selftest.c` (874 checks across DOS handles/cwd isolation,
  IVT/BDA/BIOS/INT 09/16/21/33/1A, mouse mapping + callback, INT 10h/video
  routing/BMP, `vga_ticks`/`SIMEARTH_TIME_SCALE`/catch-up/PIT, keymap/SMC/
  tail-trampoline/enhancement hooks); planar register ops remain in
  `tools/run_video_selftest.py` (204 checks).

### 5.3 Playtest matrix & manual QA

- [ ] Scenario checklist: each built-in scenario planet, Game and Experimental
  modes, all main tools/editing actions, speed/energy controls, save/load, exit.
  (36-scenario playtest covers planets, difficulty/Experimental toggles,
  models/windows/graphs, options, speed/date with clock OCR, palettes,
  Save/Save As/Load/PCX snapshot edges including wide/bound/read-only
  numbering, all 8 terrain palette brushes and repeat multi-strokes,
  Civilized Stone/Bronze/Iron Age + Biome Factory + Mammal placements,
  timescale/energy rejection, climate/data layers, Technology Report
  Population OCR and long-run notices; long-term painted-edit simulation
  effects, direct non-palette Edit icons and deeper quantitative simulation
  effects remain.)
- [ ] Edge cases: missing/invalid `.CFG` messages (strings show "SimEarth
  configuration file missing", "Bad 'Display Mode'", "Bad sound mode"),
  disk-full/read errors, window resize/fullscreen, long runs, mouse capture.
  (Config/resource/read-only/delete isolation, directory-collision/read-only
  write errors, snapshot numbering limits/read-only targets, resize/fullscreen
  and long runs are scripted; disk-full and arbitrary permission failures
  remain.)
- [x] Record results in `docs/TESTING.md` (or `analysis/conformance.md`) with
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
  (Windows MSVC/SDL2 and Linux/WSL2 SDL2/no-SDL2 builds plus WSLg X11/Wayland,
  PulseAudio monitor capture, and Linux X11 Save/Load/resize/QOL interactive
  scenarios are verified; physical Linux desktop/audio hardware, WSLg
  fullscreen/F11 and macOS remain unvalidated.)
- [ ] **Quality of life (after conformance is locked):** scaling/filter options
  (integer/sharp-bilinear/CRT via `runtime/present` or SDL2 shaders), borderless
  fullscreen, volume/mixer, optional speed toggle, better error messages.
  Host scaling/fullscreen/prefs/focus safety, host volume/mute env/API,
  F12 BMP screenshots, layout-aware Win32/SDL2 keyboard translation and optional
  per-key remap (`--keymap`/`SIMEARTH_KEYMAP`/prefs, `docs/QOL.md`) have landed;
  filters, optional speed toggle and an in-game mixer UI remain open. Keep
  default behavior identical to the original.
- [ ] **Audio complete:** all sound modes shipped/needed for the release, mixed
  without glitches, mute/volume controls.  (Mode I PC speaker plus lightweight
  approximate OPL2/AY/SN76489 synthesis for A/B/C/T and host env/API
  volume/mute are implemented and tested offline/live; real-hardware/DOSBox
  fidelity listening and an in-game mixer UI remain open.)
- [x] **Docs:** user-facing `README` (how to supply game files, build, run,
  controls, known differences), credits, changelog, updated `AGENTS.md`.
- [x] **Legal/hygiene:** run pcrecomp's `tools/audit_repo.py .` over the repo and
  history; confirm no game data or lifted output is tracked; verify
  `.gitignore`; add LICENSE/NOTICE consistent with pcrecomp if desired.
- [ ] **Release build:** reproducible CMake build instructions, tagged v1.0
  binaries (or build scripts), fresh-clone smoke test.  (CMake/MSVC/SDL2 build
  scripts, `verify_release.ps1`, `package_release.ps1`, `docs/RELEASE.md` and
  source and RecompLauncher-ready setup/play packages + verify scripts are in
  place at version 0.5.0; the official v0.4.0, v0.4.1 and v0.5.0 releases are on
  `nicholasgower/Lovelock`, and the v1.0 gate remains open.)

### 6.1 Long-term: semantic documentation and optional enhancement framework (in progress; semantic catalog, module map, guest ABI/save contract, generated symbol metadata, opt-in hook layer and pilot enhancements landed)

The core game stays lift-first; optional enhancements must layer on top without
forking generated C or changing default behavior.  Most lifted functions are
still named only by linear address (`fn_XXXXX`) and `analysis/symbols.toml`
holds address ranges without semantics, but the curated semantic catalog,
generated symbol metadata and a stable host-owned named extension API
(`src/recomp/enhancements.c/.h`) are now landed; remaining steps extend the
catalog layouts and hook coverage without editing generated C.

**Prep status (2026-12-18):** the curated tracked catalog
`analysis/semantic_symbols.toml` (114 functions, 79 data/global entries, 22 host
hook points, 11 modules; validated by `tools/check_symbols.py` against generated
dispatch/prototypes and `analysis/lift_report.txt`), the feature map
`docs/MODULES.md`, the Guest ABI/save contract docs/validator, and lift symbol
metadata emission (`tools/lift_simearth.py` validates the catalog and emits
deterministic `src/recomp/gen/recomp_symbols.h/.c`; `runtime16.c` uses the
generated constants and the checker validates emitted metadata plus
runtime-referenced symbols, save-format contract drift and docs references,
with `--selftest` negative drift cases) and the default-off extension layer
`src/recomp/enhancements.c/.h` (named typed host-boundary and
generated-metadata guest-function hooks, override/skip support via
`RECOMP_ENTER`, CLI/env/prefs selection, telemetry and `docs/ENHANCEMENTS.md`)
plus pilot features (`guest-trace`, `mute-focus`) are landed.  The catalog
curates 114 functions and 79 data/global entries (including save/load/snapshot
writer/reader/PCX functions, `.pla` header/table/planet parameter block and
chunks 63..83 mirrors, primary/byte/coarse grid geometry with DGROUP:0D16
map-layer mapping, sea-level derivation, history buffer/category mapping,
scenario clock/ID/random flag/OMEGA energy, history-series counters, event
tables/counters/flags, last-edit coordinates, PRNG state, status counters and
view-title table); physical identities of coarse layers, chunks 25/47, header
opaque bytes, parameter units/flag semantics and deeper climate/biology/civ/UI
layouts remain open for follow-up semantic catalog work.  `tools/check_docs.py`
adds lightweight current-state docs/test-count drift checks with `--selftest`
negative cases alongside `tools/check_symbols.py`.

- [ ] **Semantic symbol/data catalog (partial):** tracked curated metadata
  `analysis/semantic_symbols.toml` + `tools/check_symbols.py` landed (names,
  purpose, calling convention, module, entry/exit assumptions, confidence/notes,
  evidence; config/sound/input/overlay globals, save/load/snapshot functions,
  planet parameter block and mirror globals); still needed: full planet/UI/
  simulation struct layouts and meanings of remaining scalar/grid save fields.
- [x] **Lift metadata emission:** `tools/lift_simearth.py` consumes and
  validates `analysis/semantic_symbols.toml` against the lift and
  deterministically emits gitignored `src/recomp/gen/recomp_symbols.h/.c`
  (stable `SIMEARTH_SYM_*`/`RECOMP_SYM_*` constants plus module/symbol tables
  and linear/seg:off/overlay/id/module lookup API, integrated via
  `recomp_all.h`, CMake and build.ps1); `runtime16.c` refers to generated
  constants for curated addresses/identities with unchanged behavior, and
  `check_symbols.py` validates emitted metadata and runtime refs.
- [x] **Module/feature map:** `docs/MODULES.md` maps startup/overlay manager,
  video/UI/menus, New Planet/scenarios, simulation rules/timers,
  save/load/snapshot, audio drivers and input/DOS to catalog functions/globals,
  with a legend, calling conventions, safe hook points vs internal helpers and
  open questions.  (Deeper save/planet/simulation layouts remain in the other
  unchecked items.)
- [x] **Guest ABI and save/state contract (verified subset):** documented
  register/stack calling conventions at lifted boundaries, segment/linear
  memory ownership, runtime boundaries, safe update points, and the
  `.pla`/`.pcx` save/snapshot contract in `docs/GUEST_ABI.md` and
  `docs/SAVE_FORMAT.md`; save/load/snapshot functions, header/table anchors,
  planet parameter block (`3B2D:FF97`), chunks 63..83 mirror transforms,
  128x64 primary/byte grid geometry, seven 64x32 coarse layers with
  DGROUP:0D16 map-layer mapping, sea-level derivation (chunks 38/31/27/39/40),
  history buffer/category mapping (98/99 + DGROUP:1D34), scenario ID/clock/
  random flag (90..94), OMEGA energy (95/96), history-series counters (51..57),
  event tables/counters/flags (20..22, 36/37, 49/50, 58..62, 84..89),
  last-edit coordinates (41..46), PRNG state (chunk 11), graph view table and
  Population/BioMass/land/status tables are documented from lifted code and
  concrete saves; read-only validator `tools/save_format.py` (with `--selftest`,
  `--fields`, `--dump-chunk`, grid/layout contract checks and derived-relation
  warnings for chunks 63..83, sea-level formula/displayed copy and ranges)
  checks concrete saves/snapshots.  Remaining open fields (header opaque bytes,
  parameter units, chunks 25/47, physical coarse-layer identities, slot/flag
  identities and full state layouts) are explicitly marked unknown for follow-up
  semantic catalog work.
- [x] **Opt-in hook layer:** host-owned `src/recomp/enhancements.c/.h`
  extension API with named typed hooks for DOS/file operations, BIOS/video
  (INT 10h/mode/present), input (keyboard/mouse/INT 16h/33h/focus), audio
  (init/port/speaker/live `audio.pcm` mixed-PCM hook bridge), timer/state
  checkpoints, overlay loads and
  named guest functions resolved through generated symbol metadata
  (`recomp_symbols.h/.c`); guest overrides use `RECOMP_ENTER` skip semantics
  without editing generated C.  Default off is inert (no logs/state/files);
  selected via `--enhance`/`--no-enhance`, `SIMEARTH_ENHANCE` or host prefs
  `enhance` with CLI > env > prefs precedence; `SIMEARTH_ENHANCE_TRACE` /
  `SIMEARTH_TRACE` log hook fires and the exit summary.  Documented in
  `docs/ENHANCEMENTS.md`; built into CMake, `scripts/build.ps1` and
  `tools/run_runtime_selftest.py`.
- [x] **Pilot enhancements:** two real off-by-default features through the API:
  `guest-trace` (named curated guest-function entry diagnostics; default
  lifecycle/UI/audio set plus `SIMEARTH_ENHANCE_GUEST` custom symbols validated
  via generated metadata) and `mute-focus` (host audio mute on window focus
  loss, restoring the prior user mute state on focus gain via existing
  `audio_set_master_mute`/focus events).  Tests prove default off is inert
  (no `[ENH]` lines, same snapshot/saves): game-free
  `tools/runtime_selftest.c` additions and `tools/enhancements_test.py`
  (17 CLI/prefs/env + scripted off/on boot cases); default and
  `SIMEARTH_ENHANCE=guest-trace` `tools/smoke_test.py` runs pass; existing
  `host_options_test.py` and playtests pass unchanged.
- [x] **Drift checks:** lightweight checks that every curated symbol still
  resolves to a lifted function, generated metadata matches the tracked
  catalog, documented/runtime-referenced symbols exist, and key test counts/
  status figures are checked rather than hand-maintained where practical.
  Catalog/lift resolution, emitted-metadata matching, runtime symbol
  references, `[save_format]`/data entries vs `tools/save_format.py`,
  `docs/MODULES.md` id/evidence-path references and `--selftest` negative cases
  are covered by `tools/check_symbols.py`; `tools/check_docs.py` (+ `--selftest`)
  checks current-state docs/test-count markers against tracked source-of-truth
  inputs (lift report, catalog, playtest registry, save-format table, version).
  Runtime-generated counts (loop-driven selftest/audio/window case counts) stay
  recorded from test runs rather than statically derived.

**Enhancement exit gate:** a contributor can add an optional feature by name
through the documented hook API and metadata without editing generated C or
changing default behavior/save files; off/on regression tests and drift checks
pass on Windows and Linux builds.

**Inspiration:** pcrecomp's named-symbol/catalog discipline and hook-friendly
runtime layers in sibling recomp projects; Civilization/DinoPark style
hand-written enhancements layered over lifted code while keeping the original
binary as the spec.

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
| Scope creep (all display modes/scenarios/enhancements) | medium | Phase gates; default config first; enhancements only after Phase 5 conformance and through the opt-in hook layer (Phase 6.1) | pcrecomp project practice |
| Enhancement silently changes original behavior or save files | medium | Opt-in enhancement config default-off; named hooks and symbol metadata (Phase 6.1); off/on goldens and drift checks | Phase 5 conformance discipline |
| Windows-only runtime code (vendored Civ pieces) | medium | Keep `src/recomp/` portable; replace Civ-specific window/title/input; don't vendor Win32-only `recomp_trace.c` unmodified | pcrecomp cross-platform SDL2 hosts |
| Legal/publishing issue (game files or generated output tracked) | low | `.gitignore` rules; `audit_repo.py` before release; never copy binaries into repo | pcrecomp `docs/PUBLISHING.md` |

---

## Milestone summary (quick checklist)

- [x] **M0 ? Recon:** repo scaffold, recon report, symbols, runtime vendored.
- [x] **M1 ? Anatomy:** startup traced, IRQ/port/catalog map, `.OVL` verdict,
  config scope documented.
- [ ] **M2 ? Catalog:** trusted function/segment map with documented boundary
  (live closure + seeds works; analyzer catalog still partial).
- [x] **M3 ? First lift:** `tools/run_lift.py` / `lift_simearth.py` reproduces
  compiling `src/recomp/gen/` (1,565 functions, 0 errors).
- [x] **M4 ? Boot:** title screen + menu shown correctly on Display Mode E;
  input works.
- [x] **M5 ? Playable:** new game into planet, core tools, save/load, exit
  (core flow verified by 33 scripted scenarios; broader scenario/tool manual QA
  remains follow-up).
- [ ] **M6 ? Conformant:** difftest16 clean, DOSBox conformance issues=none and
  scripted playtest pass (5 headless dosbox-automation scenarios issues=none
  with scanline-aligned static chrome 99.85-99.95% / raw exact 97.59-98.33%
  gated at 98%, Mars save differential/determinism, 34/34 playtests, runtime
  selftest 874 checks); whole-frame threshold is still dominated by randomized
  map terrain and broader quantitative/alternate-mode QA remains.
- [ ] **M7 — Release:** release 0.5.0 prepared on `nicholasgower/Lovelock` with source and
  on-device-builder setup/play archives (version/CHANGELOG aligned, verify/package scripts + package,
  audit clean, docs current, audio I/A/B/C/T lightweight synthesis,
  WSLg/PulseAudio validation; tag not pushed/public); authentic alternate
  display/audio hardware conformance, physical Linux desktop/macOS and v1.0
  gate remain.
