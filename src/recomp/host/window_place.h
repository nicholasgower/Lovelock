/*
 * window_place.h - connects the game window to window_state.h (issue #43).
 *
 * Looks up monitors and window rectangles for the backend this build uses and
 * keeps the one restore plan and tracker.  All decisions are in window_state.c.
 * In builds without a window, and when headless, nothing is restored or saved.
 */
#ifndef LOVELOCK_WINDOW_PLACE_H
#define LOVELOCK_WINDOW_PLACE_H

#include "window_state.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct WindowPlaceConfig {
    const char *saved;          /* text of the window_state prefs key */
    int remember, headless, safe_mode;
    int scale;                  /* see window_place_set_scale() */
    int cli_size;              /* scale or aspect fixed for this session */
    int cli_fullscreen;         /* same: 0 or 1, else -1 */
    const char *set_size;      /* the settings without one-off options */
    int set_fullscreen;
} WindowPlaceConfig;

/* Once, before the window exists. */
void window_place_init(const WindowPlaceConfig *cfg);

/* ---- monitor scaling (host_dpi.h) ---- */

/* Sizes here are in desktop units.  Nonzero if those are points, not px. */
int window_place_points(void);
/* The scaling in use, 96 until something else was set. */
int window_place_dpi(void);
void window_place_set_dpi(int dpi);
/* The scaling of the window now.  px_w is the width of its client area in px, or
 * 0 if unknown.  With window = NULL: of the monitor it will open on. */
int window_place_find_dpi(void *window, int px_w);
/* The scaling to use when a window message says dpi: the test value wins. */
int window_place_message_dpi(int dpi);
/* Tests: act as if every monitor had this scaling (0 = stop). */
void window_place_force_dpi(int dpi);
/* Tests: act as if these were the monitors, as "x,y,w,h,dpi" separated by ";",
 * the first one primary.  A window is on the one that has its center.  With a
 * negative dpi the scaling is only known once the window is open, as on macOS. */
void window_place_simulate(const char *monitors);
/* The monitor of the window, or the one it will open on.  Returns 0 if unknown. */
int window_place_monitor(void *window, WindowMonitor *m);
/* The same for a window message about dpi (window_dpi_monitor() in window_size.h);
 * px, py is the pointer. */
int window_place_message_monitor(void *window, int dpi, int px, int py,
                                 WindowMonitor *m);
/* 1 for a window with scale setting 1, else 2. */
void window_place_set_scale(int scale);
/* The last normal size and the scaling it is for. */
int window_place_last_size(int *w, int *h, int *dpi);
/* The host gave the window this size for the scaling in use. */
void window_place_dpi_resized(int w, int h);

/* Where to open the window.  SDL video must be initialized. */
const WindowRestorePlan *window_place_plan(int default_w, int default_h);

/* Look at the window (HWND or SDL_Window *): once before it is first maximized
 * or made fullscreen, then with every presented frame and before closing. */
void window_place_sample(void *window, int fullscreen, int native_w, int native_h);
/* Call when the host resizes the window by itself, so that the new size is not
 * taken for a choice of the player. */
void window_place_host_resized(void);
/* The window size for a new video mode or scale changed while fullscreen. */
void window_place_set_size(int w, int h, int by_player);

/* These replace the default client size *w x *h if a remembered one applies:
 * when leaving fullscreen, and after a video mode change. */
void window_place_normal_size(int *w, int *h);
void window_place_mode_size(int native_w, int native_h, int *w, int *h);

void window_place_set_remember(int on);
/* The saved state was reset; see window_tracker_forget(). */
void window_place_forget(void);
/* The text to save on a clean close.  0 if the saved one should stay. */
int window_place_text(const char *set_size, int set_fullscreen,
                      char *out, size_t outsz);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_WINDOW_PLACE_H */
