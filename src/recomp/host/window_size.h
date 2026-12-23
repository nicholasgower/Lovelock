/*
 * window_size.h - how large the game window is (issue #73).
 *
 * The one place that turns the scale and aspect settings into a window size, for
 * a new window, a changed setting, a new video mode and a monitor with another
 * scaling.  Everything here is pure.  Units are those of host_dpi.h.
 */
#ifndef LOVELOCK_WINDOW_SIZE_H
#define LOVELOCK_WINDOW_SIZE_H

#include "host_present.h"
#include "window_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Room for a title bar where nobody tells its height (SDL2 outside Windows). */
#define HOST_TITLE_POINTS 40

/* Same order as the choices of the scale setting (host_settings.c). */
enum HostScaleMode {
    HOST_SCALE_AUTO = 0,   /* default: 2x if it fits the work area, else 1x;
                              more on a monitor above 100% (host_dpi.h) */
    HOST_SCALE_1,
    HOST_SCALE_2,
    HOST_SCALE_3,
    HOST_SCALE_FIT         /* largest integer scale that fits the work area */
};

/* The settings and one monitor. */
typedef struct WindowSizing {
    enum HostScaleMode mode;
    HostPresentConfig present;
    int native_w, native_h;     /* guest video mode; 0 = 640x350 */
    int dpi, points;
    int work_w, work_h;         /* work area in px, 0 = unknown */
    int room_w, room_h;         /* the same without title bar and borders: the
                                   largest client area */
    int limit;                  /* automatic and custom sizes must fit (Windows, and
                                   Wayland and macOS above 100%) */
} WindowSizing;

/* px per game pixel for a picture of w x h. */
int window_size_scale(const WindowSizing *s, int w, int h);

/* 4:3 with automatic scale may use sizes between 1x and 2x. */
int window_size_auto_4_3(const WindowSizing *s);

/* Client size (desktop units) that the settings ask for. */
void window_size_default(const WindowSizing *s, int *cw, int *ch);

/* Client size after a change of monitor or scaling, from now to next.  last is
 * the size of the normal window, made for last_dpi; w = 0 if there is none.  A
 * window as large as the settings ask for stays that way; any other keeps showing
 * the same part of the game. */
void window_size_rescaled(const WindowSizing *now, const WindowSizing *next,
                          int last_w, int last_h, int last_dpi, int *cw, int *ch);

/* ---- Win32: another scaling ----------------------------------------------
 * Windows sends WM_DPICHANGED with a rectangle for the window.  During a drag it
 * asks for the size first (WM_GETDPISCALEDSIZE); at other times, such as a new
 * scaling in the system settings or Win+Shift+Arrow, it only stretches the whole
 * window, borders included, which is not a size that Lovelock wants. */

/* The last answer to WM_GETDPISCALEDSIZE; dpi 0 = none. */
typedef struct WindowDpiAsked {
    int dpi;
    int w, h;                   /* whole window */
    int client_w, client_h;
} WindowDpiAsked;

typedef struct WindowDpiChange {
    int dpi;                    /* these two are from the message */
    WinRect suggested;
    int client_w, client_h;     /* window_size_rescaled() */
    int frame_w, frame_h;       /* title bar and borders at that scaling */
    int fullscreen, maximized, minimized;
    const WindowMonitor *monitor;       /* NULL = unknown */
} WindowDpiChange;

typedef struct WindowDpiResult {
    int move;                   /* 0 = leave the window alone */
    WinRect rect;               /* whole window */
    int save_w, save_h;         /* new size of the normal window, 0 = as it was */
} WindowDpiResult;

/* The monitor that a message about dpi is for.  Usually the window's own, but in a
 * drag that can still be the old one: then the one under the pointer (px, py), or
 * else any with that scaling.  Without a match it is current, which may be NULL. */
const WindowMonitor *window_dpi_monitor(const WindowMonitor *m, int count,
                                        const WindowMonitor *current, int dpi,
                                        int px, int py);

/* What to do on WM_DPICHANGED.  Clears *asked: it is good for one message. */
void window_dpi_changed(const WindowDpiChange *c, WindowDpiAsked *asked,
                        WindowDpiResult *out);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_WINDOW_SIZE_H */
