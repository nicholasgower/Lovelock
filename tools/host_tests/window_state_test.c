/*
 * window_state_test.c - remembering and restoring the window (issue #43).
 *
 * host-test-sources: src/recomp/host/window_state.c src/recomp/host/host_dpi.c
 */
#include "host_test.h"
#include "recomp/host/window_state.h"
#include "recomp/ui_geometry.h"

#define TITLE 31

static const char GOOD[] =
    "at=100,80 size=1600x900 max=0 full=0 screen=0,0,1920,1080 mode=640x350 "
    "set=auto,square/0 name=\\\\.\\DISPLAY1";

static WinRect rect(int x, int y, int w, int h)
{
    WinRect r = { x, y, w, h };
    return r;
}

static int is(WinRect r, int x, int y, int w, int h)
{
    return r.x == x && r.y == y && r.w == w && r.h == h;
}

/* A left-hand secondary monitor at negative x, and the primary with a 40 px
 * taskbar at the bottom. */
static WindowMonitor g_mon[2];
static WindowState g_saved;
static WindowRestoreInput g_in;
static WindowRestorePlan g_plan;

static void setup(void)
{
    memset(g_mon, 0, sizeof g_mon);
    g_mon[0].bounds = g_mon[0].work = rect(-2560, -200, 2560, 1440);
    window_monitor_set_name(g_mon[0].name, "\\\\.\\DISPLAY2");
    g_mon[1].bounds = rect(0, 0, 1920, 1080);
    g_mon[1].work = rect(0, 0, 1920, 1040);
    g_mon[1].primary = 1;
    window_monitor_set_name(g_mon[1].name, "\\\\.\\DISPLAY1");
    CHECK(window_state_parse(GOOD, &g_saved));
    memset(&g_in, 0, sizeof g_in);
    g_in.saved = &g_saved;
    g_in.monitors = g_mon;
    g_in.monitor_count = 2;
    g_in.title_h = TITLE;
    g_in.default_w = 1280;
    g_in.default_h = 700;
    g_in.scale = 2;
    g_in.remember = 1;
    g_in.cli_fullscreen = -1;
    g_in.set_size = "auto,square";
}

static void on_left_monitor(int x, int y, int w, int h)
{
    g_saved.client = rect(x, y, w, h);
    g_saved.monitor = g_mon[0].bounds;
    strcpy(g_saved.monitor_name, g_mon[0].name);
}

static void decide(void) { window_restore_decide(&g_in, &g_plan); }

/* Title bar and client are inside the work area of the planned monitor. */
static int on_screen(void)
{
    WinRect w = g_in.monitors[g_plan.monitor].work, c = g_plan.client;
    return c.x >= w.x && c.y - TITLE >= w.y && c.x + c.w <= w.x + w.w &&
           c.y + c.h <= w.y + w.h;
}

static void test_text(void)
{
    WindowState s, back, zero;
    char out[WINDOW_STATE_TEXT_MAX];
    memset(&zero, 0, sizeof zero);
    CHECK(window_state_parse(GOOD, &s));
    CHECK(is(s.client, 100, 80, 1600, 900) && is(s.monitor, 0, 0, 1920, 1080));
    CHECK(!strcmp(s.monitor_name, "\\\\.\\DISPLAY1"));
    CHECK(!strcmp(s.set_size, "auto,square") && !s.set_fullscreen);
    CHECK(window_state_format(&s, out, sizeof out) && !strcmp(out, GOOD));

    /* Negative coordinates, set flags, names with spaces, '=' and UTF-8. */
    s.client = rect(-2000, -150, 1280, 700);
    s.monitor = rect(-2560, -200, 2560, 1440);
    s.maximized = s.fullscreen = s.set_fullscreen = 1;
    window_monitor_set_name(s.monitor_name, "  Dell U27 at=1,1\n\xC3\xA9 ");
    CHECK(!strcmp(s.monitor_name, "Dell U27 at=1,1???"));
    CHECK(window_state_format(&s, out, sizeof out));
    CHECK(window_state_parse(out, &back));
    CHECK(is(back.client, -2000, -150, 1280, 700) && back.maximized &&
          back.fullscreen && back.set_fullscreen &&
          !strcmp(back.monitor_name, s.monitor_name));

    /* The largest values still fit the documented buffer. */
    memset(s.monitor_name, 'x', sizeof s.monitor_name - 1);
    s.client = s.monitor = rect(-1000000, -1000000, 16384, 16384);
    CHECK(window_state_format(&s, out, sizeof out));
    CHECK(!window_state_format(&s, out, 20));

    /* Words from a newer version are skipped; the name may be empty. */
    CHECK(window_state_parse("future=1 at=1,2 size=640x350 max=0 full=0 "
                             "screen=0,0,800,600 mode=640x350 set=2,4:3/0 name=",
                             &s));

    /* Every truncation before the name is rejected as a whole. */
    size_t need = (size_t)(strstr(GOOD, "name=") - GOOD) + 5;
    for (size_t n = 0; n < need; n++) {
        memcpy(out, GOOD, n);
        out[n] = '\0';
        CHECKF(!window_state_parse(out, &s) && !memcmp(&s, &zero, sizeof s),
               "cut at %d", (int)n);
    }
    static const char *const bad[][2] = {
        { "at=100,80", "at=100" }, { "at=100,80", "at=100,80,5" },
        { "at=100,80", "at=,80" }, { "at=100,80", "at=nan,80" },
        { "at=100,80", "at=99999999999999999999,80" },
        { "at=100,80", "at=2000000,80" }, { "at=100,80", "at=1,2 at=1,2" },
        { "at=100,80", "at=100,80 junk" },
        { "size=1600x900", "size=0x900" }, { "size=1600x900", "size=-5x900" },
        { "size=1600x900", "size=1600x20000" },
        { "size=1600x900", "size=1600,900" },
        { "max=0", "max=2" }, { "full=0", "full=yes" },
        { "screen=0,0,1920,1080", "screen=0,0,0,1080" },
        { "mode=640x350", "mode=0x350" }, { "set=auto,square/0", "set=auto,square" },
        { "set=auto,square/0", "set=/0" }, { "set=auto,square/0", "set=muchtoolongforasetting,x/0" },
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        const char *at = strstr(GOOD, bad[i][0]);
        CHECK(at != NULL);
        snprintf(out, sizeof out, "%.*s%s%s", (int)(at - GOOD), GOOD, bad[i][1],
                 at + strlen(bad[i][0]));
        CHECKF(!window_state_parse(out, &s) && !memcmp(&s, &zero, sizeof s),
               "accepted %s", bad[i][1]);
    }
    CHECK(!window_state_parse(NULL, &s));
    char big[2000];
    memset(big, 'a', sizeof big - 1);
    big[sizeof big - 1] = '\0';
    CHECK(!window_state_parse(big, &s));
}

static void test_restore(void)
{
    setup();
    decide();
    CHECK(g_plan.placed && g_plan.sized && g_plan.monitor == 1);
    CHECK(is(g_plan.client, 100, 80, 1600, 900));
    CHECK(!g_plan.fullscreen && !g_plan.maximized);

    /* First launch: today's size and position. */
    g_in.saved = NULL;
    decide();
    CHECK(!g_plan.placed && !g_plan.fullscreen && !g_plan.maximized);
    g_in.set_fullscreen = 1;
    decide();
    CHECK(!g_plan.placed && g_plan.fullscreen);

    /* Negative coordinates on the left monitor. */
    setup();
    on_left_monitor(-2400, -100, 1280, 700);
    decide();
    CHECK(g_plan.monitor == 0 && is(g_plan.client, -2400, -100, 1280, 700));

    /* Across both monitors, fully visible: stays.  Partly hidden: moves. */
    on_left_monitor(-900, 100, 1280, 700);
    decide();
    CHECK(is(g_plan.client, -900, 100, 1280, 700));
    on_left_monitor(-900, 500, 1280, 700);      /* behind the taskbar */
    decide();
    CHECK(g_plan.monitor == 0 && is(g_plan.client, -1280, 500, 1280, 700));

    /* No monitor list: open normally, but still honor fullscreen. */
    g_in.monitor_count = 0;
    g_saved.fullscreen = 1;
    decide();
    CHECK(!g_plan.placed && g_plan.fullscreen);
}

static void test_monitor_changes(void)
{
    /* Removed: onto the remaining monitor. */
    setup();
    on_left_monitor(-2400, -100, 1280, 700);
    g_in.monitors = &g_mon[1];
    g_in.monitor_count = 1;
    decide();
    CHECK(g_plan.monitor == 0 && on_screen());
    CHECK(is(g_plan.client, 0, TITLE, 1280, 700));

    /* Removed with two others left: the primary, not just the first. */
    setup();
    g_saved.client = rect(5000, 5000, 1280, 700);
    g_saved.monitor = rect(4000, 4000, 1920, 1080);
    strcpy(g_saved.monitor_name, "gone");
    decide();
    CHECK(g_plan.monitor == 1 && on_screen());

    /* Smaller resolution: moves in, and shrinks only when it has to. */
    setup();
    g_mon[1].bounds = rect(0, 0, 1366, 768);
    g_mon[1].work = rect(0, 0, 1366, 728);
    g_saved.client = rect(600, 300, 1280, 600);
    decide();
    CHECK(g_plan.monitor == 1 && is(g_plan.client, 86, 128, 1280, 600));
    g_saved.client = rect(100, 80, 1600, 900);
    decide();
    CHECK(is(g_plan.client, 0, TITLE, 1366, 728 - TITLE) && on_screen());

    /* The taskbar moved to the top left. */
    setup();
    g_mon[1].work = rect(60, 40, 1860, 1040);
    g_saved.client = rect(0, 31, 1280, 700);
    decide();
    CHECK(is(g_plan.client, 60, 40 + TITLE, 1280, 700) && on_screen());

    /* The same monitor, rearranged from left to right: move with it. */
    setup();
    on_left_monitor(-2400, -100, 1280, 700);
    g_mon[0].bounds = g_mon[0].work = rect(1920, 0, 2560, 1440);
    decide();
    CHECK(g_plan.monitor == 0 && is(g_plan.client, 2080, 100, 1280, 700));

    /* Twins share a name: bounds decide, else where the window was. */
    setup();
    strcpy(g_mon[0].name, "DELL");
    strcpy(g_mon[1].name, "DELL");
    on_left_monitor(-2400, -100, 1280, 700);
    decide();
    CHECK(g_plan.monitor == 0 && is(g_plan.client, -2400, -100, 1280, 700));
    g_mon[0].bounds = g_mon[0].work = rect(-1920, 0, 1920, 1080);
    decide();
    CHECK(g_plan.monitor == 0 && on_screen());

    /* The other backend names monitors differently: same bounds, same place. */
    setup();
    on_left_monitor(-2400, -100, 1280, 700);
    strcpy(g_saved.monitor_name, "Generic PnP Monitor");
    decide();
    CHECK(g_plan.monitor == 0 && is(g_plan.client, -2400, -100, 1280, 700));

    /* A snapped window ends exactly at the edges and must not creep. */
    setup();
    g_saved.client = rect(0, TITLE, 960, 1040 - TITLE);
    decide();
    CHECK(is(g_plan.client, 0, TITLE, 960, 1040 - TITLE));

    /* Whatever was saved, the window ends up reachable. */
    static const int xs[] = { -1000000, -3000, -1, 0, 1919, 5000, 1000000 };
    static const int sizes[] = { WINDOW_CLIENT_MIN, 700, 3000, WINDOW_CLIENT_MAX };
    for (int i = 0; i < 7; i++)
        for (int j = 0; j < 7; j++)
            for (int k = 0; k < 4; k++) {
                setup();
                g_in.monitors = &g_mon[1];
                g_in.monitor_count = 1;
                g_saved.client = rect(xs[i], xs[j], sizes[k], sizes[3 - k]);
                decide();
                CHECKF(g_plan.placed && on_screen(), "at %d,%d size %d",
                       xs[i], xs[j], sizes[k]);
            }
}

static void test_overrides(void)
{
    /* --scale: that size, even if too large, at the remembered place. */
    setup();
    g_saved.maximized = 1;
    g_in.cli_size = 1;
    decide();
    CHECK(g_plan.placed && !g_plan.sized && !g_plan.maximized);
    CHECK(is(g_plan.client, 100, 80, 1280, 700));
    g_in.default_w = 2560;
    g_in.default_h = 1400;
    decide();
    CHECK(is(g_plan.client, 0, TITLE, 2560, 1400));

    /* --windowed and --fullscreen beat the saved state, the setting and safe
     * mode. */
    for (int bits = 0; bits < 16; bits++) {
        setup();
        g_saved.fullscreen = bits & 1;
        g_saved.set_fullscreen = g_in.set_fullscreen = (bits >> 1) & 1;
        g_in.safe_mode = (bits >> 2) & 1;
        g_in.cli_fullscreen = bits >> 3;
        decide();
        CHECKF(g_plan.fullscreen == bits >> 3, "fullscreen case %d", bits);
    }
    setup();
    g_saved.maximized = 1;
    g_in.cli_fullscreen = 0;
    decide();
    CHECK(g_plan.maximized && g_plan.sized);

    /* Safe mode ignores the saved state and the fullscreen setting. */
    setup();
    g_saved.fullscreen = g_saved.maximized = 1;
    g_saved.set_fullscreen = g_in.set_fullscreen = 1;
    g_in.safe_mode = 1;
    decide();
    CHECK(!g_plan.placed && !g_plan.fullscreen && !g_plan.maximized);

    /* Disabled and headless: as if nothing was saved. */
    for (int k = 0; k < 2; k++) {
        setup();
        g_saved.fullscreen = g_saved.maximized = 1;
        if (k) g_in.headless = 1;
        else g_in.remember = 0;
        decide();
        CHECK(!g_plan.placed && !g_plan.fullscreen && !g_plan.maximized);
    }
    CHECK(window_state_enabled(1, 0, 0));
    CHECK(!window_state_enabled(0, 0, 0) && !window_state_enabled(1, 1, 0) &&
          !window_state_enabled(1, 0, 1));

    /* A setting edited since the save wins; an untouched one does not. */
    setup();
    g_saved.fullscreen = 1;
    decide();
    CHECK(g_plan.fullscreen);
    g_saved.fullscreen = 0;
    g_in.set_fullscreen = 1;
    decide();
    CHECK(g_plan.fullscreen && g_plan.sized);
    g_in.set_size = "1,square";
    g_in.default_w = 640;
    g_in.default_h = 350;
    decide();
    CHECK(!g_plan.sized && is(g_plan.client, 100, 80, 640, 350));
    /* So does the aspect: the size and maximized go, the place stays. */
    setup();
    g_saved.maximized = 1;
    g_in.set_size = "auto,4:3";
    g_in.default_h = 960;
    decide();
    CHECK(!g_plan.sized && !g_plan.maximized);
    CHECK(is(g_plan.client, 100, 80, 1280, 960));
    strcpy(g_saved.set_size, "auto,4:3");
    decide();
    CHECK(g_plan.sized && g_plan.maximized && g_plan.client.w == 1600);
}

static WindowTracker g_track;

static int g_settling;

static void observe(WinRect c, int mon, int minimized, int maximized, int full)
{
    WindowObservation o;
    memset(&o, 0, sizeof o);
    o.client = c;
    o.monitor = g_mon[mon].bounds;
    o.monitor_name = g_mon[mon].name;
    o.minimized = minimized;
    o.maximized = maximized;
    o.fullscreen = full;
    o.settling = g_settling;
    o.native_w = 640;
    o.native_h = 350;
    window_tracker_observe(&g_track, &o);
}

/* Close, save, load and decide again. */
static void relaunch(void)
{
    char text[WINDOW_STATE_TEXT_MAX];
    WindowState s;
    CHECK(window_tracker_state(&g_track, "auto,square", 0, &s));
    CHECK(window_state_format(&s, text, sizeof text));
    CHECK(window_state_parse(text, &g_saved));
    decide();
}

static void test_tracking(void)
{
    WindowState s;
    WinRect parked = rect(-32000, -32000, 0, 0);

    /* First launch, moved, closed. */
    setup();
    g_in.saved = NULL;
    decide();
    window_tracker_init(&g_track, &g_plan);
    CHECK(!window_tracker_state(&g_track, "auto,square", 0, &s));
    observe(rect(200, 100, 1280, 700), 1, 0, 0, 0);
    g_in.saved = &g_saved;
    relaunch();
    CHECK(is(g_plan.client, 200, 100, 1280, 700) && !g_plan.fullscreen);

    /* Closed while minimized: the rectangle and monitor before that. */
    observe(rect(-2000, 0, 1600, 900), 0, 0, 0, 0);
    observe(parked, 1, 1, 0, 0);
    relaunch();
    CHECK(g_plan.monitor == 0 && is(g_plan.client, -2000, 0, 1600, 900));

    /* Maximized, then minimized and closed. */
    observe(rect(-2560, -169, 2560, 1409), 0, 0, 1, 0);
    observe(parked, 0, 1, 0, 0);
    relaunch();
    CHECK(g_plan.maximized && is(g_plan.client, -2000, 0, 1600, 900));

    /* X11: one look between the new size and the maximized state. */
    observe(rect(-2000, 0, 1600, 900), 0, 0, 0, 0);
    observe(rect(-2560, -169, 2560, 1409), 0, 0, 0, 0);
    observe(rect(-2560, -169, 2560, 1409), 0, 0, 1, 0);
    relaunch();
    CHECK(g_plan.maximized && is(g_plan.client, -2000, 0, 1600, 900));

    /* Closed in fullscreen, also when minimized from it. */
    observe(rect(-2000, 0, 1600, 900), 0, 0, 0, 0);
    observe(g_mon[0].bounds, 0, 0, 0, 1);
    observe(parked, 0, 1, 0, 1);
    relaunch();
    CHECK(g_plan.fullscreen && !g_plan.maximized && g_plan.monitor == 0);
    CHECK(is(g_plan.client, -2000, 0, 1600, 900));

    /* Fullscreen was moved to the other monitor: reopen there. */
    observe(g_mon[1].bounds, 1, 0, 0, 1);
    relaunch();
    CHECK(g_plan.fullscreen && g_plan.monitor == 1 && on_screen());
    CHECK(g_plan.client.w == 1600 && g_plan.client.h == 900);

    /* A window that is only ever seen fullscreen keeps its normal rectangle,
     * launch after launch. */
    for (int k = 0; k < 3; k++) {
        WinRect b = g_plan.client;
        window_tracker_init(&g_track, &g_plan);
        observe(g_mon[1].bounds, 1, 0, 0, 1);
        relaunch();
        CHECK(g_plan.fullscreen && is(g_plan.client, b.x, b.y, b.w, b.h));
    }

    /* A collapsed client area is not a size. */
    observe(rect(100, 100, 1280, 700), 1, 0, 0, 0);
    observe(rect(100, 100, 1280, 0), 1, 0, 0, 0);
    relaunch();
    CHECK(is(g_plan.client, 100, 100, 1280, 700));
}

/* The default size may be a little too tall for the screen once the title bar is
 * added.  It must not shrink from launch to launch. */
static void test_default_size(void)
{
    static const struct { int sw, sh, w, h; const char *scale; } k[] = {
        { 1366, 768, 1280, 700, "auto,square" },
        { 1920, 1080, 1920, 1050, "3,square" },
    };
    for (int i = 0; i < 2; i++) {
        WindowState s;
        char text[WINDOW_STATE_TEXT_MAX];
        setup();
        g_mon[1].bounds = rect(0, 0, k[i].sw, k[i].sh);
        g_mon[1].work = rect(0, 0, k[i].sw, k[i].sh - 40);
        g_in.monitors = &g_mon[1];
        g_in.monitor_count = 1;
        g_in.default_w = k[i].w;
        g_in.default_h = k[i].h;
        g_in.set_size = k[i].scale;
        g_in.saved = NULL;
        decide();
        CHECK(!g_plan.placed);
        g_plan.client = rect(0, 57, k[i].w, k[i].h);
        for (int launch = 2; launch <= 3; launch++) {
            window_tracker_init(&g_track, &g_plan);
            observe(g_plan.client, 1, 0, 0, 0);
            CHECK(window_tracker_state(&g_track, k[i].scale, 0, &s));
            CHECK(window_state_format(&s, text, sizeof text));
            CHECK(window_state_parse(text, &g_saved));
            g_in.saved = &g_saved;
            decide();
            CHECKF(is(g_plan.client, 0, TITLE, k[i].w, k[i].h),
                   "scale %s launch %d: %dx%d", k[i].scale, launch,
                   g_plan.client.w, g_plan.client.h);
        }
        /* A size the player chose still shrinks to fit. */
        g_saved.client.h++;
        decide();
        CHECK(on_screen());
    }
}

/* Start a session with the given options, as a backend does: one look before
 * the window goes fullscreen, then the planned state. */
static void session(int cli_size, int cli_full)
{
    int mon;
    g_in.cli_size = cli_size;
    g_in.cli_fullscreen = cli_full;
    if (cli_size) { g_in.default_w = 1920; g_in.default_h = 1050; }
    decide();
    window_tracker_init(&g_track, &g_plan);
    if (!g_plan.placed) g_plan.client = rect(26, 57, g_in.default_w, g_in.default_h);
    mon = g_plan.placed ? g_plan.monitor : 1;
    g_settling = 1;
    observe(g_plan.client, mon, 0, 0, 0);
    if (g_plan.maximized) observe(g_mon[mon].work, mon, 0, 1, 0);
    if (g_plan.fullscreen) observe(g_mon[mon].bounds, mon, 0, 0, 1);
    g_settling = 0;
    if (g_plan.fullscreen) observe(g_mon[mon].bounds, mon, 0, 0, 1);
    else if (!g_plan.maximized) observe(g_plan.client, mon, 0, 0, 0);
}

static int closed(WindowState *s)
{
    memset(s, 0, sizeof *s);
    return window_tracker_state(&g_track, "auto,square", 0, s);
}

/* --scale, --fullscreen and --windowed are not remembered, only what the player
 * does in such a session. */
static void test_one_off(void)
{
    WindowState s;

    /* Nothing changed: the file is left alone, saved state or not. */
    static const struct { int scale, full; } opt[] = {
        { 0, 1 }, { 0, 0 }, { 1, -1 }, { 1, 1 }, { 1, 0 },
    };
    for (int i = 0; i < 5; i++)
        for (int k = 0; k < 8; k++) {
            setup();
            g_saved.fullscreen = k & 1;
            g_saved.maximized = (k >> 1) & 1;
            if (k & 4) g_in.saved = NULL;
            session(opt[i].scale, opt[i].full);
            CHECKF(!closed(&s), "options %d saved %d untouched", i, k);
            observe(rect(-32000, -32000, 0, 0), 1, 1, 0, g_plan.fullscreen);
            CHECKF(!closed(&s), "options %d saved %d minimized", i, k);
        }

    /* --fullscreen, then moved to a window: that is the player's choice, and
     * the size and place are the remembered ones. */
    setup();
    session(0, 1);
    observe(g_plan.client, 1, 0, 0, 0);
    CHECK(closed(&s) && !s.fullscreen && is(s.client, 100, 80, 1600, 900));
    /* Back to fullscreen by hand counts as well. */
    observe(g_mon[1].bounds, 1, 0, 0, 1);
    CHECK(closed(&s) && s.fullscreen);

    /* --windowed over a remembered fullscreen: moving the window must not
     * forget the fullscreen, toggling it must. */
    setup();
    g_saved.fullscreen = 1;
    session(0, 0);
    observe(rect(120, 90, 1600, 900), 1, 0, 0, 0);
    CHECK(closed(&s) && s.fullscreen && is(s.client, 120, 90, 1600, 900));
    observe(g_mon[1].bounds, 1, 0, 0, 1);
    observe(rect(120, 90, 1600, 900), 1, 0, 0, 0);
    CHECK(closed(&s) && !s.fullscreen);

    /* --scale: moved, but the remembered size stays; resized, but the
     * remembered place stays. */
    setup();
    session(1, -1);
    CHECK(g_plan.client.w == 1920);
    observe(rect(-2000, 0, 1920, 1050), 0, 0, 0, 0);
    CHECK(closed(&s) && is(s.client, -2000, 0, 1600, 900));
    CHECK(!strcmp(s.monitor_name, "\\\\.\\DISPLAY2"));
    setup();
    session(1, -1);
    observe(rect(g_plan.client.x, g_plan.client.y, 1000, 600), 1, 0, 0, 0);
    CHECK(closed(&s) && is(s.client, 100, 80, 1000, 600));

    /* --scale and toggling fullscreen does not save the forced size. */
    setup();
    session(1, -1);
    observe(g_mon[1].bounds, 1, 0, 0, 1);
    CHECK(closed(&s) && s.fullscreen && is(s.client, 100, 80, 1600, 900));

    /* --scale over a remembered maximized window. */
    setup();
    g_saved.maximized = 1;
    session(1, -1);
    observe(rect(10, 40, 1920, 1050), 1, 0, 0, 0);
    CHECK(closed(&s) && s.maximized && s.client.w == 1600);
    observe(g_mon[1].work, 1, 0, 1, 0);
    observe(rect(10, 40, 1920, 1050), 1, 0, 0, 0);
    CHECK(closed(&s) && !s.maximized);

    /* Nothing remembered yet, --scale, moved: the next plain start uses the
     * default size at the new place. */
    setup();
    g_in.saved = NULL;
    session(1, -1);
    observe(rect(200, 100, 1920, 1050), 1, 0, 0, 0);
    CHECK(closed(&s) && s.client.w == 0 && s.client.h == 0);
    setup();
    g_saved = s;
    char text[WINDOW_STATE_TEXT_MAX];
    CHECK(window_state_format(&s, text, sizeof text) &&
          window_state_parse(text, &g_saved));
    decide();
    CHECK(!g_plan.sized && is(g_plan.client, 200, 100, 1280, 700));

    /* Resizes by the host are not the player's. */
    setup();
    session(1, -1);
    g_settling = 1;
    observe(rect(100, 80, 1440, 696), 1, 0, 0, 0);
    g_settling = 0;
    observe(rect(100, 80, 1440, 696), 1, 0, 0, 0);
    CHECK(!closed(&s));
    observe(g_mon[1].bounds, 1, 0, 0, 1);
    window_tracker_set_size(&g_track, 960, 600, 0);
    CHECK(closed(&s) && s.client.w == 1600);
    /* A new scale or aspect setting is, but its size also follows from the
     * one-off option: the next start works it out again. */
    window_tracker_set_size(&g_track, 640, 480, 1);
    CHECK(closed(&s) && s.client.w == 0 && s.client.h == 0);
    observe(rect(100, 80, 640, 480), 1, 0, 0, 0);
    CHECK(closed(&s) && s.client.w == 0);
    observe(rect(100, 80, 900, 500), 1, 0, 0, 0);
    CHECK(closed(&s) && is(s.client, 100, 80, 900, 500));
    /* Without one-off options the size itself is kept, also when it was set
     * while fullscreen or maximized. */
    setup();
    session(0, -1);
    observe(g_mon[1].bounds, 1, 0, 0, 1);
    window_tracker_set_size(&g_track, 1280, 960, 1);
    CHECK(closed(&s) && s.client.w == 1280 && s.client.h == 960);
    observe(g_mon[1].work, 1, 0, 1, 0);
    CHECK(closed(&s) && s.maximized && s.client.h == 960);

    /* A scale setting edited before a one-off session still wins later. */
    setup();
    g_in.set_size = "3,square";
    session(0, 1);
    observe(g_plan.client, 1, 0, 0, 0);
    CHECK(window_tracker_state(&g_track, "3,square", 0, &s) && s.client.w == 0);

    /* Without options everything is saved, even if untouched. */
    setup();
    session(0, -1);
    CHECK(closed(&s) && is(s.client, 100, 80, 1600, 900));
}

/* After a reset, closing the window must not bring the old state back. */
static void test_forget(void)
{
    WindowState s;
    for (int full = 0; full < 2; full++) {
        setup();
        g_saved.fullscreen = full;
        session(0, -1);
        CHECK(closed(&s));
        window_tracker_forget(&g_track);
        CHECKF(!closed(&s), "full %d: nothing left to save", full);
        observe(full ? g_mon[1].bounds : g_plan.client, 1, 0, 0, full);
        CHECKF(!closed(&s), "full %d: still nothing", full);
    }
    /* The reset left fullscreen, and F11 brings it back. */
    setup();
    g_saved.fullscreen = 1;
    session(0, -1);
    window_tracker_forget(&g_track);
    observe(g_plan.client, 1, 0, 0, 0);
    CHECK(!closed(&s));
    observe(g_mon[1].bounds, 1, 0, 0, 1);
    CHECK(closed(&s) && s.fullscreen);
    /* Maximizing with X11's order of events chooses no size. */
    setup();
    session(0, -1);
    window_tracker_forget(&g_track);
    observe(g_plan.client, 1, 0, 0, 0);
    observe(rect(0, TITLE, 1920, 1009), 1, 0, 0, 0);
    observe(rect(0, TITLE, 1920, 1009), 1, 0, 1, 0);
    CHECK(closed(&s) && s.maximized && is(s.client, 100, 80, 0, 0));
    /* Moving it afterwards is a new choice, but only of the place. */
    setup();
    session(0, -1);
    window_tracker_forget(&g_track);
    observe(rect(100, 80, 1600, 900), 1, 0, 0, 0);
    observe(rect(200, 90, 1600, 900), 1, 0, 0, 0);
    CHECK(closed(&s) && is(s.client, 200, 90, 0, 0) && !s.fullscreen &&
          !s.maximized);
    observe(rect(200, 90, 1500, 800), 1, 0, 0, 0);
    CHECK(closed(&s) && is(s.client, 200, 90, 1500, 800));
}

static void test_mode_size(void)
{
    int w = 0, h = 0;
    setup();
    g_saved.native_w = 720;
    g_saved.native_h = 348;
    decide();
    window_tracker_init(&g_track, &g_plan);
    CHECK(!window_tracker_mode_size(&g_track, 320, 200, &w, &h));
    CHECK(window_tracker_mode_size(&g_track, 720, 348, &w, &h));
    CHECK(w == 1600 && h == 900);
    CHECK(!window_tracker_mode_size(&g_track, 720, 348, &w, &h));   /* once */

    g_in.cli_size = 1;                         /* --scale: mode default */
    decide();
    window_tracker_init(&g_track, &g_plan);
    CHECK(!window_tracker_mode_size(&g_track, 720, 348, &w, &h));

    g_in.cli_size = 0;                         /* maximized: stays so */
    g_saved.maximized = 1;
    decide();
    window_tracker_init(&g_track, &g_plan);
    observe(rect(0, 31, 1920, 1009), 1, 0, 1, 0);
    CHECK(window_tracker_mode_size(&g_track, 720, 348, &w, &h));
    CHECK(w == 1920 && h == 1009);
}

/* A restored size gives the guest the canvas a drag to that size gives. */
static void test_canvas(void)
{
    static const struct { int cw, ch, vw, vh; } t[] = {
        { 1280, 700, 640, 350 }, { 1600, 900, 800, 450 },
        { 1000, 500, 640, 350 },
    };
    for (int i = 0; i < 3; i++) {
        int vw, vh, s;
        setup();
        g_saved.client.w = t[i].cw;
        g_saved.client.h = t[i].ch;
        decide();
        ui_virtual_res_for_client(g_plan.client.w, g_plan.client.h, 2, 640, 350,
                                  &vw, &vh, &s);
        CHECKF(vw == t[i].vw && vh == t[i].vh, "canvas for %dx%d is %dx%d",
               t[i].cw, t[i].ch, vw, vh);
    }
}

/* Another scaling since the window was closed (issue #73). */
static void test_dpi(void)
{
    static const struct { int saved, now, w, h; } t[] = {
        { 96, 96, 1280, 700 }, { 96, 120, 1280, 700 }, { 96, 144, 1920, 1050 },
        { 96, 192, 2560, 1400 }, { 144, 96, 853, 467 }, { 192, 144, 960, 525 },
        { 0, 192, 1280, 700 },          /* saved by an older version */
    };
    WindowState s;
    char text[WINDOW_STATE_TEXT_MAX];
    for (int i = 0; i < (int)(sizeof t / sizeof t[0]); i++) {
        setup();
        for (int m = 0; m < 2; m++) {
            g_mon[m].bounds = g_mon[m].work = rect(m ? 0 : -4000, 0, 4000, 2400);
            g_mon[m].dpi = t[i].now;
            g_mon[m].title_h = TITLE;
        }
        g_saved.client = rect(100, 80, 1280, 700);
        g_saved.monitor = g_mon[1].bounds;
        g_saved.dpi = t[i].saved;
        CHECK(window_state_format(&g_saved, text, sizeof text));
        CHECK((strstr(text, "dpi=") != NULL) == (t[i].saved > 0));
        CHECK(window_state_parse(text, &g_saved) && g_saved.dpi == t[i].saved);
        decide();
        CHECKF(is(g_plan.client, 100, 80, t[i].w, t[i].h), "%d -> %d dpi: %dx%d",
               t[i].saved, t[i].now, g_plan.client.w, g_plan.client.h);
        CHECK(g_plan.sized && g_plan.dpi == t[i].now);
        CHECK(window_restore_monitor(&g_in) == 1);
        /* Closed again: saved with the scaling it was shown at. */
        window_tracker_init(&g_track, &g_plan);
        CHECK(g_track.state.dpi == t[i].now);
        observe(g_plan.client, 1, 0, 0, 0);
        CHECK(window_tracker_state(&g_track, "auto,square", 0, &s));
        CHECK(s.dpi == t[i].now && s.client.w == t[i].w);
        /* Moved to a monitor at 200% by the host. */
        window_tracker_set_dpi(&g_track, 2000, 1000, 192);
        CHECK(window_tracker_state(&g_track, "auto,square", 0, &s));
        CHECK(s.dpi == 192 && s.client.w == 2000 && s.client.h == 1000);
    }
    /* A 1x window does not grow at 150%, as one game pixel stays one px. */
    setup();
    g_in.scale = 1;
    g_saved.dpi = 96;
    g_mon[1].dpi = 144;
    decide();
    CHECK(g_plan.client.w == 1600 && g_plan.client.h == 900);
    /* Before a window exists, macOS and Wayland do not tell: size as saved. */
    setup();
    g_in.points = 1;
    g_saved.dpi = 192;
    decide();
    CHECK(g_plan.client.w == 1600 && g_plan.dpi == 192);
    /* With --scale the remembered size comes back with its own scaling. */
    setup();
    g_saved.dpi = 192;
    g_mon[0].dpi = g_mon[1].dpi = 96;
    session(1, -1);
    observe(rect(300, 200, 1920, 1050), 1, 0, 0, 0);
    CHECK(closed(&s) && s.client.w == 1600 && s.dpi == 192);
    /* Nothing saved: the primary monitor. */
    g_in.saved = NULL;
    CHECK(window_restore_monitor(&g_in) == 1);
    g_in.monitor_count = 0;
    CHECK(window_restore_monitor(&g_in) == -1);
    /* Damaged values are not used. */
    static const char *const bad[] = { "dpi=0", "dpi=-96", "dpi=9999", "dpi=x", "dpi=" };
    for (int i = 0; i < 5; i++) {
        snprintf(text, sizeof text, "%s %s", bad[i], GOOD);
        CHECKF(!window_state_parse(text, &s), "%s", bad[i]);
    }
}

int main(void)
{
    test_text();
    test_restore();
    test_monitor_changes();
    test_overrides();
    test_tracking();
    test_default_size();
    test_one_off();
    test_forget();
    test_mode_size();
    test_canvas();
    test_dpi();
    return ht_finish("window_state");
}
