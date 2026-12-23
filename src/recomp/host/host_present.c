/*
 * host_present.c - placement, mouse mapping and software filters.
 * See host_present.h.
 *
 * Everything per pixel is in integers, so every platform makes the same picture.
 */
#include "host_present.h"
#include "host_palette.h"
#include "../ui_geometry.h"
#include <stdlib.h>
#include <string.h>

#define MAX_SCALE 16

/* Output pixel = source pixel i, blended with i + 1 by w/256. */
struct HostPresentTap { int i, w; };

/* ---- geometry ------------------------------------------------------------ */

/* Width : height of one game pixel is den : num. */
static void pixel_shape(const HostPresentConfig *cfg, int nw, int nh,
                        long long *num, long long *den)
{
    *num = *den = 1;
    if (cfg->aspect != HOST_ASPECT_4_3 || nw <= 0 || nh <= 0) return;
    *num = 3LL * nw;
    *den = 4LL * nh;
}

static int mul_div_round(long long v, long long num, long long den)
{
    return (int)((v * num + den / 2) / den);
}

int host_present_display_height(const HostPresentConfig *cfg,
                                int native_w, int native_h, int h)
{
    long long num, den;
    pixel_shape(cfg, native_w, native_h, &num, &den);
    return mul_div_round(h, num, den);
}

int host_present_canvas_height(const HostPresentConfig *cfg,
                               int native_w, int native_h, int h)
{
    long long num, den;
    pixel_shape(cfg, native_w, native_h, &num, &den);
    return (int)(h * den / num);    /* down: the canvas has to fit back in h */
}

void host_present_auto_4_3(int native_w, int native_h, int work_w, int work_h,
                           int scale, int *cw, int *ch)
{
    HostPresentConfig cfg = { .aspect = HOST_ASPECT_4_3 };
    int h = host_present_display_height(&cfg, native_w, native_h, native_h);
    *cw = native_w * scale;
    *ch = h * scale;
    if (work_w <= 0 || work_h <= 0 || (*cw <= work_w && *ch <= work_h)) return;
    int unit = work_w / 4 < work_h / 3 ? work_w / 4 : work_h / 3;
    *cw = unit * 4;                 /* exactly 4:3, so there is no border */
    *ch = unit * 3;
    if (*cw < native_w || *ch < h) {
        *cw = native_w;
        *ch = h;
    }
}

int host_present_rect(const HostPresentConfig *cfg, const HostPresentView *v,
                      HostPresentRect *r)
{
    int cw = v->client_w, ch = v->client_h, fw = v->frame_w, fh = v->frame_h;
    memset(r, 0, sizeof *r);
    if (cw <= 0 || ch <= 0 || fw <= 0 || fh <= 0) return 0;

    int original = cfg->aspect == HOST_ASPECT_SQUARE && cfg->fit == HOST_FIT_AUTO;
    if (cfg->aspect == HOST_ASPECT_STRETCH || (original && !v->fullscreen)) {
        r->w = cw;
        r->h = ch;
        return 1;
    }

    long long num, den;
    pixel_shape(cfg, v->native_w, v->native_h, &num, &den);
    if (cfg->fit == HOST_FIT_INTEGER ||
        (cfg->fit == HOST_FIT_AUTO && v->fullscreen)) {
        int k = cw / fw < MAX_SCALE ? cw / fw : MAX_SCALE;
        while (k > 0 && mul_div_round((long long)fh * k, num, den) > ch) k--;
        /* A frame larger than the screen has always been cropped here. */
        if (k < 1 && original) k = 1;
        /* No room for 2x in 4:3: 1x would be tiny, so use the whole screen. */
        if (k == 1 && cfg->fit == HOST_FIT_AUTO && fw == v->native_w &&
            fh == v->native_h && cfg->aspect == HOST_ASPECT_4_3)
            k = 0;
        r->w = fw * k;
        r->h = mul_div_round((long long)fh * k, num, den);
    }
    if (!r->w) {
        long long pw = fw * den, ph = fh * num;
        if (cw * ph <= ch * pw) {
            r->w = cw;
            r->h = mul_div_round(cw, ph, pw);
        } else {
            r->w = mul_div_round(ch, pw, ph);
            r->h = ch;
        }
        if (r->w < 1) r->w = 1;
        if (r->h < 1) r->h = 1;
    }
    r->x = (cw - r->w) / 2;
    r->y = (ch - r->h) / 2;
    return 1;
}

static int clamp(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

/* Curved screen.  With u and v from -1 to 1 across the picture, the output point
 * (u, v) shows the game at (u (1 + k v^2), v (1 + k u^2)): the middle of each edge
 * stays where it is and the corners move in.  Drawing and the mouse use the same
 * three functions, so they cannot disagree. */
#define ONE (1 << 20)           /* 1.0 for u and v; bends have 16 bits */

static int curve(const HostPresentConfig *cfg)      /* k; at most 0.1 */
{
    return cfg->filter == HOST_FILTER_CRT ? cfg->curvature * 65536 / 1000 : 0;
}

static int axis_pos(int p, int out)                 /* centre of output px p */
{
    return (int)((2LL * p + 1) * ONE / out - ONE);
}

static int axis_bend(int k, int u)                  /* 1 + k u^2 */
{
    return 65536 + (int)(((long long)u * u >> 20) * k >> 20);
}

/* Game position in 1/65536 px. */
static int bent(int u, int bend, int src)
{
    return (int)((((long long)u * bend >> 16) + ONE) * src >> 5);
}

/* The output point that shows the game at (*u, *v). */
static void unbend(int k, int *u, int *v)
{
    long long gu = *u * 65536LL, gv = *v * 65536LL;
    for (int i = 0; i < 12; i++) {
        *u = (int)(gu / axis_bend(k, *v));
        *v = (int)(gv / axis_bend(k, *u));
    }
}

int host_present_map(const HostPresentConfig *cfg, const HostPresentView *v,
                     int x, int y, int *gx, int *gy)
{
    HostPresentRect r;
    int k = curve(cfg);
    if (!host_present_rect(cfg, v, &r)) return 0;
    if (k) {
        int px = axis_pos(clamp(x - r.x, 0, r.w - 1), r.w);
        int py = axis_pos(clamp(y - r.y, 0, r.h - 1), r.h);
        *gx = clamp(bent(px, axis_bend(k, py), v->frame_w) >> 16, 0, v->frame_w - 1);
        *gy = clamp(bent(py, axis_bend(k, px), v->frame_h) >> 16, 0, v->frame_h - 1);
        return 1;
    }
    if (!ui_map_client_point(x - r.x, y - r.y, r.w, r.h,
                             v->frame_w, v->frame_h, gx, gy))
        return 0;
    *gx = clamp(*gx, 0, v->frame_w - 1);
    *gy = clamp(*gy, 0, v->frame_h - 1);
    return 1;
}

/* First and past-the-last output px of game px a..a+n-1. */
static void unmap_span(int a, int n, int frame, int out, int *start, int *len)
{
    int x0 = (int)(((long long)a * out + frame - 1) / frame);
    int x1 = (int)(((long long)(a + n) * out + frame - 1) / frame);
    if (x0 > out - 1) x0 = out - 1;
    *start = x0;
    *len = x1 > x0 ? x1 - x0 : 1;
}

/* The box around game px a..b-1 on a curved screen.  Its sides are arcs, so look
 * at the corners and where the box crosses the middle of the picture. */
static void unmap_curved(int k, const HostPresentRect *g, int fw, int fh,
                         const HostPresentRect *r, HostPresentRect *out)
{
    int us[3] = { (int)(2LL * g->x * ONE / fw - ONE),
                  (int)(2LL * (g->x + g->w) * ONE / fw - ONE), 0 };
    int vs[3] = { (int)(2LL * g->y * ONE / fh - ONE),
                  (int)(2LL * (g->y + g->h) * ONE / fh - ONE), 0 };
    int nu = us[0] < 0 && us[1] > 0 ? 3 : 2, nv = vs[0] < 0 && vs[1] > 0 ? 3 : 2;
    int x0 = r->w, x1 = 0, y0 = r->h, y1 = 0;
    for (int i = 0; i < nu * nv; i++) {
        int u = us[i % nu], v = vs[i / nu];
        unbend(k, &u, &v);
        int x = (int)(((long long)(u + ONE) * r->w + ONE) >> 21);
        int y = (int)(((long long)(v + ONE) * r->h + ONE) >> 21);
        if (x < x0) x0 = x;
        if (x > x1) x1 = x;
        if (y < y0) y0 = y;
        if (y > y1) y1 = y;
    }
    out->x = clamp(x0, 0, r->w - 1);
    out->y = clamp(y0, 0, r->h - 1);
    out->w = clamp(x1 - out->x, 1, r->w - out->x);
    out->h = clamp(y1 - out->y, 1, r->h - out->y);
}

int host_present_unmap(const HostPresentConfig *cfg, const HostPresentView *v,
                       const HostPresentRect *game, HostPresentRect *client)
{
    HostPresentRect r;
    memset(client, 0, sizeof *client);
    if (game->x < 0 || game->y < 0 || game->w < 1 || game->h < 1 ||
        game->w > v->frame_w - game->x || game->h > v->frame_h - game->y ||
        !host_present_rect(cfg, v, &r))
        return 0;
    int k = curve(cfg);
    if (k) {
        unmap_curved(k, game, v->frame_w, v->frame_h, &r, client);
    } else {
        unmap_span(game->x, game->w, v->frame_w, r.w, &client->x, &client->w);
        unmap_span(game->y, game->h, v->frame_h, r.h, &client->y, &client->h);
    }
    client->x += r.x;
    client->y += r.y;
    return 1;
}

/* ---- palette, brightness and gamma ------------------------------------------------- */

static double power(double x, int n)
{
    double p = 1;
    while (n-- > 0) p *= x;
    return p;
}

/* 255 (c / 255)^(1 / gamma), then brightness.  Found by comparing whole powers,
 * which needs no math library and is the same everywhere. */
static void build_colors(uint8_t t[256], int brightness, int gamma)
{
    int o = 0;
    t[0] = 0;
    for (int c = 1; c < 256; c++) {
        double want = power(c / 255.0, 100);
        while (o < 255 && power((o + 0.5) / 255, 100 + gamma) < want) o++;
        t[c] = (uint8_t)clamp((o * (100 + brightness) + 50) / 100, 0, 255);
    }
}

void host_present_colors(HostPresent *hp, const HostPresentConfig *cfg,
                         uint8_t *rgb, int w, int h)
{
    if (!cfg->brightness && !cfg->gamma && !cfg->palette) return;
    if (hp->color_brightness != cfg->brightness || hp->color_gamma != cfg->gamma ||
        hp->color_palette != cfg->palette) {
        build_colors(hp->color, cfg->brightness, cfg->gamma);
        for (uint32_t k = 0; k < 64; k++)
            hp->ega[k] = host_palette_map(cfg->palette, (k >> 4) * 0x550000 +
                                          (k >> 2 & 3) * 0x5500 + (k & 3) * 0x55);
        hp->color_brightness = cfg->brightness;
        hp->color_gamma = cfg->gamma;
        hp->color_palette = cfg->palette;
    }
    const uint8_t *t = hp->color;
    size_t n = (size_t)w * (size_t)h * 3;
    if (!cfg->palette) {
        for (size_t i = 0; i < n; i++) rgb[i] = t[rgb[i]];
        return;
    }
    for (size_t i = 0; i < n; i += 3) {
        uint8_t *p = rgb + i;
        int r = p[0] >> 6, g = p[1] >> 6, b = p[2] >> 6;
        if (r * 85 == p[0] && g * 85 == p[1] && b * 85 == p[2]) {
            uint32_t c = hp->ega[r << 4 | g << 2 | b];
            p[0] = (uint8_t)(c >> 16);
            p[1] = (uint8_t)(c >> 8);
            p[2] = (uint8_t)c;
        }
        p[0] = t[p[0]];
        p[1] = t[p[1]];
        p[2] = t[p[2]];
    }
}

/* ---- filters ------------------------------------------------------------- */

/* Which source pixels each of dst output pixels shows.  Each source pixel is
 * flat over its middle and blends into the next over 100/sharp of its width:
 * sharp = 100 is plain linear filtering, and at a whole-number scale equal to
 * sharp / 100 nothing blends at all. */
static void build_taps(struct HostPresentTap *t, int src, int dst, int sharp)
{
    long long half = dst, one = 2LL * dst;
    for (int x = 0; x < dst; x++) {
        long long pos = (2LL * x + 1) * src;    /* pixel centre, in 1/one */
        int i = (int)(pos / one);
        long long off = (pos % one - half) * sharp, flat = half * (sharp - 100);
        int w = 0;
        if (off > flat) {
            w = (int)((off - flat) * 256 / (100 * one));
        } else if (off < -flat) {
            w = 256 - (int)((-off - flat) * 256 / (100 * one));
            i--;
        }
        if (i < 0) { i = 0; w = 0; }
        if (w == 256) { i++; w = 0; }
        if (i >= src - 1) { i = src - 1; w = 0; }
        t[x].i = i;
        t[x].w = w;
    }
}

/* CRT look.  Scanlines and mask need at least two screen pixels per game pixel;
 * below that they would only add moire.  A stronger scanline setting also makes
 * the picture brighter, to give back some of the lost light; more than this would
 * clip light grey into white and wash out window titles. */
static int scan_dark(const HostPresentConfig *cfg) { return cfg->scanlines * 2; }

/* Average darkening over one output row.  The dark line is centred at 3/4 of
 * the game row, so that a 2x picture gets one bright and one dark row. */
static int scan_level(int dark, int y, int src, int dst)
{
    long long sum = 0;
    for (int k = 0; k < 16; k++) {
        long long pos = (32LL * y + 2 * k + 1) * src * 1024 / (32LL * dst);
        int d = (int)((pos + 768) % 1024) - 512;
        sum += 1024 - d * d / 256;
    }
    return 256 - (int)(sum * dark / (16 * 1024));
}

/* Darkening towards the edges, of 256: half at most, and in the corners twice. */
static int edge_level(int vignette, int p, int out)
{
    long long u = axis_pos(p, out), u2 = u * u >> 20;
    return 256 - (int)((u2 * u2 >> 20) * vignette * 128 / 100 >> 20);
}

/* Curved screen: weight of the next game pixel, by position between the two. */
static void build_mix(uint16_t t[256], int sharp)
{
    for (int f = 0; f < 256; f++)
        t[f] = (uint16_t)clamp(128 + (f - 128) * sharp / 100, 0, 256);
}

static void build_tables(HostPresent *hp)
{
    const HostPresentConfig *cfg = &hp->cfg;
    int crt = cfg->filter == HOST_FILTER_CRT;
    int kx = hp->dw / hp->sw, ky = hp->dh / hp->sh;
    int dark = crt && ky >= 2 ? scan_dark(cfg) : 0;
    int mask = 256 - (crt && kx >= 2 ? cfg->mask * 9 / 10 : 0);
    int vignette = crt ? cfg->vignette : 0;
    if (kx < 1) kx = 1;
    if (ky < 1) ky = 1;
    int sharp_x = 100 + (kx - 1) * (crt ? 100 - cfg->softness : 100);
    build_taps(hp->col, hp->sw, hp->dw, sharp_x);
    build_taps(hp->row, hp->sh, hp->dh, ky * 100);
    for (int y = 0; y < hp->dh; y++) {
        int level = dark ? scan_level(dark, y, hp->sh, hp->dh) : 256;
        hp->scan[y] = (uint16_t)(level * edge_level(vignette, y, hp->dh) >> 8);
    }
    for (int x = 0; x < hp->dw; x++) {
        int level = edge_level(vignette, x, hp->dw);
        for (int c = 0; c < 3; c++)
            hp->tint[x][c] = (uint16_t)(level * (c == x % 3 ? 256 : mask) >> 8);
    }
    hp->tinted = mask != 256 || vignette;
    for (int c = 0; c < 256; c++)
        hp->gain[c] = (uint8_t)clamp(c * (256 + dark / 2) / 256, 0, 255);

    int k = curve(cfg);
    if (!k) return;
    build_mix(hp->mix_x, sharp_x);
    build_mix(hp->mix_y, ky * 100);
    for (int x = 0; x < hp->dw; x++) {
        hp->col_pos[x] = axis_pos(x, hp->dw);
        hp->col_bend[x] = axis_bend(k, hp->col_pos[x]);
    }
}

/* a + (b - a) * w/256 on all three channels. */
static uint32_t mix(uint32_t a, uint32_t b, uint32_t w)
{
    uint32_t v = 256 - w;
    uint32_t rb = ((a & 0xFF00FF) * v + (b & 0xFF00FF) * w + 0x800080) >> 8;
    uint32_t g = ((a & 0x00FF00) * v + (b & 0x00FF00) * w + 0x008000) >> 8;
    return 0xFF000000u | (rb & 0xFF00FF) | (g & 0x00FF00);
}

static uint32_t tinted(uint32_t c, const uint16_t m[3])
{
    return 0xFF000000u | (((c >> 16 & 255) * m[0] >> 8) << 16) |
           (((c >> 8 & 255) * m[1] >> 8) << 8) | ((c & 255) * m[2] >> 8);
}

/* One source row at full output width, from the two-row cache. */
static const uint32_t *scaled_line(HostPresent *hp, int r)
{
    int slot = r & 1;
    uint32_t *out = hp->line[slot];
    if (hp->line_row[slot] == r) return out;
    hp->line_row[slot] = r;

    const uint8_t *src = hp->src + (size_t)r * hp->sw * 3;
    const uint8_t *gain = hp->gain;
    for (int x = 0; x < hp->dw; x++) {
        const struct HostPresentTap t = hp->col[x];
        const uint8_t *p = src + (size_t)t.i * 3;
        uint32_t c = 0xFF000000u | (uint32_t)gain[p[0]] << 16 |
                     (uint32_t)gain[p[1]] << 8 | gain[p[2]];
        if (t.w)
            c = mix(c, (uint32_t)gain[p[3]] << 16 | (uint32_t)gain[p[4]] << 8 |
                       gain[p[5]], (uint32_t)t.w);
        out[x] = c;
    }
    if (hp->tinted)
        for (int x = 0; x < hp->dw; x++) out[x] = tinted(out[x], hp->tint[x]);
    return out;
}

/* The game rows that output row y of a curved screen shows. */
static void curved_rows(const HostPresent *hp, int y, int *first, int *last)
{
    int v = axis_pos(y, hp->dh);
    int a = bent(v, 65536, hp->sh), b = bent(v, hp->col_bend[0], hp->sh);
    *first = clamp(((a < b ? a : b) - 32768) >> 16, 0, hp->sh - 1);
    *last = clamp((((a < b ? b : a) - 32768) >> 16) + 1, 0, hp->sh - 1);
}

/* Scanlines and mask stay straight: bent ones would beat against the screen's own
 * pixels and make bands. */
static void render_curved_row(HostPresent *hp, int y)
{
    uint32_t *out = hp->px + (size_t)y * hp->dw;
    int v = axis_pos(y, hp->dh), bend = axis_bend(curve(&hp->cfg), v);
    int sw = hp->sw, sh = hp->sh, stride = sw + 1;
    int most_x = (sw - 1) << 16, most_y = (sh - 1) << 16;
    uint32_t level = hp->scan[y];
    for (int x = 0; x < hp->dw; x++) {
        int gx = bent(hp->col_pos[x], bend, sw), gy = bent(v, hp->col_bend[x], sh);
        if ((unsigned)gx >= (unsigned)sw << 16 || (unsigned)gy >= (unsigned)sh << 16) {
            out[x] = 0xFF000000u;
            continue;
        }
        gx = clamp(gx - 32768, 0, most_x);
        gy = clamp(gy - 32768, 0, most_y);
        const uint32_t *p = hp->flat + (size_t)(gy >> 16) * stride + (gx >> 16);
        const uint32_t *q = p + stride;
        uint32_t wx = hp->mix_x[gx >> 8 & 255], wy = hp->mix_y[gy >> 8 & 255];
        /* Most of the picture is areas of one colour. */
        uint32_t a = p[0] == p[1] ? p[0] : mix(p[0], p[1], wx);
        uint32_t b = q[0] == q[1] ? q[0] : mix(q[0], q[1], wx);
        uint32_t c = a == b ? a : mix(a, b, wy);
        if (hp->tinted) c = tinted(c, hp->tint[x]);
        out[x] = 0xFF000000u | ((c & 0xFF00FF) * level >> 8 & 0xFF00FF) |
                 ((c & 0x00FF00) * level >> 8 & 0x00FF00);
    }
}

static void render_row(HostPresent *hp, int y)
{
    const struct HostPresentTap t = hp->row[y];
    uint32_t *out = hp->px + (size_t)y * hp->dw;
    uint32_t level = hp->scan[y];
    const uint32_t *a = scaled_line(hp, t.i);
    if (t.w) {
        const uint32_t *b = scaled_line(hp, t.i + 1);
        for (int x = 0; x < hp->dw; x++) out[x] = mix(a[x], b[x], (uint32_t)t.w);
        a = out;
    }
    if (level != 256)
        for (int x = 0; x < hp->dw; x++) {
            uint32_t c = a[x];
            out[x] = 0xFF000000u |
                     ((c & 0xFF00FF) * level >> 8 & 0xFF00FF) |
                     ((c & 0x00FF00) * level >> 8 & 0x00FF00);
        }
    else if (a != out)
        memcpy(out, a, (size_t)hp->dw * sizeof *out);
}

void host_present_free(HostPresent *hp)
{
    free(hp->src);
    free(hp->dirty);
    free(hp->px);
    free(hp->line[0]);
    free(hp->line[1]);
    free(hp->col);
    free(hp->row);
    free(hp->scan);
    free(hp->tint);
    free(hp->flat);
    free(hp->col_pos);
    free(hp->col_bend);
    memset(hp, 0, sizeof *hp);
}

/* Buffers and tables for these settings and sizes.  Returns 1 if they are new, 0
 * if they were already right, -1 without memory. */
static int prepare(HostPresent *hp, const HostPresentConfig *cfg, int sw, int sh,
                   int dw, int dh)
{
    if (hp->px && !memcmp(&hp->cfg, cfg, sizeof *cfg) && hp->sw == sw && hp->sh == sh &&
        hp->dw == dw && hp->dh == dh)
        return 0;
    host_present_free(hp);
    hp->cfg = *cfg;
    hp->sw = sw; hp->sh = sh;
    hp->dw = dw; hp->dh = dh;
    hp->src = (uint8_t *)malloc((size_t)sw * (size_t)sh * 3);
    hp->dirty = (uint8_t *)malloc((size_t)sh);
    hp->px = (uint32_t *)malloc((size_t)dw * (size_t)dh * sizeof *hp->px);
    hp->line[0] = (uint32_t *)malloc((size_t)dw * sizeof **hp->line);
    hp->line[1] = (uint32_t *)malloc((size_t)dw * sizeof **hp->line);
    hp->col = (struct HostPresentTap *)malloc((size_t)dw * sizeof *hp->col);
    hp->row = (struct HostPresentTap *)malloc((size_t)dh * sizeof *hp->row);
    hp->scan = (uint16_t *)malloc((size_t)dh * sizeof *hp->scan);
    hp->tint = (uint16_t (*)[3])malloc((size_t)dw * sizeof *hp->tint);
    int curved = curve(cfg) != 0;
    if (curved) {
        hp->flat = (uint32_t *)calloc((size_t)(sw + 1) * (size_t)(sh + 1),
                                      sizeof *hp->flat);
        hp->col_pos = (int *)malloc((size_t)dw * sizeof *hp->col_pos);
        hp->col_bend = (int *)malloc((size_t)dw * sizeof *hp->col_bend);
    }
    if (!hp->src || !hp->dirty || !hp->px || !hp->line[0] || !hp->line[1] ||
        !hp->col || !hp->row || !hp->scan || !hp->tint ||
        (curved && (!hp->flat || !hp->col_pos || !hp->col_bend))) {
        host_present_free(hp);
        return -1;
    }
    build_tables(hp);
    return 1;
}

int host_present_filter(HostPresent *hp, const HostPresentConfig *cfg,
                        const HostPresentView *v, const uint8_t *rgb,
                        HostPresentImage *out)
{
    memset(out, 0, sizeof *out);
    if (cfg->filter == HOST_FILTER_NEAREST) {
        if (hp->px) host_present_free(hp);
        return 0;
    }
    if (!host_present_rect(cfg, v, &out->rect)) return 0;
    int all = prepare(hp, cfg, v->frame_w, v->frame_h,
                      out->rect.w, out->rect.h);
    if (all < 0) return 0;

    /* Most frames change a few rows at most (the cursor, a counter), so only
     * output rows that show a changed source row are made again. */
    size_t stride = (size_t)hp->sw * 3;
    for (int r = 0; r < hp->sh; r++) {
        uint8_t *old = hp->src + r * stride;
        const uint8_t *now = rgb + r * stride;
        hp->dirty[r] = (uint8_t)(all || memcmp(old, now, stride) != 0);
        if (!hp->dirty[r]) continue;
        memcpy(old, now, stride);
        if (!hp->flat) continue;
        uint32_t *flat = hp->flat + (size_t)r * (hp->sw + 1);
        for (int x = 0; x < hp->sw; x++, now += 3)
            flat[x] = 0xFF000000u | (uint32_t)hp->gain[now[0]] << 16 |
                      (uint32_t)hp->gain[now[1]] << 8 | hp->gain[now[2]];
    }
    hp->line_row[0] = hp->line_row[1] = -1;

    out->px = hp->px;
    out->y0 = hp->dh;
    for (int y = 0; y < hp->dh; y++) {
        if (hp->flat) {
            int first, last, changed = 0;
            curved_rows(hp, y, &first, &last);
            while (first <= last) changed |= hp->dirty[first++];
            if (!changed) continue;
            render_curved_row(hp, y);
        } else {
            const struct HostPresentTap t = hp->row[y];
            if (!hp->dirty[t.i] && !(t.w && hp->dirty[t.i + 1])) continue;
            render_row(hp, y);
        }
        if (y < out->y0) out->y0 = y;
        out->y1 = y + 1;
    }
    if (out->y0 > out->y1) out->y0 = out->y1;
    return 1;
}

unsigned long long host_present_rest_until(const HostPresentConfig *cfg,
                                           unsigned long long start,
                                           unsigned long long end)
{
    if (cfg->filter == HOST_FILTER_NEAREST || end < start) return 0;
    return end + (end - start);
}

void host_present_compose(HostPresent *hp, const HostPresentConfig *cfg,
                          const HostPresentView *v, const uint8_t *rgb,
                          uint8_t *out)
{
    HostPresentImage img;
    HostPresentRect r;
    int cw = v->client_w, ch = v->client_h;
    if (!host_present_rect(cfg, v, &r)) return;
    int filtered = host_present_filter(hp, cfg, v, rgb, &img);
    memset(out, 0, (size_t)cw * (size_t)ch * 3);
    for (int y = 0; y < ch; y++) {
        int ry = y - r.y;
        if (ry < 0 || ry >= r.h) continue;
        int sy = (int)((long long)ry * v->frame_h / r.h);
        for (int x = 0; x < cw; x++) {
            int rx = x - r.x;
            if (rx < 0 || rx >= r.w) continue;
            uint8_t *d = out + ((size_t)y * cw + x) * 3;
            if (filtered) {
                uint32_t c = img.px[(size_t)ry * r.w + rx];
                d[0] = (uint8_t)(c >> 16);
                d[1] = (uint8_t)(c >> 8);
                d[2] = (uint8_t)c;
            } else {
                int sx = (int)((long long)rx * v->frame_w / r.w);
                memcpy(d, rgb + ((size_t)sy * v->frame_w + sx) * 3, 3);
            }
        }
    }
}
