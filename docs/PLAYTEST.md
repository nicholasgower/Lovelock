# SimEarthRecomp — scripted playtest coverage

Date of this run: 2026-12-18, Windows host MSVC Release build, headless mode
(`SIMEARTH_HEADLESS=1`).  `work/` is gitignored for logs/snapshots.

## Commands

```powershell
py -3.14 tools/lift_simearth.py
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release
py -3.14 tools/smoke_test.py
py -3.14 tools/playtest.py
```

Scenarios run in isolated per-scenario directories and are executed in
parallel by default (`--jobs`, default `min(8, cpu_count//2)`; `--jobs 1`
sequential).  The multi-run `save_as_edges` and `snapshot_edges` scenarios also
run their subruns in parallel when `--jobs > 1`.  On the 16-core/24-thread
host all 19 scenarios pass in **~56 s** with `--jobs 8` (the original
15-scenario suite took 337 s at `--jobs 1`; `window_globe` adds the real
Globe open/animate/close path and `int09_async` covers loop-back-edge
keyboard IRQ delivery).  Run a subset or show detailed metrics with:

```powershell
py -3.14 tools/playtest.py --jobs 8
py -3.14 tools/playtest.py --only view_icons,file_actions --verbose
```

`tools/smoke_test.py` passes (exit 3 watchdog, 640x350, 13 colours,
nonblack samples ~5265, 0 dispatch misses, `SMOKE OK`).

## Scripted input instrumentation (`src/main.c`)

| Variable | Meaning |
|----------|---------|
| `SIMEARTH_KEY_SCRIPT="ms:key;..."` | Absolute-time key events.  Key token is a hex AX word (`1c0d` = Enter, `1474` = `t`, `1265` = `e`, `1f73` = `s`) or a bare scancode. |
| `SIMEARTH_SNAP_SCRIPT="ms:name;..."` | Writes a named snapshot `work/snap_<name>.bmp` in the process cwd. |
| `SIMEARTH_MOUSE_SCRIPT` | Up to 256 timed events `ms:x:y:buttons` (left click = press `1`, release `0`).  Menus use press-drag-release (see below). |
| `SIMEARTH_KEYS` / `SIMEARTH_KEY_PERIOD` | Periodic key list for simpler scenarios. |
| `SIMEARTH_TICK_BUDGET` | Optional loop-back-edge poll budget override (default 8192; `int09_async` uses 1 to exercise `src=tick` delivery deterministically). |
| `SIMEARTH_TRACE=1` | Logs delivered inputs, DOS file operations, copy-protection auto-answers and dispatch misses. |

Each playtest scenario runs in its own directory under `work/playtest/` so
relative snapshots and save files do not collide.  Snapshot diffs exclude the
top status line (y >= 60) to avoid false animation diffs.

## Lift seeds promoted for UI/input paths

All observed dispatch misses from these flows are in the tracked seed list
`analysis/lift_misses.txt`; `analysis/lift_report.txt` currently reports
**1,551 lifted functions** (1,252 resident + 299 overlay), 21 chunks, 78
overridden overlay thunks, 0 lift errors and 5 unresolved dynamic far stubs.
The driver now also promotes near conditional-branch/loop tail targets and
embedded jump-table switch arms that fall outside a function's linear slice
to forced entries, and `2812B`/`27DA7` (MBF conversion callbacks invoked via
`call dx`) plus `0E086` (far-called GLOBE.OVL conversion helper) were added
after opening Windows -> Globe.  Important UI/save/load seeds include `1763A`
(cursor draw), `0BCE7`/`0BE70`
(keyboard Enter/digit handlers), `0B8E6` (Atmosphere tab switch), `0BCC4`,
`2BDBC`/`2BD45` (right-panel buttons), `24ED8` (Quit), `26676`, `24A26`
(dialog cleanup arm), `122BB` (wildcard filename match), `27180`
(Atmosphere Model diagram animation target), the SIM.OVL scenario
initialization/switch arms (`2EC56`, `2EC6F`, `2EC87`, `2DBE0`..`2DBFA`), the
0D85 thunk wrappers (`0D989`/`0D98F`/`0D995`/`0D99B`) and `023CE`.  The
driver's overlay switch-table discovery was also fixed so embedded jump
tables lift to internal `switch` arms rather than unresolved dispatches.

Snapshot coverage promoted four more seeds: `266B4` (`2444:2274`, `cli; retf`),
`266B6` (`2444:2276`, `sti; retf`), `26756` (`2444:2316`, port-write helper)
and `2E9F3` (fallthrough/tail-jcc target after an embedded jump table in
MAP.OVL function `2E977`).  Before those promotions File -> Snapshot logged
resident misses at `2444:2274`/`2444:2316`, wrote only the 128-byte PCX header
for the one-file choice, and the four-file choice hit `2E9F3` misses,
corrupt `snap72\x01.pcx` filenames and guest `R6000` runtime errors.  With the
seeds lifted both choices write complete PCX files and log 0 misses.

Save As OVERWRITE-No coverage promoted `26212` (resident `2444:1DD2`, a valid
function entry between `fn_261CC` and the next function) after clicking No
returned to the Save As dialog: it previously dispatched through the
unresolved `far_2444_1DD2` stub (`[disp] MISS 2444:1DD2 lin=26212`).  Re-lift
removed that stub (5 unresolved stubs remain) and the scenario now logs 0
misses.

## Copy protection / New Planet flow

The red copy-protection prompt is part of File -> New Planet and File -> Load
Planet.  The game asks one of ten public planetary facts (year length,
diameter, temperature, density, gravity, mass, axial tilt, volume, distance,
orbital velocity) about Venus, Earth or Mars.  `src/recomp/runtime16.c` embeds
those public values and, when the game's `fn_1676C -> fn_261CC` answer
comparison runs, fills the answer buffer with the matching value
(`[COPYPROT] q=<fact> p=<planet> -> auto-answer '<value>'`).  This makes an
empty `Continue` work on unmodified as well as pre-patched `SIMEARTH.EXE`
copies; verified separately with a copy whose check branch was restored to the
original reject-wrong-answer form.

## Scenario checklist and results

Full suite: **19 scenarios, 0 failures** (~56 s with `--jobs 8`).  Every scenario checks the boot
banner, EGA mode 10h, overlay 0 load, PC-speaker init, no guest
`run-time error`/`stack overflow`, no dispatch miss, no unhandled
INT 10h/16h/21h/33h or port I/O, and no `[chkstk] FAIL`.

| Scenario | Inputs driven | Pass criteria / observed evidence | Result |
|----------|---------------|-----------------------------------|--------|
| `title_main_help` | Enter x2 (1500, 3800 ms) | Splash -> main screen diff ~56.8k px; second Enter closes Help diff ~69.1k px; 640x350, 13 colours, stable idle map, guest timer handler active. | PASS |
| `view_icons` | Switch to Terrain, then click all 12 bottom view icons | Each click changes the view (diffs ~2.4k–79.8k px from the prior state); all 12 settled states have distinct hashes; all clicks delivered. | PASS |
| `left_controls` | 5 data-layer buttons, 6 climate buttons, 6 tool icons | Active controls redraw the map/UI (diffs ~6k–62k px).  `Biomes`, `Cities`, `Life`, `Events` and `SeaFlow` are no-ops on the no-game screen (verified against DOSBox 0.74-3: only cursor movement, ~500–970 px) and remain harmless no-ops here. | PASS |
| `right_buttons` | Click Edit (583,294), Globe (583,306), Info (583,320) | Three distinct screen states, each transition >1500 px; Info shows a compact panel (~5k px). | PASS |
| `menu_titles` | Press-hold each of File/Windows/Models/Graphs/Options/Speed, snapshot while held, release on title | Dropdowns appear while held and close on release.  Held diffs (logical): File 7850, Windows 6000, Models 2149, Graphs 1145, Options 12552, Speed 4933; six distinct hashes; closed diff 183 px (cursor).  Matches DOSBox hold/release behavior. | PASS |
| `window_globe` | Windows -> Globe press-drag-release (80,55), wait for animation frame, click Globe title-bar close gadget (209,103) | Globe window opens (diff ~59.8k px), stays responsive and animates (frame diff ~20.8k px), closes (close diff ~56.7k px) back to the main Terrain Map (return diff ~8.9k px, stable diff 0); no misses/unhandled services/errors and `0 missed this run`.  This path previously froze on unpromoted MBF callbacks (`2812B`/`27DA7`), GLOBE far helper `0E086` and jump-table arm `0E1B5`. | PASS |
| `keyboard_events` | Enter x2, `1`, Down, Esc, Space, `e`, `q`, F1, Tab | All 10 keys delivered; each make/break invokes guest hook `1692:071A` (20 `[IRQ09]` events, `to_bios=8 consumed=2`, `pic_eoi=201`, `unbalanced=0`); no misses; map unchanged by non-command keys. | PASS |
| `int09_async` | Enter x2 then 20 non-command keys timed during idle guest loops, with `SIMEARTH_TICK_BUDGET=1` | Guest INT 09h hook sees 44 events (22 make/22 break), 12-14 delivered via loop back-edge poll `src=tick` (`kbd_from_tick` matches, `tick_polls` ~43-44M); `to_bios=16 consumed=6`; `pic_eoi=188` (44 kbd + 144 timer), `eoi_auto=0`, `unbalanced=0`; 0 misses/unhandled; map diff ~183 px. | PASS |
| `titlebar_zoom` | Click Earth/Map title bar (50,29) | Switches to zoomed terrain view (~62k px diff), stable after settle. | PASS |
| `file_actions` | File -> New Planet press-drag -> copy-protection Continue -> Easy/Random -> Geologic -> Begin -> intro dismiss | `[COPYPROT]` auto-answer logged; question dialog diff 27285, New Planet setup 118015, name/time dialog 81031, time-scale click 187, intro 92888, simulation 101016, simulation clock/map advance 86199; simulation uses 14 colours. | PASS |
| `planets` | Each of the 8 built-in scenario choices (Random Planet, Aquarium, Stag Nation, Earth Cambrian, Earth Modern, Mars, Venus, Daisyworld), then Enter to close scenario Help | All 8 start cleanly with 0 misses/errors; Help -> simulation diffs 57k-93k px (13-16 colours); catches the SIM.OVL switch/thunk paths (`122BB`, `023CE`, `0D989`..`0D99B`, `2EC56`..`2EC87`, `2DBE0`..`2DBFA`). | PASS |
| `game_modes` | Toggle Experimental Mode checkbox; click Average, Hard and Easy difficulty radios; then Random/Geologic/Begin/intro | Checkbox/radio diffs 140/316/135/401; setup -> name/time dialog 81030; intro 92836; running simulation 104705; simulation advance 87905; no misses/errors. | PASS |
| `save_load_attempts` | **Save run:** New Planet -> simulation -> File -> Save Planet -> type `test` -> Save.  **Load run:** fresh process with `test.pla` in cwd -> File -> Load Planet -> Continue -> select `TEST.PLA` -> Load. | Save dialog appears (diff 118343) and writes `test.pla` = **40987 bytes** (complete tail after unbuffered file writes/close-on-exit fix).  Load dialog lists `TEST.PLA`, opens `C:\TEST.pla`, replaces dialog with loaded planet (diff 109676) and the loaded simulation continues advancing (diff 40568). | PASS |
| `save_as` | New Planet -> simulation -> File -> Save As (50,69) -> click File Name field (300,62) -> type `alt` -> Save (385,174) | Save As dialog diff 118401; typed-name diff 238; dialog close diff 63244; creates complete **alt.pla = 40987 bytes** in cwd (logged `[DOS] create ...alt.pla -> ok`), no other `.pla` file, no misses/errors.  No Save As bug found. | PASS |
| `save_as_edges` | Three parallel subruns after New Planet -> simulation -> File -> Save As -> click File Name field -> type `alt`: (a) **Cancel** (383,305), (b) pre-existing `alt.pla` sentinel -> Save -> OVERWRITE **No** (331,188), (c) pre-existing sentinel -> Save -> OVERWRITE **Yes** (300,188) -> Saved correctly **Continue** (313,188). | Cancel: dialog diff 118401, typed diff 238, cancel close diff 89736; **no `.pla` file created**, no `[DOS] create/delete/open *.pla` logged. No: OVERWRITE prompt diff 62575, return-to-dialog diff 62596, sentinel `alt.pla` byte-identical (28 bytes), no create/delete. Yes: prompt diff 62575, Saved correctly modal diff 6412, Continue returns to simulation diff 67740; `alt.pla` replaced with complete **40987-byte** save via `[DOS] open 'C:\alt.pla' mode=2 -> ok` (in-place overwrite, no create/delete), only `alt.pla` present; 0 misses/errors. | PASS |
| `snapshot` | **In-game run:** New Planet -> simulation -> File -> Snapshot (50,97) -> One 1024x512 PCX (280,166) -> File -> Snapshot -> Cancel (320,228).  **No-game run:** File -> Snapshot -> Four 512x256 PCX Files (280,192). | In-game dialog diff ~68k-84k; closes back to running simulation (diff ~67k, sim keeps advancing); Cancel closes and creates no extra file.  Writes `snap1.pcx` = **151,560 bytes**, PCX 5/1bpp planar 4 planes, bpl 128, EGA 16-colour header palette, 1024x512 full RLE decode (7 colours, >77k nonzero bytes).  Four-file run writes `snap1a..d.pcx` (~25k-37k each, total 130,338) with quadrant origins (0,0)/(512,0)/(0,256)/(512,256), 4 planes bpl 64, complete RLE decode (5-8 colours each), 0 misses/errors. | PASS |
| `snapshot_edges` | Three parallel no-game subruns: (a) pre-existing `snap1.pcx` sentinel + File -> Snapshot -> **Cancel**; (b) pre-existing `snap1.pcx` sentinel -> File -> Snapshot -> One; (c) pre-existing `snap1a.pcx` sentinel (no `snap1.pcx`) -> File -> Snapshot -> One. | Cancel: dialog diff 42483, close diff 42389; only `snap1.pcx` exists and is the byte-identical sentinel, no PCX create/delete. Auto-number: existing `snap1.pcx` stays byte-identical, writes complete **snap2.pcx** (127,898 bytes, 1024x512, 4-plane bpl 128, 7 colours), no delete. Collision: guest `O_CREAT|O_EXCL` creates cwd `snap1.pcx`, sees `snap1a.pcx`, deletes cwd `snap1.pcx` (`[DOS] delete 'snap1.pcx' (cwd 'snap1.pcx') -> ok`) and retries, writing complete **snap2.pcx** (127,894 bytes, 6 colours); `snap1a.pcx` sentinel unchanged, no `snap1.pcx` left; 0 misses/errors. | PASS |
| `in_game_controls` | New Planet -> simulation -> dismiss intro -> Speed -> Pause (375,70) -> click all 5 data buttons, 6 climate buttons and 6 tool icons with cursor parked away before each snapshot | Paused idle diff 0; all 17 clicks delivered and change left-panel active/palette state (left diffs 492-10542).  `Oceans` redraws 60,093 px; `Heat`/`Rainfall`/`Winds` redraw 21,013/21,464/6,104 px; `Biomes`/`Cities`/`Life`/`Events` and `SeaFlow`/`SeaHeat`/`Magma` toggle button state (492-1,025 px, no immediate map redraw in this state); tool icons open/close palettes or select brushes (6,712-37,208 px); >=12 distinct left-panel states; 0 misses/errors. | PASS |
| `dos_exit_attempt` | File -> Quit press-drag | Guest exits cleanly with code 0 and logs `terminated via DOS exit code 0`; no watchdog. | PASS |

## Save As / Snapshot edge paths (2026-12-18)

New scripted coverage in `tools/playtest.py` (parallel-safe; each subrun uses
its own `work/playtest/<name>/` cwd):

- **Save As Cancel:** after typing `alt` in the Save As dialog, clicking
  Cancel (`383,305`) closes the dialog and returns to the running simulation
  with no `.pla` file created or touched (no DOS create/delete/open `.pla`).
- **Save As OVERWRITE No/Yes:** a pre-existing `alt.pla` sentinel causes the
  red `OVERWRITE C:\alt.pla` prompt with Yes/No buttons.  No (`331,188`) keeps
  the sentinel byte-identical and returns to the Save As dialog; Yes
  (`300,188`) opens the existing file in place (`mode=2`, no create/delete)
  and writes a complete 40,987-byte save, then shows the `Saved correctly`
  modal whose Continue button (`313,188`) returns to the simulation.  The
  No path initially exposed the last unresolved far stub `far_2444_1DD2`
  (`26212`), now promoted and lifted.
- **Snapshot Cancel:** a pre-existing `snap1.pcx` sentinel is left
  byte-identical, the dialog closes, and only `snap1.pcx` exists (no new PCX,
  no DOS create/delete).
- **Snapshot auto-numbering:** with `snap1.pcx` already present, the one-file
  Snapshot creates `snap2.pcx` (complete 1024x512 PCX) and leaves the
  sentinel untouched.
- **Snapshot collision delete:** the lifted snapshot filename picker probes
  `snapN.pcx` with `O_CREAT|O_EXCL` and checks for `snapNa.pcx`; when only
  `snap1a.pcx` exists it creates then deletes cwd `snap1.pcx` via guest
  `INT 21h AH=41h` (`fn_26666`), retries with N=2 and writes `snap2.pcx`.
  `tools/error_config_test.py`'s `delete/delete_isolation` repeats this with
  a read-only same-named `snap1.pcx` sentinel in a temp game copy and verifies
  the cwd delete succeeds while the game-dir sentinel and all game-dir hashes
  stay unchanged.  This test also caught and fixed DOS `AH=3Dh` write-intent
  opens falling back read-only into the game directory (the CRT's
  `O_CREAT|O_EXCL` probe had been "succeeding" on the game-dir sentinel and
  skipping the cwd delete).

## DOSBox 0.74-3 reference UI (calibration)

Reference binary: `C:\Users\steph\Documents\emulators\emulators\DOS\DOSBox-0.74-3\DOSBox.exe`
with a config mounting a copy of the original game directory at `C:` and
running `simearth.exe`.  Captures are in ignored `work/` only; no game pixels
or files are committed.

- **Menus are press-drag-release:** press a top title to open its dropdown
  while held, drag to an item and release to select; releasing on the title
  closes the dropdown.  File item row y-coordinates: New Planet 29, Load 42,
  Save 55, Save As 69, Snapshot 97, Quit 122 (title x=10,y=8).
- **Speed menu:** title at (375,8); item row centres Fast y=28, Moderate 42,
  Slow 56, Pause 70, Relative Date 98, Absolute Date 112.  Selecting Pause
  (70) freezes the simulation completely (idle diffs stay 0 across seconds);
  y=63 lands on Slow, which still advances time.  `in_game_controls` uses
  Pause so the random world does not evolve into event notice dialogs while
  the control sweep runs.
- **New Planet:** copy-protection question -> Continue -> setup (Easy y=91,
  Random Planet x=137,y=160) -> name/time dialog (Geologic x=220,y=138, Begin
  x=218,y=308) -> "THE DAWN OF GAIA" intro -> dismiss click (320,260) ->
  running random-world simulation.
- **Save/Load dialogs:** Save name field (300,58), Save button (388,168);
  Save As file-name field (300,62), planet-name field y~86, Save button
  (385,174); Load list first row (170,160), Load button (397,157).  Save
  files are written in the process cwd (never the original game dir).
- **Snapshot dialog:** File -> Snapshot opens a "Planet Snapshot" modal with
  "One 1024 x 512 PCX File" (~280,166), "Four 512 x 256 PCX Files" (~280,192)
  and Cancel (~320,228).  The one-file choice writes `snap1.pcx` (1024x512,
  4-plane 1bpp PCX with 16-colour header palette); the four-file choice
  writes `snap1a.pcx`..`snap1d.pcx` for the upper-left/upper-right/
  lower-left/lower-right 512x256 quadrants.  Works with no game loaded too;
  Cancel writes nothing.  Output goes to the process cwd.
- **No-game left controls:** clicking Biomes/Cities/Life/Events or SeaFlow
  with no planet loaded changes only the cursor in both DOSBox and recomp;
  Oceans, Heat/Rainfall/Winds/SeaHeat/Magma and the tool icons redraw.
- **In-game left controls:** with a random world running (and paused), every
  data/climate button changes its persistent left-panel active state;
  Oceans raises/redraws the global data map (~60k px), Heat/Rainfall/Winds
  redraw overlays (~21k/21k/6k px), while Biomes/Cities/Life/Events/SeaFlow/
  SeaHeat/Magma only toggle button state in this state (no immediate map
  redraw).  The six left tool icons either select a brush-pressed icon or
  open/close tool palettes (Life/Civ, disasters such as Hurricane/Tidal Wave/
  Meteor/Volcano/Fire/Earthquake/Plague, and terrain types Rock/Arctic/Boreal/
  Desert/Grass/Forest/Jungle/Swamp).  The no-game disabled-control set is
  therefore not a no-op set in-game; `in_game_controls` checks left-panel
  state for all 17 and calibrated map/palette redraws for the active ones.
- **Right-side Edit/Globe/Info** open the zoomed Edit terrain window, full
  Globe map and Info panel.
- **Copy protection** asks public Appendix C planetary values; clicking
  Continue empty only works on the pre-patched EXE in the reference install.
  The recomp's auto-answer table handles both patched and unmodified copies.

## INT 09h async dispatch regression coverage (2026-12-18)

`tools/playtest.py` now verifies both the normal key flow and the loop
back-edge path:

- `keyboard_events` asserts every key's make/break trace goes to the
  guest-installed INT 09h hook (`vec=1692:071A`), checks the final `[IRQ]`
  summary (`to_bios + consumed == make`, `unbalanced=0`, `eoi_auto=0`,
  `pic_eoi` covers IRQ dispatches), and still checks map stability.
- `int09_async` sets `SIMEARTH_TICK_BUDGET=1` so `recomp_tick` runs on
  lifted loop back-edges, asserts at least one `[IRQ09] ... src=tick` event
  (observed 12-14 of 44), `kbd_from_tick >= 1`, `tick_polls > 0`, exact BDA
  accounting, both hotkey-consumed and BIOS-ring keys, PIC EOI coverage with
  `eoi_auto=0`, `unbalanced=0`, and 0 dispatch misses/unhandled INT/ports.
- `tools/smoke_test.py` additionally asserts the guest INT 09h hook line and
  `unbalanced=0`/`eoi_auto=0` in the IRQ summary.

## Remaining untested / known gaps

- Full gameplay actions across every tab/tool (palette item selection and
  actual terrain/civilization edits, brush/stroke effects, speed and energy
  controls, detailed climate/biology/civilization controls), Save As
  write-error dialogs (disk full/permission failure), non-default planet names
  and shifted/non-US typed keys.
- Snapshot PCX files are validated structurally (header, quadrant origins,
  full RLE decode, colour counts/blank check) rather than pixel-compared back
  against the screen; `snapshot_edges` covers cancel/auto-number/collision up
  to `snap2` but higher-number suffix wrap/100+ numbering and write-error
  dialogs are not scripted.
- The in-game control sweep checks button/palette state and calibrated redraws
  on one paused Easy/Random/Geologic world; the deeper simulation effects of
  each data/climate toggle and every palette entry are not asserted.
- Alternate display modes (CGA/Tandy/Hercules/MCGA/VGA colour): HAL smoke
  tests pass (`tools/mode_test.py`) but some modes still log known dispatch
  misses and are not fully playtested.
- Other sound-card modes (AdLib/Sound Blaster/Covox); only Sound Mode I
  internal PC speaker is implemented.
- Real interactive playtest on Linux desktop and macOS; Linux validation is
  WSL2 headless + dummy SDL2 video/audio.  Interactive Win32/SDL2 window input
  is exercised only by headless scripted runs and short windowed smoke runs.
- Automated state differential beyond screenshots (e.g. byte-for-byte save
  files under identical seeds).
