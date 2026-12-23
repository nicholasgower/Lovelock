/* event_log.c - bounded list of the game's notices.  See event_log.h. */
#include "event_log.h"

#include <string.h>

typedef struct Slot {
    EventLogEntry e;
    unsigned long step;         /* of the last time it was raised */
} Slot;

/* Oldest first, without gaps. */
static Slot g_slot[EVENT_LOG_MAX];
static int g_n;
static int g_on;
static uint32_t g_latest, g_planet = 1, g_revision;
static unsigned long g_step;

/* When each repeating notice was last raised, also after its entry was dismissed
 * or pushed out: a cause that goes on is not news. */
static struct { int live; unsigned long step; uint32_t serial; }
    g_seen[GUEST_NOTICE_KINDS][32];

void event_log_enable(int on)
{
    if (on && !g_on) memset(g_seen, 0, sizeof g_seen);  /* steps went by unseen */
    g_on = on != 0;
}

int event_log_enabled(void) { return g_on; }

static int slot_of(uint32_t serial)
{
    int lo = 0, hi = g_n;       /* serials rise */
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (g_slot[mid].e.serial < serial) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

static void remove_slot(int i)
{
    memmove(&g_slot[i], &g_slot[i + 1], (size_t)(g_n - i - 1) * sizeof g_slot[0]);
    g_n--;
}

int event_log_add(const GuestNotice *n)
{
    if (!g_on || !n || (unsigned)n->kind >= GUEST_NOTICE_KINDS) return 0;
    int again = 0;
    if (n->repeats && n->id < 32) {
        int was = g_seen[n->kind][n->id].live &&
                  g_step - g_seen[n->kind][n->id].step < EVENT_LOG_REARM_STEPS;
        g_seen[n->kind][n->id].step = g_step;
        g_seen[n->kind][n->id].live = 1;
        again = was;
    }
    if (again) {
        int i = slot_of(g_seen[n->kind][n->id].serial);
        if (i < g_n && g_slot[i].e.serial == g_seen[n->kind][n->id].serial) {
            g_slot[i].e.count++;
            g_slot[i].e.last = n->when;
            g_revision++;
        }
        return 0;
    }
    if (g_n == EVENT_LOG_MAX) remove_slot(0);
    EventLogEntry *e = &g_slot[g_n++].e;
    memset(e, 0, sizeof *e);
    e->serial = ++g_latest;
    e->planet = g_planet;
    e->count = 1;
    e->notice = *n;
    e->last = n->when;
    if (n->repeats && n->id < 32) g_seen[n->kind][n->id].serial = e->serial;
    g_revision++;
    return 1;
}

void event_log_step(void) { g_step++; }

void event_log_new_planet(void)
{
    if (!g_on) return;
    g_planet++;
    memset(g_seen, 0, sizeof g_seen);
}

uint32_t event_log_latest(void) { return g_latest; }
uint32_t event_log_revision(void) { return g_revision; }

const EventLogEntry *event_log_next(uint32_t after)
{
    int i = after < UINT32_MAX ? slot_of(after + 1) : g_n;
    return i < g_n ? &g_slot[i].e : NULL;
}

const EventLogEntry *event_log_find(uint32_t serial)
{
    int i = slot_of(serial);
    return i < g_n && g_slot[i].e.serial == serial ? &g_slot[i].e : NULL;
}

void event_log_dismiss(uint32_t serial)
{
    int i = slot_of(serial);
    if (i >= g_n || g_slot[i].e.serial != serial) return;
    remove_slot(i);
    g_revision++;
}

void event_log_dismiss_all(void)
{
    if (!g_n) return;
    g_n = 0;
    g_revision++;
}

void event_log_reset(void)
{
    g_n = g_on = 0;
    g_latest = 0;
    g_planet = 1;
    g_step = 0;
    g_revision++;
    memset(g_seen, 0, sizeof g_seen);
}
