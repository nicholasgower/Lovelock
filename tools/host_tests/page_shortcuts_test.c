/*
 * page_shortcuts_test.c - the overlay page that changes host shortcuts, opened
 * from the settings overlay and driven by keyboard and mouse.
 *
 * host-test-sources: src/recomp/host/host_palette.c
 * host-test-sources: src/recomp/host/device_volumes.c
 * host-test-sources: src/recomp/host_ui.c src/recomp/host/host_pages.c
 * host-test-sources: src/recomp/host/page_shortcuts.c
 * host-test-sources: src/recomp/host/host_actions.c
 * host-test-sources: src/recomp/host/host_gamepad.c
 * host-test-sources: src/recomp/host/host_pointer.c
 * host-test-sources: src/recomp/host/host_widgets.c src/recomp/host/host_text.c
 * host-test-sources: src/recomp/host/host_settings.c src/recomp/host/host_clipboard.c
 * host-test-sources: src/recomp/host/host_speech.c src/recomp/host/host_osd.c
 */
#include "host_test.h"
#include "speaks.h"
#include "layout_audit.h"
#include "recomp/host_ui.h"
#include "settings_stubs.h"
#include "recomp/host/host_actions.h"
#include "recomp/host/page_shortcuts.h"

static HostUi g_ui;
static HostPages *g_pages;
static char g_err[256];

static void press(void *u) { (void)u; }

static const HostActionDef g_defs[] = {
    { "overlay", "Open or close settings", "F9", press, NULL, NULL, 0 },
    { "fullscreen", "Toggle fullscreen", "F11, Alt+Enter", press, NULL, NULL, 0 },
    { "screenshot", "Save a screenshot", "F12", press, NULL, NULL, 0 },
};
enum { FULL = 1, SHOT = 2 };

static const char *close_key(void *u, char *buf, size_t n)
{
    (void)u;
    return host_binding_label(host_action_binding(0, 0), buf, n);
}

static void setup(const char *notice)
{
    HostUiHost host;
    memset(&host, 0, sizeof host);
    host.close_key = close_key;
    host_ui_init(&g_ui, &host);
    g_pages = host_ui_pages(&g_ui);
    host_actions_init(NULL);
    for (int i = 0; i < 3; i++)
        CHECK(host_action_register(&g_defs[i], g_err, sizeof g_err) == i);
    CHECK(host_shortcuts_page_register(g_pages, notice) == 0);
    host_pages_set_client(g_pages, 640, 350);
}

static int is_open(void) { return host_pages_is_open(g_pages, HOST_PAGE_SHORTCUTS); }
static void ui_key(HostUiKey k) { host_ui_key_event(&g_ui, k); }

/* A physical key press, routed the way main.c does during a capture. */
static void capture(const char *text)
{
    HostBinding b;
    CHECK(host_binding_parse(text, &b) == 0);
    CHECK(host_capture()->state != HOST_CAPTURE_OFF);
    CHECK(host_actions_key(b, 1, 0) == 1);
}

static int bound(int action, const char *want)
{
    char buf[80];
    host_action_text(action, buf, sizeof buf);
    if (!strcmp(buf, want)) return 1;
    printf("action %d has '%s', expected '%s'\n", action, buf, want);
    return 0;
}

static void click(HwRect r)
{
    host_ui_mouse_button(&g_ui, r.x + r.w / 4, r.y + r.h / 2, 0, 1);
    host_ui_mouse_button(&g_ui, r.x + r.w / 4, r.y + r.h / 2, 0, 0);
}
static void click_slot(int row, int slot)
{
    HwRect r = { 0, 0, 0, 0 };
    CHECK(host_shortcuts_page_slot(row, slot, &r));
    click(r);
}
static void click_button(int i)
{
    HwRect r = { 0, 0, 0, 0 };
    CHECK(host_shortcuts_page_button(i, &r));
    click(r);
}

static void open_page(void)
{
    ui_key(HOST_UI_KEY_F9);
    CHECK(settings_goto(&g_ui, HOST_UI_SET_KEYMAP));    /* the Input tab */
    CHECK(settings_goto(&g_ui, HOST_UI_ROW_SHORTCUTS));
    ui_key(HOST_UI_KEY_ENTER);
    CHECK(is_open());
}

static void test_settings_row(void)
{
    HostUiRect r;
    HostUiHost host;
    memset(&host, 0, sizeof host);
    host_ui_init(&g_ui, &host);
    ui_key(HOST_UI_KEY_F9);
    CHECK(settings_goto(&g_ui, HOST_UI_SET_KEYMAP));
    CHECK(!host_ui_row_rect(&g_ui, HOST_UI_ROW_SHORTCUTS, &r));  /* no page */

    setup(NULL);
    ui_key(HOST_UI_KEY_F9);
    CHECK(!host_ui_row_rect(&g_ui, HOST_UI_ROW_SHORTCUTS, &r));  /* Display */
    ui_key(HOST_UI_KEY_F9);
    open_page();
    ui_key(HOST_UI_KEY_ESCAPE);
    CHECK(!is_open() && host_ui_is_open(&g_ui));     /* back to the settings */
    CHECK(host_ui_row_rect(&g_ui, HOST_UI_ROW_SHORTCUTS, &r));
    click(r);
    CHECK(is_open());
    click_button(3);
    CHECK(!is_open() && host_ui_is_open(&g_ui));
}

static void test_keyboard(void)
{
    setup(NULL);
    open_page();
    ui_key(HOST_UI_KEY_DOWN);           /* fullscreen */
    ui_key(HOST_UI_KEY_RIGHT);          /* second shortcut */
    ui_key(HOST_UI_KEY_ENTER);
    CHECK(host_capture()->action == FULL && host_capture()->slot == 1);
    capture("Ctrl+F5");
    CHECK(bound(FULL, "F11, Ctrl+F5"));

    ui_key(HOST_UI_KEY_ENTER);          /* in use: ask, then keep */
    capture("F12");
    CHECK(host_capture()->state == HOST_CAPTURE_ASK);
    capture("Esc");
    CHECK(bound(FULL, "F11, Ctrl+F5") && bound(SHOT, "F12"));
    CHECK(is_open());

    ui_key(HOST_UI_KEY_DELETE);
    CHECK(bound(FULL, "F11"));
    ui_key(HOST_UI_KEY_BACKSPACE);
    CHECK(bound(FULL, "F11, Alt+Enter"));

    /* Closing the page ends a capture. */
    ui_key(HOST_UI_KEY_ENTER);
    host_pages_close(g_pages, HOST_PAGE_SHORTCUTS);
    CHECK(host_capture()->state == HOST_CAPTURE_OFF);
}

static void test_mouse(void)
{
    setup(NULL);
    open_page();
    click_slot(SHOT + 1, 0);
    CHECK(host_capture()->state == HOST_CAPTURE_LISTEN);
    click_slot(FULL + 1, 0);            /* only Cancel works now */
    CHECK(host_capture()->action == SHOT);
    click_button(3);
    CHECK(host_capture()->state == HOST_CAPTURE_OFF && is_open());

    click_slot(SHOT + 1, 1);
    capture("F11");
    click_button(0);                    /* use anyway */
    CHECK(bound(SHOT, "F12, F11") && bound(FULL, "Alt+Enter"));
    click_button(1);
    CHECK(bound(SHOT, "F12"));
    click_slot(SHOT + 1, 0);
    capture("F6");
    click_button(2);
    CHECK(bound(SHOT, "F12"));
}

static void test_profiles(void)
{
    setup(NULL);
    open_page();
    ui_key(HOST_UI_KEY_UP);
    ui_key(HOST_UI_KEY_DELETE);         /* the default one stays */
    CHECK(host_profile_count() == 1);
    ui_key(HOST_UI_KEY_ENTER);
    for (const char *s = "Default"; *s; s++) host_ui_char_event(&g_ui, *s);
    ui_key(HOST_UI_KEY_ENTER);          /* taken: keep editing */
    CHECK(host_profile_count() == 1);
    host_ui_char_event(&g_ui, '2');
    ui_key(HOST_UI_KEY_ENTER);
    CHECK(host_profile_count() == 2 && host_profile_active() == 1);
    CHECK(!strcmp(host_profile_name(1), "Default2"));

    click_slot(SHOT + 1, 0);
    capture("F6");
    ui_key(HOST_UI_KEY_HOME);
    ui_key(HOST_UI_KEY_LEFT);
    CHECK(host_profile_active() == 0 && bound(SHOT, "F12"));
    ui_key(HOST_UI_KEY_RIGHT);
    CHECK(host_profile_active() == 1 && bound(SHOT, "F6"));

    ui_key(HOST_UI_KEY_BACKSPACE);      /* reset all asks first */
    ui_key(HOST_UI_KEY_ESCAPE);
    CHECK(is_open() && bound(SHOT, "F6"));
    ui_key(HOST_UI_KEY_BACKSPACE);
    ui_key(HOST_UI_KEY_ENTER);
    CHECK(bound(SHOT, "F12") && host_profile_active() == 1);

    ui_key(HOST_UI_KEY_DELETE);
    click_button(3);
    CHECK(host_profile_count() == 2);
    ui_key(HOST_UI_KEY_DELETE);
    ui_key(HOST_UI_KEY_ENTER);
    CHECK(host_profile_count() == 1 && host_profile_active() == 0);
}

static void test_gamepad(void)
{
    setup(NULL);
    open_page();
    ui_key(HOST_UI_KEY_DOWN);           /* fullscreen */
    ui_key(HOST_UI_KEY_LEFT);           /* the gamepad button comes last */
    ui_key(HOST_UI_KEY_ENTER);
    CHECK(host_capture()->action == FULL &&
          host_capture()->slot == HOST_ACTION_PAD_SLOT);
    capture("F5");                      /* not a button: keep listening */
    CHECK(host_capture()->state == HOST_CAPTURE_LISTEN && host_capture()->error);
    capture("Pad:B");                   /* a button like any other here */
    CHECK(bound(FULL, "F11, Alt+Enter, Pad:B"));

    click_slot(SHOT + 1, HOST_ACTION_PAD_SLOT);
    capture("Pad:B");                   /* in use: B keeps it, A moves it */
    CHECK(host_capture()->state == HOST_CAPTURE_ASK);
    capture("Pad:B");
    CHECK(host_capture()->state == HOST_CAPTURE_OFF && bound(SHOT, "F12"));
    click_slot(SHOT + 1, HOST_ACTION_PAD_SLOT);
    capture("Pad:B");
    capture("Pad:A");
    CHECK(bound(SHOT, "F12, Pad:B") && bound(FULL, "F11, Alt+Enter"));

    ui_key(HOST_UI_KEY_ENTER);          /* the way out without a keyboard */
    capture("Pad:Down");
    CHECK(host_capture()->state == HOST_CAPTURE_OFF && bound(SHOT, "F12, Pad:B"));
    ui_key(HOST_UI_KEY_DELETE);
    CHECK(bound(SHOT, "F12"));

    click_slot(SHOT + 1, 0);            /* a button is no keyboard shortcut */
    capture("Pad:X");
    CHECK(host_capture()->state == HOST_CAPTURE_LISTEN);
    capture("Pad:B");
    CHECK(host_capture()->state == HOST_CAPTURE_OFF && bound(SHOT, "F12"));
}

/* Draw every state at small, normal and scaled sizes; the controls must lie in
 * the client, and each state must look different from the one before. */
static void test_render(void)
{
    static const int size[][2] = { { 320, 200 }, { 640, 350 }, { 640, 400 },
                                   { 1920, 1080 } };
    static const char *const start[] = { "", "x.ini:3: bad version" };
    for (size_t i = 0; i < sizeof size / sizeof size[0]; i++) {
        int w = size[i][0], h = size[i][1];
        size_t bytes = (size_t)w * (size_t)h * 3;
        uint8_t *now = (uint8_t *)malloc(bytes), *was = (uint8_t *)malloc(bytes);
        CHECK(now && was);
        if (!now || !was) exit(1);
        setup(start[i & 1]);
        open_page();
        memset(was, 0x55, bytes);
        for (int step = 0; step < 7; step++) {
            HwRect r;
            if (step == 1) ui_key(HOST_UI_KEY_ENTER);
            if (step == 2) capture("Tab");
            if (step == 3) capture("Esc");
            if (step == 4) ui_key(HOST_UI_KEY_HOME);
            if (step == 5) ui_key(HOST_UI_KEY_ENTER);
            if (step == 6) ui_key(HOST_UI_KEY_ESCAPE), ui_key(HOST_UI_KEY_BACKSPACE);
            memset(now, 0x55, bytes);
            CHECK(host_ui_render_rgb(&g_ui, now, w, h));
            /* The text below the list has the whole name. */
            static const char *names[HOST_ACTIONS_MAX + 1];
            for (int a = 0; a < host_action_count(); a++) names[a] = host_action_label(a);
            la_data = names;
            if (!i) layout_check(g_pages, "shortcuts");
            CHECKF(memcmp(now, was, bytes) != 0, "%dx%d: step %d looks the same",
                   w, h, step);
            memcpy(was, now, bytes);
            for (int b = 0; b < 4; b++)
                if (host_shortcuts_page_button(b, &r))
                    CHECK(r.x >= 0 && r.y >= 0 && r.x + r.w <= w && r.y + r.h <= h);
#ifdef DUMP_PPM
            char name[64];
            snprintf(name, sizeof name, "page_%dx%d_%d.ppm", w, h, step);
            FILE *f = fopen(name, "wb");
            if (f) {
                fprintf(f, "P6\n%d %d\n255\n", w, h);
                fwrite(now, 1, bytes, f);
                fclose(f);
            }
#endif
        }
        free(now);
        free(was);
    }
}

static void test_speech(void)
{
    setup(NULL);
    open_page();
    SPEAKS(g_pages, HOST_PAGE_SHORTCUTS, "Keyboard shortcuts|Open or close settings, first key, F9|Esc");
    /* A button has the keyboard; the row stays marked but is not the focus. */
    ui_key(HOST_UI_KEY_TAB);
    SPEAKS(g_pages, HOST_PAGE_SHORTCUTS, "Keyboard shortcuts. |, button");
    CHECK(!strstr(g_spoken, "first key"));
}

int main(void)
{
    test_settings_row();
    test_keyboard();
    test_mouse();
    test_profiles();
    test_gamepad();
    test_render();
    test_speech();
    return ht_finish("page_shortcuts_test");
}
