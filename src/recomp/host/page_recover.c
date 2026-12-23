/* page_recover.c - see page_recover.h. */
#include "page_recover.h"

#include "host_text.h"
#include "save_catalog.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

static const char *hint_text(void)
{
    return host_text("recover.hint", "Recover loads the marked copy and changes no file.  "
                     "Use Save Planet As to keep it.  You can also find the copies later "
                     "under Saved planets in the Lovelock menu.");
}

typedef struct Layout {
    HwRect panel, title, body, hint;
    HwRect button[RECOVER_AREAS];
    HwFont font;
    int cols;
} Layout;

static const char *label(int a)
{
    return a == RECOVER_LOAD ? host_text("recover.load", "Recover")
                             : host_text("recover.later", "Not now");
}

static void body_text(const PageRecover *p, char *out, size_t n)
{
    const SaveRecover *r = p->found;
    char file[200];
    size_t k;
    save_file_label(r->saved, file, sizeof file);
    snprintf(out, n, "%s\n", r->here
             ? host_text("recover.here", "SimEarth stopped because of an error.")
             : host_text("recover.before", "Lovelock did not close normally last time."));
    k = strlen(out);
    if (r->saved_bad)
        snprintf(out + k, n - k, host_text("recover.save_bad",
                 "Your last save, %s, is missing or damaged.  These copies of your "
                 "planet can be loaded:"), file);
    else
        snprintf(out + k, n - k, "%s", host_text("recover.newer",
                 "These copies of your planet were made after your last save:"));
}

/* ---- layout ------------------------------------------------------------- */

static void layout(PageRecover *p, HwView v, Layout *lo)
{
    char text[600];
    memset(lo, 0, sizeof *lo);
    int roomy = v.w >= 560 && v.h >= 300, m = roomy ? 16 : 0;
    lo->font = roomy ? HW_FONT_14 : HW_FONT_8;
    int lh = (int)lo->font + 2, pw = v.w - 2 * m;
    if (pw > 640) pw = 640;
    int pad_x = roomy ? 14 : 5, pad_y = roomy ? 10 : 4, gap = roomy ? 8 : 4;
    int px = (v.w - pw) / 2, ix = px + pad_x, iw = pw - 2 * pad_x;
    int bh = lh + (roomy ? 6 : 4), row = 2 * lh + 4;
    lo->cols = iw / HW_FONT_W;

    body_text(p, text, sizeof text);
    int body_h = hw_text_wrap_count(text, lo->cols) * lh;
    int hint_h = hw_text_wrap_count(hint_text(), lo->cols) * lh;
    int frame = 2 * pad_y + lh + body_h + hint_h + bh + 4 * gap;
    int rows = p->found->list.n, room = v.h - 2 * m - frame;
    if (room < (rows > 1 ? 2 : 1) * row) {      /* the copies matter more */
        frame -= hint_h + gap;
        room += hint_h + gap;
        hint_h = 0;
    }
    int list_h = rows * row < room ? rows * row : room / row * row;
    if (list_h < row) list_h = room > 0 ? room : 0;
    int ph = frame + list_h, y = (v.h - ph) / 2;
    if (y < 0) y = 0;

    lo->panel = (HwRect){ px, y, pw, ph };
    y += pad_y;
    lo->title = (HwRect){ ix, y, iw, lh };
    y += lh + gap;
    lo->body = (HwRect){ ix, y, iw, body_h };
    y += body_h + gap;
    hw_list_layout(&p->list, (HwRect){ ix, y, iw, list_h }, rows, row);
    if (v.w != p->view.w || v.h != p->view.h) {
        p->view = v;
        hw_list_show(&p->list, p->selected);
    }
    y += list_h + gap;
    lo->hint = (HwRect){ ix, y, iw, hint_h };
    if (hint_h) y += hint_h + gap;
    for (int a = 0, x = ix; a < RECOVER_AREAS; a++) {
        int w = (hw_text_cols(label(a)) + 3) * HW_FONT_W;
        lo->button[a] = (HwRect){ x, y, w, bh };
        x += w + 6;
    }
}

int page_recover_button_rect(PageRecover *p, HwView v, RecoverArea a, HwRect *out)
{
    Layout lo;
    layout(p, v, &lo);
    *out = lo.button[a];
    return 1;
}

int page_recover_row_rect(PageRecover *p, HwView v, int row, HwRect *out)
{
    Layout lo;
    layout(p, v, &lo);
    return hw_list_row(&p->list, row, out);
}

/* ---- drawing ------------------------------------------------------------ */

static void draw_row(PageRecover *p, HwCtx *c, const Layout *lo, int i, HwRect r)
{
    const SaveArchiveItem *it = &p->found->list.items[i];
    char a[200], b[200], clock[80], made[40] = "?", name[200];
    time_t t = (time_t)it->time_utc;
    struct tm *lt = localtime(&t);
    int lh = (int)lo->font + 2, sel = i == p->selected, cols = (r.w - 8) / HW_FONT_W;
    if (lt) (void)strftime(made, sizeof made, "%Y-%m-%d %H:%M", lt);
    save_meta_clock(&it->meta, clock, sizeof clock);
    snprintf(a, sizeof a, "%s, %s", it->planet[0] ? it->planet
             : host_text("saves.unnamed", "planet"), clock);
    if (it->kind == SAVE_ARCHIVE_AUTOSAVE)
        snprintf(b, sizeof b, host_text("recover.row_autosave", "Autosave from %s"), made);
    else {
        if (it->origin[0]) save_file_label(it->origin, name, sizeof name);
        else snprintf(name, sizeof name, "%s.pla", it->group);
        const char *form = host_text("recover.row_backup", "%s, backup %s");
        snprintf(b, sizeof b, form, "", made);
        int room = cols - hw_text_cols(b);          /* the date matters more */
        if (hw_text_cols(name) > room && room > 3) {
            const char *end = name;
            for (int k = 3; k < room; k++) (void)hw_utf8_next(&end);
            snprintf(name + (end - name), sizeof name - (size_t)(end - name), "...");
        }
        snprintf(b, sizeof b, form, name, made);
    }
    hw_list_draw_row(c, r, !sel ? 0 : HW_SELECTED |
                     (p->focus == RECOVER_LIST ? 0 : HW_INACTIVE));
    hw_text(c, r.x + 4, r.y + 2, lo->font, a, cols,
            hw_color(c, sel ? HW_COL_TEXT_SELECTED : HW_COL_TEXT));
    hw_text(c, r.x + 4, r.y + 2 + lh, lo->font, b, cols,
            hw_color(c, sel ? HW_COL_TEXT_SELECTED : HW_COL_TEXT_MUTED));
}

static void page_render(void *user, HwCtx *c)
{
    PageRecover *p = (PageRecover *)user;
    Layout lo;
    HwRect r;
    char text[600];
    layout(p, c->view, &lo);
    hw_panel(c, lo.panel);
    hw_text(c, lo.title.x, lo.title.y, lo.font,
            host_text("recover.title", "Recover your planet?"), lo.cols,
            hw_color(c, HW_COL_TITLE));
    body_text(p, text, sizeof text);
    hw_text_box(c, lo.body, lo.font, text, 2, hw_color(c, HW_COL_TEXT));
    hw_clip_push(c, p->list.rect);
    for (int i = 0; i < p->found->list.n; i++)
        if (hw_list_row(&p->list, i, &r)) draw_row(p, c, &lo, i, r);
    hw_clip_pop(c);
    hw_list_draw_scrollbar(c, &p->list);
    if (lo.hint.h)
        hw_text_box(c, lo.hint, lo.font, hint_text(), 2,
                    hw_color(c, HW_COL_TEXT_MUTED));
    for (int a = 0; a < RECOVER_AREAS; a++)
        hw_button(c, lo.button[a], label(a), (p->focus == a ? HW_FOCUSED : 0) |
                                             (p->hover == a ? HW_HOVERED : 0));
}

/* ---- input -------------------------------------------------------------- */

static int choose(PageRecover *p, int a)
{
    char line[400];
    p->choice = a;
    snprintf(line, sizeof line, "[RECOVER] chose %s '%s'",
             a == RECOVER_LOAD ? "recover" : "later",
             a == RECOVER_LOAD ? p->found->list.items[p->selected].name : "");
    if (p->log) p->log(NULL, line);
    return host_pages_close(p->pages, HOST_PAGE_RECOVER);
}

static int page_key(void *user, HostUiKey key, unsigned mods, HwView v)
{
    PageRecover *p = (PageRecover *)user;
    Layout lo;
    (void)mods;
    layout(p, v, &lo);
    switch (key) {
    case HOST_UI_KEY_TAB: case HOST_UI_KEY_BACKTAB:
        p->focus = (p->focus + (key == HOST_UI_KEY_TAB ? 1 : RECOVER_AREAS)) %
                   (RECOVER_AREAS + 1);
        return HOST_UI_EVENT_HANDLED;
    case HOST_UI_KEY_LEFT: case HOST_UI_KEY_RIGHT:
        p->focus = p->focus == RECOVER_LOAD ? RECOVER_LATER : RECOVER_LOAD;
        return HOST_UI_EVENT_HANDLED;
    case HOST_UI_KEY_SPACE:
        if (p->focus == RECOVER_LIST) return HOST_UI_EVENT_HANDLED;     /* takes an Enter */
        /* fall through */
    case HOST_UI_KEY_ENTER:
        return choose(p, p->focus == RECOVER_LATER ? RECOVER_LATER : RECOVER_LOAD);
    case HOST_UI_KEY_ESCAPE:
        return choose(p, RECOVER_LATER);
    default:
        if (!hw_list_key(&p->list, &p->selected, key)) return HOST_UI_EVENT_IGNORED;
        hw_list_show(&p->list, p->selected);
        p->focus = RECOVER_LIST;
        return HOST_UI_EVENT_HANDLED;
    }
}

static int page_mouse(void *user, const HwMouse *m, HwView v)
{
    PageRecover *p = (PageRecover *)user;
    Layout lo;
    layout(p, v, &lo);
    if (hw_list_mouse(&p->list, m)) return HOST_UI_EVENT_HANDLED;
    p->hover = -1;
    for (int a = 0; a < RECOVER_AREAS; a++)
        if (hw_rect_contains(&lo.button[a], m->x, m->y)) p->hover = a;
    if (m->type == HW_MOUSE_DOWN && m->button == 0) {
        int row = hw_list_hit(&p->list, m->x, m->y);
        if (p->hover >= 0) return choose(p, p->hover);
        if (row >= 0) {
            p->selected = row;
            p->focus = RECOVER_LIST;
        }
    }
    return HOST_UI_EVENT_HANDLED;
}

static const HostPageDef g_def = {
    .id = HOST_PAGE_RECOVER, .layer = HOST_PAGE_MODAL,
    .render = page_render, .key = page_key, .mouse = page_mouse,
};

int page_recover_open(PageRecover *p, const SaveRecover *found, HostPages *pages,
                      void (*log)(void *user, const char *line))
{
    char line[80];
    memset(p, 0, sizeof *p);
    p->found = found;
    p->pages = pages;
    p->log = log;
    p->hover = p->choice = -1;
    p->focus = RECOVER_LIST;
    if (found->list.n < 1 || host_pages_register(pages, &g_def, p) != 0) return -1;
    snprintf(line, sizeof line, "[RECOVER] page_open copies=%d", found->list.n);
    if (log) log(NULL, line);
    host_pages_open(pages, HOST_PAGE_RECOVER);
    return 0;
}
