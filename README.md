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
Load Planet and clean DOS exit.  The host opens a live 2x-scaled window using
SDL2 when available or a Win32 GDI window on MSVC builds, unless
`SIMEARTH_HEADLESS=1` is set; BMP snapshots and scripted input remain for
automated tests.  Verified builds: MSVC Release, CMake VS generator, MSYS2
gcc + SDL2, and WSL2 Ubuntu 24.04 SDL2/no-SDL2 builds (headless smoke, WSLg
X11/Wayland windows and PulseAudio/dummy/headless audio runs, plus
`tools/linux_window_smoke.py`: full X11 splash/Help/New Planet/setup/
simulation/Quit-Discard and WM_DELETE_WINDOW flow with screenshots, and
PulseAudio `RDPSink.monitor` capture of the non-silent Sound Mode I
PC-speaker PCM).  Sound Mode I (internal PC speaker) is synthesized through
winmm waveOut on Windows or an SDL2 audio callback on non-Windows SDL2 builds
(silent stub without SDL2); Sound Modes A/B/C/T (AdLib/SB/Covox/Tandy) boot
cleanly with port/ISR models but no synthesis yet.  Physical Linux
desktop/audio hardware and macOS runs, alternate display-mode playthrough and
deeper gameplay tool actions remain follow-up work; see `docs/STATUS.md`.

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
# 1. Lift the resident/overlay code into src/recomp/gen/ (gitignored)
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
interactive 2x-scaled EGA framebuffer unless `SIMEARTH_HEADLESS=1` is set.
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
  scripted keys use scancode/ASCII AX words (`1c0d` = Enter).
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
| `SIMEARTH_KEYS` / `SIMEARTH_KEY_PERIOD` | periodic hex key list for INT 16h (`1c0d` = Enter) and period ms |
| `SIMEARTH_KEY_SCRIPT` | absolute-time keys `ms:key;...` (hex AX word) |
| `SIMEARTH_MOUSE_SCRIPT` | timed host mouse events `ms:x:y:buttons;...` (buttons bit0 left, bit1 right) |
| `SIMEARTH_SNAP_SCRIPT` | named snapshots `ms:name;...` -> `work/snap_<name>.bmp` |
| `SIMEARTH_SNAP_MS` | periodic BMP snapshot interval in ms (`work/snap_NNN.bmp`) |
| `SIMEARTH_TRACE` | set to 1 for DOS/BIOS/port/dispatch/input trace output |
| `SIMEARTH_MEMDUMP` | set to 1 to dump `work/mem.bin` on exit |

Quick automated checks:

```powershell
py -3.14 tools\smoke_test.py
py -3.14 tools\real_window_smoke.py                 # Windows interactive desktop, Win32/SDL2
py -3.14 tools\playtest.py            # 15 scenarios, parallel by default (~56 s at --jobs 8)
py -3.14 tools\playtest.py --jobs 1   # sequential
py -3.14 tools\run_video_selftest.py
py -3.14 tools\mode_test.py
py -3.14 tools\error_config_test.py
py -3.14 tools\audio_test.py
py -3.14 tools\conformance.py run --scenario all   # Windows + DOSBox 0.74-3
```

See `docs/PLAYTEST.md`, `docs/CONFORMANCE.md` and `docs/TESTING.md` for
scenario details, real-window input/save/load/resize/close results, and
limits.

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
- Latest lift: 1,386 functions (1,088 resident + 298 overlay), 19 chunks,
  0 lift errors, 7 unresolved dynamic far stubs never hit on tested paths.
- Full details: [docs/ANATOMY.md](docs/ANATOMY.md),
  [docs/LIFT.md](docs/LIFT.md), [docs/TESTING.md](docs/TESTING.md),
  [docs/PLAYTEST.md](docs/PLAYTEST.md),
  [docs/CONFORMANCE.md](docs/CONFORMANCE.md),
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
    TESTING.md             verification results and limits
    PLAYTEST.md            scripted playtest suite
    CONFORMANCE.md         DOSBox 0.74-3 reference comparisons
    VIDEO.md, IRQ.md       video HAL, alternate modes, IRQ/timer notes
    AUDIO.md               sound-mode letters, ports, driver ISR audit
    STATUS.md              current completion snapshot / open items
    RECON.md               initial binary recon and open questions
    ROADMAP.md             full recomp plan, phase gates, precedents, risks
  analysis/
    lift_misses.txt        tracked promoted dispatch-miss seeds (reproducible lift)
    lift_report.txt        current lift stats/entries/promoted misses
    report.txt, symbols.toml, CATALOG.md  analyzer outputs
  tools/
    lift_simearth.py       project lift driver -> src/recomp/gen (gitignored)
    smoke_test.py          scripted headless boot/snapshot smoke test
    playtest.py            15-scenario parallel scripted UI/planets/modes/save/snapshot/quit suite
    conformance.py         DOSBox 0.74-3 reference capture/compare harness
    error_config_test.py   config/resource/read-only error edge-case suite
    audio_test.py          sound-mode config/port/ISR test suite
    mode_test.py, run_video_selftest.py, video_selftest.c, recon.py
    real_mouse_smoke.py    interactive-window real-mouse regression test
    real_window_smoke.py   real OS window input/save/load/resize/close QA suite
    linux_window_smoke.py  WSLg X11 XSendEvent+XTEST interactive flow/close +
                           PulseAudio monitor PC-speaker capture/measurement
    test_lift_tables.py    unit check for overlay jump-table discovery
  scripts/
    build.ps1              MSVC command-line build (Release optional)
  src/
    main.c                 host harness, scripted input, watchdog/snapshots
    recomp/cpu.c/.h        CPU state and 1 MB guest memory helpers
    recomp/runtime16.c/.h  DOS INT 21h, BIOS, mouse callbacks, overlays, I/O
    recomp/video.c         EGA planar framebuffer, registers, palette, BMP
    recomp/bios_font.h     embedded IBM VGA 8x8/8x14/8x16 ROM glyphs
    recomp/audio.c         PC-speaker synth (winmm / SDL2 / silent stub)
    recomp/gen/            generated lifted C (gitignored; run the driver)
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
