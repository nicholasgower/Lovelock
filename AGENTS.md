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
py -3.14 tools\crash_triage.py --selftest
py -3.14 tools\debug_run.py --selftest
py -3.14 tools\inspect_miss.py --selftest
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release
py -3.14 tools\smoke_test.py
py -3.14 tools\crash_report_test.py
py -3.14 tools\host_options_test.py
py -3.14 tools\enhancements_test.py
py -3.14 tools\playtest.py
py -3.14 tools\run_video_selftest.py
py -3.14 tools\run_runtime_selftest.py
py -3.14 tools\mode_test.py
py -3.14 tools\error_config_test.py
py -3.14 tools\save_backup_test.py
py -3.14 tools\file_dialog_test.py
py -3.14 tools\builder_test.py --stage work\release_builder\Lovelock-v0.5.0-Windows-x64 --game-dir "<SimEarth dir>"
py -3.14 tools\builder_gui_test.py --exe work\release_builder\Lovelock-v0.5.0-Windows-x64\Lovelock.exe --game-dir "<SimEarth dir>"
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
headless and runs scenarios in parallel by default (`--jobs`, default
`min(8, cpu_count//2)` = 8 here; `--jobs 1` is sequential).  All 38 scenarios
pass in ~100 s with 8 workers on this 16-core/24-thread host (337 s sequential
for the original 15); `--only name1,name2 --verbose` runs a subset.

CMake also works: `cmake -S . -B build/cmake` then
`cmake --build build/cmake --config Release -- /m` (MSVC VS18 generator,
Win32 GDI window).  SDL2 build with MSYS2 gcc + Ninja:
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
error/config, 38-scenario playtest, 5-scenario headless conformance `--check`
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
`release-verify-selfhosted.yml`.  Current CMake/CHANGELOG version is 0.5.0;
the official release is on `nicholasgower/Lovelock`.

## Current state

- **Lovelock 0.5.0 / RecompLauncher:** project and executable renamed from
  SimEarthRecomp to Lovelock (`build/Lovelock.exe` on Windows, `build/Lovelock`
  elsewhere; game identifiers such as `SIMEARTH.EXE`/`SIMEARTH_DIR` unchanged).
  The shipped bootstrap `Lovelock` (no lifted code) implements `--prepare`
  (case-insensitive game-file validation, canonical-uppercase copy under
  `{data}/build/game`, bundled Python lifter + Zig compile to
  `{data}/build/Lovelock(.exe)`, atomic `ready.json`, `progress 1 Already
  built` on matching reruns, kept-copy rebuild without `--game`) and `--play`
  (launches built program, forwards options/exit code).  Built runtime supports
  `--data-dir`/`RECOMPLAUNCHER_DATA` (cwd/prefs/work/logs confined to data),
  `scale = auto`, run logs, and case-insensitive game-directory file lookup for
  lowercase DOS dumps.  `recomplauncher.json` supplies Easy Setup/settings/
  saves/folders/actions and is copied into every release archive
  (`Lovelock-v0.5.0-{Windows-x64.zip,Linux-x64.tar.gz,Linux-x64.AppImage}`)
  plus source zip; Linux archives include a static musl SDL2 bundle.  Release
  payloads are trimmed to the lifter Python stdlib closure and the two target
  Zig header/libc sets, bootstrap/player builds use `-s`, and `--prepare`
  removes build-only `src/.cache/tmp/lift_report` and PDB scratch after
  `ready.json` (Windows zip 117->75.7 MB, Linux tar.gz 139->75.2 MB, AppImage
  107->68.7 MB, post-build data dir 246->11.2 MB; decision report in
  `docs/SIZE.md`).  README carries the RecompLauncher badge.  Verified Windows
  stage and Linux tarball/AppImage with lowercase dump on ext4 via
  `tools/builder_test.py` (35 checks each; Windows stage, tarball, unpacked
  AppImage; includes cleanup assertions).
- **Graphical builder menu (`docs/BUILDER.md`):** the shipped `Lovelock`
  bootstrap opens a 640x400 pixel-style window when started with no arguments
  outside a terminal (`--gui` forces it); Windows is a GUI-subsystem exe
  (`-Wl,--subsystem,windows`, no console flash; parent console/pipes attached
  for CLI) using Win32 GDI + `SHBrowseForFolderW`; Linux links the bundled
  static SDL2 and uses zenity/kdialog pickers (path fields stay editable).
  The UI has SimEarth/data folder fields, live 10-file checklist, progress
  bar, scrolling log pane, **Build Lovelock**, **Play Lovelock** (hides menu
  while the game runs, restores it on exit; enabled immediately on later
  launches) and **Quit**.  Defaults: `%LOCALAPPDATA%\Lovelock` /
  `~/.local/share/Lovelock`; folders persisted in `%APPDATA%\Lovelock\builder.ini`
  / `~/.config/Lovelock/builder.ini`; worker threads call the existing
  `prepare()`/`play` path with hooked output (`logs/setup.log` still written)
  and restore prepare env vars afterwards.  Test-only
  `LOVELOCK_BUILDER_UI_SCRIPT` drives clicks/text/keys/pick/dump-state/snap;
  `tools/builder_gui_test.py` passes 35 game-free checks on Windows / 37 on
  Linux + full staged build/Play (57 Windows / 59 Linux WSL2 checks); hosted CI installs
  `libsdl2-dev`, compiles the Linux bootstrap and runs the game-free checks.
  Linux payload staging now also copies nested `src/recomp/platform/`
  (`font8x8.h`) needed by the SDL2 crash window.
- Lifts resident + overlay code: 1,565 functions (1,254 resident + 311
  overlay) across 21 chunks, 0 lift errors, 78 overlay thunks overridden, 3
  unresolved dynamic far stubs (never hit on tested paths), all observed
  dispatch misses promoted via the tracked `analysis/lift_misses.txt`
  (including Sound Mode C/T ISRs `23388`/`234D0`, Save As helper `26212`,
  Globe closure/tail seeds `2812B`/`27DA7`/`0E086`, `0524C` scenario/setup UI
  reset reached via the old `far_048D_097C` dynamic stub, simulation tick
  helper `03F10`, disaster-palette helper `238F4` and the Globe scroll
  fallthrough `2C8A0` (`ovl05_2C8A0`).
- Semantic catalog/save-chunk classification: `analysis/semantic_symbols.toml`
  curates 114 functions (70 resident + 44 overlay) + 79 data/global entries +
  22 host hook points across 11 modules (193 emitted symbols). `.pla` chunks
  63..83 mirrors, sea-level derivation (38/31/27/39/40), history buffer (98/99
  + DGROUP:1D34), scenario clock/ID/random flag/OMEGA energy (90..96),
  history-series counters (51..57), event tables/counters/flags (20..22, 36/37,
  49/50, 58..62, 84..89) and last-edit coordinates (41..46) are classified
  with explicit open fields (see `docs/SAVE_FORMAT.md`, `docs/GUEST_ABI.md`,
  `docs/MODULES.md`).  `tools/save_format.py` checks param-mirror transforms,
  sea-level formula, displayed-threshold copy and range contracts;
  `tools/save_format.py --selftest` = 100 table records/40,987 bytes OK;
  `tools/check_symbols.py` validates 193 emitted symbols, 225 save-contract
  checks, 204 docs reference checks and `--selftest` 24/24 drift cases.
- Error/config hardening: pre-boot validation rejects missing/truncated
  `*.OVL` and `SHARED`/`HCEGAIA` `.DAT`/`.NDX` with clear errors and exit 1;
  guest DOS exit codes propagate to host status; writes/deletes stay
  cwd-only; `tools/error_config_test.py` covers config/resource/read-only-save
  edge cases (details in `docs/TESTING.md`).  Sound Modes A/B/C/T have
  lightweight OPL2/AY/SN76489 synthesis (approximate fidelity, see
  `docs/AUDIO.md`); Mode I PC speaker and Mode N silent work as before.
- Boots through lifted MSC CRT startup, overlay manager/thunks, config and
  resource loading, EGA mode 10h planar video, keyboard/mouse callbacks,
  animated title/splash, Help, menus, and into the main map/planet interface.
- Text rendering uses BIOS `INT 10h AH=11h AL=30h` font info with embedded
  IBM VGA 8x8/8x14/8x16 glyphs (`src/recomp/bios_font.h`); UI text matches
  DOSBox layout.
- Implemented end-to-end UI flows: click-to-open/sticky and press-drag-release
  menus, New Planet setup
  (copy protection auto-answer, difficulty/planet, time-scale, Dawn of Gaia
  intro, running simulation), Save Planet (complete 40,987-byte `test.pla` in
  cwd), Load Planet (enumerates/opens and resumes), clean File -> Quit exit 0.
- Copy protection: `runtime16.c` has the public Appendix C planetary fact
  table for Venus/Earth/Mars and fills the guest answer buffer when the lifted
  `fn_1676C -> fn_261CC` comparison runs; empty Continue works on both patched
  and unmodified EXE copies.  Hook currently lives in `recomp_enter`
  (built with `RECOMP_TRACE`, which all official builds define).
- DOS file I/O: safe cwd-only writes/deletes (never touch original game dir),
  unbuffered file writes and close-all-on-termination so DOS-style saves keep
  their tail bytes, INT 21h 3Bh/4Eh/4Fh chdir/find-first/find-next.
- Guest interrupts / keyboard: virtual IVT/BDA (`0000..04FF`) with built-in
  old BIOS vectors `F000:E0xx`; hardware IRQs invoked with real FLAGS/CS/IP
  frames and caller CPU-state save/restore.  Guest INT 09h hook `1692:071A`
  (hotkey table + chain to built-in `F000:E009` BDA insertion) runs on key
  events from `recomp_enter`, blocking waits and `recomp_tick` loop back-edge
  polling (`RECOMP_IRQ` defined; default budget 8192; `SIMEARTH_TICK_BUDGET`
  test override).  `runtime_service_polls` pumps `platform_ui_poll` too, and
  guards against nested polling inside IRQ handlers.  Master PIC EOI is
  counted (`out 0x20`/OCW2 or built-in old vector, auto-EOI fallback reported
  as `eoi_auto`), and `irq_invoke` checks stack balance (`unbalanced`).  Trace
  `[IRQ09] ... src=enter|tick|block|wait|int16|dos`; summary `[IRQ]` reports
  `kbd_from_tick`/`tick_polls`/`pic_eoi`/`eoi_auto`/`unbalanced`.  Playtests
  `keyboard_events` + `int09_async` cover 20/44 guest-hook events, loop-tick
  delivery, BDA accounting and 0 misses; `tools/smoke_test.py` checks the
  guest hook line and EOI/stack consistency.
- **Resizable virtual EGA workspace (`docs/QOL.md`, `docs/VIDEO.md`):**
  interactive windows open at the DOS-scale size (default 1280x700 for mode E);
  narrowing/stretching larger keeps the DOS UI/header-button size and expands
  the guest virtual canvas instead of zooming: cyan header spans the full width,
  gray workspace grows right/bottom, and windows keep their pixel positions.
  Guest geometry globals `DS:7FAA` width, `7FAC` height, `7FAE` stride and line
  table at `7FF4+2*y` (height <=650, plane `stride*height <=65536`, width
  multiple of 8, stride <=255) are applied after INT 10h mode set and on live
  resize via `runtime_apply_virtual_resolution()`; `video_set_custom_size()`
  migrates the planar framebuffer in place and relocates the GR.OVL font/UI
  cache (`ovl00_2C1D7`/`ovl00_2B3C1`/`ovl25_2F000`) across plane offset
  `0xA000`/`+0x10000`.  The lifter rewrites the MAP/GLOBE blitters' 80-byte row
  constants to `recomp_row_bytes()` and all 74 line-table reads to
  `recomp_row_start()` (exact counts, lift fails on drift); never write more
  than 480 line-table entries, fill patterns follow it.  The guest caches
  size-derived state, so a resize refreshes the clip rect `9C6A..9C70`,
  the INT 33h range and click region `FF00` (list at `DS:9686`) at once and `canvas_repaint_poll()` rebuilds window regions,
  the globe list and the desktop at the next idle `fn_04CA4` entry.
  `dialog_center_poll()` centers screen-anchored dialogs on open (template
  restored on close); resizes wait until such a dialog closes.  `ui_geometry.h` picks virtual size/base scale with
  EGA-limit scale promotion; `mouse_map_coords()` normalizes INT33 against
  active video size.  Headless runs stay native 640x350; test hooks
  `SIMEARTH_VIRTUAL_RES=WxH`/`SIMEARTH_VIRTUAL_SCRIPT="ms:WxH;..."` and the
  headless `virtual_resize`/`virtual_workspace` playtests (38 scenarios) cover
  grow/shrink/re-grow, post-resize menu text and using the expanded area; geometry/video/runtime selftests now 205 video +
  914 runtime checks.
- Scripted input: `SIMEARTH_KEYS` (`1c0d` etc), `SIMEARTH_KEY_PERIOD`,
  `SIMEARTH_KEY_SCRIPT="ms:key;..."`, `SIMEARTH_MOUSE_SCRIPT="ms:x:y:buttons;..."`,
  `SIMEARTH_SNAP_SCRIPT="ms:name;..."`, `SIMEARTH_SNAP_MS`,
  `SIMEARTH_TICK_BUDGET` (loop-poll budget override, default 8192),
  `SIMEARTH_WATCHDOG`, `SIMEARTH_TRACE`, `SIMEARTH_MEMDUMP`.
- **Ultra Fast speed option:** the host runtime adds `Ultra Fast` at the top
  of the loaded guest Speed submenu so speed options always display
  fastest-first (Ultra Fast, Fast, Moderate, Slow, Pause; original
  Fast..Absolute commands shifted by one and translated back, Ultra runs the
  original separator no-op arm), keeps its check mark in sync, and sets speed
  code 4 with main-loop delay pacing at 1.5 game-timer ticks per step
  (alternating 1/2-tick gaps) vs Fast's 3 ticks (twice Fast), without changing
  guest audio/input timing.  Detailed reverse-engineering notes are in
  `docs/MENU_SPEED.md` (summary in `docs/MODULES.md`); `menu_titles` asserts
  the rendered top-to-bottom Speed row order and `speed_dates` verifies ~2x
  title-clock delta.
- **Uncapped long-run stack-overflow fix (issue #1):** at ~5 billion simulated
  years the periodic SIM.OVL cell-chain scan `ovl27_2F5D0 -> ovl27_2FA98 ->
  recursive ovl27_2FE6E` exceeded the ~4.8 KB guest stack (`DS:B652=0xD340`)
  and aborted with CRT R6000/DOS 255.  `runtime16.c` `stack_safe_fe6e_enter()`
  now intercepts `ovl27_2FE6E` at `recomp_enter` (exact synthetic-call shape)
  and executes the same entry traversal and post-order chunk-1 elevation merge
  iteratively with a fixed 8192-frame host array, leaving generated C and
  caller stack semantics unchanged; `runtime_report` adds
  `[STACK] main_ss_min_sp=... limit=... headroom=...`.  Playtest
  `uncapped_long_run` runs 90 s past 5B years and asserts no R6000/R6001,
  headroom >= 256 (observed 3501), 0 misses and clean watchdog exit; pre-fix
  it fails at ~40-47 s with negative headroom (`SP` below `D340`).
- Host-only QOL (`docs/QOL.md`, `tools/host_options_test.py`): separate
  generated-on-first-run host prefs file (`SIMEARTH_PREFS`/`--prefs`, never
  `SIMEARTH.CFG` or game dir; missing resolved file gets a default commented
  template, existing file untouched), `--help`/`--version`, `--scale 1|2|3|fit`,
  `--fullscreen`/`--windowed`, Alt+Enter/F11 fullscreen, F12
  `work/screenshot_NNN.bmp`, focus-loss key/mouse release, and forwarding of
  `--volume`/`--mute`/`--save-backups` to `SIMEARTH_VOLUME`/`SIMEARTH_MUTE`/
  `SIMEARTH_SAVE_BACKUPS` before runtime/audio init.  Real Win32/SDL2 window
  input is layout-aware (physical scan + Unicode->CP437 text, deferred Alt)
  with optional `--keymap`/`SIMEARTH_KEYMAP`/prefs host key remapping.  Default
  behavior remains the authentic 2x/1x windowed path.
- **In-game settings overlay / hard restart (issue #4, `docs/OVERLAY.md`):**
  host-owned `src/recomp/host_ui.c/.h` draws a dependency-free overlay using
  embedded BIOS 8x8 glyphs over the presented RGB frame (guest framebuffer/
  BMP/PCX snapshots untouched), captures keyboard/mouse input while open,
  pauses guest input, releases held keys/buttons on open, and shows the OS
  arrow cursor (blank cursor restored on close).  `F9` toggles it on Win32 GDI
  and SDL2 (verified guest hotkey lookup `DS:9643` contains no F9 `0x43`).
  All 11 configurable options are rows: hot-swappable `scale`, `fullscreen`,
  `volume`, `mute`, `save_backups` (live apply callbacks reusing existing
  resize/fullscreen/audio-master/env paths) and restart-required `sound`,
  `substitute_resources`, `enhance`, `game_dir`, `exe`, `keymap`;
  `--help`/`--version` meta and `--prefs`/`--data-dir` launch context are
  excluded.  New host prefs keys `substitute_resources` (CLI > env > prefs >
  default off) and `exe` (CLI > prefs > auto) join the existing prefs file;
  edits persist through `host_prefs_update_file()` preserving comments/blank
  lines/unrelated keys/duplicates; CLI/env-sourced rows show `[CLI]`/`[ENV]`
  and refuse edits (precedence unchanged); restart-required rows mark
  `[restart]`/`restart needed`.  **Restart game…** opens a confirmation modal
  (default Cancel, warns unsaved progress is lost); confirming sets the
  restart request, exits via the normal clean guest-termination cleanup path,
  restores the four exported `SIMEARTH_*` env vars to their pre-start values
  and the original startup cwd, clears one-shot `SIMEARTH_UI_SCRIPT`, and
  self-relaunches the native exe with original `argv`/inherited std handles
  (`_spawnv(_P_NOWAIT)` / `fork`+`execv`), so `--data-dir`, prefs, logs,
  `work/` and RecompLauncher args survive; parent exits 0 (spawn failure logs
  error and exits 2).  `tools/host_ui_test.py` runs 343 game-free C checks
  (`tools/host_ui_test.c` + host_ui.c: classification/source locks/prefs
  writer/headless 640x350+320x200 renderer/keyboard+mouse state machine/restart
  decision) and 12 headless boot cases on MSVC Win32 GDI and MSYS2 gcc SDL2
  builds (help, default unchanged, new prefs keys/errors, F9 open/close,
  comments-preserving hot persistence + live apply, CLI lock, restart-required
  persistence, text edit, restart cancel, confirmed `--data-dir` self-relaunch
  with two boots/child prefs/logs/work and parent exit 0).  `SIMEARTH_UI_SCRIPT`
  is the test-only scripted headless overlay backend; real-window manual
  checklist is in `docs/OVERLAY.md`.
- Opt-in enhancement/hook layer (`docs/ENHANCEMENTS.md`): host-owned
  `src/recomp/enhancements.c/.h` with named typed hooks at DOS/file, BIOS/
  video/mode/present, input/keyboard/mouse/INT33/16/focus, audio init/port/
  speaker (plus PCM helper), timer/state checkpoint, overlay-load and named
  generated-metadata guest-function boundaries; `RECOMP_ENTER` supports
  `ENH_HOOK_SKIP_DEFAULT` guest body override without editing generated C.
  Default off is inert/no output/no state/saves change.  Enabled via
  `--enhance`/`--no-enhance`, `SIMEARTH_ENHANCE` or host prefs `enhance`
  (CLI > env > prefs > off; invalid specs exit 2 before boot);
  `SIMEARTH_ENHANCE_TRACE`/`SIMEARTH_TRACE` logs `[ENH] fire` lines and exit
  summary.  Pilots: `guest-trace` (named curated lifecycle/UI/audio entries,
  optional `SIMEARTH_ENHANCE_GUEST` id/lifted-name list) and `mute-focus`
  (host master mute on focus loss, restores prior user mute on gain).
  Covered by `tools/runtime_selftest.c` additions (117 layer checks; suite
  total is now 914 checks), `tools/enhancements_test.py` (17 cases), and real-window checks in
  `tools/host_options_test.py --window` (mute-focus real focus-switch
  saved=0/1 restore, guest-trace boot/Enter/summary); default and enabled
  smoke pass on both builds.
- Interactive window: SDL2 backend (`SIMEARTH_USE_SDL2`, verified with MSYS2
  gcc + Ninja and Linux/WSL2 builds) and Win32 GDI fallback for MSVC;
  `SIMEARTH_HEADLESS=1` keeps the console/BMP path used by smoke tests.
  Default watchdog is 0 (wait for window close); set `SIMEARTH_WATCHDOG=<sec>`
  for automated runs.  Real-mouse regression (header menus freeze) fixed:
  `recomp_enter` now calls `platform_ui_poll` so the Win32/SDL message pump
  runs while guest modal loops spin; `tools/real_mouse_smoke.py` exercises
  real OS mouse drag/click on both Win32 and SDL2 builds.
  `tools/real_window_smoke.py` covers the full real-input flow (real keyboard,
  File/New Planet/Save-with-typing/Save-confirm/Quit-Discard, Load, window
  resizing coordinate mapping, WM_CLOSE and close-button clean exit, and
  Windows -> Globe open/animate/close) passing 5/5 on both Win32 GDI and
  SDL2 builds at default `--time-scale 4` (~26 s each); raw mouse button edges
  are queued in `src/main.c` so zero-delay clicks are not lost.  Real-input notes: File -> Save shows a `Saved correctly` modal
  (Continue guest 313,188); File -> Quit from a running simulation asks
  Cancel/Discard/Save Change (Discard 408,226).
- Audio: Sound Mode I/internal speaker PC-speaker path plus lightweight
  AdLib/OPL2 (A/B), Covox AY PSG (C) and Tandy SN76489 (T) synthesis
  (`audio.c`: winmm waveOut on Windows, SDL2 audio callback on non-Windows
  when `SIMEARTH_USE_SDL2` is compiled in, silent stub otherwise; ordered
  register event ring feeds the audio thread/offline renderer); PIT
  ch2/speaker port writes are traced as `[PIT]`.  Lightweight OPL2/AY8930/
  SN76489 synthesis (envelopes, banking, noise/LFSR, `audio.pcm` hook) remains
  approximate (no exact analog/die timing, no OPL2 rhythm mode); `tools/audio_test.py`
  runs 19 live port/ISR/volume cases plus 88 deterministic offline checks
  (`tools/audio_unit.c`, WAVs in `work/audio_tests/synth_*.wav`).
- Crash reporting / error window (`docs/CRASH.md`): `src/recomp/crash_report.c/.h`
  hosts guest execution inside a Win32 SEH `__try`/`__except` guard (MSVC) or
  POSIX/CRT signal handlers with an alternate signal stack, tees stdout/stderr
  into a bounded 64 KiB ring, and turns host faults, nonzero DOS termination,
  guest R6000/R6001 errors and fatal runtime validation failures into
  `work/crash_report.txt` (version/platform/settings/report metadata + recent
  console output only; no game file bytes or save contents) plus a
  self-contained error window (Win32 GDI or SDL2) with **Copy report**,
  **Open GitHub Issue** (pre-filled title/compact console-tail body, full
  report copied to clipboard, nothing auto-submitted) and **Close** actions.
  Headless (`SIMEARTH_HEADLESS=1`) keeps console output/exit codes without
  blocking on a GUI; clean `File -> Quit` exit 0 and watchdog exit 3 do not
  trigger it. Test-only `SIMEARTH_CRASH_TEST` fault injection and
  `tools/crash_report_test.py` cover synthetic host faults (segv/abort/fpe/ill),
  recursion guard, R6000/R6001/guest-exit/fatal-validation reports and exit
  behavior headlessly; injected `CrashReportHooks` in `runtime_selftest.c`
  cover report formatting and Copy/Open GitHub callbacks (suite 914 checks).
  Visible-window/clipboard/browser behavior has a manual checklist in
  `docs/CRASH.md` (not agent-run).
- Verification today: smoke passes 0 misses; audio_test 19 live + 88 offline
  checks pass; playtest 38/38 scenarios pass ~100-116 s with 8 workers (new-game,
  save/load, deeper windows/graphs/options/speed/palettes/write-errors/long-run,
  uncapped 5-billion-year stack-overflow regression, map paint, Air Sample,
  host mouse-wheel Help scrolling, keyboard/INT09 async, clean quit);
  conformance all 5
  scenarios have `issues=none`, pass the 98% scanline-aligned `--check`
  static-chrome gate (aligned 99.85-99.95%, raw exact 97.59-98.33%) and the
  Mars save differential/determinism checks (whole-frame exact ~71.4-97.9%
  because no-game map is randomized) via headless dosbox-automation 0.85.1;
  video_selftest 205 checks; runtime_selftest 914 checks (DOS files/vectors/INT
  handlers/mouse/video routing/timer/PIT + generated symbol
  metadata/copy-protection + keymap + SMC + tail-jump trampoline, dynamic
  stack INT thunks + Help mouse-wheel scrolling + opt-in enhancement layer
  hooks/overrides/audio.pcm, MSVC cl + MSYS2 gcc, game-free);
  enhancements_test 17 cases; host_options_test 53 headless + 58 with
  `--window` on Win32 GDI and SDL2 builds (including real-window keymap,
  mute-focus and guest-trace cases; default window inert); real_mouse_smoke
  and real_window_smoke 5/5 on both builds; error_config_test 72 cases;
  save_backup_test 7 cases; save_format.py --selftest 100 table records/40,987
  bytes OK (plus verified chunk roles, chunks 63..83 mirror transforms,
  sea-level formula/displayed-copy/range relations and grid layout contracts);
  check_symbols.py 114/114 functions + 78/78 thunks + 22/22 host symbols + 193
  emitted metadata symbols after lift, save-format contract (225 checks) and
  docs reference drift checks (204 checks), and `--selftest` 24/24 drift cases;
  check_docs.py current-state docs/test-count drift checks
  (+ `--selftest`); mode_test all cases; audit_repo clean; pcrecomp
  cpu_selftest 217/217; difftest16 146/146.
- Linux runtime validation done in WSL2 Ubuntu 24.04 (gcc 13.3, CMake 3.28,
  SDL2 2.30 with live WSLg X11/Wayland/PulseAudio): SDL2 and no-SDL headless
  smoke tests pass with 0 misses and a 13-colour snapshot; SDL2 windowed
  X11/Wayland runs create the 1280x700 window and pass scripted input and
  SDL-queued Enter + XTEST click with 0 misses; real PulseAudio `RDP Sink`,
  SDL dummy video/audio, headless `SIMEARTH_AUDIO=1` (`backend=sdl2
  driver=...`), and ALSA-failure silent fallback verified.
  `tools/linux_window_smoke.py` passes 8/8 scenarios (flow 12 checks,
  modal_close 4 checks, audio, host 23 checks, save 18 checks, load 9 checks,
  resize 14 checks, qol 7 checks) with 0 misses: full XSendEvent/X11 flow from
  splash/Help through File -> New Planet copy-protection, setup
  Easy/Random/Geologic, simulation advancing, File -> Quit/Discard clean exit
  0, and WM_DELETE_WINDOW close during the copy-protection modal, with PNG
  captures (`work/linux_smoke/<scenario>/screenshots/`) and logs.  Follow-up
  WSLg validation (branch `agent/wslg-qol-validation` baseline `53850a7`) also
  passed SDL2/no-SDL smoke and the host CLI/prefs/env/keymap/enhancement
  precedence checks; real X11 `--prefs` scale=1 640x350 + F12 BMP screenshot;
  typed Save creating complete 40,987-byte `test.pla` in cwd (not game dir) ->
  Load resume with restored event-popup dismissal; XResizeWindow coordinate
  mapping at 480x263/960x525/520x285 with zero-delay Continue click; `--keymap`
  remap physical Z -> guest A with synthetic FocusOut releasing a held key +
  mouse button and exactly one guest break (SDL2 may synthesize key-up before
  FOCUS_LOST so host `release keys=1` trace may be absent); `mute-focus`
  unmuted `saved=0` and prior `--mute` `saved=1` traces; and `guest-trace`
  enabled/fire/Enter/summary on clean `WM_DELETE_WINDOW` exit 0.  Rootless
  WSLg Xwayland has no WM/X input focus, so focus-loss uses synthetic X
  `FocusIn`/`FocusOut`; F11/Alt+Enter/`--fullscreen` kills the X connection
  and restarts the display at 640x480 (reset with `wsl --shutdown`) and remains
  a WSLg/SDL limitation covered on Windows only.
  PC-speaker audio was actually captured from PulseAudio `RDPSink.monitor`
  with `parec` (installed via `pulseaudio-utils`; absent by default):
  windowed boot/audio scenario captured a full-scale ±4500 square wave
  (`peak=4500`, `active_rms=4500`, nonzero active samples ~1.3-2.6 s,
  frequency clusters ~207/269/277/174 Hz plus 16000 Hz clamp from divisor 4)
  and `--only flow --capture-audio` captured ~8.7 s active across 9 tone
  runs over the 19.5 s flow; WAV/raw captures are saved under
  `work/linux_smoke/`.  WSLg RDP sink transport logs connection retries, but
  monitor PCM capture is non-silent and quantified; no physical speakers were
  listened to.  Fixed `src/main.c` `ensure_work_dir()` so exit
  snapshot/dispatch-miss report work from a fresh cwd without `work/`.
  Physical Linux desktop/audio hardware and macOS are still unverified; WSLg
  has no X input focus so XTEST keyboard injection was not possible
  (keyboard verified via XSendEvent through SDL); native Wayland SDL windows
  are not drivable by XSendEvent/XTEST.  Linux WSLg Save/Load/resize and the
  host QOL/keymap/enhancement real-window checks are now scripted in
  `linux_window_smoke.py`; WSLg fullscreen/F11 remains a rootless-Xwayland
  limitation.  Details in `docs/TESTING.md`.
- Known unfinished roadmap items: physical Linux desktop/audio hardware and
  macOS runtime validation (WSLg X11 interactive flow, Save/Load/resize,
  QOL/keymap/enhancement windows and PulseAudio monitor capture now scripted;
  native Wayland input, WSLg fullscreen/F11 and physical playback listening
  remain); alternate display modes (HAL
  smoke-tested via `mode_test.py`, not fully playtested; some log known
  misses); live interactive listening / real-hardware conformance for
  synthesized AdLib/OPL2, Covox AY and Tandy SN76489 modes (approximate
  synthesis implemented and offline-tested);
  broader manual QA of gameplay tools/layers, Save As/Snapshot and edge cases
  (all 8 scenario planets, Experimental/Average/Hard toggles, Save As,
  PCX Snapshot, in-game controls, config/resource errors and real
  Win32/SDL2 window input are scripted; deeper gameplay/palette/overwrite
  paths remain); hardware IRQs remain cooperative on the main thread at
  function entries/loop back-edges rather than a separate preemptive CPU
  thread (instruction-level latency differs from DOSBox).
- Semantic docs prep (Phase 6.1 partial): tracked curated catalog
  `analysis/semantic_symbols.toml` (114 functions + 79 data/global entries +
  22 host hook points across 11 modules, including save/load/snapshot
  writer/reader/PCX functions, the planet parameter block/derived mirror
  globals, 128x64/64x32 grid geometry, map-layer selector, PRNG/status fields
  and view-title table), `docs/MODULES.md` feature map with calling conventions/safe hook
  points/open questions, and `tools/check_symbols.py` which validates every
  catalog function/address against `src/recomp/gen/` dispatch/prototypes and
  `analysis/lift_report.txt`, cross-checks `[save_format]`/data entries against
  `tools/save_format.py` and docs/MODULES.md references/evidence paths (run
  after `tools/lift_simearth.py`).  `tools/lift_simearth.py` validates the
  catalog and emits deterministic `src/recomp/gen/recomp_symbols.h/.c`
  (`SIMEARTH_SYM_*` constants, module/symbol tables, linear/seg:off/overlay/
  id/module lookup helpers, built via `recomp_all.h` + build globs);
  `runtime16.c` uses those generated constants for MZ entry, overlay
  descriptors and copy-protection identity with unchanged behavior.
  `check_symbols.py` validates emitted metadata and runtime-referenced symbols
  and has game-free `--selftest` negative drift cases (stale catalog/generated
  output/missing gen/save contract/docs refs, 24 cases).  The opt-in hook layer
  (`src/recomp/enhancements.c/.h`, `docs/ENHANCEMENTS.md`) and pilot features
  (`guest-trace`, `mute-focus`) are landed (see above).  Guest ABI and
  `.pla`/`.pcx` save contract are documented in `docs/GUEST_ABI.md` /
  `docs/SAVE_FORMAT.md` (verified save-state anchors, planet parameter block,
  chunks 63..83 mirrors, primary/byte/coarse grid geometry, DGROUP:0D16
  map-layer mapping, sea-level derivation, PRNG state, scenario clock/ID/
  random flag/OMEGA energy, history buffer/category mapping, history-series
  counters and Population/BioMass/land/status tables) with read-only
  `tools/save_format.py` (`--selftest`, `--pcx`, `--exe`, `--fields`,
  `--dump-chunk`).  `tools/check_docs.py` adds game-free current-state
  docs/test-count drift checks with `--selftest` negative cases;
  `tools/check_recomplauncher.py` validates the release manifest against the
  RecompLauncher schema.  Physical
  identities of coarse layers, chunks 25/47, header opaque bytes, parameter
  units/flag semantics and deeper climate/biology/civ layouts remain open.
- **Wii U / Aroma homebrew port (`docs/WIIU.md`):** native big-endian
  PowerPC target built with devkitPro (devkitPPC + wut + `wiiu-sdl2`) via
  `scripts/build_wiiu.ps1` / `scripts/build_wiiu.sh`; pipeline lifts if
  needed, stages user game files under gitignored `work/wiiu/content`,
  builds `Lovelock.rpx` + `Lovelock.wuhb` (generated icon/TV/DRC splash),
  validates with `tools/check_wiiu_build.py` and packages
  `out/wiiu/wiiu/apps/Lovelock/Lovelock.wuhb` + `Lovelock-WiiU-Aroma.zip`.
  Big-endian register-union `scalar_storage_order`, LE BMP headers,
  cooperative tick/watchdog pumping (no pthreads), WUT time base, no host
  file dialog / signal crash guard on Wii U, `/vol/content` game mount +
  `sd:/wiiu/apps/lovelock` writable data, 1280x720 aspect-fit TV+GamePad
  presentation, GamePad touchscreen as absolute left-button mouse, right
  stick pointer, ZR/ZL mouse buttons, face/D-pad keys, Plus settings
  overlay, Minus Wii U software keyboard.  Cemu 2.6 virtual-desktop
  bring-up verified boot/rendering, touch menus and press-drag-release,
  New Planet copy-protection Continue and Plus overlay; physical hardware
  and right-stick/ZR/ZL/SWKBD/audio remain unverified.
- Docs: `docs/STATUS.md`, `docs/PLAYTEST.md`, `docs/CONFORMANCE.md`,
  `docs/TESTING.md`, `docs/MODULES.md`, `docs/ANATOMY.md`, `docs/LIFT.md`,
  `docs/DEBUGGING.md` (dispatch-miss/stack-corruption diagnostics),
  `docs/GUEST_ABI.md`, `docs/SAVE_FORMAT.md`, `docs/MENU_SPEED.md`,
  `docs/ENHANCEMENTS.md`,
  `docs/QOL.md`, `docs/CRASH.md`, `docs/OVERLAY.md`, `docs/AUDIO.md`, `docs/RELEASE.md`, `docs/VIDEO.md`,
  `docs/BUILDER.md`, `docs/IRQ.md`, README/CHANGELOG/LICENSE/NOTICE are current; `docs/RECON.md`
  is the initial first-look (some overlay questions there are superseded by
  ANATOMY.md); `docs/ROADMAP.md` has the plan and updated status summary.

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

- `tools/lift_simearth.py` wraps each public lifted entry around a static
  `<name>_impl` body with a `g_recomp_track_fn`-guarded current-function stack
  bracket (used by `video.c` for legacy 80-byte MAP/GLOBE stride remapping and
  cache relocation); `tools/check_symbols.py` strips the `_impl` suffix when
  recovering generated function CS segments.  Keep that parser and wrapper in
  sync if the generated shape changes.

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
  `INT 21h` create/write but does not call close before returning, so DOS-style
  unbuffered writes and close-all on termination are required (`fopen_unbuffered`,
  `fh_close_all`).  Saved files resolve in the process cwd, never the game dir.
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
