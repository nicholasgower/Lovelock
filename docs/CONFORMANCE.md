# DOSBox 0.74-3 reference conformance harness

Date of this run: 2026-12-18, Windows host.  Automated reference harness in
`tools/conformance.py`.

## What the harness does

`tools/conformance.py` drives DOSBox 0.74-3 and the native recomp through the
same input scenario and compares the resulting 640x350 mode-10h frames:

1. Copies the user's SimEarth installation to a temporary session directory
   (never the repo, never modifies the original files).
2. Generates a minimal DOSBox config (mounts the copy as `C:`, runs
   `SIMEARTH.EXE`, `output=surface`, `windowresolution=original`,
   `scaler=normal2x`, `autolock=false`, `nosound=true`).
3. Launches DOSBox, finds the visible `SDL_app` window titled with `SIMEARTH`,
   moves it into an uncovered desktop area, focuses it, sends scan-code key
   presses and absolute mouse moves/clicks mapped through `ClientToScreen`,
   and captures frames with DOSBox's `Ctrl+F5` PNG screenshot hotkey.
4. Runs `simearth_recomp.exe` headlessly (`SIMEARTH_HEADLESS=1`,
   `SIMEARTH_TRACE=1`, scripted keys/mouse, watchdog) in a separate temp cwd
   and collects its `work/timeout.bmp`.
5. Decodes DOSBox PNG and recomp BMP with a pure-stdlib decoder and reports
   exact/near pixel match %, MAE, palette sets/Jaccard, per-region match and
   an 80x44 ASCII difference map.  Recomp logs are scanned for dispatch misses,
   unhandled services/ports and guest errors.

Artifacts go to gitignored `work/conformance/`: `<scenario>/dosbox.png`,
`recomp.bmp`, `diff.txt`, `report.json`, `recomp.log`, plus `summary.json`.
No game data is copied into the repo.

## Scenarios

Guest coordinates are EGA mode-10h pixels (640x350).  Both players enter the
main map/terrain window with an automatic `WELCOME TO SIMEARTH` Help dialog,
overlaid by the Maxis/SimEarth splash until dismissed.  A second Enter closes
Help now, so the scenarios use Enter on both sides.

| Scenario | DOSBox steps | Recomp script | Resulting state |
|---|---|---|---|
| `splash` | wait 4.0 s, move (320,175), capture | no keys, watchdog 2 s | Splash overlay on top of initial main map/Help |
| `boot_help` | wait 4.0 s, Enter, wait 1.5 s, move (320,175), capture | key `1c0d` at ~1200 ms, watchdog 4 s | Main map + automatic Help dialog |
| `main_map` | wait 4.0 s, Enter, wait 1 s, Enter, wait 1 s, move (320,175), wait 0.4 s, capture | keys `1c0d,1c0d` (1200 ms period), move (320,175), watchdog 4 s | Clean main map / terrain view |
| `tab_click` | as `main_map`, then click (320,318), wait 1.5 s, capture | as `main_map` plus click (320,318) at 3200/3300 ms, watchdog 5 s | `Atmosphere Model` diagram window selected |

## Commands

```powershell
py -3.14 tools/lift_simearth.py
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release
py -3.14 tools\conformance.py run --scenario all --verbose
```

Default exit code is 0 when every scenario is captured/compared and the
recomp trace has no runtime issues; each scenario prints `MATCH`/`DIFF`
against `--min-exact` (default 85%).  Use `--check` to make threshold misses
exit 1.  Useful subcommands:

```powershell
py -3.14 tools\conformance.py reference --scenario boot_help
py -3.14 tools\conformance.py compare work\conformance\main_map\dosbox.png `
    work\conformance\main_map\recomp.bmp --diff-map work\conformance\diff.txt
```

## Observed results (2026-12-18, all scenarios)

`py -3.14 tools\conformance.py run --scenario all --verbose`:
all four DOSBox frames and recomp snapshots captured; every recomp log reports
`boot=True mode10=True ovl0=True; issues=none`; recomp exit code 3 (watchdog)
in all scenarios.  After promoting `27180` (Atmosphere diagram animation
target) the earlier tab_click dispatch misses are gone.

| Scenario | Exact match | Near<=16 | MAE | Palette | top_chrome | left_chrome | center_map | bottom_chrome |
|---|---:|---:|---:|---|---:|---:|---:|---:|
| `splash` | 80.20% | 80.20% | 28.98 | 14/14 shared (100%) | 80.3% | 92.7% | 74.7% | 99.0% |
| `boot_help` | 64.15% | 64.15% | 57.05 | 14/14 shared (100%) | 80.5% | 92.7% | 43.1% | 99.0% |
| `main_map` | 66.57% | 66.57% | 43.59 | 14/14 shared (100%) | 80.1% | 92.7% | 48.1% | 99.0% |
| `tab_click` | 78.77% | 78.77% | 26.24 | 14/14 shared (100%) | 84.2% | 92.7% | 69.7% | 99.0% |

Regions: `top_chrome` (0,0)-(640,100), `left_chrome` (0,100)-(68,300),
`center_map` (68,100)-(640,300), `bottom_chrome` (68,300)-(640,350).

What is confirmed:

- **Palette:** identical 14-colour EGA mode-10h palette in every frame.
- **Text/UI rendering:** the earlier missing/garbled text findings were fixed
  by implementing BIOS `INT 10h AH=11h AL=30h` font info and embedding the IBM
  VGA ROM glyph tables (`src/recomp/bios_font.h`).  Menu bar, window titles,
  status lines, Help text and the Atmosphere Model diagram/labels all render
  legibly and line up with DOSBox.
- **Splash artwork:** Maxis/SimEarth/NASA splash matches closely; the
  whole-frame gap is dominated by the screen behind it.
- **Randomized terrain map:** the no-game screen shows a "typical planet"
  world map whose pixel content differs between DOSBox and recomp runs (and
  between runs of either binary).  The coarse `center_map`/`top_chrome`
  regions include that map, so whole-frame exact match stays below the 85%
  reporting threshold even though static chrome matches strongly (bottom 99%,
  left 92.7%, top 80–84%).  This is expected, not a runtime defect.
- **Input behavior:** Enter dismisses splash and second Enter closes Help in
  both players; clicking the Atmosphere caption opens the diagram in both;
  the recomp log has no dispatch misses or unhandled calls.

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
  (initial wait 4 s).  Animation phases and randomized map content vary
  between runs.
- Threshold default remains 85%; `--check` exits 1 on these scenarios until
  either a deterministic random seed/new-planet scenario is added or the
  comparison is scoped to static chrome.  The trace-issue check itself is
  clean.
- A future scenario starting a deterministic New Planet game or fixing the map
  seed would make the map region comparable.
