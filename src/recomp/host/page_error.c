/* page_error.c - see page_error.h. */
#include "page_error.h"
#include "host_text.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BODY_MAX HOST_ERR_DETAILS_MAX
#define GAP 6

static const struct { const char *name, *key, *label; } g_act[HOST_ERR_ACT_COUNT] = {
    [HOST_ERR_ACT_COPY] = { "copy", "error.copy", "Copy details" },
    [HOST_ERR_ACT_OPEN_FOLDER] = { "open_folder", "error.open_folder", "Open folder" },
    [HOST_ERR_ACT_CHOOSE_GAME_DIR] = { "choose_game_dir", "error.choose_dir",
                                       "Choose game folder" },
    [HOST_ERR_ACT_CHOOSE_SAVE_DIR] = { "choose_save_dir", "error.choose_saves",
                                       "Choose another save folder" },
    [HOST_ERR_ACT_RETRY] = { "retry", "error.retry", "Try again" },
    [HOST_ERR_ACT_SAFE_MODE] = { "safe_mode", "error.safe_mode", "Start in safe mode" },
    [HOST_ERR_ACT_RESET_DISPLAY] = { "reset_display", "error.reset_display",
                                     "Reset display" },
    [HOST_ERR_ACT_CLOSE] = { "close", "error.close", "Close" },
};

const char *page_error_action_name(HostErrorAction action)
{
    return (int)action >= 0 && action < HOST_ERR_ACT_COUNT ? g_act[action].name : "?";
}

static const char *label(int a) { return host_text(g_act[a].key, g_act[a].label); }

static void say(PageError *pe, const char *fmt, ...)
{
    char line[512];
    va_list ap;
    if (!pe->host.log) return;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    pe->host.log(pe->host.user, line);
}

/* ---- layout -------------------------------------------------------------- */

typedef struct Layout {
    HwRect panel, title, body, track, status;
    HwRect button[HOST_ERR_ACT_COUNT];
    HwFont font;
    int cols;                   /* of the body */
} Layout;

static int line_h(const Layout *lo) { return (int)lo->font + 2; }

static void layout(const PageError *pe, HwView v, Layout *lo)
{
    memset(lo, 0, sizeof *lo);
    int roomy = v.w >= 560 && v.h >= 300, m = roomy ? 16 : 0;
    lo->font = roomy ? HW_FONT_14 : HW_FONT_8;
    int lh = line_h(lo), pw = v.w - 2 * m;
    if (pw > 640) pw = 640;
    int pad_x = roomy ? 14 : 5, pad_y = roomy ? 10 : 4;
    int px = (v.w - pw) / 2, ix = px + pad_x, iw = pw - 2 * pad_x;

    /* Buttons flow into as many rows as they need. */
    int bh = lh + (roomy ? 6 : 4), x = 0, rows = 1;
    for (int a = 0; a < HOST_ERR_ACT_COUNT; a++) {
        if (!(pe->actions & HOST_ERR_BIT(a))) continue;
        int w = (hw_text_cols(label(a)) + (roomy ? 3 : 1)) * HW_FONT_W;
        if (w > iw) w = iw;
        if (x && x + w > iw) { x = 0; rows++; }
        HwRect b = { ix + x, (rows - 1) * (bh + GAP), w, bh };
        lo->button[a] = b;
        x += w + GAP;
    }
    int buttons_h = rows * (bh + GAP) - GAP;

    lo->cols = (iw - HW_SCROLLBAR_W - 4) / HW_FONT_W;
    if (lo->cols < 1) lo->cols = 1;
    int want = hw_text_wrap_count(pe->body ? pe->body : "", lo->cols) * lh;
    int title_h = lh;
    if (!roomy && hw_text_wrap_count(host_error_title(pe->code), iw / HW_FONT_W) > 1)
        title_h += lh;
    int status_h = roomy ? lh : 2 * lh;
    int frame = pad_y * 2 + (title_h + 6) + (status_h + 6) + buttons_h;
    int room = v.h - 2 * m - frame;
    int body_h = want < room ? want : room;
    if (body_h < 0) body_h = 0;
    int ph = frame + body_h, top = (v.h - ph) / 2;
    if (top < 0) top = 0;

    int y = top + pad_y;
    lo->panel = (HwRect){ px, top, pw, ph };
    lo->title = (HwRect){ ix, y, iw, title_h };
    y += title_h + 6;
    lo->body = (HwRect){ ix, y, iw - HW_SCROLLBAR_W - 4, body_h };
    lo->track = (HwRect){ ix + iw - HW_SCROLLBAR_W, y, HW_SCROLLBAR_W, body_h };
    y += body_h + 4;
    lo->status = (HwRect){ ix, y, iw, status_h };
    y += status_h + 2;
    for (int a = 0; a < HOST_ERR_ACT_COUNT; a++) lo->button[a].y += y;
}

static void set_scroll(const PageError *pe, const Layout *lo, HwScroll *s)
{
    hw_scroll_set(s, hw_text_wrap_count(pe->body ? pe->body : "", lo->cols) *
                     line_h(lo), lo->body.h);
}

int page_error_button_rect(const PageError *pe, HwView v, HostErrorAction action,
                           HwRect *out)
{
    Layout lo;
    if ((int)action < 0 || action >= HOST_ERR_ACT_COUNT ||
        !(pe->actions & HOST_ERR_BIT(action))) return 0;
    layout(pe, v, &lo);
    *out = lo.button[action];
    return 1;
}

static void add_items(const PageError *pe, const Layout *lo, HwItems *it,
                      HwItem *storage)
{
    hw_items_init(it, storage, HOST_ERR_ACT_COUNT);
    for (int a = 0; a < HOST_ERR_ACT_COUNT; a++)
        if (pe->actions & HOST_ERR_BIT(a)) hw_items_add(it, a, lo->button[a], 0);
}

/* ---- drawing ------------------------------------------------------------- */

static void page_render(void *user, HwCtx *c)
{
    PageError *pe = (PageError *)user;
    Layout lo;
    layout(pe, c->view, &lo);
    hw_panel(c, lo.panel);
    hw_text_lines(c, lo.title, lo.font, host_error_title(pe->code), 2,
                  hw_color(c, HW_COL_TITLE));

    HwScroll s = pe->scroll;
    set_scroll(pe, &lo, &s);
    hw_clip_push(c, lo.body);
    const char *cur = pe->body ? pe->body : "";
    HwLine ln;
    int y = lo.body.y - s.offset;
    const HwSay *say = c->say;
    hw_say(c, HW_SAY_TEXT, cur);
    c->say = NULL;
    while (hw_text_next_line(&cur, lo.cols, &ln)) {
        char text[1024];
        size_t n = ln.bytes < sizeof text - 1 ? ln.bytes : sizeof text - 1;
        memcpy(text, ln.start, n);
        text[n] = '\0';
        if (y + line_h(&lo) > lo.body.y && y < lo.body.y + lo.body.h)
            hw_text(c, lo.body.x, y, lo.font, text, lo.cols, hw_color(c, HW_COL_TEXT));
        y += line_h(&lo);
    }
    c->say = say;
    hw_clip_pop(c);
    if (hw_scroll_needed(&s)) hw_scroll_draw(c, &s, lo.track);

    const char *hint = hw_scroll_needed(&s)
        ? host_text("error.hint_scroll",
                    "Up/Down scroll   Tab choose a button   Esc close")
        : host_text("error.hint", "Tab choose a button   Esc close");
    hw_text_lines(c, lo.status, lo.font, pe->status[0] ? pe->status : hint, 2,
            hw_color(c, !pe->status[0] ? HW_COL_TEXT_MUTED :
                     pe->status_is_error ? HW_COL_TEXT_ERROR : HW_COL_TEXT_OK));
    for (int a = 0; a < HOST_ERR_ACT_COUNT; a++)
        if (pe->actions & HOST_ERR_BIT(a))
            hw_button(c, lo.button[a], label(a),
                      (pe->focus == a ? HW_FOCUSED : 0) |
                      (pe->hover == a ? HW_HOVERED : 0));
}

/* ---- input --------------------------------------------------------------- */

static int activate(PageError *pe, int a)
{
    pe->focus = a;
    pe->status[0] = '\0';
    pe->status_is_error = 0;
    if (a != HOST_ERR_ACT_CLOSE) {
        int rc = pe->host.act ? pe->host.act(pe->host.user, (HostErrorAction)a,
                                             pe->status, sizeof pe->status) : -1;
        say(pe, "[ERROR] action %s result=%d", g_act[a].name, rc);
        if (rc <= 0) {
            pe->status_is_error = rc < 0;
            if (pe->status[0]) say(pe, "[ERROR] status %s", pe->status);
            return HOST_UI_EVENT_HANDLED;
        }
    }
    pe->result = (HostErrorAction)a;
    return host_pages_close(pe->pages, HOST_PAGE_ERROR);
}

static int page_key(void *user, HostUiKey key, unsigned mods, HwView v)
{
    PageError *pe = (PageError *)user;
    Layout lo;
    HwItem storage[HOST_ERR_ACT_COUNT];
    HwItems it;
    layout(pe, v, &lo);
    add_items(pe, &lo, &it, storage);
    if (key == HOST_UI_KEY_C && hw_mods_ctrl(mods) &&
        (pe->actions & HOST_ERR_BIT(HOST_ERR_ACT_COPY))) {
        int focus = pe->focus, r = activate(pe, HOST_ERR_ACT_COPY);
        pe->focus = focus;      /* Enter still does what it did before */
        return r;
    }
    switch (key) {
    case HOST_UI_KEY_TAB: case HOST_UI_KEY_RIGHT:
        pe->focus = hw_items_focus_step(&it, pe->focus, 1);
        return HOST_UI_EVENT_HANDLED;
    case HOST_UI_KEY_BACKTAB: case HOST_UI_KEY_LEFT:
        pe->focus = hw_items_focus_step(&it, pe->focus, -1);
        return HOST_UI_EVENT_HANDLED;
    case HOST_UI_KEY_ENTER: case HOST_UI_KEY_SPACE:
        return activate(pe, pe->focus);
    default:
        set_scroll(pe, &lo, &pe->scroll);
        return hw_scroll_key(&pe->scroll, key, line_h(&lo)) ? HOST_UI_EVENT_HANDLED
                                                            : HOST_UI_EVENT_IGNORED;
    }
}

static int page_mouse(void *user, const HwMouse *m, HwView v)
{
    PageError *pe = (PageError *)user;
    Layout lo;
    HwItem storage[HOST_ERR_ACT_COUNT];
    HwItems it;
    layout(pe, v, &lo);
    add_items(pe, &lo, &it, storage);
    set_scroll(pe, &lo, &pe->scroll);
    if (hw_scroll_mouse(&pe->scroll, lo.body, lo.track, m, 3 * line_h(&lo)))
        return HOST_UI_EVENT_HANDLED;
    pe->hover = hw_items_hit(&it, m->x, m->y);
    if (m->type == HW_MOUSE_DOWN && m->button == 0 && pe->hover >= 0)
        return activate(pe, pe->hover);
    return HOST_UI_EVENT_HANDLED;
}

static void page_closed(void *user)
{
    PageError *pe = (PageError *)user;
    say(pe, "[ERROR] page_close by=%s", g_act[pe->result].name);
    if (pe->host.closed) pe->host.closed(pe->host.user);
}

static const HostPageDef g_def = {
    .id = HOST_PAGE_ERROR, .layer = HOST_PAGE_MODAL, .close = page_closed,
    .render = page_render, .key = page_key, .mouse = page_mouse,
};

/* ---- setup --------------------------------------------------------------- */

int page_error_init(PageError *pe, const PageErrorHost *host, HostPages *pages)
{
    memset(pe, 0, sizeof *pe);
    if (host) pe->host = *host;
    pe->pages = pages;
    pe->hover = -1;
    return host_pages_register(pages, &g_def, pe);
}

void page_error_free(PageError *pe)
{
    free(pe->body);
    pe->body = NULL;
}

static void add(PageError *pe, size_t *n, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(pe->body + *n, BODY_MAX - *n, fmt, ap);
    va_end(ap);
    if (k > 0) *n = (size_t)k < BODY_MAX - *n ? *n + (size_t)k : BODY_MAX - 1;
}

int page_error_open(PageError *pe, unsigned actions, const char *note)
{
    const HostError *p = host_error_primary();
    size_t n = 0;
    if (!p) return -1;
    if (!pe->body && !(pe->body = (char *)malloc(BODY_MAX))) return -1;
    add(pe, &n, "%s\n", p->cause);
    if (p->path[0] && !strstr(p->cause, p->path)) add(pe, &n, "%s\n", p->path);
    add(pe, &n, "\n%s\n", host_error_remedy(p->code));
    if (note && *note) add(pe, &n, "\n%s\n", note);
    if (host_error_count() > 1) {
        add(pe, &n, "\n%s\n", host_text("error.also", "Also:"));
        for (int i = 0; i < host_error_count(); i++)
            if (host_error_get(i) != p) add(pe, &n, "- %s\n", host_error_get(i)->cause);
    }
    if (host_error_total() > host_error_count())
        add(pe, &n, "- %d %s\n", host_error_total() - host_error_count(),
            host_text("error.more", "more"));
    while (n && pe->body[n - 1] == '\n') pe->body[--n] = '\0';
    pe->code = p->code;
    pe->actions = actions | HOST_ERR_BIT(HOST_ERR_ACT_CLOSE);
    memset(&pe->scroll, 0, sizeof pe->scroll);
    pe->focus = HOST_ERR_ACT_CLOSE;
    pe->hover = -1;
    pe->result = HOST_ERR_ACT_CLOSE;
    pe->status[0] = '\0';
    pe->status_is_error = 0;
    say(pe, "[ERROR] page_open code=%s errors=%d", host_error_name(p->code),
        host_error_total());
    say(pe, "[ERROR] cause %s", p->cause);
    if (note && *note) say(pe, "[ERROR] note %s", note);
    host_pages_open(pe->pages, HOST_PAGE_ERROR);
    host_pages_invalidate(pe->pages);
    return 0;
}
