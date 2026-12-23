/*
 * guide_test.c - the guide: saved progress, reading the game's windows, the
 * panel's input and layout, the Guide page, and what ticks off each step.
 *
 * host-test-sources: src/recomp/host/guide_seen.c src/recomp/host/guide_panel.c
 * host-test-sources: src/recomp/host/guide_checklist.c src/recomp/host/page_guide.c
 * host-test-sources: src/recomp/host/guide_cards.c src/recomp/host/guide_goals.c
 * host-test-sources: src/recomp/host/guest_history.c
 * host-test-sources: src/recomp/host/guest_windows.c src/recomp/host/guest_state.c
 * host-test-sources: src/recomp/host/host_pages.c src/recomp/host/host_widgets.c
 * host-test-sources: src/recomp/host/host_text.c src/recomp/host/host_clipboard.c
 * host-test-sources: src/recomp/host/host_speech.c src/recomp/host/host_osd.c
 */
#include "host_test.h"
#include "speaks.h"
#include "layout_audit.h"
#include "recomp/host/guest_windows.h"
#include "recomp/host/guide_cards.h"
#include "recomp/host/guide_checklist.h"
#include "recomp/host/guide_goals.h"
#include "recomp/host/guide_seen.h"
#include "recomp/host/host_text.h"

#include "recomp_symbols.h"

#define MEM 0x100000u

static HostPages g_pages;
static HwSurface g_s;
static uint8_t *g_mem;

static void w16(uint32_t at, unsigned v)
{
    g_mem[at] = (uint8_t)v;
    g_mem[at + 1] = (uint8_t)(v >> 8);
}

/* ---- saved progress ------------------------------------------------------ */

static void test_seen(void)
{
    guide_seen_load("a,step.b,,bad id,x\"y,a,later.one");
    CHECK(!strcmp(guide_seen_text(), "a,step.b,later.one"));
    CHECK(!guide_seen_take_change());
    CHECK(guide_seen_has("step.b") && !guide_seen_has("step") && !guide_seen_has("b"));
    guide_seen_set("step.b", 1);
    CHECK(!guide_seen_take_change());
    guide_seen_set("step.b", 0);
    CHECK(!strcmp(guide_seen_text(), "a,later.one"));
    CHECK(guide_seen_take_change() && !guide_seen_take_change());
    guide_seen_set("later.one", 0);
    CHECK(!strcmp(guide_seen_text(), "a"));
    guide_seen_set("a", 0);
    CHECK(!guide_seen_text()[0]);
    guide_seen_load(NULL);
    CHECK(!guide_seen_text()[0]);
    /* Full: the rest is left out, whole ids only. */
    for (int i = 0; i < 400; i++) {
        char id[16];
        snprintf(id, sizeof id, "id%04d", i);
        guide_seen_set(id, 1);
    }
    size_t n = strlen(guide_seen_text());
    CHECK(n < GUIDE_SEEN_TEXT && n % 7 == 6);
    guide_seen_load("");
}

/* ---- the game's windows --------------------------------------------------- */

#define FRAME_AT 0x60000u

static void stack(int a, int b)
{
    uint32_t at = SIMEARTH_SYM_UI_WINDOW_STACK_LINEAR;
    if (a >= 0) { w16(at, (unsigned)a); at += 2; }
    if (b >= 0) { w16(at, (unsigned)b); at += 2; }
    w16(at, 0x8000);
    w16(at + 2, GUEST_WIN_GLOBE);               /* stale */
}

static void frame_flags(int window, unsigned flags)
{
    uint32_t rec = SIMEARTH_SYM_UI_WINDOW_TABLE_LINEAR + 0x1Du * (uint32_t)window;
    w16(rec, 0);
    w16(rec + 2, FRAME_AT >> 4);
    w16(FRAME_AT, 1);
    w16(FRAME_AT + 2, 0x10);
    w16(FRAME_AT + 0x12, flags);
}

static void test_windows(void)
{
    memset(g_mem, 0, MEM);
    CHECK(!guest_windows_open(NULL, MEM) && !guest_windows_open(g_mem, 100));
    CHECK(!guest_windows_open(g_mem, MEM));     /* no terminator yet */
    CHECK(guest_windows_front(g_mem, MEM) == -1);
    w16(SIMEARTH_SYM_UI_OPEN_MENU_INDEX_LINEAR, 0xFFFF);
    stack(-1, -1);
    CHECK(!guest_windows_open(g_mem, MEM) && !guest_windows_dialog(g_mem, MEM));
    stack(GUEST_WIN_REPORT, GUEST_WIN_MAP);
    CHECK(guest_windows_open(g_mem, MEM) ==
          ((1ull << GUEST_WIN_REPORT) | (1ull << GUEST_WIN_MAP)));
    CHECK(guest_windows_front(g_mem, MEM) == GUEST_WIN_REPORT);
    frame_flags(GUEST_WIN_REPORT, 0x0090);
    CHECK(!guest_windows_dialog(g_mem, MEM));
    frame_flags(GUEST_WIN_REPORT, 0x0190);
    CHECK(guest_windows_dialog(g_mem, MEM));
    frame_flags(GUEST_WIN_REPORT, 0);
    w16(SIMEARTH_SYM_UI_OPEN_MENU_INDEX_LINEAR, 2);
    CHECK(guest_windows_dialog(g_mem, MEM));
    w16(SIMEARTH_SYM_UI_OPEN_MENU_INDEX_LINEAR, 0xFFFF);
    stack(GUEST_WIN_QUESTION, GUEST_WIN_MAP);
    CHECK(guest_windows_dialog(g_mem, MEM));
}

/* ---- set-up ---------------------------------------------------------------- */

static int g_wish = -1;

static void wish(int on)
{
    g_wish = on;
    guide_checklist_show(on);
}

static int g_cards_wish = -1, g_replayed, g_goals_wish = -1;

static void goals_wish(int on)
{
    g_goals_wish = on;
    guide_goals_show(on);
}

static void cards_wish(int on)
{
    g_cards_wish = on;
    guide_cards_show(on);
}

static void replayed(void)
{
    g_replayed++;
    host_pages_close_all(&g_pages);
}

static void setup(int w, int h)
{
    guide_seen_load("");
    host_pages_init(&g_pages, NULL);
    host_pages_set_client(&g_pages, w, h);
    CHECK(guide_panel_init(&g_pages) == 0 && guide_page_init(&g_pages) == 0);
    CHECK(guide_checklist_init(wish) == 0);
    CHECK(guide_goals_init(goals_wish) == 0);
    CHECK(guide_cards_init(cards_wish, replayed) == 0);
    guide_panel_set_covered(0);
    g_wish = -1;
}

static GuideSample planet(void)
{
    GuideSample s;
    memset(&s, 0, sizeof s);
    s.state.planet_loaded = 1;
    s.state.timescale = 1;
    s.state.scenario_id = 4;
    s.state.time_age = 100;
    s.windows = 1ull << GUEST_WIN_MAP;
    return s;
}

/* ---- what ticks off a step -------------------------------------------------- */

#define DID(step) (1u << (step))

static void test_steps(void)
{
    setup(640, 350);
    GuideSample s, none;
    memset(&none, 0, sizeof none);
    guide_checklist_show(1);
    CHECK(guide_checklist_watch(&none) == 0);
    s = planet();
    /* What is already so when the planet starts is not the player's doing. */
    s.edited = 1;
    s.saves = 3;
    s.state.speed_mode = GUEST_SPEED_SLOW;
    s.windows |= 1ull << GUEST_WIN_HISTORY;
    CHECK(guide_checklist_watch(&s) == DID(GUIDE_STEP_PLANET));
    CHECK(guide_checklist_watch(&s) == 0);

    /* Lovelock's own pause is not the player's, and the speed comes back. */
    s.state.paused = 1;
    s.state.speed_mode = GUEST_SPEED_PAUSE;
    CHECK(guide_checklist_watch(&s) == 0);
    s.state.paused = 0;
    s.state.speed_mode = GUEST_SPEED_SLOW;
    CHECK(guide_checklist_watch(&s) == 0);
    s.state.speed_mode = GUEST_SPEED_FAST;
    CHECK(guide_checklist_watch(&s) == DID(GUIDE_STEP_SPEED));
    guide_seen_set(guide_checklist_id(GUIDE_STEP_SPEED), 0);
    s.state.paused = s.user_pause = 1;
    CHECK(guide_checklist_watch(&s) == DID(GUIDE_STEP_SPEED));

    s.edited = 0;                       /* saved, then edited again */
    CHECK(guide_checklist_watch(&s) == 0);
    s.edited = 1;
    CHECK(guide_checklist_watch(&s) == DID(GUIDE_STEP_LAND));

    s.windows |= 1ull << GUEST_WIN_GLOBE;       /* not a graph */
    CHECK(guide_checklist_watch(&s) == 0);
    s.saves++;
    s.windows |= 1ull << GUEST_WIN_LIFE;
    CHECK(guide_checklist_watch(&s) == (DID(GUIDE_STEP_GRAPH) | DID(GUIDE_STEP_SAVE)));

    /* Another planet: nothing is carried over from the last one. */
    guide_seen_load("step.planet");
    s = planet();
    s.state.time_age = 50;
    CHECK(guide_checklist_watch(&s) == 0);
    s.state.time_age = 5;
    s.edited = 1;
    s.saves = 9;
    s.state.speed_mode = GUEST_SPEED_MODERATE;
    s.windows |= 1ull << GUEST_WIN_REPORT;
    CHECK(guide_checklist_watch(&s) == 0);

    /* Nor from the time while the checklist was off. */
    guide_checklist_show(0);
    s.saves++;
    guide_checklist_show(1);
    CHECK(guide_checklist_watch(&s) == 0);

    /* From memory. */
    memset(g_mem, 0, MEM);
    w16(SIMEARTH_SYM_SCENARIO_SELECTOR_WORD_LINEAR, 1);
    stack(GUEST_WIN_AIR_SAMPLE, -1);
    g_mem[SIMEARTH_SYM_WORLD_DIRTY_FLAG_LINEAR] = 1;
    guide_sample_read(g_mem, MEM, &s);
    CHECK(s.state.planet_loaded && s.edited && s.windows == 1ull << GUEST_WIN_AIR_SAMPLE);
    guide_sample_read(NULL, 0, &s);
    CHECK(!s.state.planet_loaded && !s.edited && !s.windows);
}

/* ---- the panel ---------------------------------------------------------------- */

static int mouse(HwMouseType type, int x, int y)
{
    return host_pages_mouse(&g_pages, type, x, y, 0, 0);
}

static int click(HwRect r)
{
    int x = r.x + r.w / 2, y = r.y + r.h / 2;
    int down = mouse(HW_MOUSE_DOWN, x, y);
    int up = mouse(HW_MOUSE_UP, x, y);
    if (host_pages_visible(&g_pages))
        CHECK((down != HOST_UI_EVENT_IGNORED) == (up != HOST_UI_EVENT_IGNORED));
    return down != HOST_UI_EVENT_IGNORED;
}

/* Drawn pixels outside r. */
static int drawn_outside(HwRect r)
{
    int n = 0;
    if (!host_pages_render(&g_pages, &g_s)) return -1;
    for (int y = 0; y < g_s.h; y++)
        for (int x = 0; x < g_s.w; x++)
            if (g_s.px[y * g_s.w + x] >> 24 && !hw_rect_contains(&r, x, y)) n++;
    return n;
}

static void test_panel(void)
{
    static const int size[][2] = { { 320, 200 }, { 320, 150 }, { 640, 350 },
                                   { 1280, 700 }, { 1920, 1080 }, { 3840, 2160 } };
    HwRect r, b;
    for (size_t i = 0; i < sizeof size / sizeof size[0]; i++) {
        int w = size[i][0], h = size[i][1];
        setup(w, h);
        CHECK(!host_pages_visible(&g_pages) && !guide_panel_wanted());
        CHECK(mouse(HW_MOUSE_DOWN, w / 2, h / 2) == HOST_UI_EVENT_IGNORED);
        guide_checklist_show(1);
        for (int corner = 0; corner < 4; corner++) {
            CHECK(guide_panel_rect(&r));
            CHECKF(r.x >= 0 && r.y >= 0 && r.x + r.w <= w && r.y + r.h <= h,
                   "%dx%d corner %d: %d,%d %dx%d", w, h, corner, r.x, r.y, r.w, r.h);
            CHECKF(drawn_outside(r) == 0, "%dx%d corner %d draws outside", w, h, corner);
            CHECK(guide_panel_button_rect(0, &b) &&
                  hw_rect_contains(&r, b.x, b.y) &&
                  hw_rect_contains(&r, b.x + b.w - 1, b.y + b.h - 1));
            CHECK(guide_panel_button_rect(GUIDE_PANEL_BUTTONS, &b));
            click(b);
        }
        HwRect again;
        CHECK(guide_panel_rect(&again) && again.w == r.w && again.h == r.h);
        /* Never a page that pauses the game or takes its keys. */
        CHECK(!host_pages_modal_open(&g_pages));
        for (int k = HOST_UI_KEY_UP; k <= HOST_UI_KEY_X; k++)
            CHECK(host_pages_key(&g_pages, (HostUiKey)k, 0) == HOST_UI_EVENT_IGNORED);
        CHECK(host_pages_char(&g_pages, 'p') == HOST_UI_EVENT_IGNORED);
        /* Clicks outside go to the game; the pointer always does. */
        CHECK(mouse(HW_MOUSE_DOWN, w / 2, h - 1) == HOST_UI_EVENT_IGNORED ||
              hw_rect_contains(&again, w / 2, h - 1));
        CHECK(mouse(HW_MOUSE_MOVE, again.x + 3, again.y + 3) == HOST_UI_EVENT_IGNORED);
        CHECK(drawn_outside(again) >= 0);
        /* One on the panel does not reach what is below it. */
        HwRect title = { again.x + 1, again.y + 1, 4, 4 };
        CHECK(click(title) && g_wish == -1);
        CHECK(guide_panel_button_rect(0, &b) && click(b));
        CHECK(g_wish == 0 && !guide_checklist_shown());
        /* The game pressed while the panel was away; the release is its own. */
        guide_checklist_show(1);
        CHECK(mouse(HW_MOUSE_UP, w / 2, h / 2) == HOST_UI_EVENT_IGNORED);
        CHECK(guide_panel_button_rect(0, &b));
        mouse(HW_MOUSE_DOWN, b.x + 2, b.y + 2);     /* closes; no release seen */
        guide_checklist_show(1);
        CHECK(mouse(HW_MOUSE_UP, w / 2, h / 2) == HOST_UI_EVENT_IGNORED);
        guide_checklist_show(0);
        CHECK(!host_pages_visible(&g_pages) && !guide_panel_rect(&r));
        CHECK(mouse(HW_MOUSE_DOWN, b.x + 2, b.y + 2) == HOST_UI_EVENT_IGNORED);
    }

    setup(640, 350);
    guide_checklist_show(1);
    layout_check(&g_pages, "guide panel");
    guide_seen_load("step.planet,step.speed,step.land,step.graph,step.save");
    guide_panel_refresh();
    layout_check(&g_pages, "guide panel, all done");
    guide_seen_load("");
    guide_panel_set_covered(1);         /* the game shows a dialog */
    CHECK(!host_pages_visible(&g_pages) && guide_panel_wanted());
    CHECK(mouse(HW_MOUSE_DOWN, 500, 100) == HOST_UI_EVENT_IGNORED);
    guide_panel_refresh();
    CHECK(!host_pages_visible(&g_pages));
    guide_panel_set_covered(0);
    CHECK(host_pages_visible(&g_pages));
}

/* ---- the Guide page ------------------------------------------------------------- */

static int row_of(const char *label)
{
    for (int i = 0; i < guide_page_rows(); i++)
        if (!strcmp(guide_page_label(i), label)) return i;
    CHECKF(0, "no row %s", label);
    return 0;
}

static void key(HostUiKey k) { host_pages_key(&g_pages, k, 0); }

/* Down to a row.  A title is never reached, so stop after one round. */
static void go_to(int row)
{
    for (int i = guide_page_rows(); i > 0 && guide_page_selected() != row; i--)
        key(HOST_UI_KEY_DOWN);
    CHECKF(guide_page_selected() == row, "row %d cannot be chosen", row);
}

static void test_page(void)
{
    HwRect r;
    setup(640, 350);
    host_pages_open(&g_pages, HOST_PAGE_GUIDE);
    CHECK(guide_page_selected() == 1);          /* not the title */
    key(HOST_UI_KEY_UP);
    CHECK(guide_page_selected() == guide_page_rows() - 1);
    key(HOST_UI_KEY_HOME);
    CHECK(guide_page_selected() == 1);
    int step = row_of(host_text("checklist.planet", "Start a planet"));
    go_to(step);
    key(HOST_UI_KEY_ENTER);                     /* a step only explains itself */
    CHECK(g_wish == -1);
    int show = row_of(host_text("checklist.page.show", "Show the checklist over the game"));
    go_to(show);
    key(HOST_UI_KEY_ENTER);
    CHECK(g_wish == 1 && guide_checklist_shown());
    CHECK(row_of(host_text("checklist.page.hide", "Hide the checklist")) == show);
    key(HOST_UI_KEY_SPACE);
    CHECK(g_wish == 0 && !guide_checklist_shown());
    guide_seen_load("step.planet,other.thing");
    int again = row_of(host_text("checklist.page.restart", "Start the checklist again"));
    CHECK(guide_page_row_rect(again, &r) && click(r));
    CHECK(!strcmp(guide_seen_text(), "other.thing") && g_wish == 1);
    int title = row_of(host_text("goals.title", "Goals: Random World"));
    CHECK(guide_page_row_rect(title, &r) && click(r) && guide_page_selected() == again);
    key(HOST_UI_KEY_HOME);
    for (int k = 1; k < guide_page_rows(); k++) {
        layout_check(&g_pages, guide_page_label(guide_page_selected()));
        key(HOST_UI_KEY_DOWN);
    }
    key(HOST_UI_KEY_ESCAPE);
    CHECK(!host_pages_is_open(&g_pages, HOST_PAGE_GUIDE));

    static const int size[][2] = { { 320, 200 }, { 640, 350 }, { 1920, 1080 } };
    for (int i = 0; i < 3; i++) {
        setup(size[i][0], size[i][1]);
        host_pages_open(&g_pages, HOST_PAGE_GUIDE);
        int titles = 0;
        for (int k = 1; k < guide_page_rows(); k++) {
            if (guide_page_selected() != k) {
                titles++;
                continue;
            }
            CHECKF(guide_page_row_rect(k, &r) &&
                   host_pages_render(&g_pages, &g_s),
                   "%dx%d row %d is not visible", size[i][0], size[i][1], k);
            key(HOST_UI_KEY_DOWN);
        }
        CHECK(titles == 2);
    }
}

/* ---- the cards -------------------------------------------------------------------- */

/* What the glue does: from guest memory to a card. */
static const char *look(int front)
{
    stack(front, GUEST_WIN_MAP);
    return guide_cards_watch(guest_windows_front(g_mem, MEM),
                             guest_windows_dialog(g_mem, MEM));
}

static void test_cards(void)
{
    static const struct { int window; const char *id; } want[] = {
        { GUEST_WIN_EDIT, "card.edit" }, { GUEST_WIN_MODELS, "card.models" },
        { GUEST_WIN_AIR_SAMPLE, "card.graphs" },
        { GUEST_WIN_TECHNOLOGY, "card.technology" },
        { GUEST_WIN_HISTORY, "card.history" }, { GUEST_WIN_REPORT, "card.report" },
        { GUEST_WIN_GLOBE, "card.globe" },
    };
    int n = (int)(sizeof want / sizeof want[0]);
    HwRect r, b;
    memset(g_mem, 0, MEM);
    w16(SIMEARTH_SYM_UI_OPEN_MENU_INDEX_LINEAR, 0xFFFF);
    setup(640, 350);
    CHECK(guide_cards_count() == n);
    CHECK(!look(GUEST_WIN_GLOBE) && !guide_seen_text()[0]);     /* off */
    CHECK(!host_pages_visible(&g_pages));
    guide_cards_show(1);
    guide_checklist_show(1);
    for (int i = 0; i < n; i++) {
        const char *id = look(want[i].window);
        CHECKF(id && !strcmp(id, want[i].id), "window %d: %s", want[i].window,
               id ? id : "no card");
        CHECK(guide_cards_current() >= 0 && guide_seen_has(want[i].id));
        layout_check(&g_pages, want[i].id);
        CHECK(!look(want[i].window) && guide_cards_current() >= 0);     /* stays */
        if (i & 1) {
            CHECK(guide_panel_button_rect(0, &b) && click(b));  /* Got it */
            CHECK(g_wish == -1);                                /* not the checklist's */
        } else {
            CHECK(!look(-1));                                   /* window closed */
        }
        CHECK(guide_cards_current() < 0 && guide_panel_wanted());   /* the checklist again */
        /* Once only, however often the window comes back. */
        for (int k = 0; k < 3; k++) CHECK(!look(want[i].window) && !look(-1));
        CHECK(guide_cards_current() < 0);
    }
    /* All graphs of one kind share a card. */
    CHECK(!look(GUEST_WIN_BIOMES) && !look(GUEST_WIN_LIFE));
    CHECK(!look(GUEST_WIN_MAP) && guide_cards_of_window(GUEST_WIN_MAP) < 0);

    /* A menu or a dialog neither brings up a card nor ends one. */
    guide_seen_load("");
    w16(SIMEARTH_SYM_UI_OPEN_MENU_INDEX_LINEAR, 1);
    CHECK(!look(GUEST_WIN_GLOBE) && !guide_seen_text()[0]);
    w16(SIMEARTH_SYM_UI_OPEN_MENU_INDEX_LINEAR, 0xFFFF);
    CHECK(look(GUEST_WIN_GLOBE) != NULL);
    CHECK(!look(GUEST_WIN_QUESTION) && guide_cards_current() >= 0);
    CHECK(!look(GUEST_WIN_GLOBE) && guide_cards_current() >= 0);

    /* No more cards. */
    CHECK(guide_panel_button_rect(1, &b) && click(b) && g_cards_wish == 0);
    CHECK(guide_cards_current() < 0 && !look(GUEST_WIN_EDIT));
    CHECK(!guide_seen_has("card.edit"));

    /* Replay from the Guide page, also while cards are off and without a planet. */
    guide_checklist_show(0);
    host_pages_open(&g_pages, HOST_PAGE_GUIDE);
    int globe = row_of(host_text("cards.globe", "Globe"));
    go_to(globe);
    key(HOST_UI_KEY_ENTER);
    CHECK(g_replayed == 1 && !host_pages_modal_open(&g_pages));
    CHECK(guide_cards_current() == guide_cards_of_window(GUEST_WIN_GLOBE));
    CHECK(guide_panel_rect(&r) && !guide_panel_button_rect(1, &b));
    CHECK(guide_panel_button_rect(0, &b) && click(b) && !host_pages_visible(&g_pages));
    host_pages_open(&g_pages, HOST_PAGE_GUIDE);
    int again = row_of(host_text("cards.page.again", "Explain every window again"));
    go_to(again);
    key(HOST_UI_KEY_ENTER);
    CHECK(g_cards_wish == 1 && !guide_seen_has("card.globe"));
    host_pages_close_all(&g_pages);
    CHECK(look(GUEST_WIN_GLOBE) != NULL);

    /* Every card fits, whole, in the pictures of all display modes, in windows
     * and full screens. */
    static const int size[][2] = { { 320, 200 }, { 640, 350 }, { 640, 480 }, { 720, 348 },
                                   { 1280, 700 }, { 1920, 1080 }, { 3840, 2160 } };
    for (size_t k = 0; k < sizeof size / sizeof size[0]; k++) {
        setup(size[k][0], size[k][1]);
        guide_cards_show(1);
        for (int i = 0; i < n; i++) {
            CHECK(look(want[i].window) != NULL);
            CHECK(guide_panel_rect(&r) && drawn_outside(r) == 0);
            CHECKF(guide_panel_whole(), "%s is cut off at %dx%d", want[i].id,
                   size[k][0], size[k][1]);
        }
    }
}

static void test_speech(void)
{
    setup(640, 350);
    host_pages_open(&g_pages, HOST_PAGE_GUIDE);
    SPEAKS(&g_pages, HOST_PAGE_GUIDE, "Guide|Start a planet|New Planet|Enter");
}

/* ---- the goals -------------------------------------------------------------------- */

static void w32(uint32_t at, uint32_t v)
{
    w16(at, v & 0xFFFF);
    w16(at + 2, v >> 16);
}

/* One look at a planet in guest memory, as the glue does it. */
static unsigned goals(int timescale, uint32_t age, uint32_t biomass, uint32_t population)
{
    GoalSample s;
    w16(SIMEARTH_SYM_SCENARIO_SELECTOR_WORD_LINEAR, (unsigned)timescale);
    w32(SIMEARTH_SYM_SCENARIO_TIME_AGE_LINEAR, age);
    w32(SIMEARTH_SYM_BIOMASS_COUNTER_LINEAR, biomass);
    w32(SIMEARTH_SYM_POPULATION_COUNTER_LINEAR, population);
    guide_goals_read(g_mem, MEM, &s);
    CHECK(!s.state.planet_loaded == !timescale);
    CHECK(!timescale || (s.biomass == (int32_t)biomass &&
                         s.population == (int32_t)population));
    return guide_goals_watch(&s);
}

#define GOT(goal) (1u << (goal))
#define ALL_GOALS "goal.random.life,goal.random.evolution,goal.random.civilization"

static void test_goals(void)
{
    HwRect b, r, r2;
    memset(g_mem, 0, MEM);
    w16(SIMEARTH_SYM_SCENARIO_ID_WORD_LINEAR, GUIDE_GOAL_SCENARIO);
    setup(640, 350);
    CHECK(!goals(1, 700, 5000, 0) && !guide_seen_text()[0] && !guide_panel_wanted());  /* off */
    guide_goals_show(1);
    CHECK(!goals(0, 0, 9, 9) && guide_panel_wanted());          /* no planet: what to do */
    CHECK(!guide_panel_button_rect(1, &b));                     /* and no hint yet */
    layout_check(&g_pages, "goals, no planet");
    CHECK(!goals(1, 0, 0, 0) && !goals(1, 600, 0, 0));
    CHECK(guide_panel_button_rect(1, &b) && guide_panel_rect(&r) && click(b));
    CHECK(guide_panel_rect(&r2) && r2.h > r.h && guide_panel_whole());      /* the hint */
    CHECK(guide_panel_button_rect(1, &b) && click(b));
    CHECK(guide_panel_rect(&r2) && r2.h == r.h);
    CHECK(!goals(1, 1552, GUIDE_GOAL_BIOMASS - 1, 0));
    CHECK(goals(1, 1560, GUIDE_GOAL_BIOMASS, 0) == GOT(GUIDE_GOAL_LIFE));
    CHECK(!goals(1, 1570, 8, 0) && guide_goals_done(GUIDE_GOAL_LIFE));
    CHECK(goals(2, 3652, 8230, 0) == GOT(GUIDE_GOAL_EVOLUTION));
    CHECK(!goals(2, 4000, 9000, 50));                           /* people but no time scale */
    CHECK(!goals(3, 4374, 9000, GUIDE_GOAL_POPULATION - 1));
    CHECK(!goals(2, 4374, 9028, 0));                            /* it collapsed */
    CHECK(guide_goals_done(GUIDE_GOAL_EVOLUTION) && !guide_goals_done(GUIDE_GOAL_CIVILIZATION));

    /* Another kind of planet has no goals and changes nothing. */
    w16(SIMEARTH_SYM_SCENARIO_ID_WORD_LINEAR, 8);
    CHECK(!goals(4, 4500, 9000, 5000) && !guide_panel_wanted());
    CHECK(!goals(1, 4500, 0, 0) && guide_goals_done(GUIDE_GOAL_EVOLUTION));
    /* A saved planet goes on where it was; a new one starts the goals again. */
    w16(SIMEARTH_SYM_SCENARIO_ID_WORD_LINEAR, GUIDE_GOAL_SCENARIO);
    CHECK(!goals(2, 4300, 9000, 0) && guide_goals_done(GUIDE_GOAL_EVOLUTION));
    CHECK(guide_panel_wanted());
    CHECK(!goals(1, 0, 0, 0) && !guide_seen_text()[0]);
    /* A save further on: everything it has reached at once, in order. */
    CHECK(goals(4, 5700, 9000, 300) == (GOT(GUIDE_GOAL_LIFE) | GOT(GUIDE_GOAL_EVOLUTION) |
                                        GOT(GUIDE_GOAL_CIVILIZATION)));
    CHECK(!strcmp(guide_seen_text(), ALL_GOALS));

    /* The end: it stays until it is closed, also on a new planet. */
    CHECK(guide_panel_wanted() && !guide_panel_button_rect(1, &b));
    layout_check(&g_pages, "goals, the end");
    CHECK(!goals(1, 0, 0, 0) && !strcmp(guide_seen_text(), ALL_GOALS));
    CHECK(guide_panel_button_rect(0, &b) && click(b));
    CHECK(g_goals_wish == 0 && !guide_goals_shown() && !guide_panel_wanted());

    /* Again from the Guide page. */
    host_pages_open(&g_pages, HOST_PAGE_GUIDE);
    int again = row_of(host_text("goals.page.restart", "Start the goals again"));
    go_to(again);
    SPEAKS(&g_pages, HOST_PAGE_GUIDE, "Guide|Start the goals again");
    key(HOST_UI_KEY_ENTER);
    CHECK(g_goals_wish == 1 && guide_goals_shown() && !guide_seen_text()[0]);
    host_pages_close_all(&g_pages);

    /* Whole with the longest hint in every picture size. */
    static const int size[][2] = { { 320, 200 }, { 640, 350 }, { 720, 348 }, { 1920, 1080 } };
    static const struct { int scale; uint32_t age, bio; } at[GUIDE_GOALS] = {
        { 1, 0, 0 }, { 1, 1000, 5000 }, { 2, 3700, 9000 } };
    for (int k = 0; k < 4; k++) {
        setup(size[k][0], size[k][1]);
        host_speech_add_hud(GUIDE_PANEL_PAGE);
        guide_goals_show(1);
        for (int i = 0; i < GUIDE_GOALS; i++) {
            goals(at[i].scale, at[i].age, at[i].bio, 0);
            CHECK(guide_panel_button_rect(1, &b) && click(b));
            CHECKF(guide_panel_whole() && guide_panel_rect(&r) && drawn_outside(r) == 0,
                   "goal %d at %dx%d", i, size[k][0], size[k][1]);
            if (k == 1) layout_check(&g_pages, "goals, hint");
            static const char *const said[GUIDE_GOALS] = {
                "Goals: Random World|BioMass: 0 / 1000|Just let time run",
                "Goals: Random World|Geologic time scale|Simple life",
                "Goals: Random World|Population: 0 / 10|builds cities" };
            speaks_text(&g_pages, GUIDE_PANEL_PAGE, said[i], "goal", __FILE__, __LINE__);
        }
    }
}

int main(void)
{
    g_mem = (uint8_t *)calloc(1, MEM);
    if (!g_mem) return 1;
    test_seen();
    test_windows();
    test_steps();
    test_panel();
    test_page();
    test_cards();
    test_speech();
    test_goals();
    hw_surface_free(&g_s);
    free(g_mem);
    return ht_finish("guide_test");
}
