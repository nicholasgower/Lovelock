/*
 * assist_test.c - the assists themselves and their page: values, summary, another
 * planet, keyboard, mouse and drawing at several window sizes.  What they do in the
 * game is tested in runtime_selftest.c and the assists playtest.
 *
 * host-test-sources: src/recomp/host/assist.c src/recomp/host/page_assist.c
 * host-test-sources: src/recomp/host/host_osd.c src/recomp/host/host_pages.c
 * host-test-sources: src/recomp/host/host_widgets.c src/recomp/host/host_text.c
 * host-test-sources: src/recomp/host/host_clipboard.c
 * host-test-sources: src/recomp/host/host_speech.c
 */
#include "host_test.h"
#include "layout_audit.h"
#include "speaks.h"
#include "recomp/host/assist.h"
#include "recomp/host/guest_assist.h"
#include "recomp/host/host_osd.h"
#include "recomp/host/page_assist.h"

static HostPages g_pages;
static int g_refreshes, g_logs;

void guest_assist_refresh(void) { g_refreshes++; }
static void on_log(void *user, const char *line) { (void)user; (void)line; g_logs++; }

static void key(HostUiKey k) { host_pages_key(&g_pages, k, 0); }
static int is_open(void) { return host_pages_is_open(&g_pages, HOST_PAGE_ASSIST); }

static void setup(int w, int h)
{
    assist_all_off();
    assist_take_ended();
    g_refreshes = g_logs = 0;
    host_pages_init(&g_pages, NULL);
    CHECK(host_osd_init(&g_pages) == 0);
    CHECK(assist_page_init(&g_pages, on_log) == 0);
    host_pages_set_client(&g_pages, w, h);
    host_pages_open(&g_pages, HOST_PAGE_ASSIST);
    CHECK(is_open());
}

static void test_values(void)
{
    char s[128], tiny[8];
    assist_all_off();
    CHECK(!assist_active() && !assist_summary(s, sizeof s)[0]);
    assist_set(ASSIST_DISASTERS, 3);
    assist_set(ASSIST_DISASTERS, -1);
    assist_set(ASSIST_COUNT, 1);
    assist_set((AssistId)-1, 1);
    CHECK(!assist_active() && !assist_get(ASSIST_COUNT));
    assist_set(ASSIST_DISASTERS, ASSIST_DISASTERS_FEWER);
    CHECK(assist_active() && !strcmp(assist_summary(s, sizeof s), "Fewer disasters"));
    assist_set(ASSIST_DISASTERS, ASSIST_DISASTERS_OFF);
    assist_set(ASSIST_ENERGY, 1);
    CHECK(!strcmp(assist_summary(s, sizeof s), "No disasters, Free energy"));
    CHECK(!strcmp(assist_summary(tiny, sizeof tiny), "No disa"));
    for (int i = 0; i < ASSIST_COUNT; i++) {
        CHECK(assist_label((AssistId)i)[0]);
        for (int v = 0; v < assist_values((AssistId)i); v++)
            CHECK(assist_value_name((AssistId)i, v)[0]);
    }

    /* Another planet starts clean, and says so once. */
    CHECK(!assist_take_ended());
    assist_new_planet();
    CHECK(!assist_active() && assist_take_ended() && !assist_take_ended());
    assist_new_planet();
    CHECK(!assist_take_ended());
}

static void test_keys(void)
{
    setup(640, 350);
    SPEAKS(&g_pages, HOST_PAGE_ASSIST, "Assists|Random disasters, Normal|Fewer lets one in four happen");
    key(HOST_UI_KEY_LEFT);                      /* wraps to the last value */
    CHECK(assist_get(ASSIST_DISASTERS) == ASSIST_DISASTERS_OFF);
    key(HOST_UI_KEY_RIGHT);
    CHECK(!assist_active());
    key(HOST_UI_KEY_ENTER);
    CHECK(assist_get(ASSIST_DISASTERS) == ASSIST_DISASTERS_FEWER && !g_refreshes);
    key(HOST_UI_KEY_DOWN);
    key(HOST_UI_KEY_SPACE);
    CHECK(assist_get(ASSIST_ENERGY) == 1 && g_refreshes == 1);
    key(HOST_UI_KEY_SPACE);
    CHECK(!assist_get(ASSIST_ENERGY) && g_refreshes == 1);
    key(HOST_UI_KEY_RIGHT);
    key(HOST_UI_KEY_DOWN);                      /* Turn all off */
    int logs = g_logs;
    key(HOST_UI_KEY_RIGHT);
    CHECK(assist_active() && g_logs == logs);
    key(HOST_UI_KEY_ENTER);
    CHECK(!assist_active() && is_open() && g_logs == logs + 1);
    key(HOST_UI_KEY_ENTER);
    CHECK(g_logs == logs + 1);
    key(HOST_UI_KEY_DOWN);                      /* Back */
    key(HOST_UI_KEY_ENTER);
    CHECK(!is_open());
    host_pages_open(&g_pages, HOST_PAGE_ASSIST);
    key(HOST_UI_KEY_ESCAPE);
    CHECK(!is_open());
}

static void test_mouse_and_draw(void)
{
    static const int size[][2] = {
        { 640, 350 }, { 320, 200 }, { 1280, 700 }, { 1920, 1080 }, { 200, 120 },
    };
    HwSurface s = { NULL, 0, 0, 0 };
    for (int i = 0; i < 5; i++) {
        int w = size[i][0], h = size[i][1];
        HwRect r;
        setup(w, h);
        CHECK(host_pages_render(&g_pages, &s) == 1);
        for (int k = 0; !i && k < ASSIST_COUNT + 2; k++) {
            layout_check(&g_pages, "assists");
            key(HOST_UI_KEY_DOWN);
        }
        for (int row = 0; row < ASSIST_COUNT + 2; row++) {
            for (int k = 0; k < 8 && !assist_page_row(row, &r); k++)
                host_pages_mouse(&g_pages, HW_MOUSE_WHEEL, w / 2, h / 2, 0, -1);
            CHECKF(assist_page_row(row, &r), "row %d at %d", row, w);
            CHECK(r.x >= 0 && r.y >= 0 && r.x + r.w <= w && r.y + r.h <= h);
            host_pages_mouse(&g_pages, HW_MOUSE_DOWN, r.x + 9, r.y + r.h / 2, 0, 0);
            host_pages_mouse(&g_pages, HW_MOUSE_UP, r.x + 9, r.y + r.h / 2, 0, 0);
            if (row < ASSIST_COUNT) CHECK(assist_get((AssistId)row) == 1);
            else CHECK(!assist_active());
            CHECK(is_open() == (row != ASSIST_COUNT + 1));
        }
        CHECK(!assist_page_row(0, &r));         /* closed */
    }
    hw_surface_free(&s);
}

static void test_ended(void)
{
    setup(640, 350);
    host_pages_close_all(&g_pages);
    assist_page_poll(1000);
    CHECK(!host_osd_text()[0]);
    assist_set(ASSIST_ENERGY, 1);
    host_osd_show("Loaded", 1500, 1000);
    assist_new_planet();
    assist_page_poll(1100);
    CHECK(!strcmp(host_osd_text(), "Loaded"));  /* that goes first */
    host_osd_poll(2600);
    assist_page_poll(2600);
    CHECK(!strcmp(host_osd_text(), "Assists are off for this planet"));
    host_osd_poll(9000);
    assist_page_poll(9000);
    CHECK(!host_osd_text()[0]);
}

int main(void)
{
    test_values();
    test_keys();
    test_mouse_and_draw();
    test_ended();
    return ht_finish("assist");
}
