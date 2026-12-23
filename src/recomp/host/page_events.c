/* page_events.c - event log overlay page.  See page_events.h. */
#include "page_events.h"
#include "host_text.h"

#include <stdio.h>
#include <string.h>

#define FILTERS (GUEST_NOTICE_KINDS + 1)

typedef struct Row {
    uint32_t serial;            /* of a heading: the first entry below it */
    int heading;
} Row;

static struct {
    HostPages *pages;
    Row rows[2 * EVENT_LOG_MAX];    /* at worst every entry has a heading */
    int row_n;
    uint32_t revision;          /* of the log when rows was built */
    uint32_t selected;          /* serial, 0 if there are no entries */
    int filter, hover_filter;   /* 0 all, else kind + 1 */
    int oldest_first;
    int area, hover_button;
    HwList list;
    HwScroll text;
    HwView view;                /* last laid out */
} g;

/* ---- rows --------------------------------------------------------------- */

static int row_of(uint32_t serial)
{
    for (int i = 0; i < g.row_n; i++)
        if (!g.rows[i].heading && g.rows[i].serial == serial) return i;
    return -1;
}

static void select_entry(uint32_t serial)
{
    if (serial == g.selected) return;
    g.selected = serial;
    g.text.offset = 0;
    g.text.dragging = 0;
}

/* The entry at row i, or the nearest one below it, else above. */
static uint32_t entry_near(int i)
{
    if (i < 0) i = 0;
    for (int k = i; k < g.row_n; k++) if (!g.rows[k].heading) return g.rows[k].serial;
    for (int k = i < g.row_n ? i : g.row_n; k-- > 0; )
        if (!g.rows[k].heading) return g.rows[k].serial;
    return 0;
}

static void show_selected(void)
{
    int i = row_of(g.selected);
    if (i > 0 && g.rows[i - 1].heading) hw_list_show(&g.list, i - 1);
    if (i >= 0) hw_list_show(&g.list, i);
}

static void rebuild(void)
{
    const EventLogEntry *of[EVENT_LOG_MAX], *e;
    int n = 0, was = row_of(g.selected);
    for (uint32_t s = 0; (e = event_log_next(s)) != NULL; s = e->serial)
        if (!g.filter || (int)e->notice.kind == g.filter - 1) of[n++] = e;
    g.row_n = 0;
    for (int i = 0; i < n; i++) {
        e = of[g.oldest_first ? i : n - 1 - i];
        const EventLogEntry *before = i ? of[g.oldest_first ? i - 1 : n - i] : NULL;
        if (!before || before->planet != e->planet) {
            Row h = { e->serial, 1 };
            g.rows[g.row_n++] = h;
        }
        Row r = { e->serial, 0 };
        g.rows[g.row_n++] = r;
    }
    g.revision = event_log_revision();
    int now = row_of(g.selected);
    if (now < 0) select_entry(entry_near(was));
    else if (g.list.scroll.offset > 0)      /* new rows above: stay in place */
        g.list.scroll.offset += (now - was) * g.list.row_h;
}

/* ---- texts -------------------------------------------------------------- */

static const char *filter_name(int filter)
{
    switch (filter) {
    case 0: return host_text("events.all", "All");
    case GUEST_NOTICE_STORY + 1: return host_text("events.story", "Story");
    case GUEST_NOTICE_ALERT + 1: return host_text("events.alerts", "Alerts");
    case GUEST_NOTICE_WAR + 1: return host_text("events.wars", "Wars");
    default: return host_text("events.map", "Map");
    }
}

static void filter_names(const char *out[FILTERS])
{
    for (int i = 0; i < FILTERS; i++) out[i] = filter_name(i);
}

/* All dates are absolute, whatever Speed > Relative Date says. */
static void date_text(GuestState when, char *out, size_t n)
{
    when.relative_date = 0;
    guest_state_format_clock(&when, out, n);
}

static void detail_text(const EventLogEntry *e, char *out, size_t n)
{
    char date[64], last[64], text[160];
    date_text(e->notice.when, date, sizeof date);
    date_text(e->last, last, sizeof last);
    int k = snprintf(out, n, "%s", date);
    if (e->count > 1 && k > 0 && (size_t)k < n)
        k += snprintf(out + k, n - (size_t)k,
                      host_text("events.repeated", "\n%lu times, last on %s"),
                      (unsigned long)e->count, last);
    event_log_text(e, text, sizeof text);
    if (k >= 0 && (size_t)k < n)
        snprintf(out + k, n - (size_t)k, "\n%s%s%s", text,
                 e->notice.detail[0] ? "\n" : "", e->notice.detail);
}

/* Why the list is empty. */
static const char *empty_text(void)
{
    if (event_log_next(0))
        return host_text("events.none_here", "There is nothing of this kind.");
    if (!event_log_enabled())
        return host_text("events.off", "The event log is off.  Turn it on in the "
                                       "settings, on the Enhancements tab.");
    return host_text("events.none", "Nothing has happened yet.");
}

/* ---- layout (logical px) ------------------------------------------------ */

typedef struct Layout {
    HwRect panel, title, tabs, list, detail, body, track, hint;
    HwRect button[EVENTS_AREAS];        /* EVENTS_DISMISS and up */
    HwFont font;
    int gap;                            /* between text lines */
} Layout;

static const char *button_name(int area)
{
    switch (area) {
    case EVENTS_DISMISS: return host_text("events.dismiss", "Dismiss");
    case EVENTS_DISMISS_ALL: return host_text("events.dismiss_all", "Dismiss all");
    case EVENTS_ORDER:
        return g.oldest_first ? host_text("events.oldest", "Oldest first")
                              : host_text("events.newest", "Newest first");
    default: return host_text("events.close", "Close");
    }
}

static void layout(HwView v, Layout *lo)
{
    int compact = v.w < 380 || v.h < 240;
    int margin = compact ? 4 : 10, pad = compact ? 6 : 8;
    if (g.revision != event_log_revision()) rebuild();
    memset(lo, 0, sizeof *lo);
    lo->font = compact ? HW_FONT_8 : HW_FONT_14;
    lo->gap = compact ? 2 : 3;
    int line = (int)lo->font, bar = line + (compact ? 4 : 6);
    int w = v.w - 2 * margin, h = v.h - 2 * margin;
    if (w > 760) w = 760;
    if (h > 520) h = 520;
    HwRect p = { (v.w - w) / 2, (v.h - h) / 2, w, h };
    HwRect in = hw_rect_inset(p, pad, compact ? 4 : 6);
    lo->panel = p;

    HwRect t = { in.x, in.y, in.w, line };
    HwRect tabs = { in.x, t.y + line + 4, in.w, HW_TAB_H };
    HwRect hint = { in.x, in.y + in.h - line, in.w, line };
    lo->title = t;
    lo->tabs = tabs;
    lo->hint = hint;

    int by = hint.y - 4 - bar;
    int spare = in.w + 4, n = EVENTS_AREAS - EVENTS_DISMISS;
    for (int i = EVENTS_DISMISS; i < EVENTS_AREAS; i++)
        spare -= hw_text_cols(button_name(i)) * HW_FONT_W + 4;
    int extra = spare / n;              /* room around each label */
    if (extra > 24) extra = 24;
    if (extra < 0) extra = 0;
    for (int i = EVENTS_DISMISS, x = in.x; i < EVENTS_AREAS; i++) {
        HwRect b = { x, by, hw_text_cols(button_name(i)) * HW_FONT_W + extra, bar };
        lo->button[i] = b;
        x += b.w + 4;
    }

    int top = tabs.y + tabs.h + 3, room = by - 4 - top;
    int dh = 6 * (line + lo->gap) + 8;
    if (dh > room * 9 / 20) dh = room * 9 / 20;
    HwRect l = { in.x, top, in.w, room - dh - 4 };
    HwRect d = { in.x, top + room - dh, in.w, dh };
    lo->list = l;
    lo->detail = d;
    hw_list_layout(&g.list, l, g.row_n, line + (compact ? 3 : 4));
    if (v.w != g.view.w || v.h != g.view.h) {
        g.view = v;
        show_selected();
    }

    HwRect body = { d.x + 5, d.y + 4, d.w - 11 - HW_SCROLLBAR_W, d.h - 8 };
    HwRect track = { d.x + d.w - HW_SCROLLBAR_W - 1, d.y + 1, HW_SCROLLBAR_W, d.h - 2 };
    lo->body = body;
    lo->track = track;
    char text[1000] = "";
    const EventLogEntry *e = event_log_find(g.selected);
    if (e) detail_text(e, text, sizeof text);
    hw_scroll_set(&g.text, hw_text_wrap_count(text, body.w / HW_FONT_W) *
                               (line + lo->gap), body.h);
    if (g.area == EVENTS_DETAIL && !hw_scroll_needed(&g.text)) g.area = EVENTS_LIST;
}

/* ---- input -------------------------------------------------------------- */

static void page_open(void *user)
{
    (void)user;
    g.area = EVENTS_LIST;
    g.hover_button = g.hover_filter = -1;
    g.list.scroll.offset = 0;
    g.list.scroll.dragging = 0;
    g.view.w = 0;
    rebuild();
    select_entry(entry_near(g.oldest_first ? g.row_n - 1 : 0));   /* the newest */
}

static void set_filter(int filter)
{
    if (filter == g.filter) return;
    g.filter = filter;
    g.list.scroll.offset = 0;
    rebuild();
    g.view.w = 0;               /* show the selected row at the next layout */
}

static int activate(int area)
{
    switch (area) {
    case EVENTS_DISMISS:
        event_log_dismiss(g.selected);
        rebuild();
        break;
    case EVENTS_DISMISS_ALL:
        event_log_dismiss_all();
        rebuild();
        break;
    case EVENTS_ORDER:
        g.oldest_first = !g.oldest_first;
        g.list.scroll.offset = 0;
        rebuild();
        g.view.w = 0;
        break;
    case EVENTS_CLOSE:
        return host_pages_close(g.pages, HOST_PAGE_EVENTS);
    default:
        break;
    }
    return HOST_UI_EVENT_HANDLED;
}

static void list_key(HostUiKey key)
{
    int row = row_of(g.selected);
    if (row < 0 || !hw_list_key(&g.list, &row, key)) return;
    if (g.rows[row].heading) {          /* go past it */
        if (key == HOST_UI_KEY_UP) row = row ? row - 1 : g.row_n - 1;
        else row++;
    }
    select_entry(g.rows[row].serial);
    show_selected();
}

static int page_key(void *user, HostUiKey key, unsigned mods, HwView view)
{
    Layout lo;
    (void)user;
    (void)mods;
    layout(view, &lo);
    switch (key) {
    case HOST_UI_KEY_ESCAPE:
    case HOST_UI_KEY_F9:
        return HOST_UI_EVENT_IGNORED;   /* closes the page */
    case HOST_UI_KEY_TAB:
    case HOST_UI_KEY_BACKTAB: {
        int step = key == HOST_UI_KEY_TAB ? 1 : EVENTS_AREAS - 1;
        g.area = (g.area + step) % EVENTS_AREAS;
        if (g.area == EVENTS_DETAIL && !hw_scroll_needed(&g.text))
            g.area = (g.area + step) % EVENTS_AREAS;
        break;
    }
    case HOST_UI_KEY_LEFT:
    case HOST_UI_KEY_RIGHT:
        set_filter(hw_tabs_step(g.filter, FILTERS, key == HOST_UI_KEY_LEFT ? -1 : 1));
        break;
    case HOST_UI_KEY_DELETE:
        return activate(EVENTS_DISMISS);
    case HOST_UI_KEY_ENTER:
    case HOST_UI_KEY_SPACE:
        return activate(g.area);
    default:
        if (g.area == EVENTS_DETAIL) {
            hw_scroll_key(&g.text, key, (int)lo.font + lo.gap);
        } else {
            g.area = EVENTS_LIST;
            list_key(key);
        }
        break;
    }
    return HOST_UI_EVENT_HANDLED;
}

static int page_mouse(void *user, const HwMouse *m, HwView view)
{
    const char *names[FILTERS];
    Layout lo;
    int press = m->type == HW_MOUSE_DOWN && m->button == 0;
    (void)user;
    layout(view, &lo);
    filter_names(names);
    if (hw_list_mouse(&g.list, m)) return HOST_UI_EVENT_HANDLED;
    if (hw_scroll_mouse(&g.text, lo.detail, lo.track, m,
                        2 * ((int)lo.font + lo.gap))) return HOST_UI_EVENT_HANDLED;
    g.hover_filter = hw_tabs_hit(lo.tabs, names, FILTERS, m->x, m->y);
    g.hover_button = -1;
    for (int i = EVENTS_DISMISS; i < EVENTS_AREAS; i++)
        if (hw_rect_contains(&lo.button[i], m->x, m->y)) g.hover_button = i;
    if (!press) return HOST_UI_EVENT_HANDLED;
    if (g.hover_filter >= 0) {
        set_filter(g.hover_filter);
        return HOST_UI_EVENT_HANDLED;
    }
    if (g.hover_button >= 0) {
        g.area = g.hover_button;
        return activate(g.area);
    }
    int row = hw_list_hit(&g.list, m->x, m->y);
    if (row >= 0) {
        g.area = EVENTS_LIST;
        if (!g.rows[row].heading) select_entry(g.rows[row].serial);
    }
    return HOST_UI_EVENT_HANDLED;
}

/* ---- rendering ---------------------------------------------------------- */

static void draw_row(HwCtx *c, const Layout *lo, const Row *row, HwRect r)
{
    char text[200], name[96];
    int y = r.y + (r.h - (int)lo->font) / 2, cols = (r.w - 4) / HW_FONT_W;
    const EventLogEntry *e = event_log_find(row->serial);
    if (!e) return;
    if (row->heading) {
        guest_state_format_name(&e->last, name, sizeof name);
        hw_list_draw_row(c, r, 0);
        hw_text(c, r.x + 2, y, lo->font,
                name[0] ? name : host_text("events.new_planet", "New planet"), cols,
                hw_color(c, HW_COL_TITLE));
        return;
    }
    int sel = row->serial == g.selected;
    hw_list_draw_row(c, r, !sel ? 0 :
                     HW_SELECTED | (g.area == EVENTS_LIST ? 0 : HW_INACTIVE));
    date_text(e->notice.when, text, sizeof text);
    text[strcspn(text, " ")] = '\0';    /* the unit is below the list */
    int w = 17;                         /* "10,004,750,007.4" */
    hw_text(c, r.x + 2 + (w - 1 - hw_text_cols(text)) * HW_FONT_W, y, lo->font, text,
            w, hw_color(c, sel ? HW_COL_TEXT_SELECTED : HW_COL_TEXT_VALUE));
    char times[24] = "";
    if (e->count > 1)
        snprintf(times, sizeof times, " x%lu", (unsigned long)e->count);
    int tc = (int)strlen(times);
    HwColor col = e->notice.kind == GUEST_NOTICE_ALERT ? HW_COL_TEXT_WARN : HW_COL_TEXT;
    event_log_text(e, text, sizeof text);
    int used = hw_text(c, r.x + 2 + w * HW_FONT_W, y, lo->font, text, cols - w - tc,
                       hw_color(c, sel ? HW_COL_TEXT_SELECTED : col));
    hw_text(c, r.x + 2 + (w + used) * HW_FONT_W, y, lo->font, times, tc,
            hw_color(c, sel ? HW_COL_TEXT_SELECTED : HW_COL_TEXT_MUTED));
}

static void page_render(void *user, HwCtx *c)
{
    const char *names[FILTERS];
    char text[1000];
    Layout lo;
    (void)user;
    layout(c->view, &lo);
    filter_names(names);
    hw_panel(c, lo.panel);
    hw_text(c, lo.title.x, lo.title.y, lo.font, host_text("events.title", "Event log"),
            lo.title.w / HW_FONT_W, hw_color(c, HW_COL_TITLE));
    hw_tabs_draw(c, lo.tabs, names, FILTERS, g.filter, g.hover_filter, 0);

    if (g.area == EVENTS_DETAIL)
        hw_focus_ring(c, lo.detail, hw_color(c, HW_COL_SELECTION_BORDER));
    else
        hw_frame(c, lo.detail, hw_color(c, HW_COL_PANEL_BORDER));
    if (g.area == EVENTS_DETAIL)
        hw_say(c, HW_SAY_FOCUS, host_text("events.detail", "Details"));
    const EventLogEntry *e = event_log_find(g.selected);
    if (!g.row_n) {
        if (g.area == EVENTS_LIST) hw_focus_ring(c, lo.list, 0);
        hw_text_box(c, hw_rect_inset(lo.list, 4, 4), lo.font, empty_text(), lo.gap,
                    hw_color(c, HW_COL_TEXT_MUTED));
    } else {
        hw_clip_push(c, lo.list);
        for (int i = 0; i < g.row_n; i++) {
            HwRect r;
            if (hw_list_row(&g.list, i, &r)) draw_row(c, &lo, &g.rows[i], r);
        }
        hw_clip_pop(c);
        hw_list_draw_scrollbar(c, &g.list);
    }
    if (e) {
        HwRect r = lo.body;
        detail_text(e, text, sizeof text);
        hw_clip_push(c, lo.body);
        r.y -= g.text.offset;
        r.h = g.text.content;
        hw_text_box(c, r, lo.font, text, lo.gap, hw_color(c, HW_COL_TEXT));
        hw_clip_pop(c);
        hw_scroll_draw(c, &g.text, lo.track);
    }
    for (int i = EVENTS_DISMISS; i < EVENTS_AREAS; i++) {
        int off = (i == EVENTS_DISMISS && !e) ||
                  (i == EVENTS_DISMISS_ALL && !event_log_next(0));
        hw_button(c, lo.button[i], button_name(i),
                  (g.area == i ? HW_FOCUSED : 0) | (g.hover_button == i ? HW_HOVERED : 0) |
                  (off ? HW_DISABLED : 0));
    }
    hw_text(c, lo.hint.x, lo.hint.y, lo.font,
            c->view.w < 380 ?
            host_text("events.hint.short", "Left/Right filter  Del dismiss  Tab") :
            host_text("events.hint", "Left/Right filter  Del dismiss  Tab next  Esc"),
            lo.hint.w / HW_FONT_W, hw_color(c, HW_COL_TEXT_MUTED));
}

static const HostPageDef g_page = {
    HOST_PAGE_EVENTS, HOST_PAGE_MODAL,
    page_open, NULL, page_render, page_key, NULL, page_mouse
};

/* ---- public ------------------------------------------------------------- */

int events_page_init(HostPages *pages)
{
    memset(&g, 0, sizeof g);
    g.pages = pages;
    g.hover_button = g.hover_filter = -1;
    return host_pages_register(pages, &g_page, NULL);
}

void events_page_poll(void)
{
    static uint32_t drawn;
    if (drawn == event_log_revision()) return;
    drawn = event_log_revision();
    if (g.pages && host_pages_is_open(g.pages, HOST_PAGE_EVENTS))
        host_pages_invalidate(g.pages);
}

uint32_t events_page_selected(void) { return g.selected; }
int events_page_filter(void) { return g.filter; }

static int to_client(HwRect r, HwRect *out)
{
    int k = host_pages_view(g.pages).scale;
    HwRect c = { r.x * k, r.y * k, r.w * k, r.h * k };
    *out = c;
    return r.w > 0 && r.h > 0;
}

int events_page_row_rect(uint32_t serial, HwRect *out)
{
    Layout lo;
    HwRect r;
    layout(host_pages_view(g.pages), &lo);
    int i = row_of(serial);
    return i >= 0 && hw_list_row(&g.list, i, &r) &&
           to_client(hw_rect_intersect(r, lo.list), out);
}

int events_page_filter_rect(int filter, HwRect *out)
{
    const char *names[FILTERS];
    Layout lo;
    if (filter < 0 || filter >= FILTERS) return 0;
    layout(host_pages_view(g.pages), &lo);
    filter_names(names);
    return to_client(hw_tab_rect(lo.tabs, names, FILTERS, filter), out);
}

int events_page_button_rect(int area, HwRect *out)
{
    Layout lo;
    if (area < EVENTS_DISMISS || area >= EVENTS_AREAS) return 0;
    layout(host_pages_view(g.pages), &lo);
    return to_client(lo.button[area], out);
}
