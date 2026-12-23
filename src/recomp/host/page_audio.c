/* page_audio.c - see page_audio.h. */
#include "page_audio.h"
#include "../audio_output.h"
#include "host_text.h"

#include <stdio.h>
#include <string.h>

static struct {
    HostUi *ui;
    AudioDevice dev[AUDIO_DEVICES_MAX + 1];     /* the last may be a missing one */
    int count;                  /* devices, with the missing one */
    int missing;                /* index of the missing one, or -1 */
    int listed;                 /* the driver can list devices */
    AudioOutputStatus out;
    int row;                    /* 0 = system default, n + 1 = dev[n] */
    int hover_button;
    int focus;                  /* button with the keyboard, or -1 = the list */
    HwList list;
} g;

static const char *chosen_text(void)
{
    const char *text = g.ui->s[HOST_UI_SET_AUDIO_DEVICE].text;
    return strcmp(text, "default") ? text : "";
}

/* The row of the saved choice. */
static int chosen_row(void)
{
    const char *text = chosen_text();
    if (!*text) return 0;
    return g.missing >= 0 ? g.missing + 1 : audio_output_find(g.dev, g.count, text) + 1;
}

/* Read the devices and the state of the output. */
static void rescan(void)
{
    const char *text = chosen_text();
    char selected[AUDIO_DEVICE_ID_MAX] = "";
    if (g.row > 0 && g.row <= g.count)
        memcpy(selected, g.dev[g.row - 1].id, sizeof selected);
    int n = audio_output_devices(g.dev, AUDIO_DEVICES_MAX);
    g.listed = n >= 0;
    g.count = n > 0 ? n : 0;
    g.missing = -1;
    if (*text && audio_output_find(g.dev, g.count, text) < 0) {
        AudioDevice *d = &g.dev[g.count];
        memset(d, 0, sizeof *d);
        snprintf(d->id, sizeof d->id, "%.*s", (int)sizeof d->id - 1, text);
        snprintf(d->name, sizeof d->name, "%.*s", (int)sizeof d->name - 1,
                 audio_output_text_name(text));
        g.missing = g.count++;
    }
    /* The selection stays on its device, wherever that is now. */
    if (*selected) {
        g.row = audio_output_find(g.dev, g.count, selected) + 1;
        if (!g.row) g.row = chosen_row();
    }
    audio_output_status(&g.out);
}

/* ---- layout (logical px) ------------------------------------------------ */

static const char *button_label(int i)
{
    switch (i) {
        case HOST_AUDIO_BUTTON_TONE:
            return host_text("audio_output.tone", "Play test tone");
        case HOST_AUDIO_BUTTON_RESCAN:
            return host_text("audio_output.rescan", "Look again");
        default:
            return host_text("audio_output.back", "Back");
    }
}

typedef struct Layout {
    HwRect panel, title, now, help, hint;
    HwRect button[HOST_AUDIO_BUTTONS];
    HwFont font;
} Layout;

static void layout(HwView v, HwList *list, Layout *lo)
{
    int compact = v.w < 380 || v.h < 240;
    int margin = compact ? 4 : 10, line = compact ? 9 : 16;
    int top = compact ? 18 : 24, button_h = compact ? 12 : 18;
    int now_h = 2 * line, help_h = 3 * line;
    int hint_h = compact ? 2 * line : line;     /* a small view wraps it */
    memset(lo, 0, sizeof *lo);
    lo->font = compact ? HW_FONT_8 : HW_FONT_14;
    int w = v.w - 2 * margin, max_h = v.h - 2 * margin;
    if (w > 560) w = 560;
    int rest = top + 6 + now_h + 4 + help_h + 4 + button_h + 4 + hint_h + 2;
    int rows = g.count + 1, row_h = compact ? 10 : 18;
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
    in.h = now_h;
    lo->now = in;
    in.y += now_h + 4;
    in.h = help_h;
    lo->help = in;
    in.y += help_h + 4;
    in.h = button_h;
    const char *labels[HOST_AUDIO_BUTTONS];
    for (int i = 0; i < HOST_AUDIO_BUTTONS; i++) labels[i] = button_label(i);
    hw_button_row(in, 6, labels, HOST_AUDIO_BUTTONS, lo->button);
    in.y += button_h + 4;
    in.h = hint_h - line + (int)lo->font;
    lo->hint = in;
}

static int to_client(HwRect r, HwRect *out)
{
    int k = host_pages_view(&g.ui->pages).scale;
    HwRect c = { r.x * k, r.y * k, r.w * k, r.h * k };
    *out = c;
    return r.w > 0 && r.h > 0;
}

int host_audio_page_row(int row, HwRect *out)
{
    HwList l = g.list;
    Layout lo;
    HwRect r;
    if (!g.ui || row < 0 || row > g.count) return 0;
    layout(host_pages_view(&g.ui->pages), &l, &lo);
    return hw_list_row(&l, row, &r) && to_client(hw_rect_intersect(r, l.rect), out);
}

int host_audio_page_button(int button, HwRect *out)
{
    HwList l = g.list;
    Layout lo;
    if (!g.ui || button < 0 || button >= HOST_AUDIO_BUTTONS) return 0;
    layout(host_pages_view(&g.ui->pages), &l, &lo);
    return to_client(lo.button[button], out);
}

/* ---- input -------------------------------------------------------------- */

static int do_choose(void)
{
    int r = HOST_UI_EVENT_HANDLED;
    if (g.row != chosen_row())
        r = host_ui_set_text(g.ui, HOST_UI_SET_AUDIO_DEVICE,
                             g.row ? g.dev[g.row - 1].id : "");
    rescan();
    return r;
}

static int do_button(int i)
{
    switch (i) {
        case HOST_AUDIO_BUTTON_TONE:
            return host_ui_play_test_tone(g.ui);
        case HOST_AUDIO_BUTTON_RESCAN:
            host_ui_clear_message(g.ui);
            rescan();
            return HOST_UI_EVENT_HANDLED;
        default:
            return host_pages_close(&g.ui->pages, HOST_UI_PAGE_AUDIO);
    }
}

static void page_open(void *user)
{
    (void)user;
    host_ui_clear_message(g.ui);
    rescan();
    g.row = chosen_row();
    g.hover_button = g.focus = -1;
    g.list.scroll.offset = 0;
    g.list.scroll.dragging = 0;
}

static void page_close(void *user)
{
    (void)user;
    host_ui_clear_message(g.ui);
}

static int page_key(void *user, HostUiKey key, unsigned mods, HwView view)
{
    (void)user; (void)mods;
    Layout lo;
    layout(view, &g.list, &lo);
    if (hw_focus_key(&g.focus, HOST_AUDIO_BUTTONS, key)) return HOST_UI_EVENT_HANDLED;
    if (hw_list_key(&g.list, &g.row, key)) {
        g.focus = -1;
        host_ui_clear_message(g.ui);
        return HOST_UI_EVENT_HANDLED;
    }
    switch (key) {
        case HOST_UI_KEY_ESCAPE:
        case HOST_UI_KEY_F9:
            return HOST_UI_EVENT_IGNORED;       /* closes the page */
        case HOST_UI_KEY_ENTER:
        case HOST_UI_KEY_SPACE:
            return g.focus >= 0 ? do_button(g.focus) : do_choose();
        default:
            return HOST_UI_EVENT_HANDLED;
    }
}

static int page_char(void *user, uint32_t cp)
{
    (void)user;
    if (cp == 't' || cp == 'T') return do_button(HOST_AUDIO_BUTTON_TONE);
    if (cp == 'r' || cp == 'R') return do_button(HOST_AUDIO_BUTTON_RESCAN);
    return HOST_UI_EVENT_HANDLED;
}

static int page_mouse(void *user, const HwMouse *m, HwView view)
{
    (void)user;
    Layout lo;
    int press = m->type == HW_MOUSE_DOWN && m->button == 0;
    layout(view, &g.list, &lo);
    g.hover_button = -1;
    for (int i = 0; i < HOST_AUDIO_BUTTONS; i++)
        if (hw_rect_contains(&lo.button[i], m->x, m->y)) g.hover_button = i;
    if (press && g.hover_button >= 0) return do_button(g.focus = g.hover_button);
    if (hw_list_mouse(&g.list, m) || !press) return HOST_UI_EVENT_HANDLED;
    int row = hw_list_hit(&g.list, m->x, m->y);
    if (row < 0) return HOST_UI_EVENT_HANDLED;
    g.row = row;
    g.focus = -1;
    return do_choose();
}

/* ---- rendering ---------------------------------------------------------- */

static const char *row_name(int row)
{
    return row ? g.dev[row - 1].name :
                 host_text("audio_output.default", "System default");
}

static void build_now(char *out, size_t outsz)
{
    if (!g.out.enabled || !g.out.open) {
        snprintf(out, outsz, "%s", !g.out.enabled ?
                 host_text("audio_output.off", "This run plays no sound.") :
                 host_text("audio_output.none",
                           "No sound device is open.  Lovelock keeps looking for "
                           "one."));
        return;
    }
    char ms[64];
    unsigned blocks = g.out.buffers ? g.out.buffers : 1;
    snprintf(ms, sizeof ms, g.out.buffers ?
             host_text("audio_output.buffer", "%u ms buffer") :
             host_text("audio_output.block", "%u ms blocks"),
             (blocks * g.out.frames * 1000u + g.out.rate / 2) / g.out.rate);
    snprintf(out, outsz, host_text("audio_output.now", "Now playing on: %s\n"
                                   "%s, %u Hz, %s"),
             g.out.device[0] ? g.out.device : row_name(0),
             g.out.backend, g.out.rate, ms);
}

static const char *help_text(HwColor *col)
{
    *col = HW_COL_TEXT_WARN;
    if (!g.listed && g.out.enabled)
        return host_text("audio_output.unlisted",
                         "This sound driver cannot list its devices.");
    if (g.out.fallback && g.missing >= 0)
        return host_text("audio_output.missing",
                         "The chosen device is not connected.  It is used again as "
                         "soon as it is back.");
    if (g.out.fallback)
        return host_text("audio_output.failed",
                         "The chosen device could not be opened.  Another program "
                         "may be using it.  Lovelock keeps trying.");
    *col = HW_COL_TEXT;
    return g.row ?
        host_text("audio_output.help",
                  "Play on this device.  If it is unplugged, the system default "
                  "takes over until it is back.") :
        host_text("audio_output.default.help",
                  "Play on the device that is set in your system's sound settings.");
}

static void page_render(void *user, HwCtx *c)
{
    (void)user;
    Layout lo;
    char text[AUDIO_DEVICE_NAME_MAX + 200];
    layout(c->view, &g.list, &lo);
    hw_panel(c, lo.panel);
    hw_text(c, lo.title.x, lo.title.y, lo.font,
            host_text("audio_output.title", "Output device"),
            lo.title.w / HW_FONT_W, hw_color(c, HW_COL_TITLE));

    HwFont font = hw_font_for_height(g.list.row_h - 1);
    int chosen = chosen_row();
    int locked = host_ui_setting_locked(g.ui, HOST_UI_SET_AUDIO_DEVICE);
    hw_clip_push(c, g.list.rect);
    for (int row = 0; row <= g.count; row++) {
        HwRect r;
        if (!hw_list_row(&g.list, row, &r)) continue;
        int sel = row == g.row, gone = row && row - 1 == g.missing;
        hw_list_draw_row(c, r, sel ? HW_SELECTED | (g.focus < 0 ? 0 : HW_INACTIVE) : 0);
        snprintf(text, sizeof text, "%s %s%s", row == chosen ? "(*)" : "( )",
                 row_name(row),
                 gone ? host_text("audio_output.gone", " (not connected)") : "");
        HwColor col = gone || locked ?
            (sel ? HW_COL_TEXT_SELECTED_DISABLED : HW_COL_TEXT_DISABLED) :
            (sel ? HW_COL_TEXT_SELECTED : HW_COL_TEXT);
        hw_text(c, r.x + 4, r.y + (r.h - (int)font) / 2, font, text,
                (r.w - 8) / HW_FONT_W, hw_color(c, col));
    }
    hw_clip_pop(c);
    hw_list_draw_scrollbar(c, &g.list);

    HwRect rule = { lo.now.x, lo.now.y - 3, lo.now.w, 1 };
    hw_fill(c, rule, hw_color(c, HW_COL_PANEL_BORDER));
    int gap = lo.font == HW_FONT_8 ? 1 : 2;
    build_now(text, sizeof text);
    hw_clip_push(c, lo.now);
    hw_text_box(c, lo.now, lo.font, text, gap, hw_color(c, HW_COL_TEXT_VALUE));
    hw_clip_pop(c);
    HwColor col;
    const char *help = help_text(&col);
    hw_clip_push(c, lo.help);
    hw_text_box(c, lo.help, lo.font, help, gap, hw_color(c, col));
    hw_clip_pop(c);

    for (int i = 0; i < HOST_AUDIO_BUTTONS; i++)
        hw_button(c, lo.button[i], button_label(i),
                  (i == g.hover_button ? HW_HOVERED : 0) |
                  (i == g.focus ? HW_FOCUSED : 0));

    const char *msg = g.ui->status;
    hw_text_lines(c, lo.hint, lo.font, *msg ? msg :
            host_text("audio_output.hint",
                      "Enter use  T test tone  R look again  Esc back"),
            gap,
            hw_color(c, !*msg ? HW_COL_TEXT_MUTED : g.ui->status_is_error ?
                     HW_COL_TEXT_ERROR : HW_COL_TEXT_OK));
}

static const HostPageDef g_page = {
    HOST_UI_PAGE_AUDIO, HOST_PAGE_MODAL,
    page_open, page_close, page_render, page_key, page_char, page_mouse
};

int host_audio_page_register(HostUi *ui)
{
    memset(&g, 0, sizeof g);
    g.ui = ui;
    g.missing = -1;
    g.hover_button = -1;
    return host_pages_register(&ui->pages, &g_page, NULL);
}

void host_audio_page_refresh(void)
{
    if (!g.ui || !host_pages_is_open(&g.ui->pages, HOST_UI_PAGE_AUDIO)) return;
    rescan();
    host_pages_invalidate(&g.ui->pages);
}
