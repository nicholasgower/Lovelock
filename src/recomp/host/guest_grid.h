/* Read-only, bounds-checked decoder for SimEarth's planet grids.
 *
 * The planet is 128x64 primary cells.  x is horizontal (the docs' "row") and y
 * is vertical ("col"), both from the top left of the Map window.  Layouts are
 * in docs/SAVE_FORMAT.md; the meanings of the values follow the game's own cell
 * readout, fn_077AE.  Nothing here writes guest RAM or runs guest code. */
#ifndef GUEST_GRID_H
#define GUEST_GRID_H

#include <stddef.h>
#include <stdint.h>

#define GUEST_GRID_W 128
#define GUEST_GRID_H_CELLS 64
#define GUEST_CELL_NAME_MAX 24

/* 64x32 layers; each value covers 2x2 primary cells. */
typedef enum GuestCoarse {
    GUEST_COARSE_SEA_TEMP = 0,  /* chunk 3 */
    GUEST_COARSE_CURRENT,       /* chunk 4 */
    GUEST_COARSE_DRIFT,         /* chunk 5 */
    GUEST_COARSE_EVENT,         /* chunk 6 */
    GUEST_COARSE_AIR_TEMP,      /* chunk 7 */
    GUEST_COARSE_RAIN,          /* chunk 8 */
    GUEST_COARSE_WIND,          /* chunk 9 */
    GUEST_COARSE_COUNT
} GuestCoarse;

typedef enum GuestSurface {
    GUEST_SURFACE_BARE = 0,     /* land without a biome */
    GUEST_SURFACE_BIOME,
    GUEST_SURFACE_SHELF,
    GUEST_SURFACE_OCEAN,
    GUEST_SURFACE_DEEP_SEA
} GuestSurface;

/* Tables of names inside guest memory. */
typedef enum GuestNames {
    GUEST_NAMES_BIOME = 0,
    GUEST_NAMES_LIFE,
    GUEST_NAMES_TECH,
    GUEST_NAMES_EVENT,
    GUEST_NAMES_SPECIES,
    GUEST_NAMES_TERRAFORMER,
    GUEST_NAMES_LAYER,          /* Map window titles */
    GUEST_NAMES_COUNT
} GuestNames;

typedef struct GuestCell {
    int x, y;
    /* Raw grid values. */
    uint16_t primary;           /* chunk 1 */
    uint8_t life;               /* chunk 2 */
    uint8_t coarse[GUEST_COARSE_COUNT];
    /* Decoded from the primary word. */
    int elevation;              /* bits 0..4 */
    int biome;                  /* bits 5..7, 0 = none */
    int civ;                    /* bits 8..13 */
    int water;                  /* bit 15 */
    int inhabited;              /* bit 14 */
    /* Decoded with the planet's own settings. */
    GuestSurface surface;
    int meters;                 /* above sea level, negative = depth */
    GuestSurface sea;           /* water by depth, also below ice (biome 1) */
    int daisies;                /* biomes are daisies in this scenario */
} GuestCell;

/* Raw values.  Return 0 and leave *out alone for a cell off the grid or a NULL
 * or short mem, else 1. */
int guest_grid_primary(const uint8_t *mem, size_t size, int x, int y,
                       uint16_t *out);
int guest_grid_life(const uint8_t *mem, size_t size, int x, int y,
                    uint8_t *out);
int guest_grid_coarse(const uint8_t *mem, size_t size, GuestCoarse layer,
                      int x, int y, uint8_t *out);

/* Nonzero when two memory images hold the same grids and sea level. */
int guest_grid_equal(const uint8_t *a, const uint8_t *b, size_t size);

/* Everything about one cell.  Same return rule; *out is zeroed on failure. */
int guest_grid_cell(const uint8_t *mem, size_t size, int x, int y,
                    GuestCell *out);

/* Temperature byte (air or sea layer) to degrees C, as the game shows it.
 * scenario_id selects its Mars and Venus offsets. */
int guest_grid_celsius(uint8_t value, uint16_t scenario_id);

/* Meters between two elevation levels. */
int guest_grid_level_meters(uint16_t scenario_id);

/* Name from a guest table as CP437, or "" when the index is out of range or the
 * table does not hold readable text.  Returns the length. */
size_t guest_grid_name(const uint8_t *mem, size_t size, GuestNames table,
                       int index, char out[GUEST_CELL_NAME_MAX]);

#endif
