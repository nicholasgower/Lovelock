# DOSBox 0.74-3 reference conformance harness

Date of this run: 2026-12-18, Windows host.  Automated reference harness in
`tools/conformance.py`.

## What the harness measures

`tools/conformance.py` drives DOSBox 0.74-3 and the native recomp through the
same input scenarios:

1. Copies the user's SimEarth installation to a temporary session directory
   (never the repo, never modifies or commits the original files).
2. Generates a minimal DOSBox config (mounts the copy as `C:`, runs
   `SIMEARTH.EXE`, `output=surface`, `windowresolution=original`,
   `scaler=normal2x`, `autolock=false`, `nosound=true`).
3. Launches DOSBox, finds its visible `SDL_app` window titled with `SIMEARTH`,
   moves/focuses it, sends scan-code keys, mouse clicks and press-drag-release
   menu drags mapped through `ClientToScreen`, and captures frames with
   DOSBox's `Ctrl+F5` PNG screenshot hotkey.
4. Runs `simearth_recomp.exe` headlessly (`SIMEARTH_HEADLESS=1`,
   `SIMEARTH_TRACE=1`, scripted keys/mouse, watchdog) in a separate temp cwd
   and collects its `work/timeout.bmp` snapshot.
5. Decodes the DOSBox PNG and recomp BMP with pure-stdlib decoders and
   reports:
   - whole-frame exact/near pixel match %, MAE, palette sets/Jaccard and the
     legacy coarse regions (`top_chrome`, `left_chrome`, `center_map`,
     `bottom_chrome`);
   - **static UI chrome** exact match over explicit fixed rectangles that
     exclude the no-game procedural terrain/backdrop, the scrolling Earth
     caption and the software cursor, with a per-region breakdown;
   - recomp trace issues (dispatch misses, unhandled services/ports, guest
     errors);
   - for `new_planet_mars_save`, a **deterministic save-file differential**
     between the DOSBox and recomp `.pla` files, plus a repeated recomp run
     for byte-for-byte determinism.
6. Artifacts go to gitignored `work/conformance/`: `<scenario>/dosbox.png`,
   `recomp.bmp`, `diff.txt`, `report.json`, `recomp.log`, DOSBox config/log,
   and `dosbox.pla`/`recomp.pla` (plus `repeat/recomp.pla`) for the save
   scenario.  `summary.json` aggregates all scenarios.

### Static chrome regions

Guest coordinates are EGA mode-10h 640x350 pixels, `(x0, y0) - (x1, y1)`
half-open, non-overlapping, total 88,066 pixels:

| Region | Rectangle | Pixels | Why |
|---|---|---|---|
| `menu_bar` | (0,0)-(640,18) | 11,520 | Top menu bar |
| `earth_title` | (0,18)-(640,36) | 11,520 | Earth window title bar |
| `left_panel` | (0,36)-(64,294) | 16,512 | Left tools/edit buttons/info box |
| `terrain_title` | (88,76)-(640,92) | 8,832 | Terrain Map title bar |
| `terrain_caption` | (160,92)-(528,106) | 5,152 | Static No Game caption strip |
| `bottom_dock` | (90,290)-(640,333) | 23,650 | Bottom view icons/tabs/legend/buttons |
| `footer` | (0,333)-(640,350) | 10,880 | Grey footer band |

Excluded dynamic areas: the no-game "typical planet" terrain/backdrop
(`center_map` and background strips), the horizontally scrolling "No Game in
Progress..." banner inside the Earth window, the software cursor, and the
empty gaps between the left panel and bottom dock.  In repeated captures on
this host the no-game terrain map itself was identical across repeated runs of
the same binary, but the DOSBox and recomp maps were different images
(coincidentally ~48% exact pixel overlap); it is therefore not a meaningful
pixel-comparison target and is excluded from the chrome metric.  The legacy
whole-frame/coarse-region numbers are still reported for reference.

## Scenarios

Both players enter the main map/terrain window with an automatic
`WELCOME TO SIMEARTH` Help dialog, overlaid by the Maxis/SimEarth splash
until dismissed.  Recomp mouse scripts first move the pointer once after boot
(`0:100:100:0;700:320:175:0`) because the guest mouse callback latches the
first polled position without dispatching a motion event; this puts the
software cursor at the same guest position as DOSBox's `move` step.

| Scenario | DOSBox steps | Recomp script | Resulting state |
|---|---|---|---|
| `splash` | wait 4.0 s, move (320,175), capture | no keys, pointer moves to (100,100) then (320,175), watchdog 2 s | Splash overlay on top of initial main map/Help |
| `boot_help` | wait 4.0 s, Enter, wait 1.5 s, move (320,175), capture | key `1c0d` at ~1200 ms, same pointer moves, watchdog 4 s | Main map + automatic Help dialog |
| `main_map` | wait 4.0 s, Enter, wait 1 s, Enter, wait 1 s, move (320,175), wait 0.4 s, capture | keys `1c0d,1c0d` (1200 ms period), pointer moves, watchdog 4 s | Clean main map / terrain view |
| `tab_click` | as `main_map`, then click (320,318), wait 1.5 s, capture | as `main_map` plus click (320,318) at 3200/3300 ms, watchdog 5 s | `Atmosphere Model` diagram window selected |
| `new_planet_mars_save` | wait 4 s, Enter x2 to clean main map; File->New Planet drag (10,8)->(50,29); Continue click (374,153); Mars click (373,200); Enter to close Help; Speed->Pause drag (375,8)->(375,70); File->Save Planet drag (10,8)->(50,55); click File Name (300,58); type `mars`; click Save (388,168); capture `Saved correctly` modal; click Continue (313,188) so DOSBox flushes `mars.pla` to 40,987 bytes | key script `1200:1c0d;2400:1c0d;8200:1c0d;15600:326d;16000:1e61;16400:1372;16800:1f73`; matching mouse drag/click timeline; watchdog 21 s | Built-in Mars scenario, paused, saved as complete `mars.pla`; final snapshot shows `Saved correctly` modal |

## Commands and pass/fail criteria

```powershell
py -3.14 tools/lift_simearth.py
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release
py -3.14 tools\conformance.py run --scenario all --check --verbose
```

`--check` exits 1 if any scenario has:
- any recomp trace issue (`issues` non-empty);
- static chrome exact match below `--min-chrome` (default **85%**); or
- for `new_planet_mars_save`: a failed save differential (missing file, wrong
  planet name, wrong size, or mismatch in the stable prefix `[0, 0x8080)`) or
  a failed repeated-recomp determinism check.

`--min-exact` (default 85%) remains as an **informational** whole-frame
threshold; it is printed as MATCH/DIFF but does not gate `--check` because
the excluded terrain dominates the whole frame.  Raise `--min-chrome` (for
example to 95% or 100%) after the known static UI divergences listed below
are fixed.

Other subcommands still work:

```powershell
py -3.14 tools\conformance.py reference --scenario boot_help
py -3.14 tools\conformance.py compare work\conformance\main_map\dosbox.png `
    work\conformance\main_map\recomp.bmp --diff-map work\conformance\diff.txt
py -3.14 tools\conformance.py conf --out work\conformance\manual_dosbox.conf
```

## Observed results (2026-12-18, final run)

`py -3.14 tools\conformance.py run --scenario all --check --verbose` exited
**0**; all five DOSBox captures/recomp snapshots and both save files were
produced; every recomp log reported `boot=True mode10=True ovl0=True;
issues=none` (exit code 3 watchdog).  Every frame has 14/14 shared EGA palette
colours (Jaccard 100%); near<=16 match equals exact match in every frame.

| Scenario | Whole exact | **Static chrome exact** | Chrome MAE | menu_bar | earth_title | left_panel | terrain_title | terrain_caption | bottom_dock | footer |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `splash` | 80.40% | **90.06%** | 18.770 | 57.2% | 100.0% | 98.5% | 100.0% | 30.6% | 100.0% | 100.0% |
| `boot_help` | 64.20% | **88.26%** | 23.340 | 57.2% | 100.0% | 98.5% | 100.0% | 0.0% | 100.0% | 100.0% |
| `main_map` | 66.62% | **88.26%** | 23.340 | 57.2% | 100.0% | 98.5% | 100.0% | 0.0% | 100.0% | 100.0% |
| `tab_click` | 78.69% | **92.01%** | 13.641 | 57.2% | 100.0% | 98.5% | 100.0% | 65.8% | 99.6% | 100.0% |
| `new_planet_mars_save` | 93.96% | **92.42%** | 12.668 | 57.2% | 99.9% | 98.5% | 99.8% | 71.7% | 100.0% | 100.0% |

Chrome pixel totals: `splash` 79,308/88,066; `boot_help`/`main_map`
77,730/88,066; `tab_click` 81,029/88,066; `new_planet_mars_save`
81,394/88,066.  `terrain_caption` varies with what overlaps it: fully visible
in `boot_help`/`main_map` (0.0%), partly covered by the splash artwork
(`splash` 30.6%) or Atmosphere window (`tab_click` 65.8%) or save modal
(`new_planet_mars_save` 71.7%).  In `tab_click`, `bottom_dock` is 99.6%
because the cursor rests on the Atmosphere tab inside that rectangle.  In
`new_planet_mars_save`, `earth_title`/`terrain_title` are 99.9%/99.8%
because their displayed simulation year digits differ between the real-time
DOSBox and recomp runs.

### Deterministic save differential (`new_planet_mars_save`)

Both sides saved a complete 40,987-byte `mars.pla`; the `.pla` header planet
name parsed from offset 2 is `Mars` on both sides.  Collected artifacts:
`work/conformance/new_planet_mars_save/{dosbox.pla,recomp.pla}` and
`repeat/recomp.pla`.

| Check | Result |
|---|---|
| Planet name / size | `Mars` / 40,987 bytes vs `Mars` / 40,987 bytes — PASS |
| Stable prefix `[0, 0x8080)` = first 32,896 bytes (header + scenario terrain/initial state) | **exact byte-for-byte match**; both SHA-256 `ee2ad00c99460e5cc88209c4980b429f4c98a6291b8c68d260e597869f3fc660` |
| Whole file | 92.14% bytes equal (37,766/40,987); 3,221 differing bytes; first mismatch at offset **32,896 = 0x8080** |
| Dynamic suffix `[0x8080, end)` (8,091 common bytes) | 60.19% bytes equal (4,870/8,091); 0x8080 begins a time-evolving simulation/climate table (observed 20-byte blocks at 32-byte strides, plus a few later state fields) |
| DOSBox `.pla` SHA-256 | `06fd15feaa6adebfcec760fd082f2aa74f3370ef51ff1d01e5ebf506a603418b` |
| Recomp `.pla` SHA-256 | `10480e6b41b98dbae98aeae43bacad89d59c45d05b6e744ea5a465b727b5930d` |
| Recomp repeated run (`repeat/recomp.pla`) | **byte-identical** to first recomp save (0 diff bytes, same SHA-256, 40,987 bytes) — PASS |

The suffix difference is simulation-time dependent: both runs save the same
built-in Mars scenario paused and written by the same game code, but DOSBox
and the recomp pause after slightly different numbers of 18.2 Hz simulation
ticks (observed displayed dates e.g. 1.0 vs 1.3 years; a deliberately later
recomp pause changed the same 0x8080 table values and some later fields).
The save differential therefore intentionally treats bytes `[0, 0x8080)` as
the stable header/initial-state differential and reports the suffix as
time-varying rather than pretending it is bit-identical under unsynchronized
real-time runs.

### Known static UI divergences exposed by the chrome metric

The 85% `--min-chrome` threshold passes on these runs (all scenarios
88.26–92.42%), but the per-region breakdown honestly shows three unresolved
visual differences that were previously hidden inside the coarse "chrome
80–99%" numbers:

1. **Menu bar titles inverted (`menu_bar` 57.22%):** the seven top menu title
   cells (rows 1–14; `File`, `Windows`, `Models`, `Graphs`, `Options`,
   `Speed`, `DataSound`) are cyan background + blue text in DOSBox
   (`(85,255,255)` / `(0,0,170)`), but blue background + cyan text in the
   recomp.  This is 4,928 pixels: 3,709 cyan→blue and 1,219 blue→cyan; all
   other menu-bar pixels match.  Reproduces in every scenario.
2. **Terrain caption strip inverted (`terrain_caption` 0.0% when fully
   visible):** rectangle (160,92)-(528,106), 5,152 pixels, is pure
   black/white inversion: DOSBox white background + black text, recomp black
   background + white text (4,124 white→black and 1,028 black→white pixels).
   This is the static caption strip, not the scrolling Earth banner.
3. **Left info-box strip inverted (`left_panel` 98.45%):** rectangle
   (28,125)-(60,133), 256 pixels, is white/dark-grey inverted inside the
   otherwise matching left panel (231 white→grey and 25 grey→white pixels).

Debug inspection of EGA writes (temporary trace of `0x3CE/0x3CF` register and
VRAM writes, reverted) showed the game programming GC set/reset/logical
ops/modes around these text/box draws; the root cause was not fixed in this
task.  These are real rendering divergences, not random-map noise.  The
remaining chrome regions are exact: `earth_title`, `terrain_title`,
`bottom_dock`, `footer` all 100% when nothing is overlaid/cursor-drawn there.

### What is confirmed

- **Palette:** identical 14-colour EGA mode-10h palette in every frame
  (14/14 shared, 100% Jaccard).
- **Text/UI layout:** menu bar geometry, Earth/Terrain title bars, left
  tools/edit buttons, bottom view icons/tabs/legend/Edit-Globe-Info buttons
  and footer line up pixel-for-pixel except the three color-inversion regions
  above.
- **Input behavior:** Enter dismisses splash and closes Help in both;
  press-drag-release File/Speed menus work; Atmosphere click opens the
  diagram in both; pause/save flow writes `mars.pla` on both; recomp trace
  has no dispatch misses, unhandled services/ports or guest errors.
- **Deterministic scenario state:** built-in Mars save is byte-identical
  across two recomp runs; its first 32,896 bytes (name + scenario/initial
  state) match DOSBox exactly.

## Manual reference procedure

If automated DOSBox focus cannot work in a session, use the `conf` subcommand
to write a DOSBox config for a copied game directory and capture frames with
`Ctrl+F5` manually; compare with `tools/conformance.py compare`.  See
`tools/conformance.py --help` and the `conf` generator for settings
(`output=surface`, `windowresolution=original`, `scaler=normal2x`,
`autolock=false`, `machine=svga_s3`, `cycles=auto`, `nosound=true`).

## Limitations / notes

- Windows-only DOSBox automation (ctypes `user32`; stdlib only, no pywin32).
- DOSBox input/capture is real-time; waits are tuned for default `cycles=auto`
  (initial wait 4 s).  On a shared interactive desktop other test runs can
  steal focus or leak clicks; the harness retries foreground activation and
  restarts aborted drags, and `run` retries a DOSBox scenario once on
  RuntimeError.  A leaked click that opens a menu without throwing (e.g. a
  stray File dropdown in a captured frame) must be discarded and the scenario
  rerun when the desktop is quiet; do not treat such a capture as a result.
- The no-game terrain image is excluded from chrome; repeated runs of each
  binary produced the same terrain here, but DOSBox and recomp terrain maps
  differ.  Whether that reflects RNG initialization/state or a deterministic
  divergence in map generation was not diagnosed; it remains a real
  out-of-scope difference.
- The save differential currently covers one deterministic built-in scenario
  (Mars) paused and saved via `File -> Save Planet`; the dynamic simulation
  suffix after `0x8080` is time-dependent and reported, not required exact.
  Adding more built-in scenarios (Venus/Aquarium/etc.) would need their own
  measured stable-prefix lengths; aligning simulation ticks across DOSBox and
  recomp could make more of the suffix comparable.
- Fixing the three known static color-inversion regions (menu bar cells,
  Terrain caption strip, left info-box strip) and raising `--min-chrome`
  toward 95–100% is the main follow-up for full static UI conformance.
- The save scenario runs recomp twice for determinism and takes roughly
  20 s per recomp run plus the real-time DOSBox flow; the full five-scenario
  `--scenario all --check` run takes about 1.5–2 minutes on this host.
