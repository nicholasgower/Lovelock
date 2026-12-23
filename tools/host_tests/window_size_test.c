/*
 * window_size_test.c - window sizes and moves between monitors (issue #73).
 *
 * host-test-sources: src/recomp/host/host_palette.c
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
    WindowSizing s = { mode, { .aspect = aspect }, 640, 350,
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
    /* Wayland and macOS count in points: 2256x1504 at 200% has no room for 4x. */
    static const struct { int dpi, w, h, k; } p[] = {
        { 192, 2880, 1800, 4 }, { 192, 2256, 1504, 3 }, { 192, 1600, 1100, 2 },
        { 144, 1920, 1200, 3 }, { 144, 1600, 1100, 2 }, { 120, 1600, 1100, 2 },
    };
    for (int i = 0; i < N(p); i++) {
        s = on(HOST_SCALE_AUTO, HOST_ASPECT_SQUARE, p[i].dpi, p[i].w, p[i].h);
        s.points = 1;
        s.room_w = p[i].w;
        s.room_h = p[i].h - host_dpi_to_px(HOST_TITLE_POINTS, p[i].dpi, 1);
        window_size_default(&s, &w, &h);
        CHECKF(w == host_dpi_from_px(640 * p[i].k, p[i].dpi, 1) &&
               h == host_dpi_from_px(350 * p[i].k, p[i].dpi, 1),
               "%dx%d at %d dpi: %dx%d points", p[i].w, p[i].h, p[i].dpi, w, h);
    }
}

/* A window made to fit one monitor gets the full size of the next one, and back. */
static void test_limited_move(void)
{
    WindowSizing a = on(HOST_SCALE_AUTO, HOST_ASPECT_SQUARE, 192, 1600, 1100);
    WindowSizing b = on(HOST_SCALE_AUTO, HOST_ASPECT_SQUARE, 96, 1400, 900);
    int w, h;
    a.points = b.points = 1;
    window_size_rescaled(&a, &b, 640, 350, 192, &w, &h);
    CHECKF(w == 1280 && h == 700, "%dx%d", w, h);
    window_size_rescaled(&b, &a, w, h, 96, &w, &h);
    CHECKF(w == 640 && h == 350, "%dx%d", w, h);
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

/* A 1280x700 window at 100% gets WM_DPICHANGED for 150%.  Title bar and borders are
 * 16x39 at 100% and 24x58 at 150%, so Windows alone would make it 1944x1109. */
static const WindowMonitor SCREEN = {
    { 1920, 0, 3840, 2160 }, { 1920, 0, 3840, 2100 }, 0, 144, 45, "B" };

static WindowDpiChange change(int x, int y, int w, int h)
{
    WindowDpiChange c = { 144, { x, y, w, h }, 1920, 1050, 24, 58, 0, 0, 0, &SCREEN };
    return c;
}

static int rect_is(WinRect r, int x, int y, int w, int h)
{
    return r.x == x && r.y == y && r.w == w && r.h == h;
}

static void test_dpi_changed(void)
{
    WindowDpiAsked answer = { 144, 1944, 1108, 1920, 1050 }, none = { 0, 0, 0, 0, 0 };
    WindowDpiAsked a;
    WindowDpiResult r;
    /* Dragged: asked first.  The place is kept, even partly on the old monitor. */
    WindowDpiChange c = change(1500, -20, 1944, 1108);
    a = answer;
    window_dpi_changed(&c, &a, &r);
    CHECK(r.move && rect_is(r.rect, 1500, -20, 1944, 1108));
    CHECK(r.save_w == 1920 && r.save_h == 1050 && a.dpi == 0);
    /* The saved size is the answer, whatever is calculated now. */
    c.client_w = 1280;
    a = answer;
    window_dpi_changed(&c, &a, &r);
    CHECK(r.save_w == 1920 && r.rect.w == 1944);
    /* The answer counts once: next a new system scaling, not asked. */
    c = change(2500, 300, 1944, 1109);
    window_dpi_changed(&c, &a, &r);
    CHECK(r.move && rect_is(r.rect, 2500, 300, 1944, 1108));
    CHECK(r.save_w == 1920 && r.save_h == 1050);
    /* Not asked: own size around the same center, inside the work area. */
    c = change(2500, 300, 1602, 877);
    a = none;
    window_dpi_changed(&c, &a, &r);
    CHECK(rect_is(r.rect, 2329, 185, 1944, 1108));
    c = change(1930, 1500, 1602, 877);
    window_dpi_changed(&c, &a, &r);
    CHECK(rect_is(r.rect, 1920, 992, 1944, 1108));
    c.monitor = NULL;
    window_dpi_changed(&c, &a, &r);
    CHECK(rect_is(r.rect, 1759, 1385, 1944, 1108));
    /* An old answer for another scaling or size does not count. */
    for (int i = 0; i < 3; i++) {
        c = change(2500, 300, 1602, 877);
        a = answer;
        if (i == 0) { a.dpi = 192; a.w = 1602; a.h = 877; }
        if (i == 1) a.w = 1602;
        if (i == 2) a.h = 877;
        window_dpi_changed(&c, &a, &r);
        CHECK(rect_is(r.rect, 2329, 185, 1944, 1108) && r.save_w == 1920 && !a.dpi);
    }
    /* Fullscreen, maximized and minimized keep the saved size, asked or not. */
    for (int i = 0; i < 2; i++) {
        c = change(2000, 100, 1944, 1108);
        c.fullscreen = 1;
        a = i ? answer : none;
        window_dpi_changed(&c, &a, &r);
        CHECK(r.move && rect_is(r.rect, 1920, 0, 3840, 2160) && !r.save_w && !a.dpi);
        c.maximized = 1;                /* it was before fullscreen */
        window_dpi_changed(&c, &a, &r);
        CHECK(rect_is(r.rect, 1920, 0, 3840, 2160) && !r.save_w);
        c.fullscreen = 0;
        a = i ? answer : none;
        window_dpi_changed(&c, &a, &r);
        CHECK(r.move && rect_is(r.rect, 2000, 100, 1944, 1108) && !r.save_w && !a.dpi);
        c.minimized = 1;
        a = i ? answer : none;
        window_dpi_changed(&c, &a, &r);
        CHECK(!r.move && !r.save_w && !a.dpi);
    }
    c = change(2000, 100, 1944, 1108);
    c.fullscreen = 1;
    c.monitor = NULL;
    window_dpi_changed(&c, &a, &r);
    CHECK(!r.move && !r.save_w);
}

static void test_dpi_monitor(void)
{
    static const WindowMonitor m[] = {
        { { 0, 0, 1920, 1080 }, { 0, 0, 1920, 1040 }, 1, 96, 31, "A" },
        { { 1920, 0, 1920, 1200 }, { 1920, 0, 1920, 1128 }, 0, 144, 45, "B" },
        { { 3840, 0, 3840, 2160 }, { 3840, 0, 3840, 2100 }, 0, 144, 45, "C" },
    };
    /* The window's own monitor has the scaling: the pointer does not matter, as
     * with Win+Shift+Arrow. */
    CHECK(window_dpi_monitor(m, 3, &m[2], 144, 2000, 100) == &m[2]);
    CHECK(window_dpi_monitor(m, 3, &m[0], 96, 2000, 100) == &m[0]);
    /* Dragged from A, which still has most of it. */
    CHECK(window_dpi_monitor(m, 3, &m[0], 144, 2000, 100) == &m[1]);
    CHECK(window_dpi_monitor(m, 3, &m[0], 144, 3840, 0) == &m[2]);
    CHECK(window_dpi_monitor(m, 3, &m[2], 96, 1919, 1079) == &m[0]);
    /* Pointer on a monitor with another scaling, or on none. */
    CHECK(window_dpi_monitor(m, 3, &m[0], 144, 100, 100) == &m[1]);
    CHECK(window_dpi_monitor(m, 3, &m[0], 144, -500, 5000) == &m[1]);
    /* No monitor has it. */
    CHECK(window_dpi_monitor(m, 3, &m[0], 192, 2000, 100) == &m[0]);
    CHECK(window_dpi_monitor(m, 0, NULL, 144, 0, 0) == NULL);

    /* The size then fits the new monitor: 2x on B, 3x on C. */
    WindowSizing now = on(HOST_SCALE_AUTO, HOST_ASPECT_SQUARE, 96, 1920, 1040);
    for (int i = 1; i < 3; i++) {
        const WindowMonitor *to = window_dpi_monitor(m, 3, &m[0], 144,
                                                     m[i].bounds.x + 9, 9);
        WindowSizing next = on(HOST_SCALE_AUTO, HOST_ASPECT_SQUARE, to->dpi,
                               to->work.w, to->work.h);
        int w, h;
        window_size_rescaled(&now, &next, 1280, 700, 96, &w, &h);
        CHECK(w == 640 * (i + 1) && h == 350 * (i + 1));
    }
}

int main(void)
{
    test_default();
    test_limited_move();
    test_moves();
    test_details();
    test_dpi_changed();
    test_dpi_monitor();
    return ht_finish("window_size");
}
