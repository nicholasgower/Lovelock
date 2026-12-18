# SimEarthRecomp

A static recompilation of the **DOS release of SimEarth: The Living Planet**
(1990, Maxis) using [pcrecomp](https://github.com/sp00nznet/pcrecomp) — from
the original 16-bit real-mode MZ executable plus its four `.OVL` code overlays
to lifted native C running against a small DOS/BIOS/EGA runtime.

**Status:** end-to-end boot works through the lifted Microsoft C startup,
overlay manager/thunks, configuration/resource loading, EGA mode 10h video,
keyboard and mouse callback handling, animated splash/title screen, and into
the main SimEarth map/planet interface.  The host opens a live interactive window (scaled 640x350 framebuffer, real
keyboard + mouse input) using SDL2 when available or a Win32 GDI window on
MSVC builds, unless `SIMEARTH_HEADLESS=1` is set; BMP snapshots and scripted
input remain for automated tests.  An SDL2 build is verified with MSYS2/MinGW
gcc on Windows and on Linux (WSL2 Ubuntu 24.04 headless smoke plus SDL2 dummy
video/audio driver runs); real Linux desktop output, macOS, alternate display
modes and broader playtest/conformance coverage are follow-up work.  Sound
Mode I (internal PC speaker) is modeled from the game's PIT channel-2/speaker
port writes and streamed as a square wave through winmm waveOut on Windows or
an SDL2 audio callback on non-Windows SDL2 builds (silent stub without SDL2).

## Target and toolchain

| What | Where |
|------|-------|
| Original game files | `C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth` (user-supplied, not committed) |
| Main binary | `SIMEARTH.EXE` — 406,346 bytes, 16-bit real-mode MZ, Microsoft C 1990 |
| Overlay modules | `GR.OVL`, `GLOBE.OVL`, `MAP.OVL`, `SIM.OVL` — code overlays with a custom descriptor/relocation format |
| Toolbox | `C:\Users\steph\Documents\pcrecomp` |
| Python for tools | `py -3.14` (capstone 5.0.7, unicorn 2.1.4; default `python` 3.15 lacks these) |
| Compiler used here | MSVC 19.52 (`scripts\build.ps1` via vcvars64, or CMake VS generator) |

## Build and run

Requirements: Windows or Linux (macOS expected via CMake + SDL2, untested),
Python 3.14 with capstone/unicorn for lifting (or a pre-generated
`src/recomp/gen/`), the pcrecomp checkout, a C compiler, and the original
SimEarth DOS files pointed to by `SIMEARTH_DIR` (default is the path above).
On Linux install a C compiler, CMake/Ninja, `pkg-config` and `libsdl2-dev` for
the interactive SDL2 build (or configure with `-DSIMEARTH_USE_SDL2=OFF` for a
headless build with the silent audio stub).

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

# Linux/WSL2 build with CMake + SDL2 dev package (Ubuntu 24.04 verified)
cmake -S . -B build/wsl -G Ninja -DCMAKE_BUILD_TYPE=Release -DSIMEARTH_USE_SDL2=ON
cmake --build build/wsl
# headless smoke test (game dir uses Linux path under WSL)
python3 tools/smoke_test.py --exe build/wsl/simearth_recomp \
  --game-dir /mnt/c/Users/steph/Documents/emulators/emulators/DOS/roms/SimEarth

# 3. Run
.\build\simearth_recomp.exe --game-dir "C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth"
```

The executable boots the lifted program from the MZ entry into a Win32 window
(an interactive 2x-scaled EGA framebuffer) unless `SIMEARTH_HEADLESS=1` is set.
Closing the window exits cleanly.  Set `SIMEARTH_WATCHDOG=<seconds>` for a
headless/scripted run (the watchdog writes `work/timeout.bmp`, dumps state and
exits with code 3); `work/` and `src/recomp/gen/recomp_*` are local/gitignored.
Headless runs also write `work/exit.bmp` on clean exit.

### Scripted input and diagnostics

| Environment variable | Meaning |
|----------------------|---------|
| `SIMEARTH_DIR` | directory containing `SIMEARTH.EXE` and resource/overlay files |
| `SIMEARTH_WATCHDOG` | seconds before watchdog snapshot/exit (default 0 = wait for window close) |
| `SIMEARTH_HEADLESS` | set to 1 to disable the interactive window and run console/BMP only (also skips audio unless `SIMEARTH_AUDIO` is set) |
| `SIMEARTH_AUDIO` | with `SIMEARTH_HEADLESS=1`, still initialize the audio backend (useful with `SDL_AUDIODRIVER=dummy` in tests) |
| `SIMEARTH_KEYS` | hex key events for INT 16h (`1c0d` = Enter, comma/space separated) |
| `SIMEARTH_KEY_PERIOD` | milliseconds between scripted keys (default 400) |
| `SIMEARTH_MOUSE_SCRIPT` | timed host mouse events `ms:x:y:buttons;...` (buttons bit0 left, bit1 right) |
| `SIMEARTH_SNAP_MS` | periodic BMP snapshot interval in ms (`work/snap_NNN.bmp`) |
| `SIMEARTH_TRACE` | set to 1 for DOS/BIOS/port/dispatch trace output |
| `SIMEARTH_MEMDUMP` | set to 1 to dump `work/mem.bin` on exit |
| `SIMEARTH_DIR` / `--game-dir` | original game directory (also `--exe` for alternate EXE path) |

Quick automated check:

```powershell
py -3.14 tools\smoke_test.py
```

It runs the executable with an Enter + mouse click script, asserts zero dispatch
misses/unhandled services/unhandled ports/stack errors, and verifies a
non-trivial 640x350 BMP snapshot.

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
- Full details: [docs/ANATOMY.md](docs/ANATOMY.md),
  [docs/LIFT.md](docs/LIFT.md), [docs/TESTING.md](docs/TESTING.md),
  [docs/RECON.md](docs/RECON.md), and [docs/ROADMAP.md](docs/ROADMAP.md).

## Layout

```
SimEarthRecomp/
  README.md
  AGENTS.md                notes for agent sessions (paths, commands, rules)
  CMakeLists.txt           host build (MSVC/CMake + generated lift sources)
  docs/
    ANATOMY.md             loader/memory/startup/overlay/INT/port map
    LIFT.md                lift driver, bugs fixed, dispatch-miss workflow
    TESTING.md             smoke/CMake/CPU-selftest/difftest results + limits
    RECON.md               initial binary recon and open questions
    ROADMAP.md             full recomp plan, phase gates, precedents, risks
  analysis/
    lift_misses.txt        tracked promoted dispatch-miss seeds (reproducible lift)
    lift_report.txt        current lift stats/entries/promoted misses
    report.txt             first-pass analyzer output
    symbols.toml           first-pass analyzer symbols
  tools/
    lift_simearth.py       project lift driver -> src/recomp/gen (gitignored)
    smoke_test.py          scripted headless boot/snapshot smoke test
    recon.py               reruns pcrecomp recon into analysis/
  scripts/
    build.ps1              MSVC command-line build (Release optional)
  src/
    main.c                 host harness, scripted input, watchdog/snapshots
    recomp/cpu.c/.h        CPU state and 1 MB guest memory helpers
    recomp/runtime16.c/.h  DOS INT 21h, BIOS, mouse callbacks, overlays, I/O
    recomp/video.c         EGA planar framebuffer, registers, palette, BMP
    recomp/audio.c         PC-speaker square-wave synth (winmm on Windows; SDL2 non-Windows; silent stub without SDL2)
    recomp/gen/            generated lifted C (gitignored; run the driver)
```

## Game data and license

The original SimEarth files are copyrighted and are not tracked here.
`game_data/` and common DOS game extensions are gitignored.  Generated lifted
C is also gitignored and must be regenerated from your own copy of the game.
pcrecomp generic fixes discovered while lifting SimEarth should be upstreamed
with tests where practical; project runtime changes live under `src/recomp/`.
