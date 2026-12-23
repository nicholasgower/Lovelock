/* save_session.c - see save_session.h. */
#if !defined(_WIN32) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700       /* pread, O_CLOEXEC */
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE        /* flock */
#endif
#include "save_session.h"

#include "save_paths.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif !defined(__WIIU__)
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

#define HEADER "lovelock-session 1\n"
#define LOG_MAX (4u << 20)

static struct {
    char path[HOST_PATH_MAX];
    void *file;                 /* NULL = no log */
} g;

/* ---- a file that only one process can have open for writing ------------- */

#ifdef _WIN32

static void *lock_open(const char *path, int create)
{
    wchar_t wide[HOST_PATH_MAX];
    if (!host_path_wide(path, wide, HOST_PATH_MAX)) return NULL;
    HANDLE h = CreateFileW(wide, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL,
                           create ? CREATE_NEW : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                           NULL);
    return h == INVALID_HANDLE_VALUE ? NULL : (void *)h;
}

static void lock_close(void *file) { CloseHandle((HANDLE)file); }

static int lock_append(void *file, const char *text)
{
    DWORD n = (DWORD)strlen(text), done = 0;
    return WriteFile((HANDLE)file, text, n, &done, NULL) && done == n &&
           FlushFileBuffers((HANDLE)file);
}

static long lock_read(void *file, char *out, size_t n, long at)
{
    DWORD done = 0;
    if (SetFilePointer((HANDLE)file, at, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER ||
        !ReadFile((HANDLE)file, out, (DWORD)n, &done, NULL)) return -1;
    return (long)done;
}

#elif !defined(__WIIU__)

/* Descriptor n is kept as n + 1, so that NULL means none. */
static int fd_of(void *file) { return (int)((char *)file - (char *)0) - 1; }

static void *lock_open(const char *path, int create)
{
    int fd = open(path, O_RDWR | O_APPEND | O_CLOEXEC | (create ? O_CREAT | O_EXCL : 0), 0666);
    if (fd < 0) return NULL;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        close(fd);
        return NULL;
    }
    return (char *)0 + fd + 1;
}

static void lock_close(void *file) { close(fd_of(file)); }

static int lock_append(void *file, const char *text)
{
    size_t n = strlen(text);
    return write(fd_of(file), text, n) == (ssize_t)n && fsync(fd_of(file)) == 0;
}

static long lock_read(void *file, char *out, size_t n, long at)
{
    return (long)pread(fd_of(file), out, n, at);
}

#else   /* one program at a time, and no locks */

static void *lock_open(const char *path, int create)
{
    (void)path; (void)create;
    return NULL;
}
static void lock_close(void *file) { (void)file; }
static int lock_append(void *file, const char *text) { (void)file; (void)text; return 0; }
static long lock_read(void *file, char *out, size_t n, long at)
{
    (void)file; (void)out; (void)n; (void)at;
    return -1;
}

#endif

/* All of it, or NULL if it is not a finished log header or too long. */
static char *read_all(void *file)
{
    size_t n = 0, room = 4096;
    char *text = (char *)malloc(room + 1);
    for (;;) {
        long k = text ? lock_read(file, text + n, room - n, (long)n) : -1;
        if (k < 0) break;
        if (!k) {
            text[n] = 0;
            if (strlen(text) != n || strncmp(text, HEADER, sizeof HEADER - 1)) break;
            return text;
        }
        if ((n += (size_t)k) < room) continue;
        char *p = room < LOG_MAX ? (char *)realloc(text, 2 * room + 1) : NULL;
        if (!p) break;
        text = p;
        room *= 2;
    }
    free(text);
    return NULL;
}

/* ---- writing ------------------------------------------------------------ */

static void add_line(const char *word, const char *rest)
{
    char line[HOST_PATH_MAX + 16];
    if (!g.file) return;
    /* A path with a line break cannot be told apart; the save still counts. */
    if (strpbrk(rest, "\r\n")) rest = "";
    snprintf(line, sizeof line, "%s %s\n", word, rest);
    if (!lock_append(g.file, line))
        fprintf(stderr, "[RECOVER] cannot write '%s'\n", g.path);
}

int save_session_begin(void)
{
    static unsigned count;
    char err[300];
    if (g.file) return 1;
#ifdef __WIIU__
    return 0;
#endif
    errno = 0;
    if (save_dir_prepare(SAVE_SESSION_DIR, "", err, sizeof err)) {
        snprintf(g.path, sizeof g.path, SAVE_SESSION_DIR "/%lld-%ld-%u.log",
                 (long long)time(NULL), save_current_pid(), ++count);
        g.file = lock_open(g.path, 1);
        if (g.file && lock_append(g.file, HEADER)) return 1;
    }
    fprintf(stderr, "[RECOVER] cannot make notes in " SAVE_SESSION_DIR
            ", so a crash will not be noticed\n");
    if (g.file) lock_close(g.file);
    g.file = NULL;
    (void)host_remove(g.path);
    return 0;
}

/* "end" first: another Lovelock may open the file between the two steps. */
static void close_and_remove(void *file, const char *path)
{
    (void)lock_append(file, "end\n");
    lock_close(file);
    (void)host_remove(path);
}

void save_session_end(void)
{
    void *file = g.file;
    g.file = NULL;
    if (file) close_and_remove(file, g.path);
}

int save_session_active(void) { return g.file != NULL; }

void save_session_copy(const char *path, SaveBackupWhy why)
{
    /* Restore replaces a file because the player wants the older one. */
    if (why != SAVE_BACKUP_RESTORED) add_line("copy", host_path_base(path));
}

void save_session_saved(const char *path) { add_line("saved", path); }

/* ---- reading ------------------------------------------------------------ */

typedef struct Find { SaveSessionLog *out; int n, max; } Find;

static int find_one(void *user, const char *name)
{
    Find *f = (Find *)user;
    SaveSessionLog *l = &f->out[f->n];
    size_t len = strlen(name);
    if (len < 5 || strcmp(name + len - 4, ".log") ||
        snprintf(l->path, sizeof l->path, SAVE_SESSION_DIR "/%s", name) >=
            (int)sizeof l->path) return 0;
    if (!(l->lock = lock_open(l->path, 0))) return 0;   /* still running, or our own */
    if (!(l->text = read_all(l->lock))) {       /* just being made, or no log */
        lock_close(l->lock);
        return 0;
    }
    if (strstr(l->text, "\nend\n")) {
        save_session_release(l, 1);
        return 0;
    }
    return ++f->n == f->max;
}

int save_session_find(SaveSessionLog *out, int max)
{
    Find f = { out, 0, max };
    memset(out, 0, (size_t)max * sizeof *out);
    if (max > 0) (void)host_list_dir(SAVE_SESSION_DIR, find_one, &f);
    return f.n;
}

int save_session_take(SaveSessionLog *out)
{
    memset(out, 0, sizeof *out);
    if (!g.file) return 0;
    out->lock = g.file;
    g.file = NULL;
    snprintf(out->path, sizeof out->path, "%s", g.path);
    if ((out->text = read_all(out->lock)) != NULL) return 1;
    save_session_release(out, 0);
    return 0;
}

void save_session_release(SaveSessionLog *log, int forget)
{
    if (log->lock && forget) close_and_remove(log->lock, log->path);
    else if (log->lock) lock_close(log->lock);
    free(log->text);
    log->lock = NULL;
    log->text = NULL;
}
