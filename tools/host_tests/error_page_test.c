/*
 * error_page_test.c - recorded errors, the error page and the window-free part
 * of the pre-boot page host (issue #27).
 *
 * host-test-sources: src/recomp/host/host_error.c src/recomp/host/page_error.c
 * host-test-sources: src/recomp/host/preboot.c src/recomp/host/host_pages.c
 * host-test-sources: src/recomp/host/host_widgets.c src/recomp/host/host_text.c
 * host-test-sources: src/recomp/host/host_clipboard.c src/recomp/host/host_dpi.c
 * host-test-sources: src/recomp/host/host_path.c
 * host-test-sources: src/recomp/host/host_speech.c src/recomp/host/host_osd.c
 */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "host_test.h"
#include "speaks.h"
#include "layout_audit.h"
#include "recomp/host/page_error.h"
#include "recomp/host/preboot.h"

#define W 640
#define H 350
#define ALL ((1u << HOST_ERR_ACT_COUNT) - 1)

static HostPages g_pages;
static PageError g_page;
static int g_acts, g_closed, g_answer;
static HostErrorAction g_last;

static int act(void *user, HostErrorAction a, char *msg, size_t n)
{
    (void)user;
    g_acts++;
    g_last = a;
    if (g_answer < 1) snprintf(msg, n, g_answer ? "It failed" : "Done");
    return g_answer;
}

static void closed(void *user) { (void)user; g_closed++; }

static void show(HostErrorCode code, unsigned actions)
{
    PageErrorHost host = { NULL, act, closed, NULL };
    host_pages_init(&g_pages, NULL);
    page_error_free(&g_page);
    CHECK(page_error_init(&g_page, &host, &g_pages) == 0);
    host_error_clear();
    host_error_report(code, "some/where.txt", "It broke");
    g_acts = g_closed = 0;
    CHECK(page_error_open(&g_page, actions, NULL) == 0);
    CHECK(host_pages_is_open(&g_pages, HOST_PAGE_ERROR));
}

static PrebootResult run(const char *script)
{
    return preboot_run_script(&g_pages, &script, W, H);
}

static int has(void *user, const char *text) { return strstr((const char *)user, text) != NULL; }

static void test_records(void)
{
    char text[4096];
    const char *line = NULL;
    host_error_clear();
    CHECK(host_error_primary() == NULL);
    host_error_report(HOST_ERR_BACKUP, "b", "backup");
    host_error_report(HOST_ERR_SAVE, "s", "save %d", 7);
    host_error_report(HOST_ERR_SAVE, "s", "save %d", 7);
    CHECK(host_error_count() == 2 && host_error_total() == 2);
    CHECK(host_error_primary()->code == HOST_ERR_SAVE);
    CHECK(!strcmp(host_error_primary()->cause, "save 7"));
    /* A relative path becomes absolute. */
    CHECK(strlen(host_error_primary()->path) > 2);

    /* Shown once: the same failure is not recorded again, not even while the
     * page still shows it.  Another cause or folder is, and so is the same one
     * after a save there has worked. */
    host_error_mark_shown();
    host_error_report(HOST_ERR_BACKUP, "b", "backup of another save");
    CHECK(host_error_count() == 2 && host_error_total() == 2);
    host_error_clear();
    host_error_report(HOST_ERR_SAVE, "s", "save %d", 7);
    host_error_report(HOST_ERR_BACKUP, "b", "backup");
    CHECK(host_error_count() == 0 && host_error_total() == 0);
    host_error_report(HOST_ERR_SAVE, "s", "save %d", 8);
    host_error_report(HOST_ERR_SAVE, "s2", "save %d", 7);
    host_error_report(HOST_ERR_BACKUP, "b2", "backup");
    CHECK(host_error_count() == 3);
    host_error_clear();
    host_error_resolved(HOST_ERR_SAVE, "s");
    host_error_report(HOST_ERR_BACKUP, "b", "backup");
    host_error_report(HOST_ERR_SAVE, "s", "save %d", 7);
    CHECK(host_error_count() == 1 && host_error_primary()->code == HOST_ERR_SAVE);

    /* Paths are UTF-8; native text is converted, even if it looks like UTF-8. */
    host_error_clear();
    host_error_report(HOST_ERR_SAVE, "\xE5\x9C\xB0/a", "in \xE5\x9C\xB0");
    CHECK(strstr(host_error_get(0)->path, "\xE5\x9C\xB0") != NULL);
    CHECK(!strcmp(host_error_get(0)->cause, "in \xE5\x9C\xB0"));
#ifdef _WIN32
    {
        char want[16];
        host_error_report_native(HOST_ERR_PREFS, "\xCD\xA8/a", "in \xCD\xA8");
        CHECK(host_path_from_native("\xCD\xA8", want, sizeof want));
        CHECK(strstr(host_error_get(1)->path, want) != NULL);
        CHECK(!strcmp(host_error_get(1)->cause + 3, want));
    }
#endif
    /* The longest path does not push the reason out. */
    {
        static char big[HOST_PATH_MAX], all[HOST_ERR_DETAILS_MAX];
        memset(big, 'p', sizeof big - 1);
        big[0] = '/';
        host_error_clear();
        for (int i = 0; i < HOST_ERROR_MAX; i++)
            host_error_report(HOST_ERR_SAVE, big, "Cannot save '%s': reason %d", big, i);
        CHECK(host_error_count() == HOST_ERROR_MAX);
        CHECK(strstr(host_error_get(0)->cause, "': reason 0") != NULL);
        host_error_format_details(all, sizeof all, "1.2", "The note");
        CHECK(strstr(all, "': reason 15") != NULL && strstr(all, "The note") != NULL);
    }

    /* The console tag goes, the sentence starts with a capital. */
    host_error_clear();
    host_error_print(HOST_ERR_GAME_FILE_BAD, "x", "[RES] ERROR: index is bad\n");
    host_error_print(HOST_ERR_KEYMAP, "keys.txt", "error: keys.txt:3: bad\n");
    CHECK(!strcmp(host_error_get(0)->cause, "Index is bad"));
    CHECK(!strcmp(host_error_get(1)->cause, "keys.txt:3: bad"));

    host_error_clear();
    for (int i = 0; i < HOST_ERROR_MAX + 3; i++)
        host_error_report(HOST_ERR_GAME_FILE_MISSING, "f", "file %d", i);
    CHECK(host_error_count() == HOST_ERROR_MAX);
    CHECK(host_error_total() == HOST_ERROR_MAX + 3);
    host_error_format_details(text, sizeof text, "1.2", "A note");
    CHECK(strstr(text, "Lovelock 1.2\n") == text);
    CHECK(strstr(text, "Error: game-file-missing") != NULL);
    CHECK(strstr(text, "What to do: ") != NULL);
    CHECK(strstr(text, "(3 more)") != NULL && strstr(text, "A note") != NULL);
    for (size_t n = 1; n < 300; n++) {
        host_error_format_details(text, n, "1.2", NULL);
        CHECK(strlen(text) < n);
    }

    for (int c = HOST_ERR_NONE + 1; c < HOST_ERR_COUNT; c++) {
        CHECKF(host_error_name((HostErrorCode)c) && *host_error_name((HostErrorCode)c),
               "code %d has a name", c);
        CHECKF(*host_error_title((HostErrorCode)c) && *host_error_remedy((HostErrorCode)c),
               "code %d has a title and a remedy", c);
        CHECKF(host_error_actions((HostErrorCode)c) & HOST_ERR_BIT(HOST_ERR_ACT_COPY),
               "code %d can be copied", c);
    }

    CHECK(host_error_from_guest_output(has, (void *)"Bad sound mode in configuration file",
                                       &line) == HOST_ERR_CONFIG_SOUND && line);
    CHECK(host_error_from_guest_output(has, (void *)"R6000 stack overflow", &line) ==
          HOST_ERR_NONE);
}

static void test_folder(void)
{
    char dir[1024];
    CHECK(host_error_folder("no_such_dir/deeper/file.txt", dir, sizeof dir) == 0);
    CHECK(!strcmp(dir, "."));
    CHECK(host_error_folder("", dir, sizeof dir) == 0 && !strcmp(dir, "."));
    CHECK(host_error_folder("/no_such_dir/file", dir, sizeof dir) == 0 && !strcmp(dir, "/"));
    CHECK(host_error_folder("./nothing.txt", dir, sizeof dir) == 0 && !strcmp(dir, "."));
#ifdef _WIN32
    CHECK(host_error_folder("C:\\no_such_dir\\file", dir, sizeof dir) == 0 &&
          !strcmp(dir, "C:\\"));
#endif
    CHECK(host_error_folder("abcdef", dir, 4) == -1);
}

static void test_dismissal(void)
{
    /* Close has the focus, so Enter alone does nothing else. */
    static const char *const keys[] = { "key:ESC", "key:ENTER", "key:SPACE", "key:F9" };
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        show(HOST_ERR_DISPLAY, ALL);
        CHECKF(run(keys[i]) == PREBOOT_DONE && !g_acts && g_closed == 1 &&
               g_page.result == HOST_ERR_ACT_CLOSE, "%s closes the page", keys[i]);
    }
    show(HOST_ERR_DISPLAY, ALL);
    CHECK(run("close") == PREBOOT_WINDOW_CLOSED && !g_acts && g_closed == 1);
    show(HOST_ERR_DISPLAY, ALL);        /* a script that ends early */
    CHECK(run("key:TAB") == PREBOOT_WINDOW_CLOSED && g_closed == 1);

    HwRect r;
    char script[64];
    show(HOST_ERR_DISPLAY, ALL);
    CHECK(page_error_button_rect(&g_page, hw_view_for_client(W, H, 0),
                                 HOST_ERR_ACT_CLOSE, &r));
    snprintf(script, sizeof script, "click:%d:%d", r.x + r.w / 2, r.y + r.h / 2);
    CHECK(run(script) == PREBOOT_DONE && !g_acts && g_closed == 1);
}

static void test_actions(void)
{
    show(HOST_ERR_DISPLAY, ALL);
    g_answer = 0;                       /* stays open and says so */
    CHECK(run("key:TAB;key:ENTER;close") == PREBOOT_WINDOW_CLOSED);
    CHECK(g_acts == 1 && g_last == HOST_ERR_ACT_COPY);
    CHECK(!strcmp(g_page.status, "Done") && !g_page.status_is_error);
    show(HOST_ERR_DISPLAY, ALL);
    g_answer = -1;
    run("key:COPY");
    CHECK(g_acts == 1 && g_last == HOST_ERR_ACT_COPY && g_page.status_is_error);
    CHECK(g_page.focus == HOST_ERR_ACT_CLOSE);  /* a shortcut does not move it */

    g_answer = 1;                       /* done: the page closes */
    for (int a = 0; a < HOST_ERR_ACT_CLOSE; a++) {
        HwRect r;
        char script[64];
        show(HOST_ERR_DISPLAY, ALL);
        CHECK(page_error_button_rect(&g_page, hw_view_for_client(W, H, 0),
                                     (HostErrorAction)a, &r));
        snprintf(script, sizeof script, "click:%d:%d", r.x + 2, r.y + 2);
        CHECKF(run(script) == PREBOOT_DONE && g_acts == 1 &&
               (int)g_last == a && (int)g_page.result == a, "button %d", a);
    }
    /* Hidden actions have no button and no shortcut. */
    HwRect r;
    show(HOST_ERR_DISPLAY, 0);
    CHECK(!page_error_button_rect(&g_page, hw_view_for_client(W, H, 0),
                                  HOST_ERR_ACT_COPY, &r));
    run("key:COPY;key:TAB;key:ENTER");
    CHECK(g_acts == 0);
}

static int inside(HwRect r, HwView v)
{
    return r.x >= 0 && r.y >= 0 && r.x + r.w <= v.w && r.y + r.h <= v.h;
}

static void test_layout(void)
{
    static const int size[][2] = { { 320, 200 }, { 640, 350 }, { 640, 200 },
                                   { 1280, 700 }, { 1920, 1080 } };
    HwSurface s = { 0 };
    for (size_t i = 0; i < sizeof size / sizeof size[0]; i++)
        for (int code = 1; code < HOST_ERR_COUNT; code++) {
            HwView v = hw_view_for_client(size[i][0], size[i][1], 0);
            show((HostErrorCode)code, ALL);
            for (int a = 0; a < HOST_ERR_ACT_COUNT; a++) {
                HwRect r, o;
                CHECK(page_error_button_rect(&g_page, v, (HostErrorAction)a, &r));
                CHECKF(inside(r, v), "%dx%d code %d button %d fits", size[i][0],
                       size[i][1], code, a);
                for (int b = 0; b < a; b++) {
                    page_error_button_rect(&g_page, v, (HostErrorAction)b, &o);
                    o = hw_rect_intersect(r, o);
                    CHECK(o.w <= 0 || o.h <= 0);
                }
            }
            host_pages_set_client(&g_pages, size[i][0], size[i][1]);
            CHECK(host_pages_render(&g_pages, &s) == 1);
            if (!i) layout_check(&g_pages, "error");
        }
    hw_surface_free(&s);

    /* A long list scrolls and the keys reach its end. */
    show(HOST_ERR_GAME_FILE_MISSING, ALL);
    for (int i = 0; i < 30; i++)
        host_error_report(HOST_ERR_GAME_FILE_MISSING, "f", "Missing file number %d", i);
    CHECK(page_error_open(&g_page, ALL, "A note") == 0);
    run("key:END;close");
    CHECK(g_page.scroll.offset > 0);
}

static void set_env(const char *name, const char *value)
{
#ifdef _WIN32
    _putenv_s(name, value);
#else
    if (*value) setenv(name, value, 1);
    else unsetenv(name);
#endif
}

static void count(void *user) { ++*(int *)user; }

/* What a setup page needs: ticks, and one script for several pages. */
static void test_page_host(void)
{
    const char *at = "tick;key:ESC;tick;tick;key:ENTER";
    int ticks = 0;
    preboot_set_tick(count, &ticks);
    show(HOST_ERR_DISPLAY, ALL);
    CHECK(preboot_run_script(&g_pages, &at, W, H) == PREBOOT_DONE && ticks == 1);
    show(HOST_ERR_DISPLAY, ALL);
    CHECK(preboot_run_script(&g_pages, &at, W, H) == PREBOOT_DONE && ticks == 3 && !*at);
    preboot_set_tick(NULL, NULL);

    set_env("SIMEARTH_PREBOOT_SCRIPT", "key:ESC;close");
    show(HOST_ERR_DISPLAY, ALL);
    CHECK(preboot_run(&g_pages, "t") == PREBOOT_DONE);
    show(HOST_ERR_DISPLAY, ALL);
    CHECK(preboot_run(&g_pages, "t") == PREBOOT_WINDOW_CLOSED);
    CHECK(host_clipboard() == NULL);    /* put back */
    set_env("SIMEARTH_PREBOOT_SCRIPT", "");
}

/* Only asks; nothing is opened. */
static void test_automated(void)
{
    static const char *const vars[] = {
        "SIMEARTH_WATCHDOG", "SIMEARTH_UI_SCRIPT", "SIMEARTH_KEYS",
        "SIMEARTH_KEY_SCRIPT", "SIMEARTH_MOUSE_SCRIPT", "SIMEARTH_WHEEL_SCRIPT" };
    int plain = preboot_available();
#ifdef _WIN32
    CHECK(plain);
#endif
    set_env("SIMEARTH_WATCHDOG", "0");          /* no limit */
    CHECK(preboot_available() == plain);
    for (size_t i = 0; i < sizeof vars / sizeof vars[0]; i++) {
        set_env(vars[i], "5");
        CHECKF(!preboot_available(), "%s stops the window", vars[i]);
        set_env("SIMEARTH_PREBOOT_SCRIPT", "close");
        CHECKF(preboot_available(), "a page script wins over %s", vars[i]);
        set_env("SIMEARTH_PREBOOT_SCRIPT", "");
        set_env(vars[i], "");
    }
}

static void test_headless(void)
{
#ifdef _WIN32
    _putenv_s("SIMEARTH_HEADLESS", "1");
    _putenv_s("SIMEARTH_PREBOOT_SCRIPT", "");
#else
    setenv("SIMEARTH_HEADLESS", "1", 1);
    unsetenv("SIMEARTH_PREBOOT_SCRIPT");
#endif
    show(HOST_ERR_DISPLAY, ALL);
    CHECK(!preboot_available());
    CHECK(preboot_run(&g_pages, "t") == PREBOOT_UNAVAILABLE);
    CHECK(host_pages_visible(&g_pages) && !g_closed);
    CHECK(preboot_message_box("t", "t") == -1);
}

static void test_speech(void)
{
    show(HOST_ERR_DISPLAY, ALL);
    SPEAKS(&g_pages, HOST_PAGE_ERROR, "could not be opened|Close, button|It broke|update your graphics driver|Esc");
}

int main(void)
{
    test_records();
    test_folder();
    test_dismissal();
    test_actions();
    test_layout();
    test_page_host();
    test_automated();
    test_speech();
    test_headless();
    page_error_free(&g_page);
    return ht_finish("error_page_test");
}
