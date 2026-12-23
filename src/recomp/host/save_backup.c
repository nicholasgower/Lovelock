/* save_backup.c - see save_backup.h. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "host_text.h"
#include "save_backup.h"
#include "save_index.h"
#include "save_paths.h"
#include "save_sync.h"
#include "save_txn.h"

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

static unsigned g_made;
static char g_last[HOST_PATH_MAX];

#define TAIL_MAX 24     /* "-9999.pla" */

/* Test-only values of SIMEARTH_SAVE_FAULT (see save_txn.c): "backup" fails half
 * way through a copy, "backup-kill" ends the process there. */
static int fault_is(const char *kind)
{
    const char *s = getenv("SIMEARTH_SAVE_FAULT");
    return s && strcmp(s, kind) == 0;
}

int save_backup_enabled(void)
{
    static const char *const off[] = { "0", "false", "no", "off" };
    const char *s = getenv("SIMEARTH_SAVE_BACKUPS");
    char low[8] = "";
    if (!s || strlen(s) >= sizeof low) return 1;
    for (size_t i = 0; s[i]; i++) low[i] = (char)tolower((unsigned char)s[i]);
    for (size_t i = 0; i < sizeof off / sizeof off[0]; i++)
        if (strcmp(low, off[i]) == 0) return 0;
    return 1;
}

void save_backup_stamp(char *out, size_t n, int64_t *utc)
{
    unsigned ms;
#ifdef _WIN32
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    uint64_t t = ((uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime) / 10000u;
    *utc = (int64_t)(t / 1000u) - 11644473600LL;    /* from 1601 */
    ms = (unsigned)(t % 1000u);
#else
    struct timespec ts = { 0, 0 };
    clock_gettime(CLOCK_REALTIME, &ts);
    *utc = (int64_t)ts.tv_sec;
    ms = (unsigned)(ts.tv_nsec / 1000000);
#endif
    time_t t0 = (time_t)*utc;
    struct tm *lt = localtime(&t0);
    char day[32] = "";
    if (!lt || !strftime(day, sizeof day, "%Y%m%d-%H%M%S", lt))
        snprintf(day, sizeof day, "00000000-000000");
    snprintf(out, n, "%s-%03u", day, ms);
}

static int copy_all(FILE *in, FILE *out, uint64_t *size)
{
    char buf[16384];
    size_t n;
    *size = 0;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
        int stop = fault_is("backup"), die = fault_is("backup-kill");
        if (stop || die) n /= 2;
        if (fwrite(buf, 1, n, out) != n) return 0;
        *size += n;
        if (die) { fflush(out); _Exit(9); }
        if (stop) { errno = ENOSPC; return 0; }
    }
    return !ferror(in);
}

int save_backup_parse_name(const char *name, char *stem, size_t n, int64_t *utc)
{
    size_t len = save_archive_group_len(name);
    struct tm t;
    memset(&t, 0, sizeof t);
    if (!len || sscanf(name + len, "_%4d%2d%2d-%2d%2d%2d", &t.tm_year, &t.tm_mon,
                       &t.tm_mday, &t.tm_hour, &t.tm_min, &t.tm_sec) != 6) return 0;
    t.tm_year -= 1900;
    t.tm_mon -= 1;
    t.tm_isdst = -1;
    time_t when = mktime(&t);
    if (when == (time_t)-1) return 0;
    snprintf(stem, n, "%.*s", (int)len, name);
    *utc = (int64_t)when;
    return 1;
}

int save_backup_make(const char *src, const char *game_dir,
                     SaveBackupRecord *rec, char *err, size_t err_n)
{
    return save_backup_make_for(SAVE_BACKUP_SAVED, src, game_dir, rec, err, err_n);
}

int save_backup_make_for(SaveBackupWhy made_for, const char *src, const char *game_dir,
                         SaveBackupRecord *rec, char *err, size_t err_n)
{
    char dir[HOST_PATH_MAX], dest[HOST_PATH_MAX], temp[HOST_PATH_MAX];
    char stem[80], stamp[48], why[200];
    int64_t utc;
    uint64_t size = 0;
    if (!save_dir_path(SAVE_DIR_BACKUPS, dir, sizeof dir)) {
        snprintf(err, err_n, "%s", host_text("backup.path_long", "the backup folder's path is too long"));
        return 0;
    }
    char reason[HOST_PATH_MAX + 200];
    FILE *in = host_fopen_wait(src, "rb");
    if (!in) {
        save_read_problem(src, errno, reason, sizeof reason);
        snprintf(err, err_n, host_text("backup.read", "cannot read it: %s"), reason);
        return 0;
    }
    if (!save_dir_prepare(dir, game_dir, why, sizeof why)) {
        snprintf(err, err_n, host_text("backup.use", "cannot use '%s': %s"), dir, why);
        fclose(in);
        return 0;
    }
    (void)save_txn_sweep_stale(dir);

    save_backup_stem(src, stem, sizeof stem);
    save_backup_stamp(stamp, sizeof stamp, &utc);
    unsigned seq = 1;
    FILE *out = NULL;
    int len = snprintf(dest, sizeof dest, "%s/%s_%s", dir, stem, stamp);
    errno = ENAMETOOLONG;
    if (len > 0 && (size_t)len + TAIL_MAX < sizeof dest) {
        snprintf(dest + len, TAIL_MAX, "-%03u.pla", seq);
        if (save_temp_name(dest, temp, sizeof temp)) out = host_fopen_new(temp);
    }
    int ok = out != NULL;
    int unread = save_read_fault();
    if (ok) ok = !unread && copy_all(in, out, &size) && host_fsync(out);
    int e = errno;
    if (ferror(in)) unread = 1;
    if (out && fclose(out) != 0 && ok) { ok = 0; e = errno; }
    fclose(in);
    if (ok) {
        while (!(ok = host_rename_new(temp, dest)) && errno == EEXIST && seq < 9999)
            snprintf(dest + len, TAIL_MAX, "-%03u.pla", ++seq);
        e = errno;
    }
    if (!ok) {
        if (out) (void)host_remove(temp);
        if (unread) {
            save_read_problem(src, e, reason, sizeof reason);
            snprintf(err, err_n, host_text("backup.read", "cannot read it: %s"), reason);
        } else {
            snprintf(err, err_n, host_text("backup.write", "cannot write to '%s' (%s)"), dir, strerror(e));
        }
        return 0;
    }
    char origin[HOST_PATH_MAX];
    if (!host_path_abs(src, origin, sizeof origin))
        snprintf(origin, sizeof origin, "%s", src);
    (void)save_index_add(dest, origin, made_for);
    snprintf(g_last, sizeof g_last, "%s", dest);
    g_made++;
    if (rec) {
        snprintf(rec->origin, sizeof rec->origin, "%s", origin);
        snprintf(rec->path, sizeof rec->path, "%s", dest);
        rec->time_utc = utc;
        rec->size = size;
    }
    return 1;
}

unsigned save_backup_count(void) { return g_made; }
const char *save_backup_last(void) { return g_last; }
