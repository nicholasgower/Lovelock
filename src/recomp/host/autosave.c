/* autosave.c - see autosave.h. */
#include "autosave.h"

#include "guest_state.h"
#include "host_osd.h"
#include "host_path.h"
#include "host_text.h"
#include "save_backup.h"
#include "save_index.h"
#include "save_paths.h"
#include "save_retention.h"
#include "save_service.h"
#include "save_txn.h"
#include "../runtime16.h"

#include <stdio.h>
#include <string.h>

#define CHECK_MS 250ul          /* between two looks at the clock */
#define RETRY_MS 5000ul         /* after giving way to the player */
#define ERROR_MS 5000ul

/* In the order of g_autosave_years_choices in host_settings.c. */
static const uint64_t g_years[] = {
    0, 10, 100, 1000, 10000, 100000, 1000000, 10000000, 100000000, 1000000000
};

static struct {
    int on, minutes, years, quit;           /* settings */
    SaveTicket ticket;
    char path[HOST_PATH_MAX];               /* of the one in progress */
    int leaving;
    int failing;                            /* the player has been told */
    int known;                              /* the fields below are set */
    uint32_t planet;                        /* save_service_planet() */
    unsigned long since_ms;                 /* last autosave, or the start */
    uint64_t since_years;
    unsigned long checked_ms, retry_ms;     /* retry_ms: 0 = no retry */
} g;

/* ---- triggers ----------------------------------------------------------- */

static uint64_t years_of(const GuestState *s)
{
    return (uint64_t)s->time_age * 1000000u + s->time_fraction;
}

static void restart(const GuestState *s, unsigned long now)
{
    g.known = 1;
    g.planet = save_service_planet();
    g.since_ms = now;
    g.since_years = years_of(s);
    g.retry_ms = 0;
}

static int is_due(const GuestState *s, unsigned long now)
{
    unsigned long gap = now - g.since_ms;
    uint64_t years = years_of(s);
    if (g.retry_ms) return (long)(now - g.retry_ms) >= 0;
    if (gap < AUTOSAVE_MIN_GAP_MS) return 0;
    if (g.minutes && gap / 60000ul >= (unsigned long)g.minutes) return 1;
    return g_years[g.years] && years >= g.since_years &&
           years - g.since_years >= g_years[g.years];
}

/* ---- one autosave ------------------------------------------------------- */

static void failed(const char *why, unsigned long now)
{
    char s[128];
    fprintf(stderr, "[SAVE] autosave '%s' failed: %s\n", g.path, why);
    /* Once, not at every interval; it is no reason to stop the player. */
    if (g.failing) return;
    g.failing = 1;
    snprintf(s, sizeof s, host_text("autosave.failed", "Autosave: %s"), why);
    host_osd_show(s, ERROR_MS, now);
    if (trace_enabled()) trace_log("[HOST] osd \"%s\"\n", s);
}

/* Choose the file and prepare its folder.  Returns 0 after reporting. */
static int new_path(const GuestState *s, unsigned long now)
{
    char dir[HOST_PATH_MAX - 160], name[128], clean[112], stem[80], stamp[48];
    char err[300];
    int64_t utc;
    snprintf(g.path, sizeof g.path, "?");
    if (!save_dir_path(SAVE_DIR_AUTOSAVES, dir, sizeof dir)) return 0;
    snprintf(g.path, sizeof g.path, "%s", dir);
    if (!save_dir_prepare(dir, sim_runtime_game_dir(), err, sizeof err)) {
        failed(err, now);
        return 0;
    }
    guest_state_format_name(s, name, sizeof name);
    save_name_clean(name, clean, sizeof clean - 4);
    strcat(clean, ".pla");      /* or a dot in the name would end it */
    save_backup_stem(clean, stem, sizeof stem);
    save_backup_stamp(stamp, sizeof stamp, &utc);
    unsigned seq = 1;
    do {
        snprintf(g.path, sizeof g.path, "%s/%s_%s-%03u.pla", dir, stem, stamp, seq);
    } while (host_path_kind(g.path) != HOST_PATH_ABSENT && ++seq < 1000);
    return 1;
}

static SaveRequest request(unsigned long max_wait_ms)
{
    SaveRequest r;
    memset(&r, 0, sizeof r);
    r.op = SAVE_OP_SAVE;
    r.flags = SAVE_KEEP_UNSAVED | SAVE_NO_BACKUP;   /* it replaces nothing */
    r.path = g.path;
    r.max_wait_ms = max_wait_ms;
    return r;
}

static void finished(const SaveOutcome *o, const GuestState *s, unsigned long now)
{
    restart(s, now);
    switch (o->result) {
        case SAVE_OK:
            break;
        case SAVE_FAIL_CANCELLED:
            g.retry_ms = (now + RETRY_MS) | 1ul;
            return;
        case SAVE_FAIL_TIMED_OUT:
        case SAVE_FAIL_NO_PLANET:
        case SAVE_FAIL_OTHER_PLANET:
            fprintf(stderr, "[SAVE] no autosave: %s\n", save_outcome_text(o));
            return;
        default:
            failed(save_outcome_text(o), now);
            return;
    }
    g.failing = 0;
    fprintf(stderr, "[SAVE] autosaved '%s'\n", g.path);
    (void)save_index_add(g.path, "", SAVE_BACKUP_UNKNOWN);
    save_retention_after(g.path);
    if (host_osd_busy(now)) return;
    const char *text = host_text("autosave.done", "Autosaved");
    host_osd_show_minor(text, HOST_OSD_BRIEF_MS, now);
    if (trace_enabled()) trace_log("[HOST] osd \"%s\"\n", text);
}

static void settle(const GuestState *s, unsigned long now)
{
    SaveOutcome o;
    SaveState state = save_service_poll(g.ticket, &o);
    if (state == SAVE_STATE_PENDING || state == SAVE_STATE_RUNNING) return;
    g.ticket = 0;
    if (state == SAVE_STATE_DONE) finished(&o, s, now);
}

static void begin(const GuestState *s, unsigned long max_wait_ms, unsigned long now)
{
    if (!new_path(s, now)) {
        restart(s, now);
        return;
    }
    SaveRequest r = request(max_wait_ms);
    g.ticket = save_service_request(&r);
    if (!g.ticket) g.retry_ms = (now + RETRY_MS) | 1ul;     /* the player's is first */
}

/* ---- driven from outside ------------------------------------------------ */

void autosave_poll(CPU *cpu, unsigned long now)
{
    GuestState s;
    if (!cpu || (!g.on && !g.ticket)) return;
    if (g.ticket) {
        guest_state_read(cpu->mem, MEM_SIZE, &s);
        settle(&s, now);
        return;
    }
    if (g.leaving || !SAVE_TXN_SUPPORTED || now - g.checked_ms < CHECK_MS) return;
    g.checked_ms = now;
    if (!guest_state_read(cpu->mem, MEM_SIZE, &s)) {
        g.known = 0;
        return;
    }
    if (!g.known || g.planet != save_service_planet()) restart(&s, now);
    if (!is_due(&s, now)) return;
    /* Paused, or just saved by the player: nothing new to keep. */
    if (save_service_autosave_due(cpu)) begin(&s, 0, now);
    else restart(&s, now);
}

void autosave_withdraw(unsigned long now)
{
    if (!g.ticket || save_service_cancel(g.ticket) != 0) return;
    g.ticket = 0;
    g.retry_ms = (now + RETRY_MS) | 1ul;
}

int autosave_leave(CPU *cpu, int saved, unsigned long now)
{
    GuestState s;
    if (g.leaving) {
        if (g.ticket) autosave_poll(cpu, now);
        return !g.ticket;
    }
    g.leaving = 1;
    if (!cpu || !g.on || !g.quit || saved || !SAVE_TXN_SUPPORTED ||
        !guest_state_read(cpu->mem, MEM_SIZE, &s) ||
        !save_service_autosave_due(cpu)) return 1;
    autosave_withdraw(now);
    begin(&s, AUTOSAVE_LEAVE_MS, now);
    return !g.ticket;
}

/* The game's own Quit, before its question.  The player may still cancel it. */
static void on_quit(CPU *cpu)
{
    GuestState s;
    SaveOutcome o;
    unsigned long now = host_ms();
    if (!g.on || !g.quit || g.leaving ||
        !guest_state_read(cpu->mem, MEM_SIZE, &s) || !save_service_autosave_due(cpu))
        return;
    autosave_withdraw(now);
    if (g.ticket || !new_path(&s, now)) return;
    SaveRequest r = request(0);
    if (save_service_save_now(cpu, &r, &o)) finished(&o, &s, now);
}

/* ---- settings ----------------------------------------------------------- */

static void set(int id, int i)
{
    switch (id) {
        case HOST_UI_SET_AUTOSAVE:
            if (i && !g.on) g.known = 0;    /* the interval starts now */
            g.on = i;
            if (!i) autosave_withdraw(0);
            break;
        case HOST_UI_SET_AUTOSAVE_MINUTES: g.minutes = i; break;
        case HOST_UI_SET_AUTOSAVE_YEARS: g.years = i; break;
        case HOST_UI_SET_AUTOSAVE_QUIT: g.quit = i; break;
        case HOST_UI_SET_AUTOSAVE_SLOTS: save_retention_keep_autosaves(i); break;
        default: break;
    }
}

void autosave_start(const HostSettingValue *values)
{
    memset(&g, 0, sizeof g);
    for (int id = HOST_UI_SET_AUTOSAVE; id <= HOST_UI_SET_AUTOSAVE_SLOTS; id++)
        set(id, values[id].i);
    save_service_on_quit(on_quit);
}

#define APPLY(name, id) \
    int host_apply_##name(const HostSettingValue *v, char *err, size_t errsz) \
    { \
        (void)err; \
        (void)errsz; \
        set(id, v->i); \
        return 0; \
    }
APPLY(autosave, HOST_UI_SET_AUTOSAVE)
APPLY(autosave_minutes, HOST_UI_SET_AUTOSAVE_MINUTES)
APPLY(autosave_years, HOST_UI_SET_AUTOSAVE_YEARS)
APPLY(autosave_quit, HOST_UI_SET_AUTOSAVE_QUIT)
APPLY(autosave_slots, HOST_UI_SET_AUTOSAVE_SLOTS)
