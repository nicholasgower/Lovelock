/* guest_command.c - queue of native menu commands.  See guest_command.h. */
#include "guest_command.h"

#include <string.h>

typedef struct Cmd {
    GuestCmdTicket ticket;
    unsigned command, flags;
    GuestCmdCall fn;            /* a call when set, else a menu command */
    void *user;
    uint32_t planet;            /* g_planet when submitted */
    unsigned long wait_ms, since_ms;
    int timed;                  /* since_ms is set */
    uint8_t raw;                /* number posted */
    GuestCmdState state;
    GuestCmdReason why;
} Cmd;

/* Slot = ticket % GUEST_CMD_HISTORY.  Live commands never exceed
 * GUEST_CMD_QUEUE_MAX, but one can outlast 32 newer ones, so submit skips
 * occupied slots. */
static Cmd g_cmd[GUEST_CMD_HISTORY];
static GuestCmdTicket g_last;
static int g_live;              /* not yet FINISHED or REJECTED */
static int g_in_call, g_closed;
static uint32_t g_planet;       /* planets loaded or started so far */

static int is_live(const Cmd *c)
{
    return c->state == GUEST_CMD_PENDING || c->state == GUEST_CMD_POSTED ||
           c->state == GUEST_CMD_DELIVERED;
}

static Cmd *find(GuestCmdTicket t)
{
    Cmd *c = &g_cmd[t % GUEST_CMD_HISTORY];
    return t && c->ticket == t ? c : NULL;
}

static int before(const Cmd *a, const Cmd *b)
{
    int fa = (a->flags & GUEST_CMD_FIRST) != 0;
    int fb = (b->flags & GUEST_CMD_FIRST) != 0;
    return fa != fb ? fa : (int32_t)(a->ticket - b->ticket) < 0;
}

/* Next in line among the items in a state. */
static Cmd *oldest(GuestCmdState state)
{
    Cmd *best = NULL;
    for (int i = 0; i < GUEST_CMD_HISTORY; i++)
        if (g_cmd[i].state == state &&
            (!best || before(&g_cmd[i], best)))
            best = &g_cmd[i];
    return best;
}

static void settle(Cmd *c, GuestCmdState state, GuestCmdReason why)
{
    c->state = state;
    c->why = why;
    g_live--;
}

static GuestCmdTicket submit(unsigned command, GuestCmdCall fn, void *user,
                             unsigned flags, unsigned long max_wait_ms)
{
    int room = GUEST_CMD_QUEUE_MAX - (flags & GUEST_CMD_FIRST ? 0 : 1);
    if (g_closed || g_live >= room) return 0;
    do {
        if (!++g_last) g_last = 1;
    } while (is_live(&g_cmd[g_last % GUEST_CMD_HISTORY]));
    Cmd *c = &g_cmd[g_last % GUEST_CMD_HISTORY];
    memset(c, 0, sizeof *c);
    c->ticket = g_last;
    c->command = command;
    c->fn = fn;
    c->user = user;
    c->flags = flags;
    c->planet = g_planet;
    c->wait_ms = max_wait_ms;
    c->state = GUEST_CMD_PENDING;
    g_live++;
    return g_last;
}

GuestCmdTicket guest_command_submit(unsigned command, unsigned flags,
                                    unsigned long max_wait_ms)
{
    if (command > 0x69 && command != GUEST_CMD_SPEED_ULTRA_FAST &&
        command != GUEST_CMD_SPEED_UNCAPPED) return 0;
    return submit(command, NULL, NULL, flags, max_wait_ms);
}

GuestCmdTicket guest_command_submit_call(GuestCmdCall fn, void *user,
                                         unsigned flags,
                                         unsigned long max_wait_ms)
{
    return fn ? submit(0, fn, user, flags, max_wait_ms) : 0;
}

GuestCmdState guest_command_state(GuestCmdTicket t, GuestCmdReason *why)
{
    const Cmd *c = find(t);
    if (why) *why = c ? c->why : GUEST_CMD_OK;
    return c ? c->state : GUEST_CMD_UNKNOWN;
}

int guest_command_cancel(GuestCmdTicket t)
{
    Cmd *c = find(t);
    if (!c || c->state != GUEST_CMD_PENDING) return -1;
    settle(c, GUEST_CMD_REJECTED, GUEST_CMD_CANCELLED);
    return 0;
}

/* The clock starts at the first poll after submitting, which spares callers
 * from passing the time. */
void guest_command_expire(unsigned long now_ms)
{
    if (!g_live) return;
    for (int i = 0; i < GUEST_CMD_HISTORY; i++) {
        Cmd *c = &g_cmd[i];
        if (c->state != GUEST_CMD_PENDING || !c->wait_ms) continue;
        if (!c->timed) {
            c->timed = 1;
            c->since_ms = now_ms;
        } else if (now_ms - c->since_ms >= c->wait_ms) {
            settle(c, GUEST_CMD_REJECTED, GUEST_CMD_TIMED_OUT);
        }
    }
}

void guest_command_pump(const GuestCmdPort *port, unsigned long now_ms)
{
    Cmd *c;
    if (!g_live || g_in_call) return;
    /* A posted event is first in line, so the pass of the main loop after
     * posting has handled it unless something flushed the queue. */
    if ((c = oldest(GUEST_CMD_POSTED)) != NULL)
        settle(c, GUEST_CMD_REJECTED, GUEST_CMD_LOST);
    guest_command_expire(now_ms);
    if (!port->idle) return;
    if ((c = oldest(GUEST_CMD_DELIVERED)) != NULL)
        settle(c, GUEST_CMD_FINISHED, GUEST_CMD_OK);
    while ((c = oldest(GUEST_CMD_PENDING)) != NULL) {
        if ((c->flags & GUEST_CMD_NEEDS_PLANET) &&
            (c->planet != g_planet || !port->planet_loaded)) {
            settle(c, GUEST_CMD_REJECTED, port->planet_loaded
                       ? GUEST_CMD_OTHER_PLANET : GUEST_CMD_NO_PLANET);
            continue;
        }
        if (c->fn) {
            c->state = GUEST_CMD_DELIVERED;
            g_in_call = 1;
            int rc = port->call(port->cpu, c->fn, c->user);
            g_in_call = 0;
            if (c->state == GUEST_CMD_DELIVERED)
                settle(c, GUEST_CMD_FINISHED, rc ? GUEST_CMD_FAILED
                                                 : GUEST_CMD_OK);
            break;
        }
        c->raw = port->post(port->cpu, c->command);
        c->state = GUEST_CMD_POSTED;
        break;
    }
}

GuestCmdTicket guest_command_entered(uint8_t raw)
{
    Cmd *c = g_live ? oldest(GUEST_CMD_POSTED) : NULL;
    if (!c || c->raw != raw) return 0;
    c->state = GUEST_CMD_DELIVERED;
    return c->ticket;
}

void guest_command_planet_changed(void) { g_planet++; }

int guest_command_busy(void) { return g_live > 0; }

void guest_command_close(void)
{
    g_closed = 1;
    for (int i = 0; i < GUEST_CMD_HISTORY; i++)
        if (is_live(&g_cmd[i]))
            settle(&g_cmd[i], GUEST_CMD_REJECTED, GUEST_CMD_CLOSED);
}

void guest_command_reset(void)
{
    memset(g_cmd, 0, sizeof g_cmd);
    g_last = 0;
    g_planet = 0;
    g_live = g_in_call = g_closed = 0;
}
