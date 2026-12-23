# Saving and loading without dialogs

How `src/recomp/host/save_service.c` and `save_ui.c` work (issue #31).  They
carry the quick slots and autosaves, and are meant for resume (#32), the save
manager (#34) and opening files (#37).  The interfaces are described in the two
headers.

Unless it says otherwise, "seen" means observed in headless runs in Display Mode
E on Windows.  The rest was read from the lifted code.  DGROUP is segment
`0x5169`.  File layout is in [SAVE_FORMAT.md](SAVE_FORMAT.md); menus and events
are in [GUEST_UI.md](GUEST_UI.md).

## 1. Approach

When the main loop is idle, the service calls the game's own Save or Load
routine through `guest_command_submit_call()` and waits for it to return.

| | Call | Arguments | Result |
|---|---|---|---|
| Save | `fn_2ABC2` (`29D9:0E32`), thunk to `ovl24_2E747` | 0 = Save As | AX=1 saved, 0 not |
| Load | `fn_2ABCC` (`29D9:0E3C`), thunk to `ovl24_2E550` | 0, 0 | AX=1 loaded, 0 not |
| After a load | `fn_094B3` (`0862:0E93`) | none | redraws, as the menu does |

During that call only, the service answers the prompts and the C library's file
functions when segment `2E55` calls them:

| Function | Save | Load |
|---|---|---|
| `fn_254DA` open | -1 without the create flag, so the game never asks about overwriting | a fixed handle |
| `fn_2578A` write | collected in memory | |
| `fn_2568C` read | | served from memory |
| `fn_25426` close, `fn_26666` delete | nothing | nothing |

So the game never touches the disk.  A save is written in one step through
`save_txn` when its last byte arrives, before the game clears its unsaved flag.
`save_txn_begin()` refuses the original game folder; the player is told so.
If the old file cannot be backed up, a host save fails and keeps it.  The game's own
Save goes on without a backup, as before.
A load comes from a copy that was read and checked first, so a disk error or a
file that changes meanwhile cannot leave half a planet.  The writer treats only
-1 as a failure.

## 2. The game's own path

1. `fn_0BBB5` stores the File command in `DGROUP:1396`: 1 Load, 2 Save Planet,
   3 Save As, 7 Quit.
2. The next `fn_04CA4` that finds `DGROUP:10D4` zero runs it: 1 calls `fn_2ABCC`
   and then, if AX is nonzero, `fn_094B3`; 2 and 3 call `fn_2ABC2` with 1 and 0;
   7 calls `fn_0C629`.  It then clears `1396`.
3. `ovl24_2E747` picks a path, opens or creates the file, and writes 99 chunks.
   `save_txn` publishes the file on the last write, before the game says "Saved
   correctly".
4. `ovl24_2E550` runs the copy-protection check, asks about unsaved changes,
   picks a path, opens the file, clears the planet and reads the chunks.

### Prompts

All are far calls from segment `2E55`.  Return offsets are the lifted-code
sentinel `FFFF`, so a caller is identified by function, return segment,
arguments, and a host request being active.

| Prompt | Function and arguments | Raised by | Host answer |
|---|---|---|---|
| File picker | `ovl24_2E937(buffer, mode)`; mode 1 save, 0 load | both | a fixed name, AX=1 |
| Overwrite? | `fn_1AB70(SS:text, 0)`, text from `DS:6F16` | save, if the file opens | not reached: the first open fails |
| Saved correctly | `fn_1A821(SS:text)`, text from `DS:6F54` | save | skip |
| Open, create or write error | `fn_1A80D(DS:text)`, C library message | both | skip |
| Unsaved changes | `fn_1AB70(DS:6B10, 1)`: 0 save, 1 discard, 2 cancel | load, if `138E` is set | 1; Lovelock has already asked |
| Read error, game not loaded | `fn_1A80D(DS:6B3C)` | load | skip |
| Copy protection | `fn_1676C`, only while `DS:7C0C` is 0 | load, New Planet | AX=1, see section 6 |

If the unsaved-changes question is shown and the player picks Yes, `ovl24_2E550`
calls `ovl24_2E747(0)`.  That is the player's save: all its prompts must appear.
Seen: cancelling that save brings the question back.

## 3. When it runs

The safe point is `host_command_point` in `runtime16.c`: the entry of `fn_04CA4`
from the main loop (`0D85`), with no event, menu or dialog in progress.  Seen: a
request made during an open menu, the Save dialog, a notice or a window drag
waits until that ends.  Quick slots give up after 1.5 seconds with "Not
available right now".  A load that the player has confirmed waits without a limit,
and says so if a message of the game is in the way.

During the call `10D4` is 1 and `1396` holds the command number, as the game has
them.  Both are put back afterwards, so it does not matter if the queue sets
`10D4` as well.  A request made from inside the call is refused.

## 4. Unsaved progress

`save_service_unsaved()` is true when the game's flag `138E` is set, or when the
planet's age, its step counter `0AC0` or a hash of save chunks 1 to 10 (the maps
and the model parameters) differs from the last baseline.  The date's fraction
and tenths are left out because redrawing advances them.

| Event | Recognised by | Baseline |
|---|---|---|
| Player saves | `fn_1A821` from `2E55` with the "Saved correctly" text | player and any |
| Player loads | `fn_094B3` from `048D` | player and any |
| New Planet | `fn_03D4C` from `0BA9`, or from overlay 23 in `2E55` (Random World and others), taken at the next main-loop `fn_04CA4` | player; nothing is on disk yet |
| Host save or load | the call returned AX=1 | player and any |
| Host save with `SAVE_KEEP_UNSAVED` | the call returned AX=1 | any only |

`fn_03D4C` also runs when a planet enters a new age, from other segments; that is
not a new planet.  "Any" answers `save_service_autosave_due()`.

`save_ui_load()` is the one way to load a file for the player.  It checks the
file, asks if there is unsaved progress (Cancel is the default), and then loads.
A damaged file is reported without asking.  Without a file window,
`save_ui_load_in_game()` asks the same and opens the game's own Load Planet; if
`138E` is set it leaves the question to the game.

Extra bytes after the planet are ignored, as in the game's own Load.  If a sync
program has left a second version beside the file, the note about it appears after
the load ([CLOUD_SAVES.md](CLOUD_SAVES.md)).

After a host load, `138E` is cleared and the remembered file name `4B2D:5D84` is
emptied, so Save Planet asks for a name.  A save restores the name, and with
`SAVE_KEEP_UNSAVED`, or after a failure, also the flag.

A save also belongs to the planet it was asked for.  The service numbers planets,
counting every new planet and every load, and refuses a save when the number has
changed since the request.

Known limits:

- The game's own Load leaves `138E` set after "discard changes".  The next
  quick-load then asks once more than needed.
- After a quick-load, the native Save dialog can still suggest the previous
  planet's name.  It asks before overwriting.
- If the game's reader fails after it has opened the file, the planet is treated
  as lost: `0ABE` is set to 0 even if it looks valid, and the outcome says so.
  The checks make this unlikely; it was only seen in unit tests.

### Leaving

`save_ui_may_leave()` uses the same check when the window is closed or the game is
restarted, and asks Save, Don't save or Cancel.  `main.c` ends the game when
`save_ui_leave_ready()` says so, after the save is on disk.

- `save_service_current_file()` is the file from the player's last save or load
  through the host's file dialog.  A new planet and any load clear it at
  once, before the new planet is ready.  Names typed
  in the game's own picker are not known, so the Save dialog opens for those.
- `save_service_file_change()` compares that file's size and date with those from
  just before it was loaded, or after it was saved.  If they differ, or the file is
  gone, a sync program may have brought a newer planet, so the Save dialog opens and
  its title says why.  A change that keeps both within one second is not noticed.
- Every page closes before the question, because a page would hide why a save failed.
- Quit in the F9 menu asks this question too.  Where Lovelock cannot ask, such as on
  the Wii U, it runs the game's own Quit instead.
- SDL sends a window event before `SDL_QUIT` when the window is closed.  `SDL_QUIT`
  alone is a signal or the system and ends the game at once.  Cmd+Q on macOS also
  looks like that, so it does not ask.
- Windows sends no `WM_CLOSE` when it shuts down.
- Leaving cancels a load that still waits for the game.  A quick-save requested just
  before finishes first; if it fails and nothing else is unsaved, the game stays open
  to show why.  Unsaved progress is checked again before the question.
- Alt+F4 is kept from the game.  Its key table has F4 (`DGROUP:1052`, `083E`) but not
  the BIOS code for Alt+F4 (`6B00`), while the host would send it as F4.
- Restart skips the settings page's own confirmation when this question follows.

## 5. What a load changes

| State | After a load |
|---|---|
| Speed `0D32`, pause `0D23` | unchanged; seen at all five speeds and while paused |
| Planet | every saved chunk restored exactly, except chunk 92 |
| Chunk 92, last digit of the date | can change, so the title reads ".3 Years"; the game's own Load does the same |
| Simulation random state `0AB4` | restored exactly |
| Unsaved flag `138E` | **not cleared** by the game; the service clears it |
| View | Edit and Map reopen if closed, Help closes, others refresh |

**Two loads of one file do not replay the same way.**  Straight after loading,
the saved chunks are identical, but 12 steps later about 3,000 bytes differ.
Working buffers outside the save file were seen to differ and are the likely
cause.  Tests must compare right after a load, not after running on.

`138E` is set only by the map editing tools in overlay 26.  A planet that has
merely been running counts as unchanged, so the game's own Load drops it without
asking.  Quit always asks while a planet is running.

## 6. Loading before any planet was started

`DS:7C0C` becomes nonzero once the copy-protection question is passed, normally
at the first New Planet.  A load straight from the title screen meets it at 0.
Seen: returning AX=1 from `fn_1676C` for a host load works.  The title screen
closed and the planet ran.  `7C0C` stayed 0, so the player's first own New Planet
or Load still asks.  Files opened from outside ([OPEN_FILES.md](OPEN_FILES.md)) set
`SAVE_ASK_PROTECTION`, which leaves the question to the player.

## 7. Timing and autosaves

[Autosaves](AUTOSAVE.md) pass `SAVE_KEEP_UNSAVED | SAVE_NO_BACKUP`.  The game's own Quit
is itself a File command, so no queued request could run before the game ends.
`save_service_on_quit()` therefore reports the entry of `fn_0C629` from `048D`, and
`save_service_save_now()` saves right there.  `fn_0C629` calls `fn_2ABC2` itself when the
player chooses Yes, so the writer may run at this point.

Measured with the prototype, which let the game write the file itself, on one
Windows machine with an SSD.

| | Typical | Slowest seen |
|---|---|---|
| Save (50 runs) | 14 ms; one in ten took 50 ms or more | 62 ms |
| Load, before the redraw | 170 ms | 233 ms |
| Load, including the redraw | about 400 ms | about 440 ms |

Most of a save is flushing, checking, backing up and renaming the file.  A slow
or network disk will be worse, and `save_txn` can retry a blocked rename for
about half a second.  Because the game now writes to memory, publishing could
move to a thread without changing the interface.

## 8. Not covered

- **Wii U** has no `save_txn`, so save requests return 0.
- **Not tried:** other display modes, Linux, macOS, a real audio device, and
  saves while a Tutorial or Help window is open.
