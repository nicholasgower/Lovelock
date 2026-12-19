# SimEarthRecomp

A static recompilation of the **DOS release of SimEarth: The Living Planet**
(1990, Maxis) using [pcrecomp](https://github.com/sp00nznet/pcrecomp) — from
the original 16-bit real-mode MZ executable plus its four `.OVL` code overlays
to lifted native C running against a small DOS/BIOS/EGA runtime.

**Status:** boots through lifted Microsoft C startup, overlay
manager/thunks, configuration/resource loading, EGA mode 10h video, keyboard
and mouse callbacks, animated splash/title, and into the main SimEarth
map/planet interface.  Implemented and tested: menu dropdowns, map tabs and
controls, Help/Info windows, New Planet setup (including copy-protection
auto-answer from public planetary facts), all eight built-in scenario planets,
Experimental/Average/Hard/Easy toggles, simulation startup, Save Planet,
Load Planet and clean DOS exit.  The host opens a live window sized to the
active display mode's native resolution (2x integer scale, e.g. 1280x700 for
EGA mode 10h) using SDL2 when available or a Win32 GDI window on MSVC builds,
unless `SIMEARTH_HEADLESS=1` is set; BMP snapshots and scripted input remain
for automated tests.  Alternate display modes V (VGA 640x480), Lores EGA
(320x200), Mono EGA/MCGA-mono and Hercules (720x348) are covered headlessly by
`mode_test.py` and interactively (window sizing, resizing, real input) by
`mode_window_smoke.py` on both Windows backends; the reference install lacks
`lcegaIA`/`monoIA`/`tdygaIA` resources, so those modes use temp `--substitute`
HCEGAIA copies and are not full gameplay playthroughs.  Verified builds: MSVC
Release, CMake VS generator, MSYS2 gcc + SDL2, and WSL2 Ubuntu 24.04 SDL2/no-SDL2
builds (headless smoke; WSLg X11/Wayland windows and PulseAudio/dummy/headless
audio runs; `tools/linux_window_smoke.py` full X11 splash/Help/New Planet/
setup/simulation/Quit-Discard and WM_DELETE_WINDOW flow with screenshots and
PulseAudio `RDPSink.monitor` capture of non-silent PC-speaker PCM).  Audio
output is synthesized through winmm waveOut on Windows or an SDL2 audio
callback on non-Windows SDL2 builds (silent stub without SDL2): Sound Mode I
uses the internal PC-speaker square wave, and Sound Modes A/B (AdLib/OPL2 FM),
C (Covox Sound Master AY PSG) and T (Tandy SN76489) now have lightweight
synthesis engines (see `docs/AUDIO.md` for fidelity limits; mode N is silent).
Physical Linux desktop/audio hardware and macOS runs, full alternate-display-
mode playthrough with authentic lores/mono assets and deeper gameplay tool
actions remain follow-up work; see `docs/STATUS.md` and `docs/VIDEO.md`.

## Target and toolchain

| What | Where |
|------|-------|
| Original game files | `SIMEARTH_DIR` (default documented path below; user-supplied, never committed) |
| Main binary | `SIMEARTH.EXE` — 406,346 bytes, 16-bit real-mode MZ, Microsoft C 1990 |
| Overlay modules | `GR.OVL`, `GLOBE.OVL`, `MAP.OVL`, `SIM.OVL` — code overlays with a custom descriptor/relocation format |
| Toolbox | pcrecomp checkout (`PCRECOMP_HOME` or `C:\Users\steph\Documents\pcrecomp`; clone https://github.com/sp00nznet/pcrecomp) |
| Python for tools | `py -3.14` on Windows (capstone 5.0.7, unicorn 2.1.4; Python 3.10+ on Linux) |
| Compiler | MSVC (`scripts\build.ps1` or CMake), gcc/clang + SDL2 for Unix-like hosts |

## Build and run

Requirements: Windows or Linux (macOS should work through CMake + SDL2 but is
untested), Python with capstone/unicorn for lifting (or pre-generated
`src/recomp/gen/`), the pcrecomp checkout, a C compiler, and the original
SimEarth DOS files pointed to by `SIMEARTH_DIR` / `--game-dir` (default on
Windows: `C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth`).
On Linux install a compiler, CMake/Ninja, `pkg-config` and `libsdl2-dev` for
the interactive SDL2 build (or `-DSIMEARTH_USE_SDL2=OFF` for a headless build
with the silent audio stub); install `pulseaudio-utils` (`parec`/`pactl`) for
the WSLg PulseAudio monitor-capture audio scenario.

```powershell
# 1. Lift the resident/overlay code into src/recomp/gen/ (gitignored;
#    also emits validated semantic symbol metadata recomp_symbols.h/.c)
py -3.14 tools/lift_simearth.py

# 2. Build (MSVC build script; add -Release for /O2)
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release

# or CMake / Visual Studio generator (Win32 GDI window if SDL2 not found)
cmake -S . -B build/cmake
cmake --build build/cmake --config Release -- /m

# SDL2 + MinGW/MSYS2 build on Windows (also the intended Linux/macOS path)
$env:PATH = "C:\msys64\ucrt64\bin;$env:PATH"
cmake -S . -B build/sdl -G Ninja ^
  -DCMAKE_C_COMPILER=C:/msys64/ucrt64/bin/gcc.exe ^
  -DCMAKE_PREFIX_PATH=C:/msys64/ucrt64 -DCMAKE_BUILD_TYPE=Release
cmake --build build/sdl

# Linux/WSL2 build with CMake + SDL2 dev package (Ubuntu 24.04 WSLg verified,
# including windowed X11/Wayland, PulseAudio/dummy/headless audio, and the
# interactive X11 + PCM-capture smoke; see docs/TESTING.md)
sudo apt-get update && sudo apt-get install -y pulseaudio-utils   # parec/pactl
cmake -S . -B build/wsl-sdl -G Ninja -DCMAKE_BUILD_TYPE=Release -DSIMEARTH_USE_SDL2=ON
cmake --build build/wsl-sdl -j 24
cmake -S . -B build/wsl-nosdl -G Ninja -DCMAKE_BUILD_TYPE=Release -DSIMEARTH_USE_SDL2=OFF
cmake --build build/wsl-nosdl -j 24
GAME=/mnt/c/Users/steph/Documents/emulators/emulators/DOS/roms/SimEarth
python3 tools/smoke_test.py --exe build/wsl-sdl/simearth_recomp --game-dir "$GAME"
python3 tools/smoke_test.py --exe build/wsl-nosdl/simearth_recomp --game-dir "$GAME"
# WSLg X11 interactive flow + WM_DELETE close + PulseAudio monitor capture
# (screenshots/log/audio under work/linux_smoke/<scenario>/)
python3 tools/linux_window_smoke.py --exe build/wsl-sdl/simearth_recomp --game-dir "$GAME"
python3 tools/linux_window_smoke.py --exe build/wsl-sdl/simearth_recomp \
  --game-dir "$GAME" --only flow --capture-audio --verbose

# 3. Run
.\build\simearth_recomp.exe --game-dir "C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth"
```

`PCRECOMP_HOME` (or `PCRECOMP`) overrides the pcrecomp location for the lift
driver.  The executable boots the lifted program from the MZ entry into an
interactive framebuffer window scaled to the active video mode unless
`SIMEARTH_HEADLESS=1` is set.
Closing the window exits cleanly.  Set `SIMEARTH_WATCHDOG=<seconds>` for a
headless/scripted run (the watchdog writes `work/timeout.bmp`, dumps state and
exits with code 3); `work/` and `src/recomp/gen/recomp_*` are local/gitignored.
Headless clean exits write `work/exit.bmp`.

### Controls

- **Mouse (primary):** left click buttons/tabs/fields; top menus are
  press-drag-release: press the title to open the dropdown, drag to an item,
  release to select; releasing on the title closes it.  Right-side Edit /
  Globe / Info buttons and title-bar zoom work as in DOSBox.
- **Keyboard:** typing in file dialogs and Enter/Escape navigation work;
  key events are delivered as hardware INT 09h IRQs to the guest hook
  (`1692:071A`) including loop back-edge polling during spin-waits; scripted
  keys use scancode/ASCII AX words (`1c0d` = Enter).
- Copy-protection prompts from New Planet/Load Planet are auto-answered from
  the public planetary fact table; pressing Continue with nothing entered
  proceeds.

### Scripted input and diagnostics

| Environment variable | Meaning |
|----------------------|---------|
| `SIMEARTH_DIR` / `--game-dir` | directory containing `SIMEARTH.EXE` and resource/overlay files (`--exe` overrides EXE path) |
| `SIMEARTH_WATCHDOG` | seconds before watchdog snapshot/exit (default 0 = wait for window close) |
| `SIMEARTH_HEADLESS` | set to 1 to disable the interactive window and run console/BMP only |
| `SIMEARTH_AUDIO` | with `SIMEARTH_HEADLESS=1`, still initialize audio (`SDL_AUDIODRIVER=dummy` in tests) |
| `SIMEARTH_TIME_SCALE` | optional integer guest BIOS/INT 08 timer accelerator for automated tests (1 = normal, 4 used by real-window tests; wall-clock scripted input is unchanged) |
| `SIMEARTH_VOLUME` | host master output volume, integer 0..100 (clamped; default 100); scales final mixed PCM for all sound modes without changing guest audio |
| `SIMEARTH_MUTE` | host master mute, `1` or `0` (default 0); overrides `SIMEARTH_VOLUME` |
| `SIMEARTH_KEYS` / `SIMEARTH_KEY_PERIOD` | periodic hex key list (delivered as INT 09h hardware key events, `1c0d` = Enter) and period ms |
| `SIMEARTH_TICK_BUDGET` | optional `recomp_tick` loop back-edge poll budget override (default 8192; test knob) |
| `SIMEARTH_KEY_SCRIPT` | absolute-time keys `ms:key;...` (hex AX word) |
| `SIMEARTH_MOUSE_SCRIPT` | timed host mouse events `ms:x:y:buttons;...` (buttons bit0 left, bit1 right) |
| `SIMEARTH_SNAP_SCRIPT` | named snapshots `ms:name;...` -> `work/snap_<name>.bmp` |
| `SIMEARTH_SNAP_MS` | periodic BMP snapshot interval in ms (`work/snap_NNN.bmp`) |
| `SIMEARTH_TRACE` | set to 1 for DOS/BIOS/port/dispatch/input trace output |
| `SIMEARTH_MEMDUMP` | set to 1 to dump `work/mem.bin` on exit |
| `SIMEARTH_SAVE_BACKUPS` | host backups of existing cwd `.pla` saves before guest overwrite (default enabled; set to `0` to disable) |
| `SIMEARTH_BACKUP_DIR` | override backup directory (default `work/backups/`; created on demand) |

Quick automated checks:

```powershell
py -3.14 tools\check_symbols.py       # validate curated catalog + emitted metadata against src/recomp/gen (after lift)
py -3.14 tools\check_symbols.py --selftest   # game-free positive/negative metadata drift checks
py -3.14 tools\smoke_test.py
py -3.14 tools\real_window_smoke.py                 # Windows interactive desktop, Win32/SDL2
py -3.14 tools\mode_window_smoke.py                 # interactive E/V/e/M/m/H modes, Win32/SDL2
py -3.14 tools\playtest.py            # 28 scenarios, parallel by default (~87-91 s at --jobs 8)
py -3.14 tools\playtest.py --jobs 1   # sequential
py -3.14 tools\run_video_selftest.py
py -3.14 tools\run_runtime_selftest.py
py -3.14 tools\mode_test.py
py -3.14 tools\error_config_test.py
py -3.14 tools\save_backup_test.py   # automatic cwd .pla backup before overwrite
py -3.14 tools\audio_test.py
py -3.14 tools\save_format.py --selftest
py -3.14 tools\conformance.py run --scenario all --check  # Windows + DOSBox 0.74-3; static-chrome gate
```

See `docs/PLAYTEST.md`, `docs/CONFORMANCE.md`, `docs/TESTING.md`,
`docs/GUEST_ABI.md` and `docs/SAVE_FORMAT.md` for scenario details, runtime
ABI/save-format contracts, real-window input/save/load/resize/close results,
and limits.

### Semantic symbol catalog, emitted metadata and module map (Phase 6.1)

`analysis/semantic_symbols.toml` is a tracked, hand-curated catalog layer on
top of the analyzer's address-only `analysis/symbols.toml`: semantic names,
modules, `CS:IP`/linear addresses, lifted-entry extents where known, guest
calling conventions, confidence/evidence, and key config/sound/video/input/
overlay globals.  `tools/lift_simearth.py` validates the catalog against the
lift and emits deterministic generated metadata under `src/recomp/gen/`
(gitignored): `recomp_symbols.h` with stable `SIMEARTH_SYM_*`/`RECOMP_SYM_*`
constants plus `recomp_symbols.c` with module/symbol tables and
`recomp_symbol_*` linear/seg:off/id/overlay/module lookup helpers.
`src/recomp/runtime16.c` uses those generated constants for the MZ entry
state, overlay descriptor table/count and copy-protection caller/compare
identities; default behavior is unchanged.  `docs/MODULES.md` maps feature
areas (startup/CRT, overlay manager, config, DOS/INT/BDA, video, input, audio,
New Planet/UI, save/load/snapshot, simulation/timers) to catalog entries and
marks safe hook points versus internal helpers.  `tools/check_symbols.py`
validates catalog entries against generated dispatch/prototypes and the lift
report, verifies emitted IDs/addresses/modules/sizes and runtime-referenced
symbols resolve, and its `--selftest` covers stale catalog/generated output
and missing-gen negatives (88 functions = 60 resident + 28 overlay, 32 data
entries, 22 host hook symbols, 10 modules, 120 emitted symbols).  Guest ABI
and save-format contracts are in `docs/GUEST_ABI.md` and
`docs/SAVE_FORMAT.md`.  The opt-in enhancement hook layer, pilot off-by-default
enhancements and remaining broader drift checks are still Phase 6.1 work.

### Release verification and packaging

Version `0.3.0` (matching `CMakeLists.txt` and `CHANGELOG.md`) has a one-shot
verification script for local checkouts with user-supplied game files:

```powershell
# lift -> symbol check -> Release build -> repo audit -> headless smoke (+ optional full tests)
powershell -ExecutionPolicy Bypass -File scripts\verify_release.ps1 `
  --game-dir "C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth"
# same via environment variable
$env:SIMEARTH_DIR = "C:\path\to\SimEarth"
powershell -ExecutionPolicy Bypass -File scripts\verify_release.ps1 --full-tests

# inspect / build a clean source-only release zip under out/release/
powershell -ExecutionPolicy Bypass -File scripts\package_release.ps1 --dry-run
powershell -ExecutionPolicy Bypass -File scripts\package_release.ps1
```

Release artifacts contain only tracked project source/docs/tooling (no game
data, generated `src/recomp/gen`, `work/`, build outputs or compiled binaries),
because game files and lifted output are derivative/user-supplied.  GitHub
hosted CI (`repo-hygiene.yml`) runs game-free Python/PowerShell syntax,
lift-table/video/runtime selftests, `save_format.py --selftest`, audit and a
packaging dry run; full lift/check_symbols/build/smoke verification runs locally or through
the manual self-hosted workflow `.github/workflows/release-verify-selfhosted.yml`
with a game dir on the runner.  Fresh-clone steps, versioning/tagging,
artifact contents, the release checklist and hosted-CI limitations are in
[docs/RELEASE.md](docs/RELEASE.md).

## What the recon/lift found

- `SIMEARTH.EXE`: MZ header 0x5200 bytes, 5,115 relocations, entry `29D9:035F`
  (linear `0x2A0EF`), initial `SS:SP = 5E8D:1400`, DGROUP `0x5169`.
- Overlay descriptors live in segment `29D9` (`089E` count, `08A2` table,
  16-byte entries); 29 active descriptors load code sections from the four
  `.OVL` files at fixed base segments.  Resident thunks at `0x2AA14..0x2AD16`
  are lifted to `overlay_load(cpu, idx); target(cpu);`.
- The lifted startup runs the original Microsoft C CRT, parses
  `SIMEARTH.CFG`, opens the resource `.DAT`/`.NDX` and `.WIN` files, programs
  EGA mode 10h (640x350, 16-colour planar), installs INT 08/09/24/33 vectors
  and the mouse function `0Ch` event handler, loads overlays, and displays the
  title and planet/map interface.
- Latest lift: 1,552 functions (1,253 resident + 299 overlay), 21 chunks,
  0 lift errors, 5 unresolved dynamic far stubs never hit on tested paths.
- Full details: [docs/ANATOMY.md](docs/ANATOMY.md),
  [docs/LIFT.md](docs/LIFT.md), [docs/TESTING.md](docs/TESTING.md),
  [docs/PLAYTEST.md](docs/PLAYTEST.md),
  [docs/CONFORMANCE.md](docs/CONFORMANCE.md),
  [docs/MODULES.md](docs/MODULES.md), [docs/GUEST_ABI.md](docs/GUEST_ABI.md),
  [docs/SAVE_FORMAT.md](docs/SAVE_FORMAT.md),
  [docs/RECON.md](docs/RECON.md), [docs/ROADMAP.md](docs/ROADMAP.md) and
  [docs/STATUS.md](docs/STATUS.md).

## Layout

```
SimEarthRecomp/
  README.md, AGENTS.md, LICENSE, NOTICE, CHANGELOG.md
  CMakeLists.txt           host build (MSVC/CMake + generated lift sources)
  docs/
    ANATOMY.md             loader/memory/startup/overlay/INT/port map
    LIFT.md                lift driver, bugs fixed, dispatch-miss workflow
    GUEST_ABI.md           lifted CPU/memory/calling conventions, runtime hooks
    SAVE_FORMAT.md         .pla header/chunks and .pcx snapshot format rules
    TESTING.md             verification results and limits
    PLAYTEST.md            scripted playtest suite
    CONFORMANCE.md         DOSBox 0.74-3 reference comparisons
    VIDEO.md, IRQ.md       video HAL, alternate modes, IRQ/timer notes
    AUDIO.md               sound-mode letters, ports, driver ISR audit
    MODULES.md             curated module/feature map, hook safety, open questions
    STATUS.md              current completion snapshot / open items
    RECON.md               initial binary recon and open questions
    RELEASE.md             release verification, packaging, checklist, CI limits
    ROADMAP.md             full recomp plan, phase gates, precedents, risks
  analysis/
    lift_misses.txt        tracked promoted dispatch-miss seeds (reproducible lift)
    lift_report.txt        current lift stats/entries/promoted misses
    semantic_symbols.toml  curated semantic functions/data/host hooks (Phase 6.1 prep)
    report.txt, symbols.toml, CATALOG.md  analyzer outputs (symbols.toml range-only)
  tools/
    lift_simearth.py       project lift driver -> src/recomp/gen (gitignored)
    symbol_metadata.py     emit/validate curated catalog metadata -> recomp_symbols.h/.c
    check_symbols.py       validate catalog + emitted metadata against generated lift output (+ --selftest drift cases)
    smoke_test.py          scripted headless boot/snapshot smoke test
    playtest.py            28-scenario parallel scripted UI/gameplay/planets/modes/save/snapshot/IRQ/quit suite
    conformance.py         DOSBox 0.74-3 reference capture/compare harness
    error_config_test.py   config/resource/read-only error edge-case suite
    audio_test.py          sound-mode config/port/ISR + offline synth test suite
    audio_unit.c           deterministic offline synth buffer/WAV harness
    mode_test.py, run_video_selftest.py, video_selftest.c, recon.py
    run_runtime_selftest.py, runtime_selftest.c  DOS/BIOS/mouse/video/timer
                           runtime unit selftests (game-free, MSVC + gcc)
    real_mouse_smoke.py    interactive-window real-mouse regression test
    real_window_smoke.py   real OS window input/save/load/resize/close QA suite
    mode_window_smoke.py   interactive display-mode window size/resize/input test
    linux_window_smoke.py  WSLg X11 XSendEvent+XTEST interactive flow/close +
                           PulseAudio monitor PC-speaker capture/measurement
    test_lift_tables.py    unit check for overlay jump-table discovery
    save_format.py         read-only .pla/.pcx validator/inspector (+ selftest)
  scripts/
    build.ps1              MSVC command-line build (Release optional)
    verify_release.ps1     lift/check_symbols/build/audit/smoke (+full/desktop tests/package) gate
    package_release.ps1    clean source-only release zip + sha256 + manifest
  src/
    main.c                 host harness, scripted input, watchdog/snapshots
    recomp/cpu.c/.h        CPU state and 1 MB guest memory helpers
    recomp/runtime16.c/.h  DOS INT 21h, BIOS, mouse callbacks, overlays, I/O
    recomp/ui_geometry.h   pure window-client / guest-pixel mapping helpers
    recomp/video.c         EGA planar framebuffer, registers, palette, BMP
    recomp/bios_font.h     embedded IBM VGA 8x8/8x14/8x16 ROM glyphs
    recomp/audio.c         speaker + OPL2/AY/SN76489 synth (winmm/SDL2/stub)
    recomp/gen/            generated lifted C + recomp_symbols.h/.c (gitignored; run the driver)
```

## Game data and license

The original SimEarth files are copyrighted by their rights holders and are
not tracked here.  `game_data/` and common DOS game extensions are gitignored.
Generated lifted C is also gitignored and must be regenerated from your own
copy of the game.  Project code is MIT-licensed (see `LICENSE`); pcrecomp
runtime/tooling is MIT by sp00nz (see `NOTICE`).  `src/recomp/bios_font.h`
contains standard IBM VGA ROM font glyph tables for text-mode compatibility;
the copy-protection auto-answer table contains public astronomical values from
the SimEarth manual's Appendix C (Venus/Earth/Mars facts), not manual prose.
pcrecomp generic fixes discovered while lifting SimEarth should be upstreamed
with tests where practical; project runtime changes live under `src/recomp/`.
