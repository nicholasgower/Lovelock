/* guest_speed.c - pause owners, speed steps and turbo.  See guest_speed.h. */
#include "guest_speed.h"

#include "guest_command.h"
#include "guest_state.h"

#include <string.h>

/* Slowest first. */
static const uint16_t g_order[] = {
    GUEST_SPEED_SLOW, GUEST_SPEED_MODERATE, GUEST_SPEED_FAST,
    GUEST_SPEED_ULTRA_FAST, GUEST_SPEED_UNCAPPED
};
#define ORDER_N ((int)(sizeof g_order / sizeof g_order[0]))

static struct {
    int known;                  /* last holds the game's state */
    uint16_t last;              /* mode at the previous tick */
    uint16_t run;               /* wanted speed when not paused */
    unsigned owners;            /* bit per GuestPauseOwner */
    int turbo;                  /* wanted */
    int turbo_seen;             /* a tick has taken it */
    /* Shortcuts not yet applied. */
    int pause;                  /* 0 none, 1 pause, -1 resume */
    int stop_turbo;             /* the pause came after turbo */
    int steps;
    unsigned long asked_ms;
    int announce;               /* tell the player once the game agrees */
    int told_busy;
    GuestCmdTicket ticket;
    uint16_t ticket_mode;
    GuestSpeedNotice notice;
} g;

#define USER_BIT (1u << GUEST_PAUSE_USER)

static uint16_t target(void)
{
    if (g.owners & ~USER_BIT) return GUEST_SPEED_PAUSE;
    if (g.turbo) return GUEST_SPEED_UNCAPPED;
    return g.owners & USER_BIT ? GUEST_SPEED_PAUSE : g.run;
}

static void set_user_pause(int on)
{
    if (on) g.owners |= USER_BIT;
    else g.owners &= ~USER_BIT;
}

static void notice(GuestSpeedNoticeKind kind)
{
    g.notice.kind = kind;
    g.notice.speed = g.run;
}

static void end_turbo(void)
{
    g.turbo = 0;
    if (g.notice.kind == GUEST_SPEED_NOTICE_TURBO)
        g.notice.kind = GUEST_SPEED_NOTICE_NONE;
}

void guest_speed_pause(GuestPauseOwner owner, int hold)
{
    if ((unsigned)owner >= GUEST_PAUSE_OWNERS) return;
    if (!hold) {
        g.owners &= ~(1u << owner);
        return;
    }
    g.owners |= 1u << owner;
    /* Silently: whoever pauses the game has its own way to show it. */
    if (owner != GUEST_PAUSE_USER && g.turbo) {
        end_turbo();
        g.announce = 0;
    }
}

int guest_speed_pause_held(GuestPauseOwner owner)
{
    return (unsigned)owner < GUEST_PAUSE_OWNERS && (g.owners >> owner & 1u);
}

static void ask(unsigned long now_ms)
{
    if (!g.pause && !g.steps) g.asked_ms = now_ms;
}

void guest_speed_toggle_pause(unsigned long now_ms)
{
    ask(now_ms);
    /* Under turbo the game is running, so the key means "stop".  Decided here:
     * later presses may turn turbo on or off before the game looks. */
    int turbo = g.turbo && !g.stop_turbo;
    int paused = g.pause ? g.pause > 0 : (g.owners & USER_BIT) != 0;
    g.pause = turbo || !paused ? 1 : -1;
    if (turbo) g.stop_turbo = 1;
}

void guest_speed_step(int dir, unsigned long now_ms)
{
    ask(now_ms);
    g.steps += dir > 0 ? 1 : -1;
    if (!g.steps && !g.pause) g.announce = 1;     /* cancelled out */
}

int guest_speed_turbo_on(void) { return g.turbo; }

void guest_speed_turbo(int on, unsigned long now_ms)
{
    if (on) {
        if (g.owners & ~USER_BIT) return;
        ask(now_ms);
        g.turbo = 1;
        g.stop_turbo = 0;
        g.turbo_seen = g.told_busy = 0;
    } else if (g.turbo) {
        end_turbo();
        if (g.turbo_seen) g.announce = 1;
    }
}

/* The player's own choice replaces every wish but the host's pauses. */
static void adopt(uint16_t mode)
{
    set_user_pause(mode == GUEST_SPEED_PAUSE);
    if (mode != GUEST_SPEED_PAUSE) g.run = mode;
    if (g.turbo) {
        end_turbo();
        g.announce = 1;
    }
    if (g.ticket && guest_command_cancel(g.ticket) == 0) g.ticket = 0;
}

void guest_speed_picked(uint16_t mode)
{
    if (mode > GUEST_SPEED_UNCAPPED) return;
    adopt(mode);
    g.last = mode;
    g.known = 1;
}

static void apply_requests(void)
{
    if (g.pause) {
        set_user_pause(g.pause > 0);
        if (g.stop_turbo) end_turbo();
        g.pause = g.stop_turbo = 0;
        g.announce = 1;
    }
    if (g.steps) {
        int i = 0;
        while (i < ORDER_N - 1 && g_order[i] != g.run) i++;
        i += g.steps;
        g.run = g_order[i < 0 ? 0 : i >= ORDER_N ? ORDER_N - 1 : i];
        g.steps = 0;
        g.announce = 1;
    }
    if (g.turbo && !g.turbo_seen) {
        g.turbo_seen = 1;
        g.announce = 1;
    }
}

static unsigned command_for(uint16_t mode)
{
    switch (mode) {
        case GUEST_SPEED_UNCAPPED:   return GUEST_CMD_SPEED_UNCAPPED;
        case GUEST_SPEED_ULTRA_FAST: return GUEST_CMD_SPEED_ULTRA_FAST;
        default:                     return GUEST_CMD_SPEED_FAST + mode;
    }
}

void guest_speed_tick(int planet_loaded, uint16_t mode)
{
    if (mode > GUEST_SPEED_UNCAPPED) return;
    if (!g.known) {
        g.known = 1;
        g.last = mode;
        set_user_pause(mode == GUEST_SPEED_PAUSE);
        if (mode != GUEST_SPEED_PAUSE) g.run = mode;
    }
    if (g.ticket) {
        switch (guest_command_state(g.ticket, NULL)) {
            case GUEST_CMD_PENDING:
            case GUEST_CMD_POSTED:
                break;
            case GUEST_CMD_DELIVERED:
            case GUEST_CMD_FINISHED:
                g.last = g.ticket_mode;
                g.ticket = 0;
                break;
            default:
                g.ticket = 0;   /* tried again below */
                break;
        }
    }
    if (mode != g.last) {
        g.last = mode;
        adopt(mode);
    }
    if (!planet_loaded) return;
    apply_requests();

    uint16_t want = target();
    if (g.ticket && g.ticket_mode != want &&
        guest_command_cancel(g.ticket) == 0) g.ticket = 0;
    if (g.ticket) return;
    if (want == mode) {
        if (!g.announce) return;
        g.announce = 0;
        notice(mode == GUEST_SPEED_PAUSE ?
                   (g.owners & USER_BIT ? GUEST_SPEED_NOTICE_PAUSED :
                                          GUEST_SPEED_NOTICE_HELD) :
               g.turbo ? GUEST_SPEED_NOTICE_TURBO : GUEST_SPEED_NOTICE_SPEED);
        return;
    }
    /* The host's own speeds skip the handler that clears "Game Paused" from
     * the message line, so leave Pause through Fast. */
    if (mode == GUEST_SPEED_PAUSE && want >= GUEST_SPEED_ULTRA_FAST)
        want = GUEST_SPEED_FAST;
    g.ticket_mode = want;
    /* Pausing goes ahead of queued work, so "pause, then save" saves a paused
     * planet.  Resuming waits for it, so "save, then resume" does too. */
    g.ticket = guest_command_submit(command_for(want), GUEST_CMD_NEEDS_PLANET |
        (want == GUEST_SPEED_PAUSE ? GUEST_CMD_FIRST : 0), 0);
}

void guest_speed_expire(int planet_loaded, unsigned long now_ms)
{
    int waiting = g.pause || g.steps || (g.turbo && !g.turbo_seen);
    if (!waiting) return;
    if (!planet_loaded) {
        g.pause = g.stop_turbo = g.steps = 0;
        end_turbo();
        notice(GUEST_SPEED_NOTICE_NO_PLANET);
    } else if (now_ms - g.asked_ms >= GUEST_SPEED_WAIT_MS) {
        /* Turbo stays wanted: it can start while the key is still down. */
        if (g.pause || g.steps || !g.told_busy)
            notice(GUEST_SPEED_NOTICE_BUSY);
        g.pause = g.stop_turbo = g.steps = 0;
        g.told_busy = 1;
    }
}

int guest_speed_take_notice(GuestSpeedNotice *out)
{
    if (g.notice.kind == GUEST_SPEED_NOTICE_NONE) return 0;
    *out = g.notice;
    g.notice.kind = GUEST_SPEED_NOTICE_NONE;
    return 1;
}

int guest_speed_busy(void)
{
    return g.pause || g.steps || (g.turbo && !g.turbo_seen) ||
           g.notice.kind != GUEST_SPEED_NOTICE_NONE;
}

void guest_speed_reset(void)
{
    memset(&g, 0, sizeof g);
}
