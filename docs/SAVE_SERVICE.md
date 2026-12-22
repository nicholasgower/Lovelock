# Saving and loading without dialogs

Design for `src/recomp/host/save_service.h` (issue #31): quick slots, and later
autosaves (#30), resume (#32), the save manager (#34) and opening files (#37).

**Status: design only.** The interface is proposed and nothing implements it yet.
A throwaway prototype proved the approach on a Windows SDL2 build, headless, in
Display Mode E.  "Seen" below means observed in those runs; everything else was
read from the lifted code.

DGROUP is segment `0x5169`.  File layout is in [SAVE_FORMAT.md](SAVE_FORMAT.md);
menus and events are in [GUEST_UI.md](GUEST_UI.md).

## 1. Approach

When the main loop is idle, the host calls the game's own Save or Load routine
directly and waits for it to return.  During that call only, it supplies the
filename and answers the prompts.

| | Call | Arguments | Result |
|---|---|---|---|
| Save | `fn_2ABC2` (`29D9:0E32`), thunk to `ovl24_2E747` | 0 = Save As | AX=1 saved, 0 not |
| Load | `fn_2ABCC` (`29D9:0E3C`), thunk to `ovl24_2E550` | 0, 0 | AX=1 loaded, 0 not |
| After a load | `fn_094B3` (`0862:0E93`) | none | redraws, as the menu does |

The alternative was to post menu commands through `guest_command.h`.  A direct
call is better here: the result comes back in AX, and the host knows exactly
which prompts belong to it.  A posted command reports only that it ran.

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
| File picker | `ovl24_2E937(buffer, mode)`; mode 1 save, 0 load | both | write the alias, AX=1 |
| Overwrite? | `fn_1AB70(SS:text, 0)`, text from `DS:6F16` | save, if the file opens | 0 = yes; not reached with an alias |
| Saved correctly | `fn_1A821(SS:text)`, text from `DS:6F54` | save | skip |
| Open, create or write error | `fn_1A80D(DS:text)`, C library message | both | skip, record |
| Unsaved changes | `fn_1AB70(DS:6B10, 1)`: 0 save, 1 discard, 2 cancel | load, if `138E` is set | 1, or let it show |
| Read error, game not loaded | `fn_1A80D(DS:6B3C)` | load | skip, record |
| Copy protection | `fn_1676C`, only while `DS:7C0C` is 0 | load, New Planet | see section 6 |

If the unsaved-changes question is shown and the player picks Yes, `ovl24_2E550`
calls `ovl24_2E747(0)`.  That is the player's save: all its prompts must appear.
Seen: cancelling that save brings the question back.

## 3. When it is safe

Start only at the entry of `fn_04CA4` when all of these hold:

- the return segment is `0D85`, the main loop `fn_0D850`.  `fn_04C51` (return
  segment `048D`) also calls it, in the middle of a simulation step;
- `DGROUP:10D4` and `DGROUP:1396` are 0, no event is queued, no menu is open;
- DS is DGROUP, and no interrupt handler or host poll is running;
- to save, a planet is running (`DGROUP:0ABE` is 1 to 6).

This is the condition `host_command_point` uses in #28, plus the DS check.

Menus, dialogs, notices and window drags run nested with `10D4` set, so they
hold a request back.  Seen: a request made during an open File menu, the Save
dialog, and a window drag each waited and ran once that ended.  A mouse button
held over the map does not hold it back, and nothing went wrong.  At Uncapped
speed, waits for a step to finish were under 70 ms.

During the call, set `10D4` to 1 and `1396` to the command number, as the game
has them.  Afterwards restore the CPU registers and clear both.  Seen: SP, BP,
SI, DI and DS came back unchanged every time.

## 4. Filename, success and failure

The picker is given a reserved alias that the DOS layer maps to the host path.

- An alias mapped for saving cannot be opened, only created.  The game therefore
  goes straight to create, and never asks about overwriting.  Seen with new and
  existing files; the existing one was backed up first.
- Use two fixed aliases, not the `LVLKSnnn` names the dialogs rotate through 64
  entries: frequent autosaves would push out names the game still remembers.
- The aliases must work when `file_dialog_enabled()` is 0, and the service must
  see `fn` entries before `file_dialog_guest_enter`.
- The picker result also lands in the remembered path, `4B2D:5D84`.  Save and
  restore it, or replace it as `SAVE_ADOPT_PATH` describes.

Success is AX=1.  AX=0 is failure, or a cancel by the player if the
unsaved-changes question was shown and returned 2.  The game's error text is not
good enough for players: a read-only file reports "No such file or directory".
The host should name the cause itself, from its own checks and `save_txn`.

Seen:

| Case | Result |
|---|---|
| Read-only file, missing folder | AX=0 in under 1 ms, unsaved flag kept, game continues |
| Disk full part-way (`SIMEARTH_SAVE_FAULT=short:20000`) | AX=0, old file intact, unsaved flag kept |
| Load a missing file | AX=0, planet untouched |
| Load a truncated file | AX=0, **the current planet is gone**: "No Game in Progress" |
| Load a full-size file with scene selector 99 | AX=1, then **the game exits**: "Bad timescale in DoGAIASim" |

The last two are why the host must check a file before the game sees it:
`pla_file_check()`, plus chunk 23 in 1 to 6.  `pla_file_check()` alone accepts
the selector-99 file.  To close the gap between check and use, open the file
once with writing denied and give that handle to the DOS layer.  A disk error
part-way through can still lose the planet; `planet_lost` reports it.

## 5. What a load changes

| State | After a load |
|---|---|
| Speed `0D32`, pause `0D23` | unchanged; seen at all five speeds and while paused |
| Planet | every saved chunk restored exactly, except chunk 92 |
| Chunk 92, last digit of the date | can change, so the title reads ".3 Years"; the game's own Load does the same |
| Simulation random state `0AB4` | restored exactly |
| Unsaved flag `138E` | **not cleared**; the service should clear it |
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
or Load still asks.

## 7. Timing and autosave

Measured inside the call, on one Windows machine with an SSD.

| | Typical | Slowest seen |
|---|---|---|
| Save (50 runs) | 14 ms; one in ten took 50 ms or more | 62 ms |
| Load, before the redraw | 170 ms | 233 ms |
| Load, including the redraw | about 400 ms | about 440 ms |

Most saves fit in one 60 Hz frame; the slowest took about four.  Screenshots
before and after a save were identical, so autosave can work this way.  The cost
is in the file, not the game: flush, check, backup and rename.  A slow or network
disk will be worse, and `save_txn` can retry a blocked rename for about half a
second.  If that matters, let the game write to memory and publish on a thread;
the interface would not change.

An autosave should pass `SAVE_KEEP_DIRTY | SAVE_NO_BACKUP`.

## 8. What this needs from `guest_command.h`

Read at commit `8820bfe` of #28.  Posting menu commands is not needed, but the
service must share its safe point and its order:

1. **Run a host function at the safe point**, queued with the menu commands:
   `guest_command_submit_call(fn, user, flags, max_wait_ms)`.  Without it there
   are two queues, and "pause, then save" can run in the wrong order.
2. **The idle test as a function.**  It is written inline in the static
   `host_command_point` and runs only while a command is queued.
3. **A result.**  `FINISHED` does not say whether a call worked.  The service can
   keep its own result, so this is optional.

## 9. Risks and open questions

Risks:

- **Autosave on quit (#30).**  Quit is itself a File command, so `1396` is 7 and
  the safe test fails.  It needs its own hook before `fn_0C629`.
- **File names.**  Windows paths go through the ANSI code page.  Names outside
  it cannot be opened; this matters most for #37.
- **Skipping the backup** needs a change where `runtime16.c` starts a save: the
  backup callback is always passed today.
- **Not tried:** other display modes, Win32 GDI, Linux, macOS, Wii U, a real
  audio device, the host's native file dialogs, and saves while a tutorial or
  Help window is open.

To decide:

1. Copy protection on a load from the title screen: skip it for host loads
   (recommended; the host already answers the question) or show it?
2. Quick-load with unsaved changes: show the game's question (recommended) or
   refuse with a message?  Since `138E` ignores plain running time, should
   quick-load also warn when only time has passed?
3. The plan lists the unsaved flag as read-only.  Autosave has to put it back
   after a save, and a load should clear it.  Is that acceptable?
4. After a quick-load, should File > Save Planet ask for a name (recommended),
   or save to the slot?
