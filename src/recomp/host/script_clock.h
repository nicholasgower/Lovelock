/* Script clock with holds, for scripted tests only (docs/TESTING.md, "Script
 * holds").
 *
 * The SIMEARTH_*_SCRIPT timelines normally run on wall-clock time.  With
 * SIMEARTH_SCRIPT_HOLDS="13500:planet;18700:paused" they share this clock
 * instead.  It differs from wall time in two ways:
 *   - it stops just before each hold's time until the condition is true;
 *   - it moves at most SCRIPT_CLOCK_STEP_MS per poll, so after a stall the
 *     overdue events are spread over many polls, not fired in one.
 * The game's own timers are not affected.  Conditions only read the guest.
 *
 * Only the main thread may change it.  Another thread may read lag. */
#ifndef SCRIPT_CLOCK_H
#define SCRIPT_CLOCK_H

#include <stddef.h>
#include <stdint.h>

#include "guest_state.h"

#define SCRIPT_HOLD_MAX       96
#define SCRIPT_HOLD_LIMIT_MS  40000ul  /* event notices block for up to 30 s */
#define SCRIPT_CLOCK_STEP_MS  20ul

typedef enum ScriptHoldKind {
    SCRIPT_HOLD_PLANET = 0,     /* planet running: its date moved twice */
    SCRIPT_HOLD_PAUSED,         /* Speed -> Pause chosen, last step finished */
    SCRIPT_HOLD_WINDOW,         /* window:N in front; intro is window:11 */
    SCRIPT_HOLD_MENU_OPEN,      /* a menu is open */
    SCRIPT_HOLD_MENU_CLOSED,    /* no menu is open */
    SCRIPT_HOLD_SAMPLED,        /* the open dashboard or map viewer has a sample */
    SCRIPT_HOLD_POINTER         /* x>=N, x<=N, y>=N, y<=N: the game's pointer */
} ScriptHoldKind;

typedef struct ScriptHold {
    unsigned long ms;
    ScriptHoldKind kind;
    int arg;                    /* window number, or N */
    char axis, way;             /* pointer: 'x' or 'y', '<' or '>' */
    char name[24];              /* as written in the script */
} ScriptHold;

typedef struct ScriptClock {
    ScriptHold hold[SCRIPT_HOLD_MAX];
    int count, next;
    unsigned long ms;           /* script time */
    volatile unsigned long lag; /* wall time minus script time */
    int holding;                /* stopped at hold[next] */
    unsigned long since;        /* wall time when that stop began */
    GuestState seen;            /* planet: last date seen while stopped */
    int seen_any, moves;
    int still;                  /* paused: tests in a row without a step */
} ScriptClock;

/* What the conditions look at. */
typedef struct ScriptView {
    GuestState state;
    int front_window;           /* -1 = none */
    int menu_open;
    int pointer_x, pointer_y;
    int sampled;
    int stepping;               /* inside a simulation step */
} ScriptView;

/* Returns the number of holds, or -1 with a message in err. */
int script_clock_parse(ScriptClock *c, const char *spec, char *err,
                       size_t err_size);

/* Move the clock towards the wall time `now` (ms since start). */
void script_clock_advance(ScriptClock *c, unsigned long now);

/* Nonzero when the current hold has lasted longer than the limit. */
int script_clock_expired(const ScriptClock *c, unsigned long now);

/* Test the current hold.  Call only where the guest asks for input, so windows
 * and menus are completely drawn.  Returns the hold if it just ended (*held is
 * its length in ms), else NULL. */
const ScriptHold *script_clock_test(ScriptClock *c, const ScriptView *v,
                                    unsigned long now, unsigned long *held);

/* Read everything except sampled, stepping and the pointer, which are 0, from guest
 * RAM. */
void script_view_read(ScriptView *v, const uint8_t *mem, size_t mem_size);

#endif
