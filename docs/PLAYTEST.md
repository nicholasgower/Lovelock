# Lovelock — scripted playtest coverage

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
parallel by default (`--jobs`, default 4, or 8 with `--real-time`; `--jobs 1`
sequential).  The multi-run `save_as_edges`, `snapshot_edges` (7 subruns),
`write_error_paths`, `model_views`, `graph_views`, `tool_palettes`,
`climate_layers` and `planets` scenarios also run their subruns in parallel
when `--jobs > 1`, as do `map_paint` (5 subruns) and `air_sample` subruns.
They use the [virtual clock](TESTING.md#virtual-clock), so the
suite takes seconds, not minutes.  `uncapped_long_run` is by far the slowest, so
it runs only with `--all`, as in `verify_release.ps1 --full-tests`, or when named
in `--only`.  Run it after
changing guest stack handling, simulation overrides, pacing or the lifter.

Among the scenarios, `window_globe` covers the real Globe open/animate/close path, `int09_async`
covers loop-back-edge keyboard IRQ delivery, `help_wheel` covers host
mouse-wheel scrolling/clamping/hidden-window rejection, `window_drag` compares
live window dragging with the original outline, and the latest
scenarios add deep snapshot numbering/bounds, read-only Save As/Snapshot
failure, OMEGA spending/regeneration and energy-budget rejection, data-layer
combinations, post-evolution-notice dismissal runs, all
terrain/civilization palette brush rows, multi-stroke map editing, Graphs ->
Air Sample and the 90 s Uncapped 5-billion-year stack-overflow regression.
Run a subset or
show detailed metrics with:

```powershell
py -3.14 tools/playtest.py --all
py -3.14 tools/playtest.py --only view_icons,file_actions --verbose
```

`tools/smoke_test.py` passes (exit 3 watchdog, 640x350, 13 colours,
nonblack samples ~5265, 0 dispatch misses, `SMOKE OK`).

## Scripted input instrumentation (`src/main.c`)

| Variable | Meaning |
|----------|---------|
| `SIMEARTH_KEY_SCRIPT="ms:key;..."` | Absolute-time key events.  Key token is a hex AX word (`1c0d` = Enter, `1474` = `t`, `1265` = `e`, `1f73` = `s`) or a bare scancode. |
| `SIMEARTH_SNAP_SCRIPT="ms:name;..."` | Writes a named snapshot `work/snap_<name>.bmp` in the process cwd. |
| `SIMEARTH_MOUSE_SCRIPT` | Up to 256 timed events `ms:x:y:buttons` (left click = press `1`, release `0`).  Menus support click-to-open and press-drag-release (see below). |
| `SIMEARTH_WHEEL_SCRIPT` | Up to 128 timed wheel events `ms:x:y:delta` at guest pixel `x,y` (delta in notches, positive = wheel up, negative = wheel down); feeds the same host wheel queue as real Win32/SDL2 wheel input. |
| `SIMEARTH_KEYS` / `SIMEARTH_KEY_PERIOD` | Periodic key list for simpler scenarios. |
| `SIMEARTH_TICK_BUDGET` | Optional loop-back-edge poll budget override (default 8192; `int09_async` uses 1 to exercise `src=tick` delivery deterministically). |
| `SIMEARTH_VIRTUAL_RES=WxH` | Test override forcing the guest virtual UI canvas (modes 10h/12h) on video mode set; invalid sizes fall back to native. |
| `SIMEARTH_VIRTUAL_SCRIPT="ms:WxH;..."` | Timed virtual-canvas resize timeline applied on guest poll points (headless stand-in for live window resizes; used by `virtual_resize`). |
| `SIMEARTH_TRACE=1` | Logs delivered inputs, DOS file operations, copy-protection auto-answers and dispatch misses. |

Each playtest scenario runs in its own directory under `work/playtest/` so
relative snapshots and save files do not collide.  Snapshot diffs exclude the
top status line (y >= 60) to avoid false animation diffs.

## Lift seeds promoted for UI/input paths

All observed dispatch misses from these flows are in the tracked seed list
`analysis/lift_misses.txt`; `analysis/lift_report.txt` has the current lift stats.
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
(an intermediate workstream count; the current lift has 3 unresolved dynamic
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

The full suite passes with 0 failures (scenario count:
[STATUS.md](STATUS.md#current-numbers)).  Every scenario checks the boot
banner, EGA mode 10h, overlay 0 load, PC-speaker init, no guest
`run-time error`/`stack overflow`, no dispatch miss, no unhandled
INT 10h/16h/21h/33h or port I/O, and no `[chkstk] FAIL`.

| Scenario | Inputs driven | Pass criteria / observed evidence | Result |
|----------|---------------|-----------------------------------|--------|
| `title_main_help` | Enter x2 (1500, 3800 ms) | Splash -> main screen diff ~56.8k px; second Enter closes Help diff ~69.1k px; 640x350, 13 colours, stable idle map, guest timer handler active. | PASS |
| `help_wheel` | Enter to open Help; `SIMEARTH_WHEEL_SCRIPT` wheels outside Help (right/above), up at top, down x2, up x1, huge down on scrollbar column, extra down at bottom, huge up, then second Enter to hide/close Help and wheels over the hidden Help | `[INPUT] wheel` events all delivered; exactly 5 `[HOST] help wheel` calls with line transitions `0->3, 3->6, 6->3, 3->16, 16->0` out of max 16 (outside/top/bottom/hidden wheels produce no call); Help-region diffs outside 0, top no-op 0, down1 11777, down2 11890, up round-trip 0, last page 11744, bottom no-op 0, top round-trip 0, close 67525, hidden-wheel <1000 (settled map, 0 observed after a 1.6 s settle); 4 distinct scroll-state hashes; 0 misses/errors. | PASS |
| `wheel_windows` | New paused planet: wheel over the Edit map behind and in front of the Map window (repeated and triple notches), the Edit tool panel, the Map window, Tutorial (alone and overlapped) and the Save As list; a second run scrolls the Load list on a 960x528 canvas with the pointer below row 350; a third wheels over Help while Edit partly covers it, then after a click raises it; a fourth while Help is moved with and without a held button and under an open menu; a fifth over the Edit map with the copy-protection question open | Exactly six Edit zoom steps, `0->1->0` three times (the last from two notches at once), with identical pixels after each round trip; Tutorial and file lists move 3 lines, clamp at both ends and return exactly; tool panel, Map and overlapped Tutorial change 0 px; covered Help neither scrolls nor paints over Edit, and scrolls 3 lines once raised; no scrolling during moves or under a menu; the question stays open; clicks still raise windows and Cancel the dialog afterwards; 0 misses/errors. | PASS |
| `window_drag` | New Planet, Pause, then drag the map window by (+32,+16), open Globe, drag it partly off screen and back; run twice, live and with `SIMEARTH_WINDOW_DRAG=outline` | Three `[HOST] window drag` begin/end pairs in the live run and none in the outline run; while held, all map-window pixels follow the pointer except 195 px of software cursor (outline 91,223); held vs dropped map frame 0 px; live vs outline after each drop 0/552/414 px (Globe animation phase); 0 misses/errors. | PASS |
| `view_icons` | Switch to Terrain, then click all 12 bottom view icons | Each click changes the view (diffs ~2.4k–79.8k px from the prior state); all 12 settled states have distinct hashes; all clicks delivered. | PASS |
| `left_controls` | 5 data-layer buttons, 6 climate buttons, 6 tool icons | Active controls redraw the map/UI (diffs ~6k–62k px).  `Biomes`, `Cities`, `Life`, `Events` and `SeaFlow` are no-ops on the no-game screen (verified against DOSBox 0.74-3: only cursor movement, ~500–970 px) and remain harmless no-ops here. | PASS |
| `right_buttons` | Click Edit (583,294), Globe (583,306), Info (583,320) | Three distinct screen states, each transition >1500 px; Info shows a compact panel (~5k px). | PASS |
| `menu_titles` | Click/press each of File/Windows/Models/Graphs/Options/Speed, snapshot while held, release on title, snapshot again, then Escape to close | Dropdowns appear and stay open after mouse release (sticky like keyboard Space); Escape closes them.  Open/released diffs (logical): File 7924, Windows 6002, Models 2329, Graphs 1767, Options 16732, Speed 8211; six distinct hashes; closed diff 92 px (cursor), the lowest of three samples because the guest repaints the map about once a second.  Speed menu row glyph OCR asserts top-to-bottom label order Ultra Fast, Fast, Moderate, Slow, Pause (fastest displayed first).  Host click-sticky policy layered over the guest press-drag loop. | PASS |
| `menu_spanish` | With `--enhance menu-es`: open Archivo, Modelos and Opciones, click Música, reopen Opciones, then choose Salir with S and Enter | Spanish titles and File/Options rows match the ROM font glyphs at the positions the guest computed; the Música check mark clears; Models rows stay English; clean DOS exit 0 | PASS |
| `window_globe` | Windows -> Globe press-drag-release (80,55), wait for animation frame, click Globe title-bar close gadget (209,103) | Globe window opens (diff ~59.8k px), stays responsive and animates (frame diff ~20.8k px), closes (close diff ~56.7k px) back to the main Terrain Map (return diff ~8.9k px, stable diff 0); no misses/unhandled services/errors and `0 missed this run`.  This path previously froze on unpromoted MBF callbacks (`2812B`/`27DA7`), GLOBE far helper `0E086` and jump-table arm `0E1B5`. | PASS |
| `globe_scroll` | New Planet running simulation -> click Globe button (583,306) -> rapid left-drag sweep inside the open Globe window display rect (274..384,117..170, 15 ms steps) | Globe window opens and redraws during the drag (frame diff ~24k px); no guest `R6000` stack overflow / `R6001` null pointer assignment, no dispatch misses, `unbalanced=0`, clean watchdog shutdown.  Issue #2 regression: the unlifted `ovl05_2C8A0` fallthrough previously skipped the `pop bp; retf` epilogue and corrupted BP/SP. | PASS |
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
| `snapshot_edges` | Seven parallel no-game subruns: (a) pre-existing `snap1.pcx` sentinel + File -> Snapshot -> **Cancel**; (b) pre-existing `snap1.pcx` sentinel -> One; (c) pre-existing `snap1a.pcx` sentinel -> One; (d) pre-created `snap1.pcx`..`snap5.pcx` sentinels -> One; (e) `snap1`..`snap9` sentinels -> One; (f) `snap1`..`snap97` sentinels -> One; (g) read-only `snap1.pcx` sentinel -> One. | Cancel: dialog diff 42483, close diff 42389; only `snap1.pcx` exists and is the byte-identical sentinel, no PCX create/delete. Auto-number: existing `snap1.pcx` stays byte-identical, writes complete **snap2.pcx** (127,898 bytes, 1024x512, 4-plane bpl 128, 7 colours), no delete. Collision: guest `O_CREAT|O_EXCL` creates cwd `snap1.pcx`, sees `snap1a.pcx`, deletes cwd `snap1.pcx` (`[DOS] delete 'snap1.pcx' (cwd 'snap1.pcx') -> ok`) and retries, writing complete **snap2.pcx** (127,894 bytes, 6 colours); `snap1a.pcx` unchanged, no `snap1.pcx` left. Deep numbering: all five sentinels stay byte-identical, guest probes 1..5, writes complete **snap6.pcx** (127,888 bytes, 1024x512, 4-plane bpl 128, 6 colours), no delete. Wide numbering: 9 sentinels stay byte-identical and guest writes complete **snap10.pcx** (127,900 bytes, 7 colours; unpadded `snap10`, no delete). Bound numbering: 97 sentinels stay byte-identical and guest writes complete **snap98.pcx** (127,889 bytes, 6 colours; last usable two-digit number). Read-only target: `create snap1.pcx -> fail` (sentinel bytes + read-only attribute preserved), retries to complete **snap2.pcx** (127,901 bytes, 7 colours), no deletes; 0 misses/errors. | PASS |
| `in_game_controls` | New Planet -> simulation -> dismiss intro -> Speed -> Pause (375,84) -> click all 5 data buttons, 6 climate buttons and 6 tool icons with cursor parked away before each snapshot | Paused idle diff 0; all 17 clicks delivered and change left-panel active/palette state (left diffs 492-10542).  `Oceans` redraws 60,093 px; `Heat`/`Rainfall`/`Winds` redraw 21,013/21,464/6,104 px; `Biomes`/`Cities`/`Life`/`Events` and `SeaFlow`/`SeaHeat`/`Magma` toggle button state (492-1,025 px, no immediate map redraw in this state); tool icons open/close palettes or select brushes (6,712-37,208 px); >=12 distinct left-panel states; 0 misses/errors. | PASS |
| `dos_exit_attempt` | File -> Quit press-drag | Guest exits cleanly with code 0 and logs `terminated via DOS exit code 0`; no watchdog. | PASS |
| `model_views` | Four parallel paused-world subruns: Models -> Geosphere, Atmosphere, Biosphere, Civilization; Civilization also clicks energy-investment/allocation rows (Philosophy, BioEnergy, Science, Solar/Wind) | Model diagrams open with diffs 34,867/44,959/43,808/41,007 and stable diff 0; four distinct diagram regions; each energy-row click delivered and changes the selected-row highlight (window diffs 1,630/1,630/1,450/1,427, 4 distinct hashes); 0 misses/errors. | PASS |
| `window_views` | Paused world: Windows -> Gaia/Report/Tutorial/Glossary, snapshot, click each window's close icon, snapshot closed | Gaia/Report/Tutorial/Glossary open diffs 23,894/62,834/60,200/59,170 and close diffs 23,712/62,737/60,222/58,032; closed-vs-base diffs 182/182/386/1,138; four distinct window hashes; 0 misses/errors. | PASS |
| `history_graph` | Paused world: Windows -> History, click all 15 graph category buttons (CO2..Pollution), then close History | History open diff 62,081; every category click delivered and redraws button/graph (window diffs 1,179–2,272); 15 distinct graph hashes; close diff 62,296, closed-vs-base 1,138; 0 misses/errors. | PASS |
| `graph_views` | Three parallel paused-world subruns: Graphs -> Biomes, Life-Forms, Technology ratio graphs | Ratio graph windows open (diffs 33,029/70,312/43,686), stable diff 0, three distinct window region hashes; 0 misses/errors. | PASS |
| `options_toggles` | Paused world: Options menu reopen after toggling Update Background, Music, Sound Effects, Messages, Autoscroll; then Compress Edit Screen; then Save Options & Windows | Menu open diff 17,290; each of the five check arrows changes 29 px -> 0 exactly when its item is toggled with all others unchanged; Compress Edit Screen changes screen diff ~1,690–2,250; Save Options writes cwd `simearth.win` (714 bytes, logged `[DOS] create 'simearth.win' -> ok`) while original game-dir `SIMEARTH.WIN` stays byte-identical; 0 misses/errors. | PASS |
| `gamepad` | A gamepad alone: title page, Help close box, File -> New Planet (hold and let go), random planet, then pause, Edit window, right stick, Edit/Map switch, Map window, faster and slower | Every window comes to the front in order; the status texts match; the right stick scrolls the Edit map | PASS |
| `input_assists` | Real clicks and keys with drag lock, toggle right click, a long double-click time and key repeat: New Planet, Speed -> Pause, Globe and Save As from the menus without holding the button, two right clicks on the Map, two clicks 1.1 s apart on the Gaia icon and on the Globe, a key held in File Name | Every window opens, Help from the right click, Gaia and Edit from the slow double-clicks; every press has one release; the two right clicks are one press and release; 3 to 5 key repeats | PASS |
| `profile_keyboard` | Keyboard only: takes the profile on its page, starts again and uses only that input: New Planet with the arrow keys and Space, two keys that a text field answers with a beep (`fn_26180`), dragging the Map window with a held button, the game's help, the settings page | Planet runs, the window moved, menu and page open and close, only allowed keys used | PASS |
| `profile_left_hand` | Left hand: takes the profile on its page, starts again and uses only that input: New Planet with the mouse, pause, speed, settings page, screenshot, one key after the other | Each function runs once, pages open and close | PASS |
| `profile_right_hand` | Right hand: takes the profile on its page, starts again and uses only that input: New Planet with the mouse, pause, Edit window, quick-save, settings page, reference | As above, and the save exists | PASS |
| `profile_mouse` | Mouse only: takes the profile on its page, starts again and uses only that input: the game's menus by drag lock, its help by right click, the Lovelock menu with the middle button, Pause and settings in it | No key used, pages open and close, every press has one release | PASS |
| `speed_dates` | Paused world: Speed -> Relative Date -> Slow, Pause, Absolute Date, Moderate, Pause, Fast, Ultra Fast (event-notice Enter dismissals during Ultra window) | Relative Date changes clock text diff 1,720; Slow resumes/updates (diff ~39k); both pauses keep `sim_step_counter` unchanged between two snapshots; Moderate advances (diff ~2k-42k) and Absolute restores clock text (diff 1,562); Fast advances (diff ~9k-24k); Ultra Fast advances (diff ~35k); 9-row title-clock OCR: base 75,000,000.0 -> Relative 0.0, Moderate 97,500,000.0->112,500,000.0, Fast 172,500,000.0->232,500,000.0, Ultra Fast ~367,500,000 -> ~487,500,000; exercises promoted `03F10`; 0 misses/errors. | PASS |
| `speed_digits` | The game's keys 0, 1, 2, 3, 0 with a planet running | Window title shows Paused, Slow, Moderate, Fast, Paused | PASS |
| `speed_hotkeys` | Native Pause, Ctrl+F6, Ctrl+F7 and F10 keys: before a planet, pause, faster, slower, turbo from Moderate and from Pause, Speed -> Slow while turbo is held, a key during the Save dialog, load while paused, plain F7 | Window title and status texts match the expected order; every posted command is delivered; the status text is drawn but absent from the guest frame; the loaded planet stays paused (same step counter) and then resumes; F7 still opens the Speed menu | PASS |
| `quick_slots` | Eight runs: save, load twice and save again while paused, with the unsaved-progress question answered by Enter, Esc and Load; load at each speed; requests during a menu, the Save dialog, a window drag, the overlay and "Saved correctly", plus the player's own save; truncated file, invalid time scale and a full disk; load from the title screen, then Save Planet; a failed backup, a read-only slot, an unreadable slot, two requests at once, and a slot folder that leads into a copy of the game folder; an edited planet, then a quick-save just before the player's own load | Status texts, service results and answers match the expected order; the slots saved before and after a load are identical apart from the date's tenths; the speed is unchanged by a load; bad files and a full disk leave the planet running and the old file intact; Save Planet asks for a name; the late quick-save is refused; every hook of the save service has fired | PASS |
| `save_manager` | Two runs. Paused planet with two quick saves: F9 > Saved planets, copy the slot, rename the copy, load the backup after the unsaved-progress question, delete the copy. Title screen: a damaged file is refused, a good one loads | File actions, service results and answers match the expected order; the quick save stays complete, the deleted copy is gone, and the loaded file is unchanged | PASS |
| `backup_restore` | Two runs with a custom backup folder. Two quick saves, then Restore > Put it back and the unsaved-progress question. Title screen: a damaged backup is refused, and one from an older version is restored as a new file | The slot equals the first backup, the replaced slot is a second backup, both are in `saves.index` with their reasons, and the game loads both restored files | PASS |
| `crash_recovery` | A planet is loaded and autosaved, then Lovelock crashes or is killed, and starts again with a scripted answer. Also: the question in the crashed run itself, a save cut short after its backup, a finished save that is damaged later, damaged and missing copies, a log held by another process, the setting off, a normal end | Recover loads the copy through the game and changes no planet file; Not now is final and closing the window is not; nothing is asked in the other cases, with the reason in the log; the crash report is there | PASS |
| `autosaves` | Ten runs: autosaves by the planet's years with two kept, one of them loaded with the game's own Load; a paused planet; one that falls due while the Save dialog is open; the game's Quit; the close button with Don't save and with Save; a full disk and a kill in the middle of the write with one place; switched off | `tools/save_format.py` accepts every autosave; the oldest goes first; a paused planet gets one only; the player's typed name and file are complete and written first; no autosave right after a save; the previous autosave is byte-identical after a failure or a kill; no file, folder or message when off | PASS |
| `backup_retention` | Six quick-saves to one slot, with the default limits and with two backups kept and no minimum age | Default: all backups stay; limited: the newest two stay, one is removed after each new one; the index lists what is left; files the player put there are untouched | PASS |
| `backup_cleanup` | Saved planets > Backups > Clean up, from the title screen with five backups the game made: without a limit by keyboard; with two kept by gamepad, first Cancel, then Delete | Without a limit an explanation and nothing removed; Cancel keeps all; Delete removes the three that were shown and says so; the question is read aloud; the newest two and a file of the player are untouched | PASS |
| `save_bundle` | Two runs: save a planet and export it with the F9 page; import it into an empty folder, compare the bytes and load it with the game's reader |
| `ask_before_close` | Nine runs with scripted close requests: Cancel by Enter and Esc, a cancelled Save dialog, Restart from the settings, Save under a new name, Save to a known file, a known file that was changed or removed outside the game, Restart and Quit from the F9 menu with a cancelled and a failed Save, a full disk, a system quit while the question is open, Don't save, no planet, and a scripted run | Answers match the expected order; the game exits 0 only after Don't save, a complete save or a system quit; the known file is saved without a dialog and backed up; failures keep the game open with a reason; no question without a planet or in scripted runs | PASS |
| `open_files` | Seven runs: files dropped on a running planet (missing, no planet, behind an open page, with the question answered both ways and a game notice in the way); `--open` from the title; a missing, a cut and a refused file; Recent planets with a missing entry; a second start that hands its file over | Drops load only after the question; from the title `[COPYPROT]` appears once; refused files show the reason and the game goes on; the second start exits 0 without booting | PASS |
| `start_with` | Ten runs: a planet saved with Save Planet, then starts with `last`, `recent`, the default, an empty list, a missing and a damaged planet, the list closed without a choice, and `--open` together with `last` | `last` and `recent` load after one `[COPYPROT]`; type and date match the file; the others reach the title and a new planet; `--open` wins | PASS |
| `extension_packs` | Three runs: turn on the sample pack in the F9 menu next to a broken one and take over its picture and shortcuts; the same settings after a new start; no packs | The broken pack is logged with its reason; prefs get the pack, `crt` and `4:3`; the pack's shortcut saves to slot 1 in both runs; without packs nothing is logged or created | PASS |
| `tool_palettes` | Two parallel paused-world subruns: open terrain palette and select all 8 terrain rows; open disaster palette, select Hurricane/Tidal Wave/Meteor/Volcano/Atomic Test/Fire/Plague, then open Earthquake direction submenu and choose North | Palettes open (diffs 66,053/67,160); each selection closes palette and changes selected-tool preview (terrain preview diffs 189–256, disaster 102–194; 8 distinct previews each); reopen/close diffs 6,645–10,085; Earthquake submenu diff 9,913 and choosing North 19,954; disaster path exercises promoted `238F4`; 0 misses/errors. | PASS |
| `map_paint` | Five parallel paused-world subruns: (a) Edit layout + readout click, terrain palette Rock/Arctic/Boreal/Desert rows each selected and drag-painted with release outside; (b) Grass/Forest/Jungle/Swamp rows plus two extra Swamp multi-strokes; (c) Civilized-timescale Edit canvas selecting Stone Age/Bronze Age/Iron Age, Biome Factory and Mammal rows and placing each on the canvas; (d) Geologic-timescale Stone Age-row rejection stroke; (e) Technology-timescale Industrial Age placement then Nanotech Age insufficient-energy rejection. | Terrain: Edit diff 60,246; each palette open 6.7k-7.0k / select close ~6.8k-7.1k / preview diff 210-1963; every stroke changes map canvas (local stroke diff 432+ px, full-clean canvas diff >100 px), OCR readout exactly 5000 -> 4950 -> 4900 -> 4850 -> 4800 (`terrain_a`) and 5000 -> 4700 with two repeated Swamp strokes (`terrain_b`: 4800, 4750, 4700); stable paused diff 0; distinct previews/canvas states; readout click in Edit layout diff 0 and energy unchanged 5000. Civilized: palette open ~37.3k; all 5 previews distinct; city/device/life sprites each change local/canvas pixels; OCR energy 5000 -> 4500 (Stone -500) -> 3500 (Bronze -1000) -> 2000 (Iron -1500) -> 1500 (Biome Factory -500) -> 1010 (Mammal -490); stable 0; distinct canvas states; paused title year unchanged. Reject: Geologic Stone Age selection shows `That is not allowed in this Time Scale` banner (3,139 px), map diff 0, energy 5000 untouched. Budget: Technology Industrial city costs 2000 (energy 3000, canvas diff 235) then Nanotech Age (cost 3500) shows dark `This action exceeds your energy budget` modal (18,777 px) stable 0, energy unchanged 3000. 0 misses/errors/stack overflow; exercises the mutually tail-jumping map/edit UI loop that previously aborted the host with `0xC00000FD`. | PASS |
| `map_undo` | Nine parallel subruns with raise, lower and paint strokes: undo gives the same save and picture as before, redo the edited ones; the undo again with the Heat, Rainfall, and Biomes and Life layers changed; the same strokes with the option on and off give the same planet; undo while time runs restores only unchanged cells; a disaster and a load end the history ([MAP_UNDO.md](MAP_UNDO.md)) |
| `air_sample` | Two parallel subruns (paused world and no-game screen): Graphs -> Air Sample, wait for open/stable snapshots, click close gadget (109,110), wait for closed snapshot | Paused: Atmospheric Composition Graph open diff 37,839, stable diff 0, closed-vs-base diff 182. No-game: open diff 34,796, stable diff 0, closed-vs-base diff 183. Air Pressure/gas rows render; 0 misses/errors/stack overflow. | PASS |
| `write_error_paths` | Three parallel subruns in isolated work dirs: Save As `alt` with a directory named `alt.pla` -> error modal -> Continue; no-game File -> Snapshot One with a directory named `snap1.pcx`; Save As `alt` over a **read-only** sentinel `alt.pla` -> error modal -> Continue | Directory Save: logs `open/create alt.pla -> fail`, shows error modal (diff ~63k), Continue closes it (diff ~15k) with no `.pla` file and `alt.pla` directory intact. Snapshot: logs `create snap1.pcx -> fail`, skips to complete `snap2.pcx` (1024x512, 4-plane bpl 128, ~127.9 KB, 6-8 colours), leaves `snap1.pcx` directory intact. Read-only target: logs `open alt.pla mode=2 -> fail` and `create alt.pla -> fail`, shows the guest error modal (diff ~62.9k), Continue returns to the paused simulation, and the read-only sentinel stays byte-identical with its read-only attribute and no other `.pla`; 0 misses/errors. | PASS |
| `long_simulation` | Random world started unpaused; pre-notice snapshots 13.0-23.5 s; Enter at 24.0 s dismisses the evolution notice modal, then Enter every 3 s while post-dismissal snapshots run 25.0-40.0 s (42 s run) | No-game->sim diff ~110k; pre-notice >=3 advancing intervals then frozen modal intervals at ~20.5-23.5 s; first Enter at 24 s is delivered; post-notice >=6/10 intervals advance (observed 9/11 distinct checkpoints, body diffs up to ~85k, clock text diffs 237-1,475), post first->last diff ~99.6k; title-clock OCR advances 97,500,000.0 -> 412,500,000.0 pre-notice and 465,000,000.0 -> 900,000,000.3 post-notice (frozen intervals repeat the same value exactly); guest timer IRQ handler dispatches ~765; 0 misses/errors. | PASS |
| `lovelock_menu` | A planet at Moderate with `pause_while_open` on: F9 open and closed while running and while paused by the player; Save from the menu, Load at once and again after time has passed (question answered Load), Quit answered Discard | The step counter stands still while the menu is open and goes on after it; the player's own pause stays; complete `menu.pla`; load results 0, unsaved, 0; menu commands 02 and 07; exit 0.  While the menu holds its pause, Unpause is not answered with "Paused".  A second run without a file window: the question, Cancel, then Load opens the game's own Load Planet |
| `auto_pause` | A planet at Moderate with `pause_unfocused` and `pause_minimized` on: focus lost and back; focus lost, minimized, focus back, restored; the same after the player paused; the player pauses while minimized; quick-save and quick-load while unfocused.  Two more runs: `pause_minimized` switched on and off in the settings while minimized, and the window events with both off | The step counter and the clock in the title bar stand still while any reason holds and go on after the last; the player's pause stays until the player ends it; the window title's speeds match the expected order; with both settings off no speed command is sent |
| `first_planet` | With `checklist = on`: New Planet, pause, paint land in the Edit window, open the Air Sample graph, Save Planet, then Close on the panel and F9 > Guide; the same input again with the checklist off | Each step is ticked in that order; the panel is hidden while the Speed menu is open and after Close; `checklist` and `guide_seen` are saved; the game's own picture is the same in both runs; no output and no settings written while off | PASS |
| `screen_cards` | Paused planet with `screen_cards = on`: open Edit, Air Sample, Biomes, Technology, Geosphere, History, Report and Globe; the same input again with the settings the first run saved, and with cards off | The seven cards come up in that order, once; none in the second run; the game's own picture is the same in all three runs; no output and no settings written while off | PASS |
| `speech` | Ctrl+F10, then the menu, settings, reference (search and read a topic) and guide by keyboard alone, with Ctrl+Shift+F10 on the game screen and on a page; Ctrl+F10 again and the menu once more.  A second run without speech | Every page and focus change is said in order in the `[SPEECH]` log lines that stand in for the voice; nothing is said after turning it off; no `[SPEECH]` line in the second run | PASS |
| `goals` | A Random World at Uncapped speed with `goals = on` until a civilization has grown, Pause, quick-save; the same input again without goals | Life at 2,182, Evolution at 3,652 and Civilization at 5,663 million years, matching the game's notices; `guide_seen` is saved; the save, the data segment and the final picture are the same in both runs; no output and no settings written while off | PASS |
| `assists` | A young planet at Uncapped with Random disasters Normal, Fewer and Off; a paused planet with both assists on, a city, a volcano from the tools, then both off and another city; on, quick-save, quick-load, on again, New Planet; on and off while paused against only moving about on the page | Off starts no random disaster and Fewer one in four; energy stays 5000 with the assist and drops to 3000 without; saved energy used 0 and 2000 of an unchanged 5000; ordinary saves; menu and title show the assists; a load and a new planet end them; the last two planets are identical | PASS |
| `uncapped_long_run` | Random world started unpaused -> Speed -> Uncapped at 12.5 s; Enter dismissal keys every 0.5 s from 20 s; snapshots at 12/40/85 s (90 s run) | Reaches the ~5-billion-year failure regime where recursive `ovl27_2FE6E` used to overflow the guest stack (~40-47 s pre-fix, R6000/R6001/exit 255).  Fixed run: rc=3 watchdog, no `run-time error`/`R6000`/`R6001`, no DOS terminate, `[STACK] main_ss_min_sp=E0ED limit=D340 headroom=3501` (>=256 bytes required), IRQ `unbalanced=0`, 0 dispatch misses, title-year OCR ~5.66 billion (>=5,000,000,000 required). | PASS |
| `energy_controls` | Paused world: Models -> Civilization; click Science row, BioEnergy bar, drag BioEnergy bar; click vertical model slider at four positions; drag slider thumb; cycle NEXT x4; close model; Speed -> Moderate and three running checkpoints | Model open diff 41,042. Row/bar probe: select/reselect highlight diffs 1450 each, bar drag diff 0, OCR energy unchanged 5000 (row/bar clicks do not edit allocation/value). Four slider clicks move thumb (window diff 264-277) and OCR readout 5000 -> 4970 -> 4940 -> 4910 -> 4880 (30 each); 60 px thumb drag spends 150 (5 steps of 30) to 4730; six distinct slider window hashes; NEXT x4 visits four distinct diagrams and returns exactly to dragged Civilization state; close diff 40,779 restores 4730; unpaused Moderate regenerates readout 4732 -> 4733 -> 4735 while title clock OCR advances 90,000,000.0 -> 97,500,000.0 -> 112,500,000.0 years and body checkpoints advance; 0 misses/errors. | PASS |
| `climate_layers` | Two parallel paused-world subruns: (a) random world - Heat select, Oceans add, Rainfall replace, Oceans remove, Rainfall toggle off, Biomes/Cities add/remove toggles; (b) Earth Modern scenario - Life, Cities, Events, Biomes, Oceans, Heat data layers and Life off, then Windows -> Report Technology status panel | Random: global data view raise diff 60,246, Heat 21,013, Oceans toggle 701, Rainfall replacement 21,464, Rainfall off 5,653 (exact restore of raised view), Biomes/Cities toggles 492 each with exact round-trip restore, 9/9 distinct states; Oceans add/remove leaves climate map pixels unchanged. Earth Modern: paused idle diff 0; global raise 63,654; Life 5,600 (map 4,276), Cities 2,312 (map 1,358), Events 533 (state/legend only), Biomes 27,889 (map 25,017), Oceans 91,142 (map 47,972), Heat 20,549 (map 18,846), Life off 9,239 (map 6,481); 9/9 distinct body states, 8/9 distinct map states; Technology Report (fn_128C1) opens diff 62,413, stable paused diff 0, OCR `Population: 385 million` in both snapshots; 0 misses/errors. | PASS |
| `virtual_resize` | Headless virtual-canvas resize timeline `SIMEARTH_VIRTUAL_SCRIPT="3200:960x525;4700:640x350;6000:960x525"` after splash/Help dismissal; snapshots native/wide/shrunk/wide2 then File menu click + Escape | Sizes 640x350 -> 960x525 -> 640x350 -> 960x525; static UI/window chrome (header, left button panel, right map panel) diff 0 across native/wide and shrink/re-grow; wide new area pixels header `(85,255,255)` and workspace/bottom/right `(170,170,170)`; post-resize File menu opens (diff ~12k, 2,379 dark-blue text pixels) and closes cleanly (diff 0); 0 misses/errors/watchdog rc=3. | PASS |
| `virtual_workspace` | Random planet, paused; tile-info popup native and at 960x528, map window dragged past x=640, shrink to 640x350, regrow, Windows -> Globe, resize to 1200x436 | Popup diff native vs expanded 0 and 0 pixels left behind; pointer and dragged window drawn in the expanded area; no stray or wrapped pixels; regrown window diff 0; globe has no empty scanlines at either stride; 0 misses. | PASS |
| `virtual_dialogs` | New Planet and Save As dialogs at 640x350 and 960x528, resize to 1200x436 with Save As open, then drag the map by its title bar at x=900 | Dialogs centered and pixel-equal to native (pointer aside); `alt.pla` is 40,987 bytes; resize applies after Cancel; the map moves; 0 misses. | PASS |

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
  is deleted, and no other PCX appears.  Later extension coverage adds
  `snap1`..`snap9` -> complete `snap10.pcx`, `snap1`..`snap97` -> complete
  `snap98.pcx`, and a manual-probed 98-existing 0-byte `snap99.pcx` / 99-existing
  no-op limit (see the gameplay/edit bounds section below).

## DOSBox 0.74-3 reference UI (calibration)

Reference binary: `C:\Users\steph\Documents\emulators\emulators\DOS\DOSBox-0.74-3\DOSBox.exe`
with a config mounting a copy of the original game directory at `C:` and
running `simearth.exe`.  Captures are in ignored `work/` only; no game pixels
or files are committed.

- **Menus are click-to-open and press-drag-release:** clicking a top title
  (press+release) opens its dropdown and leaves it open like keyboard Space;
  press-drag to an item and release selects it; Escape or clicking outside
  closes the dropdown.  File item row y-coordinates: New Planet 29, Load 42,
  Save 55, Save As 69, Snapshot 97, Quit 122 (title x=10,y=8).
- **Speed menu:** title at (375,8); item row centres, fastest first: Ultra Fast
  y=28 (host-added top option), Fast 42, Moderate 56, Slow 70, Pause 84,
  separator 98, Relative Date 112, Absolute Date 126.  Selecting Pause (84)
  freezes the simulation completely (idle diffs stay 0 across seconds).
  Selecting Ultra Fast (28) advances the simulation at twice Fast's rate
  (1.5 vs 3 timer ticks per simulation step).  `menu_titles` asserts the
  displayed row-glyph order is Ultra Fast, Fast, Moderate, Slow, Pause.
  `in_game_controls` uses Pause so the random world does not evolve into
  event notice dialogs while the control sweep runs.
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
`air_sample` (and later `uncapped_long_run`, `globe_scroll`, `help_wheel`,
`window_drag`) to
`tools/playtest.py` (which also has `window_globe` and
`int09_async`), extending `write_error_paths`, `snapshot_edges` and
`long_simulation`.  Each new/updated scenario was run at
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
  Moderate and Fast advance/resume the simulation; Pause freezes it exactly;
  Ultra Fast (host-added item at the top, above Fast) advances twice as fast
  as Fast.
  The longer-running ticks exercise promoted simulation helper `03F10`.
- **Tool palettes:** every terrain row and seven direct disaster rows select,
  close their palette and change the selected-tool preview; the Earthquake
  direction submenu opens and North selects.  The disaster path exercises
  promoted `238F4` (resolves `far_237D_0124`).
- **Energy/OMEGA controls (`energy_controls`):** the vertical slider in the
  Models window spends 30 OMEGA per click and 30 per step on a thumb drag
  (observed -150 for a 60 px drag); its thumb moves and the left-panel readout
  is OCR-verified exactly.  Row/bar clicks only change the selection highlight
  (bar drag diff 0) without changing energy or values.  NEXT cycles all four
  model diagrams and returns to the dragged Civilization state; closing the
  model restores the paused view; unpausing with Speed -> Moderate regenerates
  the readout while clock/map checkpoints and OCR'd title years advance.  No
  direct numeric energy/allocation editing control was found: clicking the
  readout itself does not edit the value (Edit-layout click diff 0/OCR
  unchanged; from full-screen Terrain Map the first left-panel click switches
  to Edit layout without changing the readout value).  Right-clicking a model
  row opens context Help; only the slider click/drag and natural regeneration
  change the value.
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
- **Uncapped long run (`uncapped_long_run`, issue #1):** 90 s random-world run
  at Uncapped speed past 5 billion simulated years reproduces the late-state
  SIM.OVL cell-chain scan that previously exhausted the guest stack
  (`ovl27_2FE6E` recursion -> `_chkstk` -> R6000, DOS exit 255 at ~40-47 s).
  With the host iterative stack-safe override it exits cleanly on the
  watchdog (rc 3) with `[STACK]` main-stack headroom 3501 bytes (limit
  D340), no R6000/R6001, `unbalanced=0`, 0 dispatch misses and title-year OCR
  ~5,663,509,596; pre-fix the same scenario fails with headroom -1/min SP
  D31E and missing late snapshot.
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
  unchanged (1,564 functions, 21 chunks, 3 unresolved far stubs).
- **Air Sample (`air_sample`):** Graphs -> Air Sample renders the Atmospheric
  Composition Graph in paused-world and no-game paths, is stable while paused,
  and closes cleanly via its title-bar close gadget (closed-vs-base diff ~182 px)
  with 0 misses/errors/stack overflow and no new seeds on the current lift.

## Gameplay/edit bounds, snapshot numbering, and quantitative OCR (2026-12-18)

Extended the existing 32-scenario suite (count unchanged; all subruns parallel
under `--jobs > 1`):

- **Map/edit painting breadth (`map_paint`, five parallel paused-world
  subruns):**
  - `terrain_a`: Edit canvas + click inside the Edit-layout energy readout
    (screen diff 0, OCR energy still 5000), then Rock, Arctic (snow/ice),
    Boreal and Desert brushes; each palette open/selection/preview is checked
    and each drag stroke released outside the canvas changes the map canvas
    (full clean canvas diff >100 px, local stroke area >40 px), stably (paused
    diff 0) and deducts 50 OMEGA via OCR (5000 -> 4950 -> 4900 -> 4850 ->
    4800).  `terrain_b` does Grass, Forest, Jungle and Swamp plus two extra
    Swamp multi-strokes at a second location (5000 -> 4700; each repeat stroke
    changes canvas and costs another 50).  All 8 real terrain palette rows are
    therefore covered; there is no literal Water row in the terrain palette
    (the terrain rows are Rock/Arctic/Boreal/Desert/Grass/Forest/Jungle/Swamp;
    water/sea flows are the left-panel Oceans/SeaFlow/SeaHeat controls).
  - `civilized` starts a **Civilized TimeScale** random world (time-scale
    dialog y=219), then selects and places Stone Age (-500), Bronze Age
    (-1000), Iron Age (-1500), Biome Factory (-500) and Mammal (-490) rows on
    the Edit canvas: OCR energy 5000 -> 4500 -> 3500 -> 2000 -> 1500 -> 1010,
    five distinct preview hashes and placed canvas states, local sprite/canvas
    diffs for every placement, stable paused diff 0, paused title year
    unchanged, 0 misses/errors/stack overflow.
  - `reject` selects Stone Age on a Geologic-timescale world and strokes the
    canvas: the status banner `That is not allowed in this Time Scale` (3,139
    px diff) appears, map pixels stay identical (diff 0) and energy stays 5000.
  - `budget_reject` starts a **Technology TimeScale** world, places an
    Industrial Age city (cost 2000 -> energy 3000, canvas diff 235) and then
    attempts a Nanotech Age city (cost 3500 > remaining 3000): the dark
    `This action exceeds your energy budget` modal appears (18,777 px diff),
    stays stable while paused (diff 0), and energy stays 3000.
  - No undo/erase/apply toolbar controls are exposed in the Edit UI (Esc did
    not close an open palette in probing); the working apply/commit gesture is
    press-drag and release outside the map canvas, used by every scripted
    stroke.  No literal Water terrain-brush row exists in the palette.
- **Energy bar/value controls (`energy_controls`):** the Civilization Model
  chart rows are selectors only: clicking Science then the BioEnergy bar moves
  the highlight (1,450 px each), dragging the allocation bar horizontally
  changes nothing (diff 0), and OCR energy stays 5000 throughout.  The four
  model-slider clicks still spend 30 each (5000 -> 4880); a 60 px thumb drag
  then spends 150 (5 steps of 30) to 4730; NEXT x4 returns exactly to the
  dragged Civilization state; close restores 4730; Moderate run checkpoints
  regenerate 4732 -> 4733 -> 4735 while title-clock OCR advances
  90,000,000.0 -> 97,500,000.0 -> 112,500,000.0 years.  Clicking the left
  omega readout does not edit its value: in Edit layout it is a 0-px no-op
  (OCR unchanged 5000); from the full-screen Terrain Map layout the first
  left-panel click switches to the Edit layout without changing the readout
  value.  Right-clicking a model row opens the context Help window (e.g.
  `BIOENERGY` explanation), not an editor.  No direct numeric energy value or
  allocation editing control was found; the working controls remain the
  vertical slider (click/drag, 30 per step), LEFT-panel layout entry, and
  natural regeneration while running.
- **Snapshot numbering bounds (`snapshot_edges`, now 7 parallel subruns):**
  - Existing 5-sentinel deep run -> `snap6.pcx`; new wide numbering with
    `snap1.pcx`..`snap9.pcx` sentinels leaves all nine byte-identical and
    writes complete `snap10.pcx` (127,900 bytes, 1024x512, 4-plane bpl 128,
    7 colours; unpadded `snap10`, no delete, `create snap10.pcx -> ok`).
  - New bound run with `snap1.pcx`..`snap97.pcx` sentinels writes complete
    `snap98.pcx` (127,889 bytes, 6 colours) with all 97 sentinels untouched.
  - Manual reference-binary probing (not scripted) of the numeric limit:
    with `snap1.pcx`..`snap98.pcx` present, the guest opens/probes 1..99,
    creates a 0-byte `snap99.pcx` and then returns without invoking the PCX
    writer (the lifted one-file picker increments its index and tests
    `> 0x63` before taking the found handle); with `snap1`..`snap99` present
    it creates nothing.  So 98 is the last usable snapshot number and no
    100+ name is ever attempted; sentinels in both probes stayed byte-identical
    with 0 misses/errors.
  - New read-only-target subrun: a read-only `snap1.pcx` sentinel makes
    `create snap1.pcx -> fail` while preserving its bytes and read-only
    attribute; the guest skips to complete `snap2.pcx` (127,901 bytes,
    7 colours), no delete.
- **Quantitative simulation assertions:** added a calibrated 9-row UI font
  OCR for the title-bar world clock (`read_title_year`) and the Technology
  Report status-panel Population line (`read_status_population`, using blue
  (85,85,255) text from fn_128C1).  `speed_dates` asserts base 75,000,000.0 ->
  Relative 0.0, paused freeze 0.0 == 0.0, Moderate 97,500,000.0 ->
  112,500,000.0, second pause 120,000,000.0 == 120,000,000.0, Fast
  172,500,000.0 -> 232,500,000.0 and Ultra Fast ~367,500,000 ->
  ~487,500,000 (~2x Fast's delta; strict year advances verified);
  `long_simulation` asserts pre-notice 97,500,000.0 -> 412,500,000.0 and
  post-notice 465,000,000.0 -> 900,000,000.3 (frozen modal intervals repeat
  identical OCR years); `energy_controls` asserts running clock years; and
  `climate_layers` Earth Modern opens Windows -> Report (Technology Report
  diff 62,413, stable paused diff 0) and OCRs `Population: 385 million` in
  both snapshots (positive and identical while paused).  Energy readout OCR
  is asserted exactly for every terrain/device/city/life stroke and slider
  step above.

## Remaining untested / known gaps

- **Terrain/civilization editing:** all 8 terrain palette rows, repeated
  Swamp multi-strokes, Stone/Bronze/Iron Age and Industrial Age city brushes,
  Biome Factory, Mammal life, timescale rejection and insufficient-energy
  rejection are now scripted with stable paused canvas/energy assertions; no
  undo/erase toolbar exists in the Edit UI.  Long-term simulation effects of
  painted edits beyond the paused canvas (e.g. climate/biology/civ outcomes
  after painted terrain) are still not asserted, and there is no literal
  Water terrain-palette row.  Only the default tool palette rows plus
  readout/palette interactions are covered; the direct non-palette tool icons
  (blue plus/land, hand and magnifier icons) are not deeply exercised here.
- **Write errors beyond read-only/directory collisions:** Save As disk-full
  failures and arbitrary permission-denied failures are not scripted (no clean
  host failure test hook exists and no production hack was added); torn-mid-
  write saves are not scripted.  Snapshot 9..10/97..98 numbering and read-only
  target skip are scripted; the reference 98-existing empty `snap99.pcx` /
  99-existing no-op boundary and 100+ wrap are documented from manual probes
  above rather than scenario-asserted.
- **Deeper simulation effects:** data-layer rendering/toggle combinations,
  model slider OMEGA spend/drag/regeneration, title-clock year progression,
  and Technology Report Population/status panel OCR on paused Earth Modern are
  covered, but detailed quantitative climate/biology/civilization outcomes
  (temperature/rainfall values, species counts, city/population/technology
  evolution over time) are not asserted; evolution messages/autoscroll/music/
  sound-effect option effects are validated only by menu/pixel state, not
  audio or long-term behavior.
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
- Sound modes A/B/C/T have deterministic OPL2/AY8930/SN76489 synthesis with
  envelope/banking/noise/LFSR models and 19 live + 91 offline checks pass,
  but remaining approximations (see `docs/AUDIO.md`), DOSBox/real-hardware
  fidelity, interactive listening and an in-game mixer UI remain
  unverified/open.
- Physical Linux desktop/audio hardware and macOS are unvalidated; WSL2 has
  headless smoke plus WSLg X11/Wayland window and PulseAudio monitor capture
  (`tools/linux_window_smoke.py`), with native Wayland input and Linux
  Save/Load/resize not covered.  Win32/SDL2 real OS input/save/load/resize/
  close/keymap/focus checks are covered by `tools/real_window_smoke.py`,
  `tools/mode_window_smoke.py` and `tools/host_options_test.py --window`.
- Automated state differential beyond screenshots (the Mars stable-prefix save
  differential covers one deterministic built-in scenario; broader
  byte-for-byte saves under identical seeds remain open).
