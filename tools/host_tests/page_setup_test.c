/*
 * page_setup_test.c - the first-run setup page, dropped folders and copying old
 * saves (issue #21).
 *
 * host-test-sources: src/recomp/host/page_setup.c src/recomp/host/save_import.c
 * host-test-sources: src/recomp/host/pla_file.c
 * host-test-sources: src/recomp/host/preboot.c src/recomp/host/host_pages.c
 * host-test-sources: src/recomp/host/host_widgets.c src/recomp/host/host_text.c
 * host-test-sources: src/recomp/host/host_clipboard.c src/recomp/host/host_path.c
 * host-test-sources: src/recomp/host/save_paths.c src/recomp/host/export_file.c
 * host-test-sources: src/recomp/host/host_dpi.c
 * host-test-sources: src/recomp/host/host_speech.c src/recomp/host/host_osd.c
 */
#include "host_test.h"
#include "speaks.h"
#include "layout_audit.h"
#include "recomp/host/page_setup.h"
#include "recomp/host/pla_file.h"
#include "recomp/host/preboot.h"
#include "recomp/host/save_import.h"
#ifdef _WIN32
#include <direct.h>
#define make_dir(p) _mkdir(p)
#else
#include <sys/stat.h>
#define make_dir(p) mkdir(p, 0777)
#endif

#define W 640
#define H 350

static HostPages g_pages;
static PageSetup g_page;
static struct {
    int choose, checks, scans, finishes, finish_ok;
    PageSetupFolder what;
    char checked[1024], data[1024], saves[1024], initial[1024];
} g;

/* Folders: "good", "part" lacks SIM.OVL, "bad" has a damaged one, else empty. */
static int check(void *user, const char *game, PageSetupFile *f, char *msg, size_t n)
{
    (void)user;
    g.checks++;
    snprintf(g.checked, sizeof g.checked, "%s", game);
    int some = !strcmp(game, "good") || !strcmp(game, "part") || !strcmp(game, "bad");
    for (int i = 0; i < PAGE_SETUP_FILES; i++)
        f[i] = some ? PAGE_SETUP_FOUND : PAGE_SETUP_MISSING;
    if (!strcmp(game, "part")) f[4] = PAGE_SETUP_MISSING;
    if (!strcmp(game, "bad")) {
        f[4] = PAGE_SETUP_DAMAGED;
        snprintf(msg, n, "SIM.OVL is short");
    }
    return !strcmp(game, "good");
}

static int choose(void *user, PageSetupFolder what, const char *initial, char *out,
                  size_t outsz, char *msg, size_t msgsz)
{
    (void)user;
    snprintf(g.initial, sizeof g.initial, "%s", initial);
    g.what = what;
    switch (g.choose) {
    case 1: snprintf(out, outsz, "%s", what == PAGE_SETUP_PICK_GAME ? "good" :
                     what == PAGE_SETUP_PICK_DATA ? "my data" : "old"); return 1;
    case 0: return 0;
    default: snprintf(msg, msgsz, "No folder window"); return -1;
    }
}

static void suggest(void *user, const char *game, char *out, size_t n)
{
    (void)user;
    snprintf(out, n, "beside %s", game);
}

static int scan(void *user, const char *saves, const char *data, char *msg, size_t n)
{
    (void)user;
    g.scans++;
    snprintf(msg, n, "3 from %s to %s", saves, data);
    return 3;
}

static int finish(void *user, const char *game, const char *data, const char *saves,
                  char *msg, size_t n)
{
    (void)user;
    g.finishes++;
    CHECK(!strcmp(game, "good"));
    snprintf(g.data, sizeof g.data, "%s", data);
    snprintf(g.saves, sizeof g.saves, "%s", saves);
    if (!g.finish_ok) snprintf(msg, n, "Disk full");
    return g.finish_ok;
}

static void drop(void *user, const char *path) { page_setup_drop((PageSetup *)user, path); }

static void start(const char *data, const char *fixed)
{
    PageSetupHost host = { NULL, choose, check, suggest, scan, finish, NULL };
    memset(&g, 0, sizeof g);
    g.choose = g.finish_ok = 1;
    host_pages_init(&g_pages, NULL);
    CHECK(page_setup_init(&g_page, &host, &g_pages, "/home/me/host.ini", data, fixed) == 0);
    page_setup_open(&g_page);
    preboot_set_tick(page_setup_tick, &g_page);
    preboot_set_drop(drop, &g_page);
}

static PrebootResult run(const char *script)
{
    return preboot_run_script(&g_pages, &script, W, H);
}

/* Like run(), but the page is still open afterwards. */
static void keys(const HostUiKey *k, int n)
{
    host_pages_set_client(&g_pages, W, H);
    for (int i = 0; i < n; i++) host_pages_key(&g_pages, k[i], 0);
}
#define KEYS(...) do { \
        static const HostUiKey k[] = { __VA_ARGS__ }; \
        keys(k, (int)(sizeof k / sizeof k[0])); \
    } while (0)
#define ENTER HOST_UI_KEY_ENTER

static void text(const char *s) { while (*s) host_pages_char(&g_pages, (unsigned char)*s++); }

static void click(PageSetupItem item)
{
    HwRect r;
    HwView v = hw_view_for_client(W, H, 0);
    CHECKF(page_setup_item_rect(&g_page, v, item, &r), "item %d is shown", (int)item);
    host_pages_set_client(&g_pages, W, H);
    host_pages_mouse(&g_pages, HW_MOUSE_DOWN, r.x + r.w / 2, r.y + r.h / 2, 0, 0);
    host_pages_mouse(&g_pages, HW_MOUSE_UP, r.x + r.w / 2, r.y + r.h / 2, 0, 0);
}

static void test_flow(void)
{
    start(NULL, NULL);
    CHECK(run("key:ENTER;key:ENTER;key:ENTER") == PREBOOT_DONE);
    CHECK(g_page.done && g.finishes == 1);
    CHECK(!strcmp(g.data, "beside good") && !g.saves[0]);

    /* The same with the mouse, another save folder and old saves. */
    start(NULL, NULL);
    click(PAGE_SETUP_NEXT);                             /* disabled */
    CHECK(g_page.screen == 0);
    click(PAGE_SETUP_CHOOSE);
    click(PAGE_SETUP_NEXT);
    CHECK(g_page.screen == 1);
    click(PAGE_SETUP_SAVES);
    CHECK(g.what == PAGE_SETUP_PICK_SAVES && g.scans == 1);
    CHECK(!strcmp(g_page.save_note, "3 from old to beside good"));
    click(PAGE_SETUP_CHOOSE);
    CHECK(!strcmp(g_page.save_note, "3 from old to my data"));
    click(PAGE_SETUP_NO_SAVES);
    CHECK(!g_page.saves[0] && !g_page.save_note[0]);
    click(PAGE_SETUP_SAVES);
    click(PAGE_SETUP_BACK);
    click(PAGE_SETUP_NEXT);                             /* keeps both choices */
    click(PAGE_SETUP_NEXT);
    CHECK(g_page.done && !strcmp(g.data, "my data") && !strcmp(g.saves, "old"));
}

static void test_leaving(void)
{
    static const char *const quit[] = {
        "key:ESC", "close", "key:TAB", "key:ENTER;key:ENTER;close",
        "key:ENTER;key:ENTER;key:ESC;key:ESC",
    };
    for (size_t i = 0; i < sizeof quit / sizeof quit[0]; i++) {
        start(NULL, NULL);
        (void)run(quit[i]);
        CHECKF(!host_pages_visible(&g_pages) && !g_page.done && !g.finishes,
               "%s leaves without a change", quit[i]);
    }
    for (int second = 0; second < 2; second++) {
        start(NULL, NULL);
        if (second) KEYS(ENTER, ENTER);
        CHECK(g_page.screen == second);
        click(PAGE_SETUP_QUIT);
        CHECK(!host_pages_visible(&g_pages) && !g_page.done && !g.finishes);
    }
    start(NULL, NULL);
    KEYS(HOST_UI_KEY_F9);
    CHECK(host_pages_visible(&g_pages));
}

static void test_problems(void)
{
    start(NULL, NULL);
    CHECK(!g.checks);                                   /* nothing chosen yet */
    drop(&g_page, "part");
    CHECK(!g_page.usable && g_page.status_is_error && strstr(g_page.status, "missing: 1"));
    CHECK(g_page.file[4] == PAGE_SETUP_MISSING && g_page.file[0] == PAGE_SETUP_FOUND);
    CHECK(g_page.focus == PAGE_SETUP_CHOOSE);
    drop(&g_page, "bad");
    CHECK(!g_page.usable && !strcmp(g_page.status, "SIM.OVL is short"));
    drop(&g_page, "elsewhere");
    CHECK(strstr(g_page.status, "SIMEARTH.EXE") != NULL);
    click(PAGE_SETUP_NEXT);
    CHECK(g_page.screen == 0);
    g.choose = 0;
    click(PAGE_SETUP_CHOOSE);
    CHECK(!g_page.status[0] && !strcmp(g_page.game, "elsewhere"));
    g.choose = -1;
    click(PAGE_SETUP_CHOOSE);
    CHECK(!strcmp(g_page.status, "No folder window") && g_page.status_is_error);

    /* A failed finish stays, and can be repeated. */
    drop(&g_page, "good");
    KEYS(ENTER);
    g.finish_ok = 0;
    KEYS(ENTER);
    CHECK(host_pages_visible(&g_pages) && !g_page.done);
    CHECK(!strcmp(g_page.status, "Disk full"));
    g.finish_ok = 1;
    KEYS(ENTER);
    CHECK(g_page.done && g.finishes == 2);
}

static void test_drop(void)
{
    char longest[PAGE_SETUP_PATH + 8];
    start(NULL, NULL);
    CHECK(run("drop:good;key:ENTER;drop:old;key:TAB;key:TAB;key:TAB;key:TAB;"
              "key:ENTER") == PREBOOT_DONE);
    CHECK(g_page.done && !strcmp(g.saves, "old"));
    start(NULL, NULL);
    memset(longest, 'x', sizeof longest - 1);
    longest[sizeof longest - 1] = '\0';
    drop(&g_page, longest);
    CHECK(g_page.status_is_error && g_page.status[0] && !g_page.game[0]);
    g_page.busy = 1;                                    /* a folder window is open */
    drop(&g_page, "good");
    CHECK(!g_page.game[0]);
    g_page.busy = 0;
    host_pages_close(&g_pages, HOST_PAGE_SETUP);
    drop(&g_page, "good");
    CHECK(!g_page.game[0]);
    preboot_set_drop(NULL, NULL);
    start(NULL, NULL);
    preboot_set_drop(NULL, NULL);
    CHECK(run("drop:good;close") == PREBOOT_WINDOW_CLOSED && !g.checks);
}

static void test_typing(void)
{
    start(NULL, NULL);
    click(PAGE_SETUP_FIELD);
    text(" \"good\" ");                                 /* as Explorer copies it */
    CHECK(!g.checks);
    for (int i = 0; i < 20; i++) page_setup_tick(&g_page);
    CHECK(g.checks == 1 && !strcmp(g.checked, "good") && g_page.usable);
    text("x");
    CHECK(!g_page.usable);
    KEYS(HOST_UI_KEY_BACKSPACE, ENTER);
    CHECK(g_page.usable && g_page.focus == PAGE_SETUP_NEXT);
    /* Next right after typing looks at the new text first. */
    click(PAGE_SETUP_FIELD);
    KEYS(HOST_UI_KEY_HOME);
    text("no");
    click(PAGE_SETUP_NEXT);
    CHECK(g_page.screen == 0 && !g_page.usable);
    KEYS(HOST_UI_KEY_HOME, HOST_UI_KEY_DELETE, HOST_UI_KEY_DELETE);
    click(PAGE_SETUP_FIELD);
    KEYS(HOST_UI_KEY_HOME, HOST_UI_KEY_DELETE, HOST_UI_KEY_DELETE, ENTER, ENTER);
    CHECK(g_page.screen == 1);
    click(PAGE_SETUP_FIELD);
    text("2");
    KEYS(ENTER, ENTER);
    CHECK(g_page.done && !strcmp(g.data, "beside good2"));
}

static void test_fixed_data(void)
{
    HwRect r;
    start("fixed", "Set by --data-dir");
    KEYS(ENTER, ENTER);
    CHECK(!page_setup_item_rect(&g_page, hw_view_for_client(W, H, 0), PAGE_SETUP_CHOOSE, &r));
    click(PAGE_SETUP_FIELD);
    text("2");
    CHECK(!strcmp(g_page.data, "fixed"));
    click(PAGE_SETUP_NEXT);
    CHECK(g_page.done && !strcmp(g.data, "fixed"));
}

/* The game folder is known: one screen, and Escape leaves. */
static void test_only_saves(void)
{
    static const int size[][2] = { { 640, 350 }, { 320, 200 }, { 1920, 1080 } };
    HwRect r, o;
    HwSurface s = { 0 };
    for (int leave = 0; leave < 2; leave++) {
        start(NULL, NULL);
        host_pages_close(&g_pages, HOST_PAGE_SETUP);
        page_setup_only_saves(&g_page, "good", "Lovelock was started in your SimEarth "
                              "folder.", "There are saves in it.", "good/old");
        page_setup_open(&g_page);
        CHECK(g_page.screen == 1 && !strcmp(g_page.data, "beside good"));
        for (size_t i = 0; i < sizeof size / sizeof size[0]; i++) {
            HwView v = hw_view_for_client(size[i][0], size[i][1], 0);
            CHECK(!page_setup_item_rect(&g_page, v, PAGE_SETUP_BACK, &r));
            CHECK(page_setup_item_rect(&g_page, v, PAGE_SETUP_SAVES, &r) &&
                  page_setup_item_rect(&g_page, v, PAGE_SETUP_NEXT, &o) &&
                  r.y + r.h <= o.y);
            host_pages_set_client(&g_pages, size[i][0], size[i][1]);
            host_pages_invalidate(&g_pages);
            CHECK(host_pages_render(&g_pages, &s));
            if (!i) layout_check(&g_pages, "first-run setup");
        }
        if (leave) {
            KEYS(HOST_UI_KEY_ESCAPE);
            CHECK(!g_page.done && !g.finishes);
        } else {
            click(PAGE_SETUP_SAVES);
            CHECK(!strcmp(g.initial, "good/old") && !strcmp(g_page.saves, "old"));
            click(PAGE_SETUP_NEXT);
            CHECK(g_page.done && !strcmp(g.data, "beside good") && !strcmp(g.saves, "old"));
        }
        CHECK(!host_pages_is_open(&g_pages, HOST_PAGE_SETUP));
    }
    hw_surface_free(&s);
}

/* Buttons stay inside the window and apart, and every size can be drawn. */
static void test_layout(void)
{
    static const int size[][2] = { { 640, 350 }, { 1280, 700 }, { 320, 200 },
                                   { 1920, 1080 }, { 560, 300 }, { 700, 260 } };
    HwSurface s = { 0 };
    start(NULL, NULL);
    drop(&g_page, "good");
    for (int screen = 0; screen < 2; screen++) {
        for (size_t i = 0; i < sizeof size / sizeof size[0]; i++) {
            HwView v = hw_view_for_client(size[i][0], size[i][1], 0);
            host_pages_set_client(&g_pages, size[i][0], size[i][1]);
            host_pages_invalidate(&g_pages);
            CHECK(host_pages_render(&g_pages, &s));
            if (!i) layout_check(&g_pages, "first-run setup");
            for (int a = 0; a < PAGE_SETUP_ITEMS; a++) {
                HwRect r, o;
                if (!page_setup_item_rect(&g_page, v, (PageSetupItem)a, &r)) continue;
                CHECKF(r.x >= 0 && r.y >= 0 && r.x + r.w <= v.w && r.y + r.h <= v.h,
                       "item %d fits %dx%d", a, size[i][0], size[i][1]);
                for (int b = 0; b < a; b++)
                    if (page_setup_item_rect(&g_page, v, (PageSetupItem)b, &o)) {
                        o = hw_rect_intersect(r, o);
                        CHECKF(o.w <= 0 || o.h <= 0, "items %d and %d are apart at %dx%d",
                               a, b, size[i][0], size[i][1]);
                    }
            }
        }
        if (!screen) {
            KEYS(ENTER);
            drop(&g_page, "old");
            CHECK(g_page.screen == 1);
        }
    }
    /* A very long path pushes no button into another. */
    HwRect a, b;
    HwView v = hw_view_for_client(W, H, 0);
    memset(g_page.game, 'x', sizeof g_page.game - 1);
    CHECK(page_setup_item_rect(&g_page, v, PAGE_SETUP_SAVES, &a) &&
          page_setup_item_rect(&g_page, v, PAGE_SETUP_NEXT, &b) && a.y + a.h <= b.y);
    hw_surface_free(&s);
}

static void put(const char *path, int size, char fill)
{
    static unsigned char b[PLA_FILE_SIZE];
    memset(b, 0, sizeof b);
    memcpy(b + 0x41, "CITYMCRP", 8);
    b[PLA_FILE_SIZE - 1] = (unsigned char)fill;
    FILE *f = fopen(path, "wb");
    if (!f) exit(2);
    fwrite(b, 1, (size_t)size, f);
    fclose(f);
}

static int last_byte(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, -1, SEEK_END);
    int c = fgetc(f);
    fclose(f);
    return c;
}

static void test_import(void)
{
    SaveImport r;
    make_dir("from");
    make_dir("to");
    make_dir("from/folder.pla");
    put("from/a.pla", PLA_FILE_SIZE, 'a');
    put("from/B.PLA", PLA_FILE_SIZE, 'b');
    put("from/taken.pla", PLA_FILE_SIZE, 'n');
    put("from/short.pla", 500, 's');
    put("from/other.txt", PLA_FILE_SIZE, 'o');
    put("to/taken.pla", PLA_FILE_SIZE, 'm');
    CHECK(save_import("from", "no such folder", 0, &r) == 0);
    CHECK(r.good == 3 && r.exists == 0 && r.damaged == 1);
    CHECK(save_import("from", "to", 0, &r) == 0);
    CHECK(r.good == 2 && r.exists == 1 && r.damaged == 1 && !r.failed && r.example[0]);
    CHECK(last_byte("to/a.pla") == -1);                 /* only counted */
    CHECK(save_import("from", "to", 1, &r) == 0 && r.good == 2);
    CHECK(last_byte("to/a.pla") == 'a' && last_byte("to/B.PLA") == 'b');
    CHECK(last_byte("to/taken.pla") == 'm' && last_byte("to/short.pla") == -1);
    CHECK(last_byte("to/other.txt") == -1 && last_byte("from/taken.pla") == 'n');
    CHECK(save_import("from", "to", 1, &r) == 0 && r.good == 0 && r.exists == 3);
    CHECK(save_import("from", "no such folder", 1, &r) == 0 && r.failed == 3 && !r.good);
    CHECK(!strstr(r.failed_names, "short") && strstr(r.failed_names, "taken.pla"));
    CHECK(save_import("no such folder", "to", 1, &r) == -1);

    /* One save instead of a folder. */
    make_dir("one");
    CHECK(save_import("from/B.PLA", "one", 0, &r) == 0 && r.good == 1);
    CHECK(save_import("from/B.PLA", "one", 1, &r) == 0 && r.good == 1);
    CHECK(last_byte("one/B.PLA") == 'b' && last_byte("one/a.pla") == -1);
    CHECK(save_import("from/B.PLA", "one", 1, &r) == 0 && r.exists == 1);
    CHECK(save_import("from/short.pla", "one", 1, &r) == 0 && r.damaged == 1);

    /* Many failures: the list ends in "..." and stays in its buffer. */
    make_dir("many");
    for (int i = 0; i < 9; i++) {
        char name[64];
        snprintf(name, sizeof name, "many/planet number %d.pla", i);
        put(name, PLA_FILE_SIZE, 'x');
    }
    CHECK(save_import("many", "nowhere", 1, &r) == 0 && r.failed == 9);
    CHECK(strstr(r.failed_names, ", ...") != NULL &&
          strlen(r.failed_names) < sizeof r.failed_names);
}

static void test_speech(void)
{
    start("", NULL);
    host_pages_set_client(&g_pages, W, H);
    SPEAKS(&g_pages, HOST_PAGE_SETUP, "Set up Lovelock|Choose..., button|SimEarth for DOS|SIMEARTH_DIR");
}

int main(void)
{
    test_flow();
    test_leaving();
    test_problems();
    test_drop();
    test_typing();
    test_fixed_data();
    test_only_saves();
    test_layout();
    test_import();
    test_speech();
    return ht_finish("page_setup_test");
}
