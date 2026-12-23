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

#ifdef __cplusplus
extern "C" {
#endif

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
    int limit;                  /* automatic and custom sizes must fit (Windows) */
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

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_WINDOW_SIZE_H */
