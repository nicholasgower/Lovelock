/*
 * host_present.c - placement, mouse mapping and software filters.
 * See host_present.h.
 *
 * All arithmetic is in integers, so every platform makes the same picture.
 */
#include "host_present.h"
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
                           int *cw, int *ch)
{
    HostPresentConfig cfg = { HOST_FILTER_NEAREST, HOST_ASPECT_4_3, HOST_FIT_AUTO };
    int h = host_present_display_height(&cfg, native_w, native_h, native_h);
    *cw = native_w * 2;
    *ch = h * 2;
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

int host_present_map(const HostPresentConfig *cfg, const HostPresentView *v,
                     int x, int y, int *gx, int *gy)
{
    HostPresentRect r;
    if (!host_present_rect(cfg, v, &r)) return 0;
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

int host_present_unmap(const HostPresentConfig *cfg, const HostPresentView *v,
                       const HostPresentRect *game, HostPresentRect *client)
{
    HostPresentRect r;
    memset(client, 0, sizeof *client);
    if (game->x < 0 || game->y < 0 || game->w < 1 || game->h < 1 ||
        game->w > v->frame_w - game->x || game->h > v->frame_h - game->y ||
        !host_present_rect(cfg, v, &r))
        return 0;
    unmap_span(game->x, game->w, v->frame_w, r.w, &client->x, &client->w);
    unmap_span(game->y, game->h, v->frame_h, r.h, &client->y, &client->h);
    client->x += r.x;
    client->y += r.y;
    return 1;
}

HostFilter host_present_next_filter(HostFilter f)
{
    return (HostFilter)(((int)f + 1) % HOST_FILTER_COUNT);
}

/* ---- filters ------------------------------------------------------------- */

/* Which source pixels each of dst output pixels shows.  Each source pixel is
 * flat over its middle and blends into the next over 1/sharp of its width:
 * sharp = 1 is plain linear filtering, and at a whole-number scale equal to
 * sharp nothing blends at all. */
static void build_taps(struct HostPresentTap *t, int src, int dst, int sharp)
{
    long long half = dst, one = 2LL * dst;
    for (int x = 0; x < dst; x++) {
        long long pos = (2LL * x + 1) * src;    /* pixel centre, in 1/one */
        int i = (int)(pos / one);
        long long off = (pos % one - half) * sharp, flat = half * (sharp - 1);
        int w = 0;
        if (off > flat) {
            w = (int)((off - flat) * 256 / one);
        } else if (off < -flat) {
            w = 256 - (int)((-off - flat) * 256 / one);
            i--;
        }
        if (i < 0) { i = 0; w = 0; }
        if (w == 256) { i++; w = 0; }
        if (i >= src - 1) { i = src - 1; w = 0; }
        t[x].i = i;
        t[x].w = w;
    }
}

/* CRT look.  Both patterns need at least two screen pixels per game pixel;
 * below that they would only add moire.  GAIN makes up for some of the lost light;
 * more would clip light grey into white and wash out window titles. */
#define CRT_SCAN 80             /* darkening between lines, of 256 */
#define CRT_MASK 238            /* the two dimmed channels, of 256 */
#define CRT_GAIN 296            /* of 256 */

/* Average darkening over one output row.  The dark line is centred at 3/4 of
 * the game row, so that a 2x picture gets one bright and one dark row. */
static int scan_level(int y, int src, int dst)
{
    long long sum = 0;
    for (int k = 0; k < 16; k++) {
        long long pos = (32LL * y + 2 * k + 1) * src * 1024 / (32LL * dst);
        int d = (int)((pos + 768) % 1024) - 512;
        sum += 1024 - d * d / 256;
    }
    return 256 - (int)(sum * CRT_SCAN / (16 * 1024));
}

static void build_tables(HostPresent *hp)
{
    int crt = hp->cfg.filter == HOST_FILTER_CRT;
    int kx = hp->dw / hp->sw, ky = hp->dh / hp->sh;
    int scan = crt && ky >= 2;
    hp->mask = crt && kx >= 2;
    build_taps(hp->col, hp->sw, hp->dw, crt ? 1 : kx > 1 ? kx : 1);
    build_taps(hp->row, hp->sh, hp->dh, ky > 1 ? ky : 1);
    for (int y = 0; y < hp->dh; y++)
        hp->scan[y] = (uint16_t)(scan ? scan_level(y, hp->sh, hp->dh) : 256);
    for (int c = 0; c < 256; c++) {
        int g = scan ? c * CRT_GAIN / 256 : c;
        hp->gain[c] = (uint8_t)(g > 255 ? 255 : g);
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

/* One source row at full output width, from the two-row cache. */
static const uint32_t *scaled_line(HostPresent *hp, int r)
{
    static const uint16_t dim[3][3] = {
        { 256, CRT_MASK, CRT_MASK },
        { CRT_MASK, 256, CRT_MASK },
        { CRT_MASK, CRT_MASK, 256 },
    };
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
    if (hp->mask)
        for (int x = 0; x < hp->dw; x++) {
            const uint16_t *m = dim[x % 3];
            uint32_t c = out[x];
            out[x] = 0xFF000000u |
                     (((c >> 16 & 255) * m[0] >> 8) << 16) |
                     (((c >> 8 & 255) * m[1] >> 8) << 8) |
                     ((c & 255) * m[2] >> 8);
        }
    return out;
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
    if (!hp->src || !hp->dirty || !hp->px || !hp->line[0] || !hp->line[1] ||
        !hp->col || !hp->row || !hp->scan) {
        host_present_free(hp);
        return -1;
    }
    build_tables(hp);
    return 1;
}

int host_present_is_neutral(const HostPresentConfig *cfg)
{
    return cfg->filter == HOST_FILTER_NEAREST;
}

int host_present_filter(HostPresent *hp, const HostPresentConfig *cfg,
                        const HostPresentView *v, const uint8_t *rgb,
                        HostPresentImage *out)
{
    memset(out, 0, sizeof *out);
    if (host_present_is_neutral(cfg)) {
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
        if (hp->dirty[r]) memcpy(old, now, stride);
    }
    hp->line_row[0] = hp->line_row[1] = -1;

    out->px = hp->px;
    out->y0 = hp->dh;
    for (int y = 0; y < hp->dh; y++) {
        const struct HostPresentTap t = hp->row[y];
        if (!hp->dirty[t.i] && !(t.w && hp->dirty[t.i + 1])) continue;
        render_row(hp, y);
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
    if (host_present_is_neutral(cfg) || end < start) return 0;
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
