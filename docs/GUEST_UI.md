# Guest UI: windows, objects, menus and events

How SimEarth's own UI library works, for features that hook, read or drive it.
For recipes see [ADDING_FEATURES.md](ADDING_FEATURES.md); for the Speed menu and
pacing see [MENU_SPEED.md](MENU_SPEED.md).

**Evidence.** Structures and behavior were read from the lifted instructions of
the functions named below.  The window table, stack, object types and menu
commands were then checked against a full memory dump of a running planet
(Display Mode E, 640x350).  Anything not confirmed is listed under
[Unknowns](#8-unknowns).

DGROUP is segment `0x5169`.  All functions here are far, take word arguments
pushed right to left, and leave them for the caller to pop.

## 1. Overview

```
INT 33h callback / hotkeys / menu code
        | fn_16D23, fn_16CC7 (post)
        v
event queue (DGROUP:A31E..A32C)
        | fn_1E2E9 -> fn_1DBB2 (raise, close, move, resize, scrollbars, buttons)
        v
current event 4B2D:0C47
        | fn_1E40D (take)
        v
fn_04CA4 -- by high byte of target --> window handler, fn_0BBB5 or fn_0CF97
```

A handler only sees clicks that the library did not use itself.  Raising a
window, dragging it, scrolling and toggling a button are done before
`fn_04CA4` takes the event.

## 2. Windows

There are 35 windows with fixed IDs `0..34`.  All of them are loaded at startup
and stay in memory; opening one only sets a flag and puts it on the stack.

**Window table:** `4B2D:0800`, stride `0x1D`.  Code reads the segment from
`DGROUP:C88A`.

| Offset | Size | Meaning |
|---|---|---|
| `+00` | far ptr | Object block ([section 3](#3-objects)) |
| `+04` | byte | `0x01` open, `0x02` zoomed |
| `+05` | 4 words | Rectangle: left, top, right, bottom (right/bottom exclusive) |
| `+0D` | 2 words | Position arguments saved by `fn_1B82E` |
| `+11` | far ptr | Draw callback `(window)`, called after the objects are drawn; may be null |
| `+15` | 8 bytes | Zero in the dump |

The rectangle is only valid while the window is open.

**Window stack:** words at `DGROUP:992C`, topmost first, ended by `0x8000`.  Some
code reads the segment from `DGROUP:C8A0`, so tests with fake memory must set it.
Entries after the terminator are stale.

| Function | Arguments | Effect |
|---|---|---|
| `fn_1B82E` | `window, a, b` | Open: lay out, put on top, draw.  If already open, bring to front |
| `fn_1B9B4` | `window` | Close and redraw what was underneath |
| `fn_1BC1F` | `window` | Bring to front (opens it if closed) |
| `fn_1BDA0` | `window` | Send to back (opens it if closed) |
| `fn_1B6EE` | `window` | Draw objects, then the draw callback, inside the current clip region |
| `fn_1BB4C` | `window` | Safe redraw of one open window: sets the clip region, then calls `fn_1B6EE` |

These accept the ID in either the low byte (`26`) or the high byte (`0x1A00`),
because a value with a nonzero high byte is shifted down first.  Many callers
push only the window, so treat `a` and `b` as undefined unless the layout uses
them.

### Window IDs

| ID | Window | Opened by |
|---|---|---|
| 0 | Edit | menu `10`, `fn_056D5` |
| 1 | Map | menu `11`, `fn_08F69` |
| 9 | Globe | menu `12`, `fn_09043` |
| 13 | Model control panels (all four models) | menu `20`..`23`, `fn_154B5` |
| 14 | Air Sample (Atmospheric Composition Graph) | menu `30`, `fn_10D3C` |
| 15 | Biome Ratio Graph | menu `31`, `fn_10D6C` |
| 16 | Life Class Ratio Graph | menu `32`, `fn_10D9C` |
| 17 | Technology Ratio Graph | menu `33`, `fn_10DCC` |
| 19 | History | menu `14`, `fn_0DAE7` |
| 20 | Tutorial | menu `16`, `fn_13B40` |
| 21 | Report | menu `15`, `fn_12396` |
| 22 | Menu color picker | not found |
| 23 / 24 | Load Planet / Save Planet | `ovl24_2E937` |
| 25 | Save Changes prompt | `fn_0C629` |
| 26 | Help | `fn_13C52`, `fn_13D5C` |
| 28 | Gaia | menu `13`, `fn_15D64` |
| 29 | Second Gaia layout | not found |
| 30 | Copy-protection question | `fn_1676C` |
| 31 | Popup owned by the Map window (closed on the next Map click) | `fn_0B4BC` |
| 32 / 33 | Planet Snapshot / snapshot progress | `ovl25_2E550` / `ovl25_2E70C` |

Not identified individually: 2, 3, 4 and 27 (small palettes opened from segment
`054B`), 5, 8, 10, 11 and 12 (dialogs in segment `1199`), 7 (opened by startup
helper `fn_03AAA`), 18 (`fn_077AE`), 6 and 34 (no opener found).

## 3. Objects

A window's object block starts with a word count and then one word offset per
object, relative to the start of the block.  `fn_1B268(window, object)` returns
the record's far pointer in `DX:AX`.

Object 0 is the window frame.  An object **handle** is
`(window << 8) | object`, and the same word appears as an event's target.

| Offset | Size | Meaning |
|---|---|---|
| `+02` | word | Flags (below) |
| `+04` | 4 words | Rectangle in screen coordinates, set when the window is laid out |
| `+14` | 4 words | Layout offsets for the four edges |
| `+1C` | 4 bytes | What each edge is relative to: `0x64` means absolute, otherwise an object or window edge |
| `+20` | byte | Color style, an index into 6-byte records |
| `+21` | byte | Type (below) |
| `+22` | byte | Radio group |
| `+24` | varies | Type-specific data |

To move an object permanently, change the layout fields.  The rectangle is
recomputed from them whenever the window is laid out.

**Types**

| Type | Drawn as | Type data |
|---|---|---|
| 0 | Filled box with a border; used for frames | `+24` border thickness |
| 1 | Filled rectangle | |
| 2 | Picture | `+26` resource number |
| 3 | Box with cut corners; used for buttons | |
| 4 | Nothing; clickable area or space for custom drawing | |
| 5 | Text | `+24` string stored inline |
| 6 | Horizontal scrollbar (no window in this release uses one) | as type 7 |
| 7 | Vertical scrollbar | `+24` current line, `+26` handle of the linked text pane |
| 8 | Scrolling text pane | `+24` far pointer to a text pointer, `+28` offset of the first visible line |

**Flags**

| Bit | Applies to | Meaning |
|---|---|---|
| `0x0001` | any | Clickable |
| `0x0002` | any | Drawn |
| `0x0010` | frame | Has a close box |
| `0x0020` | frame | Can be resized |
| `0x0040` | frame | Has a zoom box |
| `0x0080` | frame | Can be dragged by the title bar |
| `0x0100` | frame | Modal: other windows cannot be raised or sent back |
| `0x0200` | frame | Closes when the user clicks outside it |
| `0x0400` | button | Selected (drawn inverted) |
| `0x0800` | button | Toggles on click |
| `0x1000` | button | Selecting it clears others with the same `+22` group |

`fn_1CBBF(object_ptr)` draws one object.

## 4. Scrolling text

For how text is drawn and measured, see [GUEST_TEXT.md](GUEST_TEXT.md).

Pane text is a run of NUL-terminated lines ended by an empty line.  Line height
is the byte at `DGROUP:7FD4` (14 in Mode E).

| Function | Arguments | Effect |
|---|---|---|
| `fn_1ED68` | `scrollbar, line, redraw` | Set the scrollbar and its linked pane.  Clamps `line` to the maximum |
| `fn_1E6E3` | `pane, line, redraw` | Set the first visible line and update linked scrollbars.  Does **not** clamp |
| `fn_1E56D` | `pane` | Return the first visible line |
| `fn_1EA87` | `pane` | Return the last valid first line, or `0xFFFF` if everything fits |
| `fn_1E460` | `pane, text_ptr, line` | Replace the text, then scroll to `line` |

Use `fn_1ED68` to scroll.  A line of `0xFFFF` in a scrollbar means that it cannot
scroll, so do not write it by accident.

Five windows have a scrollbar and text pane: 11, 20 (Tutorial), 23 (Load), 24
(Save) and 26 (Help).  Walk the objects to find them: look for type 7, then follow
`+26` to a type 8.  Window 11 (the event picture box, `fn_11FA4`) cannot scroll:
its scrollbar is neither drawn nor clickable and links to no pane.

Scroll a pane only while no window in front overlaps the visible part of the pane
or its scrollbar.  `fn_1E6E3`
moves the text by copying screen pixels without clipping, so it paints over
whatever covers the pane.  The guest never does this itself, because a click
raises the window first.

### Mouse wheel and map zoom

The game has no wheel support.  `src/recomp/host/guest_wheel.c` adds it, and is
called when the guest polls INT 16h.  The Load and Save dialog loop polls it too,
through `fn_1A28C`.  In normal play the host's native file dialog replaces windows
23 and 24, so they appear only with `SIMEARTH_FILE_DIALOGS=guest`, as a fallback,
or in headless runs ([QOL.md](QOL.md)).

The Edit map has two scales, held in `DGROUP:0D21`: 0 draws one map cell per tile,
1 covers two cells per tile in each direction, so it shows about four times the
area.  The only control for it is Options -> Compress Edit Screen, command `42`.
`fn_0BBB5` toggles the flag, aligns the view to an even column, sets the check mark
and calls `fn_05AFD`, which keeps the view inside the map and moves the view box on
the Map window.  `fn_04CA4` then redraws the Edit map if it is in front or Update
Background (`DGROUP:0D1E`) is on.  The zoom box in the Edit title bar only resizes
the window.

| Window | Wheel | Driven through |
|---|---|---|
| 26 Help, or a window titled "Help" | Scrolls 3 lines, if the text and scrollbar are uncovered | `fn_1ED68` |
| 20 Tutorial, 23 Load, 24 Save | Scrolls 3 lines, if the text and scrollbar are uncovered | `fn_1ED68` |
| 0 Edit, over the map (object `17`) | Up zooms in, down zooms out, if in front or Update Background is on | event `FD42` through `fn_16CC7` |
| 1 Map | Nothing: it always shows the whole 128x64 planet at one size | |
| 9 Globe | Nothing: one size only.  Dragging turns it, and a double-click on it opens Edit | |
| 11, and all others | Nothing: no working scrollbar and no zoom command | |

Because command `42` is a toggle, the ones still waiting in the event queue are
counted, and another is posted only if the scale would then still be wrong.  Nothing
is posted while any other event waits.  Except for Help, the wheel is ignored while
another window is modal.  No mouse button is ever simulated, so none can stick.

It is ignored everywhere while a menu is open, because closing the menu puts back
the pixels it covered.  The guest's message boxes (`fn_1A836`, `fn_1AB70`) do the
same, but are not windows and leave no state to check: a notch over a text window
behind one still scrolls it, and the part the box covered is then out of date until
the next redraw.

The wheel is also ignored while a button is held or a window is being moved or
resized.  That loop, `fn_1D564`, can run with no button held: after a quick click it
waits for the next one, and the keyboard can start it too.  It saves the clip state
on entry, so `DGROUP:9978`, the number of saved clip states, is nonzero until it
ends.  It is 0 in the main loop, dialogs and menus.

Window 30 counts as modal although its frame lacks the `0x0100` flag.  It is the
copy-protection question, also used by `fn_0756B`, and its text entry loop
`ovl28_2F64A` ends on any waiting event, so a posted command would submit the
answer.  Of the other windows without that flag, 31 runs in the main loop, 33 (the
snapshot progress box) never polls for input, and no code that opens 22 was found.

### The software pointer

The game draws its pointer into its own frame.  DGROUP (`5169`) holds:

| Offset | Size | Meaning |
|---|---|---|
| `CF62`, `CF64` | words | x and y of the top-left pixel, which is also the hot spot |
| `8571` | signed byte | above 0 while shown; the game hides it for a moment whenever it draws |
| `8FA0`, `8FA4` | far pointers | mask and image drawn last, chosen by `fn_17693` |
| `8FAF` | word | nonzero when the object under the pointer draws its own |

`fn_16BF7` sets the normal shape (`8F98`, `8F9C`); `fn_17693` replaces it inside some
regions.  Mask and image both start with width and height as words.  The mask has one
bit per pixel, 1 where the screen shows through.  In the 16-colour modes the image holds each
row four times, plane 3 first.  Decoded this way, it matched the pixels drawn on the
title, a new planet and its map.  The shapes of other modes have not been decoded.  `guest_cursor_read()` in
`src/recomp/host/pointer_aid.c` reads all this without writing.

## 5. Events

An event is 18 bytes.  The library keeps the current one at `4B2D:0C47`.

| Offset | Meaning |
|---|---|
| `+02` | BIOS shift state (`40:17`); bits 0 and 1 are the Shift keys |
| `+04` | BIOS tick count, low word |
| `+06` | Mouse buttons held |
| `+07` | What happened: `0x02` left press, `0x04` left release, `0x08` right press, `0x10` right release, plus `0x20` / `0x40` for a left / right double-click |
| `+08`, `+0A` | Pointer x, y |
| `+0C` | Target word |
| `+0E` | Extra word |

**Target word**

| High byte | Meaning | Handled by |
|---|---|---|
| window ID | Object in that window (low byte) | library, then the window handler |
| `F0` | Keyboard window command: `81` move, `82` send to back, `83` close, `84` resize, `85` zoom, `86`/`87` step through objects | `fn_1DBB2` |
| `FD` | Menu command (low byte) | `fn_0BBB5` |
| `FE` | Menu title (low byte is the title index) | `fn_0CF97` |
| `FF` | Outside the active window | `fn_1DBB2` |

**Window handlers in `fn_04CA4`**

| Window | Handler |
|---|---|
| 0 Edit | `fn_063DF` |
| 1 Map, 9 Globe, 31 Map popup | `fn_0B4BC` |
| 13 Model control panels | `fn_15BD8` |
| 19 History | `fn_0DED0` |
| 28 Gaia | `fn_164FF`, `fn_16584`, `fn_15D98` |

Shift-click and right-click skip these handlers and go to `fn_13D99` with the
target word.  Modal dialogs run their own event loops.

`fn_04CA4` is guarded by `DGROUP:10D4`, so a nested call returns at once.

**Functions**

| Function | Purpose |
|---|---|
| `fn_1E2E9()` | Process queued events.  Returns nonzero if one is waiting |
| `fn_1E40D(event_ptr)` | Copy the waiting event out.  Returns 0 if there is none |
| `fn_16CC7(target, extra, mask, x, y)` | Post an event |

### Double-clicks

`fn_1E2E9` marks a press as a double-click when the press before it had the same
target and button and lies fewer than 6 ticks (0.33 s) back.  The limit is the byte
`5169:A402`; `5169:A428` holds the target of the last press.

| Target | Double-click |
|---|---|
| `0105`, `010B` to `0110`, `0115`, and `1F02`, `1F08` to `1F0D` in the popup | Map icon: opens the window that belongs to it, such as Gaia or a graph |
| `0903` | Globe: opens Edit |
| `1716`, `1816` | File list: loads the planet, or asks to overwrite it |

`fn_0AE1A` and `fn_0AF46` also test for one on the map itself (`0103`), but two quick
clicks there did nothing while paused.  The Globe empties the event queue after each
click, so a second press must come after that, not right behind the first release.

### Running a menu command from the host

Use `guest_command_submit()` in `src/recomp/host/guest_command.h`.  It posts
`0xFD00 | command` through `fn_16CC7` with the other arguments 0, as the menu code
does, and translates Speed commands to the host's shifted numbering
([MENU_SPEED.md](MENU_SPEED.md)).  The returned ticket tells whether the command is
pending, delivered, finished or rejected, and why.

`guest_command_submit_call()` queues a host function in the same line, for calling
guest routines directly.  `10D4` is 1 while it runs.  The header lists what such a
function may rely on.

With `GUEST_CMD_NEEDS_PLANET`, an item is dropped with `GUEST_CMD_OTHER_PLANET` when a
planet is loaded or started after it was submitted.  `host_command_planet()` in
`runtime16.c` detects both.

One item starts per pass of the main loop, at the entry of `fn_04CA4`, when:

- the caller is the main loop (return segment `0D85`) and DS is DGROUP.
  `fn_04C51` (`048D`) also calls `fn_04CA4`, in the middle of a simulation step;
- `10D4` is 0: menus, dialogs, notices and window drags run nested with it set;
- no event is queued (`A320`) or taken but unread (`A424`), no menu is open
  (`A3DA`), and no File command is due (byte `1396` in the segment at `C472`);
- no interrupt handler, input poll or queued call is active.

`guest_ui_idle()` in `guest_state.h` tests the second and third points alone.

A posted event is therefore first in the queue, and no dialog can take it.  File
commands `01`, `02`, `03` and `07` only set `1396`; their dialog runs on the next
pass, and the ticket is FINISHED after it has closed.

**Keys.**  `fn_0526F` takes a key through `fn_1A304`, which returns the character, or
`0x0800 | scan code` for a key without one.  It looks that up in the pairs of words at
`DGROUP:1052` (`menu_key_table`) and posts the target beside it:

| Keys | Target |
|---|---|
| Alt+F, W, M, G, O, S, D; F2 to F8 | `FE00`..`FE06`, the menu titles |
| `0` `1` `2` `3` | `FD53`..`FD50`: Pause, Slow, Moderate, Fast |
| Ctrl+N, S, L, X | `FD00` New, `FD02` Save, `FD01` Load, `FD07` Quit |
| Ctrl+E, M, O, G, H, R, T | `FD10`..`FD16`, the Windows menu |
| Ctrl+U, Ctrl+D | `FD41` Update Background, `FD61` play DataSound |

The interrupt handler has its own table, `hotkey_lookup_table`
([IRQ.md](IRQ.md)).  A host shortcut must avoid both.

## 6. Menus

`DGROUP:A394` is a far pointer to the menu root: an array of far pointers.  Entry
0 is the list of titles.  Entries 1 to 7 are the item lists, each ended by a null
pointer.  Byte 0 of an item is its check mark (`0x10` on, `0x20` off), and an
item whose second character is `-` is a separator.

`DGROUP:A3DA` is the open title index, or `0xFFFF`.  `fn_0CF97` handles a click
on a title, and `fn_0D0F3` draws the list and tracks it until release.

Command = `((menu_index - 1) << 4) | item_index`:

| Menu | Commands (hex) |
|---|---|
| File | `00` New Planet, `01` Load Planet, `02` Save Planet, `03` Save As, `05` Snapshot, `07` Quit |
| Windows | `10` Edit, `11` Map, `12` Globe, `13` Gaia, `14` History, `15` Report, `16` Tutorial, `17` Glossary |
| Models | `20` Geosphere, `21` Atmosphere, `22` Biosphere, `23` Civilization |
| Graphs | `30` Air Sample, `31` Biomes, `32` Life-Forms, `33` Technology |
| Options | `40` Goto Events, `41` Update Background, `42` Compress Edit Screen, `43` Music, `44` Sound Effects, `45` Messages, `46` Autoscroll, `48` Save Options & Windows |
| Speed | `50`..`56` in the original; see [MENU_SPEED.md](MENU_SPEED.md) |
| DataSound | `60` toggle, `61` play, `63`..`69` data source |

The numbers above are what `fn_0BBB5` handles.  An unassigned command does
nothing.

Save Planet (`02`) and Save As (`03`) both end in `ovl24_2E747`, with a flag of 1
and 0.  Neither saves silently: Save Planet still asks before overwriting, and
both finish with a "Saved correctly" message.  With native dialogs on,
`fd_handle_writer_entry()` clears the remembered path so the host dialog always
opens.  A save without dialogs would have to change that and answer both prompts.

## 7. Reading this from host code

- Read segments from DGROUP and follow far pointers.  Menu and object blocks are
  on the guest heap.
- Check that a window is on the stack before using its rectangle.
- Hit-test from the top of the stack down and stop at the first window that
  contains the point.  Object 0's `0x0100` flag tells you if it is modal.
- Compare IDs, not titles, where the ID is known.
- Set `DS` to DGROUP before calling any of these functions
  ([ADDING_FEATURES.md](ADDING_FEATURES.md#46-calling-a-guest-function)).

To check your own assumptions, dump memory from a clean exit and decode the table
at linear `0x4BAD0` in `work/mem.bin`
([ADDING_FEATURES.md](ADDING_FEATURES.md#3-find-the-guest-function-and-state)).

## 8. Unknowns

- The windows listed as unidentified in section 2, and who opens 22 and 29.
- Object word `+00`, bytes `+0C`..`+13` and `+23`, and flag bits `0x0004`,
  `0x0008`, `0x2000`, `0x4000` and `0x8000`.  Bit `0x0004` selects a second
  pointer-zone list (`fn_0CA64` instead of `fn_0CA00`).
- Window bytes `+15`..`+1C`.
- Whether every display mode uses the same window IDs.  Only Mode E was dumped.
