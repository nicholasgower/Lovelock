/*
 * page_saves_test.c - the Saved planets page by keyboard and mouse (issue #34).
 *
 * host-test-sources: src/recomp/host/page_saves.c src/recomp/host/save_catalog.c
 * host-test-sources: src/recomp/host/save_backup.c src/recomp/host/save_restore.c
 * host-test-sources: src/recomp/host/save_index.c
 * host-test-sources: src/recomp/host/save_txn.c src/recomp/host/host_error.c
 * host-test-sources: src/recomp/host/save_files.c src/recomp/host/save_paths.c
 * host-test-sources: src/recomp/host/save_sync.c src/recomp/host/export_file.c
 * host-test-sources: src/recomp/host/host_path.c src/recomp/host/host_text.c
 * host-test-sources: src/recomp/host/pla_file.c src/recomp/host/guest_state.c
 * host-test-sources: src/recomp/host/map_palette.c src/recomp/host/host_pages.c
 * host-test-sources: src/recomp/host/host_widgets.c src/recomp/host/host_clipboard.c
 * host-test-sources: src/recomp/host/host_speech.c src/recomp/host/host_osd.c
 */
#ifndef _WIN32
#define _XOPEN_SOURCE 700
#endif
#include "save_fixture.h"
#include "speaks.h"
#include "layout_audit.h"
#include "recomp/host/save_paths.h"
#include "recomp/host/page_saves.h"
#include "recomp/host/save_backup.h"

static HostPages g_pages;
static HwSurface g_surface;
static char g_loaded[HOST_PATH_MAX], g_label[300], g_current[HOST_PATH_MAX];
static char g_revealed[HOST_PATH_MAX];
static int g_open_in_load, g_trashes;
static SaveTrashResult g_trash_says;

static const char *current(void *u) { (void)u; return g_current; }
static void load(void *u, const char *path, const char *label)
{
    (void)u;
    snprintf(g_loaded, sizeof g_loaded, "%s", path);
    snprintf(g_label, sizeof g_label, "%s", label);
    g_open_in_load = host_pages_modal_open(&g_pages);
}
static int reveal(void *u, const char *path, char *err, size_t n)
{
    (void)u; (void)err; (void)n;
    snprintf(g_revealed, sizeof g_revealed, "%s", path);
    return 0;
}
static SaveTrashResult trash(void *u, const char *path, char *err, size_t n)
{
    (void)u;
    g_trashes++;
    snprintf(err, n, "The trash is full.");
    if (g_trash_says == SAVE_TRASH_DONE) host_remove(path);
    return g_trash_says;
}

static void key(HostUiKey k) { host_pages_key(&g_pages, k, 0); }
static void keys(HostUiKey k, int n) { while (n--) key(k); }
static void type(const char *s) { while (*s) host_pages_char(&g_pages, (uint8_t)*s++); }
/* A real key press of the space bar sends both. */
static void space(void) { key(HOST_UI_KEY_SPACE); host_pages_char(&g_pages, ' '); }

static void click(HwRect r)
{
    host_pages_mouse(&g_pages, HW_MOUSE_DOWN, r.x + r.w / 2, r.y + r.h / 2, 0, 0);
    host_pages_mouse(&g_pages, HW_MOUSE_UP, r.x + r.w / 2, r.y + r.h / 2, 0, 0);
}
static void click_area(SavesArea a)
{
    HwRect r;
    CHECKF(host_saves_area_rect(a, &r), "button %d is not visible", a);
    click(r);
}

static void draw(void)
{
    /* Names of planets and files; the side panel wraps them. */
    static const char *const data[] = { ".pla", "Slot ", NULL };
    CHECK(host_pages_render(&g_pages, &g_surface) == 1);
    la_data = data;
    layout_check(&g_pages, "saved planets");
}

static void start(int w, int h)
{
    static const HostSavesHost host = { NULL, "game", current, load, reveal, trash,
                                        NULL, NULL };
    host_pages_init(&g_pages, NULL);
    host_pages_set_client(&g_pages, w, h);
    CHECK(host_saves_register(&g_pages, &host) == 0);
    host_pages_open(&g_pages, HOST_PAGE_SAVES);
    for (int i = 0; i < 20; i++) host_saves_poll();
    g_loaded[0] = g_revealed[0] = '\0';
    g_trashes = 0;
    g_trash_says = SAVE_TRASH_DONE;
}

static int is_open(void) { return host_pages_is_open(&g_pages, HOST_PAGE_SAVES); }
static const char *name(int row)
{
    const SaveEntry *e = host_saves_row(row);
    return e ? host_path_base(e->path) : "";
}
static const char *chosen(void)
{
    const SaveEntry *e = host_saves_selected();
    return e ? host_path_base(e->path) : "";
}

static void files(void)
{
    host_mkdir("game"); host_mkdir("work"); host_mkdir("work/quick");
    host_mkdir("work/backups"); host_mkdir("work/autosaves");
    sf_planet("Terra", 4500);
    CHECK(sf_write("alpha.pla", PLA_FILE_SIZE, 1700000300));
    sf_planet("Ares", 100);
    CHECK(sf_write("Beta.pla", PLA_FILE_SIZE, 1700000200));
    CHECK(sf_write("work/quick/slot_1.pla", PLA_FILE_SIZE, 1700000000));
    CHECK(sf_write("work/backups/alpha_20260102-030405-006-001.pla", PLA_FILE_SIZE, 0));
    CHECK(sf_write("gamma.pla", 1000, 1700000100));
}

static void test_browse(void)
{
    start(640, 350);
    CHECK(host_saves_count() == 3 && host_saves_tab() == SAVE_KIND_PLANET);
    CHECK(!strcmp(name(0), "alpha.pla") && !strcmp(name(2), "gamma.pla"));
    CHECK(!strcmp(chosen(), "alpha.pla"));
    draw();
    SPEAKS(&g_pages, HOST_PAGE_SAVES, "Saved planets|Planets, tab|alpha.pla|Terra|Enter load");

    key(HOST_UI_KEY_UP);                                    /* wraps */
    CHECK(!strcmp(chosen(), "gamma.pla"));
    key(HOST_UI_KEY_ENTER);                                 /* damaged */
    CHECK(is_open() && !g_loaded[0] && strstr(host_saves_message(), "incomplete"));
    draw();
    key(HOST_UI_KEY_HOME);
    space();
    CHECK(is_open() && !g_loaded[0]);
    key(HOST_UI_KEY_ENTER);
    CHECK(!is_open() && !strcmp(g_loaded, "alpha.pla") && !strcmp(g_label, "alpha.pla"));
    CHECK(g_open_in_load);          /* queued before the pages let time run again */

    start(640, 350);
    key(HOST_UI_KEY_RIGHT);
    CHECK(host_saves_tab() == SAVE_KIND_QUICK && host_saves_count() == 1);
    key(HOST_UI_KEY_ENTER);
    CHECK(!strcmp(g_loaded, "work/quick/slot_1.pla") && !strcmp(g_label, "Slot 1"));

    start(640, 350);
    keys(HOST_UI_KEY_RIGHT, 2);
    CHECK(host_saves_tab() == SAVE_KIND_AUTOSAVE && !host_saves_selected());
    draw();
    keys(HOST_UI_KEY_DOWN, 1);
    key(HOST_UI_KEY_ENTER);
    key(HOST_UI_KEY_DELETE);
    CHECK(is_open() && !host_saves_asking());
    key(HOST_UI_KEY_RIGHT);
    CHECK(host_saves_tab() == SAVE_KIND_BACKUP && host_saves_count() == 1);
    key(HOST_UI_KEY_ESCAPE);
    CHECK(!is_open());
}

static void test_search_and_sort(void)
{
    start(640, 350);
    type("ARES");                                           /* the planet's name */
    CHECK(host_saves_count() == 1 && !strcmp(chosen(), "Beta.pla"));
    type(" bet");
    CHECK(host_saves_count() == 1);
    type("x");
    CHECK(host_saves_count() == 0 && !host_saves_selected());
    draw();
    key(HOST_UI_KEY_ESCAPE);                                /* clears it first */
    CHECK(is_open() && host_saves_count() == 3);
    type("modern");                                         /* the planet's type */
    CHECK(host_saves_count() == 2);
    key(HOST_UI_KEY_ENTER);                                 /* to the list */
    CHECK(is_open() && !g_loaded[0]);
    key(HOST_UI_KEY_ENTER);
    CHECK(!strcmp(g_loaded, "alpha.pla"));

    start(640, 350);
    click_area(SAVES_SORT);
    CHECK(!strcmp(name(0), "alpha.pla") && !strcmp(name(1), "Beta.pla"));
    click_area(SAVES_SORT);
    CHECK(!strcmp(name(0), "Beta.pla") && !strcmp(name(1), "alpha.pla"));
    CHECK(!strcmp(chosen(), "alpha.pla"));                  /* kept */
    click_area(SAVES_SORT);
}

static void test_copy_and_rename(void)
{
    start(640, 350);
    click_area(SAVES_COPY);
    CHECKF(!strcmp(chosen(), "alpha (2).pla"), "copy '%s'", chosen());
    CHECK(strstr(host_saves_message(), "alpha (2).pla") && host_saves_count() == 4);
    CHECK(host_saves_selected()->kind == SAVE_KIND_PLANET);

    click_area(SAVES_RENAME);
    CHECK(host_saves_asking() == SAVES_ASK_NAME);
    draw();
    type("Beta");
    key(HOST_UI_KEY_ENTER);                                 /* taken */
    CHECK(host_saves_asking() == SAVES_ASK_NAME && strstr(host_saves_message(), "already"));
    draw();
    type(" two");
    key(HOST_UI_KEY_ENTER);
    CHECK(!host_saves_asking() && !strcmp(chosen(), "Beta two.pla"));
    sf_planet("Terra", 4500);
    CHECK(sf_same("Beta two.pla", PLA_FILE_SIZE) && !sf_there("alpha (2).pla") &&
          sf_there("Beta.pla"));

    /* By keyboard, where the space that presses the button is not typed. */
    key(HOST_UI_KEY_HOME);
    for (int i = 0; i < host_saves_count() && strcmp(chosen(), "Beta two.pla"); i++)
        key(HOST_UI_KEY_DOWN);
    keys(HOST_UI_KEY_TAB, SAVES_RENAME);
    space();
    CHECK(host_saves_asking() == SAVES_ASK_NAME);
    key(HOST_UI_KEY_ENTER);
    CHECK(sf_there("Beta two.pla"));
    space();
    key(HOST_UI_KEY_ESCAPE);
    CHECK(!host_saves_asking() && is_open());

    /* The file being played keeps its name, or Save would bring the old one back. */
    strcpy(g_current, "Beta two.pla");
    key(HOST_UI_KEY_ENTER);
    CHECK(!host_saves_asking() && strstr(host_saves_message(), "playing"));
    draw();
    g_current[0] = '\0';

    /* A quick save cannot be renamed, but copied under its planet's name. */
    start(640, 350);
    key(HOST_UI_KEY_RIGHT);
    click_area(SAVES_RENAME);
    CHECK(!host_saves_asking() && host_saves_message()[0]);
    draw();
    click_area(SAVES_COPY);
    CHECK(host_saves_tab() == SAVE_KIND_PLANET && !strcmp(chosen(), "Ares.pla"));
    CHECK(sf_there("work/quick/slot_1.pla"));
}

static void test_remove(void)
{
    HwRect r;
    start(640, 350);
    type("ares.pla");
    key(HOST_UI_KEY_ENTER);
    key(HOST_UI_KEY_DELETE);
    CHECK(host_saves_asking() == SAVES_ASK_TRASH);
    draw();
    key(HOST_UI_KEY_ENTER);                                 /* Cancel is first */
    CHECK(!host_saves_asking() && !g_trashes && sf_there("Ares.pla"));
    key(HOST_UI_KEY_DELETE);
    key(HOST_UI_KEY_ESCAPE);
    CHECK(is_open() && !g_trashes);

    /* A double-click on the button does not answer the question. */
    host_pages_tick(&g_pages, 10000);
    click_area(SAVES_TRASH);
    CHECK(host_saves_answer_rect(1, &r));
    click(r);
    CHECK(host_saves_asking() == SAVES_ASK_TRASH && !g_trashes);
    host_pages_tick(&g_pages, 11000);
    g_trash_says = SAVE_TRASH_FAILED;
    click(r);
    CHECK(!host_saves_asking() && g_trashes == 1 && sf_there("Ares.pla"));
    CHECK(strstr(host_saves_message(), "full"));
    draw();

    /* Without a trash it asks again before anything is lost. */
    g_trash_says = SAVE_TRASH_NONE;
    key(HOST_UI_KEY_DELETE);
    key(HOST_UI_KEY_TAB);
    key(HOST_UI_KEY_ENTER);
    CHECK(host_saves_asking() == SAVES_ASK_DELETE && sf_there("Ares.pla"));
    draw();
    key(HOST_UI_KEY_ENTER);
    CHECK(!host_saves_asking() && sf_there("Ares.pla"));
    key(HOST_UI_KEY_DELETE);
    key(HOST_UI_KEY_RIGHT);
    space();
    CHECK(host_saves_asking() == SAVES_ASK_DELETE);
    key(HOST_UI_KEY_RIGHT);
    space();
    CHECK(!host_saves_asking() && !sf_there("Ares.pla") && host_saves_count() == 0);

    /* The selection goes to a neighbor, and a file that went away is no trouble. */
    start(640, 350);
    g_trash_says = SAVE_TRASH_DONE;
    int n = host_saves_count();
    const char *want = name(1);
    char next[100];
    snprintf(next, sizeof next, "%s", want);
    key(HOST_UI_KEY_DELETE);
    key(HOST_UI_KEY_TAB);
    key(HOST_UI_KEY_ENTER);
    CHECK(host_saves_count() == n - 1 && !strcmp(chosen(), next));
    host_remove(chosen());
    key(HOST_UI_KEY_DELETE);
    key(HOST_UI_KEY_TAB);
    key(HOST_UI_KEY_ENTER);
    CHECK(strstr(host_saves_message(), "no longer") && host_saves_count() == n - 2);
    draw();

    click_area(SAVES_REVEAL);
    CHECK(host_path_is_rooted(g_revealed) && !strcmp(host_path_base(g_revealed), chosen()));
}

static void set_env(const char *name, const char *value)
{
#ifdef _WIN32
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
}

static int listed(const char *text)     /* backups with this in their path */
{
    int n = 0;
    for (int i = 0; i < host_saves_count(); i++)
        n += strstr(host_saves_row(i)->path, text) != NULL;
    return n;
}

static void test_restore(void)
{
    char err[300];
    HwRect r;
    set_env("SIMEARTH_BACKUP_DIR", "kept");
    host_mkdir("kept");
    sf_planet("Before", 100);
    CHECK(sf_write("rest.pla", PLA_FILE_SIZE, 0));
    CHECK(save_backup_make("rest.pla", "game", NULL, err, sizeof err));
    sf_planet("After", 200);
    CHECK(sf_write("rest.pla", PLA_FILE_SIZE, 0));
    CHECK(sf_write("kept/older_20200102-030405-006-001.pla", PLA_FILE_SIZE, 0));
    CHECK(sf_write("kept/cut_20190102-030405-006-001.pla", 900, 0));

    /* Newest first by when they were made, not by the date of the file. */
    start(640, 350);
    keys(HOST_UI_KEY_LEFT, 1);
    CHECK(host_saves_tab() == SAVE_KIND_BACKUP && host_saves_count() == 3);
    CHECK(strstr(name(0), "rest_") && strstr(name(1), "older_") && strstr(name(2), "cut_"));
    draw();
    SPEAKS(&g_pages, HOST_PAGE_SAVES, "Saved planets|Backups, tab|rest.pla|Before||"
           "Backup of rest.pla|Made |A save replaced it|From: ");

    /* Damaged: says why instead of offering it. */
    key(HOST_UI_KEY_END);
    draw();
    click_area(SAVES_COPY);
    CHECK(!host_saves_asking() && strstr(host_saves_message(), "incomplete"));
    draw();
    SPEAKS(&g_pages, HOST_PAGE_SAVES, "Saved planets|Restore, button|incomplete");
    click_area(SAVES_LOAD);
    CHECK(is_open() && !g_loaded[0]);

    /* Cancel is first when a file would be replaced. */
    key(HOST_UI_KEY_HOME);
    keys(HOST_UI_KEY_TAB, 1);
    click_area(SAVES_COPY);
    CHECK(host_saves_asking() == SAVES_ASK_RESTORE);
    for (int i = 0; i < 3; i++) CHECK(host_saves_answer_rect(i, &r));
    draw();
    SPEAKS(&g_pages, HOST_PAGE_SAVES, "Restore and load?|Cancel, button|Put it back: |rest.pla|"
           "becomes a backup first|New file: a copy");
    key(HOST_UI_KEY_LEFT);
    draw();
    SPEAKS(&g_pages, HOST_PAGE_SAVES, "Restore and load?|New file, button");
    key(HOST_UI_KEY_LEFT);
    draw();
    SPEAKS(&g_pages, HOST_PAGE_SAVES, "Restore and load?|Put it back, button");
    keys(HOST_UI_KEY_RIGHT, 2);
    key(HOST_UI_KEY_ENTER);
    CHECK(!host_saves_asking() && is_open() && sf_same("rest.pla", PLA_FILE_SIZE));

    /* Put it back: replaced, kept as a backup, and loaded. */
    space();
    keys(HOST_UI_KEY_LEFT, 2);
    key(HOST_UI_KEY_ENTER);
    CHECK(!is_open() && !strcmp(host_path_base(g_loaded), "rest.pla") && g_open_in_load);
    CHECK(!strcmp(g_label, "rest.pla"));
    sf_planet("Before", 100);
    CHECK(sf_same("rest.pla", PLA_FILE_SIZE));
    start(640, 350);
    key(HOST_UI_KEY_LEFT);
    CHECK(host_saves_count() == 4 && listed("rest_") == 2);
    CHECK(host_saves_row(0)->why == SAVE_BACKUP_RESTORED &&
          !strcmp(host_saves_row(0)->planet, "After"));

    /* New file: nothing is replaced. */
    click_area(SAVES_COPY);
    key(HOST_UI_KEY_LEFT);
    key(HOST_UI_KEY_ENTER);
    CHECKF(!strcmp(g_loaded, "rest (2).pla"), "loaded '%.100s'", g_loaded);
    CHECK(sf_same("rest.pla", PLA_FILE_SIZE) && sf_there("rest (2).pla"));

    /* From an older Lovelock: where it came from is not known. */
    start(640, 350);
    key(HOST_UI_KEY_LEFT);
    type("older");
    click_area(SAVES_COPY);
    CHECK(host_saves_asking() && !host_saves_answer_rect(1, &r));
    draw();
    SPEAKS(&g_pages, HOST_PAGE_SAVES, "Restore and load?|New file, button|Nothing is replaced");
    key(HOST_UI_KEY_ENTER);
    CHECK(!strcmp(g_loaded, "older.pla") && sf_there("older.pla"));

    /* With a Save folder, new files go there. */
    host_mkdir("cloud");
    CHECK(save_dir_set_player("cloud"));
    start(640, 350);
    key(HOST_UI_KEY_LEFT);
    type("older");
    click_area(SAVES_COPY);
    key(HOST_UI_KEY_ENTER);
    CHECK(!strcmp(g_loaded, "cloud/older.pla") && sf_there("cloud/older.pla"));
    start(640, 350);
    key(HOST_UI_KEY_RIGHT);
    click_area(SAVES_COPY);
    CHECK(!strcmp(chosen(), "Ares.pla") && sf_there("cloud/Ares.pla"));
    CHECK(save_dir_set_player(""));

    /* It cannot be backed up, so it is not replaced and nothing is loaded. */
    start(640, 350);
    key(HOST_UI_KEY_LEFT);
    set_env("SIMEARTH_SAVE_FAULT", "backup");
    click_area(SAVES_COPY);
    host_pages_tick(&g_pages, 20000);
    CHECK(host_saves_answer_rect(1, &r));
    click(r);
    set_env("SIMEARTH_SAVE_FAULT", "");
    CHECK(is_open() && !g_loaded[0] && strstr(host_saves_message(), "Not restored"));
    draw();
    SPEAKS(&g_pages, HOST_PAGE_SAVES, "Saved planets|Backups, tab|Restore, button|"
           "Not restored|No space left on device");
    CHECK(sf_same("rest.pla", PLA_FILE_SIZE));

    /* From a folder with a long path: its end is shown, and what the buttons do. */
    char deep[HOST_PATH_MAX] = "deep";
    for (int i = 0; i < 4; i++) {
        host_mkdir(deep);
        snprintf(deep + strlen(deep), sizeof deep - strlen(deep), "/a folder number %d", i);
    }
    host_mkdir(deep);
    snprintf(deep + strlen(deep), sizeof deep - strlen(deep), "/far.pla");
    sf_planet("Far", 100);
    CHECK(sf_write(deep, PLA_FILE_SIZE, 0));
    CHECK(save_backup_make(deep, "game", NULL, err, sizeof err));
    start(640, 350);
    key(HOST_UI_KEY_LEFT);
    type("far.pla");
    CHECK(host_saves_count() == 1);
    draw();
    click_area(SAVES_COPY);
    CHECK(host_saves_asking() == SAVES_ASK_RESTORE);
    draw();
    SPEAKS(&g_pages, HOST_PAGE_SAVES, "Restore and load?|far.pla|New file: a copy");
    key(HOST_UI_KEY_ESCAPE);
    CHECK(host_remove(host_saves_selected()->path));

    /* The question fits in small windows. */
    static const int size[][2] = { { 320, 200 }, { 800, 600 } };
    for (int s = 0; s < 2; s++) {
        start(size[s][0], size[s][1]);
        key(HOST_UI_KEY_LEFT);
        click_area(SAVES_COPY);
        for (int i = 0; i < 3; i++)
            CHECK(host_saves_answer_rect(i, &r) && r.x >= 0 && r.x + r.w <= size[s][0] &&
                  r.y + r.h <= size[s][1] && r.w >= 11 * HW_FONT_W);
        draw();
        key(HOST_UI_KEY_ESCAPE);
    }

    /* Off: the empty page explains it, and backups that exist are still shown. */
    static HwSurface on, off;
    for (int i = 0; i < 2; i++) {
        set_env("SIMEARTH_BACKUP_DIR", "nothing_here");
        set_env("SIMEARTH_SAVE_BACKUPS", i ? "0" : "1");
        start(640, 350);
        key(HOST_UI_KEY_LEFT);
        CHECK(host_saves_count() == 0);
        draw();
        SPEAKS(&g_pages, HOST_PAGE_SAVES, i ? "Saved planets|Backups, tab|Save backups is off" :
               "Saved planets|Backups, tab|There are no backups yet");
        CHECK(host_pages_render(&g_pages, i ? &off : &on) == 1);
    }
    CHECK(on.w == off.w && memcmp(on.px, off.px, (size_t)on.w * on.h * sizeof on.px[0]));
    hw_surface_free(&on);
    hw_surface_free(&off);
    set_env("SIMEARTH_BACKUP_DIR", "kept");
    start(640, 350);
    key(HOST_UI_KEY_LEFT);
    CHECK(host_saves_count() == 4);
    set_env("SIMEARTH_SAVE_BACKUPS", "");
    set_env("SIMEARTH_BACKUP_DIR", "");
}

/* Every size: draws, keeps its parts apart and answers the mouse. */
static void test_sizes(void)
{
    static const int size[][2] = {
        { 320, 200 }, { 640, 350 }, { 640, 480 }, { 800, 600 }, { 1920, 1080 },
        { 200, 110 },
    };
    char path[40];
    sf_planet("Many", 4500);
    for (int i = 0; i < 30; i++) {
        snprintf(path, sizeof path, "many%02d.pla", i);
        CHECK(sf_write(path, i == 7 ? 500 : PLA_FILE_SIZE, 1700001000 + i * 60));
    }
    for (int s = 0; s < 6; s++) {
        int w = size[s][0], h = size[s][1];
        start(w, h);
        int n = host_saves_count();
        for (int view = 0; view < 2; view++) {
            HwRect r, q;
            draw();
            if (w >= 320) {
                for (int a = SAVES_SEARCH; a < SAVES_AREAS; a++) {
                    CHECKF(host_saves_area_rect((SavesArea)a, &r) && r.x >= 0 && r.y >= 0 &&
                           r.x + r.w <= w && r.y + r.h <= h, "area %d at %dx%d", a, w, h);
                    for (int b = SAVES_SEARCH; b < a; b++) {
                        host_saves_area_rect((SavesArea)b, &q);
                        q = hw_rect_intersect(q, r);
                        CHECKF(q.w <= 0 || q.h <= 0, "areas %d and %d at %d", a, b, w);
                    }
                }
                CHECK(host_saves_tab_rect(SAVE_KIND_BACKUP, &r) && r.x + r.w <= w);
            }
            for (int i = 0; i < n; i++) {               /* Right reaches every tile */
                CHECK(!strcmp(chosen(), name(i)));
                CHECKF(host_saves_row_rect(i, &r), "row %d at %dx%d", i, w, h);
                key(host_saves_grid() ? HOST_UI_KEY_RIGHT : HOST_UI_KEY_DOWN);
            }
            keys(HOST_UI_KEY_PAGE_DOWN, n);
            CHECK(!strcmp(chosen(), name(n - 1)));
            keys(HOST_UI_KEY_UP, 1);
            CHECK(strcmp(chosen(), name(n - 1)));
            keys(HOST_UI_KEY_PAGE_UP, n);
            CHECK(!strcmp(chosen(), name(0)));
            if (w < 320) break;                 /* one row fits */
            CHECK(host_saves_row_rect(1, &r));
            click(r);
            CHECK(!strcmp(chosen(), name(1)));
            click_area(SAVES_VIEW);
            CHECK(host_saves_grid() == !view);
            key(HOST_UI_KEY_HOME);
        }
        keys(HOST_UI_KEY_DELETE, 1);
        draw();
    }
}

int main(void)
{
    files();
    test_browse();
    test_search_and_sort();
    test_copy_and_rename();
    test_remove();
    test_restore();
    test_sizes();
    hw_surface_free(&g_surface);
    save_catalog_reset();
    return ht_finish("page_saves");
}
