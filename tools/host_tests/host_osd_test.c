/*
 * host_osd_test.c - brief status text: timing, drawing and input.
 *
 * host-test-sources: src/recomp/host/host_text.c
 * host-test-sources: src/recomp/host/host_osd.c
 * host-test-sources: src/recomp/host/host_pages.c
 * host-test-sources: src/recomp/host/host_widgets.c
 */
#include "host_test.h"
#include "layout_audit.h"
#include "recomp/host/host_osd.h"

static HostPages g_p;
static HwSurface g_s;

/* Drawn pixels, and whether all lie in the top middle. */
static int drawn(int *middle)
{
    int n = 0;
    *middle = 1;
    if (!host_pages_render(&g_p, &g_s)) return 0;
    for (int y = 0; y < g_s.h; y++)
        for (int x = 0; x < g_s.w; x++)
            if (g_s.px[y * g_s.w + x] >> 24) {
                n++;
                if (x < g_s.w / 5 || x > g_s.w * 4 / 5 || y > g_s.h / 4)
                    *middle = 0;
            }
    return n;
}

int main(void)
{
    int middle;
    host_osd_show("too early", 0, 0);
    CHECK(!host_osd_text()[0]);
    host_pages_init(&g_p, NULL);
    CHECK(host_osd_init(&g_p) == 0 && !host_pages_visible(&g_p));

    static const int size[][2] = { { 320, 200 }, { 640, 350 }, { 1280, 700 },
                                   { 2560, 1440 } };
    for (int i = 0; i < 4; i++) {
        host_pages_set_client(&g_p, size[i][0], size[i][1]);
        host_osd_show("Speed: Fast", 1000, 0xFFFFFF00ul);
        CHECKF(drawn(&middle) > 100 && middle, "%dx%d", size[i][0], size[i][1]);
    }

    host_osd_show("Could not save the screenshot: there is no space left on the "
                  "disk.  Free some and try again.", 1000, 0);
    layout_check(&g_p, "long message");

    /* Never takes input or counts as an open page that pauses the game. */
    CHECK(!host_pages_modal_open(&g_p));
    CHECK(host_pages_key(&g_p, HOST_UI_KEY_ESCAPE, 0) == HOST_UI_EVENT_IGNORED);
    CHECK(host_pages_char(&g_p, 'a') == HOST_UI_EVENT_IGNORED);
    CHECK(host_pages_mouse(&g_p, HW_MOUSE_DOWN, 2500, 40, 0, 0) ==
          HOST_UI_EVENT_IGNORED);

    /* Expiry, across a clock wrap; a new text restarts it. */
    unsigned long t = (unsigned long)-500;
    host_osd_show("one", 1000, t);
    host_osd_poll(t + 999);
    CHECK(!strcmp(host_osd_text(), "one"));
    host_osd_show("two", 1000, t + 999);
    host_osd_poll(t + 1500);
    CHECK(!strcmp(host_osd_text(), "two") && host_pages_visible(&g_p));
    host_osd_poll(t + 1999);
    CHECK(!host_osd_text()[0] && !host_pages_visible(&g_p));

    host_osd_show("stays", 0, 5);
    host_osd_poll(5000000ul);
    CHECK(!strcmp(host_osd_text(), "stays"));
    host_osd_show("", 0, 5);
    CHECK(!host_pages_visible(&g_p));
    host_osd_hide();

    /* A brief text covers a lasting one and then gives it back. */
    host_osd_show("Turbo", 0, 0);
    host_osd_show("busy", 100, 0);
    CHECK(!strcmp(host_osd_text(), "busy"));
    host_osd_poll(100);
    CHECK(!strcmp(host_osd_text(), "Turbo") && host_pages_visible(&g_p));
    host_osd_show("busy", 100, 200);
    host_osd_drop_lasting();
    CHECK(!strcmp(host_osd_text(), "busy"));
    host_osd_poll(300);
    CHECK(!host_osd_text()[0] && !host_pages_visible(&g_p));
    host_osd_show("Turbo", 0, 0);
    host_osd_drop_lasting();
    CHECK(!host_osd_text()[0] && !host_pages_visible(&g_p));

    /* A minor text waits for a message, but not for its like or a lasting text. */
    CHECK(!host_osd_busy(0));
    host_osd_show("Not saved", 1000, t);
    CHECK(host_osd_busy(t) && host_osd_busy(t + 999) && !host_osd_busy(t + 1000));
    host_osd_show_minor("event", 1000, t + 1000);
    CHECK(!strcmp(host_osd_text(), "event") && !host_osd_busy(t + 1001));
    host_osd_show("Not saved", 1000, t + 1100);
    CHECK(!strcmp(host_osd_text(), "Not saved") && host_osd_busy(t + 1101));
    host_osd_hide();
    CHECK(!host_osd_busy(t + 1101));
    host_osd_show("Turbo", 0, t);
    CHECK(!host_osd_busy(t));
    host_osd_hide();

    /* Reduced motion: brief texts stay longer and events keep their distance.  No
     * other text waits for an event.  t is close to a clock wrap. */
    CHECK(!host_osd_event_waits(t));
    host_osd_show_event("event", 1000, t);
    CHECK(!host_osd_event_waits(t + 1));
    host_osd_set_calm(1);
    host_osd_show_event("event", 1000, t);
    CHECK(host_osd_event_waits(t) && !host_osd_busy(t));
    host_osd_poll(t + HOST_OSD_CALM_MS - 1);
    CHECK(!strcmp(host_osd_text(), "event"));
    host_osd_show("Not saved", 5000, t + HOST_OSD_CALM_MS - 1);     /* at once */
    CHECK(!strcmp(host_osd_text(), "Not saved") && host_osd_busy(t + 5000));
    host_osd_poll(t + 8998);
    CHECK(!strcmp(host_osd_text(), "Not saved"));
    host_osd_poll(t + 8999);
    CHECK(!host_osd_text()[0]);
    host_osd_show_minor("Autosaved", 1000, t + 9000);
    CHECK(!strcmp(host_osd_text(), "Autosaved") && !host_osd_busy(t + 9001));
    host_osd_poll(t + 9000 + HOST_OSD_CALM_MS);
    CHECK(!host_osd_text()[0]);
    CHECK(host_osd_event_waits(t + HOST_OSD_CALM_GAP_MS - 1) &&
          !host_osd_event_waits(t + HOST_OSD_CALM_GAP_MS));
    host_osd_show("Not saved", 5000, t + HOST_OSD_CALM_GAP_MS);
    CHECK(host_osd_event_waits(t + HOST_OSD_CALM_GAP_MS + 4999));
    host_osd_hide();
    host_osd_set_calm(0);
    CHECK(!host_osd_event_waits(t + 5000));
    host_osd_show("two", 1000, t);
    host_osd_poll(t + 1000);
    CHECK(!host_osd_text()[0]);

    /* Too long: cut at a character, drawn inside the view. */
    char big[400];
    big[0] = '\0';
    for (int i = 0; i < 100; i++) strcat(big, "\xC3\xA9");
    host_osd_show(big, 0, 0);
    size_t n = strlen(host_osd_text());
    CHECK(n > 100 && n % 2 == 0);
    host_pages_set_client(&g_p, 320, 200);
    CHECK(drawn(&middle) > 100);
    hw_surface_free(&g_s);
    return ht_finish("host_osd_test");
}
