/*
 * page_profiles_test.c - the ready-made shortcut profiles (issue #63) and their page,
 * by keyboard and mouse.
 *
 * host-test-sources: src/recomp/host/page_profiles.c src/recomp/host/page_shortcuts.c
 * host-test-sources: src/recomp/host/host_actions.c src/recomp/host/host_gamepad.c
 * host-test-sources: src/recomp/host/host_pointer.c src/recomp/host/device_volumes.c
 * host-test-sources: src/recomp/host_ui.c src/recomp/host/host_pages.c
 * host-test-sources: src/recomp/host/host_widgets.c src/recomp/host/host_text.c
 * host-test-sources: src/recomp/host/host_settings.c src/recomp/host/host_clipboard.c
 * host-test-sources: src/recomp/host/host_palette.c src/recomp/host/host_speech.c
 * host-test-sources: src/recomp/host/host_osd.c
 */
#include "host_test.h"
#include "layout_audit.h"
#include "recomp/host/page_profiles.h"
#include "recomp/host/page_shortcuts.h"
#include "settings_stubs.h"
#include "speaks.h"

#define PREFS "profiles.ini"
#define SHORTCUTS "profiles.shortcuts.ini"

static HostUi g_ui;
static char g_err[256];

static void press(void *u) { (void)u; }

/* The functions of the program that the profiles name, with their defaults. */
static const HostActionDef g_defs[] = {
    { "overlay", "Open or close the menu", "F9, Pad:Start", press, NULL, NULL, 1 },
    { "fullscreen", "Toggle fullscreen", "F11, Alt+Enter", press, NULL, NULL, 1 },
    { "screenshot", "Save a screenshot", "F12", press, NULL, NULL, 1 },
    { "reference", "Reference", "Ctrl+F2", press, NULL, NULL, 0 },
    { "pause", "Pause or resume", "Pause, Pad:RB", press, NULL, NULL, 0 },
    { "speed_down", "Slower", "Ctrl+F6, Pad:LT", press, NULL, NULL, 0 },
    { "speed_up", "Faster", "Ctrl+F7, Pad:RT", press, NULL, NULL, 0 },
    { "turbo", "Turbo while held", "F10", press, NULL, NULL, 0 },
    { "quick_save_1", "Quick-save to slot 1", "Ctrl+1", press, NULL, NULL, 0 },
    { "quick_save_2", "Quick-save to slot 2", "Ctrl+2", press, NULL, NULL, 0 },
    { "quick_save_3", "Quick-save to slot 3", "Ctrl+3", press, NULL, NULL, 0 },
    { "quick_load_1", "Quick-load slot 1", "Ctrl+Shift+1", press, NULL, NULL, 0 },
    { "quick_load_2", "Quick-load slot 2", "Ctrl+Shift+2", press, NULL, NULL, 0 },
    { "quick_load_3", "Quick-load slot 3", "Ctrl+Shift+3", press, NULL, NULL, 0 },
    { "undo", "Undo a land edit", "Ctrl+Backspace", press, NULL, NULL, 0 },
    { "redo", "Redo a land edit", "Ctrl+Shift+Backspace", press, NULL, NULL, 0 },
    { "click", "Left mouse button", "Pad:A", press, NULL, NULL, 0 },
    { "right_click", "Right mouse button", "Pad:X", press, NULL, NULL, 0 },
    { "cancel", "Cancel in the game", "Pad:B", press, NULL, NULL, 0 },
    { "edit_window", "Edit window", "Pad:Y", press, NULL, NULL, 0 },
    { "speech", "Read menus aloud", "Ctrl+F10", press, NULL, NULL, 0 },
    { "speech_read", "Read this page again", "Ctrl+Shift+F10", press, NULL, NULL, 0 },
    { "hold_click", "Hold left", "", press, NULL, NULL, 0 },
    { "hold_right_click", "Hold right", "", press, NULL, NULL, 0 },
};
enum { DEFS = sizeof g_defs / sizeof g_defs[0] };

static void setup(void)
{
    HostUiHost host;
    remove(PREFS);
    remove(SHORTCUTS);
    FILE *f = fopen(PREFS, "wb");
    if (f) { fputs("volume = 70\n", f); fclose(f); }
    memset(&host, 0, sizeof host);
    host.prefs_path = PREFS;
    host_ui_init(&g_ui, &host);
    host_ui_set_client_size(&g_ui, 640, 350);
    host_actions_init(NULL);
    for (int i = 0; i < DEFS; i++)
        CHECKF(host_action_register(&g_defs[i], g_err, sizeof g_err) == i, "%s", g_err);
    CHECK(host_profiles_load(SHORTCUTS, g_err, sizeof g_err) == 0);
    CHECK(host_shortcuts_page_register(host_ui_pages(&g_ui), NULL) == 0);
    CHECK(profiles_page_register(&g_ui) == 0);
}

static const char *file_text(const char *path)
{
    static char buf[8192];
    FILE *f = fopen(path, "rb");
    size_t n = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
    buf[n] = '\0';
    if (f) fclose(f);
    return buf;
}

static void key(HostUiKey k) { host_ui_key_event(&g_ui, k); }
static int is_open(const char *id) { return host_pages_is_open(host_ui_pages(&g_ui), id); }
static void click(HwRect r)
{
    host_ui_mouse_button(&g_ui, r.x + r.w / 2, r.y + r.h / 2, 0, 1);
    host_ui_mouse_button(&g_ui, r.x + r.w / 2, r.y + r.h / 2, 0, 0);
}
static void click_button(int area)
{
    HwRect r = { 0, 0, 0, 0 };
    CHECK(profiles_page_button_rect(area, &r));
    click(r);
}
static void pick(int row)
{
    HwRect r = { 0, 0, 0, 0 };
    CHECK(profiles_page_row_rect(row, &r));
    click(r);
}
static int on(HostUiSettingId id) { return g_ui.s[id].i; }

/* Every profile can be added, loses no function, keeps the gamepad and comes back from
 * the file. */
static void test_profiles(void)
{
    char want[DEFS][120], buf[120];
    CHECK(ready_profile_count() == 4 && !ready_profile(4) && !ready_profile(-1));
    for (int i = 0; i < ready_profile_count(); i++) {
        const ReadyProfile *p = ready_profile(i);
        setup();
        CHECKF(host_profile_add(p->name, p->shortcut, p->shortcuts, g_err, sizeof g_err) == 0,
               "%s: %.200s", p->name, g_err);
        CHECK(host_profile_active() == 1 && !strcmp(host_profile_name(1), p->name));
        for (int a = 0; a < DEFS; a++) {
            HostBinding def;
            host_action_text(a, want[a], sizeof want[a]);
            snprintf(buf, sizeof buf, "%.*s", (int)strcspn(g_defs[a].def, ","),
                     g_defs[a].def);
            int had = host_binding_parse(buf, &def) == 0 && def.kind == HOST_BIND_KEY;
            CHECKF(!had || host_action_binding(a, 0).kind != HOST_BIND_NONE,
                   "%s: no key left for %s", p->name, g_defs[a].id);
            const char *pad = strstr(g_defs[a].def, "Pad:");
            CHECKF(!pad || strstr(want[a], pad), "%s: %s lost its button", p->name,
                   g_defs[a].id);
            for (int s = 0; s < HOST_ACTION_KEY_SLOTS; s++) {
                HostBinding b = host_action_binding(a, s);
                /* A letter can be a command of the game on another layout. */
                host_binding_text(b, buf, sizeof buf);
                const char *last = strrchr(buf, '+');
                last = last ? last + 1 : buf;
                CHECKF(b.kind != HOST_BIND_KEY || last[1] || last[0] < 'A',
                       "%s: %s is a letter", p->name, buf);
            }
        }
        host_actions_init(NULL);
        for (int a = 0; a < DEFS; a++) host_action_register(&g_defs[a], NULL, 0);
        CHECKF(host_profiles_load(SHORTCUTS, g_err, sizeof g_err) == 0, "%s", g_err);
        CHECK(host_profile_active() == 1);
        for (int a = 0; a < DEFS; a++)
            CHECKF(!strcmp(host_action_text(a, buf, sizeof buf), want[a]), "%s: %.80s, was %.80s",
                   g_defs[a].id, buf, want[a]);
        CHECK(host_actions_reset_all(g_err, sizeof g_err) == 0);
        for (int a = 0; a < DEFS; a++) CHECK(host_action_is_default(a));
        CHECK(host_profile_delete(1, g_err, sizeof g_err) == 0 && host_profile_count() == 1);
    }
}

static void test_page(void)
{
    setup();
    /* Under New profile, instead of a name; Esc leads back to the shortcuts. */
    host_pages_open(host_ui_pages(&g_ui), HOST_PAGE_SHORTCUTS);
    key(HOST_UI_KEY_UP);
    key(HOST_UI_KEY_ENTER);
    /* The list may shorten these; the shortcuts page has them in full below it. */
    static const char *listed[HOST_ACTIONS_MAX + 3] = { "Alt+Ent", "Ctrl+Shift+B" };
    for (int a = 0; a < host_action_count(); a++) listed[2 + a] = host_action_label(a);
    la_data = listed;
    layout_check(host_ui_pages(&g_ui), "name of a new profile");
    key(HOST_UI_KEY_TAB);           /* Create */
    key(HOST_UI_KEY_TAB);           /* Ready-made */
    layout_check(host_ui_pages(&g_ui), "name, on Ready-made");
    la_data = NULL;
    CHECK(!is_open(HOST_PAGE_PROFILES));
    key(HOST_UI_KEY_ENTER);
    CHECK(is_open(HOST_PAGE_PROFILES));
    CHECK(strstr(profiles_page_detail(), "It changes no settings") != NULL);
    SPEAKS(host_ui_pages(&g_ui), HOST_PAGE_PROFILES,
           "Ready-made profiles|Keyboard only|It changes no settings|Enter use");
    key(HOST_UI_KEY_ESCAPE);
    CHECK(!is_open(HOST_PAGE_PROFILES) && is_open(HOST_PAGE_SHORTCUTS));
    CHECK(host_profile_count() == 1);

    HwRect r = { 0, 0, 0, 0 };
    CHECK(host_shortcuts_page_slot(0, 0, &r));
    CHECK(host_shortcuts_page_button(0, &r));   /* New profile */
    click(r);
    CHECK(host_shortcuts_page_button(1, &r));   /* Ready-made */
    click(r);
    CHECK(is_open(HOST_PAGE_PROFILES));

    /* It says what it will change, and changes nothing before Use. */
    pick(3);
    CHECKF(strstr(profiles_page_detail(), "- Toggle right click: off -> on") &&
           strstr(profiles_page_detail(), "- Drag lock (ms): 0 -> 500") &&
           strstr(profiles_page_detail(), "Mouse:Middle") &&
           strstr(profiles_page_detail(), "does not change them back"),
           "%s", profiles_page_detail());
    CHECK(host_profile_count() == 1 && !on(HOST_UI_SET_DRAG_LOCK) &&
          !strcmp(file_text(PREFS), "volume = 70\n"));
    click_button(PROFILES_USE);
    CHECK(strstr(profiles_page_message(), "'Mouse only' is in use") != NULL);
    SPEAKS(host_ui_pages(&g_ui), HOST_PAGE_PROFILES, "Use this profile, button|'Mouse only' is in use");
    CHECK(on(HOST_UI_SET_DRAG_LOCK) == 500 && on(HOST_UI_SET_TOGGLE_RIGHT_CLICK) == 1 &&
          !on(HOST_UI_SET_STICKY_MODIFIERS));
    CHECKF(strstr(file_text(PREFS), "drag_lock = 500") &&
           strstr(file_text(PREFS), "volume = 70\n"), "%s", file_text(PREFS));
    CHECK(strstr(profiles_page_detail(), "500 already, and stays so") != NULL);

    /* The settings stay with another profile, and values of the player's own do too. */
    CHECK(host_profile_select(0, g_err, sizeof g_err) == 0 &&
          on(HOST_UI_SET_DRAG_LOCK) == 500);
    host_ui_step_setting(&g_ui, HOST_UI_SET_DRAG_LOCK, 3);
    click_button(PROFILES_USE);
    layout_check(host_ui_pages(&g_ui), "profiles, already there");
    CHECK(strstr(profiles_page_message(), "already had") && host_profile_active() == 1 &&
          host_profile_count() == 2 && on(HOST_UI_SET_DRAG_LOCK) == 800);

    /* The command line wins, and the page says so before and after. */
    host_ui_set_initial(&g_ui, HOST_UI_SET_STICKY_MODIFIERS, "off", HOST_UI_SRC_CLI);
    key(HOST_UI_KEY_HOME);
    key(HOST_UI_KEY_DOWN);
    CHECKF(strstr(profiles_page_detail(), "Sticky modifiers: stays off, because"), "%s",
           profiles_page_detail());
    key(HOST_UI_KEY_ENTER);
    CHECK(!on(HOST_UI_SET_STICKY_MODIFIERS) && host_profile_active() == 2);
    layout_check(host_ui_pages(&g_ui), "profiles, fixed setting");
    CHECKF(strstr(profiles_page_message(), "fixed by CLI"), "%s", profiles_page_message());

    /* No room: nothing changes at all. */
    setup();
    for (int i = 1; i < HOST_PROFILES_MAX; i++) {
        char name[8];
        snprintf(name, sizeof name, "p%d", i);
        CHECK(host_profile_create(name, g_err, sizeof g_err) == 0);
    }
    host_pages_open(host_ui_pages(&g_ui), HOST_PAGE_PROFILES);
    pick(3);
    key(HOST_UI_KEY_ENTER);
    layout_check(host_ui_pages(&g_ui), "profiles, no room");
    CHECK(strstr(profiles_page_message(), "at most") && !on(HOST_UI_SET_DRAG_LOCK));
    click_button(PROFILES_CLOSE);
    CHECK(!is_open(HOST_PAGE_PROFILES));
}

/* Every profile, with the focus on each part of the page. */
static void test_looks(void)
{
    setup();
    host_pages_open(host_ui_pages(&g_ui), HOST_PAGE_PROFILES);
    for (int row = 0; row < ready_profile_count(); row++) {
        pick(row);
        for (int k = 0; k < PROFILES_AREAS; k++) {
            layout_check(host_ui_pages(&g_ui), ready_profile(row)->name);
            key(HOST_UI_KEY_TAB);
        }
    }
}

static void test_sizes(void)
{
    static const int size[][2] = { { 320, 200 }, { 640, 350 }, { 640, 480 },
                                   { 1920, 1080 } };
    static uint8_t rgb[1920 * 1080 * 3];
    for (size_t i = 0; i < sizeof size / sizeof size[0]; i++) {
        int w = size[i][0], h = size[i][1];
        HwRect r;
        setup();
        host_ui_set_client_size(&g_ui, w, h);
        host_pages_open(host_ui_pages(&g_ui), HOST_PAGE_PROFILES);
        for (int row = 0; row < ready_profile_count(); row++) {
            pick(row);
            CHECK(host_ui_render_rgb(&g_ui, rgb, w, h) == 1);
#ifdef DUMP_PPM
            char name[64];
            snprintf(name, sizeof name, "profiles_%dx%d_%d.ppm", w, h, row);
            FILE *f = fopen(name, "wb");
            if (f) {
                fprintf(f, "P6\n%d %d\n255\n", w, h);
                fwrite(rgb, 3, (size_t)w * (size_t)h, f);
                fclose(f);
            }
#endif
        }
        for (int a = PROFILES_USE; a < PROFILES_AREAS; a++)
            CHECK(profiles_page_button_rect(a, &r) && r.x >= 0 && r.y >= 0 &&
                  r.x + r.w <= w && r.y + r.h <= h);
        for (int k = 0; k < PROFILES_AREAS; k++) key(HOST_UI_KEY_TAB);
        key(HOST_UI_KEY_END);
        CHECK(host_ui_render_rgb(&g_ui, rgb, w, h) == 1);
    }
}

int main(void)
{
    test_profiles();
    test_page();
    test_looks();
    test_sizes();
    remove(PREFS);
    remove(SHORTCUTS);
    return ht_finish("page_profiles_test");
}
