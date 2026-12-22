/* save_txn.c - see save_txn.h. */
#ifndef _WIN32
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif
#endif
#include "save_txn.h"
#include "host_error.h"

#if SAVE_TXN_SUPPORTED

#include "pla_file.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#include <process.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#define TXN_PATH_MAX 4096
#define TEMP_SUFFIX ".lvtmp"

struct SaveTxn {
    char dest[TXN_PATH_MAX];
    char temp[TXN_PATH_MAX];
    FILE *f;
    SaveTxnBackupFn backup;
    size_t covered;      /* bytes written contiguously from offset 0 */
    size_t written;      /* total bytes accepted, for fault injection */
    int touched;
    int failed;
    int published;
    struct SaveTxn *next;
};

static SaveTxn *g_active;

/* ---- test-only fault injection -----------------------------------------
 * SIMEARTH_SAVE_FAULT = temp | short:N | full:N | kill:N | flush | publish */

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

static long current_pid(void)
{
#ifdef _WIN32
    return (long)_getpid();
#else
    return (long)getpid();
#endif
}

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

/* 1 = regular file, 0 = absent, -1 = something else (directory, device). */
static int path_kind(const char *path)
{
#ifdef _WIN32
    DWORD a = GetFileAttributesA(path);
    if (a == INVALID_FILE_ATTRIBUTES) return 0;
    return (a & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE)) ? -1 : 1;
#else
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return S_ISREG(st.st_mode) ? 1 : -1;
#endif
}

static void path_dir(const char *path, char *out, size_t n)
{
    size_t len = 0;
    for (size_t i = 0; path[i]; i++)
        if (path[i] == '/' || path[i] == '\\') len = i + 1;
    if (len == 0) snprintf(out, n, ".");
    else snprintf(out, n, "%.*s", (int)len, path);
}

static int sync_stream(FILE *f)
{
    if (fault_is("flush", NULL)) { errno = EIO; return 0; }
    if (fflush(f) != 0) return 0;
#ifdef _WIN32
    return _commit(_fileno(f)) == 0;
#else
    return fsync(fileno(f)) == 0;
#endif
}

/* Atomically rename temp over dest.  dest is untouched on failure. */
static int replace_file(const char *temp, const char *dest)
{
    if (fault_is("publish", NULL)) { errno = EACCES; return 0; }
#ifdef _WIN32
    /* Scanners and sync clients briefly hold files open; retry for ~0.5 s. */
    for (int i = 0; ; i++) {
        if (MoveFileExA(temp, dest, MOVEFILE_REPLACE_EXISTING |
                                    MOVEFILE_WRITE_THROUGH)) return 1;
        DWORD err = GetLastError();
        if (i == 10 || (err != ERROR_SHARING_VIOLATION &&
                        err != ERROR_ACCESS_DENIED)) {
            errno = EACCES;
            return 0;
        }
        Sleep(50);
    }
#else
    if (rename(temp, dest) != 0) return 0;
    /* Persist the directory entry; the data itself is already synced. */
    char dir[TXN_PATH_MAX];
    path_dir(dest, dir, sizeof dir);
    int fd = open(dir, O_RDONLY);
    if (fd >= 0) { (void)fsync(fd); close(fd); }
    return 1;
#endif
}

/* ---- transaction -------------------------------------------------------- */

static void drop_temp(SaveTxn *t)
{
    if (t->f) { fclose(t->f); t->f = NULL; }
    if (t->temp[0]) (void)remove(t->temp);
    t->temp[0] = 0;
}

static void txn_fail(SaveTxn *t, const char *why)
{
    fprintf(stderr, "[SAVE] failed '%s': %s; previous file unchanged\n",
            t->dest, why);
    host_error_report(HOST_ERR_SAVE, t->dest, "Cannot save '%s': %s", t->dest, why);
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

SaveTxn *save_txn_begin(const char *dest, int create, SaveTxnBackupFn backup)
{
    static unsigned seq;
    int kind = path_kind(dest);
    if (kind < 0 || (kind == 0 && !create)) return NULL;

    /* Probe the real file so a read-only save still fails the DOS open or
     * create, which is what brings up the guest's own error modal. */
    FILE *old = NULL;
    if (kind == 1 && !(old = fopen(dest, "r+b"))) return NULL;

    SaveTxn *t = (SaveTxn *)calloc(1, sizeof *t);
    if (!t) { if (old) fclose(old); return NULL; }
    t->backup = backup;
    int len = -1;
#ifndef _WIN32
    /* Replace the file a symlink points to, not the link. */
    if (old) {
        char *real = realpath(dest, NULL);
        if (real) len = snprintf(t->dest, sizeof t->dest, "%s", real);
        free(real);
    }
#endif
    if (len < 0) len = snprintf(t->dest, sizeof t->dest, "%s", dest);
    int ok = len >= 0 && (size_t)len + 64 < sizeof t->dest;

    if (ok) {
        char dir[TXN_PATH_MAX];
        path_dir(t->dest, dir, sizeof dir);
        (void)save_txn_sweep_stale(dir);
        if (fault_is("temp", NULL)) {
            errno = EACCES;
        } else {
            for (int tries = 0; tries < 100 && !t->f; tries++) {
                memcpy(t->temp, t->dest, (size_t)len);
                snprintf(t->temp + len, sizeof t->temp - (size_t)len,
                         ".%ld-%u" TEMP_SUFFIX, current_pid(), ++seq);
                t->f = fopen(t->temp, "w+bx");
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
        if (!create) ok = copy_stream(old, t->f);
    }
    if (old) fclose(old);
    if (!ok) {
        fprintf(stderr, "[SAVE] cannot prepare a temporary file for '%s' (%s)\n",
                dest, strerror(errno));
        drop_temp(t);
        free(t);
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

static void txn_publish(SaveTxn *t)
{
    /* A longer old file may have left trailing bytes in the copy. */
#ifdef _WIN32
    int ok = _chsize(_fileno(t->f), (long)PLA_FILE_SIZE) == 0;
#else
    int ok = ftruncate(fileno(t->f), (off_t)PLA_FILE_SIZE) == 0;
#endif
    if (!ok || !sync_stream(t->f)) { txn_fail(t, "cannot flush to disk"); return; }
    ok = fclose(t->f) == 0;
    t->f = NULL;
    if (!ok) { txn_fail(t, "cannot close the temporary file"); return; }

    /* Re-read what reached the disk.  An unterminated name is allowed: the
     * guest keeps its own terminator after the 22 saved bytes. */
    unsigned errors = pla_file_check(t->temp, NULL) & ~(unsigned)PLA_ERR_NAME;
    if (errors) { txn_fail(t, pla_error_text(errors)); return; }

    if (t->backup && path_kind(t->dest) == 1) t->backup(t->dest);
    if (!replace_file(t->temp, t->dest)) {
        txn_fail(t, "cannot replace the destination");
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
        txn_fail(t, "cannot seek");
        return 0;
    }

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
        txn_fail(t, "short write (disk full?)");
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
    if (r == SAVE_TXN_INCOMPLETE) txn_fail(t, "closed before the save was complete");
    drop_temp(t);
    for (SaveTxn **p = &g_active; *p; p = &(*p)->next)
        if (*p == t) { *p = t->next; break; }
    free(t);
    return r;
}

/* ---- stale temp cleanup ------------------------------------------------- */

/* Match "<anything>.<pid>-<n>.lvtmp"; returns the pid, or 0. */
static long temp_name_pid(const char *name)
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

int save_txn_is_temp_name(const char *name)
{
    return temp_name_pid(name) != 0;
}

static const char *base_name(const char *path)
{
    const char *b = path;
    for (; *path; path++)
        if (*path == '/' || *path == '\\') b = path + 1;
    return b;
}

static int sweep_one(const char *dir, const char *name)
{
    long pid = temp_name_pid(name);
    if (!pid) return 0;
    if (pid == current_pid()) {
        for (SaveTxn *t = g_active; t; t = t->next)
            if (strcmp(base_name(t->temp), name) == 0) return 0;
    } else if (pid_alive(pid)) {
        return 0;
    }
    char path[TXN_PATH_MAX];
    int n = snprintf(path, sizeof path, "%s/%s", dir, name);
    if (n < 0 || (size_t)n >= sizeof path || path_kind(path) != 1 ||
        remove(path) != 0) return 0;
    fprintf(stderr, "[SAVE] removed unfinished save '%s'\n", path);
    return 1;
}

int save_txn_sweep_stale(const char *dir)
{
    int removed = 0;
#ifdef _WIN32
    char pattern[TXN_PATH_MAX];
    snprintf(pattern, sizeof pattern, "%s/*" TEMP_SUFFIX, dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        removed += sweep_one(dir, fd.cFileName);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) removed += sweep_one(dir, de->d_name);
    closedir(d);
#endif
    return removed;
}

#else /* !SAVE_TXN_SUPPORTED */

SaveTxn *save_txn_begin(const char *dest, int create, SaveTxnBackupFn backup)
{ (void)dest; (void)create; (void)backup; return NULL; }
FILE *save_txn_file(SaveTxn *t) { (void)t; return NULL; }
long save_txn_write(SaveTxn *t, const void *data, size_t n)
{ (void)t; (void)data; (void)n; return 0; }
SaveTxnResult save_txn_end(SaveTxn *t) { (void)t; return SAVE_TXN_UNUSED; }
int save_txn_sweep_stale(const char *dir) { (void)dir; return 0; }
int save_txn_is_temp_name(const char *name) { (void)name; return 0; }

#endif
