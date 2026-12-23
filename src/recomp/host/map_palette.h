/* Colors and patterns of the map viewer, all in one table (issue #54).
 *
 * Each class of a layer has a color and a pattern, and no two classes of one
 * layer share a pattern, so where cells are large enough to show it, a map can
 * be read without telling colors apart.
 * Ramps also get steadily lighter or darker.  Another palette (issue #61) only
 * needs other colors here. */
#ifndef MAP_PALETTE_H
#define MAP_PALETTE_H

#include <stdint.h>

#define MAP_PATTERN_COUNT 20

typedef struct MapStyle {
    uint32_t color;             /* 0xFFRRGGBB */
    uint32_t ink;               /* pattern, a lighter or darker tone of color */
    uint8_t pattern;            /* 0 = plain */
} MapStyle;

/* cls counts from 0 as in map_classes.h. */
MapStyle map_palette_style(int layer, int cls);

/* 8 rows of 8 px, most significant bit on the left. */
const uint8_t *map_pattern_rows(int pattern);

#endif
