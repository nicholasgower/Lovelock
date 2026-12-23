/* Map-cell inspector HUD and panel; see map_inspector.h. */
#include "map_inspector.h"

#include <stdio.h>
#include <string.h>

#define PAD 5
#define ROW_H 10
#define LABEL_COLS 10
#define PANEL_COLS 30
#define ROW_H_MIN 8            /* in a view too low for the whole panel */

/* ---- drawing ------------------------------------------------------------ */

static void draw_dot(HwCtx *c, const MapInspector *mi, int x, int y, int index)
{
    const uint8_t *p = &mi->palette[3 * index];
    HwRect dot = { x, y, 1, 1 };
    hw_fill(c, dot, 0xFF000000u | ((uint32_t)p[0] << 16) |
                    ((uint32_t)p[1] << 8) | p[2]);
}

static void draw_swatches(HwCtx *c, const MapInspector *mi, int x, int y, int w,
                          int h, const MapLegendRow *r)
{
    for (int i = 0; i < r->count; i++, x += w) {
        for (int dy = 0; dy < h; dy++) {
            for (int dx = 0; dx < w; dx++)
                draw_dot(c, mi, x + dx, y + dy,
                         map_pattern_index(r->pattern[i], dx, dy));
        }
    }
}

static void draw_field(HwCtx *c, int x, int y, const char *label,
                       const char *value, int cols, int active)
{
    hw_text(c, x, y, HW_FONT_8, label, LABEL_COLS - 1,
            hw_color(c, HW_COL_TEXT_MUTED));
    hw_text(c, x + LABEL_COLS * HW_FONT_W, y, HW_FONT_8, value,
            cols - LABEL_COLS,
            hw_color(c, active ? HW_COL_TEXT_VALUE : HW_COL_TEXT));
}

/* The pointer HUD keeps to what matters most: the active layer's own values,
 * then surface and altitude. */
static int hud_shows(const MapInspector *mi, const MapField *f)
{
    return f->layer == mi->hit.layer || f->layer == GUEST_LAYER_BIOMES ||
           f->layer == GUEST_LAYER_TERRAIN;
}

/* The pointer in logical px: from the last pointer event, or worked out from
 * the owner's or the guest position when there was none since the view changed size. */
static void pointer_pos(const MapInspector *mi, HwView v, int *x, int *y)
{
    *x = mi->vx;
    *y = mi->vy;
    if (mi->guest_w <= 0 || mi->guest_h <= 0 ||
        (mi->view_known && mi->vw == v.w && mi->vh == v.h)) return;
    if (mi->client_known) {
        *x = mi->cx / v.scale;
        *y = mi->cy / v.scale;
        return;
    }
    *x = mi->px * v.w / mi->guest_w;
    *y = mi->py * v.h / mi->guest_h;
}

static void draw_box(MapInspector *mi, HwCtx *c, HwRect r)
{
    int k = c->view.scale;
    mi->box = (HwRect){ r.x * k, r.y * k, r.w * k, r.h * k };
    hw_panel(c, r);
}

static void render_pointer(MapInspector *mi, HwCtx *c)
{
    int cols = LABEL_COLS + (int)hw_text_cols(mi->layer), rows = 2;
    for (int i = 0; i < mi->fields; i++) {
        if (!hud_shows(mi, &mi->field[i])) continue;
        int n = LABEL_COLS + hw_text_cols(mi->field[i].value);
        if (n > cols) cols = n;
        rows++;
    }
    HwRect r = { 0, 0, cols * HW_FONT_W + 2 * PAD, rows * ROW_H + 2 * PAD - 2 };
    int vx, vy;
    pointer_pos(mi, c->view, &vx, &vy);
    r.x = vx + 14;
    r.y = vy + 18;
    if (r.x + r.w > c->view.w) r.x = vx - 8 - r.w;
    if (r.y + r.h > c->view.h) r.y = vy - 8 - r.h;
    if (r.x < 0) r.x = 0;
    if (r.y < 0) r.y = 0;

    draw_box(mi, c, r);
    char cell[32];
    snprintf(cell, sizeof cell, "%d, %d", mi->cell.x, mi->cell.y);
    int x = r.x + PAD, y = r.y + PAD;
    draw_field(c, x, y, "Cell", cell, cols, 0);
    draw_field(c, x, y += ROW_H, "Layer", mi->layer, cols, 0);
    for (int i = 0; i < mi->fields; i++)
        if (hud_shows(mi, &mi->field[i]))
            draw_field(c, x, y += ROW_H, mi->field[i].label,
                       mi->field[i].value, cols,
                       mi->field[i].layer == mi->hit.layer);
}

static HwRect pinned_rect(const MapInspector *mi, HwView v, int *row_h)
{
    int rows = 2 + mi->fields + mi->legend.rows, extra = 2 * PAD + 6;
    *row_h = (v.h - 8 - extra) / rows;
    if (*row_h > ROW_H) *row_h = ROW_H;
    if (*row_h < ROW_H_MIN) *row_h = ROW_H_MIN;
    HwRect r = { 0, 0, PANEL_COLS * HW_FONT_W + 2 * PAD, rows * *row_h + extra };
    if (r.h > v.h) r.h = v.h;
    r.x = mi->left ? 4 : v.w - r.w - 4;
    r.y = v.h - r.h - 4;
    if (r.y < 0) r.y = 0;
    return r;
}

static void render_pinned(MapInspector *mi, HwCtx *c)
{
    int vx, vy, row_h;
    HwRect r = pinned_rect(mi, c->view, &row_h);
    pointer_pos(mi, c->view, &vx, &vy);
    /* Step aside when the pointer runs into the panel. */
    HwRect near_r = hw_rect_inset(r, -12, -12);
    if (hw_rect_contains(&near_r, vx, vy)) {
        mi->left = !mi->left;
        r = pinned_rect(mi, c->view, &row_h);
    }
    int bottom = r.y + r.h - PAD;

    draw_box(mi, c, r);
    char cell[48];
    snprintf(cell, sizeof cell, "%d, %d (%s)", mi->cell.x, mi->cell.y,
             mi->hit.view == GUEST_VIEW_MAP ? "Map" : "Edit");
    int x = r.x + PAD, y = r.y + PAD;
    draw_field(c, x, y, "Cell", cell, PANEL_COLS, 0);
    for (int i = 0; i < mi->fields && y + 2 * row_h <= bottom; i++)
        draw_field(c, x, y += row_h, mi->field[i].label, mi->field[i].value,
                   PANEL_COLS, mi->field[i].layer == mi->hit.layer);
    y += row_h + 4;
    if (y + 2 + row_h > bottom) return;
    HwRect rule = { x, y - 2, r.w - 2 * PAD, 1 };
    hw_fill(c, rule, hw_color(c, HW_COL_PANEL_BORDER));
    y += 2;
    hw_text(c, x, y, HW_FONT_8, mi->legend.title, PANEL_COLS,
            hw_color(c, HW_COL_TITLE));
    for (int i = 0; i < mi->legend.rows && y + 2 * row_h <= bottom; i++) {
        const MapLegendRow *row = &mi->legend.row[i];
        int w = row->count > 1 ? 6 : 16;
        y += row_h;
        draw_swatches(c, mi, x, y, w, row_h - 2, row);
        int iy = y + (row_h - 1 - row->icon_h) / 2;
        for (int i2 = 0; i2 < MAP_ICON_W * row->icon_h; i2++)
            draw_dot(c, mi, x + 4 + i2 % MAP_ICON_W, iy + i2 / MAP_ICON_W,
                     row->icon[i2]);
        int tx = row->count ? x + row->count * w + 6
                            : mi->hit.layer == GUEST_LAYER_EVENTS ? x + 22 : x;
        hw_text(c, tx, y, HW_FONT_8, row->text,
                (r.x + r.w - PAD - tx) / HW_FONT_W, hw_color(c, HW_COL_TEXT));
    }
}

static void page_render(void *user, HwCtx *c)
{
    MapInspector *mi = (MapInspector *)user;
    if (!mi->have) return;
    if (mi->mode == MAP_INSPECTOR_POINTER) {
        if (mi->on_map) render_pointer(mi, c);
    } else if (mi->mode == MAP_INSPECTOR_PINNED) {
        render_pinned(mi, c);
    }
}

/* Only notes where the pointer is; the event always goes on to the guest. */
static int page_mouse(void *user, const HwMouse *m, HwView v)
{
    MapInspector *mi = (MapInspector *)user;
    if (!mi->view_known || m->x != mi->vx || m->y != mi->vy ||
        v.w != mi->vw || v.h != mi->vh) {
        mi->view_known = 1;
        mi->vx = m->x;
        mi->vy = m->y;
        mi->vw = v.w;
        mi->vh = v.h;
        if (mi->have) host_pages_invalidate(mi->pages);
    }
    return HOST_UI_EVENT_IGNORED;
}

static const HostPageDef g_page = {
    MAP_INSPECTOR_PAGE, HOST_PAGE_HUD, NULL, NULL, page_render, NULL, NULL,
    page_mouse
};

/* ---- state -------------------------------------------------------------- */

int map_inspector_init(MapInspector *mi, HostPages *pages)
{
    memset(mi, 0, sizeof *mi);
    mi->pages = pages;
    return host_pages_register(pages, &g_page, mi);
}

void map_inspector_set_mode(MapInspector *mi, MapInspectorMode mode)
{
    if (mi->mode == mode) return;
    mi->mode = mode;
    mi->have = mi->on_map = mi->view_known = 0;
    /* The page stays open while the inspector is on, even with nothing to
     * show, so that it keeps hearing where the pointer is. */
    if (mode == MAP_INSPECTOR_OFF)
        host_pages_close(mi->pages, MAP_INSPECTOR_PAGE);
    else
        host_pages_open(mi->pages, MAP_INSPECTOR_PAGE);
    host_pages_invalidate(mi->pages);
}

void map_inspector_set_pointer(MapInspector *mi, int client_x, int client_y)
{
    if (mi->client_known && client_x == mi->cx && client_y == mi->cy) return;
    mi->client_known = 1;
    mi->cx = client_x;
    mi->cy = client_y;
    if (mi->have) host_pages_invalidate(mi->pages);
}

/* The age never runs backwards on one planet.  A switch this misses shows the
 * same cell of the new planet, because held cells are read again. */
static int same_planet(const GuestState *a, const GuestState *b)
{
    return b->planet_loaded && a->scenario_id == b->scenario_id &&
           !strcmp(a->planet_name, b->planet_name) && b->time_age >= a->time_age;
}

int map_inspector_update(MapInspector *mi, const uint8_t *mem, size_t size,
                         int px, int py, int guest_w, int guest_h,
                         const uint8_t palette[48])
{
    if (mi->mode == MAP_INSPECTOR_OFF) return 0;
    GuestMapHit hit;
    GuestCell cell;
    int on_map = guest_map_view_hit(mem, size, px, py, &hit) &&
                 guest_grid_cell(mem, size, hit.x, hit.y, &cell);
    int moved = px != mi->px || py != mi->py || guest_w != mi->guest_w ||
                guest_h != mi->guest_h;
    mi->px = px;
    mi->py = py;
    mi->guest_w = guest_w;
    mi->guest_h = guest_h;

    int changed = on_map != mi->on_map;
    mi->on_map = on_map;
    GuestState planet;
    guest_state_read(mem, size, &planet);
    if (!on_map && mi->have && !same_planet(&mi->planet, &planet)) {
        mi->have = 0;
        changed = 1;
    }
    mi->planet = planet;
    int look = on_map;
    if (!on_map && mi->have && mi->mode == MAP_INSPECTOR_PINNED) {
        /* Keep the cell, but show its values and layer as they are now. */
        hit = mi->hit;
        guest_map_view_layer(mem, size, hit.view, &hit.layer);
        look = guest_grid_cell(mem, size, hit.x, hit.y, &cell);
    }
    if (look) {
        /* Compare what would be drawn, so names, sea level and palette count. */
        MapField field[MAP_FIELDS_MAX];
        MapLegend legend;
        char layer[MAP_TEXT_MAX];
        memset(field, 0, sizeof field);
        memset(layer, 0, sizeof layer);
        int fields = map_cell_fields(mem, size, &cell, field);
        map_layer_name(mem, size, hit.layer, layer);
        map_legend_build(mem, size, &hit, &legend);
        if (!mi->have || hit.view != mi->hit.view || hit.x != mi->hit.x ||
            hit.y != mi->hit.y || hit.layer != mi->hit.layer ||
            fields != mi->fields || strcmp(layer, mi->layer) ||
            memcmp(field, mi->field, sizeof field) ||
            memcmp(&legend, &mi->legend, sizeof legend) ||
            memcmp(palette, mi->palette, sizeof mi->palette)) {
            mi->have = changed = 1;
            mi->hit = hit;
            mi->cell = cell;
            mi->fields = fields;
            memcpy(mi->field, field, sizeof field);
            memcpy(mi->layer, layer, sizeof layer);
            mi->legend = legend;
            memcpy(mi->palette, palette, sizeof mi->palette);
        }
    }
    if (changed || (moved && mi->have)) host_pages_invalidate(mi->pages);
    return changed;
}

void map_inspector_describe(const MapInspector *mi, char *out, size_t size)
{
    int held = !mi->on_map && mi->mode == MAP_INSPECTOR_PINNED;
    if (!mi->have || (!mi->on_map && !held)) {
        snprintf(out, size, "none");
        return;
    }
    size_t n = 0;
    int w = snprintf(out, size, "%s%s %d,%d %s", held ? "held " : "",
                     mi->hit.view == GUEST_VIEW_MAP ? "map" : "edit",
                     mi->hit.x, mi->hit.y, mi->layer);
    for (int i = 0; w > 0 && (size_t)w < size - n && i < mi->fields; i++) {
        n += (size_t)w;
        w = snprintf(out + n, size - n, " | %s=%s", mi->field[i].label,
                     mi->field[i].value);
    }
}
