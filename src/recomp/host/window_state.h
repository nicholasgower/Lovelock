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
#define WINDOW_SET_SIZE_MAX 24
/* Saved client sizes outside this range are treated as corrupt. */
#define WINDOW_CLIENT_MIN 64
#define WINDOW_CLIENT_MAX 16384

typedef struct WinRect { int x, y, w, h; } WinRect;

typedef struct WindowMonitor {
    WinRect bounds;
    WinRect work;               /* bounds without taskbars and docks */
    int primary;
    int dpi;                    /* 0 = not known before the window is open */
    int title_h;                /* 0 = WindowRestoreInput.title_h */
    char name[WINDOW_MONITOR_NAME_MAX];     /* window_monitor_set_name() */
} WindowMonitor;

/* What is saved: one prefs value, so it is never half updated. */
typedef struct WindowState {
    WinRect client;             /* normal rectangle, never the minimized,
                                   maximized or fullscreen one; w = h = 0 if
                                   only the position was ever chosen */
    int maximized;
    int fullscreen;
    WinRect monitor;            /* bounds of the monitor it was on */
    char monitor_name[WINDOW_MONITOR_NAME_MAX];
    int native_w, native_h;     /* guest video mode the size was used with */
    int dpi;                    /* scaling of the monitor for client.w and h;
                                   0 = unknown (saved by an older version) */
    /* The settings at that time: scale and aspect, which choose the size, and
     * fullscreen.  A setting edited since then (by hand or by a launcher) wins
     * over the remembered value. */
    char set_size[WINDOW_SET_SIZE_MAX];
    int set_fullscreen;
} WindowState;

/* Copy a monitor name, replacing anything but printable ASCII with '?'. */
void window_monitor_set_name(char out[WINDOW_MONITOR_NAME_MAX], const char *name);

/* One line of text, for example
 *   at=100,80 size=1280x700 max=0 full=0 screen=0,0,1920,1080 mode=640x350
 *   set=auto,square/0 dpi=96 name=DISPLAY1
 * (without the line break).  Returns 1, or 0 if it does not fit. */
int window_state_format(const WindowState *s, char *out, size_t outsz);
/* Returns 1, or 0 with *s cleared when any part is missing or implausible.  Only
 * dpi may be missing. */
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
    int default_w, default_h;   /* client size the settings ask for */
    int scale, points;          /* for host_dpi_resize() */
    int remember, headless, safe_mode;
    int cli_size;              /* 1 = --scale or --display-aspect given */
    int cli_fullscreen;         /* 1 --fullscreen, 0 --windowed, -1 neither */
    const char *set_size;      /* prefs or default, ignoring the CLI */
    int set_fullscreen;
} WindowRestoreInput;

typedef struct WindowRestorePlan {
    int placed;                 /* 0 = open exactly as without saved state */
    WinRect client;             /* valid if placed */
    int monitor;                /* index the window opens on, -1 if not placed */
    int sized;                  /* client has the remembered size, not the
                                   default one */
    int dpi;                    /* what client.w and h are for, 0 = unknown */
    int maximized;
    int fullscreen;             /* always valid */

    /* For the tracker: what stays remembered if the player changes nothing. */
    int one_off;                /* started with --scale, --fullscreen, ... */
    int one_off_size;
    int have_keep;              /* keep holds a remembered window */
    WindowState keep;
} WindowRestorePlan;

/* Precedence: CLI > (safe mode: defaults) > settings changed since the save >
 * remembered state > settings.  The result keeps the title bar and the whole
 * client area inside the work areas, except that a size asked for with --scale
 * and the default size are never reduced: then only the title bar is sure to be
 * visible. */
void window_restore_decide(const WindowRestoreInput *in, WindowRestorePlan *plan);
/* The monitor a new window opens on: an index, or -1 without monitors. */
int window_restore_monitor(const WindowRestoreInput *in);

/* ---- while running ------------------------------------------------------- */

/* The window right now, as the backend sees it. */
typedef struct WindowObservation {
    WinRect client;
    WinRect monitor;
    const char *monitor_name;
    int minimized, maximized, fullscreen;
    int native_w, native_h;
    int dpi;                    /* scaling of the window now */
    int settling;               /* the host itself just opened or resized the
                                   window: not a choice of the player */
} WindowObservation;

/* In a session with one-off options only what the player changes is saved, so
 * each part has a "touched" flag.  In any other session all are set. */
typedef struct WindowTracker {
    WindowState state;          /* the window now */
    WindowState keep;
    int have_client, seen;
    int one_off, one_off_size, have_keep;
    int touched_pos, touched_size, touched_max, touched_full;
    int size_by_settings;       /* see window_tracker_set_size() */
    WinRect base_client, base_monitor;      /* before the player touched it */
    int have_base;
    int base_max, base_full;    /* -1 = whatever comes next */
    int armed_max, armed_full;
    int max_w, max_h;           /* client size while maximized */
    /* X11 reports the new size before it says that the window is maximized.
     * If the last look already had that size, this takes it back. */
    int undo;
    WinRect undo_client, undo_base;
    int undo_have_base, undo_pos, undo_size;
    int mode_pending;           /* see window_tracker_mode_size() */
    int mode_client_w, mode_client_h, mode_native_w, mode_native_h;
} WindowTracker;

void window_tracker_init(WindowTracker *t, const WindowRestorePlan *plan);
/* Call regularly, and once before the window first goes fullscreen. */
void window_tracker_observe(WindowTracker *t, const WindowObservation *o);
/* The normal client size changed while the window is fullscreen: by the player
 * (a new scale or aspect setting) or by the host (a new video mode).  In a
 * session with a one-off scale or aspect, a size the player chose this way also
 * depends on that option, so only "what the settings ask for" is saved. */
void window_tracker_set_size(WindowTracker *t, int w, int h, int by_player);
/* The saved state was reset.  From here on only what the player changes is
 * saved, so that closing the window does not bring the old state back. */
void window_tracker_forget(WindowTracker *t);
/* The host resized the window (w x h now) because its scaling changed. */
void window_tracker_set_dpi(WindowTracker *t, int w, int h, int dpi);
/* State to save on a clean close.  Returns 0 to leave the saved one alone. */
int window_tracker_state(const WindowTracker *t, const char *set_size,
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
