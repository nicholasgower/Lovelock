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
py -3.14 tools\real_window_smoke.py  # Windows interactive desktop, Win32/SDL2
py -3.14 tools\playtest.py
py -3.14 tools\run_video_selftest.py
py -3.14 tools\mode_test.py
py -3.14 tools\error_config_test.py
py -3.14 C:\Users\steph\Documents\pcrecomp\tools\audit_repo.py .
```

Latest results:

| Check | Result |
|---|---|
| Lift (`tools/lift_simearth.py`) | 1,387 functions (1,089 resident + 298 overlay), 19 chunks, 0 lift errors, 78 overlay thunks, 6 unresolved dynamic far stubs; includes Sound Mode C/T ISRs, Snapshot seeds and `26212` (resident helper reached by Save As OVERWRITE No) |
| Driver jump-table test | `tools/test_lift_tables.py`: `ok: 3 overlay switch arms discovered with data_base` |
| MSVC Release build | succeeds (`scripts\build.ps1 -Release`) |
| Smoke (`tools/smoke_test.py`) | `SMOKE OK`, 640x350, 13 colours, nonblack samples ~5265, 0 misses, exit 3 (watchdog) |
| Real-mouse smoke (`tools/real_mouse_smoke.py`) | passes on Win32 GDI and MSYS2 SDL2 builds: real OS File-header drag + Continue click, window stays responsive, `[COPYPROT]` reached |
| Real-window smoke (`tools/real_window_smoke.py`) | 4/4 scenarios pass on Win32 GDI (MSVC Release) and MSYS2 SDL2 builds, 63 responsiveness probes per build, 0 failures/misses; real keyboard, full New Planet/Save/Load/Quit flow, resizing coordinate mapping, WM_CLOSE + close button clean exit 0 (details below) |
| Playtest (`tools/playtest.py`) | 17 scenarios, 0 failures in ~56 s with `--jobs 8` (see `docs/PLAYTEST.md`) |
| Audio tests (`tools/audio_test.py`) | 14 cases pass: Sound Mode I/i/N/A/a/B/b/C/c/T/t boot cleanly; invalid D/x rejected with message and exit 1 |
| Video selftest | `video_selftest: ok, 176 checks` |
| Mode tests | all E/V/e/M/m/H/T/2/C/L cases pass; invalid C/L exit with code 1; alternate modes may log known dispatch misses |
| Error/config tests (`tools/error_config_test.py`) | 72 cases pass: config variants, host `[CFG]` token/size rejection, bad CLI/game dirs, missing/truncated EXE/OVL/DAT/NDX/WIN, read-only game-dir save isolation and guest-initiated delete isolation; original game dir hash unchanged |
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

## Error / configuration edge-case tests (2026-12-18)

Command:

```powershell
py -3.14 tools\error_config_test.py
py -3.14 tools\error_config_test.py --only readonly --verbose
py -3.14 tools\error_config_test.py --only config/bad_sound_X
```

`tools/error_config_test.py` creates its own copies under
`work/error_config_tests/<case>/game/` and runs headlessly with cwd in a
separate writable `run/` directory (snapshots/logs stay under `run/work/`).
Each case has a watchdog/timeout; it asserts the expected exit status and
guest error text, zero dispatch misses / unhandled INTs or ports / stack
errors, and hashes every file in the temp game dir before/after.  It also
hashes the original source game directory before/after the whole suite and
fails if anything changed.  `--only` filters by section or case substring
(`config`, `resource`, `readonly`, `delete`).

### SIMEARTH.CFG behaviour

The guest parser itself produces these messages/exit codes for missing or
malformed keys (the lifted code was not rewritten); the host now propagates
the DOS exit code to the process status (`main.c` returns
`g_sim_exit_code & 0xFF`), so config errors exit 1.

The lifted guest config reader (`fn_03BD3` -> `fn_03BA9`/`fn_03B33`) parses
six whitespace-delimited tokens plus three single characters and copies each
token into a fixed 30-byte stack buffer.  A token longer than 29 bytes
overflows its caller's locals and can spin in a text-mode loop until
watchdog.  Host pre-validation (`config_file_valid()` in `runtime16.c`, run
inside `sim_validate_resources()` before platform/boot setup) now rejects any
config with a whitespace-delimited token over 29 bytes or a file over 65,536
bytes with a clear `[CFG] ERROR:` message and exit 1, without booting the
guest or logging dispatch misses.  Missing/empty/other malformed configs are
still handed to the guest parser so its own messages are preserved.

| CFG input | Observed result |
|---|---|
| Missing `SIMEARTH.CFG` | `SimEarth configuration file missing`, DOS exit 1, no misses/hang |
| Valid E/I with CRLF, LF, CR-only, tabs, trailing/leading spaces, blank lines, lowercase keys, lowercase sound letter | boots EGA mode 10h, watchdog exit 3, 0 misses/ports, 13-colour 640x350 snapshot |
| Zero-byte file; truncated `Display Mode:`; missing display line; empty letter; bad display literal `C`/`L`/`Z`/digit | `Bad 'Display Mode' in configuration file`, DOS exit 1 |
| Missing/truncated sound line or key; empty/bad sound literal `X`/`Z`/digit | `Bad sound mode in configuration file`, DOS exit 1 |
| Two spaces after `Display Mode:`; no space after colon; unknown leading key line | guest rejects with `Bad 'Display Mode'` (matches the 1990 parser's strict field format) |
| Valid sound letters this build accepts: `I`/`i` (internal speaker), `N` (none), `A`/`B` (AdLib probe), `C` (SB/Covox probe), `T` (Tandy/PSG) | all boot cleanly, 0 misses/ports; only Sound Mode `I` drives PIT ch2/port 61 PC-speaker state |
| Short trailing extra key line (`Extra: junk`) | ignored by the guest's sixth-token parse and boots normally (host validation allows tokens <=29 bytes) |
| Trailing token 30+ bytes (line 3, no newline, first token, long letter run) or a >65,536-byte config | host `[CFG] ERROR: ... has an overlong token ...` / `... is too large`, exit 1 before guest boot, 0 misses/ports/watchdog, game dir unchanged |

### Resource and command-line edge cases

Pre-boot validation in `sim_validate_resources()` (`runtime16.c`, called by
`main.c` after MZ load, before the window/guest entry) now fails fast with a
clear `[OVL] ERROR:` / `[RES] ERROR:` message and exit 1 for missing or
truncated required files instead of booting into zero code or a hang:

- Overlay files are checked against the descriptor table's declared section
  extents (final sections may be up to 15 bytes short of the declared
  paragraph and are zero-padded; originals are short by 2, 9 and 10 bytes).
  Missing/zero-byte/truncated `GR.OVL`, `GLOBE.OVL`, `MAP.OVL` or `SIM.OVL`
  all exit cleanly with no dispatch misses; `overlay_load()` also aborts via
  `sim_terminate(1)` if an overlay becomes unavailable later.
- `SHARED.DAT`/`SHARED.NDX` must exist, be non-empty, have an NDX of
  28 + 8*N bytes, and `SHARED.NDX` record offsets must fit in the DAT.
  `HCEGAIA.DAT`/`HCEGAIA.NDX` are validated the same way when the config
  selects the default E/V resource set (fundamental flag<=7 record offsets are
  bounds-checked because HCEGAIA.NDX also has high-type offsets past the DAT
  in a valid install).  Missing/zero-byte/truncated copies exit 1 with no
  misses/hang.  Alternate-display-mode resource handling is unchanged
  (`mode_test.py` still exercises the documented placeholder/abort paths).
- Missing/truncated `SIMEARTH.WIN` is optional: the guest logs an open fail
  for `simearth.win` and boots normally inside mode 10h with 0 misses/ports.
- Missing `SIMEARTH.EXE` (or nonexistent `--game-dir`) logs `cannot open ...`
  and exits 1; non-MZ/truncated/zero-byte EXE exits 1 (`not an MZ file` /
  `bad MZ header`).  Empty `--game-dir ""`, missing option values
  (`--game-dir`, `--exe`) and overlong paths exit 2 with a CLI message instead
  of reading past the path buffer; a trailing slash in `--game-dir` works.
- File write/delete isolation was hardened: writable `open_game_file()`
  rejects path traversal/absolute/drive-qualified paths by reducing to the
  cwd basename, and DOS delete (`INT 21h AH=41h`) only removes that cwd
  basename, never the game directory.  DOS `open` (`AH=3Dh`) write-intent
  requests no longer fall back to the game directory: the read-only fallback
  for the guest's `O_RDWR` resource opens applies only to plain relative
  resource names, while `O_WRONLY` opens (e.g. the CRT `O_CREAT|O_EXCL`
  snapshot-name probe) stay strictly cwd-relative.  `[DOS] delete` is now
  traced with the guest name, cwd basename and result.
- Read-only game directory save test (chmod read-only files/dir on non-Windows,
  read-only file attributes on Windows; separate writable cwd): scripted
  New Planet -> Save Planet completes with 0 misses/errors and writes complete
  `test.pla` = 40,987 bytes in cwd only; every game-dir file hash is unchanged,
  no `test.pla` appears in the game dir, and the original source install hash
  is unchanged.
- Guest-initiated delete isolation test (`delete/delete_isolation`): temp
  game copy with a read-only `snap1.pcx` sentinel plus cwd `snap1a.pcx`
  sentinel, no-game scripted File -> Snapshot one-file.  The guest's
  `O_CREAT|O_EXCL` probe creates cwd `snap1.pcx`, sees `snap1a.pcx`, deletes
  cwd `snap1.pcx` via `INT 21h AH=41h` (logged `[DOS] delete 'snap1.pcx' (cwd
  'snap1.pcx') -> ok`) and retries, writing complete `snap2.pcx` (127,904
  bytes); cwd `snap1a.pcx` and the read-only game-dir `snap1.pcx` sentinel stay
  byte-identical, no `snap2.pcx` appears in the game dir, and all game-dir
  hashes are unchanged.

### Fixes and lift updates from this pass

- `main.c`: empty/truncated path guards, missing `--game-dir`/`--exe` argument
  errors, pre-boot resource validation call, and host process exit code
  propagates the guest DOS exit code.  `tools/mode_test.py` and
  `docs/VIDEO.md` updated for invalid display letters now returning 1 instead
  of 0.
- `runtime16.c`: overlay file cache/validation with single error per unique
  file and abort-on-load-error; SHARED/HCEGAIA data/index structural checks;
  host config token/size pre-validation (`[CFG] ERROR`); cwd-only writable
  path, write-intent open and delete handling; traced `[DOS] delete`;
  stubbed hardware probe ports for accepted Sound Modes A/B/C/T (AdLib
  388/389, SB/Covox 220-22F, Tandy PSG C0/C1) so those configs boot without
  `[PORT]` noise.
- `tools/error_config_test.py`: added 6 host `[CFG]` rejection cases, the
  short trailing-key boot case, and the guest-initiated delete isolation case
  (72 cases total).
- `tools/playtest.py`: added `save_as_edges` (Cancel after typing; existing
  `alt.pla` OVERWRITE No keeps sentinel; Yes replaces with complete 40,987-byte
  save then Saved correctly/Continue returns to simulation) and
  `snapshot_edges` (Cancel leaves existing sentinel byte-identical and creates
  nothing; existing `snap1.pcx` auto-numbers to `snap2.pcx`; cwd `snap1a.pcx`
  collision triggers guest delete of cwd `snap1.pcx` and writes `snap2.pcx`);
  17 scenarios total.
- `analysis/lift_misses.txt`: promoted valid resident entries `23388` and
  `234D0` (Sound Mode C/T) and `26212` (resident `2444:1DD2` helper reached by
  Save As OVERWRITE No; previously an unresolved far stub).  Lift total is now
  1,387 functions = 1,089 resident + 298 overlay, 0 lift errors, 6 unresolved
  dynamic far stubs.

### Known limitations (error/config area)

- Sound Modes A/B/C/T now boot cleanly because their probe ports are stubbed,
  but only Mode I internal PC speaker is synthesized on this branch; those
  modes remain silent.
- The guest config parser is strict about the two-line field format; only
  single whitespace separators/tabs and documented accepted letters are
  honored.  Host validation only rejects overlong tokens (>29 bytes) and
  oversized files (>65,536 bytes); other malformed short configs are still
  diagnosed by the guest with its DOS messages and exit 1.
- `save_as_edges`/`snapshot_edges` cover Cancel, OVERWRITE No/Yes and
  auto-number/collision delete paths, but Save As write-error dialogs (e.g.
  disk full/permission failure), snapshot numbering past `snap2`, shifted/
  non-US save-name typing and torn-mid-write files are not scripted.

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

## Real interactive Windows window validation (2026-12-18)

`tools/real_window_smoke.py` drives a visible interactive window with real OS
input (no `SIMEARTH_KEY_SCRIPT` / `SIMEARTH_MOUSE_SCRIPT`): `keybd_event` /
`SendInput` keyboard events after `conformance.focus_window`, real mouse clicks
and press-drag-release gestures, real OS close-button clicks and posted
`WM_CLOSE`, window resizes with clicks remapped to each new client size, and
desktop `BitBlt` screen captures of the window client to verify that the
presented frame actually changes.  Every dialog/menu state is also probed with
`SendMessageTimeout` (`WM_NULL`) so a wedged modal loop fails immediately.

```powershell
# Win32 GDI (MSVC Release) build
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release
py -3.14 tools\real_window_smoke.py

# MSYS2 SDL2 build (script prepends C:\msys64\ucrt64\bin to the child PATH)
cmake -S . -B build/sdl -G Ninja -DCMAKE_C_COMPILER=C:/msys64/ucrt64/bin/gcc.exe `
  -DCMAKE_PREFIX_PATH=C:/msys64/ucrt64 -DCMAKE_BUILD_TYPE=Release
cmake --build build/sdl
py -3.14 tools\real_window_smoke.py --exe build\sdl\simearth_recomp.exe

# Optional subset / verbose capture statistics
py -3.14 tools\real_window_smoke.py --only save,resize --verbose
```

The script exits 2 with a clear `SKIP:` message when the executable is missing,
when not running on Windows, or when the process window station/desktop is not
interactive (e.g. a service session).  It fails (exit 1) if an interactive
desktop exists but the window cannot be shown/focused or the app misbehaves.
The harness makes itself DPI-aware so physical desktop `BitBlt` pixels match
`GetClientRect`/`ClientToScreen`/`SetCursorPos` coordinates on scaled displays;
both app windows themselves remain DPI-unaware and are bitmap-scaled by Windows
on this host (3840x2160 physical desktop at 150% scaling).

Host: Windows, primary display 3840x2160 at 150% scaling (2560x1440 logical,
96-DPI-virtualized for the DPI-unaware app).  Results are identical on Win32
GDI and MSYS2 gcc SDL2 windows:

| Scenario | Result (both Win32 GDI and SDL2) |
|---|---|
| `save` | 30 responsiveness probes; real Enter x2 dismissed splash -> Help -> main (screen-capture diffs 33k / 40k sampled pixels); real File-header drag -> New Planet; Continue auto-answer; Easy/Random/Geologic/Begin/intro clicks each changed the presented frame (diffs 265 / 52k / 125 / 55k / 68k); simulation advanced (diff 54k); File -> Save dialog, real typed `test` (diff 196, lowercase `[IRQ09]` make events for `t/e/s/t`), complete 40,987-byte `test.pla`; "Saved correctly" modal -> Continue (diff 43k / 31k); File -> Quit opened the unsaved-changes `Save Changes` modal -> Discard (diff 31k) -> clean guest exit code 0; ~18 s |
| `load` | 11 probes; real keyboard/File -> Load drag -> Continue -> saved row -> Load opened `TEST.pla`, screen changed from file list to loaded planet and advanced (diffs 71k / 25k); posted `WM_CLOSE` exited cleanly code 0; ~8.5 s |
| `resize` | 19 probes; initial client 1920x1050; resized to ~480x263, 960x525 and 520x285 while capturing the resized client; real File -> New Planet drag mapped correctly at 480 width; a zero-delay (`hold=0`) Continue click mapped at 960x525 width hit copy-protection (diff 17.5k, regression for the edge-queue fix); setup clicks mapped at 520 width through running simulation (diffs 28 / 4.3k / 12 / 4.1k / 5.0k); real OS title-bar close button click exited cleanly code 0; ~11 s |
| `modal_close` | 3 probes; opened the copy-protection modal loop and posted `WM_CLOSE`; exited cleanly code 0 without clicking Continue; ~5 s |

`real_window_smoke.py` defaults to `--time-scale 4` (`SIMEARTH_TIME_SCALE=4`
for the guest BIOS/INT 08 clock) with settle sleeps shortened 2x; all four
scenarios total **~23 s per build** in that mode (~42.5 s at `--time-scale 1`).
The table above records the original real-time pass; the accelerated runs
produce the same state/capture checks.  All four scenarios pass these common
log checks:
no `[INPUT]` scripted timeline markers, real `[IRQ09]` make/break events
delivered, dispatch-miss report `0 missed this run`, no unhandled
INT/DOS/port/CRT errors, no watchdog firing, and `lifted program terminated via
DOS exit code 0`.

Fixes found by this validation:

- **Fast real click edge loss (both Win32 and SDL):** a press+release whose OS
  events both arrived between two guest mouse polls was collapsed to a final
  "up" state, dropping the click (a zero-delay synthetic OS click reproduced it
  on both builds).  `src/main.c` now queues raw mouse button transitions as
  state snapshots and `platform_mouse()` hands them to the guest oldest-first,
  preserving press/release edges and their click coordinates.  The `resize`
  scenario's zero-delay Continue click is the regression check.
- **SDL presentation texture across video-size changes:** `sdl_present()` now
  recreates its streaming texture when `video_get_size()` reports a different
  size rather than reusing texture dimensions from the first mode.  The main
  640x350 mode is exercised by both builds here; alternate display-mode
  resolutions were not separately playtested interactively.
- **Test harness DPI capture:** on a 150%-scaled display a DPI-unaware screen
  capture process gets virtualized `ClientToScreen` coordinates while desktop
  `BitBlt` still uses physical pixels, cropping the capture.  The script opts
  into per-monitor DPI awareness so real window captures and resize checks
  match the window's actual client rectangle.

Behavioral notes for manual/real-input QA: after File -> Save completes, the
game shows a `Saved correctly` modal with a **Continue** button (guest 313,188);
during a running simulation File -> Quit opens `Save Changes to <planet>` with
**Cancel / Discard / Save Change** (Discard at guest 408,226 exits without
saving).  The real-window script drives both.  Existing headless
`smoke_test.py` and all 15 `playtest.py` scenarios still pass unchanged (0
dispatch misses) after the input queue change.

Remaining real-window limitations: this harness requires an unlocked visible
Windows desktop, uses the foreground focus helper, and captures from the
desktop DC (the window is moved by the focus helper to an uncovered area);
non-Windows/Linux/macOS real-input testing is not included here (WSLg X11/
Wayland/audio runs above remain the Linux validation).  Save-dialog typing
covers unshifted lowercase letters only; shifted/punctuation keys, non-US
keyboard layouts and native per-monitor-DPI-aware window sizing are untested.
No new dispatch misses were observed; `analysis/lift_misses.txt` is unchanged.

## Linux/WSL2 WSLg windowed and audio validation (2026-12-18)

Host: WSL2 Ubuntu 24.04.5 (gcc 13.3.0, CMake 3.28.3, Ninja, libsdl2-dev
2.30.0), WSLg active (`DISPLAY=:0`, `WAYLAND_DISPLAY=wayland-0`, X0 socket,
PulseAudio `RDP Sink`).  Sources were lifted on the Windows side into
`src/recomp/gen` (1,387 functions, 0 errors in this branch).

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

- Unresolved dynamic far stubs: 6 remain in `recomp_dispatch.c`; none are hit
  on boot/UI/new-game/save/load/quit/snapshot paths.  Default missing-resource
  mono/Hercules placeholder runs still log bogus non-code misses (warnings).
- Display Mode E (EGA mode 10h) is the fully validated interactive path.  The
  alternate-mode HAL and lifted drivers now run cleanly for V/e and, with
  `--substitute` placeholder resources, M/m/H too; the reference install lacks
  `lcegaIA`/`monoIA`/`tdygaIA`, so alternate modes are smoke-tested rather than
  full-playtested.
- Audio: Sound Mode I internal PC speaker (winmm on Windows, SDL2 callback on
  non-Windows SDL2 builds, silent stub without SDL2).  AdLib/SB (A/B), Covox
  (C) and Tandy (T) configs are accepted and their timer ISRs + probe ports
  run cleanly, but output synthesis is not implemented (silent); no volume/mixer UI.
- Guest INT 08h timer ISR is dispatched at 18.2 Hz; INT 09h keyboard hook is
  not invoked asynchronously on observed paths (input is polled via INT 16h/33h).
- Conformance whole-frame exact match is below 85% because the no-game terrain
  map is randomized per process; static UI chrome matches strongly.  A future
  deterministic seed/new-planet scenario can tighten this.
- Game data is user-supplied and never tracked; `audit_repo.py` is clean.
