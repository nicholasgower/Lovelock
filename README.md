# Lovelock

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

A static recompilation of the **DOS release of SimEarth: The Living Planet**
(1990, Maxis) using [pcrecomp](https://github.com/sp00nznet/pcrecomp) — from
the original 16-bit real-mode MZ executable plus its four `.OVL` code overlays
to lifted native C running against a small DOS/BIOS/EGA runtime.

## How to play

Lovelock does not include SimEarth or lifted game code.  You need your own
legal copy of the 1990 DOS release in a folder containing `SIMEARTH.EXE`, the
four `.OVL` files, `SHARED.DAT`/`.NDX`, `HCEGAIA.DAT`/`.NDX`, and
`SIMEARTH.CFG` (all-uppercase or all-lowercase filenames are accepted; the
setup step copies them into a canonical uppercase layout under `{data}`).

- **RecompLauncher (Windows/Linux x64):** install the release, choose your
  SimEarth folder in Easy Setup, and press Play.  Setup lifts and compiles
  Lovelock locally on first run and after each update; later starts print
  `progress 1 Already built` and launch immediately.  No network access or
  system compiler is needed.
- **Linux needs** an x64 system with glibc 2.17 or newer (not Alpine), and X11 or
  Wayland.  If the AppImage does not start because FUSE is missing,
  run it with `--appimage-extract-and-run`, or use the tarball.
- **After an update**, open Lovelock and press Build again.  Your saves and
  settings stay.
- **Manual release use:** extract a build archive and run
  `Lovelock.exe --prepare --game="C:\path\to\SimEarth" --data="C:\path\to\LovelockData"`
  (or `./Lovelock --prepare --game=... --data=...` on Linux), then
  `Lovelock.exe --play "C:\path\to\LovelockData\build" --data="C:\path\to\LovelockData"`.
  The same shipped `Lovelock` bootstrap is always the program you start; the
  locally built program lives under `{data}/build`.
- **Graphical builder menu:** double-clicking the extracted `Lovelock`
  (opening it outside a terminal with no arguments) opens a 640x400
  pixel-style builder window on Windows/Linux: pick your SimEarth DOS folder
  (live 10-file required-file checklist), choose the data folder (defaults to
  `%LOCALAPPDATA%\Lovelock` or `~/.local/share/Lovelock`), watch the progress
  bar and build log, then press **Play Lovelock** to launch the built game.
  The menu hides while the game runs and returns when it exits.  `--gui`
  forces the menu from a terminal; CLI `--prepare`/`--play`/RecompLauncher
  invocations are unchanged.  Details are in [docs/BUILDER.md](docs/BUILDER.md).
- **From source:** see [Build and run](#build-and-run) below; this is the
  development path and writes the lifted program to `build/Lovelock(.exe)`.

**Status:** boots through lifted Microsoft C startup, overlay
manager/thunks, configuration/resource loading, EGA mode 10h video, keyboard
and mouse callbacks, animated splash/title, and into the main SimEarth
map/planet interface.  Implemented and tested: menu dropdowns, map tabs and
controls, Help/Info windows, New Planet setup (including copy-protection
auto-answer from public planetary facts), all eight built-in scenario planets,
Experimental/Average/Hard/Easy toggles, simulation startup, Save Planet,
Load Planet and clean DOS exit.  The host opens a live window sized to the
active display mode's native resolution (2x integer scale, e.g. 1280x700 for
EGA mode 10h) using SDL2, or Win32 GDI in Windows builds made without SDL2,
unless `SIMEARTH_HEADLESS=1` is set; BMP snapshots and scripted input remain
for automated tests.  Resizing that window larger keeps the DOS-sized header
buttons/menus and instead expands SimEarth's virtual EGA canvas so the gray
desktop workspace grows and the cyan header stretches across the full top
width (with EGA-plane limits falling back to a higher physical scale); live
resizes migrate the existing framebuffer and font/UI cache.  Host-only QOL
options add `--scale auto|1|2|3|fit`, display filters and a 4:3 aspect
(`--display-filter`, `--display-aspect`, `--display-scaling`) with fine CRT,
brightness and gamma controls,
`--fullscreen`/`--windowed`, Alt+Enter/F11 fullscreen toggling, F12 host PNG
screenshots under `work/`, focus-loss input release, layout-aware
Win32/SDL2 keyboard text + physical scan translation, optional host key
remapping (`--keymap FILE`/`SIMEARTH_KEYMAP`/prefs `keymap`), and a separate
host prefs file plus forwarded `--volume`/`--mute`/`--save-backups`
preferences (default behavior remains the authentic 2x/1x windowed path; see
[docs/QOL.md](docs/QOL.md)).  **F9** opens a menu with pause, save,
load, guide pages, restart and quit, and Ctrl+F9 the **settings overlay**
([docs/OVERLAY.md](docs/OVERLAY.md)) shows every host option in described tabs,
persists changes to host prefs while marking CLI/env-locked rows, applies
hot-swappable settings live, and confirms before a clean self-relaunch
Restart game for restart-required options.  An opt-in, default-off extension/hook layer
adds typed host-boundary hooks and two pilot features: `--enhance guest-trace`
(named curated guest-function entry diagnostics from generated symbol metadata)
and `--enhance mute-focus` (host audio mute on window focus loss); see
[docs/ENHANCEMENTS.md](docs/ENHANCEMENTS.md).  With no `--enhance` / env / prefs
selection the layer is completely inert (no extra output/state/saves).
Unexpected host faults, nonzero DOS termination, guest R6000/R6001 runtime
errors and fatal runtime validation failures are handled by a crash-report
boundary and error window (Copy report / Open GitHub Issue, nothing
auto-submitted) with a bounded console tee and `work/crash_report.txt`; see
[docs/CRASH.md](docs/CRASH.md).  Alternate display modes V (VGA 640x480), Lores EGA
(320x200), Mono EGA/MCGA-mono, Hercules (720x348), Tandy (320x200) and MCGA
mode 13h (320x200) are covered headlessly by `mode_test.py`; the first six are
also covered interactively (window sizing, resizing, real input) by
`mode_window_smoke.py` on both Windows backends, and Tandy/mode 13h are
opt-in (`--only T,2`) and passed on Win32 GDI (SDL2 T/2 not re-run).  The
reference install lacks
`lcegaIA`/`monoIA`/`tdygaIA` resources.  Default behavior is unchanged (blank
or font-loader abort in those modes); the explicit
`--substitute-resources` option (or `SIMEARTH_SUBSTITUTE_RESOURCES=1`, used by
`mode_test.py --substitute`) serves documented fallback resources from a
private temp dir — `HCEGAIA` byte copies for lcegaIA/monoIA, plus a synthetic
tdygaIA with embedded IBM BIOS 8x8 fallback fonts, a blank 16 KiB tile block
and a placeholder palette — never touching the original game dir.  Those
fallbacks are not authentic alternate-mode artwork/fonts and are not full
gameplay playthroughs.  Verified builds: MSVC
Release, CMake VS generator, MSYS2 gcc + SDL2, and WSL2 Ubuntu 24.04 SDL2/no-SDL2
builds (headless smoke; WSLg X11/Wayland windows and PulseAudio/dummy/headless
audio runs; `tools/linux_window_smoke.py` 8/8 X11 scenarios covering
splash/Help/New Planet/setup/simulation/Quit-Discard, WM_DELETE_WINDOW,
host CLI/prefs/keymap/enhancement flags, Save-with-typing complete `.pla` +
Load, resized coordinate mapping, keymap/focus-loss input release,
mute-focus/guest-trace, screenshots and PulseAudio `RDPSink.monitor` capture
of non-silent PC-speaker PCM).  Audio
output is synthesized through winmm waveOut on Windows or an SDL2 audio
callback on non-Windows SDL2 builds (silent stub without SDL2).  By default the
host upgrades the original config's Sound Mode I (internal PC speaker) to
AdLib/OPL2 A, the highest-fidelity option the original build produces; Sound
Mode I (PC-speaker square wave, with ultrasonic rest events rendered as
silence), Sound Modes A/B (AdLib/OPL2 FM), C (Covox Sound Master AY PSG) and T
(Tandy SN76489) have synthesis engines (see `docs/AUDIO.md` for fidelity
limits; mode N is silent).  `--sound config` honors `SIMEARTH.CFG` verbatim
and `--sound pc` forces the PC speaker.
Physical Linux desktop/audio hardware and macOS runs, full alternate-display-
mode playthrough with authentic lores/mono assets and deeper gameplay tool
actions remain follow-up work; see `docs/STATUS.md` and `docs/VIDEO.md`.

## Target and toolchain

| What | Where |
|------|-------|
| Original game files | `SIMEARTH_DIR` (user-supplied, never committed) |
| Main binary | `SIMEARTH.EXE` — 406,346 bytes, 16-bit real-mode MZ, Microsoft C 1990 |
| Overlay modules | `GR.OVL`, `GLOBE.OVL`, `MAP.OVL`, `SIM.OVL` — code overlays with a custom descriptor/relocation format |
| Toolbox | pcrecomp checkout (`PCRECOMP_HOME` or `C:\Users\steph\Documents\pcrecomp`; clone https://github.com/sp00nznet/pcrecomp) |
| Python for tools | `py -3.14` on Windows (capstone 5.0.7, unicorn 2.1.4; Python 3.10+ on Linux) |
| Compiler | MSVC (`scripts\build.ps1` or CMake) or MinGW gcc on Windows, gcc/clang for Unix-like hosts; all with SDL2 |
| Wii U / Aroma | devkitPro `wiiu-dev` + `wiiu-sdl2` (devkitPPC/wut/SDL2) with MSYS2 CMake/Ninja; one-command pipeline `scripts\build_wiiu.ps1`; see [docs/WIIU.md](docs/WIIU.md) |

## Build and run

Requirements: Windows or Linux (macOS builds as `Lovelock.app`, but the game has
not been run there yet; see [docs/MACOS.md](docs/MACOS.md)), Python with capstone/unicorn for lifting (or pre-generated
`src/recomp/gen/`), the pcrecomp checkout, a C compiler, and the original
SimEarth DOS files.  Name their folder with `SIMEARTH_DIR` or `--game-dir`, or
choose it in the [setup window](docs/QOL.md#first-run-setup) at the first start.
On Linux install a compiler, CMake/Ninja, `pkg-config` and `libsdl2-dev` for
the interactive SDL2 build (or `-DSIMEARTH_USE_SDL2=OFF` for a headless build
with the silent audio stub); install `pulseaudio-utils` (`parec`/`pactl`) for
the WSLg PulseAudio monitor-capture audio scenario.  Headless DOSBox
conformance (`tools/conformance.py`) additionally uses dosbox-automation
0.85.1 (default `C:\Users\steph\Documents\tools\dosbox-automation\dosbox.exe`,
or `SIMEARTH_DOSBOX_AUTOMATION`); it runs with SDL dummy video/audio drivers
and its loopback REST API, without opening a window.

```powershell
# 1. Lift the resident/overlay code into src/recomp/gen/ (gitignored;
#    also emits validated semantic symbol metadata recomp_symbols.h/.c)
py -3.14 tools/lift_simearth.py

# 2. Build (MSVC build script; add -Release for /O2).  Get the pinned SDL2 once.
#    -Gdi builds the Win32 GDI window instead: no SDL2, but no gamepads either.
py -3.14 scripts\get_sdl_windows.py
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release

# or CMake / Visual Studio generator (-DSIMEARTH_USE_SDL2=OFF: Win32 GDI window)
cmake -S . -B build/cmake
cmake --build build/cmake --config Release -- /m

# SDL2 + MinGW/MSYS2 build on Windows (also the Linux path)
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
python3 tools/smoke_test.py --exe build/wsl-sdl/Lovelock --game-dir "$GAME"
python3 tools/smoke_test.py --exe build/wsl-nosdl/Lovelock --game-dir "$GAME"
# ARM64 Linux: use the linux-arm64 or linux-arm64-cross preset, see docs/ARM64.md
# macOS: use the macos preset, see docs/MACOS.md
# WSLg X11 interactive flow + WM_DELETE close + PulseAudio monitor capture
# (screenshots/log/audio under work/linux_smoke/<scenario>/)
python3 tools/linux_window_smoke.py --exe build/wsl-sdl/Lovelock --game-dir "$GAME"
python3 tools/linux_window_smoke.py --exe build/wsl-sdl/Lovelock \
  --game-dir "$GAME" --only flow --capture-audio --verbose
# host CLI/prefs/keymap/enhancement checks, Save/Load/resize, and real X11
# prefs/keymap/mute-focus/guest-trace windows (default order runs all 8:
# flow,modal_close,audio,host,save,load,resize,qol; F11/fullscreen stays
# Windows-validated because rootless WSLg Xwayland drops fullscreen)
python3 tools/linux_window_smoke.py --exe build/wsl-sdl/Lovelock \
  --game-dir "$GAME" --only host,qol --verbose
python3 tools/linux_window_smoke.py --exe build/wsl-sdl/Lovelock \
  --game-dir "$GAME" --only save,load,resize --verbose

# 3. Run
.\build\Lovelock.exe --game-dir "C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth"

# Host-only QOL options (default run remains the authentic 2x path)
.\build\Lovelock.exe --game-dir "C:\...\SimEarth" --scale fit --fullscreen
.\build\Lovelock.exe --help
.\build\Lovelock.exe --version
.\build\Lovelock.exe --game-dir "C:\...\SimEarth" `
  --scale 2 --windowed --volume 70 --mute --save-backups `
  --prefs work\host.ini --keymap work\keys.map

# Explicit fallback IA resources for missing lcegaIA/monoIA/tdygaIA
.\build\Lovelock.exe --game-dir "C:\...\SimEarth" --substitute-resources

# Opt-in enhancements (default off; docs/ENHANCEMENTS.md)
.\build\Lovelock.exe --game-dir "C:\...\SimEarth" --enhance guest-trace
.\build\Lovelock.exe --game-dir "C:\...\SimEarth" --enhance mute-focus
# env/prefs equivalents: SIMEARTH_ENHANCE=guest-trace or host.ini `enhance = ...`
```

### Wii U / Aroma homebrew

Lovelock also cross-compiles as a native Wii U homebrew bundle (`.wuhb`)
for the Aroma environment.  With devkitPro (`wiiu-dev`, `wiiu-sdl2`), MSYS2
CMake/Ninja, Python lifting dependencies and your own SimEarth DOS files:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build_wiiu.ps1 `
  -GameDir "C:\path\to\SimEarth"
# outputs: build/wiiu/Lovelock.rpx, build/wiiu/Lovelock.wuhb,
#          out/wiiu/Lovelock-WiiU-Aroma.zip
#          (Aroma SD layout: wiiu/apps/Lovelock/Lovelock.wuhb)
```

The pipeline lifts if needed, stages the user's game files under
`work/wiiu/content` (gitignored; embedded read-only at `/vol/content`),
cross-builds with devkitPPC/wut/SDL2, validates the RPX/WUHB/Aroma-zip with
`tools/check_wiiu_build.py`, and writes writable saves/prefs/logs to
`sd:/wiiu/apps/lovelock/`.  GamePad touchscreen input acts as an absolute
mouse (tap/click and drag); the right stick moves the pointer, ZR/ZL are
left/right mouse buttons, A/B/X/Y and the D-pad provide keyboard input,
Plus opens the settings overlay and Minus opens the Wii U software keyboard.
Full controls, layout, implementation notes and current Cemu/physical
hardware status are in [docs/WIIU.md](docs/WIIU.md).

`PCRECOMP_HOME` (or `PCRECOMP`) overrides the pcrecomp location for the lift
driver.  The executable boots the lifted program from the MZ entry into an
interactive framebuffer window scaled to the active video mode unless
`SIMEARTH_HEADLESS=1` is set.  Host-only CLI/prefs options are documented in
[docs/QOL.md](docs/QOL.md): `--scale 1|2|3|fit`, `--fullscreen`/`--windowed`,
`--display-filter nearest|sharp|crt`, `--display-aspect square|4:3|stretch`,
`--display-scaling auto|integer|fit`, `--palette NAME`, `--crt-scanlines`, `--crt-mask`,
`--crt-softness`, `--crt-curvature`, `--crt-vignette`, `--brightness`, `--gamma`, `--reduce-motion auto|on|off`,
`--volume 0..100`, `--mute`/`--no-mute`, `--save-backups`/`--no-save-backups`,
`--sound MODE` (or `SIMEARTH_SOUND`/prefs `sound`), `--keymap FILE` (or
`SIMEARTH_KEYMAP`/prefs `keymap`), and `--prefs FILE` (or
`SIMEARTH_PREFS`).  Alternate-mode testing can pass
`--substitute-resources`/`--no-substitute-resources` (env
`SIMEARTH_SUBSTITUTE_RESOURCES`), documented in `docs/VIDEO.md`; it only
serves fallback IA files from a private temp dir when the real file is
missing/empty and logs an explicit non-authentic disclaimer.  Optional
enhancements (`--enhance LIST`, `--no-enhance`,
`SIMEARTH_ENHANCE`, prefs `enhance`) and the hook API/fidelity guide are in
[docs/ENHANCEMENTS.md](docs/ENHANCEMENTS.md).  Invalid option values or keymap
entries exit nonzero with a clear message before booting; `--help`/`--version`
exit 0.
Closing the window exits cleanly.  Set `SIMEARTH_WATCHDOG=<seconds>` for a
headless/scripted run (the watchdog writes `work/timeout.bmp`, dumps state and
exits with code 3); `work/` and `src/recomp/gen/recomp_*` are local/gitignored.
Headless clean exits write `work/exit.bmp`.

### Controls

- **Mouse (primary):** left click buttons/tabs/fields; top menus open on
  click and stay open on release (like keyboard Space), and press-drag-release
  still works: press a title, drag to an item, release to select; Escape or an
  outside click closes the dropdown.  Right-side Edit /
  Globe / Info buttons and title-bar zoom work as in DOSBox.
- **Keyboard:** typing in file dialogs and Enter/Escape navigation work;
  key events are delivered as hardware INT 09h IRQs to the guest hook
  (`1692:071A`) including loop back-edge polling during spin-waits; scripted
  keys use scancode/ASCII AX words (`1c0d` = Enter).  Real Win32/SDL2 input
  pairs the physical PC set-1 scan code with the host layout/Shift/Caps/AltGr
  translated text (Unicode -> DOS CP437), so shifted punctuation and non-US
  printable characters work while guest hotkey scans stay physical.  Optional
  host remapping (`--keymap FILE`, `SIMEARTH_KEYMAP`, or prefs `keymap`) maps
  physical host keys to guest AX words; host shortcuts remain untouched and
  scripted AX words bypass the map.  Format and examples are in
  [docs/QOL.md](docs/QOL.md).
- **Gamepad (SDL2 builds):** the left stick or directional pad moves the pointer, A
  and X are the mouse buttons, B cancels, the right stick scrolls the map and Start
  opens the Lovelock menu.  Layout and settings are in
  [docs/GAMEPAD.md](docs/GAMEPAD.md).
- **Easier keys and clicks (off by default):** Shift, Ctrl and Alt that stay down for
  the next key, mouse buttons you do not have to hold, more time for double-clicks,
  and key repeat.  Ready-made profiles set this up for one hand, only a keyboard or only
  a mouse.  See [docs/ACCESSIBILITY.md](docs/ACCESSIBILITY.md).
- **Host-only shortcuts (never sent to the guest):** **Alt+Enter** or **F11**
  toggles borderless/desktop fullscreen; **F12** saves the
  guest frame to a new `work/screenshot_<date>_<time>.png`, **Ctrl+F12** copies
  the last screenshot to the clipboard (Windows) and **Shift+F12** shows it in
  its folder.  `--screenshot-format bmp` keeps BMP files.  Change any of them, or
  save sets of them as profiles, under Ctrl+F9 -> Input -> Keyboard shortcuts.
  Ctrl+Shift+F9 always opens the Lovelock menu.
  The guest hotkey table uses F1/arrows/space/letters (not F11/F12), and the
  game's own File -> Snapshot PCX menu is unchanged.
- **Extra speeds:** the Speed menu lists options fastest-first and adds two
  above Fast.  `Uncapped` runs the simulation as fast as the host allows, and
  `Ultra Fast` runs it at twice Fast's rate (1.5 vs 3 timer ticks per step).
  Neither changes guest audio/input timing.
- **Focus loss:** losing window focus releases held guest mouse buttons and
  sends synthetic key-break edges for held host keys so input never sticks.
  Optional `--enhance mute-focus` also mutes host audio while unfocused, and
  `--mute-minimized` while the window is minimized.  Neither changes your own mute.
  `--pause-unfocused` and `--pause-minimized` stop the planet's time instead.
- Copy-protection prompts from New Planet/Load Planet are auto-answered from
  the public planetary fact table; pressing Continue with nothing entered
  proceeds.

### Scripted input and diagnostics

| Environment variable | Meaning |
|----------------------|---------|
| `SIMEARTH_DIR` / `--game-dir` | directory containing `SIMEARTH.EXE` and resource/overlay files (`--exe` overrides EXE path); filenames are matched case-insensitively.  Without either, or `game_dir` in the prefs file, a [setup window](docs/QOL.md#first-run-setup) asks |
| `--data-dir DIR` / `RECOMPLAUNCHER_DATA` | writable data root: cwd switches there before boot, prefs default to `DIR/host.ini`, `work/` and `DIR/logs/lovelock.log` live there; CLI `--data-dir` overrides the env var |
| `SIMEARTH_WINDOW_DRAG` | `outline` restores the original outline-only window dragging (default: the whole window follows the pointer; see `docs/QOL.md`) |
| `SIMEARTH_WATCHDOG` | seconds before watchdog snapshot/exit (default 0 = wait for window close) |
| `SIMEARTH_WATCHDOG_FROM` | `sound` or `video` (tests): start those seconds when the sound driver or graphics mode is ready; prints `boot stalled` and exits after 15 s without it; ignored on the virtual clock |
| `SIMEARTH_HEADLESS` | set to 1 to disable the interactive window and run console/BMP only |
| `SIMEARTH_AUDIO` | with `SIMEARTH_HEADLESS=1`, still initialize audio (`SDL_AUDIODRIVER=dummy` in tests) |
| `SIMEARTH_TIME_SCALE` | optional integer guest BIOS/INT 08 timer accelerator for automated tests (1 = normal, 4 used by real-window tests; wall-clock scripted input is unchanged) |
| `SIMEARTH_VOLUME` | host master output volume, integer 0..100 (clamped; default 100); scales final mixed PCM for all sound modes without changing guest audio |
| `SIMEARTH_MUTE` | host master mute, `1` or `0` (default 0); overrides `SIMEARTH_VOLUME` |
| `SIMEARTH_AUDIO_DEVICE` | sound device by its full name (default: the system default); CLI `--audio-device` overrides it, prefs `audio_device` is the fallback |
| `SIMEARTH_SPEECH` / `SIMEARTH_SPEECH_RATE` | read Lovelock's menus aloud (default off) and how fast, -10..10; CLI `--speech` / `--speech-rate` override them, prefs `speech` / `speech_rate` are the fallback ([docs/SPEECH.md](docs/SPEECH.md)) |
| `SIMEARTH_AUDIO_LATENCY` | `low`, `normal` (default), `high` or `very-high`; CLI `--audio-latency` overrides it, prefs `audio_latency` is the fallback |
| `SIMEARTH_MUTE_MINIMIZED` | `1` silences the game while its window is minimized (default 0); CLI `--mute-minimized`/`--no-mute-minimized` overrides it, prefs `mute_minimized` is the fallback |
| `SIMEARTH_PAUSE_WHILE_OPEN` | `1` stops the planet's time while a Lovelock page is open (default 0); CLI `--pause-while-open`/`--no-pause-while-open` overrides it, prefs `pause_while_open` is the fallback |
| `SIMEARTH_PAUSE_UNFOCUSED`, `SIMEARTH_PAUSE_MINIMIZED` | `1` stops the planet's time while another window is active, or while the window is minimized (default 0); CLI `--pause-unfocused`, `--pause-minimized` and their `--no-` forms override them, prefs `pause_unfocused` and `pause_minimized` are the fallback |
| `SIMEARTH_GAIN_SPEAKER`, `_ADLIB`, `_COVOX`, `_TANDY` | volume of each synth, 0..200 percent (default 100) |
| `SIMEARTH_BALANCE` | -100 (left) to 100 (right), default 0 |
| `SIMEARTH_MONO`, `SIMEARTH_LIMITER` | `1` or `0` (default 0); see [docs/AUDIO.md](docs/AUDIO.md#7-mixer) |
| `SIMEARTH_SPEAKER_TONE`, `SIMEARTH_SPEAKER_CUTOFF` | `authentic` (default), `softened` or `low-pass`, and its cutoff in Hz, 500..8000 (default 2000); PC speaker mode only, see [docs/AUDIO.md](docs/AUDIO.md#8-pc-speaker-tone) |
| `SIMEARTH_SOUND` | guest sound system (`auto` default, `config`, `adlib`, `sb`, `pc`, `covox`, `tandy`, `none`; CLI `--sound` overrides) |
| `SIMEARTH_MOUSE_QUEUE` | optional `1` to queue scripted `SIMEARTH_MOUSE_SCRIPT` state edges like real input (rapid-click tests) |
| `SIMEARTH_KEYS` / `SIMEARTH_KEY_PERIOD` | periodic hex key list (delivered as INT 09h hardware key events, `1c0d` = Enter) and period ms (not remapped) |
| `SIMEARTH_KEYMAP` | optional host real-key remap file `host = guest_AX` (overridden by `--keymap`; prefs `keymap` fallback; not applied to scripted keys) |
| `SIMEARTH_MOUSE_WHEEL` | mouse wheel in game windows, on by default (`0` turns it off; CLI `--mouse-wheel`/`--no-mouse-wheel` overrides it, prefs `mouse_wheel` is the fallback) |
| `SIMEARTH_POINTER_SPEED`, `SIMEARTH_POINTER_ACCELERATION` | pointer speed in percent, 25..400 (default 100), and `1` to move further on fast movements (default 0); see [docs/QOL.md](docs/QOL.md#pointer-speed-and-visibility) |
| `SIMEARTH_POINTER_HALO`, `SIMEARTH_POINTER_SIZE` | `1` for a ring around the game's pointer (default 0); `normal` (default), `large` or `huge` pointer |
| `SIMEARTH_TICK_BUDGET` | optional `recomp_tick` loop back-edge poll budget override (default 8192; test knob) |
| `SIMEARTH_KEY_SCRIPT` | absolute-time keys `ms:key;...` (hex AX word) |
| `SIMEARTH_GAMEPAD` | `0` ignores connected gamepads (default `1`; also `SIMEARTH_GAMEPAD_SPEED`, `SIMEARTH_GAMEPAD_DEADZONE`; [docs/GAMEPAD.md](docs/GAMEPAD.md)) |
| `SIMEARTH_STICKY_MODIFIERS` | `1` keeps Shift, Ctrl and Alt down for the next key (default `0`; also `SIMEARTH_TOGGLE_RIGHT_CLICK`, `SIMEARTH_DRAG_LOCK`, `SIMEARTH_DOUBLE_CLICK`, `SIMEARTH_KEY_REPEAT`, `SIMEARTH_KEY_REPEAT_DELAY`; [docs/ACCESSIBILITY.md](docs/ACCESSIBILITY.md)) |
| `SIMEARTH_MOUSE_SCRIPT` | timed host mouse events `ms:x:y:buttons;...` (buttons bit0 left, bit1 right) |
| `SIMEARTH_SNAP_SCRIPT` | named snapshots `ms:name;...` -> `work/snap_<name>.bmp` |
| `SIMEARTH_SNAP_MS` | periodic BMP snapshot interval in ms (`work/snap_NNN.bmp`) |
| `SIMEARTH_VIRTUAL_RES` | test override forcing the guest virtual UI canvas `WxH` on video mode set (modes 10h/12h; headless default stays native 640x350) |
| `SIMEARTH_VIRTUAL_SCRIPT` | test-only timed virtual-canvas resizes `ms:WxH;...` applied at guest poll points (headless stand-in for live window resizing) |
| `SIMEARTH_PREFS` | host prefs file path (overridden by `--prefs`; default per-user `Lovelock/host.ini`; a missing resolved file is generated with a default commented template; never `SIMEARTH.CFG` or game dir) |
| `SIMEARTH_SCREENSHOT_FORMAT` | F12 file format, `png` (default) or `bmp`; CLI `--screenshot-format` overrides it, prefs `screenshot_format` is the fallback |
| `SIMEARTH_UI_CONTRAST` | `high` draws Lovelock's own menus in high contrast (default `auto` follows a Windows contrast theme; [docs/OVERLAY.md](docs/OVERLAY.md#accessibility)); CLI `--ui-contrast` overrides it |
| `SIMEARTH_UI_TEXT_SIZE` | `large` makes the text of Lovelock's own menus larger (default `auto` follows a Windows text size of 150% or more); CLI `--ui-text-size` overrides it |
| `SIMEARTH_LANGUAGE` | Language of Lovelock's own menus and messages: `en` (default), `de`, or `auto` for the system's; [docs/LOCALIZATION.md](docs/LOCALIZATION.md)); CLI `--language` overrides it |
| `SIMEARTH_ENHANCE` | opt-in enhancement feature list (`guest-trace`, `mute-focus`, `menu-es`, `reference-audio`, or `none`); CLI `--enhance` overrides it |
| `SIMEARTH_MAP_INSPECTOR` | `pointer` or `pinned` shows the map cell under the pointer (default `off`; [docs/MAP_INSPECTOR.md](docs/MAP_INSPECTOR.md)); CLI `--map-inspector` overrides it |
| `SIMEARTH_MAP_UNDO` | `1` turns on undo and redo of land edits, experimental (default `0`; [docs/MAP_UNDO.md](docs/MAP_UNDO.md)); CLI `--map-undo` |
| `SIMEARTH_EVENT_LOG` | `0` stops listing the game's notices in the event log (default `1`; [docs/EVENT_LOG.md](docs/EVENT_LOG.md)); CLI `--no-event-log` |
| `SIMEARTH_EVENT_TOAST` | `1` shows each new event for a moment (default `0`); CLI `--event-toast` |
| `SIMEARTH_CHECKLIST` | `1` shows a checklist for a first planet (default `0`; [docs/GUIDE.md](docs/GUIDE.md)); CLI `--checklist` |
| `SIMEARTH_SCREEN_CARDS` | `1` explains each game window the first time it is opened (default `0`; [docs/GUIDE.md](docs/GUIDE.md)); CLI `--screen-cards` |
| `SIMEARTH_GOALS` | `1` follows three goals on a Random World (default `0`; [docs/GUIDE.md](docs/GUIDE.md)); CLI `--goals` |
| `SIMEARTH_ENHANCE_TRACE` | `1` logs generic `[ENH] fire hook=... event=...` telemetry (also enabled by `SIMEARTH_TRACE`); no output when enhancements are off |
| `SIMEARTH_ENHANCE_GUEST` | with `guest-trace`, custom comma/space-separated curated catalog ids or lifted names to trace instead of the default lifecycle set |
| `SIMEARTH_TRACE` | set to 1 for DOS/BIOS/port/dispatch/input trace output |
| `SIMEARTH_MEMDUMP` | set to 1 to dump `work/mem.bin` on exit |
| `SIMEARTH_SUBSTITUTE_RESOURCES` | `1`/`0` (default 0; CLI `--substitute-resources`/`--no-substitute-resources` overrides): serve fallback lcegaIA/monoIA/tdygaIA from a private temp dir when the original file is missing/empty (explicit non-authentic fallback; see `docs/VIDEO.md`) |
| `SIMEARTH_SAVE_BACKUPS` | host backups of existing cwd `.pla` saves before guest overwrite (default enabled; set to `0` to disable) |
| `SIMEARTH_OPEN_FILES` | `0` refuses planets that are dropped on the window, opened from the desktop or named with `--open` (default `1`; [docs/OPEN_FILES.md](docs/OPEN_FILES.md)); CLI `--no-open-files` |
| `SIMEARTH_RECENT_FILES` | `0` stops the list of recent planets (default `1`); CLI `--no-recent-files` |
| `SIMEARTH_START_WITH` | `last` loads the planet saved or loaded last, `recent` shows the recent planets first (default `title`); CLI `--start-with` |
| `SIMEARTH_INSTANCE` | tests: name under which a running game takes files from another start; empty = none |
| `SIMEARTH_BACKUP_DIR` | override backup directory (default `work/backups/`; created on demand; not inside the game folder) |

Host prefs format, precedence, window scaling/fullscreen and focus-loss details
are in [docs/QOL.md](docs/QOL.md).  If a setting keeps the game from starting,
run it with `--safe-mode`
([recovery steps](docs/QOL.md#safe-mode-and-recovery)).  The CLI/prefs layer only parses, validates
and forwards the SIMEARTH_* preferences before guest/audio/runtime init;
audio volume/mute/sound selection and save-backup behavior live in the
audio/file layers.

Quick automated checks:

```powershell
py -3.14 tools\check_symbols.py       # validate curated catalog + emitted metadata against src/recomp/gen (after lift)
py -3.14 tools\check_symbols.py --selftest   # game-free positive/negative metadata drift checks
py -3.14 tools\check_docs.py                # game-free docs drift checks (+ --selftest)
py -3.14 tools\smoke_test.py
py -3.14 tools\host_options_test.py                 # CLI/prefs/env/keymap forwarding (headless)
py -3.14 tools\host_options_test.py --window        # + real Win32/SDL2 scale/fullscreen/F12/focus/keymap/mute-focus/guest-trace
py -3.14 tools\settings_golden_test.py              # option help/messages/precedence vs recorded baseline (headless)
py -3.14 tools\safe_mode_test.py                    # --safe-mode with broken prefs, saved and unsaved resets (headless)
py -3.14 tools\host_ui_test.py --exe build\Lovelock.exe # F9 menu, settings + restart (headless)
py -3.14 tools\screenshot_test.py                   # F12 PNG/BMP files, names, clipboard fallback (headless)
py -3.14 tools\host_title_test.py --exe build\Lovelock.exe # window title + icon (headless)
py -3.14 tools\enhancements_test.py                 # opt-in hook layer CLI/prefs/env + off/on boot smoke
py -3.14 tools\real_mouse_smoke.py                  # Windows interactive desktop, Win32/SDL2
py -3.14 tools\real_window_smoke.py                 # Windows interactive desktop, Win32/SDL2 (5 scenarios)
py -3.14 tools\mode_window_smoke.py                 # interactive E/V/e/M/m/H modes, Win32/SDL2
py -3.14 tools\mode_window_smoke.py --only T,2      # opt-in Tandy/mode-13h interactive smoke (Win32)
py -3.14 tools\playtest.py            # all scenarios, parallel by default
py -3.14 tools\playtest.py --jobs 1   # sequential
py -3.14 tools\run_video_selftest.py
py -3.14 tools\run_runtime_selftest.py
py -3.14 tools\mode_test.py
py -3.14 tools\mode_test.py --substitute   # explicit fallback IA resources (all modes)
py -3.14 tools\error_config_test.py
py -3.14 tools\save_backup_test.py   # automatic cwd .pla backup before overwrite
py -3.14 tools\save_atomic_test.py   # failed or interrupted saves keep the old file
py -3.14 tools\audio_test.py
py -3.14 tools\audio_fidelity.py     # synth accuracy vs DOSBox measurements
py -3.14 tools\audio_mixer_test.py   # mixer and output backends, silent
py -3.14 tools\save_format.py --selftest
py -3.14 tools\conformance.py run --scenario all --check  # headless dosbox-automation, 98% scanline-aligned static-chrome gate
```

For planets in a OneDrive, Dropbox or similar folder, see
[docs/CLOUD_SAVES.md](docs/CLOUD_SAVES.md).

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
and missing-gen negatives plus save-format/doc-reference drift cases.  Current
catalog counts are in `docs/STATUS.md`.  Guest ABI and
save-format contracts, including the verified `.pla` planet parameter block,
derived mirrors, 128x64/64x32 grid geometry, map-layer selector, status
counters/PRNG state and save/load/snapshot function entries, are in
`docs/GUEST_ABI.md` and `docs/SAVE_FORMAT.md`.  The opt-in enhancement/hook
layer (`src/recomp/enhancements.c/.h`, documented in `docs/ENHANCEMENTS.md`)
and two off-by-default pilot features (`guest-trace`, `mute-focus`) are
implemented and covered by `tools/runtime_selftest.c` and
`tools/enhancements_test.py`; deeper save/planet layouts and broader drift
checks remain follow-up work.

### Release verification and packaging

Version `0.7.0` (matching `CMakeLists.txt` and `CHANGELOG.md`) has a one-shot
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

# build portable setup/play archives for RecompLauncher (no lifted code)
py -3.14 scripts\package_builder.py --platform all
py -3.14 tools\builder_test.py `
  --stage work\release_builder\Lovelock-v0.7.0-Windows-x64 `
  --game-dir "C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth"
py -3.14 tools\builder_gui_test.py `
  --exe work\release_builder\Lovelock-v0.7.0-Windows-x64\Lovelock.exe `
  --game-dir "C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth"
py -3.14 tools\check_recomplauncher.py --schema work\recomplauncher.schema.json
```

The source archive contains only tracked project source/docs/tooling (no game
data, generated `src/recomp/gen`, `work/`, build outputs or lifted binaries).
The RecompLauncher archives (`Lovelock-v<version>-Windows-x64.zip`,
`Lovelock-v<version>-Linux-x64.tar.gz`, `.AppImage`) ship the small project
setup/play bootstrap plus a trimmed pinned Python (lifter stdlib closure only),
target-specific Zig headers/libraries and SDL2 build tools; they also
contain no lifted code and no game files.  After setup the build-only
`src/.cache/tmp` scratch is removed while the built program, `ready.json` and
the kept game copy remain.  `tools/builder_test.py` verifies a
lowercase SimEarth dump, local setup, already-built reruns, kept-copy rebuilds,
post-build cleanup and headless play on the staged release.  The graphical
builder menu (double-click/no-terminal launch, live checklist, progress/log,
Play button hiding/restoring the menu, `--gui`) is covered headlessly by
`tools/builder_gui_test.py` (47 game-free checks on Windows / 49 on Linux,
69 Windows / 71 Linux checks with a real game copy on a staged release); see
[docs/BUILDER.md](docs/BUILDER.md).
Sizes, payload component audit and the Rust/Zig/compiler-requirement decision
are in [docs/SIZE.md](docs/SIZE.md).  GitHub
hosted CI (`repo-hygiene.yml`) runs game-free Python/PowerShell syntax,
lift-table/video/runtime selftests, `check_symbols.py --selftest`,
`save_format.py --selftest`, `check_docs.py` (+ `--selftest`), audit and a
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
- Current lift, catalog and test counts:
  [docs/STATUS.md](docs/STATUS.md#current-numbers).
- Full details: [docs/ANATOMY.md](docs/ANATOMY.md),
  [docs/LIFT.md](docs/LIFT.md), [docs/TESTING.md](docs/TESTING.md),
  [docs/PLAYTEST.md](docs/PLAYTEST.md),
  [docs/CONFORMANCE.md](docs/CONFORMANCE.md),
  [docs/MODULES.md](docs/MODULES.md),
  [docs/MENU_SPEED.md](docs/MENU_SPEED.md), [docs/GUEST_ABI.md](docs/GUEST_ABI.md),
  [docs/SAVE_FORMAT.md](docs/SAVE_FORMAT.md),
  [docs/RECON.md](docs/RECON.md), [docs/ROADMAP.md](docs/ROADMAP.md) and
  [docs/STATUS.md](docs/STATUS.md).

## Contributing a feature

Start with [docs/ADDING_FEATURES.md](docs/ADDING_FEATURES.md).  It shows which
layer to use, which files to edit, which shipped feature to copy and which tests
to add.

## Layout

```
Lovelock/
  README.md, AGENTS.md, LICENSE, NOTICE, CHANGELOG.md, recomplauncher.json
  CMakeLists.txt           host build (MSVC/CMake + generated lift sources)
  docs/
    ADDING_FEATURES.md     how to add a feature: layers, recipes, tests (start here)
    GUEST_UI.md            guest windows, objects, events and menu commands
    GUEST_TEXT.md          guest text drawing, fonts and translation research
    ANATOMY.md             loader/memory/startup/overlay/INT/port map
    LIFT.md                lift driver, bugs fixed, dispatch-miss workflow
    DEBUGGING.md           dispatch-miss/root-cause vs corruption diagnostics
    GUEST_ABI.md           lifted CPU/memory/calling conventions, runtime hooks
    SAVE_FORMAT.md         .pla header/chunks and .pcx snapshot format rules
    SAVE_SERVICE.md        saving and loading without dialogs, and the quick slots
    OPEN_FILES.md          planets opened from outside the game, recent planets
    EXTENSION_PACKS.md     extras that players can share
    TESTING.md             verification results and limits
    PLAYTEST.md            scripted playtest suite
    CONFORMANCE.md         headless dosbox-automation reference comparisons
    VIDEO.md, IRQ.md       video HAL, alternate modes, IRQ/timer notes
    QOL.md                 host CLI/prefs, scaling/fullscreen, focus/F12 QOL
    BUILDER.md             graphical builder menu (folder checklist/progress/Play, --gui, scripted test backend)
    AUDIO.md               sound-mode letters, ports, driver ISR audit
    MODULES.md             curated module/feature map, hook safety, open questions
    SIMULATION.md          simulation step order, phase schedules, state and hook points
    MENU_SPEED.md          Speed/date menu, command encoding, timer pacing, Ultra Fast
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
    check_docs.py          docs drift: STATUS numbers, versions, links, uncatalogued guest hooks (+ --selftest)
    check_recomplauncher.py validate recomplauncher.json against the launcher schema
    builder_test.py        end-to-end setup/play bootstrap test (lowercase game dump, rebuild, headless play)
    builder_gui_test.py    headless graphical builder UI/build/Play checks (game-free + real game staged)
    smoke_test.py          scripted headless boot/snapshot smoke test
    host_options_test.py   host CLI/prefs/env/keymap checks (+ --window real Win32/SDL2 scale/fullscreen/F12/focus/keymap/mute-focus/guest-trace)
    settings_golden_test.py recorded option help/messages/exit codes/precedence
    host_ui_test.py        F9 settings overlay/prefs/restart headless C selftest + boot checks (docs/OVERLAY.md)
    host_tests/            game-free C tests for overlay widgets/pages (run by host_ui_test.py)
    screenshot_test.py     PNG encoder/screenshot C selftest + headless boot checks
    enhancements_test.py   opt-in hook layer CLI/prefs/env + off/on boot smoke checks
    save_backup_test.py    automatic cwd .pla backup-before-overwrite checks
    save_atomic_test.py    failed/interrupted save checks + C/Python .pla validator parity
    arch_fixture_test.py   CPU/video/PNG/audio digests that must match x64 on any host CPU
    arm64_emu_test.py      ARM64 Linux build under QEMU, compared with x64 (docs/ARM64.md)
    macos_app_test.py      Lovelock.app bundle and file panel checks on a Mac (docs/MACOS.md)
    playtest.py            parallel scripted UI/gameplay/planets/modes/save/snapshot/IRQ/quit suite
    conformance.py         headless dosbox-automation reference capture/compare harness
    error_config_test.py   config/resource/read-only error edge-case suite
    audio_test.py          sound-mode config/port/ISR + offline synth test suite
    audio_unit.c           deterministic offline synth buffer/WAV harness
    audio_fidelity.py      synthetic register traces measured against DOSBox (+ audio_render.c, audio_fidelity_ref.json)
    audio_mixer_test.py    mixer checks offline and on silent winmm/SDL2 devices (+ audio_mixer_test.c, audio_output_test.c)
    mode_test.py, run_video_selftest.py, video_selftest.c, recon.py
    run_runtime_selftest.py, runtime_selftest.c  DOS/BIOS/mouse/video/timer
                           runtime unit selftests (game-free, MSVC + gcc)
    real_mouse_smoke.py    interactive-window real-mouse regression test
    real_window_smoke.py   real OS window input/save/load/resize/close QA suite
    mode_window_smoke.py   interactive display-mode window size/resize/input test
    check_packages.py      no game files or lifted code in finished packages
    linux_package_test.py  Linux release: real X11 window and PulseAudio sound, game-free
    linux_wayland_test.py  native Wayland window: scaling, input, monitors, title bar
    windows_backends_test.py  links the SDL2 and GDI game from a Windows package (CI)
    linux_window_smoke.py  WSLg X11 XSendEvent+XTEST interactive flow/close +
                           host CLI/prefs/keymap/enhancement, Save/Load/resize,
                           mute-focus/guest-trace + PulseAudio monitor PC-speaker
                           capture/measurement (8 scenarios)
    test_lift_tables.py    unit check for overlay jump-table discovery
    save_format.py         read-only .pla/.pcx validator/inspector (+ selftest)
  scripts/
    build.ps1              MSVC command-line build (Release optional)
    verify_release.ps1     lift/check_symbols/build/audit/smoke (+full/desktop tests/package) gate
    package_release.ps1    clean source-only release zip + sha256 + manifest
    get_sdl_windows.py     pinned SDL2 for MSVC development builds
    build_sdl_linux.py     static SDL2 for the Linux release (docs/RELEASE.md)
    build_sdl_windows.py   static SDL2 for the Windows release (docs/RELEASE.md)
    package_builder.py     pinned-toolchain Windows/Linux/AppImage setup+play release builder
  src/
    main.c                 host harness, scripted input, watchdog/snapshots
    setup/lovelock_setup.c shipped --prepare/--play bootstrap (no lifted code)
    setup/builder_gui.c/.h graphical builder 640x400 pixel UI + scripted test backend
    setup/builder_gui_win32.c  Win32 GDI window/input/folder picker/threads
    setup/builder_gui_sdl.c    SDL2 window/input/zenity-kdialog pickers/pthreads
    recomp/cpu.c/.h        CPU state and 1 MB guest memory helpers
    recomp/runtime16.c/.h  DOS INT 21h, BIOS, mouse callbacks, overlays, I/O
    recomp/ui_geometry.h   pure window-client / guest-pixel mapping helpers
    recomp/keymap.h        pure host-key/Unicode-CP437/remap parser helpers
    recomp/video.c         EGA planar framebuffer, registers, palette, BMP
    recomp/bios_font.h     embedded IBM VGA 8x8/8x14/8x16 ROM glyphs
    recomp/audio.c         speaker + OPL2/AY/SN76489 synth (winmm/SDL2/stub)
    recomp/host/           host feature modules (built automatically): PNG encoder, screenshots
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
