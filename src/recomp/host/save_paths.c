/* save_paths.c - see save_paths.h. */
#include "save_paths.h"
#include "export_file.h"
#include "host_path.h"
#include "host_text.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

/* Dropbox, OneDrive and Nextcloud leave out names that start like this
 * (docs/CLOUD_SAVES.md). */
#define TEMP_PREFIX     "~$"
#define TEMP_SUFFIX     ".lvtmp"
#define TEMP_BASE_MAX   200     /* of the 255 that file systems allow */
#define NAME_MAX_BYTES  100

/* ---- may I write here? -------------------------------------------------- */

/* errno EPERM: in the game folder.  EINVAL: the name cannot be used. */
static int refuse(char *err, size_t n, const char *text, int code)
{
    snprintf(err, n, "%s", text);
    errno = code;
    return 0;
}

/* Is dir below the game folder, going by the text of the paths alone? */
static int named_inside(const char *dir, const char *game_dir)
{
    char d[HOST_PATH_MAX], g[HOST_PATH_MAX];
    if (!host_path_abs(dir, d, sizeof d) || !host_path_abs(game_dir, g, sizeof g))
        return 0;
    size_t i = 0, n = strlen(g);
    while (n > 1 && (g[n - 1] == '/' || g[n - 1] == '\\')) n--;
#ifdef _WIN32
    while (i < n && tolower((unsigned char)d[i]) == tolower((unsigned char)g[i])) i++;
#else
    while (i < n && d[i] == g[i]) i++;
#endif
    return i == n && (!d[n] || d[n] == '/' || d[n] == '\\' || n == 1);
}

/* 1 or 0, or -1 if neither the disk nor what was remembered can tell. */
static int is_inside(const char *dir, const char *game_dir)
{
    int in = export_dir_is_inside(dir, game_dir);
    return in >= 0 ? in : export_dir_was_inside(dir, game_dir);
}

/* Check the nearest folder that exists, from dir upwards.  Changes dir. */
static int check_folder(char *dir, const char *game_dir, char *err, size_t n)
{
    static int logged;
    int named = named_inside(dir, game_dir);
    while (host_path_kind(dir) != HOST_PATH_DIR) {
        size_t before = strlen(dir);
        if (!host_path_dir(dir, dir, HOST_PATH_MAX) || strlen(dir) >= before)
            break;
    }
    int in = export_dir_is_inside(dir, game_dir);
    if (in == 0) return 1;
    if (in < 0) in = named || export_dir_was_inside(dir, game_dir) > 0;
    if (in)
#ifdef __WIIU__
        /* There is no dialog to choose a folder with. */
        return refuse(err, n, host_text("save.in_game_dir_wiiu",
            "This is in your original game folder. Set another game_dir."), EPERM);
#else
        return refuse(err, n, host_text("save.in_game_dir",
            "This is in your original game folder. Choose another folder."), EPERM);
#endif
    if (!logged++)
        fprintf(stderr, "[SAVE] cannot check '%s' against the game folder '%s'; "
                "saving anyway\n", dir, game_dir);
    return 1;
}

static int allowed_by_cwd(const char *path, const char *game_dir)
{
    return !game_dir || !*game_dir ||
           (!host_path_is_rooted(path) &&
            is_inside(".", game_dir) > 0);
}

int save_path_check(const char *path, const char *game_dir,
                    char *err, size_t err_n)
{
    char file[HOST_PATH_MAX], dir[HOST_PATH_MAX];
    HostStat st;
    if (allowed_by_cwd(path, game_dir)) return 1;
    int ok = snprintf(file, sizeof file, "%s", path) < (int)sizeof file;
    if (ok && host_stat(path, &st) && st.is_link &&
        !host_path_resolve(path, file, sizeof file))
        snprintf(file, sizeof file, "%s", path);    /* its own folder decides */
    if (!ok || !host_path_dir(file, dir, sizeof dir))
        return refuse(err, err_n, host_text("save.path_unusable",
                                            "This file name cannot be used."), EINVAL);
    return check_folder(dir, game_dir, err, err_n);
}

int save_dir_prepare(const char *dir, const char *game_dir,
                     char *err, size_t err_n)
{
    char path[HOST_PATH_MAX], check[HOST_PATH_MAX];
    int free_choice = allowed_by_cwd(dir, game_dir);
    int len = snprintf(path, sizeof path, "%s", dir);
    if (len <= 0 || (size_t)len >= sizeof path)
        return refuse(err, err_n, host_text("save.path_unusable",
                                            "This file name cannot be used."), EINVAL);
    memcpy(check, path, (size_t)len + 1);
    if (!free_choice && !check_folder(check, game_dir, err, err_n)) return 0;
    /* Before each step, check the folder it would be created in. */
    for (int i = 1; i <= len; i++) {
        char c = path[i];
        if (c && c != '/'
#ifdef _WIN32
            && c != '\\'
#endif
            ) continue;
        path[i] = 0;
        if (host_path_kind(path) == HOST_PATH_ABSENT &&
            host_path_dir(path, check, sizeof check) &&
            host_path_kind(check) == HOST_PATH_DIR) {
            if (!free_choice && !check_folder(check, game_dir, err, err_n))
                return 0;
            (void)host_mkdir(path);     /* the result is checked below */
        }
        path[i] = c;
    }
    if (host_path_kind(dir) != HOST_PATH_DIR)
        return refuse(err, err_n, host_text("save.dir_missing",
                                            "This folder cannot be created."), ENOENT);
    if (free_choice) return 1;
    memcpy(check, path, (size_t)len + 1);
    return check_folder(check, game_dir, err, err_n);
}

/* ---- locations ---------------------------------------------------------- */

static char g_player_dir[HOST_PATH_MAX];

int save_dir_set_player(const char *dir)
{
    size_t len = strlen(dir);
    if (len >= sizeof g_player_dir) return 0;
    memcpy(g_player_dir, dir, len + 1);
    return 1;
}

int save_player_path(const char *name, char *out, size_t n)
{
    size_t len = strlen(g_player_dir);
    int sep = len && g_player_dir[len - 1] != '/' && g_player_dir[len - 1] != '\\';
#ifdef _WIN32
    const char *slash = "\\";
#else
    const char *slash = "/";
#endif
    return snprintf(out, n, "%s%s%s", g_player_dir, sep ? slash : "", name) < (int)n;
}

int save_dir_path(SaveDirKind kind, char *out, size_t n)
{
    static const char *const names[] = {
        ".", "work/quick", "work/autosaves", "work/backups"
    };
    if (kind == SAVE_DIR_BACKUPS) {
        const char *set = getenv("SIMEARTH_BACKUP_DIR");
        if (set && *set) return host_path_getenv("SIMEARTH_BACKUP_DIR", out, n);
    }
    if (kind == SAVE_DIR_PLAYER && g_player_dir[0])
        return snprintf(out, n, "%s", g_player_dir) < (int)n;
    return snprintf(out, n, "%s", names[kind]) < (int)n;
}

/* ---- names -------------------------------------------------------------- */

static int is_device_name(const char *name)
{
    static const char *const plain[] = { "con", "prn", "aux", "nul" };
    char low[5] = "";
    size_t len = strcspn(name, ".");
    while (len > 0 && name[len - 1] == ' ') len--;
    if (len < 3 || len > 4) return 0;
    for (size_t i = 0; i < len; i++)
        low[i] = (char)tolower((unsigned char)name[i]);
    for (int i = 0; i < 4; i++)
        if (strcmp(low, plain[i]) == 0) return 1;
    return len == 4 && isdigit((unsigned char)low[3]) &&
           (strncmp(low, "com", 3) == 0 || strncmp(low, "lpt", 3) == 0);
}

/* Bytes of s to keep for at most max, without splitting a character. */
static size_t cut_utf8(const char *s, size_t max)
{
    size_t n = strlen(s);
    if (n <= max) return n;
    for (n = max; n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80; n--) { }
    return n;
}

void save_name_clean(const char *text, char *out, size_t n)
{
    char buf[NAME_MAX_BYTES + 2];
    size_t len = cut_utf8(text, NAME_MAX_BYTES);
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)text[i];
        buf[i] = c < 0x20 || c == 0x7F || strchr("\\/:*?\"<>|", c) ? '_' : (char)c;
    }
    while (len > 0 && (buf[len - 1] == ' ' || buf[len - 1] == '.')) len--;
    buf[len] = 0;
    if (is_device_name(buf)) {
        memmove(buf + 1, buf, len + 1);
        buf[0] = '_';
    }
    if (n == 0) return;
    len = cut_utf8(buf, n - 1);
    memcpy(out, buf, len);
    out[len] = 0;
}

void save_backup_stem(const char *path, char *out, size_t n)
{
    const char *base = host_path_base(path);
    const char *dot = strrchr(base, '.');
    size_t len = dot ? (size_t)(dot - base) : strlen(base), j = 0;
    for (size_t i = 0; i < len && j + 1 < n && j < 64; i++) {
        unsigned char c = (unsigned char)base[i];
        if (i > 0 && (c & 0xC0) == 0x80) continue;      /* one "_" each */
        out[j++] = c < 0x80 && (isalnum(c) || strchr("-_.", c)) ? (char)c : '_';
    }
    if (j == 0 && n > 1) out[j++] = 's';
    out[j] = 0;
}

long save_current_pid(void)
{
#ifdef _WIN32
    return (long)_getpid();
#else
    return (long)getpid();
#endif
}

int save_temp_name(const char *dest, char *out, size_t n)
{
    static unsigned seq;
    const char *base = host_path_base(dest);
    size_t dir = (size_t)(base - dest), keep = cut_utf8(base, TEMP_BASE_MAX);
    int len = snprintf(out, n, "%.*s" TEMP_PREFIX "%.*s.%ld-%u" TEMP_SUFFIX, (int)dir, dest,
                       (int)keep, base, save_current_pid(), ++seq);
    if (len > 0 && (size_t)len < n) return 1;
    if (n) out[0] = 0;
    errno = ENAMETOOLONG;
    return 0;
}

/* Match "<anything>.<pid>-<n>.lvtmp": the prefix is newer than the rest, and the
 * settings file does without it. */
long save_temp_name_pid(const char *name)
{
    size_t len = strlen(name), suffix = sizeof TEMP_SUFFIX - 1;
    if (len <= suffix || strcmp(name + len - suffix, TEMP_SUFFIX) != 0) return 0;
    const char *end = name + len - suffix, *p = end;
    while (p > name && isdigit((unsigned char)p[-1])) p--;
    if (p == end || p == name || p[-1] != '-') return 0;
    const char *dash = --p;
    while (p > name && isdigit((unsigned char)p[-1])) p--;
    if (p == dash || p - name < 2 || p[-1] != '.') return 0;
    return strtol(p, NULL, 10);
}
