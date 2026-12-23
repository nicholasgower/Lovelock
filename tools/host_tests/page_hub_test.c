/*
 * page_hub_test.c - the F9 menu: entries, keys, mouse, pause, the commands it
 * sends to the game, and drawing at several window sizes.
 *
 * host-test-sources: src/recomp/host/page_hub.c src/recomp/host/host_pages.c
 * host-test-sources: src/recomp/host/guest_command.c src/recomp/host/assist.c
 * host-test-sources: src/recomp/host/guest_speed.c
 * host-test-sources: src/recomp/host/guest_state.c
 * host-test-sources: src/recomp/host/host_actions.c
 * host-test-sources: src/recomp/host/host_gamepad.c
 * host-test-sources: src/recomp/host/host_pointer.c
 * host-test-sources: src/recomp/host/host_widgets.c src/recomp/host/host_text.c
 * host-test-sources: src/recomp/host/host_clipboard.c
 * host-test-sources: src/recomp/host/host_speech.c src/recomp/host/host_osd.c
 */
#include "host_test.h"
#include "speaks.h"
#include "layout_audit.h"
#include "recomp/host/assist.h"
#include "recomp/host/guest_command.h"
#include "recomp/host/guest_speed.h"
#include "recomp/host/host_actions.h"
#include "recomp/host/page_hub.h"

static HostPages g_pages;
static GuestState g_state;
static unsigned long g_now;
static unsigned g_posted;           /* last command + 1 */
static int g_loads, g_restarts, g_open_in_load, g_quits, g_can_ask;
static const char *g_load_says;

static void press(void *u) { (void)u; }
static const HostActionDef g_overlay = { "overlay", "Menu", "F9", press, NULL, NULL, 0 };

static void state(void *u, GuestState *out) { (void)u; *out = g_state; }
static const char *load(void *u, struct CPU *cpu)
{
    (void)u; (void)cpu;
    g_loads++;
    g_open_in_load = host_pages_modal_open(&g_pages);
    return g_load_says;
}
static void restart(void *u) { (void)u; g_restarts++; }
static int quit(void *u) { (void)u; g_quits += g_can_ask; return g_can_ask; }

static HostPageDef g_other[] = {
    { .id = "settings", .layer = HOST_PAGE_MODAL },
    { .id = "reference", .layer = HOST_PAGE_MODAL },
    { .id = "assist", .layer = HOST_PAGE_MODAL },
};

static uint8_t post(struct CPU *cpu, unsigned command)
{
    (void)cpu;
    g_posted = command + 1;
    return (uint8_t)command;
}
static int call(struct CPU *cpu, GuestCmdCall fn, void *user) { return fn(user, cpu); }

/* One pass of the game's main loop, and a UI poll. */
static void game(int idle)
{
    GuestCmdPort port = { NULL, g_state.planet_loaded, idle, post, call };
    guest_speed_tick(g_state.planet_loaded, g_state.paused ? GUEST_SPEED_PAUSE :
                                                             GUEST_SPEED_FAST);
    guest_command_pump(&port, g_now);
    if (g_posted) guest_command_entered((uint8_t)(g_posted - 1));
}
static void poll(unsigned long ms)
{
    g_now += ms;
    guest_command_expire(g_now);
    host_hub_poll(g_now);
}

static void setup(int planet, int w, int h)
{
    static const HostHubHost host = { NULL, state, load, restart, NULL, quit };
    char err[200];
    host_pages_init(&g_pages, NULL);
    host_actions_init(NULL);
    host_action_register(&g_overlay, err, sizeof err);
    guest_command_reset();
    guest_speed_reset();
    memset(&g_state, 0, sizeof g_state);
    g_state.planet_loaded = planet;
    g_posted = 0;
    g_loads = g_restarts = g_quits = g_can_ask = 0;
    g_load_says = NULL;
    CHECK(host_hub_register(&g_pages, &host) == 0);
    for (int i = 0; i < 3; i++) host_pages_register(&g_pages, &g_other[i], NULL);
    host_pages_set_client(&g_pages, w, h);
    g_now += 1000;
    host_hub_poll(g_now);
    host_pages_open(&g_pages, HOST_PAGE_HUB);
}

static int row_of(const char *id)
{
    for (int i = 0; i < host_hub_count(); i++)
        if (!strcmp(host_hub_id(i), id)) return i;
    return -1;
}
static int is_open(const char *id) { return host_pages_is_open(&g_pages, id); }
static void key(HostUiKey k) { host_pages_key(&g_pages, k, 0); }
static void choose(const char *id)
{
    int row = row_of(id);
    CHECKF(row >= 0, "entry %s", id);
    key(HOST_UI_KEY_HOME);
    for (int i = 0; i < row; i++) key(HOST_UI_KEY_DOWN);
    CHECK(host_hub_selected() == row);
    key(HOST_UI_KEY_ENTER);
}

static void test_entries(void)
{
    setup(1, 640, 350);
    CHECK(row_of("back") == 0 && row_of("settings") > 0 && row_of("reference") > 0);
    CHECK(row_of("mapview") < 0 && row_of("dashboard") < 0);    /* no such page */
    CHECK(host_hub_id(-1) == NULL && host_hub_id(host_hub_count()) == NULL);
    CHECK(host_hub_shows_action("settings") && !host_hub_shows_action("fullscreen"));

    choose("settings");
    CHECK(is_open("settings") && is_open("hub"));
    key(HOST_UI_KEY_ESCAPE);                            /* one step back */
    CHECK(!is_open("settings") && is_open("hub"));
    CHECK(host_hub_selected() == row_of("settings"));
    choose("reference");
    key(HOST_UI_KEY_F9);                                /* everything */
    CHECK(!host_pages_modal_open(&g_pages));

    host_pages_open(&g_pages, HOST_PAGE_HUB);
    CHECK(host_hub_selected() == 0);
    key(HOST_UI_KEY_ENTER);                             /* back */
    CHECK(!is_open("hub"));
    host_pages_open(&g_pages, HOST_PAGE_HUB);
    key(HOST_UI_KEY_ESCAPE);
    CHECK(!is_open("hub"));

    /* Assists: need a planet, and the menu looks different while one is on. */
    setup(0, 640, 350);
    choose("assist");
    CHECK(!is_open("assist") && strstr(host_hub_message(), "No planet"));
    setup(1, 640, 350);
    HwSurface off = { NULL, 0, 0, 0 }, on = { NULL, 0, 0, 0 };
    CHECK(host_pages_render(&g_pages, &off) == 1);
    assist_set(ASSIST_ENERGY, 1);
    CHECK(host_pages_render(&g_pages, &on) == 1);
    CHECK(memcmp(off.px, on.px, (size_t)on.w * on.h * sizeof *on.px) != 0);
    assist_all_off();
    CHECK(host_pages_render(&g_pages, &on) == 1);
    CHECK(memcmp(off.px, on.px, (size_t)on.w * on.h * sizeof *on.px) == 0);
    hw_surface_free(&off);
    hw_surface_free(&on);
    choose("assist");
    CHECK(is_open("assist"));

    setup(1, 640, 350);
    choose("restart");
    CHECK(g_restarts == 1);
    /* Tab and Shift+Tab walk through every entry too. */
    key(HOST_UI_KEY_HOME);
    for (int i = 1; i < host_hub_count(); i++) {
        key(HOST_UI_KEY_TAB);
        CHECK(host_hub_selected() == i);
    }
    key(HOST_UI_KEY_BACKTAB);
    CHECK(host_hub_selected() == host_hub_count() - 2);
}

static void test_mouse(void)
{
    static const int size[][2] = { { 640, 350 }, { 320, 200 }, { 1280, 700 } };
    HwRect r;
    for (int s = 0; s < 3; s++) {
        setup(1, size[s][0], size[s][1]);
        int n = host_hub_count();
        for (int i = 0; i < n; i++) {
            for (int k = 0; k < n && !host_hub_row(i, &r); k++)
                host_pages_mouse(&g_pages, HW_MOUSE_WHEEL, size[s][0] / 2,
                                 size[s][1] / 2, 0, -1);
            CHECKF(host_hub_row(i, &r), "row %d at %d", i, size[s][0]);
            CHECK(r.x >= 0 && r.y >= 0 && r.x + r.w <= size[s][0] &&
                  r.y + r.h <= size[s][1]);
        }
        key(HOST_UI_KEY_HOME);
        for (int i = 0; i < row_of("settings"); i++) key(HOST_UI_KEY_DOWN);
        CHECK(host_hub_row(row_of("settings"), &r));
        host_pages_mouse(&g_pages, HW_MOUSE_DOWN, r.x + 9, r.y + r.h / 2, 0, 0);
        CHECK(is_open("settings"));
    }
}

static void test_commands(void)
{
    static const struct { const char *id; unsigned cmd; } t[] = {
        { "save", GUEST_CMD_SAVE_PLANET }, { "save_as", GUEST_CMD_SAVE_AS },
        { "quit", GUEST_CMD_QUIT },
    };
    for (int i = 0; i < 3; i++) {
        setup(1, 640, 350);
        choose(t[i].id);
        CHECK(is_open("hub") && !g_posted);     /* not before the game can */
        poll(100);
        game(0);
        CHECK(is_open("hub") && !g_posted);
        game(1);
        CHECK(!is_open("hub"));                 /* the dialog gets the input */
        game(1);
        CHECKF(g_posted == t[i].cmd + 1, "%s sent %u", t[i].id, g_posted);
    }

    /* The game is showing something: say so, and do nothing later. */
    setup(1, 640, 350);
    choose("save");
    poll(100);
    game(0);
    poll(2000);
    CHECK(is_open("hub") && strstr(host_hub_message(), "finish there"));
    game(1); game(1);
    CHECK(is_open("hub") && !g_posted);

    /* Leaving takes the request back. */
    choose("quit");
    key(HOST_UI_KEY_ESCAPE);
    game(1); game(1);
    CHECK(!g_posted);

    setup(0, 640, 350);
    choose("save");
    CHECK(strstr(host_hub_message(), "No planet") && !guest_command_busy());
    choose("pause");
    CHECK(strstr(host_hub_message(), "No planet"));
    choose("quit");
    game(1); game(1);
    CHECK(g_posted == GUEST_CMD_QUIT + 1);

    /* Lovelock asks about unsaved progress when it can. */
    setup(1, 640, 350);
    g_can_ask = 1;
    choose("quit");
    game(1); game(1);
    CHECK(g_quits == 1 && !g_posted);
}

static void test_load(void)
{
    setup(0, 640, 350);
    choose("load");
    CHECK(g_loads == 0);
    game(1);
    CHECK(g_loads == 1 && !g_open_in_load && !is_open("hub"));

    setup(1, 640, 350);
    g_load_says = "Not now.";
    choose("load");
    game(1);
    CHECK(is_open("hub") && !strcmp(host_hub_message(), "Not now."));
    CHECK(host_hub_selected() == 0);
    g_load_says = "";                           /* the player cancelled */
    choose("load");
    game(1);
    CHECK(g_loads == 2 && is_open("hub") && !host_hub_message()[0]);
}

static void test_pause(void)
{
    setup(1, 640, 350);
    choose("pause");
    CHECK(is_open("hub") && guest_command_busy() + guest_speed_busy() > 0);
    game(1); game(1);
    CHECKF(g_posted == GUEST_CMD_SPEED_PAUSE + 1, "pause sent %u", g_posted);
    guest_speed_picked(GUEST_SPEED_PAUSE);
    g_state.paused = 1;
    game(1);
    CHECK(guest_speed_pause_held(GUEST_PAUSE_USER));
    g_posted = 0;
    choose("pause");
    game(1); game(1);
    CHECKF(g_posted == GUEST_CMD_SPEED_FAST + 1, "resume sent %u", g_posted);
    setup(1, 640, 350);

    /* A pause held for the menu lasts until the command has been sent. */
    guest_speed_pause(GUEST_PAUSE_OVERLAY, 1);
    game(1); game(1);
    CHECK(g_posted == GUEST_CMD_SPEED_PAUSE + 1);
    g_state.paused = 1;
    game(1);
    g_posted = 0;
    choose("save");
    game(1);
    guest_speed_pause(GUEST_PAUSE_OVERLAY, 0);  /* what closing does */
    game(1);
    CHECKF(g_posted == GUEST_CMD_SAVE_PLANET + 1, "sent %u", g_posted);
    for (int i = 0; i < 4 && g_posted == GUEST_CMD_SAVE_PLANET + 1; i++) game(1);
    CHECKF(g_posted == GUEST_CMD_SPEED_FAST + 1, "then %u", g_posted);
}

static void test_draw(void)
{
    static const int size[][2] = {
        { 320, 200 }, { 640, 350 }, { 640, 400 }, { 960, 525 }, { 1920, 1080 },
        { 200, 120 },
    };
    HwSurface s = { NULL, 0, 0, 0 };
    for (int i = 0; i < 6; i++)
        for (int planet = 0; planet < 2; planet++) {
            setup(planet, size[i][0], size[i][1]);
            CHECK(host_pages_render(&g_pages, &s) == 1);
            layout_check(&g_pages, "menu");
            choose("save");
            if (planet) poll(5000);
            CHECK(host_hub_message()[0]);
            CHECK(host_pages_render(&g_pages, &s) == 1);
            layout_check(&g_pages, "menu");
            g_state.paused = 1;
            guest_speed_pause(GUEST_PAUSE_OVERLAY, 1);
            poll(300);
            CHECK(host_pages_render(&g_pages, &s) == 1);
            layout_check(&g_pages, "menu");
            guest_speed_pause(GUEST_PAUSE_OVERLAY, 0);
        }
    hw_surface_free(&s);

    /* Redraws when the game changes, and only then. */
    setup(1, 640, 350);
    host_pages_update(&g_pages, &s);
    unsigned long frame = g_pages.frame;
    poll(300);
    host_pages_update(&g_pages, &s);
    CHECK(g_pages.frame == frame);
    g_state.paused = 1;
    poll(300);
    host_pages_update(&g_pages, &s);
    CHECK(g_pages.frame != frame);
    host_hub_notice("Speed: Fast", 0);
    CHECK(!strcmp(host_hub_message(), "Speed: Fast"));
    hw_surface_free(&s);
}

static void test_speech(void)
{
    setup(1, 640, 350);
    SPEAKS(&g_pages, HOST_PAGE_HUB, "Lovelock menu|Back to the game, F9|Esc");
}

int main(void)
{
    test_entries();
    test_mouse();
    test_commands();
    test_load();
    test_pause();
    test_draw();
    test_speech();
    return ht_finish("page_hub");
}
