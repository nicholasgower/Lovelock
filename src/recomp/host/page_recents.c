/* page_recents.c - see page_recents.h. */
#include "page_recents.h"

#include "file_assoc.h"
#include "host_path.h"
#include "host_text.h"
#include "open_request.h"
#include "recents.h"

#include <stdio.h>
#include <string.h>

static struct {
    HostPages *pages;
    RecentsReveal reveal;
    RecentInfo info[RECENTS_MAX];
    int known;                  /* how many of info[] are filled in */
    unsigned revision;          /* of the list that info[] belongs to */
    int row, area, hover, hover_button;
    FileAssocState assoc;
    HwList list;
    char message[300];
    int is_error;
} g;

static void say(int is_error, const char *text)
{
    snprintf(g.message, sizeof g.message, "%s", text);
    g.is_error = is_error;
    host_pages_invalidate(g.pages);
}

static void sync_list(void)
{
    if (g.revision != recents_revision()) {
        g.revision = recents_revision();
        g.known = 0;
    }
    if (g.row >= recents_count()) g.row = recents_count() - 1;
    if (g.row < 0) g.row = 0;
}

/* ---- layout (logical px) ------------------------------------------------ */

typedef struct Layout {
    HwRect panel, title, list, detail, hint;
    HwRect button[RECENTS_AREAS];
    HwFont font;
    int gap;
} Layout;

static const char *button_name(int area)
{
    switch (area) {
    case RECENTS_OPEN: return host_text("recents.open", "Open");
    case RECENTS_FOLDER: return host_text("recents.folder", "Folder");
    case RECENTS_REMOVE: return host_text("recents.remove", "Remove");
    case RECENTS_CLEAR: return host_text("recents.clear", "Clear");
    case RECENTS_CLOSE: return host_text("recents.close", "Close");
    case RECENTS_ASSOC:
        return g.assoc == FILE_ASSOC_ON ?
            host_text("recents.assoc_on", "Open from desktop: on") :
            host_text("recents.assoc_off", "Open from desktop: off");
    default: return "";
    }
}

static int usable(int area)
{
    if (area == RECENTS_ASSOC) return g.assoc != FILE_ASSOC_UNAVAILABLE;
    return area == RECENTS_CLOSE || area == RECENTS_LIST || recents_count() > 0;
}

static void layout(HwView v, Layout *lo)
{
    int compact = v.w < 380 || v.h < 240;
    int margin = compact ? 4 : 10, pad = compact ? 6 : 8;
    sync_list();
    memset(lo, 0, sizeof *lo);
    lo->font = compact ? HW_FONT_8 : HW_FONT_14;
    lo->gap = compact ? 2 : 3;
    int line = (int)lo->font, bar = line + (compact ? 4 : 6);
    int w = v.w - 2 * margin, h = v.h - 2 * margin;
    if (w > 640) w = 640;
    if (h > 400) h = 400;
    HwRect p = { (v.w - w) / 2, (v.h - h) / 2, w, h };
    HwRect in = hw_rect_inset(p, pad, compact ? 4 : 6);
    HwRect t = { in.x, in.y, in.w, line };
    HwRect hint = { in.x, in.y + in.h - line, in.w, line };
    lo->panel = p;
    lo->title = t;
    lo->hint = hint;
    int by = hint.y - 4 - bar;
    if (g.assoc != FILE_ASSOC_UNAVAILABLE) {
        HwRect b = { in.x, by, hw_text_cols(button_name(RECENTS_ASSOC)) * HW_FONT_W + 16,
                     bar };
        lo->button[RECENTS_ASSOC] = b;
        by -= 4 + bar;
    }
    int extra = in.w;                   /* room around each label */
    for (int i = RECENTS_OPEN; i <= RECENTS_CLOSE; i++)
        extra -= hw_text_cols(button_name(i)) * HW_FONT_W + 4;
    extra /= 5;
    if (extra > 24) extra = 24;
    if (extra < 0) extra = 0;
    for (int i = RECENTS_OPEN, x = in.x; i <= RECENTS_CLOSE; i++) {
        HwRect b = { x, by, hw_text_cols(button_name(i)) * HW_FONT_W + extra, bar };
        lo->button[i] = b;
        x += b.w + 4;
    }
    int top = t.y + line + 4, dh = 4 * (line + lo->gap) + 6;
    HwRect d = { in.x, by - 4 - dh, in.w, dh };
    HwRect l = { in.x, top, in.w, d.y - 4 - top };
    lo->detail = d;
    lo->list = l;
    hw_list_layout(&g.list, l, recents_count(), line + (compact ? 3 : 6));
}

/* ---- what the buttons do ------------------------------------------------ */

static void open_row(const char *path)
{
    RecentInfo now;
    RecentState s = recents_check(path, &now);
    if (g.row < g.known) g.info[g.row] = now;
    /* Loading a file that is only online downloads it, as the player asked. */
    if (s != RECENT_OK && s != RECENT_ONLINE_ONLY) say(1, recents_state_text(s));
    else if (!open_request_submit(path, OPEN_FROM_LIST))
        say(1, recents_state_text(RECENT_UNREADABLE));
}

static void take_off(int all, const char *path)
{
    if ((all ? recents_clear() : recents_remove(path)) != 0)
        say(1, host_text("recents.not_saved", "The list could not be saved."));
    else if (all)
        say(0, host_text("recents.cleared", "The list is empty now.  The files are still "
                                            "there."));
    else
        say(0, host_text("recents.removed", "Taken off the list.  The file was not "
                                            "changed."));
}

static void switch_assoc(void)
{
    char err[300];
    int on = g.assoc != FILE_ASSOC_ON;
    if (file_assoc_set(on, err, sizeof err) != 0) say(1, err);
    else say(0, on ? host_text("recents.assoc_done", "Lovelock now opens .pla files from "
                               "your desktop.  Press again to undo.")
                   : host_text("recents.assoc_undone", "Lovelock no longer opens .pla "
                               "files from your desktop."));
    g.assoc = file_assoc_state();
}

static void activate(int area)
{
    const char *path = recents_path(g.row);
    char err[300] = "";
    if (!usable(area) || (!path && area < RECENTS_CLEAR)) return;
    say(0, "");
    switch (area) {
    case RECENTS_LIST:
    case RECENTS_OPEN: open_row(path); break;
    case RECENTS_FOLDER:
        if (g.reveal && g.reveal(path, err, sizeof err) != 0) say(1, err);
        break;
    case RECENTS_REMOVE: take_off(0, path); break;
    case RECENTS_CLEAR: take_off(1, NULL); break;
    case RECENTS_CLOSE: host_pages_close(g.pages, HOST_PAGE_RECENTS); break;
    case RECENTS_ASSOC: switch_assoc(); break;
    default: break;
    }
}

/* ---- page callbacks ----------------------------------------------------- */

static void page_open(void *user)
{
    (void)user;
    g.row = g.area = g.known = 0;
    g.hover = g.hover_button = -1;
    g.list.scroll.offset = 0;
    g.list.scroll.dragging = 0;
    g.message[0] = '\0';
    g.assoc = file_assoc_state();
}

static int page_key(void *user, HostUiKey key, unsigned mods, HwView view)
{
    Layout lo;
    (void)user; (void)mods;
    layout(view, &lo);
    switch (key) {
    case HOST_UI_KEY_ESCAPE:
    case HOST_UI_KEY_F9:
        return HOST_UI_EVENT_IGNORED;   /* closes the page */
    case HOST_UI_KEY_TAB:
    case HOST_UI_KEY_RIGHT:
    case HOST_UI_KEY_BACKTAB:
    case HOST_UI_KEY_LEFT: {
        int step = key == HOST_UI_KEY_TAB || key == HOST_UI_KEY_RIGHT ? 1
                                                                      : RECENTS_AREAS - 1;
        do g.area = (g.area + step) % RECENTS_AREAS; while (!usable(g.area));
        break;
    }
    case HOST_UI_KEY_DELETE:
        activate(RECENTS_REMOVE);
        break;
    case HOST_UI_KEY_ENTER:
    case HOST_UI_KEY_SPACE:
        activate(g.area);
        break;
    default:
        if (hw_list_key(&g.list, &g.row, key)) {
            g.area = RECENTS_LIST;
            g.message[0] = '\0';
        }
        break;
    }
    return HOST_UI_EVENT_HANDLED;
}

static int page_mouse(void *user, const HwMouse *m, HwView view)
{
    Layout lo;
    (void)user;
    layout(view, &lo);
    if (hw_list_mouse(&g.list, m)) return HOST_UI_EVENT_HANDLED;
    g.hover = hw_list_hit(&g.list, m->x, m->y);
    g.hover_button = -1;
    for (int i = RECENTS_OPEN; i < RECENTS_AREAS; i++)
        if (hw_rect_contains(&lo.button[i], m->x, m->y)) g.hover_button = i;
    if (m->type != HW_MOUSE_DOWN || m->button != 0) return HOST_UI_EVENT_HANDLED;
    if (g.hover_button >= 0) {
        if (usable(g.hover_button)) g.area = g.hover_button;
        activate(g.hover_button);
    } else if (g.hover >= 0) {
        g.area = RECENTS_LIST;
        g.row = g.hover;
        g.message[0] = '\0';
    }
    return HOST_UI_EVENT_HANDLED;
}

static void draw_row(HwCtx *c, const Layout *lo, int i, HwRect r)
{
    const RecentInfo *info = i < g.known ? &g.info[i] : NULL;
    const char *right = !info ? "" : info->state == RECENT_OK
                                         ? info->date : recents_state_text(info->state);
    int sel = i == g.row, y = r.y + (r.h - (int)lo->font) / 2;
    int cols = (r.w - 8) / HW_FONT_W, k = hw_text_cols(right);
    hw_list_draw_row(c, r, (!sel ? 0 : HW_SELECTED |
                               (g.area == RECENTS_LIST ? 0 : HW_INACTIVE)) | (i == g.hover ? HW_HOVERED : 0));
    if (k > cols * 2 / 3) k = cols * 2 / 3;
    hw_text(c, r.x + 4, y, lo->font, host_path_base(recents_path(i)), cols - k - 1,
            hw_color(c, sel ? HW_COL_TEXT_SELECTED : HW_COL_TEXT));
    hw_text(c, r.x + 4 + (cols - k) * HW_FONT_W, y, lo->font, right, k,
            hw_color(c, sel ? HW_COL_TEXT_SELECTED :
                        info && info->state != RECENT_OK ? HW_COL_TEXT_WARN
                                                         : HW_COL_TEXT_MUTED));
}

static void detail_text(char *out, size_t n)
{
    const char *path = recents_path(g.row);
    const RecentInfo *info = g.row < g.known ? &g.info[g.row] : NULL;
    out[0] = '\0';
    if (g.message[0])
        snprintf(out, n, "%s", g.message);
    else if (g.hover_button == RECENTS_ASSOC || g.area == RECENTS_ASSOC)
        snprintf(out, n, "%s", g.assoc == FILE_ASSOC_OTHER ?
                 host_text("recents.assoc_other", "Your desktop starts another copy of "
                           "Lovelock for .pla files.  Turn this on to use this one.") :
                 host_text("recents.assoc_help", "Open a planet by double-clicking its "
                           ".pla file.  Only for your user account."));
    else if (path && info && info->state == RECENT_OK)
        snprintf(out, n, "%s%s%s\n%s", info->planet,
                 info->planet[0] && info->type[0] ? ", " : "", info->type, path);
    else if (path)
        snprintf(out, n, "%s", path);
}

static void page_render(void *user, HwCtx *c)
{
    static char text[HOST_PATH_MAX + 200];
    Layout lo;
    (void)user;
    layout(c->view, &lo);
    hw_panel(c, lo.panel);
    hw_text(c, lo.title.x, lo.title.y, lo.font, host_text("recents.title", "Recent planets"),
            lo.title.w / HW_FONT_W, hw_color(c, HW_COL_TITLE));
    if (!recents_count()) {
        hw_text_box(c, hw_rect_inset(lo.list, 4, 4), lo.font, recents_enabled() ?
                    host_text("recents.none", "Planets that you save or load appear here.") :
                    host_text("recents.off", "This list is turned off in the settings, on "
                                             "the Saves tab."),
                    lo.gap, hw_color(c, HW_COL_TEXT_MUTED));
        if (g.area == RECENTS_LIST)
            hw_focus_ring(c, lo.list, hw_color(c, HW_COL_SELECTION_BORDER));
    }
    hw_clip_push(c, lo.list);
    for (int i = 0; i < recents_count(); i++) {
        HwRect r;
        if (hw_list_row(&g.list, i, &r)) draw_row(c, &lo, i, r);
    }
    hw_clip_pop(c);
    hw_list_draw_scrollbar(c, &g.list);

    detail_text(text, sizeof text);
    hw_frame(c, lo.detail, hw_color(c, HW_COL_PANEL_BORDER));
    HwRect body = hw_rect_inset(lo.detail, 5, 4);
    hw_clip_push(c, body);
    hw_text_box(c, body, lo.font, text, lo.gap,
                hw_color(c, !g.message[0] ? HW_COL_TEXT :
                            g.is_error ? HW_COL_TEXT_ERROR : HW_COL_TEXT_OK));
    hw_clip_pop(c);
    for (int i = RECENTS_OPEN; i < RECENTS_AREAS; i++)
        if (lo.button[i].w)
            hw_button(c, lo.button[i], button_name(i),
                      (g.area == i ? HW_FOCUSED : 0) |
                      (g.hover_button == i ? HW_HOVERED : 0) |
                      (usable(i) ? 0 : HW_DISABLED));
    hw_text(c, lo.hint.x, lo.hint.y, lo.font,
            host_text("recents.hint", "Enter open  Del remove  Tab next  Esc"),
            lo.hint.w / HW_FONT_W, hw_color(c, HW_COL_TEXT_MUTED));
}

static const HostPageDef g_page = {
    .id = HOST_PAGE_RECENTS, .layer = HOST_PAGE_MODAL, .open = page_open,
    .render = page_render, .key = page_key, .mouse = page_mouse,
};

/* ---- public ------------------------------------------------------------- */

int recents_page_init(HostPages *pages, RecentsReveal reveal)
{
    memset(&g, 0, sizeof g);
    if (!pages || host_pages_register(pages, &g_page, NULL) != 0) return -1;
    g.pages = pages;
    g.reveal = reveal;
    g.hover = g.hover_button = -1;
    return 0;
}

void recents_page_poll(void)
{
    if (!g.pages || !host_pages_is_open(g.pages, HOST_PAGE_RECENTS)) return;
    sync_list();
    if (g.known >= recents_count()) return;
    (void)recents_check(recents_path(g.known), &g.info[g.known]);
    g.known++;
    host_pages_invalidate(g.pages);
}

int recents_page_selected(void) { return g.row; }
const char *recents_page_message(void) { return g.message; }

static int to_client(HwRect r, HwRect *out)
{
    int k = host_pages_view(g.pages).scale;
    HwRect c = { r.x * k, r.y * k, r.w * k, r.h * k };
    *out = c;
    return r.w > 0 && r.h > 0;
}

int recents_page_row_rect(int row, HwRect *out)
{
    Layout lo;
    HwRect r;
    layout(host_pages_view(g.pages), &lo);
    return row >= 0 && row < recents_count() && hw_list_row(&g.list, row, &r) &&
           to_client(hw_rect_intersect(r, lo.list), out);
}

int recents_page_button_rect(int area, HwRect *out)
{
    Layout lo;
    if (area < RECENTS_OPEN || area >= RECENTS_AREAS) return 0;
    layout(host_pages_view(g.pages), &lo);
    return to_client(lo.button[area], out);
}
