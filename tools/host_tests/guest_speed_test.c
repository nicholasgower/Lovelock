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

static uint8_t post(void *user, unsigned command)
{
    (void)user;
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
                              game.queued < 0 && !game.file_due, post };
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
    for (int i = 1; i < GUEST_CMD_QUEUE_MAX; i++)
        CHECK(guest_command_submit(0x11, 0, 0) != 0);
    CHECK(guest_command_submit(0x11, 0, 0) == 0);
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
    test_unused();
    test_pause_and_steps();
    test_turbo();
    test_owners();
    test_unavailable();
    return ht_finish("guest_speed_test");
}
