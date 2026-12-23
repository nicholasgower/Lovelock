/* save_import.c - see save_import.h. */
#if !defined(_WIN32) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#endif
#include "save_import.h"
#include "host_path.h"
#include "pla_file.h"
#include "save_paths.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <sys/utime.h>
#else
#include <sys/types.h>
#include <utime.h>
#endif

void save_set_time(const char *path, int64_t when)
{
#ifdef _WIN32
    static wchar_t wide[HOST_PATH_MAX];
    struct __utimbuf64 t = { when, when };
    if (host_path_wide(path, wide, HOST_PATH_MAX)) (void)_wutime64(wide, &t);
#else
    struct utimbuf t = { (time_t)when, (time_t)when };
    (void)utime(path, &t);
#endif
}

int save_write_new(const char *path, const uint8_t *data, size_t size, int64_t when)
{
    char temp[HOST_PATH_MAX];
    FILE *f = save_temp_name(path, temp, sizeof temp) ? host_fopen_new(temp) : NULL;
    if (!f) return 0;
    int ok = fwrite(data, 1, size, f) == size && host_fsync(f);
    if (fclose(f) != 0) ok = 0;
    if (ok) save_set_time(temp, when);
    ok = ok && host_rename_new(temp, path);
    int e = errno;
    if (!ok) (void)host_remove(temp);
    errno = e;
    return ok;
}

/* Returns like save_write_new(). */
static int copy_save(const char *from, const char *to)
{
    HostStat st;
    size_t size = 0;
    const char *fault = getenv("SIMEARTH_IMPORT_FAULT");    /* tests: this file */
    errno = EIO;
    if (fault && strstr(from, fault)) return 0;
    uint8_t *data = pla_file_read(from, &size);
    /* It may have changed since it was checked. */
    int ok = data && pla_validate(data, size) == 0 && host_stat(from, &st) &&
             save_write_new(to, data, size, st.mtime);
    int e = errno;
    free(data);
    errno = e;
    return ok;
}

static void add_failed(SaveImport *out, const char *name)
{
    char *s = out->failed_names;
    size_t n = strlen(s), size = sizeof out->failed_names;
    if (n + strlen(name) + sizeof ", , ..." <= size)
        snprintf(s + n, size - n, "%s%s", n ? ", " : "", name);
    else if (n < 3 || strcmp(s + n - 3, "..."))
        snprintf(s + n, size - n, "%s...", n ? ", " : "");
}

static int is_pla(const char *name)
{
    size_t n = strlen(name);
    if (n < 5) return 0;
    const char *e = name + n - 4;
    return e[0] == '.' && (e[1] | 32) == 'p' && (e[2] | 32) == 'l' && (e[3] | 32) == 'a';
}

typedef struct Import {
    const char *from, *to;
    int copy;
    SaveImport *out;
} Import;

static int one(void *user, const char *name)
{
    const Import *im = (const Import *)user;
    SaveImport *out = im->out;
    char src[HOST_PATH_MAX], dst[HOST_PATH_MAX];
    int *skipped = NULL;
    if (!is_pla(name)) return 0;
    int a = snprintf(src, sizeof src, "%s/%s", im->from, name);
    int b = snprintf(dst, sizeof dst, "%s/%s", im->to, name);
    if (a < 0 || (size_t)a >= sizeof src || b < 0 || (size_t)b >= sizeof dst) {
        skipped = &out->failed;
    } else if (host_path_kind(src) == HOST_PATH_DIR) {
        return 0;
    } else if (host_path_kind(dst) > HOST_PATH_ABSENT) {
        skipped = &out->exists;
    } else {
        unsigned bad = pla_file_check(src, NULL);
        if (bad) skipped = bad & PLA_ERR_IO ? &out->failed : &out->damaged;
        else if (im->copy && !copy_save(src, dst))
            skipped = errno == EEXIST ? &out->exists : &out->failed;
        else out->good++;
    }
    if (skipped) {
        (*skipped)++;
        if (skipped == &out->failed) add_failed(out, name);
        if (!out->example[0] && strlen(name) < sizeof out->example)
            strcpy(out->example, name);
    }
    return 0;
}

int save_import(const char *from, const char *to, int copy, SaveImport *out)
{
    char dir[HOST_PATH_MAX];
    Import im = { from, to, copy, out };
    memset(out, 0, sizeof *out);
    if (host_path_kind(from) != HOST_PATH_FILE)
        return host_list_dir(from, one, &im) ? 0 : -1;
    if (!host_path_dir(from, dir, sizeof dir)) return -1;
    im.from = dir;
    return one(&im, host_path_base(from));
}
