/* Script clock with holds; see script_clock.h. */
#include "script_clock.h"

#include "recomp_symbols.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WINDOWS     35
#define STACK_WORDS (SIMEARTH_SYM_UI_WINDOW_STACK_SIZE / 2)
#define STACK_END   0x8000u
#define NO_MENU     0xFFFFu
#define WINDOW_INTRO 11     /* text and picture box: intro, event notices */

static int parse_name(ScriptHold *h)
{
    static const struct { const char *name; ScriptHoldKind kind; } names[] = {
        { "planet", SCRIPT_HOLD_PLANET },
        { "paused", SCRIPT_HOLD_PAUSED },
        { "menu-open", SCRIPT_HOLD_MENU_OPEN },
        { "menu-closed", SCRIPT_HOLD_MENU_CLOSED },
        { "sampled", SCRIPT_HOLD_SAMPLED },
    };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        if (!strcmp(h->name, names[i].name)) {
            h->kind = names[i].kind;
            return 0;
        }
    if ((h->name[0] == 'x' || h->name[0] == 'y') &&
        (h->name[1] == '<' || h->name[1] == '>') && h->name[2] == '=') {
        char *end;
        unsigned long n = strtoul(h->name + 3, &end, 10);
        if (end == h->name + 3 || *end || n > 4095) return -1;
        h->kind = SCRIPT_HOLD_POINTER;
        h->axis = h->name[0];
        h->way = h->name[1];
        h->arg = (int)n;
        return 0;
    }
    if (!strcmp(h->name, "intro")) {
        h->kind = SCRIPT_HOLD_WINDOW;
        h->arg = WINDOW_INTRO;
        return 0;
    }
    if (!strncmp(h->name, "window:", 7)) {
        char *end;
        unsigned long n = strtoul(h->name + 7, &end, 10);
        if (end != h->name + 7 && !*end && n < WINDOWS) {
            h->kind = SCRIPT_HOLD_WINDOW;
            h->arg = (int)n;
            return 0;
        }
    }
    return -1;
}

int script_clock_parse(ScriptClock *c, const char *spec, char *err,
                       size_t err_size)
{
    memset(c, 0, sizeof *c);
    while (spec && *spec) {
        ScriptHold h;
        size_t len = strcspn(spec, ";");
        char *end;
        memset(&h, 0, sizeof h);
        h.ms = strtoul(spec, &end, 10);
        size_t name = len - (size_t)(end - spec) - 1;
        if (end == spec || *end != ':' || !h.ms || name >= sizeof h.name)
            goto bad;
        memcpy(h.name, end + 1, name);
        if (parse_name(&h) || c->count == SCRIPT_HOLD_MAX ||
            (c->count && h.ms < c->hold[c->count - 1].ms))
            goto bad;
        c->hold[c->count++] = h;
        spec += len;
        if (*spec) spec++;
        continue;
bad:
        snprintf(err, err_size, "bad script hold '%.*s' (want ms:condition, "
                 "in time order, at most %d)", (int)len, spec, SCRIPT_HOLD_MAX);
        c->count = 0;
        return -1;
    }
    return c->count;
}

void script_clock_advance(ScriptClock *c, unsigned long now)
{
    unsigned long wall = c->ms + c->lag;    /* at the previous call */
    unsigned long step = now > wall ? now - wall : 0;
    if (step > SCRIPT_CLOCK_STEP_MS) step = SCRIPT_CLOCK_STEP_MS;
    if (c->holding) step = 0;
    if (!c->holding && c->next < c->count &&
        c->ms + step >= c->hold[c->next].ms) {
        /* Events before the hold still run; those at its time wait. */
        unsigned long stop = c->hold[c->next].ms - 1;
        step = stop > c->ms ? stop - c->ms : 0;
        c->holding = 1;
        c->since = now;
        c->seen_any = c->moves = c->still = 0;
    }
    c->ms += step;
    c->lag = now > c->ms ? now - c->ms : 0;
}

int script_clock_expired(const ScriptClock *c, unsigned long now)
{
    return c->holding && now - c->since > SCRIPT_HOLD_LIMIT_MS;
}

static int date_moved(ScriptClock *c, const GuestState *s)
{
    int same = c->seen_any && c->seen.time_age == s->time_age &&
               c->seen.time_fraction == s->time_fraction &&
               c->seen.time_digit == s->time_digit;
    if (c->seen_any && !same) c->moves++;
    c->seen = *s;
    c->seen_any = 1;
    /* Creating or loading a planet writes the date once; only a running one
     * changes it again. */
    return c->moves >= 2;
}

static int is_true(ScriptClock *c, const ScriptHold *h, const ScriptView *v)
{
    switch (h->kind) {
    case SCRIPT_HOLD_PLANET:
        return v->state.planet_loaded && !v->state.paused &&
               date_moved(c, &v->state);
    case SCRIPT_HOLD_PAUSED:
        /* The game takes clicks in the middle of a step, which then finishes
         * and redraws the date. */
        c->still = v->state.planet_loaded && v->state.paused && !v->stepping
                 ? c->still + 1 : 0;
        return c->still >= 2;
    case SCRIPT_HOLD_WINDOW:      return v->front_window == h->arg;
    case SCRIPT_HOLD_MENU_OPEN:   return v->menu_open;
    case SCRIPT_HOLD_MENU_CLOSED: return !v->menu_open;
    case SCRIPT_HOLD_SAMPLED:     return v->sampled;
    case SCRIPT_HOLD_POINTER: {
        int at = h->axis == 'x' ? v->pointer_x : v->pointer_y;
        return h->way == '<' ? at <= h->arg : at >= h->arg;
    }
    }
    return 0;
}

const ScriptHold *script_clock_test(ScriptClock *c, const ScriptView *v,
                                    unsigned long now, unsigned long *held)
{
    if (!c->holding) return NULL;
    const ScriptHold *h = &c->hold[c->next];
    if (!is_true(c, h, v)) return NULL;
    *held = now - c->since;
    c->holding = 0;
    c->next++;
    return h;
}

static unsigned rd16(const uint8_t *m, uint32_t at)
{
    return m[at] | ((unsigned)m[at + 1] << 8);
}

void script_view_read(ScriptView *v, const uint8_t *mem, size_t mem_size)
{
    memset(v, 0, sizeof *v);
    v->front_window = -1;
    guest_state_read(mem, mem_size, &v->state);
    if (!mem || mem_size < 0xA0000u) return;
    for (uint32_t i = 0; i < STACK_WORDS; i++) {
        unsigned id = rd16(mem, SIMEARTH_SYM_UI_WINDOW_STACK_LINEAR + i * 2);
        if (id == STACK_END) break;
        if (id < WINDOWS) {
            v->front_window = (int)id;
            break;
        }
    }
    v->menu_open = rd16(mem, SIMEARTH_SYM_UI_OPEN_MENU_INDEX_LINEAR) != NO_MENU;
}
