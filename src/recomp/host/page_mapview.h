/*
 * page_mapview.h - high-resolution read-only map viewer (issue #54).
 *
 * Draws the layers of the game's Map window from its grids at window
 * resolution, with zoom, pan, a coordinate grid, a legend and PNG export.  The
 * page never reads the guest itself: the host passes memory to
 * mapview_sample() between simulation steps, and drawing, readout and export
 * all use that one copy.  Editing stays in the game.  See docs/MAP_VIEWER.md.
 */
#ifndef LOVELOCK_HOST_PAGE_MAPVIEW_H
#define LOVELOCK_HOST_PAGE_MAPVIEW_H

#include "guest_state.h"
#include "host_pages.h"
#include "map_classes.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HOST_PAGE_MAPVIEW "mapview"
#define MAPVIEW_ZOOM_MAX 8              /* half octaves, so 16 times the fit */

typedef struct MapViewHost {
    void *user;
    const char *export_dir;     /* created when missing */
    const char *game_dir;       /* exports into this folder are refused */
    /* The page opened (1) or closed (0).  Sample only while it is open. */
    void (*active)(void *user, int on);
    void (*log)(void *user, const char *line);
} MapViewHost;

/* Tab order. */
typedef enum MapViewArea {
    MAPVIEW_LAYERS = 0,
    MAPVIEW_MAP,
    MAPVIEW_LEGEND,
    MAPVIEW_ZOOM_IN,
    MAPVIEW_ZOOM_OUT,
    MAPVIEW_FIT,
    MAPVIEW_GRID,
    MAPVIEW_PNG,
    MAPVIEW_CLOSE,
    MAPVIEW_AREAS
} MapViewArea;

/* Where the cells are on a surface of w x h client px. */
typedef struct MapProjection {
    int w, h;
    int64_t z;                  /* client px per cell, 16.16 */
    int ox, oy;                 /* map px at the left and top edge */
} MapProjection;

/* What the cached map picture was drawn from. */
typedef struct MapPictureKey {
    MapProjection p;
    unsigned long grid_seq;
    int scale, show_grid;
} MapPictureKey;

typedef struct MapView {
    MapViewHost host;
    HostPages *pages;
    uint8_t *mem;               /* copy of guest memory, only while open */
    int sampled;
    int waiting;                /* no step boundary for a while */
    int loaded;                 /* grid holds a planet */
    GuestState state;
    MapClassGrid grid;
    unsigned long grid_seq;     /* bumps when grid changes */
    int layer;                  /* index for map_layer_at() */
    int zoom;                   /* 0 = whole planet */
    int64_t left, top;          /* cell at the edge, 16.16 */
    int sel_x, sel_y;           /* chosen cell, or -1 */
    int ptr_x, ptr_y;           /* pointer in logical px of ptr_view, or -1 */
    HwView ptr_view;
    int show_grid;
    int area;                   /* MapViewArea with the keyboard */
    int hover_layer, hover_legend, hover_button;
    int dragging, moved;
    int drag_x, drag_y;
    int64_t drag_left, drag_top;
    HwList layers;
    HwList legend;
    HwSurface picture;          /* the map as last drawn */
    MapPictureKey picture_key;
    unsigned long pictures;     /* times the map was drawn, for tests */
    char status[360];
    int status_is_error;
} MapView;

/* Register the page.  Returns 0, or -1 like host_pages_register(). */
int mapview_init(MapView *m, const MapViewHost *host, HostPages *pages);

/* Look at guest memory, and copy it if a step has passed or the planet is
 * another one.  Call only between simulation steps, with the page open.
 * Returns 1 and asks for a redraw if a copy was taken. */
int mapview_sample(MapView *m, const uint8_t *mem, size_t mem_size);

/* Say on the page that the game cannot be read now, so the map is not current.
 * The next sample or on = 0 ends it. */
void mapview_set_waiting(MapView *m, int on);

/* The whole planet with its legend as a top-down RGB24 image.  malloc()ed, or
 * NULL without a planet.  The map starts at MAPVIEW_PNG_X, MAPVIEW_PNG_Y. */
#define MAPVIEW_PNG_CELL 20             /* px, room for a letter */
#define MAPVIEW_PNG_X 68
#define MAPVIEW_PNG_Y 92
uint8_t *mapview_image(const MapView *m, int *w, int *h);

/* Logical px positions, for tests and scripted input.  Return 0 if not
 * visible.  The center of a cell is mapped back by mapview_pick(). */
int mapview_button_rect(HwView v, int area, HwRect *out);
int mapview_layer_rect(const MapView *m, HwView v, int row, HwRect *out);
HwRect mapview_map_rect(HwView v);
int mapview_cell_pos(const MapView *m, HwView v, int cx, int cy, int *x, int *y);
int mapview_pick(const MapView *m, HwView v, int x, int y, int *cx, int *cy);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_HOST_PAGE_MAPVIEW_H */
