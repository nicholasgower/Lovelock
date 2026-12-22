/* save_ui.c - see save_ui.h. */
#include "save_ui.h"

#include "export_file.h"
#include "host_osd.h"
#include "host_text.h"
#include "pla_file.h"
#include "save_service.h"
#include "../runtime16.h"

#include <stdio.h>
#include <string.h>

#define ERROR_MS 5000ul         /* longer than HOST_OSD_BRIEF_MS: more to read */

enum { CANCEL = 0, LOAD, BUTTONS };

static struct {
    HostPages *pages;
    char game_dir[1024];
    int want_save, want_load;   /* slot, from a shortcut */
    SaveTicket ticket;
    SaveOp op;
    int asking;                 /* the question is open */
    int focus, hover, accepted;
    char path[2048];
    char label[96];
} g;

/* ---- the question ------------------------------------------------------- */

typedef struct Layout {
    HwRect panel, title, body, button[BUTTONS];
    HwFont font;
} Layout;

static const char *body_text(void)
{
    return host_text("save.confirm_body",
                     "The current planet has unsaved progress. "
                     "If you load another one now, that progress is lost.");
}

static void layout(HwView v, Layout *lo)
{
    int small = v.w < 380 || v.h < 240;
    int w = v.w - 16, pad = small ? 8 : 14, bh = small ? 16 : 20, bw = 96;
    if (w > 440) w = 440;
    lo->font = small ? HW_FONT_8 : HW_FONT_14;
    int line = (int)lo->font + 2;
    int body_h = hw_text_wrap_count(body_text(), (w - 2 * pad) / HW_FONT_W) * line;
    int h = pad + line + 6 + body_h + 10 + bh + pad;
    HwRect p = { (v.w - w) / 2, (v.h - h) / 2, w, h };
    HwRect r = { p.x + pad, p.y + pad, w - 2 * pad, (int)lo->font };
    lo->panel = p;
    lo->title = r;
    r.y += line + 6;
    r.h = body_h;
    lo->body = r;
    HwRect b = { p.x + w - pad - 2 * bw - 10, p.y + h - pad - bh, bw, bh };
    lo->button[CANCEL] = b;
    b.x += bw + 10;
    lo->button[LOAD] = b;
}

static void page_open(void *user)
{
    (void)user;
    g.focus = CANCEL;
    g.hover = -1;
    g.accepted = 0;
}

static void page_render(void *user, HwCtx *c)
{
    static const HwColor title = HW_COL_TITLE, text = HW_COL_TEXT;
    char s[160];
    Layout lo;
    (void)user;
    layout(c->view, &lo);
    hw_panel(c, lo.panel);
    snprintf(s, sizeof s, host_text("save.confirm_title", "Load %s?"), g.label);
    hw_text(c, lo.title.x, lo.title.y, lo.font, s, lo.title.w / HW_FONT_W,
            hw_color(c, title));
    hw_text_box(c, lo.body, lo.font, body_text(), 2, hw_color(c, text));
    for (int i = 0; i < BUTTONS; i++)
        hw_button(c, lo.button[i],
                  i == LOAD ? host_text("save.confirm_load", "Load")
                            : host_text("save.confirm_cancel", "Cancel"),
                  (g.focus == i ? HW_FOCUSED : 0) | (g.hover == i ? HW_HOVERED : 0));
}

static int choose(int button)
{
    g.accepted = button == LOAD;
    host_pages_close(g.pages, SAVE_UI_PAGE);    /* save_ui_poll() goes on */
    return HOST_UI_EVENT_HANDLED;
}

static int page_key(void *user, HostUiKey key, unsigned mods, HwView view)
{
    (void)user; (void)mods; (void)view;
    switch (key) {
        case HOST_UI_KEY_LEFT: case HOST_UI_KEY_RIGHT:
        case HOST_UI_KEY_UP: case HOST_UI_KEY_DOWN:
        case HOST_UI_KEY_TAB: case HOST_UI_KEY_BACKTAB:
            g.focus = !g.focus;
            return HOST_UI_EVENT_HANDLED;
        case HOST_UI_KEY_ENTER: case HOST_UI_KEY_SPACE:
            return choose(g.focus);
        case HOST_UI_KEY_ESCAPE: case HOST_UI_KEY_F9:
            return choose(CANCEL);
        default:
            return HOST_UI_EVENT_HANDLED;
    }
}

static int page_mouse(void *user, const HwMouse *m, HwView view)
{
    Layout lo;
    int hit = -1;
    (void)user;
    layout(view, &lo);
    for (int i = 0; i < BUTTONS; i++)
        if (hw_rect_contains(&lo.button[i], m->x, m->y)) hit = i;
    g.hover = hit;
    if (m->type == HW_MOUSE_DOWN && m->button == 0 && hit >= 0) choose(hit);
    return HOST_UI_EVENT_HANDLED;
}

static const HostPageDef g_page = {
    .id = SAVE_UI_PAGE, .layer = HOST_PAGE_MODAL, .open = page_open,
    .render = page_render, .key = page_key, .mouse = page_mouse,
};

int save_ui_button(int button, HwRect *out)
{
    Layout lo;
    if (!g.asking || button < 0 || button >= BUTTONS) return 0;
    HwView v = host_pages_view(g.pages);
    layout(v, &lo);
    HwRect r = lo.button[button];
    r.x *= v.scale; r.y *= v.scale; r.w *= v.scale; r.h *= v.scale;
    *out = r;
    return 1;
}

/* ---- status text -------------------------------------------------------- */

static void show(const char *text, unsigned long ms, unsigned long now)
{
    host_osd_show(text, ms, now);
    if (trace_enabled()) trace_log("[HOST] osd \"%s\"\n", text);
}

static void report(const SaveOutcome *o, unsigned long now)
{
    char s[400];
    int n;
    const char *why;
    switch (o->result) {
        case SAVE_OK:
            snprintf(s, sizeof s, g.op == SAVE_OP_SAVE ?
                     host_text("save.saved", "Saved: %s") :
                     host_text("save.loaded", "Loaded: %s"), g.label);
            show(s, HOST_OSD_BRIEF_MS, now);
            return;
        case SAVE_FAIL_CANCELLED:
        case SAVE_FAIL_UNSAVED:
            return;
        case SAVE_FAIL_TIMED_OUT:
            show(host_text("osd.busy", "Not available right now"),
                 HOST_OSD_BRIEF_MS, now);
            return;
        case SAVE_FAIL_NO_PLANET:
            show(host_text("osd.no_planet", "No planet is loaded"),
                 HOST_OSD_BRIEF_MS, now);
            return;
        case SAVE_FAIL_NOT_FOUND:
            why = host_text("save.not_found", "There is no save here.");
            break;
        case SAVE_FAIL_BAD_FILE:
            why = pla_load_error_text(o->file_errors);
            break;
        case SAVE_FAIL_NOT_WRITABLE:
            why = host_text("save.not_writable",
                            "Not saved: the file or folder is read-only.");
            break;
        case SAVE_FAIL_WRITE:
            why = host_text("save.write_failed",
                            "Not saved: the disk may be full. "
                            "The old save is unchanged.");
            break;
        default:
            why = o->planet_lost
                ? host_text("save.planet_lost",
                            "Loading failed and the planet was lost.")
                : pla_load_error_text(PLA_ERR_IO);
            break;
    }
    /* Keep the reason whole; the label is what gets cut. */
    n = snprintf(s, sizeof s, "%.40s: %s", g.label, why);
    (void)n;
    fprintf(stderr, "[SAVE] %s '%s': %s\n",
            g.op == SAVE_OP_SAVE ? "save to" : "load of", g.path, why);
    show(s, ERROR_MS, now);
}

/* ---- requests ----------------------------------------------------------- */

static int unfinished(void)
{
    return g.ticket || g.asking || save_service_busy();
}

static int submit(SaveOp op, unsigned flags)
{
    SaveRequest r;
    memset(&r, 0, sizeof r);
    r.op = op;
    r.flags = flags;
    r.path = g.path;
    r.max_wait_ms = SAVE_UI_WAIT_MS;
    g.op = op;
    g.ticket = save_service_request(&r);
    return g.ticket != 0;
}

static int set_target(const char *path, const char *label)
{
    if (!path || !*path || strlen(path) >= sizeof g.path) return 0;
    snprintf(g.path, sizeof g.path, "%s", path);
    snprintf(g.label, sizeof g.label, "%s", label ? label : "");
    return 1;
}

int save_ui_load(const char *path, const char *label)
{
    return !unfinished() && set_target(path, label) && submit(SAVE_OP_LOAD, 0);
}

int save_ui_init(HostPages *pages, const char *game_dir)
{
    memset(&g, 0, sizeof g);
    snprintf(g.game_dir, sizeof g.game_dir, "%s", game_dir ? game_dir : "");
    if (!pages || host_pages_register(pages, &g_page, NULL) != 0) return -1;
    g.pages = pages;
    return 0;
}

void save_ui_quick_save(int slot) { g.want_save = slot; }
void save_ui_quick_load(int slot) { g.want_load = slot; }

static void quick(SaveOp op, int slot, unsigned long now)
{
    char path[64], label[64], err[600];
    if (slot < 1 || slot > SAVE_UI_SLOTS || unfinished()) return;
    snprintf(path, sizeof path, SAVE_UI_SLOT_DIR "/slot_%d.pla", slot);
    snprintf(label, sizeof label, host_text("save.slot", "Slot %d"), slot);
    set_target(path, label);
    if (op == SAVE_OP_SAVE &&
        (export_dir_prepare("work", g.game_dir, err, sizeof err) != 0 ||
         export_dir_prepare(SAVE_UI_SLOT_DIR, g.game_dir, err, sizeof err) != 0)) {
        SaveOutcome o = { SAVE_FAIL_NOT_WRITABLE, 0, 0 };
        fprintf(stderr, "[SAVE] quick slots: %s\n", err);
        g.op = op;
        report(&o, now);
        return;
    }
    (void)submit(op, 0);
}

void save_ui_poll(unsigned long now)
{
    SaveOutcome o;
    int save = g.want_save, load = g.want_load;
    g.want_save = g.want_load = 0;
    if (save) quick(SAVE_OP_SAVE, save, now);
    else if (load) quick(SAVE_OP_LOAD, load, now);

    if (g.asking && !host_pages_is_open(g.pages, SAVE_UI_PAGE)) {
        g.asking = 0;
        if (trace_enabled())
            trace_log("[HOST] load question: %s\n", g.accepted ? "load" : "cancel");
        if (g.accepted) (void)submit(SAVE_OP_LOAD, SAVE_DISCARD_UNSAVED);
    }
    if (!g.ticket) return;
    SaveState s = save_service_poll(g.ticket, &o);
    if (s == SAVE_STATE_PENDING || s == SAVE_STATE_RUNNING) return;
    g.ticket = 0;
    if (s != SAVE_STATE_DONE) return;
    if (o.result == SAVE_FAIL_UNSAVED && g.op == SAVE_OP_LOAD && g.pages) {
        g.asking = 1;
        host_pages_open(g.pages, SAVE_UI_PAGE);
        if (trace_enabled()) trace_log("[HOST] load question: open\n");
        return;
    }
    report(&o, now);
}
