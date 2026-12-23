# Gamepads

A gamepad works as soon as it is connected, next to the mouse and keyboard.  This
needs SDL2, which the Windows and Linux releases and default builds use.  A Windows
build made with the Win32 GDI window instead (`scripts\build.ps1 -Gdi`) has no gamepad
support and ignores the settings below.

## Default layout

It follows the SNES version of SimEarth where the two games have the same function.

| Gamepad | In the game | SNES version |
|---|---|---|
| Directional pad, left stick | Move the pointer | Control Pad: move the cursor |
| A | Left mouse button | A: choose commands and menus |
| B | Cancel (Esc) | B: cancel |
| X | Right mouse button | X: not used |
| Y | Edit window | Y: command window in Edit mode |
| Back (Select, View) | Switch between Edit and Map | Select: the same |
| Start (Menu) | Lovelock menu | Start: start the game, show the icons |
| LB | Map window | L and R: map of the place on the Edit screen |
| RB | Pause or resume | |
| LT, RT | Slower, faster | |
| Right stick | Scroll the Edit map | |

Hold A to open a game menu, point at a command and let go.  A short press works too:
the menu stays open for a second press.  Esc does not close every window of the
original game.  Help, for one, needs its close box.

In Lovelock's own pages:

| Gamepad | Does |
|---|---|
| Directional pad, left stick | Move; repeats while held |
| A | Choose (Enter) |
| B | Back (Esc) |
| X, Y | Delete, Backspace |
| LB, RB | Previous, next tab (Shift+Tab, Tab) |
| LT, RT | Page up, page down |
| Right stick | Scroll |
| Start | Close |

Sources for the SNES layout: the
[manual, page 4](https://archive.org/details/sim-earth-the-living-planet-usa/page/n3)
is the main one.  [Wikibooks](https://en.wikibooks.org/wiki/SimEarth) and
[Almar's Guides](https://almarsguides.com/retro/walkthroughs/snes/games/simearth/misc/controls/)
describe it too; Wikibooks differs on L, R and Start, and there the manual was followed.
The SNES has the map on both shoulder buttons.  Here the right one pauses instead, as
asked for in #48.

## Settings

All three are on the **Input** tab (Ctrl+F9) and take effect at once.

| Prefs key | Default | Command line | Environment |
|---|---|---|---|
| `gamepad` | `on` | `--gamepad`, `--no-gamepad` | `SIMEARTH_GAMEPAD` |
| `gamepad_speed` | `100` (25 to 300 percent) | `--gamepad-speed N` | `SIMEARTH_GAMEPAD_SPEED` |
| `gamepad_deadzone` | `20` (0 to 60 percent) | `--gamepad-deadzone N` | `SIMEARTH_GAMEPAD_DEADZONE` |

Raise the deadzone if the pointer drifts by itself.

**Changing buttons.**  The buttons, except the directional pad, are
[host shortcuts](QOL.md#host-shortcuts) and saved in the same profiles.  Open the
settings, **Input** tab, **Keyboard shortcuts...**, and choose the last column.  The
gamepad can do all of it:

| Gamepad on that page | Does |
|---|---|
| Up, down | Choose a function |
| Left, right | Choose one of its two keys or its button |
| LB, RB | Go to the buttons below the list and back |
| A | Change it: press the new button.  The directional pad cancels |
| X, Y | Clear it; reset the function |
| A or B, when asked about a button in use | Move it here, or keep it |

A function has one button.  In the shortcuts file:

```ini
[default]
map_window = Pad:none
pause = Pause, Pad:LB
```

Names: `A` `B` `X` `Y` `Back` `Guide` `Start` `LS` `RS` `LB` `RB` `LT` `RT` `Misc`
`P1` to `P4` `Touchpad`.  They are places, as on an Xbox gamepad: `A` is the lowest of
the four buttons, unless SDL knows the gamepad's own labels.

## Steam Deck and Steam Input

Not tested on a Steam Deck yet; see the checklist.  Choose a Steam Input template that
acts as a gamepad: Lovelock then sees an ordinary Xbox gamepad, and the layout above
applies.  A template that sends mouse and keyboard input works through those instead.
Do not let one stick send both, or the pointer moves twice.

## How it works

| File | Part |
|---|---|
| `src/recomp/host/host_pointer.c` | Moves a pointer by a speed, keeps fractions of a pixel |
| `src/recomp/host/host_gamepad.c` | What a gamepad does: deadzone, triggers, repeat, menu mode, letting go |
| `src/recomp/host/sdl_gamepad.c` | SDL GameController devices, plugging in and out, the test gamepad |
| `src/main.c`, "gamepads" | Hands the result to the mouse, keyboard and shortcut functions |

- Input takes the same way as a real mouse and keyboard, and never changes guest
  memory.  The pointer follows whichever device moved last.
- The mouse and a gamepad can hold the same button.  The game sees it released when
  both have let go.
- Everything held is released when the gamepad is unplugged, the window loses the
  focus, a file dialog opens or gamepads are turned off.  A button that is still down
  afterwards does nothing until it is pressed anew.
- A press belongs to where it started: a button held while a page opens or closes does
  nothing in the other place.
- The right stick sends Ctrl and the arrow keys, which scroll the Edit map.  Without
  Ctrl, the game moves its own pointer to the edge of the screen.  There it keeps
  scrolling and takes no keys, with any device.
- The Linux release finds gamepads without udev; SDL then watches `/dev/input` itself.

## Tests

`host_gamepad_test.c` tests the logic without SDL.  `run_gamepad_cases` in
`tools/host_ui_test.py` and the `gamepad` playtest run the program.  They use
`pad:` events of [`SIMEARTH_UI_SCRIPT`](OVERLAY.md#simearth_ui_script):

| Event | Does |
|---|---|
| `pad:connect`, `pad:disconnect` | Plug a gamepad in or out |
| `pad:down:A`, `pad:up:A`, `pad:press:A` | Buttons, by the names above and `Up`, `Down`, `Left`, `Right` |
| `pad:axis:LX:32767` | `LX` `LY` `RX` `RY` from -32767 to 32767, `LT` `RT` from 0 to 32767 |

Without a window they go straight to `host_gamepad.c`.  With `SDL_VIDEODRIVER=dummy` and
no `SIMEARTH_HEADLESS`, an SDL2 build uses a gamepad that SDL makes up, so real SDL
events arrive.  Scripted runs ignore the gamepads connected to the PC.

## Checklist for a real gamepad

Not covered by the tests above.  Use an SDL2 build.

1. Start the game with the gamepad connected.  Get from the title page to a running
   planet with the gamepad alone.
2. Aim at small buttons with the stick and with the directional pad.  Is the speed right?
3. Let go of the sticks.  The pointer must stand still.
4. Hold A on a window's title bar, drag, and pull the cable or switch the gamepad off.
   The window must be dropped.  Connect it again: it must work without a restart.
5. Hold A and switch to another program.  After you return, nothing may be held.
6. Move the mouse and the stick in turn.  The pointer must not jump.
7. Open the Lovelock menu with Start and change a setting.
8. In fullscreen, repeat steps 1 and 7.
9. On a Steam Deck, do the same in Game Mode with the Gamepad template.
