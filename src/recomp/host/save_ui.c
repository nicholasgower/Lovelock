/* save_ui.c - see save_ui.h. */
#include "save_ui.h"

#include "guest_command.h"
#include "host_osd.h"
#include "host_path.h"
#include "host_text.h"
#include "save_paths.h"
#include "save_service.h"
#include "../runtime16.h"

#include <stdio.h>
#include <string.h>

#define ERROR_MS 5000ul         /* longer than HOST_OSD_BRIEF_MS: more to read */

enum { CANCEL = 0, LOAD, BUTTONS };

static struct {
    HostPages *pages;
    SaveOp want_op;             /* from a shortcut; 0 = nothing */
    int want_slot;
    char note[96];              /* a request that was dropped */
    int note_wanted, note_again;
    int hint;                   /* a confirmed load may need the player */
    unsigned long hint_at;
    unsigned long note_until;
    SaveTicket ticket;
    SaveOp op;
    int asking;                 /* the question is open */
    int in_game;                /* it is about the game's own Load Planet */
    int focus, hover, accepted;
    char path[HOST_PATH_MAX];
    char label[96];
    char planet[SAVE_PLANET_MAX];   /* in the file; "" if not known yet */
} g;

static void drop(SaveOp op, const char *label);

/* ---- the question ------------------------------------------------------- */

typedef struct Layout {
    HwRect panel, title, body, button[BUTTONS];
    HwFont font;
} Layout;

/* "Slot 1 (Mars)" */
static const char *target_text(void)
{
    static char s[200];
    if (g.planet[0]) snprintf(s, sizeof s, "%s (%s)", g.label, g.planet);
    else snprintf(s, sizeof s, "%s", g.label);
    return s;
}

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
    host_pages_question(g.pages);
    g.focus = CANCEL;
    g.hover = -1;
    g.accepted = 0;
}

static void page_render(void *user, HwCtx *c)
{
    static const HwColor title = HW_COL_TITLE, text = HW_COL_TEXT;
    char s[240];
    Layout lo;
    (void)user;
    layout(c->view, &lo);
    hw_panel(c, lo.panel);
    if (g.in_game)
        snprintf(s, sizeof s, "%s", host_text("save.confirm_any",
                                              "Load another planet?"));
    else
        snprintf(s, sizeof s, host_text("save.confirm_title", "Load %s?"),
                 target_text());
    hw_text(c, lo.title.x, lo.title.y, lo.font, s, lo.title.w / HW_FONT_W,
            hw_color(c, title));
    hw_text_box(c, lo.body, lo.font, body_text(), 2, hw_color(c, text));
    for (int i = 0; i < BUTTONS; i++)
        hw_button(c, lo.button[i],
                  i == LOAD ? host_text("save.confirm_load", "Load")
                            : host_text("save.confirm_cancel", "Cancel"),
                  (g.focus == i ? HW_FOCUSED : 0) | (g.hover == i ? HW_HOVERED : 0));
}

static void ask(int in_game)
{
    g.asking = 1;
    g.in_game = in_game;
    host_pages_open(g.pages, SAVE_UI_PAGE);
    if (trace_enabled()) trace_log("[HOST] load question: open\n");
}

/* Ahead of a resume, so that a pause held for the pages lasts until the game's
 * dialog is done. */
static int open_in_game(void)
{
    return guest_command_submit(GUEST_CMD_LOAD_PLANET, GUEST_CMD_FIRST, 0) != 0;
}

static int choose(int button)
{
    g.accepted = button == LOAD;
    if (g.in_game && g.accepted && !open_in_game())
        drop(SAVE_OP_LOAD, g.label);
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

/* Copy UTF-8 text, cutting only between characters. */
static void copy_text(char *out, size_t n, const char *s)
{
    size_t len = strlen(s);
    if (len >= n)
        for (len = n - 1; len && ((unsigned char)s[len] & 0xC0) == 0x80; ) len--;
    memcpy(out, s, len);
    out[len] = 0;
}

static void show(const char *text, unsigned long ms, unsigned long now)
{
    /* Do not lose a note that was hardly on screen. */
    if (text != g.note && g.note[0] && (long)(g.note_until - now) > 0)
        g.note_again = 1;
    host_osd_show(text, ms, now);
    if (trace_enabled()) trace_log("[HOST] osd \"%s\"\n", text);
}

static void report(const SaveOutcome *o, unsigned long now)
{
    char s[400], name[48];
    const char *why = save_outcome_text(o);
    switch (o->result) {
        case SAVE_OK:
            snprintf(s, sizeof s, g.op == SAVE_OP_SAVE ?
                     host_text("save.saved", "Saved: %s") :
                     host_text("save.loaded", "Loaded: %s"), target_text());
            show(s, HOST_OSD_BRIEF_MS, now);
            return;
        case SAVE_FAIL_CANCELLED:
        case SAVE_FAIL_UNSAVED:
            return;
        case SAVE_FAIL_TIMED_OUT:
        case SAVE_FAIL_NO_PLANET:
            show(why, HOST_OSD_BRIEF_MS, now);
            return;
        default:
            break;
    }
    /* Keep the reason whole; the label is what gets cut. */
    copy_text(name, sizeof name, g.label);
    snprintf(s, sizeof s, "%s: %s", name, why);
    fprintf(stderr, "[SAVE] %s '%s': %s\n",
            g.op == SAVE_OP_SAVE ? "save to" : "load of", g.path, why);
    show(s, ERROR_MS, now);
}

/* ---- requests ----------------------------------------------------------- */

static int unfinished(void)
{
    return g.ticket || g.asking;     /* the service may have an autosave waiting */
}

static int submit(SaveOp op, unsigned flags, unsigned long max_wait_ms)
{
    SaveRequest r;
    memset(&r, 0, sizeof r);
    r.op = op;
    r.flags = flags;
    r.path = g.path;
    r.max_wait_ms = max_wait_ms;
    g.op = op;
    g.ticket = save_service_request(&r);
    return g.ticket != 0;
}

static int set_target(const char *path, const char *label)
{
    if (!path || !*path || strlen(path) >= sizeof g.path) return 0;
    snprintf(g.path, sizeof g.path, "%s", path);
    copy_text(g.label, sizeof g.label, label ? label : "");
    g.planet[0] = 0;
    return 1;
}

/* Another request is unfinished: drop this one, and say so. */
static void drop(SaveOp op, const char *label)
{
    char name[40];
    copy_text(name, sizeof name, label ? label : "");
    snprintf(g.note, sizeof g.note, op == SAVE_OP_SAVE ?
             host_text("save.busy_save", "%s: not saved, Lovelock is busy") :
             host_text("save.busy_load", "%s: not loaded, Lovelock is busy"), name);
    g.note_wanted = 1;
}

static void slot_label(int slot, char *out, size_t n)
{
    snprintf(out, n, host_text("save.slot", "Slot %d"), slot);
}

int save_ui_load(const char *path, const char *label)
{
    if (!unfinished() && set_target(path, label) && submit(SAVE_OP_LOAD, 0, SAVE_UI_WAIT_MS))
        return 1;
    drop(SAVE_OP_LOAD, label);
    return 0;
}

int save_ui_load_in_game(const struct CPU *cpu)
{
    const char *label = host_text("save.in_game", "Load Planet");
    if (!unfinished() && set_target("-", label)) {
        if (g.pages && save_service_unsaved(cpu) && !save_service_game_asks(cpu)) {
            ask(1);
            return 1;
        }
        if (open_in_game()) return 1;
    }
    drop(SAVE_OP_LOAD, label);
    return 0;
}

int save_ui_init(HostPages *pages)
{
    memset(&g, 0, sizeof g);
    if (!pages || host_pages_register(pages, &g_page, NULL) != 0) return -1;
    g.pages = pages;
    return 0;
}

static void want(SaveOp op, int slot)
{
    char label[64];
    if (slot < 1 || slot > SAVE_UI_SLOTS) return;
    if (!g.want_op) {
        g.want_op = op;
        g.want_slot = slot;
        return;
    }
    slot_label(slot, label, sizeof label);
    drop(op, label);
}

void save_ui_quick_save(int slot) { want(SAVE_OP_SAVE, slot); }
void save_ui_quick_load(int slot) { want(SAVE_OP_LOAD, slot); }

static void quick(SaveOp op, int slot, unsigned long now)
{
    char dir[HOST_PATH_MAX - 16], path[HOST_PATH_MAX], label[64], err[600];
    slot_label(slot, label, sizeof label);
    if (unfinished()) {
        drop(op, label);
        return;
    }
    if (!save_dir_path(SAVE_DIR_QUICK, dir, sizeof dir)) return;
    snprintf(path, sizeof path, "%s/slot_%d.pla", dir, slot);
    set_target(path, label);
    if (op == SAVE_OP_SAVE &&
        !save_dir_prepare(dir, sim_runtime_game_dir(), err, sizeof err)) {
        SaveOutcome o;
        memset(&o, 0, sizeof o);
        o.result = SAVE_FAIL_NOT_WRITABLE;
        fprintf(stderr, "[SAVE] quick slots: %s\n", err);
        if (!save_path_check(path, sim_runtime_game_dir(), err, sizeof err))
            o.result = SAVE_FAIL_REFUSED;
        g.op = op;
        report(&o, now);
        return;
    }
    if (!submit(op, 0, SAVE_UI_WAIT_MS)) drop(op, label);
}

void save_ui_poll(unsigned long now)
{
    SaveOutcome o;
    SaveOp op = g.want_op;
    g.want_op = (SaveOp)0;
    if (op) quick(op, g.want_slot, now);
    if (g.note_wanted || (g.note_again && !host_osd_text()[0])) {
        g.note_until = g.note_wanted ? now + HOST_OSD_BRIEF_MS : now;
        g.note_wanted = g.note_again = 0;
        show(g.note, HOST_OSD_BRIEF_MS, now);
    }

    if (g.asking && !host_pages_is_open(g.pages, SAVE_UI_PAGE)) {
        g.asking = 0;
        if (trace_enabled())
            trace_log("[HOST] load question: %s\n", g.accepted ? "load" : "cancel");
        /* The player has decided, so wait as long as it takes: the game may
         * be showing an event notice behind the question. */
        if (g.accepted && !g.in_game) {
            if (!submit(SAVE_OP_LOAD, SAVE_DISCARD_UNSAVED, 0))
                drop(SAVE_OP_LOAD, g.label);
            g.hint_at = now + SAVE_UI_WAIT_MS;
            g.hint = g.ticket != 0;
        }
    }
    if (!g.ticket) return;
    SaveState s = save_service_poll(g.ticket, &o);
    if (s == SAVE_STATE_PENDING && g.hint && (long)(now - g.hint_at) >= 0) {
        g.hint = 0;
        show(host_text("save.load_waiting", "Close the game's message to go on "
                       "loading."), ERROR_MS, now);
    }
    if (s == SAVE_STATE_PENDING || s == SAVE_STATE_RUNNING) return;
    g.hint = 0;
    g.ticket = 0;
    if (s != SAVE_STATE_DONE) return;
    memcpy(g.planet, o.planet, sizeof g.planet);
    if (o.result == SAVE_FAIL_UNSAVED && g.op == SAVE_OP_LOAD && g.pages) {
        ask(0);
        return;
    }
    report(&o, now);
}
