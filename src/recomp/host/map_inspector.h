/* Map-cell inspector: a small HUD at the pointer or a pinned panel (issue #53).
 *
 * The owner calls map_inspector_update() from its UI poll while the mode is not
 * off.  The page never takes input and the module never writes guest RAM. */
#ifndef MAP_INSPECTOR_H
#define MAP_INSPECTOR_H

#include "guest_state.h"
#include "host_pages.h"
#include "map_legend.h"

typedef enum MapInspectorMode {
    MAP_INSPECTOR_OFF = 0,
    MAP_INSPECTOR_POINTER,      /* a few lines next to the pointer */
    MAP_INSPECTOR_PINNED        /* every field and the legend, in a corner */
} MapInspectorMode;

#define MAP_INSPECTOR_PAGE "map-inspector"

typedef struct MapInspector {
    HostPages *pages;
    MapInspectorMode mode;
    int have;                   /* hit..legend hold something to show */
    int on_map;                 /* the pointer is on a map now */
    GuestState planet;          /* as of the last look, to notice a new one */
    GuestMapHit hit;
    GuestCell cell;
    int fields;
    MapField field[MAP_FIELDS_MAX];
    char layer[MAP_TEXT_MAX];
    MapLegend legend;
    uint8_t palette[48];        /* RGB of palette indexes 0..15 */
    int px, py;                 /* pointer in guest px */
    int guest_w, guest_h;
    int view_known;             /* vx, vy came from a pointer event */
    int vx, vy;                 /* pointer in logical px */
    int vw, vh;                 /* view size that vx, vy belong to */
    int client_known;           /* cx, cy were set by the owner */
    int cx, cy;                 /* where px, py is drawn, in client px */
    int left;                   /* pinned panel is in the left corner */
    HwRect box;                 /* last drawn box, in client px (for tests) */
} MapInspector;

/* Registers the page.  Returns 0, or -1 when the registry refuses it. */
int map_inspector_init(MapInspector *mi, HostPages *pages);

void map_inspector_set_mode(MapInspector *mi, MapInspectorMode mode);

/* Where the guest pointer is drawn in the client area.  Used until the next
 * pointer event, because the game does not always fill the window.  Without it
 * the page assumes that it does. */
void map_inspector_set_pointer(MapInspector *mi, int client_x, int client_y);

/* Look at the cell under a guest pointer position, or for a pinned panel off the
 * map at the cell it holds, and redraw if anything shown changed.  Does nothing while off.  Returns 1 when the content changed. */
int map_inspector_update(MapInspector *mi, const uint8_t *mem, size_t size,
                         int px, int py, int guest_w, int guest_h,
                         const uint8_t palette[48]);

/* One line for logs and tests, e.g. "map 12,40 Life | Surface=Forest | ...".
 * Starts with "held " when a pinned panel keeps a cell the pointer has left. */
void map_inspector_describe(const MapInspector *mi, char *out, size_t size);

#endif
