/* save_trash.c - save_trash_desktop() of save_files.h.  main.c uses mac_app.m
 * instead on macOS. */
#if !defined(_WIN32) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#endif
#include "save_files.h"

#include "host_path.h"
#include "host_text.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>

SaveTrashResult save_trash_desktop(void *user, const char *path,
                                   char *err, size_t err_n)
{
    wchar_t from[MAX_PATH + 1], root[MAX_PATH + 1];
    SHQUERYRBINFO info;
    SHFILEOPSTRUCTW op;
    /* The recycle bin takes no longer paths.  Network drives and most sticks have
     * none, and the shell would delete the file there for good. */
    memset(from, 0, sizeof from);       /* the list ends with two NULs */
    if (!host_text_wide(path, from, MAX_PATH) ||
        !GetVolumePathNameW(from, root, MAX_PATH) ||
        GetDriveTypeW(root) != DRIVE_FIXED) return SAVE_TRASH_NONE;
    memset(&info, 0, sizeof info);
    info.cbSize = sizeof info;
    if (SHQueryRecycleBinW(root, &info) != S_OK) return SAVE_TRASH_NONE;
    memset(&op, 0, sizeof op);
    op.hwnd = (HWND)user;
    op.wFunc = FO_DELETE;
    op.pFrom = from;
    /* Windows still asks if it cannot recycle the file after all. */
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI |
                FOF_WANTNUKEWARNING;
    int rc = SHFileOperationW(&op);
    if (rc == 0 && !op.fAnyOperationsAborted) return SAVE_TRASH_DONE;
    if (rc == 0)
        snprintf(err, err_n, "%s", host_text("save.cancelled", "Cancelled."));
    else
        snprintf(err, err_n, host_text("saves.trash_failed",
                 "Windows could not move it to the Recycle Bin (error %d)."), rc);
    return SAVE_TRASH_FAILED;
}

#elif defined(__WIIU__) || defined(__APPLE__)

SaveTrashResult save_trash_desktop(void *user, const char *path,
                                   char *err, size_t err_n)
{
    (void)user; (void)path; (void)err; (void)err_n;
    return SAVE_TRASH_NONE;
}

#else
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* mkdir -p, private like the specification wants it. */
static int make_dirs(char *path)
{
    for (char *p = path + 1; ; p++) {
        if (*p && *p != '/') continue;
        char c = *p;
        *p = '\0';
        int ok = mkdir(path, 0700) == 0 || errno == EEXIST;
        *p = c;
        if (!ok) return 0;
        if (!c) return 1;
    }
}

/* https://specifications.freedesktop.org/trash-spec/ : the home trash.  The one
 * at the top of another volume is not supported. */
SaveTrashResult save_trash_desktop(void *user, const char *path,
                                   char *err, size_t err_n)
{
    char trash[HOST_PATH_MAX - 300], dir[HOST_PATH_MAX], info[HOST_PATH_MAX],
         file[HOST_PATH_MAX], when[40];
    const char *data = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
    const char *base = host_path_base(path);
    struct stat st;
    int fd = -1, len;
    (void)user;
    if (data && data[0] == '/') len = snprintf(trash, sizeof trash, "%s/Trash", data);
    else if (home && home[0] == '/')
        len = snprintf(trash, sizeof trash, "%s/.local/share/Trash", home);
    else return SAVE_TRASH_NONE;
    if (len >= (int)sizeof trash) return SAVE_TRASH_NONE;
    for (int i = 0; i < 2; i++) {
        snprintf(dir, sizeof dir, "%s/%s", trash, i ? "info" : "files");
        if (!make_dirs(dir)) return SAVE_TRASH_NONE;
    }
    /* Creating the info file reserves the name. */
    for (int i = 1; fd < 0 && i < 10000; i++) {
        char name[NAME_MAX + 1];
        if (i == 1) snprintf(name, sizeof name, "%.200s", base);
        else snprintf(name, sizeof name, "%.200s.%d", base, i);
        if (snprintf(info, sizeof info, "%s/info/%s.trashinfo", trash, name) >=
                (int)sizeof info ||
            snprintf(file, sizeof file, "%s/files/%s", trash, name) >= (int)sizeof file)
            return SAVE_TRASH_NONE;
        if (lstat(file, &st) == 0) continue;
        fd = open(info, O_CREAT | O_EXCL | O_WRONLY, 0600);
        if (fd < 0 && errno != EEXIST) return SAVE_TRASH_NONE;
    }
    FILE *f = fd >= 0 ? fdopen(fd, "w") : NULL;
    if (!f) {
        if (fd >= 0) { close(fd); unlink(info); }
        return SAVE_TRASH_NONE;
    }
    time_t now = time(NULL);
    struct tm *lt = localtime(&now);
    if (!lt || !strftime(when, sizeof when, "%Y-%m-%dT%H:%M:%S", lt))
        snprintf(when, sizeof when, "1970-01-01T00:00:00");
    fputs("[Trash Info]\nPath=", f);
    for (const unsigned char *p = (const unsigned char *)path; *p; p++) {
        int plain = (*p | 32) >= 'a' && (*p | 32) <= 'z';
        if (plain || (*p >= '0' && *p <= '9') || strchr("/-_.~", *p)) fputc(*p, f);
        else fprintf(f, "%%%02X", *p);
    }
    fprintf(f, "\nDeletionDate=%s\n", when);
    int ok = !ferror(f);
    if (fclose(f) != 0) ok = 0;
    if (ok && rename(path, file) == 0) return SAVE_TRASH_DONE;
    int e = errno;
    unlink(info);
    if (ok && e == EXDEV) return SAVE_TRASH_NONE;
    snprintf(err, err_n, host_text("saves.trash_failed_why",
             "Not moved to the trash: %s."), strerror(e));
    return SAVE_TRASH_FAILED;
}
#endif
