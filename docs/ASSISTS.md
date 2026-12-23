# Assists (issue #57)

Assists make the planet you are playing easier.  Open them with F9, **Assists**.
They are off until you turn one on.

| Assist | Values | Effect |
|---|---|---|
| Random disasters | Normal, Fewer, Off | Hurricanes, tidal waves, meteors, volcanoes, forest fires, earthquakes, oil spills, plagues and pollution that start by chance.  Fewer lets one in four happen |
| Free energy | Off, On | The energy you spend comes straight back.  One action still cannot cost more than the planet's energy limit |

Left/Right or Enter changes a value, **Turn all off** ends them all, and Esc goes back.

While one is on, the menu entry reads **Assists on: No disasters, Free energy** and
the window title starts with **Lovelock (assisted)**.

## Rules

- **Memory only.**  Assists are kept by the running program.  There is no setting,
  command line option or variable, and nothing in a save says that one was used.  Saves
  are ordinary `.pla` files that the original game can load.
- **One planet.**  Starting or loading a planet, a quick-load included, turns them off,
  and a short message says so.
- **Off means off.**  While none is on, the game runs exactly as without the feature.
  What an assist has already changed, such as a disaster that did not happen, stays
  part of the planet.

What the game does not let happen is not made up for: without volcanoes and meteors,
for example, their effects on the land and the air are missing too.

## How they work

`src/recomp/host/assist.c` holds the values, `guest_assist.c` applies them, and
`page_assist.c` is the page.  Both hooks use `g_observed_fns` in `runtime16.c`, which
adds no polling, so the game's timing does not change.

### Random disasters

Every event starts in `map_event_start` (`fn_00F08`).  The hook lets the call return at
once, before the event is stored.  The random numbers for it have been drawn by then,
as usual.  Who asks for the event is known from the segment of the return address:

| Caller's segment | Who | Types | Stopped |
|---|---|---|---|
| `2F5D` | `ovl27_2F683`, `ovl27_2FCDC` (periodic step) | 2 Meteor; 3 Volcano, 6 Earthquake | Yes |
| `3015` | `scenario_cell_event_update` (`ovl27_30C02`) | 9 Oil Spill, 11 Plague, 12 Pollution | Yes |
| `3015` | the same | 4 Atomic Bomb, 7 Battle, 10 City Lift | No: they belong to a war or the exodus |
| `2D9C` | end of `ovl19_2D9C0`, `ovl20_2D9C0`, `ovl21_2D9C0` | 0 Hurricane | Yes |
| `0000` | `fn_009F3`, called by `atmosphere_gas_update` | 5 Forest Fire | Yes |
| `2E55` | the player's tools (`ovl26_2E7CB`) | all | No |
| `00F0` | `map_events_update`: an event that moves or spreads | all | No |

These are all the call sites of `fn_00F08` in the lifted code.  Tidal waves have no
random roll of their own; they follow from other events, so an earthquake or hurricane
that the player starts can still cause one.

### Free energy

`omega_energy_spend` (`ovl26_2E626`) adds a cost to `omega_energy_used` (chunk 95) and
then calls `omega_readout_refresh` (`fn_055DD`), which draws what is left.  `main_loop`
calls the same function after every step.  The hook sets `omega_energy_used` to 0 as
that function begins, so the game itself draws the right number.  0 is also where the
game's own regeneration ends.  `omega_energy_budget` (chunk 96) is never written, so a
planet stays Easy, Average or Hard.  In Experimental mode energy is unlimited anyway.

Turning it on queues one `omega_readout_refresh` call (`guest_command_submit_call`), so
that the number is right on a paused planet too.

## For other features

```c
#include "assist.h"

if (assist_active()) ...            /* any assist is on now */
assist_summary(buf, sizeof buf);    /* "No disasters, Free energy", or "" */
```

Both only read host memory and are safe anywhere on the main thread.  They tell what
is on now, not whether one was used earlier.  A feature that loads a planet by itself
and wants to keep the assists must read them with `assist_get()` first and set them again
after the load.

To add an assist: a row in `g_def` in `assist.c`, its help text in `page_assist.c` and
its hook in `guest_assist.c`.  Value 0 must be the game's own rule.

## Not included

These need more research before they are safe:

| Idea | What is missing |
|---|---|
| Faster evolution or technology | The life and civilization rules are not understood ([SIMULATION.md](SIMULATION.md#7-open-questions)).  The model sliders already change some of their parameters, and the Speed menu has faster speeds |
| Custom starting parameters or era | New Planet already offers the time scale.  Which parameter block values are safe together is not known |
| Unlocked scenarios | Nothing found to unlock: New Planet offers all eight planets from the start |

## Tests

| Test | Covers |
|---|---|
| `tools/host_tests/assist_test.c` | values, summary, another planet, the page by keyboard and mouse at 5 sizes |
| `tools/runtime_selftest.c`, `test_assists` | every event type from every caller, energy, what ends the assists |
| `assists` in `tools/playtest.py` | the real game: disasters at each setting, the price of a city, a disaster tool, saves, title, menu, load, new planet, and a planet that is unchanged by turning an assist on and off |
