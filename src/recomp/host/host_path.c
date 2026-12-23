/* host_path.c - see host_path.h. */
#ifndef _WIN32
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif
#endif
#include "host_path.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

/* ---- names -------------------------------------------------------------- */

static int is_sep(char c)
{
#ifdef _WIN32
    return c == '/' || c == '\\';
#else
    return c == '/';
#endif
}

static int copy_text(const char *s, size_t len, char *out, size_t n)
{
    if (len >= n) { errno = ENAMETOOLONG; return 0; }
    memmove(out, s, len);
    out[len] = 0;
    return 1;
}

const char *host_path_base(const char *path)
{
    const char *b = path;
#ifdef _WIN32
    if (path[0] && path[1] == ':') b = path + 2;
#endif
    for (const char *p = b; *p; p++)
        if (is_sep(*p)) b = p + 1;
    return b;
}

/* Length of the part that names a root: "/", "C:\", "C:", "\\srv\share\". */
static size_t root_len(const char *p)
{
    size_t i = 0;
#ifdef _WIN32
    if (p[0] && p[1] == ':') return is_sep(p[2]) ? 3 : 2;
    if (is_sep(p[0]) && is_sep(p[1])) {
        i = 2;
        for (int part = 0; part < 2; part++) {
            while (p[i] && !is_sep(p[i])) i++;
            if (is_sep(p[i])) i++;
        }
        return i;
    }
#endif
    while (is_sep(p[i])) i++;
    return i;
}

int host_path_dir(const char *path, char *out, size_t n)
{
    size_t root = root_len(path), len = strlen(path);
    while (len > root && is_sep(path[len - 1])) len--;
    while (len > root && !is_sep(path[len - 1])) len--;
    while (len > root && is_sep(path[len - 1])) len--;
    if (len == 0) return copy_text(".", 1, out, n);
#ifdef _WIN32
    /* "C:" alone would be the device, not the current folder on it. */
    if (len == 2 && path[1] == ':') {
        if (n < 4) { errno = ENAMETOOLONG; return 0; }
        out[0] = path[0];
        memcpy(out + 1, ":.", 3);
        return 1;
    }
#endif
    return copy_text(path, len, out, n);
}

int host_path_is_rooted(const char *path)
{
    return root_len(path) > 0;
}

/* ---- Windows ------------------------------------------------------------ */

#ifdef _WIN32

/* CreateDirectory needs room for an 8.3 name, so its limit is below 260. */
#define SHORT_PATH_LIMIT 240

int host_text_wide(const char *text, wchar_t *out, size_t n)
{
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, out, (int)n))
        return 1;
    if (GetLastError() == ERROR_NO_UNICODE_TRANSLATION &&
        MultiByteToWideChar(CP_ACP, 0, text, -1, out, (int)n)) return 1;
    if (n) out[0] = 0;
    errno = ENAMETOOLONG;
    return 0;
}

int host_text_utf8(const wchar_t *text, char *out, size_t n)
{
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, out, (int)n,
                            NULL, NULL)) return 1;
    if (n) out[0] = 0;
    errno = GetLastError() == ERROR_INSUFFICIENT_BUFFER ? ENAMETOOLONG : EILSEQ;
    return 0;
}

int host_path_wide(const char *path, wchar_t *out, size_t n)
{
    wchar_t full[HOST_PATH_MAX];
    if (!host_text_wide(path, out, n)) return 0;
    if (wcsncmp(out, L"\\\\?\\", 4) == 0 || wcsncmp(out, L"\\\\.\\", 4) == 0)
        return 1;
    DWORD len = GetFullPathNameW(out, HOST_PATH_MAX, full, NULL);
    if (len < SHORT_PATH_LIMIT) return 1;
    int unc = full[0] == L'\\' && full[1] == L'\\';
    const wchar_t *prefix = unc ? L"\\\\?\\UNC" : L"\\\\?\\";
    size_t at = wcslen(prefix), skip = unc ? 1 : 0;
    if (len >= HOST_PATH_MAX || at + len - skip >= n) {
        errno = ENAMETOOLONG;
        return 0;
    }
    memcpy(out, prefix, at * sizeof *out);
    memcpy(out + at, full + skip, (len - skip + 1) * sizeof *out);
    return 1;
}

static int set_errno_from_win(void)
{
    switch (GetLastError()) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND: errno = ENOENT; break;
    case ERROR_ALREADY_EXISTS:
    case ERROR_FILE_EXISTS:    errno = EEXIST; break;
    case ERROR_DISK_FULL:      errno = ENOSPC; break;
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION: errno = EBUSY; break;
    default:                   errno = EACCES; break;
    }
    return 0;
}

int host_path_abs(const char *path, char *out, size_t n)
{
    wchar_t in[HOST_PATH_MAX], full[HOST_PATH_MAX];
    if (!*path) { errno = ENOENT; return 0; }
    if (!host_text_wide(path, in, HOST_PATH_MAX)) return 0;
    DWORD len = GetFullPathNameW(in, HOST_PATH_MAX, full, NULL);
    if (len == 0) return set_errno_from_win();
    if (len >= HOST_PATH_MAX) { errno = ENAMETOOLONG; return 0; }
    return host_text_utf8(full, out, n);
}

int host_path_from_native(const char *native, char *out, size_t n)
{
    wchar_t w[HOST_PATH_MAX];
    if (!MultiByteToWideChar(CP_ACP, 0, native, -1, w, HOST_PATH_MAX)) {
        errno = ENAMETOOLONG;
        return 0;
    }
    return host_text_utf8(w, out, n);
}

int host_path_to_native(const char *path, char *out, size_t n)
{
    wchar_t w[HOST_PATH_MAX];
    BOOL lossy = FALSE;
    if (!host_text_wide(path, w, HOST_PATH_MAX)) return 0;
    if (!WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, w, -1, out, (int)n,
                             NULL, &lossy)) {
        errno = ENAMETOOLONG;
        return 0;
    }
    if (lossy) errno = EILSEQ;
    return !lossy;
}

int host_path_getenv(const char *name, char *out, size_t n)
{
    wchar_t key[128], value[HOST_PATH_MAX];
    if (!host_text_wide(name, key, 128)) return 0;
    DWORD len = GetEnvironmentVariableW(key, value, HOST_PATH_MAX);
    if (len == 0 || len >= HOST_PATH_MAX) return 0;
    return host_text_utf8(value, out, n);
}

FILE *host_fopen(const char *path, const char *mode)
{
    wchar_t w[HOST_PATH_MAX], m[16];
    if (!host_path_wide(path, w, HOST_PATH_MAX) || !host_text_wide(mode, m, 16))
        return NULL;
    FILE *f = _wfopen(w, m);
    if (!f && _doserrno == ERROR_SHARING_VIOLATION) errno = EBUSY;
    return f;
}

FILE *host_fopen_wait(const char *path, const char *mode)
{
    FILE *f;
    for (int i = 0; !(f = host_fopen(path, mode)) && errno == EBUSY && i < 10; i++)
        Sleep(50);
    return f;
}

/* Not fopen's "x": the player's C runtime may not know it. */
FILE *host_fopen_new(const char *path)
{
    wchar_t w[HOST_PATH_MAX];
    if (!host_path_wide(path, w, HOST_PATH_MAX)) return NULL;
    int fd = _wopen(w, _O_CREAT | _O_EXCL | _O_RDWR | _O_BINARY,
                    _S_IREAD | _S_IWRITE);
    if (fd < 0) return NULL;
    FILE *f = _fdopen(fd, "w+b");
    if (!f) { _close(fd); _wremove(w); }
    return f;
}

int host_fsync(FILE *f)
{
    return fflush(f) == 0 && _commit(_fileno(f)) == 0;
}

int host_stat(const char *path, HostStat *st)
{
    wchar_t w[HOST_PATH_MAX];
    WIN32_FILE_ATTRIBUTE_DATA a;
    memset(st, 0, sizeof *st);
    if (!host_path_wide(path, w, HOST_PATH_MAX)) return 0;
    if (!GetFileAttributesExW(w, GetFileExInfoStandard, &a))
        return set_errno_from_win();
    st->kind = a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? HOST_PATH_DIR
             : a.dwFileAttributes & FILE_ATTRIBUTE_DEVICE ? HOST_PATH_OTHER
                                                          : HOST_PATH_FILE;
    st->is_link = (a.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    st->online_only = (a.dwFileAttributes &
                       0x00400000u /* FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS */) != 0;
    st->size = (uint64_t)a.nFileSizeHigh << 32 | a.nFileSizeLow;
    /* 100 ns units since 1601. */
    uint64_t t = (uint64_t)a.ftLastWriteTime.dwHighDateTime << 32 |
                 a.ftLastWriteTime.dwLowDateTime;
    st->mtime = (int64_t)(t / 10000000u) - 11644473600LL;
    return 1;
}

/* The opened path with every link followed.  A RAM or virtual drive may have no
 * drive letter that Windows can report; its volume or device name works too. */
static DWORD final_path(HANDLE h, wchar_t *out)
{
    static const wchar_t global[] = L"\\\\?\\GLOBALROOT";
    const DWORD k = sizeof global / sizeof global[0] - 1;
    DWORD len = GetFinalPathNameByHandleW(h, out, HOST_PATH_MAX, VOLUME_NAME_DOS);
    if (len == 0)
        len = GetFinalPathNameByHandleW(h, out, HOST_PATH_MAX, VOLUME_NAME_GUID);
    if (len == 0) {
        memcpy(out, global, k * sizeof *out);
        len = GetFinalPathNameByHandleW(h, out + k, HOST_PATH_MAX - k, VOLUME_NAME_NT);
        if (len) len += k;
    }
    return len;
}

int host_path_resolve(const char *path, char *out, size_t n)
{
    wchar_t w[HOST_PATH_MAX];
    if (!host_path_wide(path, w, HOST_PATH_MAX)) return 0;
    HANDLE h = CreateFileW(w, 0, FILE_SHARE_READ | FILE_SHARE_WRITE |
                           FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE) return set_errno_from_win();
    DWORD len = final_path(h, w);
    int ok = len != 0 || set_errno_from_win();      /* before CloseHandle() */
    CloseHandle(h);
    if (!ok) return 0;
    if (len >= HOST_PATH_MAX) { errno = ENAMETOOLONG; return 0; }
    return host_text_utf8(w, out, n);
}

void host_path_match_case(char *path) { (void)path; }

int host_remove(const char *path)
{
    wchar_t w[HOST_PATH_MAX];
    return host_path_wide(path, w, HOST_PATH_MAX) && _wremove(w) == 0;
}

int host_mkdir(const char *path)
{
    wchar_t w[HOST_PATH_MAX];
    return host_path_wide(path, w, HOST_PATH_MAX) && _wmkdir(w) == 0;
}

static int move_file(const char *from, const char *to, DWORD flags)
{
    wchar_t a[HOST_PATH_MAX], b[HOST_PATH_MAX];
    if (!host_path_wide(from, a, HOST_PATH_MAX) ||
        !host_path_wide(to, b, HOST_PATH_MAX)) return 0;
    for (int i = 0; ; i++) {
        if (MoveFileExW(a, b, flags | MOVEFILE_WRITE_THROUGH)) return 1;
        DWORD err = GetLastError();
        if (i == 10 || (err != ERROR_SHARING_VIOLATION &&
                        err != ERROR_ACCESS_DENIED)) {
            /* Replacing a file that somebody has open is reported as "access
             * denied".  Ask again in a way that tells the two apart. */
            HANDLE h = err != ERROR_ACCESS_DENIED ? INVALID_HANDLE_VALUE
                : CreateFileW(b, DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE |
                              FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
            if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
            else if (err == ERROR_ACCESS_DENIED &&
                     GetLastError() == ERROR_SHARING_VIOLATION)
                err = ERROR_SHARING_VIOLATION;
            SetLastError(err);
            return set_errno_from_win();
        }
        Sleep(50);
    }
}

int host_replace(const char *from, const char *to)
{
    return move_file(from, to, MOVEFILE_REPLACE_EXISTING);
}

int host_rename_new(const char *from, const char *to)
{
    return move_file(from, to, 0);
}

int host_list_dir(const char *dir, int (*fn)(void *user, const char *name),
                  void *user)
{
    char pattern[HOST_PATH_MAX], name[MAX_PATH * 3];
    wchar_t w[HOST_PATH_MAX];
    WIN32_FIND_DATAW fd;
    int len = snprintf(pattern, sizeof pattern, "%s/*", dir);
    if (len < 0 || (size_t)len >= sizeof pattern) {
        errno = ENAMETOOLONG;
        return 0;
    }
    if (!host_path_wide(pattern, w, HOST_PATH_MAX)) return 0;
    HANDLE h = FindFirstFileW(w, &fd);
    if (h == INVALID_HANDLE_VALUE) return set_errno_from_win();
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
            continue;
        /* A name with half a surrogate pair has no UTF-8 form. */
        if (host_text_utf8(fd.cFileName, name, sizeof name) && fn(user, name))
            break;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return 1;
}

/* ---- POSIX -------------------------------------------------------------- */

#else

int host_path_abs(const char *path, char *out, size_t n)
{
    char in[HOST_PATH_MAX * 2];
    size_t len = 0;
    if (!*path) { errno = ENOENT; return 0; }
    if (path[0] != '/') {
        if (!getcwd(in, HOST_PATH_MAX)) return 0;
        len = strlen(in);
        in[len++] = '/';
    }
    if (!copy_text(path, strlen(path), in + len, sizeof in - len) || n < 2) {
        errno = ENAMETOOLONG;
        return 0;
    }
    size_t pos = 0;
    for (const char *p = in; *p; ) {
        while (*p == '/') p++;
        const char *s = p;
        while (*p && *p != '/') p++;
        size_t part = (size_t)(p - s);
        if (part == 0 || (part == 1 && s[0] == '.')) continue;
        if (part == 2 && s[0] == '.' && s[1] == '.') {
            while (pos > 0 && out[--pos] != '/') { }
            continue;
        }
        if (pos + 1 + part >= n) { errno = ENAMETOOLONG; return 0; }
        out[pos++] = '/';
        memcpy(out + pos, s, part);
        pos += part;
    }
    if (pos == 0) out[pos++] = '/';
    out[pos] = 0;
    return 1;
}

int host_path_from_native(const char *native, char *out, size_t n)
{
    return copy_text(native, strlen(native), out, n);
}

int host_path_to_native(const char *path, char *out, size_t n)
{
    return copy_text(path, strlen(path), out, n);
}

int host_path_getenv(const char *name, char *out, size_t n)
{
    const char *s = getenv(name);
    return s && *s && copy_text(s, strlen(s), out, n);
}

FILE *host_fopen(const char *path, const char *mode)
{
    return fopen(path, mode);
}

FILE *host_fopen_wait(const char *path, const char *mode)
{
    return fopen(path, mode);       /* nobody can lock a file against this */
}

FILE *host_fopen_new(const char *path)
{
    int fd = open(path, O_CREAT | O_EXCL | O_RDWR, 0666);
    if (fd < 0) return NULL;
    FILE *f = fdopen(fd, "w+b");
    if (!f) { close(fd); remove(path); }
    return f;
}

int host_fsync(FILE *f)
{
    if (fflush(f) != 0) return 0;
#ifdef __WIIU__
    return 1;       /* fsync() is not dependable there */
#else
    return fsync(fileno(f)) == 0;
#endif
}

int host_stat(const char *path, HostStat *st)
{
    struct stat s;
    memset(st, 0, sizeof *st);
    if (lstat(path, &s) != 0) return 0;
    st->is_link = S_ISLNK(s.st_mode) != 0;
    if (st->is_link && stat(path, &s) != 0) return 0;
    st->kind = S_ISREG(s.st_mode) ? HOST_PATH_FILE
             : S_ISDIR(s.st_mode) ? HOST_PATH_DIR : HOST_PATH_OTHER;
    st->size = (uint64_t)s.st_size;
    st->mtime = (int64_t)s.st_mtime;
    return 1;
}

int host_path_resolve(const char *path, char *out, size_t n)
{
#ifdef __WIIU__
    return host_path_abs(path, out, n);     /* no links there */
#else
    char *real = realpath(path, NULL);
    if (!real) return 0;
    int ok = copy_text(real, strlen(real), out, n);
    free(real);
    return ok;
#endif
}

static int same_letters(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        int x = *a >= 'A' && *a <= 'Z' ? *a + 32 : *a;
        int y = *b >= 'A' && *b <= 'Z' ? *b + 32 : *b;
        if (x != y) return 0;
    }
    return *a == *b;
}

void host_path_match_case(char *path)
{
    char dir[HOST_PATH_MAX], best[256] = "";
    struct stat s;
    char *base = path + (host_path_base(path) - path);      /* writable */
    if (!*base || lstat(path, &s) == 0 || errno != ENOENT ||
        !host_path_dir(path, dir, sizeof dir)) return;
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        /* With several, always the same one. */
        if (same_letters(de->d_name, base) && strlen(de->d_name) < sizeof best &&
            (!best[0] || strcmp(de->d_name, best) < 0))
            strcpy(best, de->d_name);
    }
    closedir(d);
    if (best[0]) memcpy(base, best, strlen(best));      /* the same length */
}

int host_remove(const char *path)
{
    return remove(path) == 0;
}

int host_mkdir(const char *path)
{
    return mkdir(path, 0777) == 0;
}

/* Persist the folder entry; the data itself must already be synced. */
static void sync_parent(const char *path)
{
#ifndef __WIIU__
    char dir[HOST_PATH_MAX];
    if (!host_path_dir(path, dir, sizeof dir)) return;
    int fd = open(dir, O_RDONLY);
    if (fd >= 0) { (void)fsync(fd); close(fd); }
#else
    (void)path;
#endif
}

int host_replace(const char *from, const char *to)
{
    if (rename(from, to) != 0) return 0;
    sync_parent(to);
    return 1;
}

int host_rename_new(const char *from, const char *to)
{
#ifndef __WIIU__
    if (link(from, to) == 0) {
        (void)unlink(from);
        sync_parent(to);
        return 1;
    }
    if (errno == EEXIST) return 0;
#endif
    /* No hard links here, as on FAT: a small gap has to do. */
    struct stat s;
    if (lstat(to, &s) == 0) { errno = EEXIST; return 0; }
    return host_replace(from, to);
}

int host_list_dir(const char *dir, int (*fn)(void *user, const char *name),
                  void *user)
{
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
            continue;
        if (fn(user, de->d_name)) break;
    }
    closedir(d);
    return 1;
}

#endif

HostPathKind host_path_kind(const char *path)
{
    HostStat st;
    if (host_stat(path, &st)) return st.kind;
    return errno == ENOENT || errno == ENOTDIR ? HOST_PATH_ABSENT : HOST_PATH_ERROR;
}
