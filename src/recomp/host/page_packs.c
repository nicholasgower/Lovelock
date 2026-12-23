/* page_packs.c - see page_packs.h. */
#include "page_packs.h"

#include "host_text.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static struct {
    HostUi *ui;
    HostPages *pages;
    int row, area, hover, hover_button;
    HwList list;
    HwScroll scroll;
    char detail[4096];
    char message[300];
    int is_error;
} g;

static void say(int is_error, const char *text)
{
    snprintf(g.message, sizeof g.message, "%s", text);
    g.is_error = is_error;
    host_pages_invalidate(g.pages);
}

/* ---- texts -------------------------------------------------------------- */

static void add(const char *fmt, ...)
{
    size_t n = strlen(g.detail);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g.detail + n, sizeof g.detail - n, fmt, ap);
    va_end(ap);
}

static const char *state_text(const Pack *p)
{
    if (p->state == PACK_INCOMPATIBLE) return host_text("packs.state.newer", "Too new");
    if (p->state != PACK_OK) return host_text("packs.state.bad", "Cannot be used");
    if (p->on) return host_text("packs.state.on", "On");
    return p->changed ? host_text("packs.state.changed", "Off, changed")
                      : host_text("packs.state.off", "Off");
}

/* Everything the pack would bring, so that the player can judge it first. */
static void build_detail(void)
{
    const Pack *p = packs_get(g.row);
    char buf[80];
    g.detail[0] = '\0';
    if (!p) {
        add(host_text("packs.none", "There are no extension packs.  To add one, put its "
                      "folder into\n%.1000s\nand open this page again."), packs_folder());
        return;
    }
    if (p->state != PACK_OK) {
        add(host_text("packs.bad", "%s\n\nFolder: %s"), p->why, p->id);
        return;
    }
    if (p->changed)
        add("%s\n\n", host_text("packs.changed", "The files of this pack have changed "
                                "since you turned it on, so it is off."));
    add(host_text("packs.by", "Version %s by %s"), p->version, p->author);
    if (p->about[0]) add("\n%s", p->about);
    if (p->topics) {
        add("\n\n%s", host_text("packs.topics", "Topics in the Reference:"));
        for (int i = 0; i < p->topics; i++) add("\n- %s", p->topic[i].title);
    }
    if (p->shortcuts) {
        add("\n\n");
        add(host_text("packs.profile", "Shortcuts, as the profile '%s':"), p->profile);
        for (int i = 0; i < p->shortcuts; i++)
            add("\n- %s: %s", host_action_label(host_action_find(p->shortcut[i].id)),
                p->shortcut[i].keys);
    }
    for (int i = 0, first = 1, id; (id = packs_picture_setting(i)) >= 0; i++) {
        if (p->picture[i] < 0) continue;
        if (first) add("\n\n%s", host_text("packs.picture", "Picture settings:"));
        first = 0;
        add("\n- %s: %s", host_setting(id)->label,
            host_setting_format(host_setting(id), p->picture[i], NULL, buf, sizeof buf));
    }
    add("\n\n");
    add(host_text("packs.folder", "Folder: %s"), p->id);
}

static const char *button_name(int area, int compact)
{
    const Pack *p = packs_get(g.row);
    switch (area) {
    case PACKS_SWITCH: return p && p->on ? host_text("packs.turn_off", "Turn off")
                                         : host_text("packs.turn_on", "Turn on");
    case PACKS_SHORTCUTS:
        return compact ? host_text("packs.use_shortcuts.short", "Shortcuts")
                       : host_text("packs.use_shortcuts", "Use shortcuts");
    case PACKS_PICTURE:
        return compact ? host_text("packs.use_picture.short", "Picture")
                       : host_text("packs.use_picture", "Use picture");
    case PACKS_CLOSE: return host_text("packs.close", "Close");
    default: return "";
    }
}

static int usable(int area)
{
    const Pack *p = packs_get(g.row);
    switch (area) {
    case PACKS_DETAIL: return hw_scroll_needed(&g.scroll);
    case PACKS_SWITCH: return p && p->state == PACK_OK;
    case PACKS_SHORTCUTS: return p && p->on && (p->caps & PACK_SHORTCUTS);
    case PACKS_PICTURE: return p && p->on && (p->caps & PACK_PICTURE);
    default: return 1;
    }
}

/* ---- layout (logical px) ------------------------------------------------ */

typedef struct Layout {
    HwRect panel, title, list, detail, body, track, message, hint;
    HwRect button[PACKS_AREAS];
    HwFont font;
    int gap, compact;
} Layout;

static void layout(HwView v, Layout *lo)
{
    int compact = v.w < 380 || v.h < 240;
    int margin = compact ? 4 : 10, pad = compact ? 6 : 8;
    memset(lo, 0, sizeof *lo);
    lo->font = compact ? HW_FONT_8 : HW_FONT_14;
    lo->gap = compact ? 2 : 3;
    int line = (int)lo->font, bar = line + (compact ? 4 : 6);
    int w = v.w - 2 * margin, h = v.h - 2 * margin;
    if (w > 640) w = 640;
    if (h > 480) h = 480;
    HwRect p = { (v.w - w) / 2, (v.h - h) / 2, w, h };
    HwRect in = hw_rect_inset(p, pad, compact ? 4 : 6);
    HwRect t = { in.x, in.y, in.w, line };
    HwRect hint = { in.x, in.y + in.h - line, in.w, line };
    lo->panel = p;
    lo->title = t;
    lo->hint = hint;

    int by = hint.y - 4 - bar;
    const char *names[PACKS_AREAS];
    for (int i = PACKS_SWITCH; i < PACKS_AREAS; i++) names[i] = button_name(i, compact);
    HwRect buttons = { in.x, by, in.w, bar };
    hw_button_row(buttons, 4, names + PACKS_SWITCH, PACKS_AREAS - PACKS_SWITCH,
                  lo->button + PACKS_SWITCH);
    lo->compact = compact;
    int mh = (compact ? 3 : 2) * (line + lo->gap);
    HwRect m = { in.x, by - 4 - mh, in.w, mh };
    lo->message = m;

    int top = t.y + line + 4, room = m.y - 4 - top, row = line + (compact ? 3 : 6);
    int rows = packs_count() < 1 ? 0 : packs_count() < 5 ? packs_count() : 5;
    int lh = rows * row;
    if (lh > room / 2) lh = room / 2;
    HwRect l = { in.x, top, in.w, lh };
    int dy = lh ? top + lh + 4 : top;
    HwRect d = { in.x, dy, in.w, m.y - 4 - dy };
    HwRect body = { d.x + 5, d.y + 4, d.w - 10 - HW_SCROLLBAR_W, d.h - 8 };
    HwRect track = { d.x + d.w - HW_SCROLLBAR_W - 1, body.y, HW_SCROLLBAR_W, body.h };
    lo->list = l;
    lo->detail = d;
    lo->body = body;
    lo->track = track;
    hw_list_layout(&g.list, l, packs_count(), row);
    hw_scroll_set(&g.scroll, hw_text_wrap_count(g.detail, body.w / HW_FONT_W) *
                             (line + lo->gap), body.h);
}

static void select_row(int row)
{
    g.row = row;
    g.scroll.offset = 0;
    g.scroll.dragging = 0;
    build_detail();
}

/* ---- what the buttons do ------------------------------------------------ */

static void switch_pack(void)
{
    char list[1024], err[300];
    const Pack *p = packs_get(g.row);
    int on = !p->on;
    packs_enabled_with(g.row, on, list, sizeof list);
    host_ui_set_text(g.ui, HOST_UI_SET_EXTENSIONS, list);   /* applies it too */
    snprintf(err, sizeof err, "%s", g.ui->status_is_error ? g.ui->status : "");
    host_ui_clear_message(g.ui);
    if (p->on != on) {
        say(1, err[0] ? err : host_text("packs.not_saved", "This could not be saved."));
        return;
    }
    if (!on)
        say(0, host_text("packs.now_off", "The pack is off.  Shortcuts and picture settings "
                         "that you took from it stay as they are."));
    else if (p->topics)
        say(0, host_text("packs.now_on_topics", "The pack is on.  Its topics are at the end "
                         "of the Reference."));
    else
        say(0, host_text("packs.now_on", "The pack is on.  Choose what to use from it."));
    build_detail();
}

static void use_shortcuts(void)
{
    char err[300], text[300];
    int r = packs_use_shortcuts(g.row, err, sizeof err);
    if (r < 0) { say(1, err); return; }
    snprintf(text, sizeof text, r ?
             host_text("packs.profile_there", "You already had the profile '%s'.  It is in "
                       "use now, as you left it.") :
             host_text("packs.profile_new", "The new profile '%s' is in use.  See Settings, "
                       "Input, Keyboard shortcuts."), packs_get(g.row)->profile);
    say(0, text);
}

/* As if the player had changed each row on the Display tab. */
static void use_picture(void)
{
    const Pack *p = packs_get(g.row);
    char err[300] = "";
    int id;
    for (int i = 0; (id = packs_picture_setting(i)) >= 0; i++) {
        HostUiSettingId s = (HostUiSettingId)id;
        if (p->picture[i] < 0 || p->picture[i] == g.ui->s[s].i) continue;
        host_ui_step_setting(g.ui, s, p->picture[i] - g.ui->s[s].i);
        if (g.ui->s[s].i != p->picture[i] && !err[0])
            snprintf(err, sizeof err, "%s", g.ui->status);
    }
    host_ui_clear_message(g.ui);
    if (err[0]) say(1, err);
    else say(0, host_text("packs.picture_used", "The picture settings are in use.  You can "
                          "change them in Settings, Display."));
}

static int activate(int area)
{
    if (!usable(area)) return 0;
    switch (area) {
    case PACKS_LIST:
        if (!usable(PACKS_SWITCH)) return 0;
        switch_pack();
        break;
    case PACKS_SWITCH: switch_pack(); break;
    case PACKS_SHORTCUTS: use_shortcuts(); break;
    case PACKS_PICTURE: use_picture(); break;
    case PACKS_CLOSE: return host_pages_close(g.pages, HOST_PAGE_PACKS);
    default: break;
    }
    if (!usable(g.area)) g.area = PACKS_LIST;
    return 0;
}

/* ---- page callbacks ----------------------------------------------------- */

static void page_open(void *user)
{
    (void)user;
    packs_scan();
    g.area = PACKS_LIST;
    g.hover = g.hover_button = -1;
    g.list.scroll.offset = 0;
    g.list.scroll.dragging = 0;
    g.message[0] = '\0';
    if (packs_left_out()) {
        char text[200];
        snprintf(text, sizeof text, host_text("packs.too_many", "Only the first %d folders "
                 "are listed."), PACKS_MAX);
        say(1, text);
    }
    select_row(0);
}

static int page_key(void *user, HostUiKey key, unsigned mods, HwView view)
{
    Layout lo;
    int row = g.row;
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
                                                                      : PACKS_AREAS - 1;
        do g.area = (g.area + step) % PACKS_AREAS; while (!usable(g.area));
        break;
    }
    case HOST_UI_KEY_ENTER:
    case HOST_UI_KEY_SPACE:
        activate(g.area);
        break;
    default:
        if (g.area == PACKS_DETAIL) {
            hw_scroll_key(&g.scroll, key, (int)lo.font + lo.gap);
        } else if (packs_count() && hw_list_key(&g.list, &row, key)) {
            g.area = PACKS_LIST;
            g.message[0] = '\0';
            select_row(row);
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
    if (hw_list_mouse(&g.list, m) ||
        hw_scroll_mouse(&g.scroll, lo.detail, lo.track, m, 3 * ((int)lo.font + lo.gap)))
        return HOST_UI_EVENT_HANDLED;
    g.hover = hw_list_hit(&g.list, m->x, m->y);
    g.hover_button = -1;
    for (int i = PACKS_SWITCH; i < PACKS_AREAS; i++)
        if (hw_rect_contains(&lo.button[i], m->x, m->y)) g.hover_button = i;
    if (m->type != HW_MOUSE_DOWN || m->button != 0) return HOST_UI_EVENT_HANDLED;
    if (g.hover_button >= 0) {
        if (usable(g.hover_button)) g.area = g.hover_button;
        activate(g.hover_button);
    } else if (g.hover >= 0) {
        g.area = PACKS_LIST;
        g.message[0] = '\0';
        select_row(g.hover);
    }
    return HOST_UI_EVENT_HANDLED;
}

static void draw_row(HwCtx *c, const Layout *lo, int i, HwRect r)
{
    const Pack *p = packs_get(i);
    const char *right = state_text(p);
    int sel = i == g.row, y = r.y + (r.h - (int)lo->font) / 2;
    int cols = (r.w - 8) / HW_FONT_W, k = hw_text_cols(right);
    if (k > cols / 2) k = cols / 2;
    hw_list_draw_row(c, r, (!sel ? 0 : HW_SELECTED |
                               (g.area == PACKS_LIST ? 0 : HW_INACTIVE)) |
                           (i == g.hover ? HW_HOVERED : 0));
    hw_text(c, r.x + 4, y, lo->font, p->state == PACK_OK ? p->name : p->id, cols - k - 1,
            hw_color(c, sel ? HW_COL_TEXT_SELECTED : HW_COL_TEXT));
    hw_text(c, r.x + 4 + (cols - k) * HW_FONT_W, y, lo->font, right, k,
            hw_color(c, sel ? HW_COL_TEXT_SELECTED :
                        p->state != PACK_OK || p->changed ? HW_COL_TEXT_WARN :
                        p->on ? HW_COL_TEXT_OK : HW_COL_TEXT_MUTED));
}

static void page_render(void *user, HwCtx *c)
{
    Layout lo;
    (void)user;
    layout(c->view, &lo);
    hw_panel(c, lo.panel);
    hw_text(c, lo.title.x, lo.title.y, lo.font, host_text("packs.title", "Extension packs"),
            lo.title.w / HW_FONT_W, hw_color(c, HW_COL_TITLE));
    hw_clip_push(c, lo.list);
    for (int i = 0; i < packs_count(); i++) {
        HwRect r;
        if (hw_list_row(&g.list, i, &r)) draw_row(c, &lo, i, r);
    }
    hw_clip_pop(c);
    if (packs_count()) hw_list_draw_scrollbar(c, &g.list);

    if (g.area == PACKS_DETAIL)
        hw_say(c, HW_SAY_FOCUS, host_text("packs.detail", "Details"));
    if (g.area == PACKS_DETAIL || (g.area == PACKS_LIST && !packs_count()))
        hw_focus_ring(c, lo.detail, hw_color(c, HW_COL_SELECTION_BORDER));
    else
        hw_frame(c, lo.detail, hw_color(c, HW_COL_PANEL_BORDER));
    HwRect text = lo.body;
    text.y -= g.scroll.offset;
    text.h = g.scroll.content;
    const Pack *p = packs_get(g.row);
    hw_clip_push(c, lo.body);
    hw_text_box(c, text, lo.font, g.detail, lo.gap,
                hw_color(c, p && p->state != PACK_OK ? HW_COL_TEXT_WARN : HW_COL_TEXT));
    hw_clip_pop(c);
    hw_scroll_draw(c, &g.scroll, lo.track);

    hw_clip_push(c, lo.message);
    hw_text_box(c, lo.message, lo.font, g.message, lo.gap,
                hw_color(c, g.is_error ? HW_COL_TEXT_ERROR : HW_COL_TEXT_OK));
    hw_clip_pop(c);
    for (int i = PACKS_SWITCH; i < PACKS_AREAS; i++)
        hw_button(c, lo.button[i], button_name(i, lo.compact),
                  (g.area == i ? HW_FOCUSED : 0) | (g.hover_button == i ? HW_HOVERED : 0) |
                  (usable(i) ? 0 : HW_DISABLED));
    hw_text(c, lo.hint.x, lo.hint.y, lo.font,
            host_text("packs.hint", "Enter on or off  Tab next  Esc back"),
            lo.hint.w / HW_FONT_W, hw_color(c, HW_COL_TEXT_MUTED));
}

static const HostPageDef g_page = {
    .id = HOST_PAGE_PACKS, .layer = HOST_PAGE_MODAL, .open = page_open,
    .render = page_render, .key = page_key, .mouse = page_mouse,
};

/* ---- public ------------------------------------------------------------- */

int packs_page_register(HostUi *ui)
{
    memset(&g, 0, sizeof g);
    g.ui = ui;
    g.pages = host_ui_pages(ui);
    g.hover = g.hover_button = -1;
    return g.pages ? host_pages_register(g.pages, &g_page, NULL) : -1;
}

int packs_page_selected(void) { return g.row; }
int packs_page_area(void) { return g.area; }
const char *packs_page_message(void) { return g.message; }
const char *packs_page_detail(void) { return g.detail; }

static int to_client(HwRect r, HwRect *out)
{
    int k = host_pages_view(g.pages).scale;
    HwRect c = { r.x * k, r.y * k, r.w * k, r.h * k };
    *out = c;
    return r.w > 0 && r.h > 0;
}

int packs_page_row_rect(int row, HwRect *out)
{
    Layout lo;
    HwRect r;
    layout(host_pages_view(g.pages), &lo);
    return row >= 0 && row < packs_count() && hw_list_row(&g.list, row, &r) &&
           to_client(hw_rect_intersect(r, lo.list), out);
}

int packs_page_button_rect(int area, HwRect *out)
{
    Layout lo;
    if (area < PACKS_SWITCH || area >= PACKS_AREAS) return 0;
    layout(host_pages_view(g.pages), &lo);
    return to_client(lo.button[area], out);
}
