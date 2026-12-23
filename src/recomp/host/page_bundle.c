/* page_bundle.c - see page_bundle.h. */
#include "page_bundle.h"

#include "host_text.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#define COPY_PER_POLL 4         /* files; each one is flushed to the disk */
#define FIRST_BUTTON  BUNDLE_OPTION

typedef enum Want { WANT_NOTHING = 0, WANT_EXPORT, WANT_OPEN } Want;

static struct {
    HostPages *pages;
    BundleHost host;
    SaveBundle *b;              /* what is listed */
    uint8_t state[SAVE_BUNDLE_MAX];     /* SaveBundleState, while importing */
    int importing;
    int backups;                /* export them too */
    SaveBundleTaken taken;
    Want want;
    int copying, next;          /* the item copied next */
    SaveBundleResult result;
    int area, hover, row;
    HwList list;
    char message[720];
    int is_error;
} g;

static int count(void) { return g.b ? g.b->count : 0; }

static int chosen(void)
{
    int n = 0;
    for (int i = 0; i < count(); i++) n += !g.b->item[i].skip;
    return n;
}

static int conflicts(void)
{
    int n = 0;
    for (int i = 0; i < count(); i++)
        n += !g.b->item[i].skip && g.state[i] == SAVE_BUNDLE_TAKEN;
    return n;
}

static void say(int is_error, const char *text)
{
    snprintf(g.message, sizeof g.message, "%s", text);
    g.is_error = is_error;
    if (text[0] && g.host.log) {
        char line[sizeof g.message + 32];
        snprintf(line, sizeof line, "[UI] bundle%s: %s", is_error ? " error" : "", text);
        g.host.log(g.host.user, line);
    }
    host_pages_invalidate(g.pages);
}

/* ---- contents ------------------------------------------------------------ */

static void clear(void)
{
    save_bundle_free(g.b);
    g.b = NULL;
    g.importing = g.copying = 0;
    g.row = 0;
    g.list.scroll.offset = 0;
    g.list.scroll.dragging = 0;
}

/* The planets of the save folder. */
static void show_planets(void)
{
    char err[400], text[500];
    clear();
    g.b = save_bundle_new();
    int bad = g.b ? save_bundle_add_folder(g.b, SAVE_BUNDLE_PLANET, err, sizeof err) : 0;
    if (!bad) return;
    snprintf(text, sizeof text, host_text("bundle.left_out",
             "Files that cannot be exported: %d.  %s"), bad, err);
    say(1, text);
}

static void export_now(void)
{
    char name[64], path[HOST_PATH_MAX], err[400] = "", text[600];
    int planets = count(), bad = 0;
    time_t now = time(NULL);
    struct tm *t = localtime(&now);
    if (!t || !strftime(name, sizeof name, "Lovelock planets %Y-%m-%d" SAVE_BUNDLE_EXT, t))
        snprintf(name, sizeof name, "Lovelock planets" SAVE_BUNDLE_EXT);
    int r = g.host.choose ? g.host.choose(g.host.user, name, path, sizeof path,
                                          err, sizeof err) : -1;
    if (r < 0) say(1, err);
    if (r <= 0) return;
    if (g.backups) bad = save_bundle_add_folder(g.b, SAVE_BUNDLE_BACKUP, err, sizeof err);
    int n = chosen();
    /* The file window has asked before it returned the name of an existing file. */
    if (!save_bundle_write(g.b, path, g.host.game_dir, 1, err, sizeof err)) {
        snprintf(text, sizeof text, host_text("bundle.not_exported", "Not exported: %s"),
                 err);
        say(1, text);
    } else if (bad) {
        snprintf(text, sizeof text, host_text("bundle.exported_part",
                 "Files exported: %d.  Backups left out: %d.  %s"), n, bad, err);
        say(1, text);
    } else {
        snprintf(text, sizeof text, host_text("bundle.exported",
                 "Files exported: %d, to %s"), n, host_path_base(path));
        say(0, text);
    }
    while (g.b->count > planets) save_bundle_drop_last(g.b);
}

static void open_now(void)
{
    char path[HOST_PATH_MAX], err[600] = "", text[700];
    int r = g.host.choose ? g.host.choose(g.host.user, NULL, path, sizeof path,
                                          err, sizeof err) : -1;
    if (r < 0) say(1, err);
    if (r <= 0) return;
    SaveBundle *b = save_bundle_read(path, err, sizeof err);
    if (!b) {
        snprintf(text, sizeof text, host_text("bundle.refused", "Nothing was imported.  %s"),
                 err);
        say(1, text);
        return;
    }
    clear();
    g.b = b;
    g.importing = 1;
    g.taken = SAVE_BUNDLE_KEEP_BOTH;
    g.area = BUNDLE_GO;
    for (int i = 0; i < b->count; i++) {
        g.state[i] = (uint8_t)save_bundle_state(&b->item[i]);
        b->item[i].skip = g.state[i] == SAVE_BUNDLE_SAME;
    }
    host_pages_question(g.pages);
    say(0, "");
}

static void copy_some(void)
{
    for (int k = 0; k < COPY_PER_POLL && g.next < count(); k++)
        save_bundle_import(&g.b->item[g.next++], g.taken, g.host.game_dir, &g.result);
    if (g.next < count()) {
        host_pages_invalidate(g.pages);
        return;
    }
    char text[600];
    save_bundle_result_text(&g.result, text, sizeof text);
    int bad = g.result.failed != 0;
    show_planets();
    g.area = BUNDLE_CLOSE;
    say(bad, text);
}

/* ---- texts --------------------------------------------------------------- */

static const char *button_name(int area)
{
    static char s[80];
    switch (area) {
    case BUNDLE_OPTION:
        if (!g.importing)
            return g.backups ? host_text("bundle.backups_on", "Backups: yes")
                             : host_text("bundle.backups_off", "Backups: no");
        return g.taken == SAVE_BUNDLE_REPLACE ?
                   host_text("bundle.replace", "Name taken: replace") :
               g.taken == SAVE_BUNDLE_LEAVE ?
                   host_text("bundle.leave", "Name taken: skip") :
                   host_text("bundle.keep", "Name taken: keep both");
    case BUNDLE_ALL:
        return chosen() == count() ? host_text("bundle.none", "None")
                                   : host_text("bundle.all", "All");
    case BUNDLE_GO:
        if (!g.importing) return host_text("bundle.export", "Export...");
        snprintf(s, sizeof s, host_text("bundle.import", "Import %d"), chosen());
        return s;
    case BUNDLE_OTHER:
        return g.importing ? host_text("bundle.cancel", "Cancel")
                           : host_text("bundle.open", "Import...");
    default:
        return host_text("bundle.close", "Close");
    }
}

static int enabled(int area)
{
    if (g.copying || g.want) return 0;
    switch (area) {
    case BUNDLE_OPTION: return !g.importing || conflicts() > 0;
    case BUNDLE_ALL: return count() > 0;
    case BUNDLE_GO: return chosen() > 0 || (!g.importing && g.backups);
    default: return 1;
    }
}

static const char *state_text(int row)
{
    if (g.b->item[row].skip && g.state[row] != SAVE_BUNDLE_SAME)
        return host_text("bundle.s_skip", "not chosen");
    switch (g.state[row]) {
    case SAVE_BUNDLE_NEW: return host_text("bundle.s_new", "new");
    case SAVE_BUNDLE_SAME: return host_text("bundle.s_same", "already there");
    default: break;
    }
    if (g.taken == SAVE_BUNDLE_LEAVE) return host_text("bundle.s_leave", "taken: skipped");
    if (g.taken == SAVE_BUNDLE_REPLACE && g.b->item[row].kind == SAVE_BUNDLE_PLANET)
        return host_text("bundle.s_replace", "taken: replaced");
    return host_text("bundle.s_keep", "taken: renamed");
}

static const char *about(void)
{
    if (g.copying) return host_text("bundle.copying", "Copying...");
    if (g.importing && g.taken == SAVE_BUNDLE_REPLACE && conflicts())
        return host_text("bundle.about_replace", "Replaced planets go to the backups "
                         "first.");
    if (g.importing)
        return host_text("bundle.about_import", "Nothing has been copied yet.  Choose "
                         "what to import.");
    if (!count())
        return host_text("bundle.about_empty", "There are no planets in the save folder. "
                         " Import copies planets from a bundle.");
    return host_text("bundle.about", "Export puts the marked planets into one file for "
                     "another computer, as they were last saved.  Import copies planets "
                     "from such a file.");
}

/* ---- layout (logical px) ------------------------------------------------- */

typedef struct Layout {
    HwRect panel, title, list, text, hint;
    HwRect button[BUNDLE_AREAS];
    HwFont font;
    int gap, compact;
} Layout;

static void layout(HwView v, Layout *lo)
{
    int compact = v.w < 380 || v.h < 240;
    int margin = compact ? 4 : 10, pad = compact ? 6 : 8;
    memset(lo, 0, sizeof *lo);
    lo->font = compact ? HW_FONT_8 : HW_FONT_14;
    lo->gap = compact ? 1 : 2;
    lo->compact = compact;
    int line = (int)lo->font, bar = line + (compact ? 4 : 6);
    int w = v.w - 2 * margin, h = v.h - 2 * margin;
    if (w > 640) w = 640;
    if (h > 460) h = 460;
    HwRect p = { (v.w - w) / 2, (v.h - h) / 2, w, h };
    HwRect in = hw_rect_inset(p, pad, compact ? 4 : 6);
    HwRect title = { in.x, in.y, in.w, line };
    HwRect hint = { in.x, in.y + in.h - line, in.w, line };
    lo->panel = p;
    lo->title = title;
    lo->hint = hint;

    /* Buttons from the bottom up, in as many rows as they need. */
    int rows = 1, x = in.x;
    for (int pass = 0; pass < 2; pass++) {
        int row = 0;
        x = in.x;
        for (int i = FIRST_BUTTON; i < BUNDLE_AREAS; i++) {
            int bw = hw_text_cols(button_name(i)) * HW_FONT_W + (compact ? 6 : 14);
            if (x > in.x && x + bw > in.x + in.w) { row++; x = in.x; }
            HwRect b = { x, hint.y - 4 - (rows - row) * (bar + 3), bw, bar };
            lo->button[i] = b;
            x += bw + 4;
        }
        rows = row + 1;
    }
    int text_h = (compact ? 5 : 3) * (line + lo->gap);
    int by = hint.y - 4 - rows * (bar + 3), top = title.y + line + 4;
    HwRect text = { in.x, by - 3 - text_h, in.w, text_h };
    HwRect list = { in.x, top, in.w, text.y - 4 - top };
    lo->text = text;
    lo->list = list;
    hw_list_layout(&g.list, list, count(), line + (compact ? 2 : 4));
}

/* ---- input --------------------------------------------------------------- */

static void page_open(void *user)
{
    (void)user;
    g.want = WANT_NOTHING;
    g.area = BUNDLE_LIST;
    g.hover = -1;
    say(0, "");
    show_planets();
    if (g.host.log) g.host.log(g.host.user, "[UI] bundle_open");
}

static void page_close(void *user)
{
    (void)user;
    /* Finish what was started: half an import would be hard to understand. */
    while (g.copying && g.next < count())
        save_bundle_import(&g.b->item[g.next++], g.taken, g.host.game_dir, &g.result);
    g.want = WANT_NOTHING;
    clear();
    if (g.host.log) g.host.log(g.host.user, "[UI] bundle_close");
}

static void toggle(int row)
{
    if (row < 0 || row >= count() || !enabled(BUNDLE_ALL)) return;
    g.row = row;
    g.b->item[row].skip = !g.b->item[row].skip;
}

static int activate(int area)
{
    if (area != BUNDLE_LIST && !enabled(area)) return HOST_UI_EVENT_HANDLED;
    switch (area) {
    case BUNDLE_LIST:
        toggle(g.row);
        break;
    case BUNDLE_OPTION:
        if (g.importing) g.taken = (SaveBundleTaken)((g.taken + 1) % SAVE_BUNDLE_CHOICES);
        else g.backups = !g.backups;
        break;
    case BUNDLE_ALL: {
        int none = chosen() == count();
        for (int i = 0; i < count(); i++) g.b->item[i].skip = none;
        break;
    }
    case BUNDLE_GO:
        say(0, "");
        if (g.importing) {
            g.copying = 1;
            g.next = 0;
            memset(&g.result, 0, sizeof g.result);
        } else {
            g.want = WANT_EXPORT;
        }
        break;
    case BUNDLE_OTHER:
        say(0, "");
        if (g.importing) show_planets();
        else g.want = WANT_OPEN;
        break;
    default:
        return host_pages_close(g.pages, HOST_PAGE_BUNDLE);
    }
    return HOST_UI_EVENT_HANDLED;
}

static int page_key(void *user, HostUiKey key, unsigned mods, HwView view)
{
    Layout lo;
    (void)user;
    (void)mods;
    layout(view, &lo);
    switch (key) {
    case HOST_UI_KEY_ESCAPE:
        if (!g.importing || g.copying) return HOST_UI_EVENT_IGNORED;    /* closes */
        return activate(BUNDLE_OTHER);
    case HOST_UI_KEY_F9:
        return HOST_UI_EVENT_IGNORED;
    case HOST_UI_KEY_TAB:
    case HOST_UI_KEY_BACKTAB:
    case HOST_UI_KEY_LEFT:
    case HOST_UI_KEY_RIGHT: {
        int step = key == HOST_UI_KEY_TAB || key == HOST_UI_KEY_RIGHT ?
                       1 : BUNDLE_AREAS - 1;
        do g.area = (g.area + step) % BUNDLE_AREAS;
        while (g.area != BUNDLE_LIST && !enabled(g.area) && !g.copying);
        break;
    }
    case HOST_UI_KEY_ENTER:
    case HOST_UI_KEY_SPACE:
        return activate(g.area);
    default:
        if (hw_list_key(&g.list, &g.row, key)) g.area = BUNDLE_LIST;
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
    g.hover = -1;
    for (int i = FIRST_BUTTON; i < BUNDLE_AREAS; i++)
        if (hw_rect_contains(&lo.button[i], m->x, m->y)) g.hover = i;
    if (m->type != HW_MOUSE_DOWN || m->button != 0) return HOST_UI_EVENT_HANDLED;
    if (g.hover >= 0) {
        if (enabled(g.hover)) g.area = g.hover;
        return activate(g.hover);
    }
    int row = hw_list_hit(&g.list, m->x, m->y);
    if (row >= 0) {
        g.area = BUNDLE_LIST;
        toggle(row);
    }
    return HOST_UI_EVENT_HANDLED;
}

/* ---- rendering ----------------------------------------------------------- */

static void draw_row(HwCtx *c, const Layout *lo, int row, HwRect r)
{
    const SaveBundleItem *it = &g.b->item[row];
    int sel = row == g.row, y = r.y + (r.h - (int)lo->font) / 2;
    int cols = (r.w - 4) / HW_FONT_W, off = it->skip;
    const char *right = g.importing ? state_text(row) : it->planet;
    int rc = hw_text_cols(right);
    if (rc > cols / 2) rc = cols / 2;
    HwColor text = off ? (sel ? HW_COL_TEXT_SELECTED_DISABLED : HW_COL_TEXT_DISABLED)
                       : (sel ? HW_COL_TEXT_SELECTED : HW_COL_TEXT);
    HwColor side = sel ? text : off ? HW_COL_TEXT_DISABLED :
                   g.importing && g.state[row] == SAVE_BUNDLE_TAKEN ? HW_COL_TEXT_WARN :
                   HW_COL_TEXT_MUTED;
    hw_list_draw_row(c, r, !sel ? 0 : HW_SELECTED |
                           (g.area == BUNDLE_LIST ? 0 : HW_INACTIVE));
    hw_text(c, r.x + 2, y, lo->font, off ? "[ ]" : "[x]", 3, hw_color(c, text));
    int x = 4;
    if (it->kind == SAVE_BUNDLE_BACKUP)
        x += 1 + hw_text(c, r.x + 2 + x * HW_FONT_W, y, lo->font,
                         host_text("bundle.backup", "Backup"), 12,
                         hw_color(c, HW_COL_TEXT_MUTED));
    hw_text(c, r.x + 2 + x * HW_FONT_W, y, lo->font, it->name, cols - x - rc - 1,
            hw_color(c, text));
    hw_text(c, r.x + 2 + (cols - rc) * HW_FONT_W, y, lo->font, right, rc,
            hw_color(c, side));
}

static void page_render(void *user, HwCtx *c)
{
    Layout lo;
    (void)user;
    layout(c->view, &lo);
    if (g.row >= count()) g.row = count() ? count() - 1 : 0;
    hw_panel(c, lo.panel);
    hw_text(c, lo.title.x, lo.title.y, lo.font, g.importing ?
            host_text("bundle.title_import", "Import planets") :
            host_text("bundle.title", "Import and export"),
            lo.title.w / HW_FONT_W, hw_color(c, HW_COL_TITLE));
    hw_clip_push(c, lo.list);
    for (int i = 0; i < count(); i++) {
        HwRect r;
        if (hw_list_row(&g.list, i, &r)) draw_row(c, &lo, i, r);
    }
    hw_clip_pop(c);
    hw_list_draw_scrollbar(c, &g.list);
    if (!count() && g.area == BUNDLE_LIST)
        hw_focus_ring(c, lo.list, hw_color(c, HW_COL_SELECTION_BORDER));
    hw_clip_push(c, lo.text);
    hw_text_box(c, lo.text, lo.font, g.message[0] ? g.message : about(), lo.gap,
                hw_color(c, !g.message[0] ? HW_COL_TEXT : g.is_error ? HW_COL_TEXT_ERROR
                                                                     : HW_COL_TEXT_OK));
    hw_clip_pop(c);
    for (int i = FIRST_BUTTON; i < BUNDLE_AREAS; i++)
        hw_button(c, lo.button[i], button_name(i),
                  (g.area == i ? HW_FOCUSED : 0) | (g.hover == i ? HW_HOVERED : 0) |
                  (enabled(i) ? 0 : HW_DISABLED));
    hw_text(c, lo.hint.x, lo.hint.y, lo.font,
            lo.compact ?
            host_text("bundle.hint.short", "Enter: mark   Tab: next   Esc: back") :
            host_text("bundle.hint", "Enter: mark or choose   Tab: next   Esc: back"),
            lo.hint.w / HW_FONT_W, hw_color(c, HW_COL_TEXT_MUTED));
}

static const HostPageDef g_page = {
    .id = HOST_PAGE_BUNDLE, .layer = HOST_PAGE_MODAL, .open = page_open,
    .close = page_close, .render = page_render, .key = page_key, .mouse = page_mouse,
};

/* ---- public -------------------------------------------------------------- */

int bundle_page_init(HostPages *pages, const BundleHost *host)
{
    save_bundle_free(g.b);
    memset(&g, 0, sizeof g);
    if (!pages || host_pages_register(pages, &g_page, NULL) != 0) return -1;
    g.pages = pages;
    g.host = *host;
    g.hover = -1;
    return 0;
}

void bundle_page_poll(void)
{
    if (!g.pages || !host_pages_is_open(g.pages, HOST_PAGE_BUNDLE)) return;
    Want want = g.want;
    if (want == WANT_EXPORT) export_now();
    if (want == WANT_OPEN) open_now();
    if (want) {
        g.want = WANT_NOTHING;
        host_pages_invalidate(g.pages);
    }
    if (g.copying) copy_some();
}

int bundle_page_importing(void) { return g.importing; }
const SaveBundle *bundle_page_items(void) { return g.b; }
const char *bundle_page_message(void) { return g.message; }

static int to_client(HwRect r, HwRect *out)
{
    int k = host_pages_view(g.pages).scale;
    HwRect c = { r.x * k, r.y * k, r.w * k, r.h * k };
    *out = c;
    return r.w > 0 && r.h > 0;
}

int bundle_page_row_rect(int row, HwRect *out)
{
    Layout lo;
    HwRect r;
    layout(host_pages_view(g.pages), &lo);
    return row >= 0 && row < count() && hw_list_row(&g.list, row, &r) &&
           to_client(hw_rect_intersect(r, lo.list), out);
}

int bundle_page_button_rect(int area, HwRect *out)
{
    Layout lo;
    if (area < FIRST_BUTTON || area >= BUNDLE_AREAS) return 0;
    layout(host_pages_view(g.pages), &lo);
    return to_client(lo.button[area], out);
}
