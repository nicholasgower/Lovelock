/*
 * window_size_test.c - window sizes and moves between monitors (issue #73).
 *
 * host-test-sources: src/recomp/host/window_size.c src/recomp/host/host_dpi.c src/recomp/host/host_present.c
 */
#include "host_test.h"
#include "recomp/host/window_size.h"
#include "recomp/host/host_dpi.h"

#define N(a) ((int)(sizeof(a) / sizeof(a)[0]))

static const int DPI[] = { 96, 120, 144, 168, 192, 288 };

/* A 4K work area with a title bar and borders as on Windows. */
static WindowSizing on(enum HostScaleMode mode, HostAspect aspect, int dpi, int w,
                       int h)
{
    WindowSizing s = { mode, { HOST_FILTER_NEAREST, aspect, HOST_FIT_AUTO }, 640, 350,
                       dpi, 0, w, h, w - 16 * dpi / 96, h - 39 * dpi / 96, 1 };
    return s;
}

static void test_default(void)
{
    static const int want[5][6] = {
        { 2, 2, 3, 3, 4, 5 }, { 1, 1, 1, 2, 2, 3 }, { 2, 2, 3, 3, 4, 6 },
        { 3, 4, 4, 5, 6, 9 }, { 5, 5, 5, 5, 5, 5 },
    };
    int w, h;
    for (int m = 0; m < 5; m++)
        for (int d = 0; d < N(DPI); d++) {
            WindowSizing s = on((enum HostScaleMode)m, HOST_ASPECT_SQUARE, DPI[d],
                                3840, 2040);
            window_size_default(&s, &w, &h);
            CHECKF(w == 640 * want[m][d] && h == 350 * want[m][d],
                   "mode %d at %d dpi: %dx%d", m, DPI[d], w, h);
        }
    /* 1920x1200 with a taskbar at 150%: 3x would leave no room for the borders.  At
     * 100% they still do not count. */
    static const struct { enum HostScaleMode mode; int dpi, w, h, k; } t[] = {
        { HOST_SCALE_AUTO, 144, 1920, 1128, 2 }, { HOST_SCALE_AUTO, 144, 1944, 1128, 3 },
        { HOST_SCALE_AUTO, 144, 1944, 1100, 2 }, { HOST_SCALE_AUTO, 96, 1280, 700, 2 },
        { HOST_SCALE_AUTO, 96, 1279, 700, 1 },   { HOST_SCALE_FIT, 144, 1920, 1128, 2 },
        { HOST_SCALE_FIT, 96, 1920, 1050, 3 },
    };
    for (int i = 0; i < N(t); i++) {
        WindowSizing s = on(t[i].mode, HOST_ASPECT_SQUARE, t[i].dpi, t[i].w, t[i].h);
        window_size_default(&s, &w, &h);
        CHECKF(w == 640 * t[i].k && h == 350 * t[i].k, "%dx%d at %d dpi: %dx%d",
               t[i].w, t[i].h, t[i].dpi, w, h);
    }
    /* Unknown work area, and systems that do not limit. */
    WindowSizing s = on(HOST_SCALE_AUTO, HOST_ASPECT_SQUARE, 96, 0, 0);
    window_size_default(&s, &w, &h);
    CHECK(w == 1280 && h == 700);
    s = on(HOST_SCALE_AUTO, HOST_ASPECT_SQUARE, 96, 800, 600);
    s.limit = 0;
    window_size_default(&s, &w, &h);
    CHECK(w == 1280 && h == 700);
}

/* On Windows the size is asked for twice: WM_GETDPISCALEDSIZE while the window
 * still counts as being at the old scaling, then WM_DPICHANGED.  Both must agree,
 * and a move back must give the old size. */
static void test_moves(void)
{
    static const int custom[][2] = { { 0, 0 }, { 1001, 703 }, { 900, 500 },
                                     { 1600, 900 } };
    static const HostAspect aspect[] = { HOST_ASPECT_SQUARE, HOST_ASPECT_4_3 };
    for (int m = 0; m < 5; m++)
        for (int a = 0; a < N(aspect); a++)
            for (int c = 0; c < N(custom); c++)
                for (int from = 0; from < N(DPI); from++)
                    for (int to = 0; to < N(DPI); to++) {
                        enum HostScaleMode mode = (enum HostScaleMode)m;
                        WindowSizing now = on(mode, aspect[a], DPI[from], 7680, 4240);
                        WindowSizing next = on(mode, aspect[a], DPI[to], 7680, 4240);
                        int base = m == HOST_SCALE_1 ? 1 : 2;
                        int w = custom[c][0], h = custom[c][1], w1, h1, w2, h2, dw, dh;
                        window_size_default(&now, &dw, &dh);
                        if (!w) { w = dw; h = dh; }
                        else host_dpi_resize(&w, &h, base, 96, DPI[from], 0);
                        window_size_rescaled(&now, &next, w, h, DPI[from], &w1, &h1);
                        window_size_rescaled(&now, &next, w, h, DPI[from], &w2, &h2);
                        CHECKF(w1 == w2 && h1 == h2, "mode %d: %dx%d, then %dx%d", m,
                               w1, h1, w2, h2);
                        window_size_default(&next, &dw, &dh);
                        if (!custom[c][0])
                            CHECKF(w1 == dw && h1 == dh,
                                   "mode %d aspect %d %d -> %d dpi: %dx%d, not %dx%d",
                                   m, a, DPI[from], DPI[to], w1, h1, dw, dh);
                        /* After the resize the size is the one that was asked for:
                         * asking again changes nothing. */
                        window_size_rescaled(&next, &next, w1, h1, DPI[to], &w2, &h2);
                        CHECKF(w1 == w2 && h1 == h2, "mode %d: not stable", m);
                        window_size_rescaled(&next, &now, w1, h1, DPI[to], &w2, &h2);
                        CHECKF(w2 - w <= 1 && w - w2 <= 1 && h2 - h <= 1 && h - h2 <= 1,
                               "mode %d %d -> %d dpi and back: %dx%d, not %dx%d", m,
                               DPI[from], DPI[to], w2, h2, w, h);
                    }
}

static void test_details(void)
{
    WindowSizing big = on(HOST_SCALE_AUTO, HOST_ASPECT_SQUARE, 96, 3840, 2040);
    WindowSizing small = on(HOST_SCALE_AUTO, HOST_ASPECT_SQUARE, 144, 1800, 1000);
    int w, h;
    /* The default size is chosen again, not only converted. */
    window_size_rescaled(&big, &small, 1280, 700, 96, &w, &h);
    CHECK(w == 1280 && h == 700);
    /* A custom size shrinks to the room. */
    window_size_rescaled(&big, &small, 1600, 900, 96, &w, &h);
    CHECK(w == small.room_w && h == small.room_h);
    small.limit = 0;
    window_size_rescaled(&big, &small, 1600, 900, 96, &w, &h);
    CHECK(w == 2400 && h == 1350);
    /* The size can be older than the scaling: the window was in fullscreen when it
     * moved from 100 to 150%, and goes on to 200%. */
    WindowSizing mid = on(HOST_SCALE_AUTO, HOST_ASPECT_SQUARE, 144, 3840, 2040);
    WindowSizing top = on(HOST_SCALE_AUTO, HOST_ASPECT_SQUARE, 192, 3840, 2040);
    window_size_rescaled(&mid, &top, 1000, 600, 96, &w, &h);
    CHECK(w == 2000 && h == 1200);
    /* No size yet. */
    window_size_rescaled(&big, &mid, 0, 0, 0, &w, &h);
    CHECK(w == 1920 && h == 1050);
    /* Fit follows the new work area. */
    big.mode = small.mode = HOST_SCALE_FIT;
    window_size_rescaled(&big, &small, 3200, 1750, 96, &w, &h);
    CHECK(w == 1280 && h == 700);
}

int main(void)
{
    test_default();
    test_moves();
    test_details();
    return ht_finish("window_size");
}
