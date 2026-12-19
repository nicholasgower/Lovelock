# DOSBox 0.74-3 reference conformance harness

Date of this run: 2026-12-18, Windows host.  Automated reference harness in
`tools/conformance.py`.

> **Agent policy:** this harness currently drives a visible DOSBox SDL window
> and desktop input, so agents must not run `conformance.py run` (or other
> interactive desktop tests) until a headless DOSBox path exists.  All
> agent-run tests must be headless, including DOSBox checks.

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
| `new_planet_mars_save` | wait 4 s, Enter x2 to clean main map; File->New Planet drag (10,8)->(50,29); Continue click (374,153); Mars click (373,200); Enter to close Help; Speed->Pause drag (375,8)->(375,70) on DOSBox original menu / (375,84) on patched recomp menu; File->Save Planet drag (10,8)->(50,55); click File Name (300,58); type `mars`; click Save (388,168); capture `Saved correctly` modal; click Continue (313,188) so DOSBox flushes `mars.pla` to 40,987 bytes | key script `1200:1c0d;2400:1c0d;8200:1c0d;15600:326d;16000:1e61;16400:1372;16800:1f73`; matching mouse drag/click timeline; watchdog 21 s | Built-in Mars scenario, paused, saved as complete `mars.pla`; final snapshot shows `Saved correctly` modal |

## Commands and pass/fail criteria

```powershell
py -3.14 tools/lift_simearth.py
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release
py -3.14 tools\conformance.py run --scenario all --check --verbose
```

`--check` exits 1 if any scenario has:
- any recomp trace issue (`issues` non-empty);
- static chrome exact match below `--min-chrome` (default **98%**); or
- for `new_planet_mars_save`: a failed save differential (missing file, wrong
  planet name, wrong size, or mismatch in the stable prefix `[0, 0x8080)`) or
  a failed repeated-recomp determinism check.

`--min-chrome` was raised from 85% to 98% after the self-modifying-code
graphics fixes below made every static chrome region match DOSBox (only the
software cursor in `tab_click` and the real-time simulation year digits in
`new_planet_mars_save` leave the scenarios at 99.90%/99.89%; plain
`splash`/`boot_help`/`main_map` are 100.00%).  `--min-exact` (default 85%)
remains as an **informational** whole-frame threshold; it is printed as
MATCH/DIFF but does not gate `--check` because the excluded terrain dominates
the whole frame.

Other subcommands still work:

```powershell
py -3.14 tools\conformance.py reference --scenario boot_help
py -3.14 tools\conformance.py compare work\conformance\main_map\dosbox.png `
    work\conformance\main_map\recomp.bmp --diff-map work\conformance\diff.txt
py -3.14 tools\conformance.py conf --out work\conformance\manual_dosbox.conf
```

## Observed results (2026-12-18, final run with SMC fix)

`py -3.14 tools\conformance.py run --scenario all --check --verbose` exited
**0**; all five DOSBox captures/recomp snapshots and both save files were
produced; every recomp log reported `boot=True mode10=True ovl0=True;
issues=none` (exit code 3 watchdog).  Every frame has 14/14 shared EGA palette
colours (Jaccard 100%); near<=16 match equals exact match in every frame.

| Scenario | Whole exact | **Static chrome exact** | Chrome MAE | menu_bar | earth_title | left_panel | terrain_title | terrain_caption | bottom_dock | footer |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `splash` | 92.11% | **100.00%** | 0.000 | 100.0% | 100.0% | 100.0% | 100.0% | 100.0% | 100.0% | 100.0% |
| `boot_help` | 91.54% | **100.00%** | 0.000 | 100.0% | 100.0% | 100.0% | 100.0% | 100.0% | 100.0% | 100.0% |
| `main_map` | 72.56% | **100.00%** | 0.000 | 100.0% | 100.0% | 100.0% | 100.0% | 100.0% | 100.0% | 100.0% |
| `tab_click` | 83.21% | **99.90%** | 0.112 | 100.0% | 100.0% | 100.0% | 100.0% | 100.0% | 99.6% | 100.0% |
| `new_planet_mars_save` | 99.75% | **99.89%** | 0.092 | 100.0% | 99.6% | 100.0% | 99.4% | 100.0% | 100.0% | 100.0% |

Chrome pixel totals: `splash`/`boot_help`/`main_map` 88,066/88,066;
`tab_click` 87,977/88,066; `new_planet_mars_save` 87,971/88,066.  In
`tab_click`, `bottom_dock` is 99.6% (89 px) because the software cursor rests
on the Atmosphere tab inside that rectangle.  In `new_planet_mars_save`,
`earth_title`/`terrain_title` are 99.6%/99.4% because their displayed
simulation year digits differ between the real-time DOSBox and recomp runs;
all other regions are exact.  Whole-frame exact match improved sharply from
the baseline (see next section) because static fills/text patterns and dialog
backgrounds also benefit from the SMC fix, but the excluded random no-game
terrain still keeps `main_map`/`tab_click` whole-frame numbers lower.

### Deterministic save differential (`new_planet_mars_save`)

Both sides saved a complete 40,987-byte `mars.pla`; the `.pla` header planet
name parsed from offset 2 is `Mars` on both sides.  Collected artifacts:
`work/conformance/new_planet_mars_save/{dosbox.pla,recomp.pla}` and
`repeat/recomp.pla`.

| Check | Result |
|---|---|
| Planet name / size | `Mars` / 40,987 bytes vs `Mars` / 40,987 bytes — PASS |
| Stable prefix `[0, 0x8080)` = first 32,896 bytes (header + scenario terrain/initial state) | **exact byte-for-byte match**; both SHA-256 `ee2ad00c99460e5cc88209c4980b429f4c98a6291b8c68d260e597869f3fc660` |
| Whole file | 95.40% bytes equal (39,101/40,987); 1,886 differing bytes; first mismatch at offset **32,896 = 0x8080** |
| Dynamic suffix `[0x8080, end)` (8,091 common bytes) | 76.69% bytes equal (6,205/8,091); 0x8080 begins a time-evolving simulation/climate table (observed 20-byte blocks at 32-byte strides, plus a few later state fields) |
| DOSBox `.pla` SHA-256 | `06fd15feaa6adebfcec760fd082f2aa74f3370ef51ff1d01e5ebf506a603418b` |
| Recomp `.pla` SHA-256 | `4a5647bb230f1f20b21742360f0331772c9ada224f578ebb98edf2a1cf3e4bbd` (time-dependent suffix) |
| Recomp repeated run (`repeat/recomp.pla`) | **byte-identical** to first recomp save (0 diff bytes, same SHA-256, 40,987 bytes) — PASS |

The suffix difference is simulation-time dependent: both runs save the same
built-in Mars scenario paused and written by the same game code, but DOSBox
and the recomp pause after slightly different numbers of 18.2 Hz simulation
ticks (observed displayed dates e.g. 1.0 vs 1.3 years; a deliberately later
recomp pause changed the same 0x8080 table values and some later fields, so
both the whole-file/recomp hash and suffix percentage vary between runs).
The save differential therefore intentionally treats bytes `[0, 0x8080)` as
the stable header/initial-state differential and reports the suffix as
time-varying rather than pretending it is bit-identical under unsynchronized
real-time runs.

### Fixed static UI divergences: GR.OVL self-modifying graphics code

Baseline `19eb863` static chrome was 88.26–92.42%, with three real
color-inversion regions exposed by the per-region breakdown:

1. **Menu bar titles inverted (`menu_bar` 57.22%):** the seven top menu title
   cells (rows 1–14; `File`, `Windows`, `Models`, `Graphs`, `Options`,
   `Speed`, `DataSound`) were cyan background + blue text in DOSBox
   (`(85,255,255)` / `(0,0,170)`), but blue background + cyan text in the
   recomp (4,928 pixels: 3,709 cyan→blue, 1,219 blue→cyan).
2. **Terrain caption strip inverted (`terrain_caption` 0.0% when fully
   visible):** (160,92)-(528,106), 5,152 pixels, pure black/white inversion
   (4,124 white→black, 1,028 black→white).
3. **Left info-box strip inverted (`left_panel` 98.45%):** (28,125)-(60,133),
   256 pixels, white/dark-grey inverted (231 white→grey, 25 grey→white).

**Root cause.** The GR.OVL graphics blitters are self-modifying.  Helper
functions `2B939` and `2B956` copy two-byte instruction templates into their
own CS code before drawing: `2B939` writes `22 C0`/`22 FF` (`and al,al` /
`and bh,bh`, identity) and `2B956` writes `F6 D0`/`F6 D7` (`not al` /
`not bh`) to six `CS:[BD1/0BF4/0C10/CB4/CD8/CF7]` instruction sites in
`2B8CA` and `2B977` (and `2AE56` similarly switches `2AFC6`'s three
`and bh,bh` sites between `22 FF` and `F6 D7` to draw the complementary
foreground/background masks of its two-pass rectangle/dither fill).  The
lifter had compiled the original bytes as a fixed `and al,al` identity, so the
inverted second color phase never inverted the 1bpp mask; only regions whose
foreground/background color planes differed this way (menu cells cyan/blue,
caption white/black, left strip white/grey) came out complemented.

**Fix.** `tools/lift_simearth.py` now statically discovers direct CS-absolute
writes in each overlay/resident image (`find_smc_sites`: instruction starts
targeted by a CS store in the same function's code range) and lifts supported
two-byte register-only 8-bit ALU instructions (`AND/OR/XOR/NOT/NEG`) through
a new `SmcLifter` dispatch, emitting `recomp_smc_exec8(cpu, seg, off)`.  The
runtime helper in `src/recomp/runtime16.c` re-reads the current opcode/modrm
bytes from the guest-loaded overlay memory and executes the actual operation
(including write-through to CS bytes made by `mem_write16`), restoring the
intended foreground/background mask polarity and flags semantics.  The lift
finds 9 SMC sites in GR.OVL overlay 0 (the mode-E driver), 27/7/15 in GR.OVL
overlays 1/2/3, and 0 in resident code.  Regression coverage:
`tools/test_lift_tables.py` (game-free SMC discovery/emission check) and
`tools/runtime_selftest.c:test_smc_exec8` (AND/OR/XOR/NOT/NEG register forms
and flag behavior).

Before/after per-region (the `main_map` scenario, same deterministic chrome
rectangles; `splash`/`boot_help`/`tab_click`/`new_planet_mars_save` show the
same per-region values as the table above):

| Region | Before (19eb863) | After (SMC fix) |
|---|---:|---:|
| `menu_bar` | 57.2% | 100.0% |
| `earth_title` | 100.0% | 100.0% |
| `left_panel` | 98.5% | 100.0% |
| `terrain_title` | 100.0% | 100.0% |
| `terrain_caption` | 0.0% | 100.0% |
| `bottom_dock` | 100.0% | 100.0% |
| `footer` | 100.0% | 100.0% |
| **Static chrome overall** | **88.26%** | **100.00%** |

Other scenarios before → after (static chrome / whole-frame exact):
`splash` 90.06→100.00% / 80.40→92.11%; `boot_help` 88.26→100.00% /
64.20→91.54%; `main_map` 88.26→100.00% / 66.62→72.56%; `tab_click`
92.01→99.90% / 78.69→83.21%; `new_planet_mars_save` 92.42→99.89% /
93.96→99.75%.  (Whole-frame values vary slightly with the randomized no-game
terrain and simulation timing; static chrome is deterministic except the
cursor/year-digit pixels noted above.)

### What is confirmed

- **Palette:** identical 14-colour EGA mode-10h palette in every frame
  (14/14 shared, 100% Jaccard).
- **Text/UI layout:** menu bar geometry, Earth/Terrain title bars, left
  tools/edit buttons, bottom view icons/tabs/legend/Edit-Globe-Info buttons
  and footer line up pixel-for-pixel; with the SMC fix all static chrome
  regions are exact (100% in `splash`/`boot_help`/`main_map`; only cursor and
  simulated-year pixels differ in `tab_click`/`new_planet_mars_save`).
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
- The three static color-inversion regions are fixed and `--min-chrome`
  default is now 98%; `splash`/`boot_help`/`main_map` are 100% static chrome,
  with only the cursor overlay (`tab_click` 99.90%) and real-time year digits
  (`new_planet_mars_save` 99.89%) below 100%.  A 100% per-pixel static gate
  would need those dynamic overlays excluded or frozen.
- DOSBox 0.74 `core=auto`'s dynamic core can occasionally reuse a cached
  translated block across a self-modifying write; if a DOSBox capture shows a
  stale caption-border difference, rerun the scenario or use `core=normal`
  (both cores matched the fixed recomp on the final runs here).  Recomp
  log issues are still zero under all runs.
- The save scenario runs recomp twice for determinism and takes roughly
  20 s per recomp run plus the real-time DOSBox flow; the full five-scenario
  `--scenario all --check` run takes about 1.5–2 minutes on this host.
