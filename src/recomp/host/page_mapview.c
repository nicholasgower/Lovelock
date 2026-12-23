/* page_mapview.c - map viewer overlay page.  See page_mapview.h. */
#include "page_mapview.h"
#include "export_file.h"
#include "host_text.h"
#include "map_palette.h"
#include "png_write.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define GUEST_MEM 0xA0000u      /* all the decoders need */
#define ONE 65536               /* one cell in 16.16 */
#define AXIS_W 20               /* room for row and column numbers */
#define AXIS_H 10
#define ROW_H 9
#define LEGEND_ROWS_MAX 40

#define PNG_SCALE 2
#define PNG_SIDE 216

static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }

/* ---- layout ------------------------------------------------------------- */

typedef struct Layout {
    HwRect panel, title, map, readout, layers, legend_title, legend, status;
    HwRect button[MAPVIEW_AREAS];       /* from MAPVIEW_ZOOM_IN */
    HwFont font;
    int roomy;
} Layout;

static const char *button_text(int area, int roomy)
{
    switch (area) {
    case MAPVIEW_ZOOM_IN:
        return roomy ? host_text("mapview.zoom_in", "Zoom +") : "+";
    case MAPVIEW_ZOOM_OUT:
        return roomy ? host_text("mapview.zoom_out", "Zoom -") : "-";
    case MAPVIEW_FIT:  return host_text("mapview.fit", "Fit");
    case MAPVIEW_GRID: return host_text("mapview.grid", "Grid");
    case MAPVIEW_PNG:
        return roomy ? host_text("mapview.export", "Export PNG")
                     : host_text("mapview.png", "PNG");
    default:           return host_text("mapview.close", "Close");
    }
}

static HwRect rect(int x, int y, int w, int h)
{
    HwRect r = { x, y, imax(0, w), imax(0, h) };
    return r;
}

static void layout(HwView v, Layout *lo)
{
    HwRect all = { 0, 0, v.w, v.h };
    memset(lo, 0, sizeof *lo);
    lo->roomy = v.w >= 560 && v.h >= 300;
    lo->font = lo->roomy ? HW_FONT_14 : HW_FONT_8;
    int lh = (int)lo->font + 2;
    lo->panel = lo->roomy ? hw_rect_inset(all, 8, 8) : all;
    HwRect in = hw_rect_inset(lo->panel, lo->roomy ? 8 : 4, lo->roomy ? 6 : 3);
    int title_h = lo->roomy ? lh : 2 * lh, status_h = title_h;  /* wrapped */
    lo->title = rect(in.x, in.y, in.w, title_h);

    /* Buttons share what the labels leave over, up to a comfortable width. */
    int cols = 0, count = MAPVIEW_CLOSE - MAPVIEW_ZOOM_IN + 1, gap = 3;
    for (int i = MAPVIEW_ZOOM_IN; i <= MAPVIEW_CLOSE; i++)
        cols += hw_text_cols(button_text(i, lo->roomy));
    int pad = (in.w - cols * HW_FONT_W - (count - 1) * gap) / count;
    pad = imax(4, imin(pad, 20));
    int bh = lh + 4, x = in.x;
    for (int i = MAPVIEW_ZOOM_IN; i <= MAPVIEW_CLOSE; i++) {
        int w = hw_text_cols(button_text(i, lo->roomy)) * HW_FONT_W + pad;
        lo->button[i] = rect(x, in.y + in.h - bh, w, bh);
        x += w + gap;
    }
    lo->status = rect(in.x, in.y + in.h - bh - status_h - 1, in.w, status_h);

    int top = in.y + title_h + 2, body = imax(0, lo->status.y - 2 - top);
    int side = lo->roomy ? 208 : in.w * 12 / 25;
    int list = imin(map_layer_count() * ROW_H, body * 9 / 20);
    int sx = in.x + in.w - side;
    lo->layers = rect(sx, top, side, list);
    lo->legend_title = rect(sx, top + list + 3, side, ROW_H);
    lo->legend = rect(sx, top + list + 13, side, body - list - 13);

    int axis_w = lo->roomy ? AXIS_W : 0, axis_h = lo->roomy ? AXIS_H : 0;
    int w = imax(1, in.w - side - 6 - axis_w);
    /* The planet is twice as wide as high; the readout gets the rest. */
    int h = body - axis_h - 3 - (lo->roomy ? 58 : 18);
    if (!lo->roomy) h = imin(h, w / 2);
    lo->map = rect(in.x + axis_w, top + axis_h, w, imax(1, h));
    int ry = lo->map.y + lo->map.h + 3;
    int line = HW_FONT_8 + 1;           /* whole lines only */
    lo->readout = rect(in.x, ry, axis_w + w, (lo->status.y - 2 - ry) / line * line);
}

/* ---- projection --------------------------------------------------------- */

/* A map px offset, limited so that no more empty space shows than needed. */
static int offset_px(int64_t cell, int64_t z, int cells, int px)
{
    int size = (int)((cells * z + ONE - 1) / ONE);      /* as edge_px() */
    if (size <= px) return -((px - size) / 2);
    /* To the nearest px, so that a px turned into cells and back stays. */
    int64_t one = (int64_t)ONE * ONE, at = (cell * z + one / 2) / one;
    return at < 0 ? 0 : at > size - px ? size - px : (int)at;
}

static MapProjection project(int w, int h, int zoom, int64_t left, int64_t top)
{
    MapProjection p;
    memset(&p, 0, sizeof p);    /* compared bytewise */
    int64_t zx = (int64_t)w * ONE / GUEST_GRID_W;
    int64_t zy = (int64_t)h * ONE / GUEST_GRID_H_CELLS;
    p.w = w;
    p.h = h;
    p.z = (zx < zy ? zx : zy) << (zoom / 2);
    if (zoom & 1) p.z = p.z * 92682 / ONE;      /* square root of 2 */
    if (p.z < 1) p.z = 1;
    p.ox = offset_px(left, p.z, GUEST_GRID_W, w);
    p.oy = offset_px(top, p.z, GUEST_GRID_H_CELLS, h);
    return p;
}

/* First px of a cell.  A px belongs to the last cell that starts at or before
 * it, which is also what cell_at() works out, so the two always agree. */
static int edge_px(const MapProjection *p, int cell, int offset)
{
    return (int)((cell * p->z + ONE - 1) / ONE) - offset;
}

static int cell_at(const MapProjection *p, int px, int offset, int cells)
{
    int64_t at = (int64_t)px + offset;
    if (at < 0) return -1;
    at = at * ONE / p->z;
    return at < cells ? (int)at : -1;
}

/* Position of a px in 16.16 cells. */
static int64_t cell_fp(const MapProjection *p, int px, int offset)
{
    return ((int64_t)px + offset) * ONE * ONE / p->z;
}

static MapProjection page_projection(const MapView *m, HwView v, const Layout *lo)
{
    return project(lo->map.w * v.scale, lo->map.h * v.scale, m->zoom, m->left,
                   m->top);
}

/* ---- drawing the map ---------------------------------------------------- */

static int is_light(uint32_t c)
{
    return 3 * ((c >> 16) & 0xFF) + 6 * ((c >> 8) & 0xFF) + (c & 0xFF) > 1100;
}

static uint32_t contrast(uint32_t c)
{
    return is_light(c) ? 0xFF000000u : 0xFFFFFFFFu;
}

/* Mix px toward black or white, whichever stands out, by quarters of 4. */
static void mark_px(HwSurface *s, int x0, int y0, int x1, int y1, unsigned quarters)
{
    x0 = imax(x0, 0);
    y0 = imax(y0, 0);
    x1 = imin(x1, s->w);
    y1 = imin(y1, s->h);
    for (int y = y0; y < y1; y++) {
        uint32_t *px = s->px + (size_t)y * (size_t)s->w;
        for (int x = x0; x < x1; x++) {
            uint32_t c = px[x], to = contrast(c) & 0xFF, out = 0xFF000000u;
            for (int sh = 0; sh <= 16; sh += 8)
                out |= (((c >> sh & 0xFF) * (4 - quarters) + to * quarters) / 4) << sh;
            px[x] = out;
        }
    }
}

/* Arrows point where the game's code names the direction: 1 = N. */
static const uint8_t g_arrow[2][5] = {
    { 0x04, 0x0E, 0x15, 0x04, 0x04 },   /* N */
    { 0x0F, 0x03, 0x05, 0x09, 0x10 }    /* NE */
};

static int arrow_dot(int arrow, int x, int y)
{
    for (int turn = (arrow - 1) / 2; turn > 0; turn--) {
        int t = x;              /* back by a quarter turn */
        x = y;
        y = 4 - t;
    }
    return g_arrow[(arrow - 1) & 1][y] >> (4 - x) & 1;
}

/* Cells between numbered grid lines. */
static int grid_step(const MapProjection *p, int scale)
{
    int step = 1;
    while (step < 32 && step * p->z / ONE < 40 * scale) step *= 2;
    return step;
}

/* Fill every px with the color and pattern of its cell. */
static int fill_cells(const MapClassGrid *g, HwSurface *s, const MapProjection *p,
                      int scale, int patterns, uint32_t outside)
{
    MapStyle style[MAP_CLASSES_MAX];
    uint8_t *col = (uint8_t *)malloc((size_t)p->w * 2);
    if (!col) return -1;
    uint8_t *bit = col + p->w;
    for (int i = 0; i < MAP_CLASSES_MAX; i++) style[i] = map_palette_style(g->layer, i);
    for (int x = 0; x < p->w; x++) {
        int c = cell_at(p, x, p->ox, GUEST_GRID_W);
        col[x] = c < 0 ? 0xFF : (uint8_t)c;
        /* Patterns are fixed to the planet, so they move with it. */
        bit[x] = c < 0 ? 0 : (uint8_t)(0x80 >> ((x + p->ox) / scale & 7));
    }
    int last_cell = -2, last_row = -1;
    for (int y = 0; y < p->h; y++) {
        uint32_t *px = s->px + (size_t)y * (size_t)s->w;
        int cy = cell_at(p, y, p->oy, GUEST_GRID_H_CELLS);
        int row = cy < 0 ? 0 : (y + p->oy) / scale & 7;
        if (cy == last_cell && row == last_row) {
            memcpy(px, px - s->w, (size_t)p->w * sizeof *px);
            continue;
        }
        last_cell = cy;
        last_row = row;
        uint8_t mask[MAP_CLASSES_MAX];
        for (int i = 0; i < MAP_CLASSES_MAX; i++)
            mask[i] = patterns ? map_pattern_rows(style[i].pattern)[row] : 0;
        for (int x = 0; x < p->w; x++) {
            if (cy < 0 || col[x] == 0xFF) { px[x] = outside; continue; }
            int k = g->cell[col[x]][cy];
            px[x] = mask[k] & bit[x] ? style[k].ink : style[k].color;
        }
    }
    free(col);
    return 0;
}

static void draw_coast(const MapClassGrid *g, HwSurface *s, const MapProjection *p,
                       int scale)
{
    for (int x = 0; x < GUEST_GRID_W; x++) {
        int x0 = edge_px(p, x, p->ox), x1 = edge_px(p, x + 1, p->ox);
        if (x1 <= 0 || x0 >= p->w) continue;
        for (int y = 0; y < GUEST_GRID_H_CELLS; y++) {
            int y0 = edge_px(p, y, p->oy), y1 = edge_px(p, y + 1, p->oy);
            if (x + 1 < GUEST_GRID_W && g->water[x][y] != g->water[x + 1][y])
                mark_px(s, x1 - scale, y0, x1, y1, 3);
            if (y + 1 < GUEST_GRID_H_CELLS && g->water[x][y] != g->water[x][y + 1])
                mark_px(s, x0, y1 - scale, x1, y1, 3);
        }
    }
}

static void draw_lines(HwSurface *s, const MapProjection *p, int step, int px,
                       unsigned quarters)
{
    int x0 = imax(0, edge_px(p, 0, p->ox)), y0 = imax(0, edge_px(p, 0, p->oy));
    int x1 = edge_px(p, GUEST_GRID_W, p->ox);
    int y1 = edge_px(p, GUEST_GRID_H_CELLS, p->oy);
    for (int x = step; x < GUEST_GRID_W; x += step) {
        int at = edge_px(p, x, p->ox);
        if (at >= x0) mark_px(s, at, y0, at + px, y1, quarters);
    }
    for (int y = step; y < GUEST_GRID_H_CELLS; y += step) {
        int at = edge_px(p, y, p->oy);
        if (at >= y0) mark_px(s, x0, at, x1, at + px, quarters);
    }
}

/* The class whose symbol goes on a value's block, or -1.  Part of a block of a
 * sea layer can be land. */
static int block_class(const MapClassGrid *g, int x, int y)
{
    for (int i = 0; i < g->block * g->block; i++) {
        int k = g->cell[x + i % g->block][y + i / g->block];
        if (g->cls[k].arrow || g->cls[k].code) return k;
    }
    return -1;
}

static int block_is_whole(const MapClassGrid *g, int x, int y, int k)
{
    for (int i = 0; i < g->block * g->block; i++)
        if (g->cell[x + i % g->block][y + i / g->block] != k) return 0;
    return 1;
}

/* d px per dot, centered on x, y, and only on cells of its own class. */
static void draw_arrow(const MapClassGrid *g, HwSurface *s, const MapProjection *p,
                       int k, int x, int y, int d)
{
    uint32_t color = contrast(map_palette_style(g->layer, k).color);
    for (int i = 0; i < 25; i++) {
        int dx = x - 5 * d / 2 + i % 5 * d, dy = y - 5 * d / 2 + i / 5 * d;
        int cx = cell_at(p, dx + d / 2, p->ox, GUEST_GRID_W);
        int cy = cell_at(p, dy + d / 2, p->oy, GUEST_GRID_H_CELLS);
        if (!arrow_dot(g->cls[k].arrow, i % 5, i / 5) || cx < 0 || cy < 0 ||
            g->cell[cx][cy] != k) continue;
        for (int py = imax(0, dy); py < imin(p->h, dy + d); py++)
            for (int px = imax(0, dx); px < imin(p->w, dx + d); px++)
                s->px[(size_t)py * (size_t)s->w + (size_t)px] = color;
    }
}

/* The letter from the legend, on a plain square so patterns do not blur it. */
static void draw_code(const MapClassGrid *g, HwCtx *c, int k, int x, int y)
{
    uint32_t color = map_palette_style(g->layer, k).color;
    char text[2] = { g->cls[k].code, 0 };
    int s = c->view.scale;
    /* To logical px, rounding down also left of and above the view. */
    HwRect r = { (x + 64 * s) / s - 68, (y + 64 * s) / s - 68, 8, 8 };
    hw_fill(c, r, color);
    hw_text(c, r.x, r.y, HW_FONT_8, text, 1, contrast(color));
}

static void draw_symbols(const MapClassGrid *g, HwSurface *s,
                         const MapProjection *p, const HwTheme *theme, int scale)
{
    int size = (int)(g->block * p->z / ONE);
    HwView v = { p->w / scale, p->h / scale, scale };
    HwCtx c;
    if (size < 5) return;
    hw_ctx_init(&c, s, theme, v);
    for (int x = 0; x < GUEST_GRID_W; x += g->block) {
        int x0 = edge_px(p, x, p->ox), x1 = edge_px(p, x + g->block, p->ox);
        if (x1 <= 0 || x0 >= p->w) continue;
        for (int y = 0; y < GUEST_GRID_H_CELLS; y += g->block) {
            int y0 = edge_px(p, y, p->oy), y1 = edge_px(p, y + g->block, p->oy);
            int k = block_class(g, x, y);
            if (k < 0 || y1 <= 0 || y0 >= p->h) continue;
            int mx = (x0 + x1) / 2, my = (y0 + y1) / 2;
            if (g->cls[k].arrow)
                draw_arrow(g, s, p, k, mx, my, imax(1, size / 9));
            else if (size >= 10 * scale && block_is_whole(g, x, y, k))
                draw_code(g, &c, k, mx, my);
        }
    }
}

static int draw_picture(const MapClassGrid *g, HwSurface *s, const MapProjection *p,
                        const HwTheme *theme, int scale, int show_grid)
{
    if (hw_surface_resize(s, p->w, p->h) != 0) return -1;
    int block = (int)(g->block * p->z / ONE);
    /* Arrows replace the patterns as soon as there is room for them. */
    int arrows = g->cls[g->classes - 1].arrow && block >= 5;
    if (fill_cells(g, s, p, scale, !arrows, theme->color[HW_COL_FIELD]) != 0)
        return -1;
    if (g->coast) draw_coast(g, s, p, scale);
    if (show_grid) {
        int step = grid_step(p, scale);
        if (block >= 8 * scale && step > g->block)
            draw_lines(s, p, g->block, imax(1, scale / 2), 1);
        draw_lines(s, p, step, scale, 2);
    }
    draw_symbols(g, s, p, theme, scale);
    return 0;
}

static void blit(HwCtx *c, HwRect r, const HwSurface *s)
{
    HwSurface *d = c->surface;
    if (!d) return;             /* the page is only being read */
    int x = r.x * c->view.scale, y = r.y * c->view.scale;
    int w = imin(s->w, d->w - x), h = imin(s->h, d->h - y);
    for (int i = 0; i < h && w > 0; i++)
        memcpy(d->px + (size_t)(y + i) * (size_t)d->w + x,
               s->px + (size_t)i * (size_t)s->w, (size_t)w * sizeof *d->px);
}

/* Numbers above and left of the map, at the grid lines. */
static void draw_axes(HwCtx *c, HwRect map, const MapProjection *p)
{
    char n[8];
    int k = c->view.scale, step = grid_step(p, k);
    uint32_t color = hw_color(c, HW_COL_TEXT_MUTED);
    for (int x = 0; x < GUEST_GRID_W; x += step) {
        int at = edge_px(p, x, p->ox);
        int len = snprintf(n, sizeof n, "%d", x);
        if (at >= 0 && at / k + len * HW_FONT_W <= map.w)
            hw_text(c, map.x + at / k, map.y - 9, HW_FONT_8, n, -1, color);
    }
    for (int y = 0; y < GUEST_GRID_H_CELLS; y += step) {
        int at = edge_px(p, y, p->oy);
        int len = snprintf(n, sizeof n, "%d", y);
        if (at >= 0 && at / k + 8 <= map.h)
            hw_text(c, map.x - 3 - len * HW_FONT_W, map.y + at / k, HW_FONT_8, n,
                    -1, color);
    }
}

/* ---- legend ------------------------------------------------------------- */

typedef struct LegendRow {
    int cls;                    /* or one of these */
    HwLine line;
} LegendRow;

enum { ROW_NOTE = -1, ROW_MORE = -2 };  /* ROW_MORE: the rest of a long label */
#define LABEL_X 33

static int legend_rows(const MapView *m, int w, LegendRow row[LEGEND_ROWS_MAX])
{
    int n = 0;
    const char *notes = m->grid.notes;
    for (int i = 0; i < m->grid.classes; i++) {
        const char *text = m->grid.cls[i].text;
        if (!m->grid.cls[i].listed) continue;
        for (int k = 0; n < LEGEND_ROWS_MAX &&
             hw_text_next_line(&text, imax(4, (w - LABEL_X) / HW_FONT_W), &row[n].line); k++)
            row[n++].cls = k ? ROW_MORE : i;
    }
    while (n < LEGEND_ROWS_MAX &&
           hw_text_next_line(&notes, imax(8, (w - 4) / HW_FONT_W), &row[n].line))
        row[n++].cls = ROW_NOTE;
    return n;
}

static void draw_legend_row(const MapView *m, HwCtx *c, HwRect r, const LegendRow *row)
{
    char text[MAP_NOTES_MAX];
    snprintf(text, sizeof text, "%.*s", (int)row->line.bytes, row->line.start);
    if (row->cls == ROW_MORE) {
        hw_text(c, r.x + LABEL_X, r.y, HW_FONT_8, text, -1, hw_color(c, HW_COL_TEXT));
        return;
    }
    if (row->cls < 0) {
        hw_text(c, r.x + 2, r.y, HW_FONT_8, text, -1, hw_color(c, HW_COL_TEXT_MUTED));
        return;
    }
    const MapClass *k = &m->grid.cls[row->cls];
    MapStyle s = map_palette_style(m->grid.layer, row->cls);
    const uint8_t *bits = map_pattern_rows(s.pattern);
    HwRect box = { r.x + 1, r.y, 18, imin(r.h, 10) };
    hw_frame(c, box, hw_color(c, HW_COL_TEXT_MUTED));
    box = hw_rect_inset(box, 1, 1);
    hw_fill(c, box, s.color);
    for (int y = 0; y < box.h; y++) {
        for (int x = 0; x < box.w; x++) {
            HwRect dot = { box.x + x, box.y + y, 1, 1 };
            if (bits[y & 7] >> (7 - (x & 7)) & 1) hw_fill(c, dot, s.ink);
        }
    }
    uint32_t value = hw_color(c, HW_COL_TEXT_VALUE);
    char code[2] = { k->code, 0 };
    hw_text(c, r.x + 22, r.y, HW_FONT_8, code, 1, value);
    for (int i = 0; k->arrow && i < 25; i++) {
        HwRect dot = { r.x + 23 + i % 5, r.y + 1 + i / 5, 1, 1 };
        if (arrow_dot(k->arrow, i % 5, i / 5)) hw_fill(c, dot, value);
    }
    hw_text(c, r.x + LABEL_X, r.y, HW_FONT_8, text, -1, hw_color(c, HW_COL_TEXT));
}

/* ---- text --------------------------------------------------------------- */

/* Why there is no map, or NULL. */
static const char *empty_reason(const MapView *m)
{
    if (!m->sampled)
        return host_text("mapview.waiting",
                         "Waiting for the game.  Close any open game message.");
    if (!m->loaded)
        return host_text("mapview.no_planet", "No planet is running.");
    return NULL;
}

static void title_text(const MapView *m, char *out, size_t n)
{
    char planet[160];
    if (!m->loaded) {
        snprintf(out, n, "%s", host_text("mapview.title", "Map viewer"));
        return;
    }
    guest_state_format_planet(&m->state, planet, sizeof planet);
    snprintf(out, n, "%s: %s", m->grid.title, planet);
}

/* The cell to read out: under the pointer, else the chosen one. */
static int read_cell(const MapView *m, HwView v, int *x, int *y)
{
    if (m->ptr_x >= 0 && m->ptr_view.w == v.w && m->ptr_view.h == v.h &&
        !m->dragging && mapview_pick(m, v, m->ptr_x, m->ptr_y, x, y)) return 1;
    *x = m->sel_x;
    *y = m->sel_y;
    return m->sel_x >= 0;
}

/* Everything known about the cell, this layer's values first. */
static void readout_text(const MapView *m, int x, int y, char *out, size_t n)
{
    MapField f[MAP_FIELDS_MAX];
    GuestCell cell;
    guest_grid_cell(m->mem, GUEST_MEM, x, y, &cell);
    int count = map_cell_fields(m->mem, GUEST_MEM, &cell, f);
    const char *sep = ":  ";
    size_t k = (size_t)snprintf(out, n, host_text("mapview.cell", "Cell %d, %d"), x, y);
    for (int others = 0; others < 2; others++) {
        for (int i = 0; i < count && k < n; i++) {
            if ((f[i].layer != m->grid.layer) != others) continue;
            k += (size_t)snprintf(out + k, n - k, "%s%s: %s", sep, f[i].label,
                                  f[i].value);
            sep = ";  ";
        }
    }
}

/* ---- page --------------------------------------------------------------- */

/* Both lists as they are laid out now.  Returns the number of legend rows. */
static int lists_layout(const MapView *m, const Layout *lo, HwList *layers,
                        HwList *legend, LegendRow row[LEGEND_ROWS_MAX])
{
    int rows = m->loaded ? legend_rows(m, lo->legend.w - HW_SCROLLBAR_W, row) : 0;
    *layers = m->layers;
    *legend = m->legend;
    hw_list_layout_at(layers, lo->layers, map_layer_count(), ROW_H, m->layer);
    hw_list_layout(legend, lo->legend, rows, ROW_H);
    return rows;
}

static void draw_marker(HwCtx *c, const Layout *lo, const MapProjection *p, int x,
                        int y, uint32_t color)
{
    int k = c->view.scale;
    int x0 = edge_px(p, x, p->ox), x1 = edge_px(p, x + 1, p->ox);
    int y0 = edge_px(p, y, p->oy), y1 = edge_px(p, y + 1, p->oy);
    if (x1 <= 0 || y1 <= 0 || x0 >= p->w || y0 >= p->h) return;
    x0 = x0 / k - 1;
    y0 = y0 / k - 1;
    HwRect r = { lo->map.x + x0, lo->map.y + y0, (x1 + k - 1) / k + 1 - x0,
                 (y1 + k - 1) / k + 1 - y0 };
    hw_clip_push(c, lo->map);
    hw_frame(c, hw_rect_inset(r, -1, -1), 0xFF000000u);
    hw_frame(c, r, color);
    hw_clip_pop(c);
}

static void draw_map(MapView *m, HwCtx *c, const Layout *lo)
{
    MapPictureKey key;
    memset(&key, 0, sizeof key);
    key.p = page_projection(m, c->view, lo);
    key.grid_seq = m->grid_seq;
    key.scale = c->view.scale;
    key.show_grid = m->show_grid;
    if (!m->picture.px || memcmp(&key, &m->picture_key, sizeof key)) {
        if (draw_picture(&m->grid, &m->picture, &key.p, c->theme, key.scale,
                         key.show_grid) != 0) {
            hw_surface_free(&m->picture);
            return;
        }
        m->picture_key = key;
        m->pictures++;
    }
    blit(c, lo->map, &m->picture);
    const HwSay *say = c->say;
    c->say = NULL;                      /* the axes: numbers without a meaning */
    if (lo->roomy && m->show_grid) draw_axes(c, lo->map, &key.p);
    c->say = say;
    int x, y;
    if (m->sel_x >= 0)
        draw_marker(c, lo, &key.p, m->sel_x, m->sel_y,
                    hw_color(c, HW_COL_BUTTON_BORDER_FOCUS));
    if (read_cell(m, c->view, &x, &y) && (x != m->sel_x || y != m->sel_y))
        draw_marker(c, lo, &key.p, x, y, hw_color(c, HW_COL_TEXT_WARN));
}

static void draw_layers(const MapView *m, HwCtx *c, const Layout *lo, const HwList *l)
{
    char text[MAP_TEXT_MAX];
    HwRect r;
    hw_clip_push(c, lo->layers);
    for (int i = 0; i < map_layer_count(); i++) {
        if (!hw_list_row(l, i, &r)) continue;
        int on = i == m->layer;
        hw_list_draw_row(c, r, (!on ? 0 : m->area == MAPVIEW_LAYERS ? HW_SELECTED :
                                HW_SELECTED | HW_INACTIVE) |
                               (i == m->hover_layer ? HW_HOVERED : 0));
        /* An arrow shows which list has the keyboard. */
        if (on && m->area == MAPVIEW_LAYERS)
            hw_text(c, r.x + 1, r.y, HW_FONT_8, ">", 1,
                    hw_color(c, HW_COL_TEXT_SELECTED));
        map_layer_name(m->mem, GUEST_MEM, map_layer_at(i), text);
        hw_text(c, r.x + 11, r.y, HW_FONT_8, text, (r.w - 11) / HW_FONT_W,
                hw_color(c, on ? HW_COL_TEXT_SELECTED : HW_COL_TEXT));
    }
    hw_clip_pop(c);
    hw_list_draw_scrollbar(c, l);
}

static void draw_legend(const MapView *m, HwCtx *c, const Layout *lo,
                        const HwList *l, const LegendRow *row)
{
    int focus = m->area == MAPVIEW_LEGEND;
    HwRect r;
    if (lo->legend.h <= 0) return;
    if (focus) hw_focus_ring(c, hw_rect_inset(lo->legend, -2, -1), 0);
    if (focus)
        hw_text(c, lo->legend_title.x + 1, lo->legend_title.y, HW_FONT_8, ">", 1,
                hw_color(c, HW_COL_TEXT_SELECTED));
    hw_text(c, lo->legend_title.x + 11, lo->legend_title.y, HW_FONT_8,
            host_text("mapview.legend", "Legend"), -1,
            hw_color(c, focus ? HW_COL_TEXT_SELECTED : HW_COL_TEXT_MUTED));
    hw_clip_push(c, lo->legend);
    for (int i = 0; i < l->count; i++)
        if (hw_list_row(l, i, &r)) draw_legend_row(m, c, r, &row[i]);
    hw_clip_pop(c);
    hw_list_draw_scrollbar(c, l);
}

/* A small view has room for all values of a cell only in place of the lists, so
 * it shows them there while the map has the keyboard. */
static int reads_cell(const MapView *m, const Layout *lo)
{
    return !lo->roomy && m->area == MAPVIEW_MAP && !empty_reason(m);
}

static void page_render(void *user, HwCtx *c)
{
    MapView *m = (MapView *)user;
    Layout lo;
    char text[640];
    HwList layers, legend;
    LegendRow row[LEGEND_ROWS_MAX];
    int x, y;
    layout(c->view, &lo);
    hw_panel(c, lo.panel);
    title_text(m, text, sizeof text);
    hw_text_lines(c, lo.title, lo.font, text, 2, hw_color(c, HW_COL_TITLE));

    const char *why = empty_reason(m);
    int reading = reads_cell(m, &lo);
    if (why) {
        hw_fill(c, lo.map, hw_color(c, HW_COL_FIELD));
        hw_text_box(c, hw_rect_inset(lo.map, 8, lo.map.h / 4), HW_FONT_8, why, 2,
                    hw_color(c, HW_COL_TEXT_WARN));
    } else {
        draw_map(m, c, &lo);
        if (read_cell(m, c->view, &x, &y))
            readout_text(m, x, y, text, sizeof text);
        else
            snprintf(text, sizeof text, "%s", lo.roomy ? host_text("mapview.point",
                     "Point at the map or click a cell to read it.") :
                     host_text("mapview.point.short", "Point at a cell to read it."));
        const char *rest = text;
        const HwSay *say = c->say;
        hw_say(c, HW_SAY_TEXT, text);   /* in one piece, wherever it is drawn */
        c->say = NULL;
        if (reading) {                  /* the last lines go below the map */
            HwRect r = lo.layers;
            HwLine line;
            r.h = (lo.legend.y + lo.legend.h - r.y) / 9 * 9;
            for (int k = 0; k < r.h / 9; k++) hw_text_next_line(&rest, r.w / HW_FONT_W, &line);
            char first[sizeof text];
            snprintf(first, sizeof first, "%.*s", (int)(rest - text), text);
            hw_text_lines(c, r, HW_FONT_8, first, 1, hw_color(c, HW_COL_TEXT));
        }
        hw_text_lines(c, lo.readout, HW_FONT_8, rest, 1, hw_color(c, HW_COL_TEXT));
        c->say = say;
    }
    if (m->area == MAPVIEW_MAP)
        hw_say(c, HW_SAY_FOCUS, host_text("mapview.map", "Map"));
    else if (m->area == MAPVIEW_LEGEND)
        hw_say(c, HW_SAY_FOCUS, host_text("mapview.legend", "Legend"));
    else if (m->area == MAPVIEW_LAYERS && (!m->sampled || reading))
        hw_say(c, HW_SAY_FOCUS, host_text("mapview.layers", "Layers"));
    if (m->area == MAPVIEW_MAP)
        hw_focus_ring(c, lo.map, hw_color(c, HW_COL_BUTTON_BORDER_FOCUS));
    int rows = lists_layout(m, &lo, &layers, &legend, row);
    if (m->sampled && !reading) draw_layers(m, c, &lo, &layers);
    else if (m->area == MAPVIEW_LAYERS) hw_focus_ring(c, lo.layers, 0);
    if (m->loaded && !reading) draw_legend(m, c, &lo, &legend, row);
    else if (m->area == MAPVIEW_LEGEND) hw_focus_ring(c, lo.legend, 0);

    for (int i = MAPVIEW_ZOOM_IN; i <= MAPVIEW_CLOSE; i++) {
        int off = i != MAPVIEW_CLOSE &&
                  (why || (i == MAPVIEW_ZOOM_IN && m->zoom >= MAPVIEW_ZOOM_MAX) ||
                   (i == MAPVIEW_ZOOM_OUT && m->zoom <= 0));
        hw_button(c, lo.button[i], button_text(i, lo.roomy),
                  (m->area == i ? HW_FOCUSED : 0) |
                  (m->hover_button == i ? HW_HOVERED : 0) | (off ? HW_DISABLED : 0));
    }
    const char *line = m->waiting && m->sampled
        ? host_text("mapview.stale", "Waiting for the game; the map is not current.")
        : !lo.roomy
        ? reading ?
          host_text("mapview.hint_small_map", "Arrows choose a cell  Tab lists") :
          host_text("mapview.hint_small", "Tab next  +/- zoom  Esc close")
        : m->area == MAPVIEW_MAP
        ? host_text("mapview.hint_map",
                    "Arrows choose a cell  PgUp/PgDn zoom  Home fit  Tab next")
        : host_text("mapview.hint",
                    "Up/Down layer  Wheel or +/- zoom  Drag to move  Tab next");
    if (m->hover_legend >= 0 && m->hover_legend < rows &&
        row[m->hover_legend].cls >= 0)          /* the list may cut it short */
        line = m->grid.cls[row[m->hover_legend].cls].text;
    hw_text_lines(c, lo.status, lo.font, m->status[0] ? m->status : line, 2,
            hw_color(c, !m->status[0] ? m->waiting ? HW_COL_TEXT_WARN : HW_COL_TEXT_MUTED :
                     m->status_is_error ? HW_COL_TEXT_ERROR : HW_COL_TEXT_OK));
}

/* ---- export ------------------------------------------------------------- */

uint8_t *mapview_image(const MapView *m, int *w, int *h)
{
    HwSurface s = { NULL, 0, 0, 0 }, map = { NULL, 0, 0, 0 };
    HwRect r = { MAPVIEW_PNG_X / PNG_SCALE, MAPVIEW_PNG_Y / PNG_SCALE,
                 GUEST_GRID_W * MAPVIEW_PNG_CELL / PNG_SCALE,
                 GUEST_GRID_H_CELLS * MAPVIEW_PNG_CELL / PNG_SCALE };
    LegendRow row[LEGEND_ROWS_MAX];
    char text[320];
    HwCtx c;
    if (!m->loaded) return NULL;
    int rows = legend_rows(m, PNG_SIDE, row);
    HwView v = { r.x + r.w + 12 + PNG_SIDE + 12, r.y + imax(r.h, rows * 12) + 12,
                 PNG_SCALE };
    *w = v.w * PNG_SCALE;
    *h = v.h * PNG_SCALE;
    const HwTheme *theme = hw_theme_default();          /* also in high contrast */
    MapProjection p = project(r.w * PNG_SCALE, r.h * PNG_SCALE, 0, 0, 0);
    uint8_t *rgb = (uint8_t *)calloc((size_t)*w * (size_t)*h, 3);
    if (!rgb || hw_surface_resize(&s, *w, *h) != 0 ||
        draw_picture(&m->grid, &map, &p, theme, PNG_SCALE, m->show_grid) != 0) {
        free(rgb);
        hw_surface_free(&s);
        hw_surface_free(&map);
        return NULL;
    }
    hw_ctx_init(&c, &s, theme, v);
    hw_surface_clear(&s, hw_color(&c, HW_COL_PANEL) | 0xFF000000u);
    title_text(m, text, sizeof text);
    hw_text(&c, r.x, 10, HW_FONT_16, text, (v.w - r.x) / HW_FONT_W,
            hw_color(&c, HW_COL_TITLE));
    blit(&c, r, &map);
    if (m->show_grid) draw_axes(&c, r, &p);
    HwRect side = { r.x + r.w + 12, r.y, PNG_SIDE, 11 };
    for (int i = 0; i < rows; i++, side.y += 12) draw_legend_row(m, &c, side, &row[i]);
    hw_surface_composite_rgb24(&s, rgb);
    hw_surface_free(&s);
    hw_surface_free(&map);
    return rgb;
}

static void set_status(MapView *m, int error, const char *text)
{
    snprintf(m->status, sizeof m->status, "%s", text);
    m->status_is_error = error;
}

static void log_line(const MapView *m, const char *what, const char *text)
{
    char line[360];
    if (!m->host.log) return;
    snprintf(line, sizeof line, "[UI] map view %s%s", what, text);
    m->host.log(m->host.user, line);
}

static void export_png(MapView *m)
{
    char path[260] = "", err[300] = "", line[360];
    const char *why = empty_reason(m);
    if (why) { set_status(m, 1, why); return; }
    if (export_dir_prepare(m->host.export_dir, m->host.game_dir, err,
                           sizeof err) != 0) {
        set_status(m, 1, err);
        log_line(m, "export refused: ", err);
        return;
    }
    int w = 0, h = 0, ok = 0;
    size_t len = 0;
    uint8_t *png = NULL, *rgb = mapview_image(m, &w, &h);
    if (!rgb || png_encode_rgb(rgb, w, h, &png, &len) != 0)
        snprintf(err, sizeof err, "%s",
                 host_text("mapview.no_memory", "out of memory"));
    else
        ok = export_file_write(m->host.export_dir, "map", "png", time(NULL), png,
                               len, path, sizeof path, err, sizeof err) == 0;
    free(rgb);
    free(png);
    snprintf(line, sizeof line, ok ? host_text("mapview.saved", "Saved %s")
                                   : host_text("mapview.failed", "Export failed: %s"),
             ok ? path : err);
    set_status(m, !ok, line);
    log_line(m, ok ? "export saved: " : "export failed: ", ok ? path : err);
}

/* ---- state -------------------------------------------------------------- */

static void rebuild(MapView *m)
{
    MapClassGrid old = m->grid;
    m->loaded = map_classes_build(m->mem, GUEST_MEM, map_layer_at(m->layer), &m->grid);
    if (memcmp(&old, &m->grid, sizeof old)) m->grid_seq++;
}

static void choose_layer(MapView *m, int layer)
{
    if (layer == m->layer) return;
    m->layer = layer;
    m->status[0] = '\0';
    m->legend.scroll.offset = 0;
    if (!m->sampled) return;
    rebuild(m);
    log_line(m, "layer=", m->grid.title);
}

static void reset_view(MapView *m)
{
    m->zoom = m->dragging = 0;
    m->left = m->top = 0;
    m->sel_x = m->sel_y = -1;
}

/* Forget the part of left and top that the projection had to limit. */
static MapProjection settle(MapView *m, HwView v, const Layout *lo)
{
    MapProjection p = page_projection(m, v, lo);
    m->left = cell_fp(&p, 0, imax(0, p.ox));
    m->top = cell_fp(&p, 0, imax(0, p.oy));
    return p;
}

/* Zoom by steps, keeping what is at logical x, y where it is. */
static void zoom_at(MapView *m, HwView v, int steps, int x, int y)
{
    Layout lo;
    int zoom = imax(0, imin(m->zoom + steps, MAPVIEW_ZOOM_MAX));
    if (zoom == m->zoom) return;
    layout(v, &lo);
    MapProjection p = page_projection(m, v, &lo);
    int px = (x - lo.map.x) * v.scale + v.scale / 2;
    int py = (y - lo.map.y) * v.scale + v.scale / 2;
    int64_t cx = cell_fp(&p, px, p.ox), cy = cell_fp(&p, py, p.oy);
    m->zoom = zoom;
    p = page_projection(m, v, &lo);
    m->left = cx - cell_fp(&p, px, 0);
    m->top = cy - cell_fp(&p, py, 0);
    settle(m, v, &lo);
}

/* Scroll just enough to show the chosen cell. */
static void show_cell(MapView *m, const MapProjection *p)
{
    int64_t w = cell_fp(p, p->w, 0), h = cell_fp(p, p->h, 0);
    int64_t x = (int64_t)m->sel_x * ONE, y = (int64_t)m->sel_y * ONE;
    if (x + ONE > m->left + w) m->left = x + ONE - w;
    if (x < m->left) m->left = x;
    if (y + ONE > m->top + h) m->top = y + ONE - h;
    if (y < m->top) m->top = y;
}

/* By keyboard or button: around the chosen cell if it is in view, else around
 * the middle. */
static void zoom_step(MapView *m, HwView v, int steps)
{
    int x, y;
    Layout lo;
    layout(v, &lo);
    int cell = m->sel_x >= 0 && mapview_cell_pos(m, v, m->sel_x, m->sel_y, &x, &y);
    if (!cell) {
        x = lo.map.x + lo.map.w / 2;
        y = lo.map.y + lo.map.h / 2;
    }
    zoom_at(m, v, steps, x, y);
    if (cell) {
        MapProjection p = page_projection(m, v, &lo);
        show_cell(m, &p);
    }
}

static void move_cell(MapView *m, HwView v, int dx, int dy)
{
    Layout lo;
    layout(v, &lo);
    MapProjection p = settle(m, v, &lo);
    if (m->sel_x < 0) {         /* start in the middle of the view */
        m->sel_x = imax(0, cell_at(&p, p.w / 2, p.ox, GUEST_GRID_W));
        m->sel_y = imax(0, cell_at(&p, p.h / 2, p.oy, GUEST_GRID_H_CELLS));
    } else {
        m->sel_x = imax(0, imin(m->sel_x + dx, GUEST_GRID_W - 1));
        m->sel_y = imax(0, imin(m->sel_y + dy, GUEST_GRID_H_CELLS - 1));
    }
    m->ptr_x = -1;              /* read the chosen cell, not the pointer's */
    show_cell(m, &p);
}

static int activate(MapView *m, HwView v)
{
    if (m->area == MAPVIEW_CLOSE) return host_pages_close(m->pages, HOST_PAGE_MAPVIEW);
    if (m->area == MAPVIEW_PNG) {
        export_png(m);
        return HOST_UI_EVENT_HANDLED;
    }
    if (empty_reason(m)) return HOST_UI_EVENT_HANDLED;
    switch (m->area) {
    case MAPVIEW_ZOOM_IN:  zoom_step(m, v, 1); break;
    case MAPVIEW_ZOOM_OUT: zoom_step(m, v, -1); break;
    case MAPVIEW_FIT:      zoom_step(m, v, -MAPVIEW_ZOOM_MAX); break;
    case MAPVIEW_GRID:     m->show_grid ^= 1; break;
    default: break;
    }
    return HOST_UI_EVENT_HANDLED;
}

/* ---- input -------------------------------------------------------------- */

static void page_open(void *user)
{
    MapView *m = (MapView *)user;
    m->sampled = m->loaded = m->waiting = 0;    /* never show an earlier copy */
    memset(&m->state, 0, sizeof m->state);
    memset(&m->grid, 0, sizeof m->grid);
    m->grid_seq++;
    reset_view(m);
    m->ptr_x = m->ptr_y = -1;
    m->hover_layer = m->hover_legend = m->hover_button = -1;
    m->layers.scroll.offset = m->legend.scroll.offset = 0;
    m->area = MAPVIEW_LAYERS;
    m->status[0] = '\0';
    m->mem = (uint8_t *)malloc(GUEST_MEM);
    if (!m->mem)
        set_status(m, 1, host_text("mapview.no_memory", "out of memory"));
    if (m->host.active) m->host.active(m->host.user, 1);
}

static void page_close(void *user)
{
    MapView *m = (MapView *)user;
    if (m->host.active) m->host.active(m->host.user, 0);
    free(m->mem);
    m->mem = NULL;
    m->sampled = m->loaded = 0;
    hw_surface_free(&m->picture);
}

static void map_key(MapView *m, HostUiKey key, HwView v)
{
    switch (key) {
    case HOST_UI_KEY_LEFT:      move_cell(m, v, -1, 0); break;
    case HOST_UI_KEY_RIGHT:     move_cell(m, v, 1, 0); break;
    case HOST_UI_KEY_UP:        move_cell(m, v, 0, -1); break;
    case HOST_UI_KEY_DOWN:      move_cell(m, v, 0, 1); break;
    case HOST_UI_KEY_PAGE_UP:   zoom_step(m, v, 1); break;
    case HOST_UI_KEY_PAGE_DOWN: zoom_step(m, v, -1); break;
    case HOST_UI_KEY_HOME:      zoom_step(m, v, -MAPVIEW_ZOOM_MAX); break;
    default: break;
    }
}

static int page_key(void *user, HostUiKey key, unsigned mods, HwView v)
{
    MapView *m = (MapView *)user;
    Layout lo;
    LegendRow row[LEGEND_ROWS_MAX];
    HwList layers, legend;
    (void)mods;
    if (key == HOST_UI_KEY_ESCAPE || key == HOST_UI_KEY_F9)
        return HOST_UI_EVENT_IGNORED;           /* closes the page */
    if (m->dragging) return HOST_UI_EVENT_HANDLED;      /* one hand at a time */
    if (key == HOST_UI_KEY_TAB || key == HOST_UI_KEY_BACKTAB) {
        m->area = (m->area + (key == HOST_UI_KEY_TAB ? 1 : MAPVIEW_AREAS - 1)) %
                  MAPVIEW_AREAS;
        return HOST_UI_EVENT_HANDLED;
    }
    layout(v, &lo);
    lists_layout(m, &lo, &layers, &legend, row);
    m->layers = layers;
    m->legend = legend;
    if (m->area == MAPVIEW_MAP) {
        if (!empty_reason(m)) map_key(m, key, v);
    } else if (m->area == MAPVIEW_LEGEND) {
        hw_scroll_key(&m->legend.scroll, key, ROW_H);
    } else if (m->area == MAPVIEW_LAYERS) {
        int layer = m->layer;
        if (hw_list_key(&m->layers, &layer, key)) choose_layer(m, layer);
    } else if (key == HOST_UI_KEY_ENTER || key == HOST_UI_KEY_SPACE) {
        return activate(m, v);
    } else if (key == HOST_UI_KEY_LEFT && m->area > MAPVIEW_ZOOM_IN) {
        m->area--;
    } else if (key == HOST_UI_KEY_RIGHT && m->area < MAPVIEW_CLOSE) {
        m->area++;
    }
    return HOST_UI_EVENT_HANDLED;
}

static int page_char(void *user, uint32_t cp)
{
    MapView *m = (MapView *)user;
    HwView v = host_pages_view(m->pages);
    if (m->dragging || empty_reason(m)) return HOST_UI_EVENT_HANDLED;
    if (cp == '+' || cp == '=') zoom_step(m, v, 1);
    if (cp == '-') zoom_step(m, v, -1);
    if (cp == '0') zoom_step(m, v, -MAPVIEW_ZOOM_MAX);
    if (cp == 'g' || cp == 'G') m->show_grid ^= 1;
    return HOST_UI_EVENT_HANDLED;
}

static void drag_event(MapView *m, HwView v, const Layout *lo, const HwMouse *e)
{
    int dx = e->x - m->drag_x, dy = e->y - m->drag_y, x, y;
    if (e->type != HW_MOUSE_MOVE && e->type != HW_MOUSE_UP) return;
    if (abs(dx) > 2 || abs(dy) > 2) m->moved = 1;
    if (m->moved) {
        MapProjection p = page_projection(m, v, lo);
        m->left = m->drag_left - cell_fp(&p, dx * v.scale, 0);
        m->top = m->drag_top - cell_fp(&p, dy * v.scale, 0);
    }
    if (e->type != HW_MOUSE_UP || e->button != 0) return;
    m->dragging = 0;
    settle(m, v, lo);
    if (!m->moved && mapview_pick(m, v, m->drag_x, m->drag_y, &x, &y)) {
        m->sel_x = x;
        m->sel_y = y;
    }
}

static int page_mouse(void *user, const HwMouse *e, HwView v)
{
    MapView *m = (MapView *)user;
    Layout lo;
    LegendRow row[LEGEND_ROWS_MAX];
    HwList layers, legend;
    layout(v, &lo);
    lists_layout(m, &lo, &layers, &legend, row);
    m->layers = layers;
    m->legend = legend;
    m->ptr_x = e->x;
    m->ptr_y = e->y;
    m->ptr_view = v;
    if (m->dragging) {
        drag_event(m, v, &lo, e);
        return HOST_UI_EVENT_HANDLED;
    }
    int reading = reads_cell(m, &lo);
    if (!reading && (hw_list_mouse(&m->layers, e) || hw_list_mouse(&m->legend, e)))
        return HOST_UI_EVENT_HANDLED;
    int list_x = lo.layers.x;
    m->hover_layer = m->sampled && !reading ? hw_list_hit(&m->layers, e->x, e->y) : -1;
    m->hover_legend = reading ? -1 : hw_list_hit(&m->legend, e->x, e->y);
    m->hover_button = -1;
    for (int i = MAPVIEW_ZOOM_IN; i <= MAPVIEW_CLOSE; i++)
        if (hw_rect_contains(&lo.button[i], e->x, e->y)) m->hover_button = i;
    int on_map = !empty_reason(m) && hw_rect_contains(&lo.map, e->x, e->y);
    if (e->type == HW_MOUSE_WHEEL && on_map) zoom_at(m, v, e->wheel, e->x, e->y);
    if (e->type != HW_MOUSE_DOWN || e->button != 0) return HOST_UI_EVENT_HANDLED;
    if (m->hover_button >= 0) {
        m->area = m->hover_button;
        return activate(m, v);
    }
    if (reading && e->x >= list_x) {
        m->area = MAPVIEW_LAYERS;               /* the lists are back */
    } else if (m->hover_layer >= 0) {
        m->area = MAPVIEW_LAYERS;
        choose_layer(m, m->hover_layer);
    } else if (on_map) {
        settle(m, v, &lo);
        m->area = MAPVIEW_MAP;
        m->status[0] = '\0';
        m->dragging = 1;
        m->moved = 0;
        m->drag_x = e->x;
        m->drag_y = e->y;
        m->drag_left = m->left;
        m->drag_top = m->top;
    }
    return HOST_UI_EVENT_HANDLED;
}

static const HostPageDef g_page = {
    HOST_PAGE_MAPVIEW, HOST_PAGE_MODAL,
    page_open, page_close, page_render, page_key, page_char, page_mouse
};

/* ---- public ------------------------------------------------------------- */

int mapview_init(MapView *m, const MapViewHost *host, HostPages *pages)
{
    memset(m, 0, sizeof *m);
    if (host) m->host = *host;
    if (!m->host.export_dir) m->host.export_dir = ".";
    m->pages = pages;
    m->show_grid = 1;
    reset_view(m);
    return host_pages_register(pages, &g_page, m);
}

int mapview_sample(MapView *m, const uint8_t *mem, size_t mem_size)
{
    GuestState s;
    if (!m->mem || !mem || mem_size < GUEST_MEM) return 0;
    guest_state_read(mem, mem_size, &s);
    /* Every step moves the clock; the grids catch a load at the same date. */
    if (m->sampled && guest_state_equal(&s, &m->state) &&
        guest_grid_equal(mem, m->mem, GUEST_MEM)) return 0;
    if (!m->sampled) {
        /* Start with the layer the game's Map window shows. */
        int layer = GUEST_LAYER_TERRAIN;
        guest_map_view_layer(mem, mem_size, GUEST_VIEW_MAP, &layer);
        for (int i = 0; i < map_layer_count(); i++)
            if (map_layer_at(i) == layer) m->layer = i;
    } else if (!guest_state_same_planet(&m->state, &s)) {
        reset_view(m);
        m->status[0] = '\0';
    }
    memcpy(m->mem, mem, GUEST_MEM);
    m->state = s;
    m->sampled = 1;
    rebuild(m);
    host_pages_invalidate(m->pages);
    return 1;
}

void mapview_set_waiting(MapView *m, int on)
{
    if (!m->mem || m->waiting == on) return;
    m->waiting = on;
    if (on) m->status[0] = '\0';         /* an older message would hide it */
    host_pages_invalidate(m->pages);
}

int mapview_button_rect(HwView v, int area, HwRect *out)
{
    Layout lo;
    if (area < MAPVIEW_ZOOM_IN || area > MAPVIEW_CLOSE) return 0;
    layout(v, &lo);
    *out = lo.button[area];
    return 1;
}

int mapview_layer_rect(const MapView *m, HwView v, int row, HwRect *out)
{
    Layout lo;
    layout(v, &lo);
    HwList l = m->layers;
    hw_list_layout(&l, lo.layers, map_layer_count(), ROW_H);
    return hw_list_row(&l, row, out);
}

HwRect mapview_map_rect(HwView v)
{
    Layout lo;
    layout(v, &lo);
    return lo.map;
}

int mapview_cell_pos(const MapView *m, HwView v, int cx, int cy, int *x, int *y)
{
    Layout lo;
    layout(v, &lo);
    MapProjection p = page_projection(m, v, &lo);
    int px = (edge_px(&p, cx, p.ox) + edge_px(&p, cx + 1, p.ox) - 1) / 2;
    int py = (edge_px(&p, cy, p.oy) + edge_px(&p, cy + 1, p.oy) - 1) / 2;
    if (px < 0 || py < 0 || px >= p.w || py >= p.h) return 0;
    *x = lo.map.x + px / v.scale;
    *y = lo.map.y + py / v.scale;
    return 1;
}

int mapview_pick(const MapView *m, HwView v, int x, int y, int *cx, int *cy)
{
    Layout lo;
    layout(v, &lo);
    if (!m->loaded || !hw_rect_contains(&lo.map, x, y)) return 0;
    MapProjection p = page_projection(m, v, &lo);
    /* The middle of the logical px the pointer is on. */
    *cx = cell_at(&p, (x - lo.map.x) * v.scale + v.scale / 2, p.ox, GUEST_GRID_W);
    *cy = cell_at(&p, (y - lo.map.y) * v.scale + v.scale / 2, p.oy,
                  GUEST_GRID_H_CELLS);
    return *cx >= 0 && *cy >= 0;
}
