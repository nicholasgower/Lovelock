/*
 * host_present_test.c - placement, mouse mapping and filters (issues #42, #46).
 *
 * host-test-sources: src/recomp/host/host_palette.c
 * host-test-sources: src/recomp/host/host_present.c src/recomp/host/host_settings.c
 *
 * "host_present_test.exe --bench" prints filter timings instead.
 */
#include "host_test.h"
#include "recomp/host/host_present.h"
#include "recomp/ui_geometry.h"
#include "settings_stubs.h"
#include <time.h>

/* The game's video modes, including the grown canvases of some windows. */
static const struct { int nw, nh; } g_mode[] = {
    { 640, 350 }, { 640, 480 }, { 320, 200 }, { 720, 348 },
};
static const struct { int w, h; } g_client[] = {
    { 640, 350 }, { 1280, 700 }, { 1285, 703 }, { 1280, 960 }, { 480, 300 },
    { 1920, 1080 }, { 1080, 1920 }, { 2560, 1440 }, { 3840, 2160 },
    { 3440, 1440 }, { 1366, 768 }, { 960, 600 }, { 201, 113 },
};
#define N(a) ((int)(sizeof(a) / sizeof((a)[0])))

static int def(int id)
{
    int i = 0;
    CHECK(host_setting_parse(host_setting(id), host_setting(id)->def, &i) == 0);
    return i;
}

/* A filter as it looks with every other setting at its default. */
static HostPresentConfig look(HostFilter filter, HostAspect aspect, HostFit fit)
{
    HostPresentConfig cfg = { .filter = filter, .aspect = aspect, .fit = fit };
    cfg.scanlines = def(HOST_UI_SET_CRT_SCANLINES);
    cfg.mask = def(HOST_UI_SET_CRT_MASK);
    cfg.softness = def(HOST_UI_SET_CRT_SOFTNESS);
    cfg.curvature = def(HOST_UI_SET_CRT_CURVATURE);
    cfg.vignette = def(HOST_UI_SET_CRT_VIGNETTE);
    cfg.brightness = def(HOST_UI_SET_BRIGHTNESS);
    cfg.gamma = def(HOST_UI_SET_GAMMA);
    return cfg;
}

static uint8_t *frame(int w, int h, unsigned seed)
{
    static const uint8_t level[4] = { 0, 85, 170, 255 };
    uint8_t *p = (uint8_t *)malloc((size_t)w * h * 3);
    if (!p) exit(2);
    for (size_t i = 0; i < (size_t)w * h * 3; i++) {
        seed = seed * 1103515245u + 12345u;
        p[i] = level[seed >> 16 & 3];
    }
    return p;
}

/* The window's canvas rule from src/main.c at the normal 2x scale. */
static HostPresentView view(const HostPresentConfig *cfg, int m, int c, int full)
{
    HostPresentView v = { g_client[c].w, g_client[c].h, 0, 0,
                          g_mode[m].nw, g_mode[m].nh, full };
    ui_virtual_res_for_client(v.client_w,
        host_present_canvas_height(cfg, v.native_w, v.native_h, v.client_h),
        2, v.native_w, v.native_h, &v.frame_w, &v.frame_h, NULL);
    return v;
}

/* ---- the original presentation, as src/main.c had it before #42 ----------- */

static void old_rect(const HostPresentView *v, HostPresentRect *r)
{
    r->x = r->y = 0;
    r->w = v->client_w;
    r->h = v->client_h;
    if (!v->fullscreen) return;
    int s = v->client_w / v->frame_w, sy = v->client_h / v->frame_h;
    if (sy < s) s = sy;
    if (s < 1) s = 1;
    if (s > 16) s = 16;
    r->w = v->frame_w * s;
    r->h = v->frame_h * s;
    r->x = (v->client_w - r->w) / 2;
    r->y = (v->client_h - r->h) / 2;
}

static void old_compose(const HostPresentView *v, const uint8_t *rgb,
                        uint8_t *out)
{
    HostPresentRect r;
    old_rect(v, &r);
    memset(out, 0, (size_t)v->client_w * v->client_h * 3);
    for (int y = 0; y < v->client_h; y++)
        for (int x = 0; x < v->client_w; x++) {
            if (x < r.x || y < r.y || x >= r.x + r.w || y >= r.y + r.h) continue;
            int sx = (int)((long long)(x - r.x) * v->frame_w / r.w);
            int sy = (int)((long long)(y - r.y) * v->frame_h / r.h);
            memcpy(out + ((size_t)y * v->client_w + x) * 3,
                   rgb + ((size_t)sy * v->frame_w + sx) * 3, 3);
        }
}

static void test_default_unchanged(void)
{
    HostPresentConfig cfg = { 0 };
    HostPresent hp = { 0 };
    for (int m = 0; m < N(g_mode); m++)
        for (int c = 0; c < N(g_client); c++)
            for (int full = 0; full < 2; full++) {
                HostPresentView v = view(&cfg, m, c, full);
                HostPresentRect a, b;
                HostPresentImage img;
                size_t n = (size_t)v.client_w * v.client_h * 3;
                old_rect(&v, &a);
                CHECK(host_present_rect(&cfg, &v, &b));
                CHECKF(!memcmp(&a, &b, sizeof a), "rect %dx%d in %dx%d full=%d",
                       v.frame_w, v.frame_h, v.client_w, v.client_h, full);
                uint8_t *src = frame(v.frame_w, v.frame_h, 7);
                uint8_t *want = (uint8_t *)malloc(n), *got = (uint8_t *)malloc(n);
                if (!want || !got) exit(2);
                CHECK(!host_present_filter(&hp, &cfg, &v, src, &img));
                old_compose(&v, src, want);
                host_present_compose(&hp, &cfg, &v, src, got);
                CHECKF(!memcmp(want, got, n), "pixels %dx%d in %dx%d full=%d",
                       v.frame_w, v.frame_h, v.client_w, v.client_h, full);
                int same = 1;
                for (int i = 0; i < 4000; i++) {
                    int x = i * 37 % v.client_w, y = i * 53 % v.client_h, gx, gy;
                    int ox = (x - a.x) * v.frame_w / a.w;
                    int oy = (y - a.y) * v.frame_h / a.h;
                    if (ox < 0) ox = 0;
                    if (oy < 0) oy = 0;
                    if (ox >= v.frame_w) ox = v.frame_w - 1;
                    if (oy >= v.frame_h) oy = v.frame_h - 1;
                    if (!host_present_map(&cfg, &v, x, y, &gx, &gy) ||
                        gx != ox || gy != oy) same = 0;
                }
                CHECKF(same, "mouse %dx%d in %dx%d full=%d",
                       v.frame_w, v.frame_h, v.client_w, v.client_h, full);
                free(src); free(want); free(got);
            }
    CHECK(host_present_display_height(&cfg, 640, 350, 350) == 350);
    CHECK(host_present_canvas_height(&cfg, 640, 350, 701) == 701);
    CHECK(hp.px == NULL);           /* nothing allocated for the default */
}

/* ---- geometry of every setting ------------------------------------------- */

static void test_geometry(void)
{
    for (int k = 0; k < HOST_FILTER_COUNT * HOST_ASPECT_COUNT * HOST_FIT_COUNT; k++) {
        HostPresentConfig cfg = look((HostFilter)(k % HOST_FILTER_COUNT), (HostAspect)(k / HOST_FILTER_COUNT % HOST_ASPECT_COUNT), (HostFit)(k / HOST_FILTER_COUNT / HOST_ASPECT_COUNT));
        int plain = cfg.aspect == HOST_ASPECT_SQUARE && cfg.fit == HOST_FIT_AUTO;
        for (int m = 0; m < N(g_mode); m++)
        for (int c = 0; c < N(g_client); c++)
        for (int full = 0; full < 2; full++) {
            HostPresentView v = view(&cfg, m, c, full);
            HostPresentRect r;
            char at[96];
            snprintf(at, sizeof at, "a%d f%d %dx%d in %dx%d full=%d", cfg.aspect,
                     cfg.fit, v.frame_w, v.frame_h, v.client_w, v.client_h, full);
            CHECK(host_present_rect(&cfg, &v, &r));
            CHECKF(v.frame_w >= v.native_w && v.frame_h >= v.native_h,
                   "canvas %s", at);
            if (!plain)
                CHECKF(r.x >= 0 && r.y >= 0 && r.w > 0 && r.h > 0 &&
                       r.x + r.w <= v.client_w && r.y + r.h <= v.client_h,
                       "inside %s", at);
            CHECKF(abs(v.client_w - r.w - 2 * r.x) <= 1 &&
                   abs(v.client_h - r.h - 2 * r.y) <= 1, "centred %s", at);
            if (cfg.aspect == HOST_ASPECT_STRETCH)
                CHECKF(r.w == v.client_w && r.h == v.client_h, "fills %s", at);
            if (cfg.fit == HOST_FIT_FULL)
                CHECKF(r.w == v.client_w || r.h == v.client_h, "fits %s", at);
            if (cfg.aspect != HOST_ASPECT_STRETCH && (!plain || full)) {
                /* Height that keeps the pixel shape, within rounding. */
                double shape = cfg.aspect == HOST_ASPECT_4_3 ?
                    3.0 * v.native_w / (4.0 * v.native_h) : 1.0;
                double h = (double)r.w * v.frame_h * shape / v.frame_w;
                double tol = 1.0 + (double)v.frame_h * shape / v.frame_w;
                CHECKF(h - r.h <= tol && r.h - h <= tol, "aspect %s", at);
                if (cfg.fit == HOST_FIT_INTEGER && r.w >= v.frame_w)
                    CHECKF(r.w % v.frame_w == 0, "whole-number %s", at);
            }

            /* Mouse: a game pixel's place on screen maps back to it. */
            int bad = 0;
            for (int i = 0; i < 400; i++) {
                int gx = i * 131 % v.frame_w, gy = i * 71 % v.frame_h, x, y;
                int px = r.x + (int)((2LL * gx + 1) * r.w / (2LL * v.frame_w));
                int py = r.y + (int)((2LL * gy + 1) * r.h / (2LL * v.frame_h));
                if (!host_present_map(&cfg, &v, px, py, &x, &y)) bad++;
                /* Exact from 2x up; below that, neighbours can share or skip a
                 * screen pixel. */
                int tx = r.w >= 2 * v.frame_w ? 0 : v.frame_w / r.w + 1;
                int ty = r.h >= 2 * v.frame_h ? 0 : v.frame_h / r.h + 1;
                if (abs(x - gx) > tx || abs(y - gy) > ty) bad++;
            }
            CHECKF(!bad, "round trip %s: %d", at, bad);
            /* host_present_unmap() gives exactly the pixels that map back. */
            bad = 0;
            for (int i = 0; i < 400; i++) {
                HostPresentRect g = { i * 131 % v.frame_w, i * 71 % v.frame_h, 1, 1 };
                HostPresentRect o;
                int ax, ay, bx, by;
                if (!host_present_unmap(&cfg, &v, &g, &o)) { bad++; continue; }
                host_present_map(&cfg, &v, o.x, o.y, &ax, &ay);
                host_present_map(&cfg, &v, o.x + o.w - 1, o.y + o.h - 1, &bx, &by);
                if (r.w >= v.frame_w && (ax != g.x || bx != g.x)) bad++;
                if (r.h >= v.frame_h && (ay != g.y || by != g.y)) bad++;
                host_present_map(&cfg, &v, o.x - 1, o.y - 1, &ax, &ay);
                host_present_map(&cfg, &v, o.x + o.w, o.y + o.h, &bx, &by);
                if (r.w >= v.frame_w && ((g.x > 0 && ax != g.x - 1) ||
                    (g.x < v.frame_w - 1 && bx != g.x + 1))) bad++;
                if (r.h >= v.frame_h && ((g.y > 0 && ay != g.y - 1) ||
                    (g.y < v.frame_h - 1 && by != g.y + 1))) bad++;
                if (o.x < r.x || o.y < r.y || o.w < 1 || o.h < 1 ||
                    o.x + o.w > r.x + r.w || o.y + o.h > r.y + r.h) bad++;
            }
            HostPresentRect whole = { 0, 0, v.frame_w, v.frame_h }, o;
            CHECK(host_present_unmap(&cfg, &v, &whole, &o) &&
                  !memcmp(&o, &r, sizeof r));
            CHECKF(!bad, "unmap %s: %d", at, bad);
            int x0, y0, x1, y1;
            host_present_map(&cfg, &v, r.x - 5, r.y - 5, &x0, &y0);
            host_present_map(&cfg, &v, r.x + r.w + 5, r.y + r.h + 5, &x1, &y1);
            CHECKF(x0 == 0 && y0 == 0 && x1 == v.frame_w - 1 &&
                   y1 == v.frame_h - 1, "border %s", at);
        }
    }
}

/* The mouse hits the pixel that is drawn under it: paint each game pixel with
 * its own position and read the picture back. */
static void test_mouse_hits_drawn_pixel(void)
{
    int fw = 200, fh = 120;
    uint8_t *src = (uint8_t *)malloc((size_t)fw * fh * 3);
    if (!src) exit(2);
    for (int y = 0; y < fh; y++)
        for (int x = 0; x < fw; x++) {
            uint8_t *p = src + ((size_t)y * fw + x) * 3;
            p[0] = (uint8_t)x; p[1] = (uint8_t)y; p[2] = 255;
        }
    static const struct { int w, h; } win[] = {
        { 200, 120 }, { 437, 291 }, { 800, 480 }, { 700, 900 }, { 150, 90 },
    };
    for (int k = 0; k < 2 * HOST_ASPECT_COUNT * HOST_FIT_COUNT; k++)
        for (int c = 0; c < N(win); c++)
            for (int full = 0; full < 2; full++) {
                HostPresentConfig cfg = look((HostFilter)(k % 2), /* nearest and sharp */
                    (HostAspect)(k / 2 % HOST_ASPECT_COUNT), (HostFit)(k / 2 / HOST_ASPECT_COUNT));
                HostPresentView v = { win[c].w, win[c].h, fw, fh, fw, fh, full };
                HostPresent hp = { 0 };
                HostPresentRect r;
                uint8_t *out = (uint8_t *)malloc((size_t)v.client_w * v.client_h * 3);
                if (!out) exit(2);
                host_present_compose(&hp, &cfg, &v, src, out);
                host_present_rect(&cfg, &v, &r);
                int whole = r.w % fw == 0 && r.h % fh == 0;
                int tol = cfg.filter == HOST_FILTER_NEAREST || whole ? 0 :
                          r.w < fw || r.h < fh ? 2 : 1, bad = 0;
                for (int y = 0; y < v.client_h; y++)
                    for (int x = 0; x < v.client_w; x++) {
                        const uint8_t *p = out + ((size_t)y * v.client_w + x) * 3;
                        int gx, gy;
                        if (!p[2]) continue;    /* border */
                        host_present_map(&cfg, &v, x, y, &gx, &gy);
                        if (abs(gx - p[0]) > tol || abs(gy - p[1]) > tol) bad++;
                    }
                CHECKF(!bad, "drawn pixel k%d %dx%d full=%d: %d wrong", k,
                       v.client_w, v.client_h, full, bad);
                free(out);
                host_present_free(&hp);
            }
    free(src);
}

/* A canvas made for s screen pixels per game pixel is drawn at s. */
static void test_whole_scale_kept(void)
{
    static const int width[] = { 1024, 1280, 1366, 1440, 1600, 1680, 1920, 2048,
                                 2160, 2560, 2880, 3440, 3840, 5120 };
    static const struct { HostFit fit; int full; } how[] = {
        { HOST_FIT_AUTO, 1 }, { HOST_FIT_INTEGER, 0 }, { HOST_FIT_INTEGER, 1 },
    };
    for (int k = 0; k < 2 * N(how) * N(g_mode); k++) {
        HostPresentConfig cfg = look(HOST_FILTER_NEAREST, (HostAspect)(k % 2), how[k / 2 % N(how)].fit);
        int m = k / 2 / N(how), nw = g_mode[m].nw, nh = g_mode[m].nh, any = 0;
        for (int i = 0; i < N(width); i++) {
            int bad = 0, seen = 0, first = 0;
            for (int h = 700; h <= 2200; h++)
                for (int base = 1; base <= 2; base++) {
                    HostPresentView v = { width[i], h, 0, 0, nw, nh,
                                          how[k / 2 % N(how)].full };
                    HostPresentRect r;
                    int s;
                    if (!ui_virtual_res_for_client(width[i],
                            host_present_canvas_height(&cfg, nw, nh, h), base,
                            nw, nh, &v.frame_w, &v.frame_h, &s)) continue;
                    seen++;
                    host_present_rect(&cfg, &v, &r);
                    if (r.w != v.frame_w * s && !bad++) first = h;
                }
            CHECKF(!bad, "scale kept: aspect %d fit %d %dx%d mode in "
                   "width %d: %d of %d wrong, first height %d", cfg.aspect,
                   cfg.fit, nw, nh, width[i], bad, seen, first);
            any += seen;
        }
        CHECK(any > 1000);
    }
}

/* scale = auto with 4:3 on screens where 2x does not fit. */
static void test_auto_4_3(void)
{
    HostPresentConfig cfg = look(HOST_FILTER_NEAREST, HOST_ASPECT_4_3, HOST_FIT_AUTO);
    static const struct { int w, h, cw, ch, fw, fh; } t[] = {
        /* work area or screen -> window client, fullscreen picture, 640x350 */
        { 1366, 768, 1024, 768, 1024, 768 }, { 1600, 900, 1200, 900, 1200, 900 },
        { 1366, 728, 968, 726, 971, 728 },   { 1024, 768, 1024, 768, 1024, 768 },
        { 1200, 2000, 1200, 900, 1200, 900 },
        { 1920, 1040, 1280, 960, 0, 0 },     { 600, 400, 640, 480, 533, 400 },
        { 0, 0, 1280, 960, 0, 0 },
    };
    for (int i = 0; i < N(t); i++) {
        int cw, ch;
        host_present_auto_4_3(640, 350, t[i].w, t[i].h, 2, &cw, &ch);
        CHECKF(cw == t[i].cw && ch == t[i].ch, "window in %dx%d is %dx%d",
               t[i].w, t[i].h, cw, ch);
        /* The picture fills that window without a border. */
        HostPresentView v = { cw, ch, 640, 350, 640, 350, 0 };
        HostPresentRect r;
        host_present_rect(&cfg, &v, &r);
        CHECK(r.x == 0 && r.y == 0 && r.w == cw && r.h == ch);
        if (!t[i].fw) continue;
        v.client_w = t[i].w; v.client_h = t[i].h; v.fullscreen = 1;
        ui_virtual_res_for_client(t[i].w,
            host_present_canvas_height(&cfg, 640, 350, t[i].h), 2, 640, 350,
            &v.frame_w, &v.frame_h, NULL);
        host_present_rect(&cfg, &v, &r);
        CHECKF(r.w == t[i].fw && r.h == t[i].fh, "fullscreen %dx%d shows %dx%d",
               t[i].w, t[i].h, r.w, r.h);
    }
}

static void test_sizes(void)
{
    static const int tall[] = { 480, 480, 240, 540 };
    HostPresentConfig cfg = look(HOST_FILTER_NEAREST, HOST_ASPECT_4_3, HOST_FIT_AUTO);
    HostPresentRect r;
    for (int m = 0; m < N(g_mode); m++) {
        int nw = g_mode[m].nw, nh = g_mode[m].nh;
        CHECK(host_present_display_height(&cfg, nw, nh, nh) == tall[m]);
        for (int s = 1; s <= 4; s++)
            CHECK(host_present_canvas_height(&cfg, nw, nh, tall[m] * s) == nh * s);
        /* A window opened at that size is filled exactly. */
        HostPresentView v = { nw * 2, tall[m] * 2, nw, nh, nw, nh, 0 };
        CHECK(host_present_rect(&cfg, &v, &r));
        CHECK(r.x == 0 && r.y == 0 && r.w == v.client_w && r.h == v.client_h);
    }
    /* A larger 4:3 window adds workspace and keeps the pixel shape. */
    HostPresentView big = { 1920, 1440, 0, 0, 640, 350, 0 };
    ui_virtual_res_for_client(1920, host_present_canvas_height(&cfg, 640, 350, 1440),
                              2, 640, 350, &big.frame_w, &big.frame_h, NULL);
    CHECK(big.frame_w == 960 && big.frame_h == 525);
    CHECK(host_present_rect(&cfg, &big, &r));
    CHECK(r.w == 1920 && r.h == 1440);

    HostPresentView none = { 0, 700, 640, 350, 640, 350, 0 };
    HostPresentRect off = { 1919 / 2, 0, 2, 1 };
    CHECK(!host_present_unmap(&cfg, &big, &off, &r) && r.w == 0);
    int gx = 5, gy = 6;
    CHECK(!host_present_rect(&cfg, &none, &r) && r.w == 0);
    CHECK(!host_present_map(&cfg, &none, 1, 1, &gx, &gy) && gx == 5 && gy == 6);
}

/* ---- filters ------------------------------------------------------------- */

static int chan(uint32_t c, int k) { return (int)(c >> (16 - 8 * k) & 255); }

static void test_filters(void)
{
    static const struct { int w, h; } dst[] = {
        { 64, 35 }, { 128, 70 }, { 192, 105 }, { 150, 81 }, { 128, 96 },
        { 40, 20 }, { 333, 111 }, { 1, 1 },
    };
    /* Hashes of the same pictures made by the filters of 0.7.0. */
    static const uint32_t was[2][N(dst)] = {
        { 0x6BF746B5, 0x1BDCFB8D, 0x3D5C6CA5, 0x7EEFDD1F,
          0xDA3CF2ED, 0x2A77C568, 0x4D8C43F8, 0x5D4277B0 },
        { 0x6BF746B5, 0x6110949F, 0xF7765618, 0x8371DABF,
          0x691284EE, 0x2A77C568, 0x49CEB099, 0x5D4277B0 },
    };
    int w = 64, h = 35;
    uint8_t *src = frame(w, h, 99);
    for (int f = HOST_FILTER_SHARP; f < HOST_FILTER_COUNT; f++)
        for (int i = 0; i < N(dst); i++) {
            HostPresentConfig cfg = look((HostFilter)f, HOST_ASPECT_STRETCH, HOST_FIT_AUTO);
            HostPresentView v = { dst[i].w, dst[i].h, w, h, w, h, 0 };
            HostPresent hp = { 0 }, fresh = { 0 };
            HostPresentImage img, other;
            CHECK(host_present_filter(&hp, &cfg, &v, src, &img));
            CHECK(img.y0 == 0 && img.y1 == dst[i].h);
            uint32_t hash = 2166136261u;
            for (int k = 0; k < dst[i].w * dst[i].h; k++)
                hash = (hash ^ img.px[k]) * 16777619u;
            CHECKF(hash == was[f - HOST_FILTER_SHARP][i],
                   "filter %d %dx%d looks as in 0.7.0", f, dst[i].w, dst[i].h);

            if (f == HOST_FILTER_SHARP && dst[i].w % w == 0 && dst[i].h % h == 0) {
                /* Whole-number scales are exact nearest pixels. */
                int same = 1;
                for (int y = 0; y < dst[i].h; y++)
                    for (int x = 0; x < dst[i].w; x++) {
                        const uint8_t *p = src + ((size_t)(y * h / dst[i].h) * w +
                                                  x * w / dst[i].w) * 3;
                        uint32_t c = img.px[y * dst[i].w + x];
                        for (int k = 0; k < 3; k++)
                            if (chan(c, k) != p[k]) same = 0;
                    }
                CHECKF(same, "sharp %dx%d is exact", dst[i].w, dst[i].h);
            }

            /* Same frame again: nothing to redraw. */
            CHECK(host_present_filter(&hp, &cfg, &v, src, &img));
            CHECK(img.y0 == img.y1);
            /* One changed pixel: few rows, same image as from scratch. */
            uint8_t *edit = (uint8_t *)malloc((size_t)w * h * 3);
            if (!edit) exit(2);
            memcpy(edit, src, (size_t)w * h * 3);
            edit[(20 * w + 30) * 3] ^= 0xFF;
            CHECK(host_present_filter(&hp, &cfg, &v, edit, &img));
            CHECK(host_present_filter(&fresh, &cfg, &v, edit, &other));
            CHECK(img.y1 - img.y0 <= 3 * (dst[i].h / h + 1));
            CHECKF(!memcmp(img.px, other.px, (size_t)dst[i].w * dst[i].h * 4),
                   "filter %d %dx%d partial redraw", f, dst[i].w, dst[i].h);
            free(edit);

            /* Back to nearest frees everything. */
            cfg.filter = HOST_FILTER_NEAREST;
            CHECK(!host_present_filter(&hp, &cfg, &v, src, &img) && !hp.px);
            host_present_free(&fresh);
        }
    free(src);
}

static void test_rest(void)
{
    HostPresentConfig cfg = look(HOST_FILTER_CRT, HOST_ASPECT_SQUARE, HOST_FIT_AUTO);
    CHECK(host_present_rest_until(&cfg, 1000, 21000) == 41000);
    CHECK(host_present_rest_until(&cfg, 1000, 1000) == 1000);
    cfg.filter = HOST_FILTER_NEAREST;
    CHECK(host_present_rest_until(&cfg, 1000, 21000) == 0);
}

/* ---- fine controls (#46) ------------------------------------------------- */

static const struct { int w, h; } g_fine[] = {
    { 64, 35 }, { 128, 70 }, { 192, 105 }, { 150, 81 }, { 128, 96 }, { 40, 20 },
    { 333, 111 },
};

/* Everything off is the plain picture again, and brightness and gamma leave the
 * frame alone at 0. */
static void test_neutral(void)
{
    int w = 64, h = 35;
    size_t n = (size_t)w * h * 3;
    uint8_t *src = frame(w, h, 3), *copy = frame(w, h, 3);
    HostPresent hp = { 0 }, other = { 0 };
    HostPresentImage a, b;
    HostPresentConfig off = { .filter = HOST_FILTER_CRT, .aspect = HOST_ASPECT_STRETCH };
    HostPresentConfig sharp = off;
    sharp.filter = HOST_FILTER_SHARP;
    for (int i = 0; i < N(g_fine); i++) {
        HostPresentView v = { g_fine[i].w, g_fine[i].h, w, h, w, h, 0 };
        size_t px = (size_t)v.client_w * v.client_h;
        CHECK(host_present_filter(&hp, &off, &v, src, &a));
        CHECK(host_present_filter(&other, &sharp, &v, src, &b));
        CHECKF(!memcmp(a.px, b.px, px * 4), "CRT with all at 0 is sharp %dx%d",
               v.client_w, v.client_h);
        if (v.client_w % w || v.client_h % h) continue;
        /* Whole-number scale: byte for byte what nearest draws. */
        HostPresentConfig plain = { .aspect = HOST_ASPECT_STRETCH };
        uint8_t *x = (uint8_t *)malloc(px * 3), *y = (uint8_t *)malloc(px * 3);
        if (!x || !y) exit(2);
        host_present_compose(&hp, &off, &v, src, x);
        host_present_compose(&hp, &plain, &v, src, y);
        CHECKF(!memcmp(x, y, px * 3), "CRT with all at 0 is nearest %dx%d",
               v.client_w, v.client_h);
        free(x); free(y);
    }
    HostPresentConfig def_cfg = look(HOST_FILTER_NEAREST, HOST_ASPECT_SQUARE,
                                     HOST_FIT_AUTO);
    host_present_colors(&hp, &def_cfg, copy, w, h);
    CHECK(!memcmp(src, copy, n));
    /* Set and set back. */
    def_cfg.gamma = 50;
    host_present_colors(&hp, &def_cfg, copy, w, h);
    CHECK(memcmp(src, copy, n) != 0);
    memcpy(copy, src, n);
    def_cfg.gamma = 0;
    host_present_colors(&hp, &def_cfg, copy, w, h);
    CHECK(!memcmp(src, copy, n));
    /* The CRT controls do nothing with another filter. */
    HostPresentConfig full = look(HOST_FILTER_SHARP, HOST_ASPECT_STRETCH, HOST_FIT_AUTO);
    full.scanlines = full.mask = full.curvature = full.vignette = 100;
    HostPresentView v = { 150, 81, w, h, w, h, 0 };
    CHECK(host_present_filter(&hp, &full, &v, src, &a));
    CHECK(host_present_filter(&other, &sharp, &v, src, &b));
    CHECK(!memcmp(a.px, b.px, 150 * 81 * 4));
    host_present_free(&hp); host_present_free(&other);
    free(src); free(copy);
}

/* No filter moves by itself: the same frame again changes no row and no pixel. */
static void test_still(void)
{
    int w = 64, h = 35;
    uint8_t *src = frame(w, h, 3);
    HostPresentConfig cfg = { .filter = HOST_FILTER_CRT, .aspect = HOST_ASPECT_STRETCH };
    for (int curve = 0; curve <= 100; curve += 50) {
        HostPresent hp = { 0 };
        HostPresentImage a;
        HostPresentView v = { 640, 350, w, h, w, h, 0 };
        size_t n = 640u * 350 * 4;
        void *first = malloc(n);
        if (!first) exit(2);
        cfg.scanlines = cfg.mask = cfg.softness = cfg.vignette = 100;
        cfg.curvature = curve;
        CHECK(host_present_filter(&hp, &cfg, &v, src, &a) && a.y1 > a.y0);
        memcpy(first, a.px, n);
        for (int i = 0; i < 50; i++) {
            CHECK(host_present_filter(&hp, &cfg, &v, src, &a) && a.y1 <= a.y0);
            CHECK(!memcmp(first, a.px, n));
        }
        free(first);
        host_present_free(&hp);
    }
    free(src);
}

static void test_colors(void)
{
    HostPresent hp = { 0 };
    static const struct { int bright, gamma, in, out; } t[] = {
        { 50, 0, 100, 150 }, { -50, 0, 100, 50 }, { 50, 0, 200, 255 },
        { 0, 100, 85, 147 }, { 0, -50, 85, 28 }, { 0, 100, 1, 16 },
        { 0, 100, 255, 255 }, { -50, 100, 85, 74 }, { 50, 100, 0, 0 },
    };
    for (int i = 0; i < N(t); i++) {
        HostPresentConfig cfg = { .brightness = t[i].bright, .gamma = t[i].gamma };
        uint8_t px[3] = { (uint8_t)t[i].in, 0, 255 };
        host_present_colors(&hp, &cfg, px, 1, 1);
        CHECKF(px[0] == t[i].out && px[1] == 0, "brightness %d gamma %d: %d gives %d",
               t[i].bright, t[i].gamma, t[i].in, px[0]);
    }
    /* No setting reorders levels or makes two EGA levels the same, so the picture
     * stays readable at both ends. */
    for (int b = -50; b <= 50; b += 5)
        for (int g = -50; g <= 100; g += 10) {
            HostPresentConfig cfg = { .brightness = b, .gamma = g };
            uint8_t px[6] = { 0, 85, 170, 255, 0, 0 };
            host_present_colors(&hp, &cfg, px, 2, 1);
            CHECKF(px[0] == 0 && px[1] >= 14 && px[2] > px[1] && px[3] >= px[2] &&
                   px[3] >= 127, "levels at %d/%d: %d %d %d", b, g, px[1], px[2], px[3]);
        }
}

/* Each control changes the picture in its own direction. */
static void test_crt_controls(void)
{
    int w = 32, h = 20, s = 4;
    size_t n = (size_t)w * h * 3;
    uint8_t *white = (uint8_t *)malloc(n);
    if (!white) exit(2);
    memset(white, 170, n);
    HostPresentView v = { w * s, h * s, w, h, w, h, 0 };
    for (int k = 0; k < 3; k++) {
        int last = -1;
        for (int set = 0; set <= 100; set += 5) {
            HostPresentConfig cfg = { .filter = HOST_FILTER_CRT };
            HostPresent hp = { 0 };
            HostPresentImage img;
            if (k == 0) cfg.scanlines = set;
            if (k == 1) cfg.mask = set;
            if (k == 2) cfg.vignette = set;
            CHECK(host_present_filter(&hp, &cfg, &v, white, &img));
            int cw = w * s, mid = (h / 2) * s * cw + cw / 2, seen;
            if (k == 0) {               /* brightest and darkest row */
                int lo = 999, hi = 0;
                for (int y = 0; y < s; y++) {
                    int c = chan(img.px[mid + y * cw], 1);
                    if (c < lo) lo = c;
                    if (c > hi) hi = c;
                }
                seen = hi - lo;
            } else if (k == 1) {        /* red against green in a red column */
                int x = 60;
                seen = chan(img.px[mid - cw / 2 + x], 0) -
                       chan(img.px[mid - cw / 2 + x], 1);
            } else {                    /* middle against corner */
                seen = chan(img.px[mid], 1) - chan(img.px[0], 1);
            }
            CHECKF(set ? seen > last : seen == 0, "control %d at %d: %d", k, set, seen);
            last = seen;
            host_present_free(&hp);
        }
        CHECKF(last > 40, "control %d has a visible range: %d", k, last);
    }
    free(white);
}

static void test_curvature(void)
{
    static const struct { int w, h; } win[] = {
        { 200, 120 }, { 400, 240 }, { 437, 291 }, { 800, 480 }, { 700, 900 },
        { 150, 90 },
    };
    int fw = 200, fh = 120;
    uint8_t *src = (uint8_t *)malloc((size_t)fw * fh * 3);
    HostPresentRect *box = (HostPresentRect *)malloc((size_t)fw * fh * sizeof *box);
    if (!src || !box) exit(2);
    for (int y = 0; y < fh; y++)
        for (int x = 0; x < fw; x++) {
            uint8_t *p = src + ((size_t)y * fw + x) * 3;
            p[0] = (uint8_t)x; p[1] = (uint8_t)y; p[2] = 255;
        }
    for (int c = 0; c < N(win); c++)
        for (int k = 10; k <= 100; k += 30)
            for (int a = 0; a < HOST_ASPECT_COUNT; a++) {
                HostPresentConfig cfg = { .filter = HOST_FILTER_CRT,
                                          .aspect = (HostAspect)a, .curvature = k };
                HostPresentView v = { win[c].w, win[c].h, fw, fh, fw, fh, a & 1 };
                HostPresent hp = { 0 };
                HostPresentImage img;
                HostPresentRect r;
                char at[64];
                snprintf(at, sizeof at, "curve %d %dx%d aspect %d", k, win[c].w,
                         win[c].h, a);
                CHECK(host_present_filter(&hp, &cfg, &v, src, &img));
                host_present_rect(&cfg, &v, &r);
                for (int i = 0; i < fw * fh; i++) {
                    HostPresentRect none = { 99999, 99999, -1, -1 };
                    box[i] = none;
                }
                /* The mouse hits the pixel that is drawn under it. */
                int bad = 0, black = 0;
                int tol = r.w < fw || r.h < fh ? 2 : 1;
                for (int y = 0; y < r.h; y++)
                    for (int x = 0; x < r.w; x++) {
                        uint32_t p = img.px[y * r.w + x];
                        int gx, gy;
                        host_present_map(&cfg, &v, r.x + x, r.y + y, &gx, &gy);
                        if (gx < 0 || gy < 0 || gx >= fw || gy >= fh) { bad++; continue; }
                        if (!(p & 255)) { black++; continue; }
                        if (abs(gx - chan(p, 0)) > tol || abs(gy - chan(p, 1)) > tol)
                            bad++;
                        HostPresentRect *b = &box[gy * fw + gx];    /* x0 y0 x1 y1 */
                        if (x < b->x) b->x = x;
                        if (y < b->y) b->y = y;
                        if (x > b->w) b->w = x;
                        if (y > b->h) b->h = y;
                    }
                CHECKF(!bad, "%s: %d wrong", at, bad);
                /* Only corners go black, and the middle of each edge does not. */
                CHECKF(black > 0 && black < r.w * r.h / 8, "%s: %d black", at, black);
                CHECK(!(img.px[0] & 255) && !(img.px[r.w * r.h - 1] & 255));
                CHECK((img.px[r.w / 2] & 255) && (img.px[r.h / 2 * r.w] & 255) &&
                      (img.px[(r.h - 1) * r.w + r.w / 2] & 255) &&
                      (img.px[r.h / 2 * r.w + r.w - 1] & 255));
                /* host_present_unmap() finds the pixels again. */
                bad = 0;
                for (int i = 0; i < fw * fh; i++) {
                    HostPresentRect g = { i % fw, i / fw, 1, 1 }, o;
                    if (!host_present_unmap(&cfg, &v, &g, &o)) { bad++; continue; }
                    if (o.x < r.x || o.y < r.y || o.x + o.w > r.x + r.w ||
                        o.y + o.h > r.y + r.h) bad++;
                    if (box[i].w < 0) continue;     /* not on screen */
                    if (abs(o.x - r.x - box[i].x) > 1 || abs(o.y - r.y - box[i].y) > 1 ||
                        abs(o.x + o.w - 1 - r.x - box[i].w) > 1 ||
                        abs(o.y + o.h - 1 - r.y - box[i].h) > 1) bad++;
                }
                CHECKF(!bad, "%s: %d boxes wrong", at, bad);
                /* A small change redraws few rows and gives the full picture. */
                HostPresent fresh = { 0 };
                HostPresentImage part, all;
                src[(50 * fw + 30) * 3] ^= 0xFF;
                CHECK(host_present_filter(&hp, &cfg, &v, src, &part));
                CHECK(host_present_filter(&fresh, &cfg, &v, src, &all));
                CHECKF(!memcmp(part.px, all.px, (size_t)r.w * r.h * 4), "%s: partial",
                       at);
                CHECK(part.y1 > part.y0 && part.y1 - part.y0 < r.h / 4);
                CHECK(host_present_filter(&hp, &cfg, &v, src, &part));
                CHECK(part.y0 == part.y1);
                src[(50 * fw + 30) * 3] ^= 0xFF;
                host_present_free(&hp);
                host_present_free(&fresh);
            }
    free(src);
    free(box);
}

/* Average brightness of a flat white picture, per output row. */
static void test_crt_look(void)
{
    uint8_t white[16 * 10 * 3], black[16 * 10 * 3];
    memset(white, 255, sizeof white);
    memset(black, 0, sizeof black);
    HostPresentConfig cfg = look(HOST_FILTER_CRT, HOST_ASPECT_STRETCH, HOST_FIT_AUTO);
    for (int s = 1; s <= 6; s++) {
        HostPresentView v = { 16 * s, 10 * s, 16, 10, 16, 10, 0 };
        HostPresent hp = { 0 };
        HostPresentImage img;
        CHECK(host_present_filter(&hp, &cfg, &v, white, &img));
        int lo = 999, hi = 0;
        for (int y = 0; y < s; y++) {
            int sum = 0;
            for (int x = 0; x < 12 * s; x++) sum += chan(img.px[y * 16 * s + x], 1);
            sum /= 12 * s;
            if (sum < lo) lo = sum;
            if (sum > hi) hi = sum;
        }
        if (s == 1) CHECK(lo == 255 && hi == 255);  /* too small for patterns */
        else CHECKF(hi - lo >= 30 && lo >= 100, "scanlines at %dx: %d..%d", s, lo, hi);
        CHECK(host_present_filter(&hp, &cfg, &v, black, &img));
        int dark = 1;
        for (int i = 0; i < 160 * s * s; i++) if (img.px[i] != 0xFF000000u) dark = 0;
        CHECK(dark);
        host_present_free(&hp);
    }
}

static double ms_since(clock_t t) { return (clock() - t) * 1000.0 / CLOCKS_PER_SEC; }

/* The game frame with flat areas and text, unlike frame()'s noise. */
static uint8_t *plain_frame(int w, int h, int seed)
{
    uint8_t *p = (uint8_t *)malloc((size_t)w * h * 3);
    if (!p) exit(2);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            memset(p + ((size_t)y * w + x) * 3,
                   (x / 24 + y / 14 + seed) % 4 == 0 && (x * 7 + y * 3) % 5 < 2 ? 0 : 170, 3);
    return p;
}

static int bench(void)
{
    static const struct { int fw, fh, w, h; } size[] = {
        { 640, 350, 1280, 700 }, { 960, 525, 1920, 1080 },
        { 960, 540, 3840, 2160 },
    };
    static const char *const name[] = { "nearest", "gamma", "sharp", "crt",
                                        "crt all on" };
    for (int i = 0; i < N(size); i++)
        for (int f = 0; f < N(name); f++) {
            HostPresentConfig cfg = look(f < 2 ? HOST_FILTER_NEAREST : f == 2 ?
                HOST_FILTER_SHARP : HOST_FILTER_CRT, HOST_ASPECT_STRETCH, HOST_FIT_AUTO);
            HostPresentView v = { size[i].w, size[i].h, size[i].fw, size[i].fh,
                                  size[i].fw, size[i].fh, 0 };
            HostPresent hp = { 0 };
            HostPresentImage img;
            size_t n = (size_t)v.frame_w * v.frame_h * 3;
            uint8_t *work = (uint8_t *)malloc(n);
            double ms[3];
            if (!work) exit(2);
            if (f == 1) cfg.gamma = 20;
            if (f == 4) cfg.curvature = cfg.vignette = 50;
            for (int m = 0; m < 3; m++) {   /* noise, flat areas, cursor only */
                uint8_t *src[2];
                int runs = f < 2 ? 400 : m == 2 ? 200 : 30;
                double copy = 0;
                for (int k = 0; k < 2; k++)
                    src[k] = m ? plain_frame(v.frame_w, v.frame_h, m == 2 ? 0 : k) :
                                 frame(v.frame_w, v.frame_h, (unsigned)k + 1);
                if (m == 2)
                    for (int y = 100; y < 116; y++) src[1][(y * v.frame_w + 9) * 3] ^= 85;
                for (int pass = 0; pass < 2; pass++) {
                    clock_t t = clock();
                    for (int k = 0; k < runs; k++) {
                        memcpy(work, src[k & 1], n);
                        if (!pass) continue;    /* time of the copy alone */
                        host_present_colors(&hp, &cfg, work, v.frame_w, v.frame_h);
                        host_present_filter(&hp, &cfg, &v, work, &img);
                    }
                    if (pass) ms[m] = (ms_since(t) - copy) / runs;
                    else copy = ms_since(t);
                }
                free(src[0]); free(src[1]);
            }
            printf("%-10s %dx%d -> %dx%d: noise %.2f ms, game-like %.2f ms, "
                   "cursor %.2f ms\n", name[f], v.frame_w, v.frame_h, v.client_w,
                   v.client_h, ms[0], ms[1], ms[2]);
            host_present_free(&hp);
            free(work);
        }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "--bench")) return bench();
    test_default_unchanged();
    test_geometry();
    test_mouse_hits_drawn_pixel();
    test_whole_scale_kept();
    test_auto_4_3();
    test_sizes();
    test_filters();
    test_rest();
    test_crt_look();
    test_neutral();
    test_still();
    test_colors();
    test_crt_controls();
    test_curvature();
    return ht_finish("host_present");
}
