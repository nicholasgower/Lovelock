/*
 * save_recover_test.c - noticing a run that did not end normally, choosing which
 * copies to offer, and the page that offers them (issue #33).
 *
 * host-test-sources: src/recomp/host/save_session.c src/recomp/host/save_recover.c
 * host-test-sources: src/recomp/host/page_recover.c src/recomp/host/save_archive.c
 * host-test-sources: src/recomp/host/save_index.c src/recomp/host/save_catalog.c
 * host-test-sources: src/recomp/host/save_backup.c src/recomp/host/save_paths.c
 * host-test-sources: src/recomp/host/save_sync.c src/recomp/host/export_file.c
 * host-test-sources: src/recomp/host/host_error.c src/recomp/host/host_path.c
 * host-test-sources: src/recomp/host/host_text.c src/recomp/host/pla_file.c
 * host-test-sources: src/recomp/host/guest_state.c src/recomp/host/host_pages.c
 * host-test-sources: src/recomp/host/host_widgets.c src/recomp/host/save_txn.c
 * host-test-sources: src/recomp/host/host_speech.c src/recomp/host/host_osd.c
 */
#ifndef _WIN32
#define _XOPEN_SOURCE 700
#endif
#include "save_fixture.h"
#include "speaks.h"
#include "layout_audit.h"
#include "recomp/host/page_recover.h"
#include "recomp/host/save_backup.h"
#include "recomp/host/save_catalog.h"
#include "recomp/host/save_paths.h"

#define AUTO "work/autosaves/"
#define BACK "work/backups/"
#define OLD_LOG SAVE_SESSION_DIR "/1700000000-1-1.log"
#define HEAD "lovelock-session 1\n"

static SaveRecover g_r;

static int remove_one(void *user, const char *name)
{
    char path[HOST_PATH_MAX];
    snprintf(path, sizeof path, "%s/%s", (const char *)user, name);
    CHECK(host_remove(path));
    return 0;
}

static int count_one(void *user, const char *name)
{
    (void)name;
    ++*(int *)user;
    return 0;
}

static int logs(void)
{
    int n = 0;
    (void)host_list_dir(SAVE_SESSION_DIR, count_one, &n);
    return n;
}

static void wipe(void)
{
    static char dirs[][24] = { "work/autosaves", "work/backups", SAVE_SESSION_DIR };
    for (int i = 0; i < 3; i++) (void)host_list_dir(dirs[i], remove_one, dirs[i]);
    host_remove("mars.pla");
}

static void put_log(const char *path, const char *text)
{
    FILE *f = host_fopen(path, "wb");
    CHECK(f && fwrite(text, 1, strlen(text), f) == strlen(text));
    if (f) fclose(f);
}

/* A planet named after its number, made at 1700000000 + number. */
static void copy_file(const char *path, int number)
{
    char name[20];
    snprintf(name, sizeof name, "World %d", number);
    sf_planet(name, 1000 + (uint32_t)number);
    CHECK(sf_write(path, PLA_FILE_SIZE, 1700000000 + number));
}

#define A1 "Mars_20260102-030405-006-001.pla"
#define A2 "Mars_20260102-040405-006-001.pla"
#define A3 "Mars_20260102-050405-006-001.pla"
#define B1 "mars_20260102-033405-006-001.pla"

static void copies(void)
{
    wipe();
    copy_file(AUTO A1, 1);
    copy_file(BACK B1, 2);
    copy_file(AUTO A2, 3);
    copy_file(AUTO A3, 4);
    copy_file("mars.pla", 5);
}

static int find(void) { return save_recover_find(&g_r, 0); }
static const char *name(int i) { return i < g_r.list.n ? g_r.list.items[i].name : ""; }

/* ---- the log ------------------------------------------------------------ */

static void test_log(void)
{
    SaveSessionLog l[3];
    wipe();
    CHECK(save_session_find(l, 3) == 0 && !save_session_active());
    save_session_end();
    save_session_copy("x.pla", SAVE_BACKUP_SAVED);      /* no log: nothing happens */
    CHECK(logs() == 0);

    /* A normal end leaves nothing. */
    CHECK(save_session_begin() && save_session_begin() && save_session_active());
    CHECK(logs() == 1);
    CHECK(save_session_find(l, 3) == 0);                /* not our own */
    save_session_end();
    CHECK(logs() == 0 && !save_session_active());

    /* What is written down, in order. */
    CHECK(save_session_begin());
    save_session_copy("work/autosaves/a.pla", SAVE_BACKUP_UNKNOWN);
    save_session_copy("work/backups/b.pla", SAVE_BACKUP_SAVED);
    save_session_copy("work/backups/c.pla", SAVE_BACKUP_RESTORED);
    save_session_saved("/x/my planet.pla");
    save_session_saved("/x/two\nlines.pla");
    CHECK(save_session_take(&l[0]) && !save_session_active());
    CHECK(!strcmp(l[0].text, HEAD "copy a.pla\ncopy b.pla\nsaved /x/my planet.pla\n"
                             "saved \n"));
    CHECK(!save_session_take(&l[1]));
    save_session_release(&l[0], 0);
    CHECK(logs() == 1);

    /* The next start finds it, and holds it so that a third does not. */
    CHECK(save_session_find(l, 1) == 1 && strstr(l[0].text, "copy a.pla"));
    CHECK(save_session_begin());
    save_session_end();
    CHECK(save_session_find(&l[1], 2) == 0);
    save_session_release(&l[0], 0);
    CHECK(save_session_find(l, 3) == 1);
    save_session_release(&l[0], 1);
    CHECK(logs() == 0);

    /* Being removed, just being made, of a newer version, or something else. */
    put_log(OLD_LOG, HEAD "copy a.pla\nend\n");
    put_log(SAVE_SESSION_DIR "/2.log", "");
    put_log(SAVE_SESSION_DIR "/3.log", "lovelock-session 2\n");
    put_log(SAVE_SESSION_DIR "/notes.txt", HEAD);
    CHECK(save_session_find(l, 3) == 0);
    CHECK(logs() == 3 && !sf_there(OLD_LOG));
}

/* ---- which copies ------------------------------------------------------- */

static void test_which(void)
{
    copies();
    CHECK(find() == 0 && g_r.logs == 0);
    save_recover_free(&g_r, 0);

    /* All copies of that run, newest first; not those of other runs. */
    put_log(OLD_LOG, HEAD "copy " A1 "\ncopy " B1 "\ncopy " A2 "\n");
    CHECK(find() == 3 && !strcmp(name(0), A2) && !strcmp(name(1), B1) &&
          !strcmp(name(2), A1));
    CHECK(!g_r.saved[0] && !g_r.saved_bad && !g_r.here);
    CHECK(!strcmp(g_r.list.items[0].planet, "World 3") &&
          g_r.list.items[1].kind == SAVE_ARCHIVE_BACKUP);
    save_recover_free(&g_r, 0);
    CHECK(sf_there(OLD_LOG));

    /* Only what is newer than the last save, whatever the clock said. */
    put_log(OLD_LOG, HEAD "saved /no/such.pla\ncopy " A3 "\nsaved mars.pla\ncopy " A1 "\n");
    CHECK(find() == 1 && !strcmp(name(0), A1) && !strcmp(g_r.saved, "mars.pla"));
    save_recover_free(&g_r, 0);

    /* Nothing is newer: the overwrite finished. */
    put_log(OLD_LOG, HEAD "copy " A1 "\ncopy " B1 "\nsaved mars.pla\n");
    CHECK(find() == 0 && g_r.logs == 1);
    save_recover_free(&g_r, 0);

    /* A quick save or a save to an unknown place counts too. */
    put_log(OLD_LOG, HEAD "copy " A1 "\nsaved \n");
    CHECK(find() == 0);
    save_recover_free(&g_r, 0);

    /* The overwrite did not finish: the backup is newer than the last save. */
    put_log(OLD_LOG, HEAD "saved mars.pla\ncopy " B1 "\n");
    CHECK(find() == 1 && !strcmp(name(0), B1));
    save_recover_free(&g_r, 0);

    /* The last save is damaged or gone: older copies count as well. */
    static const char lost[] = HEAD "copy " A1 "\ncopy " B1 "\nsaved mars.pla\n";
    put_log(OLD_LOG, lost);
    sf_planet("Cut", 1);
    CHECK(sf_write("mars.pla", 9000, 0));
    CHECK(find() == 2 && g_r.saved_bad && !strcmp(g_r.saved, "mars.pla"));
    save_recover_free(&g_r, 0);
    host_remove("mars.pla");
    CHECK(find() == 2 && g_r.saved_bad);
    save_recover_free(&g_r, 1);                 /* forget */
    CHECK(!sf_there(OLD_LOG) && sf_there(BACK B1));
    sf_planet("World 1", 1001);
    CHECK(sf_same(AUTO A1, PLA_FILE_SIZE));     /* the copies are as they were */
    CHECK(find() == 0);
    save_recover_free(&g_r, 0);

    /* Two runs: each has a last save of its own. */
    copies();
    put_log(OLD_LOG, HEAD "copy " A1 "\nsaved mars.pla\n");
    put_log(SAVE_SESSION_DIR "/1700000900-1-1.log", HEAD "copy " A2 "\n");
    CHECK(find() == 1 && !strcmp(name(0), A2) && g_r.logs == 2);
    save_recover_free(&g_r, 1);
    CHECK(logs() == 0);
}

static void test_bad_copies(void)
{
    /* Damaged, gone, not named by Lovelock, and a path instead of a name. */
    copies();
    sf_planet("Cut", 1);
    CHECK(sf_write(AUTO A2, 9000, 0));
    CHECK(sf_write("mine.pla", PLA_FILE_SIZE, 0));
    put_log(OLD_LOG, HEAD "copy " A1 "\ncopy " A2 "\ncopy mine.pla\ncopy ../../mine.pla\n"
                     "copy gone_20260102-040405-006-001.pla\ncopy \ncopy " A3 "x\n");
    CHECK(find() == 1 && !strcmp(name(0), A1));
    save_recover_free(&g_r, 0);
    host_remove(AUTO A1);
    CHECK(find() == 0);
    save_recover_free(&g_r, 0);
    CHECK(sf_there(AUTO A2));                   /* the player may want to look */
    host_remove("mine.pla");

    /* Names passed to the next process are looked up, never used as a path. */
    copies();
    char path[HOST_PATH_MAX], label[300], id[300];
    put_log(OLD_LOG, HEAD "copy " A1 "\n");
    CHECK(find() == 1 && save_recover_name(&g_r.list.items[0], id, sizeof id));
    save_recover_free(&g_r, 1);
    CHECK(!strcmp(id, "autosave/" A1));
    CHECK(save_recover_path(id, path, sizeof path, label, sizeof label));
    CHECK(!strcmp(path, AUTO A1) && !strcmp(label, "World 1 (autosave)"));
    CHECK(save_recover_path("backup/" B1, path, sizeof path, label, sizeof label));
    CHECK(!strcmp(path, BACK B1) && !strcmp(label, "mars.pla (backup)"));
    static const char *const bad[] = {
        "", "autosave/", "backup/" A1, "autosave/../../mars.pla", "mars.pla", A1
    };
    save_file_label("work/quick/slot_2.pla", label, sizeof label);
    CHECK(!strcmp(label, "Slot 2"));
    save_file_label("elsewhere/slot_2.pla", label, sizeof label);
    CHECK(!strcmp(label, "slot_2.pla"));
    for (int i = 0; i < 6; i++)
        CHECK(!save_recover_path(bad[i], path, sizeof path, label, sizeof label));
    CHECK(sf_write(AUTO A1, 9000, 0));
    CHECK(!save_recover_path(id, path, sizeof path, label, sizeof label));
}

/* This run crashed, but can still ask. */
static void test_here(void)
{
    copies();
    CHECK(save_session_begin());
    save_index_on_add(save_session_copy);
    CHECK(save_index_add(AUTO A1, "", SAVE_BACKUP_UNKNOWN));
    save_session_saved("mars.pla");
    char err[300];
    CHECK(save_backup_make("mars.pla", "", NULL, err, sizeof err));
    CHECK(save_index_add(BACK B1, "/x/mars.pla", SAVE_BACKUP_RESTORED));
    CHECK(save_recover_find(&g_r, 1) == 1 && g_r.here && !save_session_active());
    CHECK(!strncmp(name(0), "mars_", 5) && strcmp(name(0), B1));
    save_recover_free(&g_r, 0);
    CHECK(logs() == 1 && find() == 1);          /* also at the next start */
    save_recover_free(&g_r, 1);
    save_index_on_add(NULL);
    CHECK(save_recover_find(&g_r, 1) == 0);
    save_recover_free(&g_r, 0);
}

/* ---- the page ----------------------------------------------------------- */

static HostPages g_pages;
static PageRecover g_page;
static HwSurface g_surface;
static int g_w, g_h;
static char g_line[400];

static void on_log(void *user, const char *line)
{
    (void)user;
    snprintf(g_line, sizeof g_line, "%s", line);
}

static void open_page(int w, int h)
{
    host_pages_init(&g_pages, NULL);
    host_pages_set_client(&g_pages, w, h);
    CHECK(page_recover_open(&g_page, &g_r, &g_pages, on_log) == 0);
    g_w = w;
    g_h = h;
    CHECK(host_pages_render(&g_pages, &g_surface) == 1);
}

static HwView view(void) { return hw_view_for_client(g_w, g_h, 0); }

static void key(int k) { (void)host_pages_key(&g_pages, (HostUiKey)k, 0); }

static void click(HwRect r)
{
    HwView v = view();
    int x = (r.x + r.w / 2) * v.scale, y = (r.y + r.h / 2) * v.scale;
    (void)host_pages_mouse(&g_pages, HW_MOUSE_DOWN, x, y, 0, 0);
    (void)host_pages_mouse(&g_pages, HW_MOUSE_UP, x, y, 0, 0);
}

static void test_page(void)
{
    static const int size[][2] = {
        { 320, 200 }, { 640, 350 }, { 640, 480 }, { 1280, 960 }, { 1920, 1080 }
    };
    HwRect r, s;
    copies();
    put_log(OLD_LOG, HEAD "copy " A1 "\ncopy " B1 "\ncopy " A2 "\ncopy " A3 "\n");
    CHECK(find() == 4);

    open_page(640, 350);
    CHECK(g_page.choice == -1 && g_page.selected == 0 && strstr(g_line, "copies=4"));
    key(HOST_UI_KEY_DOWN);
    key(HOST_UI_KEY_ENTER);
    CHECK(g_page.choice == RECOVER_LOAD && g_page.selected == 1 && strstr(g_line, A2));
    CHECK(!host_pages_modal_open(&g_pages));

    open_page(640, 350);
    key(HOST_UI_KEY_ESCAPE);
    CHECK(g_page.choice == RECOVER_LATER && !host_pages_modal_open(&g_pages));

    /* Tab goes from the copies through the buttons. */
    static const int tab[] = { RECOVER_LOAD, RECOVER_LATER, RECOVER_LOAD, RECOVER_LATER };
    for (int i = 0; i < 4; i++) {
        open_page(640, 350);
        key(HOST_UI_KEY_SPACE);                 /* not from the list */
        CHECK(g_page.choice == -1);
        for (int k = 0; k <= i % 2; k++)
            key(i < 2 ? HOST_UI_KEY_TAB : HOST_UI_KEY_RIGHT);
        key(i < 2 ? HOST_UI_KEY_ENTER : HOST_UI_KEY_SPACE);
        CHECKF(g_page.choice == tab[i], "%d: chose %d", i, g_page.choice);
    }
    open_page(640, 350);
    key(HOST_UI_KEY_BACKTAB);
    CHECK(g_page.focus == RECOVER_LATER);
    key(HOST_UI_KEY_DOWN);
    CHECK(g_page.focus == RECOVER_LIST && g_page.selected == 1);

    for (int i = 0; i < 5; i++) {
        open_page(size[i][0], size[i][1]);
        HwView v = view();
        CHECK(page_recover_button_rect(&g_page, v, RECOVER_LOAD, &r) &&
              page_recover_button_rect(&g_page, v, RECOVER_LATER, &s));
        CHECK(r.x >= 0 && r.y + r.h <= v.h && s.x >= r.x + r.w && s.x + s.w <= v.w);
        CHECK(page_recover_row_rect(&g_page, v, 1, &s) || size[i][0] == 320);
        if (size[i][0] > 320) {
            CHECK(s.y + s.h <= r.y);
            click(s);
            CHECK(g_page.selected == 1 && g_page.choice == -1);
        }
        click(r);
        CHECK(g_page.choice == RECOVER_LOAD);
    }

    /* What it says depends on the crash and the last save. */
    HwSurface other;
    memset(&other, 0, sizeof other);
    open_page(640, 350);
    g_r.here = 1;
    host_pages_invalidate(&g_pages);
    CHECK(host_pages_render(&g_pages, &other) == 1);
    CHECK(memcmp(g_surface.px, other.px, (size_t)640 * 350 * sizeof other.px[0]));
    g_r.saved_bad = 1;
    memset(g_r.saved, 'x', sizeof g_r.saved - 1);       /* cut, not overrun */
    host_pages_invalidate(&g_pages);
    CHECK(host_pages_render(&g_pages, &g_surface) == 1);
    CHECK(memcmp(g_surface.px, other.px, (size_t)640 * 350 * sizeof other.px[0]));
    hw_surface_free(&other);
    save_recover_free(&g_r, 1);
    CHECK(page_recover_open(&g_page, &g_r, &g_pages, NULL) == -1);      /* nothing */
}

/* One and many copies, each text, each focus: it fits, and the marked copy is read. */
static void test_looks(void)
{
    static const char *const text[] = { "did not close normally", "because of an error",
                                        "Slot 1, is missing or damaged" };
    copies();
    for (int many = 0; many < 2; many++) {
        put_log(OLD_LOG, many ? HEAD "copy " A1 "\ncopy " B1 "\ncopy " A2 "\ncopy " A3 "\n"
                              : HEAD "copy " A1 "\n");
        CHECK(find() == (many ? 4 : 1));
        for (int k = 0; k < 3; k++) {
            char want[300];
            g_r.here = k == 1;
            g_r.saved_bad = k == 2;
            snprintf(g_r.saved, sizeof g_r.saved, "%s", k == 2 ? "work/quick/slot_1.pla" : "");
            open_page(640, 350);
            layout_check(&g_pages, "recovery");
            snprintf(want, sizeof want, "Recover your planet?|World %d|Autosave from 20|"
                     "%s||Recover loads the marked copy", many ? 4 : 1, text[k]);
            SPEAKS(&g_pages, HOST_PAGE_RECOVER, want);
            key(HOST_UI_KEY_TAB);
            layout_check(&g_pages, "recovery, button");
            SPEAKS(&g_pages, HOST_PAGE_RECOVER, "Recover your planet?|Recover, button");
            key(HOST_UI_KEY_TAB);
            SPEAKS(&g_pages, HOST_PAGE_RECOVER, "Recover your planet?|Not now, button");
            key(HOST_UI_KEY_END);
            layout_check(&g_pages, "recovery, last copy");
        }
        save_recover_free(&g_r, 1);
    }
}

int main(void)
{
    host_mkdir("work");
    host_mkdir("work/autosaves");
    host_mkdir("work/backups");
    host_mkdir(SAVE_SESSION_DIR);
    test_log();
    test_which();
    test_bad_copies();
    test_here();
    test_page();
    test_looks();
    wipe();
    hw_surface_free(&g_surface);
    return ht_finish("save_recover");
}
