/*
 * events_test.c - the event log (issue #55): decoding the game's notices from
 * made-up guest memory, the bounded list, and the page with keys and mouse.
 *
 * host-test-sources: src/recomp/host/event_log.c src/recomp/host/guest_notice.c
 * host-test-sources: src/recomp/host/guest_state.c src/recomp/host/page_events.c
 * host-test-sources: src/recomp/host/host_pages.c src/recomp/host/host_widgets.c
 * host-test-sources: src/recomp/host/host_text.c src/recomp/host/host_clipboard.c
 * host-test-sources: src/recomp/host/host_speech.c src/recomp/host/host_osd.c
 */
#include "host_test.h"
#include "speaks.h"
#include "layout_audit.h"
#include "recomp/host/page_events.h"

/* ---- helpers ------------------------------------------------------------- */

static GuestState at(uint32_t age, uint32_t year)
{
    GuestState s;
    memset(&s, 0, sizeof s);
    s.planet_loaded = 1;
    s.timescale = GUEST_TIMESCALE_TECHNOLOGY;
    s.scenario_id = 8;
    strcpy(s.planet_name, "Terra");
    s.time_age = age;
    s.time_fraction = year;
    return s;
}

static GuestNotice notice(GuestNoticeKind kind, int id, uint32_t year, const char *text)
{
    GuestNotice n;
    memset(&n, 0, sizeof n);
    n.kind = kind;
    n.id = (uint16_t)id;
    n.repeats = kind == GUEST_NOTICE_ALERT || kind == GUEST_NOTICE_MAP;
    n.when = at(4500, year);
    snprintf(n.text, sizeof n.text, "%s", text);
    return n;
}

static int add(GuestNoticeKind kind, int id, uint32_t year, const char *text)
{
    GuestNotice n = notice(kind, id, year, text);
    return event_log_add(&n);
}

static void steps(int n)
{
    GuestState s = at(4500, 1);
    while (n--) event_log_step(&s);
}

static int count(void)
{
    int n = 0;
    for (const EventLogEntry *e = event_log_next(0); e; e = event_log_next(e->serial)) n++;
    return n;
}

static void fresh(void) { event_log_reset(); event_log_enable(1); }

/* ---- the list ------------------------------------------------------------ */

static void test_log(void)
{
    event_log_reset();
    CHECK(!event_log_enabled() && !event_log_latest() && !event_log_next(0));
    CHECK(add(GUEST_NOTICE_STORY, 0, 1, "off") == 0 && count() == 0);

    fresh();
    CHECK(add(GUEST_NOTICE_STORY, 0x6A, 1, "one") == 1);
    CHECK(add(GUEST_NOTICE_STORY, 0x6A, 2, "two") == 1);        /* never merged */
    CHECK(add(GUEST_NOTICE_ALERT, 3, 3, "hot") == 1);
    CHECK(count() == 3 && event_log_latest() == 3);
    const EventLogEntry *e = event_log_next(0);
    CHECK(e->serial == 1 && !strcmp(e->notice.text, "one"));
    e = event_log_next(1);
    CHECK(e->serial == 2 && e->notice.when.time_fraction == 2);
    CHECK(event_log_next(3) == NULL && event_log_next(UINT32_MAX) == NULL);

    /* An alert that goes on is one entry with its first and last date. */
    uint32_t rev = event_log_revision();
    for (int i = 0; i < 20; i++) {
        steps(16);
        CHECK(add(GUEST_NOTICE_ALERT, 3, 10 + (uint32_t)i, "hot") == 0);
    }
    e = event_log_find(3);
    CHECK(count() == 3 && e->count == 21 && event_log_revision() != rev);
    CHECK(e->notice.when.time_fraction == 3 && e->last.time_fraction == 29);
    /* The same number of another kind is something else. */
    CHECK(add(GUEST_NOTICE_MAP, 3, 40, "Volcano") == 1);
    /* 31 steps are still the same, 32 are not. */
    steps(31);
    CHECK(add(GUEST_NOTICE_ALERT, 3, 41, "hot") == 0);
    steps(32);
    CHECK(add(GUEST_NOTICE_ALERT, 3, 42, "hot") == 1 && event_log_latest() == 5);

    /* Dismissing does not make a lasting alert news again. */
    event_log_dismiss(5);
    CHECK(!event_log_find(5) && count() == 4);
    CHECK(add(GUEST_NOTICE_ALERT, 3, 43, "hot") == 0 && count() == 4);
    event_log_dismiss(5);
    event_log_dismiss(77);
    CHECK(count() == 4);
    event_log_dismiss_all();
    CHECK(count() == 0 && event_log_latest() == 5);
    CHECK(add(GUEST_NOTICE_STORY, 1, 44, "next") == 1 && event_log_next(0)->serial == 6);

    /* Off and on: what is there stays, and steps in between went unseen. */
    event_log_enable(0);
    CHECK(count() == 1 && add(GUEST_NOTICE_ALERT, 3, 45, "hot") == 0);
    event_log_enable(1);
    CHECK(add(GUEST_NOTICE_ALERT, 3, 46, "hot") == 1);
}

static void test_planets(void)
{
    fresh();
    add(GUEST_NOTICE_ALERT, 3, 1, "a");
    event_log_new_planet();
    CHECK(add(GUEST_NOTICE_ALERT, 3, 2, "a") == 1);     /* not merged across planets */
    CHECK(event_log_find(1)->planet != event_log_find(2)->planet);
    /* A planet change while off counts too. */
    event_log_enable(0);
    event_log_new_planet();
    event_log_enable(1);
    add(GUEST_NOTICE_STORY, 0, 3, "b");
    CHECK(event_log_find(3)->planet != event_log_find(2)->planet);

    /* The page that opens a planet comes before its date. */
    event_log_new_planet();
    GuestNotice n = notice(GUEST_NOTICE_STORY, 0xC, 0, "EVOLUTION");
    memset(&n.when, 0, sizeof n.when);
    CHECK(event_log_add(&n) == 1 && !event_log_find(4)->notice.when.planet_loaded);
    GuestState s = at(3900, 5);
    event_log_step(&s);
    CHECK(event_log_find(4)->notice.when.time_age == 3900 &&
          event_log_find(4)->last.time_fraction == 5);
    CHECK(event_log_find(3)->notice.when.time_age == 4500);
}

static void test_full(void)
{
    fresh();
    add(GUEST_NOTICE_STORY, 0, 1, "first");
    add(GUEST_NOTICE_WAR, 0x3C0, 1, "war");
    for (int i = 0; i < 3 * EVENT_LOG_MAX; i++) {
        steps(32);
        CHECK(add(GUEST_NOTICE_MAP, 5, (uint32_t)i, "Forest Fire") == 1);
        CHECK(count() <= EVENT_LOG_MAX);
    }
    CHECK(count() == EVENT_LOG_MAX);
    CHECK(event_log_find(1) && event_log_find(2) && !event_log_find(3));
    uint32_t last = 0;
    for (const EventLogEntry *e = event_log_next(0); e; e = event_log_next(last)) {
        CHECK(e->serial > last);
        last = e->serial;
    }
    CHECK(last == event_log_latest());
    /* An entry that was pushed out is not brought back by a repeat. */
    fresh();
    add(GUEST_NOTICE_ALERT, 3, 1, "hot");
    for (int i = 0; i < EVENT_LOG_MAX; i++) add(GUEST_NOTICE_ALERT, 100 + i, 1, "x");
    CHECK(count() == EVENT_LOG_MAX && !event_log_find(1));
}

/* ---- decoding ------------------------------------------------------------ */

#define MEM 0x100000u
#define DG 0x51690u
#define SS 0x9000u
#define SP 0x0100u
static uint8_t g_mem[MEM], g_copy[MEM];

static void w16(uint32_t a, unsigned v)
{
    g_mem[a] = (uint8_t)v;
    g_mem[a + 1] = (uint8_t)(v >> 8);
}
static void argw(int i, unsigned v) { w16(SS * 16u + SP + 4 + 2 * (uint32_t)i, v); }
static void str(uint32_t a, const char *s) { strcpy((char *)g_mem + a, s); }

static void guest(void)
{
    memset(g_mem, 0, sizeof g_mem);
    w16(DG + 0x0ABE, 4);                    /* technology */
    w16(DG + 0x0CF4, 8);
    w16(DG + 0x0CFC, 4500);
    w16(DG + 0x0CF8, 1990);
    w16(DG + 0xC1D6, 0x3B2D);
    w16(DG + 0xC228, 0x3B2D);
    w16(DG + 0xC78C, 0x3B2D);
}

static int decode(const char *fn, GuestNotice *n)
{
    memcpy(g_copy, g_mem, MEM);
    int r = guest_notice_decode(g_mem, MEM, fn, SS, SP, n);
    CHECK(memcmp(g_copy, g_mem, MEM) == 0);
    return r;
}

/* Far pointer at `at` to a string kept at 6000:off. */
static void point(uint32_t at_, unsigned off, const char *s)
{
    w16(at_, off);
    w16(at_ + 2, 0x6000);
    str(0x60000u + off, s);
}

static void test_decode(void)
{
    GuestNotice n;
    char date[64];
    guest();
    CHECK(!decode("fn_04CA4", &n));
    CHECK(!guest_notice_decode(NULL, MEM, "fn_022D1", SS, SP, &n));
    CHECK(!guest_notice_decode(g_mem, 0x1000, "fn_022D1", SS, SP, &n));

    /* Advisor alerts: 2 to 4 and 11 to 22. */
    for (int i = 0; i < 30; i++) {
        point(0x3B2D0u + 0xEBB1u + (uint32_t)i * 4, (unsigned)i * 32, "ALERT:  Too hot. ");
        argw(0, (unsigned)i);
        CHECKF(decode("fn_022D1", &n) == ((i >= 2 && i <= 4) || (i >= 11 && i <= 22)),
               "alert %d", i);
    }
    argw(0, 3);
    CHECK(decode("fn_022D1", &n) && n.kind == GUEST_NOTICE_ALERT && n.id == 3 && n.repeats);
    CHECK(!strcmp(n.text, "ALERT: Too hot.") && !n.detail[0]);
    guest_state_format_clock(&n.when, date, sizeof date);
    CHECKF(strstr(date, "4,500,001,990") != NULL, "date %s", date);
    w16(DG + 0xC228, 0xFFFF);           /* a bad pointer: known, without text */
    CHECK(decode("fn_022D1", &n));
    w16(DG + 0xC228, 0x3B2D);

    /* Story pages: a title and up to five body lines. */
    for (int i = 0; i < 0x40; i++)
        point(0x3B2D0u + 0xFD26u + (uint32_t)i * 4, 0x400u + (unsigned)i * 16,
              i % 6 ? "body" : "TITLE");
    argw(0, 0x32C8);
    argw(1, 0x1E);
    CHECK(decode("fn_11FA4", &n) && n.kind == GUEST_NOTICE_STORY && n.id == 0x1E);
    CHECK(!n.repeats && !strcmp(n.text, "TITLE"));
    CHECK(!strcmp(n.detail, "body body body body body"));
    argw(1, 0x1F);
    CHECK(!decode("fn_11FA4", &n));
    argw(1, 0x36);
    CHECK(!decode("fn_11FA4", &n));
    argw(1, 0x24);                      /* the last page, and its echoes */
    CHECK(decode("fn_11FA4", &n));
    w16(DG + 0x0ABE, 0);
    CHECK(!decode("fn_11FA4", &n));
    argw(1, 0x0C);
    CHECK(decode("fn_11FA4", &n) && !n.when.planet_loaded);
    w16(DG + 0x0ABE, 4);

    /* Boxes are known by the place of their text. */
    str(DG + 0x4A7, "Civilization has collapsed!");
    str(DG + 0x48C, " Your planet falls back to");
    str(DG + 0x471, " evolutionary development.");
    argw(0, 0x4A7); argw(1, 0x5169);
    argw(2, 0x48C); argw(3, 0x5169);
    argw(4, 0x471); argw(5, 0x5169);
    CHECK(decode("fn_11C88", &n) && n.id == 0x4A7 && !n.repeats);
    CHECK(!strcmp(n.text, "Civilization has collapsed! Your planet falls back to "
                          "evolutionary development."));
    argw(0, 0x6A8);
    CHECK(decode("fn_11C88", &n) && n.repeats);
    argw(0, 0x4A8);
    CHECK(!decode("fn_11C88", &n));
    str(0x70000u, "Mammals");
    str(DG + 0x6A, "   have evolved.");
    argw(1, 0); argw(2, 0x7000);
    argw(3, 0x6A); argw(4, 0x5169);
    CHECK(decode("fn_11992", &n) && !strcmp(n.text, "Mammals have evolved."));
    argw(3, 0x894);                     /* not confirmed */
    CHECK(!decode("fn_11992", &n));
    str(DG + 0x510, "Technology Advances !!");
    argw(1, 0x510); argw(2, 0x5169);
    CHECK(decode("fn_11A4F", &n) && n.id == 0x510);

    /* Map events: known types, in a free cell. */
    for (int type = 0; type < 18; type++) {
        point(0x3B2D0u + 0xFE82u + (uint32_t)(type & 15) * 4, 0x1000u + (unsigned)type * 16,
              "Meteor");
        argw(0, 100); argw(1, 41); argw(2, (unsigned)type);
        CHECKF(decode("fn_00F08", &n) == (type == 0 || (type >= 2 && type <= 6)),
               "map event %d", type);
    }
    argw(2, 2);
    CHECK(decode("fn_00F08", &n) && n.kind == GUEST_NOTICE_MAP && n.repeats &&
          !strcmp(n.text, "Meteor"));
    uint32_t cell = 0x3B2D0u + 0xB706u + 50 * 32 + 20;
    g_mem[cell] = 0x54;
    CHECK(!decode("fn_00F08", &n));
    g_mem[cell] = 0x50;                 /* over, only its type is left */
    CHECK(decode("fn_00F08", &n));
    w16(DG + 0x0ABE, 0);                /* the planet has ended */
    CHECK(!decode("fn_00F08", &n));
}

static void test_wars(void)
{
    GuestNotice n;
    int wars = -1;
    guest();
    str(DG + 0x3C0, "World War Erupts!");
    str(DG + 0x3D2, "World War Ends.");
    str(DG + 0x3E2, "Nuclear War Erupts!");
    str(DG + 0x3F6, "Nuclear War Ends.");
    uint8_t *world = g_mem + 0x3B2D0u + 0xEC6Cu, *nuclear = world - 1;
    *world = 1;                         /* on when the planet was loaded */
    CHECK(!guest_notice_war(g_mem, MEM, &wars, &n));
    CHECK(!guest_notice_war(g_mem, MEM, &wars, &n));
    *world = 0;
    *nuclear = 1;
    CHECK(guest_notice_war(g_mem, MEM, &wars, &n) && !strcmp(n.text, "World War Ends."));
    CHECK(guest_notice_war(g_mem, MEM, &wars, &n) &&
          !strcmp(n.text, "Nuclear War Erupts!") && n.kind == GUEST_NOTICE_WAR);
    CHECK(!guest_notice_war(g_mem, MEM, &wars, &n));
    *nuclear = 0;
    *world = 1;
    CHECK(guest_notice_war(g_mem, MEM, &wars, &n) && n.id == 0x3C0);
    CHECK(guest_notice_war(g_mem, MEM, &wars, &n) && n.id == 0x3F6);
    CHECK(!guest_notice_war(g_mem, MEM, &wars, &n));
}

/* ---- the page ------------------------------------------------------------ */

static HostPages g_pages;
static HwSurface g_surface;

static void key(HostUiKey k) { host_pages_key(&g_pages, k, 0); }
static void click(HwRect r)
{
    host_pages_mouse(&g_pages, HW_MOUSE_DOWN, r.x + r.w / 2, r.y + r.h / 2, 0, 0);
    host_pages_mouse(&g_pages, HW_MOUSE_UP, r.x + r.w / 2, r.y + r.h / 2, 0, 0);
}
static int is_open(void) { return host_pages_is_open(&g_pages, HOST_PAGE_EVENTS); }
static void draw(void)
{
    CHECK(host_pages_render(&g_pages, &g_surface) == 1);
    /* The selected event is shown in full below the list. */
    static const char *const texts[] = { "Mammals have", "WARNING: Pl", NULL };
    la_data = texts;
    layout_check(&g_pages, "event log");
}

static void open_page(int w, int h)
{
    host_pages_init(&g_pages, NULL);
    CHECK(events_page_init(&g_pages) == 0);
    host_pages_set_client(&g_pages, w, h);
    CHECK(host_pages_open(&g_pages, HOST_PAGE_EVENTS) & HOST_UI_EVENT_OPENED);
    draw();
}

/* Serials: 1 story, 2 alert, 3 map on one planet; 4 war, 5 story on the next. */
static void sample(void)
{
    fresh();
    add(GUEST_NOTICE_STORY, 0x6A, 1, "Mammals have evolved.");
    add(GUEST_NOTICE_ALERT, 3, 2, "WARNING: Planet Overheating.");
    add(GUEST_NOTICE_MAP, 3, 3, "Volcano");
    event_log_new_planet();
    add(GUEST_NOTICE_WAR, 0x3C0, 4, "World War Erupts!");
    GuestNotice n = notice(GUEST_NOTICE_STORY, 0x1E, 5, "THE EXODUS");
    memset(n.detail, 'x', sizeof n.detail - 1);
    for (int i = 7; i < 470; i += 8) n.detail[i] = ' ';
    event_log_add(&n);
}

static void test_page_keys(int w, int h)
{
    HwRect r;
    sample();
    open_page(w, h);
    CHECK(events_page_selected() == 5);
    static const uint32_t down[] = { 4, 3, 2, 1, 5 };
    for (int i = 0; i < 5; i++) {       /* skips the planet names */
        key(HOST_UI_KEY_DOWN);
        CHECKF(events_page_selected() == down[i], "%dx%d down %d", w, h, i);
        CHECK(events_page_row_rect(down[i], &r) == 1);
    }
    key(HOST_UI_KEY_UP);
    CHECK(events_page_selected() == 1);
    key(HOST_UI_KEY_HOME);
    CHECK(events_page_selected() == 5);
    draw();

    /* Filters. */
    static const uint32_t first[] = { 5, 2, 4, 3 };
    for (int i = 0; i < 4; i++) {
        key(HOST_UI_KEY_RIGHT);
        CHECK(events_page_filter() == i + 1);
        CHECKF(events_page_selected() == first[i], "%dx%d filter %d", w, h, i + 1);
        draw();
    }
    key(HOST_UI_KEY_RIGHT);
    CHECK(events_page_filter() == 0);
    key(HOST_UI_KEY_LEFT);
    CHECK(events_page_filter() == GUEST_NOTICE_MAP + 1);
    key(HOST_UI_KEY_DELETE);            /* the only one of its kind */
    CHECK(!event_log_find(3) && events_page_selected() == 0);
    draw();
    key(HOST_UI_KEY_DOWN);
    key(HOST_UI_KEY_DELETE);
    CHECK(count() == 4);
    key(HOST_UI_KEY_RIGHT);
    CHECK(events_page_selected() == 5);

    /* Long text gets the keyboard with Tab; the area goes when it fits. */
    key(HOST_UI_KEY_TAB);
    key(HOST_UI_KEY_DOWN);
    CHECK(events_page_selected() == 5);
    key(HOST_UI_KEY_BACKTAB);
    key(HOST_UI_KEY_DOWN);
    CHECK(events_page_selected() == 4);
    key(HOST_UI_KEY_TAB);               /* Dismiss */
    key(HOST_UI_KEY_ENTER);
    CHECK(!event_log_find(4) && events_page_selected() == 2);
    key(HOST_UI_KEY_TAB);
    key(HOST_UI_KEY_TAB);               /* order */
    key(HOST_UI_KEY_SPACE);
    key(HOST_UI_KEY_HOME);
    CHECK(events_page_selected() == 1);
    key(HOST_UI_KEY_ESCAPE);
    CHECK(!is_open());
}

static void test_page_mouse(int w, int h)
{
    HwRect r;
    sample();
    open_page(w, h);
    key(HOST_UI_KEY_END);
    CHECK(events_page_row_rect(1, &r));
    click(r);
    CHECK(events_page_selected() == 1);
    for (int f = GUEST_NOTICE_KINDS; f >= 0; f--) {
        CHECK(events_page_filter_rect(f, &r));
        click(r);
        CHECK(events_page_filter() == f);
    }
    HwRect list;
    CHECK(events_page_row_rect(events_page_selected(), &list));
    host_pages_mouse(&g_pages, HW_MOUSE_WHEEL, list.x + 4, list.y + 4, 0, -50);
    CHECK(events_page_row_rect(1, &r));
    click(r);
    CHECK(events_page_selected() == 1);
    CHECK(events_page_button_rect(EVENTS_DISMISS, &r));
    CHECK(r.x >= 0 && r.x + r.w <= w && r.y + r.h <= h);
    click(r);
    CHECK(!event_log_find(1) && count() == 4);
    CHECK(events_page_button_rect(EVENTS_ORDER, &r));
    click(r);
    key(HOST_UI_KEY_HOME);
    CHECK(events_page_selected() == 2);
    CHECK(events_page_button_rect(EVENTS_DISMISS_ALL, &r));
    click(r);
    CHECK(count() == 0 && events_page_selected() == 0);
    draw();
    click(r);
    CHECK(events_page_button_rect(EVENTS_CLOSE, &r));
    CHECK(r.x + r.w <= w);
    click(r);
    CHECK(!is_open());
}

/* The first column of an entry's text, drawn with the planet `age` million years old. */
static int first_digit(uint32_t age, uint32_t px[HW_FONT_W * 8])
{
    HwRect r;
    int n = 0;
    fresh();
    GuestNotice e = notice(GUEST_NOTICE_STORY, 0x6A, 750007, "Mammals have evolved.");
    e.when.time_age = age;
    event_log_add(&e);
    draw();
    events_page_poll();
    draw();
    CHECK(events_page_row_rect(event_log_latest(), &r) && r.h >= 8);
    for (int y = r.y + r.h / 2 - 4; y < r.y + r.h / 2 + 4; y++)
        for (int x = r.x + 2; x < r.x + 2 + HW_FONT_W; x++)
            px[n++] = g_surface.px[y * g_surface.w + x];
    return n;
}

/* The longest date, "10,004,750,007.0", keeps its first digit. */
static void test_page_long_date(int w, int h)
{
    uint32_t one[HW_FONT_W * 8], two[HW_FONT_W * 8];
    fresh();
    open_page(w, h);
    int n = first_digit(10004, one);
    CHECK(first_digit(20004, two) == n);
    CHECKF(memcmp(one, two, sizeof one) != 0, "%dx%d first digit is cut off", w, h);
    host_pages_close(&g_pages, HOST_PAGE_EVENTS);
}

/* The game goes on while the page is open. */
static void test_page_live(void)
{
    HwRect before, after;
    sample();
    open_page(640, 350);
    draw();
    events_page_poll();
    draw();
    host_pages_update(&g_pages, &g_surface);
    unsigned long frame = g_pages.frame;
    events_page_poll();
    host_pages_update(&g_pages, &g_surface);
    CHECK(g_pages.frame == frame);
    for (int i = 0; i < 40; i++) add(GUEST_NOTICE_STORY, 0x6A, 50, "Someone has evolved.");
    events_page_poll();
    host_pages_update(&g_pages, &g_surface);
    CHECK(g_pages.frame != frame && events_page_selected() == 5);
    key(HOST_UI_KEY_DOWN);
    CHECK(events_page_selected() == 4 && events_page_row_rect(4, &before));
    /* New rows go in above without moving what is being read. */
    add(GUEST_NOTICE_STORY, 0x6A, 51, "Someone has evolved.");
    CHECK(events_page_row_rect(4, &after) && before.y == after.y);
    /* The selected entry is pushed out. */
    for (int i = 0; i < 2 * EVENT_LOG_MAX; i++) add(GUEST_NOTICE_WAR, 0x3C0, 60, "War");
    draw();
    CHECK(!event_log_find(4) && event_log_find(events_page_selected()));
    host_pages_close(&g_pages, HOST_PAGE_EVENTS);
}

static void test_speech(void)
{
    sample();
    open_page(640, 350);
    SPEAKS(&g_pages, HOST_PAGE_EVENTS, "Event log|All, tab|THE EXODUS||Esc");
}

int main(void)
{
    test_log();
    test_planets();
    test_full();
    test_decode();
    test_wars();
    static const int size[][2] = { { 640, 350 }, { 320, 200 }, { 1280, 700 }, { 1920, 1080 } };
    for (int i = 0; i < 4; i++) {
        test_page_keys(size[i][0], size[i][1]);
        test_page_mouse(size[i][0], size[i][1]);
        test_page_long_date(size[i][0], size[i][1]);
    }
    test_page_live();
    test_speech();
    hw_surface_free(&g_surface);
    return ht_finish("events_test");
}
