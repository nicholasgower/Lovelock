/*
 * save_retention_test.c - the index of autosaves and backups, and which of them
 * are removed when.  Made-up files with chosen dates.
 *
 * host-test-sources: src/recomp/host/save_retention.c
 * host-test-sources: src/recomp/host/save_archive.c src/recomp/host/save_index.c
 * host-test-sources: src/recomp/host/save_backup.c src/recomp/host/save_sync.c
 * host-test-sources: src/recomp/host/save_txn.c src/recomp/host/pla_file.c
 * host-test-sources: src/recomp/host/save_paths.c src/recomp/host/host_path.c
 * host-test-sources: src/recomp/host/export_file.c
 * host-test-sources: src/recomp/host/guest_state.c
 * host-test-sources: src/recomp/host/host_osd.c
 * host-test-sources: src/recomp/host/host_pages.c
 * host-test-sources: src/recomp/host/host_widgets.c
 * host-test-sources: src/recomp/host/host_text.c src/recomp/host/host_error.c
 */
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif
#include "host_test.h"
#include "recomp/host/host_osd.h"
#include "recomp/host/save_backup.h"
#include "recomp/host/save_retention.h"
#include <time.h>
#ifdef _WIN32
#include <sys/utime.h>
#define utimbuf _utimbuf
#define utime _utime
#else
#include <utime.h>
#endif

#define AUTO "work/autosaves/"
#define BACK "work/backups/"
#define DAY 86400

static char g_current[HOST_PATH_MAX];
static int64_t g_now;
static uint8_t g_good[PLA_FILE_SIZE];

/* What the rest of Lovelock provides. */
const char *save_service_current_file(void) { return g_current; }
int trace_enabled(void) { return 0; }
void trace_log(const char *fmt, ...) { (void)fmt; }

static void put(const char *path, const void *data, size_t n, int64_t mtime)
{
    FILE *f = fopen(path, "wb");
    CHECKF(f != NULL, "%s", path);
    if (!f) return;
    CHECK(fwrite(data, 1, n, f) == n);
    fclose(f);
    struct utimbuf t;
    t.actime = t.modtime = (time_t)mtime;
    CHECK(utime(path, &t) == 0);
}

static int there(const char *path) { return host_path_kind(path) == HOST_PATH_FILE; }

/* A recorded file "<dir><group>_...-<seq>.pla", this many seconds old. */
static const char *make(const char *dir, const char *group, int seq, int64_t age,
                        const char *origin, int good)
{
    static char path[4][300];
    static int turn;
    char *p = path[turn++ & 3];
    snprintf(p, sizeof path[0], "%s%s_20260102-030405-006-%03d.pla", dir, group, seq);
    put(p, good ? (const void *)g_good : "bad", good ? sizeof g_good : 3, g_now - age);
    CHECK(save_index_add(p, origin, origin[0] ? SAVE_BACKUP_SAVED : SAVE_BACKUP_UNKNOWN));
    return p;
}

static int wipe_one(void *user, const char *name)
{
    char p[HOST_PATH_MAX];
    snprintf(p, sizeof p, "%s%s", (const char *)user, name);
    remove(p);
    return 0;
}

static void wipe(void)
{
    host_list_dir(AUTO, wipe_one, (void *)AUTO);
    host_list_dir(BACK, wipe_one, (void *)BACK);
    g_current[0] = 0;
}

static void limits(int autosaves, int backups, int days, int mb)
{
    static HostSettingValue v[HOST_UI_SET_COUNT];
    v[HOST_UI_SET_BACKUP_KEEP].i = backups;
    v[HOST_UI_SET_BACKUP_DAYS].i = days;
    v[HOST_UI_SET_BACKUP_MAX_MB].i = mb;
    save_retention_start(v);
    save_retention_keep_autosaves(autosaves);
}

/* Preview and clean must agree, and a preview changes nothing. */
static SaveRetentionReport run(int files)
{
    SaveArchiveList l;
    SaveRetentionReport p, r;
    int marked = 0;
    CHECK(save_retention_preview(&l, &p));
    for (int i = 0; i < l.n; i++) {
        marked += l.items[i].fate == SAVE_FATE_REMOVE;
        CHECK(there(l.items[i].path));
    }
    CHECKF(p.files == files && marked == files, "%d, %d marked, want %d", p.files, marked,
           files);
    CHECK(save_retention_clean(&r));
    CHECK(r.files == p.files && r.bytes == p.bytes && r.failed == 0 &&
          r.left == p.left && r.left_bytes == p.left_bytes && r.over == p.over);
    for (int i = 0; i < l.n; i++)
        CHECKF(there(l.items[i].path) == (l.items[i].fate != SAVE_FATE_REMOVE), "%s",
               l.items[i].path);
    save_archive_free(&l);
    return r;
}

static SaveFate fate(const char *path)
{
    SaveArchiveList l;
    SaveRetentionReport r;
    SaveFate f = (SaveFate)-1;
    CHECK(save_retention_preview(&l, &r));
    for (int i = 0; i < l.n; i++)
        if (!strcmp(l.items[i].path, path)) f = l.items[i].fate;
    save_archive_free(&l);
    return f;
}

static void test_names(void)
{
    static const struct { const char *name; size_t n; } c[] = {
        { "Mars_20260102-030405-006-001.pla", 4 },
        { "a_b_20260102-030405-006-1000.pla", 3 },
        { "_20260102-030405-006-001.pla", 0 },
        { "Mars.pla", 0 }, { "", 0 }, { ".pla", 0 },
        { "Mars_20260102-030405-006-001.pla.bak", 0 },
        { "Mars_2026010x-030405-006-001.pla", 0 },
        { "Mars_20260102-030405-006-01.pla", 0 },
    };
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++)
        CHECKF(save_archive_group_len(c[i].name) == c[i].n, "%s", c[i].name);
}

static void test_index(void)
{
    SaveIndex x;
    char name[80];
    wipe();
    CHECK(save_index_read("work/none", &x) && x.n == 0);
    CHECK(save_index_read("work/autosaves", &x) && x.n == 0);

    /* Origins with every kind of character come back, and names once only. */
    const char *odd = "/a b/100%\n\t\xC3\xBC.pla";
    const char *p = make(BACK, "a", 1, 10, "/x.pla", 1);
    make(BACK, "a", 1, 5, odd, 1);
    make(BACK, "b", 1, 5, "", 0);
    CHECK(save_index_add(p, odd, SAVE_BACKUP_RESTORED));
    CHECK(save_index_read("work/backups", &x) && x.n == 2);
    const SaveIndexEntry *e = save_index_find(&x, host_path_base(p));
    CHECK(e && !strcmp(e->origin, odd) && e->size == PLA_FILE_SIZE && e->mtime == g_now - 5 &&
          e->why == SAVE_BACKUP_RESTORED);
    save_index_free(&x);
    remove(p);
    CHECK(save_index_tidy("work/backups"));
    CHECK(save_index_read("work/backups", &x) && x.n == 1);
    save_index_free(&x);

    /* Invalid lines are left out, the others count. */
    static const char bad[] = "lovelock-saves 1\n"
        "\n" "x\n" "1 2\n" "1 2 save\n" "1 2 save noname.pla /o\n"
        "-1 2 - a_20260102-030405-006-001.pla \n"
        "1 2 save ../a_20260102-030405-006-001.pla /o\n"
        "1 2 save a:a_20260102-030405-006-001.pla /o\n"
        "1 2 save a_20260102-030405-006-002.pla /o%4\n"
        "1 2 save a_20260102-030405-006-003.pla /o%00\n"
        "99999999999999999999 2 save a_20260102-030405-006-004.pla /o\n"
        "1 2 other a_20260102-030405-006-005.pla /o\n"
        "1 2 a_20260102-030405-006-006.pla /o\n"
        "7 8 save good_20260102-030405-006-001.pla /o%25\n"
        "1 2 save cut_20260102-030405-006-001.pla /o";
    snprintf(name, sizeof name, BACK SAVE_INDEX_NAME);
    put(name, bad, sizeof bad - 1, g_now);
    CHECK(save_index_read("work/backups", &x) && x.n == 1);
    CHECK(x.n == 1 && x.items[0].mtime == 7 && !strcmp(x.items[0].origin, "/o%"));
    save_index_free(&x);

    /* A damaged index starts again; one of a newer Lovelock is left alone. */
    put(name, "rubbish\n1 2 3\n", 14, g_now);
    CHECK(save_index_read("work/backups", &x) && x.n == 0);
    make(BACK, "c", 1, 5, "/c", 1);
    CHECK(save_index_read("work/backups", &x) && x.n == 1);
    save_index_free(&x);
    put(name, "lovelock-saves 2\n", 17, g_now);
    CHECK(!save_index_read("work/backups", &x) && x.n == 0);
    CHECK(!save_index_add(p, "/c", SAVE_BACKUP_SAVED));
    HostStat st;
    CHECK(host_stat(name, &st) && st.size == 17);
}

static void test_limits(void)
{
    char s[160];
    SaveRetentionReport r;

    /* Nothing there, and no limits. */
    wipe();
    limits(5, 0, 0, 0);
    r = run(0);
    CHECK(r.left == 0 && r.bytes == 0);
    save_retention_text(&r, s, sizeof s);
    CHECKF(!strcmp(s, "No old saves to remove"), "%s", s);
    for (int i = 1; i <= 6; i++) make(BACK, "w", i, i * DAY, "/gone/w.pla", 1);
    r = run(0);
    CHECK(r.left == 6 && r.left_bytes == 6u * PLA_FILE_SIZE);

    /* By number, for each save; the same file name elsewhere is another save. */
    for (int i = 11; i <= 14; i++) make(BACK, "w", i, i * DAY, "/other/w.pla", 1);
    limits(5, 3, 0, 0);
    r = run(4);
    CHECK(r.bytes == 4u * PLA_FILE_SIZE && r.left == 6 && !r.over);
    save_retention_text(&r, s, sizeof s);
    CHECKF(!strcmp(s, "Old saves removed: 4 (0.2 MB)"), "%s", s);
    CHECK(there(BACK "w_20260102-030405-006-003.pla"));
    CHECK(!there(BACK "w_20260102-030405-006-004.pla"));
    CHECK(there(BACK "w_20260102-030405-006-013.pla"));
    CHECK(!there(BACK "w_20260102-030405-006-014.pla"));
    run(0);
    SaveIndex x;
    CHECK(save_index_read("work/backups", &x) && x.n == 6);
    save_index_free(&x);

    /* Young backups stay, also those from the future; autosaves have no age. */
    wipe();
    for (int i = 1; i <= 6; i++) make(BACK, "w", i, (i - 2) * DAY, "/gone/w.pla", 1);
    for (int i = 1; i <= 4; i++) make(AUTO, "Mars", i, i * 60, "", 1);
    limits(2, 1, 3, 0);
    run(2 + 2);
    CHECK(there(BACK "w_20260102-030405-006-004.pla"));
    CHECK(!there(BACK "w_20260102-030405-006-005.pla"));

    /* By size: the oldest of both kinds, but the newest of each group stays. */
    wipe();
    for (int i = 1; i <= 20; i++) make(BACK, "w", i, i * 100, "/gone/w.pla", 1);
    for (int i = 1; i <= 20; i++) make(AUTO, "Mars", i, i * 100 + 50, "", 1);
    const char *old = make(BACK, "old", 1, 900 * DAY, "/gone/old.pla", 1);
    limits(50, 0, 0, 1);
    r = run(41 - 25);                       /* 25 files are just under 1 MB */
    CHECK(!r.over && there(old));
    limits(50, 0, 30, 1);                   /* all protected: over the limit */
    for (int i = 21; i <= 40; i++) make(BACK, "w", i, i * 100, "/gone/w.pla", 1);
    r = run(11);                            /* the autosaves but one */
    CHECK(r.over && r.left_bytes > 1u << 20);
}

static void test_protected(void)
{
    /* Not recorded, changed since, or with another name. */
    wipe();
    limits(1, 1, 0, 0);
    const char *changed = make(BACK, "w", 1, 50, "/gone/w.pla", 1);
    put(changed, g_good, sizeof g_good, g_now - 10);
    put(BACK "w_20260102-030405-006-002.pla", g_good, sizeof g_good, g_now - 900);
    put(BACK "mine.pla", g_good, sizeof g_good, g_now - 900);
    make(BACK, "w", 3, 100, "/gone/w.pla", 1);
    make(BACK, "w", 4, 200, "/gone/w.pla", 1);
    CHECK(fate(changed) == SAVE_FATE_FOREIGN);
    CHECK(fate(BACK "w_20260102-030405-006-002.pla") == SAVE_FATE_FOREIGN);
    CHECK(fate(BACK "w_20260102-030405-006-003.pla") == SAVE_FATE_LATEST);
    run(1);
    CHECK(there(BACK "mine.pla"));

    /* The newest that can be loaded stays, however many damaged ones follow. */
    wipe();
    for (int i = 1; i <= 3; i++) make(AUTO, "Mars", i, i * 10, "", 0);
    for (int i = 4; i <= 6; i++) make(AUTO, "Mars", i, i * 10, "", 1);
    run(4);                                 /* 1 is within the limit, 4 is good */
    CHECK(there(AUTO "Mars_20260102-030405-006-001.pla") &&
          there(AUTO "Mars_20260102-030405-006-004.pla"));

    /* All backups of a save that cannot be loaded are needed. */
    wipe();
    char origin[HOST_PATH_MAX];
    CHECK(host_path_abs("w.pla", origin, sizeof origin));
    put("w.pla", "damaged", 7, g_now);
    for (int i = 1; i <= 4; i++) make(BACK, "w", i, i * 10, origin, 1);
    CHECK(fate(BACK "w_20260102-030405-006-004.pla") == SAVE_FATE_NEEDED);
    run(0);
    put("w.pla", g_good, sizeof g_good, g_now);
    run(3);
    remove("w.pla");

    /* The planet being played, and the one just written with an old date. */
    wipe();
    for (int i = 1; i <= 5; i++) make(AUTO, "Mars", i, i * 10, "", 1);
    snprintf(g_current, sizeof g_current, "work/autosaves/Mars_20260102-030405-006-003.pla");
    save_retention_after(AUTO "Mars_20260102-030405-006-005.pla");
    CHECK(there(g_current) && there(AUTO "Mars_20260102-030405-006-001.pla") &&
          there(AUTO "Mars_20260102-030405-006-005.pla"));
    CHECK(!there(AUTO "Mars_20260102-030405-006-002.pla") &&
          !there(AUTO "Mars_20260102-030405-006-004.pla"));

    /* Without a usable index nothing goes. */
    wipe();
    for (int i = 1; i <= 5; i++) make(AUTO, "Mars", i, i * 10, "", 1);
    put(AUTO SAVE_INDEX_NAME, "lovelock-saves 2\n", 17, g_now);
    run(0);
    remove(AUTO SAVE_INDEX_NAME);
    run(0);
}

/* Real backups are recorded and cleaned up at the next poll; so is a request. */
static void test_driven(void)
{
    static HostPages pages;
    static SaveBackupRecord rec;
    char err[HOST_PATH_MAX + 300];
    SaveArchiveList l;
    host_pages_init(&pages, NULL);
    CHECK(host_osd_init(&pages) == 0);
    wipe();
    limits(1, 2, 0, 0);
    put("w.pla", g_good, sizeof g_good, g_now);
    for (int i = 0; i < 4; i++) {
        CHECKF(save_backup_make("w.pla", "", &rec, err, sizeof err), "%.200s", err);
        CHECK(there(rec.path));
    }
    save_retention_poll(0);
    CHECK(save_archive_list(SAVE_ARCHIVE_BACKUP, 1, &l) && l.n == 2);
    for (int i = 0; i < l.n; i++)
        CHECK(l.items[i].recorded && !strcmp(l.items[i].origin, rec.origin) &&
              l.items[i].checked && !l.items[i].errors);
    save_archive_free(&l);
    CHECK(there(rec.path) && !host_osd_text()[0]);
    for (int i = 1; i <= 3; i++) make(AUTO, "Mars", i, i * 10, "", 1);
    save_retention_poll(0);
    CHECK(there(AUTO "Mars_20260102-030405-006-003.pla"));
    save_retention_ask();
    save_retention_poll(0);
    CHECK(!there(AUTO "Mars_20260102-030405-006-003.pla"));
    CHECKF(!strcmp(host_osd_text(), "Old saves removed: 2 (0.1 MB)"), "%s",
           host_osd_text());
    host_osd_poll(60000);
    CHECK(!host_osd_text()[0]);
    remove("w.pla");
    wipe();
}

int main(void)
{
    g_now = (int64_t)time(NULL);
    memcpy(g_good + 0x41, "CITYMCRP", 8);
    g_good[39156] = 1;          /* time scale */
    host_mkdir("work");
    host_mkdir("work/autosaves");
    host_mkdir("work/backups");
    test_names();
    unsigned bad = pla_load_check(g_good, sizeof g_good, NULL);
    CHECKF(bad == 0, "the made-up save has errors %u", bad);
    test_index();
    test_limits();
    test_protected();
    test_driven();
    return ht_finish("save_retention_test");
}
