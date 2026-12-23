/*
 * dashboard_test.c - graph history reader, chart widget, dashboard page and
 * exports (issue #52), on synthetic guest memory.
 *
 * host-test-sources: src/recomp/host/guest_history.c src/recomp/host/guest_state.c
 * host-test-sources: src/recomp/host/host_chart.c src/recomp/host/host_widgets.c
 * host-test-sources: src/recomp/host/host_pages.c src/recomp/host/host_text.c
 * host-test-sources: src/recomp/host/page_dashboard.c
 * host-test-sources: src/recomp/host/export_file.c src/recomp/host/png_write.c
 * host-test-sources: src/recomp/host/host_path.c
 * host-test-sources: src/recomp/host/host_speech.c src/recomp/host/host_osd.c
 */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "host_test.h"
#include "speaks.h"
#include "layout_audit.h"
#include "recomp/host/export_file.h"
#include "recomp/host/host_chart.h"
#include "recomp/host/page_dashboard.h"
#include <errno.h>
#ifdef _WIN32
#include <direct.h>
#define make_dir(p) _mkdir(p)
#define remove_dir(p) _rmdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define make_dir(p) mkdir(p, 0777)
#define remove_dir(p) rmdir(p)
#endif

/* Literal addresses, so a wrong catalog constant cannot hide here. */
#define MEM      0x100000u
#define BUFFER   0x49A01u       /* 3B2D:E731 */
#define COUNT    0x4D1FBu       /* 4B2D:1F2B */
#define ROWMAP   0x533C4u       /* 5169:1D34 */
#define MUL      0x533ECu       /* 5169:1D5C */
#define DIV      0x53410u       /* 5169:1D80 */
#define SELECTOR 0x5214Eu       /* 5169:0ABE */
#define POP      0x3B8B4u       /* 3B2D:05E4 */
#define OMEGA    0x52390u       /* 5169:0D00 */

static const int g_rows[15] = { 15, 16, 17, 4, 6, 7, 9, 10, 11, 12, 13, 14,
                                1, 2, 3 };
static const int g_div[18] = { 1, 1, 1, 1, 1, 1, 1, 1, 1, 10, 120, 12, 500,
                               500, 100, 500, 500, 500 };

static uint8_t *g_mem, *g_copy;

static int rd16(uint32_t at) { return g_mem[at] | g_mem[at + 1] << 8; }
static void wr16(uint32_t at, int v)
{
    g_mem[at] = (uint8_t)v;
    g_mem[at + 1] = (uint8_t)(v >> 8);
}
static void wr32(uint32_t at, long v) { wr16(at, (int)v); wr16(at + 2, (int)(v >> 16)); }

/* history_sample_shift (fn_0D9A2), instruction by instruction. */
static void native_sample(int row, long value)
{
    if (row == 0xA) wr16(COUNT, rd16(COUNT) - 1);
    for (int i = 0; i < 31; i++)
        wr16(BUFFER + (uint32_t)(row * 32 + i) * 2,
             rd16(BUFFER + (uint32_t)(row * 32 + i + 1) * 2));
    int v = (int16_t)(value * rd16(MUL + (uint32_t)row * 2) /
                      rd16(DIV + (uint32_t)row * 2));
    if (v < 0) v = 0;
    wr16(BUFFER + (uint32_t)(row * 32 + 31) * 2, v >= 0xF0 ? 0xEF : v);
}

static long counter_at(int series, int step)
{
    return (long)g_div[g_rows[series]] * (series * 3 + step * 5) + step % 3;
}

static void new_planet(int samples)
{
    memset(g_mem, 0, MEM);
    for (int i = 0; i < 15; i++) wr16(ROWMAP + (uint32_t)i * 2, g_rows[i]);
    for (int i = 0; i < 18; i++) {
        wr16(MUL + (uint32_t)i * 2, 1);
        wr16(DIV + (uint32_t)i * 2, g_div[i]);
        for (int k = 0; k < 32; k++)        /* leftovers from another planet */
            wr16(BUFFER + (uint32_t)(i * 32 + k) * 2, 77);
    }
    wr16(SELECTOR, 1);
    wr16(COUNT, 31);
    wr32(OMEGA, 120);
    wr32(OMEGA + 4, 5000);
    for (int n = 0; n < samples; n++)
        for (int s = 0; s < 15; s++) native_sample(g_rows[s], counter_at(s, n));
}

static void test_reader(void)
{
    GuestHistory h, again;
    int32_t lo, hi;
    new_planet(5);
    memcpy(g_copy, g_mem, MEM);
    CHECK(guest_history_read(g_mem, MEM, &h) == 1);
    CHECK(h.first == 26);
    for (int s = 0; s < 15; s++) {
        CHECK(h.available[s] == 1);
        CHECK(guest_history_info(s)->row == g_rows[s]);
        CHECK(strlen(guest_history_info(s)->short_name) <= 4);
        for (int i = 0; i < 26; i++) CHECK(h.stored[s][i] == 0);
        for (int n = 0; n < 5; n++) {
            long v = counter_at(s, n);
            int kind = guest_history_range(&h, s, 26 + n, &lo, &hi);
            CHECK(h.stored[s][26 + n] == v / g_div[g_rows[s]]);
            CHECK(kind == guest_history_info(s)->counter_known);
            if (kind) CHECKF(lo <= v && v <= hi, "series %d range", s);
        }
        CHECK(guest_history_range(&h, s, 25, &lo, &hi) == 0);
        CHECK(guest_history_range(&h, s, 31, &lo, &hi) == 0);
    }
    CHECK(guest_history_info(-1) == NULL && guest_history_info(15) == NULL);
    CHECK(guest_history_range(&h, -1, 30, &lo, &hi) == 0);
    CHECK(guest_history_range(&h, 15, 30, &lo, &hi) == 0);
    CHECK(h.omega_used == 120 && h.omega_budget == 5000);
    CHECK(guest_history_read(g_mem, MEM, &again) && guest_history_equal(&h, &again));
    CHECK(memcmp(g_copy, g_mem, MEM) == 0);

    /* Counts: none yet, one, exactly full, past full, and out of range. */
    static const struct { int count, first; } c[] = {
        { 31, 31 }, { 30, 30 }, { 0, 0 }, { -1, 0 }, { -30000, 0 }, { 32, 31 },
        { 32767, 31 } };
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++) {
        wr16(COUNT, c[i].count);
        guest_history_read(g_mem, MEM, &h);
        CHECKF(h.first == c[i].first, "count %d gives first %d", c[i].count, h.first);
    }

    /* Clamping: below zero, last exact value, first clamped value. */
    new_planet(1);
    native_sample(9, -50);
    guest_history_read(g_mem, MEM, &h);
    CHECK(h.stored[GUEST_HISTORY_POPULATION][30] == 0);
    native_sample(9, 2389);
    guest_history_read(g_mem, MEM, &h);
    CHECK(guest_history_range(&h, GUEST_HISTORY_POPULATION, 30, &lo, &hi) == 1);
    CHECK(lo == 2380 && hi == 2389);
    native_sample(9, 90000);
    wr32(POP, 90000);
    guest_history_read(g_mem, MEM, &h);
    CHECK(h.stored[GUEST_HISTORY_POPULATION][30] == GUEST_HISTORY_MAX);
    CHECK(guest_history_range(&h, GUEST_HISTORY_POPULATION, 30, &lo, &hi) == 2);
    CHECK(lo == 2390);
    CHECK(h.has_now[GUEST_HISTORY_POPULATION] &&
          h.now[GUEST_HISTORY_POPULATION] == 90000);
    CHECK(!h.has_now[GUEST_HISTORY_AIR_TEMPERATURE]);

    /* Bad tables or samples disable only what they affect. */
    new_planet(3);
    wr16(ROWMAP + 2 * GUEST_HISTORY_O2, 0x7FFF);
    wr16(BUFFER + (7 * 32 + 31) * 2, 0xF0);
    wr16(DIV + 2 * 11, 0);
    wr16(MUL + 2 * 12, 2);
    guest_history_read(g_mem, MEM, &h);
    CHECK(!h.available[GUEST_HISTORY_O2]);
    CHECK(!h.available[GUEST_HISTORY_RAINFALL] &&
          h.stored[GUEST_HISTORY_RAINFALL][28] == 0);
    CHECK(h.available[GUEST_HISTORY_DIVERSITY] && !h.divisor[GUEST_HISTORY_DIVERSITY]);
    CHECK(h.available[GUEST_HISTORY_FOSSILS] && !h.divisor[GUEST_HISTORY_FOSSILS]);
    CHECK(h.available[GUEST_HISTORY_CO2] && h.available[GUEST_HISTORY_BIOMASS]);

    /* No planet, no memory, short memory. */
    wr16(SELECTOR, 0);
    CHECK(guest_history_read(g_mem, MEM, &h) == 0 && h.first == 31);
    wr16(SELECTOR, 7);
    CHECK(guest_history_read(g_mem, MEM, &h) == 0 && !h.available[0]);
    CHECK(guest_history_read(NULL, MEM, &h) == 0 && h.first == 31);
    CHECK(guest_history_read(g_mem, 0x9FFFF, &h) == 0);
}

static int count_color(const HwSurface *s, HwRect r, uint32_t col)
{
    int n = 0;
    for (int y = r.y; y < r.y + r.h; y++)
        for (int x = r.x; x < r.x + r.w; x++)
            n += s->px[y * s->w + x] == col;
    return n;
}

static void test_chart(void)
{
    static const int ticks[] = { 0, 100 };
    uint8_t a[11], b[11];
    HwSurface s = { 0 };
    HwCtx ctx;
    HwView v = { 400, 200, 1 };
    HwChart c;
    HwChartSeries se[2] = { { "A", a, 0 }, { "B", b, 1 } };
    for (int i = 0; i < 11; i++) { a[i] = (uint8_t)(i * 10); b[i] = 50; }
    memset(&c, 0, sizeof c);
    c.rect.w = 400; c.rect.h = 200;
    c.points = 11; c.first = 3; c.y_max = 100;
    c.ticks = ticks; c.tick_n = 2;
    c.y_title = "y"; c.x_left = "old"; c.x_right = "new";
    c.series = se; c.series_n = 2; c.focus = -1; c.cursor = -1;
    HwRect p = hw_chart_plot(&c);
    CHECK(hw_chart_x(&c, 0) == p.x && hw_chart_x(&c, 10) == p.x + p.w - 1);
    CHECK(hw_chart_y(&c, 0) == p.y + p.h - 1 && hw_chart_y(&c, 100) == p.y);
    CHECK(hw_chart_y(&c, 999) == p.y && hw_chart_y(&c, -5) == p.y + p.h - 1);
    for (int i = 3; i < 11; i++)
        CHECK(hw_chart_hit(&c, hw_chart_x(&c, i) + 2, p.y + 5) ==
              (i == 10 ? -1 : i));
    CHECK(hw_chart_hit(&c, p.x, p.y) == 3);         /* nearest recorded */
    CHECK(hw_chart_hit(&c, p.x - 1, p.y) == -1);
    CHECK(hw_chart_hit(&c, p.x, p.y + p.h) == -1);

    CHECK(hw_surface_resize(&s, 400, 200) == 0);
    hw_ctx_init(&ctx, &s, NULL, v);
    hw_surface_clear(&s, 0xFF000000u);
    hw_chart_draw(&ctx, &c);
    uint32_t ca = hw_color(&ctx, hw_chart_color(0));
    uint32_t cb = hw_color(&ctx, hw_chart_color(1));
    CHECK(ca != cb);
    CHECK(s.px[hw_chart_y(&c, a[10]) * 400 + hw_chart_x(&c, 10)] == ca);
    CHECK(s.px[hw_chart_y(&c, b[10]) * 400 + hw_chart_x(&c, 10)] == cb);
    HwRect before = { p.x, p.y, hw_chart_x(&c, 3) - 3 - p.x, p.h };
    CHECK(count_color(&s, before, ca) == 0 && count_color(&s, before, cb) == 0);
    HwRect label = { p.x + p.w + 5, 0, 32, 200 };
    CHECK(count_color(&s, label, ca) > 5 && count_color(&s, label, cb) > 5);
    /* Series 1 is dashed: gaps along a flat line, unlike a solid one. */
    HwRect flat = { hw_chart_x(&c, 7), hw_chart_y(&c, 50), 60, 1 };
    int dashed = count_color(&s, flat, cb);
    CHECKF(dashed > 15 && dashed < 50, "dashed line has %d of 60 px", dashed);
    /* No two styles share both color and dash. */
    for (int i = 0; i < 15; i++)
        for (int j = 0; j < i; j++)
            CHECK(i % 5 != j % 5 || hw_chart_color(i) != hw_chart_color(j));

    /* Cursor line, and nothing plotted when there are no samples. */
    c.cursor = 5;
    hw_chart_draw(&ctx, &c);
    HwRect col = { hw_chart_x(&c, 5), p.y, 1, p.h };
    CHECK(count_color(&s, col, hw_color(&ctx, HW_COL_TEXT)) > p.h / 2);
    c.first = 11;
    hw_surface_clear(&s, 0xFF000000u);
    hw_chart_draw(&ctx, &c);
    CHECK(count_color(&s, p, ca) == 0 && hw_chart_hit(&c, p.x, p.y) == -1);
    hw_surface_free(&s);
}

static int g_active, g_captured, g_logs;
static char g_line[512];
static void on_active(void *u, int on) { (void)u; g_active += on ? 1 : -1; }
static void on_capture(void *u, int on) { (void)u; g_captured = on; }
static void on_log(void *u, const char *line)
{
    (void)u;
    g_logs++;
    snprintf(g_line, sizeof g_line, "%s", line);
}

static HostPages g_pages;
static Dashboard g_d;

static void start(int w, int h)
{
    HostPagesHost ph = { NULL, on_capture };
    DashboardHost dh = { NULL, ".", NULL, on_active, on_log };
    g_active = g_captured = g_logs = 0;
    host_pages_init(&g_pages, &ph);
    host_pages_set_client(&g_pages, w, h);
    CHECK(dashboard_init(&g_d, &dh, &g_pages) == 0);
}

static void click(HwRect r)
{
    int s = host_pages_view(&g_pages).scale;
    int x = (r.x + r.w / 2) * s, y = (r.y + r.h / 2) * s;
    host_pages_mouse(&g_pages, HW_MOUSE_DOWN, x, y, 0, 0);
    host_pages_mouse(&g_pages, HW_MOUSE_UP, x, y, 0, 0);
}

static void test_page(int w, int h)
{
    HwSurface s = { 0 };
    HwRect r;
    int x, y;
    new_planet(12);
    start(w, h);
    HwView v = host_pages_view(&g_pages);
    CHECK(g_active == 0 && host_pages_update(&g_pages, &s) == 0 && s.px == NULL);

    host_pages_open(&g_pages, HOST_PAGE_DASHBOARD);
    CHECK(g_active == 1 && g_captured == 1);
    CHECK(dashboard_csv(&g_d) == NULL);             /* nothing sampled yet */
    CHECK(host_pages_update(&g_pages, &s) == 1);
    memcpy(g_copy, g_mem, MEM);
    CHECK(dashboard_sample(&g_d, g_mem, MEM) == 1);
    CHECK(host_pages_update(&g_pages, &s) == 1);

    /* A paused game changes nothing: no redraw, identical pixels and CSV. */
    unsigned long frame = g_pages.frame;
    size_t n = (size_t)w * (size_t)h * 4;
    uint32_t *px = (uint32_t *)malloc(n);
    if (!px) exit(2);
    memcpy(px, s.px, n);
    char *csv = dashboard_csv(&g_d);
    for (int i = 0; i < 20; i++) CHECK(dashboard_sample(&g_d, g_mem, MEM) == 0);
    host_pages_update(&g_pages, &s);
    CHECK(g_pages.frame == frame);
    host_pages_render(&g_pages, &s);
    CHECK(memcmp(px, s.px, n) == 0);
    char *csv2 = dashboard_csv(&g_d);
    CHECK(csv && csv2 && strcmp(csv, csv2) == 0);
    free(csv);
    free(csv2);

    /* Hovering a point reads that sample out; the keyboard does the same. */
    CHECK(dashboard_point(&g_d, v, GUEST_HISTORY_POPULATION, 24, &x, &y));
    if (w >= 640) {
        host_pages_mouse(&g_pages, HW_MOUSE_MOVE, x * v.scale, y * v.scale, 0, 0);
        CHECK(g_d.cursor == 24);
        host_pages_key(&g_pages, HOST_UI_KEY_LEFT, 0);
        CHECK(g_d.cursor == 23);
    }
    for (int i = 0; i < 40; i++) host_pages_key(&g_pages, HOST_UI_KEY_LEFT, 0);
    CHECK(g_d.cursor == g_d.history.first);
    for (int i = 0; i < 40; i++) host_pages_key(&g_pages, HOST_UI_KEY_RIGHT, 0);
    CHECK(g_d.cursor == -1);
    CHECK(!dashboard_point(&g_d, v, GUEST_HISTORY_POPULATION, 18, &x, &y));
    CHECK(!dashboard_point(&g_d, v, GUEST_HISTORY_WAR, 24, &x, &y));

    /* Toggle by mouse and by keyboard. */
    CHECK(dashboard_row_rect(&g_d, v, GUEST_HISTORY_CO2, &r));
    click(r);
    CHECK(g_d.shown[GUEST_HISTORY_CO2] == 1 && g_d.focus == GUEST_HISTORY_CO2);
    host_pages_key(&g_pages, HOST_UI_KEY_SPACE, 0);
    CHECK(g_d.shown[GUEST_HISTORY_CO2] == 0);
    host_pages_key(&g_pages, HOST_UI_KEY_END, 0);
    CHECK(g_d.focus == GUEST_HISTORY_POLLUTION);
    host_pages_key(&g_pages, HOST_UI_KEY_TAB, 0);
    CHECK(g_d.area == DASHBOARD_CSV);
    host_pages_key(&g_pages, HOST_UI_KEY_BACKTAB, 0);
    host_pages_render(&g_pages, &s);
    layout_check(&g_pages, "dashboard");
    CHECK(memcmp(g_copy, g_mem, MEM) == 0);         /* guest untouched */

    /* No planet: a message instead of a chart, and no export. */
    wr16(SELECTOR, 0);
    CHECK(dashboard_sample(&g_d, g_mem, MEM) == 1);
    host_pages_render(&g_pages, &s);
    CHECK(dashboard_button_rect(v, DASHBOARD_CSV, &r));
    click(r);
    CHECK(g_logs == 0 && g_d.status_is_error);

    CHECK(dashboard_button_rect(v, DASHBOARD_CLOSE, &r));
    click(r);
    CHECK(!host_pages_visible(&g_pages) && g_active == 0 && g_captured == 0);
    host_pages_open(&g_pages, HOST_PAGE_DASHBOARD);
    CHECK(!g_d.sampled);                            /* no stale copy */
    host_pages_key(&g_pages, HOST_UI_KEY_ESCAPE, 0);
    CHECK(!host_pages_visible(&g_pages) && g_active == 0);
    free(px);
    hw_surface_free(&s);
}

static int count_px(const uint32_t *px, int n, uint32_t col)
{
    int k = 0;
    for (int i = 0; i < n; i++) k += px[i] == col;
    return k;
}

/* fn_0BEF5 stores "no limit" as a 32-bit -1; the energy text is then left out. */
static void test_energy_text(void)
{
    static const struct { long budget; int shown; } c[] = {
        { 5000, 1 }, { 2000, 1 }, { 0xFFFF, 1 }, { -1, 0 } };
    HwSurface s = { 0 };
    int px[4];
    for (int i = 0; i < 4; i++) {
        new_planet(3);
        wr32(OMEGA + 4, c[i].budget);
        start(640, 350);
        host_pages_open(&g_pages, HOST_PAGE_DASHBOARD);
        dashboard_sample(&g_d, g_mem, MEM);
        g_d.area = DASHBOARD_CLOSE;
        host_pages_render(&g_pages, &s);
        /* The planet line is the only value-colored text up there. */
        px[i] = count_px(s.px + s.w * 28, s.w * 18,
                         hw_theme_default()->color[HW_COL_TEXT_VALUE]);
    }
    for (int i = 0; i < 3; i++)
        CHECKF(px[i] > px[3] + 100, "budget %ld: %d px, none: %d px", c[i].budget,
               px[i], px[3]);
    CHECK(px[3] > 0);
    hw_surface_free(&s);
}

/* DaisyWorld samples rows 6, 10 and 11 only; the rest hold leftovers. */
static void test_daisyworld(void)
{
    static const int on[] = { GUEST_HISTORY_AIR_TEMPERATURE, GUEST_HISTORY_BIOMASS,
                              GUEST_HISTORY_DIVERSITY };
    HwView v = { 640, 350, 1 };
    int32_t lo, hi;
    int x, y, w, h;
    new_planet(0);
    wr16(SELECTOR, 5);
    wr32(POP, 1234);
    for (int n = 0; n < 6; n++)
        for (int k = 0; k < 3; k++)
            native_sample(g_rows[on[k]], counter_at(on[k], n));
    start(640, 350);
    host_pages_open(&g_pages, HOST_PAGE_DASHBOARD);
    CHECK(dashboard_sample(&g_d, g_mem, MEM) == 1 && g_d.history.first == 25);
    for (int i = 0; i < 15; i++) {
        int rec = i == on[0] || i == on[1] || i == on[2];
        CHECKF(g_d.history.recorded[i] == rec && g_d.history.available[i] == rec,
               "series %d recorded", i);
        CHECK(guest_history_range(&g_d.history, i, 30, &lo, &hi) == rec);
        if (!rec) CHECK(g_d.history.stored[i][30] == 0 && !g_d.history.has_now[i]);
    }
    /* The default choice still charts two series and leaves two out. */
    CHECK(dashboard_point(&g_d, v, on[0], 30, &x, &y));
    CHECK(dashboard_point(&g_d, v, on[1], 30, &x, &y));
    CHECK(!dashboard_point(&g_d, v, GUEST_HISTORY_RAINFALL, 30, &x, &y));
    CHECK(!dashboard_point(&g_d, v, GUEST_HISTORY_POPULATION, 30, &x, &y));

    g_d.shown[GUEST_HISTORY_CO2] = 1;
    char *csv = dashboard_csv(&g_d), want[128];
    CHECK(csv && strstr(csv, "samples_ago,CO2 graph units (0-239),Air") == csv);
    CHECK(csv && strstr(csv, ",Rainfall game value to,Population graph units"));
    int air = g_d.history.stored[on[0]][30], bio = g_d.history.stored[on[1]][30];
    snprintf(want, sizeof want, "\r\n0,,%d,%d,%d,,,,,,,%d,%d,%d\r\n", air, air, air,
             bio, bio * 120, bio * 120 + 119);
    CHECKF(csv && strstr(csv, want), "CSV row %s", want);
    free(csv);
    uint8_t *rgb = dashboard_image(&g_d, &w, &h);
    CHECK(rgb != NULL);
    free(rgb);

    /* Only unrecorded series chosen: say so, and export nothing. */
    memset(g_d.shown, 0, sizeof g_d.shown);
    g_d.shown[GUEST_HISTORY_POPULATION] = 1;
    CHECK(dashboard_csv(&g_d) == NULL && dashboard_image(&g_d, &w, &h) == NULL);
    HwRect r;
    dashboard_button_rect(host_pages_view(&g_pages), DASHBOARD_CSV, &r);
    click(r);
    CHECK(strstr(g_d.status, "does not record the series shown") != NULL);

    /* Any other planet records everything. */
    for (int sel = 1; sel <= 6; sel++) {
        GuestHistory all;
        if (sel == 5) continue;
        new_planet(2);
        wr16(SELECTOR, sel);
        guest_history_read(g_mem, MEM, &all);
        for (int i = 0; i < 15; i++) CHECK(all.recorded[i] && all.available[i]);
    }
}

/* Pixels do not depend on where the text wraps, so equal counts mean that every
 * letter of the message is on screen. */
static void check_message(const char *want, HwSurface *s)
{
    uint32_t warn = hw_theme_default()->color[HW_COL_TEXT_WARN];
    HwView v = host_pages_view(&g_pages), big = { 640, 40, 1 };
    HwSurface ref = { 0 };
    HwRect r = { 0, 0, 640, 40 };
    HwCtx c;
    hw_surface_resize(&ref, 640, 40);
    hw_ctx_init(&c, &ref, NULL, big);
    hw_surface_clear(&ref, 0xFF000000u);
    hw_text_box(&c, r, HW_FONT_8, want, 2, warn);
    host_pages_render(&g_pages, s);
    layout_check(&g_pages, "dashboard message");
    int all = count_px(ref.px, 640 * 40, warn) * v.scale * v.scale;
    int seen = count_px(s->px, s->w * s->h, warn);
    CHECKF(all > 0 && seen == all, "%dx%d: %d of %d px of \"%s\"", s->w, s->h,
           seen, all, want);
    hw_surface_free(&ref);
}

static void test_messages(int w, int h)
{
    HwSurface s = { 0 };
    new_planet(0);
    start(w, h);
    host_pages_open(&g_pages, HOST_PAGE_DASHBOARD);
    check_message("Waiting for the game.  Close any open game message.", &s);
    dashboard_sample(&g_d, g_mem, MEM);
    check_message("The game has not recorded any graph samples yet.", &s);
    wr16(SELECTOR, 0);
    dashboard_sample(&g_d, g_mem, MEM);
    check_message("No planet is running.", &s);
    new_planet(4);
    wr16(SELECTOR, 5);
    memset(g_d.shown, 0, sizeof g_d.shown);
    dashboard_sample(&g_d, g_mem, MEM);
    check_message("No series is shown.  Turn one on in the list.", &s);
    g_d.shown[GUEST_HISTORY_FOOD] = 1;
    check_message("This planet does not record the series shown.", &s);
    hw_surface_free(&s);
}

static char *slurp(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *n = (size_t)ftell(f);
    rewind(f);
    char *p = (char *)calloc(*n + 1, 1);
    if (!p || fread(p, 1, *n, f) != *n) exit(2);
    fclose(f);
    return p;
}

/* Every CSV number must be the plotted sample, in the same place. */
static void check_csv(const char *csv)
{
    static const int cols[] = { GUEST_HISTORY_CO2, GUEST_HISTORY_AIR_TEMPERATURE,
        GUEST_HISTORY_RAINFALL, GUEST_HISTORY_POPULATION, GUEST_HISTORY_BIOMASS };
    HwView v = host_pages_view(&g_pages);
    const char *p = strstr(csv, "\r\n");
    int rows = 0;
    static const char head[] = "samples_ago,CO2 graph units (0-239),"
        "Air Temperature graph units (0-239),Air Temperature game value from,";
    CHECK(strncmp(csv, head, sizeof head - 1) == 0);
    CHECK(strstr(csv, "CO2 game value") == NULL);
    CHECK(strstr(csv, "Population game value from") != NULL);
    for (p = p ? p + 2 : ""; *p; rows++) {
        char *e;
        int point = 30 - (int)strtol(p, &e, 10);
        CHECK(point == g_d.history.first + rows);
        for (int k = 0; k < 5; k++) {
            int x, y, x2, y2;
            CHECK(*e == ',');
            long stored = strtol(e + 1, &e, 10);
            CHECK(dashboard_point(&g_d, v, cols[k], point, &x, &y));
            CHECK(stored == g_d.history.stored[cols[k]][point]);
            CHECK(dashboard_point(&g_d, v, cols[k], 30, &x2, &y2) && x <= x2);
            if (k == 0) continue;
            long lo = strtol(e + 1, &e, 10);
            int d = g_div[g_rows[cols[k]]];
            CHECK(lo == stored * d && *e == ',');
            if (stored == 239) { e++; continue; }
            CHECK(strtol(e + 1, &e, 10) == lo + d - 1);
        }
        CHECK(e[0] == '\r' && e[1] == '\n');
        p = e + 2;
    }
    CHECK(rows == 31 - g_d.history.first);
}

static void test_export(void)
{
    char out[512], out2[512], err[300];
    HwRect r;
    size_t n = 0;
    new_planet(7);
    native_sample(9, 123456);                       /* clamped population */
    start(640, 350);
    HwView v = host_pages_view(&g_pages);
    host_pages_open(&g_pages, HOST_PAGE_DASHBOARD);
    dashboard_sample(&g_d, g_mem, MEM);
    g_d.shown[GUEST_HISTORY_CO2] = 1;
    memcpy(g_copy, g_mem, MEM);

    dashboard_button_rect(v, DASHBOARD_CSV, &r);
    click(r);
    CHECK(g_logs == 1 && !g_d.status_is_error);
    const char *prefix = "[UI] dashboard export saved: ";
    CHECK(strncmp(g_line, prefix, strlen(prefix)) == 0);
    snprintf(out, sizeof out, "%s", g_line + strlen(prefix));
    char *file = slurp(out, &n), *csv = dashboard_csv(&g_d);
    CHECK(file && csv && strcmp(file, csv) == 0);
    if (file) check_csv(file);
    CHECK(csv && strstr(csv, "\r\n0,") && strstr(csv, ",239,2390,,"));
    free(csv);

    /* A second export in the same second gets its own name. */
    click(r);
    snprintf(out2, sizeof out2, "%s", g_line + strlen(prefix));
    CHECK(strcmp(out, out2) != 0);
    char *same = slurp(out, &n);
    CHECK(file && same && strcmp(same, file) == 0);
    free(same);
    free(file);

    dashboard_button_rect(v, DASHBOARD_PNG, &r);
    click(r);
    snprintf(out, sizeof out, "%s", g_line + strlen(prefix));
    file = slurp(out, &n);
    CHECK(file && n > 1000 && memcmp(file, "\x89PNG\r\n\x1a\n", 8) == 0);
    CHECK(file && (uint8_t)file[18] == 0x05 && (uint8_t)file[19] == 0x00 &&
          (uint8_t)file[22] == 0x03 && (uint8_t)file[23] == 0x20);  /* 1280x800 */
    free(file);

    /* The image shows a visible series and not a hidden one. */
    int w, h, seen[2] = { 0, 0 };
    uint8_t *rgb = dashboard_image(&g_d, &w, &h);
    CHECK(rgb && w == 1280 && h == 800);
    const uint32_t *th = hw_theme_default()->color;
    uint32_t want[2] = { th[hw_chart_color(GUEST_HISTORY_POPULATION)],
                         th[hw_chart_color(GUEST_HISTORY_SEA_TEMPERATURE)] };
    for (int i = 0; rgb && i < w * h; i++)
        for (int k = 0; k < 2; k++)
            seen[k] += rgb[i * 3] == (uint8_t)(want[k] >> 16) &&
                       rgb[i * 3 + 1] == (uint8_t)(want[k] >> 8) &&
                       rgb[i * 3 + 2] == (uint8_t)want[k];
    CHECK(seen[0] > 200 && seen[1] == 0);
    free(rgb);
    CHECK(memcmp(g_copy, g_mem, MEM) == 0);

    /* Failures are reported and leave no file. */
    g_d.host.export_dir = "no_such_dir/sub";
    dashboard_button_rect(v, DASHBOARD_CSV, &r);
    click(r);
    CHECK(g_d.status_is_error && strstr(g_line, "cannot create") != NULL);
    memset(g_d.shown, 0, sizeof g_d.shown);
    CHECK(dashboard_csv(&g_d) == NULL && dashboard_image(&g_d, &w, &h) == NULL);
    CHECK(export_file_write(".", "x", "csv", 0, "a", 1, out, 8, err,
                            sizeof err) == -1);
}

/* A folder link: a junction on Windows, since those need no privilege. */
static int link_dir(const char *link, const char *target)
{
#ifdef _WIN32
    char cmd[200];
    snprintf(cmd, sizeof cmd, "cmd /c mklink /J %s %s >nul", link, target);
    return system(cmd);
#else
    return symlink(target, link);
#endif
}

static void unlink_dir(const char *link)
{
#ifdef _WIN32
    _rmdir(link);
#else
    unlink(link);
#endif
}

/* Exports never go into the game folder, however it is spelled. */
static void test_game_folder(void)
{
    char err[300];
    HwRect r;
    CHECK(make_dir("tgame") == 0 || errno == EEXIST);
    CHECK(make_dir("tgame/work") == 0 || errno == EEXIST);
    CHECK(make_dir("tgame2") == 0 || errno == EEXIST);
    unlink_dir("tlink_in");
    unlink_dir("tlink_game");
    CHECK(link_dir("tlink_in", "tgame") == 0);          /* output via a link */
    CHECK(link_dir("tlink_game", "tgame") == 0);        /* game dir is a link */

    static const struct { const char *dir, *game; int ok; } c[] = {
        { "tgame", "tgame", 0 }, { "tgame/work", "tgame", 0 },
        { "tgame/", "tgame", 0 }, { "tgame", "tgame/", 0 },
        { "tgame2/../tgame/work", "tgame", 0 }, { "./tgame/work", "tgame", 0 },
        { "tlink_in", "tgame", 0 }, { "tlink_in/work", "tgame", 0 },
        { "tgame/work", "tlink_game", 0 }, { "tlink_in/work", "tlink_game", 0 },
        { "tgame2", "tgame", 1 },               /* only a common prefix */
        { ".", "tgame", 1 },                    /* the parent is fine */
        { "tgame", "tgame/work", 1 },
        { "tgame", NULL, 1 }, { "tgame", "", 1 },
        { "no_such_dir", "tgame", 0 }, { "tgame2", "no_such_dir", 0 },
#ifdef _WIN32
        { "TGAME\\WORK", "tgame", 0 }, { "tgame/work", "TGame", 0 },
        { "TLINK_IN\\Work", "tGAME", 0 },
#endif
    };
    size_t cases = sizeof c / sizeof c[0];
#ifdef _WIN32
    /* Again as on a RAM drive, where only the device name resolves. */
    for (size_t i = 0; i < cases; i++) {
        export_dir_test_nt_names = 1;
        int rc = export_dir_check(c[i].dir, c[i].game, err, sizeof err);
        export_dir_test_nt_names = 0;
        CHECKF(rc == (c[i].ok ? 0 : -1), "device name: %s in %s: %d", c[i].dir,
               c[i].game ? c[i].game : "-", rc);
    }
#endif
    for (size_t i = 0; i < cases; i++) {
        err[0] = 0;
        int rc = export_dir_check(c[i].dir, c[i].game, err, sizeof err);
        CHECKF(rc == (c[i].ok ? 0 : -1) && (err[0] == 0) == c[i].ok,
               "%s in %s: %d %s", c[i].dir, c[i].game ? c[i].game : "-", rc, err);
    }
#ifndef _WIN32
    /* Another letter case is the same folder only where the disk says so. */
    if (access("TGAME", F_OK) == 0)
        CHECK(export_dir_check("TGAME/work", "tgame", err, sizeof err) == -1);
#endif

    /* On the page: a clear message that fits, and no file. */
    new_planet(5);
    start(640, 350);
    g_d.host.export_dir = "tlink_in/work";
    g_d.host.game_dir = "tgame";
    host_pages_open(&g_pages, HOST_PAGE_DASHBOARD);
    dashboard_sample(&g_d, g_mem, MEM);
    for (int a = DASHBOARD_CSV; a <= DASHBOARD_PNG; a++) {
        g_d.status[0] = 0;
        dashboard_button_rect(host_pages_view(&g_pages), a, &r);
        click(r);
        CHECK(g_d.status_is_error && strstr(g_d.status, "output is in the game folder"));
        CHECK(strlen(g_d.status) * HW_FONT_W <= 608);
        CHECK(strstr(g_line, "[UI] dashboard export refused: ") == g_line);
    }
    CHECK(g_logs == 2);
    /* A missing folder is created, but never inside the game folder. */
    CHECK(export_dir_prepare("tgame/new", "tgame", err, sizeof err) == -1);
    CHECK(export_dir_prepare("tlink_in/new", "tgame", err, sizeof err) == -1);
    CHECK(remove_dir("tgame/new") != 0);
    CHECK(export_dir_prepare("tgame2/new", "tgame", err, sizeof err) == 0);
    CHECK(remove_dir("tgame2/new") == 0);
#ifdef _WIN32
    /* With backslashes too, the folder above is the one that counts. */
    CHECK(export_dir_prepare("tgame\\new", "tgame", err, sizeof err) == -1);
    CHECK(export_dir_prepare("tlink_in\\new\\", "tgame", err, sizeof err) == -1);
    CHECK(remove_dir("tgame/new") != 0);
    CHECK(export_dir_prepare("tgame2\\new", "tgame", err, sizeof err) == 0);
    CHECK(remove_dir("tgame2/new") == 0);
#endif
    g_d.host.export_dir = "tgame2/out";
    dashboard_button_rect(host_pages_view(&g_pages), DASHBOARD_CSV, &r);
    click(r);
    const char *saved = strstr(g_line, "tgame2/out/dashboard_");
    CHECK(saved && remove(saved) == 0 && remove_dir("tgame2/out") == 0);
    unlink_dir("tlink_in");
    unlink_dir("tlink_game");
    /* Removing only works while they are empty. */
    CHECK(remove_dir("tgame/work") == 0 && remove_dir("tgame") == 0);
    CHECK(remove_dir("tgame2") == 0);
}

static void test_speech(void)
{
    new_planet(12);
    start(640, 350);
    host_pages_open(&g_pages, HOST_PAGE_DASHBOARD);
    CHECK(dashboard_sample(&g_d, g_mem, MEM) == 1);
    SPEAKS(&g_pages, HOST_PAGE_DASHBOARD, "Planet dashboard|shown, Air|69|Up/Down");
}

int main(void)
{
    g_mem = (uint8_t *)malloc(MEM);
    g_copy = (uint8_t *)malloc(MEM);
    if (!g_mem || !g_copy) return 2;
    test_reader();
    test_chart();
    test_page(640, 350);
    test_page(1280, 700);
    test_page(1920, 1080);
    test_page(320, 200);
    test_messages(320, 200);
    test_messages(640, 350);
    test_messages(1280, 700);
    test_energy_text();
    test_daisyworld();
    test_export();
    test_game_folder();
    test_speech();
    return ht_finish("dashboard");
}
