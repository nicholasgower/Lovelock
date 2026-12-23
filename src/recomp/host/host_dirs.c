/* host_dirs.c - see host_dirs.h. */
#if !defined(_WIN32) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#endif
#include "host_dirs.h"

#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#define make_dir(p) _mkdir(p)
#define is_sep(c) ((c) == '/' || (c) == '\\')
#else
#define make_dir(p) mkdir(p, 0777)
#define is_sep(c) ((c) == '/')
#endif

int host_is_dir(const char *path)
{
#ifdef _WIN32
    DWORD a = GetFileAttributesA(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

size_t host_dir_root_len(const char *p)
{
    size_t i = 0;
#ifdef _WIN32
    int share = is_sep(p[0]) && is_sep(p[1]);
    if (share) {
        i = 2;
        if ((p[2] == '?' || p[2] == '.') && is_sep(p[3])) {     /* \\?\C:\ */
            share = !_strnicmp(p + 4, "UNC", 3) && is_sep(p[7]);
            i = share ? 8 : 4;
        }
    }
    for (int part = 0; share && part < 2; part++) {
        while (p[i] && !is_sep(p[i])) i++;
        if (p[i]) i++;
    }
    if (share) return i;
    if (p[i] && p[i + 1] == ':') i += 2;
#endif
    return is_sep(p[i]) ? i + 1 : i;
}

int host_mkdir_p(const char *path)
{
    char tmp[1024];
    size_t n = path ? strlen(path) : 0;
    if (!n || host_is_dir(path)) return 0;
    if (n >= sizeof tmp) return -1;
    memcpy(tmp, path, n + 1);
    /* An existing parent can refuse mkdir() with any error, so look instead. */
    for (size_t i = host_dir_root_len(tmp); i < n; i++) {
        if (!is_sep(tmp[i])) continue;
        char sep = tmp[i];
        tmp[i] = '\0';
        int ok = make_dir(tmp) == 0 || host_is_dir(tmp);
        tmp[i] = sep;
#ifdef __WIIU__
        ok = 1;     /* odd results for mounts; the write probe decides */
#endif
        if (!ok) return -1;
    }
#ifdef __WIIU__
    (void)make_dir(tmp);
    return 0;
#else
    return make_dir(tmp) == 0 || host_is_dir(tmp) ? 0 : -1;
#endif
}
