# SimEarthRecomp — verification and test notes

Date of last full verification: 2026-12-18, Windows host (MSVC 19.52,
CMake 4.3.3), MSYS2 gcc SDL2 build, and WSL2 Ubuntu 24.04.5 (gcc 13.3,
CMake 3.28, SDL2 2.30).  Details of the DOSBox reference harness are in
`docs/CONFORMANCE.md`; scripted scenarios are in `docs/PLAYTEST.md`.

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
  `tools/smoke_test.py` (0 misses, 13 colours).  SDL2 dummy video/audio runs
  report `[AUDIO] backend=sdl2`; no-SDL2 reports `backend=silent`.  A real
  Linux desktop window/audio device was not available; macOS is untested.
- **Windows interactive window:** Win32 GDI fallback and SDL2 frontend; headless
  BMP/scripted-input mode remains for tests.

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
