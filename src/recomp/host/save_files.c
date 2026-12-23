/* save_files.c - see save_files.h. */
#include "save_files.h"

#include "host_path.h"
#include "host_text.h"
#include "pla_file.h"
#include "save_paths.h"
#include "save_sync.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COPIES_MAX 999

static int say(char *err, size_t n, const char *text)
{
    snprintf(err, n, "%s", text);
    return 0;
}

static size_t without_pla(const char *name)
{
    size_t n = strlen(name);
    const char *e = name + (n > 4 ? n - 4 : 0);
    return n > 4 && e[0] == '.' && (e[1] | 32) == 'p' && (e[2] | 32) == 'l' &&
           (e[3] | 32) == 'a' ? n - 4 : n;
}

/* May files be changed in this folder?  Asking with a full path leaves out the
 * exception that save_path_check() makes for runs inside the game folder. */
static int folder_ok(const char *dir, const char *game_dir, char *err, size_t n)
{
    char full[HOST_PATH_MAX], probe[HOST_PATH_MAX];
    if (!host_path_abs(dir, full, sizeof full) ||
        snprintf(probe, sizeof probe, "%s/~$lovelock", full) >= (int)sizeof probe)
        return say(err, n, host_text("save.path_unusable",
                                     "This file name cannot be used."));
    return save_path_check(probe, game_dir, err, n);
}

/* May this file be renamed or removed?  Fills full with its absolute path. */
static int file_ok(const char *path, const char *game_dir, char full[HOST_PATH_MAX],
                   char *err, size_t n)
{
    char dir[HOST_PATH_MAX];
    HostStat st;
    const char *base = host_path_base(path);
    if (without_pla(base) == strlen(base) || !host_path_abs(path, full, HOST_PATH_MAX) ||
        !host_path_dir(full, dir, sizeof dir))
        return say(err, n, host_text("save.path_unusable",
                                     "This file name cannot be used."));
    if (!host_stat(full, &st))
        return say(err, n, host_text("saves.gone", "This file is no longer there."));
    if (st.kind != HOST_PATH_FILE)
        return say(err, n, host_text("saves.not_file", "This is not a planet file."));
    /* Its folder, and for a link also where that leads. */
    return folder_ok(dir, game_dir, err, n) && save_path_check(full, game_dir, err, n);
}

/* Copy everything, also what follows the planet in a padded file. */
static int copy_bytes(const char *from, FILE *out, int *unread)
{
    char buf[16384];
    size_t n;
    FILE *in = host_fopen_wait(from, "rb");
    *unread = 1;
    if (!in) return 0;
    int ok = 1;
    errno = 0;
    while (ok && (n = fread(buf, 1, sizeof buf, in)) > 0)
        if (fwrite(buf, 1, n, out) != n) ok = *unread = 0;
    int e = errno;
    if (ferror(in)) ok = 0;
    fclose(in);
    errno = e;
    return ok;
}

static int can_load(const char *path)
{
    size_t size;
    uint8_t *data = pla_file_read(path, &size);
    int ok = data && !pla_load_check(data, size > PLA_FILE_SIZE ? PLA_FILE_SIZE : size,
                                     NULL);
    free(data);
    return ok;
}

/* "earth (2)" is a copy of "earth", so its copy is "earth (3)". */
static size_t copy_stem(const char *name)
{
    size_t n = strlen(name), i = n;
    if (n < 5 || name[n - 1] != ')') return n;
    for (i = n - 1; i > 0 && isdigit((unsigned char)name[i - 1]); i--) { }
    return i < n - 1 && i > 2 && name[i - 1] == '(' && name[i - 2] == ' ' ? i - 2 : n;
}

int save_file_copy(const char *from, const char *dir, const char *name,
                   const char *game_dir, char *out, size_t n,
                   char *err, size_t err_n)
{
    char stem[128], temp[HOST_PATH_MAX], why[HOST_PATH_MAX + 200];
    const char *sep = strcmp(dir, ".") ? "/" : "";
    const char *head = *sep ? dir : "";
    int unread = 0, bad = 0;
    if (!folder_ok(dir, game_dir, err, err_n)) return 0;
    save_name_clean(name, stem, sizeof stem);
    if (!stem[0]) snprintf(stem, sizeof stem, "%s", host_text("saves.unnamed", "planet"));
    if (snprintf(out, n, "%s%s%s.pla", head, sep, stem) >= (int)n ||
        !save_temp_name(out, temp, sizeof temp))
        return say(err, err_n, host_text("save.path_unusable",
                                         "This file name cannot be used."));
    FILE *f = host_fopen_new(temp);
    int ok = f && copy_bytes(from, f, &unread) && host_fsync(f);
    int e = errno;
    if (f && fclose(f) != 0 && ok) { ok = 0; e = errno; }
    if (ok && !can_load(temp)) { ok = 0; bad = 1; }
    if (ok) {
        int base = (int)copy_stem(stem);
        ok = host_rename_new(temp, out);
        for (int i = 2; !ok && errno == EEXIST && i <= COPIES_MAX; i++) {
            if (snprintf(out, n, "%s%s%.*s (%d).pla", head, sep, base, stem, i) >= (int)n) {
                errno = ENAMETOOLONG;
                break;
            }
            ok = host_rename_new(temp, out);
        }
        e = errno;
    }
    if (ok) return 1;
    if (f) (void)host_remove(temp);
    if (bad)
        return say(err, err_n, host_text("saves.copy_bad",
                                         "Not copied: the file is damaged."));
    if (unread) save_read_problem(from, e, why, sizeof why);
    else save_write_problem(out, e, why, sizeof why);
    snprintf(err, err_n, host_text("saves.copy_failed", "Not copied: %s"), why);
    return 0;
}

int save_file_rename(const char *path, const char *name, const char *game_dir,
                     char *out, size_t n, char *err, size_t err_n)
{
    char full[HOST_PATH_MAX], text[512], clean[128], why[HOST_PATH_MAX + 200];
    if (!file_ok(path, game_dir, full, err, err_n)) return 0;
    snprintf(text, sizeof text, "%.*s", (int)without_pla(name), name);
    save_name_clean(text, clean, sizeof clean);
    if (!clean[0])
        return say(err, err_n, host_text("saves.no_name", "Type a name first."));
    /* Beside the old one, written the same way. */
    int dir = (int)(host_path_base(path) - path);
    if (snprintf(out, n, "%.*s%s.pla", dir, path, clean) >= (int)n)
        return say(err, err_n, host_text("save.path_unusable",
                                         "This file name cannot be used."));
    if (!strcmp(out, path)) return 1;
    if (host_rename_new(path, out)) return 1;
    if (errno == EEXIST) {
        snprintf(err, err_n, host_text("saves.name_taken",
                 "Not renamed: there already is a file named %s.pla."), clean);
        return 0;
    }
    save_write_problem(path, errno, why, sizeof why);
    snprintf(err, err_n, host_text("saves.rename_failed", "Not renamed: %s"), why);
    return 0;
}

SaveTrashResult save_file_trash(const char *path, const char *game_dir,
                                SaveTrashFn trash, void *user,
                                char *err, size_t err_n)
{
    char full[HOST_PATH_MAX];
    if (!file_ok(path, game_dir, full, err, err_n)) return SAVE_TRASH_FAILED;
    return trash ? trash(user, full, err, err_n) : SAVE_TRASH_NONE;
}

int save_file_delete(const char *path, const char *game_dir, char *err, size_t err_n)
{
    char full[HOST_PATH_MAX], why[HOST_PATH_MAX + 200];
    if (!file_ok(path, game_dir, full, err, err_n)) return 0;
    if (host_remove(full)) return 1;
    save_write_problem(path, errno, why, sizeof why);
    snprintf(err, err_n, host_text("saves.delete_failed", "Not deleted: %s"), why);
    return 0;
}
