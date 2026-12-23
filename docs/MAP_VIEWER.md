# Map viewer (issue #54)

The map viewer shows the planet's map layers at the resolution of the window,
with zoom, a coordinate grid, a legend and PNG export.  Open it with F9, **Map
viewer**; Esc returns to the menu.

**It only looks.**  To change the planet, close it and use the game's own Edit
map and tools.  It never writes to the game, adds nothing to saves, and does no
work while closed.

| Input | Action |
|---|---|
| Up/Down, Home/End, or a click in the list | choose a layer |
| Wheel over the map, `+` `-`, PgUp/PgDn on the map | zoom, up to 16 times |
| Drag the map | move it; keys other than Esc and F9 wait until you let go |
| Pointer over a cell, a click, or the arrow keys on the map | read out that cell |
| `0`, Fit, or Home on the map | whole planet |
| `G` or Grid | grid lines and their numbers on or off |
| Export PNG | save the layer |
| Tab / Shift+Tab | layers, map, legend, buttons |
| Esc / F9 | back to the menu / to the game |

It starts with the layer the game's Map window shows.  Loading another planet
while it is open keeps the layer and resets the zoom and the chosen cell.

## What it shows

Cells are numbered as in the [map inspector](MAP_INSPECTOR.md): `x` 0..127 to
the right and `y` 0..63 down.  Values, names, units and the word "derived" come
from the same code, so both always agree.

| Layer | Classes | Cells per value |
|---|---|---|
| Terrain Map | Deep Sea, Ocean, Shelf, and five land bands of three height levels | 1 |
| Biomes | the game's biome names; sea by depth, or Arctic when frozen | 1 |
| Civilization | Lightly Inhabited, technology level, Terraformer | 1 |
| Life | class of life | 1 |
| Global Events | event name | 2x2 |
| Continental Drift | stable or one of 8 directions | 2x2 |
| Ocean Temperature, Air Temperature, Rainfall | eight equal bands of the stored value | 2x2 |
| Ocean Currents, Air Currents | none or one of 8 directions | 2x2 |

The game stores the last three rows on a 64x32 grid.  They are drawn as 2x2
blocks and never smoothed, and the legend says so.  A coastline is added where
the classes do not tell land from sea.

Every class has a color, a pattern, and, except for "nothing here" classes, a
letter or arrow.  Letters appear once a block is large enough to hold one.  With
the whole planet in a small window, cells are only a few pixels wide: there is no
room for letters, only part of a pattern fits, and you mostly see color.  Zoom in,
point at a cell or export the layer to tell similar colors apart.  All
colors and patterns are in one table, `src/recomp/host/map_palette.c`.  They are
the viewer's own, not the game's.

## What it leaves out

These have no documented meaning, so the viewer does not show them as values:

- the low nibble of the life byte;
- bit 3 of the drift layer;
- what tells DaisyWorld's seven biome values apart: they share the class
  "Daisies";
- map layer 3, which the game does not use.

Also uncertain, and marked in the legend:

- whether a wind is named after where it comes from or where it goes;
- sea temperatures and current directions, which are derived from the air
  formulas.

Drift is simulated only in the Geologic and Evolution time scales, and
DaisyWorld simulates no rain, wind, currents or civilization.  Such a layer still
shows what is stored, with the note "Not simulated on this planet in its current
time scale".

## Reading the game

A simulation step changes the grids in several parts.  The viewer therefore
copies guest memory from `runtime_set_main_loop_hook()`, which runs between
steps, at most 10 times a second and only if something changed.  The map, the
readout and the export all use that one copy.  If a game message is open there
is no such moment, and after a second the page says it is waiting.

The hook accepts several users; the planet dashboard is another one.

The map picture is cached.  It is drawn again only when a shown value, the
layer, the zoom, the position, the grid or the window size changes, not when
the pointer moves or time passes.

## Export

**Export PNG** writes `work/map_<date>_<time>.png`: always the whole planet, 20
pixels per cell, with the title, date, numbers and full legend.  The grid follows
the Grid button.  An existing file is never replaced, and nothing is written into
the original game folder (see [exports](OVERLAY.md#planet-dashboard)).

## Code and tests

| File | Role |
|---|---|
| `src/recomp/host/map_classes.c` | Sorts each cell into a class; legend texts and notes |
| `src/recomp/host/map_palette.c` | Colors and patterns |
| `src/recomp/host/page_mapview.c` | The page, drawing and export |
| `src/recomp/host/guest_grid.c`, `map_legend.c` | Decoding and wording shared with the inspector |

`tools/host_tests/mapview_test.c` needs no game files.  On a made-up planet it
checks the class of known values, that no two classes of a layer share a color or
pattern, every map pixel against its cell, cell to screen and back at every zoom,
sizes from 200x110 to 3840x2160, DaisyWorld, no planet, a planet change, the
export, and that guest memory stays the same.

The `map_viewer` playtest exports two layers of a paused planet and compares
every cell with the planet it then saves.

Not tried on a real desktop yet.
