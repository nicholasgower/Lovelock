# Speed/date menu, `Ultra Fast` and `Uncapped` internals

Reverse-engineering notes from adding the host-side `Ultra Fast` Speed menu
option (2026-12-19) and the later `Uncapped` option.  This documents the
guest's speed/date UI state, timer delay path, menu resource/dispatch
conventions, and the host extension that implements the extra options
without editing generated lifted C or original game files.

Addresses below are linear where given (segment * 16 + offset); `DGROUP` is
segment `0x5169` (`linear 0x51690`).  Some heap/resource addresses are
examples from one run; always follow the guest far pointers at runtime.
The host-added `Uncapped` and `Ultra Fast` options are placed above the
original speed items so the Speed menu always displays speed options
fastest-first (Uncapped, Ultra Fast, Fast, Moderate, Slow, Pause).

## Speed/date state and timer pacing

| Item | Location | Meaning |
|---|---|---|
| Speed mode word | `DGROUP:0D32` (`0x523C2`) | `0` Fast, `1` Moderate, `2` Slow, `3` Pause; host extension uses `4` Ultra Fast, `5` Uncapped |
| Pause byte | `DGROUP:0D23` (`0x523B3`) | `1` while paused, `0` running; speed modes 0..2 set `0`, Pause sets `1` |
| Delay table | `DGROUP:1C72` (`0x53302`) | Five 16-bit game-timer ticks per simulation step: `3, 20, 50, 80, 200` |
| Relative-date flag | `DGROUP:1B54` | `1` Relative Date, `0` Absolute Date (written by the Speed menu handlers) |
| Game timer pair | `1692:0127` / `0129` (`0x16A47`/`0x16A49`) | 32-bit gated tick counter returned by `fn_16ECB`; incremented in `fn_16F10` when `CS:0126` bit 0 is set |

`DGROUP:0D32` and `DGROUP:0D23` are runtime UI state, not part of the `.pla`
save chunks.  The delay table is indexed directly by the speed mode word as
`word [DGROUP:1C72 + mode*2]`:

- Fast (`0`): 3 game ticks ≈ 165 ms per simulation step (~6.07 steps/s at
  18.2 Hz).
- Moderate (`1`): 20 ticks ≈ 1.10 s.
- Slow (`2`): 50 ticks ≈ 2.75 s.
- Pause (`3`): the main loop skips simulation entirely because `DGROUP:0D23`
  is set; the table's 80-tick entry is not reached while paused.
- Entry 4 (`200`) is unused by the original four-item menu; the host
  extension sets mode `4` but overrides the wait path and ignores this value.

Relevant lifted functions:

| Lifted name | Location | Role |
|---|---|---|
| `fn_04CA4` | `0x04CA4` | Main map/UI event loop; calls `fn_0BBB5` with the menu command event on mouse/menu action |
| `fn_0D850` | `0x0D850` (`SEG_0D85`) | Main UI/simulation loop: polls `fn_16ECB`, runs simulation/UI work, waits through `fn_1AF13` |
| `fn_16ECB` | `1692:05AB` / `0x16ECB` | Returns game timer `AX=CS:0127`, `DX=CS:0129` |
| `fn_1AF13` | `1A60:0913` / `0x1AF13` | Generic elapsed-timer wait helper: stack args `[bp+6]` far pointer to saved 32-bit tick count and `[bp+0xA]` delay; calls `fn_16ECB`, returns `AX=1` and stores current ticks into `*saved` when current >= saved+delay, else `AX=0` |

`fn_0D850` reads the speed mode from `DGROUP:0D32`, pushes
`DGROUP:1C72[mode]` and the address of its saved 32-bit tick count, and calls
`fn_1AF13` to decide when the next simulation step runs.  This helper is also
used by many other UI wait loops, so the host extension identifies main-loop
calls by the far return `CS` placed on the guest stack (`SEG_0D85`).

## Speed/date menu data and command encoding

- `DGROUP:A394` (`0x5BA24`) holds a far pointer to the loaded menu root.
- Root layout observed: entry 0 is the title pointer array (`File`,
  `Windows`, `Models`, `Graphs`, `Options`, `Speed`, `DataSound`, null);
  entries 1..7 are null-terminated arrays of far `char *` item strings for
  File, Windows, Models, Graphs, Options, Speed and DataSound respectively.
  Root entry 6 (`root+0x18`) is the Speed submenu pointer table.
- In the baseline startup run the root lived around linear `0x624E0`
  (`624E:0000`), with Speed items around `0x625BC` and strings around
  `0x62799`, but this is a heap/resource allocation and must not be hardcoded.
  `fn_0C770` (`0BA9:0CE0`, linear `0xC770`) loads the menu resource (called
  from startup `fn_037E4`).  Strings are in-place mutable: byte 0 of an item
  string is the check-mark prefix (`0x10` selected-mark glyph, `0x20` space).
- Command ids are packed from menu and item positions:

  ```
  command = ((menu_index - 1) << 4) | item_index
  ```

  With Speed at menu index 6, the original (unpatched) commands are:

  | Command | Speed item | Original row y (640x350) |
  |---|---|---|
  | `0x50` | Fast | 28 |
  | `0x51` | Moderate | 42 |
  | `0x52` | Slow | 56 |
  | `0x53` | Pause | 70 |
  | `0x54` | `--` separator | 84 |
  | `0x55` | Relative Date | 98 |
  | `0x56` | Absolute Date | 112 |

  The host-relocated Speed table inserts `Uncapped` at item index 0 and
  `Ultra Fast` at index 1, so displayed row y values become Uncapped 28,
  Ultra Fast 42, Fast 56, Moderate 70, Slow 84, Pause 98, separator 112,
  Relative Date 126, Absolute Date 140.  In the patched menu the new `0x50`
  command is Uncapped, `0x51` is Ultra Fast, `0x52..0x58` are the shifted
  Fast..Absolute rows, and the dispatcher hook maps those shifted commands
  back to the original handler ids (see host extension below).

- `fn_0BBB5` (`0BA9:0125`, linear `0xBBB5`) is the mouse/menu command
  dispatcher called by `fn_04CA4`.  Its event pointer is a far pointer stack
  arg; the command byte is at `+0x0C`.  Commands `<= 0x61` use the jump table
  at `0BA9:0152` (linear `0xBBE2`); entries are segment offsets into `0BA9`
  that map to generated `switch` cases.  Unassigned entries commonly point to
  offset `0x0216` (`fn_0BCA6` continuation); for a `CX` below `0x63` that path
  is a no-op through the shared epilogue.
- Speed action blocks (`0x50..0x53`): set `SI` to `0..3`, set `DGROUP:0D23`
  to `1` only for mode 3 (Pause) else `0`, call `fn_05809` with `0x1B57`
  when toggling into/out of Pause, write `DGROUP:0D32 = SI`, then
  refresh menu marks via `fn_0BA90`.
  `0x1B57` is not a sound: it is an empty string for the message line, where
  `fn_10A55` prints " Game Paused  " (`DGROUP:67FA`) instead while `0D23` is set.
  Pausing makes no sound, however often it is repeated.
- Relative/Absolute handlers set `DGROUP:1B54` to `1` (relative) or `0`
  (absolute), then refresh marks via `fn_0BA90`.
- The keys `0` to `3` post raw commands `0x53` to `0x50` from `menu_key_table`
  (`DGROUP:1052`, [GUEST_UI.md](GUEST_UI.md#5-events)), bypassing the menu.
  `ultra_patch_menu` adds 2 to those four targets, so they stay Pause, Slow,
  Moderate and Fast.  Nothing else in the table is a Speed command, and the table is
  not saved.
- `fn_0BA90` (`0BA9:0000`, linear `0xBA90`) refreshes menu check marks.  For
  Speed it loops `SI=0x50..0x53`, compares `DGROUP:0D32` to `SI-0x50`, and
  calls `fn_0CDC8(command, 0x10 or 0x20)`.  `fn_0CDC8` (linear `0xCDC8`)
  writes the explicit byte to byte 0 of the item string selected by the
  packed command.  `fn_0C867` (linear `0xC867`) is the related helper taking
  a boolean value and deriving `0x10`/`0x20`.
- The same Speed check-mark loop is duplicated in many lifted per-screen
  handlers (`fn_0B4BC`, `fn_0B4EE`, `fn_0B595`, `fn_0B5AC`, `fn_0B5C3`,
  `fn_0B70A`, ... through `fn_0BAA0`).  Hooking the shared low-level
  `fn_0CDC8` covers all copies; editing generated C to chase each copy is
  fragile because `src/recomp/gen/` is regenerated.
- The generated lift also emits standalone/continuation entries whose bodies
  duplicate switch arms (for example `fn_0BCE7`, cataloged as
  `ui_enter_key_handler`, and `fn_0BE70`, `ui_digit_key_handler`).  The
  observed mouse menu path is `fn_04CA4 -> fn_0BBB5`; any future UI path that
  routes menu actions through those continuations would need the same
  command translation mirrored there.
- Guest-startup DOS allocation requests 16,431 paragraphs and gets
  `0x5FD0..0x9FFF` (runtime `g_alloc_next`/`TOP_SEG`); the game's far heap and
  loaded resources live inside that arena.  Linear `0xE0000` is unused plain
  RAM in the emulated 1 MB space and is outside the game/DOS arena.

## Host extension (`src/recomp/runtime16.c`, `RECOMP_TRACE`)

All logic is host-side inside `recomp_enter`; no generated file is edited and
the original `SIMEARTH.EXE`/resource files are untouched.

1. **Menu relocation (`ultra_patch_menu`)**: lazily invoked at entry to
   `fn_0BA90`, `fn_0BBB5`, `fn_0CDC8` or `fn_0C867` once `DGROUP:A394` points to the
   loaded menu root.  It reads root[6] (the Speed table), writes a new
   pointer table at `E000:0000` (`linear 0xE0000`) and `" Ultra Fast"` /
   `" Uncapped"` strings at `E000:0040` / `E000:0050`, then points root[6]
   at the relocated table.  The table starts with Uncapped at index 0 and
   Ultra Fast at index 1, followed by the original Fast..Pause items 0..3,
   original separator/Relative/Absolute items 4..6, and a null terminator.
   If the root is reloaded/moved, the check compares root[6]
   with the scratch table and re-patches when needed.
2. **Command translation/selection (`fn_0BBB5` hook)**: reads the event far
   pointer from guest stack `SP+4` (offset) / `SP+6` (segment), then event
   byte `+0x0C`.
   - New commands `0x50`/`0x51` are Uncapped/Ultra Fast: write
     `DGROUP:0D23=0`, `DGROUP:0D32=5`/`4`, reset the pacing phase, refresh
     all six Speed marks, and rewrite the event command to `0x54` so the
     dispatcher runs the original separator no-op arm instead of the
     original `0x50` Fast handler.
   - Shifted commands `0x52..0x58` (Fast, Moderate, Slow, Pause, separator,
     Relative, Absolute) are rewritten to original handler commands
     `0x50..0x56`, so the original action blocks run unchanged.
   - The new items are placed first so the fastest speeds are above every
     slower option; original Fast..Pause and separator/date rows move down
     two menu rows (28 px at 640x350).  All scripted/conformance coordinates
     must use the patched rows.
3. **Check-mark sync (`fn_0CDC8` hook)**: speed items are ordered item 0 =
   Uncapped (speed code 5), item 1 = Ultra Fast (speed code 4), items 2..5 =
   original Fast(0)/Moderate(1)/Slow(2)/Pause(3).  The hook refreshes all six
   Speed prefixes from that mapping (`0x10` for the selected mode, `0x20`
   otherwise).  Original code loops commands `0x50..0x53` (Fast..Pause) into
   `fn_0CDC8`; the hook translates that command argument to `0x52..0x55` so
   the original write lands on the shifted row while the Uncapped/Ultra
   Fast rows are kept in sync.  The Relative/Absolute mark calls through
   `fn_0C867` use original commands `0x55`/`0x56`; the `fn_0C867` hook
   translates them to `0x57`/`0x58` so those checks land on the shifted
   Relative/Absolute rows instead of the separator/Relative rows.
4. **Pacing (`fn_1AF13` hook)**: only when `DGROUP:0D32` is `4` (Ultra Fast)
   or `5` (Uncapped), the guest far return address at `[SS:SP]` is sentinel
   `0xFFFF`, and the return `CS` at `[SS:SP+2]` is `SEG_0D85` (main loop
   caller):
   - Read the saved-tick far pointer from `SP+4`/`SP+6`, and current 32-bit
     raw game timer from `1692:0127/0129`.
   - Uncapped (code 5) is always due: `*saved = current`, return `AX=1`, so
     the main loop takes a simulation step every iteration at host speed
     (single-threaded; measured ~99% of one core, sim clock racing at
     compute-bound step rate).  The host idle-throttle sleeps are bypassed
     in this mode (the `fn_1AF13` streak hook is pre-empted here for
     main-loop calls; the INT 16h empty-check streak cap in
     `bios_int16_impl` skips sleeping while `DGROUP:0D32 == 5`).
   - Ultra Fast needs 1.5 raw ticks per simulation step (Fast is 3), so use a
     host phase bit to require 1 tick on alternating steps and 2 ticks on the
     other steps (average 1.5).  On `current - saved >= need`, update
     `*saved = current` and return `AX=1`; otherwise `AX=0`.
   - The lifted body is skipped by returning `1` from `recomp_enter`; because
     that bypasses the generated callee `retf`, the hook pops the caller's
     far return address itself (`SP += 4`).  The caller then cleans the three
     argument words as usual.  If the return `CS` is not `SEG_0D85` (other
     `fn_1AF13` callers), or speed mode is neither 4 nor 5, the normal lifted
   body runs.
   - Ultra Fast doubles only simulation steps; the 18.2 Hz game timer, PIT/sound
     timers, animation cadence, input timing and audio stay at original rates.
     It is distinct from test-only `SIMEARTH_TIME_SCALE`, which scales the
     whole guest timer and would also speed audio/input/animation timing.
     Uncapped likewise only removes the `fn_1AF13` main-loop pacing gate
     (plus the host idle sleeps); the guest timer still advances in wall
     time, so each step's work is simply done back-to-back.

Trace evidence (with `SIMEARTH_TRACE=1`): `[HOST] speed menu:
Uncapped+Ultra Fast added` once when the root is rebuilt, and
`[HOST] speed=uncapped` / `[HOST] speed=ultra-fast` when commands
`0x50`/`0x51` are selected.

## Speed control from the host

`src/recomp/host/guest_speed.h` is behind the pause, slower, faster and turbo
shortcuts ([QOL.md](QOL.md#host-shortcuts)), and is what any other feature must
use to pause the game.  It never writes `0D32` or `0D23`: it submits the Speed
menu command through `guest_command.h` ([GUEST_UI.md](GUEST_UI.md#running-a-menu-command-from-the-host)),
so check marks, title and messages stay right.

- **Pause owners.**  `guest_speed_pause(owner, hold)` holds a pause for the player,
  an open overlay (`pause_while_open`), lost focus (`pause_unfocused`) or a
  minimized window (`pause_minimized`).  The game resumes, at its former speed, when
  nobody holds one.  `ui_window_pause_update()` in `src/main.c` holds the last two.
- **Priority:** a pause by any owner but the player, then turbo, then the player's
  pause, then the running speed.  So turbo works from Pause and returns to it.  A
  pause by any other owner ends turbo.
- **The Speed menu wins.**  What the player picks there replaces the wanted speed and
  ends turbo; releasing the turbo key later changes nothing.
- **Order:** pausing goes ahead of queued commands and calls, resuming behind.
- **Loading** a planet keeps `0D32` and `0D23`, so owners and turbo carry over.
- A shortcut the game cannot take within 1.5 s, because a dialog is open, is dropped
  with a message.  Turbo starts late if its key is still down, and its end is never
  dropped.
- Leaving Pause for Ultra Fast or Uncapped goes through Fast, whose handler clears
  "Game Paused"; the host's own two rows skip it.

Test: `speed_hotkeys` and `auto_pause` in `tools/playtest.py`, and
`tools/host_tests/guest_speed_test.c`.

## Late-simulation guest stack overflow and stack-safe cell scan

Running anywhere long enough to reach roughly five billion simulated years
(most quickly at Uncapped, but the same simulation path is used by Ultra
Fast/Fast) reaches a latent guest recursion limit in the SIM.OVL periodic
terrain/model update:

- `ovl27_2F5D0` calls `ovl27_2FA98`, which clears bit 3 of the runtime word
  grid `3B2D:76E1` over all 128x64 cells, then scans cells whose coarse chunk 5
  byte (`3B2D:6EE1`) high nibble plus the `DGROUP:0AC2` phase entry in the
  256-byte `DGROUP:00AE` table is active, calling recursive `ovl27_2FE6E` for
  each unvisited active cell.
- `ovl27_2FE6E(row, col)` marks the cell's bit 3 in `3B2D:76E1`, follows one
  neighbor direction from the coarse cell's low 3 bits through the 8-word
  delta tables at `DGROUP:01AE`/`01BE` (clamping/wrapping columns and folding
  rows by `+0x40`/`&0x7F`), and recurses when the neighbor's bit 3 is clear and
  the active lookup allows it.  On unwind it merges low-5-bit elevation values
  between the current and neighbor cells in the primary word grid
  `3B2D:06BD` (chunk 1): neighbor low <= 3 is replaced by current low; when
  both are > 3, `neighbor + current - 3 < high_nibble + 16` updates the
  neighbor and clears the current cell's low 5 bits.  A later recursive call in
  the chain can modify an ancestor's cell first, so the post-order reads must
  run at unwind time.
- At late states (~5 billion years) a chain reaches ~120-133 cells; each
  guest frame is ~36-40 bytes and the relocated DGROUP stack has only
  ~4.8 KB (`DS:B652 = 0xD340`, SP top ~`0xE63E`).  `_chkstk` (`fn_24706`) then
  chains to its stack-overflow handler (`fn_24531`), printing
  `run-time error R6000 - stack overflow` and terminating with DOS code 255.
  Uncapped reaches this state in ~40-50 s wall time because it removes the
  main-loop pacing wait; Ultra Fast and the original speeds do not avoid the
  condition, they only take longer to reach the same simulated state.

The fix is host-side in `src/recomp/runtime16.c`: `stack_safe_fe6e_enter()`
intercepts `ovl27_2FE6E` in `recomp_enter()` when the synthetic far return
shape matches (`[SS:SP]=0xFFFF`, `[SS:SP+2]=SEG_2F5D`), reads the two word
arguments, and performs the identical entry traversal and LIFO post-order
elevation updates iteratively using a fixed 8192-frame host array.  It pops
the synthetic far return (`SP += 4`), leaves the caller's argument cleanup and
`SI/DI/BP` intact, and skips the lifted body.  Generated C is unchanged and
guest stack usage stays bounded.  `runtime_report()` also prints
`[STACK] main_ss_min_sp=<hex> limit=<hex> headroom=<bytes>` from main-stack
samples (`SS=5169`, `SP >= 0xC000` so the guest's separate sound/timer/mouse
alternate stacks at `B272`/`95B2`/`92B2` are excluded).

## Verification and pitfalls

- `test_speed_menu` in `tools/runtime_selftest.c` checks the pacing with a fake
  timer: 3 ticks per step for Fast, 1 and 2 in turn for Ultra Fast.
- `tools/playtest.py` `speed_dates` selects each speed and asserts that the title
  shows it and the clock advances.  It does not compare rates, because a busy host
  stretches wall-clock windows.  Enter keys during the Ultra window dismiss event
  notices that would otherwise freeze the clock.
- `tools/playtest.py` `menu_titles` holds the Speed menu open and asserts the
  rendered top-to-bottom option order is Uncapped, Ultra Fast, Fast,
  Moderate, Slow, Pause by matching the six row glyph bitmaps (excluding
  the check-mark prefix), so a regression that places a slower option above
  a faster one fails the playtest; it then selects Uncapped and asserts the
  host engages speed code 5.
- Selecting Ultra from Pause immediately triggers one step (elapsed delta is
  large), then alternates 2/1-tick gaps; switching away to Pause/Fast/Moderate
  uses normal original handlers.  Re-selecting Ultra resets the host phase.
  Selecting Uncapped likewise selection-steps immediately and then steps
  every main-loop iteration.
- Rank/row coordinates (640x350 logical): Uncapped 28, Ultra Fast 42, Fast
  56, Moderate 70, Slow 84, Pause 98, separator 112, Relative Date 126,
  Absolute Date 140.  `conformance.py` uses the original DOSBox menu for its
  reference run (Pause y=70) and the patched recomp menu for its recomp run
  (Pause y=98); do not move the speed rows without updating
  scripted/conformance coordinates and the playtest row-order signatures.
- The event-notice modal (`CREATION OF THE OCEANS`, etc.) can appear during
  faster runs and freeze simulation until dismissed with Enter; speed tests
  must account for it (Enter key script or Messages off) or OCR deltas become
  misleading.
- Do not hardcode baseline heap addresses for the menu resource; follow
  `DGROUP:A394` and far pointers.  Do not rely on `fn_0BBB5` default jump-table
  entries for new actions; add host-side handling or update all relevant
  continuation entries.
- Generated C is regenerated by `tools/lift_simearth.py`; keep feature logic
  in `src/recomp/runtime16.c` (or another tracked host layer), not in
  `src/recomp/gen/`.
