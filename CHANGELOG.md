# Changelog

## 0.3.0 ? 2026-12-18

### Added

- **Deep save/state layout catalog (Phase 6.1):** expanded
  `analysis/semantic_symbols.toml` to 105 functions and 60 data/global entries
  (165 emitted symbols, 11 modules) with verified 128x64 primary/byte grids,
  seven 64x32 coarse layers and `DGROUP:0D16` map-layer mapping, sea-level
  threshold (`DGROUP:0ACE`), 5-word PRNG state (chunk 11), Population/BioMass
  counters (chunks 54/56), status-slot tables (chunks 36/37/49), graph view
  index/title table (`DGROUP:0D2C`/`19D6`), plus map-layer handler,
  graph-view setter, PRNG, status-panel and scenario-grid-reset entries.
  Updated `docs/SAVE_FORMAT.md`, `docs/GUEST_ABI.md` and `docs/MODULES.md`;
  `tools/save_format.py` and `tools/check_symbols.py` now cross-check grid/
  layout contracts (`--selftest` 19 cases, `save_format` layout drift check);
  remaining coarse-layer physical identities and scalar/flag chunks stay open.
- **Opt-in enhancement/hook layer (Phase 6.1):** new default-off
  `src/recomp/enhancements.c/.h` with named typed hooks at DOS/file,
  BIOS/video/INT 10h/mode/present, input/keyboard/mouse/INT 16h/33h/focus,
  audio init/port/speaker/PCM-helper, timer/state-checkpoint, overlay-load and
  named generated-metadata guest-function boundaries; guest overrides use
  `RECOMP_ENTER` skip semantics without editing generated C.  Default off emits
  no logs/changes state/files; enabled via `--enhance`/`--no-enhance`,
  `SIMEARTH_ENHANCE` or host prefs `enhance` (CLI > env > prefs; invalid specs
  exit 2 before boot), with `SIMEARTH_ENHANCE_TRACE`/`SIMEARTH_TRACE` hook-fire
  telemetry and exit summary.  Two off-by-default pilots: `guest-trace`
  (curated named guest entries, optional `SIMEARTH_ENHANCE_GUEST` selection)
  and `mute-focus` (host master mute on window focus loss, restores prior user
  mute on gain).  Documented in `docs/ENHANCEMENTS.md`; build integration in
  CMake/build.ps1/runtime selftest; new `tools/runtime_selftest.c` checks (660
  total) and `tools/enhancements_test.py` (17 cases); default/enabled smoke,
  host options and playtests verified.
- **Asynchronous guest INT 09h keyboard dispatch / loop-back polling:**
  enabled `RECOMP_IRQ` so lift16's `RECOMP_TICK(cpu)` loop back-edges call
  `recomp_tick()`, which shares `runtime_service_polls()` with `recomp_enter`
  to pump `platform_ui_poll`, timer IRQs, mouse callbacks and keyboard IRQs
  during guest spin-waits.  Key events invoke the guest hook `1692:071A` with
  a real IRET frame, PIC EOI accounting (`out 0x20` / built-in `F000:E009`
  chain, auto-EOI fallback), BDA key/flag updates, and stack-balance checking.
  Added `[IRQ09]` `src=` origin tracing, `[IRQ]` counters
  (`kbd_from_tick`/`tick_polls`/`pic_eoi`/`eoi_auto`/`unbalanced`),
  `SIMEARTH_TICK_BUDGET`, new `int09_async` playtest (44 guest-hook events,
  12-14 delivered via `src=tick`, 0 misses/unbalanced), strengthened
  `keyboard_events`/`smoke_test` assertions; all 18 playtest scenarios pass.
- **Real interactive input QA and fixes:** `tools/real_window_smoke.py` drives
  real OS keyboard/mouse input on Win32 GDI and MSYS2 SDL2 windows through
  Save-with-typing, Quit-Discard, Load, resizing, zero-delay clicks and window
  close; `src/main.c` queues raw mouse button edge snapshots so fast
  press+release pairs are not collapsed, and SDL presentation recreates its
  streaming texture when video dimensions change.  The earlier header-menu
  freeze is fixed by pumping window messages from `recomp_enter` via
  `platform_ui_poll` (`tools/real_mouse_smoke.py`).
- **Save As, Snapshot and in-game controls playtests:** initially 15 scenarios (now 18 with keyboard/INT 09h async coverage).
  Save As writes complete 40,987-byte `alt.pla`; Snapshot writes real 4-plane
  EGA PCX output (one 1024x512 file or four 512x256 quadrants) for in-game and
  no-game flows; in-game controls cover all 17 left-panel/tool clicks while
  paused.  Promoted snapshot dispatch seeds (`266B4`, `266B6`, `26756`,
  `2E9F3`).
- **Error/config hardening and tests:** `tools/error_config_test.py` (64 cases)
  covers config syntax/letters, CLI errors, missing/truncated EXE/OVL/DAT/NDX/
  WIN, read-only game-dir save isolation and original-dir integrity.  Host now
  propagates guest DOS exit codes (invalid config/display returns 1), validates
  resources pre-boot, restricts writes/deletes to cwd basenames, and validates
  overlay section extents.
- **Display modes:** promoted genuine misses for Lores EGA, mono/Hercules and
  VGA mode 12 (`mode_test.py` now fails on unexpected misses; V/e and
  substituted M/m/H run with 0 misses; docs/VIDEO.md updated).
- **Audio audit:** documented Sound Mode letters (`I/N/A/B/C/T`), added port/
  register stubs and lifted timer ISRs (`23226`, `23388`, `234D0`); new
  `docs/AUDIO.md` and `tools/audio_test.py` (14 cases).  Only Mode I is
  synthesized; other modes boot cleanly but are silent.
- **Linux/WSLg validation:** proper X11/Wayland windowed runs and
  PulseAudio/dummy/ALSA-fallback audio checks; persistent audio backend
  reporting after clean window close (`audio.c`).
- **Accelerated interactive test clock:** added `SIMEARTH_TIME_SCALE` to
  advance the guest BIOS/INT 08 timer clock (wall-time scripted input stays
  unchanged) and updated `tools/real_window_smoke.py` to use 4x by default
  with 2x shorter settle sleeps; full real-window QA drops from ~42 s to
  ~23 s per Win32/SDL2 build and remains repeatable.
- **Parallel playtest runner:** `tools/playtest.py` now runs scenarios concurrently
  (and the 8 planet sub-runs inside `planets`) with `--jobs` (default
  `min(8, cpu_count//2)`, `--jobs 1` sequential); all 18 scenarios pass in
  ~56 s at `--jobs 8` on this host versus ~337 s sequential for the original
  15-scenario suite.
- **Release/CI verification and packaging:** added `scripts/verify_release.ps1`
  (user-supplied `--game-dir`/`SIMEARTH_DIR`, preflight, fresh lift to
  `work/release/lift_report.txt`, Release build, repo audit, headless smoke,
  optional `--full-tests`/`--desktop-tests`/`--package`/`--dry-run`) and
  `scripts/package_release.ps1` (source-only `git archive` zip with version
  alignment, clean-tree/forbidden-entry checks, `.sha256` and manifest; never
  overwrites unless `--force`; excludes game data, `src/recomp/gen/`, `work/`,
  build outputs and binaries).  Hardened `.github/workflows/repo-hygiene.yml`
  with Python/PowerShell syntax, game-free lift-table/video selftests, audit
  and packaging dry run; added manual self-hosted
  `.github/workflows/release-verify-selfhosted.yml` for full verification with
  runner-local game files; added `docs/RELEASE.md` (fresh clone, release
  checklist, versioning/tagging, artifact contents, hosted-CI limitation and
  limitations) and refreshed README/AGENTS/STATUS.
- **Docs/tests:** refreshed README/AGENTS/STATUS/TESTING/PLAYTEST/CONFORMANCE/
  ROADMAP, added `docs/AUDIO.md` and `tools/audio_test.py`/`error_config_test.py`/
  `real_window_smoke.py`; final lift 1,386 functions (1,088 resident + 298
  overlay), 19 chunks, 0 errors, 7 unresolved dynamic stubs.

## 0.2.2 - 2026-12-18

### Fixed

- **Interactive window froze on real mouse header clicks:** top menu/header
  buttons enter a guest modal loop that runs lifted code without software
  interrupts.  Headless scripted mouse input fed `platform_mouse()` directly
  and never exercised the Win32/SDL message queue, so real mouse events stopped
  being pumped and the window wedged.  `recomp_enter` now calls
  `platform_ui_poll(g_cpu)` before the mouse/keyboard polls so messages are
  drained during modal loops.  Added `tools/real_mouse_smoke.py`, which drives
  a real OS File-header drag and Continue click; passes on both Win32 GDI and
  MSYS2 SDL2 builds with the window responsive throughout.

## 0.2.1 ? 2026-12-18

### Fixed / added

- **Overlay switch tables:** fixed `tools/lift_simearth.py:jump_tables` to
  index overlay tables relative to the overlay code slice, accept partial
  range-guarded tables, and validate embedded-table arm targets by decoding
  at the target.  This lifts `ovl19`/`ovl21`/`ovl23` switch arms to internal
  `switch` cases and fixes stack-overflow crashes when selecting Aquarium,
  Stag Nation, Earth Cambrian/Modern, Mars, Venus or Daisyworld.
- **New lift seeds:** promoted the scenario initialization/switch/thunk
  targets (`2EC56`, `2EC6F`, `2EC87`, `2DBE0`..`2DBFA`, `023CE`, `0D989`/
  `0D98F`/`0D995`/`0D99B`); lift is now 1,366 functions (1,082 resident +
  284 overlay), 19 chunks, 0 errors, 10 unresolved dynamic stubs.
- **Playtest coverage:** added `planets` (all 8 built-in scenario planets
  start and close Help into a running simulation with 0 misses) and
  `game_modes` (Experimental checkbox and Average/Hard/Easy radios), bringing
  `tools/playtest.py` to 12 scenarios, all passing.

## 0.2.0 — 2026-12-18

### New / fixed

- **Text rendering:** implemented BIOS `INT 10h AH=11h AL=30h` font-info
  service and embedded IBM VGA 8x8/8x14/8x16 ROM glyphs; top menu/status,
  window titles, Help, dialogs and the Atmosphere Model diagram now render
  legibly and match DOSBox layout.
- **Menu/UI input:** press-drag-release menus, File -> New Planet / Load /
  Save / Quit, right-side Edit/Globe/Info, view icons and left controls work
  in the playtest flows; menu behavior and no-game disabled controls were
  calibrated against DOSBox 0.74-3.
- **Copy protection:** embedded the public Appendix C planetary fact table
  (Venus/Earth/Mars) and auto-fill the answer at the `fn_261CC` comparison so
  empty Continue proceeds on both pre-patched and unmodified `SIMEARTH.EXE`.
- **New Planet:** full flow (setup, difficulty, random/Aquarium/Mars/etc.
  choices, time-scale dialog, Dawn of Gaia intro, running simulation) works.
- **Save/load:** File -> Save Planet writes complete files in the process cwd
  (unbuffered DOS-style writes, handles closed on termination); File -> Load
  Planet enumerates `.PLA` files, opens and resumes the simulation.
- **DOS runtime:** added INT 21h `3Bh` chdir, `4Eh/4Fh` find-first/next with
  DTA records and wildcard matching, safe delete/write path handling (never
  modifies the original game directory).
- **Playtest:** 10 scripted scenarios now pass, including New Planet,
  save/load round-trip and clean File -> Quit exit 0.
- **Conformance:** entry slice `difftest16` now 146/146 agree after upstream
  fixes; DOSBox harness scenarios updated for Enter-to-close-Help and longer
  initial waits; all recomp logs have no issues after promoting `27180`.
- **Portability/audio:** Linux/WSL2 builds validated (SDL2 and headless
  no-SDL2); SDL2 non-Windows PC-speaker audio callback added; silent stub
  without SDL2.
- **Upstream pcrecomp:** computed-ret opt-in in `lift16` and `difftest16`
  `_CODE_SEG` fix landed locally with tests and consumed by the lift driver.
- **Docs/release:** refreshed README, AGENTS, STATUS, ROADMAP, TESTING,
  PLAYTEST, CONFORMANCE; added LICENSE (MIT), NOTICE and this changelog.

### Known limitations

- Real Linux desktop display/audio and macOS runtime validation not done
  (WSL2 headless + dummy SDL2 drivers only).
- Alternate display modes only have HAL smoke tests; Display Mode E / EGA
  mode 10h is the fully validated path.
- Audio covers Sound Mode I internal PC speaker only; AdLib/Sound Blaster/
  Covox modes are not implemented.
- Guest INT 09h keyboard ISR was polled via INT 16h/33h rather than dispatched
  asynchronously; INT 08h timer IRQ was dispatched (resolved in 0.3.0: both
  are dispatched as hardware IRQs at function entries and loop back-edges).
- Broader manual QA across all built-in scenario planets, Experimental mode,
  every tool and save-as/snapshot/edge cases remains.
- 10 unresolved dynamic far stubs remain in the dispatch table (not hit on
  tested paths).
