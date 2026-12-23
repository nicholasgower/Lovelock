/*
 * script_clock_test.c - the scripted-test clock and its holds.
 *
 * host-test-sources: src/recomp/host/script_clock.c src/recomp/host/guest_state.c
 */
#include "host_test.h"
#include "recomp/host/script_clock.h"
#include "recomp_symbols.h"
#include <stdlib.h>
#include <string.h>

static ScriptClock c;
static ScriptView v;
static char err[160];

static const ScriptHold *test(unsigned long now)
{
    unsigned long held = 0;
    return script_clock_test(&c, &v, now, &held);
}

static void parsing(void)
{
    static const char *const bad[] = {
        "100", "100:", "0:planet", "x:planet", "100:Planet", "100:window:",
        "100:window:35", "100:window:3x", "200:planet;100:paused",
        "100:planet;oops", "100:a-name-longer-than-the-field",
        "100:x>5", "100:z>=5", "100:x>=", "100:y<=-1", "100:x>=5a", "100:x==5",
    };
    CHECKF(script_clock_parse(&c, NULL, err, sizeof err) == 0, "unset");
    CHECKF(script_clock_parse(&c, "", err, sizeof err) == 0, "empty");
    CHECKF(script_clock_parse(&c, "100:planet;200:window:30;200:intro;", err,
                             sizeof err) == 3, "three holds");
    CHECKF(c.hold[1].kind == SCRIPT_HOLD_WINDOW && c.hold[1].arg == 30, "window");
    CHECKF(c.hold[2].kind == SCRIPT_HOLD_WINDOW && c.hold[2].arg == 11, "intro");
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        err[0] = 0;
        CHECKF(script_clock_parse(&c, bad[i], err, sizeof err) == -1 && err[0] &&
               !c.count, "accepted '%s'", bad[i]);
    }
}

static void clock_and_limit(void)
{
    memset(&v, 0, sizeof v);
    script_clock_parse(&c, "100:menu-open;100:paused;200:sampled", err, sizeof err);
    script_clock_advance(&c, 15);
    CHECKF(c.ms == 15 && c.lag == 0, "follows wall time");
    script_clock_advance(&c, 3015);         /* a 3 s stall */
    CHECKF(c.ms == 35 && c.lag == 2980, "a stall moves it one step");
    unsigned long now = 3015;
    while (!c.holding && now < 4000) script_clock_advance(&c, now += 10);
    CHECKF(c.ms == 99, "stops before the hold");
    script_clock_advance(&c, now += 500);
    CHECKF(c.ms == 99 && c.lag == now - 99, "stays there and counts the lag");
    CHECKF(!test(now), "false condition keeps it");
    CHECKF(!script_clock_expired(&c, c.since + SCRIPT_HOLD_LIMIT_MS), "at limit");
    CHECKF(script_clock_expired(&c, c.since + SCRIPT_HOLD_LIMIT_MS + 1), "past limit");
    v.menu_open = 1;
    unsigned long held = 0;
    const ScriptHold *h = script_clock_test(&c, &v, now, &held);
    CHECKF(h == &c.hold[0] && held == now - c.since, "ends and reports");
    CHECKF(!test(now), "one hold per arrival");
    script_clock_advance(&c, now += 10);
    CHECKF(c.ms == 99 && c.holding && c.next == 1, "second hold at the same time");
    v.state.planet_loaded = v.state.paused = v.stepping = 1;
    CHECKF(!test(now) && !test(now), "paused, but the last step still runs");
    v.stepping = 0;
    CHECKF(!test(now), "seen once without a step");
    CHECKF(test(now) != NULL, "paused");
    script_clock_advance(&c, now += 10);
    CHECKF(c.ms == 109 && !c.holding, "moves on");
    CHECKF(!script_clock_expired(&c, now + 99999), "no limit while running");
}

static int holds(const char *name)      /* does the condition hold in v? */
{
    char spec[64];
    snprintf(spec, sizeof spec, "1:%s", name);
    if (script_clock_parse(&c, spec, err, sizeof err) != 1) return -1;
    script_clock_advance(&c, 5);
    return test(5) != NULL;
}

static void conditions(void)
{
    memset(&v, 0, sizeof v);
    v.front_window = -1;
    CHECKF(holds("window:0") == 0 && holds("intro") == 0, "no window");
    v.front_window = 11;
    CHECKF(holds("intro") == 1 && holds("window:12") == 0, "front window");
    CHECKF(holds("menu-closed") == 1 && holds("menu-open") == 0, "menu closed");
    v.menu_open = 1;
    CHECKF(holds("menu-closed") == 0 && holds("menu-open") == 1, "menu open");
    CHECKF(holds("sampled") == 0, "not sampled");
    v.sampled = 1;
    CHECKF(holds("sampled") == 1, "sampled");
    v.state.paused = 1;
    CHECKF(holds("paused") == 0, "paused needs a planet");
    v.pointer_x = 200;
    v.pointer_y = 90;
    CHECKF(holds("x>=200") == 1 && holds("x<=200") == 1 && holds("x>=201") == 0 &&
           holds("x<=199") == 0, "pointer x");
    CHECKF(holds("y>=90") == 1 && holds("y<=89") == 0, "pointer y");

    memset(&v, 0, sizeof v);
    v.state.planet_loaded = 1;
    CHECKF(holds("planet") == 0, "a loaded planet is not a running one");
    v.state.time_age = 7;
    CHECKF(!test(6), "one date change may be the load itself");
    CHECKF(!test(7), "same date");
    v.state.time_fraction = 1;
    v.state.paused = 1;
    CHECKF(!test(8), "paused planet");
    v.state.paused = 0;
    CHECKF(test(9) != NULL, "running");
}

static void guest_view(void)
{
    uint8_t *mem = calloc(1, 0x100000);
    if (!mem) return;
    uint32_t stack = SIMEARTH_SYM_UI_WINDOW_STACK_LINEAR;
    uint32_t menu = SIMEARTH_SYM_UI_OPEN_MENU_INDEX_LINEAR;
    mem[stack + 1] = 0x80;
    mem[stack + 2] = 5;                     /* stale entry after the end */
    mem[menu] = mem[menu + 1] = 0xFF;
    script_view_read(&v, mem, 0x100000);
    CHECKF(v.front_window == -1 && !v.menu_open, "empty stack, no menu");
    mem[stack] = 30; mem[stack + 1] = 0; mem[stack + 3] = 0x80;
    mem[menu] = 0x33; mem[menu + 1] = 0;
    script_view_read(&v, mem, 0x100000);
    CHECKF(v.front_window == 30 && v.menu_open, "window and menu");
    script_view_read(&v, NULL, 0);
    CHECKF(v.front_window == -1 && !v.menu_open, "no memory");
    free(mem);
}

int main(void)
{
    parsing();
    clock_and_limit();
    conditions();
    guest_view();
    return ht_finish("script_clock");
}
