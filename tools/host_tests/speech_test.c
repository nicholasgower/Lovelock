/*
 * speech_test.c - what is read aloud when, with a made-up page and a fake voice.
 *
 * host-test-sources: src/recomp/host/host_speech.c src/recomp/host/host_osd.c
 * host-test-sources: src/recomp/host/host_pages.c src/recomp/host/host_widgets.c
 * host-test-sources: src/recomp/host/host_text.c
 */
#include "host_test.h"
#include "recomp/host/host_osd.h"
#include "recomp/host/host_speech.h"

/* ---- a voice that writes down what it is given --------------------------- */

static char g_log[8000];
static int g_busy, g_silenced;

static void v_say(void *user, const char *text, int interrupt)
{
    size_t n = strlen(g_log);
    (void)user;
    snprintf(g_log + n, sizeof g_log - n, "%s%s|", interrupt ? "!" : "", text);
}
static int v_busy(void *user) { (void)user; return g_busy; }
static void v_silence(void *user) { (void)user; g_silenced++; }
static const SpeechOut g_voice = { v_say, v_busy, v_silence, NULL };

/* ---- a page with every widget -------------------------------------------- */

static struct {
    const char *title, *name[3], *value[3], *help, *status;
    int row, button, tab, tab_focus, dialog, off;
} pg;
static char g_buf[40];
static HwTextField g_field;
static int g_use_field;
static HostPages g_p;
static unsigned long g_now;

static void render(void *user, HwCtx *c)
{
    static const char *const tabs[] = { "Display", "Sound" };
    HwRect panel = { 10, 10, 400, 300 }, strip = { 20, 40, 380, HW_TAB_H };
    (void)user;
    hw_panel(c, panel);
    if (pg.dialog) {
        HwRect b = { 20, 100, 60, 16 };
        /* The title is drawn last, but it is on top. */
        hw_text(c, 20, 40, HW_FONT_8, "Sure?", -1, 0);
        hw_text(c, 20, 20, HW_FONT_8, "Reset", -1, 0);
        hw_button(c, b, "Cancel", HW_FOCUSED);
        return;
    }
    if (pg.title) hw_text(c, 20, 20, HW_FONT_8, pg.title, -1, 0);
    hw_tabs_draw(c, strip, tabs, 2, pg.tab, -1, pg.tab_focus ? HW_FOCUSED : 0);
    for (int i = 0; i < 3; i++) {
        HwRect r = { 20, 70 + i * 12, 380, 11 };
        hw_list_draw_row(c, r, (i == pg.row ? HW_SELECTED : 0) |
                               (pg.off && i == pg.row ? HW_DISABLED : 0));
        hw_text(c, 24, r.y + 1, HW_FONT_8, pg.name[i], -1, 0);
        hw_text(c, 300, r.y + 1, HW_FONT_8, pg.value[i], -1, 0);
    }
    if (g_use_field) {
        HwRect r = { 20, 120, 200, 14 };
        hw_field_draw(c, r, &g_field, HW_FOCUSED);
    }
    HwRect help = { 20, 140, 380, 40 }, b = { 20, 200, 80, 16 };
    hw_text_box(c, help, HW_FONT_8, pg.help, 1, 0);
    hw_button(c, b, "Close", pg.button ? HW_FOCUSED : 0);
    hw_text(c, 20, 280, HW_FONT_8, pg.status, -1, 0);
}

static int key(void *user, HostUiKey k, unsigned mods, HwView v)
{
    (void)user; (void)k; (void)mods; (void)v;
    return HOST_UI_EVENT_HANDLED;
}

static const HostPageDef g_page = { .id = "test", .render = render, .key = key };
static const HostPageDef g_bare = { .id = "bare" };
static const HostPageDef g_hud = { .id = "hud", .layer = HOST_PAGE_HUD, .render = render };

static void setup(void)
{
    memset(&pg, 0, sizeof pg);
    pg.title = "Settings";
    pg.name[0] = "Volume"; pg.value[0] = "< 80 >";
    pg.name[1] = "Mute";   pg.value[1] = "false";
    pg.name[2] = "Key";    pg.value[2] = "-";
    pg.help = "How loud  it is\nnow";
    pg.status = "Esc close";
    g_use_field = 0;
    hw_field_init(&g_field, g_buf, sizeof g_buf, 0);
    g_buf[0] = 0;
    host_pages_init(&g_p, NULL);
    CHECK(host_pages_register(&g_p, &g_page, NULL) == 0);
    CHECK(host_pages_register(&g_p, &g_bare, NULL) == 0);
    CHECK(host_pages_register(&g_p, &g_hud, NULL) == 0);
    CHECK(host_osd_init(&g_p) == 0);
    host_speech_reset();
    g_log[0] = 0;
    g_busy = g_silenced = 0;
}

static const char *poll(void)
{
    static char out[sizeof g_log];
    g_now += 100;
    host_speech_poll(&g_p, g_now);
    strcpy(out, g_log);
    g_log[0] = 0;
    return out;
}

/* One look at the pages after a key press, which changes nothing by itself. */
static const char *press(void)
{
    host_pages_key(&g_p, HOST_UI_KEY_DOWN, 0);
    return poll();
}

#define SAID(call, want) do { \
        const char *said_ = call; \
        CHECKF(!strcmp(said_, want), "said '%.110s', want '%.110s'", said_, want); \
    } while (0)

static void test_page(void)
{
    setup();
    /* Off: nothing is asked or said. */
    host_pages_open(&g_p, "test");
    host_speech_message("lost");
    SAID(press(), "");
    host_speech_set_output(&g_voice);
    SAID(poll(), "!Settings. Display, tab. Volume, 80. How loud it is. now. Esc close|");
    /* Not again, however often the page is drawn. */
    for (int i = 0; i < 100; i++) {
        host_pages_invalidate(&g_p);
        SAID(poll(), "");
    }
    SAID(press(), "");
    /* Another row, with its help; then only what changed in it. */
    pg.row = 1;
    pg.help = "Silence.";
    SAID(press(), "!Mute, false. Silence.|");
    pg.value[1] = "true";
    SAID(press(), "!true|");
    pg.off = 1;
    pg.row = 2;
    SAID(press(), "!unavailable, Key, none|");
    pg.value[2] = "[ ]";
    SAID(press(), "!not marked|");
    pg.value[2] = "[x] Both";
    SAID(press(), "!marked, Both|");
    pg.value[2] = "-";
    pg.off = 0;
    pg.row = 0;
    press();
    /* A status line, a tab, a button and back. */
    pg.status = "Saved";
    SAID(press(), "!Saved|");
    /* A counter that went on is not worth a word when the focus moves. */
    pg.status = "Year 1,000";
    SAID(press(), "!Year 1,000|");
    pg.status = "Year 1,001";
    pg.tab = 1;
    SAID(press(), "!Sound, tab|");
    pg.status = "Saved";
    press();
    pg.button = 1;
    SAID(press(), "!Close, button|");
    pg.button = 0;
    SAID(press(), "!Volume, 80|");
    pg.row = -1;
    pg.tab_focus = 1;
    SAID(press(), "!Sound, tab|");
    /* A question over the page, whose title comes last. */
    pg.dialog = 1;
    SAID(press(), "!Reset. Cancel, button. Sure?|");
    pg.dialog = 0;
    pg.row = 0;
    press();
    host_speech_read_all(&g_p);
    SAID(poll(), "!Settings. Sound, tab. Volume, 80. Silence. Saved|");
    host_pages_close(&g_p, "test");
    SAID(poll(), "!Back in the game|");
    SAID(poll(), "");
    host_speech_read_all(&g_p);
    SAID(poll(), "!The game's own picture cannot be read aloud. F9 opens the Lovelock "
                 "menu.|");
}

static void test_field(void)
{
    setup();
    pg.row = -1;
    g_use_field = 1;
    host_pages_open(&g_p, "test");
    host_speech_set_output(&g_voice);
    SAID(poll(), "!Settings. Display, tab. edit, empty. How loud it is. now. Esc close|");
    hw_field_char(&g_field, 'a');
    SAID(press(), "!a|");
    hw_field_char(&g_field, ' ');
    SAID(press(), "!space|");
    hw_field_insert(&g_field, "bc", 2);
    SAID(press(), "!bc|");
    hw_field_key(&g_field, HOST_UI_KEY_BACKSPACE, 0, NULL);
    SAID(press(), "!deleted c|");
    hw_field_init(&g_field, strcpy(g_buf, "new"), sizeof g_buf, 0);
    SAID(press(), "!new|");
    hw_field_init(&g_field, strcpy(g_buf, ""), sizeof g_buf, 0);
    SAID(press(), "!empty|");
}

static void test_by_itself(void)
{
    char s[20];
    setup();
    host_pages_open(&g_p, "test");
    host_speech_set_output(&g_voice);
    poll();
    /* A live value is read twice, then not until the player does something. */
    int said = 0;
    for (int i = 0; i < 50; i++) {
        snprintf(s, sizeof s, "%d", i);
        pg.value[0] = s;
        host_pages_invalidate(&g_p);
        said += poll()[0] != 0;
    }
    CHECKF(said == 2, "a live value was read %d times", said);
    pg.value[0] = "99";
    SAID(press(), "!99|");
    /* What comes by itself does not interrupt. */
    g_busy = 1;
    pg.status = "Done";
    host_pages_invalidate(&g_p);
    SAID(poll(), "");
    g_busy = 0;
    SAID(poll(), "Done|");
}

static void test_queue(void)
{
    setup();
    host_pages_open(&g_p, "test");
    host_speech_set_output(&g_voice);
    poll();
    /* Messages wait in order, once each; a focus goes first and they stay. */
    g_busy = 1;
    host_osd_show("Saved", 1500, g_now);
    SAID(poll(), "");
    host_speech_message("Two");
    host_speech_message("Saved");
    host_speech_message("  ");
    SAID(poll(), "");
    pg.row = 1;
    SAID(press(), "!Mute, false|");
    g_busy = 0;
    SAID(poll(), "Saved|");
    SAID(poll(), "Two|");
    SAID(poll(), "");
    /* Only so many wait, and the oldest go. */
    g_busy = 1;
    for (int i = 0; i < 9; i++) {
        char s[8];
        snprintf(s, sizeof s, "m%d", i);
        host_speech_message(s);
    }
    g_busy = 0;
    SAID(poll(), "m3|");
    /* Between two looks a newer focus replaces the older one. */
    host_pages_key(&g_p, HOST_UI_KEY_DOWN, 0);
    pg.row = 2;
    host_speech_poll(&g_p, g_now + 1);
    pg.row = 0;
    CHECK(!strstr(g_log, "Key"));
    g_log[0] = 0;
    SAID(press(), "!Volume, 80|");
    /* Off: silent at once, and what waited is gone. */
    host_speech_message("late");
    host_speech_set_output(NULL);
    CHECK(g_silenced == 1 && !host_speech_on());
    SAID(press(), "");
    host_pages_close(&g_p, "test");
    host_speech_set_output(&g_voice);
    SAID(poll(), "");
}

static void test_hud(void)
{
    setup();
    host_speech_add_hud("hud");
    host_speech_set_output(&g_voice);
    pg.title = "First planet";
    pg.row = -1;
    host_pages_open(&g_p, "hud");
    SAID(poll(), "First planet. Esc close|");
    host_pages_invalidate(&g_p);
    SAID(poll(), "");
    pg.status = "Now save it";
    host_pages_invalidate(&g_p);
    SAID(poll(), "First planet. Now save it|");
}

static void test_check(void)
{
    char why[80];
    setup();
    CHECK(!host_speech_check(&g_p, why, sizeof why));
    host_pages_open(&g_p, "bare");
    CHECK(!host_speech_check(&g_p, why, sizeof why) && !strcmp(why, "it has no title"));
    host_pages_close(&g_p, "bare");
    host_pages_open(&g_p, "test");
    CHECK(host_speech_check(&g_p, why, sizeof why) && !why[0]);
    /* Reading a page neither draws it nor counts as a change. */
    HwSurface s = { 0 };
    CHECK(host_pages_update(&g_p, &s));
    unsigned long frame = g_p.frame;
    CHECK(host_speech_check(&g_p, why, sizeof why));
    CHECK(host_pages_update(&g_p, &s) && g_p.frame == frame);
    hw_surface_free(&s);
}

/* Long texts and names are cut at a whole character. */
static void test_long(void)
{
    static char big[9000];
    setup();
    for (size_t i = 0; i + 3 < sizeof big; i += 2) memcpy(big + i, "\xC3\xA4", 3);
    pg.help = big;
    pg.name[0] = big;
    host_pages_open(&g_p, "test");
    host_speech_set_output(&g_voice);
    const char *s = poll();
    size_t n = strlen(s);
    CHECKF(n > 1000 && n < HOST_SPEECH_MAX + 8, "%d bytes", (int)n);
    for (const char *p = s; *p; ) CHECK(hw_utf8_next(&p) != 0xFFFD);
}

int main(void)
{
    test_page();
    test_field();
    test_by_itself();
    test_queue();
    test_hud();
    test_check();
    test_long();
    return ht_finish("speech_test");
}
