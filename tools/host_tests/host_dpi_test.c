/*
 * host_dpi_test.c - monitor scaling (issue #73).
 *
 * host-test-sources: src/recomp/host/host_dpi.c src/recomp/host/host_present.c
 */
#include "host_test.h"
#include "recomp/host/host_dpi.h"
#include "recomp/host/host_present.h"
#include "recomp/ui_geometry.h"

/* Inside long loops: count only failures. */
#define CHECKQ(cond) do { if (!(cond)) CHECK(cond); } while (0)
#define N(a) ((int)(sizeof(a) / sizeof(a)[0]))

static const int DPI[] = { 96, 120, 144, 168, 192, 288 };

static void test_scale(void)
{
    /* 100, 125, 150, 175, 200 and 300% */
    static const int want[3][6] = {
        { 1, 1, 1, 2, 2, 3 }, { 2, 2, 3, 3, 4, 6 }, { 3, 4, 4, 5, 6, 9 },
    };
    for (int s = 1; s <= 3; s++)
        for (int i = 0; i < N(DPI); i++)
            CHECKF(host_dpi_scale(s, DPI[i]) == want[s - 1][i], "%dx at %d dpi: %d",
                   s, DPI[i], host_dpi_scale(s, DPI[i]));
    CHECK(host_dpi_scale(0, 96) == 1 && host_dpi_scale(2, 0) == 2);
    CHECK(host_dpi_scale(2, -5) == 2 && host_dpi_scale(2, 1 << 30) == 10);
    /* Automatic: what fits.  At 100% this is the old rule, 2x or 1x. */
    for (int w = 600; w < 2000; w += 7)
        for (int h = 300; h < 1200; h += 13) {
            int cw, ch;
            ui_target_client_size_for(640, 350, w, h, &cw, &ch);
            if (host_dpi_auto_scale(640, 350, w, h, 96) != cw / 640)
                CHECKF(0, "automatic scale in %dx%d", w, h);
        }
    CHECK(host_dpi_auto_scale(640, 350, 1920, 1080, 144) == 3);
    CHECK(host_dpi_auto_scale(640, 350, 1920, 1008, 144) == 2);
    CHECK(host_dpi_auto_scale(640, 350, 3840, 2088, 192) == 4);
    CHECK(host_dpi_auto_scale(640, 350, 800, 500, 288) == 1);
    CHECK(host_dpi_auto_scale(640, 350, 0, 0, 144) == 3);
}

static void canvas(int w, int h, int scale, int dpi, int points, int *vw, int *vh)
{
    ui_virtual_res_for_client_max(host_dpi_to_px(w, dpi, points),
                                  host_dpi_to_px(h, dpi, points),
                                  host_dpi_scale(scale, dpi), host_dpi_scale(2, dpi),
                                  640, 350, vw, vh, NULL);
}

/* Moving to any monitor and back keeps the size, and the game sees nothing. */
static void test_move(void)
{
    static const int size[][2] = {
        { 1280, 700 }, { 1920, 1050 }, { 1001, 703 }, { 1600, 900 }, { 640, 350 },
    };
    for (int points = 0; points < 2; points++)
        for (int scale = 1; scale <= 2; scale++)
            for (int s = 0; s < N(size); s++)
                for (int b = 0; b < N(DPI); b++) {
                    int w = size[s][0], h = size[s][1], vw, vh, vw2, vh2;
                    int limited = h / scale > UI_VIRTUAL_MAX_H;
                    canvas(w, h, scale, 96, points, &vw, &vh);
                    host_dpi_resize(&w, &h, scale, 96, DPI[b], points);
                    canvas(w, h, scale, DPI[b], points, &vw2, &vh2);
                    /* Sizes in points round, which can cost a row or a column of 8
                     * px.  A canvas at the EGA limit already has another scale. */
                    CHECKF(limited || (vw - vw2 <= 8 * points && vw2 - vw <= 8 * points &&
                                       vh2 - vh <= points && vh - vh2 <= points),
                           "canvas %dx%d at %d dpi, not %dx%d", vw2, vh2, DPI[b],
                           vw, vh);
                    host_dpi_resize(&w, &h, scale, DPI[b], 96, points);
                    int dw = w - size[s][0], dh = h - size[s][1];
                    CHECKF(dw >= -points && dw <= points && dh >= -points &&
                           dh <= points, "back from %d dpi: %dx%d", DPI[b], w, h);
                }
    int w = 1280, h = 700;
    host_dpi_resize(&w, &h, 2, 96, 144, 0);
    CHECK(w == 1920 && h == 1050);
    host_dpi_resize(&w, &h, 2, 144, 192, 0);
    CHECK(w == 2560 && h == 1400);
    host_dpi_resize(&w, &h, 2, 192, 120, 0);
    CHECK(w == 1280 && h == 700);
    /* Sizes from before the scaling was saved stay as they are. */
    host_dpi_resize(&w, &h, 2, 0, 192, 0);
    host_dpi_resize(&w, &h, 2, 192, 0, 0);
    CHECK(w == 1280 && h == 700);
    /* A desktop with points scales the window itself at 200%. */
    host_dpi_resize(&w, &h, 2, 96, 192, 1);
    CHECK(w == 1280 && h == 700);
}

/* At every scaling each game pixel can be reached with the pointer, and the
 * corners of the window are the corners of the game. */
static void test_pointer(void)
{
    static const HostAspect aspect[] = { HOST_ASPECT_SQUARE, HOST_ASPECT_4_3,
                                         HOST_ASPECT_STRETCH };
    for (int i = 0; i < N(DPI); i++)
        for (int points = 0; points < 2; points++)
            for (int a = 0; a < N(aspect); a++)
                for (int full = 0; full < 2; full++) {
                    HostPresentConfig cfg = { HOST_FILTER_NEAREST, aspect[a],
                                              HOST_FIT_AUTO };
                    int px_w = full ? 3840 : 640 * host_dpi_scale(2, DPI[i]);
                    int px_h = full ? 2160 : host_present_display_height(&cfg, 640, 350,
                                                 350 * host_dpi_scale(2, DPI[i]));
                    HostDpiMap m = { host_dpi_from_px(px_w, DPI[i], points),
                                     host_dpi_from_px(px_h, DPI[i], points),
                                     px_w, px_h };
                    HostPresentView v = { px_w, px_h, 640, 350, 640, 350, full };
                    HostPresentRect r;
                    CHECK(host_present_rect(&cfg, &v, &r));
                    int x, y, gx, gy, last = -1, gaps = 0, off = 0;
                    for (int wx = 0; wx < m.win_w; wx++) {
                        host_dpi_point(&m, wx, 0, &x, &y);
                        CHECKQ(x >= 0 && x < px_w);
                        host_present_map(&cfg, &v, x, y, &gx, &gy);
                        if (gx > last + 1) gaps++;
                        if (x >= r.x && x < r.x + r.w &&
                            gx != (int)((long long)(x - r.x) * 640 / r.w)) off++;
                        last = gx;
                    }
                    CHECKF(!gaps && !off && last == 639,
                           "%d dpi points %d aspect %d full %d: %d gaps, %d off",
                           DPI[i], points, a, full, gaps, off);
                    host_dpi_point(&m, m.win_w - 1, m.win_h - 1, &x, &y);
                    host_present_map(&cfg, &v, x, y, &gx, &gy);
                    CHECK(gx == 639 && gy == 349);
                    host_dpi_point(&m, 0, 0, &x, &y);
                    CHECK(x == 0 && y == 0);
                }
    /* Outside the window, as while dragging, and without a size. */
    HostDpiMap m = { 100, 100, 150, 150 }, none = { 0, 0, 150, 150 };
    int x, y;
    host_dpi_point(&m, -10, 110, &x, &y);
    CHECK(x == -15 && y == 165);
    host_dpi_point(&none, 7, 9, &x, &y);
    CHECK(x == 7 && y == 9);
}

static void test_units(void)
{
    for (int i = 0; i < N(DPI); i++) {
        CHECK(host_dpi_to_px(1234, DPI[i], 0) == 1234);
        CHECK(host_dpi_from_px(1234, DPI[i], 0) == 1234);
        for (int v = 0; v < 3000; v += 37)
            CHECKQ(host_dpi_from_px(host_dpi_to_px(v, DPI[i], 1), DPI[i], 1) == v);
        CHECKF(host_dpi_of(1280, host_dpi_to_px(1280, DPI[i], 1), 96) == DPI[i],
               "scaling %d from sizes", DPI[i]);
        CHECK(host_dpi_of(1280, 1280, DPI[i]) == DPI[i]);
    }
    CHECK(host_dpi_of(0, 0, 0) == 96 && host_dpi_of(100, 0, 144) == 144);
}

static void test_recenter(void)
{
    int x = 2000, y = 300;
    host_dpi_recenter(&x, &y, 1296, 739, 1942, 1106, 1920, 0, 3840, 2100);
    CHECK(x == 1920 && y == 117);           /* kept off the monitor beside it */
    x = -400; y = 100;
    host_dpi_recenter(&x, &y, 1000, 700, 1000, 700, -1920, 0, 1920, 1040);
    CHECK(x == -1000 && y == 100);
    x = 10; y = 10;
    host_dpi_recenter(&x, &y, 1000, 700, 3000, 2000, 0, 40, 1920, 1000);
    CHECK(x == 0 && y == 40);
    x = 50; y = 60;
    host_dpi_recenter(&x, &y, 100, 100, 200, 200, 0, 0, 0, 0);
    CHECK(x == 0 && y == 10);
    /* Growing and shrinking around the center settles: the center stays put. */
    x = 3000; y = 500;
    host_dpi_recenter(&x, &y, 1280, 700, 1920, 1050, 1920, 0, 3840, 2100);
    host_dpi_recenter(&x, &y, 1920, 1050, 1280, 700, 1920, 0, 3840, 2100);
    CHECK(x == 3000 && y == 500);
}

int main(void)
{
    test_scale();
    test_move();
    test_pointer();
    test_units();
    test_recenter();
    return ht_finish("host_dpi");
}
