/* page_reference.c - see page_reference.h. */
#include "page_reference.h"
#include "host_text.h"
#include "reference_entries.h"

#include <stdio.h>
#include <string.h>

enum { ROWS_MAX = HOST_REFERENCE_MAX + HOST_REF_CATEGORIES };

/* The page has a topic list and a text.  A large view shows them side by side,
 * a small one shows the one that has the keyboard. */
static struct {
    HostPages *pages;
    int rows[ROWS_MAX];         /* topic index, or ~category for a heading */
    int row_n;
    int found;                  /* rows that are topics */
    int row;                    /* selected row, -1 when nothing was found */
    int reading;                /* the text has the keyboard, not the list */
    int hover_button;
    int on_button;              /* the button has the keyboard */
    unsigned revision;          /* of the topics that rows[] holds */
    HwList list;
    HwScroll text;
    HwView view;                /* last laid out */
    char query[48];
    HwTextField field;
} g;

/* ---- topics ------------------------------------------------------------- */

static int topic(void) { return g.row >= 0 ? g.rows[g.row] : -1; }

static void select_row(int row)
{
    if (row == g.row) return;
    g.row = row;
    g.text.offset = 0;
    g.text.dragging = 0;
}

/* Rebuild the list for the search text.  Headings appear only without one,
 * because results are sorted by how well they match. */
static void refresh(void)
{
    int hits[HOST_REFERENCE_MAX], keep = topic(), row = -1;
    int all = g.query[strspn(g.query, " ")] == '\0';
    g.found = host_reference_search(g.query, hits, HOST_REFERENCE_MAX);
    g.revision = host_reference_revision();
    g.row_n = 0;
    for (int i = 0; i < g.found; i++) {
        int c = (int)host_reference_entry(hits[i])->category;
        if (all && (!i || c != (int)host_reference_entry(hits[i - 1])->category))
            g.rows[g.row_n++] = ~c;
        if (row < 0 || (all && hits[i] == keep)) row = g.row_n;
        g.rows[g.row_n++] = hits[i];
    }
    g.row = -2;                 /* the rows moved: always select again */
    select_row(row);
    g.list.scroll.offset = 0;
}

/* Scroll the list to the selected row and the heading right above it. */
static void show_row(void)
{
    if (g.row > 0 && g.rows[g.row - 1] < 0) hw_list_show(&g.list, g.row - 1);
    if (g.row >= 0) hw_list_show(&g.list, g.row);
}

/* ---- layout (logical px) ------------------------------------------------ */

typedef struct Layout {
    HwRect panel, title, button, field, hint;
    HwRect list, text;          /* w == 0: not shown */
    HwRect body, track;         /* inside text */
    HwFont font;
    int gap;                    /* between text lines */
} Layout;

static void layout(HwView v, Layout *lo)
{
    char body[HOST_REFERENCE_BODY_MAX];
    int compact = v.w < 380 || v.h < 240;
    int both = !compact && v.w >= 560;
    int margin = compact ? 4 : 10, pad = compact ? 6 : 8;
    if (g.revision != host_reference_revision()) refresh();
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

    HwRect b = { in.x + in.w - 9 * HW_FONT_W, in.y, 9 * HW_FONT_W, bar };
    HwRect t = { in.x, in.y + (bar - line) / 2, b.x - in.x - 8, line };
    HwRect f = { in.x, in.y + bar + 4, in.w, bar };
    HwRect n = { in.x, in.y + in.h - line, in.w, line };
    lo->button = b;
    lo->title = t;
    lo->field = f;
    lo->hint = n;

    HwRect area = { in.x, f.y + f.h + 4, in.w, 0 };
    area.h = n.y - 4 - area.y;
    HwRect left = area, right = area;
    if (both) {
        int cols = 25;                      /* the longest title */
        for (int i = 0; i < g.row_n; i++) {
            int n = g.rows[i] < 0 ? 0 : hw_text_cols(host_reference_title(g.rows[i]));
            if (n > cols) cols = n;
        }
        left.w = ((cols < 36 ? cols : 36) + 3) * HW_FONT_W;
        right.x += left.w + 8;
        right.w -= left.w + 8;
    }
    if (both || !g.reading) lo->list = left;
    if (both || g.reading) lo->text = right;
    hw_list_layout(&g.list, left, g.row_n, line + (compact ? 3 : 4));
    if (v.w != g.view.w || v.h != g.view.h) show_row();     /* resized */
    g.view = v;

    /* The title and category stay above the scrolling text. */
    int head = 2 * line + 3 * lo->gap + 4;
    HwRect r = { right.x + 5, right.y + 4 + head,
                 right.w - 10 - HW_SCROLLBAR_W, right.h - 8 - head };
    HwRect tr = { right.x + right.w - HW_SCROLLBAR_W - 1, r.y,
                  HW_SCROLLBAR_W, r.h };
    lo->body = r;
    lo->track = tr;
    int lines = hw_text_wrap_count(host_reference_body(topic(), body,
                                                       sizeof body),
                                   r.w / HW_FONT_W);
    hw_scroll_set(&g.text, lines * (line + lo->gap), r.h);
}

/* ---- input -------------------------------------------------------------- */

static void page_open(void *user)
{
    (void)user;
    g.reading = 0;
    g.hover_button = g.on_button = 0;
    g.query[0] = '\0';
    hw_field_init(&g.field, g.query, sizeof g.query, 0);
    g.list.scroll.dragging = 0;
    refresh();                          /* keeps the topic read last */
    if (g.pages) {
        Layout lo;
        layout(host_pages_view(g.pages), &lo);
        show_row();
    }
}

static void searched(void)
{
    g.reading = g.on_button = 0;
    refresh();
}

static int list_key(HostUiKey key)
{
    int row = g.row;
    if (row < 0 || key == HOST_UI_KEY_HOME || key == HOST_UI_KEY_END)
        return 0;                       /* these move the search caret */
    if (!hw_list_key(&g.list, &row, key)) return 0;
    if (g.rows[row] < 0) {              /* a heading: go past it */
        if (key == HOST_UI_KEY_UP) row = row ? row - 1 : g.row_n - 1;
        else row++;
    }
    select_row(row);
    show_row();
    return 1;
}

/* "Close", or "Back" from the text to the list in a small view. */
static int press_button(const Layout *lo)
{
    g.on_button = 0;
    if (lo->list.w) return host_pages_close(g.pages, HOST_PAGE_REFERENCE);
    g.reading = 0;
    return HOST_UI_EVENT_HANDLED;
}

static int page_key(void *user, HostUiKey key, unsigned mods, HwView view)
{
    char before[sizeof g.query];
    Layout lo;
    (void)user;
    layout(view, &lo);
    if (key == HOST_UI_KEY_F9) return HOST_UI_EVENT_IGNORED;
    if (key == HOST_UI_KEY_ESCAPE) {
        if (!g.reading) return HOST_UI_EVENT_IGNORED;   /* closes the page */
        g.reading = 0;
        return HOST_UI_EVENT_HANDLED;
    }
    if (key == HOST_UI_KEY_TAB || key == HOST_UI_KEY_BACKTAB) {
        /* List, text, button; the text only if there is one. */
        int at = g.on_button ? 2 : g.reading ? 1 : 0;
        int step = key == HOST_UI_KEY_TAB ? 1 : 2;
        at = (at + step) % 3;
        if (at == 1 && g.row < 0) at = (at + step) % 3;
        g.on_button = at == 2;
        if (at != 2) g.reading = at == 1;
        return HOST_UI_EVENT_HANDLED;
    }
    if (key == HOST_UI_KEY_ENTER && g.on_button) return press_button(&lo);
    if (key == HOST_UI_KEY_ENTER) {
        g.reading = !g.reading && g.row >= 0;
        return HOST_UI_EVENT_HANDLED;
    }
    g.on_button = 0;
    if (g.reading) {
        if (key == HOST_UI_KEY_SPACE)
            key = mods & HOST_UI_MOD_SHIFT ? HOST_UI_KEY_PAGE_UP :
                                             HOST_UI_KEY_PAGE_DOWN;
        if (key == HOST_UI_KEY_LEFT) g.reading = 0;
        if (hw_scroll_key(&g.text, key, (int)lo.font + lo.gap) ||
            key == HOST_UI_KEY_LEFT || key == HOST_UI_KEY_RIGHT)
            return HOST_UI_EVENT_HANDLED;
    } else if (list_key(key)) {
        return HOST_UI_EVENT_HANDLED;
    }
    /* Everything else edits the search text. */
    memcpy(before, g.query, sizeof before);
    hw_field_key(&g.field, key, mods, host_clipboard());
    if (strcmp(before, g.query)) searched();
    return HOST_UI_EVENT_HANDLED;
}

static int page_char(void *user, uint32_t cp)
{
    (void)user;
    if (g.reading && cp == ' ') return HOST_UI_EVENT_HANDLED;   /* scrolled */
    if (hw_field_char(&g.field, cp)) searched();
    return HOST_UI_EVENT_HANDLED;
}

static int page_mouse(void *user, const HwMouse *m, HwView view)
{
    Layout lo;
    int press = m->type == HW_MOUSE_DOWN && m->button == 0;
    (void)user;
    layout(view, &lo);
    g.hover_button = hw_rect_contains(&lo.button, m->x, m->y);
    if (press) g.on_button = 0;
    if (press && g.hover_button) return press_button(&lo);
    if (hw_field_mouse(&g.field, lo.field, m)) {
        if (press) g.reading = 0;
        return HOST_UI_EVENT_HANDLED;
    }
    if (lo.list.w) {
        if (hw_list_mouse(&g.list, m)) return HOST_UI_EVENT_HANDLED;
        int row = press ? hw_list_hit(&g.list, m->x, m->y) : -1;
        if (row >= 0 && g.rows[row] >= 0) {
            select_row(row);
            g.reading = !lo.text.w;     /* a small view turns to the text */
            return HOST_UI_EVENT_HANDLED;
        }
    }
    if (lo.text.w) {
        int line = (int)lo.font + lo.gap;
        int used = hw_scroll_mouse(&g.text, lo.text, lo.track, m, 3 * line);
        if (press && g.row >= 0 &&
            (used || hw_rect_contains(&lo.text, m->x, m->y))) g.reading = 1;
    }
    return HOST_UI_EVENT_HANDLED;
}

/* ---- rendering ---------------------------------------------------------- */

static void draw_list(HwCtx *c, const Layout *lo)
{
    hw_clip_push(c, lo->list);
    for (int i = 0; i < g.row_n; i++) {
        HwRect r;
        if (!hw_list_row(&g.list, i, &r)) continue;
        int id = g.rows[i], sel = i == g.row;
        int y = r.y + (r.h - (int)lo->font) / 2;
        hw_list_draw_row(c, r, !sel ? 0 : HW_SELECTED |
                               (g.reading || g.on_button ? HW_INACTIVE : 0));
        if (id < 0)
            hw_text(c, r.x + 2, y, lo->font,
                    host_reference_category((HostReferenceCategory)~id),
                    (r.w - 2) / HW_FONT_W, hw_color(c, HW_COL_TITLE));
        else
            hw_text(c, r.x + 8, y, lo->font, host_reference_title(id),
                    (r.w - 10) / HW_FONT_W,
                    hw_color(c, sel ? HW_COL_TEXT_SELECTED : HW_COL_TEXT));
    }
    hw_clip_pop(c);
    hw_list_draw_scrollbar(c, &g.list);
}

static void draw_text(HwCtx *c, const Layout *lo)
{
    char body[HOST_REFERENCE_BODY_MAX];
    HwRect r = lo->body;
    int t = topic(), cols = (lo->text.w - 10) / HW_FONT_W;
    int y = lo->text.y + 4;
    if (g.reading && !g.on_button) {
        hw_focus_ring(c, lo->text, hw_color(c, HW_COL_SELECTION_BORDER));
        hw_say(c, HW_SAY_FOCUS, host_text("reference.page.text", "Text"));
    } else {
        hw_frame(c, lo->text, hw_color(c, HW_COL_PANEL_BORDER));
    }
    if (t < 0) return;
    hw_text(c, r.x, y, lo->font, host_reference_title(t), cols,
            hw_color(c, HW_COL_TITLE));
    hw_text(c, r.x, y + (int)lo->font + lo->gap, lo->font,
            host_reference_category(host_reference_entry(t)->category), cols,
            hw_color(c, HW_COL_TEXT_MUTED));
    hw_clip_push(c, lo->body);
    r.y -= g.text.offset;
    r.h = g.text.content;
    hw_text_box(c, r, lo->font, host_reference_body(t, body, sizeof body),
                lo->gap, hw_color(c, HW_COL_TEXT));
    hw_clip_pop(c);
    hw_scroll_draw(c, &g.text, lo->track);
}

static void page_render(void *user, HwCtx *c)
{
    Layout lo;
    HwColor col = HW_COL_TEXT_MUTED;
    (void)user;
    layout(c->view, &lo);
    hw_panel(c, lo.panel);
    hw_text(c, lo.title.x, lo.title.y, lo.font,
            host_text("reference.page.title", "Reference"),
            lo.title.w / HW_FONT_W, hw_color(c, HW_COL_TITLE));
    hw_button(c, lo.button, lo.list.w ?
              host_text("reference.page.close", "Close") :
              host_text("reference.page.back", "Back"),
              (g.hover_button ? HW_HOVERED : 0) | (g.on_button ? HW_FOCUSED : 0));
    hw_field_draw(c, lo.field, &g.field,
                  g.reading || g.on_button ? 0 : HW_FOCUSED);
    if (!g.query[0])
        hw_text(c, lo.field.x + 4 + 2 * HW_FONT_W,
                lo.field.y + (lo.field.h - (int)lo.font) / 2, lo.font,
                host_text("reference.page.search", "Type to search"),
                lo.field.w / HW_FONT_W - 4, hw_color(c, HW_COL_TEXT_MUTED));
    if (lo.list.w) draw_list(c, &lo);
    if (lo.text.w) draw_text(c, &lo);

    const char *hint = host_text_field_note(&g.field);
    if (*hint || !g.found) {
        col = HW_COL_TEXT_WARN;
        if (!*hint) hint = host_text("reference.page.none",
                                     "Nothing found.  Try another word.");
    } else if (g.reading) {
        hint = host_text("reference.page.hint.text", "Up/Down scroll  Esc back");
    } else {
        hint = host_text("reference.page.hint.list",
                         "Up/Down choose  Enter read  Esc close");
    }
    hw_text(c, lo.hint.x, lo.hint.y, lo.font, hint, lo.hint.w / HW_FONT_W,
            hw_color(c, col));
}

static const HostPageDef g_page = {
    HOST_PAGE_REFERENCE, HOST_PAGE_MODAL,
    page_open, NULL, page_render, page_key, page_char, page_mouse
};

int host_reference_page_register(HostPages *pages)
{
    memset(&g, 0, sizeof g);
    g.pages = pages;
    g.row = -1;
    return host_pages_register(pages, &g_page, NULL);
}

/* ---- for tests ----------------------------------------------------------- */

static HwRect to_client(HwRect r)
{
    int k = host_pages_view(g.pages).scale;
    HwRect c = { r.x * k, r.y * k, r.w * k, r.h * k };
    return c;
}

void host_reference_page_view(HostReferenceView *out)
{
    Layout lo;
    layout(host_pages_view(g.pages), &lo);
    out->topic = topic();
    out->found = g.found;
    out->reading = g.reading;
    out->offset = g.text.offset;
    out->max_offset = g.text.content > g.text.view ?
                      g.text.content - g.text.view : 0;
    out->search = to_client(lo.field);
    out->list = to_client(lo.list);
    out->text = to_client(lo.text);
    out->button = to_client(lo.button);
}

int host_reference_page_row(int t, HwRect *out)
{
    Layout lo;
    HwRect r;
    layout(host_pages_view(g.pages), &lo);
    for (int i = 0; lo.list.w && i < g.row_n; i++) {
        if (g.rows[i] != t || !hw_list_row(&g.list, i, &r)) continue;
        *out = to_client(hw_rect_intersect(r, lo.list));
        return 1;
    }
    return 0;
}
