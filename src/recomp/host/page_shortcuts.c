/* page_shortcuts.c - see page_shortcuts.h. */
#include "page_shortcuts.h"
#include "host_actions.h"
#include "host_clipboard.h"
#include "host_gamepad.h"
#include "page_profiles.h"
#include "host_text.h"

#include <stdio.h>
#include <string.h>

/* What the keyboard and the buttons do now. */
typedef enum Mode {
    MODE_LIST,
    MODE_LISTEN,                /* waiting for a shortcut */
    MODE_ASK_KEY,               /* it conflicts; confirm? */
    MODE_ASK_DELETE,            /* delete the profile? */
    MODE_ASK_RESET,             /* reset every shortcut? */
    MODE_NAME                   /* typing a profile name */
} Mode;

enum { BUTTONS = 4, SLOT_COLS_MAX = 17, PAD_COLS_MAX = 9 };

static struct {
    HostPages *pages;
    Mode mode;                  /* LISTEN and ASK_KEY come from host_capture() */
    int row, slot;              /* row 0 = profile, n + 1 = action n */
    int hover_button;
    int focus;                  /* button with the keyboard, or -1 = the rest */
    int error;                  /* message is an error */
    int show_capture;           /* the last capture's message is current */
    char message[256];
    HwList list;
    char name[HOST_PROFILE_NAME_MAX + 1];
    HwTextField field;
} g;

static Mode page_mode(void)
{
    switch (host_capture()->state) {
        case HOST_CAPTURE_LISTEN: return MODE_LISTEN;
        case HOST_CAPTURE_ASK: return MODE_ASK_KEY;
        default: return g.mode;
    }
}

static void show_result(int failed, const char *text)
{
    g.error = failed;
    g.show_capture = 0;
    snprintf(g.message, sizeof g.message, "%s", text);
}

/* ---- layout (logical px) ------------------------------------------------ */

static const char *button_label(int i);

typedef struct Layout {
    HwRect panel, title, help, field, hint;
    HwRect button[BUTTONS];
    HwFont font;
    int label_cols, slot_cols, pad_cols;    /* columns of text */
} Layout;

static void layout(HwView v, HwList *list, Layout *lo)
{
    int compact = v.w < 380 || v.h < 240;
    int margin = compact ? 4 : 10, line = compact ? 9 : 16;
    int top = compact ? 18 : 24, button_h = compact ? 12 : 18;
    int help_h = (compact ? 5 : 4) * line + 6, hint_h = compact ? 2 * line : line;
    memset(lo, 0, sizeof *lo);
    lo->font = compact ? HW_FONT_8 : HW_FONT_14;
    int w = v.w - 2 * margin, max_h = v.h - 2 * margin;
    if (w > 620) w = 620;
    int rest = top + 6 + help_h + 4 + button_h + 4 + hint_h + 2;
    int rows = host_action_count() + 1;
    int row_h = (max_h - rest) / rows;
    if (row_h > 18) row_h = 18;
    if (row_h < 10) row_h = 10;                 /* the list scrolls instead */
    int rows_h = rows * row_h;
    if (rows_h > max_h - rest) rows_h = max_h - rest;
    if (rows_h < row_h) rows_h = row_h;

    HwRect p = { (v.w - w) / 2, (v.h - rest - rows_h) / 2, w, rest + rows_h };
    HwRect in = { p.x + 8, p.y + 5, w - 16, (int)lo->font };
    lo->panel = p;
    lo->title = in;
    HwRect rect = { in.x, p.y + top, in.w, rows_h };
    hw_list_layout_at(list, rect, rows, row_h, g.row);
    in.y = rect.y + rows_h + 6;
    in.h = help_h;
    lo->help = in;
    in.h = compact ? 14 : 20;
    lo->field = in;
    in.y = lo->help.y + help_h + 4;
    in.h = button_h;
    const char *labels[BUTTONS];
    for (int i = 0; i < BUTTONS; i++) labels[i] = button_label(i);
    hw_button_row(in, 6, labels, BUTTONS, lo->button);
    in.y += button_h + 4;
    in.h = hint_h - line + (int)lo->font;
    lo->hint = in;

    HwRect r = { 0, 0, in.w, 0 };
    hw_list_row(list, 0, &r);
    int cols = (r.w - 8) / HW_FONT_W;
    lo->slot_cols = cols * 5 / 20;
    if (lo->slot_cols > SLOT_COLS_MAX) lo->slot_cols = SLOT_COLS_MAX;
    lo->pad_cols = cols * 3 / 20;
    if (lo->pad_cols > PAD_COLS_MAX) lo->pad_cols = PAD_COLS_MAX;
    if (lo->pad_cols < 6) lo->pad_cols = 6;     /* its title */
    lo->label_cols = cols - 2 * (lo->slot_cols + 1) - (lo->pad_cols + 1);
}

/* The part of a row that holds one binding, or the profile name. */
static int slot_rect(const HwList *l, const Layout *lo, int row, int slot,
                     HwRect *out)
{
    int visible = hw_list_row(l, row, out);
    int key_w = (lo->slot_cols + 1) * HW_FONT_W, pad_w = (lo->pad_cols + 1) * HW_FONT_W;
    int right = out->x + out->w;
    if (!row) {
        out->w = 2 * key_w + pad_w;
        out->x = right - out->w;
    } else if (slot == HOST_ACTION_PAD_SLOT) {
        out->w = pad_w;
        out->x = right - pad_w;
    } else {
        out->w = key_w;
        out->x = right - pad_w - (HOST_ACTION_KEY_SLOTS - slot) * key_w;
    }
    return visible;
}

static int to_client(HwRect r, HwRect *out)
{
    int k = host_pages_view(g.pages).scale;
    HwRect c = { r.x * k, r.y * k, r.w * k, r.h * k };
    *out = c;
    return r.w > 0 && r.h > 0;
}

int host_shortcuts_page_slot(int row, int slot, HwRect *out)
{
    HwList l = g.list;
    Layout lo;
    HwRect r;
    if (!g.pages || row < 0 || row > host_action_count()) return 0;
    layout(host_pages_view(g.pages), &l, &lo);
    return slot_rect(&l, &lo, row, slot, &r) &&
           to_client(hw_rect_intersect(r, l.rect), out);
}

/* Buttons per mode; NULL hides one. */
static const char *button_label(int i)
{
    switch (page_mode()) {
        case MODE_LIST:
            if (i == 3) return host_text("shortcuts.back", "Back");
            if (g.row)
                return i == 0 ? host_text("shortcuts.change", "Change") :
                       i == 1 ? host_text("shortcuts.clear", "Clear") :
                                host_text("shortcuts.reset", "Reset");
            return i == 0 ? host_text("shortcuts.new", "New profile") :
                   i == 1 ? (host_profile_active() ?
                             host_text("shortcuts.delete", "Delete") : NULL) :
                            host_text("shortcuts.reset_all", "Reset all");
        case MODE_LISTEN:
            break;
        case MODE_NAME:
            if (i == 0) return host_text("shortcuts.create", "Create");
            if (i == 1 && host_pages_has(g.pages, HOST_PAGE_PROFILES))
                return host_text("shortcuts.ready", "Ready-made");
            break;
        case MODE_ASK_DELETE:
            if (i == 0) return host_text("shortcuts.delete", "Delete");
            break;
        case MODE_ASK_RESET:
            if (i == 0) return host_text("shortcuts.reset_all", "Reset all");
            break;
        case MODE_ASK_KEY:
            if (i == 0) return host_text("shortcuts.use", "Use it");
            break;
    }
    return i == 3 ? host_text("shortcuts.cancel", "Cancel") : NULL;
}

int host_shortcuts_page_button(int button, HwRect *out)
{
    HwList l = g.list;
    Layout lo;
    if (!g.pages || button < 0 || button >= BUTTONS || !button_label(button))
        return 0;
    layout(host_pages_view(g.pages), &l, &lo);
    return to_client(lo.button[button], out);
}

/* ---- what the buttons and keys do --------------------------------------- */

static void do_switch_profile(int dir)
{
    char err[256] = "";
    int n = host_profile_count();
    int failed = n > 1 && host_profile_select((host_profile_active() + dir + n) % n,
                                              err, sizeof err) != 0;
    show_result(failed, n > 1 ? err :
                host_text("shortcuts.one_profile", "There is only one profile."));
}

static void do_primary(void)
{
    show_result(0, "");
    if (g.row) {
        g.show_capture = host_capture_start(g.row - 1, g.slot) == 0;
        return;
    }
    g.name[0] = '\0';
    hw_field_init(&g.field, g.name, sizeof g.name, 1);
    g.mode = MODE_NAME;
}

static void do_clear(void)
{
    char err[256] = "";
    show_result(0, "");
    if (!g.row) {
        if (host_profile_active()) g.mode = MODE_ASK_DELETE;
        else show_result(1, host_text("shortcuts.error.keep_default",
                                      "The default profile cannot be deleted."));
        return;
    }
    HostBinding none = { HOST_BIND_NONE, 0, 0 };
    int rc = host_action_assign(g.row - 1, g.slot, none, err, sizeof err);
    show_result(rc != 0, rc ? err : host_text("shortcuts.cleared", "Cleared"));
}

static void do_reset(void)
{
    char err[256] = "";
    show_result(0, "");
    if (!g.row) {
        g.mode = MODE_ASK_RESET;
        return;
    }
    int rc = host_action_reset(g.row - 1, err, sizeof err);
    show_result(rc != 0, rc ? err :
                host_text("shortcuts.was_reset", "Back to the default"));
}

/* Enter in any mode but MODE_LIST. */
static void do_accept(void)
{
    char err[256] = "";
    int rc = 0;
    switch (page_mode()) {
        case MODE_ASK_KEY:
            host_capture_accept();
            return;
        case MODE_NAME:
            rc = host_profile_create(g.name, err, sizeof err);
            if (rc != 0) {              /* let the user fix it */
                g.field.note = HW_FIELD_NOTE_NONE;
                show_result(1, err);
                return;
            }
            break;
        case MODE_ASK_DELETE:
            rc = host_profile_delete(host_profile_active(), err, sizeof err);
            break;
        case MODE_ASK_RESET:
            rc = host_actions_reset_all(err, sizeof err);
            break;
        default:
            return;
    }
    g.mode = MODE_LIST;
    show_result(rc != 0, rc ? err : host_text("shortcuts.done", "Done"));
}

/* Instead of a name: the profiles that come with Lovelock. */
static void do_ready(void)
{
    if (host_pages_open(g.pages, HOST_PAGE_PROFILES) == HOST_UI_EVENT_IGNORED) return;
    g.mode = MODE_LIST;
    g.focus = -1;
    show_result(0, "");
}

static void do_cancel(void)
{
    if (host_capture()->state != HOST_CAPTURE_OFF) {
        host_capture_cancel();
        return;
    }
    g.mode = MODE_LIST;
    show_result(0, "");
}

/* A button in MODE_LIST. */
static int do_button(int i)
{
    if (i == 3) return host_pages_close(g.pages, HOST_PAGE_SHORTCUTS);
    if (i == 0) do_primary();
    else if (i == 1) do_clear();
    else do_reset();
    return HOST_UI_EVENT_HANDLED;
}

/* Tab in a question or while naming: the field, then the buttons shown. */
static void step_answer(HostUiKey key)
{
    do {
        if (!hw_focus_key(&g.focus, BUTTONS, key)) return;
    } while (g.focus < 0 ? page_mode() != MODE_NAME : !button_label(g.focus));
}

/* ---- page callbacks ----------------------------------------------------- */

static void page_open(void *user)
{
    (void)user;
    g.mode = MODE_LIST;
    g.row = host_action_count() ? 1 : 0;
    g.slot = 0;
    g.hover_button = g.focus = -1;
    g.list.scroll.offset = 0;
    g.list.scroll.dragging = 0;
}

static void page_close(void *user)
{
    (void)user;
    host_capture_cancel();
    g.mode = MODE_LIST;
    show_result(0, "");
}

static int page_key(void *user, HostUiKey key, unsigned mods, HwView view)
{
    (void)user;
    if (page_mode() != MODE_LIST) {
        /* A running capture gets its keys from host_actions_key(), not here. */
        if (key == HOST_UI_KEY_ESCAPE || key == HOST_UI_KEY_F9 ||
            (key == HOST_UI_KEY_ENTER && g.focus == 3)) {
            do_cancel();
            g.focus = -1;
        } else if (key == HOST_UI_KEY_ENTER && page_mode() == MODE_NAME && g.focus == 1) {
            do_ready();
        } else if (key == HOST_UI_KEY_ENTER) {
            do_accept();
            if (page_mode() == MODE_LIST) g.focus = -1;
        } else if (key == HOST_UI_KEY_TAB || key == HOST_UI_KEY_BACKTAB) {
            step_answer(key);
        } else if (page_mode() == MODE_NAME) {
            show_result(0, "");
            hw_field_key(&g.field, key, mods, host_clipboard());
        }
        return HOST_UI_EVENT_HANDLED;
    }
    Layout lo;
    layout(view, &g.list, &lo);
    if (hw_focus_key(&g.focus, BUTTONS, key)) {
        while (g.focus >= 0 && !button_label(g.focus))
            hw_focus_key(&g.focus, BUTTONS, key);
        return HOST_UI_EVENT_HANDLED;
    }
    if (hw_list_key(&g.list, &g.row, key)) {
        g.focus = -1;
        show_result(0, "");
        return HOST_UI_EVENT_HANDLED;
    }
    switch (key) {
        case HOST_UI_KEY_ESCAPE:
        case HOST_UI_KEY_F9:
            return HOST_UI_EVENT_IGNORED;       /* closes the page */
        case HOST_UI_KEY_LEFT:
        case HOST_UI_KEY_RIGHT:
        {
            int dir = key == HOST_UI_KEY_LEFT ? -1 : 1;
            if (g.row) g.slot = (g.slot + dir + HOST_ACTION_SLOTS) % HOST_ACTION_SLOTS;
            else do_switch_profile(dir);
            break;
        }
        case HOST_UI_KEY_SPACE:
            if (!g.row) break;          /* it would be typed into the name */
            /* fall through */
        case HOST_UI_KEY_ENTER:
            if (g.focus >= 0) {
                int r = do_button(g.focus);
                g.focus = -1;
                return r;
            }
            do_primary();
            break;
        case HOST_UI_KEY_DELETE:
            do_clear();
            break;
        case HOST_UI_KEY_BACKSPACE:
            do_reset();
            break;
        default:
            break;
    }
    return HOST_UI_EVENT_HANDLED;
}

static int page_char(void *user, uint32_t cp)
{
    (void)user;
    if (page_mode() == MODE_NAME && hw_field_char(&g.field, cp))
        show_result(0, "");
    return HOST_UI_EVENT_HANDLED;
}

static int page_mouse(void *user, const HwMouse *m, HwView view)
{
    (void)user;
    Layout lo;
    Mode mode = page_mode();
    int press = m->type == HW_MOUSE_DOWN && m->button == 0;
    layout(view, &g.list, &lo);
    if (mode == MODE_NAME && hw_field_mouse(&g.field, lo.field, m))
        return HOST_UI_EVENT_HANDLED;
    g.hover_button = -1;
    for (int i = 0; i < BUTTONS; i++)
        if (button_label(i) && hw_rect_contains(&lo.button[i], m->x, m->y))
            g.hover_button = i;
    if (press && g.hover_button >= 0) {
        int i = g.hover_button;
        g.focus = -1;
        if (mode != MODE_LIST) {
            if (i == 0) do_accept();
            else if (i == 1) do_ready();
            else do_cancel();
        } else {
            return do_button(i);
        }
        return HOST_UI_EVENT_HANDLED;
    }
    if (mode != MODE_LIST || hw_list_mouse(&g.list, m) || !press)
        return HOST_UI_EVENT_HANDLED;
    int row = hw_list_hit(&g.list, m->x, m->y);
    if (row < 0) return HOST_UI_EVENT_HANDLED;
    g.row = row;
    g.focus = -1;
    show_result(0, "");
    for (int s = 0; s < (row ? HOST_ACTION_SLOTS : 1); s++) {
        HwRect r;
        slot_rect(&g.list, &lo, row, s, &r);
        if (!hw_rect_contains(&r, m->x, m->y)) continue;
        if (row) {
            g.slot = s;
            do_primary();
        } else {
            do_switch_profile(m->x < r.x + r.w / 2 ? -1 : 1);
        }
    }
    return HOST_UI_EVENT_HANDLED;
}

/* ---- rendering ---------------------------------------------------------- */

/* The text under the list, and its color. */
static HwColor build_help(char *out, size_t outsz)
{
    const HostCapture *c = host_capture();
    char keys[96];
    switch (page_mode()) {
        case MODE_LISTEN:
            if (c->slot == HOST_ACTION_PAD_SLOT)
                snprintf(out, outsz,
                         host_text("shortcuts.listen_pad",
                                   "Press the new gamepad button for: %s."),
                         host_action_label(c->action));
            else snprintf(out, outsz,
                     host_text("shortcuts.listen", "Press the new shortcut for: "
                               "%s.\n%s%s%s"),
                     host_action_label(c->action),
                     c->mods & HOST_UI_MOD_CTRL ? "Ctrl+" : "",
                     c->mods & HOST_UI_MOD_ALT ? "Alt+" : "",
                     c->mods & HOST_UI_MOD_SHIFT ? "Shift+" : "");
            if (!c->error) return HW_COL_TEXT_ACTION;
            snprintf(out, outsz, "%s", c->message);
            return HW_COL_TEXT_ERROR;
        case MODE_ASK_KEY:
            snprintf(out, outsz, "%s\n%s", c->message,
                     c->conflict == HOST_CONFLICT_ACTION ?
                     host_text("shortcuts.ask.move", "Move it here?") :
                     host_text("shortcuts.ask.use", "Use it anyway?"));
            return HW_COL_TEXT_WARN;
        case MODE_ASK_DELETE:
            snprintf(out, outsz, host_text("shortcuts.ask.delete",
                     "Delete the profile '%s' and its shortcuts?"),
                     host_profile_name(host_profile_active()));
            return HW_COL_TEXT_WARN;
        case MODE_ASK_RESET:
            snprintf(out, outsz, host_text("shortcuts.ask.reset",
                     "Reset every shortcut in the profile '%s'?"),
                     host_profile_name(host_profile_active()));
            return HW_COL_TEXT_WARN;
        case MODE_NAME:
        case MODE_LIST:
            break;
    }
    if (!g.row) {
        snprintf(out, outsz, "%s", host_text("shortcuts.profile.help",
                 "A profile is a named set of shortcuts.  A new one is a "
                 "copy of this one, or ready-made for one hand, a keyboard "
                 "or a mouse.  Ctrl+Shift+F9 always opens the menu."));
        return HW_COL_TEXT;
    }
    int i = g.row - 1;
    host_action_text(i, keys, sizeof keys);
    int n = snprintf(out, outsz, "%s: %s\n", host_action_label(i), keys);
    if (n < 0 || (size_t)n >= outsz) return HW_COL_TEXT;
    out += n;
    outsz -= (size_t)n;
    const char *def = host_action(i)->def;
    if (host_action_is_default(i))
        n = snprintf(out, outsz, "%s", host_text("shortcuts.is_default",
                     "This is the default."));
    else
        n = snprintf(out, outsz, host_text("shortcuts.default_is", "Default: %s"),
                     *def ? def : host_text("shortcuts.none", "none"));
    if (n < 0 || (size_t)n >= outsz) return HW_COL_TEXT;
    out += n;
    outsz -= (size_t)n;
    for (int s = 0; s < HOST_ACTION_SLOTS; s++) {
        char warn[200];
        if (host_action_check(i, host_action_binding(i, s), NULL, warn,
                              sizeof warn) == HOST_CONFLICT_NONE) continue;
        snprintf(out, outsz, "\n%s", warn);
        break;
    }
    return HW_COL_TEXT;
}

static void page_render(void *user, HwCtx *c)
{
    (void)user;
    Layout lo;
    Mode mode = page_mode();
    layout(c->view, &g.list, &lo);
    hw_panel(c, lo.panel);
    hw_text(c, lo.title.x, lo.title.y, lo.font,
            host_text("shortcuts.title", "Keyboard shortcuts"),
            lo.title.w / HW_FONT_W, hw_color(c, HW_COL_TITLE));

    HwRect pad;
    if (slot_rect(&g.list, &lo, 1, HOST_ACTION_PAD_SLOT, &pad) || g.list.scroll.offset)
        hw_text(c, pad.x + 4, lo.title.y, lo.font,
                host_text("shortcuts.gamepad", "Gamepad"), pad.w / HW_FONT_W,
                hw_color(c, HW_COL_TEXT_MUTED));

    HwFont font = hw_font_for_height(g.list.row_h - 1);
    hw_clip_push(c, g.list.rect);
    for (int row = 0; row <= host_action_count(); row++) {
        HwRect r;
        char text[64];
        if (!hw_list_row(&g.list, row, &r)) continue;
        int sel = row == g.row;
        int y = r.y + (r.h - (int)font) / 2;
        hw_list_draw_row(c, r, sel ? HW_SELECTED | (g.focus < 0 ? 0 : HW_INACTIVE) : 0);
        hw_text(c, r.x + 4, y, font,
                row ? host_action_label(row - 1) :
                      host_text("shortcuts.profile", "Profile"), lo.label_cols,
                hw_color(c, sel ? HW_COL_TEXT_SELECTED : HW_COL_TEXT));
        for (int s = 0; s < (row ? HOST_ACTION_SLOTS : 1); s++) {
            HwRect box;
            slot_rect(&g.list, &lo, row, s, &box);
            HwColor col = HW_COL_TEXT_VALUE;
            if (!row) {
                snprintf(text, sizeof text, "< %s >",
                         host_profile_name(host_profile_active()));
            } else {
                HostBinding b = host_action_binding(row - 1, s);
                if (b.kind == HOST_BIND_PAD)    /* the column says the rest */
                    snprintf(text, sizeof text, "%s",
                             host_pad_button_name((HostPadButton)b.code));
                else host_binding_label(b, text, sizeof text);
                if (b.kind == HOST_BIND_NONE) {
                    snprintf(text, sizeof text, "-");
                    col = sel ? HW_COL_TEXT_SELECTED_DISABLED : HW_COL_TEXT_MUTED;
                }
                if (sel && s == g.slot) {
                    hw_say(c, HW_SAY_DETAIL, s == HOST_ACTION_PAD_SLOT ?
                                                 host_text("shortcuts.gamepad", "Gamepad") :
                                             s ? host_text("shortcuts.second", "second key") :
                                                 host_text("shortcuts.first", "first key"));
                    hw_fill(c, box, hw_color(c, HW_COL_FIELD));
                    if (g.focus < 0)
                        hw_focus_ring(c, box, hw_color(c, HW_COL_SELECTION_BORDER));
                    if (mode == MODE_LISTEN) snprintf(text, sizeof text, "...");
                }
            }
            hw_text(c, box.x + 4, y, font, text, box.w / HW_FONT_W - 1,
                    hw_color(c, col));
        }
    }
    hw_clip_pop(c);
    hw_list_draw_scrollbar(c, &g.list);

    HwRect rule = { lo.help.x, lo.help.y - 3, lo.help.w, 1 };
    hw_fill(c, rule, hw_color(c, HW_COL_PANEL_BORDER));
    if (mode == MODE_NAME) {
        hw_field_draw(c, lo.field, &g.field, g.focus < 0 ? HW_FOCUSED : 0);
    } else {
        char help[512];
        HwColor col = build_help(help, sizeof help);
        hw_clip_push(c, lo.help);
        hw_text_box(c, lo.help, lo.font, help, lo.font == HW_FONT_8 ? 1 : 2,
                    hw_color(c, col));
        hw_clip_pop(c);
    }
    for (int i = 0; i < BUTTONS; i++)
        if (button_label(i))
            hw_button(c, lo.button[i], button_label(i),
                      (i == g.hover_button ? HW_HOVERED : 0) |
                      (i == g.focus ? HW_FOCUSED : 0));

    /* The last capture's outcome stays until the next action. */
    const HostCapture *cap = host_capture();
    const char *hint = g.message;
    HwColor col = g.error ? HW_COL_TEXT_ERROR : HW_COL_TEXT_OK;
    if (mode == MODE_NAME && !*hint) {
        hint = host_text_field_note(&g.field);
        col = HW_COL_TEXT_WARN;
        if (!*hint) {
            hint = host_text("shortcuts.hint.name",
                             "Name of the new profile  Enter create  Tab buttons  Esc cancel");
            col = HW_COL_TEXT_MUTED;
        }
    } else if (mode == MODE_LISTEN) {
        hint = cap->slot == HOST_ACTION_PAD_SLOT ?
            host_text("shortcuts.hint.listen_pad", "Esc or directional pad cancel") :
            host_text("shortcuts.hint.listen", "Esc cancel");
        col = HW_COL_TEXT_MUTED;
    } else if (mode != MODE_LIST) {
        hint = host_text("shortcuts.hint.ask", "Enter confirm  Esc cancel");
        col = HW_COL_TEXT_MUTED;
    } else if (g.show_capture && cap->message[0]) {
        hint = cap->message;
        col = cap->error ? HW_COL_TEXT_ERROR :
              cap->saved ? HW_COL_TEXT_OK : HW_COL_TEXT_MUTED;
    } else if (!*hint) {
        hint = g.row ?
            host_text("shortcuts.hint",
                      "Enter change  Del clear  Backspace reset  Esc back") :
            host_text("shortcuts.hint.profile",
                      "Left/Right switch  Enter new  Del delete  Esc back");
        col = HW_COL_TEXT_MUTED;
    }
    hw_text_lines(c, lo.hint, lo.font, hint, 1, hw_color(c, col));
}

static const HostPageDef g_page = {
    HOST_PAGE_SHORTCUTS, HOST_PAGE_MODAL,
    page_open, page_close, page_render, page_key, page_char, page_mouse
};

int host_shortcuts_page_register(HostPages *pages, const char *notice)
{
    memset(&g, 0, sizeof g);
    g.pages = pages;
    g.hover_button = g.focus = -1;
    show_result(1, notice ? notice : "");
    return host_pages_register(pages, &g_page, NULL);
}
