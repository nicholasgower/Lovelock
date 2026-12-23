/* save_backup.c - see save_backup.h. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "save_backup.h"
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

static void stamp_now(char *out, size_t n, int64_t *utc)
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

/* ---- the index ----------------------------------------------------------- */

static const char *const g_why[] = { "-", "save", "restore" };
#define INDEX_MAX (32u << 20)

struct SaveBackupIndex {
    char *text;                 /* the file, cut into strings */
    SaveBackupInfo *row;        /* by name, later lines last */
    size_t rows;
};

/* One write, so that two running games do not mix their lines. */
static void index_add(const char *dir, const char *name, int64_t utc,
                      SaveBackupWhy why, const char *origin)
{
    static char line[2 * HOST_PATH_MAX];
    char path[HOST_PATH_MAX];
    if (strpbrk(origin, "\t\r\n")) return;
    int n = snprintf(line, sizeof line, "%s\t%lld\t%s\t%s\n", name, (long long)utc,
                     g_why[why], origin);
    if (n < 0 || (size_t)n >= sizeof line ||
        snprintf(path, sizeof path, "%s/" SAVE_BACKUP_INDEX, dir) >= (int)sizeof path)
        return;
    FILE *f = host_fopen(path, "ab");
    if (!f) return;
    (void)fwrite(line, 1, (size_t)n, f);
    (void)fclose(f);
}

static int by_name(const void *a, const void *b)
{
    const SaveBackupInfo *x = (const SaveBackupInfo *)a, *y = (const SaveBackupInfo *)b;
    int d = strcmp(x->name, y->name);
    return d ? d : (x->origin > y->origin) - (x->origin < y->origin);
}

/* Cut *p at the next c.  Returns the part before it, or NULL if there is none. */
static char *cut(char **p, char c)
{
    char *start = *p, *end = strchr(start, c);
    if (!end) return NULL;
    *end = '\0';
    *p = end + 1;
    return start;
}

SaveBackupIndex *save_backup_index_read(const char *dir)
{
    char path[HOST_PATH_MAX];
    HostStat st;
    if (snprintf(path, sizeof path, "%s/" SAVE_BACKUP_INDEX, dir) >= (int)sizeof path ||
        !host_stat(path, &st) || st.kind != HOST_PATH_FILE || st.online_only ||
        !st.size || st.size > INDEX_MAX) return NULL;
    FILE *f = host_fopen(path, "rb");
    if (!f) return NULL;
    SaveBackupIndex *ix = (SaveBackupIndex *)calloc(1, sizeof *ix);
    if (ix) ix->text = (char *)malloc((size_t)st.size + 1);
    size_t n = ix && ix->text ? fread(ix->text, 1, (size_t)st.size, f) : 0, lines = 0;
    fclose(f);
    if (n) {
        ix->text[n] = '\0';
        for (size_t i = 0; i < n; i++) lines += ix->text[i] == '\n';
        ix->row = (SaveBackupInfo *)malloc((lines + 1) * sizeof *ix->row);
    }
    if (!n || !ix->row) {
        save_backup_index_free(ix);
        return NULL;
    }
    char *p = ix->text, *line;
    while ((line = cut(&p, '\n')) != NULL) {
        char *name = cut(&line, '\t'), *utc = name ? cut(&line, '\t') : NULL;
        char *why = utc ? cut(&line, '\t') : NULL, *end;
        size_t len = strlen(line);
        if (len && line[len - 1] == '\r') line[len - 1] = '\0';
        if (!why || !*name || !host_path_is_rooted(line)) continue;
        SaveBackupInfo *r = &ix->row[ix->rows];
        r->time_utc = strtoll(utc, &end, 10);
        if (end == utc || *end || r->time_utc <= 0) continue;
        r->name = name;
        r->origin = line;
        r->why = SAVE_BACKUP_UNKNOWN;
        for (int i = 1; i < (int)(sizeof g_why / sizeof g_why[0]); i++)
            if (!strcmp(why, g_why[i])) r->why = (SaveBackupWhy)i;
        ix->rows++;
    }
    qsort(ix->row, ix->rows, sizeof *ix->row, by_name);
    return ix;
}

const SaveBackupInfo *save_backup_index_find(const SaveBackupIndex *ix, const char *name)
{
    size_t lo = 0, hi = ix ? ix->rows : 0;
    while (lo < hi) {           /* the first row after name */
        size_t mid = lo + (hi - lo) / 2;
        if (strcmp(ix->row[mid].name, name) <= 0) lo = mid + 1;
        else hi = mid;
    }
    return lo && !strcmp(ix->row[lo - 1].name, name) ? &ix->row[lo - 1] : NULL;
}

void save_backup_index_free(SaveBackupIndex *ix)
{
    if (!ix) return;
    free(ix->row);
    free(ix->text);
    free(ix);
}

int save_backup_parse_name(const char *name, char *stem, size_t n, int64_t *utc)
{
    const char *tail = strrchr(name, '_');
    struct tm t;
    int ms, seq, end = 0;
    memset(&t, 0, sizeof t);
    if (!tail || tail == name ||
        sscanf(tail, "_%4d%2d%2d-%2d%2d%2d-%3d-%4d.pla%n", &t.tm_year, &t.tm_mon,
               &t.tm_mday, &t.tm_hour, &t.tm_min, &t.tm_sec, &ms, &seq, &end) != 8 ||
        !end || tail[end]) return 0;
    t.tm_year -= 1900;
    t.tm_mon -= 1;
    t.tm_isdst = -1;
    time_t when = mktime(&t);
    if (when == (time_t)-1) return 0;
    snprintf(stem, n, "%.*s", (int)(tail - name), name);
    *utc = (int64_t)when;
    return 1;
}

int save_backup_make(const char *src, const char *game_dir,
                     SaveBackupRecord *rec, char *err, size_t err_n)
{
    return save_backup_make_for(SAVE_BACKUP_SAVED, src, game_dir, rec, err, err_n);
}

int save_backup_make_for(SaveBackupWhy reason_why, const char *src, const char *game_dir,
                         SaveBackupRecord *rec, char *err, size_t err_n)
{
    char dir[HOST_PATH_MAX], dest[HOST_PATH_MAX], temp[HOST_PATH_MAX];
    char stem[80], stamp[48], why[200];
    int64_t utc;
    uint64_t size = 0;
    if (!save_dir_path(SAVE_DIR_BACKUPS, dir, sizeof dir)) {
        snprintf(err, err_n, "the backup folder's path is too long");
        return 0;
    }
    char reason[HOST_PATH_MAX + 200];
    FILE *in = host_fopen_wait(src, "rb");
    if (!in) {
        save_read_problem(src, errno, reason, sizeof reason);
        snprintf(err, err_n, "cannot read it: %s", reason);
        return 0;
    }
    if (!save_dir_prepare(dir, game_dir, why, sizeof why)) {
        snprintf(err, err_n, "cannot use '%s': %s", dir, why);
        fclose(in);
        return 0;
    }
    (void)save_txn_sweep_stale(dir);

    save_backup_stem(src, stem, sizeof stem);
    stamp_now(stamp, sizeof stamp, &utc);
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
            snprintf(err, err_n, "cannot read it: %s", reason);
        } else {
            snprintf(err, err_n, "cannot write to '%s' (%s)", dir, strerror(e));
        }
        return 0;
    }
    char origin[HOST_PATH_MAX];
    if (!host_path_abs(src, origin, sizeof origin)) snprintf(origin, sizeof origin, "%s", src);
    index_add(dir, host_path_base(dest), utc, reason_why, origin);
    if (rec) {
        snprintf(rec->origin, sizeof rec->origin, "%s", origin);
        snprintf(rec->path, sizeof rec->path, "%s", dest);
        rec->time_utc = utc;
        rec->size = size;
    }
    return 1;
}
