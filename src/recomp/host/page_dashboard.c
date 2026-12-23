/* page_dashboard.c - planet dashboard overlay page.  See page_dashboard.h. */
#include "page_dashboard.h"
#include "export_file.h"
#include "host_chart.h"
#include "host_text.h"
#include "png_write.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define NEWEST (GUEST_HISTORY_POINTS - 1)
#define PNG_SCALE 2             /* 640x400 logical px */
#define PNG_W 640
#define PNG_H 400

static const int g_ticks[] = { 0, 60, 120, 180, GUEST_HISTORY_MAX };

typedef struct Layout {
    HwRect panel, title, sub, chart, detail, side_title, list, status;
    HwRect button[DASHBOARD_AREAS];     /* [DASHBOARD_LIST] unused */
    HwFont font;
} Layout;

static void layout(HwView v, Layout *lo)
{
    HwRect all = { 0, 0, v.w, v.h };
    int roomy = v.w >= 560 && v.h >= 300;
    memset(lo, 0, sizeof *lo);
    lo->font = roomy ? HW_FONT_14 : HW_FONT_8;
    int lh = (int)lo->font + 2;
    lo->panel = roomy ? hw_rect_inset(all, 8, 8) : all;
    HwRect in = hw_rect_inset(lo->panel, roomy ? 8 : 4, roomy ? 6 : 3);
    HwRect row = { in.x, in.y, in.w, lh };
    lo->title = row;
    row.y += lh;
    if (!roomy) row.h += lh;            /* wrapped */
    lo->sub = row;
    int top = row.y + row.h + 2;

    int bh = lh + 4, bw = (in.w - 8) / 3;
    if (bw > 120) bw = 120;
    for (int i = DASHBOARD_CSV; i <= DASHBOARD_CLOSE; i++) {
        HwRect b = { in.x + (i - 1) * (bw + 4), in.y + in.h - bh, bw, bh };
        lo->button[i] = b;
    }
    HwRect st = { in.x, in.y + in.h - bh - row.h - 1, in.w, row.h };
    lo->status = st;

    int body = st.y - 2 - top;
    if (body < 0) body = 0;
    int side = in.w * 2 / 5;
    if (side > 236) side = 236;
    HwRect sr = { in.x + in.w - side, top, side, 10 };
    lo->side_title = sr;
    sr.y += 11;
    sr.h = body > 11 ? body - 11 : 0;
    lo->list = sr;
    HwRect cr = { in.x, top, in.w - side - 6, body };
    if (roomy) {
        cr.h = body - 44;
        HwRect dr = { cr.x, cr.y + cr.h + 4, cr.w, 40 };
        lo->detail = dr;
    }
    lo->chart = cr;
}

static HwList list_layout(const Dashboard *d, const Layout *lo)
{
    HwList l = d->list;
    hw_list_layout_at(&l, lo->list, GUEST_HISTORY_SERIES, (int)lo->font + 1, d->focus);
    return l;
}

/* ---- what is plotted ---------------------------------------------------- */

static int plotted(const Dashboard *d, int s)
{
    return d->sampled && d->shown[s] && d->history.available[s] &&
           d->history.first < GUEST_HISTORY_POINTS;
}

/* The game keeps no history of this series on this kind of planet. */
static int unrecorded(const Dashboard *d, int s)
{
    return d->sampled && d->history.planet_loaded && !d->history.recorded[s];
}

static int plotted_count(const Dashboard *d)
{
    int n = 0;
    for (int s = 0; s < GUEST_HISTORY_SERIES; s++) n += plotted(d, s);
    return n;
}

static int read_point(const Dashboard *d)
{
    return d->cursor >= d->history.first && d->cursor <= NEWEST ? d->cursor
                                                                : NEWEST;
}

static void build_chart(const Dashboard *d, HwRect rect, int cursor,
                        HwChartSeries *series, HwChart *c)
{
    memset(c, 0, sizeof *c);
    c->rect = rect;
    c->points = GUEST_HISTORY_POINTS;
    c->first = d->history.first;
    c->y_max = GUEST_HISTORY_MAX;
    c->ticks = g_ticks;
    c->tick_n = (int)(sizeof g_ticks / sizeof g_ticks[0]);
    int narrow = rect.w < 340;
    c->y_title = hw_text_pick(host_text("dashboard.y_axis",
                                        "Graph units, 0-239 as stored by the game"),
                              host_text("dashboard.y_axis.short", "Graph units"),
                              narrow ? 0 : rect.w / HW_FONT_W);
    c->x_left = narrow ? host_text("dashboard.x_oldest.short", "30 ago") :
                         host_text("dashboard.x_oldest", "30 samples ago");
    c->x_right = host_text("dashboard.x_newest", "newest");
    c->series = series;
    c->focus = -1;
    c->cursor = cursor;
    for (int s = 0; s < GUEST_HISTORY_SERIES; s++) {
        if (!plotted(d, s)) continue;
        if (s == d->focus) c->focus = c->series_n;
        series[c->series_n].label = guest_history_info(s)->short_name;
        series[c->series_n].y = d->history.stored[s];
        series[c->series_n++].style = s;
    }
}

/* Why the chart is empty, or NULL. */
static const char *empty_reason(const Dashboard *d)
{
    if (!d->sampled)
        return host_text("dashboard.waiting",
                         "Waiting for the game.  Close any open game message.");
    if (!d->history.planet_loaded)
        return host_text("dashboard.no_planet", "No planet is running.");
    if (d->history.first >= GUEST_HISTORY_POINTS)
        return host_text("dashboard.no_samples",
                         "The game has not recorded any graph samples yet.");
    if (!plotted_count(d))
        for (int s = 0; s < GUEST_HISTORY_SERIES; s++)
            if (d->shown[s] && unrecorded(d, s))
                return host_text("dashboard.none_recorded",
                                 "This planet does not record the series shown.");
    if (!plotted_count(d))
        return host_text("dashboard.none_shown",
                         "No series is shown.  Turn one on in the list.");
    return NULL;
}

static void planet_line(const Dashboard *d, char *out, size_t n)
{
    out[0] = '\0';
    if (!d->sampled) return;
    size_t k = guest_state_format_planet(&d->state, out, n);
    if (k && d->history.omega_budget != GUEST_OMEGA_NO_LIMIT)
        snprintf(out + k, n - k,
                 host_text("dashboard.omega", "   Energy used: %lu of %lu"),
                 (unsigned long)d->history.omega_used,
                 (unsigned long)d->history.omega_budget);
}

static void detail_text(const Dashboard *d, char *out, size_t n)
{
    const GuestHistoryInfo *in = guest_history_info(d->focus);
    int p = read_point(d), k;
    int32_t lo = 0, hi = 0;
    out[0] = '\0';
    if (!d->sampled || !d->history.planet_loaded) return;
    if (unrecorded(d, d->focus)) {
        snprintf(out, n, host_text("dashboard.unrecorded",
                                   "%s: not recorded on this planet."), in->name);
        return;
    }
    if (!d->history.available[d->focus]) {
        snprintf(out, n, host_text("dashboard.unavailable",
                                   "%s: the game's data is not as expected."),
                 in->name);
        return;
    }
    if (d->history.first >= GUEST_HISTORY_POINTS) return;
    k = snprintf(out, n, host_text("dashboard.detail",
                                   "%s, %d samples ago: %d units\n"),
                 in->name, NEWEST - p, d->history.stored[d->focus][p]);
    if (k < 0 || (size_t)k >= n) return;
    out += k;
    n -= (size_t)k;
    const char *unit = d->focus == GUEST_HISTORY_POPULATION
        ? host_text("dashboard.million", " million")
        : host_text("dashboard.no_unit", " (unit not known)");
    switch (guest_history_range(&d->history, d->focus, p, &lo, &hi)) {
    case 0:
        k = snprintf(out, n, "%s", host_text("dashboard.no_range",
                     "The game value behind this row is not decoded."));
        break;
    case 1:
        k = lo == hi
            ? snprintf(out, n, host_text("dashboard.exact", "Game value: %ld%s"),
                       (long)lo, unit)
            : snprintf(out, n, host_text("dashboard.range",
                                         "Game value: %ld to %ld%s"),
                       (long)lo, (long)hi, unit);
        break;
    default:
        k = snprintf(out, n, host_text("dashboard.limit",
                     "At the graph limit.  Game value: %ld or more%s"),
                     (long)lo, unit);
        break;
    }
    if (k > 0 && (size_t)k < n && d->history.has_now[d->focus])
        snprintf(out + k, n - (size_t)k,
                 host_text("dashboard.now", "\nNow: %ld%s"),
                 (long)d->history.now[d->focus], unit);
}

/* ---- drawing ------------------------------------------------------------ */

static void draw_list(const Dashboard *d, HwCtx *c, const Layout *lo)
{
    HwList l = list_layout(d, lo);
    int p = read_point(d);
    char head[64];
    if (p == NEWEST)
        snprintf(head, sizeof head, "%s",
                 host_text("dashboard.list_newest", "Newest sample"));
    else
        snprintf(head, sizeof head,
                 host_text("dashboard.list_at", "%d samples ago"), NEWEST - p);
    hw_text(c, lo->side_title.x + 4, lo->side_title.y, HW_FONT_8, head,
            lo->side_title.w / HW_FONT_W, hw_color(c, HW_COL_TEXT_MUTED));
    hw_clip_push(c, l.rect);
    for (int s = 0; s < GUEST_HISTORY_SERIES; s++) {
        HwRect r;
        if (!hw_list_row(&l, s, &r)) continue;
        int sel = s == d->focus && d->area == DASHBOARD_LIST;
        int ok = !d->sampled || !d->history.planet_loaded ||
                 d->history.available[s];
        hw_list_draw_row(c, r, (sel ? HW_SELECTED : 0) |
                               (s == d->hover_row ? HW_HOVERED : 0));
        uint32_t text = hw_color(c, sel ? HW_COL_TEXT_SELECTED :
                                 ok ? HW_COL_TEXT : HW_COL_TEXT_DISABLED);
        HwRect box = { r.x + 3, r.y + (r.h - 8) / 2, 8, 8 };
        hw_frame(c, box, text);
        if (d->shown[s]) hw_fill(c, hw_rect_inset(box, 2, 2), text);
        HwRect key = { box.x + 12, r.y, 17, r.h };
        hw_chart_key(c, key, s);
        hw_say(c, HW_SAY_DETAIL, d->shown[s] ? host_text("dashboard.shown", "shown") :
                                               host_text("dashboard.hidden", "hidden"));
        char val[8] = "-";
        if (d->sampled && d->history.available[s] &&
            d->history.first < GUEST_HISTORY_POINTS) {
            int v = d->history.stored[s][p];
            snprintf(val, sizeof val, "%d%s", v,
                     v == GUEST_HISTORY_MAX ? "+" : "");
        }
        int vc = (int)strlen(val), ty = r.y + (r.h - (int)lo->font) / 2;
        int x = key.x + key.w + 4;
        int cols = (r.x + r.w - 4 - x) / HW_FONT_W - 5;
        const GuestHistoryInfo *in = guest_history_info(s);
        if (cols > 0)
            hw_text(c, x, ty, lo->font,
                    hw_text_cols(in->name) <= cols ? in->name : in->short_name,
                    cols, text);
        hw_text(c, r.x + r.w - 4 - vc * HW_FONT_W, ty, lo->font, val, -1,
                hw_color(c, sel ? HW_COL_TEXT_SELECTED : HW_COL_TEXT_VALUE));
    }
    hw_clip_pop(c);
    hw_list_draw_scrollbar(c, &l);
}

static void draw_chart(const Dashboard *d, HwCtx *c, HwRect rect, int cursor)
{
    HwChartSeries series[GUEST_HISTORY_SERIES];
    HwChart chart;
    build_chart(d, rect, cursor, series, &chart);
    hw_chart_draw(c, &chart);
}

static void page_render(void *user, HwCtx *c)
{
    static const struct { const char *key, *name; } buttons[DASHBOARD_AREAS] = {
        { NULL, NULL }, { "dashboard.csv", "Export CSV" },
        { "dashboard.png", "Export PNG" }, { "dashboard.close", "Close" }
    };
    Dashboard *d = (Dashboard *)user;
    Layout lo;
    char text[320];
    layout(c->view, &lo);
    hw_panel(c, lo.panel);
    hw_text(c, lo.title.x, lo.title.y, lo.font,
            host_text("dashboard.title", "Planet dashboard"),
            lo.title.w / HW_FONT_W, hw_color(c, HW_COL_TITLE));
    planet_line(d, text, sizeof text);
    hw_text_lines(c, lo.sub, lo.font, text, 2, hw_color(c, HW_COL_TEXT_VALUE));

    const char *why = empty_reason(d);
    draw_chart(d, c, lo.chart, d->cursor);
    if (why) {
        HwRect r = hw_rect_inset(lo.chart, lo.detail.h ? 40 : 32,
                                 lo.chart.h / (lo.detail.h ? 3 : 5));
        hw_text_box(c, r, HW_FONT_8, why, 2, hw_color(c, HW_COL_TEXT_WARN));
    }
    if (lo.detail.h) {
        detail_text(d, text, sizeof text);
        hw_text_box(c, lo.detail, HW_FONT_8, text, 3, hw_color(c, HW_COL_TEXT));
    }
    draw_list(d, c, &lo);

    for (int i = DASHBOARD_CSV; i <= DASHBOARD_CLOSE; i++)
        hw_button(c, lo.button[i], host_text(buttons[i].key, buttons[i].name),
                  (d->area == i ? HW_FOCUSED : 0) |
                  (d->hover_button == i ? HW_HOVERED : 0) |
                  (i != DASHBOARD_CLOSE && why ? HW_DISABLED : 0));
    const char *hint = host_text("dashboard.hint",
                                 "Up/Down choose  Space show/hide  "
                                 "Left/Right read a sample  Tab buttons");
    if (lo.font != HW_FONT_8)           /* one line */
        hint = hw_text_pick(hint, host_text("dashboard.hint.short",
                                            "Space show/hide  Left/Right read  Tab"),
                            lo.status.w / HW_FONT_W);
    if (unrecorded(d, d->focus) && !lo.detail.h) {      /* no room for details */
        detail_text(d, text, sizeof text);
        hint = text;
    }
    hw_text_lines(c, lo.status, lo.font, d->status[0] ? d->status : hint, 2,
            hw_color(c, !d->status[0] ? HW_COL_TEXT_MUTED :
                     d->status_is_error ? HW_COL_TEXT_ERROR : HW_COL_TEXT_OK));
}

/* ---- export ------------------------------------------------------------- */

typedef struct Text { char *p; size_t n, cap; int failed; } Text;

static void put(Text *t, const char *fmt, ...)
{
    char part[160];
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(part, sizeof part, fmt, ap);
    va_end(ap);
    if (t->failed || k < 0 || (size_t)k >= sizeof part) { t->failed = 1; return; }
    if (t->n + (size_t)k + 1 > t->cap) {
        size_t cap = t->cap * 2 + 1024;
        char *p = (char *)realloc(t->p, cap);
        if (!p) { t->failed = 1; return; }
        t->p = p;
        t->cap = cap;
    }
    memcpy(t->p + t->n, part, (size_t)k + 1);
    t->n += (size_t)k;
}

char *dashboard_csv(const Dashboard *d)
{
    Text t = { NULL, 0, 0, 0 };
    if (!plotted_count(d)) return NULL;
    /* Column names are data for other programs, so they are not translated. */
    put(&t, "samples_ago");
    for (int s = 0; s < GUEST_HISTORY_SERIES; s++) {
        /* A chosen series this planet does not record keeps empty columns. */
        int blank = d->shown[s] && unrecorded(d, s);
        if (!plotted(d, s) && !blank) continue;
        const char *name = guest_history_info(s)->name;
        put(&t, ",%s graph units (0-239)", name);
        if (d->history.divisor[s] || (blank && guest_history_info(s)->counter_known))
            put(&t, ",%s game value from,%s game value to", name, name);
    }
    put(&t, "\r\n");
    for (int i = d->history.first; i < GUEST_HISTORY_POINTS; i++) {
        put(&t, "%d", NEWEST - i);
        for (int s = 0; s < GUEST_HISTORY_SERIES; s++) {
            int32_t lo = 0, hi = 0;
            if (d->shown[s] && unrecorded(d, s))
                put(&t, guest_history_info(s)->counter_known ? ",,," : ",");
            if (!plotted(d, s)) continue;
            put(&t, ",%d", d->history.stored[s][i]);
            int kind = guest_history_range(&d->history, s, i, &lo, &hi);
            if (kind == 1) put(&t, ",%ld,%ld", (long)lo, (long)hi);
            if (kind == 2) put(&t, ",%ld,", (long)lo);  /* no upper bound */
        }
        put(&t, "\r\n");
    }
    if (t.failed) { free(t.p); return NULL; }
    return t.p;
}

uint8_t *dashboard_image(const Dashboard *d, int *w, int *h)
{
    HwSurface s = { NULL, 0, 0, 0 };
    HwView v = { PNG_W, PNG_H, PNG_SCALE };
    HwCtx c;
    char text[320];
    if (!plotted_count(d)) return NULL;
    size_t n = (size_t)(PNG_W * PNG_SCALE) * (size_t)(PNG_H * PNG_SCALE);
    uint8_t *rgb = (uint8_t *)calloc(n, 3);
    if (!rgb || hw_surface_resize(&s, PNG_W * PNG_SCALE, PNG_H * PNG_SCALE) != 0) {
        free(rgb);
        return NULL;
    }
    hw_ctx_init(&c, &s, hw_theme_default(), v);     /* also in high contrast */
    hw_surface_clear(&s, hw_color(&c, HW_COL_PANEL) | 0xFF000000u);
    planet_line(d, text, sizeof text);
    hw_text(&c, 12, 10, HW_FONT_16, text, (PNG_W - 24) / HW_FONT_W,
            hw_color(&c, HW_COL_TITLE));
    HwRect chart = { 12, 34, PNG_W - 24, 290 };
    draw_chart(d, &c, chart, -1);
    int k = 0;
    for (int i = 0; i < GUEST_HISTORY_SERIES; i++) {
        if (!plotted(d, i)) continue;
        HwRect key = { 16 + k % 4 * 154, 334 + k / 4 * 15, 20, 10 };
        hw_chart_key(&c, key, i);
        hw_text(&c, key.x + 25, key.y + 1, HW_FONT_8, guest_history_info(i)->name,
                15, hw_color(&c, HW_COL_TEXT));
        k++;
    }
    hw_surface_composite_rgb24(&s, rgb);
    hw_surface_free(&s);
    *w = PNG_W * PNG_SCALE;
    *h = PNG_H * PNG_SCALE;
    return rgb;
}

static void set_status(Dashboard *d, int error, const char *text)
{
    snprintf(d->status, sizeof d->status, "%s", text);
    d->status_is_error = error;
}

static void export_chart(Dashboard *d, int area)
{
    char path[260] = "", err[300] = "", line[360];
    void *data = NULL;
    size_t len = 0;
    const char *why = empty_reason(d);
    if (why) { set_status(d, 1, why); return; }
    if (export_dir_prepare(d->host.export_dir, d->host.game_dir, err,
                           sizeof err) != 0) {
        set_status(d, 1, err);
        if (d->host.log) {
            snprintf(line, sizeof line, "[UI] dashboard export refused: %s", err);
            d->host.log(d->host.user, line);
        }
        return;
    }
    if (area == DASHBOARD_CSV) {
        data = dashboard_csv(d);
        len = data ? strlen((char *)data) : 0;
    } else {
        int w = 0, h = 0;
        uint8_t *png = NULL, *rgb = dashboard_image(d, &w, &h);
        if (rgb && png_encode_rgb(rgb, w, h, &png, &len) == 0) data = png;
        free(rgb);
    }
    int ok = 0;
    if (!data)
        snprintf(err, sizeof err, "%s",
                 host_text("dashboard.no_memory", "out of memory"));
    else
        ok = export_file_write(d->host.export_dir, "dashboard",
                               area == DASHBOARD_CSV ? "csv" : "png", time(NULL),
                               data, len, path, sizeof path, err, sizeof err) == 0;
    free(data);
    snprintf(line, sizeof line, ok ? host_text("dashboard.saved", "Saved %s")
                                   : host_text("dashboard.failed",
                                               "Export failed: %s"),
             ok ? path : err);
    set_status(d, !ok, line);
    if (d->host.log) {
        snprintf(line, sizeof line, "[UI] dashboard export %s: %s",
                 ok ? "saved" : "failed", ok ? path : err);
        d->host.log(d->host.user, line);
    }
}

/* ---- input -------------------------------------------------------------- */

static void page_open(void *user)
{
    Dashboard *d = (Dashboard *)user;
    d->sampled = 0;             /* never show a copy from an earlier visit */
    memset(&d->history, 0, sizeof d->history);
    d->history.first = GUEST_HISTORY_POINTS;
    memset(&d->state, 0, sizeof d->state);
    d->cursor = d->hover_row = d->hover_button = -1;
    d->area = DASHBOARD_LIST;
    d->status[0] = '\0';
    if (d->host.active) d->host.active(d->host.user, 1);
}

static void page_close(void *user)
{
    Dashboard *d = (Dashboard *)user;
    if (d->host.active) d->host.active(d->host.user, 0);
    d->sampled = 0;
}

static int activate(Dashboard *d)
{
    if (d->area == DASHBOARD_CLOSE)
        return host_pages_close(d->pages, HOST_PAGE_DASHBOARD);
    if (d->area == DASHBOARD_LIST) {
        d->shown[d->focus] ^= 1;
        d->status[0] = '\0';
    } else {
        export_chart(d, d->area);
    }
    return HOST_UI_EVENT_HANDLED;
}

static void move_cursor(Dashboard *d, int dir)
{
    if (d->history.first >= GUEST_HISTORY_POINTS) return;
    int p = read_point(d) + dir;
    d->cursor = p < d->history.first ? d->history.first : p >= NEWEST ? -1 : p;
}

static int page_key(void *user, HostUiKey key, unsigned mods, HwView v)
{
    (void)mods;
    Dashboard *d = (Dashboard *)user;
    switch (key) {
    case HOST_UI_KEY_ESCAPE:
    case HOST_UI_KEY_F9:
        return HOST_UI_EVENT_IGNORED;       /* closes the page */
    case HOST_UI_KEY_TAB:
    case HOST_UI_KEY_BACKTAB:
        d->area = (d->area + (key == HOST_UI_KEY_TAB ? 1 : DASHBOARD_AREAS - 1)) %
                  DASHBOARD_AREAS;
        break;
    case HOST_UI_KEY_LEFT:
        move_cursor(d, -1);
        break;
    case HOST_UI_KEY_RIGHT:
        move_cursor(d, 1);
        break;
    case HOST_UI_KEY_ENTER:
    case HOST_UI_KEY_SPACE:
        return activate(d);
    default: {
        Layout lo;
        layout(v, &lo);
        d->list = list_layout(d, &lo);
        if (hw_list_key(&d->list, &d->focus, key)) d->area = DASHBOARD_LIST;
        break;
    }
    }
    return HOST_UI_EVENT_HANDLED;
}

static int page_mouse(void *user, const HwMouse *m, HwView v)
{
    Dashboard *d = (Dashboard *)user;
    HwChartSeries series[GUEST_HISTORY_SERIES];
    HwChart chart;
    Layout lo;
    layout(v, &lo);
    d->list = list_layout(d, &lo);
    if (hw_list_mouse(&d->list, m)) return HOST_UI_EVENT_HANDLED;
    d->hover_row = hw_list_hit(&d->list, m->x, m->y);
    d->hover_button = -1;
    for (int i = DASHBOARD_CSV; i <= DASHBOARD_CLOSE; i++)
        if (hw_rect_contains(&lo.button[i], m->x, m->y)) d->hover_button = i;
    build_chart(d, lo.chart, -1, series, &chart);
    if (m->type == HW_MOUSE_MOVE) {
        int hit = hw_chart_hit(&chart, m->x, m->y);
        d->cursor = hit == NEWEST ? -1 : hit;
    }
    if (m->type != HW_MOUSE_DOWN || m->button != 0) return HOST_UI_EVENT_HANDLED;
    if (d->hover_button >= 0) {
        d->area = d->hover_button;
        return activate(d);
    }
    if (d->hover_row >= 0) {
        d->area = DASHBOARD_LIST;
        d->focus = d->hover_row;
        return activate(d);
    }
    return HOST_UI_EVENT_HANDLED;
}

static const HostPageDef g_page = {
    HOST_PAGE_DASHBOARD, HOST_PAGE_MODAL,
    page_open, page_close, page_render, page_key, NULL, page_mouse
};

/* ---- public ------------------------------------------------------------- */

int dashboard_init(Dashboard *d, const DashboardHost *host, HostPages *pages)
{
    memset(d, 0, sizeof *d);
    if (host) d->host = *host;
    if (!d->host.export_dir) d->host.export_dir = ".";
    d->pages = pages;
    d->history.first = GUEST_HISTORY_POINTS;
    d->cursor = d->hover_row = d->hover_button = -1;
    d->focus = GUEST_HISTORY_AIR_TEMPERATURE;
    d->shown[GUEST_HISTORY_AIR_TEMPERATURE] = 1;
    d->shown[GUEST_HISTORY_RAINFALL] = 1;
    d->shown[GUEST_HISTORY_POPULATION] = 1;
    d->shown[GUEST_HISTORY_BIOMASS] = 1;
    return host_pages_register(pages, &g_page, d);
}

int dashboard_sample(Dashboard *d, const uint8_t *mem, size_t mem_size)
{
    GuestHistory h;
    GuestState s;
    guest_history_read(mem, mem_size, &h);
    guest_state_read(mem, mem_size, &s);
    if (d->sampled && guest_history_equal(&h, &d->history) &&
        guest_state_equal(&s, &d->state)) return 0;
    d->history = h;
    d->state = s;
    d->sampled = 1;
    if (d->cursor >= 0 && d->cursor < h.first) d->cursor = -1;
    host_pages_invalidate(d->pages);
    return 1;
}

int dashboard_row_rect(const Dashboard *d, HwView v, int series, HwRect *out)
{
    Layout lo;
    layout(v, &lo);
    HwList l = list_layout(d, &lo);
    return hw_list_row(&l, series, out);
}

int dashboard_button_rect(HwView v, int area, HwRect *out)
{
    Layout lo;
    if (area < DASHBOARD_CSV || area > DASHBOARD_CLOSE) return 0;
    layout(v, &lo);
    *out = lo.button[area];
    return 1;
}

int dashboard_point(const Dashboard *d, HwView v, int series, int point,
                    int *x, int *y)
{
    HwChartSeries s[GUEST_HISTORY_SERIES];
    HwChart c;
    Layout lo;
    if (series < 0 || series >= GUEST_HISTORY_SERIES || !plotted(d, series) ||
        point < d->history.first || point > NEWEST) return 0;
    layout(v, &lo);
    build_chart(d, lo.chart, -1, s, &c);
    *x = hw_chart_x(&c, point);
    *y = hw_chart_y(&c, d->history.stored[series][point]);
    return 1;
}
