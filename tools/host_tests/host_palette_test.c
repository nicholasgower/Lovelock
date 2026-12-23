/*
 * host_palette_test.c - the color sets for color blindness (issue #61).
 *
 * Colors are compared with CIEDE2000 after simulating each kind of color
 * blindness with published models, in full strength:
 *   Brettel, Vienot, Mollon 1997, "Computerized simulation of color appearance
 *     for dichromats", J. Opt. Soc. Am. A 14(10).  Matrices for sRGB from
 *     libDaltonLens (public domain).
 *   Machado, Oliveira, Fernandes 2009, "A Physiologically-based Model for
 *     Simulation of Color Vision Deficiency", IEEE TVCG 15(6), table 1.  Not for
 *     tritanopia, which that model only approximates.
 *   Sharma, Wu, Dalal 2005, "The CIEDE2000 color-difference formula", Color Res.
 *     Appl. 30(1), with some of its test pairs below.
 * Contrast is the ratio of WCAG 2.2.
 *
 * host-test-sources: src/recomp/host/host_palette.c src/recomp/host/host_present.c
 * host-test-sources: src/recomp/host/map_palette.c
 */
#include "host_test.h"
#include "recomp/host/host_palette.h"
#include "recomp/host/host_present.h"
#include "recomp/host/guest_map_view.h"
#include "recomp/host/map_classes.h"
#include "recomp/host/map_palette.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define N(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define RAD (3.14159265358979323846 / 180)

enum { BLACK, BLUE, GREEN, CYAN, RED, MAGENTA, BROWN, LGREY, DGREY, LBLUE, LGREEN,
       LCYAN, LRED, LMAGENTA, YELLOW, WHITE };
static const char *const g_name[16] = {
    "black", "blue", "green", "cyan", "red", "magenta", "brown", "light grey",
    "dark grey", "light blue", "light green", "light cyan", "light red",
    "light magenta", "yellow", "white"
};

typedef struct Vec { double v[3]; } Vec;

static Vec linear(uint32_t rgb)
{
    Vec o;
    for (int i = 0; i < 3; i++) {
        double c = (rgb >> (16 - 8 * i) & 255) / 255.0;
        o.v[i] = c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
    }
    return o;
}

static Vec apply(const double m[9], Vec a)
{
    Vec o;
    for (int i = 0; i < 3; i++) {
        double s = m[3 * i] * a.v[0] + m[3 * i + 1] * a.v[1] + m[3 * i + 2] * a.v[2];
        o.v[i] = s < 0 ? 0 : s > 1 ? 1 : s;
    }
    return o;
}

/* By HostPalette - 1: protanopia, deuteranopia, tritanopia. */
static const struct { double a[9], b[9], normal[3]; } g_brettel[3] = {
    { { .14980, 1.19548, -.34528, .10764, .84864, .04372, .00384, -.00540, 1.00156 },
      { .14570, 1.16172, -.30742, .10816, .85291, .03892, .00386, -.00524, 1.00139 },
      { .00048, .00393, -.00441 } },
    { { .36477, .86381, -.22858, .26294, .64245, .09462, -.02006, .02728, .99278 },
      { .37298, .88166, -.25464, .25954, .63506, .10540, -.01980, .02784, .99196 },
      { -.00281, -.00611, .00892 } },
    { { 1.01277, .13548, -.14826, -.01243, .86812, .14431, .07589, .80500, .11911 },
      { .93678, .18979, -.12657, .06154, .81526, .12320, -.37562, 1.12767, .24796 },
      { .03901, -.02788, -.01113 } },
};
static const double g_machado[2][9] = {
    { .152286, 1.052583, -.204868, .114503, .786281, .099216,
      -.003882, -.048116, 1.051998 },
    { .367322, .860646, -.227968, .280085, .672501, .047413,
      -.011820, .042940, .968881 },
};

static Vec brettel(int kind, Vec c)
{
    const double *n = g_brettel[kind].normal;
    int side = n[0] * c.v[0] + n[1] * c.v[1] + n[2] * c.v[2] >= 0;
    return apply(side ? g_brettel[kind].a : g_brettel[kind].b, c);
}

static Vec to_lab(Vec c)
{
    static const double M[9] = { .4124564, .3575761, .1804375, .2126729, .7151522,
                                 .0721750, .0193339, .1191920, .9503041 };
    double f[3];
    for (int i = 0; i < 3; i++) {
        const double *m = M + 3 * i;
        double t = (m[0] * c.v[0] + m[1] * c.v[1] + m[2] * c.v[2]) /
                   (m[0] + m[1] + m[2]);
        f[i] = t > 216.0 / 24389 ? cbrt(t) : (24389.0 / 27 * t + 16) / 116;
    }
    Vec o = { { 116 * f[1] - 16, 500 * (f[0] - f[1]), 200 * (f[1] - f[2]) } };
    return o;
}

static double hue(double a, double b)
{
    double h = a == 0 && b == 0 ? 0 : atan2(b, a) / RAD;
    return h < 0 ? h + 360 : h;
}

static double ciede2000(Vec p, Vec q)
{
    double c = (hypot(p.v[1], p.v[2]) + hypot(q.v[1], q.v[2])) / 2;
    double g = 1 + (1 - sqrt(pow(c, 7) / (pow(c, 7) + pow(25, 7)))) / 2;
    double a1 = p.v[1] * g, a2 = q.v[1] * g;
    double c1 = hypot(a1, p.v[2]), c2 = hypot(a2, q.v[2]);
    double h1 = hue(a1, p.v[2]), h2 = hue(a2, q.v[2]), dh = h2 - h1, hm = h1 + h2;
    if (c1 * c2 < 1e-9) {
        dh = 0;
    } else {
        hm = fabs(h1 - h2) <= 180 ? hm / 2 : hm < 360 ? hm / 2 + 180 : hm / 2 - 180;
        dh = dh > 180 ? dh - 360 : dh < -180 ? dh + 360 : dh;
    }
    double dH = 2 * sqrt(c1 * c2) * sin(dh / 2 * RAD);
    double l = (p.v[0] + q.v[0]) / 2 - 50, cm = (c1 + c2) / 2;
    double t = 1 - .17 * cos((hm - 30) * RAD) + .24 * cos(2 * hm * RAD) +
               .32 * cos((3 * hm + 6) * RAD) - .20 * cos((4 * hm - 63) * RAD);
    double sl = 1 + .015 * l * l / sqrt(20 + l * l), sc = 1 + .045 * cm;
    double sh = 1 + .015 * cm * t, e = (hm - 275) / 25;
    double rt = -2 * sqrt(pow(cm, 7) / (pow(cm, 7) + pow(25, 7))) *
                sin(60 * exp(-e * e) * RAD);
    double x = (q.v[0] - p.v[0]) / sl, y = (c2 - c1) / sc, z = dH / sh;
    return sqrt(x * x + y * y + z * z + rt * y * z);
}

/* The distance as seen with a kind of color blindness, by the stricter model.
 * kind -1 is normal vision. */
static double seen_apart(int kind, uint32_t a, uint32_t b)
{
    Vec p = linear(a), q = linear(b);
    if (kind < 0) return ciede2000(to_lab(p), to_lab(q));
    double d = ciede2000(to_lab(brettel(kind, p)), to_lab(brettel(kind, q)));
    if (kind < 2) {
        double m = ciede2000(to_lab(apply(g_machado[kind], p)),
                             to_lab(apply(g_machado[kind], q)));
        if (m < d) d = m;
    }
    return d;
}

static double closest(int kind, const uint32_t *c, int n, int *a, int *b)
{
    double least = 1e9;
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++) {
            double d = seen_apart(kind, c[i], c[j]);
            if (d < least) { least = d; *a = i; *b = j; }
        }
    return least;
}

static double contrast(uint32_t a, uint32_t b)
{
    Vec p = linear(a), q = linear(b);
    double x = .2126 * p.v[0] + .7152 * p.v[1] + .0722 * p.v[2] + .05;
    double y = .2126 * q.v[0] + .7152 * q.v[1] + .0722 * q.v[2] + .05;
    return x > y ? x / y : y / x;
}

static void test_math(void)
{
    static const struct { Vec a, b; double d; } t[] = {     /* Sharma et al. */
        { { { 50, 2.6772, -79.7751 } }, { { 50, 0, -82.7485 } }, 2.0425 },
        { { { 50, -1, 2 } }, { { 50, 0, 0 } }, 2.3669 },
        { { { 50, 2.4900, -.0010 } }, { { 50, -2.4900, .0011 } }, 7.2195 },
        { { { 50, 2.5, 0 } }, { { 73, 25, -18 } }, 27.1492 },
        { { { 22.7233, 20.0904, -46.6940 } }, { { 23.0331, 14.9730, -42.5619 } },
          2.0373 },
        { { { 2.0776, .0795, -1.1350 } }, { { .9033, -.0636, -.5514 } }, .9082 },
    };
    for (int i = 0; i < N(t); i++)
        CHECKF(fabs(ciede2000(t[i].a, t[i].b) - t[i].d) < 5e-4, "pair %d: %.4f", i,
               ciede2000(t[i].a, t[i].b));
    CHECK(fabs(contrast(0, 0xFFFFFF) - 21) < 1e-6);
    /* Greys look the same to everyone. */
    for (int k = 0; k < 3; k++)
        CHECK(ciede2000(to_lab(linear(0x808080)),
                        to_lab(brettel(k, linear(0x808080)))) < 0.5);
}

static void test_sets(void)
{
    const uint32_t *ega = host_palette_colors(HOST_PALETTE_ORIGINAL);
    int a = 0, b = 0;
    CHECK(host_palette_colors(-1) == ega && host_palette_colors(99) == ega);
    for (int kind = 0; kind < 3; kind++) {
        double was = closest(kind, ega, 16, &a, &b);
        printf("  %-13s original %.1f (%s, %s)", kind == 0 ? "protanopia" :
               kind == 1 ? "deuteranopia" : "tritanopia", was, g_name[a], g_name[b]);
        CHECKF(was < 7, "the original needs help: %.1f", was);
        const uint32_t *c = host_palette_colors(HOST_PALETTE_PROTANOPIA + kind);
        double is = closest(kind, c, 16, &a, &b);
        printf(", set %.1f (%s, %s)", is, g_name[a], g_name[b]);
        CHECKF(is >= 14, "set %d: %s and %s %.1f apart", kind, g_name[a], g_name[b], is);
        is = closest(-1, c, 16, &a, &b);
        printf(", normal vision %.1f\n", is);
        CHECKF(is >= 14, "set %d, normal vision: %.1f", kind, is);
    }
    CHECK(closest(-1, host_palette_colors(HOST_PALETTE_HIGH_CONTRAST), 16, &a, &b) >= 14);

    for (int p = 1; p < HOST_PALETTE_COUNT; p++) {
        const uint32_t *c = host_palette_colors(p);
        CHECK(c[BLACK] == 0 && c[WHITE] == 0xFFFFFF);
        CHECK((c[LGREY] & 255) * 0x10101 == c[LGREY]);
        CHECK((c[DGREY] & 255) * 0x10101 == c[DGREY]);
        for (int i = 0; i < 16; i++) {
            /* Names in the game's help stay right. */
            Vec o = to_lab(linear(ega[i])), n = to_lab(linear(c[i]));
            double h = fabs(hue(o.v[1], o.v[2]) - hue(n.v[1], n.v[2]));
            if (h > 180) h = 360 - h;
            CHECKF(i == BLACK || i == LGREY || i == DGREY || i == WHITE || h < 20,
                   "set %d: %s turned by %.0f degrees", p, g_name[i], h);
            CHECK(host_palette_map(p, ega[i]) == c[i]);
        }
        static const int pair[][2] = {
            { BLUE, LBLUE }, { GREEN, LGREEN }, { CYAN, LCYAN }, { RED, LRED },
            { MAGENTA, LMAGENTA }, { BROWN, YELLOW }, { DGREY, LGREY }, { LGREY, WHITE }
        };
        for (int i = 0; i < N(pair); i++)
            CHECKF(to_lab(linear(c[pair[i][1]])).v[0] >
                   to_lab(linear(c[pair[i][0]])).v[0] + 8, "set %d: %s is lighter", p,
                   g_name[pair[i][1]]);
        CHECK(host_palette_map(p, 0x123456) == 0x123456);
    }
}

/* Text and its background in the game's windows and menus. */
static void test_contrast(void)
{
    static const struct { int text, back; double high; } t[] = {
        { BLACK, LGREY, 4.5 }, { BLACK, WHITE, 4.5 }, { DGREY, WHITE, 4.5 },
        { DGREY, LGREY, 3 },                        /* disabled */
        { WHITE, LGREY, 3 },                        /* inactive title */
        { RED, LGREY, 4.5 }, { BLUE, LGREY, 4.5 }, { BLUE, CYAN, 4.5 },
        { BLUE, LCYAN, 4.5 }, { DGREY, LCYAN, 4.5 }, { CYAN, DGREY, 4.5 },
        { BLACK, CYAN, 4.5 }, { BLACK, YELLOW, 4.5 }, { BLUE, WHITE, 4.5 },
        { RED, WHITE, 4.5 }, { WHITE, GREEN, 4.5 }, { MAGENTA, BLACK, 3 },
    };
    const uint32_t *ega = host_palette_colors(HOST_PALETTE_ORIGINAL);
    for (int i = 0; i < N(t); i++)
        for (int p = 1; p < HOST_PALETTE_COUNT; p++) {
            const uint32_t *c = host_palette_colors(p);
            double was = contrast(ega[t[i].text], ega[t[i].back]);
            double is = contrast(c[t[i].text], c[t[i].back]);
            double need = p == HOST_PALETTE_HIGH_CONTRAST ? t[i].high :
                          .88 * (was < 4.5 ? was : 4.5);
            CHECKF(is >= need - .01, "set %d: %s on %s %.2f, was %.2f", p,
                   g_name[t[i].text], g_name[t[i].back], is, was);
        }
}

static void test_frame(void)
{
    const uint32_t *ega = host_palette_colors(HOST_PALETTE_ORIGINAL);
    HostPresent hp = { 0 };
    uint8_t src[64 * 3 + 3], px[sizeof src];
    for (int i = 0; i < 65; i++) {      /* the 16, other EGA colors, one other */
        uint32_t c = i < 16 ? ega[i] : i == 64 ? 0x565555 :
            (uint32_t)((i >> 4) * 85 << 16 | (i >> 2 & 3) * 85 << 8 | (i & 3) * 85);
        src[3 * i] = (uint8_t)(c >> 16);
        src[3 * i + 1] = (uint8_t)(c >> 8);
        src[3 * i + 2] = (uint8_t)c;
    }
    /* Through every set and back: off is the exact original each time. */
    for (int p = 0; p < 2 * HOST_PALETTE_COUNT; p++) {
        HostPresentConfig cfg = { .palette = p & 1 ? p / 2 : 0 };
        memcpy(px, src, sizeof px);
        host_present_colors(&hp, &cfg, px, 65, 1);
        if (!cfg.palette) { CHECK(!memcmp(px, src, sizeof px)); continue; }
        for (int i = 0; i < 65; i++) {
            uint32_t s = (uint32_t)src[3 * i] << 16 | src[3 * i + 1] << 8 | src[3 * i + 2];
            uint32_t d = (uint32_t)px[3 * i] << 16 | px[3 * i + 1] << 8 | px[3 * i + 2];
            CHECKF(d == host_palette_map(cfg.palette, s), "set %d: %06X gives %06X",
                   cfg.palette, (unsigned)s, (unsigned)d);
        }
    }
    /* Gamma works on the new color, and alone after the set is off again. */
    HostPresentConfig both = { .gamma = 40, .palette = HOST_PALETTE_TRITANOPIA };
    HostPresentConfig gamma = { .gamma = 40 };
    uint8_t want[3] = { 0x0D, 0x7F, 0x00 }, got[3] = { 0, 170, 0 };
    host_present_colors(&hp, &gamma, want, 1, 1);
    host_present_colors(&hp, &both, got, 1, 1);
    CHECK(!memcmp(want, got, 3));
    host_present_free(&hp);
}

/* Host maps must not need color at all: where two classes of a layer look alike to
 * someone, their patterns differ.  dashboard_test.c does the same for charts. */
static void test_maps(void)
{
    int alike = 0;
    for (int layer = 0; layer < GUEST_LAYER_COUNT; layer++)
        for (int i = 0; i < MAP_CLASSES_MAX; i++)
            for (int j = i + 1; j < MAP_CLASSES_MAX; j++) {
                MapStyle a = map_palette_style(layer, i), b = map_palette_style(layer, j);
                if (a.color == 0xFF000000u || b.color == 0xFF000000u) continue;
                for (int kind = 0; kind < 3; kind++) {
                    if (seen_apart(kind, a.color, b.color) >= 14) continue;
                    alike++;
                    CHECKF(a.pattern != b.pattern, "layer %d: %d and %d", layer, i, j);
                }
                CHECK(a.pattern != b.pattern);
            }
    CHECKF(alike > 0, "colors alone are not enough");
}

int main(void)
{
    test_math();
    test_sets();
    test_contrast();
    test_frame();
    test_maps();
    return ht_finish("host_palette");
}
