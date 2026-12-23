/*
 * screenshot.h - host screenshot files, clipboard copy and reveal-in-folder.
 *
 * Takes an already rendered guest RGB frame; it never reads guest memory or
 * video state itself.
 */
#ifndef LOVELOCK_HOST_SCREENSHOT_H
#define LOVELOCK_HOST_SCREENSHOT_H

#include <stddef.h>
#include <stdint.h>
#include <time.h>

typedef enum ScreenshotFormat {
    SCREENSHOT_PNG = 0,     /* default */
    SCREENSHOT_BMP
} ScreenshotFormat;

/* "png" / "bmp", case-insensitive.  Returns 0, or -1 for anything else. */
int screenshot_parse_format(const char *s, ScreenshotFormat *out);
const char *screenshot_format_name(ScreenshotFormat fmt);

/* Save a top-down RGB24 frame as DIR/screenshot_YYYYMMDD_HHMMSS[_NN].EXT.
 * Files are created exclusively, so an existing file is never overwritten,
 * and a partly written file is removed.  On success returns 0, stores the path
 * in out_path and remembers the frame as the "last screenshot".  On failure
 * returns -1 with a message in err. */
int screenshot_save(const char *dir, ScreenshotFormat fmt, time_t when,
                    const uint8_t *rgb, int w, int h,
                    char *out_path, size_t out_path_sz,
                    char *err, size_t err_sz);

/* Desktop services, replaceable by tests and by headless runs.  Each returns
 * 0, or -1 with a message in err. */
typedef struct ScreenshotProvider {
    /* dib: BITMAPINFOHEADER followed by bottom-up 24-bit BGR rows (CF_DIB). */
    int (*copy_dib)(void *user, const uint8_t *dib, size_t n,
                    char *err, size_t err_sz);
    int (*reveal)(void *user, const char *abs_path, char *err, size_t err_sz);
    void *user;
} ScreenshotProvider;

/* The real desktop.  user is the owner window (HWND) on Windows, or NULL. */
ScreenshotProvider screenshot_desktop_provider(void *user);
/* Refuses both operations with reason; never touches the desktop. */
ScreenshotProvider screenshot_null_provider(const char *reason);

/* Show a folder (UTF-8) in the desktop's file manager.  Returns 0, or -1 with a message
 * in err.  window is the owner HWND on Windows, or NULL. */
int desktop_open_folder(void *window, const char *dir, char *err, size_t err_sz);

/* Act on the last screenshot saved by this process. */
int screenshot_copy_last(const ScreenshotProvider *p, char *err, size_t err_sz);
int screenshot_reveal_last(const ScreenshotProvider *p, char *err, size_t err_sz);

#endif
