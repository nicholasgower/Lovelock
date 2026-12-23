/* input_assist.c - sticky modifiers, held buttons, slow double-clicks and key
 * repeat.  See input_assist.h. */
#include "input_assist.h"

#include <string.h>

/* The game takes two clicks for a double-click when fewer than 6 ticks of
 * 54.9 ms lie between them (docs/GUEST_UI.md, "Double-clicks"). */
#define GAME_DOUBLE_MS 340
#define DOUBLE_DISTANCE 8       /* game pixels */
/* From the added click to the real one.  The Globe drops what comes at once: it
 * empties the event queue after each click. */
#define DOUBLE_GAP_MS 120

/* ---- modifiers ----------------------------------------------------------- */

static void let_go(InputAssist *a, int m)
{
    a->mod_state[m] = 0;
    /* Still under a finger: mod_event() does it when that goes up. */
    if (!a->mod_keys[m]) a->mod_release |= 1u << m;
}

static int mod_event(InputAssist *a, int m, int down, int repeat)
{
    int state = a->mod_state[m];
    if (down) {
        if (!repeat) {
            a->mod_used[m] = a->mod_keys[m] > 0;    /* left and right together */
            a->mod_keys[m]++;
        }
        return state != 0;      /* the game has it down already */
    }
    if (a->mod_keys[m] > 0) a->mod_keys[m]--;
    else a->mod_used[m] = 1;    /* pressed before a reset */
    if (!a->cfg.sticky) return 0;
    if (a->mod_keys[m]) return state != 0;
    if (a->mod_used[m]) {
        /* What the game holds may be the other key of the pair. */
        if (!state) a->mod_release |= 1u << m;
        return state != 0;
    }
    a->notice_mod = 1 << m;
    a->mod_state[m] = (state + 1) % 3;
    a->notice = state == 0 ? ASSIST_NOTICE_NEXT_KEY :
                state == 1 ? ASSIST_NOTICE_LOCKED : ASSIST_NOTICE_OFF;
    if (state == 2) a->mod_release |= 1u << m;
    return state != 2;
}

int input_assist_key(InputAssist *a, int mod, uint32_t id, int down, int repeat)
{
    if (mod >= 0 && mod < ASSIST_MODS) return mod_event(a, mod, down, repeat);
    if (down && !repeat)
        for (int m = 0; m < ASSIST_MODS; m++)
            if (a->mod_keys[m]) a->mod_used[m] = 1;
    if (mod == ASSIST_KEY_IGNORED) return 0;
    if (down) {
        if (!a->mod_user)
            for (int m = 0; m < ASSIST_MODS; m++)
                if (a->mod_state[m] == 1) a->mod_user = id;
    } else if (a->mod_user == id) {
        a->mod_user = 0;
        for (int m = 0; m < ASSIST_MODS; m++)
            if (a->mod_state[m] == 1) let_go(a, m);
    }
    return 0;
}

unsigned input_assist_mods(const InputAssist *a)
{
    unsigned mods = 0;
    for (int m = 0; m < ASSIST_MODS; m++)
        if (a->mod_state[m]) mods |= 1u << m;
    return mods;
}

unsigned input_assist_take_release(InputAssist *a)
{
    unsigned mods = a->mod_release;
    a->mod_release = 0;
    return mods;
}

/* ---- mouse --------------------------------------------------------------- */

static int edge(AssistEdge *out, int n, int source, int button, int down)
{
    out[n].source = source;
    out[n].button = button;
    out[n].down = down;
    return n + 1;
}

static int unlock(InputAssist *a, int button, AssistEdge *out, int n)
{
    if (!a->locked[button]) return n;
    n = edge(out, n, a->locked[button] - 1, button, 0);
    a->locked[button] = 0;
    a->notice = ASSIST_NOTICE_LET_GO;
    return n;
}

static int send_late(InputAssist *a, AssistEdge *out, int n)
{
    if (!a->late) return n;
    n = edge(out, n, a->late - 1, 0, 1);
    if (a->late_up) n = edge(out, n, a->late - 1, 0, 0);
    a->late = a->late_up = 0;
    return n;
}

int input_assist_button_due(InputAssist *a, unsigned long now_ms,
                            AssistEdge out[ASSIST_EDGES_MAX])
{
    return (long)(now_ms - a->late_ms) < 0 ? 0 : send_late(a, out, 0);
}

static void lock(InputAssist *a, int source, int button)
{
    a->locked[button] = source + 1;
    a->notice = button ? ASSIST_NOTICE_RIGHT_HELD : ASSIST_NOTICE_LEFT_HELD;
}

/* Is this the second click, too late for the game but not for the player? */
static int slow_second_click(InputAssist *a, int x, int y, int can_double,
                             unsigned long now)
{
    int first = a->click_valid;
    unsigned long gap = now - a->click_ms;
    int dx = x - a->click_x, dy = y - a->click_y;
    a->click_ms = now;
    a->click_x = x;
    a->click_y = y;
    a->click_valid = 1;
    if (!first || !can_double || gap > (unsigned long)a->cfg.double_click_ms ||
        dx < -DOUBLE_DISTANCE || dx > DOUBLE_DISTANCE ||
        dy < -DOUBLE_DISTANCE || dy > DOUBLE_DISTANCE) return 0;
    a->click_valid = 0;         /* a third click starts over */
    return gap >= GAME_DOUBLE_MS;
}

int input_assist_button(InputAssist *a, int source, int button, int down,
                        int x, int y, int can_double, unsigned long now_ms,
                        AssistEdge out[ASSIST_EDGES_MAX])
{
    unsigned bit = 1u << source;
    int n = 0;
    if (button < 0 || button > 1) return 0;
    if (!down) {
        int held = (a->held[button] & bit) != 0;
        a->held[button] &= ~bit;
        if (button == 0 && a->late == source + 1) {
            a->late_up = 1;
            return 0;
        }
        if (a->swallow[button] & bit) {
            a->swallow[button] &= ~bit;
            return 0;
        }
        if (held && button == 0 && a->cfg.drag_lock_ms && !a->locked[0] &&
            now_ms - a->down_ms[0] >= (unsigned long)a->cfg.drag_lock_ms) {
            lock(a, source, 0);
            return 0;
        }
        return edge(out, 0, source, button, 0);
    }
    n = send_late(a, out, n);
    if (a->locked[button]) {    /* this click only lets go */
        a->swallow[button] |= bit;
        a->click_valid = 0;
        return unlock(a, button, out, n);
    }
    n = unlock(a, !button, out, n);
    if (button == 0 && a->cfg.double_click_ms &&
        slow_second_click(a, x, y, can_double, now_ms)) {
        n = edge(out, n, source, 0, 1);
        n = edge(out, n, source, 0, 0);
        a->late = source + 1;
        a->late_ms = now_ms + DOUBLE_GAP_MS;
    } else
        n = edge(out, n, source, button, 1);
    a->held[button] |= bit;
    a->down_ms[button] = now_ms;
    if (button == 1 && a->cfg.toggle_right) {
        lock(a, source, 1);
        a->swallow[1] |= bit;
    }
    return n;
}

int input_assist_hold(InputAssist *a, int source, int button,
                      AssistEdge out[ASSIST_EDGES_MAX])
{
    int n = send_late(a, out, 0);
    if (a->locked[button]) return unlock(a, button, out, n);
    n = unlock(a, !button, out, n);
    lock(a, source, button);
    return edge(out, n, source, button, 1);
}

int input_assist_mouse_off(InputAssist *a, AssistEdge out[ASSIST_EDGES_MAX])
{
    return unlock(a, 1, out, unlock(a, 0, out, send_late(a, out, 0)));
}

/* ---- key repeat ---------------------------------------------------------- */

/* A held Enter must not answer the next question as well, and modifiers and locks
 * have nothing to repeat. */
static int repeats(uint8_t scan)
{
    switch (scan) {
        case 0x01: case 0x0F: case 0x1C: case 0x1D: case 0x2A: case 0x36:
        case 0x38: case 0x3A: case 0x45: case 0x46:
            return 0;
        default:
            return scan != 0 && scan < 0x80;
    }
}

void input_assist_repeat_down(InputAssist *a, uint32_t id, uint16_t ax,
                              unsigned long now_ms)
{
    if (!a->cfg.repeat_rate) return;
    a->repeat_id = repeats((uint8_t)(ax >> 8)) ? id : 0;
    a->repeat_ax = ax;
    a->repeat_ms = now_ms + (unsigned long)a->cfg.repeat_delay_ms;
}

void input_assist_repeat_up(InputAssist *a, uint32_t id)
{
    if (a->repeat_id == id) a->repeat_id = 0;
}

int input_assist_repeat_due(InputAssist *a, unsigned long now_ms, uint16_t *ax)
{
    if (!a->repeat_id || !a->cfg.repeat_rate ||
        (long)(now_ms - a->repeat_ms) < 0) return 0;
    /* From now, not from when it was due: no burst after a pause. */
    a->repeat_ms = now_ms + 1000ul / (unsigned long)a->cfg.repeat_rate;
    *ax = a->repeat_ax;
    return 1;
}

/* ---- all of it ----------------------------------------------------------- */

void input_assist_config(InputAssist *a, const InputAssistConfig *cfg)
{
    a->cfg = *cfg;
    if (!cfg->sticky) {
        for (int m = 0; m < ASSIST_MODS; m++)
            if (a->mod_state[m]) let_go(a, m);
        a->mod_user = 0;
    }
    if (!cfg->repeat_rate) a->repeat_id = 0;
    if (!cfg->double_click_ms) a->click_valid = 0;
}

void input_assist_reset(InputAssist *a)
{
    InputAssistConfig cfg = a->cfg;
    memset(a, 0, sizeof *a);
    a->cfg = cfg;
}
