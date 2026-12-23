/* guide_panel.c - see guide_panel.h. */
#include "guide_panel.h"
#include "host_text.h"

#include <string.h>

enum { PAD = 6, MARGIN = 4, COLS = 32, ROW_H = 10, BUTTON_H = 14, MARK_COLS = 2,
       MENU_BAR = 18, MOVE = GUIDE_PANEL_BUTTONS, BUTTONS };

static struct {
    HostPages *pages;
    GuideSource source[GUIDE_PANEL_SOURCES];
    int sources;
    int showing;                /* source index, or -1 */
    GuideContent content;
    int covered;
    int corner;                 /* 0 bottom left, then clockwise */
    int hover;                  /* the pointer is over the panel */
    int hover_button, px, py;
} g = { .showing = -1 };

typedef struct Layout {
    HwRect panel, body;
    HwRect button[BUTTONS];     /* w == 0: not there */
    int lines;                  /* that fit */
} Layout;

static const char *button_label(int i)
{
    return i == MOVE ? host_text("guide.move", "Move") : g.content.button[i];
}

/* Columns for the longest line and the row of buttons; at least COLS. */
static int wanted_cols(void)
{
    const GuideContent *c = &g.content;
    int cols = COLS, n = c->title ? hw_text_cols(c->title) : 0, row = -4;
    if (n > cols) cols = n;
    for (int i = 0; i < c->lines; i++) {
        n = hw_text_cols(c->line[i].text) +
            (c->line[i].mark == GUIDE_MARK_NONE ? 0 : MARK_COLS);
        if (n > cols) cols = n;
    }
    for (int i = 0; i < BUTTONS; i++)
        if (button_label(i)) row += hw_text_cols(button_label(i)) * HW_FONT_W + 14;
    n = (row + HW_FONT_W - 1) / HW_FONT_W;
    return n > cols ? n : cols;
}

static void layout(HwView v, Layout *lo)
{
    const GuideContent *c = &g.content;
    memset(lo, 0, sizeof *lo);
    int cols = (v.w - 2 * (MARGIN + PAD)) / HW_FONT_W;
    int want = wanted_cols();
    if (cols > want) cols = want;
    int w = cols * HW_FONT_W + 2 * PAD, max_h = v.h - MENU_BAR - 2 * MARGIN;
    int fixed = 2 * PAD + ROW_H + 4 + BUTTON_H;     /* title and buttons */
    int body_h = c->body ? hw_text_wrap_count(c->body, cols) * ROW_H + 4 : 0;
    /* In a low view the lines matter more than the text below them. */
    if (c->lines && fixed + c->lines * ROW_H + body_h > max_h) body_h = 0;
    if (fixed + body_h > max_h) body_h = max_h > fixed ? max_h - fixed : 0;
    lo->lines = c->lines;
    while (lo->lines > 0 && fixed + lo->lines * ROW_H + body_h > max_h) lo->lines--;
    int h = fixed + lo->lines * ROW_H + body_h;
    int right = g.corner >= 2, top = g.corner == 1 || g.corner == 2;
    HwRect p = { right ? v.w - w - MARGIN : MARGIN,
                 top ? MENU_BAR + MARGIN : v.h - h - MARGIN, w, h };
    lo->panel = p;
    HwRect b = { p.x + PAD, p.y + PAD + ROW_H + 2 + lo->lines * ROW_H + 2,
                 p.w - 2 * PAD, body_h > 4 ? body_h - 4 : 0 };
    lo->body = b;
    int x = p.x + PAD, y = p.y + p.h - PAD - BUTTON_H;
    for (int i = 0; i < BUTTONS; i++) {
        const char *s = button_label(i);
        if (!s) continue;
        HwRect r = { x, y, hw_text_cols(s) * HW_FONT_W + 10, BUTTON_H };
        if (i == MOVE) r.x = p.x + p.w - PAD - r.w;
        lo->button[i] = r;
        x += r.w + 4;
    }
}

/* The game draws its pointer in its own picture, which is below the panel. */
static void draw_pointer(HwCtx *c)
{
    static const uint8_t row[] = { 0x01, 0x03, 0x07, 0x0F, 0x1F, 0x3F,
                                   0x7F, 0x1F, 0x1B, 0x30, 0x30 };
    int n = (int)(sizeof row / sizeof row[0]);
    for (int pass = 0; pass < 2; pass++)        /* the outline first */
        for (int y = 0; y < n; y++)
            for (int x = 0; x < 8; x++) {
                if (!(row[y] >> x & 1)) continue;
                HwRect dot = { g.px + x - !pass, g.py + y - !pass,
                               pass ? 1 : 3, pass ? 1 : 3 };
                hw_fill(c, dot, hw_color(c, pass ? HW_COL_TEXT : HW_COL_PANEL));
            }
}

static void page_render(void *user, HwCtx *c)
{
    Layout lo;
    (void)user;
    if (g.showing < 0) return;
    layout(c->view, &lo);
    hw_panel(c, lo.panel);
    int x = lo.panel.x + PAD, y = lo.panel.y + PAD;
    int cols = (lo.panel.w - 2 * PAD) / HW_FONT_W;
    hw_text(c, x, y, HW_FONT_8, g.content.title, cols, hw_color(c, HW_COL_TITLE));
    y += ROW_H + 2;
    for (int i = 0; i < lo.lines; i++, y += ROW_H) {
        GuideMark m = g.content.line[i].mark;
        int in = m == GUIDE_MARK_NONE ? 0 : MARK_COLS;
        const char *sign = m == GUIDE_MARK_DONE ? "\xE2\x88\x9A" :  /* a tick */
                           m == GUIDE_MARK_NOW ? ">" : "-";
        if (in) hw_text(c, x, y, HW_FONT_8, sign, 1,
                        hw_color(c, m == GUIDE_MARK_DONE ? HW_COL_TEXT_OK :
                                                           HW_COL_TEXT_VALUE));
        hw_text(c, x + in * HW_FONT_W, y, HW_FONT_8, g.content.line[i].text, cols - in,
                hw_color(c, m == GUIDE_MARK_DONE ? HW_COL_TEXT_MUTED : HW_COL_TEXT));
    }
    if (lo.body.h) {
        hw_clip_push(c, lo.body);
        hw_text_box(c, lo.body, HW_FONT_8, g.content.body, ROW_H - 8,
                    hw_color(c, HW_COL_TEXT));
        hw_clip_pop(c);
    }
    for (int i = 0; i < BUTTONS; i++)
        if (lo.button[i].w)
            hw_button(c, lo.button[i], button_label(i),
                      g.hover && g.hover_button == i ? HW_HOVERED : 0);
    if (g.hover) draw_pointer(c);
}

static int button_at(const Layout *lo, int x, int y)
{
    for (int i = 0; i < BUTTONS; i++)
        if (lo->button[i].w && hw_rect_contains(&lo->button[i], x, y)) return i;
    return -1;
}

static int page_mouse(void *user, const HwMouse *m, HwView view)
{
    Layout lo;
    (void)user;
    if (g.showing < 0) return HOST_UI_EVENT_IGNORED;
    layout(view, &lo);
    int over = hw_rect_contains(&lo.panel, m->x, m->y);
    if (over || g.hover) host_pages_invalidate(g.pages);
    g.hover = over;
    g.px = m->x;
    g.py = m->y;
    g.hover_button = button_at(&lo, m->x, m->y);
    /* The game still follows the pointer, but a click must not act on what the
     * panel hides.  Releases come only for presses taken here. */
    if (m->type == HW_MOUSE_MOVE || !over) return HOST_UI_EVENT_IGNORED;
    if (m->type != HW_MOUSE_DOWN || m->button != 0 || g.hover_button < 0)
        return HOST_UI_EVENT_HANDLED;
    if (g.hover_button == MOVE) {
        g.corner = (g.corner + 1) % 4;
        g.hover = 0;
    } else {
        GuideSource s = g.source[g.showing];
        if (s.press) s.press(s.user, g.hover_button);
        guide_panel_refresh();
    }
    return HOST_UI_EVENT_HANDLED;
}

static const HostPageDef g_page = {
    .id = GUIDE_PANEL_PAGE, .layer = HOST_PAGE_HUD, .render = page_render,
    .mouse = page_mouse,
};

static void show(void)
{
    if (!g.pages) return;
    if (g.showing >= 0 && !g.covered) {
        host_pages_open(g.pages, GUIDE_PANEL_PAGE);
        host_pages_invalidate(g.pages);
    } else {
        g.hover = 0;
        host_pages_close(g.pages, GUIDE_PANEL_PAGE);
    }
}

int guide_panel_init(HostPages *pages)
{
    memset(&g, 0, sizeof g);
    g.showing = -1;
    g.corner = 2;               /* there the game has no buttons */
    if (!pages || host_pages_register(pages, &g_page, NULL) != 0) return -1;
    g.pages = pages;
    return 0;
}

int guide_panel_add(const GuideSource *source)
{
    if (g.sources == GUIDE_PANEL_SOURCES) return -1;
    g.source[g.sources++] = *source;
    return 0;
}

void guide_panel_refresh(void)
{
    g.showing = -1;
    for (int i = g.sources - 1; i >= 0 && g.showing < 0; i--) {
        memset(&g.content, 0, sizeof g.content);
        if (g.source[i].content(g.source[i].user, &g.content)) g.showing = i;
    }
    show();
}

void guide_panel_set_covered(int covered)
{
    if (g.covered == (covered != 0)) return;
    g.covered = covered != 0;
    show();
}

int guide_panel_wanted(void) { return g.showing >= 0; }

static int to_client(HwRect r, HwRect *out)
{
    int k = host_pages_view(g.pages).scale;
    HwRect c = { r.x * k, r.y * k, r.w * k, r.h * k };
    *out = c;
    return r.w > 0 && r.h > 0;
}

int guide_panel_rect(HwRect *out)
{
    Layout lo;
    if (!g.pages || !host_pages_is_open(g.pages, GUIDE_PANEL_PAGE)) return 0;
    layout(host_pages_view(g.pages), &lo);
    return to_client(lo.panel, out);
}

int guide_panel_whole(void)
{
    Layout lo;
    HwRect r;
    if (!guide_panel_rect(&r)) return 0;
    layout(host_pages_view(g.pages), &lo);
    int need = g.content.body ?
        hw_text_wrap_count(g.content.body, lo.body.w / HW_FONT_W) * ROW_H : 0;
    int right = 0;
    for (int i = 0; i < GUIDE_PANEL_BUTTONS; i++)
        if (lo.button[i].w) right = lo.button[i].x + lo.button[i].w;
    return lo.lines == g.content.lines && lo.body.h >= need &&
           right <= lo.button[MOVE].x;
}

int guide_panel_button_rect(int i, HwRect *out)
{
    Layout lo;
    if (i < 0 || i >= BUTTONS || !guide_panel_rect(out)) return 0;
    layout(host_pages_view(g.pages), &lo);
    return to_client(lo.button[i], out);
}
