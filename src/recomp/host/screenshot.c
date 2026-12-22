/*
 * screenshot.c - host screenshot files, clipboard copy and reveal-in-folder
 * (see screenshot.h).
 */
#include "screenshot.h"
#include "png_write.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include <io.h>
#else
#include <limits.h>
#include <unistd.h>
#ifndef __WIIU__
#include <sys/wait.h>
#endif
#endif

#define DIB_HEADER 40u
#define BMP_FILE_HEADER 14u
#define MAX_SAME_SECOND 999

static char *g_last_path;       /* absolute */
static uint8_t *g_last_dib;
static size_t g_last_dib_len;

int screenshot_parse_format(const char *s, ScreenshotFormat *out)
{
    static const char *const names[] = { "png", "bmp" };
    if (!s) return -1;
    for (int f = 0; f < 2; f++) {
        int i = 0;
        while (i < 3 && tolower((unsigned char)s[i]) == names[f][i]) i++;
        if (i == 3 && s[3] == '\0') {
            *out = (ScreenshotFormat)f;
            return 0;
        }
    }
    return -1;
}

const char *screenshot_format_name(ScreenshotFormat fmt)
{
    return fmt == SCREENSHOT_BMP ? "bmp" : "png";
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

/* BMP file image; the bytes after BMP_FILE_HEADER are a CF_DIB payload.  The
 * layout matches video_write_bmp(). */
static uint8_t *build_bmp(const uint8_t *rgb, int w, int h, size_t *len)
{
    size_t stride = ((size_t)w * 3 + 3) & ~(size_t)3;
    size_t off = BMP_FILE_HEADER + DIB_HEADER;
    size_t n = off + stride * (size_t)h;
    uint8_t *b = (uint8_t *)calloc(1, n);
    if (!b) return NULL;
    b[0] = 'B';
    b[1] = 'M';
    put_le32(b + 2, (uint32_t)n);
    put_le32(b + 10, (uint32_t)off);
    put_le32(b + 14, DIB_HEADER);
    put_le32(b + 18, (uint32_t)w);
    put_le32(b + 22, (uint32_t)h);
    b[26] = 1;      /* planes */
    b[28] = 24;     /* bits per pixel */
    for (int y = 0; y < h; y++) {
        const uint8_t *s = rgb + (size_t)(h - 1 - y) * (size_t)w * 3;
        uint8_t *d = b + off + (size_t)y * stride;
        for (int x = 0; x < w; x++, s += 3, d += 3) {
            d[0] = s[2];
            d[1] = s[1];
            d[2] = s[0];
        }
    }
    *len = n;
    return b;
}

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

static char *absolute_path(const char *path)
{
#ifdef _WIN32
    return _fullpath(NULL, path, 0);
#elif defined(__WIIU__)
    char *p = (char *)malloc(strlen(path) + 1);
    return p ? strcpy(p, path) : NULL;
#else
    return realpath(path, NULL);
#endif
}

int screenshot_save(const char *dir, ScreenshotFormat fmt, time_t when,
                    const uint8_t *rgb, int w, int h,
                    char *out_path, size_t out_path_sz,
                    char *err, size_t err_sz)
{
    if (!rgb || w <= 0 || h <= 0 ||
        w > PNG_WRITE_MAX_DIM || h > PNG_WRITE_MAX_DIM) {
        snprintf(err, err_sz, "no frame to capture");
        return -1;
    }
    size_t bmp_len = 0, png_len = 0;
    uint8_t *bmp = build_bmp(rgb, w, h, &bmp_len), *png = NULL;
    if (!bmp || (fmt == SCREENSHOT_PNG &&
                 png_encode_rgb(rgb, w, h, &png, &png_len) != 0)) {
        free(bmp);
        snprintf(err, err_sz, "out of memory");
        return -1;
    }

    char stamp[32] = "";
    struct tm *tm = localtime(&when);
    if (!tm || !strftime(stamp, sizeof stamp, "%Y%m%d_%H%M%S", tm))
        snprintf(stamp, sizeof stamp, "unknown");

    FILE *f = NULL;
    for (int n = 1; n <= MAX_SAME_SECOND && !f; n++) {
        char seq[16] = "";
        if (n > 1) snprintf(seq, sizeof seq, "_%02d", n);
        int len = snprintf(out_path, out_path_sz, "%s/screenshot_%s%s.%s",
                           dir, stamp, seq, screenshot_format_name(fmt));
        if (len < 0 || (size_t)len >= out_path_sz) {
            snprintf(err, err_sz, "screenshot path is too long");
            goto fail;
        }
        errno = 0;
        f = create_exclusive(out_path);
        if (!f && errno != EEXIST) {
            snprintf(err, err_sz, "cannot create %s: %s", out_path,
                     strerror(errno));
            goto fail;
        }
    }
    if (!f) {
        snprintf(err, err_sz, "too many screenshots named %s", out_path);
        goto fail;
    }
    const uint8_t *data = png ? png : bmp;
    size_t data_len = png ? png_len : bmp_len;
    int ok = fwrite(data, 1, data_len, f) == data_len;
    if (fclose(f) != 0) ok = 0;
    if (!ok) {
        snprintf(err, err_sz, "cannot write %s: %s", out_path, strerror(errno));
        remove(out_path);
        goto fail;
    }
    free(png);

    free(g_last_path);
    free(g_last_dib);
    g_last_path = absolute_path(out_path);
    memmove(bmp, bmp + BMP_FILE_HEADER, bmp_len - BMP_FILE_HEADER);
    g_last_dib = bmp;
    g_last_dib_len = bmp_len - BMP_FILE_HEADER;
    return 0;

fail:
    free(png);
    free(bmp);
    return -1;
}

int screenshot_copy_last(const ScreenshotProvider *p, char *err, size_t err_sz)
{
    if (!g_last_dib) {
        snprintf(err, err_sz, "no screenshot taken yet; press F12 first");
        return -1;
    }
    return p->copy_dib(p->user, g_last_dib, g_last_dib_len, err, err_sz);
}

int screenshot_reveal_last(const ScreenshotProvider *p, char *err, size_t err_sz)
{
    if (!g_last_path) {
        snprintf(err, err_sz, "no screenshot taken yet; press F12 first");
        return -1;
    }
    return p->reveal(p->user, g_last_path, err, err_sz);
}

/* ---- providers ---------------------------------------------------------- */

static int null_copy(void *user, const uint8_t *dib, size_t n,
                     char *err, size_t err_sz)
{
    (void)dib; (void)n;
    snprintf(err, err_sz, "%s", (const char *)user);
    return -1;
}

static int null_reveal(void *user, const char *path, char *err, size_t err_sz)
{
    (void)path;
    snprintf(err, err_sz, "%s", (const char *)user);
    return -1;
}

ScreenshotProvider screenshot_null_provider(const char *reason)
{
    ScreenshotProvider p = { null_copy, null_reveal, (void *)reason };
    return p;
}

#ifdef _WIN32
static int desktop_copy(void *user, const uint8_t *dib, size_t n,
                        char *err, size_t err_sz)
{
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, n);
    void *dst = mem ? GlobalLock(mem) : NULL;
    if (!dst) {
        if (mem) GlobalFree(mem);
        snprintf(err, err_sz, "out of memory");
        return -1;
    }
    memcpy(dst, dib, n);
    GlobalUnlock(mem);
    /* Another program can hold the clipboard for a moment. */
    int opened = 0;
    for (int i = 0; i < 10 && !(opened = OpenClipboard((HWND)user)); i++)
        Sleep(10);
    if (!opened) {
        GlobalFree(mem);
        snprintf(err, err_sz, "the clipboard is in use by another program");
        return -1;
    }
    int ok = EmptyClipboard() && SetClipboardData(CF_DIB, mem);
    unsigned long code = ok ? 0 : GetLastError();
    CloseClipboard();
    if (!ok) {
        GlobalFree(mem);    /* the system only owns it after success */
        snprintf(err, err_sz, "Windows refused the image (error %lu)", code);
        return -1;
    }
    return 0;
}

static int desktop_reveal(void *user, const char *path, char *err, size_t err_sz)
{
    char args[2200];
    if (snprintf(args, sizeof args, "/select,\"%s\"", path) >= (int)sizeof args) {
        snprintf(err, err_sz, "screenshot path is too long");
        return -1;
    }
    HINSTANCE rc = ShellExecuteA((HWND)user, "open", "explorer.exe", args,
                                 NULL, SW_SHOWNORMAL);
    if ((INT_PTR)rc > 32) return 0;
    snprintf(err, err_sz, "cannot open File Explorer (error %d)",
             (int)(INT_PTR)rc);
    return -1;
}
#else
static int desktop_copy(void *user, const uint8_t *dib, size_t n,
                        char *err, size_t err_sz)
{
    (void)user; (void)dib; (void)n;
    /* SDL2 only has a text clipboard.  Leave its contents alone. */
    snprintf(err, err_sz,
             "copying images is not supported on this platform; use the saved file");
    return -1;
}

static int desktop_reveal(void *user, const char *path, char *err, size_t err_sz)
{
    (void)user;
#ifdef __WIIU__
    (void)path;
    snprintf(err, err_sz, "opening a folder is not supported on this platform");
    return -1;
#else
    char dir[PATH_MAX];
    snprintf(dir, sizeof dir, "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash && slash != dir) *slash = '\0';
    /* Fork twice so the file manager is never left as our zombie.  The pipe
     * closes on a successful exec and carries one byte on failure. */
    int fds[2];
    if (pipe(fds) != 0) {
        snprintf(err, err_sz, "cannot start a file manager for %s", dir);
        return -1;
    }
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    pid_t pid = fork();
    if (pid == 0) {
        close(fds[0]);
        pid_t child = fork();
        if (child == 0) {
#ifdef __APPLE__
            execlp("open", "open", "-R", path, (char *)NULL);
#else
            execlp("xdg-open", "xdg-open", dir, (char *)NULL);
#endif
            (void)!write(fds[1], "x", 1);
            _exit(127);
        }
        _exit(child < 0 ? 1 : 0);
    }
    close(fds[1]);
    int status = 1;
    char failed;
    int ok = pid > 0 && waitpid(pid, &status, 0) == pid && status == 0 &&
             read(fds[0], &failed, 1) == 0;
    close(fds[0]);
    if (ok) return 0;
    snprintf(err, err_sz, "cannot start a file manager for %s", dir);
    return -1;
#endif
}
#endif

ScreenshotProvider screenshot_desktop_provider(void *user)
{
    ScreenshotProvider p = { desktop_copy, desktop_reveal, user };
    return p;
}
