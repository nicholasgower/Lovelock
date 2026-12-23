/*
 * save_paths_test.c - host paths, where saves may go, names and backups.
 *
 * host-test-sources: src/recomp/host/host_path.c src/recomp/host/save_paths.c
 * host-test-sources: src/recomp/host/save_backup.c src/recomp/host/save_txn.c
 * host-test-sources: src/recomp/host/save_sync.c src/recomp/host/save_index.c
 * host-test-sources: src/recomp/host/export_file.c src/recomp/host/pla_file.c
 * host-test-sources: src/recomp/host/host_text.c src/recomp/host/host_error.c
 */
#ifndef _WIN32
#define _XOPEN_SOURCE 700
#endif
#include "host_test.h"
#include "recomp/host/export_file.h"
#include "recomp/host/host_path.h"
#include "recomp/host/pla_file.h"
#include "recomp/host/save_backup.h"
#include "recomp/host/save_paths.h"
#include "recomp/host/save_txn.h"
#include <errno.h>
#include <time.h>
#ifdef _WIN32
#include <sys/utime.h>
#define utimbuf _utimbuf
#define utime _utime
#include <windows.h>
#include <direct.h>
#include <process.h>
#define chdir _chdir
#define rmdir _rmdir
#else
#include <sys/wait.h>
#include <utime.h>
#include <unistd.h>
#endif

/* Zuerich with an umlaut, Greek, Japanese and a character outside the BMP: no
 * single code page holds them all. */
#define UNICODE_DIR  "Z\xC3\xBCrich \xCE\x93\xCE\xB7 \xE5\x9C\xB0\xE7\x90\x83 \xF0\x9F\x8C\x8D"
#define UNICODE_FILE UNICODE_DIR "/\xE5\x9C\xB0\xE7\x90\x83.pla"

static char g_err[HOST_PATH_MAX + 400];

static void set_env(const char *name, const char *value)
{
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    if (value) setenv(name, value, 1);
    else unsetenv(name);
#endif
}

static int link_dir(const char *link, const char *target)
{
#ifdef _WIN32
    char cmd[300];
    snprintf(cmd, sizeof cmd, "cmd /c mklink /J %s %s >nul", link, target);
    return system(cmd) == 0;
#else
    return symlink(target, link) == 0;
#endif
}

static void unlink_dir(const char *link)
{
#ifdef _WIN32
    rmdir(link);
#else
    unlink(link);
#endif
}

static int write_file(const char *path, const void *data, size_t n)
{
    FILE *f = host_fopen(path, "wb");
    if (!f) return 0;
    int ok = fwrite(data, 1, n, f) == n;
    return fclose(f) == 0 && ok;
}

static int same_file(const char *path, const void *data, size_t n)
{
    static uint8_t buf[PLA_FILE_SIZE + 1];
    FILE *f = host_fopen(path, "rb");
    if (!f) return 0;
    size_t got = fread(buf, 1, sizeof buf, f);
    fclose(f);
    return got == n && memcmp(buf, data, n) == 0;
}

/* What a folder holds, without the list of backups. */
typedef struct Listing {
    int count, temps;
    char last[600];
} Listing;

static int on_name(void *user, const char *name)
{
    Listing *l = (Listing *)user;
    if (!strcmp(name, "saves.index")) return 0;     /* save_index.h */
    l->count++;
    l->temps += save_txn_is_temp_name(name);
    snprintf(l->last, sizeof l->last, "%s", name);
    return 0;
}

static Listing list(const char *dir)
{
    Listing l = { 0, 0, "" };
    (void)host_list_dir(dir, on_name, &l);
    return l;
}

/* Set the time of temporary files to two days ago. */
static int age_temp(void *user, const char *name)
{
    char path[HOST_PATH_MAX];
    struct utimbuf t;
    if (!save_txn_is_temp_name(name)) return 0;
    snprintf(path, sizeof path, "%s/%s", (const char *)user, name);
    t.actime = t.modtime = time(NULL) - 2 * 24 * 60 * 60;
    CHECK(utime(path, &t) == 0);
    return 0;
}

static int remove_name(void *user, const char *name)
{
    char path[HOST_PATH_MAX];
    snprintf(path, sizeof path, "%s/%s", (const char *)user, name);
    (void)host_remove(path);
    return 0;
}

static void empty_dir(const char *dir)
{
    (void)host_list_dir(dir, remove_name, (void *)dir);
}

/* ---- host_path ---------------------------------------------------------- */

static void test_names(void)
{
    static const struct { const char *path, *dir, *base; } c[] = {
        { "a.pla", ".", "a.pla" }, { "d/a.pla", "d", "a.pla" },
        { "d//a.pla", "d", "a.pla" }, { "d/e/", "d", "" },
        { "/a.pla", "/", "a.pla" }, { "/", "/", "" }, { "", ".", "" },
        { "./a", ".", "a" }, { "../a", "..", "a" },
#ifdef _WIN32
        { "d\\a.pla", "d", "a.pla" }, { "d\\e/a", "d\\e", "a" },
        { "C:\\a.pla", "C:\\", "a.pla" }, { "C:a.pla", "C:.", "a.pla" },
        { "C:\\", "C:\\", "" }, { "C:\\d\\", "C:\\", "" },
        { "\\\\srv\\share\\a", "\\\\srv\\share\\", "a" },
        { "\\\\srv\\share\\d\\a", "\\\\srv\\share\\d", "a" },
        { "\\\\srv\\share\\", "\\\\srv\\share\\", "" },
#else
        { "d\\a.pla", ".", "d\\a.pla" },    /* one name here */
#endif
    };
    char out[HOST_PATH_MAX];
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++) {
        CHECKF(host_path_dir(c[i].path, out, sizeof out) &&
               strcmp(out, c[i].dir) == 0, "dir of '%s': '%.99s'", c[i].path, out);
        CHECKF(strcmp(host_path_base(c[i].path), c[i].base) == 0,
               "base of '%s': '%s'", c[i].path, host_path_base(c[i].path));
    }
    CHECK(!host_path_dir("folder/a", out, 6) && errno == ENAMETOOLONG);
    CHECK(host_path_dir("folder/a", out, 7));

    char here[HOST_PATH_MAX], abs[HOST_PATH_MAX];
    CHECK(host_path_abs(".", here, sizeof here) && host_path_is_rooted(here));
    CHECK(host_path_abs("x/../y/./z", abs, sizeof abs) &&
          strncmp(abs, here, strlen(here)) == 0 &&
          strcmp(abs + strlen(abs) - 1, "z") == 0 && !strstr(abs, ".."));
    CHECK(!host_path_abs("", abs, sizeof abs) && !host_path_is_rooted("a/b"));
}

static void test_match_case(void)
{
    char p[64] = "Mixed/TEST.PLA";
    CHECK(host_mkdir("Mixed") && write_file("Mixed/test.pla", "x", 1));
    host_path_match_case(p);
    if (host_path_kind("mixed") == HOST_PATH_DIR) {     /* Windows, macOS */
        CHECK(strcmp(p, "Mixed/TEST.PLA") == 0);
    } else {
        CHECK(strcmp(p, "Mixed/test.pla") == 0);
        CHECK(write_file("Mixed/Test.pla", "y", 1));
        strcpy(p, "Mixed/TEST.PLA");            /* two: the first by name */
        host_path_match_case(p);
        CHECK(strcmp(p, "Mixed/Test.pla") == 0);
        strcpy(p, "Mixed/test.pla");            /* an exact name wins */
        host_path_match_case(p);
        CHECK(strcmp(p, "Mixed/test.pla") == 0);
    }
    strcpy(p, "Mixed/other.pla");
    host_path_match_case(p);
    CHECK(strcmp(p, "Mixed/other.pla") == 0);
    p[0] = 0;
    host_path_match_case(p);
    CHECK(!p[0]);
    empty_dir("Mixed");
}

static void test_unicode_and_long(void)
{
    char abs[HOST_PATH_MAX], real[HOST_PATH_MAX];
    HostStat st;
    CHECK(host_mkdir(UNICODE_DIR));
    CHECK(write_file(UNICODE_FILE, "12345", 5));
    CHECK(host_stat(UNICODE_FILE, &st) && st.kind == HOST_PATH_FILE &&
          st.size == 5 && !st.is_link && !st.online_only &&
          st.mtime > 1700000000);
    CHECK(host_path_kind(UNICODE_DIR) == HOST_PATH_DIR);
    Listing l = list(UNICODE_DIR);
    CHECK(l.count == 1 && strcmp(l.last, "\xE5\x9C\xB0\xE7\x90\x83.pla") == 0);
    CHECK(host_path_abs(UNICODE_FILE, abs, sizeof abs) && same_file(abs, "12345", 5));
    CHECK(host_path_resolve(UNICODE_FILE, real, sizeof real) &&
          same_file(real, "12345", 5));
    CHECK(host_fopen_new(UNICODE_FILE) == NULL && errno == EEXIST);
    set_env("LOVELOCK_TEST_PATH", "plain/dir");
    CHECK(host_path_getenv("LOVELOCK_TEST_PATH", abs, sizeof abs) &&
          strcmp(abs, "plain/dir") == 0);
    set_env("LOVELOCK_TEST_PATH", NULL);
    CHECK(!host_path_getenv("LOVELOCK_TEST_PATH", abs, sizeof abs));

    /* Renames: over a file, and only onto a free name. */
    CHECK(write_file(UNICODE_DIR "/b", "b", 1));
    CHECK(!host_rename_new(UNICODE_DIR "/b", UNICODE_FILE) && errno == EEXIST);
    CHECK(same_file(UNICODE_FILE, "12345", 5));
    CHECK(host_replace(UNICODE_DIR "/b", UNICODE_FILE) &&
          same_file(UNICODE_FILE, "b", 1));
    CHECK(host_rename_new(UNICODE_FILE, UNICODE_DIR "/c") &&
          host_path_kind(UNICODE_FILE) == HOST_PATH_ABSENT);
    CHECK(host_remove(UNICODE_DIR "/c"));

#ifdef _WIN32
    /* Text in the system code page, as argv and old settings have it. */
    if (GetACP() == 1252) {
        CHECK(host_path_from_native("Z\xFCrich", abs, sizeof abs) &&
              strcmp(abs, "Z\xC3\xBCrich") == 0);
        CHECK(write_file("Z\xFCrich.txt", "x", 1) &&
              host_path_kind("Z\xC3\xBCrich.txt") == HOST_PATH_FILE);
        CHECK(host_remove("Z\xC3\xBCrich.txt"));
    }
#endif

    /* A full path well over 260 characters. */
    char path[HOST_PATH_MAX], dirs[4][HOST_PATH_MAX], part[101];
    memset(part, 'p', 100);
    part[100] = 0;
    snprintf(path, sizeof path, "deep");
    for (int i = 0; i < 4; i++) {
        size_t n = strlen(path);
        snprintf(path + n, sizeof path - n, "/%s", part);
        strcpy(dirs[i], path);
    }
    CHECK(save_dir_prepare(path, "", g_err, sizeof g_err));
    CHECK(host_path_kind(path) == HOST_PATH_DIR);
    strcat(path, "/world.pla");
    CHECK(write_file(path, "deep", 4) && same_file(path, "deep", 4));
    CHECK(list(dirs[3]).count == 1 && host_remove(path));
    CHECK(list(dirs[3]).count == 0);

    /* "Cannot tell" is not "absent".  No disk takes a name this long. */
    CHECK(host_path_kind("none/a") == HOST_PATH_ABSENT);
    CHECK(host_path_kind(UNICODE_DIR "/none") == HOST_PATH_ABSENT);
    memset(path, 'e', 300);
    path[300] = 0;
    CHECK(host_path_kind(path) == HOST_PATH_ERROR);

    /* Over the limit: refused, never cut. */
    char *big = (char *)malloc(HOST_PATH_MAX + 100);
    if (big) {
        memset(big, 'a', HOST_PATH_MAX + 99);
        big[HOST_PATH_MAX + 99] = 0;
        CHECK(host_fopen(big, "wb") == NULL);
        CHECK(!save_path_check(big, "game", g_err, sizeof g_err));
        CHECK(!save_dir_prepare(big, "game", g_err, sizeof g_err));
        CHECK(!save_temp_name("folder/a.pla", path, 12) && !path[0]);
        free(big);
    }
}

/* ---- save_paths --------------------------------------------------------- */

static void test_where(void)
{
    static const struct { const char *path; int ok; } c[] = {
        { "game/a.pla", 0 }, { "game/sub/a.pla", 0 }, { "link/a.pla", 0 },
        { "link/sub/a.pla", 0 }, { "game/none/deep/a.pla", 0 },
        { "link/none/a.pla", 0 }, { "saves/../game/a.pla", 0 },
        { "a.pla", 1 }, { "saves/a.pla", 1 }, { "saves/none/deep/a.pla", 1 },
        { "game2/a.pla", 1 }, { "none/a.pla", 1 },
#ifdef _WIN32
        { "GAME\\a.pla", 0 }, { "link\\sub\\a.pla", 0 }, { "saves\\a.pla", 1 },
#endif
    };
    CHECK(host_mkdir("game") && host_mkdir("game/sub") && host_mkdir("game2"));
    CHECK(host_mkdir("saves") && link_dir("link", "game"));
    HostStat st;
    CHECK(host_stat("link", &st) && st.is_link && st.kind == HOST_PATH_DIR);
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++) {
        char abs[HOST_PATH_MAX];
        g_err[0] = 0;
        int ok = save_path_check(c[i].path, "game", g_err, sizeof g_err);
        CHECKF(ok == c[i].ok && (g_err[0] == 0) == c[i].ok, "%s: %d %s",
               c[i].path, ok, g_err);
        CHECKF(host_path_abs(c[i].path, abs, sizeof abs) &&
               save_path_check(abs, "link", g_err, sizeof g_err) == c[i].ok,
               "absolute, game folder by link: %s", c[i].path);
        CHECK(save_path_check(c[i].path, "", g_err, sizeof g_err));
        CHECK(save_path_check(c[i].path, NULL, g_err, sizeof g_err));
    }
#ifndef _WIN32
    /* The file itself is a link; Windows needs a privilege to make one. */
    CHECK(write_file("game/orig.pla", "x", 1));
    CHECK(symlink("../game/orig.pla", "saves/l.pla") == 0);
    CHECK(!save_path_check("saves/l.pla", "game", g_err, sizeof g_err));
    CHECK(unlink("saves/l.pla") == 0 && remove("game/orig.pla") == 0);
#endif

    /* Creating folders: all of them, but none in the game folder. */
    CHECK(save_dir_prepare("saves/x/y", "game", g_err, sizeof g_err));
    CHECK(host_path_kind("saves/x/y") == HOST_PATH_DIR);
    CHECK(save_dir_prepare("saves/x/y/", "game", g_err, sizeof g_err));
    CHECK(rmdir("saves/x/y") == 0 && rmdir("saves/x") == 0);
    static const char *const bad[] = {
        "game", "game/new", "game/new/deep", "link/new", "saves/../game/new",
#ifdef _WIN32
        "game\\new", "link\\new\\deep",
#endif
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
        CHECKF(!save_dir_prepare(bad[i], "game", g_err, sizeof g_err), "%s", bad[i]);
    CHECK(list("game").count == 1);
    CHECK(write_file("saves/file", "x", 1));
    CHECK(!save_dir_prepare("saves/file/sub", "game", g_err, sizeof g_err));
    CHECK(!save_dir_prepare("saves/file", "game", g_err, sizeof g_err));
    CHECK(host_remove("saves/file"));

    /* Started in the game folder: its plain names still work, full paths and
     * other folders are judged as usual. */
    char abs[HOST_PATH_MAX];
    CHECK(host_path_abs("game/a.pla", abs, sizeof abs) && chdir("game") == 0);
    CHECK(save_path_check("a.pla", ".", g_err, sizeof g_err));
    CHECK(save_dir_prepare("work/backups", ".", g_err, sizeof g_err));
    CHECK(rmdir("work/backups") == 0 && rmdir("work") == 0);
    CHECK(!save_path_check(abs, ".", g_err, sizeof g_err));
    CHECK(chdir("..") == 0);

    char out[100];
    set_env("SIMEARTH_BACKUP_DIR", NULL);
    CHECK(save_dir_path(SAVE_DIR_BACKUPS, out, sizeof out) &&
          strcmp(out, "work/backups") == 0);
    set_env("SIMEARTH_BACKUP_DIR", "else/where");
    CHECK(save_dir_path(SAVE_DIR_BACKUPS, out, sizeof out) &&
          strcmp(out, "else/where") == 0);
    CHECK(!save_dir_path(SAVE_DIR_BACKUPS, out, 5));    /* no silent default */
    CHECK(save_dir_path(SAVE_DIR_PLAYER, out, sizeof out) && strcmp(out, ".") == 0);
    CHECK(save_dir_path(SAVE_DIR_AUTOSAVES, out, sizeof out) &&
          strcmp(out, "work/autosaves") == 0);
    set_env("SIMEARTH_BACKUP_DIR", NULL);

    /* A Save folder moves the player's own saves and nothing else. */
    static char big[HOST_PATH_MAX + 1];
    memset(big, 'x', sizeof big - 1);
    CHECK(save_player_path("a.pla", out, sizeof out) && strcmp(out, "a.pla") == 0);
    CHECK(save_dir_set_player("sync/planets") && !save_dir_set_player(big));
    CHECK(save_dir_path(SAVE_DIR_PLAYER, out, sizeof out) &&
          strcmp(out, "sync/planets") == 0);
    CHECK(save_player_path("a.pla", out, sizeof out) &&
          strncmp(out, "sync/planets", 12) == 0 && strcmp(host_path_base(out), "a.pla") == 0);
    CHECK(host_path_kind("sync") == HOST_PATH_ABSENT);  /* asking makes nothing */
    CHECK(!save_player_path("a.pla", out, 12));
    CHECK(save_dir_set_player("sync/") && save_player_path("a.pla", out, sizeof out) &&
          strcmp(out, "sync/a.pla") == 0);
    CHECK(save_dir_path(SAVE_DIR_QUICK, out, sizeof out) && strcmp(out, "work/quick") == 0);
    CHECK(save_dir_path(SAVE_DIR_AUTOSAVES, out, sizeof out) &&
          strcmp(out, "work/autosaves") == 0);
    CHECK(save_dir_path(SAVE_DIR_BACKUPS, out, sizeof out) &&
          strcmp(out, "work/backups") == 0);
    CHECK(save_dir_set_player("") && save_dir_path(SAVE_DIR_PLAYER, out, sizeof out) &&
          strcmp(out, ".") == 0);
}

static void test_name_rules(void)
{
    static const struct { const char *in, *out; } c[] = {
        { "Random World", "Random World" }, { "a/b\\c:d", "a_b_c_d" },
        { "x*?\"<>|\ty", "x_______y" }, { "dots. . ", "dots" }, { "...", "" },
        { "", "" }, { "St. Helens", "St. Helens" }, { "con", "_con" },
        { "NUL.txt", "_NUL.txt" }, { "Com1", "_Com1" }, { "lpt9.a.b", "_lpt9.a.b" },
        { "aux .x", "_aux .x" }, { "console", "console" }, { "com", "com" },
        { "comx", "comx" }, { "Z\xC3\xBCrich", "Z\xC3\xBCrich" },
    };
    char out[HOST_PATH_MAX], name[400];
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++) {
        save_name_clean(c[i].in, out, sizeof out);
        CHECKF(strcmp(out, c[i].out) == 0, "'%s' -> '%.99s'", c[i].in, out);
    }
    save_name_clean("ab\xC3\xBC", out, 4);              /* no half character */
    CHECK(strcmp(out, "ab") == 0);
    memset(name, 'n', 399);
    name[399] = 0;
    save_name_clean(name, out, sizeof out);
    CHECK(strlen(out) == 100);

    static const struct { const char *in, *out; } s[] = {
        { "d/alt.pla", "alt" }, { "my_planet_2.pla", "my_planet_2" },
        { "a b.c.pla", "a_b.c" }, { "Z\xC3\xBCrich.pla", "Z_rich" },
        { "noext", "noext" }, { ".pla", "s" },
    };
    for (size_t i = 0; i < sizeof s / sizeof s[0]; i++) {
        save_backup_stem(s[i].in, out, 80);
        CHECKF(strcmp(out, s[i].out) == 0, "stem '%s' -> '%s'", s[i].in, out);
    }
    save_backup_stem(name, out, 80);
    CHECK(strlen(out) == 64);

    /* Temporary names are recognized, unique, and fit a long file name. */
    char two[HOST_PATH_MAX];
    CHECK(save_temp_name("d/a.pla", out, sizeof out) &&
          strncmp(out, "d/~$a.pla.", 10) == 0);
    CHECK(save_temp_name("d/a.pla", two, sizeof two) && strcmp(out, two) != 0);
    CHECK(save_temp_name_pid(host_path_base(out)) == save_current_pid());
    CHECK(save_temp_name_pid("a.pla") == 0 && save_temp_name_pid("x.lvtmp") == 0 &&
          save_temp_name_pid("a.12-.lvtmp") == 0 && save_temp_name_pid(".1-2.lvtmp") == 0);
    CHECK(save_temp_name(name, out, sizeof out) && strlen(out) < 240 &&
          save_temp_name_pid(out) == save_current_pid());
}

/* The game folder is on a stick that is pulled out, or on a lost network drive. */
static void test_game_folder_gone(void)
{
    static SaveBackupRecord rec;
    CHECK(host_mkdir("gone") && host_mkdir("gone/sub") && host_mkdir("safe"));
    CHECK(write_file("safe/w.pla", "world", 5));
    export_root_remember("gone");
    CHECK(save_path_check("safe/w.pla", "gone", g_err, sizeof g_err));
    CHECK(!save_path_check("gone/w.pla", "gone", g_err, sizeof g_err));

    CHECK(host_replace("gone", "moved"));
#ifdef _WIN32
    /* It has another name now, but it is the same folder. */
    CHECK(!save_path_check("moved/w.pla", "gone", g_err, sizeof g_err));
    CHECK(!save_path_check("moved/sub/w.pla", "gone", g_err, sizeof g_err));
    CHECK(!save_dir_prepare("moved/new", "gone", g_err, sizeof g_err));
#endif
    for (int there = 1; there >= 0; there--) {
        if (!there) CHECK(rmdir("moved/sub") == 0 && rmdir("moved") == 0);
        /* Saves and backups elsewhere go on. */
        CHECK(save_path_check("safe/w.pla", "gone", g_err, sizeof g_err));
        CHECK(save_path_check("w.pla", "gone", g_err, sizeof g_err));
        CHECK(save_dir_prepare("safe/a/b", "gone", g_err, sizeof g_err));
        CHECK(rmdir("safe/a/b") == 0 && rmdir("safe/a") == 0);
        set_env("SIMEARTH_BACKUP_DIR", "safe/kept");
        CHECKF(save_backup_make("safe/w.pla", "gone", &rec, g_err, sizeof g_err),
               "%.200s", g_err);
        CHECK(same_file(rec.path, "world", 5) && host_remove(rec.path));
        CHECK(host_remove("safe/kept/saves.index") && rmdir("safe/kept") == 0);
        SaveTxn *t = save_txn_begin("safe/w.pla", "gone", 1, NULL);
        CHECK(t != NULL);
        if (t) save_txn_end(t);
        /* Nothing is put where it was. */
        CHECK(!save_path_check("gone/w.pla", "gone", g_err, sizeof g_err));
        CHECK(!save_path_check("safe/../gone/w.pla", "gone", g_err, sizeof g_err));
        CHECK(!save_dir_prepare("gone/new", "gone", g_err, sizeof g_err));
        CHECK(host_path_kind("gone") == HOST_PATH_ABSENT);
        /* Exports can wait, so they stay strict. */
        CHECK(export_dir_check("safe", "gone", g_err, sizeof g_err) != 0);
    }
    /* Never seen at all, so there is nothing to compare with. */
    CHECK(save_path_check("safe/w.pla", "no_such_game", g_err, sizeof g_err));
    set_env("SIMEARTH_BACKUP_DIR", NULL);
    CHECK(host_remove("safe/w.pla") && rmdir("safe") == 0);
}

/* ---- saves and backups -------------------------------------------------- */

static uint8_t g_old[PLA_FILE_SIZE], g_new[PLA_FILE_SIZE];

static int no_backup(const char *dest)
{
    (void)dest;
    return 0;
}

static int on_replace(const char *dest)
{
    CHECKF(save_backup_make(dest, "game", NULL, g_err, sizeof g_err), "%.200s", g_err);
    return 1;
}

static void save_over(const char *path)
{
    SaveTxn *t = save_txn_begin(path, "game", 1, on_replace);
    CHECKF(t != NULL, "cannot start a save to %s", path);
    if (!t) return;
    CHECK(save_txn_write(t, g_new, sizeof g_new) == (long)sizeof g_new);
    CHECK(save_txn_end(t) == SAVE_TXN_PUBLISHED);
    CHECK(same_file(path, g_new, sizeof g_new));
}

static void test_saves(void)
{
    memset(g_old, 1, sizeof g_old);
    memset(g_new, 2, sizeof g_new);
    memcpy(g_old + 0x41, "CITYMCRP", 8);
    memcpy(g_new + 0x41, "CITYMCRP", 8);
    set_env("SIMEARTH_BACKUP_DIR", "kept/" UNICODE_DIR);
#ifdef _WIN32
    {   /* _putenv_s would read this as the system code page. */
        wchar_t w[200];
        CHECK(host_text_wide("kept/" UNICODE_DIR, w, 200) &&
              _wputenv_s(L"SIMEARTH_BACKUP_DIR", w) == 0);
    }
#endif
    CHECK(write_file(UNICODE_FILE, g_old, sizeof g_old));
    save_over(UNICODE_FILE);
    Listing l = list("kept/" UNICODE_DIR);
    CHECK(l.count == 1 && strncmp(l.last, "__", 2) == 0);
    char path[HOST_PATH_MAX], name[256];
    snprintf(path, sizeof path, "kept/%s/%s", UNICODE_DIR, l.last);
    CHECK(same_file(path, g_old, sizeof g_old));
    empty_dir("kept/" UNICODE_DIR);

    /* A caller that needs the backup, such as a restore, can stop the save. */
    CHECK(write_file("saves/keep.pla", g_old, sizeof g_old));
    SaveTxn *t = save_txn_begin("saves/keep.pla", "game", 1, no_backup);
    CHECK(t && save_txn_write(t, g_new, sizeof g_new) == 0);
    CHECK(t && save_txn_end(t) == SAVE_TXN_FAILED);
    CHECK(same_file("saves/keep.pla", g_old, sizeof g_old));
    CHECK(list("saves").count == 1 && host_remove("saves/keep.pla"));

    /* No caller can start a save in the game folder. */
    errno = 0;
    CHECK(!save_txn_begin("link/a.pla", "game", 1, NULL) && errno == EPERM);
    CHECK(list("game").count == 1);

    /* The longest name the disk takes leaves no room for a suffix. */
    memset(name, 'L', 251);
    strcpy(name + 251, ".pla");
    snprintf(path, sizeof path, "saves/%s", name);
    CHECK(write_file(path, g_old, sizeof g_old));
    save_over(path);
    CHECK(list("saves").count == 1 && host_remove(path));
    CHECK(list("kept/" UNICODE_DIR).count == 1);
    empty_dir("kept/" UNICODE_DIR);
    set_env("SIMEARTH_BACKUP_DIR", NULL);
}

static void test_backups(const char *self)
{
    static SaveBackupRecord rec, again;
    char want[HOST_PATH_MAX];
    set_env("SIMEARTH_BACKUP_DIR", "kept");
    CHECK(write_file("saves/w.pla", g_old, sizeof g_old));
    CHECK(save_backup_make("saves/w.pla", "game", &rec, g_err, sizeof g_err));
    CHECK(host_path_abs("saves/w.pla", want, sizeof want) &&
          strcmp(rec.origin, want) == 0);
    CHECK(rec.size == sizeof g_old && rec.time_utc > 1700000000);
    CHECK(strncmp(rec.path, "kept/w_2", 8) == 0 &&
          strlen(rec.path) == strlen("kept/w_YYYYMMDD-HHMMSS-mmm-001.pla"));
    CHECK(same_file(rec.path, g_old, sizeof g_old));
    CHECK(same_file("saves/w.pla", g_old, sizeof g_old));
    /* Many in a row never overwrite each other. */
    for (int i = 0; i < 20; i++) {
        CHECK(save_backup_make("saves/w.pla", "game", &again, g_err, sizeof g_err));
        CHECK(strcmp(again.path, rec.path) != 0);
    }
    int files = list("kept").count, temps = list("kept").temps;
    CHECK(files == 21 + 1 && temps == 0);       /* and one folder */

    /* A copy that fails leaves nothing. */
    set_env("SIMEARTH_SAVE_FAULT", "backup");
    g_err[0] = 0;
    CHECK(!save_backup_make("saves/w.pla", "game", &again, g_err, sizeof g_err));
    CHECK(g_err[0] && list("kept").count == files);
    set_env("SIMEARTH_SAVE_FAULT", NULL);
    CHECK(!save_backup_make("saves/none.pla", "game", NULL, g_err, sizeof g_err));
    CHECK(list("kept").count == files);

    /* A copy cut off by a crash never has a backup's name.  A backup made a day
     * later clears it away. */
    set_env("SIMEARTH_SAVE_FAULT", "backup-kill");
#ifdef _WIN32
    int rc = (int)_spawnl(_P_WAIT, self, "save_paths_test", "backup", NULL);
#else
    int rc = -1;
    pid_t pid = fork();
    if (pid == 0) { execl(self, self, "backup", (char *)NULL); _exit(1); }
    if (pid > 0 && waitpid(pid, &rc, 0) == pid) rc = WEXITSTATUS(rc);
#endif
    set_env("SIMEARTH_SAVE_FAULT", NULL);
    CHECKF(rc == 9, "child ended with %d", rc);
    Listing left = list("kept");
    CHECK(left.count == files + 1 && left.temps == 1);
    CHECK(save_txn_sweep_stale("kept") == 0);
    (void)host_list_dir("kept", age_temp, "kept");
    CHECK(save_backup_make("saves/w.pla", "game", NULL, g_err, sizeof g_err));
    CHECK(list("kept").count == files + 1 && list("kept").temps == 0);

    /* Never in the game folder, not even through a link. */
    static const char *const bad[] = { "game", "game/b", "link", "link/b/c" };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        set_env("SIMEARTH_BACKUP_DIR", bad[i]);
        CHECKF(!save_backup_make("saves/w.pla", "game", NULL, g_err, sizeof g_err),
               "backup allowed in %s", bad[i]);
        CHECK(strstr(g_err, "game folder") != NULL);
    }
    CHECK(list("game").count == 1 && list("game/sub").count == 0);
    set_env("SIMEARTH_BACKUP_DIR", NULL);

    static const struct { const char *v; int on; } c[] = {
        { NULL, 1 }, { "", 1 }, { "1", 1 }, { "yes", 1 }, { "nonsense", 1 },
        { "0", 0 }, { "OFF", 0 }, { "no", 0 }, { "False", 0 },
    };
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++) {
        set_env("SIMEARTH_SAVE_BACKUPS", c[i].v);
        CHECKF(save_backup_enabled() == c[i].on, "%s", c[i].v ? c[i].v : "unset");
    }
    set_env("SIMEARTH_SAVE_BACKUPS", NULL);
}

int main(int argc, char **argv)
{
    char self[HOST_PATH_MAX];
    if (argc > 1)       /* the child that dies half way */
        return save_backup_make("saves/w.pla", "game", NULL, g_err, sizeof g_err);
    CHECK(host_path_abs(argv[0], self, sizeof self));
    test_names();
    test_match_case();
    test_unicode_and_long();
    test_where();
    test_name_rules();
    test_game_folder_gone();
    test_saves();
    test_backups(self);
    unlink_dir("link");         /* before anyone empties this folder */
    return ht_finish("save_paths");
}
