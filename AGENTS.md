# Lovelock — agent notes

## Goal

Statically recompile the DOS release of SimEarth (1990, Maxis) with the
pcrecomp toolchain and run the lifted 16-bit code natively.  The full plan is
in `docs/ROADMAP.md`.

## Paths on this machine

| What | Path |
|------|------|
| This project | `C:\Users\steph\Documents\GitHub\Lovelock` |
| Original game files | `C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth` |
| pcrecomp toolbox | `C:\Users\steph\Documents\pcrecomp` |
| Headless DOSBox reference (dosbox-automation 0.85.1) | `C:\Users\steph\Documents\tools\dosbox-automation\dosbox.exe` |
| Python with tools deps | `py -3.14` (capstone 5.0.7, unicorn 2.1.4) |
| MSYS2 gcc (optional tool builds) | `C:\msys64\ucrt64\bin\gcc.exe` |

The default `python` (3.15) does **not** have capstone/unicorn. Always run
pcrecomp tools with `py -3.14`.

## Rules

- Never commit the original game files (`SIMEARTH.EXE`, `*.OVL`, `*.DAT`,
  `*.NDX`, `*.WIN`, `*.CFG`, etc.) or anything copied from them. Derived
  analysis like `analysis/lift_report.txt`, `analysis/symbols.toml` and
  `analysis/report.txt` is fine.
- Generated lifted C goes in `src/recomp/gen/` (`recomp_*` gitignored; do not
  track even an empty placeholder under `gen/` — `audit_repo.py` flags it)
  and is regenerated with `tools/lift_simearth.py`.
- pcrecomp is a separate checkout at `C:\Users\steph\Documents\pcrecomp`; do
  not modify it to work around a SimEarth issue unless the same change is worth
  upstreaming there (with a test). Project-specific 16-bit runtime changes go
  in `src/recomp/`.
- `work/` is gitignored for run logs, snapshots, dumps and dispatch misses.
- Commit early and often.
- **PR CI gate for agents:** after opening or updating a pull request, wait for
  all required CI checks to finish before calling the work done or merging.
  Do not push speculative fixes while a run is still in progress; wait for the
  current run to complete, then diagnose any red check immediately. If a check
  fails, push a corrective commit to the PR branch and repeat until all checks
  pass. If a check is unavailable or infrastructure-only, report that
  explicitly rather than silently ignoring it.
- **Headless tests only for agents.** Never run tests that open a visible
  window or drive the user's desktop/keyboard/mouse from an agent session
  (`real_window_smoke.py`, `real_mouse_smoke.py`, `host_options_test.py
  --window`, `mode_window_smoke.py`, `linux_window_smoke.py`).  DOSBox tests
  must also be headless: use `conformance.py` with dosbox-automation (SDL dummy
  video/audio drivers + loopback REST API; never launch a GUI DOSBox window).
  If no headless path exists for a requested check, skip/report it instead of
  launching a GUI.  Headless tests (`smoke_test.py`, `playtest.py`,
  `host_options_test.py` without `--window`, selftests, `check_*` scripts and
  headless `conformance.py`) remain allowed.

## Build / run / test

```powershell
# Headless checks/tests (agent-safe):
py -3.14 tools/lift_simearth.py
py -3.14 tools\check_symbols.py
py -3.14 tools\check_symbols.py --selftest
py -3.14 tools\check_docs.py
py -3.14 tools\host_text_catalog.py
py -3.14 tools\check_hook_names.py
py -3.14 tools\crash_triage.py --selftest
py -3.14 tools\debug_run.py --selftest
py -3.14 tools\inspect_miss.py --selftest
py -3.14 scripts\get_sdl_windows.py          # once: pinned SDL2 for MSVC builds
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release
py -3.14 tools\smoke_test.py
py -3.14 tools\crash_report_test.py
py -3.14 tools\host_options_test.py
py -3.14 tools\screenshot_test.py
py -3.14 tools\enhancements_test.py
py -3.14 tools\playtest.py
py -3.14 tools\run_video_selftest.py
py -3.14 tools\run_runtime_selftest.py
py -3.14 tools\mode_test.py
py -3.14 tools\error_config_test.py
py -3.14 tools\save_backup_test.py
py -3.14 tools\save_bundle_test.py
py -3.14 tools\save_atomic_test.py
py -3.14 tools\file_dialog_test.py
py -3.14 tools\first_run_test.py
py -3.14 tools\arch_fixture_test.py
py -3.14 tools\builder_test.py --stage work\release_builder\Lovelock-v0.7.0-Windows-x64 --game-dir "<SimEarth dir>"
py -3.14 tools\builder_gui_test.py --exe work\release_builder\Lovelock-v0.7.0-Windows-x64\Lovelock.exe --game-dir "<SimEarth dir>"
py -3.14 tools\conformance.py run --scenario all --check
.\build\Lovelock.exe --game-dir "C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth"

# MANUAL/INTERACTIVE desktop tests — NOT for agent runs (hijack the desktop);
# DOSBox conformance now runs headlessly via tools\conformance.py (see above)
#   py -3.14 tools\host_options_test.py --window
#   py -3.14 tools\real_window_smoke.py
#   py -3.14 tools\real_mouse_smoke.py
#   py -3.14 tools\mode_window_smoke.py
#   python3 tools/linux_window_smoke.py --exe build/wsl-sdl/Lovelock ...
```

`conformance.py` uses headless `dosbox-automation` (default
`C:\Users\steph\Documents\tools\dosbox-automation\dosbox.exe`, override
`SIMEARTH_DOSBOX_AUTOMATION`/`SIMEARTH_DOSBOX`): SDL dummy video/audio drivers
plus its loopback HTTP REST API for key/mouse sequences and native-frame PNG
capture, so it opens no window.  Session game copies/configs live under
`work/conformance_tmp` because dosbox-automation refuses directory mounts under
system temp paths.  Its 98% static-chrome gate allows a +/-1 scanline text
baseline difference between DOSBox Staging and DOSBox 0.74-3/recomp
(scanline-aligned results 99.85-99.95%, raw exact 97.59-98.33%).
`real_window_smoke.py` also needs an
interactive Windows desktop (skips with exit 2 otherwise); it drives real OS
keyboard/mouse input on both Win32 GDI and SDL2 builds through New Planet,
Save/Load/Quit, resizing and window close, ~23 s per build with default
`--time-scale 4` (guest timer 4x, settle sleeps 2x shorter; ~42 s at
`--time-scale 1`).  `playtest.py` is
headless and runs scenarios in parallel (`--jobs`, default 4).  It and the other
suites that boot the game use a virtual clock, so waits cost no time;
`--real-time` turns that off (`docs/TESTING.md`, "Virtual clock").
`--only name1,name2 --verbose` runs a subset.  `uncapped_long_run` runs only with
`--all` (release checks) or by name: run it after changing guest stack handling,
simulation overrides, pacing or the lifter.

CMake also works: `cmake -S . -B build/cmake` then
`cmake --build build/cmake --config Release -- /m` (MSVC VS18 generator).
Windows builds use SDL2 and stop if it is missing.  For the Win32 GDI window (no
gamepads) use `scripts\build.ps1 -Gdi` or `-DSIMEARTH_USE_SDL2=OFF`; keep both
compiling.  Build with MSYS2 gcc + Ninja:
`cmake -S . -B build/sdl -G Ninja -DCMAKE_C_COMPILER=C:/msys64/ucrt64/bin/gcc.exe -DCMAKE_PREFIX_PATH=C:/msys64/ucrt64 -DCMAKE_BUILD_TYPE=Release && cmake --build build/sdl`
with `C:\msys64\ucrt64\bin` on PATH at run time; smoke with
`py -3.14 tools\smoke_test.py --exe build\sdl\Lovelock.exe`.
Linux/WSL2 (Ubuntu 24.04, gcc 13 + Ninja + SDL2 dev):
`cmake -S . -B build/wsl-sdl -G Ninja -DCMAKE_BUILD_TYPE=Release -DSIMEARTH_USE_SDL2=ON && cmake --build build/wsl-sdl -j 24`,
then `python3 tools/smoke_test.py --exe build/wsl-sdl/Lovelock --game-dir /mnt/c/Users/steph/Documents/emulators/emulators/DOS/roms/SimEarth`.
Use `-DSIMEARTH_USE_SDL2=OFF` (`build/wsl-nosdl`) for the headless build with
the silent audio stub.  `tools/linux_window_smoke.py` (Linux/WSLg only; needs
an SDL2 build, WSLg X11 via `SDL_VIDEODRIVER=x11`, and `pulseaudio-utils`
(`parec`) for the `audio` scenario / `--capture-audio`)
drives the full XSendEvent keyboard + XTEST mouse flow (splash/Help ->
File -> New Planet -> copy-protection Continue -> setup -> simulation ->
File -> Quit/Discard exit 0) and `WM_DELETE_WINDOW` close during the
copy-protection modal, saves PNG captures/logs/audio under
`work/linux_smoke/<scenario>/`, and measures captured PC-speaker PCM
(peak/RMS/active duration/estimated tone clusters).  It now has 8 scenarios
(`flow,modal_close,audio,host,save,load,resize,qol`): `host` exercises Linux
CLI/prefs/env/keymap/enhancement precedence headlessly; `save`/`load`/`resize`
cover typed Save to a complete 40,987-byte `test.pla` in cwd, Load resume, and
XResizeWindow coordinate mapping/zero-delay clicks; `qol` covers real X11
`--prefs` scale=1 + F12, `--keymap` remap + synthetic FocusOut key/mouse
release, `--enhance mute-focus` (`saved=0/1`) and `guest-trace`.  F11/Alt+Enter
and `--fullscreen` are not validated on WSLg X11: SDL desktop fullscreen drops
the rootless Xwayland connection (reset the display with `wsl --shutdown`);
fullscreen stays covered by Windows `host_options_test.py --window`.

`scripts/build.ps1` removes the old exe before linking and fails on nonzero
`cl` exit (do not revert that: a locked exe produces `LNK1104` while an old
executable still exists).  `Release` uses `/O2`, default `/Od`.

Release verification/packaging (details and checklist in `docs/RELEASE.md`):

```powershell
powershell -ExecutionPolicy Bypass -File scripts\verify_release.ps1 --game-dir "<SimEarth dir>"
powershell -ExecutionPolicy Bypass -File scripts\verify_release.ps1 --game-dir "<SimEarth dir>" --full-tests
powershell -ExecutionPolicy Bypass -File scripts\package_release.ps1 --dry-run
powershell -ExecutionPolicy Bypass -File scripts\package_release.ps1
```

`verify_release.ps1` accepts `--game-dir`/`SIMEARTH_DIR`, lifts to
`work/release/lift_report.txt` (leaves tracked `analysis/lift_report.txt`
untouched), runs `tools/check_symbols.py` against the generated lift (skipped
with a clear message when `--exe`/`--skip-lift` has no generated metadata),
runs `tools/check_docs.py`, builds Release, audits, smoke-tests, and optionally
runs full headless tests (save-format selftest, lift tables, video/runtime
selftests, enhancements, host options headless, save backup, audio, mode,
error/config, playtest, 5-scenario headless conformance `--check`
with the 98% scanline-aligned static-chrome gate), optional desktop tests
(real-window smokes) and packaging; logs go to `work/release/logs/`.  `package_release.ps1`
creates a source-only zip + `.sha256` + manifest in `out/release` from a
committed ref (validates CMake/CHANGELOG version alignment, refuses dirty
tracked tree and forbidden entries, never overwrites without `--force`).
`scripts/package_builder.py` builds the RecompLauncher-ready Windows zip and
Linux tarball/AppImage from pinned Python/Zig/SDL2 tools plus the project
bootstrap (`src/setup/lovelock_setup.c`) and runtime/lift sources, with no
lifted code or game files.  It prunes Python to the lifter stdlib closure,
keeps only the target's Zig headers/libs and builds stripped bootstraps
(issue #6; sizes and Rust/Zig/compiler decision in `docs/SIZE.md`);
`tools/builder_test.py` verifies a staged release against a lowercase SimEarth
dump (accepted and normalized to uppercase on copy), keeps-copy rebuild,
`wrong-input`, already-built, post-build scratch cleanup and headless play;
`tools/check_recomplauncher.py` validates `recomplauncher.json` against the
RecompLauncher schema.  Hosted CI (`repo-hygiene.yml`) runs game-free
syntax/lift-table/video/runtime selftests, bootstrap C compile, manifest
schema check, `check_symbols.py --selftest`, `save_format.py --selftest`,
`check_docs.py` (+ `--selftest`), audit and package dry run; full
verification with game files is local or manual self-hosted workflow
`release-verify-selfhosted.yml`.  Current CMake/CHANGELOG version is 0.7.0;
the official release is on `nicholasgower/Lovelock`.

## What to read

Current state, open items and all live counts are in `docs/STATUS.md`.  Do not
add status history or counts here; put details in the topic doc.

| Working on | Read |
|---|---|
| Any new feature | `docs/ADDING_FEATURES.md` |
| Finding a guest function or global | `docs/MODULES.md`, `analysis/semantic_symbols.toml` |
| Calling, overriding or reading guest code and memory | `docs/GUEST_ABI.md` |
| Windows, objects, events and menu commands | `docs/GUEST_UI.md` |
| Text drawing, fonts, measuring and translation | `docs/GUEST_TEXT.md` |
| Simulation step, climate, life, civilization | `docs/SIMULATION.md` |
| Speed menu and pacing | `docs/MENU_SPEED.md` |
| Input, interrupts, timers | `docs/IRQ.md` |
| Opt-in features and hooks | `docs/ENHANCEMENTS.md` |
| Assists (fewer disasters, free energy) | `docs/ASSISTS.md` |
| CLI, prefs, window, file dialogs | `docs/QOL.md` |
| Undo of land edits, the Edit tools | `docs/MAP_UNDO.md` |
| Host settings table, F9 overlay and restart | `docs/OVERLAY.md` |
| Gamepads | `docs/GAMEPAD.md` |
| Reading pages and messages aloud | `docs/SPEECH.md` |
| Text of host pages, languages | `docs/LOCALIZATION.md` |
| Extension packs | `docs/EXTENSION_PACKS.md` |
| Sticky keys, held buttons, key repeat, double-click time, ready-made profiles | `docs/ACCESSIBILITY.md` |
| Audio / video | `docs/AUDIO.md` / `docs/VIDEO.md` |
| Saves and snapshots | `docs/SAVE_FORMAT.md` |
| Saved planets page, listing and removing saves | `docs/SAVE_MANAGER.md` |
| Autosaves, listing and cleaning up autosaves and backups | `docs/AUTOSAVE.md` |
| Offering copies after a crash, session logs | `docs/RECOVERY.md` |
| Opening planets from outside, recent planets | `docs/OPEN_FILES.md` |
| Import and export of saves | `docs/SAVE_BUNDLES.md` |
| CPU use, benchmarks, hot code | `docs/PERFORMANCE.md` |
| Crashes, dispatch misses, stack problems | `docs/DEBUGGING.md`, `docs/CRASH.md` |
| Lift driver, overlays, binary layout | `docs/LIFT.md`, `docs/ANATOMY.md` |
| Tests, playtests, DOSBox comparison | `docs/TESTING.md`, `docs/PLAYTEST.md`, `docs/CONFORMANCE.md` |
| Builder, packaging, payload size | `docs/BUILDER.md`, `docs/RELEASE.md`, `docs/SIZE.md` |
| Wii U | `docs/WIIU.md` |
| Plan and history | `docs/ROADMAP.md`, `CHANGELOG.md`, `docs/RECON.md` |

## Runtime contracts to preserve

- Guest file writes and deletes stay in the cwd (the data folder), except planets.
  Those go to the Save folder setting (`save_dir`) or a folder picked in the file
  window, either of which may be a synced one (`docs/CLOUD_SAVES.md`).  Get it from
  `save_dir_path(SAVE_DIR_PLAYER)`; never create it or fall back to another folder.
  Backups, autosaves, quick-saves, logs and `work/` stay out of it.
  Never touch the game directory.
- With no options set, behavior and saves stay authentic.  Enhancements are off
  by default and leave no output or state when off.
- Guest code runs on one thread.  Interrupts and input are delivered at function
  entries, loop back-edges and blocking waits, so every guest loop must keep
  reaching `runtime_service_polls`, or real windows freeze.
- The guest stack is only about 4.8 KB (limit `DS:B652`).  The `[STACK]` line at
  exit reports headroom.
- A guest-function override must pop the return address itself.
- The game closes a save only after the player dismisses `Saved correctly`, so
  the host must finish the save on its last write, not on close.
- Host settings live in the host prefs file, never in `SIMEARTH.CFG`.
  Precedence is CLI > environment > prefs > default.

## Lift driver gotchas (important)

- `decode16.WRAP_NEAR_TARGETS = False` is required for flat function slices;
  do not re-add manual 64K wrap correction for near branches.
- Near `ret` can be `push continuation; ...; ret` (e.g. `fn_29976` pushes
  `0x9D`, returning to `2991:009D` = linear `0x299AD`).  The driver passes
  `computed_ret=True` to pcrecomp's `Lifter`, which pops and dispatches
  non-sentinel returned IPs in the function's code segment; `0x299AD` is a
  forced entry.  (This is upstream in pcrecomp now; do not re-add a local
  post-pass.)
- Overlay switch jump tables: `jump_tables` receives `data_base=ovl["base_linear"]`
  and validates arms by decoding at the target, because embedded table bytes
  break the single linear decode for targets after the table; do not regress
  this to raw `data[cs*16+disp]` indexing or strict compare-bound checks.
- Resident/overlay function extents must NOT be clipped to the next
  far-call segment base (`seg_end_of`); far segments overlap linear image
  ranges.  Cap resident at `OVL_BASE_LINEAR` (`0x2AD20`) and overlays at
  `end_lin`; use `flow_end` for terminates/reach.
- `recomp_dispatch` treats `off == 0xFFFF` as the generated-call sentinel:
  `fn_2474E` pops its own far return address and `jmp far`s through it.
- Overlay thunks are at `0x2AA14..0x2AD16` (78) and descriptor table at
  `29D9:089E`/`08A2` (29 active overlay sections); host resolves descriptor
  names by basename under `SIMEARTH_DIR` because the game may prefix `C:\`.
- Dispatch miss loop: run under trace, inspect `work/dispatch_misses.txt`
  (`<ovl_idx_or_-1> <linear>`), remove bogus zero/data/sentinel entries, run
  `tools/lift_simearth.py` (reads tracked `analysis/lift_misses.txt` plus
  local `work/dispatch_misses.txt`; logs promotions in
  `analysis/lift_report.txt`), rebuild, repeat until `0 missed this run`.
  Add permanent boot seeds to `analysis/lift_misses.txt`.
  Do not promote `0x3443F`/`0x0FF8A`/`0x000E0`-style bad targets.

## Key facts

- `SIMEARTH.EXE`: 406,346 bytes, MZ, header 0x5200, 5,115 relocations,
  entry `29D9:035F` (linear `0x2A0EF`), initial `SS:SP=5E8D:1400`, DGROUP
  `0x5169`, load segment 0 (relocations add 0).
- Overlays are code: `GR.OVL`/`GLOBE.OVL`/`MAP.OVL`/`SIM.OVL`, descriptor
  table in `29D9`, loaded at fixed base segments (`2AD2`, `2C6A`, `2D49`,
  `2D9C`/`2E55`/`2F5D`).
- `SIMEARTH.CFG`: `Display Mode: E` = EGA 640x350 16-colour planar mode 10h;
  `Sound Mode: I` internal PC speaker, `A/B` AdLib/SB OPL2, `C` Covox AY PSG
  and `T` Tandy SN76489 are synthesized by `audio.c` (winmm on Windows, SDL2
  on other platforms when compiled in; silent stub otherwise); `N` silent.
- Copy protection: `fn_1676C` builds a random Appendix C question and compares
  at `2444:1D8C` (`fn_261CC`); `copyprotect_autofill` intercepts that call from
  `recomp_enter` and fills the answer from the public value table.  The
  supplied `SIMEARTH.EXE` already has the branch at linear `0xBF08` patched
  from `75 0e` (jnz) to `eb 0e` (jmp); the auto-answer was verified against a
  temporary copy with `75 0e` restored.
- Save files: Save Planet writes a 128-byte header (chunk 0) plus 99 body
  table chunks (one zero-length, record 32) totaling 40,987 bytes through
  `INT 21h` create/write, shows `Saved correctly`, then closes.
  `src/recomp/host/save_txn.c` sends those writes to a temp file and replaces the
  old save on the final write, before that modal.  Saved files resolve in the
  process cwd, never the game dir.
  Layout and PCX snapshot rules are in `docs/SAVE_FORMAT.md`; validate/inspect
  with `py -3.14 tools/save_format.py <file.pla> [--exe SIMEARTH.EXE]` or
  `--pcx`/`--selftest` (read-only).
- Video HAL features actually used on path: GC write modes 0/1/2, map mask,
  set/reset (`GC0/GC1`), rotate/logic ops (`GC3`), read plane, bit mask
  (`GC8`), latches on reads, CRTC start/offset, attribute palette, BMP dump.
- Mouse: game installs INT 33h AX=0Ch handler `1692:0483` mask `0x7F`; runtime
  polls scripted mouse from `recomp_enter` and dispatches the far handler.
- Interactive input message pump (important): headless `SIMEARTH_MOUSE_SCRIPT`
  feeds `platform_mouse()` directly and never exercises the Win32/SDL message
  queue.  Top menu/header buttons enter a guest modal tracking loop that runs
  lifted code without INT 16h/33h; `platform_ui_poll` must be called from
  `recomp_enter` (before `mouse_poll_callbacks`) or real mouse clicks wedge the
  window.  `tools/real_mouse_smoke.py` catches this on both Win32 and SDL2
  builds (interactive desktop required).
