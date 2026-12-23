/* Pointer to planet cell mapping; see guest_map_view.h. */
#include "guest_map_view.h"

#include "guest_grid.h"
#include "guest_state.h"
#include "recomp_symbols.h"

#include <string.h>

#define VIEW_MIN_MEM 0xA0000u

/* Window table and object records: docs/GUEST_UI.md sections 1 and 3. */
#define WINDOW_COUNT 35
#define WINDOW_STRIDE 0x1Du
#define WINDOW_EDIT 0
#define WINDOW_MAP 1
#define OBJECT_FRAME 0
#define OBJECT_MAP_AREA 3
#define OBJECT_EDIT_CANVAS 0x17
#define STACK_END 0x8000u

typedef struct Rect { int x0, y0, x1, y1; } Rect;

static uint16_t rd16(const uint8_t *m, uint32_t at)
{
    return (uint16_t)(m[at] | (m[at + 1] << 8));
}

/* Current screen rectangle of a window object; x1 and y1 are exclusive. */
static int object_rect(const uint8_t *mem, int window, int object, Rect *r)
{
    uint32_t rec = SIMEARTH_SYM_UI_WINDOW_TABLE_LINEAR +
                   WINDOW_STRIDE * (uint32_t)window;
    uint32_t block = (uint32_t)rd16(mem, rec + 2) * 16u + rd16(mem, rec);
    if (block < 0x500 || block + 2u + 2u * (uint32_t)object + 2u > VIEW_MIN_MEM ||
        object >= rd16(mem, block)) return 0;
    uint32_t at = block + rd16(mem, block + 2u + 2u * (uint32_t)object);
    if (at + 12u > VIEW_MIN_MEM) return 0;
    r->x0 = (int16_t)rd16(mem, at + 4);
    r->y0 = (int16_t)rd16(mem, at + 6);
    r->x1 = (int16_t)rd16(mem, at + 8);
    r->y1 = (int16_t)rd16(mem, at + 10);
    return r->x1 > r->x0 && r->y1 > r->y0;
}

static int inside(const Rect *r, int x, int y)
{
    return x >= r->x0 && x < r->x1 && y >= r->y0 && y < r->y1;
}

/* Topmost window at a point, or -1. */
static int window_at(const uint8_t *mem, int px, int py)
{
    for (int i = 0; i < WINDOW_COUNT; i++) {
        uint16_t w = rd16(mem, SIMEARTH_SYM_UI_WINDOW_STACK_LINEAR +
                               2u * (uint32_t)i);
        Rect r;
        if (w == STACK_END) break;
        if (w < WINDOW_COUNT && object_rect(mem, w, OBJECT_FRAME, &r) &&
            inside(&r, px, py)) return w;
    }
    return -1;
}

int guest_map_view_layer(const uint8_t *mem, size_t size, GuestMapViewKind view,
                         int *layer)
{
    static const int8_t edit[7] = {
        GUEST_LAYER_NONE, GUEST_LAYER_AIR_TEMP, GUEST_LAYER_RAIN,
        GUEST_LAYER_WIND, GUEST_LAYER_CURRENTS, GUEST_LAYER_SEA_TEMP,
        GUEST_LAYER_DRIFT
    };
    if (!mem || size < VIEW_MIN_MEM) return 0;
    if (view == GUEST_VIEW_EDIT) {
        unsigned n = rd16(mem, SIMEARTH_SYM_MAP_LAYER_SELECTOR_WORD_LINEAR);
        *layer = n < 7 ? edit[n] : GUEST_LAYER_NONE;
        return 1;
    }
    unsigned n = rd16(mem, SIMEARTH_SYM_GRAPH_VIEW_INDEX_WORD_LINEAR);
    if (view != GUEST_VIEW_MAP || n >= GUEST_LAYER_COUNT || n == 3) return 0;
    *layer = (int)n;
    return 1;
}

/* fn_0F8EA draws all 128x64 cells: 4 px wide from the area's left
 * edge rounded down to 8, and half a tile high. */
static int map_cell(const uint8_t *mem, int px, int py, GuestMapHit *out)
{
    Rect r;
    int cell_h = rd16(mem, SIMEARTH_SYM_MAP_TILE_HEIGHT_WORD_LINEAR) / 2;
    if (cell_h < 1 || cell_h > 16 ||
        !object_rect(mem, WINDOW_MAP, OBJECT_MAP_AREA, &r) ||
        !inside(&r, px, py)) return 0;
    out->x = (px - (r.x0 & ~7)) / 4;
    out->y = (py - r.y0) / cell_h;
    out->view = GUEST_VIEW_MAP;
    return guest_map_view_layer(mem, VIEW_MIN_MEM, out->view, &out->layer);
}

/* Tiles from the canvas corner, wrapping horizontally.  fn_0589F tests the
 * compress flag and draws each tile with fn_06022 (one cell) or fn_05CA7 (2x2
 * cells, showing the even one). */
static int edit_cell(const uint8_t *mem, int px, int py, GuestMapHit *out)
{
    Rect r;
    int tw = rd16(mem, SIMEARTH_SYM_EDIT_TILE_WIDTH_WORD_LINEAR);
    int th = rd16(mem, SIMEARTH_SYM_EDIT_TILE_HEIGHT_WORD_LINEAR);
    if (tw < 1 || tw > 64 || th < 1 || th > 64 ||
        !object_rect(mem, WINDOW_EDIT, OBJECT_EDIT_CANVAS, &r) ||
        !inside(&r, px, py)) return 0;
    int tx = (px - r.x0) / tw, ty = (py - r.y0) / th;
    int ox = rd16(mem, SIMEARTH_SYM_EDIT_VIEW_ORIGIN_ROW_WORD_LINEAR);
    int oy = rd16(mem, SIMEARTH_SYM_EDIT_VIEW_ORIGIN_COL_WORD_LINEAR);
    if (mem[SIMEARTH_SYM_EDIT_COMPRESS_FLAG_LINEAR]) {
        out->x = 2 * ((ox / 2 + tx) & (GUEST_GRID_W / 2 - 1));
        out->y = 2 * (oy / 2 + ty);
    } else {
        out->x = (ox + tx) & (GUEST_GRID_W - 1);
        out->y = oy + ty;
    }
    out->view = GUEST_VIEW_EDIT;
    return guest_map_view_layer(mem, VIEW_MIN_MEM, out->view, &out->layer);
}

int guest_map_view_hit(const uint8_t *mem, size_t size, int px, int py,
                       GuestMapHit *out)
{
    GuestState state;
    memset(out, 0, sizeof *out);
    if (!mem || size < VIEW_MIN_MEM ||
        !guest_state_read(mem, size, &state) ||
        rd16(mem, SIMEARTH_SYM_UI_OPEN_MENU_INDEX_LINEAR) != 0xFFFF)
        return 0;
    int window = window_at(mem, px, py), hit = 0;
    if (window == WINDOW_MAP) hit = map_cell(mem, px, py, out);
    else if (window == WINDOW_EDIT) hit = edit_cell(mem, px, py, out);
    if (!hit || out->x < 0 || out->x >= GUEST_GRID_W ||
        out->y < 0 || out->y >= GUEST_GRID_H_CELLS) {
        memset(out, 0, sizeof *out);
        return 0;
    }
    return 1;
}
