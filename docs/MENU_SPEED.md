# Speed/date menu and `Ultra Fast` internals

Reverse-engineering notes from adding the host-side `Ultra Fast` Speed menu
option (2026-12-19).  This documents the guest's speed/date UI state, timer
delay path, menu resource/dispatch conventions, and the host extension that
implements the extra option without editing generated lifted C or original
game files.

Addresses below are linear where given (segment * 16 + offset); `DGROUP` is
segment `0x5169` (`linear 0x51690`).  Some heap/resource addresses are
examples from one run; always follow the guest far pointers at runtime.

## Speed/date state and timer pacing

| Item | Location | Meaning |
|---|---|---|
| Speed mode word | `DGROUP:0D32` (`0x523C2`) | `0` Fast, `1` Moderate, `2` Slow, `3` Pause; host extension uses `4` Ultra Fast |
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

  With Speed at menu index 6, original commands are:

  | Command | Speed item | Row y (640x350) |
  |---|---|---|
  | `0x50` | Fast | 28 |
  | `0x51` | Moderate | 42 |
  | `0x52` | Slow | 56 |
  | `0x53` | Pause | 70 |
  | `0x54` | `--` separator | 84 |
  | `0x55` | Relative Date | 98 |
  | `0x56` | Absolute Date | 112 |

- `fn_0BBB5` (`0BA9:0125`, linear `0xBBB5`) is the mouse/menu command
  dispatcher called by `fn_04CA4`.  Its event pointer is a far pointer stack
  arg; the command byte is at `+0x0C`.  Commands `<= 0x61` use the jump table
  at `0BA9:0152` (linear `0xBBE2`); entries are segment offsets into `0BA9`
  that map to generated `switch` cases.  Unassigned entries commonly point to
  offset `0x0216` (`fn_0BCA6` continuation); for a `CX` below `0x63` that path
  is a no-op through the shared epilogue.
- Speed action blocks (`0x50..0x53`): set `SI` to `0..3`, set `DGROUP:0D23`
  to `1` only for mode 3 (Pause) else `0`, play sound id `0x1B57` via
  `fn_05809` when toggling into/out of Pause, write `DGROUP:0D32 = SI`, then
  refresh menu marks via `fn_0BA90`.
- Relative/Absolute handlers set `DGROUP:1B54` to `1` (relative) or `0`
  (absolute), then refresh marks via `fn_0BA90`.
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
   `fn_0BA90`, `fn_0BBB5` or `fn_0CDC8` once `DGROUP:A394` points to the
   loaded menu root.  It reads root[6] (the Speed table), writes a new
   pointer table at `E000:0000` (`linear 0xE0000`) and a `" Ultra Fast"` string
   at `E000:0024`, then points root[6] at the relocated table.  The table
   keeps original items 0..3 (Fast..Pause), inserts Ultra Fast at index 4,
   then original separator/Relative/Absolute, and a null terminator.  If the
   root is reloaded/moved, the check compares root[6] with the scratch table
   and re-patches when needed.
2. **Command translation/selection (`fn_0BBB5` hook)**: reads the event far
   pointer from guest stack `SP+4` (offset) / `SP+6` (segment), then event
   byte `+0x0C`.
   - Original commands `0x50..0x53` remain Fast..Pause and are untouched.
   - New command `0x54` is Ultra Fast: writes `DGROUP:0D23=0`,
     `DGROUP:0D32=4`, resets the pacing phase and refreshes all five Speed
     marks.  `fn_0BBB5`'s default handler for `0x54` is a no-op.
   - The separator/date rows shifted by one: commands `0x55`, `0x56`, `0x57`
     are rewritten to `0x54`, `0x55`, `0x56` so the original no-op,
     Relative and Absolute handlers run unchanged.
   - The new item is placed after Pause specifically so original rows
     (especially Pause at y=70 used by existing playtests/conformance) keep
     their coordinates and command ids.
3. **Check-mark sync (`fn_0CDC8` hook)**: when called for commands
   `0x50..0x53`, refresh the five Speed item prefixes: item index equals
   speed code (0..4), prefix `0x10` for the selected mode and `0x20` otherwise.
   The original loop still writes its own item for modes 0..3; updating all
   five keeps the new index-4 item correct for mode 4 and leaves existing
   items consistent.
4. **Pacing (`fn_1AF13` hook)**: only when `DGROUP:0D32 == 4`, the guest far
   return address at `[SS:SP]` is sentinel `0xFFFF`, and the return `CS` at
   `[SS:SP+2]` is `SEG_0D85` (main loop caller):
   - Read the saved-tick far pointer from `SP+4`/`SP+6`, and current 32-bit
     raw game timer from `1692:0127/0129`.
   - Ultra Fast needs 1.5 raw ticks per simulation step (Fast is 3), so use a
     host phase bit to require 1 tick on alternating steps and 2 ticks on the
     other steps (average 1.5).  On `current - saved >= need`, update
     `*saved = current` and return `AX=1`; otherwise `AX=0`.
   - The lifted body is skipped by returning `1` from `recomp_enter`; because
     that bypasses the generated callee `retf`, the hook pops the caller's
     far return address itself (`SP += 4`).  The caller then cleans the three
     argument words as usual.  If the return `CS` is not `SEG_0D85` (other
     `fn_1AF13` callers), or speed mode is not 4, the normal lifted body runs.
   - This doubles only simulation steps; the 18.2 Hz game timer, PIT/sound
     timers, animation cadence, input timing and audio stay at original rates.
     It is distinct from test-only `SIMEARTH_TIME_SCALE`, which scales the
     whole guest timer and would also speed audio/input/animation timing.

Trace evidence (with `SIMEARTH_TRACE=1`): `[HOST] speed menu: Ultra Fast added`
once when the root is rebuilt, and `[HOST] speed=ultra-fast` when command
`0x54` is selected.

## Verification and pitfalls

- `tools/playtest.py` `speed_dates` selects Ultra Fast (row y=84) and asserts
  its 1.3 s title-clock OCR delta is about twice Fast's delta (tolerance
  1.7x-2.4x; observed 105-120M vs 60M years).  Enter keys during the Ultra
  window dismiss random event-notice modals that would otherwise freeze the
  clock measurement.
- Selecting Ultra from Pause immediately triggers one step (elapsed delta is
  large), then alternates 2/1-tick gaps; switching away to Pause/Fast/Moderate
  uses normal original handlers.  Re-selecting Ultra resets the host phase.
- Rank/row coordinates: Fast 28, Moderate 42, Slow 56, Pause 70, Ultra Fast
  84, separator 98, Relative 112, Absolute 126 (640x350 logical).  `conformance.py`
  uses Speed->Pause y=70 and is unaffected; do not move Fast..Pause without
  updating the scripted/conformance coordinates and docs.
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
