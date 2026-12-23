/* save_import.c - see save_import.h. */
#if !defined(_WIN32) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#endif
#include "save_import.h"
#include "pla_file.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#ifdef _WIN32
#include <io.h>
#include <sys/utime.h>
#include <windows.h>
#else
#include <dirent.h>
#include <unistd.h>
#include <utime.h>
#endif

#define PATH_SIZE 2048
#ifdef _WIN32
#define SEPARATOR '\\'
#else
#define SEPARATOR '/'
#endif

/* Create a file that must not exist yet. */
static FILE *create_new(const char *path)
{
#ifdef _WIN32
    int fd = _open(path, _O_CREAT | _O_EXCL | _O_WRONLY | _O_BINARY,
                   _S_IREAD | _S_IWRITE);
    FILE *f = fd < 0 ? NULL : _fdopen(fd, "wb");
    if (fd >= 0 && !f) _close(fd);
#else
    int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0666);
    FILE *f = fd < 0 ? NULL : fdopen(fd, "wb");
    if (fd >= 0 && !f) close(fd);
#endif
    if (fd >= 0 && !f) remove(path);
    return f;
}

/* Returns 0, or -1 with nothing left behind. */
static int copy_save(const char *from, const char *to)
{
    const char *fault = getenv("SIMEARTH_IMPORT_FAULT");    /* tests: this file */
    if (fault && strstr(from, fault)) return -1;
    unsigned char *buf = (unsigned char *)malloc(PLA_FILE_SIZE);
    FILE *in = buf ? fopen(from, "rb") : NULL, *out = NULL;
    int ok = in && fread(buf, 1, PLA_FILE_SIZE, in) == PLA_FILE_SIZE;
    if (in) fclose(in);
    if (ok) out = create_new(to);
    if (out) {
        ok = fwrite(buf, 1, PLA_FILE_SIZE, out) == PLA_FILE_SIZE;
        if (fclose(out) != 0) ok = 0;
        if (!ok) remove(to);
    }
    free(buf);
    if (!ok || !out) return -1;
    /* Keep the date, which tells saves apart. */
#ifdef _WIN32
    struct _stat64 st;
    if (_stat64(from, &st) == 0) {
        struct __utimbuf64 t = { st.st_mtime, st.st_mtime };
        (void)_utime64(to, &t);
    }
#else
    struct stat st;
    if (stat(from, &st) == 0) {
        struct utimbuf t = { st.st_mtime, st.st_mtime };
        (void)utime(to, &t);
    }
#endif
    return 0;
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

static void one(const char *from, const char *to, const char *name, int copy,
                SaveImport *out)
{
    char src[PATH_SIZE], dst[PATH_SIZE];
    struct stat st;
    int *skipped = NULL;
    int a = snprintf(src, sizeof src, "%s/%s", from, name);
    int b = snprintf(dst, sizeof dst, "%s/%s", to, name);
    if (a < 0 || (size_t)a >= sizeof src || b < 0 || (size_t)b >= sizeof dst) {
        skipped = &out->failed;
    } else if (stat(dst, &st) == 0) {
        skipped = &out->exists;
    } else {
        unsigned bad = pla_file_check(src, NULL);
        if (bad) skipped = bad & PLA_ERR_IO ? &out->failed : &out->damaged;
        else if (copy && copy_save(src, dst) != 0) skipped = &out->failed;
        else out->good++;
    }
    if (skipped) {
        (*skipped)++;
        if (skipped == &out->failed) add_failed(out, name);
        if (!out->example[0]) snprintf(out->example, sizeof out->example, "%.63s", name);
    }
}

int save_import(const char *from, const char *to, int copy, SaveImport *out)
{
    memset(out, 0, sizeof *out);
    struct stat file;
    if (stat(from, &file) == 0 && (file.st_mode & S_IFMT) == S_IFREG) {
        char dir[PATH_SIZE];
        const char *name = from;
        for (const char *p = from; *p; p++)
            if (*p == '/' || (SEPARATOR == '\\' && *p == '\\')) name = p + 1;
        int k = snprintf(dir, sizeof dir, "%.*s", (int)(name - from), from);
        if (k < 0 || (size_t)k >= sizeof dir) return -1;
        one(k ? dir : ".", to, name, copy, out);
        return 0;
    }
#ifdef _WIN32
    char pattern[PATH_SIZE];
    WIN32_FIND_DATAA fd;
    int n = snprintf(pattern, sizeof pattern, "%s/*", from);
    if (n < 0 || (size_t)n >= sizeof pattern) return -1;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return -1;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && is_pla(fd.cFileName))
            one(from, to, fd.cFileName, copy, out);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(from);
    if (!d) return -1;
    for (struct dirent *e; (e = readdir(d)) != NULL;) {
        char path[PATH_SIZE];
        struct stat st;
        if (!is_pla(e->d_name)) continue;
        int n = snprintf(path, sizeof path, "%s/%s", from, e->d_name);
        if (n > 0 && (size_t)n < sizeof path && stat(path, &st) == 0 && S_ISREG(st.st_mode))
            one(from, to, e->d_name, copy, out);
    }
    closedir(d);
#endif
    return 0;
}
