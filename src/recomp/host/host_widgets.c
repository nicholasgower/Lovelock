/*
 * host_widgets.c - drawing, text and widgets for host overlays.
 * See host_widgets.h and docs/OVERLAY.md.
 */
#include "host_widgets.h"
#include "../bios_font.h"
#include "../keymap.h"
#include <stdlib.h>
#include <string.h>

static int hw_min(int a, int b) { return a < b ? a : b; }
static int hw_max(int a, int b) { return a > b ? a : b; }
static int hw_clamp(int v, int lo, int hi) { return hw_max(lo, hw_min(v, hi)); }

int hw_rect_contains(const HwRect *r, int x, int y)
{
    return r && x >= r->x && y >= r->y && x < r->x + r->w && y < r->y + r->h;
}

HwRect hw_rect_intersect(HwRect a, HwRect b)
{
    HwRect r;
    r.x = hw_max(a.x, b.x);
    r.y = hw_max(a.y, b.y);
    r.w = hw_max(0, hw_min(a.x + a.w, b.x + b.w) - r.x);
    r.h = hw_max(0, hw_min(a.y + a.h, b.y + b.h) - r.y);
    return r;
}

HwRect hw_rect_inset(HwRect r, int dx, int dy)
{
    r.x += dx;
    r.y += dy;
    r.w = hw_max(0, r.w - 2 * dx);
    r.h = hw_max(0, r.h - 2 * dy);
    return r;
}

/* ---- surface ------------------------------------------------------------ */

int hw_surface_resize(HwSurface *s, int w, int h)
{
    if (!s || w <= 0 || h <= 0 || w > HW_SURFACE_MAX_DIM ||
        h > HW_SURFACE_MAX_DIM) return -1;
    size_t n = (size_t)w * (size_t)h;
    if (n > s->cap) {
        uint32_t *np = (uint32_t *)malloc(n * sizeof *np);
        if (!np) return -1;
        free(s->px);
        s->px = np;
        s->cap = n;
    }
    s->w = w;
    s->h = h;
    return 0;
}

void hw_surface_free(HwSurface *s)
{
    if (!s) return;
    free(s->px);
    memset(s, 0, sizeof *s);
}

void hw_surface_clear(HwSurface *s, uint32_t argb)
{
    if (!s || !s->px) return;
    size_t n = (size_t)s->w * (size_t)s->h;
    for (size_t i = 0; i < n; i++) s->px[i] = argb;
}

/* Source-over for straight alpha. */
static uint32_t hw_over(uint32_t dst, uint32_t src)
{
    unsigned sa = src >> 24, da = dst >> 24;
    if (sa == 255 || da == 0) return src;
    if (sa == 0) return dst;
    unsigned oa = sa * 255 + da * (255 - sa);   /* alpha * 255 */
    uint32_t out = ((oa + 127) / 255) << 24;
    for (int sh = 0; sh <= 16; sh += 8) {
        unsigned sc = (src >> sh) & 0xFF, dc = (dst >> sh) & 0xFF;
        unsigned v = (sc * sa * 255 + dc * da * (255 - sa) + oa / 2) / oa;
        out |= (uint32_t)v << sh;
    }
    return out;
}

void hw_surface_composite_rgb24(const HwSurface *s, uint8_t *rgb)
{
    if (!s || !s->px || !rgb) return;
    size_t n = (size_t)s->w * (size_t)s->h;
    for (size_t i = 0; i < n; i++, rgb += 3) {
        uint32_t p = s->px[i];
        unsigned a = p >> 24, ia = 255 - a;
        if (!a) continue;
        rgb[0] = (uint8_t)((((p >> 16) & 0xFF) * a + rgb[0] * ia + 127) / 255);
        rgb[1] = (uint8_t)((((p >> 8) & 0xFF) * a + rgb[1] * ia + 127) / 255);
        rgb[2] = (uint8_t)(((p & 0xFF) * a + rgb[2] * ia + 127) / 255);
    }
}

void hw_surface_premultiply(const HwSurface *s, uint32_t *dst)
{
    if (!s || !s->px || !dst) return;
    size_t n = (size_t)s->w * (size_t)s->h;
    for (size_t i = 0; i < n; i++) {
        uint32_t p = s->px[i];
        unsigned a = p >> 24;
        if (a == 255) { dst[i] = p; continue; }
        uint32_t r = (((p >> 16) & 0xFF) * a + 127) / 255;
        uint32_t g = (((p >> 8) & 0xFF) * a + 127) / 255;
        uint32_t b = ((p & 0xFF) * a + 127) / 255;
        dst[i] = ((uint32_t)a << 24) | (r << 16) | (g << 8) | b;
    }
}

/* ---- theme -------------------------------------------------------------- */

#define HW_COLORS_DEFAULT { \
    0x8C000000u,    /* DIM */                                              \
    0xF4121628u,    /* PANEL */                                            \
    0xFF7896D2u,    /* PANEL_BORDER */                                     \
    0xFFFFFFFFu,    /* TITLE */                                            \
    0xFFD7E1F0u,    /* TEXT */                                             \
    0xFF9BAAC3u,    /* TEXT_MUTED */                                       \
    0xFF919BAFu,    /* TEXT_DISABLED */                                    \
    0xFFB4E1FFu,    /* TEXT_VALUE */                                       \
    0xFFA0EBFFu,    /* TEXT_ACTION */                                      \
    0xFFFFD75Au,    /* TEXT_WARN */                                        \
    0xFFFF8282u,    /* TEXT_ERROR */                                       \
    0xFF82E696u,    /* TEXT_OK */                                          \
    0xFFFFFFFFu,    /* TEXT_SELECTED */                                    \
    0xFFBEC8DCu,    /* TEXT_SELECTED_DISABLED */                           \
    0xFF2D5096u,    /* SELECTION */                                        \
    0xFF96BEFAu,    /* SELECTION_BORDER */                                 \
    0xB4202E4Eu,    /* HOVER */                                            \
    0xFF233764u,    /* BUTTON */                                           \
    0xFF2D5096u,    /* BUTTON_FOCUS */                                     \
    0xFF6E8CC8u,    /* BUTTON_BORDER */                                    \
    0xFFB4DCFFu,    /* BUTTON_BORDER_FOCUS */                              \
    0xFF1A2036u,    /* BUTTON_DISABLED */                                  \
    0xFF080A14u,    /* FIELD */                                            \
    0xFF82AAE6u,    /* FIELD_BORDER */                                     \
    0xFFB4E6FFu,    /* CARET */                                            \
    0xFF0C1020u,    /* SCROLL_TRACK */                                     \
    0xFF7896D2u,    /* SCROLL_THUMB */                                     \
    0xFF26304Cu,    /* TOOLTIP */                                          \
    0xFF96BEFAu,    /* TOOLTIP_BORDER */                                   \
    0xFF323C5Au,    /* CHART_GRID */                                       \
    0xFFE69F00u,    /* SERIES_1..8: Okabe-Ito, lightened */                \
    0xFF56B4E9u,                                                           \
    0xFF2FC79Au,                                                           \
    0xFFF0E442u,                                                           \
    0xFF7D9BFFu,                                                           \
    0xFFFF7F50u,                                                           \
    0xFFE08FC0u,                                                           \
    0xFFE6E6E6u,                                                           \
}

/* Every text color is at least 7:1 on every background it is drawn on, borders
 * and focus marks at least 3:1; tools/host_tests/widgets_test.c checks both. */
#define HW_COLORS_HIGH { \
    0xD8000000u,    /* DIM */                                              \
    0xFF000000u,    /* PANEL */                                            \
    0xFFFFFFFFu,    /* PANEL_BORDER */                                     \
    0xFFFFFFFFu,    /* TITLE */                                            \
    0xFFFFFFFFu,    /* TEXT */                                             \
    0xFFE0E0E0u,    /* TEXT_MUTED */                                       \
    0xFFBEBEBEu,    /* TEXT_DISABLED */                                    \
    0xFF9FE8FFu,    /* TEXT_VALUE */                                       \
    0xFF9FE8FFu,    /* TEXT_ACTION */                                      \
    0xFFFFE000u,    /* TEXT_WARN */                                        \
    0xFFFFB0A8u,    /* TEXT_ERROR */                                       \
    0xFF80FF90u,    /* TEXT_OK */                                          \
    0xFFFFFFFFu,    /* TEXT_SELECTED */                                    \
    0xFFD0D0D0u,    /* TEXT_SELECTED_DISABLED */                           \
    0xFF00307Au,    /* SELECTION */                                        \
    0xFFFFE000u,    /* SELECTION_BORDER */                                 \
    0xFF303030u,    /* HOVER */                                            \
    0xFF101010u,    /* BUTTON */                                           \
    0xFF00307Au,    /* BUTTON_FOCUS */                                     \
    0xFFFFFFFFu,    /* BUTTON_BORDER */                                    \
    0xFFFFE000u,    /* BUTTON_BORDER_FOCUS */                              \
    0xFF000000u,    /* BUTTON_DISABLED */                                  \
    0xFF000000u,    /* FIELD */                                            \
    0xFFFFE000u,    /* FIELD_BORDER */                                     \
    0xFFFFE000u,    /* CARET */                                            \
    0xFF202020u,    /* SCROLL_TRACK */                                     \
    0xFFFFFFFFu,    /* SCROLL_THUMB */                                     \
    0xFF000000u,    /* TOOLTIP */                                          \
    0xFFFFFFFFu,    /* TOOLTIP_BORDER */                                   \
    0xFF454545u,    /* CHART_GRID */                                       \
    0xFFFFB000u,    /* SERIES_1..8: the same hues, lighter */              \
    0xFF66CCFFu,                                                           \
    0xFF40E0B0u,                                                           \
    0xFFFFF150u,                                                           \
    0xFFA9BCFFu,                                                           \
    0xFFFF9A78u,                                                           \
    0xFFFFA6D8u,                                                           \
    0xFFFFFFFFu,                                                           \
}

/* [high contrast][large text] */
static const HwTheme g_themes[2][2] = {
    { { HW_COLORS_DEFAULT, 0, 0 }, { HW_COLORS_DEFAULT, 1, 0 } },
    { { HW_COLORS_HIGH, 0, 1 }, { HW_COLORS_HIGH, 1, 1 } },
};

const HwTheme *hw_theme_default(void) { return &g_themes[0][0]; }

const HwTheme *hw_theme(int high_contrast, int large_text)
{
    return &g_themes[high_contrast != 0][large_text != 0];
}

/* ---- view and context --------------------------------------------------- */

int hw_auto_scale(int client_w, int client_h, int forced)
{
    int s;
    if (forced > 0) {
        s = hw_min(client_w / 320, client_h / 200);
        s = hw_min(s, forced);
    } else {
        s = hw_min(client_w / 640, client_h / 350);
    }
    return hw_clamp(s, 1, 32);
}

HwView hw_view_for_client(int client_w, int client_h, int forced_scale)
{
    HwView v;
    v.scale = hw_auto_scale(client_w, client_h, forced_scale);
    v.w = hw_max(1, client_w / v.scale);
    v.h = hw_max(1, client_h / v.scale);
    return v;
}

HwView hw_view_for_theme(const HwTheme *theme, int client_w, int client_h)
{
    HwView v = hw_view_for_client(client_w, client_h, 0);
    int large = hw_min(client_w / HW_VIEW_MIN_W, client_h / HW_VIEW_MIN_H);
    if (theme && theme->large_text && large > v.scale) {
        v.scale = hw_min(large, 32);
        v.w = client_w / v.scale;
        v.h = client_h / v.scale;
    }
    return v;
}

void hw_ctx_init(HwCtx *c, HwSurface *s, const HwTheme *theme, HwView view)
{
    memset(c, 0, sizeof *c);
    c->surface = s;
    c->theme = theme ? theme : hw_theme_default();
    c->view = view;
    c->clip.w = view.w;
    c->clip.h = view.h;
}

static void hw_tell(HwCtx *c, HwSayKind kind, HwRect r, const char *text,
                    unsigned flags)
{
    if (c->say) c->say->add(c->say->user, kind, r, text ? text : "", flags);
}

void hw_say(HwCtx *c, HwSayKind kind, const char *text)
{
    HwRect none = { 0, 0, 0, 0 };
    hw_tell(c, kind, none, text, 0);
}

void hw_clip_push(HwCtx *c, HwRect r)
{
    /* Past the limit keep counting so pops stay balanced; the clip still
     * narrows, and is only restored exactly for the tracked levels. */
    if (c->clip_n < HW_CLIP_DEPTH) c->clip_stack[c->clip_n] = c->clip;
    c->clip_n++;
    c->clip = hw_rect_intersect(c->clip, r);
}

void hw_clip_pop(HwCtx *c)
{
    if (c->clip_n <= 0) return;
    c->clip_n--;
    if (c->clip_n < HW_CLIP_DEPTH) c->clip = c->clip_stack[c->clip_n];
}

uint32_t hw_color(const HwCtx *c, HwColor id)
{
    return (unsigned)id < HW_COL_COUNT ? c->theme->color[id] : 0xFFFF00FFu;
}

static void hw_audit(HwCtx *c, HwAuditKind kind, HwRect r, const char *text,
                     int bytes, int cut, uint32_t argb)
{
    if (c->audit) c->audit->event(c->audit->user, c, kind, r, text, bytes, cut, argb);
}

/* Fill in client px, already clipped to the surface. */
static void hw_fill_client(HwSurface *s, int x0, int y0, int x1, int y1,
                           uint32_t argb)
{
    x0 = hw_max(x0, 0);
    y0 = hw_max(y0, 0);
    x1 = hw_min(x1, s->w);
    y1 = hw_min(y1, s->h);
    unsigned a = argb >> 24;
    if (!a) return;
    uint32_t from = 0, to = argb;       /* hw_over(0, argb) == argb */
    for (int y = y0; y < y1; y++) {
        uint32_t *p = s->px + (size_t)y * (size_t)s->w;
        if (a == 255)
            for (int x = x0; x < x1; x++) p[x] = argb;
        else
            for (int x = x0; x < x1; x++) {
                /* Backgrounds are mostly flat, so reuse the last blend. */
                if (p[x] != from) { from = p[x]; to = hw_over(from, argb); }
                p[x] = to;
            }
    }
}

void hw_fill(HwCtx *c, HwRect r, uint32_t argb)
{
    if (!c->surface || !c->surface->px) return;
    r = hw_rect_intersect(r, c->clip);
    if (r.w <= 0 || r.h <= 0) return;
    int s = c->view.scale;
    hw_fill_client(c->surface, r.x * s, r.y * s, (r.x + r.w) * s,
                   (r.y + r.h) * s, argb);
}

void hw_frame(HwCtx *c, HwRect r, uint32_t argb)
{
    if (r.w <= 0 || r.h <= 0) return;
    HwRect e = { r.x, r.y, r.w, 1 };
    hw_fill(c, e, argb);
    if (r.h > 1) { e.y = r.y + r.h - 1; hw_fill(c, e, argb); }
    HwRect v = { r.x, r.y + 1, 1, r.h - 2 };
    hw_fill(c, v, argb);
    if (r.w > 1) { v.x = r.x + r.w - 1; hw_fill(c, v, argb); }
}

void hw_dim(HwCtx *c)
{
    if (!c->surface || !c->surface->px) return;
    hw_audit(c, HW_AUDIT_PAGE, c->clip, "", 0, 0, 0);
    hw_fill_client(c->surface, 0, 0, c->surface->w, c->surface->h,
                   hw_color(c, HW_COL_DIM));
}

/* ---- text --------------------------------------------------------------- */

HwFont hw_font_for_height(int h)
{
    if (h >= 16) return HW_FONT_16;
    if (h >= 14) return HW_FONT_14;
    return HW_FONT_8;
}

uint32_t hw_utf8_next(const char **s)
{
    const unsigned char *p = (const unsigned char *)*s;
    if (!*p) return 0;
    if (*p < 0x80) { (*s)++; return *p; }
    int n = *p >= 0xF0 ? 4 : *p >= 0xE0 ? 3 : 2;
    int got = 1;
    while (got < n && (p[got] & 0xC0) == 0x80) got++;
    uint32_t cp = got == n ? keymap_utf8_first(*s, (size_t)n) : 0;
    if (!cp || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        (*s)++;
        return 0xFFFD;
    }
    *s += n;
    return cp;
}

int hw_utf8_encode(uint32_t cp, char *out, size_t cap)
{
    int n = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    if (!cp || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF) ||
        cap < (size_t)n) return 0;
    if (n == 1) { out[0] = (char)cp; return 1; }
    static const unsigned char lead[5] = { 0, 0, 0xC0, 0xE0, 0xF0 };
    for (int i = n - 1; i > 0; i--) {
        out[i] = (char)(0x80 | (cp & 0x3F));
        cp >>= 6;
    }
    out[0] = (char)(lead[n] | cp);
    return n;
}

/* CP437 glyphs 0x01..0x1F and 0x7F, which keymap.h treats as control codes. */
static const uint16_t g_cp437_low[32] = {
    0x0000, 0x263A, 0x263B, 0x2665, 0x2666, 0x2663, 0x2660, 0x2022,
    0x25D8, 0x25CB, 0x25D9, 0x2642, 0x2640, 0x266A, 0x266B, 0x263C,
    0x25BA, 0x25C4, 0x2195, 0x203C, 0x00B6, 0x00A7, 0x25AC, 0x21A8,
    0x2191, 0x2193, 0x2192, 0x2190, 0x221F, 0x2194, 0x25B2, 0x25BC
};

size_t hw_cp437_to_utf8(const char *cp437, char *out, size_t cap)
{
    size_t n = 0;
    if (!out || !cap) return 0;
    for (const unsigned char *p = (const unsigned char *)cp437; p && *p; p++) {
        uint32_t cp = *p;
        if (*p < 0x20) {
            /* Keep line structure; other low codes are symbols. */
            if (*p != '\n' && *p != '\t' && *p != '\r') cp = g_cp437_low[*p];
        } else if (*p == 0x7F) {
            cp = 0x2302;
        } else if (*p == 0xFF) {
            cp = 0x00A0;
        } else if (*p >= 0x80) {
            cp = 0xFFFD;
            for (size_t i = 0; i < sizeof keymap_cp437_table /
                                   sizeof keymap_cp437_table[0]; i++)
                if (keymap_cp437_table[i].dos == *p) {
                    cp = keymap_cp437_table[i].cp;
                    break;
                }
        }
        int k = hw_utf8_encode(cp, out + n, cap - 1 - n);
        if (!k) break;
        n += (size_t)k;
    }
    out[n] = '\0';
    return n;
}

int hw_glyph_index(uint32_t cp)
{
    if (cp >= 0x20 && cp <= 0x7E) return (int)cp;
    if (cp == '\r') return HW_GLYPH_NONE;
    if (cp < 0x20 || (cp >= 0x7F && cp < 0xA0)) return HW_GLYPH_MISSING;
    if ((cp >= 0x0300 && cp <= 0x036F) || cp == 0x00AD ||
        (cp >= 0x200B && cp <= 0x200D) || cp == 0x2060 ||
        (cp >= 0xFE00 && cp <= 0xFE0F) || cp == 0xFEFF)
        return HW_GLYPH_NONE;
    if (cp == 0x2026) return HW_GLYPH_ELLIPSIS;
    if (cp == 0x2302) return 0x7F;
    if (cp == 0x00B7) return 0xFA;      /* keymap.h folds it to '*' */
    for (int i = 1; i < 32; i++)
        if (g_cp437_low[i] == cp) return i;
    if (cp == 0x00E3) return 'a';       /* the keymap has only their capitals */
    if (cp == 0x00F5) return 'o';
    if (cp == 0x00D7) return 'x';
    /* Exact CP437, then the closest base letter for the rest of Latin-1. */
    uint8_t dos = keymap_unicode_to_dos(cp);
    return dos && dos != '?' ? dos : HW_GLYPH_MISSING;
}

int hw_text_cols(const char *utf8)
{
    int n = 0;
    uint32_t cp;
    if (!utf8) return 0;
    while ((cp = hw_utf8_next(&utf8)) != 0)
        if (hw_glyph_index(cp) != HW_GLYPH_NONE) n++;
    return n;
}

int hw_text_next_line(const char **cursor, int max_cols, HwLine *out)
{
    const char *p = *cursor;
    if (!p || !*p) return 0;
    if (max_cols < 1) max_cols = 1;
    const char *start = p;
    const char *brk = NULL, *brk_next = NULL;   /* last run of spaces */
    int cols = 0, brk_cols = 0;
    out->start = start;
    for (;;) {
        const char *at = p;
        uint32_t cp = hw_utf8_next(&p);
        if (cp == 0 || cp == '\n') {
            out->bytes = (size_t)(at - start);
            out->cols = cols;
            *cursor = p;
            return 1;
        }
        if (cp == ' ' || cp == '\t') {
            if (!brk || brk_next != at) { brk = at; brk_cols = cols; }
            brk_next = p;
            /* A space may hang past the edge; the break swallows it. */
            if (cols < max_cols) cols++;
            continue;
        }
        if (hw_glyph_index(cp) == HW_GLYPH_NONE) continue;
        if (cols + 1 > max_cols) {
            if (brk && brk > start) {
                out->bytes = (size_t)(brk - start);
                out->cols = brk_cols;
                *cursor = brk_next;
            } else {
                out->bytes = (size_t)(at - start);
                out->cols = cols;
                *cursor = at;
            }
            return 1;
        }
        cols++;
    }
}

int hw_text_wrap_count(const char *utf8, int max_cols)
{
    int n = 0;
    HwLine line;
    while (hw_text_next_line(&utf8, max_cols, &line)) n++;
    return n;
}

const char *hw_text_pick(const char *text, const char *shorter, int cols)
{
    return hw_text_cols(text) <= cols ? text : shorter;
}

static void hw_glyph(HwCtx *c, int x, int y, HwFont font, int glyph,
                     uint32_t argb)
{
    int fh = (int)font;
    HwRect cell = { x, y, HW_FONT_W, fh };
    HwRect vis = hw_rect_intersect(cell, c->clip);
    if (vis.w <= 0 || vis.h <= 0 || !c->surface || !c->surface->px) return;
    uint8_t special[16];
    const uint8_t *bits = special;
    if (glyph >= 0) {
        const uint8_t *base = font == HW_FONT_16 ? bios_font_8x16 :
                              font == HW_FONT_14 ? bios_font_8x14 :
                                                   bios_font_8x8;
        bits = base + (size_t)(glyph & 0xFF) * (size_t)fh;
    } else {
        memset(special, 0, sizeof special);
        int base_row = font == HW_FONT_16 ? 11 : font == HW_FONT_14 ? 10 : 6;
        if (glyph == HW_GLYPH_ELLIPSIS) {
            special[base_row] = 0x92;
            if (fh > 8) special[base_row - 1] = 0x92;
        } else {
            int top = fh > 8 ? 2 : 0;
            for (int r = top; r <= base_row; r++)
                special[r] = (r == top || r == base_row) ? 0x7E : 0x42;
        }
    }
    int s = c->view.scale;
    for (int row = vis.y - y; row < vis.y - y + vis.h; row++) {
        unsigned b = bits[row];
        for (int col = vis.x - x; b && col < vis.x - x + vis.w; col++) {
            if (!(b & (0x80u >> col))) continue;
            int run = 1;
            while (col + run < vis.x - x + vis.w && (b & (0x80u >> (col + run))))
                run++;
            hw_fill_client(c->surface, (x + col) * s, (y + row) * s,
                           (x + col + run) * s, (y + row + 1) * s, argb);
            col += run;
        }
    }
}

/* Draw code points up to end (NULL = terminator), at most max_cols cells. */
static int hw_text_run(HwCtx *c, int x, int y, HwFont font, const char *p,
                       const char *end, int max_cols, uint32_t argb)
{
    int col = 0;
    while ((!end || p < end) && (max_cols < 0 || col < max_cols)) {
        uint32_t cp = hw_utf8_next(&p);
        if (!cp) break;
        int g = cp == '\t' ? ' ' : hw_glyph_index(cp);
        if (g == HW_GLYPH_NONE) continue;
        hw_glyph(c, x + col * HW_FONT_W, y, font, g, argb);
        col++;
    }
    return col;
}

int hw_text(HwCtx *c, int x, int y, HwFont font, const char *utf8,
            int max_cols, uint32_t argb)
{
    if (!utf8 || (max_cols == 0 && !c->audit)) return 0;
    if (c->audit) {
        int want = hw_text_cols(utf8);
        int cut = max_cols < 0 || want <= max_cols ? 0 : want - max_cols;
        HwRect r = { x, y, (want - cut) * HW_FONT_W, (int)font };
        if (want) hw_audit(c, HW_AUDIT_TEXT, r, utf8, (int)strlen(utf8), cut, argb);
    }
    if (max_cols == 0) return 0;
    HwRect at = { x, y, 0, (int)font };
    hw_tell(c, HW_SAY_TEXT, at, utf8, 0);
    if (max_cols < 0 || hw_text_cols(utf8) <= max_cols)
        return hw_text_run(c, x, y, font, utf8, NULL, max_cols, argb);
    int n = hw_text_run(c, x, y, font, utf8, NULL, max_cols - 1, argb);
    hw_glyph(c, x + n * HW_FONT_W, y, font, HW_GLYPH_ELLIPSIS, argb);
    return n + 1;
}

int hw_text_box(HwCtx *c, HwRect r, HwFont font, const char *utf8,
                int line_gap, uint32_t argb)
{
    int step = (int)font + line_gap, n = 0;
    HwLine line;
    hw_tell(c, HW_SAY_TEXT, r, utf8, 0);
    hw_clip_push(c, r);
    while (hw_text_next_line(&utf8, r.w / HW_FONT_W, &line)) {
        HwRect at = { r.x, r.y + n * step, line.cols * HW_FONT_W, (int)font };
        if (line.cols)
            hw_audit(c, HW_AUDIT_TEXT, at, line.start, (int)line.bytes, 0, argb);
        hw_text_run(c, r.x, r.y + n * step, font, line.start,
                    line.start + line.bytes, line.cols, argb);
        n++;
    }
    hw_clip_pop(c);
    return n ? n * step - line_gap : 0;
}

void hw_text_lines(HwCtx *c, HwRect r, HwFont font, const char *utf8,
                   int line_gap, uint32_t argb)
{
    int step = (int)font + line_gap, left = hw_max(1, (r.h + line_gap) / step);
    int cols = r.w / HW_FONT_W;
    HwLine line;
    const HwSay *say = c->say;
    hw_tell(c, HW_SAY_TEXT, r, utf8, 0);        /* all of it, also what is cut off */
    c->say = NULL;
    while (hw_text_next_line(&utf8, cols, &line)) {
        char text[512];
        size_t n = --left || !*utf8 ? line.bytes : strlen(line.start);
        n = n < sizeof text ? n : sizeof text - 1;
        memcpy(text, line.start, n);
        text[n] = '\0';
        for (size_t i = 0; i < n; i++) if (text[i] == '\n') text[i] = ' ';
        hw_text(c, r.x, r.y, font, text, cols, argb);
        r.y += step;
        if (!left) break;
    }
    c->say = say;
}

/* ---- focus order and hit-testing ---------------------------------------- */

void hw_items_init(HwItems *it, HwItem *storage, int cap)
{
    it->items = storage;
    it->cap = cap;
    it->n = 0;
}

int hw_items_add(HwItems *it, int id, HwRect rect, unsigned flags)
{
    if (it->n >= it->cap) return -1;
    HwItem *i = &it->items[it->n++];
    i->id = id;
    i->rect = rect;
    i->flags = flags;
    return 0;
}

int hw_items_hit(const HwItems *it, int x, int y)
{
    for (int i = it->n - 1; i >= 0; i--)
        if (!(it->items[i].flags & HW_DISABLED) &&
            hw_rect_contains(&it->items[i].rect, x, y))
            return it->items[i].id;
    return -1;
}

int hw_items_focus_step(const HwItems *it, int focus, int dir)
{
    dir = dir < 0 ? -1 : 1;
    int at = -1;
    for (int i = 0; i < it->n; i++)
        if (it->items[i].id == focus) { at = i; break; }
    if (at < 0) at = dir > 0 ? -1 : it->n;
    for (int k = 0; k < it->n; k++) {
        at += dir;
        if (at < 0) at = it->n - 1;
        if (at >= it->n) at = 0;
        if (!(it->items[at].flags & HW_DISABLED)) return it->items[at].id;
    }
    return -1;
}

int hw_focus_key(int *focus, int n, HostUiKey key)
{
    int step = key == HOST_UI_KEY_TAB || key == HOST_UI_KEY_RIGHT ? 1 : -1;
    if (key == HOST_UI_KEY_TAB || key == HOST_UI_KEY_BACKTAB)
        *focus = (*focus + 1 + step + n + 1) % (n + 1) - 1;
    else if (*focus >= 0 && (key == HOST_UI_KEY_LEFT || key == HOST_UI_KEY_RIGHT))
        *focus = hw_clamp(*focus + step, 0, n - 1);
    else
        return 0;
    return 1;
}

void hw_focus_ring(HwCtx *c, HwRect r, uint32_t argb)
{
    hw_audit(c, HW_AUDIT_FOCUS, r, "", 0, 0, 0);
    if (c->theme->strong_focus) {
        argb = hw_color(c, HW_COL_BUTTON_BORDER_FOCUS);
        if (r.h >= 14) hw_frame(c, hw_rect_inset(r, 1, 1), argb);
    }
    if (argb) hw_frame(c, r, argb);
}

/* ---- widgets ------------------------------------------------------------ */

void hw_panel(HwCtx *c, HwRect r)
{
    hw_tell(c, HW_SAY_PANEL, r, NULL, 0);
    hw_audit(c, HW_AUDIT_PANEL, r, "", 0, 0, 0);
    hw_fill(c, r, hw_color(c, HW_COL_PANEL));
    hw_frame(c, r, hw_color(c, HW_COL_PANEL_BORDER));
}

#define HW_BUTTON_EDGE 2        /* the border on both sides of a label */

void hw_button_row(HwRect row, int gap, const char *const *labels, int n,
                   HwRect *out)
{
    int even = (row.w - (n - 1) * gap) / n, spare = row.w - (n - 1) * gap, wide = 0;
    for (int i = 0; i < n; i++) {
        int w = (labels[i] ? hw_text_cols(labels[i]) : 0) * HW_FONT_W + HW_BUTTON_EDGE;
        spare -= w;
        wide |= w > even;
    }
    spare = hw_max(0, spare / n);
    for (int i = 0, x = row.x; i < n; i++) {
        int w = (labels[i] ? hw_text_cols(labels[i]) : 0) * HW_FONT_W +
                HW_BUTTON_EDGE + spare;
        HwRect r = { x, row.y, wide ? w : even, row.h };
        out[i] = r;
        x += r.w + gap;
    }
}

void hw_button(HwCtx *c, HwRect r, const char *label, unsigned flags)
{
    int dis = (flags & HW_DISABLED) != 0;
    int foc = !dis && (flags & HW_FOCUSED);
    hw_fill(c, r, hw_color(c, dis ? HW_COL_BUTTON_DISABLED :
                           foc ? HW_COL_BUTTON_FOCUS : HW_COL_BUTTON));
    if (!dis && !foc && (flags & HW_HOVERED))
        hw_fill(c, r, hw_color(c, HW_COL_HOVER));
    hw_frame(c, r, hw_color(c, foc ? HW_COL_BUTTON_BORDER_FOCUS :
                            HW_COL_BUTTON_BORDER));
    if (foc) hw_audit(c, HW_AUDIT_FOCUS, r, "", 0, 0, 0);
    if (dis && (flags & HW_FOCUSED))    /* the keyboard is still here */
        hw_focus_ring(c, r, hw_color(c, HW_COL_BUTTON_BORDER_FOCUS));
    /* A second ring keeps focus visible without relying on color. */
    if (foc && (r.h >= 14 || c->theme->strong_focus))
        hw_frame(c, hw_rect_inset(r, 1, 1),
                 hw_color(c, HW_COL_BUTTON_BORDER_FOCUS));
    HwFont font = hw_font_for_height(r.h - 2);
    int max_cols = hw_max(1, (r.w - HW_BUTTON_EDGE) / HW_FONT_W);
    int cols = hw_min(hw_text_cols(label), max_cols);
    const HwSay *say = c->say;
    hw_tell(c, HW_SAY_BUTTON, r, label, flags);
    c->say = NULL;              /* its label is not a text of the page */
    hw_text(c, r.x + (r.w - cols * HW_FONT_W) / 2, r.y + (r.h - (int)font) / 2,
            font, label, max_cols,
            hw_color(c, dis ? HW_COL_TEXT_DISABLED : HW_COL_TEXT_SELECTED));
    c->say = say;
}

static int hw_tooltip_cols(HwView view, int max_cols)
{
    int fit = (view.w - 12) / HW_FONT_W;
    if (max_cols < 1 || max_cols > fit) max_cols = fit;
    return hw_max(1, max_cols);
}

HwRect hw_tooltip_rect(HwView view, HwRect anchor, const char *utf8,
                       int max_cols)
{
    HwLine line;
    int lines = 0, widest = 0;
    max_cols = hw_tooltip_cols(view, max_cols);
    while (hw_text_next_line(&utf8, max_cols, &line)) {
        lines++;
        widest = hw_max(widest, line.cols);
    }
    HwRect r = { anchor.x, anchor.y + anchor.h + 2,
                 widest * HW_FONT_W + 8, lines * (int)HW_FONT_14 + 6 };
    if (r.y + r.h > view.h && anchor.y - 2 - r.h >= 0)
        r.y = anchor.y - 2 - r.h;
    r.x = hw_clamp(r.x, 0, hw_max(0, view.w - r.w));
    r.y = hw_clamp(r.y, 0, hw_max(0, view.h - r.h));
    return r;
}

void hw_tooltip(HwCtx *c, HwRect anchor, const char *utf8, int max_cols)
{
    if (!utf8 || !*utf8) return;
    HwRect r = hw_tooltip_rect(c->view, anchor, utf8, max_cols);
    hw_audit(c, HW_AUDIT_PANEL, r, "", 0, 0, 0);
    hw_fill(c, r, hw_color(c, HW_COL_TOOLTIP));
    hw_frame(c, r, hw_color(c, HW_COL_TOOLTIP_BORDER));
    hw_text_box(c, hw_rect_inset(r, 4, 3), HW_FONT_14, utf8, 0,
                hw_color(c, HW_COL_TEXT));
}

/* ---- scrolling ---------------------------------------------------------- */

void hw_scroll_to(HwScroll *s, int offset)
{
    s->offset = hw_clamp(offset, 0, hw_max(0, s->content - s->view));
}

void hw_scroll_set(HwScroll *s, int content, int view)
{
    s->content = hw_max(0, content);
    s->view = hw_max(0, view);
    hw_scroll_to(s, s->offset);
}

void hw_scroll_show(HwScroll *s, int y, int h)
{
    if (y + h > s->offset + s->view) hw_scroll_to(s, y + h - s->view);
    if (y < s->offset) hw_scroll_to(s, y);
}

int hw_scroll_needed(const HwScroll *s) { return s->content > s->view; }

HwRect hw_scroll_thumb(const HwScroll *s, HwRect track)
{
    HwRect t = track;
    int range = s->content - s->view;
    if (range <= 0 || track.h <= 0) return t;
    t.h = (int)((int64_t)track.h * s->view / s->content);
    t.h = hw_clamp(t.h, hw_min(8, track.h), track.h);
    t.y = track.y + (int)((int64_t)(track.h - t.h) * s->offset / range);
    return t;
}

void hw_scroll_draw(HwCtx *c, const HwScroll *s, HwRect track)
{
    if (!hw_scroll_needed(s)) return;
    hw_audit(c, HW_AUDIT_SCROLL, track, "", 0, 0, 0);
    hw_fill(c, track, hw_color(c, HW_COL_SCROLL_TRACK));
    hw_fill(c, hw_rect_inset(hw_scroll_thumb(s, track), 1, 0),
            hw_color(c, HW_COL_SCROLL_THUMB));
}

int hw_scroll_mouse(HwScroll *s, HwRect area, HwRect track, const HwMouse *m,
                    int wheel_step)
{
    if (m->type == HW_MOUSE_UP && m->button == 0 && s->dragging) {
        s->dragging = 0;
        return 1;
    }
    if (!hw_scroll_needed(s)) { s->dragging = 0; return 0; }
    HwRect thumb = hw_scroll_thumb(s, track);
    switch (m->type) {
        case HW_MOUSE_WHEEL:
            if (!hw_rect_contains(&area, m->x, m->y)) return 0;
            hw_scroll_to(s, s->offset - m->wheel * wheel_step);
            return 1;
        case HW_MOUSE_DOWN:
            if (m->button != 0 || !hw_rect_contains(&track, m->x, m->y))
                return 0;
            if (hw_rect_contains(&thumb, m->x, m->y)) {
                s->dragging = 1;
                s->grab = m->y - thumb.y;
            } else {
                hw_scroll_to(s, s->offset + (m->y < thumb.y ? -s->view
                                                            : s->view));
            }
            return 1;
        case HW_MOUSE_MOVE: {
            if (!s->dragging) return 0;
            int span = track.h - thumb.h;
            if (span > 0)
                hw_scroll_to(s, (int)((int64_t)(m->y - s->grab - track.y) *
                                      (s->content - s->view) / span));
            return 1;
        }
        default:
            return 0;
    }
}

int hw_scroll_key(HwScroll *s, HostUiKey key, int line)
{
    switch (key) {
        case HOST_UI_KEY_UP: hw_scroll_to(s, s->offset - line); return 1;
        case HOST_UI_KEY_DOWN: hw_scroll_to(s, s->offset + line); return 1;
        case HOST_UI_KEY_PAGE_UP:
            hw_scroll_to(s, s->offset - hw_max(line, s->view - line));
            return 1;
        case HOST_UI_KEY_PAGE_DOWN:
            hw_scroll_to(s, s->offset + hw_max(line, s->view - line));
            return 1;
        case HOST_UI_KEY_HOME: hw_scroll_to(s, 0); return 1;
        case HOST_UI_KEY_END: hw_scroll_to(s, s->content); return 1;
        default: return 0;
    }
}

/* ---- list --------------------------------------------------------------- */

void hw_list_layout(HwList *l, HwRect rect, int count, int row_h)
{
    l->rect = rect;
    l->count = hw_max(0, count);
    l->row_h = hw_max(1, row_h);
    hw_scroll_set(&l->scroll, l->count * l->row_h, rect.h);
}

static HwRect hw_list_track(const HwList *l)
{
    HwRect t = { l->rect.x + l->rect.w - HW_SCROLLBAR_W, l->rect.y,
                 HW_SCROLLBAR_W, l->rect.h };
    return t;
}

void hw_list_layout_at(HwList *l, HwRect rect, int count, int row_h, int selected)
{
    int same = l->rect.h == rect.h && l->row_h == row_h;
    hw_list_layout(l, rect, count, row_h);
    if (!same && selected >= 0) hw_list_show(l, selected);
}

int hw_list_row(const HwList *l, int row, HwRect *out)
{
    if (row < 0 || row >= l->count) return 0;
    HwRect r;
    r.x = l->rect.x;
    r.y = l->rect.y + row * l->row_h - l->scroll.offset;
    r.w = l->rect.w - (hw_scroll_needed(&l->scroll) ? HW_SCROLLBAR_W + 2 : 0);
    r.h = l->row_h > 1 ? l->row_h - 1 : 1;
    if (out) *out = r;
    HwRect vis = hw_rect_intersect(r, l->rect);
    return vis.w > 0 && vis.h > 0;
}

int hw_list_hit(const HwList *l, int x, int y)
{
    if (!hw_rect_contains(&l->rect, x, y)) return -1;
    int row = (y - l->rect.y + l->scroll.offset) / l->row_h;
    HwRect r;
    return hw_list_row(l, row, &r) && hw_rect_contains(&r, x, y) ? row : -1;
}

void hw_list_show(HwList *l, int row)
{
    if (row >= 0 && row < l->count)
        hw_scroll_show(&l->scroll, row * l->row_h, l->row_h);
}

int hw_list_key(HwList *l, int *selected, HostUiKey key)
{
    if (l->count <= 0) return 0;
    int s = *selected, page = hw_max(1, l->rect.h / l->row_h - 1);
    switch (key) {
        case HOST_UI_KEY_UP: s = s <= 0 ? l->count - 1 : s - 1; break;
        case HOST_UI_KEY_DOWN: s = s >= l->count - 1 ? 0 : s + 1; break;
        case HOST_UI_KEY_HOME: s = 0; break;
        case HOST_UI_KEY_END: s = l->count - 1; break;
        case HOST_UI_KEY_PAGE_UP: s -= page; break;
        case HOST_UI_KEY_PAGE_DOWN: s += page; break;
        default: return 0;
    }
    *selected = hw_clamp(s, 0, l->count - 1);
    hw_list_show(l, *selected);
    return 1;
}

int hw_list_mouse(HwList *l, const HwMouse *m)
{
    return hw_scroll_mouse(&l->scroll, l->rect, hw_list_track(l), m,
                           3 * l->row_h);
}

void hw_list_draw_row(HwCtx *c, HwRect row, unsigned flags)
{
    hw_tell(c, HW_SAY_ROW, row, NULL, flags);
    if (flags & HW_SELECTED) {
        hw_fill(c, row, hw_color(c, HW_COL_SELECTION));
        /* Only the high contrast theme takes the border away: the others keep
         * the look they had. */
        if ((flags & HW_INACTIVE) && c->theme->strong_focus) return;
        HwRect edge = row;
        if (c->theme->strong_focus && row.h < 10) {     /* no line through the text */
            edge.y--;
            edge.h += 2;
        }
        hw_frame(c, edge, hw_color(c, HW_COL_SELECTION_BORDER));
        if (flags & HW_INACTIVE) return;
        hw_audit(c, HW_AUDIT_FOCUS, row, "", 0, 0, 0);
        if (c->theme->strong_focus) {
            HwRect bar = { row.x, row.y, 3, row.h };
            hw_fill(c, bar, hw_color(c, HW_COL_SELECTION_BORDER));
        }
    } else if (flags & HW_HOVERED) {
        hw_fill(c, row, hw_color(c, HW_COL_HOVER));
    }
}

void hw_list_draw_scrollbar(HwCtx *c, const HwList *l)
{
    hw_scroll_draw(c, &l->scroll, hw_list_track(l));
}

/* ---- tabs --------------------------------------------------------------- */

HwRect hw_tab_rect(HwRect strip, const char *const *labels, int count, int i)
{
    HwRect r = { strip.x, strip.y, 0, strip.h };
    for (int k = 0; k <= i && k < count; k++) {
        if (k) r.x += r.w + 2;
        r.w = hw_text_cols(labels[k]) * HW_FONT_W + 16;
    }
    return hw_rect_intersect(r, strip);
}

int hw_tabs_hit(HwRect strip, const char *const *labels, int count,
                int x, int y)
{
    for (int i = 0; i < count; i++) {
        HwRect r = hw_tab_rect(strip, labels, count, i);
        if (hw_rect_contains(&r, x, y)) return i;
    }
    return -1;
}

int hw_tabs_step(int active, int count, int dir)
{
    if (count <= 0) return -1;
    return ((active + (dir < 0 ? -1 : 1)) % count + count) % count;
}

void hw_tabs_draw(HwCtx *c, HwRect strip, const char *const *labels, int count,
                  int active, int hover, unsigned flags)
{
    HwFont font = hw_font_for_height(strip.h - 4);
    HwRect end = hw_tab_rect(strip, labels, count, count - 1);
    if (strip.x < c->clip.x || end.x + end.w > c->clip.x + c->clip.w)
        hw_audit(c, HW_AUDIT_SCROLL, c->clip, "", 0, 1, 0);
    const HwSay *say = c->say;
    if (active >= 0 && active < count)
        hw_tell(c, HW_SAY_TAB, strip, labels[active], flags);
    c->say = NULL;
    for (int i = 0; i < count; i++) {
        HwRect r = hw_tab_rect(strip, labels, count, i);
        int on = i == active;
        if (r.w <= 0) continue;
        hw_fill(c, r, hw_color(c, on ? HW_COL_SELECTION : HW_COL_BUTTON));
        if (!on && i == hover) hw_fill(c, r, hw_color(c, HW_COL_HOVER));
        if (on) {
            HwRect bar = { r.x, r.y + r.h - 2, r.w, 2 };
            hw_fill(c, bar, hw_color(c, HW_COL_SELECTION_BORDER));
            if (flags & HW_FOCUSED) {
                hw_audit(c, HW_AUDIT_FOCUS, r, "", 0, 0, 0);
                hw_frame(c, r, hw_color(c, HW_COL_BUTTON_BORDER_FOCUS));
                if (c->theme->strong_focus)
                    hw_frame(c, hw_rect_inset(r, 1, 1),
                             hw_color(c, HW_COL_BUTTON_BORDER_FOCUS));
            }
        }
        hw_text(c, r.x + 8, r.y + (r.h - (int)font) / 2, font, labels[i],
                hw_max(0, (r.w - 8) / HW_FONT_W),
                hw_color(c, on ? HW_COL_TEXT_SELECTED : HW_COL_TEXT));
    }
    c->say = say;
}

/* ---- text field --------------------------------------------------------- */

void hw_field_init(HwTextField *f, char *buf, size_t cap, int ascii_only)
{
    memset(f, 0, sizeof *f);
    f->buf = buf;
    f->cap = cap;
    f->len = strlen(buf);
    f->cursor = f->anchor = f->len;
    f->ascii_only = ascii_only;
}

int hw_field_selection(const HwTextField *f, size_t *start, size_t *end)
{
    int back = f->anchor > f->cursor;
    *start = back ? f->cursor : f->anchor;
    *end = back ? f->anchor : f->cursor;
    return *start != *end;
}

/* The one rule for what a field may hold.  U+FFFD stands for malformed input;
 * U+2028/2029 are line breaks. */
static int hw_field_accepts(const HwTextField *f, uint32_t cp)
{
    if (cp < 0x20 || (cp >= 0x7F && cp < 0xA0) || cp > 0x10FFFF ||
        (cp >= 0xD800 && cp <= 0xDFFF) || cp == 0xFFFD ||
        cp == 0x2028 || cp == 0x2029) return 0;
    return !f->ascii_only || cp < 0x7F;
}

/* Remove [from, to) and leave the caret there. */
static void hw_field_erase(HwTextField *f, size_t from, size_t to)
{
    memmove(f->buf + from, f->buf + to, f->len - to + 1);
    f->len -= to - from;
    f->cursor = f->anchor = from;
}

int hw_field_insert(HwTextField *f, const char *text, size_t len)
{
    const char *p = text, *end = text + len, *stop = text;
    size_t from, to, add = 0;
    char enc[4];
    hw_field_selection(f, &from, &to);
    size_t room = f->cap - 1 - (f->len - (to - from));
    f->note = HW_FIELD_NOTE_NONE;
    /* Measure first, so a refused insert leaves the selection alone. */
    while (p < end) {
        if (!*p) { p++; f->note = HW_FIELD_NOTE_REJECTED; continue; }
        uint32_t cp = hw_utf8_next(&p);
        if (!hw_field_accepts(f, cp)) {
            f->note = HW_FIELD_NOTE_REJECTED;
            continue;
        }
        size_t n = (size_t)hw_utf8_encode(cp, enc, sizeof enc);
        if (add + n > room) { f->note = HW_FIELD_NOTE_FULL; break; }
        add += n;
        stop = p;
    }
    if (!add) return 0;
    hw_field_erase(f, from, to);
    memmove(f->buf + from + add, f->buf + from, f->len - from + 1);
    f->len += add;
    for (p = text; p < stop;) {
        if (!*p) { p++; continue; }
        uint32_t cp = hw_utf8_next(&p);
        if (hw_field_accepts(f, cp))
            f->cursor += (size_t)hw_utf8_encode(cp, f->buf + f->cursor, 4);
    }
    f->anchor = f->cursor;
    return 1;
}

int hw_field_char(HwTextField *f, uint32_t cp)
{
    char enc[5];
    if (cp < 0x20 || cp == 0x7F) return 0;      /* keys, not text */
    int n = hw_utf8_encode(cp, enc, sizeof enc - 1);
    enc[n] = '\0';
    if (!n) f->note = HW_FIELD_NOTE_REJECTED;
    return n && hw_field_insert(f, enc, (size_t)n);
}

static size_t hw_field_prev(const HwTextField *f)
{
    size_t p = f->cursor;
    if (p) p--;
    while (p && ((unsigned char)f->buf[p] & 0xC0) == 0x80) p--;
    return p;
}

static size_t hw_field_next(const HwTextField *f)
{
    size_t p = f->cursor;
    if (p < f->len) p++;
    while (p < f->len && ((unsigned char)f->buf[p] & 0xC0) == 0x80) p++;
    return p;
}

static void hw_field_copy(HwTextField *f, const HostClipboard *clip, int cut)
{
    size_t from, to;
    if (!hw_field_selection(f, &from, &to)) return;
    if (!clip || clip->set_text(clip->user, f->buf + from, to - from) !=
                 HOST_CLIP_OK) {
        f->note = HW_FIELD_NOTE_CLIP_FAILED;    /* a failed cut keeps the text */
        return;
    }
    if (cut) hw_field_erase(f, from, to);
}

static void hw_field_paste(HwTextField *f, const HostClipboard *clip)
{
    char *text = NULL;
    size_t len = 0;
    HostClipResult r = clip ? clip->get_text(clip->user, &text, &len)
                            : HOST_CLIP_FAILED;
    if (r == HOST_CLIP_OK && text) hw_field_insert(f, text, len);
    else f->note = r == HOST_CLIP_EMPTY ? HW_FIELD_NOTE_CLIP_EMPTY
                                        : HW_FIELD_NOTE_CLIP_FAILED;
    free(text);
}

int hw_field_key(HwTextField *f, HostUiKey key, unsigned mods,
                 const HostClipboard *clip)
{
    int ctrl = hw_mods_ctrl(mods), shift = (mods & HOST_UI_MOD_SHIFT) != 0;
    int shift_only = shift && !(mods & (HOST_UI_MOD_CTRL | HOST_UI_MOD_ALT));
    size_t from, to, at;
    int sel = hw_field_selection(f, &from, &to);
    f->note = HW_FIELD_NOTE_NONE;
    switch (key) {
        case HOST_UI_KEY_A:
            if (!ctrl) return 0;
            f->anchor = 0;
            f->cursor = f->len;
            return 1;
        case HOST_UI_KEY_C:
        case HOST_UI_KEY_X:
            if (!ctrl) return 0;
            hw_field_copy(f, clip, key == HOST_UI_KEY_X);
            return 1;
        case HOST_UI_KEY_V:
            if (!ctrl) return 0;
            hw_field_paste(f, clip);
            return 1;
        case HOST_UI_KEY_INSERT:
            if (ctrl && !shift) hw_field_copy(f, clip, 0);
            else if (shift_only) hw_field_paste(f, clip);
            else return 0;
            return 1;
        case HOST_UI_KEY_BACKSPACE:
            if (!sel) from = hw_field_prev(f);
            hw_field_erase(f, from, to);
            return 1;
        case HOST_UI_KEY_DELETE:
            if (sel && shift_only) {
                hw_field_copy(f, clip, 1);
                return 1;
            }
            if (!sel) to = hw_field_next(f);
            hw_field_erase(f, from, to);
            return 1;
        /* Without Shift, Left and Right first collapse a selection. */
        case HOST_UI_KEY_LEFT:
            at = sel && !shift ? from : hw_field_prev(f);
            break;
        case HOST_UI_KEY_RIGHT:
            at = sel && !shift ? to : hw_field_next(f);
            break;
        case HOST_UI_KEY_HOME: at = 0; break;
        case HOST_UI_KEY_END: at = f->len; break;
        default: return 0;
    }
    f->cursor = at;
    if (!shift) f->anchor = at;
    return 1;
}

/* Text columns before byte offset at. */
static int hw_field_col(const HwTextField *f, size_t at)
{
    int n = 0;
    for (const char *p = f->buf; *p && (size_t)(p - f->buf) < at;)
        if (hw_glyph_index(hw_utf8_next(&p)) != HW_GLYPH_NONE) n++;
    return n;
}

/* First byte of text column col, or the end of the text. */
static size_t hw_field_offset(const HwTextField *f, int col)
{
    const char *p = f->buf;
    while (col > 0 && *p)
        if (hw_glyph_index(hw_utf8_next(&p)) != HW_GLYPH_NONE) col--;
    return (size_t)(p - f->buf);
}

static HwRect hw_field_inner(HwRect r) { return hw_rect_inset(r, 4, 1); }

int hw_field_mouse(HwTextField *f, HwRect r, const HwMouse *m)
{
    int down = m->type == HW_MOUSE_DOWN && m->button == 0 &&
               hw_rect_contains(&r, m->x, m->y);
    if (m->type == HW_MOUSE_UP && m->button == 0 && f->dragging) {
        f->dragging = 0;
        return 1;
    }
    if (!down && !(m->type == HW_MOUSE_MOVE && f->dragging)) return 0;
    /* Nearest gap between characters; past either edge the field scrolls. */
    HwRect in = hw_field_inner(r);
    int dx = hw_clamp(m->x - in.x, -HW_FONT_W, in.w + HW_FONT_W);
    int col = f->first_col + (dx + HW_FONT_W + HW_FONT_W / 2) / HW_FONT_W - 1;
    f->cursor = hw_field_offset(f, col);
    if (down) {
        f->anchor = f->cursor;
        f->dragging = 1;
        f->note = HW_FIELD_NOTE_NONE;
    }
    return 1;
}

void hw_field_draw(HwCtx *c, HwRect r, HwTextField *f, unsigned flags)
{
    hw_tell(c, HW_SAY_FIELD, r, f->buf, flags);
    hw_fill(c, r, hw_color(c, HW_COL_FIELD));
    hw_frame(c, r, hw_color(c, (flags & HW_FOCUSED) ? HW_COL_FIELD_BORDER :
                            HW_COL_BUTTON_BORDER));
    if (flags & HW_FOCUSED) hw_audit(c, HW_AUDIT_FOCUS, r, "", 0, 0, 0);
    HwFont font = hw_font_for_height(r.h - 4);
    HwRect in = hw_field_inner(r);
    int cols = hw_max(1, in.w / HW_FONT_W);
    int cur = hw_field_col(f, f->cursor), total = hw_field_col(f, f->len);
    int active = (flags & HW_FOCUSED) && !(flags & HW_DISABLED);
    size_t from, to;
    /* Keep the caret (one extra cell at the end) in view. */
    if (cur < f->first_col) f->first_col = cur;
    if (cur > f->first_col + cols - 1) f->first_col = cur - cols + 1;
    f->first_col = hw_clamp(f->first_col, 0, hw_max(0, total + 1 - cols));
    int y = r.y + (r.h - (int)font) / 2;
    hw_clip_push(c, in);
    if (hw_field_selection(f, &from, &to) && active) {
        int a = hw_field_col(f, from), b = hw_field_col(f, to);
        HwRect hl = { in.x + (a - f->first_col) * HW_FONT_W, y,
                      (b - a) * HW_FONT_W, (int)font };
        hw_fill(c, hl, hw_color(c, HW_COL_SELECTION));
    }
    hw_text_run(c, in.x, y, font, f->buf + hw_field_offset(f, f->first_col),
                NULL, cols,
                hw_color(c, (flags & HW_DISABLED) ? HW_COL_TEXT_DISABLED :
                         HW_COL_TEXT_SELECTED));
    if (active) {
        HwRect caret = { in.x + (cur - f->first_col) * HW_FONT_W,
                         y + (int)font - 2, HW_FONT_W, 2 };
        hw_fill(c, caret, hw_color(c, HW_COL_CARET));
    }
    hw_clip_pop(c);
}
