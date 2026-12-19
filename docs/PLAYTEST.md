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
sequential).  The multi-run `save_as_edges`, `snapshot_edges`,
`write_error_paths`, `model_views`, `graph_views`, `tool_palettes`,
`climate_layers` and `planets` scenarios also run their subruns in parallel
when `--jobs > 1`, as do `map_paint`/`air_sample` subruns where applicable.
On the 16-core/24-thread host all **32 scenarios** pass in **~100 s** with
`--jobs 8` (the original 15-scenario suite took 337 s at `--jobs 1`;
`window_globe` adds the real Globe open/animate/close path, `int09_async`
covers loop-back-edge keyboard IRQ delivery, and the latest scenarios add deep
snapshot numbering, read-only Save As failure, OMEGA spending/regeneration,
data-layer combinations, post-evolution-notice dismissal runs, map painting
and Graphs -> Air Sample).  Run a subset or show detailed metrics with:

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
**1,563 lifted functions** (1,253 resident + 310 overlay), 21 chunks, 78
overridden overlay thunks, 0 lift errors and 4 unresolved dynamic far stubs.
The driver now also promotes near conditional-branch/loop tail targets and
embedded jump-table switch arms that fall outside a function's linear slice
to forced entries, and `2812B`/`27DA7` (MBF conversion callbacks invoked via
`call dx`) plus `0E086` (far-called GLOBE.OVL conversion helper) were added
after opening Windows -> Globe; deeper gameplay QA added `03F10` (simulation
ticks) and `238F4` (disaster palette/Plague).  Important UI/save/load seeds
include `1763A` (cursor draw), `0BCE7`/`0BE70`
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
removed that stub (intermediate count was 5 unresolved stubs; current lift
has 4 in `analysis/lift_report.txt`) and the scenario now logs 0 misses.

Deeper gameplay/toggle coverage promoted two more valid resident entries
(an intermediate workstream count; the current lift has 4 unresolved dynamic
far stubs in total):

- `03F10` (`03D4:01D0`, resident `fn_03F10`, lifted range `03F10..041A2`) is
  reached during longer simulation ticks (Relative Date + Slow/Moderate/Fast
  runs, exercised by `speed_dates`).  Before promotion it logged
  `[disp] MISS 03D4:01D0 lin=03F10` and then guest `run-time error R6000` /
  stack-overflow output and cascading garbage misses; after lifting the speed
  scenario runs cleanly with 0 misses and stable Pause freeze checks.
- `238F4` (`237D:0124`, resident `fn_238F4`, lifted range `238F4..23919`) was
  the last remaining unresolved dynamic far stub `far_237D_0124`, reached when
  selecting the Plague row in the disaster tool palette (`tool_palettes`).
  Re-lift resolved that stub; the disaster palette sweep with all seven direct
  entries plus the Earthquake direction submenu now logs 0 misses.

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

Full suite: **32 scenarios, 0 failures** (~100 s with `--jobs 8`).  Every scenario checks the boot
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
| `snapshot_edges` | Four parallel no-game subruns: (a) pre-existing `snap1.pcx` sentinel + File -> Snapshot -> **Cancel**; (b) pre-existing `snap1.pcx` sentinel -> File -> Snapshot -> One; (c) pre-existing `snap1a.pcx` sentinel (no `snap1.pcx`) -> File -> Snapshot -> One; (d) pre-created `snap1.pcx`..`snap5.pcx` sentinels -> File -> Snapshot -> One. | Cancel: dialog diff 42483, close diff 42389; only `snap1.pcx` exists and is the byte-identical sentinel, no PCX create/delete. Auto-number: existing `snap1.pcx` stays byte-identical, writes complete **snap2.pcx** (127,898 bytes, 1024x512, 4-plane bpl 128, 7 colours), no delete. Collision: guest `O_CREAT|O_EXCL` creates cwd `snap1.pcx`, sees `snap1a.pcx`, deletes cwd `snap1.pcx` (`[DOS] delete 'snap1.pcx' (cwd 'snap1.pcx') -> ok`) and retries, writing complete **snap2.pcx** (127,894 bytes, 6 colours); `snap1a.pcx` sentinel unchanged, no `snap1.pcx` left. Deep numbering: all five sentinels stay byte-identical, guest probes 1..5, creates complete **snap6.pcx** (127,888 bytes, 1024x512, 4-plane bpl 128, 6 colours), logs no delete; 0 misses/errors. | PASS |
| `in_game_controls` | New Planet -> simulation -> dismiss intro -> Speed -> Pause (375,70) -> click all 5 data buttons, 6 climate buttons and 6 tool icons with cursor parked away before each snapshot | Paused idle diff 0; all 17 clicks delivered and change left-panel active/palette state (left diffs 492-10542).  `Oceans` redraws 60,093 px; `Heat`/`Rainfall`/`Winds` redraw 21,013/21,464/6,104 px; `Biomes`/`Cities`/`Life`/`Events` and `SeaFlow`/`SeaHeat`/`Magma` toggle button state (492-1,025 px, no immediate map redraw in this state); tool icons open/close palettes or select brushes (6,712-37,208 px); >=12 distinct left-panel states; 0 misses/errors. | PASS |
| `dos_exit_attempt` | File -> Quit press-drag | Guest exits cleanly with code 0 and logs `terminated via DOS exit code 0`; no watchdog. | PASS |
| `model_views` | Four parallel paused-world subruns: Models -> Geosphere, Atmosphere, Biosphere, Civilization; Civilization also clicks energy-investment/allocation rows (Philosophy, BioEnergy, Science, Solar/Wind) | Model diagrams open with diffs 34,867/44,959/43,808/41,007 and stable diff 0; four distinct diagram regions; each energy-row click delivered and changes the selected-row highlight (window diffs 1,630/1,630/1,450/1,427, 4 distinct hashes); 0 misses/errors. | PASS |
| `window_views` | Paused world: Windows -> Gaia/Report/Tutorial/Glossary, snapshot, click each window's close icon, snapshot closed | Gaia/Report/Tutorial/Glossary open diffs 23,894/62,834/60,200/59,170 and close diffs 23,712/62,737/60,222/58,032; closed-vs-base diffs 182/182/386/1,138; four distinct window hashes; 0 misses/errors. | PASS |
| `history_graph` | Paused world: Windows -> History, click all 15 graph category buttons (CO2..Pollution), then close History | History open diff 62,081; every category click delivered and redraws button/graph (window diffs 1,179–2,272); 15 distinct graph hashes; close diff 62,296, closed-vs-base 1,138; 0 misses/errors. | PASS |
| `graph_views` | Three parallel paused-world subruns: Graphs -> Biomes, Life-Forms, Technology ratio graphs | Ratio graph windows open (diffs 33,029/70,312/43,686), stable diff 0, three distinct window region hashes; 0 misses/errors. | PASS |
| `options_toggles` | Paused world: Options menu reopen after toggling Update Background, Music, Sound Effects, Messages, Autoscroll; then Compress Edit Screen; then Save Options & Windows | Menu open diff 17,290; each of the five check arrows changes 29 px -> 0 exactly when its item is toggled with all others unchanged; Compress Edit Screen changes screen diff ~1,690–2,250; Save Options writes cwd `simearth.win` (714 bytes, logged `[DOS] create 'simearth.win' -> ok`) while original game-dir `SIMEARTH.WIN` stays byte-identical; 0 misses/errors. | PASS |
| `speed_dates` | Paused world: Speed -> Relative Date -> Slow, Pause, Absolute Date, Moderate, Pause, Fast | Relative Date changes clock text diff 1,720; Slow resumes/updates (diff 39,290); Pause freezes exactly (diff 0); Moderate advances (diff 42,777) and Absolute restores clock text (diff 1,562); second Pause diff 0; Fast advances (diff 22,262); exercises promoted `03F10`; 0 misses/errors. | PASS |
| `tool_palettes` | Two parallel paused-world subruns: open terrain palette and select all 8 terrain rows; open disaster palette, select Hurricane/Tidal Wave/Meteor/Volcano/Atomic Test/Fire/Plague, then open Earthquake direction submenu and choose North | Palettes open (diffs 66,053/67,160); each selection closes palette and changes selected-tool preview (terrain preview diffs 189–256, disaster 102–194; 8 distinct previews each); reopen/close diffs 6,645–10,085; Earthquake submenu diff 9,913 and choosing North 19,954; disaster path exercises promoted `238F4`; 0 misses/errors. | PASS |
| `map_paint` | Paused world -> Edit right-panel button (583,294) -> terrain tool palette (29,104) -> Rock row (70,94) -> press/drag the map canvas (180,190 -> 210,205) and release outside (600,340) | Edit canvas diff 60,246; palette open diff 6,706; brush select diff 6,862; painted canvas diff ~28k-39k px (full ~37k-47k px), stable paused diff 0; 0 misses/errors/stack overflow. Exercises the mutually tail-jumping map/edit UI loop that previously aborted the host with `0xC00000FD`. | PASS |
| `air_sample` | Two parallel subruns (paused world and no-game screen): Graphs -> Air Sample, wait for open/stable snapshots, click close gadget (109,110), wait for closed snapshot | Paused: Atmospheric Composition Graph open diff 37,839, stable diff 0, closed-vs-base diff 182. No-game: open diff 34,796, stable diff 0, closed-vs-base diff 183. Air Pressure/gas rows render; 0 misses/errors/stack overflow. | PASS |
| `write_error_paths` | Three parallel subruns in isolated work dirs: Save As `alt` with a directory named `alt.pla` -> error modal -> Continue; no-game File -> Snapshot One with a directory named `snap1.pcx`; Save As `alt` over a **read-only** sentinel `alt.pla` -> error modal -> Continue | Directory Save: logs `open/create alt.pla -> fail`, shows error modal (diff ~63k), Continue closes it (diff ~15k) with no `.pla` file and `alt.pla` directory intact. Snapshot: logs `create snap1.pcx -> fail`, skips to complete `snap2.pcx` (1024x512, 4-plane bpl 128, ~127.9 KB, 6-8 colours), leaves `snap1.pcx` directory intact. Read-only target: logs `open alt.pla mode=2 -> fail` and `create alt.pla -> fail`, shows the guest error modal (diff ~62.9k), Continue returns to the paused simulation, and the read-only sentinel stays byte-identical with its read-only attribute and no other `.pla`; 0 misses/errors. | PASS |
| `long_simulation` | Random world started unpaused; pre-notice snapshots 13.0-23.5 s; Enter at 24.0 s dismisses the evolution notice modal, then Enter every 3 s while post-dismissal snapshots run 25.0-40.0 s (42 s run) | No-game->sim diff ~110k; pre-notice 5/6 advancing intervals then 2 frozen modal intervals at 20.5-23.5 s; first Enter at 24 s is delivered; post-notice >=6/10 intervals advance (observed 9/10 distinct checkpoints, body diffs up to ~85k, clock text diffs 237-1,475), post first->last diff ~99.6k; guest timer IRQ handler dispatches ~764; 0 misses/errors. | PASS |
| `energy_controls` | Paused world: Models -> Civilization; click the vertical model slider at four positions; cycle NEXT x4 across all four Models diagrams; close the model; Speed -> Moderate and three running checkpoints | Model open diff 41,042; each slider click moves the model window (diff 264-277) and OCRs the left readout 5000 -> 4970 -> 4940 -> 4910 -> 4880 (30 OMEGA per click); four distinct slider positions; NEXT x4 visits four distinct diagrams and returns exactly to the Civilization state; close diff 40,924 restores 4880; unpaused Moderate regenerates readout 4880 -> 4883 -> 4884 -> 4886 while clock/map advance and all three checkpoints differ; 0 misses/errors. | PASS |
| `climate_layers` | Two parallel paused-world subruns: (a) random world - Heat select, Oceans add, Rainfall replace, Oceans remove, Rainfall toggle off, Biomes/Cities add/remove toggles; (b) Earth Modern scenario - Life, Cities, Events, Biomes, Oceans, Heat data layers and Life off | Random: global data view raise diff 60,246, Heat 21,013, Oceans toggle 701, Rainfall replacement 21,464, Rainfall off 5,653 (exact restore of raised view), Biomes/Cities toggles 492 each with exact round-trip restore, 9/9 distinct states; Oceans add/remove leaves climate map pixels unchanged. Earth Modern: paused idle diff 0; global raise 63,654; Life 5,600 (map 4,276), Cities 2,312 (map 1,358), Events 533 (state/legend only), Biomes 27,889 (map 25,017), Oceans 91,142 (map 47,972), Heat 20,549 (map 18,846), Life off 9,239 (map 6,481); 9/9 distinct body states, 8/9 distinct map states; 0 misses/errors. | PASS |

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
- **Save As read-only target error:** a pre-existing read-only `alt.pla`
  sentinel makes Save As fail directly (`open C:\alt.pla mode=2 -> fail` and
  `create C:\alt.pla -> fail`, no OVERWRITE prompt), show the guest
  `No such file or directory` modal whose Continue returns to the paused
  simulation; the sentinel bytes and read-only attribute stay unchanged.
- **Read-only directory error:** Save As onto a directory named `alt.pla`
  shows the same guest error modal and writes nothing.  (Disk-full and
  arbitrary permission failures are still not simulated; no production write
  failure hook exists.)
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
- **Snapshot deep numbering:** with `snap1.pcx`..`snap5.pcx` all present (five
  distinct sentinels), the guest probes snapshots 1..5 and writes a complete
  1024x512 PCX as `snap6.pcx`; all five sentinels stay byte-identical, no file
  is deleted, and no other PCX appears.  This extends coverage past `snap2`
  (the 100+ wrap/rollover boundary is still not scripted).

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

## Deeper gameplay/window/tool coverage (2026-12-18)

Added `model_views`, `window_views`, `history_graph`, `graph_views`,
`options_toggles`, `speed_dates`, `tool_palettes`, `write_error_paths` and
`long_simulation`, then `energy_controls`, `climate_layers`, `map_paint` and
`air_sample` to `tools/playtest.py` (32 scenarios total including
`window_globe` and `int09_async`), extending `write_error_paths`,
`snapshot_edges` and `long_simulation`.  Each new/updated scenario was run at
least twice via `--only ...` and in the full suite with 0 failures.  New
scripted-click paths use longer press windows to stay reliable under parallel
load.

- **Models:** all four model diagrams (Geosphere/Atmosphere/Biosphere/
  Civilization) open via Models menu; Civilization energy investment/
  allocation rows highlight individually and produce distinct window states.
- **Windows:** Gaia, Geologic Report, Tutorial, Glossary and History open and
  close back to the paused simulation; all 15 History graph categories toggle
  and redraw their chart/buttons; Biomes/Life-Forms/Technology ratio graphs
  open as distinct stable windows.
- **Options:** five option check arrows toggle individually (the static-chrome
  color fix made the dropdown fill bright cyan, so `options_toggles` now
  counts the 29 dark-blue arrow pixels -> 0 instead of cyan background pixels);
  Compress Edit Screen changes the edit layout; Save Options & Windows creates
  the 714-byte `simearth.win` in the cwd without touching the original
  game-dir file.
- **Speed/Date:** Relative/Absolute Date changes the clock text; Slow,
  Moderate and Fast advance/resume the simulation; Pause freezes it exactly.
  The longer-running ticks exercise promoted simulation helper `03F10`.
- **Tool palettes:** every terrain row and seven direct disaster rows select,
  close their palette and change the selected-tool preview; the Earthquake
  direction submenu opens and North selects.  The disaster path exercises
  promoted `238F4` (resolves `far_237D_0124`).
- **Energy/OMEGA controls (`energy_controls`):** the vertical slider in the
  Models window spends 30 OMEGA per click; its thumb moves and the left-panel
  readout is OCR-verified 5000 -> 4970 -> 4940 -> 4910 -> 4880.  NEXT cycles
  all four model diagrams and returns to Civilization; closing the model
  restores the paused view; unpausing with Speed -> Moderate regenerates the
  readout (4880 -> 4883 -> 4884 -> 4886) while clock/map checkpoints advance.
  (Clicking the readout box itself is a no-op in DOSBox and is not scripted.)
- **Deeper data/climate/biology/civ layers (`climate_layers`):** on a paused
  random world climate buttons are exclusive toggles (Rainfall replaces Heat;
  clicking the active Rainfall restores the raised view exactly) while data
  layers (Oceans/Biomes/Cities) combine and toggle independently with exact
  round-trip restoration.  On paused Earth Modern, Life/Cities/Events/Biomes/
  Oceans/Heat layers produce 9/9 distinct body states and 8/9 distinct map
  states (Life/Biomes/Oceans/Heat/Cities/Life-off redraw the map; Events only
  toggles button/legend state on a fresh planet).
- **Write-error paths:** Save As onto a directory named `alt.pla` or over a
  read-only `alt.pla` sentinel shows the guest `No such file or directory`
  modal, Continue returns to the paused simulation, nothing is written and the
  read-only sentinel/attribute stays intact; Snapshot with a `snap1.pcx`
  directory logs create failure and writes a complete `snap2.pcx`; with
  `snap1`..`snap5` present it writes complete `snap6.pcx` and preserves all
  five sentinels.
- **Long run (`long_simulation`):** 42 s unpaused random-world run advances map
  and clock over pre-notice checkpoints, is frozen by an evolution notice modal
  at 20.5-23.5 s, dismisses notices with timed Enter keys at 24/27/30/33/36/39 s,
  and keeps advancing over post-dismissal checkpoints through 40 s (9/11
  distinct frames, 764 guest timer IRQ dispatches, 0 misses/errors).
- **Map painting (`map_paint`):** Edit canvas -> terrain palette -> Rock brush
  -> press-drag stroke on the map canvas followed by release outside redraws
  the canvas (~28k-39k px; stable paused diff 0) with 0 misses/errors/stack
  overflow.  The former `0xC00000FD` was not a missing seed: the map/edit UI
  runs a mutually tail-jumping loop (`ovl26_2EA5A` <-> `ovl26_2F12B`) whose
  lifted tail calls relied on compiler sibling-call optimization; MSVC left one
  direction as call+return so host C stack grew each UI loop iteration.  The
  lift driver now emits pending tail targets (`recomp_tail_set` /
  `recomp_tail_set_dispatch` / `recomp_run_tail` + inline `recomp_tail_drain`
  after direct calls; mouse/IRQ/software-INT polls drain too).  Lift counts are
  unchanged (1,563 functions, 21 chunks, 4 unresolved far stubs).
- **Air Sample (`air_sample`):** Graphs -> Air Sample renders the Atmospheric
  Composition Graph in paused-world and no-game paths, is stable while paused,
  and closes cleanly via its title-bar close gadget (closed-vs-base diff ~182 px)
  with 0 misses/errors/stack overflow and no new seeds on the current lift.

## Remaining untested / known gaps

- **Terrain/civilization editing is covered for one brush stroke only:**
  `map_paint` exercises the Edit canvas, Rock terrain brush and a paint/redraw
  stroke; other terrain/civilization brush types, multi-stroke editing,
  undo/apply flows and their simulation effects remain unverified.
- **Write errors beyond read-only/directory collisions:** Save As disk-full
  failures and arbitrary permission-denied failures are not scripted (no clean
  host failure test hook exists and no production hack was added); snapshot
  numbering past `snap6`/100+ wrap and torn-mid-write saves are not scripted.
- **Deeper simulation effects:** data-layer rendering/toggle combinations and
  model slider OMEGA spend/regeneration are covered, but quantitative
  climate/biology/civilization outcomes (temperature/rainfall values, species
  counts, city/population/technology evolution) are not asserted; evolution
  messages/autoscroll/music/sound-effect option effects are validated only by
  menu/pixel state, not audio or long-term behavior.
- Snapshot PCX files are validated structurally (header, quadrant origins,
  full RLE decode, colour counts/blank check) rather than pixel-compared back
  against the screen.
- The in-game control sweep checks button/palette state and calibrated redraws
  on one paused Easy/Random/Geologic world; deeper climate/biology/
  civilization toggle effects are asserted by `climate_layers` at the data-map
  rendering/state level only.
- Non-default planet names and physical non-US keyboard layouts are not
  scripted/validated on hardware; shifted punctuation and layout text + host
  remap helpers/real-window US Shift/remap checks are covered by
  `runtime_selftest`/`host_options_test.py --window`.
- Alternate display modes: HAL smoke tests pass for all E/V/e/M/m/H/T/2/C/L
  cases (`tools/mode_test.py`), and `tools/mode_test.py --substitute`
  (runtime `--substitute-resources` private-temp fallback: HCEGAIA copies plus
  embedded BIOS 8x8 font/blank tile/placeholder palette for tdygaIA) now boots
  Tandy `T` (16 colours at 320x200 mode 09h) and mode-13h `2` (nonblank
  320x200 linear) with 0 unhandled ports and 0 dispatch misses while keeping
  E/V/e/M/m/H clean.  Windows interactive window/input/resize paths pass for
  the default E/V/e/M/m/H modes via `tools/mode_window_smoke.py` on both
  Win32 GDI and SDL2 (current Win32 re-run and earlier runs use
  `--substitute-resources` fallback for substitute modes) and for opt-in
  `--only T,2` on Win32 GDI (both new modes PASS; SDL2 T/2 not re-run).
  Default unsubstituted mono/Hercules placeholder runs log known
  missing-resource dispatch misses, default T/2 still abort at the missing font
  loader, and no mode is a full playthrough with authentic alternate-mode
  artwork or fonts.
- Sound modes A/B/C/T have lightweight approximate OPL2/AY/SN76489 synthesis
  and 18 live + 44 offline checks pass, but DOSBox/real-hardware fidelity,
  interactive listening and an in-game mixer UI remain unverified/open.
- Physical Linux desktop/audio hardware and macOS are unvalidated; WSL2 has
  headless smoke plus WSLg X11/Wayland window and PulseAudio monitor capture
  (`tools/linux_window_smoke.py`), with native Wayland input and Linux
  Save/Load/resize not covered.  Win32/SDL2 real OS input/save/load/resize/
  close/keymap/focus checks are covered by `tools/real_window_smoke.py`,
  `tools/mode_window_smoke.py` and `tools/host_options_test.py --window`.
- Automated state differential beyond screenshots (the Mars stable-prefix save
  differential covers one deterministic built-in scenario; broader
  byte-for-byte saves under identical seeds remain open).
