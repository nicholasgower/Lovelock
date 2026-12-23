# Easier keys and clicks

[Ready-made profiles](#ready-made-profiles) set Lovelock up for one hand, only a
keyboard or only a mouse.  Each option can also be used by itself:

Options for players who cannot hold a key or button, or cannot press quickly.  They
are on the Input tab of the settings (Ctrl+F9), apply at once, and are all off by
default.  With all of them off, input is what it was without them.

| Option | Setting | Values |
|---|---|---|
| Sticky modifiers | `sticky_modifiers` | off, on |
| Toggle right click | `toggle_right_click` | off, on |
| Drag lock | `drag_lock` | 0 (off) to 3000 ms |
| Double-click | `double_click` | 0 (the game's own 0.33 s) to 3000 ms |
| Key repeat | `key_repeat` | 0 (off) to 30 per second |
| Repeat delay | `key_repeat_delay` | 100 to 3000 ms, default 500 |

The command-line options and variables are in [QOL.md](QOL.md).  A short message at the
top shows when something is held or released.

Everything that is held is released when the window loses focus, when a Lovelock page
opens, and when you turn the option off.

## Sticky modifiers

| Press Shift, Ctrl or left Alt | Result |
|---|---|
| once | It stays down for the next key or click |
| twice | It stays down until you press it again |
| a third time | It is released |

Several add up: Ctrl, Shift, then 1 is Ctrl+Shift+1.  Lovelock's own shortcuts see them
too.  Holding a modifier and pressing another key still works as usual, and does not
make it stick.

Limits:

- AltGr, the Windows key and the lock keys do not stick.
- They do not work inside Lovelock's own pages.
- In SDL2 builds, Shift with a digit or punctuation key gives the character of a US
  keyboard.  Letters are always right.  The Windows build uses your layout.

## Mouse buttons

**Toggle right click:** a right click presses the button and the next one releases it.

**Drag lock:** hold the left button for the time you set and let go.  It stays down
while you move, and the next click releases it.  Shorter clicks are ordinary.

In both cases a click with the other button also releases the first one.  A gamepad's
mouse buttons work the same way.

Two functions under Input -> Keyboard shortcuts hold a button without pressing it at
all: *Hold or let go of left button*, and the same for the right.  They have no key at
first and need none of the options.

## Ready-made profiles

Settings (Ctrl+F9) -> Input -> Keyboard shortcuts, the Profile row -> New profile ->
**Ready-made** (press Tab twice, then Enter).  The page shows the shortcuts of a profile and the
settings it changes before you choose **Use this profile**.

| Profile | Shortcuts | Settings it turns on |
|---|---|---|
| Keyboard only | Ctrl+4, Ctrl+5: left and right button; with Shift, hold it or let go | none |
| Left hand | Ctrl+F5: Lovelock menu; Ctrl+4: pause; Ctrl+5: turbo; Ctrl+F3, Ctrl+F4: slower, faster; Ctrl+Tab, Ctrl+Shift+Tab: undo, redo; Ctrl+Shift+4: screenshot; Ctrl+Shift+5: fullscreen | Sticky modifiers |
| Right hand | Ctrl+8, 9, 0: quick-save, with Shift quick-load; Ctrl+6: Edit window; Ctrl+F8: reference; Ctrl+F11: Cancel in the game | Sticky modifiers |
| Mouse only | Middle button: open and close the Lovelock menu | Toggle right click, Drag lock (500 ms) |

Every other function keeps its default, and most of the usual keys above still work too.
The new profile is an ordinary one: change, reset or delete it on the same page.  If you
already have a profile of that name, Lovelock selects it as you left it.

**Settings stay when you switch profiles.**  A profile holds shortcuts only.  Switching to
another one, or deleting it, does not turn the settings above off again; do that on the
Input tab.  A setting that you had already turned on keeps your value, and one fixed by the
command line or a variable is left alone.

**Playing without a mouse.**  The game can do this by itself:

| Key | In the game |
|---|---|
| Arrow keys | Move the pointer, faster the longer you hold them |
| Home, End, PageUp, PageDown, keypad 5 | Move it to the left, right, top, bottom edge or the middle |
| Space or Insert, Delete | Left and right button |
| F2 to F8, then arrow keys and Enter | Menus |

To drag, press Ctrl+Shift+4, move with the arrow keys and press it again.  In a text field
the arrow keys and Space belong to the text; Enter and Esc leave it.

**Limits.**

- The one-hand profiles are meant for use with a mouse.
- Mouse only: names have to be typed.  Saving suggests one, so this is only needed to
  change it.  Opening the menu for the first time, before the profile is set up, needs F9
  or a gamepad's Start button.
- Sticky modifiers do nothing in Lovelock's own pages.  Close those with Esc, F9, the mouse
  or the middle button.

## Double-click

Two clicks on the same place within the time you set count as a double-click.  It works
where the game knows double-clicks: the icons below the Map, the Globe, and the file
lists of Load and Save.

The game's own limit cannot be changed from outside, so Lovelock sends one more click
0.1 seconds before the second.  Elsewhere it does not, because an extra click could switch
something twice or pay for a tool twice.

## Key repeat

A held key repeats in the game's text fields, for example Backspace in a planet name.
Enter, Esc, Tab and the modifiers never repeat.  Arrow keys already move the game's
pointer as long as you hold them, with or without this option.

As on a PC keyboard, a repeat is another press without a release.  The game ignores
that for its hotkeys, so holding one does not run it again.

## For developers

`src/recomp/host/input_assist.c` decides, and knows nothing about SDL, Win32 or the
game.  `src/main.c` asks it from three places:

| Place | What passes through |
|---|---|
| `ui_assist_key()`, first in each backend's key handler | Every key |
| `ui_mouse_from()` | Buttons of the mouse, gamepad and the two shortcuts |
| `ui_assist_poll()` | Late modifier releases and presses, and key repeats |

It holds a release back and asks for it later, so the game gets ordinary presses with
one release each.  A modifier is not released before the game has taken the click it
was for.  `guest_double_click_target()` reads what was clicked last
([GUEST_UI.md](GUEST_UI.md#double-clicks)); nothing writes to the game.

`src/recomp/host/page_profiles.c` has the ready-made profiles and their page.  They use no
letters: with another keyboard layout Ctrl and a letter can be a command of the game, and
`host_profile_add()` then refuses the profile.  When the arrow keys have moved the game's
pointer, `runtime_key_pointer()` tells the host where it is, so that a click or a held
button starts there.

Tests: `tools/host_tests/input_assist_test.c` (with random input), the `assist_*` cases
of `tools/host_ui_test.py`, `page_profiles_test.c` and the `input_assists` and `profile_*`
playtests.  Each `profile_*` playtest takes a profile on the page, starts again and then
uses only that input.
