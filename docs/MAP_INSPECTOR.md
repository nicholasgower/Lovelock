# Map-cell inspector (issue #53)

The inspector shows what is in the planet cell under the pointer, in the Map and
Edit windows.  It is off by default and only reads the game's memory.

| Setting | Values |
|---|---|
| F9 > Enhancements > Map inspector | `off` (default), `pointer`, `pinned`; applied at once |
| Command line | `--map-inspector off\|pointer\|pinned` |
| Environment | `SIMEARTH_MAP_INSPECTOR` |
| Prefs file | `map_inspector` |

- **pointer:** a small box beside the pointer with the cell, the layer, that
  layer's value, the surface and the altitude.  It disappears off the map.
- **pinned:** a panel in a corner with every value and the legend of the layer.
  It keeps the last cell when the pointer leaves the map, and changes sides when
  the pointer comes near.

It never takes clicks or keys, and it is drawn in the overlay above the finished
picture, so screenshots, game snapshots and saves do not contain it.  While on,
it looks at the cell at most 30 times a second and redraws only on a change.
While off, the cost is one comparison per poll.

Nothing is shown over the Globe, over another window, while a menu is open, or
without a planet.

## Values

Cells are numbered from the top left: `x` 0..127 (the "row" in
[SAVE_FORMAT.md](SAVE_FORMAT.md)) and `y` 0..63.  Names come from the game's own
tables; units and rules follow its cell readout, `cell_readout_draw`
(`fn_077AE`).

| Shown as | Source | Rule |
|---|---|---|
| Surface | primary bits 5..7, 15 | Biome name; else on water by depth: under 3 levels Shelf, under 6 Ocean, else Deep Sea |
| Altitude, Depth | primary bits 0..4, `sea_level_word` | Difference times 500 m, or 900 m on Mars |
| Heat | chunk 7 | `(v - 70) / 4` degrees C; 50 less on Mars, 200 more on Venus |
| Wind | chunk 9 | 0 calm, 1..8 = N clockwise to NW |
| Rain | chunk 8 | `v / 10` cm/yr |
| Magma | chunk 5 | High nibble 0 = stable, else cm/year; bits 0..2 = N clockwise |
| Sea heat | chunk 3, water only | As Heat; derived |
| Current | chunk 4, water only | As Wind; derived |
| Life | byte grid | 0 = No Animals, else class from the high nibble |
| Sapients | primary bits 8..14 | Species and technology level, terraformer, Lightly Inhabited or No Sapients |
| Pop | primary bits 8..12 | `(v & 3) * (v >> 2)` million, or Travelling |
| Event | chunk 6 | Name from the high nibble |

"Derived" values are marked in the panel.  The game's readout shows neither sea
temperature nor currents.  Degrees come from the air formula, because both layers
use the same color table and scale, and current directions from the wind codes.

"Wind N" is the game's own label.  Whether it names where the wind comes from or
where it goes is not known.

Not shown, because the meaning is not known: the low nibble of the life byte
(the readout uses it only to pick a picture) and bit 3 of the drift layer.

Two things in the game do not agree with each other.  The inspector follows the
cell readout in both cases:

- **Rainfall.**  The key under the Map window goes from `<10` to `>200` cm/year,
  ten times the numbers in the readout.
- **Wind and current arrows.**  The Map window draws them 45 degrees clockwise
  of the readout and the Edit view.  The legend says so.

## Legend

Colors are the game's own fill patterns (`map_color_tables`) and event icons
(`map_event_icon_table`), drawn with the current palette.  They are used in
display modes E and V only.  The other modes replace the patterns at run time and
have not been checked, so the panel says "No color key in this mode".

| Layer | Key |
|---|---|
| Terrain Map | Sea and land ramps; the land ramp follows sea level and, in Geologic time, the age of the planet |
| Global Events | The icon of each event |
| Continental Drift, Ocean Currents, Air Currents | What the arrow means |
| Ocean Temperature, Air Temperature, Rainfall | Ramps with the range in units |
| Civilization, Biomes, Life | Name of each color |

DaisyWorld's seven biome colors are shown as one "Daisies" ramp because what
tells them apart is not documented.  The Edit view draws detailed tiles, so its
legend gives the layer's name and range without colors.

## Finding the cell

`guest_map_view.c` takes the pointer position the game itself receives, so
scaling, fullscreen and letterboxing are already accounted for.  It walks the
window stack from the top ([GUEST_UI.md](GUEST_UI.md)) and uses the first window
under the pointer.

- **Map window:** object 3 always shows the whole planet; there is no scroll
  origin.  `x = (px - (left & ~7)) / 4`, `y = (py - top) / (map_tile_height_word / 2)`.
  The outline on the map is the area the Edit view shows.
- **Edit window:** object `0x17`, in tiles of `edit_tile_width_word` by
  `edit_tile_height_word`, from `edit_view_origin_row_word` and
  `edit_view_origin_col_word`.  `x` wraps at 128.  Zoomed out, a tile covers 2x2
  cells and the inspector reports the one the game draws.
- **Globe:** not mapped, so nothing is shown.

## Code and tests

| File | Role |
|---|---|
| `src/recomp/host/guest_grid.c` | Bounds-checked decoder for the primary, byte and coarse grids, and names |
| `src/recomp/host/guest_map_view.c` | Pointer to cell and layer |
| `src/recomp/host/map_legend.c` | Text and legends |
| `src/recomp/host/map_inspector.c` | Overlay page and change detection |

`tools/map_inspector_test.py` needs no game files.  It checks bounds, mapping for
moved, scrolled and zoomed views and nine window sizes up to 3840x2160, every value and legend, the page, and
that guest memory stays the same.  It also decodes a whole made-up planet both in
C and through the layout in `tools/save_format.py`; `--save FILE` adds a real one.
The `map_inspector` playtest switches the inspector on through F9 in a running
game, compares what it reports with the planet it then saves, and checks that
turning the panel on changes the window picture but no pixel of the game's own.
