/* Timestamped export files; see export_file.h. */
#include "export_file.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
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