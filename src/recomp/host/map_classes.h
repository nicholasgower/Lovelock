/* Sorts every planet cell into the classes a map layer's legend names, for the
 * map viewer (issue #54).
 *
 * Values are decoded by guest_grid.c and worded by map_legend.c, as in the map
 * inspector.  A value whose meaning is not documented gets no class of its own
 * (docs/MAP_VIEWER.md).  Read-only. */
#ifndef MAP_CLASSES_H
#define MAP_CLASSES_H

#include "guest_grid.h"
#include "guest_map_view.h"
#include "map_legend.h"

#define MAP_CLASSES_MAX 18
#define MAP_NOTES_MAX 320

typedef struct MapClass {
    char text[MAP_TEXT_MAX];    /* UTF-8 */
    int listed;                 /* belongs in the legend */
    char code;                  /* letter for the map and legend, 0 = none */
    int arrow;                  /* 1..8 = N clockwise to NW, 0 = none */
} MapClass;

typedef struct MapClassGrid {
    int layer;
    int block;                  /* cells per value each way: 1, or 2 if coarse */
    int coast;                  /* the classes do not tell land from sea */
    int classes;
    MapClass cls[MAP_CLASSES_MAX];
    char title[MAP_TEXT_MAX];
    char notes[MAP_NOTES_MAX];  /* sentences below the legend, or "" */
    uint8_t cell[GUEST_GRID_W][GUEST_GRID_H_CELLS];     /* class numbers */
    uint8_t water[GUEST_GRID_W][GUEST_GRID_H_CELLS];
} MapClassGrid;

/* The layers the viewer offers, in the order of the game's own list. */
int map_layer_count(void);
int map_layer_at(int index);    /* GUEST_LAYER_* */

/* Returns 0 with *out zeroed for an unknown layer, short memory or no planet. */
int map_classes_build(const uint8_t *mem, size_t size, int layer,
                      MapClassGrid *out);

#endif
