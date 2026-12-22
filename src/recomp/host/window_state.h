/*
 * window_state.h - remember where the game window was (issue #43).
 *
 * Everything here is pure: the Win32 and SDL2 backends describe the desktop and
 * the window in these structs, and act on the plan they get back.  No window
 * system calls, so tools/host_tests/window_state_test.c covers both backends.
 *
 * Rectangles are the window's client area, without title bar and borders, in
 * physical desktop pixels.  Coordinates can be negative.
 */
#ifndef LOVELOCK_WINDOW_STATE_H
#define LOVELOCK_WINDOW_STATE_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WINDOW_MONITOR_NAME_MAX 64
/* Always enough for window_state_format(). */
#define WINDOW_STATE_TEXT_MAX 384
/* Saved client sizes outside this range are treated as corrupt. */
#define WINDOW_CLIENT_MIN 64
#define WINDOW_CLIENT_MAX 16384

typedef struct WinRect { int x, y, w, h; } WinRect;

typedef struct WindowMonitor {
    WinRect bounds;
    WinRect work;               /* bounds without taskbars and docks */
    int primary;
    char name[WINDOW_MONITOR_NAME_MAX];     /* window_monitor_set_name() */
} WindowMonitor;

/* What is saved: one prefs value, so it is never half updated. */
typedef struct WindowState {
    WinRect client;             /* normal rectangle, never the minimized,
                                   maximized or fullscreen one */
    int maximized;
    int fullscreen;
    WinRect monitor;            /* bounds of the monitor it was on */
    char monitor_name[WINDOW_MONITOR_NAME_MAX];
    int native_w, native_h;     /* guest video mode the size was used with */
    /* The scale and fullscreen settings at that time.  A setting edited since
     * then (by hand or by a launcher) wins over the remembered value. */
    char set_scale[8];
    int set_fullscreen;
} WindowState;

/* Copy a monitor name, replacing anything but printable ASCII with '?'. */
void window_monitor_set_name(char out[WINDOW_MONITOR_NAME_MAX], const char *name);

/* One line of text, for example
 *   at=100,80 size=1280x700 max=0 full=0 screen=0,0,1920,1080 mode=640x350
 *   set=auto/0 name=DISPLAY1
 * (without the line break).  Returns 1, or 0 if it does not fit. */
int window_state_format(const WindowState *s, char *out, size_t outsz);
/* Returns 1, or 0 with *s cleared when any part is missing or implausible. */
int window_state_parse(const char *text, WindowState *s);

/* May this run read and write the saved state?  Not when headless, in safe
 * mode, or with remembering turned off. */
int window_state_enabled(int remember, int headless, int safe_mode);

/* ---- at startup ---------------------------------------------------------- */

typedef struct WindowRestoreInput {
    const WindowState *saved;   /* NULL = nothing usable was saved */
    const WindowMonitor *monitors;
    int monitor_count;
    int title_h;                /* height of the title bar and top border */
    int default_w, default_h;   /* client size for the scale setting */
    int remember, headless, safe_mode;
    int cli_scale;              /* 1 = --scale was given */
    int cli_fullscreen;         /* 1 --fullscreen, 0 --windowed, -1 neither */
    const char *set_scale;      /* prefs or default, ignoring the CLI */
    int set_fullscreen;
} WindowRestoreInput;

typedef struct WindowRestorePlan {
    int placed;                 /* 0 = open exactly as without saved state */
    WinRect client;             /* valid if placed */
    int monitor;                /* index the window opens on, -1 if not placed */
    int sized;                  /* client has the remembered size, not the
                                   default one */
    int maximized;
    int fullscreen;             /* always valid */
} WindowRestorePlan;

/* Precedence: CLI > (safe mode: defaults) > settings changed since the save >
 * remembered state > settings.  The result keeps the title bar and the whole
 * client area inside the work areas, except that a size asked for with --scale
 * is never reduced. */
void window_restore_decide(const WindowRestoreInput *in, WindowRestorePlan *plan);

/* ---- while running ------------------------------------------------------- */

/* The window right now, as the backend sees it. */
typedef struct WindowObservation {
    WinRect client;
    WinRect monitor;
    const char *monitor_name;
    int minimized, maximized, fullscreen;
    int native_w, native_h;
} WindowObservation;

typedef struct WindowTracker {
    WindowState state;
    int have_client;
    int mode_pending;           /* see window_tracker_mode_size() */
    int mode_client_w, mode_client_h, mode_native_w, mode_native_h;
} WindowTracker;

/* saved may be NULL; it and the plan are only read during the call. */
void window_tracker_init(WindowTracker *t, const WindowRestorePlan *plan,
                         const WindowState *saved);
/* Call regularly, and once before the window first goes fullscreen. */
void window_tracker_observe(WindowTracker *t, const WindowObservation *o);
/* State to save on a clean close.  0 if no normal rectangle was ever seen. */
int window_tracker_state(const WindowTracker *t, const char *set_scale,
                         int set_fullscreen, WindowState *out);
/* A new guest video mode normally resizes the window to that mode's default.
 * Modes other than 640x350 are set after the window opened, which would undo
 * the restore, so the first time the remembered mode comes up this returns 1
 * and the client size to use instead. */
int window_tracker_mode_size(WindowTracker *t, int native_w, int native_h,
                             int *w, int *h);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_WINDOW_STATE_H */
