/*
 * save_paths_test.c - host paths, where saves may go, names.
 *
 * host-test-sources: src/recomp/host/host_path.c src/recomp/host/save_paths.c
 * host-test-sources: src/recomp/host/save_txn.c
 * host-test-sources: src/recomp/host/export_file.c src/recomp/host/pla_file.c
 * host-test-sources: src/recomp/host/host_text.c
 */
#ifndef _WIN32
#define _XOPEN_SOURCE 700
#endif
#include "host_test.h"
#include "recomp/host/export_file.h"
#include "recomp/host/host_path.h"
#include "recomp/host/pla_file.h"
#include "recomp/host/save_paths.h"
#include "recomp/host/save_txn.h"
#include <errno.h>
#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#include <process.h>
#define chdir _chdir
#define rmdir _rmdir
#else
#include <sys/wait.h>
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

/* What a folder holds. */
typedef struct Listing {
    int count, temps;
    char last[600];
} Listing;

static int on_name(void *user, const char *name)
{
    Listing *l = (Listing *)user;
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
    /* Not knowing means no. */
    CHECK(!save_path_check("saves/a.pla", "no_such_game", g_err, sizeof g_err));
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
          strncmp(out, "d/a.pla.", 8) == 0);
    CHECK(save_temp_name("d/a.pla", two, sizeof two) && strcmp(out, two) != 0);
    CHECK(save_temp_name_pid(host_path_base(out)) == save_current_pid());
    CHECK(save_temp_name_pid("a.pla") == 0 && save_temp_name_pid("x.lvtmp") == 0 &&
          save_temp_name_pid("a.12-.lvtmp") == 0 && save_temp_name_pid(".1-2.lvtmp") == 0);
    CHECK(save_temp_name(name, out, sizeof out) && strlen(out) < 240 &&
          save_temp_name_pid(out) == save_current_pid());
}

int main(void)
{
    test_names();
    test_unicode_and_long();
    test_where();
    test_name_rules();
    unlink_dir("link");         /* before anyone empties this folder */
    return ht_finish("save_paths");
}
