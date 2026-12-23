/*
 * save_bundle_test.c - bundles of planets (issue #39): round trip, damaged and
 * hostile files, taken names, and the Import and export page.
 *
 * host-test-sources: src/recomp/host/save_bundle.c src/recomp/host/save_import.c
 * host-test-sources: src/recomp/host/host_path.c src/recomp/host/save_paths.c
 * host-test-sources: src/recomp/host/save_backup.c src/recomp/host/save_txn.c
 * host-test-sources: src/recomp/host/save_sync.c src/recomp/host/export_file.c
 * host-test-sources: src/recomp/host/save_archive.c src/recomp/host/save_index.c
 * host-test-sources: src/recomp/host/guest_state.c
 * host-test-sources: src/recomp/host/pla_file.c src/recomp/host/host_error.c
 * host-test-sources: src/recomp/host/page_bundle.c src/recomp/host/host_pages.c
 * host-test-sources: src/recomp/host/host_widgets.c src/recomp/host/host_text.c
 * host-test-sources: src/recomp/host/host_clipboard.c
 * host-test-sources: src/recomp/host/host_speech.c src/recomp/host/host_osd.c
 */
#ifndef _WIN32
#define _XOPEN_SOURCE 700
#endif
#include "host_test.h"
#include "speaks.h"
#include "layout_audit.h"
#include "recomp/host/host_path.h"
#include "recomp/host/page_bundle.h"
#include "recomp/host/save_import.h"
#include "recomp/host/save_paths.h"

#include <errno.h>
#ifdef _WIN32
#include <direct.h>
#define chdir _chdir
#else
#include <unistd.h>
#endif

#define ROOT "save_bundle_tmp"
#define WHEN 1700000000ll

static uint8_t g_pla[PLA_FILE_SIZE];
static char g_err[800];

static const uint8_t *pla(const char *name, int fill)
{
    memset(g_pla, 0, sizeof g_pla);
    memset(g_pla + 0x1000, fill, 64);
    memcpy(g_pla + PLA_NAME_OFFSET, name, strlen(name));
    memcpy(g_pla + 0x41, "CITYMCRP", 8);
    g_pla[39156] = 1;                   /* time scale */
    g_pla[39810] = 4;                   /* Random World */
    return g_pla;
}

static void put_file(const char *path, const void *data, size_t n)
{
    FILE *f = host_fopen(path, "wb");
    CHECK(f && fwrite(data, 1, n, f) == n);
    if (f) fclose(f);
}

static uint8_t *get_file(const char *path, size_t *n)
{
    static uint8_t buf[400000];
    FILE *f = host_fopen(path, "rb");
    *n = f ? fread(buf, 1, sizeof buf, f) : 0;
    if (f) fclose(f);
    return buf;
}

static int holds(const char *path, const uint8_t *data)
{
    size_t n;
    const uint8_t *got = get_file(path, &n);
    return n == PLA_FILE_SIZE && !memcmp(got, data, n);
}

static int remove_one(void *dir, const char *name)
{
    char path[600];
    snprintf(path, sizeof path, "%s/%s", (const char *)dir, name);
    if (host_path_kind(path) != HOST_PATH_DIR) (void)host_remove(path);
    return 0;
}
static void empty(const char *dir) { (void)host_list_dir(dir, remove_one, (void *)dir); }

static int count_one(void *n, const char *name) { (void)name; ++*(int *)n; return 0; }
static int files_in(const char *dir)
{
    int n = 0;
    (void)host_list_dir(dir, count_one, &n);
    return n;
}

/* Only planets: "." also has folders, and backups have their index. */
static int pla_one(void *n, const char *name)
{
    *(int *)n += strstr(name, ".pla") || strstr(name, ".PLA") || strstr(name, "lvtmp");
    return 0;
}
static int planets_in(const char *dir)
{
    int n = 0;
    (void)host_list_dir(dir, pla_one, &n);
    return n;
}
static int planets(void)
{
    return planets_in(".");
}

static SaveBundle *sample(void)
{
    SaveBundle *b = save_bundle_new();
    put_file("src/Earth.pla", pla("Earth", 1), PLA_FILE_SIZE);
    save_set_time("src/Earth.pla", WHEN);
    put_file("src/MARS.PLA", pla("Mars", 2), PLA_FILE_SIZE);
    CHECK(save_bundle_add(b, SAVE_BUNDLE_PLANET, "src/Earth.pla", g_err, sizeof g_err));
    CHECK(save_bundle_add(b, SAVE_BUNDLE_PLANET, "src/MARS.PLA", g_err, sizeof g_err));
    CHECK(save_bundle_add(b, SAVE_BUNDLE_BACKUP, "src/Earth.pla", g_err, sizeof g_err));
    return b;
}

static SaveBundleResult import_all(const SaveBundle *b, SaveBundleTaken taken)
{
    SaveBundleResult r;
    memset(&r, 0, sizeof r);
    for (int i = 0; i < b->count; i++) save_bundle_import(&b->item[i], taken, "game", &r);
    return r;
}

/* ---- round trip ----------------------------------------------------------- */

static void test_round_trip(void)
{
    HostStat st;
    SaveBundle *b = sample();
    CHECK(save_bundle_write(b, "a.zip", "game", 0, g_err, sizeof g_err));
    CHECK(!save_bundle_write(b, "a.zip", "game", 0, g_err, sizeof g_err));
    CHECK(save_bundle_write(b, "a.zip", "game", 1, g_err, sizeof g_err));
    save_bundle_free(b);
    b = save_bundle_read("a.zip", g_err, sizeof g_err);
    CHECK(b && b->count == 3);
    if (!b) return;
    CHECK(!strcmp(b->item[0].name, "Earth.pla") && !strcmp(b->item[0].planet, "Earth"));
    CHECK(!strcmp(b->item[1].name, "MARS.PLA") && b->item[2].kind == SAVE_BUNDLE_BACKUP);
    CHECK(b->item[0].time == WHEN && save_bundle_state(&b->item[0]) == SAVE_BUNDLE_NEW);
    SaveBundleResult r = import_all(b, SAVE_BUNDLE_KEEP_BOTH);
    CHECK(r.copied == 3 && !r.renamed && !r.failed);
    CHECK(holds("Earth.pla", pla("Earth", 1)) && holds("MARS.PLA", pla("Mars", 2)));
    CHECK(holds("work/backups/Earth.pla", pla("Earth", 1)));
    CHECK(host_stat("Earth.pla", &st) && st.mtime == WHEN);

    /* Once more: nothing to do, whatever the choice. */
    for (int t = 0; t < SAVE_BUNDLE_CHOICES; t++) {
        r = import_all(b, (SaveBundleTaken)t);
        CHECK(!r.copied && r.same == 3 && planets() == 2);
    }

    /* Another planet has the name. */
    put_file("Earth.pla", pla("Mine", 9), PLA_FILE_SIZE);
    CHECK(save_bundle_state(&b->item[0]) == SAVE_BUNDLE_TAKEN);
    r = import_all(b, SAVE_BUNDLE_LEAVE);
    CHECK(r.left == 1 && !r.copied && holds("Earth.pla", pla("Mine", 9)));
    r = import_all(b, SAVE_BUNDLE_KEEP_BOTH);
    CHECK(r.copied == 1 && r.renamed == 1 && holds("Earth.pla", pla("Mine", 9)));
    CHECK(holds("Earth (2).pla", pla("Earth", 1)));
    r = import_all(b, SAVE_BUNDLE_KEEP_BOTH);       /* does not pile up */
    CHECK(!r.copied && r.same == 3 && planets() == 3);
    r = import_all(b, SAVE_BUNDLE_REPLACE);
    CHECK(r.copied == 1 && r.replaced == 1 && holds("Earth.pla", pla("Earth", 1)));
    CHECK(planets_in("work/backups") == 2);           /* one of them is "Mine" */
    CHECK(host_stat("Earth.pla", &st) && st.mtime == WHEN);

    /* A backup is never replaced. */
    put_file("work/backups/Earth.pla", pla("Older", 7), PLA_FILE_SIZE);
    r = import_all(b, SAVE_BUNDLE_REPLACE);
    CHECK(r.renamed == 1 && holds("work/backups/Earth.pla", pla("Older", 7)));
    CHECK(holds("work/backups/Earth (2).pla", pla("Earth", 1)));

    /* Without a backup there is no replacing. */
    put_file("Earth.pla", pla("Mine", 9), PLA_FILE_SIZE);
#ifdef _WIN32
    _putenv_s("SIMEARTH_BACKUP_DIR", "a.zip");      /* not a folder */
#else
    setenv("SIMEARTH_BACKUP_DIR", "a.zip", 1);
#endif
    memset(&r, 0, sizeof r);
    save_bundle_import(&b->item[0], SAVE_BUNDLE_REPLACE, "game", &r);
    CHECK(r.failed == 1 && r.first[0] && holds("Earth.pla", pla("Mine", 9)));
    save_bundle_result_text(&r, g_err, sizeof g_err);
    CHECK(strstr(g_err, "Earth.pla") != NULL);
#ifdef _WIN32
    _putenv_s("SIMEARTH_BACKUP_DIR", "");
#else
    unsetenv("SIMEARTH_BACKUP_DIR");
#endif

    /* The game folder, also when it is the current one. */
    CHECK(!save_bundle_write(b, "game/b.zip", "game", 0, g_err, sizeof g_err));
    CHECK(files_in("game") == 0 && chdir("game") == 0);
    memset(&r, 0, sizeof r);
    for (int i = 0; i < b->count; i++)
        save_bundle_import(&b->item[i], SAVE_BUNDLE_REPLACE, ".", &r);
    CHECK(r.failed == 3 && !r.copied);
    CHECK(!save_bundle_write(b, "b.zip", ".", 0, g_err, sizeof g_err));
    CHECK(files_in(".") == 0 && chdir("..") == 0);
    save_bundle_free(b);
    empty("work/backups");
    (void)remove_one((void *)".", "Earth (2).pla");
    (void)remove_one((void *)".", "Earth.pla");
    (void)remove_one((void *)".", "MARS.PLA");
}

static void test_export_names(void)
{
    char longer[140];
    SaveBundle *b = save_bundle_new();
    CHECK(!save_bundle_add(b, SAVE_BUNDLE_PLANET, "src/none.pla", g_err, sizeof g_err));
    put_file("src/cut.pla", pla("Cut", 1), 5000);
    CHECK(!save_bundle_add(b, SAVE_BUNDLE_PLANET, "src/cut.pla", g_err, sizeof g_err));
    CHECK(strstr(g_err, "cut.pla") && b->count == 0);
    CHECK(!save_bundle_write(b, "none.zip", "", 0, g_err, sizeof g_err));
    CHECK(host_path_kind("none.zip") == HOST_PATH_ABSENT);
    memset(longer, 'n', sizeof longer);
    strcpy(longer + 120, ".pla");
    memcpy(longer, "src/", 4);
    put_file(longer, pla("Long", 1), PLA_FILE_SIZE);
    for (int i = 0; i < 3; i++)
        CHECK(save_bundle_add(b, SAVE_BUNDLE_PLANET, longer, g_err, sizeof g_err));
    CHECK(strlen(b->item[0].name) == SAVE_BUNDLE_NAME - 1);
    CHECK(strstr(b->item[1].name, " (2).pla") && strstr(b->item[2].name, " (3).pla"));
    CHECK(save_bundle_write(b, "long.zip", "", 0, g_err, sizeof g_err));
    save_bundle_free(b);
    b = save_bundle_read("long.zip", g_err, sizeof g_err);
    CHECK(b && b->count == 3);
    save_bundle_free(b);
    (void)host_remove("long.zip");
    b = save_bundle_new();
    CHECK(save_bundle_add_folder(b, SAVE_BUNDLE_PLANET, g_err, sizeof g_err) == 0);
    CHECK(b->count == 0);               /* none in the save folder */
    save_bundle_free(b);
}

/* ---- damaged and hostile -------------------------------------------------- */

static int refused(const uint8_t *data, size_t n)
{
    put_file("bad.zip", data, n);
    g_err[0] = 0;
    SaveBundle *b = save_bundle_read("bad.zip", g_err, sizeof g_err);
    save_bundle_free(b);
    return !b && g_err[0];
}

static void test_damaged(void)
{
    static uint8_t good[60000];
    size_t n;
    SaveBundle *b = sample();
    b->item[1].skip = b->item[2].skip = 1;          /* a small file: this is slow */
    CHECK(save_bundle_write(b, "good.zip", "", 1, g_err, sizeof g_err));
    save_bundle_free(b);
    memcpy(good, get_file("good.zip", &n), sizeof good);
    CHECK(n > PLA_FILE_SIZE && n < sizeof good);
    b = save_bundle_read("good.zip", g_err, sizeof g_err);
    CHECK(b != NULL);
    save_bundle_free(b);

    /* No byte can change, whether in a header, in the list or in a planet. */
    int missed = 0, tried = 0;
    for (size_t i = 0; i < n; i++) {
        if (i > 200 && i < n - 200 && i % 997) continue;    /* in the planet */
        good[i] ^= 1u << (i % 8);
        if (!refused(good, n)) missed++;
        good[i] ^= 1u << (i % 8);
        tried++;
    }
    CHECKF(missed == 0 && tried > 400, "%d of %d changed bytes not noticed", missed, tried);
    missed = 0;
    for (size_t cut = 1; cut < n; cut += cut < 200 || cut > n - 200 ? 7 : 4001)
        if (!refused(good, n - cut)) missed++;
    CHECKF(missed == 0, "%d cut files not noticed", missed);
    good[n] = 0;
    CHECK(refused(good, n + 1) && refused(good, 0));
    CHECK(refused((const uint8_t *)"MZ hello", 8) && strstr(g_err, "not a bundle"));
    CHECK(!save_bundle_read("src", g_err, sizeof g_err));
    CHECK(!save_bundle_read("absent.zip", g_err, sizeof g_err));
}

static uint32_t crc(const uint8_t *p, size_t n)
{
    uint32_t c = ~0u;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++) c = c & 1 ? c >> 1 ^ 0xEDB88320u : c >> 1;
    }
    return ~c;
}

/* A ZIP that begins with this list and has nothing else: enough to see what the
 * reader says about the list. */
static int list_refused(const char *list, const char *why)
{
    static uint8_t zip[70000];
    size_t n = strlen(list);
    uint32_t sum = crc((const uint8_t *)list, n);
    static const uint8_t head[14] = { 'P', 'K', 3, 4, 20, 0, 0, 8, 0, 0, 0, 0, 0x21, 0 };
    memcpy(zip, head, 14);
    for (int i = 0; i < 4; i++) {
        zip[14 + i] = (uint8_t)(sum >> 8 * i);
        zip[18 + i] = zip[22 + i] = (uint8_t)(n >> 8 * i);
    }
    zip[26] = 19; zip[27] = zip[28] = zip[29] = 0;
    memcpy(zip + 30, "lovelock-bundle.txt", 19);
    memcpy(zip + 49, list, n);
    int ok = refused(zip, 49 + n) && strstr(g_err, why) != NULL;
    if (!ok) printf("said \"%s\", wanted \"%s\"\n", g_err, why);
    return ok;
}

static void test_hostile_lists(void)
{
#define HEAD "Lovelock planet bundle\nversion 1\nfiles "
    static const char *const names[] = {
        "../a.pla", "planets/../a.pla", "planets/..\\a.pla", "/etc/a.pla", "C:\\a.pla",
        "planets/C:a.pla", "planets//a.pla", "planets/sub/a.pla", "planets/a.exe",
        "planets/a.pla.exe", "planets/.pla", "planets/", "planets/a.pla ", "planets/a.pla.",
        "planets/con.pla", "planets/a.pla:x", "planets/a\x01.pla", "planets/a\xFF.pla",
        "planets/a\xC2\x9B.pla", "quick/a.pla", "Planets/a.pla", "a.pla", "",
        "planets/../../work/host.ini", "\\\\server\\share\\a.pla",
    };
    char list[600];
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        snprintf(list, sizeof list, HEAD "1\n5 %s\n", names[i]);
        CHECKF(list_refused(list, "not allowed"), "name %d", (int)i);
    }
    memset(list, 0, sizeof list);
    strcpy(list, HEAD "1\n5 planets/");
    memset(list + strlen(list), 'a', 120);
    strcat(list, ".pla\n");
    CHECK(list_refused(list, "not allowed"));
    CHECK(list_refused(HEAD "2\n5 planets/a.pla\n5 planets/A.PLA\n", "twice"));
    /* A good list, but the files are not there. */
    CHECK(list_refused(HEAD "1\n5 planets/a.pla\n", "incomplete"));
    CHECK(list_refused("Lovelock planet bundle\nversion 2\nwhatever", "newer version"));
    CHECK(list_refused(HEAD "1001\n", "at most"));
    static const char *const damaged[] = {
        "", "Lovelock planet bundle\n", HEAD, HEAD "0\n", HEAD "-1\n", HEAD "01\n5 planets/a.pla\n",
        HEAD "99999999999999999999999\n", HEAD "1\n", HEAD "1\nx planets/a.pla\n",
        HEAD "1\n-5 planets/a.pla\n", HEAD "1\n5 planets/a.pla", HEAD "1\n5 planets/a.pla\nmore\n",
        HEAD "1\n253402300800 planets/a.pla\n", "Lovelock planet bundle\nversion 0\nfiles 1\n",
        "Lovelock planet bundle\r\nversion 1\r\nfiles 1\r\n",
    };
    for (size_t i = 0; i < sizeof damaged / sizeof damaged[0]; i++)
        CHECKF(list_refused(damaged[i], "damaged"), "list %d", (int)i);
}

/* ---- the page -------------------------------------------------------------- */

static HostPages g_pages;
static HwSurface g_surface;
static const char *g_answer;            /* of the file window; "" cancels */
static int g_asked, g_logged;

static int choose(void *user, const char *suggest, char *out, size_t n, char *err,
                  size_t err_n)
{
    (void)user;
    g_asked = suggest ? 1 : 2;
    if (!g_answer) { snprintf(err, err_n, "no window"); return -1; }
    if (suggest) CHECK(strstr(suggest, ".zip") != NULL);
    return host_path_abs(g_answer, out, n) && g_answer[0];
}

static void log_line(void *user, const char *line) { (void)user; (void)line; g_logged++; }
static void key(HostUiKey k) { host_pages_key(&g_pages, k, 0); }
static void draw(void)
{
    static const char *const names[] = { ".pla", NULL };
    CHECK(host_pages_render(&g_pages, &g_surface) == 1);
    la_data = names;
    layout_check(&g_pages, "import and export");
}
static void polls(int n) { while (n--) { bundle_page_poll(); draw(); } }
static int is_open(void) { return host_pages_is_open(&g_pages, HOST_PAGE_BUNDLE); }

static void press(int area)
{
    HwRect r;
    draw();
    CHECKF(bundle_page_button_rect(area, &r) == 1, "no button %d", area);
    host_pages_mouse(&g_pages, HW_MOUSE_DOWN, r.x + r.w / 2, r.y + r.h / 2, 0, 0);
    host_pages_mouse(&g_pages, HW_MOUSE_UP, r.x + r.w / 2, r.y + r.h / 2, 0, 0);
}

static void test_page(int w, int h)
{
    static const BundleHost host = { NULL, "game", choose, log_line };
    HwRect r;
    SaveBundle *b = sample();
    CHECK(save_bundle_write(b, "page.zip", "", 1, g_err, sizeof g_err));
    save_bundle_free(b);
    put_file("Earth.pla", pla("Mine", 9), PLA_FILE_SIZE);
    put_file("Zeta.pla", pla("Zeta", 3), PLA_FILE_SIZE);
    host_pages_init(&g_pages, NULL);
    CHECK(bundle_page_init(&g_pages, &host) == 0);
    host_pages_set_client(&g_pages, w, h);
    CHECK(host_pages_open(&g_pages, HOST_PAGE_BUNDLE) & HOST_UI_EVENT_OPENED);
    draw();
    CHECK(!bundle_page_importing() && bundle_page_items()->count == 2);
    SPEAKS(&g_pages, HOST_PAGE_BUNDLE, "Import and export|marked, Earth.pla|Export puts|Enter: mark");
    for (int i = BUNDLE_OPTION; i < BUNDLE_AREAS; i++) {    /* all fit */
        HwView v = host_pages_view(&g_pages);
        CHECKF(bundle_page_button_rect(i, &r) && r.x >= 0 && r.y >= 0 &&
               r.x + r.w <= v.w * v.scale && r.y + r.h <= v.h * v.scale,
               "%dx%d button %d", w, h, i);
    }

    /* Export one planet with the keyboard. */
    CHECK(bundle_page_row_rect(0, &r) == 1);
    key(HOST_UI_KEY_ENTER);
    CHECK(bundle_page_items()->item[0].skip && !bundle_page_items()->item[1].skip);
    (void)host_remove("out.zip");
    g_answer = "out.zip";
    press(BUNDLE_GO);
    CHECK(host_path_kind("out.zip") == HOST_PATH_ABSENT);   /* only in the poll */
    polls(1);
    CHECK(g_asked == 1 && strstr(bundle_page_message(), "out.zip"));
    b = save_bundle_read("out.zip", g_err, sizeof g_err);
    CHECK(b && b->count == 1 && !strcmp(b->item[0].name, "Zeta.pla"));
    save_bundle_free(b);

    /* No window, a cancelled one, and a bad file: nothing changes. */
    g_answer = NULL;
    press(BUNDLE_OTHER);
    polls(1);
    CHECK(g_asked == 2 && !strcmp(bundle_page_message(), "no window"));
    g_answer = "";
    press(BUNDLE_OTHER);
    polls(1);
    CHECK(!bundle_page_importing() && !bundle_page_message()[0]);
    g_answer = "Zeta.pla";
    press(BUNDLE_OTHER);
    polls(1);
    CHECK(!bundle_page_importing() && strstr(bundle_page_message(), "not a bundle"));

    /* Look into a bundle and leave it: nothing is copied. */
    g_answer = "page.zip";
    press(BUNDLE_OTHER);
    polls(3);
    CHECK(bundle_page_importing() && bundle_page_items()->count == 3 && planets() == 2);
    key(HOST_UI_KEY_ESCAPE);
    CHECK(is_open() && !bundle_page_importing() && planets() == 2);

    /* Import with the default: both are kept. */
    press(BUNDLE_OTHER);
    polls(1);
    press(BUNDLE_GO);
    polls(3);
    CHECK(!bundle_page_importing() && planets() == 4 && planets_in("work/backups") == 1);
    CHECK(holds("Earth.pla", pla("Mine", 9)) && holds("Earth (2).pla", pla("Earth", 1)));
    CHECK(strstr(bundle_page_message(), "imported: 3") != NULL);

    /* Replace, which takes two presses of the option. */
    press(BUNDLE_OTHER);
    polls(1);
    CHECK(bundle_page_items()->item[1].skip);       /* already there */
    press(BUNDLE_OPTION);
    press(BUNDLE_OPTION);
    press(BUNDLE_GO);
    key(HOST_UI_KEY_ESCAPE);            /* closing finishes what was started */
    CHECK(!is_open() && holds("Earth.pla", pla("Earth", 1)));
    CHECK(planets_in("work/backups") == 2);

    empty("work/backups");
    (void)remove_one((void *)".", "Earth (2).pla");
    (void)remove_one((void *)".", "Earth.pla");
    (void)remove_one((void *)".", "Zeta.pla");
    (void)remove_one((void *)".", "MARS.PLA");
    CHECK(planets() == 0 && g_logged > 0);
}

int main(void)
{
    (void)host_mkdir(ROOT);
    if (chdir(ROOT) != 0) return 1;
    (void)host_mkdir("src");
    (void)host_mkdir("game");
    (void)host_mkdir("work");
    (void)host_mkdir("work/backups");
    empty("src");
    empty("game");
    empty("work/backups");
    empty(".");
    test_round_trip();
    test_export_names();
    test_damaged();
    test_hostile_lists();
    test_page(1280, 960);
    test_page(640, 400);
    test_page(320, 200);
    hw_surface_free(&g_surface);
    return ht_finish("save_bundle");
}
