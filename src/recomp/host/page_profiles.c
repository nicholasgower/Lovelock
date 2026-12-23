/* page_profiles.c - see page_profiles.h. */
#include "page_profiles.h"

#include "host_text.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* ---- the profiles -------------------------------------------------------- */

/* Only keys that are the same on every keyboard layout: Ctrl with a letter may be one
 * of the game's commands elsewhere, and then the profile would be refused.  The usual
 * key stays as the second one where there is room. */
static const HostShortcut g_keyboard[] = {
    { "click", "Ctrl+4" }, { "right_click", "Ctrl+5" },
    { "hold_click", "Ctrl+Shift+4" }, { "hold_right_click", "Ctrl+Shift+5" },
};
static const HostShortcut g_left[] = {
    { "overlay", "Ctrl+F5, F9" }, { "pause", "Ctrl+4, Pause" },
    { "speed_down", "Ctrl+F3, Ctrl+F6" }, { "speed_up", "Ctrl+F4, Ctrl+F7" },
    { "turbo", "Ctrl+5, F10" },
    { "undo", "Ctrl+Tab, Ctrl+Backspace" },
    { "redo", "Ctrl+Shift+Tab, Ctrl+Shift+Backspace" },
    { "screenshot", "Ctrl+Shift+4, F12" }, { "fullscreen", "Ctrl+Shift+5, F11" },
};
static const HostShortcut g_right[] = {
    { "cancel", "Ctrl+F11" }, { "edit_window", "Ctrl+6" },
    { "reference", "Ctrl+F8, Ctrl+F2" },
    { "quick_save_1", "Ctrl+8, Ctrl+1" }, { "quick_save_2", "Ctrl+9, Ctrl+2" },
    { "quick_save_3", "Ctrl+0, Ctrl+3" },
    { "quick_load_1", "Ctrl+Shift+8, Ctrl+Shift+1" },
    { "quick_load_2", "Ctrl+Shift+9, Ctrl+Shift+2" },
    { "quick_load_3", "Ctrl+Shift+0, Ctrl+Shift+3" },
};
static const HostShortcut g_mouse[] = { { "overlay", "F9, Mouse:Middle" } };

#define LIST(a) a, (int)(sizeof a / sizeof a[0])

static const ReadyProfile g_ready[] = {
    { "Keyboard only", "profiles.keyboard",
      "Play without a mouse.  The arrow keys move the game's pointer, Space is the left "
      "button and Delete the right one.  F2 to F8 open the menus.  This profile adds "
      "keys that hold a button down, so that you can drag, and keys for both buttons "
      "for keyboards without Delete.",
      LIST(g_keyboard), { { HOST_UI_SET_COUNT, 0 } } },
    { "Left hand", "profiles.left",
      "The main shortcuts within reach of the left hand, for use with a mouse.",
      LIST(g_left), { { HOST_UI_SET_STICKY_MODIFIERS, 1 } } },
    { "Right hand", "profiles.right",
      "The main shortcuts within reach of the right hand, for use with a mouse.",
      LIST(g_right), { { HOST_UI_SET_STICKY_MODIFIERS, 1 } } },
    { "Mouse only", "profiles.mouse",
      "Play without a keyboard.  The middle button opens and closes the Lovelock menu, "
      "which can also pause and save.  Only typing a name still needs a keyboard.",
      LIST(g_mouse), { { HOST_UI_SET_TOGGLE_RIGHT_CLICK, 1 },
                       { HOST_UI_SET_DRAG_LOCK, 500 } } },
};
enum { READY = sizeof g_ready / sizeof g_ready[0] };

int ready_profile_count(void) { return READY; }

const ReadyProfile *ready_profile(int i)
{
    return i >= 0 && i < READY ? &g_ready[i] : NULL;
}

/* ---- the page ------------------------------------------------------------ */

static struct {
    HostUi *ui;
    HostPages *pages;
    int row, area, hover, hover_button;
    HwList list;
    HwScroll scroll;
    char detail[2048];
    char message[400];
    int is_error;
} g;

static void say(int is_error, const char *text)
{
    snprintf(g.message, sizeof g.message, "%s", text);
    g.is_error = is_error;
    host_pages_invalidate(g.pages);
}

static void add(const char *fmt, ...)
{
    size_t n = strlen(g.detail);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g.detail + n, sizeof g.detail - n, fmt, ap);
    va_end(ap);
}

static const char *value_text(const HostSetting *s, int value, char *buf, size_t bufsz)
{
    if (s->type != HOST_TYPE_BOOL) return host_setting_format(s, value, NULL, buf, bufsz);
    return value ? host_text("profiles.on", "on") : host_text("profiles.off", "off");
}

/* What the profile brings.  The settings come first, so that they are seen before
 * anything is changed. */
static void build_detail(void)
{
    const ReadyProfile *p = &g_ready[g.row];
    char was_buf[80], next_buf[80];
    int n = 0;
    g.detail[0] = '\0';
    for (int i = 0; i < READY_PROFILE_SETTINGS && p->setting[i].value; i++) {
        HostUiSettingId id = p->setting[i].id;
        const HostSetting *s = host_setting((int)id);
        if (!n++) add("%s", host_text("profiles.settings", "Settings it changes:"));
        const char *was = value_text(s, g.ui->s[id].i, was_buf, sizeof was_buf);
        const char *next = value_text(s, p->setting[i].value, next_buf, sizeof next_buf);
        add("\n- %s: ", s->label);
        if (g.ui->s[id].i)
            add(host_text("profiles.already", "%s already, and stays so"), was);
        else if (host_ui_setting_locked(g.ui, id))
            add(host_text("profiles.locked", "stays %s, because a command-line option or "
                          "variable sets it"), was);
        else
            add(host_text("profiles.change", "%s -> %s"), was, next);
    }
    if (n)
        add("\n%s", host_text("profiles.stay", "Another profile does not change them back.  "
                              "They are on the Input tab of the settings."));
    else
        add("%s", host_text("profiles.no_settings", "It changes no settings."));
    add("\n\n%s\n\n%s", host_text(p->key, p->about), host_text("profiles.shortcuts", "Shortcuts:"));
    for (int i = 0; i < p->shortcuts; i++)
        add("\n- %s: %s", host_action_label(host_action_find(p->shortcut[i].id)),
            p->shortcut[i].keys);
    add("\n%s", host_text("profiles.rest", "All others keep their defaults."));
}

static const char *button_name(int area)
{
    return area == PROFILES_USE ? host_text("profiles.use", "Use this profile")
                                : host_text("profiles.close", "Back");
}

static int usable(int area)
{
    return area != PROFILES_DETAIL || hw_scroll_needed(&g.scroll);
}

typedef struct Layout {         /* logical px */
    HwRect panel, title, list, detail, body, track, message, hint;
    HwRect button[PROFILES_AREAS];
    HwFont font;
    int gap;
} Layout;

static void layout(HwView v, Layout *lo)
{
    int compact = v.w < 380 || v.h < 240;
    int margin = compact ? 4 : 10, pad = compact ? 6 : 8;
    memset(lo, 0, sizeof *lo);
    lo->font = compact ? HW_FONT_8 : HW_FONT_14;
    lo->gap = compact ? 2 : 3;
    int line = (int)lo->font, bar = line + (compact ? 4 : 6), row = line + (compact ? 3 : 6);
    int w = v.w - 2 * margin, h = v.h - 2 * margin;
    if (w > 640) w = 640;
    if (h > 480) h = 480;
    HwRect p = { (v.w - w) / 2, (v.h - h) / 2, w, h };
    HwRect in = hw_rect_inset(p, pad, compact ? 4 : 6);
    HwRect t = { in.x, in.y, in.w, line };
    HwRect hint = { in.x, in.y + in.h - line, in.w, line };
    HwRect l = { in.x, t.y + line + 4, in.w, READY * row };
    lo->panel = p;
    lo->title = t;
    lo->hint = hint;
    lo->list = l;
    int by = hint.y - 4 - bar;
    for (int i = PROFILES_USE, x = in.x; i < PROFILES_AREAS; i++) {
        HwRect b = { x, by, hw_text_cols(button_name(i)) * HW_FONT_W + 16, bar };
        lo->button[i] = b;
        x += b.w + 6;
    }
    /* The message has as many lines as it needs, and none without a message. */
    int lines = g.message[0] ? hw_text_wrap_count(g.message, in.w / HW_FONT_W) : 0;
    int mh = lines * (line + lo->gap), dy = l.y + l.h + 4;
    HwRect m = { in.x, by - 4 - mh, in.w, mh };
    HwRect d = { in.x, dy, in.w, m.y - (mh ? 4 : 0) - dy };
    HwRect body = { d.x + 5, d.y + 4, d.w - 10 - HW_SCROLLBAR_W, d.h - 8 };
    HwRect track = { d.x + d.w - HW_SCROLLBAR_W - 1, body.y, HW_SCROLLBAR_W, body.h };
    lo->message = m;
    lo->detail = d;
    lo->body = body;
    lo->track = track;
    hw_list_layout_at(&g.list, l, READY, row, g.row);
    hw_scroll_set(&g.scroll, hw_text_wrap_count(g.detail, body.w / HW_FONT_W) *
                             (line + lo->gap), body.h);
}

static void select_row(int row)
{
    g.row = row;
    g.message[0] = '\0';
    g.scroll.offset = 0;
    g.scroll.dragging = 0;
    build_detail();
}

/* As if the player had changed the row on the Input tab. */
static void turn_on(HostUiSettingId id, int value, char *err, size_t errsz)
{
    const HostSetting *s = host_setting((int)id);
    if (g.ui->s[id].i) return;
    host_ui_step_setting(g.ui, id, s->step > 0 ? value / s->step : 1);
    if (!g.ui->s[id].i && !err[0]) snprintf(err, errsz, "%s", g.ui->status);
}

static void use(void)
{
    const ReadyProfile *p = &g_ready[g.row];
    char err[256] = "", text[400];
    int r = host_profile_add(p->name, p->shortcut, p->shortcuts, err, sizeof err);
    if (r < 0) {
        say(1, err);
        return;
    }
    err[0] = '\0';
    for (int i = 0; i < READY_PROFILE_SETTINGS && p->setting[i].value; i++)
        turn_on(p->setting[i].id, p->setting[i].value, err, sizeof err);
    host_ui_clear_message(g.ui);
    snprintf(text, sizeof text, r ?
             host_text("profiles.there", "You already had the profile '%s'.  It is in use "
                       "now, as you left it.") :
             host_text("profiles.used", "The new profile '%s' is in use."), p->name);
    if (err[0]) snprintf(text + strlen(text), sizeof text - strlen(text), "  %s", err);
    build_detail();
    say(err[0] != '\0', text);
}

static int activate(int area)
{
    if (area == PROFILES_CLOSE) return host_pages_close(g.pages, HOST_PAGE_PROFILES);
    if (area == PROFILES_LIST || area == PROFILES_USE) use();
    return HOST_UI_EVENT_HANDLED;
}

static void page_open(void *user)
{
    (void)user;
    g.area = PROFILES_LIST;
    g.hover = g.hover_button = -1;
    g.list.scroll.offset = 0;
    g.list.scroll.dragging = 0;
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
                                                                      : PROFILES_AREAS - 1;
        do g.area = (g.area + step) % PROFILES_AREAS; while (!usable(g.area));
        break;
    }
    case HOST_UI_KEY_ENTER:
    case HOST_UI_KEY_SPACE:
        return activate(g.area);
    default:
        if (g.area == PROFILES_DETAIL) {
            hw_scroll_key(&g.scroll, key, (int)lo.font + lo.gap);
        } else if (hw_list_key(&g.list, &row, key)) {
            g.area = PROFILES_LIST;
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
    for (int i = PROFILES_USE; i < PROFILES_AREAS; i++)
        if (hw_rect_contains(&lo.button[i], m->x, m->y)) g.hover_button = i;
    if (m->type != HW_MOUSE_DOWN || m->button != 0) return HOST_UI_EVENT_HANDLED;
    if (g.hover_button >= 0) {
        g.area = g.hover_button;
        return activate(g.hover_button);
    }
    if (g.hover >= 0) {
        g.area = PROFILES_LIST;
        select_row(g.hover);
    }
    return HOST_UI_EVENT_HANDLED;
}

static void page_render(void *user, HwCtx *c)
{
    Layout lo;
    (void)user;
    layout(c->view, &lo);
    hw_panel(c, lo.panel);
    hw_text(c, lo.title.x, lo.title.y, lo.font, host_text("profiles.title",
            "Ready-made profiles"), lo.title.w / HW_FONT_W, hw_color(c, HW_COL_TITLE));
    hw_clip_push(c, lo.list);
    for (int i = 0; i < READY; i++) {
        HwRect r;
        if (!hw_list_row(&g.list, i, &r)) continue;
        hw_list_draw_row(c, r, (i == g.row ? HW_SELECTED : 0) |
                               (g.area == PROFILES_LIST ? 0 : HW_INACTIVE) |
                               (i == g.hover ? HW_HOVERED : 0));
        hw_text(c, r.x + 4, r.y + (r.h - (int)lo.font) / 2, lo.font, g_ready[i].name,
                (r.w - 8) / HW_FONT_W,
                hw_color(c, i == g.row ? HW_COL_TEXT_SELECTED : HW_COL_TEXT));
    }
    hw_clip_pop(c);
    hw_frame(c, lo.detail, hw_color(c, HW_COL_PANEL_BORDER));
    if (g.area == PROFILES_DETAIL) {
        hw_focus_ring(c, lo.detail, hw_color(c, HW_COL_SELECTION_BORDER));
        hw_say(c, HW_SAY_FOCUS, host_text("profiles.detail", "Details"));
    }
    HwRect text = lo.body;
    text.y -= g.scroll.offset;
    text.h = g.scroll.content;
    hw_clip_push(c, lo.body);
    hw_text_box(c, text, lo.font, g.detail, lo.gap, hw_color(c, HW_COL_TEXT));
    hw_clip_pop(c);
    hw_scroll_draw(c, &g.scroll, lo.track);
    hw_clip_push(c, lo.message);
    hw_text_box(c, lo.message, lo.font, g.message, lo.gap,
                hw_color(c, g.is_error ? HW_COL_TEXT_ERROR : HW_COL_TEXT_OK));
    hw_clip_pop(c);
    for (int i = PROFILES_USE; i < PROFILES_AREAS; i++)
        hw_button(c, lo.button[i], button_name(i),
                  (g.area == i ? HW_FOCUSED : 0) | (g.hover_button == i ? HW_HOVERED : 0));
    hw_text(c, lo.hint.x, lo.hint.y, lo.font,
            host_text("profiles.hint", "Enter use  Tab next  Esc back"),
            lo.hint.w / HW_FONT_W, hw_color(c, HW_COL_TEXT_MUTED));
}

static const HostPageDef g_page = {
    .id = HOST_PAGE_PROFILES, .layer = HOST_PAGE_MODAL, .open = page_open,
    .render = page_render, .key = page_key, .mouse = page_mouse,
};

int profiles_page_register(HostUi *ui)
{
    memset(&g, 0, sizeof g);
    g.ui = ui;
    g.pages = host_ui_pages(ui);
    g.hover = g.hover_button = -1;
    return g.pages ? host_pages_register(g.pages, &g_page, NULL) : -1;
}

/* ---- for tests ----------------------------------------------------------- */

const char *profiles_page_message(void) { return g.message; }
const char *profiles_page_detail(void) { return g.detail; }

static int to_client(HwRect r, HwRect *out)
{
    int k = host_pages_view(g.pages).scale;
    HwRect c = { r.x * k, r.y * k, r.w * k, r.h * k };
    *out = c;
    return r.w > 0 && r.h > 0;
}

int profiles_page_row_rect(int row, HwRect *out)
{
    Layout lo;
    HwRect r;
    layout(host_pages_view(g.pages), &lo);
    return row >= 0 && row < READY && hw_list_row(&g.list, row, &r) && to_client(r, out);
}

int profiles_page_button_rect(int area, HwRect *out)
{
    Layout lo;
    if (area < PROFILES_USE || area >= PROFILES_AREAS) return 0;
    layout(host_pages_view(g.pages), &lo);
    return to_client(lo.button[area], out);
}
