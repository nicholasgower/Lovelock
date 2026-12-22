# Guest text: drawing, fonts, measuring and translation

How SimEarth draws its own text, and what that means for translating it
(issue #76).  For windows and objects see [GUEST_UI.md](GUEST_UI.md); for the
hook API see [ENHANCEMENTS.md](ENHANCEMENTS.md).

**Result.**  Translating guest text through the native text code is feasible for
menus and message boxes.  Labels stored inside window objects need one more hook.
Long Help and Tutorial text needs new line breaks.  The off-by-default
`menu-es` prototype proves the menu case.

**Evidence.**  Functions were read from the lifted instructions in
`src/recomp/gen/`, which `tools/lift_simearth.py` regenerates.  Font, menu and
object values come from a memory dump taken after File -> Quit in Display Mode E
(640x350) with no planet loaded.  The `menu_spanish` playtest checks the menu
path on screen.  No Unicorn trace was needed.  Anything not confirmed is listed
under [Open questions](#7-open-questions).

DGROUP is segment `0x5169`, written `DS:` below.

## 1. Call map

```
menu titles, menu rows ---> fn_17FC8 text_printf_at ---+
                              ^                        |
object text --> fn_1C7F1 -----+                        v
  (fn_1C798 measures it first)                fn_177EC text_draw
message boxes, buttons -------------------------> ^    |
text panes --> fn_1CA28 (cut, pad) -------------> ^    +--> fn_16962 (bitmap)
Edit / Report rows --> fn_1364F, fn_0714B ------> ^    +--> fn_16985 -> fn_169EC
                       fn_169D2 (continue) -----> ^         (display codes 2, 6)
```

Almost all text reaches `fn_177EC`.  `fn_0CCBF` (vertical labels) and two
MAP.OVL functions (`ovl28_2F5D0`, `ovl28_2F64A`) also call the single-character
draw `fn_169EC` directly.

## 2. Entry points

Arguments are words from `[bp+6]`; far pointers take two words.

### Draw

| Function | Arguments | Behavior |
|---|---|---|
| `fn_177EC` | x, y, text | Lowest shared string draw.  Builds a bitmap of at most 79 characters and blits it.  Saves the end position in `DS:7F98`/`7F9A` |
| `fn_16985` | x, y, text | Per-character version for display codes 2 and 6 (`DS:9C65`).  Stops at the right screen edge |
| `fn_169EC` | x, y, character | One glyph through the driver vector `DS:CF94` |
| `fn_169D2` | text | Continues where the last draw ended |
| `fn_17FC8` | x, y, format, ... | Formats into a 200-byte stack buffer, then `fn_177EC` |
| `fn_1C7F1` | x, y, format, ... | `fn_17FC8` plus the small-font prefix (below) |
| `fn_1CA28` | x, y, columns, line, colors | One text-pane line, cut to the pane and padded |
| `fn_1E5EC` | object, first row, rows | Redraws part of a text pane |
| `fn_1364F` | y, picture, label, value | One Report window row |
| `fn_1C730` | two color bytes | Sets text colors through `DS:CF68` |

### Font

| Address | Value in Mode E | Meaning |
|---|---|---|
| `DS:7FCE` | `C100:0000` | Glyph table; glyph address is base + character * stride |
| `DS:7FD2` | 14 | Bytes per glyph |
| `DS:7FD4` | 14 | Line height |
| `DS:7FD6` | 8 | Character width |

- The EGA driver gets the table from `INT 10h AX=1130h` (`ovl00_2BFDC` for 8x14,
  `ovl00_2BFBA` for 8x8).  That is the host's `src/recomp/bios_font.h`, which
  holds all 256 CP437 glyphs.
- Text beginning with `0x7D` (a closing brace) is drawn without that byte in the
  8x8 font.  `DS:CF6C` and `DS:CF70` point to the two functions above.
- Other display modes load a 4-pixel font (width 4) or set a stride of 32 bytes
  from their own resources (`ovl02_2ADA3`, `ovl02_2ADC0`, `ovl03_2AD89`,
  `ovl03_2ADA6`).  Their accented glyphs were not checked.

CP437 covers Spanish except the capitals Á, Í, Ó and Ú.  Languages outside CP437
need glyphs the ROM font does not have.

### Measure and lay out

All fonts are fixed width, so every measurement is `strlen` times a constant.

| Function | Measures | Used for |
|---|---|---|
| `fn_1C798` | Width and height of one line | Centring button and title text in its object |
| `fn_1A606` | Longest line and line count, split at `0x0A` | Sizing message boxes |
| `fn_1A772` | Centred x for a line in a rectangle | Message box text |
| `fn_0CE0D` | All menu titles and the gap between them | Menu bar; results in `DS:CD3C` (lengths) and `DS:CD50` (x) |
| `fn_0D0F3` | Widest row of a list | Drop-down size, rows and hit-testing |
| `fn_0CBE7` | One button label | Button box and its click zone |

### Wrap

**No word-wrapping code was found on these paths.**  Message text contains
explicit `0x0A` breaks.  Pane text is stored as lines that are already broken,
and `fn_1CA28` cuts whatever does not fit.  A translation must supply its own
line breaks.

## 3. Where the strings live

| Kind | Examples | Storage | How to replace |
|---|---|---|---|
| Menu titles and rows | `File`, ` New Planet`, ` Autoscroll` | Resource on the guest heap, reached through pointer tables from `DS:A394` | Change the pointers |
| Message boxes | `%s\nSaved correctly` (`DS:6F54`), `Planet dead of old age. Start a new world.` (`DS:0D97`) | Mostly DGROUP; some are formatted first | Change the text argument of `fn_1A836` / `fn_1AB70` |
| Message box buttons | `Continue` (`DS:9C88`, `DS:9C91`) and the tables at `DS:9CFE` | DGROUP | Change the pointer passed to `fn_0CBE7`, and the key check |
| Object labels | `Cancel`, `Save Changes to`, `Atmospheric Composition Graph` | Inline in the object at `+24`, with no spare room | Change the pointer passed to both `fn_1C798` and `fn_1C7F1` |
| Pane text | Help, Tutorial, file lists | Runs of NUL-terminated lines | Replace the whole text through `fn_1E460` |
| Report labels | `fn_1364F` callers | DGROUP | Change the label argument |
| Text inside pictures | Labels such as `Geosphere` under the map icons | Not in the menu or object text dumped here | Replace the artwork |

`crt_sprintf` (`fn_25F0A`) is not a good hook.  It also builds file names, dates
and format strings, and by then the text has no identity.

### Limits a translation must respect

| Limit | Reason |
|---|---|
| No `%` in menu, object or graph text | It is passed to `fn_17FC8` as the format |
| Drop-down rows * (widest row + 1) at most 500 bytes | Stack buffer in `fn_0D0F3`; it only reports the error after writing |
| Menu titles plus one column between each fit the screen | `fn_0CE0D` uses a gap of 1 to 3 columns and does not clip |
| Message lines at most 79 characters | Unchecked 80-byte stack buffer in `fn_1AA64` |
| Object text fits its rectangle | `fn_1C7F1` does not clip; `Cancel` in window 22 has room for 8 characters |
| Menu rows start with A-Z | The list matches typed letters against the first letter |

## 4. Navigation

- **Menu commands** come from the menu and row position, never from the text
  ([GUEST_UI.md](GUEST_UI.md#6-menus)).
- **Check marks** are written to byte 0 of the row string through the same
  pointers, so a replacement string needs that byte.
- **Click zones** for titles are registered from the measured lengths.
- **Letter keys in an open menu** select the row whose first letter matches.
  With translated rows the keys follow the visible text: Quit is **S** for
  `Salir`, not **Q**.  Arrows, Enter and Escape do not depend on text.
- **Letter keys in a question box** match byte 0 or byte 1 of the button label.
  Byte 0 is not drawn, so a translated button can keep its original key there.

## 5. Approaches compared

| | Replace strings before native layout | Draw translations over the finished screen | Replace the font |
|---|---|---|---|
| Hook | Pointer or argument at a few native functions | `video.present`, using native coordinates | `DS:7FCE` or the host ROM font |
| Layout and click zones | Native, so they always match | Stay sized for English; longer text does not fit | Unchanged |
| Overlapping windows, moving, menus | Handled by the game | Host must repeat clipping and stacking | Handled by the game |
| Mouse cursor | Handled by the game | Drawn text can cover it | Handled by the game |
| Snapshots | Include the translation | Not included | Include it |
| Translates words | Yes | Yes | No, only changes how characters look |
| Main risk | Buffer limits, inline strings, identifying a string safely | Fragile: every redraw path has to be tracked | Changes every use of a character, including player text |

**Recommendation:** replace strings before native layout.  Consider a font change
only to add missing glyphs, together with string replacement.  Do not use a
drawn overlay for guest text.

Hooking `fn_177EC` alone looks attractive because it sees nearly everything, but
it runs after layout.  The text would change while boxes, centring and click
zones kept their English size.  It also sees dates, numbers and planet names,
which must not be translated by accident.

## 6. The `menu-es` prototype

```powershell
.\build\Lovelock.exe --game-dir "<SimEarth dir>" --enhance menu-es
```

It translates 21 labels into Spanish: the seven menu titles and the File and
Options rows.  Everything else stays English.

`fn_0C770` loads the menu and calls `fn_0CE0D` before it lays anything out.  The
prototype hooks that call, writes the Spanish strings to unused memory at
`E000:0100` and changes the 21 pointers.  The game then measures, draws,
click-tests and check-marks the Spanish text with its own code.

- **Off (default):** no hook is registered.  Turning it off takes a restart, like
  other enhancements.
- **All or nothing:** every label must match the expected English text, and the
  font must be an 8-pixel BIOS ROM font.  Otherwise the menu stays English and one
  `[ENH] menu-es kept English (...)` line gives the reason.
- **Saves:** menu strings are not part of a save file, and the English strings in
  guest memory are not modified.
- **Not translated:** the Speed rows, because two of them are added by the host
  ([MENU_SPEED.md](MENU_SPEED.md)), and the rows of the other menus.

**Tests**

- `test_menu_es` in `tools/runtime_selftest.c` uses a fake menu.  It covers off,
  each reason to stay English, check marks, repeated calls and the limits in
  section 3.
- `menu_spanish` in `tools/playtest.py` compares the drawn glyphs with the ROM
  font at the positions the game computed.  It then clicks **Música** and checks
  that its mark clears, opens an untranslated menu, and quits with **S** and Enter.

### Before translating more

1. Move the strings to a catalog file.  Key it by position plus the expected
   English text, as the prototype does.
2. Add message boxes next: hook `fn_1A836` and `fn_1AB70` and replace the text
   argument.  Match formatted messages by their format string at the caller.
3. Then object labels: replace the argument of `fn_1C798` and `fn_1C7F1` together,
   and check each translation against its rectangle.
4. Leave Help and Tutorial for last; they need re-broken text.
5. Have a fluent speaker review the wording.  The prototype's Spanish has not been
   reviewed.

## 7. Open questions

- Accented glyphs and layout in display modes other than E.  The prototype has
  only been run in Mode E.
- Which picture resources contain text.
- Whether any overlay formats or wraps text on a path not listed here.
- Which message texts are compared or parsed after they are shown.  None were
  seen, but not every caller was read.
