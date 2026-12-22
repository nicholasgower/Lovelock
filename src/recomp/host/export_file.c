/* Timestamped export files; see export_file.h. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(_WIN32) && (!defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0602)
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0602     /* FileIdInfo */
#endif
#include "export_file.h"
#include "host_text.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

#define MAX_SAME_SECOND 999

/* Create a file that must not exist yet.  fopen's "x" flag is not available
 * in every C runtime the player build can use. */
static FILE *create_exclusive(const char *path)
{
#ifdef _WIN32
    int fd = _open(path, _O_CREAT | _O_EXCL | _O_WRONLY | _O_BINARY,
                   _S_IREAD | _S_IWRITE);
    if (fd < 0) return NULL;
    FILE *f = _fdopen(fd, "wb");
    if (!f) _close(fd);
#else
    int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0666);
    if (fd < 0) return NULL;
    FILE *f = fdopen(fd, "wb");
    if (!f) close(fd);
#endif
    if (!f) remove(path);
    return f;
}

/* is_inside(): 1 if dir is root or below it, 0 if not, -1 if unknown. */
#ifdef _WIN32
#define FINAL_MAX 4096

static HANDLE open_dir(const wchar_t *path)
{
    return CreateFileW(path, 0,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
}

int export_dir_test_nt_names;

/* The path with links, substituted drives and short names resolved, without a
 * trailing separator, and the folder's identity if the volume has one.  With nt
 * it goes through the volume's device name, which also exists for RAM and
 * virtual drives that the mount manager does not know. */
static int resolve_dir(const char *path, int nt, wchar_t *out, FILE_ID_INFO *id,
                       int *has_id)
{
    static const wchar_t global[] = L"\\\\?\\GLOBALROOT";
    size_t k = nt ? wcslen(global) : 0;
    HANDLE h = CreateFileA(path, 0,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE) return -1;
    memcpy(out, global, k * sizeof *out);
    DWORD n = GetFinalPathNameByHandleW(h, out + k, (DWORD)(FINAL_MAX - k),
                                        nt ? VOLUME_NAME_NT : VOLUME_NAME_DOS);
    *has_id = GetFileInformationByHandleEx(h, FileIdInfo, id, sizeof *id) != 0;
    CloseHandle(h);
    if (n == 0 || n >= FINAL_MAX - k) return -1;
    n += (DWORD)k;
    if (out[n - 1] == L'\\') out[n - 1] = 0;
    return 0;
}

static int is_inside(const char *dir, const char *root)
{
    static wchar_t d[FINAL_MAX], r[FINAL_MAX];
    FILE_ID_INFO did, rid;
    int d_id, r_id;
    /* Both names must be of one kind to be comparable. */
    int nt = export_dir_test_nt_names;
    while (resolve_dir(dir, nt, d, &did, &d_id) != 0 ||
           resolve_dir(root, nt, r, &rid, &r_id) != 0)
        if (nt++) return -1;
    if (d_id && r_id && memcmp(&did, &rid, sizeof rid) == 0) return 1;
    size_t n = wcslen(r);
    if (_wcsnicmp(d, r, n) == 0 && (!d[n] || d[n] == L'\\')) return 1;
    /* The same folder can still have two names, such as a drive and a share of
     * it, so compare identities all the way up. */
    while (r_id) {
        HANDLE h = open_dir(d);
        if (h != INVALID_HANDLE_VALUE) {
            int same = GetFileInformationByHandleEx(h, FileIdInfo, &did, sizeof did) &&
                       memcmp(&did, &rid, sizeof rid) == 0;
            CloseHandle(h);
            if (same) return 1;
        }
        size_t k = wcslen(d);
        if (k && d[k - 1] == L'\\') d[k - 1] = 0;
        wchar_t *slash = wcsrchr(d, L'\\');
        if (!slash || slash - d < 4) break;     /* past "\\\\?\\" */
        slash[1] = 0;                           /* "C:" alone is the device */
    }
    return 0;
}
#elif defined(__WIIU__)
/* No links here, and paths ignore case.  "fs:/vol" and "/vol" are the same. */
static int full_path(const char *path, char *out, size_t n)
{
    char cwd[512] = "";
    if (path[0] != '/' && !strchr(path, ':') && !getcwd(cwd, sizeof cwd)) return -1;
    int k = snprintf(out, n, "%s%s%s", cwd, cwd[0] ? "/" : "", path);
    if (k < 0 || (size_t)k >= n || strstr(out, "..")) return -1;
    char *colon = strchr(out, ':');
    if (colon) memmove(out, colon + 1, strlen(colon + 1) + 1);
    for (k = (int)strlen(out); k > 1 && out[k - 1] == '/'; k--) out[k - 1] = 0;
    return 0;
}

static int is_inside(const char *dir, const char *root)
{
    char d[1200], r[1200];
    if (full_path(dir, d, sizeof d) != 0 || full_path(root, r, sizeof r) != 0)
        return -1;
    size_t i = 0;
    while (r[i] && tolower((unsigned char)d[i]) == tolower((unsigned char)r[i])) i++;
    return !r[i] && (!d[i] || d[i] == '/');
}
#else
static int is_inside(const char *dir, const char *root)
{
    char path[4096];
    struct stat r, s, up;
    int n = snprintf(path, sizeof path, "%s", dir);
    if (n < 0 || (size_t)n >= sizeof path || stat(root, &r) != 0 ||
        stat(path, &s) != 0) return -1;
    /* ".." is the real parent even below a link, and identities do not depend
     * on spelling. */
    for (;;) {
        if (s.st_dev == r.st_dev && s.st_ino == r.st_ino) return 1;
        if ((size_t)n + 4 > sizeof path) return -1;
        memcpy(path + n, "/..", 4);
        n += 3;
        if (stat(path, &up) != 0) return -1;
        if (up.st_dev == s.st_dev && up.st_ino == s.st_ino) return 0;
        s = up;
    }
}
#endif

int export_dir_check(const char *dir, const char *game_dir,
                     char *err, size_t err_sz)
{
    if (!game_dir || !*game_dir) return 0;
    int in = is_inside(dir, game_dir);
    if (in == 0) return 0;
    snprintf(err, err_sz, "%s", in > 0
#ifdef __WIIU__
        /* A loose RPX keeps its data where the game files are by default. */
        ? host_text("export.in_game_dir_wiiu",
                    "Not saved: output is in the game folder.  Set another game_dir.")
#else
        ? host_text("export.in_game_dir",
                    "Not saved: output is in the game folder.  Use --data-dir.")
#endif
        : host_text("export.dir_unknown",
                    "Not saved: could not check the output folder."));
    return -1;
}

int export_dir_prepare(const char *dir, const char *game_dir,
                       char *err, size_t err_sz)
{
    struct stat st;
    if (stat(dir, &st) != 0) {
        char parent[1024];
        int n = snprintf(parent, sizeof parent, "%s", dir);
        if (n < 0 || (size_t)n >= sizeof parent) {
            snprintf(err, err_sz, "output path is too long");
            return -1;
        }
        char *slash = strrchr(parent, '/');
        if (!slash) snprintf(parent, sizeof parent, ".");
        else slash[slash == parent] = '\0';
        if (export_dir_check(parent, game_dir, err, err_sz) != 0) return -1;
#ifdef _WIN32
        int rc = _mkdir(dir);
#else
        int rc = mkdir(dir, 0777);
#endif
        if (rc != 0 && errno != EEXIST) {
            snprintf(err, err_sz, "cannot create %s: %s", dir, strerror(errno));
            return -1;
        }
    }
    return export_dir_check(dir, game_dir, err, err_sz);
}

int export_file_write(const char *dir, const char *prefix, const char *ext,
                      time_t when, const void *data, size_t len,
                      char *out_path, size_t out_path_sz,
                      char *err, size_t err_sz)
{
    char stamp[32] = "";
    struct tm *tm = localtime(&when);
    if (!tm || !strftime(stamp, sizeof stamp, "%Y%m%d_%H%M%S", tm))
        snprintf(stamp, sizeof stamp, "unknown");

    FILE *f = NULL;
    for (int n = 1; n <= MAX_SAME_SECOND && !f; n++) {
        char seq[16] = "";
        if (n > 1) snprintf(seq, sizeof seq, "_%02d", n);
        int got = snprintf(out_path, out_path_sz, "%s/%s_%s%s.%s", dir, prefix,
                           stamp, seq, ext);
        if (got < 0 || (size_t)got >= out_path_sz) {
            snprintf(err, err_sz, "%s path is too long", prefix);
            return -1;
        }
        errno = 0;
        f = create_exclusive(out_path);
        if (!f && errno != EEXIST) {
            snprintf(err, err_sz, "cannot create %s: %s", out_path,
                     strerror(errno));
            return -1;
        }
    }
    if (!f) {
        snprintf(err, err_sz, "too many files named like %s", out_path);
        return -1;
    }
    int ok = fwrite(data, 1, len, f) == len;
    if (fclose(f) != 0) ok = 0;
    if (!ok) {
        snprintf(err, err_sz, "cannot write %s: %s", out_path, strerror(errno));
        remove(out_path);
        return -1;
    }
    return 0;
}