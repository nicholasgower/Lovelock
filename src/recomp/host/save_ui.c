/* save_ui.c - see save_ui.h. */
#include "save_ui.h"

#include "guest_command.h"
#include "host_osd.h"
#include "host_path.h"
#include "host_text.h"
#include "save_paths.h"
#include "save_service.h"
#include "../file_dialog.h"
#include "../runtime16.h"

#include <stdio.h>
#include <string.h>

#define ERROR_MS 5000ul         /* longer than HOST_OSD_BRIEF_MS: more to read */

typedef enum Question { ASK_NOTHING, ASK_LOAD, ASK_LOAD_IN_GAME, ASK_LEAVE } Question;

/* Buttons of each question. */
enum { LOAD_CANCEL, LOAD_LOAD, LOAD_BUTTONS };
enum { LEAVE_SAVE, LEAVE_DISCARD, LEAVE_CANCEL, LEAVE_BUTTONS };
#define MAX_BUTTONS LEAVE_BUTTONS

typedef enum Leaving {
    STAY,
    LEAVE_ASK,                  /* once other requests are finished */
    LEAVE_ASKING,
    LEAVE_SAVING,
    LEAVE_READY
} Leaving;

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
    int opening;                /* the target came through save_ui_open() */
    Question asking;            /* the question that is open */
    int focus, hover, choice;
    Leaving leaving;
    SaveUiLeave leave_how;
    int leave_saved;
    const CPU *cpu;             /* while leaving */
    int save_first;             /* want_op came before the window was closed */
    SaveUiAskName ask_name;
    char path[HOST_PATH_MAX];
    char label[96];
    char planet[SAVE_PLANET_MAX];   /* in the file; "" if not known yet */
} g;

static void drop(SaveOp op, const char *label);

/* ---- the question ------------------------------------------------------- */

typedef struct Layout {
    HwRect panel, title, body, button[MAX_BUTTONS];
    HwFont font;
} Layout;

static int buttons(void)
{
    return g.asking == ASK_LEAVE ? LEAVE_BUTTONS : LOAD_BUTTONS;
}

static int cancel_button(void)
{
    return g.asking == ASK_LEAVE ? LEAVE_CANCEL : LOAD_CANCEL;
}

static const char *button_text(int i)
{
    if (g.asking == ASK_LEAVE)
        return i == LEAVE_SAVE ? host_text("save.leave_save", "Save") :
               i == LEAVE_DISCARD ? host_text("save.leave_discard", "Don't save") :
                                    host_text("save.confirm_cancel", "Cancel");
    return i == LOAD_LOAD ? host_text("save.confirm_load", "Load")
                          : host_text("save.confirm_cancel", "Cancel");
}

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
    if (g.asking == ASK_LEAVE)
        return host_text("save.leave_body",
                         "The current planet has unsaved progress. "
                         "If you don't save it now, that progress is lost.");
    return host_text("save.confirm_body",
                     "The current planet has unsaved progress. "
                     "If you load another one now, that progress is lost.");
}

static void layout(HwView v, Layout *lo)
{
    int small = v.w < 380 || v.h < 240;
    int w = v.w - 16, pad = small ? 8 : 14, bh = small ? 16 : 20;
    int bw = small ? 88 : 96, n = buttons();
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
    HwRect b = { p.x + w - pad - n * bw - (n - 1) * 10, p.y + h - pad - bh, bw, bh };
    for (int i = 0; i < n; i++, b.x += bw + 10) lo->button[i] = b;
}

static void page_open(void *user)
{
    (void)user;
    host_pages_question(g.pages);
    g.focus = g.choice = cancel_button();
    g.hover = -1;
}

static void page_render(void *user, HwCtx *c)
{
    static const HwColor title = HW_COL_TITLE, text = HW_COL_TEXT;
    char s[240];
    Layout lo;
    (void)user;
    layout(c->view, &lo);
    hw_panel(c, lo.panel);
    if (g.asking == ASK_LEAVE)
        snprintf(s, sizeof s, "%s", g.leave_how == SAVE_UI_RESTART ?
                 host_text("save.restart_title", "Save before restarting?") :
                 host_text("save.close_title", "Save before closing?"));
    else if (g.asking == ASK_LOAD_IN_GAME)
        snprintf(s, sizeof s, "%s", host_text("save.confirm_any",
                                              "Load another planet?"));
    else
        snprintf(s, sizeof s, host_text("save.confirm_title", "Load %s?"),
                 target_text());
    hw_text(c, lo.title.x, lo.title.y, lo.font, s, lo.title.w / HW_FONT_W,
            hw_color(c, title));
    hw_text_box(c, lo.body, lo.font, body_text(), 2, hw_color(c, text));
    for (int i = 0; i < buttons(); i++)
        hw_button(c, lo.button[i], button_text(i),
                  (g.focus == i ? HW_FOCUSED : 0) | (g.hover == i ? HW_HOVERED : 0));
}

static void ask(Question q)
{
    g.asking = q;
    host_pages_open(g.pages, SAVE_UI_PAGE);
    if (trace_enabled())
        trace_log("[HOST] %s question: open\n", q == ASK_LEAVE ? "leave" : "load");
}

/* Ahead of a resume, so that a pause held for the pages lasts until the game's
 * dialog is done. */
static int open_in_game(void)
{
    return guest_command_submit(GUEST_CMD_LOAD_PLANET, GUEST_CMD_FIRST, 0) != 0;
}

static int choose(int button)
{
    g.choice = button;
    /* Now, not in save_ui_poll(): see open_in_game(). */
    if (g.asking == ASK_LOAD_IN_GAME && button == LOAD_LOAD && !g.leaving &&
        !open_in_game())
        drop(SAVE_OP_LOAD, g.label);
    host_pages_close(g.pages, SAVE_UI_PAGE);    /* save_ui_poll() goes on */
    return HOST_UI_EVENT_HANDLED;
}

static int page_key(void *user, HostUiKey key, unsigned mods, HwView view)
{
    (void)user; (void)mods; (void)view;
    switch (key) {
        case HOST_UI_KEY_RIGHT: case HOST_UI_KEY_DOWN: case HOST_UI_KEY_TAB:
            g.focus = (g.focus + 1) % buttons();
            return HOST_UI_EVENT_HANDLED;
        case HOST_UI_KEY_LEFT: case HOST_UI_KEY_UP: case HOST_UI_KEY_BACKTAB:
            g.focus = (g.focus + buttons() - 1) % buttons();
            return HOST_UI_EVENT_HANDLED;
        case HOST_UI_KEY_ENTER: case HOST_UI_KEY_SPACE:
            return choose(g.focus);
        case HOST_UI_KEY_ESCAPE: case HOST_UI_KEY_F9:
            return choose(cancel_button());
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
    for (int i = 0; i < buttons(); i++)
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
    if (!g.asking || button < 0 || button >= buttons()) return 0;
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
            if (g.leaving) return;
            snprintf(s, sizeof s, g.op == SAVE_OP_SAVE ?
                     host_text("save.saved", "Saved: %s") :
                     host_text("save.loaded", "Loaded: %s"), target_text());
            show(s, HOST_OSD_BRIEF_MS, now);
            return;
        case SAVE_FAIL_CANCELLED:
        case SAVE_FAIL_UNSAVED:
            return;
        case SAVE_FAIL_TIMED_OUT:
            if (g.leaving)
                why = host_text("save.leave_busy", "Not saved: close the game's "
                                "menu or dialog first, then try again.");
            /* fall through */
        case SAVE_FAIL_NO_PLANET:
            show(why, g.leaving ? ERROR_MS : HOST_OSD_BRIEF_MS, now);
            return;
        default:
            break;
    }
    /* Keep the reason whole; the label is what gets cut. */
    copy_text(name, sizeof name, g.label);
    snprintf(s, sizeof s, "%s: %s", name, why);
    fprintf(stderr, "[SAVE] %s '%s': %s\n",
            g.op == SAVE_OP_SAVE ? "save to" : "load of", g.path, why);
    if (o->result == SAVE_FAIL_NO_FOLDER) {
        char dir[HOST_PATH_MAX], full[HOST_PATH_MAX], shown[200];
        if (host_path_dir(g.path, dir, sizeof dir) &&
            host_path_abs(dir, full, sizeof full)) {
            size_t n = strlen(s);
            copy_text(shown, sizeof shown, full);
            snprintf(s + n, sizeof s - n, " (%s)", shown);
        }
    }
    show(s, ERROR_MS, now);
}

/* ---- requests ----------------------------------------------------------- */

static int unfinished(void)
{
    /* The service may have an autosave waiting; it gives way. */
    return g.ticket || g.asking || (g.leaving && !g.save_first);
}

static int submit(SaveOp op, unsigned flags, unsigned long max_wait_ms)
{
    SaveRequest r;
    memset(&r, 0, sizeof r);
    r.op = op;
    r.flags = flags | (g.opening ? SAVE_ASK_PROTECTION : 0);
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
    g.opening = 0;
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

int save_ui_open(const char *path, const char *label)
{
    if (!g.leaving && g.opening && g.asking == ASK_LOAD) {
        host_pages_close(g.pages, SAVE_UI_PAGE);
        g.asking = ASK_NOTHING;
    }
    if (!g.leaving && g.opening && g.ticket && save_service_cancel(g.ticket) == 0)
        g.ticket = 0;
    if (!unfinished() && set_target(path, label)) {
        if (g.pages) host_pages_close_all(g.pages);     /* they hold the game */
        g.opening = 1;
        if (submit(SAVE_OP_LOAD, 0, 0)) {
            g.hint = 1;
            g.hint_at = 0;                  /* save_ui_poll() knows the time */
            return 1;
        }
    }
    drop(SAVE_OP_LOAD, label);
    return 0;
}

int save_ui_load_in_game(const struct CPU *cpu)
{
    const char *label = host_text("save.in_game", "Load Planet");
    if (!unfinished() && set_target("-", label)) {
        if (g.pages && save_service_unsaved(cpu) && !save_service_game_asks(cpu)) {
            ask(ASK_LOAD_IN_GAME);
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
        o.result = host_path_kind(".") == HOST_PATH_DIR ? SAVE_FAIL_NOT_WRITABLE
                                                        : SAVE_FAIL_NO_FOLDER;
        fprintf(stderr, "[SAVE] quick slots: %s\n", err);
        if (!save_path_check(path, sim_runtime_game_dir(), err, sizeof err))
            o.result = SAVE_FAIL_REFUSED;
        g.op = op;
        report(&o, now);
        return;
    }
    if (!submit(op, 0, SAVE_UI_WAIT_MS)) drop(op, label);
}

/* ---- leaving ------------------------------------------------------------ */

void save_ui_set_ask_name(SaveUiAskName fn) { g.ask_name = fn; }

int save_ui_may_leave(const CPU *cpu, SaveUiLeave how)
{
    if (g.leaving) return 0;
    g.save_first = g.want_op == SAVE_OP_SAVE;
    int saving = g.save_first || (g.ticket && g.op == SAVE_OP_SAVE);
    if (!g.pages || (!saving && !save_service_unsaved(cpu))) return 1;
    /* A confirmed load can wait forever.  One that is running finishes. */
    if (g.ticket && g.op == SAVE_OP_LOAD && save_service_cancel(g.ticket) == 0)
        drop(SAVE_OP_LOAD, g.label);
    g.cpu = cpu;
    g.leave_how = how;
    g.leave_saved = 0;
    g.leaving = LEAVE_ASK;
    return 0;
}

/* A quick-save asked for just before failed.  If nothing else keeps the game
 * open, stay, so that the player can read why. */
static void quick_save_failed(void)
{
    if (g.leaving != LEAVE_ASK || save_service_unsaved(g.cpu)) return;
    g.leaving = STAY;
    host_pages_close_all(g.pages);
}

SaveUiLeave save_ui_leave_ready(void)
{
    if (g.leaving != LEAVE_READY) return (SaveUiLeave)0;
    g.leaving = STAY;
    return g.leave_how;
}

int save_ui_leave_saved(void) { return g.leave_saved; }

/* Save to the planet's own file, or ask for one.  A file that somebody else has
 * changed may be a newer planet from another computer, so ask then too. */
static void leave_save(unsigned long now)
{
    static char path[HOST_PATH_MAX];
    char title[300], name[128];
    int r = FILE_DIALOG_RESULT_CHOSEN;
    SaveFileChange change = save_service_file_change();
    snprintf(path, sizeof path, "%s", save_service_current_file());
    if (change) {
        copy_text(name, sizeof name, host_path_base(path));
        snprintf(title, sizeof title, change == SAVE_FILE_GONE ?
                 host_text("save.file_gone", "%s is no longer there. Where should the "
                           "planet be saved?") :
                 host_text("save.file_changed", "%s was changed outside this game. "
                           "Where should the planet be saved?"), name);
    }
    if (!path[0] || change)
        r = g.ask_name ? g.ask_name(change ? title : NULL, path, sizeof path)
                       : FILE_DIALOG_RESULT_UNAVAILABLE;
    if (r == FILE_DIALOG_RESULT_CHOSEN && set_target(path, host_path_base(path)) &&
        submit(SAVE_OP_SAVE, 0, SAVE_UI_WAIT_MS)) {
        g.leaving = LEAVE_SAVING;
        return;
    }
    g.leaving = STAY;
    show(r == FILE_DIALOG_RESULT_CANCELLED
         ? host_text("save.leave_cancelled", "Not saved, so the game stays open.")
         : host_text("save.leave_no_dialog", "Not saved: the Save dialog did not "
                     "work. Use File > Save Planet."), ERROR_MS, now);
}

static void leave_answer(unsigned long now)
{
    static const char *const name[] = { "save", "discard", "cancel" };
    if (trace_enabled()) trace_log("[HOST] leave question: %s\n", name[g.choice]);
    if (g.choice == LEAVE_SAVE) leave_save(now);
    else g.leaving = g.choice == LEAVE_DISCARD ? LEAVE_READY : STAY;
}

void save_ui_poll(unsigned long now)
{
    SaveOutcome o;
    SaveOp op = g.want_op;
    g.want_op = (SaveOp)0;
    if (op) quick(op, g.want_slot, now);
    if (g.save_first && !g.ticket) quick_save_failed();
    g.save_first = 0;
    if (g.note_wanted || (g.note_again && !host_osd_text()[0])) {
        g.note_until = g.note_wanted ? now + HOST_OSD_BRIEF_MS : now;
        g.note_wanted = g.note_again = 0;
        show(g.note, HOST_OSD_BRIEF_MS, now);
    }

    if (g.leaving == LEAVE_ASK &&
        (g.asking == ASK_LOAD || g.asking == ASK_LOAD_IN_GAME))
        host_pages_close(g.pages, SAVE_UI_PAGE);    /* as if cancelled */
    if (g.asking && !host_pages_is_open(g.pages, SAVE_UI_PAGE)) {
        Question q = g.asking;
        g.asking = ASK_NOTHING;
        if (q == ASK_LEAVE) {
            leave_answer(now);
        } else {
            int load = g.choice == LOAD_LOAD;
            if (trace_enabled())
                trace_log("[HOST] load question: %s\n", load ? "load" : "cancel");
            /* The player has decided, so wait as long as it takes: the game
             * may be showing an event notice behind the question. */
            if (load && q == ASK_LOAD) {
                if (!submit(SAVE_OP_LOAD, SAVE_DISCARD_UNSAVED, 0))
                    drop(SAVE_OP_LOAD, g.label);
                g.hint_at = now + SAVE_UI_WAIT_MS;
                g.hint = g.ticket != 0;
            }
        }
    }
    if (g.leaving == LEAVE_ASK && !g.ticket && !save_service_busy()) {
        if (save_service_unsaved(g.cpu)) {
            host_pages_close_all(g.pages);          /* they would hide messages */
            g.leaving = LEAVE_ASKING;
            ask(ASK_LEAVE);
        } else {
            g.leaving = LEAVE_READY;                /* saved meanwhile */
        }
    }
    if (!g.ticket) return;
    SaveState s = save_service_poll(g.ticket, &o);
    if (g.hint && !g.hint_at) g.hint_at = now + SAVE_UI_WAIT_MS;
    if (s == SAVE_STATE_PENDING && g.hint && (long)(now - g.hint_at) >= 0) {
        g.hint = 0;
        show(host_text("save.load_waiting", "Close the game's message to go on "
                       "loading."), ERROR_MS, now);
    }
    if (s == SAVE_STATE_PENDING || s == SAVE_STATE_RUNNING) return;
    g.hint = 0;
    g.ticket = 0;
    if (s != SAVE_STATE_DONE) {
        if (g.leaving == LEAVE_SAVING) g.leaving = STAY;
        return;
    }
    memcpy(g.planet, o.planet, sizeof g.planet);
    if (o.result == SAVE_FAIL_UNSAVED && g.op == SAVE_OP_LOAD && g.pages) {
        if (!g.leaving) ask(ASK_LOAD);
        return;
    }
    report(&o, now);
    if (g.leaving && g.op == SAVE_OP_SAVE && o.result == SAVE_OK) g.leave_saved = 1;
    if (g.leaving == LEAVE_SAVING)
        g.leaving = o.result == SAVE_OK ? LEAVE_READY : STAY;
    else if (g.op == SAVE_OP_SAVE && o.result != SAVE_OK)
        quick_save_failed();
}
