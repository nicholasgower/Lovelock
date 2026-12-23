# Lovelock on Wii U (Aroma homebrew)

Lovelock builds as a native Wii U homebrew app using devkitPro
(devkitPPC + wut + `wiiu-sdl2`) and ships as an Aroma-compatible
`.wuhb` bundle. The same lifted 16-bit DOS code runs directly on the
Wii U's big-endian PowerPC Espresso; no x86 emulator is involved.

The pipeline is self-contained and needs no emulator.  Cemu 2.6 was used
only during bring-up (on a temporary virtual desktop, with the throwaway test
harness kept outside version control under `work/wiiu_test/`), not by the
build or validation scripts.

## Current status

Validated under Cemu 2.6 on Windows:

- boots from a `.wuhb` into the lifted SimEarth main screen with correct
  EGA-graphics rendering on both TV and GamePad views;
- GamePad View touchscreen input reaches the guest as the mouse: tapping
  **File** opens its dropdown, **Windows** switches the dropdown,
  press-drag-release selects menu items (**File -> New Planet**), tapping
  **Continue** on the copy-protection prompt advances to New Planet setup
  (copy-protection auto-answer from the public fact table works);
- **Plus** (sent through Cemu's keyboard-mapped GamePad profile) opens and
  closes the host overlay (`F9` in the desktop build, which since #25 is the Lovelock
  menu with the settings in it);
- all writes (prefs, logs, `work/`, saves) landed in
  `sd:/wiiu/apps/lovelock/`, never `/vol/content`.

Not yet validated on physical Wii U hardware, or under Cemu: right-stick
pointer movement, `ZR`/`ZL` mouse buttons, software-keyboard text injection
(`Minus`), USB keyboard/mouse input and audio playback.  Treat the build as
a working homebrew bring-up rather than a hardware-certified release.

## Building

### Prerequisites

- **devkitPro Wii U toolchain** in MSYS2: packages `wiiu-dev` and
  `wiiu-sdl2` (devkitPPC, wut, wut-tools, `wiiu-sdl2` and the Wii U SDL2
  headers/libraries). CMake and Ninja must be available in the same MSYS2
  environment.  The scripts default to `DEVKITPRO=/opt/devkitpro` and
  `C:\msys64` on Windows (`SIMEARTH_MSYS2` overrides the MSYS2 root).
- **Python** with capstone + unicorn for the lift step
  (`py -3.14 tools/lift_simearth.py` on Windows; `python3` on Unix).
- **Your own SimEarth DOS files** in a folder containing `SIMEARTH.EXE`,
  `GR.OVL`, `GLOBE.OVL`, `MAP.OVL`, `SIM.OVL`, `SHARED.DAT`/`.NDX`,
  `HCEGAIA.DAT`/`.NDX`, `SIMEARTH.CFG` (and ideally `SIMEARTH.WIN`).
  File matching is case-insensitive; staged copies get uppercase names.
  Never commit game files or a WUHB made from them.

### One-command Windows pipeline

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build_wiiu.ps1 `
  -GameDir "C:\path\to\SimEarth"
```

What it does:

1. lifts `SIMEARTH.EXE` + `*.OVL` if `src/recomp/gen/` is missing (or with
   `-ForceLift`; the pipeline writes `work/wiiu/lift_report.txt` and leaves
   tracked `analysis/lift_report.txt` alone);
2. stages the required game files under `work/wiiu/content/` (gitignored,
   wiped and recreated each run, never embedded unless building the WUHB);
3. cross-compiles with `scripts/build_wiiu.sh` through devkitPro MSYS2
   (`powerpc-eabi-cmake -G Ninja`, Release), producing
   `build/wiiu/Lovelock.elf`, `Lovelock.rpx` and `Lovelock.wuhb`;
4. validates the RPX/WUHB attributes and embedded content names with
   `tools/check_wiiu_build.py`;
5. lays out an Aroma SD-card package:
   - `out/wiiu/wiiu/apps/Lovelock/Lovelock.wuhb`
   - `out/wiiu/wiiu/apps/Lovelock/README.txt`
   - `out/wiiu/Lovelock-WiiU-Aroma.zip` (+ `.sha256`)
   - flat `out/wiiu/Lovelock.wuhb`

Useful switches: `-RpxOnly` (only `Lovelock.rpx`, no content/WUHB/package),
`-NoZip`, `-Jobs N`, `-ForceLift`, `-BuildDir`, `-ContentDir`, `-OutDir`.
`GameDir` defaults to `$env:SIMEARTH_DIR`.

### Manual MSYS2 / Unix-like build

```bash
# once: lift + stage content (PowerShell pipeline does both automatically)
py -3.14 tools/lift_simearth.py --game-dir /path/to/SimEarth \
  --report work/wiiu/lift_report.txt
mkdir -p work/wiiu/content && cp /path/to/SimEarth/{SIMEARTH.EXE,GR.OVL,...} work/wiiu/content/

# build RPX + WUHB (default content dir: work/wiiu/content)
SIMEARTH_WIIU_CONTENT="$PWD/work/wiiu/content" scripts/build_wiiu.sh

# or RPX only
SIMEARTH_WIIU_RPX_ONLY=1 scripts/build_wiiu.sh
```

The MSYS2 shell script sets `DEVKITPRO`/`DEVKITPPC` and PATH itself and
plain `cmake` can also be used directly with the devkitPro toolchain
(`$DEVKITPRO/portlibs/wiiu/bin/powerpc-eabi-cmake -S . -B build/wiiu -G Ninja
-DCMAKE_BUILD_TYPE=Release -DSIMEARTH_WIIU_CONTENT=<dir>
-DSIMEARTH_WIIU_ASSET_DIR=<assets>`).  CMake target `Lovelock` is built as an
RPX automatically; the optional `Lovelock_wuhb` target is only created when
`SIMEARTH_WIIU_CONTENT` points at an existing staged content directory.
WUHB icon/TV/DRC artwork is generated deterministically by
`tools/make_wiiu_art.py` into `work/wiiu/assets/` (project-generated art, not
game assets; never committed as binaries).  The WUHB still builds without
them if no host Python is available, just without custom splash images.

### Validation without an emulator

```powershell
py -3.14 tools\check_wiiu_build.py --selftest
py -3.14 tools\check_wiiu_build.py --rpx build\wiiu\Lovelock.rpx `
  --wuhb build\wiiu\Lovelock.wuhb --zip out\wiiu\Lovelock-WiiU-Aroma.zip
```

The checker verifies the RPX is 32-bit big-endian PowerPC, the WUHB carries
the Lovelock menu metadata (`longname`/`shortname`/author), icon/TV/GamePad
splash images, `/code/root.rpx` and every required SimEarth content name,
and that the Aroma zip contains the identical bundle at
`wiiu/apps/Lovelock/Lovelock.wuhb`.

## Installing on an Aroma Wii U

1. Run the pipeline to produce `out/wiiu/Lovelock-WiiU-Aroma.zip`.
2. Extract it to the root of the Wii U SD card, or copy `out/wiiu/wiiu` to
   the SD root.  The result must be:
   `sd:/wiiu/apps/Lovelock/Lovelock.wuhb` (plus `README.txt`).
3. Boot Aroma.  With the Homebrew on Menu plugin, **Lovelock** appears on
   the Wii U Menu; select it to launch.  (WUHB apps are an Aroma feature;
   legacy Tiramisu/Homebrew Launcher is not supported.)

The game files are embedded read-only in the WUHB at `/vol/content`.  The
WUHB therefore contains copyrighted game data supplied by you — keep it
for personal use and do not redistribute it.

### Writable data layout

A WUHB's `/vol/content` is read-only, so the runtime switches its working
directory to writable storage before boot.  The default probe order is:

1. `sd:/wiiu/apps/lovelock` (`/vol/external01/wiiu/apps/lovelock`);
2. `/vol/save` (title save mount);
3. `work/data` (last-resort fallback if neither mount is writable).

F12 screenshots and planet dashboard exports are refused when that folder also
holds the game files, as it does for a loose RPX by default, because Lovelock
never writes them into the game folder.  To use them, move the game files to a
folder of their own and set `game_dir` to it in the settings file.  This has not
been tested on a Wii U.

On Aroma the first path is where `host.ini`, `logs/lovelock.log`, `work/`
and guest save files (`*.pla`, snapshots, `simearth.win`) are written.  An
explicit `--data-dir`/`RECOMPLAUNCHER_DATA` still overrides the default.
`WHBMountSdCard()` is called at start-up.

## GamePad controls (mouse from the GamePad)

The guest's mouse and keyboard model is unchanged; the Wii U frontend maps
GamePad input onto it through SDL2's Wii U joystick/touch events:

| GamePad input | Guest / host action |
|---|---|
| **Touchscreen** | Absolute pointer + **left mouse button** (tap = click, hold+move = drag, e.g. press-drag-release menus) |
| **Right stick** | Relative pointer movement with deadzone; a white arrow cursor is drawn by the host |
| **ZR** | Left mouse button down/up at the current pointer |
| **ZL** | Right mouse button down/up at the current pointer |
| **A / B / X / Y** | Enter / Escape / Space / Backspace |
| **D-pad** | Arrow keys |
| **L / R** | F1 (guest Help) / Tab |
| **Plus** | Open/close the Lovelock menu with the settings (same as desktop F9) |
| **Minus** | Open the Wii U software keyboard (SWKBD); entered text is converted to DOS CP437 and injected as guest key make/break events |

In the settings overlay, touch/right-stick pointer and A/B/D-pad/L/R navigate
the rows directly.  The host file dialogs are disabled on Wii U, so Save /
Load Planet use SimEarth's own on-screen picker with the guest text box
(use **Minus** for the software keyboard).  The guest renders its 640x350-era
frame aspect-fit inside a 1280x720 Wii U window; SDL's Wii U renderer copies
it to the TV and GamePad (854x480) surfaces.  Touchscreen coordinates are
mapped through the same aspect-fit rectangle.

A physical USB keyboard/mouse is handled through SDL's generic keyboard path
when present (not exercised in the Cemu bring-up).

## Implementation notes

- **Build selectors:** CMake's CafeOS toolchain sets `WIIU`; the project
  links `SDL2` + `wut`, defines `SIMEARTH_USE_SDL2`, and compiles generated
  chunks with `-O1 -w`.  Host-only features remain unchanged for non-Wii U
  builds; Wii U-specific code is guarded by `__WIIU__`.
- **Big-endian safety:** the x86 register unions in `src/recomp/cpu.h` use
  GCC `scalar_storage_order("little-endian")` on big-endian hosts so
  `al/ah/ax/eax` aliases keep x86 layout while every scalar access stays
  numerically correct; `video_write_bmp` writes BMP header integers
  explicitly little-endian.
- **No pthreads / signals:** Wii U builds have no pthread runtime.  The
  BIOS tick/snapshot thread and watchdog are pumped cooperatively from
  `platform_ui_poll` (`tick_pump_once`, `wiiu_watchdog_poll`), reached from
  lifted loop back-edges, blocking input waits and `int16` polls.  Host
  fault signal handlers, the console-tee threads and the SDL crash window
  are skipped; guest/runtime failures still write `work/crash_report.txt`.
- **Time base:** `host_ms`/`host_us` use `OSGetSystemTime` +
  `OSTicksToMilliseconds`/`OSTicksToMicroseconds`; `platform_sleep_ms` uses
  `SDL_Delay`.
- **File dialogs / restart:** `file_dialog.c` reports the native host
  dialog unavailable so the guest picker runs; the settings overlay's
  Restart game action returns an unsupported error on Wii U.
- **Untested/follow-up:** real-hardware validation, performance tuning on
  the 1.24 GHz Espresso, right-stick/ZL/ZR/SWKBD/audio verification, and a
  native Wii U crash/error screen.  The `wuhb` embeds user-supplied game
  content, so no prebuilt game-bearing WUHB belongs in source control or
  release assets.
