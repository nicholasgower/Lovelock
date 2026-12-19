# SimEarthRecomp — status snapshot

Date: 2026-12-18.  Supersedes the earlier post-merge investigation notes; the
old BDA shift-flag / click investigation is historical (DOSBox comparison
showed the "no-op" left controls are expected on the no-game screen).

## Delivered and verified

- **Lift:** 1,563 lifted functions (1,253 resident + 310 overlay), 21 chunks,
  78 overlay thunks overridden, 0 lift errors, 4 unresolved dynamic far stubs
  (never hit on tested paths).  Seed list in `analysis/lift_misses.txt`
  (includes `26212`/`2444:1DD2` from Save As OVERWRITE No,
  `2812B`/`27DA7`/`0E086` from Windows -> Globe, `03F10`/`03D4:01D0` from
  longer simulation ticks, and `238F4`/`237D:0124` from the disaster tool
  palette path).
  Overlay switch jump tables lift to internal `switch` arms
  (`tools/test_lift_tables.py` covers the driver fix).
- **Runtime / boot:** lifted MSC CRT startup, overlay manager, config/resource
  validation/loading, EGA mode 10h planar video, keyboard/mouse callbacks,
  timer IRQ, animated splash, Help, menus, tabs and panels.
- **Rendering/text:** BIOS `INT 10h AH=11h AL=30h` font info with embedded IBM
  VGA 8x8/8x14/8x16 ROM glyphs (`src/recomp/bios_font.h`); menu/title/status/
  help/dialog/diagram text renders correctly and matches DOSBox layout.
- **UI / gameplay flows (32-scenario parallel playtest suite, all passing in
  ~100 s with 8 workers):**
  New Planet setup + copy-protection auto-answer, all 8 built-in scenario
  planets, Experimental/Average/Hard/Easy toggles, Simulation start, Save
  Planet, Save As (`alt.pla`), Save As Cancel/OVERWRITE No/Yes (`save_as_edges`),
  Load Planet, PCX Snapshot one/four plus Cancel/auto-number/collision-delete
  and deep numbering through `snap6` (`snapshot_edges`), in-game left-panel/
  tool control sweep, clean File -> Quit exit 0, plus deeper coverage: Models
  diagrams, Civilization energy-row selection, NEXT four-diagram cycling,
  model close and vertical-slider OMEGA spending/regeneration with OCR readout
  (`model_views`, `energy_controls`), Gaia/Report/Tutorial/Glossary open/close
  (`window_views`), History graph with all 15 categories (`history_graph`),
  Biomes/Life-Forms/Technology ratio graphs (`graph_views`), five Options
  toggle arrows + Compress Edit Screen + cwd `simearth.win` save
  (`options_toggles`), Relative/Absolute Date and Slow/Moderate/Fast/Pause
  progression (`speed_dates`), all terrain/disaster palette rows plus
  Earthquake direction submenu (`tool_palettes`), Save As directory-collision
  and read-only-target error modals plus Snapshot directory-collision skip
  (`write_error_paths`), climate/data-layer combinations with exact round-trip
  toggles and Earth Modern Life/Cities/Events/Biomes/Oceans/Heat data maps
  (`climate_layers`), a terrain Rock brush drag stroke on the Edit canvas
  (`map_paint`), Graphs -> Air Sample open/stable/close in paused and no-game
  states (`air_sample`), and a 42 s simulation run that dismisses evolution
  notice modals with Enter and verifies post-dismissal progression
  (`long_simulation`).  Map/edit painting previously hit a host stack overflow
  (`0xC00000FD`); fixed by a host tail-jump trampoline in the lift driver and
  runtime (no new lift seeds needed).
- **Copy protection:** public Appendix C Venus/Earth/Mars fact table embedded
  in `runtime16.c`; auto-fills the guest answer at the `fn_261CC` comparison,
  so empty Continue works on pre-patched and unmodified EXE copies.
- **DOS file I/O + error handling:** create/open/read/write/seek/close/delete/
  chdir/find-first/find-next; unbuffered writes and close-all-on-exit so saves
  keep their tail bytes; writes/deletes stay in cwd and never touch the
  original game directory; write-intent `AH=3Dh` opens never fall back into
  the game dir (read-only fallback only for plain `O_RDWR` resource opens);
  pre-boot validation rejects missing/truncated EXE/OVL/DAT/NDX with clear
  errors and overlong/oversized `SIMEARTH.CFG` tokens/files with `[CFG] ERROR`
  instead of a guest spin; guest DOS exit codes propagate to host status.
  `tools/error_config_test.py` covers 72 config/resource/read-only-save/
  guest-delete-isolation edge cases.
- **Real interactive windows (Win32 GDI + MSYS2 SDL2):**
  - message pump runs from `recomp_enter` so guest modal menu/header loops no
    longer freeze real mouse input (`tools/real_mouse_smoke.py`);
  - raw mouse edge snapshots preserve zero-delay press/release clicks
    (`src/main.c`), SDL streaming texture is recreated on size changes;
  - `tools/real_window_smoke.py` drives real OS keyboard/mouse through save
    typing, Quit/Discard, Load, resize/remap, modal WM_CLOSE and close button
    on both builds (5/5 scenarios including real Windows -> Globe
    open/animate/close, 0 failures/misses, clean exit 0; default 4x guest
    timer clock gives ~26 s per build); `tools/real_mouse_smoke.py` also passes
    on both builds.
- **Display modes:** default `E` validates; promoted misses make `V` (mode 12)
  clean; with explicit fallback resources (`--substitute-resources` /
  `SIMEARTH_SUBSTITUTE_RESOURCES=1`, used by `mode_test.py --substitute`) all
  E/V/e/M/m/H/T/2 runs render nonblank frames with zero unhandled ports and
  zero dispatch misses (Lores `e` 13-colour 320x200, mono/Hercules `M`/`m`/`H`
  2-colour, Tandy `T` 16-colour 320x200 mode 09h, MCGA mode 13h `2` nonblank
  320x200 linear).  The runtime prepares fallback lcegaIA/monoIA copies and a
  synthetic tdygaIA (embedded BIOS 8x8 font, blank 16 KiB tile block,
  placeholder palette) in a private temp dir and removes it on exit, never
  touching the original game dir; the dynamic stack `int N; retf` thunk used by
  the mode-13h driver is handled without a dispatch miss.  Interactive
  `mode_window_smoke.py` passes the default six modes (`E/V/e/M/m/H`) on both
  Win32 GDI and SDL2 builds and the opt-in `--only T,2` run on Win32 GDI with
  the runtime fallback option (splash/Help/main, resize/input, copy-protection
  Continue to setup, zero misses, clean WM_CLOSE exit 0); SDL2 `T`/`2` were not
  re-run.  Default behavior is unchanged: reference install lacks
  `lcegaIA`/`monoIA`/`tdygaIA`, T/2 abort at the font loader, mono/Hercules stay
  blank with known missing-resource warnings.  Details and non-authentic
  fallback limits in `docs/VIDEO.md`.
- **Audio:** Sound Mode I internal PC speaker is synthesized (winmm on Windows,
  SDL2 callback on non-Windows SDL2 builds, silent stub without SDL2).  Sound
  modes `I/N/A/B/C/T` are accepted with lightweight AdLib/SB OPL2 (A/B), Covox
  Sound Master AY PSG (C) and Tandy SN76489 (T) synthesis alongside Mode I;
  timer ISRs, probe/register ports and ordered synth event queue run cleanly
  (`tools/audio_test.py`: 18 live cases + 44 offline synthesis/scheduler
  checks, 0 failures) and host `SIMEARTH_VOLUME`/`SIMEARTH_MUTE` master
  volume/mute applies to every backend/mode.  Synthesis fidelity is
  approximate (see `docs/AUDIO.md`).
- **Opt-in enhancement/hook layer (Phase 6.1):** `src/recomp/enhancements.c/.h`
  provides named typed hooks at DOS/file, BIOS/video (INT 10h/mode/present),
  input (keyboard/mouse/INT 16h/33h/focus), audio (init/port/speaker + PCM
  helper), timer/state checkpoint, overlay-load and named generated-metadata
  guest-function boundaries; guest overrides use `RECOMP_ENTER` skip semantics
  without editing generated C.  Default off is inert (no logs/state/save
  changes); selected by `--enhance`/`--no-enhance`, `SIMEARTH_ENHANCE` or host
  prefs `enhance` with CLI > env > prefs > off precedence and exit-2 validation
  before boot; `SIMEARTH_ENHANCE_TRACE`/`SIMEARTH_TRACE` log `[ENH] fire`
  telemetry and the exit summary (`docs/ENHANCEMENTS.md`).  Two off-by-default
  pilots: `guest-trace` (named curated guest entries; optional
  `SIMEARTH_ENHANCE_GUEST` id/lifted-name selection) and `mute-focus` (host
  audio mute on window focus loss, preserves prior user mute on gain).
  `runtime_selftest` includes 117 layer checks (749 game-free checks total
  with keymap/SMC/tail additions); new
  `tools/enhancements_test.py` passes 17 CLI/prefs/env + scripted off/on boot
  cases on both builds; default and `SIMEARTH_ENHANCE=guest-trace` smoke runs
  pass with 19 `[ENH]` lines when enabled and zero when off; existing
  `host_options_test.py` 48/48 headless and 58/58 `--window` cases pass on
  both Win32 GDI and SDL2 builds including real-window `--keymap`/prefs remap,
  `mute-focus` real focus-loss/gain state preservation (`saved=0/1`) and
  `guest-trace` real boot/Enter/summary.
- **Portability / Linux/WSL2:** WSL2 Ubuntu 24.04 SDL2 and no-SDL smoke pass;
  live WSLg X11/Wayland windowed runs and PulseAudio/dummy/ALSA-fallback audio
  paths verified; audio backend reporting persists through clean shutdown.
- **Verification tools:** `smoke_test.py`, `playtest.py` (32 scenarios),
  `real_mouse_smoke.py`, `real_window_smoke.py`, `mode_window_smoke.py`
  (6 default modes + opt-in `T,2`), `mode_test.py` (default + `--substitute`),
  `error_config_test.py` (72 cases), `save_backup_test.py` (7 cases),
  `audio_test.py` (18 live + 44 offline), `mode_test.py`,
  `run_video_selftest.py` (176 checks), `test_lift_tables.py`,
  `enhancements_test.py` (17 cases), `check_symbols.py` (after lift;
  `--selftest` 19 game-free drift cases), `check_docs.py` (current-state
  docs/test-count drift checks + `--selftest`), `save_format.py`
  (100 table records/40,987 bytes selftest),
  `run_runtime_selftest.py` (749 game-free
  DOS/BIOS/mouse/video/timer/SMC/symbol-metadata/keymap/enhancement-hook/
  tail-trampoline runtime checks, MSVC + MSYS2 gcc), `host_options_test.py`
  (48 headless + 58 with `--window` on both builds, including real-window
  keymap/remap, mute-focus and guest-trace), `conformance.py` (5 DOSBox
  scenarios, issues none, static chrome 99.89-100.00% vs 98% gate),
  `audit_repo.py`.  pcrecomp `cpu_selftest` 217/217 and difftest16 146/146.
  Host-only QOL (`docs/QOL.md`) includes layout-aware Win32/SDL2 keyboard
  text+physical scan translation (shift/caps/AltGr, Unicode->CP437) and
  optional `--keymap`/`SIMEARTH_KEYMAP`/prefs host key remapping; default
  no-remap and scripted hex-AX behavior are unchanged.
- **Upstream pcrecomp:** computed-ret opt-in and difftest16 `_CODE_SEG` fixes
  are in local pcrecomp main and consumed by `tools/lift_simearth.py`.

## Still open / limitations

- Physical Linux desktop/GPU/audio hardware validation and macOS runtime
  validation (WSLg virtual X11/Wayland/PulseAudio and dummy drivers only;
  audible output not listened to).
- Audio fidelity/verification for AdLib/Sound Blaster OPL2, Covox AY and
  Tandy SN76489: lightweight synthesis and offline/live port-ISR checks pass,
  but exact chip timing/rhythm mode, DOSBox/real-hardware comparison and
  interactive listening remain unverified; host volume/mute is env/API-only
  (no in-game mixer UI).
- Alternate display modes lack their resource files in the reference install
  (`lcegaIA`/`monoIA`/`tdygaIA`); HAL/driver paths and explicit temp-dir
  fallback resources (`--substitute-resources`) now give clean headless frames
  for E/V/e/M/m/H/T/2, and interactive window/input/resize checks pass for the
  default six modes E/V/e/M/m/H on both Windows builds plus opt-in T/2 on
  Win32 GDI.  SDL2 T/2 interactive runs were not repeated, and authentic-art
  full playthroughs remain unavailable: fallback Lores/mono/Hercules use
  HCEGAIA byte copies, Tandy/mode-13h fonts are embedded BIOS 8x8, the Tandy
  tile block is blank and the palette buffer is a placeholder, all explicitly
  logged as non-authentic.
- Deeper gameplay effects beyond the scripted controls: additional terrain/
  civilization brush types, multi-stroke edits and their simulation effects
  beyond the one Rock brush drag stroke (`map_paint`); detailed quantitative
  climate/biology/civilization simulation effects beyond data-layer rendering/
  state toggles and model-slider energy spend/regeneration readouts; Save As
  disk-full/arbitrary permission write errors; snapshot numbering past
  `snap6`/100+ wrap; and physical non-US keyboard layout hardware validation
  (shift/layout text+scan composition and remap parsing are covered by
  helper/headless tests and US Shift/remap real-window checks).  (Save As
  Cancel/OVERWRITE No/Yes, directory-collision and read-only target error
  modals, Snapshot Cancel/auto-number/collision-delete/directory-collision
  skip/deep `snap6` numbering, climate/data-layer combinations, OMEGA
  spending/regeneration, map painting, Graphs -> Air Sample and
  evolution-notice dismissal/post-event long runs are now scripted in
  `playtest.py`; guest-initiated delete isolation is scripted in
  `error_config_test.py`.)
- Interrupts are cooperative on the main thread (function entries and loop
  back-edges, not a separate preemptive CPU thread); instruction-level latency
  still differs from DOSBox.
- Deterministic save/state differential beyond the Mars stable-prefix
  differential/repeat-run determinism, and whole-frame conformance threshold
  (no-game terrain is randomized; static chrome is exact apart from cursor and
  real-time year-digit overlays, and is gated at 98%).
- Phase 6.1 remaining work: semantic catalog is a curated high-value subset
  (105 of 1,563 lifted functions + 60 data/global entries + 22 host hooks in 11
  modules); save/load/snapshot functions, `.pla` header/table anchors, planet
  parameter block (`3B2D:FF97`), load-time derived mirrors (chunks 82/83),
  128x64 primary/byte grids, seven 64x32 coarse layers with DGROUP:0D16
  map-layer mapping, sea-level threshold (chunk 39), PRNG state (chunk 11),
  graph view title table and Population/BioMass/status-slot tables
  (chunks 54/56/36/37/49) are documented and validated; physical layer
  identities, remaining scalar/flag chunks and full climate/biology/civ/UI
  state layouts remain unclassified.  Emitted symbol
  metadata (`recomp_symbols.h/.c`) and save-format/docs-reference drift checks
  in `tools/check_symbols.py` + `--selftest` are in place; the opt-in
  `enhancements.c/.h` hook layer and two pilot off-by-default enhancements
  (`guest-trace`, `mute-focus`; `docs/ENHANCEMENTS.md`) are implemented and
  tested.  `tools/check_docs.py` adds lightweight current-state docs/test-count
  drift checks with `--selftest` negative cases; deeper save/planet layouts
  remain.  Enhancement guest hooks observe entry only (no generated exit
  wrappers); `audio.pcm` is an API helper not wired into the audio thread;
  Linux WSLg interactive run of the new CLI options was not re-run (Win32 MSVC
  and gcc game-free/selftest paths verified).
- Public CI cannot lift/build/smoke without user-supplied game files.  Hosted
  `repo-hygiene.yml` runs game-free syntax, lift-table/video/runtime
  selftests, `check_symbols.py --selftest`, `save_format.py --selftest`,
  `check_docs.py` (+ `--selftest`), audit and packaging dry run;
  `scripts/verify_release.ps1`,
  `scripts/package_release.ps1`, `docs/RELEASE.md` and the manual self-hosted
  `release-verify-selfhosted.yml` document/implement local or self-hosted full
  verification with user-supplied game files (version 0.3.0; annotated local
  `v0.3.0` tag created on the verified release commit, not pushed/public).
