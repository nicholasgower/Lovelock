/* page_guide.c - see page_guide.h. */
#include "page_guide.h"
#include "host_text.h"

#include <string.h>

static struct {
    HostPages *pages;
    GuideSection section[GUIDE_SECTIONS];
    int sections;
    HwList list;
    int row, hover;
} g;

/* The section of list row n.  *i is the row in it, -1 for its title. */
static const GuideSection *row_at(int n, int *i)
{
    for (int s = 0; s < g.sections && n >= 0; s++) {
        const GuideSection *sec = &g.section[s];
        int count = sec->count(sec->user) + 1;
        if (n < count) {
            *i = n - 1;
            return sec;
        }
        n -= count;
    }
    return NULL;
}

/* 1 for a row, -1 for a title, 0 for neither. */
static int row_get(int n, GuideRow *out)
{
    int i = 0;
    const GuideSection *sec = row_at(n, &i);
    memset(out, 0, sizeof *out);
    if (!sec) return 0;
    if (i < 0) out->label = sec->title(sec->user);
    else sec->row(sec->user, i, out);
    return i < 0 ? -1 : 1;
}

int guide_page_rows(void)
{
    int n = 0;
    for (int s = 0; s < g.sections; s++)
        n += g.section[s].count(g.section[s].user) + 1;
    return n;
}

int guide_page_selected(void) { return g.row; }

const char *guide_page_label(int row)
{
    GuideRow r;
    return row_get(row, &r) ? r.label : NULL;
}

typedef struct Layout {
    HwRect panel, title, help, hint;
    HwFont font;
    int line;
} Layout;

static void layout(HwView v, HwList *list, Layout *lo)
{
    int compact = v.w < 380 || v.h < 240, margin = compact ? 4 : 10;
    int rows = guide_page_rows();
    memset(lo, 0, sizeof *lo);
    lo->font = compact ? HW_FONT_8 : HW_FONT_14;
    lo->line = compact ? 9 : 16;
    int w = v.w - 2 * margin, max_h = v.h - 2 * margin, row_h = lo->line + 2;
    if (w > 460) w = 460;
    int help_h = (compact ? 5 : 4) * lo->line;
    int rest = 5 + 2 * lo->line + 3 * 4 + help_h + 4;
    int rows_h = rows * row_h;
    if (rows_h > max_h - rest) rows_h = max_h - rest;
    if (rows_h < row_h) rows_h = row_h;
    int h = rest + rows_h;
    HwRect p = { (v.w - w) / 2, (v.h - h) / 2, w, h };
    HwRect r = { p.x + 8, p.y + 5, w - 16, lo->line };
    lo->panel = p;
    lo->title = r;
    r.y += lo->line + 4;
    r.h = rows_h;
    hw_list_layout_at(list, r, rows, row_h, g.row);
    r.y += rows_h + 4;
    r.h = help_h;
    lo->help = r;
    r.y += r.h + 4;
    r.h = lo->line;
    lo->hint = r;
}

static void page_open(void *user)
{
    (void)user;
    g.row = 1;                  /* below the first title */
    g.hover = -1;
    g.list.scroll.offset = 0;
    g.list.scroll.dragging = 0;
}

static int activate(int row)
{
    GuideRow r;
    int i = 0;
    const GuideSection *sec = row_at(row, &i);
    if (sec && row_get(row, &r) > 0 && r.action) sec->activate(sec->user, i);
    return HOST_UI_EVENT_HANDLED;
}

static int page_key(void *user, HostUiKey key, unsigned mods, HwView view)
{
    Layout lo;
    GuideRow r;
    (void)user;
    (void)mods;
    layout(view, &g.list, &lo);
    if (key == HOST_UI_KEY_TAB) key = HOST_UI_KEY_DOWN;
    if (key == HOST_UI_KEY_BACKTAB) key = HOST_UI_KEY_UP;
    if (hw_list_key(&g.list, &g.row, key)) {
        /* Titles cannot be chosen.  Row 0 is one, and each has a row after it. */
        if (row_get(g.row, &r) < 0) {
            if (key == HOST_UI_KEY_UP) g.row = g.row ? g.row - 1 : g.list.count - 1;
            else g.row++;
        }
        hw_list_show(&g.list, g.row);
        if (g.row == 1) hw_list_show(&g.list, 0);
        return HOST_UI_EVENT_HANDLED;
    }
    if (key == HOST_UI_KEY_ENTER || key == HOST_UI_KEY_SPACE) return activate(g.row);
    return HOST_UI_EVENT_IGNORED;       /* Esc and F9 close */
}

static int page_mouse(void *user, const HwMouse *m, HwView view)
{
    Layout lo;
    GuideRow r;
    (void)user;
    layout(view, &g.list, &lo);
    int scrolled = hw_list_mouse(&g.list, m);
    g.hover = hw_list_hit(&g.list, m->x, m->y);
    if (g.hover >= 0 && row_get(g.hover, &r) < 0) g.hover = -1;
    if (scrolled || m->type != HW_MOUSE_DOWN || m->button != 0 || g.hover < 0)
        return HOST_UI_EVENT_HANDLED;
    g.row = g.hover;
    return activate(g.row);
}

static void page_render(void *user, HwCtx *c)
{
    Layout lo;
    GuideRow row;
    (void)user;
    layout(c->view, &g.list, &lo);
    int cols = lo.title.w / HW_FONT_W;
    hw_panel(c, lo.panel);
    hw_text(c, lo.title.x, lo.title.y, lo.font, host_text("guide.title", "Guide"), cols,
            hw_color(c, HW_COL_TITLE));
    hw_clip_push(c, g.list.rect);
    for (int i = 0; i < g.list.count; i++) {
        HwRect r;
        if (!hw_list_row(&g.list, i, &r)) continue;
        int kind = row_get(i, &row), sel = i == g.row;
        int y = r.y + (r.h - (int)lo.font) / 2, n = (r.w - 8) / HW_FONT_W;
        if (kind < 0) {
            hw_list_draw_row(c, r, 0);
            hw_text(c, r.x + 4, y, lo.font, row.label, n, hw_color(c, HW_COL_TITLE));
            continue;
        }
        hw_list_draw_row(c, r, (sel ? HW_SELECTED : 0) | (i == g.hover ? HW_HOVERED : 0));
        if (row.mark == GUIDE_MARK_DONE)
            hw_text(c, r.x + 4 + HW_FONT_W, y, lo.font, "\xE2\x88\x9A", 1,
                    hw_color(c, sel ? HW_COL_TEXT_SELECTED : HW_COL_TEXT_OK));
        hw_text(c, r.x + 4 + 3 * HW_FONT_W, y, lo.font, row.label, n - 3,
                hw_color(c, sel ? HW_COL_TEXT_SELECTED :
                            row.action ? HW_COL_TEXT_ACTION : HW_COL_TEXT));
    }
    hw_clip_pop(c);
    hw_list_draw_scrollbar(c, &g.list);
    if (row_get(g.hover >= 0 ? g.hover : g.row, &row) > 0 && row.help) {
        hw_clip_push(c, lo.help);
        hw_text_box(c, lo.help, lo.font, row.help, lo.line - (int)lo.font,
                    hw_color(c, HW_COL_TEXT));
        hw_clip_pop(c);
    }
    hw_text(c, lo.hint.x, lo.hint.y, lo.font,
            host_text("guide.hint", "Enter: choose   Esc: back"), cols,
            hw_color(c, HW_COL_TEXT_MUTED));
}

static const HostPageDef g_page = {
    .id = HOST_PAGE_GUIDE, .layer = HOST_PAGE_MODAL, .open = page_open,
    .render = page_render, .key = page_key, .mouse = page_mouse,
};

int guide_page_init(HostPages *pages)
{
    memset(&g, 0, sizeof g);
    if (!pages || host_pages_register(pages, &g_page, NULL) != 0) return -1;
    g.pages = pages;
    return 0;
}

int guide_page_add(const GuideSection *section)
{
    if (g.sections == GUIDE_SECTIONS) return -1;
    g.section[g.sections++] = *section;
    return 0;
}

int guide_page_row_rect(int row, HwRect *out)
{
    Layout lo;
    HwRect r;
    if (!g.pages || !host_pages_is_open(g.pages, HOST_PAGE_GUIDE)) return 0;
    HwView v = host_pages_view(g.pages);
    layout(v, &g.list, &lo);
    if (row < 0 || row >= g.list.count || !hw_list_row(&g.list, row, &r)) return 0;
    r = hw_rect_intersect(r, g.list.rect);
    HwRect c = { r.x * v.scale, r.y * v.scale, r.w * v.scale, r.h * v.scale };
    *out = c;
    return r.w > 0 && r.h > 0;
}
