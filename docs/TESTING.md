# SimEarthRecomp — verification and test notes

Date of last full verification: 2026-12-18, Windows host (MSVC 19.52,
CMake 4.3.3), MSYS2 gcc SDL2 build, and WSL2 Ubuntu 24.04.5 (gcc 13.3,
CMake 3.28, SDL2 2.30 with WSLg X11/Wayland/PulseAudio).  Details of the
DOSBox reference harness are in `docs/CONFORMANCE.md`; scripted scenarios are
in `docs/PLAYTEST.md`.

## Commands that pass today

```powershell
py -3.14 tools/lift_simearth.py
py -3.14 tools/test_lift_tables.py
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release
py -3.14 tools\smoke_test.py
py -3.14 tools\real_mouse_smoke.py   # Windows interactive desktop, Win32/SDL2
py -3.14 tools\playtest.py
py -3.14 tools\run_video_selftest.py
py -3.14 tools\mode_test.py
py -3.14 C:\Users\steph\Documents\pcrecomp\tools\audit_repo.py .
```

Latest results:

| Check | Result |
|---|---|
| Lift (`tools/lift_simearth.py`) | 1,366 functions (1,082 resident + 284 overlay), 19 chunks, 0 lift errors, 78 overlay thunks, 10 unresolved dynamic far stubs |
| Driver jump-table test | `tools/test_lift_tables.py`: `ok: 3 overlay switch arms discovered with data_base` |
| MSVC Release build | succeeds (`scripts\build.ps1 -Release`) |
| Smoke (`tools/smoke_test.py`) | `SMOKE OK`, 640x350, 13 colours, nonblack samples ~5265, 0 misses, exit 3 (watchdog) |
| Real-mouse smoke (`tools/real_mouse_smoke.py`) | passes on Win32 GDI and MSYS2 SDL2 builds: real OS File-header drag + Continue click, window stays responsive, `[COPYPROT]` reached |
| Playtest (`tools/playtest.py`) | 12 scenarios, 0 failures (see `docs/PLAYTEST.md`) |
| Video selftest | `video_selftest: ok, 176 checks` |
| Mode tests | all E/V/e/M/m/H/T/2/C/L cases pass; alternate modes may log known dispatch misses |
| Conformance (`tools/conformance.py`) | all 4 scenarios captured, recomp logs `issues=none`; whole-frame exact 64–79% (randomized map), static chrome 80–99% |
| Repo audit | `CLEAN -- nothing tracked but our own work` |
| pcrecomp CPU selftest | 217 checks, 0 failures |
| difftest16 entry slice | 146/146 (instruction, vector) pairs agree |
| Linux/WSL2 SDL2 + no-SDL2 smoke | both `SMOKE OK`, 0 misses (details below) |
| Linux/WSL2 WSLg windowed/audio | X11 + Wayland windows, real PulseAudio driver, 0 misses (details below) |

Smoke check details: the deterministic script sends Enter leave the splash and
clicks a bottom category tab; it asserts boot banner, mode 10h, overlay 0,
no dispatch miss / unhandled INT / port I/O / `[chkstk] FAIL` / guest
`run-time error` or `stack overflow`, and a 640x350 BMP with >= 8 colours and
nonblack pixels.  Exit code 3 is the watchdog's intentional exit; clean guest
DOS exit is code 0 (exercised by the `dos_exit_attempt` playtest scenario).

## Covered gameplay / runtime paths

- MZ loader at segment 0 with 5,115 relocations validated; PSP/env/stack setup.
- Lifted Microsoft C CRT startup, `_chkstk`, heap/config/resource loading.
- Overlay manager/thunks and 29 overlay sections (`GR`, `GLOBE`, `MAP`, `SIM`).
- EGA mode 10h planar framebuffer, palette, GC write modes 0/1/2, set/reset,
  rotate/logic ops, bit masks, latches, CRTC, BMP snapshots.
- BIOS `INT 10h` text/cursor/font services, including `AH=11h AL=30h` font
  info using embedded IBM VGA 8x8/8x14/8x16 ROM glyphs; menu/title/status,
  Help, dialog and diagram text render legibly.
- DOS `INT 21h` file create/open/read/write/seek/close/delete/chdir/find-first/
  find-next (DTA records), memory allocation/resize, console, vectors,
  date/time, version, exit; writes/deletes stay in the process cwd and never
  touch the original game directory.
- Keyboard scripted input, mouse callback `INT 33h AX=0Ch`, guest timer IRQ
  `1692:05F0` at 18.2 Hz, PC speaker PIT ch2/port 61 init.
- Menu press-drag-release dropdowns, titlebar zoom, right-side Edit/Globe/Info,
  bottom view icons, no-game left controls (active controls redraw; the
  no-game no-op set matches DOSBox).
- New Planet flow through copy-protection auto-answer, difficulty/planet
  selection, time-scale dialog, intro, and running simulation; all 8 built-in
  scenario planets plus Experimental/Average/Hard/Easy toggles load into
  simulation with no dispatch misses or errors.
- Save Planet writes complete `test.pla` (40,987 bytes); Load Planet lists,
  opens and resumes the saved simulation; File -> Quit exits cleanly with
  DOS code 0.
- Copy-protection auto-answer verified both on the supplied pre-patched EXE
  and on a temporary copy with the original reject-wrong-answer branch
  restored, showing an empty Continue still proceeds via the embedded public
  Appendix C fact table.

## Builds / portability

- **MSVC Release** (`scripts\build.ps1 -Release`) and CMake Visual Studio
  generator: pass.
- **MSYS2 gcc + Ninja + SDL2** (`build/sdl`): compiles and passes headless
  smoke (`SMOKE OK`, 640x350, 13 colours, 0 misses); 2 s windowed run via
  watchdog has 0 misses.
- **Linux/WSL2 Ubuntu 24.04.5** using generated sources from the Windows side:
  both SDL2 and `-DSIMEARTH_USE_SDL2=OFF` builds compile and pass
  `tools/smoke_test.py` (0 misses, 13 colours).  Windowed SDL2 runs were also
  exercised on the live WSLg desktop (X11 and Wayland drivers) with real
  PulseAudio (`RDP Sink`) and with SDL dummy drivers; see "Linux/WSL2 WSLg
  windowed and audio validation" below.  Physical Linux desktop/audio
  hardware and macOS remain untested.
- **Windows interactive window:** Win32 GDI fallback and SDL2 frontend; headless
  BMP/scripted-input mode remains for tests.

## Linux/WSL2 WSLg windowed and audio validation (2026-12-18)

Host: WSL2 Ubuntu 24.04.5 (gcc 13.3.0, CMake 3.28.3, Ninja, libsdl2-dev
2.30.0), WSLg active (`DISPLAY=:0`, `WAYLAND_DISPLAY=wayland-0`, X0 socket,
PulseAudio `RDP Sink`).  Sources were lifted on the Windows side into
`src/recomp/gen` (1,366 functions, 0 errors).

```bash
cmake -S . -B build/wsl-sdl -G Ninja -DCMAKE_BUILD_TYPE=Release -DSIMEARTH_USE_SDL2=ON
cmake --build build/wsl-sdl -j 24
cmake -S . -B build/wsl-nosdl -G Ninja -DCMAKE_BUILD_TYPE=Release -DSIMEARTH_USE_SDL2=OFF
cmake --build build/wsl-nosdl -j 24
GAME=/mnt/c/Users/steph/Documents/emulators/emulators/DOS/roms/SimEarth
python3 tools/smoke_test.py --exe build/wsl-sdl/simearth_recomp --game-dir "$GAME"
python3 tools/smoke_test.py --exe build/wsl-nosdl/simearth_recomp --game-dir "$GAME"
```

Results:

| Check | Result |
|---|---|
| SDL2 smoke | `SMOKE OK`, exit 3 (watchdog), `work/timeout.bmp` 640x350, 13 colours, nonblack 5322, 0 misses |
| no-SDL2 smoke | `SMOKE OK`, exit 3 (watchdog), `work/timeout.bmp` 640x350, 13 colours, nonblack 5240, 0 misses; `ldd` has no SDL2 dependency |
| SDL2 probe on WSLg | video `x11`, 2 displays (3840x2160 + 1920x1080), OpenGL renderer; audio `pulseaudio` (RDP Sink), 44100 Hz mono S16 opened |
| SDL2 windowed on WSLg X11 | window `SimEarthRecomp` 1280x700 found via XQueryTree; XGetImage sample 14 colours, 55353/56000 nonblack; `[AUDIO] backend=sdl2 driver=pulseaudio`; 0 misses; exit 3 |
| SDL2 windowed on WSLg Wayland (`SDL_VIDEODRIVER=wayland`) | runs windowed, 14-colour snapshot, `backend=sdl2 driver=pulseaudio`, 0 misses, exit 3; benign WSLg Mesa/libEGL/ZINK warnings on stderr |
| SDL2 dummy video + dummy audio | window + software renderer initialize, 14-colour snapshot, `[AUDIO] backend=sdl2 driver=dummy`, 0 misses, exit 3 |
| SDL2 headless + `SIMEARTH_AUDIO=1` + `SDL_AUDIODRIVER=dummy` | `backend=sdl2 driver=dummy`, 0 misses, exit 3 |
| SDL2 headless + `SIMEARTH_AUDIO=1` (WSLg PulseAudio) | `backend=sdl2 driver=pulseaudio`, 0 misses, exit 3 |
| SDL2 headless without `SIMEARTH_AUDIO` | `backend=silent`, 0 misses, exit 3 |
| no-SDL2 with `SIMEARTH_AUDIO=1` | `backend=silent` (stub), 0 misses, exit 3 |
| ALSA with no sound card | `[AUDIO] SDL_OpenAudioDevice failed: ALSA: Couldn't open audio device...`, falls back to `backend=silent`, keeps running, 0 misses, exit 3 |

Windowed commands used for the X11/scripted and audio checks (with
`SIMEARTH_TRACE=1`, `SIMEARTH_WATCHDOG`, `SIMEARTH_KEYS=1c0d`,
`SIMEARTH_KEY_PERIOD=400`, `SIMEARTH_MOUSE_SCRIPT` and `SIMEARTH_SNAP_MS` as
in `tools/smoke_test.py`, but with `SIMEARTH_HEADLESS` unset and the X display
available).  SDL2 opened `driver=pulseaudio freq=44100 channels=1` and the
watchdog report showed `[AUDIO] backend=sdl2 driver=pulseaudio speaker=off
freq=4660`, 14-colour `work/timeout.bmp`, 0 misses.

Interactive windowed path on WSLg X11: a rootless Xwayland session has no X
input focus (`XGetInputFocus` -> `0x0`), and XTEST key injection does not
reach clients (verified with a standalone SDL key probe; XTEST mouse
motion/button works).  Therefore the keyboard path was driven through SDL's
event queue with `XSendEvent` `KeyPress`/`KeyRelease` for Return, and the
mouse path with XTEST pointer motion + left click at window pixel (380,600)
= game pixel (190,300); the window was closed with a `WM_DELETE_WINDOW`
ClientMessage.  Results: standalone probe logged `KEYDOWN sym=13 Return` /
`KEYUP`; app logged `[IRQ09] make scan=1C ascii=0D vec=1692:071A` and break,
`[IRQ] ... kbd_events=2 make=1 break=1 to_bios=1`, `[MOUSE] INT33 funcs:
00=1 04=1 07=1 08=1 0C=1 0F=1 24=1`; before/after snapshots differ
(13 -> 14 colours, 288161 differing bytes), X11 window screenshots changed
(55327 -> 52823 nonblack samples of 56000); `WM_DELETE_WINDOW` exited with
code 0 and `lifted program terminated via DOS exit code 0`; `[AUDIO]
backend=sdl2 driver=pulseaudio speaker=off freq=4660`; 0 misses/unhandled
services/errors.  In one interactive run the PC speaker state moved to
`speaker=on freq=277`, confirming PIT/speaker writes reach the audio state.

Audio fix found during validation: `src/recomp/audio.c` previously reported
`backend=silent` in `runtime_report()` after a clean window close because
`audio_shutdown()` cleared the ready flag before reporting; it now keeps a
persistent "backend opened" flag and logs `[AUDIO] SDL audio opened
driver=<SDL driver> freq=<hz> channels=<n>`.  `audio_report()` prints
`backend=sdl2 driver=pulseaudio` (or `dummy`) even after shutdown; Windows
winmm builds report `backend=winmm` after a successful open.

Still unverified / limits on this host: the display and PulseAudio device are
WSLg's virtual RDP transport on a Windows desktop, not a physical Linux
desktop/GPU/audio card; audio was verified as opened and the PC-speaker state
changed, but audible output was not listened to or recorded.  WSLg XTEST
keyboard injection could not be delivered due to the missing X input focus; a
physical keyboard/Windows-hosted focus click into the WSLg window was not
automated.  macOS is untested.

## pcrecomp upstream findings

- `computed_ret` handling for `push continuation; ...; ret` lifted function
  returns is upstream in pcrecomp (`ac52170` with tests); `tools/lift_simearth.py`
  passes `computed_ret=True` and has no local post-pass.
- `difftest16` `_CODE_SEG` handling for `mov ax, cs` fixed upstream
  (`cecbac4`); entry slice now reports 146/146 agreement.
- Local pcrecomp main has these two commits; push upstream when publishing.

## Known limitations / intentional differences

- Unresolved dynamic far stubs: 11 remain in `recomp_dispatch.c`; none are hit
  on boot/UI/new-game/save/load/quit paths.  Alternate-display-mode test paths
  that hit other unresolved targets log known misses.
- Display Mode E (EGA mode 10h) is the fully validated path.  The alternate
  mode HAL exists and `mode_test.py` passes smoke checks for
  E/V/e/M/m/H/T/2/C/L, but non-default modes are not full playtests and some
  still log dispatch misses.
- Audio: Sound Mode I internal PC speaker only (winmm on Windows, SDL2 callback
  on non-Windows SDL2 builds, silent stub without SDL2).  Other sound-card
  modes (AdLib/Sound Blaster/Covox) are unimplemented; no volume/mixer UI.
- Guest INT 08h timer ISR is dispatched at 18.2 Hz; INT 09h keyboard hook is
  not invoked asynchronously on observed paths (input is polled via INT 16h/33h).
- Conformance whole-frame exact match is below 85% because the no-game terrain
  map is randomized per process; static UI chrome matches strongly.  A future
  deterministic seed/new-planet scenario can tighten this.
- Game data is user-supplied and never tracked; `audit_repo.py` is clean.
