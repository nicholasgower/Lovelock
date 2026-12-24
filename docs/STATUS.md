# Lovelock â€” status snapshot

Date: 2026-12-18.  Supersedes the earlier post-merge investigation notes; the
old BDA shift-flag / click investigation is historical (DOSBox comparison
showed the "no-op" left controls are expected on the no-game screen).

## Current numbers

This table is the one place to keep these numbers current.  `tools/check_docs.py`
compares every row with its source, so update it when the check asks you to and
link here from other documents.

| Item | Value | Source |
|---|---|---|
| Lifted functions | 1,566 (1,255 resident + 311 overlay) | `analysis/lift_report.txt` |
| Generated chunks | 21 | `analysis/lift_report.txt` |
| Overlay thunks | 78 | `analysis/lift_report.txt` |
| Unresolved dynamic stubs | 2 | `analysis/lift_report.txt` |
| Catalog functions | 240 (168 resident + 72 overlay) | `analysis/semantic_symbols.toml` |
| Catalog data entries | 128 | `analysis/semantic_symbols.toml` |
| Host hook points | 22 | `analysis/semantic_symbols.toml` |
| Catalog modules | 11 | `analysis/semantic_symbols.toml` |
| Playtest scenarios | 73 | `tools/playtest.py` |
| Save file | 100 table records, 40,987 bytes | `tools/save_format.py` |

## Delivered and verified

- **Lift:** all code lifts with 0 errors, and the unresolved stubs are never
  hit on tested paths.  Seed list in `analysis/lift_misses.txt`
  (includes `26212`/`2444:1DD2` from Save As OVERWRITE No,
  `2812B`/`27DA7`/`0E086` from Windows -> Globe, `03F10`/`03D4:01D0` from
  longer simulation ticks, and `238F4`/`237D:0124` from the disaster tool
  palette path).
  Overlay switch jump tables lift to internal `switch` arms
  (`tools/test_lift_tables.py` covers the driver fix).
- **Graphical builder menu (`docs/BUILDER.md`):** the shipped `Lovelock`
  bootstrap opened outside a terminal with no arguments now shows a 640x400
  pixel-style builder window (Win32 GDI on Windows with a GUI-subsystem,
  no-console-flash exe; bundled static SDL2 on Linux; `--gui` forces it from
  a terminal).  The game it builds uses the bundled static SDL2 on both.  It provides a SimEarth folder field + Browse + live 10-file
  required-file checklist, editable data folder (per-user default, saved in
  `builder.ini`), progress bar, scrolling build log pane, **Build Lovelock**,
  **Play Lovelock** (menu hides while the game runs and returns when it
  exits; enabled immediately when a build already exists) and **Quit**.
  Builds/play use worker threads over the existing `prepare()`/`play` paths
  with `logs/setup.log` still written and prepare env vars restored.
  Test-only `LOVELOCK_BUILDER_UI_SCRIPT` + `tools/builder_gui_test.py` cover
  47 game-free headless checks on Windows / 49 on Linux (hosted CI compiles
  the Linux bootstrap with `libsdl2-dev`) and full staged build/Play flows (69
  Windows / 71 Linux WSL2 checks).  Linux payload staging now also copies nested
  `src/recomp/platform/font8x8.h` for the SDL2 crash window.
- **Runtime / boot:** lifted MSC CRT startup, overlay manager, config/resource
  validation/loading, EGA mode 10h planar video, keyboard/mouse callbacks,
  timer IRQ, animated splash, Help, menus, tabs and panels.
- **Rendering/text:** BIOS `INT 10h AH=11h AL=30h` font info with embedded IBM
  VGA 8x8/8x14/8x16 ROM glyphs (`src/recomp/bios_font.h`); menu/title/status/
  help/dialog/diagram text renders correctly and matches DOSBox layout.
- **UI / gameplay flows (parallel playtest suite, all passing):**
  New Planet setup + copy-protection auto-answer, all 8 built-in scenario
  planets, Experimental/Average/Hard/Easy toggles, Simulation start, Save
  Planet, Save As (`alt.pla`), Save As Cancel/OVERWRITE No/Yes (`save_as_edges`),
  Load Planet, PCX Snapshot one/four plus Cancel/auto-number/collision-delete,
  deep numbering through `snap6`, wide numbering `snap1`..`snap9` ->
  complete `snap10.pcx`, bound numbering `snap1`..`snap97` -> complete
  `snap98.pcx`, and read-only-target skip to `snap2.pcx` (`snapshot_edges`;
  manual probes of 98/99 existing snapshots document the 99-probe limit/empty
  `snap99.pcx` quirk), in-game left-panel/tool control sweep, clean
  File -> Quit exit 0, plus deeper coverage: Models diagrams, Civilization
  energy-row selection, NEXT four-diagram cycling, model close, vertical-slider
  OMEGA spending (click + multi-step thumb drag)/regeneration with OCR readout,
  row/bar highlight-only probes and insufficient-energy budget modal
  (`model_views`, `energy_controls`, `map_paint`), Gaia/Report/Tutorial/
  Glossary open/close (`window_views`), History graph with all 15 categories
  (`history_graph`), Biomes/Life-Forms/Technology ratio graphs (`graph_views`),
  five Options toggle arrows + Compress Edit Screen + cwd `simearth.win` save
  (`options_toggles`), Relative/Absolute Date and Slow/Moderate/Fast/Pause
  progression with OCR'd title-clock year advances/freezes (`speed_dates`),
  plus the host-added `Uncapped` and `Ultra Fast` Speed items (placed at the
  top so speed options display fastest-first; `menu_titles` asserts the rendered
  Uncapped, Ultra Fast, Fast, Moderate, Slow, Pause row order), with Ultra Fast
  advancing at twice Fast's rate (~2x title-clock delta verified),
  all terrain/disaster palette rows plus Earthquake direction submenu
  (`tool_palettes`), Save As directory-collision and read-only-target error
  modals plus Snapshot directory-collision skip (`write_error_paths`),
  climate/data-layer combinations with exact round-trip toggles, Earth Modern
  Life/Cities/Events/Biomes/Oceans/Heat data maps and Technology Report
  Population OCR `385 million` stable paused (`climate_layers`), all 8 terrain
  palette brush rows plus repeat Swamp multi-strokes with exact per-stroke
  OMEGA OCR, Civilized-timescale Stone/Bronze/Iron Age city + Biome Factory +
  Mammal placement rows, Geologic timescale rejection banner and Technology
  insufficient-energy modal on the Edit canvas (`map_paint`), Graphs -> Air
  Sample open/stable/close in paused and no-game states (`air_sample`), a
  42 s simulation run that dismisses evolution notice modals with Enter and
  verifies post-dismissal progression with OCR'd title years
  (`long_simulation`), and a 90 s Uncapped run past 5 billion simulated years
  that asserts the SIM.OVL recursive cell scan no longer overflows the guest
  stack (`uncapped_long_run`, R6000/R6001 absent, `[STACK]` headroom >= 256,
  no dispatch misses, clean watchdog exit).  Readout clicks do not edit energy (Edit-layout no-op;
  map-view left-panel click switches layout only); no undo/erase toolbar is
  exposed in the Edit UI.  Map/edit painting previously hit a host stack
  overflow (`0xC00000FD`); fixed by a host tail-jump trampoline in the lift
  driver and runtime (no new lift seeds needed).
- **Copy protection:** public Appendix C Venus/Earth/Mars fact table embedded
  in `runtime16.c`; auto-fills the guest answer at the `fn_261CC` comparison,
  so empty Continue works on pre-patched and unmodified EXE copies.
- **DOS file I/O + error handling:** create/open/read/write/seek/close/delete/
  chdir/find-first/find-next; unbuffered writes and close-all-on-exit; `.pla`
  saves replace the old file only when complete
  ([SAVE_FORMAT.md](SAVE_FORMAT.md#atomic-host-writes)); writes/deletes stay in
  cwd and never touch the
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
- **Resizable virtual EGA workspace (`docs/QOL.md`, `docs/VIDEO.md`):** resizing
  the interactive window keeps the DOS-scale UI/header-button size and expands
  the guest virtual EGA canvas instead of zooming, stretching the cyan header
  across the full top width and adding gray workspace right/bottom; live
  resizes migrate framebuffer/cache and fall back to higher physical scale at
  EGA limits.  Headless default remains 640x350; covered by the `virtual_*`
  playtests and both C selftests.  Real interactive resize/fullscreen has not
  been tested (`docs/QOL.md`).
- **Host options (`docs/QOL.md`):** `tools/host_options_test.py` 67/67
  headless on both builds (`--window` last passed 58/58 before the PNG change); `tools/host_ui_test.py`
  2,673,546 game-free C checks + 70 headless boot cases (113 on SDL2) for the tabbed Ctrl+F9 settings
  overlay, the settings table (`src/recomp/host/host_settings.c`), its widget/page layer (`src/recomp/host/`) and confirmed self-relaunch Restart game (`docs/OVERLAY.md`);
  `tools/settings_golden_test.py` matches 603 recorded option cases.
- **Pointer options (`docs/QOL.md`, #50):** speed, acceleration, ring and size work on
  both builds with a simulated system pointer (941 C checks, 5 boot cases).  Speed
  also works with real X11 pointer movement under Xvfb.  Not yet tried on a real
  desktop or on Wayland.
- **Lovelock menu (`docs/OVERLAY.md`, #25):** F9 opens pause, save, load, settings,
  the guide pages, restart and quit; time can stop while it is open.  Covered by
  `tools/host_tests/page_hub_test.c`, two boot cases and the `lovelock_menu` playtest.
  Not yet tried in a real window.
- **Accessible menus (`docs/OVERLAY.md`, #59):** a high contrast look and large text
  for every page Lovelock draws, by setting or from Windows.  Every page's test
  checks its layout, contrast and focus in each look.  Not yet looked at on a real
  desktop, and screen readers cannot read the pages.
- **Other languages (`docs/LOCALIZATION.md`, #75):** prepared, but there is no language
  setting until the game's own text can change too.  A German catalog exists; tests
  cover the lookup, every page's layout and the spoken text.  No native speaker has read
  it yet, and it was not looked at in a real window.
- **Remembered window (`docs/QOL.md`):** monitor, position, size and fullscreen
  come back on the next start.  Covered by 970 C checks and, on SDL's dummy
  driver, 20 boot cases; not yet tried in a real window or on two monitors.
- **Monitor scaling (`docs/QOL.md`):** per-monitor sizes, drawing and pointer on
  Windows and macOS.  Covered by 5,346 C checks at 100 to 300% and 11 SDL2 boot
  cases with simulated scaling; not tried on real scaled monitors.
- **Native Wayland (`docs/QOL.md`):** the packaged Linux programs can open a native
  window, but use XWayland first.  `tools/linux_wayland_test.py` passes in Sway and
  Weston without a screen; not tried on a real desktop.
- **Safe mode (`docs/QOL.md`):** `--safe-mode` starts with neutral settings
  whatever the prefs file holds, and Ctrl+F9 can reset it.  `tools/safe_mode_test.py`
  passes 27 headless cases on both builds.
- **Display settings (`docs/VIDEO.md` section 6):** filter (nearest, sharp, CRT),
  aspect (square, 4:3, stretch) and scaling work windowed and fullscreen on both
  builds, with tests of placement, pixels and clicks.  Seven more settings tune the
  CRT filter, brightness and gamma (#46), and four color sets help with color
  blindness or low contrast (#61); they are checked with models, not by people.  No one has looked at any of them in a real
  window yet.
- **Reduced motion (`docs/QOL.md`, #64):** works, and follows the system on Windows, KDE
  and GTK without GNOME.  The real system settings were not switched in a test, and
  no one who needs it has tried it.
- **Screenshots (`docs/QOL.md`):** F12 writes timestamped PNG (or BMP) files,
  Ctrl+F12 copies the last one on Windows and Shift+F12 shows it in its folder.
  `tools/screenshot_test.py` passes 127 game-free C checks and 9 cases on both
  builds.  The hotkeys have not been tried in a real window yet.
- **Map viewer (`docs/MAP_VIEWER.md`):** F9 > Map viewer shows the map layers at
  window resolution with zoom, legend and PNG export.  Covered by
  `tools/host_tests/mapview_test.c` and the `map_viewer` playtest.  Not yet
  looked at on a real desktop.
- **Assists (`docs/ASSISTS.md`):** F9 > Assists: fewer or no random disasters, and
  energy that comes back, for the planet being played.  Kept in memory only.
- **Event log (`docs/EVENT_LOG.md`):** F9 > Event log lists the game's notices with
  their dates, by planet.  Covered by `tools/host_tests/events_test.c`,
  `tools/runtime_selftest.c` and the `event_log` playtest.  Not yet looked at on a
  real desktop.
- **Guide (`docs/GUIDE.md`):** F9 > Guide and an optional panel with a checklist for a
  first planet, goals for a Random World and cards that explain the game's windows.
  Covered by `tools/host_tests/guide_test.c` and the `first_planet`, `screen_cards`
  and `goals` playtests.  Not yet looked at on a real desktop.
- **Saved planets (`docs/SAVE_MANAGER.md`, #34):** F9 > Saved planets lists saves, quick
  saves and backups with map previews, and loads, copies, renames or removes them.
  Backups show where they came from and can be put back (#36).  Covered by two C tests
  and the `save_manager` and `backup_restore` playtests.  Import and export are on a
  page of their own (`docs/SAVE_BUNDLES.md`, #39).  Not yet looked at on a real
  desktop, and the Recycle Bin and macOS Trash calls
  have not been tried.
- **Reading menus aloud (`docs/SPEECH.md`):** off by default; Lovelock's own pages and
  messages are read through SAPI or speech-dispatcher.  The game's picture is not
  accessible.  Covered by the `speech*_test.c` tests, a check for every overlay page and
  the `speech` playtest, all without sound.  Nobody has listened to the real voice yet.
- **Recovery after a crash (`docs/RECOVERY.md`, #33):** offers autosaves and backups newer
  than the last save, after the crash window or at the next start.  Covered by
  `tools/host_tests/save_recover_test.c` and the `crash_recovery` playtest.  Not yet
  looked at on a real desktop, where the page follows the crash window.
- **Window title and icon (`docs/QOL.md`):** the title follows the planet,
  scenario, clock, speed and pause state read by `src/recomp/host/guest_state.c`;
  Windows and SDL2 builds carry an application icon.  Covered by
  `tools/host_title_test.py` and the `speed_dates`/`save_load_attempts`
  playtests.  Not yet looked at on a real desktop.
- **Audio:** Sound Mode I internal PC speaker is synthesized (winmm on Windows,
  SDL2 callback on non-Windows SDL2 builds, silent stub without SDL2) with
  ultrasonic PIT frequencies rendered as silence (no clamped 16 kHz rest
  noise).  Default `--sound auto` upgrades the original `SIMEARTH.CFG`
  `Sound Mode: I` to AdLib/OPL2 `A` in memory (highest-fidelity original
  option; `--sound config`/`pc` or env/prefs `sound` select other modes).
  Sound modes `I/N/A/B/C/T` are accepted with deterministic AdLib/SB OPL2
  (A/B), Covox Sound Master AY8930 (C) and Tandy SN76489 (T) synthesis
  alongside Mode I; timer ISRs, probe/register ports and ordered synth event
  queue run cleanly (`tools/audio_test.py`: 19 live cases + 91 offline
  synthesis/scheduler checks, 0 failures) and host
  `SIMEARTH_VOLUME`/`SIMEARTH_MUTE` master volume/mute applies to every
  backend/mode.  Fidelity improvements cover OPL2 log-domain envelopes/KSR/
  KSL/EG-type/timers, AY8930 banking/duty/envelopes/LFSR noise and SN76489
  LFSR/volume/rates; remaining approximations are listed in `docs/AUDIO.md`.
  The opt-in `reference-audio` enhancement is a closer synth, measured against
  DOSBox (OPL2, SN76489) and chip documentation (AY8930) by
  `tools/audio_fidelity.py`; nobody has listened to it yet.
- **Opt-in enhancement/hook layer (Phase 6.1):** `src/recomp/enhancements.c/.h`
  provides named typed hooks at DOS/file, BIOS/video (INT 10h/mode/present),
  input (keyboard/mouse/INT 16h/33h/focus), audio (init/port/speaker + live
  `audio.pcm` mixed-PCM hook bridge), timer/state checkpoint, overlay-load
  and named generated-metadata
  guest-function boundaries; guest overrides use `RECOMP_ENTER` skip semantics
  without editing generated C.  Default off is inert (no logs/state/save
  changes); selected by `--enhance`/`--no-enhance`, `SIMEARTH_ENHANCE` or host
  prefs `enhance` with CLI > env > prefs > off precedence and exit-2 validation
  before boot; `SIMEARTH_ENHANCE_TRACE`/`SIMEARTH_TRACE` log `[ENH] fire`
  telemetry and the exit summary (`docs/ENHANCEMENTS.md`).  Two off-by-default
  pilots: `guest-trace` (named curated guest entries; optional
  `SIMEARTH_ENHANCE_GUEST` id/lifted-name selection) and `mute-focus` (host
  audio mute on window focus loss, preserves prior user mute on gain).
  `runtime_selftest` includes the layer checks (1,748 game-free checks
  with keymap/SMC/tail, dynamic stack-thunk and `audio.pcm` bridge additions);
  new
  `tools/enhancements_test.py` passes 18 CLI/prefs/env + scripted off/on boot
  cases on both builds; default and `SIMEARTH_ENHANCE=guest-trace` smoke runs
  pass with 19 `[ENH]` lines when enabled and zero when off; existing
  `host_options_test.py` 53/53 headless and 58/58 `--window` cases pass on
  both Win32 GDI and SDL2 builds including real-window `--keymap`/prefs remap,
  `mute-focus` real focus-loss/gain state preservation (`saved=0/1`) and
  `guest-trace` real boot/Enter/summary.
- **Portability / Linux/WSL2:** WSL2 Ubuntu 24.04 SDL2 and no-SDL smoke pass;
  live WSLg X11/Wayland windowed runs and PulseAudio/dummy/ALSA-fallback audio
  paths verified; audio backend reporting persists through clean shutdown.
  Follow-up WSLg X11 validation (`tools/linux_window_smoke.py`) passes 8/8
  scenarios: original flow/modal_close/audio plus headless Linux host
  CLI/prefs/keymap/enhancement precedence (`host` 23 checks), Save-with-typing
  complete 40,987-byte `.pla` in cwd + Load resume (`save`/`load`), resized
  X11 coordinate mapping/zero-delay clicks (`resize`), and real-window
  `--prefs` scale/F12, `--keymap` remap + focus-loss input release,
  `mute-focus` (`saved=0/1`) and `guest-trace` (`qol`).  WSLg Xwayland has no
  WM/X input focus (synthetic FocusIn/FocusOut) and F11/`--fullscreen` drops
  the X connection, which is a WSLg/SDL no-WM limitation covered on Windows.
- **ARM64 Linux (`docs/ARM64.md`):** the full program builds and passes headless
  smoke, two playtests and two whole-game comparisons under QEMU, with saves and
  frames identical to x64.  Game-free selftests run on a hosted ARM64 runner.
  No ARM64 archives, windowed run or physical device test yet.
- **macOS (`docs/MACOS.md`):** `Lovelock.app` with native save and open panels
  builds on a hosted Apple Silicon runner with a stand-in for the game code, and
  the game-free selftests pass there.  The game has not been run on a Mac.
- **Verification tools:** `smoke_test.py`, `playtest.py`,
  `real_mouse_smoke.py`, `real_window_smoke.py`, `mode_window_smoke.py`
  (6 default modes + opt-in `T,2`), `mode_test.py` (default + `--substitute`),
  `linux_window_smoke.py` (8 WSLg X11 scenarios),
  `error_config_test.py` (74 cases), `save_backup_test.py` (7 cases),
  `save_atomic_test.py` (8 validator + 9 fault cases),
  `audio_test.py` (19 live + 91 offline), `mode_test.py`,
  `run_video_selftest.py` (233 checks), `test_lift_tables.py`,
  `enhancements_test.py` (18 cases), `screenshot_test.py` (9 cases), `check_symbols.py` (after lift;
  `--selftest` for game-free drift cases), `check_docs.py` (numbers, version,
  link and uncatalogued-hook checks + `--selftest`), `save_format.py`; it also checks chunk 63..83 mirror
  transforms, sea-level formula/displayed copy and range contracts,
  `run_runtime_selftest.py` (1,748 game-free
  DOS/BIOS/mouse/video/timer/SMC/symbol-metadata/keymap/enhancement-hook/
  tail-trampoline runtime checks, MSVC + MSYS2 gcc), `host_options_test.py`
  (67 headless + 58 with `--window` on both builds, including real-window
  keymap/remap, mute-focus and guest-trace), `conformance.py` (5 headless
  dosbox-automation 0.85.1 scenarios, issues none, scanline-aligned static
  chrome 99.85-99.95% / raw exact 97.59-98.33% vs 98% gate),
  `audit_repo.py`.  pcrecomp `cpu_selftest` 217/217 and difftest16 146/146.
  Host-only QOL (`docs/QOL.md`) includes layout-aware Win32/SDL2 keyboard
  text+physical scan translation (shift/caps/AltGr, Unicode->CP437) and
  optional `--keymap`/`SIMEARTH_KEYMAP`/prefs host key remapping; default
  no-remap and scripted hex-AX behavior are unchanged.
- **Upstream pcrecomp:** computed-ret opt-in and difftest16 `_CODE_SEG` fixes
  are in local pcrecomp main and consumed by `tools/lift_simearth.py`.

## Still open / limitations

- Physical Linux desktop/GPU/audio hardware validation and running the
  game on macOS (WSLg virtual X11/Wayland/PulseAudio and dummy drivers only;
  audible output not listened to).
- Audio fidelity/verification for AdLib/Sound Blaster OPL2, Covox AY8930 and
  Tandy SN76489: deterministic synthesis with envelope/KSR/KSL/EG-type,
  banked AY8930/duty/envelopes/LFSR noise and SN76489 LFSR/volume/rates and
  19 live + 91 offline checks pass, but rhythm mode, AY noise masks/IO, exact
  DAC/analog timing, real-hardware comparison and interactive listening remain
  unverified (the DOSBox comparison is in `docs/AUDIO.md` section 6); host volume/mute is env/API-only (no in-game
  mixer UI).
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
- Deeper gameplay effects beyond the scripted controls: all 8 terrain brush
  rows, repeat Swamp multi-strokes, Civilized Stone/Bronze/Iron Age city rows,
  Biome Factory, Mammal, Geologic timescale rejection and Technology
  insufficient-energy modal are now covered with paused canvas/energy
  assertions, but long-term simulation effects of painted edits and direct
  non-palette tool icons are still not deeply asserted (no undo/erase toolbar
  exists in the Edit UI and there is no Water terrain-palette row); detailed
  quantitative climate/biology/civilization outcomes beyond title-clock OCR
  progression, energy readout OCR, model-slider spend/drag/regeneration and
  paused Earth Modern Technology Report Population OCR remain open; Save As
  disk-full/arbitrary permission write errors and torn-mid-write saves remain
  unscripted (Snapshot 9..10/97..98 numbering and read-only target skip are
  scripted; 98-existing empty `snap99.pcx`/99-existing no-op limit and 100+ are
  documented from manual probes); physical non-US keyboard layout hardware
  validation remains open (shift/layout text+scan composition and remap parsing
  are covered by helper/headless tests and US Shift/remap real-window checks).
  (Save As Cancel/OVERWRITE No/Yes, directory-collision and read-only target
  error modals, Snapshot Cancel/auto-number/collision-delete/directory-
  collision skip/deep/wide/bound/read-only numbering, climate/data-layer
  combinations, OMEGA spending/drag/regeneration, energy-budget rejection,
  broad map painting, Graphs -> Air Sample and evolution-notice dismissal/
  post-event long runs are now scripted in `playtest.py`; guest-initiated
  delete isolation is scripted in `error_config_test.py`.)
- Interrupts are cooperative on the main thread (function entries and loop
  back-edges, not a separate preemptive CPU thread); instruction-level latency
  still differs from DOSBox.
- Deterministic save/state differential beyond the Mars stable-prefix
  differential/repeat-run determinism, and whole-frame conformance threshold
  (no-game terrain is randomized; scanline-aligned static chrome is 99.85-99.95%
  apart from cursor/year-digit overlays and the one-row dosbox-automation
  Staging text baseline, and is gated at 98%).
- Phase 6.1 remaining work: semantic catalog is a curated high-value subset
  (see [Current numbers](#current-numbers)); save/load/snapshot functions, `.pla` header/table anchors, planet
  parameter block (`3B2D:FF97`), chunks 63..83 mirror transforms, 128x64
  primary/byte grids, seven 64x32 coarse layers with DGROUP:0D16 map-layer
  mapping, sea-level derivation (chunks 38/31/27/39/40) with displayed copy,
  18x32 history buffer/category mapping (98/99 + DGROUP:1D34), scenario
  ID/clock/mode (90..94), OMEGA energy (95/96), history-series counters
  (51..57), event tables/counters/flags (20..22, 36/37, 49/50, 58..62, 84..89),
  last-edit coordinates (41..46), PRNG state (chunk 11), graph view title table
  and Population/BioMass/land/status-slot tables are documented and validated.
  The simulation step is mapped in `docs/SIMULATION.md`.  Chunks 25/47, header opaque bytes,
  parameter units, many flag/counter identities and the life and civilization rules
  remain unclassified.  Emitted symbol
  metadata (`recomp_symbols.h/.c`) and save-format/docs-reference drift checks
  in `tools/check_symbols.py` + `--selftest` are in place; the opt-in
  `enhancements.c/.h` hook layer and two pilot off-by-default enhancements
  (`guest-trace`, `mute-focus`; `docs/ENHANCEMENTS.md`) are implemented and
  tested.  `tools/check_docs.py` adds docs drift checks with `--selftest` negative cases; deeper save/planet layouts
  remain.  Enhancement guest hooks observe entry only (no generated exit
  wrappers); `audio.pcm` hooks are wired into `audio_fill` through an opt-in
  `audio_set_pcm_hook` bridge (default off byte-identical).  Linux WSLg
  follow-up re-ran interactive checks for the new CLI/prefs/keymap/enhancement
  windows (headless `host` 23 checks + real-X11 `qol` scenario, 8/8
  `linux_window_smoke.py` scenarios) alongside Win32 MSVC and gcc
  game-free/selftest paths; physical Linux/macOS and WSLg fullscreen/F11 remain
  unvalidated.
- Public CI cannot lift/build/smoke without user-supplied game files.  Hosted
  `repo-hygiene.yml` runs game-free syntax, lift-table/video/runtime
  selftests, `check_symbols.py --selftest`, `save_format.py --selftest`,
  `check_docs.py` (+ `--selftest`), audit and packaging dry run;
  `scripts/verify_release.ps1`,
  `scripts/package_release.ps1`, `docs/RELEASE.md` and the manual self-hosted
  `release-verify-selfhosted.yml` document/implement local or self-hosted full
  verification with user-supplied game files (version 0.7.0; official
  Lovelock releases v0.4.0 through v0.7.0 on `nicholasgower/Lovelock` with
  portable setup/play archives and source archive; historical local tags
  `v0.3.0` and `v0.4.0` remain on their original commits).
