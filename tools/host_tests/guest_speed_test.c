/*
 * guest_speed_test.c - native command queue, pause owners, speed steps and
 * turbo against a small stand-in for the game's main loop.
 *
 * host-test-sources: src/recomp/host/guest_command.c
 * host-test-sources: src/recomp/host/guest_speed.c
 */
#include "host_test.h"
#include "recomp/host/guest_command.h"
#include "recomp/host/guest_speed.h"
#include "recomp/host/guest_state.h"

static struct {
    int planet, dialog, drop, file_due;
    uint16_t mode;
    int queued;                 /* command in the game's queue, or -1 */
    int posts;
    char log[256];
    unsigned long now;
} game;

static int call(struct CPU *cpu, GuestCmdCall fn, void *user)
{
    return fn(user, cpu);
}

static uint8_t post(struct CPU *cpu, unsigned command)
{
    (void)cpu;
    CHECK(game.queued < 0);
    game.queued = (int)command;
    game.posts++;
    char s[16];
    snprintf(s, sizeof s, "%X ", command);
    strcat(game.log, s);
    return (uint8_t)(command ^ 0x80u);  /* the number is the port's business */
}

static void run_command(int c)
{
    if (c == GUEST_CMD_SPEED_UNCAPPED) game.mode = GUEST_SPEED_UNCAPPED;
    else if (c == GUEST_CMD_SPEED_ULTRA_FAST) game.mode = GUEST_SPEED_ULTRA_FAST;
    else if (c >= 0x50 && c <= 0x53) game.mode = (uint16_t)(c - 0x50);
    else if (c <= 0x07) game.file_due = 1;
}

/* n passes of the main loop.  A dialog keeps it from running at all. */
static void loop(int n)
{
    while (n-- > 0) {
        game.now += 10;
        guest_speed_expire(game.planet, game.now);
        guest_command_expire(game.now);
        if (game.dialog) continue;
        guest_speed_tick(game.planet, game.mode);
        GuestCmdPort port = { NULL, game.planet,
                              game.queued < 0 && !game.file_due, post, call };
        guest_command_pump(&port, game.now);
        game.file_due = 0;      /* the File dialog ran to its end */
        int c = game.queued;
        game.queued = -1;
        if (c < 0 || game.drop) continue;
        CHECK(guest_command_entered((uint8_t)(c ^ 0x80u)) != 0);
        run_command(c);
    }
}

/* The player uses the Speed menu. */
static void menu(uint16_t mode)
{
    CHECK(guest_command_entered(0x7E) == 0);
    guest_speed_picked(mode);
    game.mode = mode;
}

static void setup(uint16_t mode)
{
    guest_command_reset();
    guest_speed_reset();
    memset(&game, 0, sizeof game);
    game.planet = 1;
    game.queued = -1;
    game.mode = mode;
    game.now = 1000;
    loop(2);
    CHECK(game.posts == 0 && !guest_command_busy() && !guest_speed_busy());
}

static int noticed(GuestSpeedNoticeKind kind, uint16_t speed)
{
    GuestSpeedNotice n;
    if (!guest_speed_take_notice(&n)) return 0;
    if (n.kind != kind || n.speed != speed)
        printf("  notice %d %d\n", n.kind, n.speed);
    return n.kind == kind && n.speed == speed && !guest_speed_take_notice(&n);
}

static int quiet(void)
{
    GuestSpeedNotice n;
    return !guest_speed_take_notice(&n);
}

static void toggle(void) { guest_speed_toggle_pause(game.now); }
static void step(int d) { guest_speed_step(d, game.now); }
static void turbo(int on) { guest_speed_turbo(on, game.now); }

/* ---- command queue ------------------------------------------------------ */

static void test_queue(void)
{
    GuestCmdReason why;
    setup(GUEST_SPEED_FAST);
    CHECK(guest_command_state(0, &why) == GUEST_CMD_UNKNOWN);
    CHECK(guest_command_submit(0x6A, 0, 0) == 0);
    CHECK(guest_command_submit(0x102, 0, 0) == 0);

    GuestCmdTicket a = guest_command_submit(0x10, 0, 0);
    GuestCmdTicket b = guest_command_submit(0x11, 0, 0);
    CHECK(a && b && a != b && guest_command_busy());
    CHECK(guest_command_state(a, NULL) == GUEST_CMD_PENDING);
    loop(1);
    CHECK(guest_command_state(a, NULL) == GUEST_CMD_DELIVERED);
    CHECK(guest_command_state(b, NULL) == GUEST_CMD_PENDING);
    CHECK(guest_command_cancel(a) == -1);
    loop(1);
    CHECK(guest_command_state(a, &why) == GUEST_CMD_FINISHED && why == GUEST_CMD_OK);
    CHECK(guest_command_state(b, NULL) == GUEST_CMD_DELIVERED);
    loop(1);
    CHECK(!guest_command_busy() && !strcmp(game.log, "10 11 "));

    /* A File command finishes only after its dialog. */
    a = guest_command_submit(GUEST_CMD_SAVE_PLANET, GUEST_CMD_NEEDS_PLANET, 0);
    b = guest_command_submit(0x12, 0, 0);
    loop(1);
    CHECK(guest_command_state(a, NULL) == GUEST_CMD_DELIVERED && game.file_due);
    loop(1);
    CHECK(guest_command_state(a, NULL) == GUEST_CMD_DELIVERED);
    CHECK(guest_command_state(b, NULL) == GUEST_CMD_PENDING);
    loop(1);
    CHECK(guest_command_state(a, NULL) == GUEST_CMD_FINISHED);
    CHECK(guest_command_state(b, NULL) == GUEST_CMD_DELIVERED);
    loop(1);

    /* Rejections. */
    game.planet = 0;
    a = guest_command_submit(GUEST_CMD_SAVE_PLANET, GUEST_CMD_NEEDS_PLANET, 0);
    b = guest_command_submit(GUEST_CMD_NEW_PLANET, 0, 0);
    loop(1);
    CHECK(guest_command_state(a, &why) == GUEST_CMD_REJECTED &&
          why == GUEST_CMD_NO_PLANET);
    CHECK(guest_command_state(b, NULL) == GUEST_CMD_DELIVERED);
    loop(3);
    game.planet = 1;

    game.dialog = 1;
    a = guest_command_submit(0x10, 0, 100);
    b = guest_command_submit(0x11, 0, 0);
    loop(5);
    CHECK(guest_command_state(a, NULL) == GUEST_CMD_PENDING);
    loop(10);
    CHECK(guest_command_state(a, &why) == GUEST_CMD_REJECTED &&
          why == GUEST_CMD_TIMED_OUT);
    CHECK(guest_command_state(b, NULL) == GUEST_CMD_PENDING);
    CHECK(guest_command_cancel(b) == 0 && guest_command_cancel(b) == -1);
    CHECK(guest_command_state(b, &why) == GUEST_CMD_REJECTED &&
          why == GUEST_CMD_CANCELLED);
    game.dialog = 0;

    game.drop = 1;
    a = guest_command_submit(0x10, 0, 0);
    loop(1);
    CHECK(guest_command_state(a, NULL) == GUEST_CMD_POSTED);
    loop(1);
    CHECK(guest_command_state(a, &why) == GUEST_CMD_REJECTED &&
          why == GUEST_CMD_LOST);
    game.drop = 0;

    /* A full queue refuses; an old pending command survives the history. */
    game.dialog = 1;
    GuestCmdTicket first = guest_command_submit(0x10, 0, 0);
    for (int i = 2; i < GUEST_CMD_QUEUE_MAX; i++)
        CHECK(guest_command_submit(0x11, 0, 0) != 0);
    CHECK(guest_command_submit(0x11, 0, 0) == 0);
    a = guest_command_submit(0x12, GUEST_CMD_FIRST, 0);
    CHECK(a != 0 && guest_command_submit(0x12, GUEST_CMD_FIRST, 0) == 0);
    game.dialog = 0;
    loop(1);
    CHECK(guest_command_state(a, NULL) == GUEST_CMD_DELIVERED);
    setup(GUEST_SPEED_FAST);
    game.dialog = 1;
    first = guest_command_submit(0x10, 0, 0);
    for (int i = 0; i < 3 * GUEST_CMD_HISTORY; i++)
        CHECK(guest_command_cancel(guest_command_submit(0x11, 0, 0)) == 0);
    CHECK(guest_command_state(first, NULL) == GUEST_CMD_PENDING);
    game.dialog = 0;
    loop(2);
    CHECK(guest_command_state(first, NULL) == GUEST_CMD_FINISHED);
}

/* ---- host calls --------------------------------------------------------- */

static int g_calls;

/* Notes the mode it saw; user is what to return. */
static int saw_mode(void *user, struct CPU *cpu)
{
    (void)cpu;
    char s[8];
    snprintf(s, sizeof s, "m%d ", game.mode);
    strcat(game.log, s);
    g_calls++;
    return *(int *)user;
}

/* Runs the event loop, as a dialog does, and submits another call. */
static int nests(void *user, struct CPU *cpu)
{
    (void)cpu;
    static int ok = 0;
    GuestCmdPort port = { NULL, 1, 1, post, call };
    int before = g_calls;
    *(GuestCmdTicket *)user = guest_command_submit_call(saw_mode, &ok, 0, 0);
    guest_command_pump(&port, game.now);
    CHECK(g_calls == before);
    return 0;
}

/* The game's load routine: clears the planet, then maybe reads a new one. */
static int load(void *user, struct CPU *cpu)
{
    (void)cpu;
    guest_command_planet_changed();
    game.planet = *(int *)user;
    return !game.planet;
}

static int quits(void *user, struct CPU *cpu)
{
    (void)user; (void)cpu;
    guest_command_close();
    return 0;
}

static void test_calls(void)
{
    static int ok = 0, bad = 7;
    GuestCmdReason why;
    setup(GUEST_SPEED_FAST);
    CHECK(guest_command_submit_call(NULL, NULL, 0, 0) == 0);

    /* In line with menu commands, each after the one before took effect. */
    GuestCmdTicket a = guest_command_submit_call(saw_mode, &ok, 0, 0);
    guest_command_submit(GUEST_CMD_SPEED_PAUSE, 0, 0);
    GuestCmdTicket b = guest_command_submit_call(saw_mode, &bad, 0, 0);
    guest_command_submit(GUEST_CMD_SPEED_SLOW, 0, 0);
    guest_command_submit_call(saw_mode, &ok, 0, 0);
    loop(1);
    CHECK(guest_command_state(a, &why) == GUEST_CMD_FINISHED && why == GUEST_CMD_OK);
    CHECK(guest_command_state(b, NULL) == GUEST_CMD_PENDING);
    loop(6);
    CHECK(guest_command_state(b, &why) == GUEST_CMD_FINISHED &&
          why == GUEST_CMD_FAILED);
    CHECK(!strcmp(game.log, "m0 53 m3 52 m2 ") && !guest_command_busy());

    /* The same through the pause owners, whichever is asked for first. */
    for (int save_first = 0; save_first < 2; save_first++) {
        setup(GUEST_SPEED_FAST);
        if (save_first) guest_command_submit_call(saw_mode, &ok, 0, 0);
        guest_speed_pause(GUEST_PAUSE_OVERLAY, 1);
        if (!save_first) guest_command_submit_call(saw_mode, &ok, 0, 0);
        loop(4);
        guest_command_submit_call(saw_mode, &ok, 0, 0);
        guest_speed_pause(GUEST_PAUSE_OVERLAY, 0);
        loop(4);
        CHECKF(!strcmp(game.log, "53 m3 m3 50 "), "%s", game.log);
    }

    /* Also with the queue full of calls. */
    setup(GUEST_SPEED_FAST);
    while (guest_command_submit_call(saw_mode, &ok, 0, 0)) {}
    guest_speed_pause(GUEST_PAUSE_OVERLAY, 1);
    loop(3);
    CHECKF(!strncmp(game.log, "53 m3 ", 6), "%s", game.log);

    /* Rules shared with commands. */
    setup(GUEST_SPEED_FAST);
    g_calls = 0;
    game.dialog = 1;
    a = guest_command_submit_call(saw_mode, &ok, 0, 50);
    b = guest_command_submit_call(saw_mode, &ok, 0, 0);
    loop(10);
    CHECK(guest_command_state(a, &why) == GUEST_CMD_REJECTED &&
          why == GUEST_CMD_TIMED_OUT);
    CHECK(guest_command_cancel(b) == 0);
    game.dialog = 0;
    game.planet = 0;
    a = guest_command_submit_call(saw_mode, &ok, GUEST_CMD_NEEDS_PLANET, 0);
    loop(3);
    CHECK(guest_command_state(a, &why) == GUEST_CMD_REJECTED &&
          why == GUEST_CMD_NO_PLANET && g_calls == 0);

    /* No nesting; what a call submits runs on a later pass. */
    setup(GUEST_SPEED_FAST);
    g_calls = 0;
    GuestCmdTicket inner = 0;
    a = guest_command_submit_call(nests, &inner, 0, 0);
    loop(1);
    CHECK(guest_command_state(a, NULL) == GUEST_CMD_FINISHED && g_calls == 0);
    CHECK(guest_command_state(inner, NULL) == GUEST_CMD_PENDING);
    loop(1);
    CHECK(guest_command_state(inner, NULL) == GUEST_CMD_FINISHED && g_calls == 1);

    /* Exit or restart, from a call and with work queued. */
    g_calls = 0;
    a = guest_command_submit_call(quits, NULL, 0, 0);
    b = guest_command_submit_call(saw_mode, &ok, 0, 0);
    loop(5);
    CHECK(guest_command_state(a, &why) == GUEST_CMD_REJECTED && why == GUEST_CMD_CLOSED);
    CHECK(guest_command_state(b, &why) == GUEST_CMD_REJECTED && why == GUEST_CMD_CLOSED);
    CHECK(g_calls == 0 && !guest_command_busy());
    CHECK(guest_command_submit_call(saw_mode, &ok, 0, 0) == 0 &&
          guest_command_submit(0x10, 0, 0) == 0);
}

static void test_load(void)
{
    static int yes = 1, no = 0;
    /* A load keeps the mode, so every pause and its release still work. */
    for (int o = 0; o < GUEST_PAUSE_OWNERS; o++) {
        setup(GUEST_SPEED_ULTRA_FAST);
        guest_speed_pause((GuestPauseOwner)o, 1);
        loop(3);
        guest_command_submit_call(load, &yes, 0, 0);
        loop(5);
        CHECK(game.mode == GUEST_SPEED_PAUSE && game.posts == 1);
        CHECK(guest_speed_pause_held((GuestPauseOwner)o));
        guest_speed_pause((GuestPauseOwner)o, 0);
        loop(5);
        CHECK(game.mode == GUEST_SPEED_ULTRA_FAST);
    }
    /* Turbo, released before or after the load. */
    for (int early = 0; early < 2; early++) {
        setup(GUEST_SPEED_PAUSE);
        guest_speed_turbo(1, game.now);
        loop(5);
        guest_command_submit_call(load, &yes, 0, 0);
        if (early) guest_speed_turbo(0, game.now);
        loop(5);
        guest_speed_turbo(0, game.now);
        loop(5);
        CHECK(game.mode == GUEST_SPEED_PAUSE);
    }
    /* A failed load can lose the planet: the next one gets the right speed. */
    setup(GUEST_SPEED_SLOW);
    guest_speed_turbo(1, game.now);
    loop(5);
    guest_command_submit_call(load, &no, 0, 0);
    loop(2);
    CHECK(noticed(GUEST_SPEED_NOTICE_TURBO, GUEST_SPEED_SLOW));
    CHECK(guest_speed_turbo_on());
    guest_speed_turbo(0, game.now);
    CHECK(!guest_speed_turbo_on());         /* its text goes at once */
    loop(5);
    CHECK(game.mode == GUEST_SPEED_UNCAPPED && quiet());
    guest_command_submit_call(load, &yes, 0, 0);
    loop(5);
    CHECK(game.mode == GUEST_SPEED_SLOW);
    CHECK(noticed(GUEST_SPEED_NOTICE_SPEED, GUEST_SPEED_SLOW));
}

/* Work for a planet does not reach the next one. */
static GuestCmdTicket g_in_load;

static int load_and_submit(void *user, struct CPU *cpu)
{
    int rc = load(user, cpu);
    static int ok = 0;
    g_in_load = guest_command_submit_call(saw_mode, &ok, GUEST_CMD_NEEDS_PLANET, 0);
    return rc;
}

static void test_other_planet(void)
{
    static int yes = 1, no = 0, ok = 0;
    GuestCmdReason why;
    setup(GUEST_SPEED_FAST);
    GuestCmdTicket before = guest_command_submit_call(saw_mode, &ok,
                                                      GUEST_CMD_NEEDS_PLANET, 0);
    guest_command_submit_call(load_and_submit, &yes, 0, 0);
    GuestCmdTicket save = guest_command_submit(GUEST_CMD_SAVE_PLANET,
                                               GUEST_CMD_NEEDS_PLANET, 0);
    GuestCmdTicket any = guest_command_submit(0x10, 0, 0);
    loop(6);
    CHECK(guest_command_state(before, NULL) == GUEST_CMD_FINISHED);
    CHECK(guest_command_state(save, &why) == GUEST_CMD_REJECTED &&
          why == GUEST_CMD_OTHER_PLANET);
    CHECK(guest_command_state(any, NULL) == GUEST_CMD_FINISHED);
    CHECK(guest_command_state(g_in_load, NULL) == GUEST_CMD_FINISHED);
    CHECK(!strcmp(game.log, "m0 10 m0 "));

    /* The player loads one while the item waits. */
    game.dialog = 1;
    save = guest_command_submit_call(saw_mode, &ok, GUEST_CMD_NEEDS_PLANET, 0);
    loop(2);
    guest_command_planet_changed();
    game.dialog = 0;
    loop(1);
    CHECK(guest_command_state(save, &why) == GUEST_CMD_REJECTED &&
          why == GUEST_CMD_OTHER_PLANET);
    guest_command_submit_call(load, &no, 0, 0);
    save = guest_command_submit_call(saw_mode, &ok, GUEST_CMD_NEEDS_PLANET, 0);
    loop(2);
    CHECK(guest_command_state(save, &why) == GUEST_CMD_REJECTED &&
          why == GUEST_CMD_NO_PLANET);

    /* A speed change is not lost: it is sent again. */
    setup(GUEST_SPEED_FAST);
    guest_command_submit_call(load, &yes, 0, 0);
    guest_command_submit_call(saw_mode, &ok, 0, 0);
    step(1);
    loop(8);
    CHECK(game.mode == GUEST_SPEED_ULTRA_FAST);
}

/* ---- speed -------------------------------------------------------------- */

static void test_unused(void)
{
    for (uint16_t m = 0; m <= GUEST_SPEED_UNCAPPED; m++) {
        setup(m);
        loop(50);
        menu(GUEST_SPEED_SLOW);
        loop(50);
        menu(GUEST_SPEED_PAUSE);
        game.planet = 0;
        loop(50);
        CHECK(game.posts == 0 && quiet() && game.mode == GUEST_SPEED_PAUSE);
    }
}

static void test_pause_and_steps(void)
{
    setup(GUEST_SPEED_MODERATE);
    toggle();
    loop(3);
    CHECK(game.mode == GUEST_SPEED_PAUSE && game.posts == 1);
    CHECK(noticed(GUEST_SPEED_NOTICE_PAUSED, GUEST_SPEED_MODERATE));
    loop(20);
    CHECK(game.posts == 1 && quiet());
    toggle();
    loop(3);
    CHECK(game.mode == GUEST_SPEED_MODERATE);
    CHECK(noticed(GUEST_SPEED_NOTICE_SPEED, GUEST_SPEED_MODERATE));

    /* While the host pauses too, "unpause" must not be answered "paused". */
    guest_speed_pause(GUEST_PAUSE_OVERLAY, 1);
    loop(3);
    CHECK(game.mode == GUEST_SPEED_PAUSE && quiet());
    toggle();
    loop(3);
    CHECK(noticed(GUEST_SPEED_NOTICE_PAUSED, GUEST_SPEED_MODERATE));
    toggle();
    loop(3);
    CHECK(game.mode == GUEST_SPEED_PAUSE);
    CHECK(noticed(GUEST_SPEED_NOTICE_HELD, GUEST_SPEED_MODERATE));
    guest_speed_pause(GUEST_PAUSE_OVERLAY, 0);
    loop(3);
    CHECK(game.mode == GUEST_SPEED_MODERATE && quiet());
    game.posts = 2;

    /* Two presses before the game looks: nothing to do, but answered. */
    toggle(); toggle();
    loop(3);
    CHECK(game.mode == GUEST_SPEED_MODERATE && game.posts == 2);
    CHECK(noticed(GUEST_SPEED_NOTICE_SPEED, GUEST_SPEED_MODERATE));

    static const uint16_t up[] = { GUEST_SPEED_FAST, GUEST_SPEED_ULTRA_FAST,
                                   GUEST_SPEED_UNCAPPED, GUEST_SPEED_UNCAPPED };
    for (int i = 0; i < 4; i++) {
        step(1);
        loop(3);
        CHECK(game.mode == up[i] && noticed(GUEST_SPEED_NOTICE_SPEED, up[i]));
    }
    static const uint16_t dn[] = { GUEST_SPEED_ULTRA_FAST, GUEST_SPEED_FAST,
                                   GUEST_SPEED_MODERATE, GUEST_SPEED_SLOW,
                                   GUEST_SPEED_SLOW };
    for (int i = 0; i < 5; i++) {
        step(-1);
        loop(3);
        CHECK(game.mode == dn[i] && noticed(GUEST_SPEED_NOTICE_SPEED, dn[i]));
    }
    step(1); step(1);
    loop(3);
    CHECK(game.mode == GUEST_SPEED_FAST);

    /* Stepping while paused stays paused and applies on resume. */
    CHECK(noticed(GUEST_SPEED_NOTICE_SPEED, GUEST_SPEED_FAST));
    toggle(); loop(3); quiet();
    step(1); loop(3);
    CHECK(game.mode == GUEST_SPEED_PAUSE);
    CHECK(noticed(GUEST_SPEED_NOTICE_PAUSED, GUEST_SPEED_ULTRA_FAST));
    game.log[0] = '\0';
    toggle(); loop(4);
    CHECK(game.mode == GUEST_SPEED_ULTRA_FAST);
    CHECK(!strcmp(game.log, "50 100 "));    /* Fast clears "Game Paused" */
    CHECK(noticed(GUEST_SPEED_NOTICE_SPEED, GUEST_SPEED_ULTRA_FAST));
}

static void test_turbo(void)
{
    for (uint16_t m = 0; m <= GUEST_SPEED_UNCAPPED; m++) {
        setup(m);
        turbo(1);
        loop(5);
        CHECK(game.mode == GUEST_SPEED_UNCAPPED);
        CHECK(noticed(GUEST_SPEED_NOTICE_TURBO, m == GUEST_SPEED_PAUSE ? 0 : m));
        turbo(0);
        loop(5);
        CHECKF(game.mode == m, "turbo from %d ended at %d", m, game.mode);
        CHECK(noticed(m == GUEST_SPEED_PAUSE ? GUEST_SPEED_NOTICE_PAUSED
                                             : GUEST_SPEED_NOTICE_SPEED,
                      m == GUEST_SPEED_PAUSE ? 0 : m));
        turbo(0);
        loop(5);
        CHECK(quiet());
    }

    /* Released before the game looks. */
    setup(GUEST_SPEED_SLOW);
    turbo(1); turbo(0);
    loop(5);
    CHECK(game.posts == 0 && quiet());

    /* The menu wins, also when it picks the speed turbo runs at. */
    static const uint16_t picks[] = { GUEST_SPEED_MODERATE, GUEST_SPEED_PAUSE,
                                      GUEST_SPEED_UNCAPPED };
    for (int i = 0; i < 3; i++) {
        setup(GUEST_SPEED_FAST);
        turbo(1);
        loop(5); quiet();
        menu(picks[i]);
        loop(5);
        CHECK(game.mode == picks[i] && !quiet());
        turbo(0);
        loop(5);
        CHECK(game.mode == picks[i] && quiet());
    }

    /* Pause during turbo stops the game, whatever it was before. */
    for (uint16_t m = GUEST_SPEED_SLOW; m <= GUEST_SPEED_PAUSE; m++) {
        setup(m);
        turbo(1);
        loop(5);
        toggle();
        loop(5);
        CHECK(game.mode == GUEST_SPEED_PAUSE);
        turbo(0);
        loop(5);
        CHECK(game.mode == GUEST_SPEED_PAUSE);
    }

    /* Several presses before the game looks count in the order they came.
     * P pause, + and - turbo: the mode with the key as left, then released. */
    static const struct { const char *keys; int from_pause; uint16_t now, end; }
        order[] = {
        { "P+", 0, GUEST_SPEED_UNCAPPED, GUEST_SPEED_PAUSE },
        { "+P", 0, GUEST_SPEED_PAUSE, GUEST_SPEED_PAUSE },
        { "P+", 1, GUEST_SPEED_UNCAPPED, GUEST_SPEED_SLOW },
        { "+P", 1, GUEST_SPEED_PAUSE, GUEST_SPEED_PAUSE },
        { "+P-", 1, GUEST_SPEED_PAUSE, GUEST_SPEED_PAUSE },
        { "+P-+", 0, GUEST_SPEED_UNCAPPED, GUEST_SPEED_PAUSE },
        { "+PP", 0, GUEST_SPEED_SLOW, GUEST_SPEED_SLOW },
    };
    for (size_t i = 0; i < sizeof order / sizeof order[0]; i++) {
        setup(GUEST_SPEED_SLOW);
        if (order[i].from_pause) { toggle(); loop(5); }
        for (const char *k = order[i].keys; *k; k++) {
            if (*k == 'P') toggle();
            else turbo(*k == '+');
        }
        loop(5);
        CHECKF(game.mode == order[i].now, "%s: %d", order[i].keys, game.mode);
        turbo(0);
        loop(5);
        CHECKF(game.mode == order[i].end, "%s end: %d", order[i].keys, game.mode);
    }

    /* A pause that is given up on leaves turbo running. */
    setup(GUEST_SPEED_SLOW);
    turbo(1); loop(5); quiet();
    game.dialog = 1;
    toggle(); loop(200);
    CHECK(noticed(GUEST_SPEED_NOTICE_BUSY, GUEST_SPEED_SLOW));
    game.dialog = 0;
    loop(5);
    CHECK(game.mode == GUEST_SPEED_UNCAPPED && guest_speed_turbo_on());

    /* A step during turbo changes what it returns to. */
    setup(GUEST_SPEED_SLOW);
    turbo(1); loop(5);
    step(1); loop(5);
    CHECK(game.mode == GUEST_SPEED_UNCAPPED);
    turbo(0); loop(5);
    CHECK(game.mode == GUEST_SPEED_MODERATE);

    /* Released while an event notice is open: restored once it closes. */
    setup(GUEST_SPEED_SLOW);
    turbo(1); loop(5); quiet();
    game.dialog = 1;
    turbo(0);
    loop(1000);
    CHECK(game.mode == GUEST_SPEED_UNCAPPED && quiet());
    game.dialog = 0;
    loop(3);
    CHECK(game.mode == GUEST_SPEED_SLOW);
    CHECK(noticed(GUEST_SPEED_NOTICE_SPEED, GUEST_SPEED_SLOW));

    /* An event the game drops is sent again. */
    setup(GUEST_SPEED_SLOW);
    turbo(1); loop(5);
    game.drop = 1;
    turbo(0); loop(4);
    game.drop = 0;
    loop(4);
    CHECK(game.mode == GUEST_SPEED_SLOW);
}

static void test_owners(void)
{
    /* One owner's release does not undo another's pause, in any order. */
    for (int a = GUEST_PAUSE_OVERLAY; a < GUEST_PAUSE_OWNERS; a++)
        for (int b = GUEST_PAUSE_OVERLAY; b < GUEST_PAUSE_OWNERS; b++) {
            if (a == b) continue;
            setup(GUEST_SPEED_ULTRA_FAST);
            guest_speed_pause((GuestPauseOwner)a, 1);
            guest_speed_pause((GuestPauseOwner)a, 1);
            loop(3);
            guest_speed_pause((GuestPauseOwner)b, 1);
            loop(3);
            guest_speed_pause((GuestPauseOwner)a, 0);
            loop(3);
            CHECK(game.mode == GUEST_SPEED_PAUSE && game.posts == 1);
            guest_speed_pause((GuestPauseOwner)b, 0);
            loop(4);
            CHECK(game.mode == GUEST_SPEED_ULTRA_FAST && quiet());
        }

    /* The player's pause outlives a host pause, from the key or the menu. */
    for (int from_menu = 0; from_menu < 2; from_menu++) {
        setup(GUEST_SPEED_FAST);
        if (from_menu) menu(GUEST_SPEED_PAUSE);
        else toggle();
        loop(3);
        CHECK(guest_speed_pause_held(GUEST_PAUSE_USER));
        guest_speed_pause(GUEST_PAUSE_OVERLAY, 1);
        loop(3);
        guest_speed_pause(GUEST_PAUSE_OVERLAY, 0);
        loop(3);
        CHECK(game.mode == GUEST_SPEED_PAUSE);
        toggle();
        loop(3);
        CHECK(game.mode == GUEST_SPEED_FAST);
    }

    /* Losing focus during turbo: release, then the focus pause. */
    setup(GUEST_SPEED_MODERATE);
    turbo(1); loop(5);
    turbo(0);
    guest_speed_pause(GUEST_PAUSE_FOCUS, 1);
    loop(5);
    CHECK(game.mode == GUEST_SPEED_PAUSE);
    guest_speed_pause(GUEST_PAUSE_FOCUS, 0);
    loop(5);
    CHECK(game.mode == GUEST_SPEED_MODERATE);

    /* A host pause ends turbo for good, though the key is still down. */
    for (uint16_t m = GUEST_SPEED_SLOW; m <= GUEST_SPEED_PAUSE; m++) {
        setup(m);
        turbo(1); loop(5); quiet();
        guest_speed_pause(GUEST_PAUSE_OVERLAY, 1);
        CHECK(!guest_speed_turbo_on());
        loop(5);
        CHECK(game.mode == GUEST_SPEED_PAUSE);
        guest_speed_pause(GUEST_PAUSE_OVERLAY, 0);
        loop(5);
        CHECK(game.mode == m && quiet());
        turbo(0); loop(5);
        CHECK(game.mode == m && quiet());
    }

    /* A host pause beats turbo and a new menu choice, and keeps the choice. */
    setup(GUEST_SPEED_FAST);
    guest_speed_pause(GUEST_PAUSE_MINIMIZE, 1);
    turbo(1);
    loop(3);
    CHECK(game.mode == GUEST_SPEED_PAUSE);
    menu(GUEST_SPEED_SLOW);
    loop(3);
    CHECK(game.mode == GUEST_SPEED_PAUSE);
    guest_speed_pause(GUEST_PAUSE_MINIMIZE, 0);
    loop(3);
    CHECK(game.mode == GUEST_SPEED_SLOW);

    /* Held before a planet exists; loading while paused stays paused. */
    setup(GUEST_SPEED_FAST);
    game.planet = 0;
    guest_speed_pause(GUEST_PAUSE_OVERLAY, 1);
    loop(5);
    CHECK(game.posts == 0);
    game.planet = 1;
    loop(3);
    CHECK(game.mode == GUEST_SPEED_PAUSE);
    guest_speed_pause(GUEST_PAUSE_OVERLAY, 0);
    toggle();
    loop(3);
    CHECK(game.mode == GUEST_SPEED_PAUSE);
    game.dialog = 1;
    loop(5);
    game.planet = 0;
    loop(5);
    game.planet = 1;
    game.dialog = 0;
    loop(5);
    CHECK(game.mode == GUEST_SPEED_PAUSE);
}

/* Focus, minimize and overlay pauses (issue #29) meeting the player's own pause
 * and a planet that comes or goes meanwhile. */
static void test_window_pauses(void)
{
    static const GuestPauseOwner all[] = { GUEST_PAUSE_FOCUS, GUEST_PAUSE_MINIMIZE,
                                           GUEST_PAUSE_OVERLAY };
    /* Every set of reasons, released in both directions; the player pauses with
     * the key or the menu while they hold, before some are gone or after. */
    for (int set = 1; set < 8; set++)
        for (int back = 0; back < 2; back++)
            for (int user = 0; user < 3; user++) {
                setup(GUEST_SPEED_MODERATE);
                for (int i = 0; i < 3; i++)
                    if (set >> i & 1) { guest_speed_pause(all[i], 1); loop(2); }
                CHECK(game.mode == GUEST_SPEED_PAUSE && game.posts == 1);
                CHECK(!guest_speed_pause_held(GUEST_PAUSE_USER));
                if (user == 1) toggle();
                if (user == 2) menu(GUEST_SPEED_PAUSE);
                loop(3);
                int left = set;
                for (int k = 0; k < 3; k++) {
                    int i = back ? 2 - k : k;
                    CHECK(game.mode == GUEST_SPEED_PAUSE || !left);
                    guest_speed_pause(all[i], 0);
                    left &= ~(1 << i);
                    loop(4);
                }
                CHECKF(game.mode == (user ? GUEST_SPEED_PAUSE : GUEST_SPEED_MODERATE),
                       "set %d back %d user %d: mode %d", set, back, user, game.mode);
                if (!user) continue;
                toggle(); loop(4);
                CHECK(game.mode == GUEST_SPEED_MODERATE);
            }

    for (int i = 0; i < 3; i++) {
        /* Away and back before the game looks: it never notices. */
        setup(GUEST_SPEED_FAST);
        guest_speed_pause(all[i], 1);
        guest_speed_pause(all[i], 0);
        loop(5);
        CHECK(game.posts == 0 && game.mode == GUEST_SPEED_FAST);

        /* The player pauses, unpauses and leaves again: nothing is left over. */
        setup(GUEST_SPEED_FAST);
        guest_speed_pause(all[i], 1); loop(3);
        toggle(); loop(3);
        toggle(); loop(3);
        CHECK(game.mode == GUEST_SPEED_PAUSE);
        guest_speed_pause(all[i], 0); loop(4);
        CHECK(game.mode == GUEST_SPEED_FAST);

        for (int user = 0; user < 2; user++) {
            uint16_t want = user ? GUEST_SPEED_PAUSE : GUEST_SPEED_SLOW;
            /* Another planet replaces this one while it is held. */
            setup(GUEST_SPEED_SLOW);
            if (user) { toggle(); loop(3); }
            guest_speed_pause(all[i], 1); loop(3);
            guest_command_planet_changed();
            loop(3);
            CHECK(game.mode == GUEST_SPEED_PAUSE);
            guest_speed_pause(all[i], 0); loop(4);
            CHECK(game.mode == want);

            /* The planet is gone when the hold ends; the next one runs as the
             * player left it, not in the host's pause. */
            setup(GUEST_SPEED_SLOW);
            if (user) { toggle(); loop(3); }
            guest_speed_pause(all[i], 1); loop(3);
            game.planet = 0; loop(3);
            guest_speed_pause(all[i], 0); loop(3);
            int posts = game.posts;
            loop(3);
            CHECK(game.posts == posts);
            game.planet = 1; loop(4);
            CHECK(game.mode == want);

            /* Held without a planet, which then arrives during the hold. */
            setup(GUEST_SPEED_SLOW);
            if (user) { toggle(); loop(3); }
            game.planet = 0; loop(2);
            guest_speed_pause(all[i], 1); loop(3);
            game.planet = 1; loop(3);
            CHECK(game.mode == GUEST_SPEED_PAUSE);
            guest_speed_pause(all[i], 0); loop(4);
            CHECK(game.mode == want);
        }

        /* A new planet that starts at a speed of its own is paused again, and
         * keeps that speed afterwards. */
        setup(GUEST_SPEED_SLOW);
        guest_speed_pause(all[i], 1); loop(3);
        game.mode = GUEST_SPEED_FAST;
        loop(3);
        CHECK(game.mode == GUEST_SPEED_PAUSE);
        guest_speed_pause(all[i], 0); loop(4);
        CHECK(game.mode == GUEST_SPEED_FAST);
    }
}

static void test_unavailable(void)
{
    setup(GUEST_SPEED_FAST);
    game.planet = 0;
    toggle(); loop(1);
    CHECK(noticed(GUEST_SPEED_NOTICE_NO_PLANET, GUEST_SPEED_FAST));
    turbo(1); loop(1);
    CHECK(noticed(GUEST_SPEED_NOTICE_NO_PLANET, GUEST_SPEED_FAST));
    game.planet = 1;
    loop(5);
    CHECK(game.posts == 0 && game.mode == GUEST_SPEED_FAST && quiet());
    turbo(0);

    /* A press during a dialog is dropped, not saved for later. */
    game.dialog = 1;
    toggle(); step(1);
    loop(100);
    CHECK(quiet());
    loop(100);
    CHECK(noticed(GUEST_SPEED_NOTICE_BUSY, GUEST_SPEED_FAST));
    game.dialog = 0;
    loop(5);
    CHECK(game.posts == 0 && game.mode == GUEST_SPEED_FAST && quiet());

    /* Turbo says so once and starts if the key is still down. */
    game.dialog = 1;
    turbo(1);
    loop(500);
    CHECK(noticed(GUEST_SPEED_NOTICE_BUSY, GUEST_SPEED_FAST));
    loop(500);
    CHECK(quiet());
    game.dialog = 0;
    loop(5);
    CHECK(game.mode == GUEST_SPEED_UNCAPPED);
    turbo(0);
    loop(5);
    CHECK(game.mode == GUEST_SPEED_FAST);
}

int main(void)
{
    test_queue();
    test_calls();
    test_load();
    test_other_planet();
    test_unused();
    test_pause_and_steps();
    test_turbo();
    test_owners();
    test_window_pauses();
    test_unavailable();
    return ht_finish("guest_speed_test");
}
