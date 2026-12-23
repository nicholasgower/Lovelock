/*
 * settings_tabs_test.c - F9 settings tabs: reaching everything by keyboard and
 * by mouse, and resetting to defaults around locked rows.
 *
 * host-test-sources: src/recomp/host/host_palette.c
 * host-test-sources: src/recomp/host/device_volumes.c
 * host-test-sources: src/recomp/host_ui.c src/recomp/host/host_pages.c
 * host-test-sources: src/recomp/host/host_widgets.c src/recomp/host/host_text.c
 * host-test-sources: src/recomp/host/host_settings.c src/recomp/host/host_clipboard.c
 * host-test-sources: src/recomp/host/host_speech.c src/recomp/host/host_osd.c
 */
#include "recomp/host/host_palette.h"
#include "host_test.h"
#include "speaks.h"
#include "recomp/host_ui.h"
#include "recomp/host/host_clipboard.h"
#include "settings_stubs.h"
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#define chmod _chmod
#endif

static HostUi g_ui;
static char g_log[16384];
static const char PREFS[] = "tabs.ini";

static void on_log(void *user, const char *line)
{
    size_t n = strlen(g_log);
    (void)user;
    snprintf(g_log + n, sizeof g_log - n, "%s\n", line);
}

static void put(const char *text)
{
    FILE *f = fopen(PREFS, "wb");
    if (!f) exit(2);
    fputs(text, f);
    fclose(f);
}

static const char *get(void)
{
    static char buf[8192];
    FILE *f = fopen(PREFS, "rb");
    size_t n = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
    if (f) fclose(f);
    buf[n] = '\0';
    return buf;
}

static int key(HostUiKey k) { return host_ui_key_event(&g_ui, k); }
static int logged(const char *s) { return strstr(g_log, s) != NULL; }

static int click(HostUiRect r)
{
    return host_ui_mouse_button(&g_ui, r.x + r.w / 2, r.y + r.h / 2, 0, 1);
}

static void open_ui(const char *prefs, int w, int h)
{
    HostUiHost host;
    memset(&host, 0, sizeof host);
    host.prefs_path = PREFS;
    host.log = on_log;
    put(prefs);
    g_log[0] = '\0';
    settings_stubs_reset();
    host_ui_init(&g_ui, &host);
    host_ui_set_client_size(&g_ui, w, h);
    key(HOST_UI_KEY_F9);
}

static void set(int id, const char *text, HostUiSource src)
{
    CHECK(host_ui_set_initial(&g_ui, (HostUiSettingId)id, text, src) == 0);
}

static void test_keyboard(void)
{
    open_ui("# x\n", 640, 350);
    CHECK(g_ui.tab == HOST_TAB_DISPLAY && g_ui.selected == HOST_UI_SET_SCALE);
    for (int i = 1; i <= HOST_TAB_COUNT; i++) {
        key(HOST_UI_KEY_TAB);
        CHECK(g_ui.tab == i % HOST_TAB_COUNT);
        CHECK(host_setting(g_ui.selected)->tab == (HostSettingTab)g_ui.tab);
    }
    key(HOST_UI_KEY_BACKTAB);
    CHECK(g_ui.tab == HOST_TAB_PICTURE);
    CHECK(logged("[UI] tab id=audio") && logged("[UI] tab id=picture"));

    /* Arrows alone: Up from the first row reaches the tab strip. */
    key(HOST_UI_KEY_UP);
    CHECK(g_ui.selected == HOST_UI_ROW_TABS);
    key(HOST_UI_KEY_RIGHT);
    CHECK(g_ui.tab == HOST_TAB_DISPLAY && g_ui.selected == HOST_UI_ROW_TABS);
    key(HOST_UI_KEY_LEFT);
    CHECK(g_ui.tab == HOST_TAB_PICTURE && g_ui.selected == HOST_UI_ROW_TABS);
    key(HOST_UI_KEY_DOWN);
    CHECK(g_ui.selected == HOST_UI_SET_DISPLAY_FILTER);
    key(HOST_UI_KEY_UP);
    key(HOST_UI_KEY_UP);
    CHECK(g_ui.selected == HOST_UI_ROW_CLOSE);
    key(HOST_UI_KEY_DOWN);
    CHECK(g_ui.selected == HOST_UI_ROW_TABS);
    key(HOST_UI_KEY_ENTER);
    CHECK(g_ui.selected == HOST_UI_SET_DISPLAY_FILTER);
    CHECK(strcmp(get(), "# x\n") == 0);     /* moving around saves nothing */

    /* Every setting and action can be reached. */
    for (int row = 0; row < HOST_UI_ROW_COUNT; row++)
        if (row != HOST_UI_ROW_SHORTCUTS)     /* its page is not registered here */
        CHECKF(settings_goto(&g_ui, row) == (row >= HOST_UI_SET_COUNT ||
                             !(host_setting(row)->flags & HOST_SET_HIDDEN)),
               "row %d reachable unless hidden", row);
    settings_goto(&g_ui, HOST_UI_ROW_CLOSE);
    CHECK(key(HOST_UI_KEY_ENTER) & HOST_UI_EVENT_CLOSED);
    key(HOST_UI_KEY_F9);
    CHECK(g_ui.tab == HOST_TAB_DISPLAY && g_ui.selected == HOST_UI_SET_SCALE);
}

/* The Colours row shows the game's 16 colors above those of the chosen set.  A
 * 320x200 view has no room for them. */
static void test_palette_preview(void)
{
    static uint8_t px[1280 * 700 * 3];
    static const int size[][2] = { { 640, 350 }, { 1280, 700 } };
    for (int k = 0; k < 2; k++)
        for (int set = 0; set < HOST_PALETTE_COUNT; set++) {
            int w = size[k][0], h = size[k][1], seen[2][16] = { { 0 } };
            open_ui("# x\n", w, h);
            settings_goto(&g_ui, HOST_UI_SET_PALETTE);
            for (int i = 0; i < set; i++) key(HOST_UI_KEY_RIGHT);
            CHECK(g_ui.s[HOST_UI_SET_PALETTE].i == set);
            memset(px, 7, (size_t)w * h * 3);
            CHECK(host_ui_render_rgb(&g_ui, px, w, h) == 1);
            for (int i = 0; i < w * h; i++) {
                uint32_t c = (uint32_t)px[3 * i] << 16 | px[3 * i + 1] << 8 | px[3 * i + 2];
                for (int j = 0; j < 32; j++)
                    seen[j / 16][j % 16] +=
                        c == host_palette_colors(j < 16 ? 0 : set)[j % 16];
            }
            for (int j = 0; j < 32; j++)
                CHECKF(seen[j / 16][j % 16] >= 6, "%dx%d set %d color %d: %d px", w, h,
                       set, j, seen[j / 16][j % 16]);
        }
}

/* The game is dimmed behind every tab but Picture, which changes its look. */
static void test_undimmed(void)
{
    static uint8_t px[640 * 350 * 3];
    open_ui("# x\n", 640, 350);
    for (int tab = 0; tab <= HOST_TAB_COUNT; tab++) {
        memset(px, 200, sizeof px);
        CHECK(host_ui_render_rgb(&g_ui, px, 640, 350) == 1);
        CHECKF((px[0] == 200) == (g_ui.tab == HOST_TAB_PICTURE), "tab %d dims", g_ui.tab);
        key(HOST_UI_KEY_TAB);
    }
    settings_goto(&g_ui, HOST_UI_SET_GAMMA);
    key(HOST_UI_KEY_F9);
    CHECK(!host_ui_pages(&g_ui)->undimmed);
}

static int g_closed_page;
static void page_closed(void *u) { (void)u; g_closed_page++; }

/* With a menu page registered F9 opens that, and the settings lie above it. */
static void test_menu(void)
{
    static const HostPageDef menu = { .id = "hub", .layer = HOST_PAGE_MODAL,
                                      .close = page_closed };
    HostUiRect r;
    open_ui("# x\n", 640, 350);
    HostPages *pages = host_ui_pages(&g_ui);
    CHECK(host_pages_register(pages, &menu, NULL) == 0);
    key(HOST_UI_KEY_F9);
    CHECK(!host_ui_is_open(&g_ui));
    key(HOST_UI_KEY_F9);
    CHECK(host_pages_is_top(pages, "hub"));

    host_pages_open(pages, HOST_UI_PAGE_SETTINGS);
    key(HOST_UI_KEY_ESCAPE);
    CHECK(host_pages_is_top(pages, "hub"));
    host_pages_open(pages, HOST_UI_PAGE_SETTINGS);
    g_closed_page = 0;
    key(HOST_UI_KEY_F9);
    CHECK(!host_ui_is_open(&g_ui) && g_closed_page == 1);
    key(HOST_UI_KEY_F9);
    host_pages_open(pages, HOST_UI_PAGE_SETTINGS);
    settings_goto(&g_ui, HOST_UI_ROW_CLOSE);
    key(HOST_UI_KEY_ENTER);
    CHECK(!host_ui_is_open(&g_ui));

    /* The restart question by itself: Cancel, Esc and F9 lead back. */
    static const HostUiKey no[] = { HOST_UI_KEY_ENTER, HOST_UI_KEY_ESCAPE,
                                    HOST_UI_KEY_F9 };
    key(HOST_UI_KEY_F9);
    for (int i = 0; i < 3; i++) {
        CHECK(host_ui_ask_restart(&g_ui) & HOST_UI_EVENT_OPENED);
        CHECK(host_ui_confirm_button_rect(&g_ui, HOST_UI_CONFIRM_ACCEPT, &r));
        key(no[i]);
        CHECK(host_pages_is_top(pages, "hub") && !host_ui_take_restart_request(&g_ui));
    }
    host_ui_ask_restart(&g_ui);
    host_ui_confirm_button_rect(&g_ui, HOST_UI_CONFIRM_ACCEPT, &r);
    click(r);
    CHECK(host_ui_take_restart_request(&g_ui));
    /* The second press of a double-click does not answer the question, also when
     * the clock wraps. */
    host_ui_confirm_button_rect(&g_ui, HOST_UI_CONFIRM_ACCEPT, &r);
    key(HOST_UI_KEY_F9);
    key(HOST_UI_KEY_F9);
    host_pages_tick(pages, (unsigned long)-100);
    host_ui_ask_restart(&g_ui);
    click(r);
    CHECK(!host_ui_take_restart_request(&g_ui) && host_ui_is_open(&g_ui));
    host_pages_tick(pages, 299);
    click(r);
    CHECK(!host_ui_take_restart_request(&g_ui));
    host_pages_tick(pages, 300);
    click(r);
    CHECK(host_ui_take_restart_request(&g_ui));
    /* The settings are whole again afterwards. */
    key(HOST_UI_KEY_F9);
    key(HOST_UI_KEY_F9);
    host_pages_open(pages, HOST_UI_PAGE_SETTINGS);
    settings_goto(&g_ui, HOST_UI_ROW_RESTART);
    key(HOST_UI_KEY_ENTER);
    key(HOST_UI_KEY_ESCAPE);
    CHECK(host_pages_is_top(pages, HOST_UI_PAGE_SETTINGS));
    CHECK(strcmp(get(), "# x\n") == 0);
}

/* Change every setting on every tab using clicks only. */
static void test_mouse(int w, int h)
{
    HostUiRect r;
    open_ui("# x\n", w, h);
    for (int tab = HOST_TAB_COUNT - 1; tab >= 0; tab--) {
        /* On a narrow window the strip scrolls with the active tab. */
        for (int guard = 0; g_ui.tab != tab && guard < HOST_TAB_COUNT; guard++) {
            int step = tab, near = g_ui.tab;
            while (!host_ui_tab_rect(&g_ui, step, &r) && step != near)
                step += step < near ? 1 : -1;
            click(r);
        }
        CHECKF(g_ui.tab == tab, "%dx%d tab %d by mouse", w, h, tab);
        host_ui_mouse_move(&g_ui, w / 2, h / 2);    /* lays out g_ui.list */
        int full = (g_ui.list.row_h - 1) * host_pages_view(&g_ui.pages).scale;
        for (int id = 0; id < HOST_UI_SET_COUNT; id++) {
            const HostSetting *s = host_setting(id);
            int here = (int)s->tab == tab && !(s->flags & HOST_SET_HIDDEN);
            /* The Audio tab scrolls in a small window. */
            for (int k = 0; here && k < 9 && (!host_ui_row_rect(&g_ui, id, &r) ||
                                              r.h < full); k++)
                host_ui_mouse_wheel(&g_ui, w / 2, h / 3, -1);
            CHECKF(host_ui_row_rect(&g_ui, id, &r) == here, "%s only on its tab",
                   s->key);
            if (!here) continue;
            click(r);
            if (s->type == HOST_TYPE_LIST || s->type == HOST_TYPE_PATH) {
                CHECK(g_ui.edit_setting == id);
                host_ui_char_event(&g_ui, 'z');
                CHECK(host_ui_edit_button_rect(&g_ui, HOST_UI_EDIT_OK, &r));
                click(r);
            }
            CHECKF(g_ui.s[id].source == HOST_UI_SRC_PREFS ||
                   s->type == HOST_TYPE_INT, "%s changed by mouse", s->key);
        }
    }
    CHECK(strstr(get(), "exe = z\n") && strstr(get(), "mute = true\n"));

    /* Hover: the tab under the pointer, never two things at once. */
    CHECK(host_ui_tab_rect(&g_ui, 1, &r));
    host_ui_mouse_move(&g_ui, r.x + 2, r.y + 2);
    CHECK(g_ui.hover_tab == 1 && g_ui.hover_row == -1);
    host_ui_mouse_wheel(&g_ui, w / 2, h / 3, 10);       /* back to the top */
    CHECK(host_ui_row_rect(&g_ui, HOST_UI_SET_SCALE, &r));
    host_ui_mouse_move(&g_ui, r.x + 2, r.y + 2);
    CHECK(g_ui.hover_tab == -1 && g_ui.hover_row == HOST_UI_SET_SCALE);
    CHECK(!host_ui_tab_rect(&g_ui, HOST_TAB_COUNT, &r));
    CHECK(!host_ui_tab_rect(&g_ui, -1, &r));
}

static const char SAMPLE[] =
    "# mine\n"
    "scale = 3\n"
    "volume = 40\n"
    "colour = red\n"
    "mute = on\n"
    "mute = on\n"
    "\n"
    "sound-mode = pc\n"
    "game_dir = C:\\x\n"
    "colour = blue\n";

static void sample(void)
{
    open_ui(SAMPLE, 640, 350);
    set(HOST_UI_SET_SCALE, "3", HOST_UI_SRC_PREFS);
    set(HOST_UI_SET_VOLUME, "40", HOST_UI_SRC_PREFS);
    set(HOST_UI_SET_MUTE, "on", HOST_UI_SRC_PREFS);
    set(HOST_UI_SET_SOUND, "pc", HOST_UI_SRC_PREFS);
    set(HOST_UI_SET_GAME_DIR, "C:\\x", HOST_UI_SRC_PREFS);
}

static int confirm(void)
{
    key(HOST_UI_KEY_ENTER);
    if (g_ui.mode != 2) return 0;
    key(HOST_UI_KEY_RIGHT);
    return key(HOST_UI_KEY_ENTER);
}

static void test_reset_tab(void)
{
    sample();
    settings_goto(&g_ui, HOST_UI_SET_VOLUME);
    settings_goto(&g_ui, HOST_UI_ROW_RESET_TAB);

    /* Cancel is the default button. */
    key(HOST_UI_KEY_ENTER);
    CHECK(g_ui.mode == 2 && g_ui.confirm_choice == HOST_UI_CONFIRM_CANCEL);
    CHECK(logged("[UI] reset_confirm"));
    key(HOST_UI_KEY_ENTER);
    CHECK(g_ui.mode == 0 && logged("[UI] reset_cancelled"));
    CHECK(strcmp(get(), SAMPLE) == 0 && !host_apply_volume_call.count);
    CHECK(!g_ui.restart_requested);

    CHECK(confirm() & HOST_UI_EVENT_CHANGED);
    CHECK(!g_ui.restart_requested);
    /* Only the audio keys go, with duplicates and other spellings. */
    CHECK(strcmp(get(), "# mine\nscale = 3\ncolour = red\n\ngame_dir = C:\\x\n"
                        "colour = blue\n") == 0);
    CHECK(g_ui.s[HOST_UI_SET_VOLUME].i == 100 &&
          g_ui.s[HOST_UI_SET_VOLUME].source == HOST_UI_SRC_DEFAULT);
    CHECK(host_apply_volume_call.count == 1 && host_apply_volume_call.i == 100);
    CHECK(host_apply_mute_call.count == 1 && host_apply_mute_call.i == 0);
    CHECK(g_ui.s[HOST_UI_SET_SOUND].i == 0 &&
          g_ui.s[HOST_UI_SET_SOUND].pending_restart == 1);
    CHECK(g_ui.s[HOST_UI_SET_SCALE].i == 3);
    CHECK(strcmp(g_ui.status, "Reset 3 (restart required)") == 0);
    CHECK(logged("[UI] reset scope=audio changed=3 locked=0 failed=0"));

    /* Nothing left: no dialog, no write. */
    CHECK(!confirm() && g_ui.mode == 0);
    CHECK(strstr(g_ui.status, "Already") && !g_ui.status_is_error);
}

static void test_reset_locked(void)
{
    HostUiRect r;
    sample();
    set(HOST_UI_SET_VOLUME, "7", HOST_UI_SRC_CLI);
    set(HOST_UI_SET_MUTE, "on", HOST_UI_SRC_ENV);
    settings_goto(&g_ui, HOST_UI_SET_SOUND);
    /* The same by mouse, at the end of a tab that scrolls. */
    key(HOST_UI_KEY_END);
    CHECK(host_ui_row_rect(&g_ui, HOST_UI_ROW_RESET_ALL, &r));
    click(r);
    CHECK(g_ui.mode == 2);
    CHECK(host_ui_confirm_button_rect(&g_ui, HOST_UI_CONFIRM_ACCEPT, &r));
    CHECK(click(r) & HOST_UI_EVENT_CHANGED);
    CHECK(strcmp(get(), "# mine\nvolume = 40\ncolour = red\nmute = on\nmute = on\n"
                        "\ncolour = blue\n") == 0);
    CHECK(g_ui.s[HOST_UI_SET_VOLUME].i == 7 && g_ui.s[HOST_UI_SET_MUTE].i == 1);
    CHECK(host_ui_setting_locked(&g_ui, HOST_UI_SET_VOLUME));
    CHECK(!host_apply_volume_call.count && !host_apply_mute_call.count);
    CHECK(host_apply_scale_call.count == 1 && host_apply_scale_call.i == 0);
    CHECK(strcmp(g_ui.status, "Reset 3 (restart required); "
                              "2 fixed by CLI/env kept") == 0);
    CHECK(logged("[UI] locked id=volume source=cli"));
    CHECK(logged("[UI] locked id=mute source=env"));
    CHECK(logged("[UI] reset scope=all changed=3 locked=2 failed=0"));

    /* Only locked settings differ now: say so and leave them alone. */
    settings_goto(&g_ui, HOST_UI_ROW_RESET_TAB);
    CHECK(!confirm() && g_ui.mode == 0 && g_ui.status_is_error);
    CHECK(strstr(g_ui.status, "2 fixed by CLI/env"));
}

/* The remembered window has no row, but both resets clear it. */
static void test_reset_hidden(void)
{
    HostUiRect r;
    for (int all = 0; all < 2; all++) {
        open_ui("# mine\nwindow_state = at=1,2\n", 640, 350);
        set(HOST_UI_SET_WINDOW_STATE, "at=1,2", HOST_UI_SRC_PREFS);
        CHECK(!host_ui_row_rect(&g_ui, HOST_UI_SET_WINDOW_STATE, &r));
        settings_goto(&g_ui, all ? HOST_UI_ROW_RESET_ALL : HOST_UI_ROW_RESET_TAB);
        key(HOST_UI_KEY_ENTER);
        key(HOST_UI_KEY_RIGHT);
        key(HOST_UI_KEY_ENTER);
        CHECK(logged("[UI] reset id=window_state value=none mode=live"));
        CHECK(strcmp(get(), "# mine\n") == 0);
        CHECK(host_apply_window_state_call.count == 1);
        /* It is not in the numbers the user sees. */
        CHECK(strcmp(g_ui.status, "Window position forgotten") == 0);
        CHECK(logged("changed=0 locked=0 failed=0"));
        CHECK(g_ui.s[HOST_UI_SET_WINDOW_STATE].source == HOST_UI_SRC_DEFAULT);
        /* A second reset forgets what happened since the first. */
        key(HOST_UI_KEY_ENTER);
        CHECK(g_ui.mode == 0 && strstr(g_ui.status, "Already"));
        CHECK(host_apply_window_state_call.count == 2);
    }
    /* Nothing saved yet: alone, and together with a visible setting. */
    open_ui("# x\n", 640, 350);
    settings_goto(&g_ui, HOST_UI_ROW_RESET_ALL);
    key(HOST_UI_KEY_ENTER);
    CHECK(g_ui.mode == 0 && host_apply_window_state_call.count == 1);
    open_ui("scale = 3\n", 640, 350);
    set(HOST_UI_SET_SCALE, "3", HOST_UI_SRC_PREFS);
    settings_goto(&g_ui, HOST_UI_ROW_RESET_TAB);
    CHECK(confirm() & HOST_UI_EVENT_CHANGED);
    CHECK(host_apply_window_state_call.count == 1);
    CHECK(strcmp(g_ui.status, "Reset 1") == 0);
    /* Another tab's reset has nothing to do with the window. */
    set(HOST_UI_SET_VOLUME, "40", HOST_UI_SRC_PREFS);
    settings_goto(&g_ui, HOST_UI_SET_VOLUME);
    settings_goto(&g_ui, HOST_UI_ROW_RESET_TAB);
    CHECK(confirm() & HOST_UI_EVENT_CHANGED);
    CHECK(host_apply_window_state_call.count == 1);
}

/* With visible settings too, only those are counted. */
static void test_reset_hidden_count(void)
{
    open_ui("volume = 40\nscale = 3\nwindow_state = at=1,2\n", 640, 350);
    set(HOST_UI_SET_VOLUME, "40", HOST_UI_SRC_PREFS);
    set(HOST_UI_SET_SCALE, "3", HOST_UI_SRC_PREFS);
    set(HOST_UI_SET_WINDOW_STATE, "at=1,2", HOST_UI_SRC_PREFS);
    settings_goto(&g_ui, HOST_UI_ROW_RESET_ALL);
    CHECK(confirm() & HOST_UI_EVENT_CHANGED);
    CHECK(strcmp(g_ui.status, "Reset 2") == 0 && strcmp(get(), "") == 0);
}

static void test_reset_failures(void)
{
    /* A default that cannot work, or cannot be applied, is not forced. */
    sample();
    host_validate_game_dir_call.fail_reset = 1;
    settings_goto(&g_ui, HOST_UI_ROW_RESET_ALL);
    CHECK(confirm() & HOST_UI_EVENT_CHANGED);
    CHECK(strstr(get(), "game_dir = C:\\x\n") && !strstr(get(), "scale"));
    CHECK(strcmp(g_ui.s[HOST_UI_SET_GAME_DIR].text, "C:\\x") == 0);
    CHECK(g_ui.s[HOST_UI_SET_GAME_DIR].source == HOST_UI_SRC_PREFS);
    CHECK(g_ui.status_is_error &&
          strcmp(g_ui.status, "Game dir kept: rejected by test") == 0);
    CHECK(logged("changed=4 locked=0 failed=1"));

    sample();
    g_ui.host.prefs_path = "";
    settings_goto(&g_ui, HOST_UI_ROW_RESET_ALL);
    CHECK(!(confirm() & HOST_UI_EVENT_CHANGED) && g_ui.status_is_error);
    CHECK(g_ui.s[HOST_UI_SET_SCALE].i == 3 && !host_apply_scale_call.count);

    /* A saved value equal to the default needs no restart and no apply. */
    open_ui("sound = auto\nscale = auto\n", 640, 350);
    set(HOST_UI_SET_SOUND, "auto", HOST_UI_SRC_PREFS);
    set(HOST_UI_SET_SCALE, "auto", HOST_UI_SRC_PREFS);
    settings_goto(&g_ui, HOST_UI_ROW_RESET_ALL);
    confirm();
    CHECK(strcmp(get(), "") == 0 && !host_ui_restart_needed(&g_ui));
    CHECK(!host_apply_scale_call.count);
    CHECK(strcmp(g_ui.status, "Reset 2") == 0);
}

/* Don't save: live settings change now, the file keeps every byte. */
static void test_reset_session(void)
{
    HostUiRect r;
    sample();
    settings_goto(&g_ui, HOST_UI_ROW_RESET_ALL);
    key(HOST_UI_KEY_ENTER);
    /* Right: Save reset, then Don't save, then Cancel again. */
    key(HOST_UI_KEY_RIGHT);
    CHECK(g_ui.confirm_choice == HOST_UI_CONFIRM_ACCEPT);
    key(HOST_UI_KEY_RIGHT);
    CHECK(g_ui.confirm_choice == HOST_UI_CONFIRM_SESSION);
    key(HOST_UI_KEY_RIGHT);
    CHECK(g_ui.confirm_choice == HOST_UI_CONFIRM_CANCEL);
    key(HOST_UI_KEY_LEFT);
    CHECK(g_ui.confirm_choice == HOST_UI_CONFIRM_SESSION);
    CHECK(key(HOST_UI_KEY_ENTER) & HOST_UI_EVENT_CHANGED);
    CHECK(strcmp(get(), SAMPLE) == 0);
    CHECK(host_apply_scale_call.i == 0 && host_apply_volume_call.i == 100 &&
          host_apply_mute_call.count == 1 && !host_ui_restart_needed(&g_ui));
    CHECK(g_ui.s[HOST_UI_SET_SCALE].session && !g_ui.s[HOST_UI_SET_SOUND].session);
    CHECK(g_ui.s[HOST_UI_SET_SOUND].i == 4);
    CHECK(strcmp(g_ui.status, "Reset 3 for this session, not saved; "
                              "2 need Save reset") == 0);

    /* The saved values can still be reset for good, by mouse this time. */
    settings_goto(&g_ui, HOST_UI_SET_VOLUME);
    settings_goto(&g_ui, HOST_UI_ROW_RESET_TAB);
    key(HOST_UI_KEY_ENTER);
    CHECK(host_ui_confirm_button_rect(&g_ui, HOST_UI_CONFIRM_ACCEPT, &r));
    click(r);
    CHECK(!strstr(get(), "volume") && strstr(get(), "scale = 3\n"));
    CHECK(!g_ui.s[HOST_UI_SET_VOLUME].session && host_apply_volume_call.count == 1);

    /* A new edit replaces the session value and is saved. */
    settings_goto(&g_ui, HOST_UI_SET_SCALE);
    key(HOST_UI_KEY_RIGHT);
    CHECK(strstr(get(), "scale = 1\n") && !g_ui.s[HOST_UI_SET_SCALE].session);

    settings_goto(&g_ui, HOST_UI_ROW_RESTART);
    key(HOST_UI_KEY_ENTER);
    CHECK(!host_ui_confirm_button_rect(&g_ui, HOST_UI_CONFIRM_SESSION, &r));
    key(HOST_UI_KEY_ESCAPE);
}

/* Don't save, and the remembered window: used up for now, but kept in the file.
 * main.c does not save the window while a session flag is set. */
static void test_reset_session_hidden(void)
{
    static const char SAVED[] = "scale = 3\nwindow_state = at=1,2\n";
    for (int only = 0; only < 2; only++) {
        const char *text = only ? strchr(SAVED, '\n') + 1 : SAVED;
        open_ui(text, 640, 350);
        if (!only) set(HOST_UI_SET_SCALE, "3", HOST_UI_SRC_PREFS);
        set(HOST_UI_SET_WINDOW_STATE, "at=1,2", HOST_UI_SRC_PREFS);
        settings_goto(&g_ui, HOST_UI_ROW_RESET_TAB);
        key(HOST_UI_KEY_ENTER);
        key(HOST_UI_KEY_LEFT);
        CHECK(g_ui.confirm_choice == HOST_UI_CONFIRM_SESSION);
        CHECK(key(HOST_UI_KEY_ENTER) & HOST_UI_EVENT_CHANGED);
        CHECK(strcmp(get(), text) == 0);
        CHECK(host_apply_window_state_call.count == 1);
        CHECK(g_ui.s[HOST_UI_SET_WINDOW_STATE].session);
        CHECK(g_ui.s[HOST_UI_SET_WINDOW_STATE].source == HOST_UI_SRC_PREFS);
        CHECK(strstr(g_ui.status, only ? "still saved" :
                                  "Reset 1 for this session, not saved"));
        /* Saving the reset afterwards removes it. */
        CHECK(confirm() & HOST_UI_EVENT_CHANGED);
        CHECK(strcmp(get(), "") == 0);
        CHECK(!g_ui.s[HOST_UI_SET_WINDOW_STATE].session);
    }
}

static void safe_sample(const char *prefs)
{
    static HostSettings hs;
    memset(&hs, 0, sizeof hs);
    hs.safe_mode = 1;
    open_ui(prefs, 640, 350);
    host_settings_load_prefs(&hs, PREFS);
    host_settings_resolve(&hs);
    for (int id = 0; id < HOST_UI_SET_COUNT; id++) {
        char buf[1024];
        set(id, host_setting_format(host_setting(id), hs.value[id].i,
                                    hs.value[id].text, buf, sizeof buf),
            hs.value[id].source);
    }
    host_ui_set_safe_mode(&g_ui, &hs);
}

#define DEV_A "{0.0.1}.{aaaa} Headphones"
#define DEV_B "{0.0.1}.{bbbb} Headphones"
#define DV HOST_UI_SET_DEVICE_VOLUMES

/* The device opens again, as it does when the latency changes. */
static void reopen_a(void) { host_ui_set_output_device(&g_ui, DEV_A); }

/* No old volume is left, on this device or for later. */
static void test_device_volume_reset(void)
{
    HostUiSettingState *vol = &g_ui.s[HOST_UI_SET_VOLUME];
    static const char SAVED[] = "volume = 40\naudio_latency = high\n"
                                "device_volumes = 100 {0.0.1}.{aaaa}\n";
    for (int k = 0; k < 8; k++) {
        int save = k & 1, all = k & 2, own = k & 4 ? 80 : 100;
        char text[64];
        snprintf(text, sizeof text, "%d {0.0.1}.{aaaa}", own);
        open_ui(SAVED, 640, 350);
        set(DV, text, HOST_UI_SRC_PREFS);
        set(HOST_UI_SET_VOLUME, "40", HOST_UI_SRC_PREFS);
        set(HOST_UI_SET_AUDIO_LATENCY, "high", HOST_UI_SRC_PREFS);
        set(HOST_UI_SET_AUDIO_DEVICE, DEV_A, HOST_UI_SRC_CLI);
        host_ui_set_output_device(&g_ui, DEV_A);
        CHECK(vol->i == own);
        host_apply_audio_latency_call.then = reopen_a;
        settings_goto(&g_ui, HOST_UI_SET_VOLUME);
        settings_goto(&g_ui, all ? HOST_UI_ROW_RESET_ALL : HOST_UI_ROW_RESET_TAB);
        key(HOST_UI_KEY_ENTER);
        key(save ? HOST_UI_KEY_RIGHT : HOST_UI_KEY_LEFT);
        CHECK(key(HOST_UI_KEY_ENTER) & HOST_UI_EVENT_CHANGED);
        CHECK(host_apply_audio_latency_call.count == 1);
        CHECKF(vol->i == 100 && host_apply_volume_call.i == 100, "case %d: volume %d", k,
               vol->i);
        CHECK(!strcmp(get(), save ? "" : SAVED));
        host_ui_set_output_device(&g_ui, "");
        CHECKF(vol->i == 100, "case %d: main volume %d", k, vol->i);
        host_ui_set_output_device(&g_ui, DEV_A);
        CHECKF(vol->i == 100, "case %d: again %d", k, vol->i);
    }
}

/* The volume row, file and output all follow the device that plays. */
static void test_device_volume(void)
{
    HostUiSettingState *vol = &g_ui.s[HOST_UI_SET_VOLUME];
    struct SettingCall *out = &host_apply_volume_call;
    open_ui("volume = 50\n", 640, 350);
    set(HOST_UI_SET_VOLUME, "50", HOST_UI_SRC_PREFS);
    host_ui_set_output_device(&g_ui, "");
    CHECK(vol->i == 50 && !out->count);
    /* A new device starts with the main volume and nothing is saved for it. */
    host_ui_set_output_device(&g_ui, DEV_A);
    CHECK(vol->i == 50 && !out->count && !strcmp(get(), "volume = 50\n"));
    host_ui_step_setting(&g_ui, HOST_UI_SET_VOLUME, 6);
    CHECK(vol->i == 80 && out->i == 80);
    CHECK(!strcmp(get(), "volume = 50\ndevice_volumes = 80 {0.0.1}.{aaaa}\n"));
    CHECK(!strcmp(g_ui.status, "Saved volume = 80 for Headphones"));
    host_ui_set_output_device(&g_ui, DEV_B);
    CHECK(vol->i == 50 && out->i == 50);
    host_ui_step_setting(&g_ui, HOST_UI_SET_VOLUME, -10);
    CHECK(vol->i == 0 && out->i == 0);
    /* Unplugged, and back: no writing. */
    char before[8192];
    memcpy(before, get(), sizeof before);
    host_ui_set_output_device(&g_ui, "");
    CHECK(vol->i == 50 && out->i == 50);
    host_ui_set_output_device(&g_ui, DEV_A);
    CHECK(vol->i == 80 && out->i == 80);
    host_ui_set_output_device(&g_ui, DEV_B);
    CHECK(vol->i == 0 && out->i == 0 && !strcmp(get(), before));
    /* With the default, the main volume changes and the devices keep theirs. */
    host_ui_set_output_device(&g_ui, "");
    host_ui_step_setting(&g_ui, HOST_UI_SET_VOLUME, 1);
    CHECK(strstr(get(), "volume = 55\n") && strstr(get(), "80 {0.0.1}.{aaaa} | 0 {"));
    host_ui_set_output_device(&g_ui, DEV_A);
    CHECK(vol->i == 80);

    /* The next start. */
    char saved[sizeof g_ui.s[DV].text];
    memcpy(saved, g_ui.s[DV].text, sizeof saved);
    open_ui("# x\n", 640, 350);
    set(DV, saved, HOST_UI_SRC_PREFS);
    host_ui_set_output_device(&g_ui, DEV_A);
    CHECK(vol->i == 80 && vol->source == HOST_UI_SRC_PREFS && out->i == 80);
    host_ui_set_output_device(&g_ui, "");
    CHECK(vol->i == 100 && vol->source == HOST_UI_SRC_DEFAULT);

    /* Fixed by CLI or env: for every device, and never saved. */
    for (int src = HOST_UI_SRC_ENV; src <= HOST_UI_SRC_CLI; src++) {
        open_ui("# x\n", 640, 350);
        set(DV, saved, HOST_UI_SRC_PREFS);
        set(HOST_UI_SET_VOLUME, "30", (HostUiSource)src);
        host_ui_set_output_device(&g_ui, DEV_A);
        host_ui_step_setting(&g_ui, HOST_UI_SET_VOLUME, 1);
        host_ui_set_output_device(&g_ui, DEV_B);
        CHECK(vol->i == 30 && vol->source == (HostUiSource)src && !out->count);
        CHECK(!strcmp(get(), "# x\n"));
    }

    /* A file that cannot be written: nothing changes. */
    open_ui("# x\n", 640, 350);
    host_ui_set_output_device(&g_ui, DEV_A);
    g_ui.host.prefs_path = "";
    host_ui_step_setting(&g_ui, HOST_UI_SET_VOLUME, -1);
    CHECK(vol->i == 100 && g_ui.status_is_error && !g_ui.s[DV].text[0]);

    /* More devices than fit: each can still be changed, and the oldest goes. */
    open_ui("# x\n", 640, 350);
    for (int i = 0; i < 40; i++) {
        char id[80], want[80];
        snprintf(id, sizeof id,
                 "{0.0.0.00000000}.{00000000-0000-0000-0000-%012d} N", i);
        snprintf(want, sizeof want, "%d {0.0.0.00000000}.{00000000-0000-0000-0000-%012d}\n",
                 i & 1 ? 95 : 90, i);
        host_ui_set_output_device(&g_ui, id);
        host_ui_step_setting(&g_ui, HOST_UI_SET_VOLUME, i & 1 ? -1 : -2);
        CHECKF(!g_ui.status_is_error && strstr(get(), want), "device %d: %s", i,
               g_ui.status);
    }
    CHECK(!strstr(get(), "-000000000000}") && strstr(get(), "-000000000030}"));

    /* Reset: all of them. */
    for (int here = 0; here < 2; here++) {
        open_ui("device_volumes = 80 {0.0.1}.{aaaa}\nvolume = 40\n", 640, 350);
        set(DV, "80 {0.0.1}.{aaaa}", HOST_UI_SRC_PREFS);
        set(HOST_UI_SET_VOLUME, "40", HOST_UI_SRC_PREFS);
        host_ui_set_output_device(&g_ui, here ? DEV_A : DEV_B);
        settings_goto(&g_ui, HOST_UI_SET_VOLUME);
        settings_goto(&g_ui, HOST_UI_ROW_RESET_TAB);
        CHECK(confirm() & HOST_UI_EVENT_CHANGED);
        CHECK(!strcmp(get(), "") && vol->i == 100 && !strcmp(g_ui.status, "Reset 1"));
        host_ui_set_output_device(&g_ui, "");
        CHECK(vol->i == 100);
        host_ui_set_output_device(&g_ui, DEV_A);
        CHECK(vol->i == 100);
    }
    /* Only volumes of other devices. */
    open_ui("device_volumes = 80 {0.0.1}.{aaaa}\n", 640, 350);
    set(DV, "80 {0.0.1}.{aaaa}", HOST_UI_SRC_PREFS);
    settings_goto(&g_ui, HOST_UI_SET_VOLUME);
    settings_goto(&g_ui, HOST_UI_ROW_RESET_TAB);
    CHECK(confirm() & HOST_UI_EVENT_CHANGED);
    CHECK(!strcmp(get(), "") && !strcmp(g_ui.status, "Device volumes forgotten"));

    /* Reset without saving, then one change: the other device is not lost. */
    open_ui("device_volumes = 80 {0.0.1}.{aaaa} | 20 {0.0.1}.{bbbb}\n", 640, 350);
    set(DV, "80 {0.0.1}.{aaaa} | 20 {0.0.1}.{bbbb}", HOST_UI_SRC_PREFS);
    host_ui_set_output_device(&g_ui, DEV_A);
    settings_goto(&g_ui, HOST_UI_SET_VOLUME);
    settings_goto(&g_ui, HOST_UI_ROW_RESET_TAB);
    key(HOST_UI_KEY_ENTER);
    key(HOST_UI_KEY_LEFT);
    CHECK(key(HOST_UI_KEY_ENTER) & HOST_UI_EVENT_CHANGED);
    CHECK(vol->i == 100 && strstr(get(), "80 {"));
    host_ui_set_output_device(&g_ui, DEV_B);
    CHECK(vol->i == 100);
    host_ui_step_setting(&g_ui, HOST_UI_SET_VOLUME, -2);
    CHECK(!strcmp(get(), "device_volumes = 80 {0.0.1}.{aaaa} | 90 {0.0.1}.{bbbb}\n"));

    /* Safe mode neither uses nor writes them. */
    static const char SAVED[] = "volume = 40\ndevice_volumes = 80 {0.0.1}.{aaaa}\n";
    safe_sample(SAVED);
    host_ui_set_output_device(&g_ui, DEV_A);
    CHECK(vol->i == 100);
    host_ui_step_setting(&g_ui, HOST_UI_SET_VOLUME, -1);
    CHECK(vol->i == 95 && !strcmp(get(), SAVED));
    host_ui_set_output_device(&g_ui, "");
    CHECK(vol->i == 95);
}

static void test_safe_mode(void)
{
    static const char BAD[] = "# mine\nscale = 9\nvolume = 40\ncolour = red\n"
                              "sound = pc\ngame_dir = C:\\x\n";
    safe_sample(BAD);
    CHECK(g_ui.safe_mode && !host_ui_safe_mode_done(&g_ui));
    CHECK(g_ui.s[HOST_UI_SET_SCALE].i == 1 && g_ui.s[HOST_UI_SET_SCALE].session);
    CHECK(g_ui.s[HOST_UI_SET_VOLUME].i == 100 && g_ui.s[HOST_UI_SET_VOLUME].session);
    CHECK(!g_ui.s[HOST_UI_SET_MUTE].session && !g_ui.s[HOST_UI_SET_GAME_DIR].session);
    CHECK(!g_ui.s[HOST_UI_SET_ENHANCE].session);    /* "" and "none" */
    CHECK(strcmp(g_ui.s[HOST_UI_SET_GAME_DIR].text, "C:\\x") == 0);

    /* No edit of any row reaches the file. */
    for (int id = 0; id < HOST_UI_SET_COUNT; id++) {
        const HostSetting *s = host_setting(id);
        if (s->flags & HOST_SET_HIDDEN) continue;
        settings_goto(&g_ui, id);
        int res = s->type == HOST_TYPE_PATH && !s->restart_required ?
                  host_ui_set_text(&g_ui, (HostUiSettingId)id, "x") :
                  key(s->type != HOST_TYPE_INT ? HOST_UI_KEY_ENTER :
                      g_ui.s[id].i > s->min ? HOST_UI_KEY_LEFT : HOST_UI_KEY_RIGHT);
        CHECKF(((res & HOST_UI_EVENT_CHANGED) != 0) == !s->restart_required,
               "%s: only live settings change", s->key);
        CHECKF(g_ui.mode == 0 && g_ui.s[id].session >= !s->restart_required,
               "%s: for this session", s->key);
    }
    CHECK(strcmp(get(), BAD) == 0 && !host_ui_restart_needed(&g_ui));
    CHECK(logged("[UI] locked id=sound source=safe-mode"));

    settings_goto(&g_ui, HOST_UI_ROW_RESET_ALL);
    key(HOST_UI_KEY_ENTER);
    key(HOST_UI_KEY_LEFT);
    key(HOST_UI_KEY_ENTER);
    CHECK(logged("[UI] reset_session scope=all") && strcmp(get(), BAD) == 0);
    CHECK(!host_ui_safe_mode_done(&g_ui));

    /* Saving one tab keeps the rest, but leaves a file that loads. */
    settings_goto(&g_ui, HOST_UI_SET_SCALE);
    settings_goto(&g_ui, HOST_UI_ROW_RESET_TAB);
    confirm();
    CHECK(host_ui_safe_mode_done(&g_ui) && !g_ui.status_is_error);
    CHECK(strcmp(get(), "# mine\nvolume = 40\n# disabled by safe mode: colour = red\n"
                        "sound = pc\ngame_dir = C:\\x\n") == 0);
    CHECK(strstr(g_ui.status, "Still bad?  Reset all.") != NULL);
    settings_goto(&g_ui, HOST_UI_ROW_RESET_ALL);
    confirm();
    CHECK(host_ui_safe_mode_done(&g_ui) &&
          strcmp(g_ui.status, "Reset saved.  Restart game now leaves safe mode.") == 0);

    /* The remembered window: not used, kept by "Don't save", cleared by a saved
     * reset of its tab but not of another one. */
    static const char PLACE[] = "window_state = at=1,2\n";
    safe_sample(PLACE);
    CHECK(g_ui.s[HOST_UI_SET_WINDOW_STATE].session);
    settings_goto(&g_ui, HOST_UI_ROW_RESET_ALL);
    key(HOST_UI_KEY_ENTER);
    key(HOST_UI_KEY_LEFT);
    key(HOST_UI_KEY_ENTER);
    CHECK(strcmp(get(), PLACE) == 0 && !host_ui_safe_mode_done(&g_ui));
    settings_goto(&g_ui, HOST_UI_SET_VOLUME);
    settings_goto(&g_ui, HOST_UI_ROW_RESET_TAB);
    confirm();
    CHECK(strcmp(get(), PLACE) == 0);
    settings_goto(&g_ui, HOST_UI_SET_SCALE);
    settings_goto(&g_ui, HOST_UI_ROW_RESET_TAB);
    confirm();
    CHECK(strcmp(get(), "") == 0 && host_ui_safe_mode_done(&g_ui));

    /* Nothing saved at all: a saved reset is still the way out. */
    safe_sample("# x\n");
    settings_goto(&g_ui, HOST_UI_SET_SAVE_BACKUPS);
    settings_goto(&g_ui, HOST_UI_ROW_RESET_TAB);
    confirm();
    CHECK(host_ui_safe_mode_done(&g_ui) && strcmp(get(), "# x\n") == 0);

    /* A good file that cannot be written: its values would come back. */
    static const char GOOD[] = "scale = 3\nvolume = 40\n";
    safe_sample(GOOD);
    chmod(PREFS, 0400);
    FILE *f = fopen(PREFS, "r+b");
    if (f) {
        fclose(f);      /* running as root */
    } else {
        settings_goto(&g_ui, HOST_UI_ROW_RESET_ALL);
        confirm();
        CHECK(!host_ui_safe_mode_done(&g_ui) && g_ui.status_is_error);
        CHECK(logged("[UI] safe_mode_kept unsaved=2"));
    }
    chmod(PREFS, 0600);
    CHECK(strcmp(get(), GOOD) == 0);
    settings_goto(&g_ui, HOST_UI_ROW_RESET_ALL);
    confirm();
    CHECK(host_ui_safe_mode_done(&g_ui) && strcmp(get(), "") == 0);

    /* A game folder kept on purpose is no reason to stay, and neither is a
     * default that was saved but could not be applied now. */
    safe_sample("scale = 3\ngame_dir = C:\\x\n");
    host_validate_game_dir_call.fail_reset = 1;
    host_apply_scale_call.fail = 1;
    settings_goto(&g_ui, HOST_UI_ROW_RESET_ALL);
    confirm();
    CHECK(host_ui_safe_mode_done(&g_ui) && g_ui.status_is_error);
    CHECK(strcmp(get(), "game_dir = C:\\x\n") == 0);

    /* No file in use (SIMEARTH_PREFS=""): nothing can come back. */
    safe_sample("");
    g_ui.host.prefs_path = "";
    settings_goto(&g_ui, HOST_UI_ROW_RESET_ALL);
    CHECK(confirm() & HOST_UI_EVENT_CHANGED);
    CHECK(host_ui_safe_mode_done(&g_ui) && !g_ui.status_is_error);
}

/* Caret, selection and clipboard keys work in every text row on every tab, and
 * do nothing to rows, tabs or prefs outside a text field. */
static void test_clipboard_on_every_tab(void)
{
    const unsigned ctrl = HOST_UI_MOD_CTRL, shift = HOST_UI_MOD_SHIFT;
    static const HostUiKey letters[] = {
        HOST_UI_KEY_A, HOST_UI_KEY_C, HOST_UI_KEY_X, HOST_UI_KEY_V,
        HOST_UI_KEY_INSERT
    };
    HostClipboardMemory mem = { NULL, 0, 0, 0, 0 };
    HostClipboard clip = host_clipboard_memory(&mem);
    int fields = 0;
    open_ui("# x\n", 640, 350);
    host_clipboard_use(&clip);
    for (int id = 0; id < HOST_UI_SET_COUNT; id++) {
        const HostSetting *s = host_setting(id);
        if (s->flags & HOST_SET_HIDDEN) continue;
        CHECK(settings_goto(&g_ui, id));
        int tab = g_ui.tab, gets = mem.gets, sets = mem.sets;
        for (size_t k = 0; k < sizeof letters / sizeof letters[0]; k++)
            CHECK(host_ui_key_event_mods(&g_ui, letters[k], ctrl) ==
                  HOST_UI_EVENT_HANDLED);
        CHECKF(g_ui.mode == 0 && g_ui.selected == id && g_ui.tab == tab &&
               g_ui.s[id].source == HOST_UI_SRC_DEFAULT && mem.gets == gets &&
               mem.sets == sets, "%s: shortcuts do nothing in the list", s->key);
        if (s->type != HOST_TYPE_LIST && s->type != HOST_TYPE_PATH) continue;
        fields++;
        key(HOST_UI_KEY_ENTER);
        CHECK(g_ui.mode == 1);
        host_clipboard_memory_set(&mem, "acd\n", 4);
        host_ui_key_event_mods(&g_ui, HOST_UI_KEY_V, ctrl);
        key(HOST_UI_KEY_HOME);
        key(HOST_UI_KEY_RIGHT);
        host_ui_char_event(&g_ui, 'b');
        CHECKF(strcmp(g_ui.edit_buf, "abcd") == 0, "%s: paste and caret", s->key);
        host_ui_key_event_mods(&g_ui, HOST_UI_KEY_END, shift);
        host_ui_key_event_mods(&g_ui, HOST_UI_KEY_X, ctrl);
        CHECKF(strcmp(g_ui.edit_buf, "ab") == 0 && mem.len == 2, "%s: cut", s->key);
        host_ui_key_event_mods(&g_ui, HOST_UI_KEY_A, ctrl);
        host_ui_key_event_mods(&g_ui, HOST_UI_KEY_INSERT, shift);
        key(HOST_UI_KEY_TAB);
        CHECKF(g_ui.mode == 1 && g_ui.tab == tab, "%s: Tab stays in the field", s->key);
        CHECK(key(HOST_UI_KEY_ENTER) & HOST_UI_EVENT_CHANGED);
        CHECKF(strcmp(g_ui.s[id].text, "cd") == 0, "%s: saved", s->key);
    }
    CHECK(fields == 6);
    CHECK(strstr(get(), "keymap = cd\n") && strstr(get(), "enhance = cd\n"));
    host_clipboard_use(NULL);
    host_clipboard_memory_set(&mem, NULL, 0);
}

static AudioMeters g_levels;
static int g_tone_calls, g_tone_ok, g_tone_speaker;
static void on_meters(void *user, AudioMeters *out) { (void)user; *out = g_levels; }
static unsigned g_mute_sources;
static unsigned on_mute(void *user) { (void)user; return g_mute_sources; }
static int on_tone(void *user, int speaker)
{
    (void)user;
    g_tone_calls++;
    g_tone_speaker = speaker;
    return g_tone_ok;
}

static void test_audio_tab(void)
{
    enum { W = 640, H = 350, N = W * H * 3 };
    static uint8_t a[N], b[N];
    HostUiRect r;
    memset(&g_levels, 0, sizeof g_levels);
    g_levels.limiter_percent = 100;
    g_tone_calls = 0;
    open_ui("# x\n", W, H);
    g_ui.host.meters = on_meters;
    g_ui.host.test_tone = on_tone;
    g_ui.host.mute_sources = on_mute;

    /* Live controls. */
    settings_goto(&g_ui, HOST_UI_SET_GAIN_ADLIB);
    key(HOST_UI_KEY_RIGHT);
    CHECK(host_apply_gain_adlib_call.i == 110 && !host_apply_gain_tandy_call.count);
    settings_goto(&g_ui, HOST_UI_SET_BALANCE);
    key(HOST_UI_KEY_LEFT);
    CHECK(host_apply_balance_call.i == -10 && strstr(get(), "balance = -10\n"));
    settings_goto(&g_ui, HOST_UI_SET_LIMITER);
    key(HOST_UI_KEY_ENTER);
    CHECK(host_apply_limiter_call.i == 1 && strstr(get(), "limiter = true\n"));

    /* The tone plays once for each press and never otherwise. */
    CHECK(g_tone_calls == 0);
    CHECK(settings_goto(&g_ui, HOST_UI_ROW_TEST_TONE) && g_tone_calls == 0);
    key(HOST_UI_KEY_LEFT);
    CHECK(g_tone_calls == 0);
    key(HOST_UI_KEY_ENTER);
    CHECK(g_tone_calls == 1 && g_ui.status_is_error);
    g_tone_ok = 1;
    CHECK(host_ui_row_rect(&g_ui, HOST_UI_ROW_TEST_TONE, &r));
    click(r);
    CHECK(g_tone_calls == 2 && !g_ui.status_is_error && !g_tone_speaker);
    CHECK(logged("[UI] test_tone played=0") && logged("[UI] test_tone played=1"));

    /* It does not claim to play when nothing would be heard. */
    set(HOST_UI_SET_VOLUME, "0", HOST_UI_SRC_PREFS);
    click(r);
    CHECK(g_tone_calls == 2 && g_ui.status_is_error && strstr(g_ui.status, "Volume is 0"));
    set(HOST_UI_SET_MUTE, "true", HOST_UI_SRC_PREFS);
    click(r);
    CHECK(g_tone_calls == 2 && g_ui.status_is_error && strstr(g_ui.status, "muted"));
    set(HOST_UI_SET_VOLUME, "100", HOST_UI_SRC_PREFS);
    set(HOST_UI_SET_MUTE, "false", HOST_UI_SRC_PREFS);
    g_mute_sources = AUDIO_MUTE_FOCUS;
    click(r);
    CHECK(g_tone_calls == 2 && g_ui.status_is_error && strstr(g_ui.status, "not active"));
    CHECK(logged("[UI] test_tone played=0 reason=focus"));
    g_mute_sources |= AUDIO_MUTE_MINIMIZED;
    click(r);
    CHECK(g_tone_calls == 2 && g_ui.status_is_error && strstr(g_ui.status, "minimized"));
    g_mute_sources = 0;

    /* Speaker tone and its preview. */
    settings_goto(&g_ui, HOST_UI_SET_SPEAKER_TONE);
    CHECK(g_ui.s[HOST_UI_SET_SPEAKER_TONE].i == 0);
    key(HOST_UI_KEY_RIGHT);
    CHECK(host_apply_speaker_tone_call.i == 1 &&
          strstr(get(), "speaker_tone = softened\n"));
    key(HOST_UI_KEY_RIGHT);
    CHECK(host_apply_speaker_tone_call.i == 2 &&
          strstr(get(), "speaker_tone = low-pass\n"));
    settings_goto(&g_ui, HOST_UI_SET_SPEAKER_CUTOFF);
    key(HOST_UI_KEY_LEFT);
    CHECK(host_apply_speaker_cutoff_call.i == 1500 &&
          strstr(get(), "speaker_cutoff = 1500\n"));
    CHECK(settings_goto(&g_ui, HOST_UI_ROW_SPEAKER_TONE) && g_tone_calls == 2);
    key(HOST_UI_KEY_ENTER);
    CHECK(g_tone_calls == 3 && g_tone_speaker == 1 && !g_ui.status_is_error);
    CHECK(logged("[UI] speaker_tone played=1"));
    set(HOST_UI_SET_GAIN_SPEAKER, "0", HOST_UI_SRC_PREFS);
    key(HOST_UI_KEY_ENTER);
    CHECK(g_tone_calls == 3 && g_ui.status_is_error &&
          strstr(g_ui.status, "Speaker level is 0"));
    set(HOST_UI_SET_GAIN_SPEAKER, "100", HOST_UI_SRC_PREFS);

    /* Meters redraw when they move, only on this tab, only while open. */
    g_levels.clipped = 3;                   /* before the first look */
    host_ui_update_meters(&g_ui);
    memset(a, 0x40, N);
    host_ui_render_rgb(&g_ui, a, W, H);
    CHECK(!g_ui.pages.dirty && !g_ui.clip_hold);
    host_ui_update_meters(&g_ui);
    CHECK(!g_ui.pages.dirty);
    static int *const level[] = {
        &g_levels.source[0], &g_levels.source[1], &g_levels.source[2],
        &g_levels.source[3], &g_levels.left, &g_levels.right,
    };
    for (int i = 0; i < 6; i++) {
        *level[i] = 9000;
        host_ui_update_meters(&g_ui);
        CHECKF(g_ui.pages.dirty, "meter %d redraws", i);
        memset(b, 0x40, N);
        host_ui_render_rgb(&g_ui, b, W, H);
        CHECKF(memcmp(a, b, N) != 0, "meter %d is drawn", i);
        memcpy(a, b, N);
    }
    g_levels.clipped = 5;
    host_ui_update_meters(&g_ui);
    memset(b, 0x40, N);
    host_ui_render_rgb(&g_ui, b, W, H);
    CHECK(memcmp(a, b, N) != 0);
    for (int i = 0; i < 21; i++) host_ui_update_meters(&g_ui);
    memset(b, 0x40, N);
    host_ui_render_rgb(&g_ui, b, W, H);
    CHECK(memcmp(a, b, N) == 0);            /* the warning goes away */
    g_levels.limiter_percent = 50;
    host_ui_update_meters(&g_ui);
    memset(b, 0x40, N);
    host_ui_render_rgb(&g_ui, b, W, H);
    CHECK(memcmp(a, b, N) != 0);

    /* Reduced motion: no meters, and so nothing to redraw however loud it is. */
    host_ui_set_still(&g_ui, 1);
    CHECK(g_ui.pages.dirty);
    memset(a, 0x40, N);
    host_ui_render_rgb(&g_ui, a, W, H);
    for (int i = 0; i < 30; i++) {
        for (int j = 0; j < 6; j++) *level[j] = 1000 * (i + j);
        g_levels.clipped++;
        host_ui_update_meters(&g_ui);
        CHECK(!g_ui.pages.dirty);
    }
    memset(b, 0x40, N);
    host_ui_render_rgb(&g_ui, b, W, H);
    CHECK(memcmp(a, b, N) == 0);
    host_ui_set_still(&g_ui, 0);
    host_ui_update_meters(&g_ui);
    CHECK(g_ui.pages.dirty);
    memset(b, 0x40, N);
    host_ui_render_rgb(&g_ui, b, W, H);
    CHECK(memcmp(a, b, N) != 0);

    /* A page on top stops the redraws; what clipped meanwhile is not news. */
    static const HostPageDef cover = { .id = "cover", .layer = HOST_PAGE_MODAL };
    CHECK(host_pages_register(host_ui_pages(&g_ui), &cover, NULL) == 0);
    host_pages_open(&g_ui.pages, "cover");
    CHECK(!host_pages_is_top(&g_ui.pages, "settings"));
    host_ui_render_rgb(&g_ui, b, W, H);
    g_levels.left = 20000;
    g_levels.clipped = 9;
    host_ui_update_meters(&g_ui);
    CHECK(!g_ui.pages.dirty);
    host_pages_close(&g_ui.pages, "cover");
    host_ui_update_meters(&g_ui);
    CHECK(g_ui.meters.left == 20000 && !g_ui.clip_hold);
    g_levels.clipped = 10;
    host_ui_update_meters(&g_ui);
    CHECK(g_ui.clip_hold > 0);
    key(HOST_UI_KEY_F9);
    g_levels.clipped = 11;
    key(HOST_UI_KEY_F9);
    settings_goto(&g_ui, HOST_UI_SET_VOLUME);
    host_ui_update_meters(&g_ui);
    CHECK(!g_ui.clip_hold);

    key(HOST_UI_KEY_TAB);
    host_ui_render_rgb(&g_ui, b, W, H);
    g_levels.left = 1;
    host_ui_update_meters(&g_ui);
    CHECK(!g_ui.pages.dirty);
    key(HOST_UI_KEY_F9);
    host_ui_update_meters(&g_ui);
    CHECK(!host_ui_is_open(&g_ui));
}

/* The Mute row says why there is no sound, but only while Mute itself is off. */
static void test_silent_note(void)
{
    enum { W = 640, H = 350, N = W * H * 3 };
    static uint8_t img[5][N];
    static const struct { unsigned sources; const char *mute; } look[5] = {
        { 0, "false" }, { AUDIO_MUTE_FOCUS, "false" },
        { AUDIO_MUTE_FOCUS | AUDIO_MUTE_MINIMIZED, "false" },
        { AUDIO_MUTE_USER, "true" },
        { AUDIO_MUTE_USER | AUDIO_MUTE_FOCUS | AUDIO_MUTE_MINIMIZED, "true" },
    };
    open_ui("# x\n", W, H);
    g_ui.host.mute_sources = on_mute;
    settings_goto(&g_ui, HOST_UI_SET_MUTE);
    for (int i = 0; i < 5; i++) {
        char buf[32];
        g_mute_sources = look[i].sources;
        set(HOST_UI_SET_MUTE, look[i].mute, HOST_UI_SRC_PREFS);
        host_pages_invalidate(&g_ui.pages);
        memset(img[i], 0x40, N);
        host_ui_render_rgb(&g_ui, img[i], W, H);
        CHECK(!strcmp(host_ui_setting_persist_text(&g_ui, HOST_UI_SET_MUTE, buf,
                                                   sizeof buf), look[i].mute));
    }
    CHECK(memcmp(img[0], img[1], N) != 0);
    CHECK(memcmp(img[1], img[2], N) != 0);
    CHECK(memcmp(img[3], img[4], N) == 0);
    CHECK(strcmp(get(), "# x\n") == 0);
    g_mute_sources = 0;
}

/* Shortcuts change settings the way F9 does, open or closed. */
static void test_step_setting(void)
{
    char buf[32];
    open_ui("# x\n", 640, 350);
    key(HOST_UI_KEY_F9);
    CHECK(host_ui_step_setting(&g_ui, HOST_UI_SET_VOLUME, -2) & HOST_UI_EVENT_CHANGED);
    CHECK(host_apply_volume_call.i == 90 && strstr(get(), "volume = 90\n"));
    CHECK(!strcmp(host_ui_setting_value_text(&g_ui, HOST_UI_SET_VOLUME, buf,
                                             sizeof buf), "90"));
    CHECK(!host_ui_is_open(&g_ui) && strstr(g_ui.status, "90"));
    CHECK(host_ui_step_setting(&g_ui, HOST_UI_SET_VOLUME, 50) & HOST_UI_EVENT_CHANGED);
    CHECK(host_apply_volume_call.i == 100);
    CHECK(!(host_ui_step_setting(&g_ui, HOST_UI_SET_VOLUME, 1) & HOST_UI_EVENT_CHANGED));
    CHECK(host_ui_step_setting(&g_ui, HOST_UI_SET_MUTE, 1) & HOST_UI_EVENT_CHANGED);
    CHECK(host_apply_mute_call.i == 1);

    /* An open page shows the new value and keeps its selection. */
    key(HOST_UI_KEY_F9);
    settings_goto(&g_ui, HOST_UI_SET_LIMITER);
    host_ui_step_setting(&g_ui, HOST_UI_SET_VOLUME, -1);
    CHECK(g_ui.pages.dirty && g_ui.selected == HOST_UI_SET_LIMITER);
    settings_goto(&g_ui, HOST_UI_SET_VOLUME);
    key(HOST_UI_KEY_LEFT);
    CHECK(host_apply_volume_call.i == 90);  /* F9 goes on from there */

    set(HOST_UI_SET_VOLUME, "40", HOST_UI_SRC_CLI);
    int calls = host_apply_volume_call.count;
    CHECK(!(host_ui_step_setting(&g_ui, HOST_UI_SET_VOLUME, 1) & HOST_UI_EVENT_CHANGED));
    CHECK(g_ui.status_is_error && host_apply_volume_call.count == calls);
    CHECK(strstr(get(), "volume = 90\n") != NULL);
    CHECK(!(host_ui_step_setting(&g_ui, HOST_UI_SET_COUNT, 1) & HOST_UI_EVENT_CHANGED));
}

/* The restart prompt is unchanged and separate from the reset one. */
static void test_restart(void)
{
    sample();
    settings_goto(&g_ui, HOST_UI_ROW_RESTART);
    key(HOST_UI_KEY_ENTER);
    CHECK(g_ui.mode == 2 && logged("[UI] restart_confirm"));
    key(HOST_UI_KEY_ESCAPE);
    CHECK(logged("[UI] restart_cancelled") && !g_ui.restart_requested);
    CHECK(confirm() & HOST_UI_EVENT_RESTART_REQUESTED);
    CHECK(strcmp(get(), SAMPLE) == 0);
}

/* Each tab, each dialog and each selection draws something different. */
static void test_drawing(void)
{
    enum { W = 640, H = 350, N = W * H * 3 };
    static uint8_t a[N], b[N];
    sample();
    memset(a, 0x40, N);
    host_ui_render_rgb(&g_ui, a, W, H);
    for (int tab = 1; tab < HOST_TAB_COUNT; tab++) {
        memcpy(b, a, N);
        key(HOST_UI_KEY_TAB);
        memset(a, 0x40, N);
        CHECK(host_ui_render_rgb(&g_ui, a, W, H) == 1);
        CHECKF(memcmp(a, b, N) != 0, "tab %d looks different", tab);
    }
    int modes[2] = { HOST_UI_ROW_RESTART, HOST_UI_ROW_RESET_ALL };
    for (int i = 0; i < 2; i++) {
        settings_goto(&g_ui, modes[i]);
        key(HOST_UI_KEY_ENTER);
        CHECK(g_ui.mode == 2);
        memset(i ? b : a, 0x40, N);
        host_ui_render_rgb(&g_ui, i ? b : a, W, H);
        key(HOST_UI_KEY_ESCAPE);
    }
    CHECK(memcmp(a, b, N) != 0);
}

static void test_speech(void)
{
    open_ui("# x\n", 640, 350);
    SPEAKS(&g_ui.pages, HOST_UI_PAGE_SETTINGS, "Lovelock Settings|Display, tab|Scale, choice, auto|Using the default||Tab next tab");
    CHECK(settings_goto(&g_ui, HOST_UI_SET_PALETTE));
    SPEAKS(&g_ui.pages, HOST_UI_PAGE_SETTINGS, "Lovelock Settings|Picture, tab|Colours, choice, original|Sets for colour blindness");
}

int main(void)
{
    test_keyboard();
    test_undimmed();
    test_palette_preview();
    test_menu();
    test_mouse(640, 350);
    test_mouse(320, 200);
    test_mouse(1920, 1080);
    test_reset_tab();
    test_reset_locked();
    test_reset_hidden();
    test_reset_hidden_count();
    test_reset_failures();
    test_reset_session();
    test_reset_session_hidden();
    test_device_volume();
    test_device_volume_reset();
    test_safe_mode();
    test_clipboard_on_every_tab();
    test_audio_tab();
    test_silent_note();
    test_step_setting();
    test_restart();
    test_drawing();
    test_speech();
    remove(PREFS);
    return ht_finish("settings_tabs");
}
