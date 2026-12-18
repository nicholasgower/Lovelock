# SimEarthRecomp — scripted playtest coverage

Date of this run: 2026-12-17, Windows host MSVC Release build, headless mode
(`SIMEARTH_HEADLESS=1`).  `work/` is gitignored for logs/snapshots.

## Commands

```powershell
py -3.14 tools/lift_simearth.py
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release
py -3.14 tools/smoke_test.py
py -3.14 tools/playtest.py
```

Run a subset or keep detailed per-action metrics visible with:

```powershell
py -3.14 tools/playtest.py --only view_icons,menu_titles --verbose
```

`tools/smoke_test.py` still passes (exit 3 watchdog, 640x350, 13 colours,
nonblack samples 5396, 0 dispatch misses, `SMOKE OK`).  Its scripted mouse
click now targets a real bottom view icon (`190,300`, Hydrosphere group)
instead of the non-interactive category caption text, and it asserts that
both the scripted Enter key and mouse click were delivered (`[INPUT]` trace
lines).

## Scripted input instrumentation added in `src/main.c`

All existing environment variables (`SIMEARTH_KEYS`, `SIMEARTH_KEY_PERIOD`,
`SIMEARTH_MOUSE`, `SIMEARTH_MOUSE_SCRIPT`, `SIMEARTH_SNAP_MS`,
`SIMEARTH_WATCHDOG`, ...) keep their previous behaviour.  New/expanded
options for deterministic multi-step scenarios:

| Variable | Meaning |
|----------|---------|
| `SIMEARTH_KEY_SCRIPT="ms:key;..."` | Absolute-time key events.  Key token is a hex AX word (`1c0d` = Enter) or bare scancode.  Takes precedence over `SIMEARTH_KEYS` when set. |
| `SIMEARTH_SNAP_SCRIPT="ms:name;..."` | Writes a named snapshot `work/snap_<name>.bmp` (relative to the process cwd) once `ms` has elapsed.  `name` is restricted to `[A-Za-z0-9_-]`. |
| `SIMEARTH_MOUSE_SCRIPT` | Now accepts up to 256 events (was 64).  Existing `ms:x:y:buttons` format unchanged. |
| `SIMEARTH_TRACE=1` + input scripts | Logs delivered input as `[INPUT] key XXXX at N ms (...)` and `[INPUT] mouse x,y buttons=B at N ms (...)`.  Mouse script parsing now also works with `SIMEARTH_KEYS` unset. |

Playtest runs each scenario in its own directory under `work/playtest/` so
the relative `work/` snapshot/exit files do not collide or depend on wall
clock ordering between scenarios.  Snapshots are compared on the region
below the animated top status line (y >= 60) to avoid false diffs from that
display updating every second.

## Lift seeds promoted for UI/input paths

While exercising menus and keys, three dispatch misses were reached that the
boot seed list did not cover.  They were promoted via the documented
`analysis/lift_misses.txt` workflow (still 0 lift errors, no unresolved
stubs hit):

| Linear | Meaning / reached by | Behaviour after promotion |
|--------|------------------------|---------------------------|
| `0x1763A` | Cursor save/draw/restore routine `1692:0D1A` (entered one `nop` before existing `fn_1763B`), called on mouse clicks/menu title bar | No longer misses; cursor shape updates work. |
| `0x0BCE7` | Keyboard-handler switch case for Enter/CR (`0BA9:0257`), reached by pressing Enter in main/Help/menu state | Enter delivery/dismissal works without miss. |
| `0x0BE70` | Keyboard-handler switch case reached by digit key events | Digit key events run without miss. |

The lift report is regenerated (`lifted resident=1023 overlay=263 total=1286`,
`chunks=18`, `lift_errors=0`; the overlap of case handlers inside the
keyboard switch function is how the seeded driver handles switch-table
targets).

## Scenario checklist and results

Full suite run (`py -3.14 tools/playtest.py`, `10 scenario(s)` in ~115 s,
0 failures).  Every scenario also checks: boot banner, EGA mode 10h, overlay
0 load, PC speaker init, no `run-time error`/`stack overflow`, no
`[disp] ... MISS`, no unhandled INT 10h/16h/21h/33h or port I/O, no
`[chkstk] FAIL`; watchdog exit code 3 is expected for a live game.

| Scenario | Inputs driven | Pass criteria / observed evidence | Result |
|----------|---------------|-----------------------------------|--------|
| `title_main_help` | Enter at 1500 ms; Enter at 3800 ms | Splash -> main screen diff 61534 px; second Enter dismisses Help window diff 70776 px; main map 640x350, 13 colours, nonblack samples 5392; idle map diff 0; guest `1692:05F0` timer handler 126 dispatches. | PASS |
| `view_icons` | Click all 12 bottom view icons: Geosphere (3), Hydrosphere (3), Atmosphere (3), Bio (2), Civ (1) at y=300 | Each click changes map/UI >1500 px (observed ~67.7k px diffs), all 12 settled screen hashes distinct, all clicks delivered. | PASS |
| `left_controls` | Click 5 data-layer buttons (Oceans, Biomes, Cities, Life, Events), 6 climate overlay buttons (Heat, Rainfall, Winds, SeaFlow, SeaHeat, Magma), 6 left tool icons | Every button produces a map/UI redraw >1500 px (observed ~53k-70k px); clicks delivered. | PASS |
| `right_buttons` | Click Edit (583,294), Globe (583,306), Info (583,320) | Three distinct screen states, each transition >1500 px (~67.4k px observed). | PASS |
| `menu_titles` | Click six top menu titles (File, Windows, Models, Graphs, Options, Speed) at y=8; Enter closes each panel | Each title opens a distinct full-width panel (open diff ~67k px, six unique hashes); Enter restores base map (closed diff <300 px). | PASS |
| `keyboard_events` | Enter x2, then digit `1`, Down, Esc, Space, `e`, `q`, F1, Tab | All 10 keys delivered; no dispatch misses after keyboard switch seeds; map unchanged (diff 0) and process stays alive. | PASS |
| `titlebar_zoom` | Click Earth/Map window title bar at (50,29) | Switches to zoomed terrain/Edit-style map view (diff 62486 px), stable after settle. | PASS |
| `file_actions` | Open File menu (10,8), click DOSBox reference New Planet item (50,29) | No dispatch miss/crash; File title opens text panel; item reference click does not open the copy-protection/New Planet dialog. Reported as **BLOCKED** (see below). | PASS (blocked) |
| `save_load_attempts` | Open File menu, click reference Load (50,42) and Save (50,54) | No dispatch miss/crash; no dialog or DOS file operation after menu open (`dos_file_op=False`), screen only changes to zoomed view. Reported **BLOCKED**. | PASS (blocked) |
| `dos_exit_attempt` | Open File menu, click reference Quit (50,122) | No dispatch miss/crash; guest does not terminate (watchdog exit 3, no `lifted program terminated via DOS exit code`). Clean DOS exit path reported **BLOCKED**. | PASS (blocked) |

Note: clicking the left-panel white `CO2/Exp` box at `(37,284)` produced
only cursor movement (no redraw) in the current build; it is treated as an
indicator/not a normal climate toggle and is not required by the suite.

## DOSBox 0.74-3 reference UI (used to calibrate coordinates)

Reference binary: `C:\Users\steph\Documents\emulators\emulators\DOS\DOSBox-0.74-3\DOSBox.exe`
with a config mounting the read-only original game directory at `C:` and
running `simearth.exe`.  Captures were taken into ignored `work/` only; no
game pixels or files are committed.  Reference observations:

- After startup the screen has the menu bar (`File Windows Models Graphs
  Options Speed Data Sound`, logical y 0..17), the Earth/Map and Terrain Map
  windows, and the green-title Help window (`WELCOME TO SIMEARTH ...`) at
  logical x~105..500, y~116..290.  Enter dismisses the Help window; clicking
  the Earth title bar switches to the zoomed tile-map/Edit view.
- Menu title logical x-ranges: File 0..30, Windows 40..120, Models 136..190,
  Graphs 208..254, Options 272..345, Speed 350..410, Data/Sound ~424..500.
- File dropdown items (logical row centres, x~5..100): New Planet (y 29),
  Load Planet (42), Save Planet (54), Save As... (68), Snapshot (97),
  Quit (122).
- File -> New Planet opens a red copy-protection question dialog (`Density
  of Earth/Venus (water=1)? (Refer to Appendix C in the manual)` with a
  `Continue` button at logical ~(374,153)); the manual value for Venus is
  5.24 (`!MANUAL.TXT`).  Continue opens the New Planet window with
  Experimental/Easy/Average/Hard modes and planet choices (Random Planet,
  Earth modern, Aquarium, Mars, Stag Nation, Venus, Earth Cambrian,
  Daisyworld).  Easy + Random Planet opens the name/time-scale dialog
  (Geologic, Evolution, Civilized, Technology, Begin, Cancel); Begin shows
  the "THE DAWN OF GAIA" intro and starts the planet.  These coordinates are
  recorded in `tools/playtest.py` for when menu activation works.
- Right-side Edit/Globe/Info buttons in DOSBox open the zoomed Edit terrain
  window, full Globe map, and Info panel at the bottom-right respectively.

## Discovered blocker: top-menu dropdown activation / window rendering

**Symptom:** In the Recomp build, clicking a top menu title opens a large
white multi-line text panel in the central Help-window rectangle
(x~104..495, y~131..287) whose content changes per menu title; the DOSBox
reference draws the compact cyan dropdown under the clicked title instead.
Pressing Enter closes the panel.  Clicking the reference dropdown item
coordinates falls through to the underlying Earth/Map window title bar
(`(50,29)` toggles the zoomed terrain view), so no menu item action occurs:
New Planet never shows the copy-protection dialog, Load/Save produce no DOS
file activity, and Quit does not terminate the guest.  Right-side Edit/Info
clicks likewise show text panels rather than the DOSBox Edit terrain / Info
panel (Globe returns the clean map).  Text inside these panels also renders
as broken horizontal glyph fragments, and several overlapping windows show
stale/clipped content.

**Reproduction:**

```powershell
$env:SIMEARTH_HEADLESS='1'
$env:SIMEARTH_TRACE='1'
$env:SIMEARTH_DIR='C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth'
$env:SIMEARTH_WATCHDOG='7'
$env:SIMEARTH_KEY_SCRIPT='1200:1c0d;2400:1c0d'
$env:SIMEARTH_MOUSE_SCRIPT='0:600:340:0;3600:10:8:0;3700:10:8:1;3800:10:8:0;4400:50:29:0;4500:50:29:1;4600:50:29:0'
$env:SIMEARTH_SNAP_SCRIPT='3200:base;4200:file_open;5400:new_planet'
.\build\simearth_recomp.exe --game-dir $env:SIMEARTH_DIR
```

Observed: exit code 3 (watchdog); `work/snap_file_open.bmp` differs from
`base` by ~67k pixels in the central panel; `work/snap_new_planet.bmp`
becomes the zoomed terrain view (diff ~80k px from menu view) with no
dialog, no `[DOS] create`, no termination; trace ends
`0 missed this run, 0 on the list`.  The same behavior occurs when running
from the suite (`file_actions`, `save_load_attempts`, `dos_exit_attempt`).

**Scope/next owner:** This looks like window/menu popup drawing and z-order/
hit-testing in the shared runtime/video path (`src/recomp/runtime16.c`,
`src/recomp/video.c` were not modified here).  When that is fixed, the
scenario coordinates in `tools/playtest.py` (`FILE_*`, `DLG_CONTINUE`,
`NEW_PLANET_*`) are ready to drive the full New Planet / save / load / Quit
flows.

## Remaining untested paths

- New-game setup end-to-end (copy-protection question answer/text entry,
  difficulty/scenario choices, name/time-scale dialog, "THE DAWN OF GAIA"
  intro, actual new-planet simulation) — blocked by menu activation.
- Save Planet / Save As / Snapshot / Load Planet file I/O and dialogs —
  blocked by menu activation.
- Clean DOS exit path (exit code 0 via File -> Quit) — blocked by menu
  activation; only watchdog exit code 3 is currently verified.
- Actual menu commands under Models, Graphs, Options, Speed, Data, Sound —
  menu panels open/close and are distinct, but item actions are blocked by
  the same dropdown activation issue.
- Semantic correctness of map layers/climate overlays and tool actions
  (current suite checks visible redraw/change + trace health; many redraws
  have rendering artifacts/clipped text from the shared video path).
- Interactive Win32/SDL window input, audio output beyond speaker/PIT init,
  alternate display modes, Linux/macOS runtime, and automated DOSBox
  pixel/state differential (DOSBox was used manually for reference).
