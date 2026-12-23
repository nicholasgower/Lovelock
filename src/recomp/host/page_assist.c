/* page_assist.c - see page_assist.h. */
#include "page_assist.h"

#include "assist.h"
#include "guest_assist.h"
#include "host_osd.h"
#include "host_text.h"

#include <stdio.h>
#include <string.h>

enum { ROW_ALL_OFF = ASSIST_COUNT, ROW_BACK, ROWS };

#define ENDED_MS 4000ul

static struct {
    HostPages *pages;
    void (*log)(void *user, const char *line);
    HwList list;
    int row, hover;
} g;

static const char *row_help(int row)
{
    switch (row) {
        case ASSIST_DISASTERS:
            return host_text("assist.disasters.help",
                "Hurricanes, tidal waves, meteors, volcanoes, fires, earthquakes, "
                "plagues and pollution that start by chance.  Fewer lets one in four "
                "happen.  Wars, and disasters you start yourself, are not changed.");
        case ASSIST_ENERGY:
            return host_text("assist.energy.help",
                "Whatever you spend comes straight back.  A single action still "
                "cannot cost more than your planet's energy limit.");
        case ROW_ALL_OFF:
            return host_text("assist.all_off.help", "Play by the game's own rules again.  "
                             "What has already happened stays.");
        default:
            return host_text("assist.back.help", "Back to the menu.");
    }
}

static const char *row_label(int row)
{
    if (row < ASSIST_COUNT) return assist_label((AssistId)row);
    return row == ROW_ALL_OFF ? host_text("assist.all_off", "Turn all off") :
                                host_text("assist.back", "Back");
}

/* ---- layout ------------------------------------------------------------- */

typedef struct Layout {
    HwRect panel, title, help, note, hint;
    HwFont font;
    int line;
} Layout;

static void layout(HwView v, HwList *list, Layout *lo)
{
    int compact = v.w < 380 || v.h < 240;
    int margin = compact ? 4 : 10, row_h = compact ? 11 : 20;
    lo->font = compact ? HW_FONT_8 : HW_FONT_14;
    lo->line = compact ? 9 : 16;
    int w = v.w - 2 * margin, max_h = v.h - 2 * margin;
    if (w > 500) w = 500;
    int help_h = (compact ? 6 : 5) * lo->line, note_h = 3 * lo->line;
    int rest = 5 + lo->line + 4 + 4 + 4 + 4 + lo->line + 4;
    int rows_h = ROWS * row_h;
    /* In a tiny window the texts give way first, then the list scrolls. */
    if (rest + rows_h + help_h + note_h > max_h) note_h = 0;
    if (rest + rows_h + help_h + note_h > max_h) help_h = 0;
    if (rest + rows_h > max_h) rows_h = max_h - rest;
    if (rows_h < row_h) rows_h = row_h;
    int h = rest + rows_h + help_h + note_h;

    HwRect p = { (v.w - w) / 2, (v.h - h) / 2, w, h };
    HwRect r = { p.x + 8, p.y + 5, w - 16, lo->line };
    lo->panel = p;
    lo->title = r;
    r.y += lo->line + 4;
    r.h = rows_h;
    hw_list_layout(list, r, ROWS, row_h);
    r.y += rows_h + 4;
    r.h = help_h;
    lo->help = r;
    r.y += help_h + 4;
    r.h = note_h;
    lo->note = r;
    r.y += note_h + 4;
    r.h = lo->line;
    lo->hint = r;
}

int assist_page_row(int row, HwRect *out)
{
    Layout lo;
    HwRect r;
    if (!g.pages || !host_pages_is_open(g.pages, HOST_PAGE_ASSIST)) return 0;
    HwView v = host_pages_view(g.pages);
    HwList l = g.list;
    layout(v, &l, &lo);
    if (row < 0 || row >= ROWS || !hw_list_row(&l, row, &r)) return 0;
    r = hw_rect_intersect(r, l.rect);
    HwRect c = { r.x * v.scale, r.y * v.scale, r.w * v.scale, r.h * v.scale };
    *out = c;
    return r.w > 0 && r.h > 0;
}

/* ---- input -------------------------------------------------------------- */

static void changed(void)
{
    char on[128], line[160];
    if (!g.log) return;
    assist_summary(on, sizeof on);
    snprintf(line, sizeof line, "[ASSIST] on: %s", on[0] ? on : "nothing");
    g.log(NULL, line);
}

static int step(int row, int dir)
{
    if (row < ASSIST_COUNT) {
        AssistId id = (AssistId)row;
        int n = assist_values(id);
        assist_set(id, (assist_get(id) + n + dir) % n);
        if (id == ASSIST_ENERGY && assist_get(id)) guest_assist_refresh();
        changed();
    }
    return HOST_UI_EVENT_HANDLED;
}

static int activate(int row)
{
    if (row == ROW_BACK) return host_pages_close(g.pages, HOST_PAGE_ASSIST);
    if (row != ROW_ALL_OFF) return step(row, 1);
    if (assist_active()) {
        assist_all_off();
        changed();
    }
    return HOST_UI_EVENT_HANDLED;
}

static void page_open(void *user)
{
    (void)user;
    g.row = 0;
    g.hover = -1;
    g.list.scroll.offset = 0;
    g.list.scroll.dragging = 0;
}

static int page_key(void *user, HostUiKey key, unsigned mods, HwView view)
{
    Layout lo;
    (void)user; (void)mods;
    layout(view, &g.list, &lo);
    if (key == HOST_UI_KEY_TAB) key = HOST_UI_KEY_DOWN;
    if (key == HOST_UI_KEY_BACKTAB) key = HOST_UI_KEY_UP;
    if (hw_list_key(&g.list, &g.row, key)) return HOST_UI_EVENT_HANDLED;
    switch (key) {
        case HOST_UI_KEY_LEFT:  return step(g.row, -1);
        case HOST_UI_KEY_RIGHT: return step(g.row, 1);
        case HOST_UI_KEY_ENTER:
        case HOST_UI_KEY_SPACE: return activate(g.row);
        default:                return HOST_UI_EVENT_IGNORED;   /* Esc, F9 close */
    }
}

static int page_mouse(void *user, const HwMouse *m, HwView view)
{
    Layout lo;
    (void)user;
    layout(view, &g.list, &lo);
    int scrolled = hw_list_mouse(&g.list, m);
    g.hover = hw_list_hit(&g.list, m->x, m->y);
    if (scrolled || m->type != HW_MOUSE_DOWN || m->button != 0 || g.hover < 0)
        return HOST_UI_EVENT_HANDLED;
    g.row = g.hover;
    return activate(g.row);
}

/* ---- rendering ---------------------------------------------------------- */

static void page_render(void *user, HwCtx *c)
{
    Layout lo;
    char value[64];
    (void)user;
    layout(c->view, &g.list, &lo);
    hw_panel(c, lo.panel);
    int cols = lo.title.w / HW_FONT_W, gap = lo.line - (int)lo.font;
    hw_text(c, lo.title.x, lo.title.y, lo.font, host_text("assist.title", "Assists"),
            cols, hw_color(c, HW_COL_TITLE));

    HwFont font = hw_font_for_height(g.list.row_h - 1);
    hw_clip_push(c, g.list.rect);
    for (int row = 0; row < ROWS; row++) {
        HwRect r;
        if (!hw_list_row(&g.list, row, &r)) continue;
        int sel = row == g.row, on = row < ASSIST_COUNT && assist_get((AssistId)row);
        int y = r.y + (r.h - (int)font) / 2, n = (r.w - 8) / HW_FONT_W;
        hw_list_draw_row(c, r, (sel ? HW_SELECTED : 0) |
                               (row == g.hover ? HW_HOVERED : 0));
        value[0] = '\0';
        if (row < ASSIST_COUNT)
            snprintf(value, sizeof value, "< %s >",
                     assist_value_name((AssistId)row, assist_get((AssistId)row)));
        int k = hw_text_cols(value);
        hw_text(c, r.x + 4, y, font, row_label(row), k ? n - k - 1 : n,
                hw_color(c, sel ? HW_COL_TEXT_SELECTED : row < ASSIST_COUNT ?
                         HW_COL_TEXT : HW_COL_TEXT_ACTION));
        hw_text(c, r.x + 4 + (n - k) * HW_FONT_W, y, font, value, k,
                hw_color(c, sel ? HW_COL_TEXT_SELECTED : on ? HW_COL_TEXT_WARN :
                         HW_COL_TEXT_VALUE));
    }
    hw_clip_pop(c);
    hw_list_draw_scrollbar(c, &g.list);

    if (lo.help.h) {
        hw_clip_push(c, lo.help);
        hw_text_box(c, lo.help, lo.font, row_help(g.hover >= 0 ? g.hover : g.row), gap,
                    hw_color(c, HW_COL_TEXT));
        hw_clip_pop(c);
    }
    if (lo.note.h) {
        hw_clip_push(c, lo.note);
        hw_text_box(c, lo.note, lo.font,
                    host_text("assist.note", "Assists are for this planet only.  They end "
                              "when you start or load a planet or close Lovelock, and "
                              "are never saved."),
                    gap, hw_color(c, HW_COL_TEXT_MUTED));
        hw_clip_pop(c);
    }
    hw_text(c, lo.hint.x, lo.hint.y, lo.font,
            host_text("assist.hint", "Left/Right: change   Esc: back"), cols,
            hw_color(c, HW_COL_TEXT_MUTED));
}

static const HostPageDef g_page = {
    .id = HOST_PAGE_ASSIST, .layer = HOST_PAGE_MODAL, .open = page_open,
    .render = page_render, .key = page_key, .mouse = page_mouse,
};

int assist_page_init(HostPages *pages, void (*log)(void *user, const char *line))
{
    memset(&g, 0, sizeof g);
    if (!pages || host_pages_register(pages, &g_page, NULL) != 0) return -1;
    g.pages = pages;
    g.log = log;
    return 0;
}

void assist_page_poll(unsigned long now_ms)
{
    static int waiting;
    if (assist_take_ended()) {
        waiting = 1;
        if (g.log) g.log(NULL, "[ASSIST] ended by another planet");
        if (g.pages) host_pages_invalidate(g.pages);
    }
    if (!waiting || host_osd_busy(now_ms)) return;      /* "Loaded: ..." first */
    waiting = 0;
    host_osd_show_minor(host_text("assist.ended", "Assists are off for this planet"),
                        ENDED_MS, now_ms);
}
