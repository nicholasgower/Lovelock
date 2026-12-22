/* Which planet cell is under the pointer, and what the view shows there.
 *
 * Works on the Map window (always the whole planet) and the Edit window
 * (scrolls and zooms).  Both mappings come from the game's own drawing and
 * click code; the Globe's is not known, so it never gives a hit.  Read-only. */
#ifndef GUEST_MAP_VIEW_H
#define GUEST_MAP_VIEW_H

#include <stddef.h>
#include <stdint.h>

typedef enum GuestMapViewKind {
    GUEST_VIEW_NONE = 0,
    GUEST_VIEW_MAP,
    GUEST_VIEW_EDIT
} GuestMapViewKind;

/* Data layers, numbered like the Map window titles (graph_view_index_word). */
enum {
    GUEST_LAYER_NONE = -1,          /* Edit view without a data layer */
    GUEST_LAYER_TERRAIN = 0,
    GUEST_LAYER_EVENTS = 1,
    GUEST_LAYER_DRIFT = 2,
    GUEST_LAYER_SEA_TEMP = 4,       /* 3 is unused by the game */
    GUEST_LAYER_CURRENTS = 5,
    GUEST_LAYER_AIR_TEMP = 6,
    GUEST_LAYER_RAIN = 7,
    GUEST_LAYER_WIND = 8,
    GUEST_LAYER_CIVILIZATION = 9,
    GUEST_LAYER_BIOMES = 10,
    GUEST_LAYER_LIFE = 11,
    GUEST_LAYER_COUNT = 12
};

typedef struct GuestMapHit {
    GuestMapViewKind view;
    int x, y;                       /* primary cell */
    int layer;                      /* GUEST_LAYER_* */
} GuestMapHit;

/* px, py are guest screen px.  Returns 1 and fills *out when the topmost window
 * there is a map view and the point is on a cell; otherwise 0 with view NONE.
 * Always 0 without a planet or while a menu is open. */
int guest_map_view_hit(const uint8_t *mem, size_t size, int px, int py,
                       GuestMapHit *out);

/* The layer a view shows now, wherever the pointer is.  Returns 0 and leaves
 * *layer alone when the view has none that is known. */
int guest_map_view_layer(const uint8_t *mem, size_t size, GuestMapViewKind view,
                         int *layer);

#endif
