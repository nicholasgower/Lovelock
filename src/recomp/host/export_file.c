/* Timestamped export files; see export_file.h. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(_WIN32) && (!defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0602)
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0602     /* FileIdInfo */
#endif
#include "export_file.h"
#include "host_path.h"
#include "host_text.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#define MAX_SAME_SECOND 999

#ifdef _WIN32
#define FINAL_MAX HOST_PATH_MAX

static HANDLE open_dir(const wchar_t *path)
{
    return CreateFileW(path, 0,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
}

int export_dir_test_nt_names;

/* The folder's identity.  Some network and virtual file systems report success
 * and zeros, which would make all their folders look the same. */
static int get_id(HANDLE h, FILE_ID_INFO *id)
{
    static const FILE_ID_128 none;
    return GetFileInformationByHandleEx(h, FileIdInfo, id, sizeof *id) &&
           memcmp(&id->FileId, &none, sizeof none) != 0;
}

/* The path with links, substituted drives and short names resolved, without a
 * trailing separator, and the folder's identity if the volume has one.  With nt
 * it goes through the volume's device name, which also exists for RAM and
 * virtual drives that the mount manager does not know. */
static int resolve_dir(const char *path, int nt, wchar_t *out, FILE_ID_INFO *id,
                       int *has_id)
{
    static const wchar_t global[] = L"\\\\?\\GLOBALROOT";
    size_t k = nt ? wcslen(global) : 0;
    if (!host_path_wide(path, out, FINAL_MAX)) return -1;
    HANDLE h = open_dir(out);
    if (h == INVALID_HANDLE_VALUE) return -1;
    memcpy(out, global, k * sizeof *out);
    DWORD n = GetFinalPathNameByHandleW(h, out + k, (DWORD)(FINAL_MAX - k),
                                        nt ? VOLUME_NAME_NT : VOLUME_NAME_DOS);
    *has_id = get_id(h, id);
    CloseHandle(h);
    if (n == 0 || n >= FINAL_MAX - k) return -1;
    n += (DWORD)k;
    if (out[n - 1] == L'\\') out[n - 1] = 0;
    return 0;
}

/* Compare resolved folders, given as resolve_dir() gives them.  Changes d. */
static int is_below(wchar_t *d, FILE_ID_INFO did, int d_id,
                    const wchar_t *r, FILE_ID_INFO rid, int r_id)
{
    if (d_id && r_id && memcmp(&did, &rid, sizeof rid) == 0) return 1;
    size_t n = wcslen(r);
    if (n && _wcsnicmp(d, r, n) == 0 && (!d[n] || d[n] == L'\\')) return 1;
    /* The same folder can still have two names, such as a drive and a share of
     * it, so compare identities all the way up. */
    while (r_id) {
        HANDLE h = open_dir(d);
        if (h != INVALID_HANDLE_VALUE) {
            int same = get_id(h, &did) && memcmp(&did, &rid, sizeof rid) == 0;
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

int export_dir_is_inside(const char *dir, const char *root)
{
    static wchar_t d[FINAL_MAX], r[FINAL_MAX];
    FILE_ID_INFO did, rid;
    int d_id, r_id;
    /* Both names must be of one kind to be comparable. */
    int nt = export_dir_test_nt_names;
    while (resolve_dir(dir, nt, d, &did, &d_id) != 0 ||
           resolve_dir(root, nt, r, &rid, &r_id) != 0)
        if (nt++) return -1;
    return is_below(d, did, d_id, r, rid, r_id);
}

static struct {
    char root[HOST_PATH_MAX];
    wchar_t name[2][FINAL_MAX];     /* DOS and NT, or "" */
    FILE_ID_INFO id;
    int has_id;
} g_root;

void export_root_remember(const char *root)
{
    memset(&g_root, 0, sizeof g_root);
    snprintf(g_root.root, sizeof g_root.root, "%s", root);
    for (int nt = 0; nt < 2; nt++) {
        FILE_ID_INFO id;
        int has_id;
        if (resolve_dir(root, nt, g_root.name[nt], &id, &has_id) != 0) {
            g_root.name[nt][0] = 0;
        } else if (has_id) {
            g_root.id = id;
            g_root.has_id = 1;
        }
    }
}

int export_dir_was_inside(const char *dir, const char *root)
{
    static wchar_t d[FINAL_MAX];
    int known = -1;
    if (strcmp(root, g_root.root) != 0) return -1;
    for (int nt = 0; nt < 2; nt++) {
        FILE_ID_INFO id;
        int has_id;
        if (!g_root.name[nt][0] || resolve_dir(dir, nt, d, &id, &has_id) != 0)
            continue;
        known = 0;
        if (is_below(d, id, has_id, g_root.name[nt], g_root.id, g_root.has_id))
            return 1;
    }
    return known;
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

int export_dir_is_inside(const char *dir, const char *root)
{
    char d[1200], r[1200];
    if (full_path(dir, d, sizeof d) != 0 || full_path(root, r, sizeof r) != 0)
        return -1;
    size_t i = 0;
    while (r[i] && tolower((unsigned char)d[i]) == tolower((unsigned char)r[i])) i++;
    return !r[i] && (!d[i] || d[i] == '/');
}

/* The answer above needs no disk, so there is nothing to remember. */
void export_root_remember(const char *root) { (void)root; }
int export_dir_was_inside(const char *dir, const char *root)
{ (void)dir; (void)root; return -1; }
#else
int export_dir_is_inside(const char *dir, const char *root)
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

static char g_root[HOST_PATH_MAX], g_root_real[HOST_PATH_MAX];

void export_root_remember(const char *root)
{
    snprintf(g_root, sizeof g_root, "%s", root);
    if (!host_path_resolve(root, g_root_real, sizeof g_root_real))
        g_root_real[0] = 0;
}

/* By path only: the next drive to be plugged in can get the same device number,
 * and on FAT the same inode numbers. */
int export_dir_was_inside(const char *dir, const char *root)
{
    char d[HOST_PATH_MAX];
    size_t n = strlen(g_root_real);
    if (!n || strcmp(root, g_root) != 0 || !host_path_resolve(dir, d, sizeof d))
        return -1;
    return strncmp(d, g_root_real, n) == 0 && (!d[n] || d[n] == '/' || n == 1);
}
#endif

int export_dir_check(const char *dir, const char *game_dir,
                     char *err, size_t err_sz)
{
    if (!game_dir || !*game_dir) return 0;
    int in = export_dir_is_inside(dir, game_dir);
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
    if (host_path_kind(dir) == HOST_PATH_ABSENT) {
        char parent[HOST_PATH_MAX];
        if (!host_path_dir(dir, parent, sizeof parent)) {
            snprintf(err, err_sz, "%s", host_text("export.path_long", "output path is too long"));
            return -1;
        }
        if (export_dir_check(parent, game_dir, err, err_sz) != 0) return -1;
        if (!host_mkdir(dir) && errno != EEXIST) {
            snprintf(err, err_sz, host_text("export.create", "cannot create %s: %s"), dir, strerror(errno));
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
            snprintf(err, err_sz, host_text("export.name_long", "%s path is too long"), prefix);
            return -1;
        }
        errno = 0;
        f = host_fopen_new(out_path);
        if (!f && errno != EEXIST) {
            snprintf(err, err_sz, host_text("export.create", "cannot create %s: %s"), out_path,
                     strerror(errno));
            return -1;
        }
    }
    if (!f) {
        snprintf(err, err_sz, host_text("export.many", "too many files named like %s"), out_path);
        return -1;
    }
    int ok = fwrite(data, 1, len, f) == len;
    if (fclose(f) != 0) ok = 0;
    if (!ok) {
        snprintf(err, err_sz, host_text("export.write", "cannot write %s: %s"), out_path, strerror(errno));
        (void)host_remove(out_path);
        return -1;
    }
    return 0;
}