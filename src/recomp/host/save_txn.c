/* save_txn.c - see save_txn.h. */
#ifndef _WIN32
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif
#endif
#include "save_txn.h"
#include "host_error.h"

#if SAVE_TXN_SUPPORTED

#include "host_path.h"
#include "host_text.h"
#include "pla_file.h"
#include "save_paths.h"
#include "save_sync.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#else
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

struct SaveTxn {
    char dest[HOST_PATH_MAX];
    char temp[HOST_PATH_MAX];
    FILE *f;
    SaveTxnBackupFn backup;
    size_t covered;      /* bytes written contiguously from offset 0 */
    size_t written;      /* total bytes accepted, for fault injection */
    int touched;
    int no_signature;    /* the game wrote none: a planet loaded without one */
    int failed;
    int published;
    struct SaveTxn *next;
};

static SaveTxn *g_active;

/* ---- test-only fault injection -----------------------------------------
 * SIMEARTH_SAVE_FAULT = temp | short:N | full:N | kill:N | flush | publish |
 * publish-kill;
 * save_backup.c adds backup | backup-kill, save_sync.c read | read-online */

static int fault_is(const char *kind, size_t *limit)
{
    const char *s = getenv("SIMEARTH_SAVE_FAULT");
    size_t n = strlen(kind);
    if (!s || strncmp(s, kind, n) != 0) return 0;
    if (!limit) return s[n] == 0;
    if (s[n] != ':') return 0;
    *limit = (size_t)strtoul(s + n + 1, NULL, 10);
    return 1;
}

/* ---- platform helpers --------------------------------------------------- */

static int pid_alive(long pid)
{
#ifdef _WIN32
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    if (!h) return GetLastError() == ERROR_ACCESS_DENIED;
    DWORD code = 0;
    int alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    CloseHandle(h);
    return alive;
#else
    return kill((pid_t)pid, 0) == 0 || errno == EPERM;
#endif
}

static int sync_stream(FILE *f)
{
    if (fault_is("flush", NULL)) { errno = EIO; return 0; }
    return host_fsync(f);
}

/* Atomically rename temp over dest.  dest is untouched on failure. */
static int replace_file(const char *temp, const char *dest)
{
    if (fault_is("publish", NULL)) { errno = EACCES; return 0; }
    if (fault_is("publish-kill", NULL)) _exit(9);
    return host_replace(temp, dest);
}

/* ---- transaction -------------------------------------------------------- */

static void drop_temp(SaveTxn *t)
{
    if (t->f) { fclose(t->f); t->f = NULL; }
    if (t->temp[0]) (void)host_remove(t->temp);
    t->temp[0] = 0;
}

static void txn_fail(SaveTxn *t, const char *why)
{
    fprintf(stderr, "[SAVE] failed '%s': %s; previous file unchanged\n",
            t->dest, why);
    host_error_report(HOST_ERR_SAVE, t->dest, host_text("save.txn.cannot", "Cannot save '%s': %s"), t->dest, why);
    t->failed = 1;
    drop_temp(t);
}

static int copy_stream(FILE *in, FILE *out)
{
    char buf[16384];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0)
        if (fwrite(buf, 1, n, out) != n) return 0;
    return !ferror(in) && fseek(out, 0, SEEK_SET) == 0;
}

SaveTxn *save_txn_begin(const char *dest, const char *game_dir, int create,
                        SaveTxnBackupFn backup)
{
    char why[200];
    if (!save_path_check(dest, game_dir, why, sizeof why)) {
        fprintf(stderr, "[SAVE] refused '%s': %s\n", dest, why);
        /* A failed open is only the game asking whether the file exists. */
        if (create) host_error_report(HOST_ERR_SAVE, dest, "%s", why);
        errno = EPERM;
        return NULL;
    }
    HostPathKind kind = host_path_kind(dest);
    if (kind == HOST_PATH_DIR || kind == HOST_PATH_OTHER ||
        (kind == HOST_PATH_ABSENT && !create)) return NULL;

    /* Probe the real file so a read-only save still fails the DOS open or
     * create, which is what brings up the guest's own error modal. */
    FILE *old = NULL;
    if (kind != HOST_PATH_ABSENT && !(old = host_fopen_wait(dest, "r+b")) &&
        !(kind == HOST_PATH_ERROR && errno == ENOENT && create)) {
        if (errno == EPERM) errno = EACCES;     /* EPERM is for a refusal */
        return NULL;
    }

    SaveTxn *t = (SaveTxn *)calloc(1, sizeof *t);
    if (!t) { if (old) fclose(old); return NULL; }
    t->backup = backup;
    int ok = 1;
#ifndef _WIN32
    /* Replace the file a symlink points to, not the link. */
    if (old) ok = host_path_resolve(dest, t->dest, sizeof t->dest);
    else
#endif
    {
        int len = snprintf(t->dest, sizeof t->dest, "%s", dest);
        ok = len >= 0 && (size_t)len < sizeof t->dest;
        if (!ok) errno = ENAMETOOLONG;
    }

    if (ok) {
        char dir[HOST_PATH_MAX];
        if (host_path_dir(t->dest, dir, sizeof dir)) (void)save_txn_sweep_stale(dir);
        if (fault_is("temp", NULL)) {
            errno = EACCES;
        } else {
            for (int tries = 0; tries < 100 && !t->f; tries++) {
                if (!save_temp_name(t->dest, t->temp, sizeof t->temp)) break;
                t->f = host_fopen_new(t->temp);
                if (!t->f && errno != EEXIST) break;
            }
        }
        if (!t->f) t->temp[0] = 0; /* not ours to remove */
        ok = t->f != NULL;
    }
    if (ok) {
        setvbuf(t->f, NULL, _IONBF, 0);
#ifndef _WIN32
        struct stat st;
        if (old && fstat(fileno(old), &st) == 0)
            (void)fchmod(fileno(t->f), st.st_mode & 0777);
#endif
        if (!create) ok = !save_read_fault() && copy_stream(old, t->f);
    }
    if (old) fclose(old);
    if (!ok) {
        int e = errno == EPERM ? EACCES : errno;
        fprintf(stderr, "[SAVE] cannot prepare a temporary file for '%s' (%s)\n",
                dest, strerror(e));
        drop_temp(t);
        free(t);
        errno = e;
        return NULL;
    }
    t->next = g_active;
    g_active = t;
    return t;
}

FILE *save_txn_file(SaveTxn *t)
{
    return t->f;
}

const char *save_txn_dest(const SaveTxn *t)
{
    return t->dest;
}

static void txn_publish(SaveTxn *t)
{
    /* A longer old file may have left trailing bytes in the copy. */
#ifdef _WIN32
    int ok = _chsize(_fileno(t->f), (long)PLA_FILE_SIZE) == 0;
#else
    int ok = ftruncate(fileno(t->f), (off_t)PLA_FILE_SIZE) == 0;
#endif
    if (!ok || !sync_stream(t->f)) { txn_fail(t, host_text("save.txn.flush", "cannot flush to disk")); return; }
    ok = fclose(t->f) == 0;
    t->f = NULL;
    if (!ok) { txn_fail(t, host_text("save.txn.close", "cannot close the temporary file")); return; }

    /* Re-read what reached the disk.  An unterminated name is allowed: the
     * guest keeps its own terminator after the 22 saved bytes. */
    unsigned errors = pla_file_check(t->temp, NULL) & ~(unsigned)PLA_ERR_NAME;
    if (t->no_signature) errors &= ~(unsigned)PLA_ERR_SIGNATURE;
    if (errors) { txn_fail(t, pla_error_text(errors)); return; }

    /* If in doubt, try: a file that is there must not go without a backup. */
    if (t->backup && host_path_kind(t->dest) != HOST_PATH_ABSENT &&
        !t->backup(t->dest)) {
        txn_fail(t, !save_online_only(t->dest) ? host_text("save.txn.backup", "the backup before it failed")
            : host_text("sync.no_backup", "the old version is stored online only and "
                        "could not be backed up, so it was kept.  Check the "
                        "connection and the sync program, or use another name"));
        return;
    }
    if (!replace_file(t->temp, t->dest)) {
        char why[HOST_PATH_MAX + 200], text[HOST_PATH_MAX + 240];
        int err = errno;
        save_write_problem(t->dest, err, why, sizeof why);
        snprintf(text, sizeof text, host_text("save.txn.replace", "cannot replace the destination: %s"), why);
        txn_fail(t, text);
        errno = err;
        return;
    }
    t->temp[0] = 0;
    t->published = 1;
    host_error_resolved(HOST_ERR_SAVE, t->dest);
    fprintf(stderr, "[SAVE] published '%s' (%u bytes)\n", t->dest, PLA_FILE_SIZE);
}

long save_txn_write(SaveTxn *t, const void *data, size_t n)
{
    if (!t->f || n == 0) return 0;
    t->touched = 1;
    long pos = ftell(t->f);
    if (pos < 0 || fseek(t->f, pos, SEEK_SET) != 0) {
        txn_fail(t, host_text("save.txn.seek", "cannot seek"));
        return 0;
    }

    if (pos == 0 && n >= PLA_HEADER_SIZE)       /* the game writes it in one go */
        t->no_signature = (pla_validate((const uint8_t *)data, n) &
                           PLA_ERR_SIGNATURE) != 0;

    size_t limit = 0, want = n;
    int kill_now = 0;
    if ((fault_is("short", &limit) || fault_is("kill", &limit)) &&
        t->written + n > limit) {
        want = limit > t->written ? limit - t->written : 0;
        kill_now = fault_is("kill", &limit);
    } else if (fault_is("full", &limit) && t->written + n > limit) {
        want = 0;
    }
    size_t put = want ? fwrite(data, 1, want, t->f) : 0;
    if (kill_now) _exit(9);
    t->written += put;
    if (put != n) {
        char dir[HOST_PATH_MAX], why[HOST_PATH_MAX + 200];
        int gone = host_path_dir(t->dest, dir, sizeof dir) &&
                   host_path_kind(dir) != HOST_PATH_DIR;
        if (gone) save_write_problem(t->dest, 0, why, sizeof why);
        txn_fail(t, gone ? why : host_text("save.txn.short", "short write (disk full?)"));
        return 0;
    }
    if ((size_t)pos <= t->covered && (size_t)pos + n > t->covered)
        t->covered = (size_t)pos + n;
    if (t->covered == PLA_FILE_SIZE) {
        txn_publish(t);
        if (!t->published) return 0;
    }
    return (long)n;
}

SaveTxnResult save_txn_end(SaveTxn *t)
{
    SaveTxnResult r = t->published ? SAVE_TXN_PUBLISHED
                    : t->failed    ? SAVE_TXN_FAILED
                    : t->touched   ? SAVE_TXN_INCOMPLETE
                                   : SAVE_TXN_UNUSED;
    if (r == SAVE_TXN_INCOMPLETE) txn_fail(t, host_text("save.txn.early", "closed before the save was complete"));
    drop_temp(t);
    for (SaveTxn **p = &g_active; *p; p = &(*p)->next)
        if (*p == t) { *p = t->next; break; }
    free(t);
    return r;
}

/* ---- stale temp cleanup ------------------------------------------------- */

/* The process id only says something about this computer.  In a shared or synced
 * folder the file can be another one's save in progress, so wait a day too. */
#define STALE_SECONDS (24 * 60 * 60)

int save_txn_is_temp_name(const char *name)
{
    return save_temp_name_pid(name) != 0;
}

typedef struct Sweep {
    const char *dir;
    int removed;
} Sweep;

static int sweep_one(void *user, const char *name)
{
    Sweep *s = (Sweep *)user;
    long pid = save_temp_name_pid(name);
    if (!pid) return 0;
    if (pid == save_current_pid()) {
        for (SaveTxn *t = g_active; t; t = t->next)
            if (strcmp(host_path_base(t->temp), name) == 0) return 0;
    } else if (pid_alive(pid)) {
        return 0;
    }
    char path[HOST_PATH_MAX];
    int n = snprintf(path, sizeof path, "%s/%s", s->dir, name);
    HostStat st;
    if (n < 0 || (size_t)n >= sizeof path || !host_stat(path, &st) ||
        st.kind != HOST_PATH_FILE ||
        (int64_t)time(NULL) - st.mtime <= STALE_SECONDS ||
        !host_remove(path)) return 0;
    fprintf(stderr, "[SAVE] removed unfinished save '%s'\n", path);
    s->removed++;
    return 0;
}

int save_txn_sweep_stale(const char *dir)
{
    Sweep s = { dir, 0 };
    (void)host_list_dir(dir, sweep_one, &s);
    return s.removed;
}

#else /* !SAVE_TXN_SUPPORTED */

SaveTxn *save_txn_begin(const char *dest, const char *game_dir, int create,
                        SaveTxnBackupFn backup)
{ (void)dest; (void)game_dir; (void)create; (void)backup; return NULL; }
FILE *save_txn_file(SaveTxn *t) { (void)t; return NULL; }
const char *save_txn_dest(const SaveTxn *t) { (void)t; return ""; }
long save_txn_write(SaveTxn *t, const void *data, size_t n)
{ (void)t; (void)data; (void)n; return 0; }
SaveTxnResult save_txn_end(SaveTxn *t) { (void)t; return SAVE_TXN_UNUSED; }
int save_txn_sweep_stale(const char *dir) { (void)dir; return 0; }
int save_txn_is_temp_name(const char *name) { (void)name; return 0; }

#endif
