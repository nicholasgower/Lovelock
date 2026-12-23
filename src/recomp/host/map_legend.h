/* Text for one planet cell and the legend of the layer a map view shows.
 *
 * Names and colors are read from the game's own tables.  A value whose meaning
 * is not documented is left out, never guessed (docs/MAP_INSPECTOR.md). */
#ifndef MAP_LEGEND_H
#define MAP_LEGEND_H

#include "guest_grid.h"
#include "guest_map_view.h"

#define MAP_TEXT_MAX 64
#define MAP_FIELDS_MAX 12
#define MAP_LEGEND_ROWS 16
#define MAP_LEGEND_SWATCHES 16

typedef struct MapField {
    int layer;                  /* GUEST_LAYER_* this value belongs to */
    char label[16];
    char value[MAP_TEXT_MAX];   /* UTF-8 */
} MapField;

/* One row: a run of fill patterns (low to high value) and what they mean. */
#define MAP_ICON_W 8
#define MAP_ICON_H_MAX 8            /* 6 rows in mode E, 8 in mode V */

typedef struct MapLegendRow {
    int count;                  /* 0 = text only, or an icon */
    int icon_h;                 /* icon rows, 0 = no icon */
    uint8_t icon[MAP_ICON_W * MAP_ICON_H_MAX];  /* palette indexes */
    uint16_t pattern[MAP_LEGEND_SWATCHES];
    char text[MAP_TEXT_MAX];
} MapLegendRow;

typedef struct MapLegend {
    char title[MAP_TEXT_MAX];
    int rows;
    MapLegendRow row[MAP_LEGEND_ROWS];
} MapLegend;

/* Layer name from the game, e.g. "Air Temperature". */
void map_layer_name(const uint8_t *mem, size_t size, int layer,
                    char out[MAP_TEXT_MAX]);

/* A name from the game as UTF-8, or "<fallback> <index>" if it is not readable. */
void map_name(const uint8_t *mem, size_t size, GuestNames table, int index,
              const char *fallback, char out[MAP_TEXT_MAX]);

/* 0 = N, clockwise to 7 = NW. */
const char *map_direction_name(int direction);
const char *map_water_name(GuestSurface surface);

/* Known values of a cell, in a fixed order.  Returns the number of fields. */
int map_cell_fields(const uint8_t *mem, size_t size, const GuestCell *cell,
                    MapField out[MAP_FIELDS_MAX]);

/* Legend for what a hit's view shows now. */
void map_legend_build(const uint8_t *mem, size_t size, const GuestMapHit *hit,
                      MapLegend *out);

/* Palette index (0..15) a pattern puts at a guest pixel; y counts from the top
 * of the Map area. */
int map_pattern_index(uint16_t pattern, int x, int y);

#endif
