/*
 * save_sync_test.c - conflict copies of sync programs, and why a file in such a
 * folder cannot be used (issue #74).
 *
 * host-test-sources: src/recomp/host/save_sync.c src/recomp/host/host_path.c
 * host-test-sources: src/recomp/host/save_paths.c src/recomp/host/export_file.c
 * host-test-sources: src/recomp/host/save_txn.c src/recomp/host/pla_file.c
 * host-test-sources: src/recomp/host/host_text.c src/recomp/host/host_error.c
 */
#include "host_test.h"
#include "recomp/host/host_error.h"
#include "recomp/host/host_path.h"
#include "recomp/host/pla_file.h"
#include "recomp/host/save_paths.h"
#include "recomp/host/save_sync.h"
#include "recomp/host/save_txn.h"
#include <errno.h>
#ifdef _WIN32
#include <windows.h>
#endif

static char g_text[HOST_PATH_MAX + 400];

static void put(const char *path, const char *text)
{
    FILE *f = host_fopen(path, "wb");
    CHECKF(f != NULL, "cannot create %s", path);
    if (f) { fputs(text, f); fclose(f); }
}

static int gone(void *user, const char *name)
{
    char path[HOST_PATH_MAX];
    snprintf(path, sizeof path, "%s/%s", (const char *)user, name);
    CHECK(host_remove(path));
    return 0;
}

static int counted(void *user, const char *name)
{
    (void)name;
    ++*(int *)user;
    return 0;
}

static void test_names(void)
{
    static const struct { const char *name, *original; SaveCopyKind kind; } t[] = {
        /* Dropbox */
        { "earth (Anna's conflicted copy 2024-03-01).pla", "earth.pla", SAVE_COPY_CONFLICT },
        { "earth (ANNA-PC's conflicted copy 2024-03-01 (1)).pla", "earth.pla", SAVE_COPY_CONFLICT },
        { "Mars (old) (Bob's conflicted copy 2023-12-31).pla", "Mars (old).pla", SAVE_COPY_CONFLICT },
        { "earth (Anna (work)'s conflicted copy 2024-03-01).pla", "earth.pla", SAVE_COPY_CONFLICT },
        { "earth (conflicted copy 2024-03-01) (old).pla", NULL, SAVE_COPY_NONE },
        { "terre (Copie en conflit de Zo\xC3\xA9 2024-03-01).pla", "terre.pla", SAVE_COPY_CONFLICT },
        { "erde (In Konflikt stehende Kopie von Uwe 2024-03-01).pla", "erde.pla", SAVE_COPY_CONFLICT },
        /* Nextcloud and ownCloud */
        { "earth (conflicted copy 2024-03-01 093612).pla", "earth.pla", SAVE_COPY_CONFLICT },
        { "earth (conflicted copy anna 2024-03-01 093612).PLA", "earth.PLA", SAVE_COPY_CONFLICT },
        { "earth_conflict-20240301-093612.pla", "earth.pla", SAVE_COPY_CONFLICT },
        /* Syncthing */
        { "earth.sync-conflict-20240301-093612-ABCDEFG.pla", "earth.pla", SAVE_COPY_CONFLICT },
        { "EARTH.SYNC-CONFLICT-20240301-093612.PLA", "EARTH.PLA", SAVE_COPY_CONFLICT },
        /* OneDrive */
        { "earth-DESKTOP-1A2B3C4.pla", "earth.pla", SAVE_COPY_POSSIBLE },
        { "earth-laptop-1a2b3c4d.pla", "earth.pla", SAVE_COPY_POSSIBLE },
        { "new-earth-DESKTOP-1A2B3C4-2.pla", "new-earth.pla", SAVE_COPY_POSSIBLE },
        { "earth-ANNA-PC.pla", "earth.pla", SAVE_COPY_POSSIBLE },
        { "earth-MYCOMPUTER.pla", "earth.pla", SAVE_COPY_POSSIBLE },
        { "earth-MyComputer-3.pla", "earth.pla", SAVE_COPY_POSSIBLE },
        /* Names that a player would choose */
        { "earth.pla", NULL, SAVE_COPY_NONE },
        { "Conflict.pla", NULL, SAVE_COPY_NONE },
        { "Conflicted copy.pla", NULL, SAVE_COPY_NONE },
        { "Mars (conflicted copy).pla", NULL, SAVE_COPY_NONE },
        { "Mars (before the conflict).pla", NULL, SAVE_COPY_NONE },
        { "Mars (2024-03-01).pla", NULL, SAVE_COPY_NONE },
        { "Mars 2024-03-01 conflict.pla", NULL, SAVE_COPY_NONE },
        { "earth_conflict-1.pla", NULL, SAVE_COPY_NONE },
        { "earth.sync-conflict.pla", NULL, SAVE_COPY_NONE },
        { "Earth (1).pla", NULL, SAVE_COPY_NONE },
        { "Earth-2.pla", NULL, SAVE_COPY_NONE },
        { "Earth-PC.pla", NULL, SAVE_COPY_NONE },
        { "EARTH-MARS.PLA", NULL, SAVE_COPY_NONE },
        { "Earth-DESKTOP-old.pla", NULL, SAVE_COPY_NONE },
        { "DESKTOP-1A2B3C4.pla", NULL, SAVE_COPY_NONE },
        { "MYCOMPUTER.pla", NULL, SAVE_COPY_NONE },
        { " (conflicted copy 2024-03-01).pla", NULL, SAVE_COPY_NONE },
        { "(conflicted copy 2024-03-01).pla", NULL, SAVE_COPY_NONE },
        { ".sync-conflict-20240301-093612-ABCDEFG.pla", NULL, SAVE_COPY_NONE },
        { "earth", NULL, SAVE_COPY_NONE },
        { ".pla", NULL, SAVE_COPY_NONE },
        { "", NULL, SAVE_COPY_NONE },
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        char original[300] = "?";
        SaveCopyKind want = t[i].kind;
#ifndef _WIN32
        if (strstr(t[i].name, "omputer") || strstr(t[i].name, "-MYCOMPUTER"))
            want = SAVE_COPY_NONE;          /* only Windows has the variable */
#endif
        SaveCopyKind kind = save_copy_name(t[i].name, original, sizeof original);
        CHECKF(kind == want, "kind of '%s' is %d", t[i].name, kind);
        CHECKF(!strcmp(original, want ? t[i].original : ""), "original of '%s' is '%s'",
               t[i].name, original);
    }
    char tiny[8];
    CHECK(!save_copy_name("earth_conflict-20240301-093612.pla", tiny, sizeof tiny) &&
          !tiny[0]);
}

static void test_folder(void)
{
    int n = 0;
    CHECK(host_mkdir("cloud"));
    put("cloud/earth.pla", "mine");
    put("cloud/Earth-2.pla", "another planet");
    CHECK(!save_copy_notice("cloud/earth.pla", g_text, sizeof g_text));

    put("cloud/earth (conflicted copy 2024-03-01 093612).pla", "theirs");
    CHECK(save_copy_notice("cloud/earth.pla", g_text, sizeof g_text) &&
          strstr(g_text, "(conflicted copy 2024-03-01 093612)"));
    CHECK(!save_copy_notice("cloud/Earth-2.pla", g_text, sizeof g_text));
    CHECK(save_copy_notice("cloud/earth (conflicted copy 2024-03-01 093612).pla",
                           g_text, sizeof g_text) && strstr(g_text, "'earth.pla'"));
    put("cloud/earth-DESKTOP-1A2B3C4.pla", "theirs");
    /* What is certain comes first. */
    CHECK(save_copy_notice("cloud/earth.pla", g_text, sizeof g_text) ==
          SAVE_COPY_CONFLICT && !strstr(g_text, "DESKTOP"));

    /* A name that a player may have chosen is one only beside its original. */
    put("cloud/venus-DESKTOP-1A2B3C4.pla", "a planet");
    CHECK(!save_copy_notice("cloud/venus-DESKTOP-1A2B3C4.pla", g_text, sizeof g_text));
    put("cloud/venus.pla", "a planet");
    CHECK(save_copy_notice("cloud/venus-DESKTOP-1A2B3C4.pla", g_text, sizeof g_text) ==
          SAVE_COPY_POSSIBLE && strstr(g_text, "may be"));
    CHECK(save_copy_notice("cloud/venus.pla", g_text, sizeof g_text) ==
          SAVE_COPY_POSSIBLE);
    CHECK(!save_copy_notice("nowhere/earth.pla", g_text, sizeof g_text));

    CHECK(host_list_dir("cloud", counted, &n) && n == 6);     /* only looked */
}

static SaveTxn *begin(const char *path)
{
    return save_txn_begin(path, "", 1, NULL);
}

static uint8_t *planet(void)
{
    static uint8_t d[PLA_FILE_SIZE];
    memcpy(d + 0x41, "CITYMCRP", 8);
    return d;
}

static int stray(void *user, const char *name)
{
    if (save_txn_is_temp_name(name)) {
        ++*(int *)user;
        CHECKF(!strncmp(name, "~$", 2), "a sync program would upload '%s'", name);
    } else {
        CHECKF(!strstr(name, "new"), "'%s' is there before it is complete", name);
    }
    return 0;
}

/* Until the last byte is written only a "~$" name is there, and saving over one
 * version leaves the others alone. */
static void test_publish(void)
{
    int temps = 0, n = 0;
    SaveTxn *t = begin("cloud/new.pla");
    CHECK(t != NULL);
    if (!t) return;
    CHECK(save_txn_write(t, planet(), PLA_FILE_SIZE - 1) == (long)PLA_FILE_SIZE - 1);
    CHECK(host_list_dir("cloud", stray, &temps) && temps == 1);
    CHECK(save_txn_write(t, planet(), 1) == 1);
    CHECK(save_txn_end(t) == SAVE_TXN_PUBLISHED);
    CHECK(host_path_kind("cloud/new.pla") == HOST_PATH_FILE);

    HostStat a, b;
    const char *copy = "cloud/earth (conflicted copy 2024-03-01 093612).pla";
    CHECK(host_stat(copy, &a));
    CHECK((t = begin("cloud/earth.pla")) != NULL);
    CHECK(save_txn_write(t, planet(), PLA_FILE_SIZE) == (long)PLA_FILE_SIZE);
    CHECK(save_txn_end(t) == SAVE_TXN_PUBLISHED);
    CHECK(host_stat(copy, &b) && a.size == b.size && a.mtime == b.mtime);
    CHECK(host_list_dir("cloud", counted, &n) && n == 7);

    /* A copy that a sync program made of a temporary name is not ours. */
    CHECK(!save_txn_is_temp_name("~$a.pla.12-1 (conflicted copy 2024-03-01).lvtmp"));
    CHECK(!save_txn_is_temp_name("~$letter.docx") && !save_txn_is_temp_name("~$a.tmp"));
    CHECK(save_txn_is_temp_name("a.pla.12-1.lvtmp"));       /* made by 0.6 */
}

static void test_problems(void)
{
    save_write_problem("cloud/a.pla", ENOSPC, g_text, sizeof g_text);
    CHECK(!strcmp(g_text, strerror(ENOSPC)));
    save_write_problem("cloud/a.pla", EBUSY, g_text, sizeof g_text);
    CHECK(strstr(g_text, "another program") != NULL);
    save_write_problem("nowhere/a.pla", ENOENT, g_text, sizeof g_text);
    CHECK(strstr(g_text, "'nowhere' is not available") != NULL);
    save_read_problem("cloud/earth.pla", EIO, g_text, sizeof g_text);
    CHECK(!strcmp(g_text, strerror(EIO)));
}

#ifdef _WIN32
/* Another program holds the save open, as sync programs do while they upload. */
static void test_held_open(void)
{
    static const DWORD share[] = { 0, FILE_SHARE_READ, FILE_SHARE_READ | FILE_SHARE_WRITE };
    for (int i = 0; i < 3; i++) {
        HANDLE h = CreateFileW(L"cloud\\new.pla", GENERIC_READ, share[i], NULL,
                               OPEN_EXISTING, 0, NULL);
        CHECK(h != INVALID_HANDLE_VALUE);
        host_error_clear();
        SaveTxn *t = begin("cloud/new.pla");
        CHECKF((t != NULL) == (i == 2), "share %d", i);
        if (t) {        /* readable and writable, but not replaceable */
            CHECK(save_txn_write(t, planet(), PLA_FILE_SIZE) == 0);
            CHECK(save_txn_end(t) == SAVE_TXN_FAILED);
            CHECK(host_error_count() == 1 &&
                  strstr(host_error_get(0)->cause, "another program"));
        } else {
            CHECK(errno == EBUSY);
        }
        CloseHandle(h);
        HostStat st;
        CHECK(host_stat("cloud/new.pla", &st) && st.size == PLA_FILE_SIZE);
    }
    SaveTxn *t = begin("cloud/new.pla");        /* and now it works again */
    CHECK(t && save_txn_write(t, planet(), PLA_FILE_SIZE) == (long)PLA_FILE_SIZE);
    if (t) CHECK(save_txn_end(t) == SAVE_TXN_PUBLISHED);

    /* Read-only is not "in use". */
    CHECK(SetFileAttributesW(L"cloud\\new.pla", FILE_ATTRIBUTE_READONLY));
    CHECK(!begin("cloud/new.pla") && errno == EACCES);
    CHECK(SetFileAttributesW(L"cloud\\new.pla", FILE_ATTRIBUTE_NORMAL));
}
#endif

int main(void)
{
#ifdef _WIN32
    _putenv("COMPUTERNAME=MYCOMPUTER");
#endif
    (void)host_list_dir("cloud", gone, "cloud");
#ifdef _WIN32
    (void)RemoveDirectoryW(L"cloud");
#else
    (void)remove("cloud");
#endif
    test_names();
    test_folder();
    test_publish();
    test_problems();
#ifdef _WIN32
    test_held_open();
#endif
    return ht_finish("save_sync");
}
