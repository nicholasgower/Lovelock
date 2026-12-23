/* event_log.c - bounded list of the game's notices.  See event_log.h. */
#include "event_log.h"
#include "host_text.h"

#include <stdio.h>
#include <string.h>

/* Oldest first, without gaps. */
static EventLogEntry g_list[EVENT_LOG_MAX];
static int g_n;
static int g_on;
static int g_undated;
static uint32_t g_latest, g_planet = 1, g_revision;
static unsigned long g_step;

/* When each repeating notice was last raised, also after its entry was dismissed
 * or pushed out: a cause that goes on is not news. */
typedef struct Seen {
    int live;
    GuestNoticeKind kind;
    uint16_t id;
    unsigned long step;
    uint32_t serial;
} Seen;
static Seen g_seen[40];         /* more than there are repeating notices */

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
        if (g_list[mid].serial < serial) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

static Seen *seen_of(const GuestNotice *n)
{
    Seen *s = g_seen;
    for (size_t i = 0; i < sizeof g_seen / sizeof g_seen[0]; i++) {
        if (g_seen[i].live && g_seen[i].kind == n->kind && g_seen[i].id == n->id)
            return &g_seen[i];
        if (s->live && (!g_seen[i].live || g_seen[i].step < s->step)) s = &g_seen[i];
    }
    memset(s, 0, sizeof *s);
    s->kind = n->kind;
    s->id = n->id;
    return s;
}

static void remove_slot(int i)
{
    memmove(&g_list[i], &g_list[i + 1], (size_t)(g_n - i - 1) * sizeof g_list[0]);
    g_n--;
}

static void make_room(void)
{
    int n[GUEST_NOTICE_KINDS] = { 0 }, most = 0, i = 0;
    for (int k = 0; k < g_n; k++) n[g_list[k].notice.kind]++;
    for (int k = 1; k < GUEST_NOTICE_KINDS; k++) if (n[k] > n[most]) most = k;
    while ((int)g_list[i].notice.kind != most) i++;
    remove_slot(i);
}

int event_log_add(const GuestNotice *n)
{
    if (!g_on || !n || (unsigned)n->kind >= GUEST_NOTICE_KINDS) return 0;
    Seen *s = n->repeats ? seen_of(n) : NULL;
    if (s) {
        int again = s->live && g_step - s->step < EVENT_LOG_REARM_STEPS;
        s->live = 1;
        s->step = g_step;
        if (again) {
            int i = slot_of(s->serial);
            if (i < g_n && g_list[i].serial == s->serial) {
                g_list[i].count++;
                g_list[i].last = n->when;
                g_revision++;
            }
            return 0;
        }
    }
    if (g_n == EVENT_LOG_MAX) make_room();
    EventLogEntry *e = &g_list[g_n++];
    memset(e, 0, sizeof *e);
    e->serial = ++g_latest;
    e->planet = g_planet;
    e->count = 1;
    e->notice = *n;
    e->last = n->when;
    if (s) s->serial = e->serial;
    if (!n->when.planet_loaded) g_undated = 1;
    g_revision++;
    return 1;
}

void event_log_step(const GuestState *now)
{
    g_step++;
    if (!g_undated || !now->planet_loaded) return;
    g_undated = 0;
    for (int i = g_n - 1; i >= 0 && g_list[i].planet == g_planet; i--) {
        EventLogEntry *e = &g_list[i];
        if (!e->notice.when.planet_loaded) e->notice.when = *now;
        if (!e->last.planet_loaded) e->last = *now;
    }
    g_revision++;
}

void event_log_new_planet(void)
{
    g_planet++;                 /* also while off: it may be turned on again */
    g_undated = 0;
    memset(g_seen, 0, sizeof g_seen);
}

uint32_t event_log_latest(void) { return g_latest; }
uint32_t event_log_revision(void) { return g_revision; }

const EventLogEntry *event_log_next(uint32_t after)
{
    int i = after < UINT32_MAX ? slot_of(after + 1) : g_n;
    return i < g_n ? &g_list[i] : NULL;
}

const EventLogEntry *event_log_find(uint32_t serial)
{
    int i = slot_of(serial);
    return i < g_n && g_list[i].serial == serial ? &g_list[i] : NULL;
}

void event_log_text(const EventLogEntry *e, char *out, size_t n)
{
    if (e->notice.text[0]) snprintf(out, n, "%s", e->notice.text);
    else snprintf(out, n, host_text("events.unnamed", "Notice %u"), e->notice.id);
}

void event_log_dismiss(uint32_t serial)
{
    int i = slot_of(serial);
    if (i >= g_n || g_list[i].serial != serial) return;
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
    g_n = g_on = g_undated = 0;
    g_latest = 0;
    g_planet = 1;
    g_step = 0;
    g_revision++;
    memset(g_seen, 0, sizeof g_seen);
}
