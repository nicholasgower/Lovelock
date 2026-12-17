# SimEarthRecomp — verification and test notes

Date of this run: 2026-12-17, Windows host (MSVC 19.52 + CMake 4.3.3, MSYS2
gcc for pcrecomp self-tests).

## Commands that pass today

### Lift + release build + scripted smoke test

```powershell
py -3.14 tools/lift_simearth.py
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release
py -3.14 tools\smoke_test.py
```

Latest smoke result (`tools/smoke_test.py`, sets `SIMEARTH_HEADLESS=1`, writes
`work/smoke.log`, `work/timeout.bmp`; `work/` is gitignored):

```
exe=...\build\simearth_recomp.exe exit=3
snapshot=timeout.bmp 640x350 colours=13 nonblack_samples=5296
SMOKE OK
```

The smoke test runs the native executable with a deterministic script (the tracked seed list `analysis/lift_misses.txt` means a fresh `tools/lift_simearth.py` run reproduces the full 1,281-function lift without a pre-existing `work/` miss log):
Enter (`1c0d` via `SIMEARTH_KEYS`) to leave the splash, then a mouse click
(`SIMEARTH_MOUSE_SCRIPT`) on a category tab, with `SIMEARTH_TRACE=1` and a
4-second watchdog.  It checks:

- boot banner, mode 10h setup, overlay 0 load;
- no `[disp] ... MISS`, no unhandled INT 21h/10h/16h/33h/vector, no unhandled
  port I/O, no `[chkstk] FAIL`, no guest `run-time error`/`stack overflow`;
- a 640x350 BMP snapshot is produced with at least 8 colours and non-black
  pixels (observed 13 colours; the title/main map uses the 16-colour EGA
  palette subset).

Exit code 3 is the watchdog's intentional exit (a normal game run stays
alive until the user closes it).  Exit code 0 happens on a normal DOS exit
(e.g. the guest terminate path).

### CMake build

```powershell
cmake -S . -B build/cmake
cmake --build build/cmake --config Release -- /m
```

Configured and built successfully with Visual Studio 18 2026 x64:
`build/cmake/Release/simearth_recomp.exe` (no SDL2 required for the current
Win32 console/BMP host; SDL2 frontend is future work).

### SDL2 / Gcc (MSYS2) build

```powershell
$env:PATH = "C:\msys64\ucrt64\bin;" +
  "C:\Users\steph\AppData\Local\Microsoft\WinGet\Packages\Ninja-build.Ninja_Microsoft.Winget.Source_8wekyb3d8bbwe;$env:PATH"
cmake -S . -B build/sdl -G Ninja `
  -DCMAKE_C_COMPILER=C:/msys64/ucrt64/bin/gcc.exe `
  -DCMAKE_PREFIX_PATH=C:/msys64/ucrt64 -DCMAKE_BUILD_TYPE=Release
cmake --build build/sdl
py -3.14 tools\smoke_test.py --exe build\sdl\simearth_recomp.exe
```

Built `build/sdl/simearth_recomp.exe` (GNU 16.2.0, SDL2 from `C:\msys64\ucrt64`);
headless smoke passed with the same 13-colour snapshot and 0 misses, and a 2s
windowed SDL run completed via watchdog with 0 misses.  This build also proved
the generated header needed explicit stub prototypes for C11 gcc.

### pcrecomp 16-bit CPU selftest

```powershell
# gcc from C:\msys64\ucrt64\bin was used on this machine
gcc -O2 -I C:\Users\steph\Documents\pcrecomp\runtime\recomp16 ^
    C:\Users\steph\Documents\pcrecomp\runtime\recomp16\cpu_selftest.c ^
    -o work\cpu_selftest.exe
.\work\cpu_selftest.exe
```

Result: `ok: 217 checks, 0 failures` (BCD DAA/DAS/AAA/AAS and ADC/SBB flag
cases verified against Unicorn-produced expectations).

### difftest16 instruction check

Copied the loaded module image (`SIMEARTH.EXE` bytes after the 0x5200 MZ
header) to `work/simearth_img.bin` and ran pcrecomp's difftest16 with the
MSYS2 gcc on PATH:

```powershell
$env:PATH = "C:\msys64\ucrt64\bin;$env:PATH"
py -3.14 C:\Users\steph\Documents\pcrecomp\tools\lift\difftest16.py ^
    --raw work\simearth_img.bin --offset 0x2A0EF --length 0x200
```

Observed: **73 distinct testable instructions, 146 (instruction, vector)
pairs compared; 145 agree**.  The one disagreement is:

```
mov ax, cs
    ax=0000 want 3000
```

Explanation: `lift16` substitutes its module-global `_CODE_SEG` constant for
reads of CS; the project driver sets `_CODE_SEG` per function, while
`difftest16.py` leaves it unset while placing the synthetic test slice at
segment `0x3000`.  It is not a flag/arithmetic/CPU mismatch and is a good
small upstream pcrecomp test fix.  No arithmetic-flag disagreements occurred
on the testable slice.

### Game-state/screenshot evidence

Saved snapshots from scripted runs (in ignored `work/`):

- splash screen: animated SimEarth title with globe, logo, Maxis logo and
  title credits;
- after Enter: the main SimEarth interface with EGA world map, category tabs
  (`Geosphere`, `Hydrosphere`, `Atmosphere`, `Bio`, `Civ`), tool icons and the
  altitude/water/Edit/Globe/Info panel;
- after scripted mouse clicks: category changes redraw the central map view.

Trace of a 4-second scripted session showed only expected INT vectors
(`10=7 16=... 21=538 33=7`), overlay loads, and no unhandled service or
dispatch miss.  A second trace confirmed the mouse user handler registration
(`[MOUSE] user handler 1692:0483 mask 007F`).

### Repository hygiene

`py -3.14 C:\Users\steph\Documents\pcrecomp\tools\audit_repo.py .` checks
tracked files/history for game material and generated lifted output.  The
first run flagged only the zero-byte placeholder `src/recomp/gen/.gitkeep`
because its path matched the generated-output rule; it has been removed (and
history scrubbed) so the audit is clean.  Generated `src/recomp/gen/recomp_*`
and `work/` are ignored; original game files are never copied into the repo.

## Reference environment available for manual conformance

DOSBox 0.74-3 is installed at
`C:\Users\steph\Documents\emulators\emulators\DOS\DOSBox-0.74-3\DOSBox.exe`
with the original install at
`C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth`.
It has not been wired into an automated screenshot/input harness yet; the
checked-in snapshots are from the recomp only.

## Playtest / conformance checklist

| Path / feature | Status | Evidence / notes |
|----------------|--------|------------------|
| MZ load, relocations validated, PSP/env/stack init | pass | smoke boot log |
| CRT startup, `_chkstk`, heap/config/data file parsing | pass | trace; no unhandled INT 21h |
| Overlay manager bypass / thunk loads (`GR`, `SIM`, `MAP`) | pass | overlays 0, 23, 27, 11 loaded; 0 misses |
| EGA mode 10h planar writes/reads/palette/BMP snapshot | pass (mode E) | title + main map snapshots; 13 colours in smoke |
| Keyboard (INT 16h) + scripted keys | pass | Enter leaves splash |
| Mouse (INT 33h function 0Ch callback) + scripted clicks | pass | handler 1692:0483 invoked; category redraw changes screen |
| Main map/planet view | reached | map/UI redraws after Enter and tab clicks |
| Save/load, all five tabs, tools, speed/energy controls, exit | not exhaustively tested | next manual/scripted pass |
| Alternate display modes (CGA/Tandy/Hercules/VGA colour) | not tested | only mode E verified |
| Audio (Sound Mode I / internal PC speaker) | implemented on Windows | `[PIT] port61=23`, `ctrl B6`, `ch2 divisor=4096` init path verified; windowed run opened winmm waveOut backend; silent on non-Windows/SDL builds |
| Guest-installed IRQ 08h timer handler | implemented | `timer_irq_poll` dispatches `1692:05F0` at 18.2 Hz from `recomp_enter`; idle snapshots now evolve (5 distinct hashes over 5 s) |
| Guest-installed IRQ 09h keyboard handler | not invoked asynchronously | INT 16h shim serves polled keyboard input on observed paths |
| DOSBox pixel/state differential | not automated | DOSBox binary available; manual reference pending |
| Win32 interactive window (live 2x-scaled framebuffer + real keyboard/mouse) | implemented, smoke path headless | `platform_ui_init/poll/present` in `src/main.c`; verified 3s windowed run with scripted input (0 misses) |
| SDL2 frontend build (MSYS2 gcc + Ninja + SDL2 2.x) | pass on Windows host | `build/sdl/simearth_recomp.exe`; headless smoke passes; 2s windowed run exits via watchdog with 0 misses |
| Linux/macOS runtime validation | not tested | POSIX `pthread`/`usleep`/`timespec_get` branches added in main.c/runtime16.c; no Linux host in this session |

## Known intentional differences / limitations

- Output presentation is a live SDL2 window when compiled with SDL2 (or a
  Win32 GDI window for MSVC builds without SDL2), 2x-scaled with real
  keyboard/mouse input; `SIMEARTH_HEADLESS=1` disables the window and writes
  BMP snapshots under `work/` for automated tests.  Linux/macOS still need a
  real-host test pass.
- The guest's INT 08h timer hook is dispatched at 18.2 Hz (game timer and
  animation/simulation state advance); its chain target is the saved old
  vector, which is 0:0 in this host model and safely terminates the nested
  dispatch after restoring CPU state.  The INT 09h keyboard hook is not
  invoked asynchronously; input polls INT 16h/INT 33h directly.
- Sound Mode I (`I` = internal speaker path in the traced driver) produces a
  quiet synthesized square wave via winmm `waveOut` on Windows; non-Windows
  builds currently keep the silent stub.  Other sound-card branches (the
  driver's mode 1/2/3 paths for AdLib/Sound Blaster/Covox) are not implemented.
- Unresolved dynamic far targets (13 stubs) are handled by `dispatch_far`;
  none are hit unresolved on the boot/title/main-map path.
