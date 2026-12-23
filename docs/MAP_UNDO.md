# Undo and redo of land edits (issue #56)

An experiment, off by default.  It covers painting, raising and lowering land in
the Edit window.

| | |
|---|---|
| F9 > Settings > Enhancements | **Undo (experimental)**, applied at once |
| Command line | `--map-undo` / `--no-map-undo` |
| Environment | `SIMEARTH_MAP_UNDO` |
| Prefs file | `map_undo` |
| Undo, redo | Ctrl+Backspace, Ctrl+Shift+Backspace ([changeable](QOL.md#host-shortcuts)) |

Ctrl+Z is not the default because the game reads it itself (`hotkey_lookup_table`).

**Pause before you edit if you may want to undo.**  While time runs, the planet soon
changes the same land, and undo leaves such cells alone.  In the `map_undo`
playtest, a second or two of Geologic time at full speed left 1 of 3 painted and 1 of
28 raised cells to restore.

## What it does

- One step is one stroke, from button down to button up.  The last 32 are kept.  A
  new stroke ends redo.
- It runs between simulation steps, when no menu or dialog is open.  It waits up to
  two seconds for that, then says "Not available right now".
- **Cells that changed since.**  A cell goes back only if its land and life values are
  still exactly what the stroke left, and the sea has not moved past its old
  altitude.  Any other cell keeps its newer value, and the message says so:
  "Partly undone: Raise land, 8/10".  If no cell qualifies, nothing is written, the
  step is dropped and the message is "Cannot undo: the land has changed since".
- **Energy.**  Undo returns what the stroke cost if every cell went back, and nothing
  if only some did.  Energy that has come back by itself is not returned twice: the
  amount used never goes below 0.  Redo takes the returned energy again, and is
  refused if there is not enough.  With the Free energy assist it costs nothing.
- **Effects elsewhere.**  Undo does not reverse what the simulation did because of the
  edit, such as weather or life on other cells.
- The planet counts as changed afterwards, so the game asks before it is lost.

The history is cleared, and the next undo says why, when

- a planet is loaded or started;
- the time scale changes;
- a tool that is not covered is used, because undo would otherwise skip what the
  player did last.  Tools that were refused or only looked at a cell do not count.

Switching the option off also clears it.

## Not covered

| Tool | Why |
|---|---|
| Place life, cities, machines (4) | Outside the two grids it also sets story flags (`3B2D:FD00`), the sapient species (`3B2D:EC5F`), a pending time scale change (`5169:139A`), the sea level base (`5169:0ACC`) and helper state in other functions |
| Start an event (6) | The event goes on by itself and changes land, life, rain and gases |
| Move (7) | It only changes the two grids, but has a second phase that waits for a click.  A candidate for later |
| Model control panels | Not map edits |

## Research: what the edit tools change

**Evidence.**  Read from the lifted instructions of the functions named here.  Then
checked by saving a paused planet before and after three strokes: only save chunks 1,
11 and 95 changed on a random world, and 1, 2, 11, 19 and 95 on Earth Modern.

### Path of a click

```
ui_event_loop (fn_04CA4)
  +- map_layer_mode_handler (fn_063DF)  ---+
  +- Shift or right button ----------------+-> fn_2ABD6 -> edit_tool_stroke (ovl26_2E7CB)
```

- `edit_tool_select` (`fn_10A90`) handles the tool buttons.  It sets
  `edit_tool_word`, `edit_tool_item_word`, `edit_tool_icon_word` and
  `edit_tool_cost_word`.
- `edit_tool_stroke` charges the cost once through `omega_energy_spend`, then loops
  until the button is up.  Its loop consists of tail jumps between `ovl26_2E7CB`,
  `ovl26_2F12B` and `ovl26_2EA5A`.  The call therefore returns only after the stroke.
- Shift or the right button examines the cell for 5 energy, whatever the tool.
- No simulation step runs inside a stroke: `fn_04CA4` is guarded by `DGROUP:10D4`.
  But a stroke can run **inside a step**, because long stages call the UI loop
  ([SIMULATION.md](SIMULATION.md#1-the-loop)).

### State per tool

`edit_tool_word` selects an arm of the jump table at `2E55:0BCF`.

| Tool | Cells | Other state |
|---|---|---|
| 5 Raise, lower | `edit_raise_cell` / `edit_lower_cell` on random cells within 3 of the pointer: altitude +/-1 (2..31), biome and civilization bits 0, life byte 0, water bit 15 set when altitude <= `sea_level_word` | `prng_state`, `terrain_layer_dirty_flag` = 1 |
| 8 Paint land | Bits 5..7 = `edit_tool_item_word`; on water only for 0 and 1 | None |
| Both | | `omega_energy_used` + 50, `world_dirty_flag` = 1.  Runtime only: tool tip text, Gaia's mood, sound, and the view origin when the map scrolls |

### Derived state

| State | Updated by | After an edit or undo |
|---|---|---|
| Water bit | The tools and `sea_level_recompute`, with the same rule | Goes back with the cell; that is why the sea level is checked |
| Ocean currents (chunk 4) | `climate_ocean_currents_update`, when `terrain_layer_dirty_flag` is set | Undo sets the flag |
| Mean elevation, sea level, land count (27, 39, 55) | `sim_periodic_step` | The tools do not touch them, so neither does undo |
| Class counts, BioMass and others (36, 56, ...) | The life and history passes | Same |

`ovl26_2E6BF` and `ovl26_2E745`, which raise and lower the sea level by one, are not
called from any lifted code.

### Redraw

`edit_window_redraw` (`fn_05845`) and `map_window_redraw` (`fn_09F95`) take no
arguments, check that their window is open and clip to it.  The event loop calls both
at the same point where undo runs.  The first also redraws the energy readout.

## How it works

`src/recomp/host/map_undo.c`:

1. `edit_tool_stroke` is in `g_observed_fns`, so the hook adds no input polling.  With
   the option on, the hook copies the two grids, runs the original function itself and
   compares.  This catches every changed cell without knowing the brush.
2. A shortcut queues a call through `guest_command_submit_call()`.
3. The call checks and writes the cells, then calls the two redraw functions.

**Exact return.**  If no simulation step has started since the stroke, and it was not
made inside one, undo also restores the random numbers (if still what the stroke
left) and the coast flag.  The save is then the same byte for byte as before the edit.
Otherwise random numbers stay as they are and the coast flag is set.

## Tests

| Test | Covers |
|---|---|
| `tools/host_tests/map_undo_test.c` | Game-free: exact undo and redo, changed cells, a moved sea level, energy, limits, clearing, off |
| `map_undo` in `tools/playtest.py` | The real game: saves and pictures before, after undo and after redo; other layers shown; on and off give the same planet; a running planet; clearing by a disaster and a load |

Not tested in the running game: a time scale change (game-free test only) and strokes
made inside a simulation step.
