# DOSBox 0.74-3 reference conformance harness

Date of this work: 2026-12-17, Windows host.  This document covers the new
automated reference harness in `tools/conformance.py`.  Existing docs
(`AGENTS.md`, `README.md`, `docs/ROADMAP.md`, `docs/TESTING.md`) are unchanged.

## What the harness does

`tools/conformance.py` drives both implementations through the same input
scenario and compares the resulting 640x350 mode-10h frames:

1. Copies the user's SimEarth installation to a temporary session directory
   (never the repo, never modifies the original files).
2. Generates a minimal DOSBox 0.74-3 config (mounts the copy as `C:`, runs
   `SIMEARTH.EXE`, sets the capture directory, `output=surface`,
   `windowresolution=original`, `scaler=normal2x`, `autolock=false`,
   `nosound=true`).
3. Launches `DOSBox.exe -conf <gen> -noconsole`, finds the visible `SDL_app`
   window whose title contains `SIMEARTH`, moves it into an uncovered part of
   the desktop, clicks its title bar to give it real keyboard focus, sends
   scan-code key presses and absolute mouse moves/clicks (guest EGA pixels map
   linearly to the SDL window client area via `ClientToScreen`), and captures
   frames with DOSBox's `Ctrl+F5` PNG screenshot hotkey.
4. Runs `simearth_recomp.exe` headlessly (`SIMEARTH_HEADLESS=1`,
   `SIMEARTH_TRACE=1`, scripted `SIMEARTH_KEYS` / `SIMEARTH_MOUSE_SCRIPT`,
   `SIMEARTH_WATCHDOG`) in a separate temp cwd and collects its
   `work/timeout.bmp` snapshot.
5. Decodes DOSBox indexed PNG and recomp 24-bit BMP with a pure-stdlib
   decoder (no PIL/numpy/pywin32 needed) and reports whole-frame and per-region
   metrics: exact pixel match %, near (<=16 per channel) %, mean absolute RGB
   error, palette sets/Jaccard, top colour-swap pairs, and an 80x44 ASCII
   difference map (`diff.txt`).  Recomp trace logs are scanned for dispatch
   misses/unhandled services/ports.

Artifacts go to the gitignored `work/conformance/` directory by default:
`<scenario>/dosbox.png`, `recomp.bmp`, `diff.txt`, `report.json`,
`dosbox.conf`, `dosbox.log`, `recomp.log`, plus `summary.json`.  The temporary
game copy/config lives under
`%LOCALAPPDATA%\Temp\opencode\simearth_conformance\` and is removed after each
scenario unless `--keep-temp` is passed.  No game data is copied into the repo.

## Scenarios

Guest coordinates are EGA mode-10h pixels in 640x350.  Observed boot flow in
both implementations: the game enters the main map/terrain window with an
automatic `WELCOME TO SIMEARTH` Help dialog open, then overlays the
Maxis/SimEarth splash window until dismissed by a key/click.  In DOSBox the
first seconds also show a loading/transition screen (blue wave tiles with an
hourglass) before the splash; the scenarios wait long enough to skip it.

| Scenario | DOSBox steps | Recomp script | Resulting state |
|---|---|---|---|
| `splash` | wait 4.0 s, move pointer to (320,175), capture | no keys, watchdog 2 s | Splash overlay on top of initial main map/Help |
| `boot_help` | wait 2.0 s, Enter, wait 1.5 s, move pointer (320,175), capture | keys `1c0d`, key period 400 ms, watchdog 3 s | Main map + automatic Help dialog |
| `main_map` | wait 2.0 s, Enter, wait 0.8 s, click (320,318) [closes Help], wait 0.8 s, move pointer (320,175), wait 0.4 s, capture | Enter at 400 ms; mouse click (320,318) at 2000/2100 ms; move to (320,175) at 2600 ms; watchdog 4 s | Clean main map / terrain view |
| `tab_click` | as `main_map`, then click (320,318) again, wait 1.5 s, capture | as `main_map`, plus click (320,318) at 3200/3300 ms; watchdog 5 s | Atmosphere tab selected: `Atmosphere Model` window in DOSBox |

Why a click instead of a second Enter in `main_map`: DOSBox closes the Help
dialog with a second Enter, but the current recomp does not (repeated Enters
with 0.4-2.0 s spacing still leave Help open); a left click outside the dialog
closes it in both.  This is itself a divergence worth tracking; once recomp
Enter handling is fixed the scenario inputs can use Enter on both sides.

## Commands verified on this host

Prerequisites (already required by the project):

```powershell
py -3.14 tools/lift_simearth.py
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release
```

Run the whole conformance suite (automation + capture + comparison):

```powershell
py -3.14 tools\conformance.py run --scenario all
```

Default exit code is 0 when every scenario was captured/compared and the
recomp trace has no runtime issues; each scenario still prints a `MATCH`/`DIFF`
line against `--min-exact` (default 85%) and writes `work/conformance/summary.json`.
Add `--check` to turn threshold misses into exit code 1:

```powershell
py -3.14 tools\conformance.py run --scenario main_map --check --min-exact 85
```

Useful subcommands:

```powershell
# Capture only the DOSBox reference frames
py -3.14 tools\conformance.py reference --scenario boot_help

# Compare any two frames (PNG indexed/RGB/RGBA or BMP 8/24/32)
py -3.14 tools\conformance.py compare work\conformance\main_map\dosbox.png `
    work\conformance\main_map\recomp.bmp --diff-map work\conformance\diff.txt

# Write a DOSBox config for manual use (see manual procedure below)
py -3.14 tools\conformance.py conf --game-dir <game-copy> `
    --captures <workdir>\captures --out <workdir>\dosbox.conf
```

Useful options on `run`/`reference`: `--game-dir` (defaults to `SIMEARTH_DIR`
or the standard install path), `--dosbox-exe`, `--recomp-exe`, `--out`,
`--temp-dir`, `--verbose`, `--keep-temp`.

## Observed results (2026-12-17, all scenarios)

`py -3.14 tools\conformance.py run --scenario all --verbose` completed with
all four DOSBox frames and all four recomp snapshots captured.  Recomp log
check: boot banner, mode 10h, overlay 0 loaded, `issues=none` in every
scenario; exit code 3 (watchdog) in every scenario.  Whole-frame metrics
from a run where all four resulting states were visually confirmed (terrain
map content is randomized per process and splash/timer animation phase can
shift, so whole-frame and `center_map` percentages vary between runs; repeated
runs observed e.g. `main_map` whole-frame 58-70% and `tab_click` 50.5%):

| Scenario | Exact match | Near<=16 | MAE | Palette (DOSBox/recomp/common) | top_chrome | left_chrome | center_map | bottom_chrome |
|---|---:|---:|---:|---|---:|---:|---:|---:|
| `splash` | 83.18% | 83.18% | 24.27 | 14/14/14 (Jaccard 100%) | 86.6% | 92.9% | 77.0% | 99.0% |
| `boot_help` | 71.09% | 71.09% | 43.76 | 14/14/14 (Jaccard 100%) | 88.9% | 92.9% | 52.0% | 99.0% |
| `main_map` | 69.60% | 69.60% | 36.71 | 14/14/14 (Jaccard 100%) | 87.9% | 92.9% | 49.6% | 99.3% |
| `tab_click` | 50.50% | 50.50% | 59.23 | 14/14/14 (Jaccard 100%) | 68.2% | 92.9% | 23.3% | 98.9% |

Region rectangles: `top_chrome` (0,0)-(640,100), `left_chrome`
(0,100)-(68,300), `center_map` (68,100)-(640,300), `bottom_chrome`
(68,300)-(640,350).  The region split is coarse; the map window edge/textured
backdrop straddles the left/center boundary.

What was visually confirmed from the captured frames:

- **Palette matches**: every frame uses the same 14 EGA colours (100% palette
  Jaccard), including the splash overlay.  The earlier concern about a palette
  mismatch was a misread of the boot transition screen; actual frames match
  the standard mode-10h palette.
- **Splash artwork matches closely**: the Maxis/SimEarth/Nasa splash overlay
  is present in both; the full-frame difference is dominated by the screen
  behind the splash (see below).
- **Terrain map content is randomized**: the no-game screen shows a "typical
  planet" world map; its pixel content differs between DOSBox and recomp runs
  (and between runs of the same binary), so `center_map` exact match is not
  expected to reach 100% on this screen.  Static UI chrome is the conformance
  target for these scenarios.
- **Conformance gaps found in recomp rendering** (see `diff.txt` and
  `work/conformance/*/` images):
  - The top menu bar (`File Windows Models Graphs Options Speed DataSound`) is
    blank cyan in the recomp; the `Earth` / `Terrain Map` window titles are
    missing/garbled; the top status lines contain garbled boxes/marks instead
    of the DOSBox text.
  - The automatic Help dialog in `boot_help` renders as large blank white/gray
    bars with missing text in the recomp; DOSBox shows the full help paragraphs.
  - In `tab_click`, DOSBox opens the cyan `Atmosphere Model` diagram window;
    the recomp instead shows a white/garbled dialog content area with broken
    glyph fragments (same rendering class of issue).
  - Side-panel and bottom-tab labels (e.g. `Geosphere`, `Hydrosphere`,
    `Atmosphere`, `Bio`, `Civ`, `Heat`, `Rainfall`, ...) and icons match
    closely; the remaining few percent in those regions are boundary pixels
    and minor icon/button edges.
  - Input behaviour difference: a second Enter does not close the Help dialog
    in the recomp (0.4 s, 1.0 s, 2.0 s key periods and Escape were tried);
    it closes in DOSBox.  Left-clicking outside Help closes it in both.
- **Mouse mapping verified**: moving/clicks at guest (320,175) and (320,318)
  land at those pixels in DOSBox (cursor arrow position and the resulting
  Atmosphere Model selection match the recomp's scripted coordinates).  The
  host desktop is 150% DPI-scaled, so the tool maps guest pixels through the
  window's actual client rect + `ClientToScreen` rather than assuming pixels.

## Manual reference procedure (fallback)

If the automated DOSBox window focus cannot work in a session (no interactive
desktop, locked workstation, or another always-on-top window), use this
manual procedure and `compare` on the saved frames:

1. Copy the game directory to a temp folder, e.g.
   `%LOCALAPPDATA%\Temp\opencode\simearth_manual\game` (do not point DOSBox
   at the original install if you want to be sure it stays read-only).
2. Generate a config:

   ```powershell
   py -3.14 tools\conformance.py conf `
     --game-dir "$env:LOCALAPPDATA\Temp\opencode\simearth_manual\game" `
     --captures "$env:LOCALAPPDATA\Temp\opencode\simearth_manual\captures" `
     --out "$env:LOCALAPPDATA\Temp\opencode\simearth_manual\dosbox.conf"
   ```

3. Start DOSBox:
   `C:\Users\steph\Documents\emulators\emulators\DOS\DOSBox-0.74-3\DOSBox.exe -conf "$env:LOCALAPPDATA\Temp\opencode\simearth_manual\dosbox.conf" -noconsole`
   (equivalent conf settings: `output=surface`, `windowresolution=original`,
   `scaler=normal2x`, `autolock=false`, `machine=svga_s3`, `cycles=auto`,
   `nosound=true`, `captures=<captures dir>`).
4. Wait until the dog/loading transition is past and the Maxis/SimEarth splash
   is visible (~4 s after the DOSBox window appears).  Click the DOSBox title
   bar once if it is not the foreground window.
5. Capture the splash: press `Ctrl+F5`; DOSBox writes `simearth_000.png`
   into the captures directory.
6. Dismiss the splash with `Enter`; wait ~1.5 s; capture again -> main map with
   `Help` dialog (`boot_help` state).
7. Close the Help dialog (in DOSBox `Enter` works, or left-click guest
   (320,318), which is inside the bottom tab strip just below the dialog).
   Move the DOS pointer roughly to the middle of the map (guest ~320,175) and
   capture -> clean main map (`main_map` state).
8. With the Help dialog closed, left-click guest (320,318) (`Atmosphere` tab)
   and capture -> Atmosphere Model window (`tab_click` state).
9. Run the matching recomp scenarios to get BMPs:

   ```powershell
   py -3.14 tools\conformance.py reference --scenario all   # DOSBox side only
   # or reproduce recomp snapshots via run (it overwrites artifacts) or direct env:
   $env:SIMEARTH_DIR="C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth"
   $env:SIMEARTH_HEADLESS="1"; $env:SIMEARTH_TRACE="1"; $env:SIMEARTH_WATCHDOG="4"
   $env:SIMEARTH_KEYS="1c0d"; $env:SIMEARTH_KEY_PERIOD="400"
   $env:SIMEARTH_MOUSE_SCRIPT="0:320:175:0;2000:320:318:1;2100:320:318:0;2600:320:175:0"
   .\build\simearth_recomp.exe --game-dir $env:SIMEARTH_DIR
   ```

10. Compare any captured DOSBox PNG against the recomp BMP:

   ```powershell
   py -3.14 tools\conformance.py compare <capture.png> work\timeout.bmp `
     --diff-map work\conformance\manual_diff.txt
   ```

## Limitations / notes

- Windows-only automation: uses `user32` via ctypes (`EnumWindows`,
  `SetWindowPos`, `SetCursorPos`, `mouse_event`, `keybd_event`,
  `GetForegroundWindow`).  No pywin32 dependency in the script; pure stdlib.
- The harness runs behind the current foreground OpenChamber window by moving
  DOSBox to the free right side of the virtual desktop and clicking its title
  bar.  It re-locates its own window by process id before every action (so
  another concurrent DOSBox session or a foreground-stealing window does not
  confuse it), retries with alternate positions and topmost z-order fallback,
  retries a failed reference scenario once, and raises a clear error if focus
  still cannot be acquired.  If another process kills this DOSBox instance
  mid-run, the harness reports the exited process/log; rerun when the desktop
  is quiet.
- DOSBox input/capture is real-time; scenarios use fixed settle waits tuned
  for the default `cycles=auto` (~2-3 s game startup, splash waits 4 s).
  Animation phases (splash globe, timers) can differ by a frame between runs.
- The terrain map shown with no game in progress is randomized; exact pixel
  comparison of `center_map` is informational, not a pass criterion for the
  current scenarios.  A future scenario starting a deterministic `New Planet`
  game or using a fixed map seed would make the map region comparable.
- Current `run` reports `DIFF` for all four scenarios at the 85% whole-frame
  threshold because of the real text/dialog rendering gaps and randomized map;
  `--check` therefore exits 1.  The recomp trace itself is clean (no dispatch
  misses/unhandled vectors/ports).
- No core runtime source was modified by this workstream.
