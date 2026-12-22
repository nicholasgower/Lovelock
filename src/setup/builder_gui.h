/*
 * builder_gui.h - minimal platform interface for Lovelock's graphical builder.
 *
 * builder_gui.c owns the 640x400 framebuffer, widgets, state machine and
 * scripted test harness.  builder_gui_win32.c (Win32 GDI) and
 * builder_gui_sdl.c (SDL2) implement just this window/input/thread layer.
 */
#ifndef LOVELOCK_BUILDER_GUI_H
#define LOVELOCK_BUILDER_GUI_H

#include <stddef.h>
#include <stdint.h>

#define GUI_W 640
#define GUI_H 400

enum PlatEventType {
    PLAT_EV_NONE = 0,
    PLAT_EV_REDRAW,
    PLAT_EV_QUIT,
    PLAT_EV_MOUSE_MOVE,
    PLAT_EV_MOUSE_DOWN,
    PLAT_EV_MOUSE_UP,
    PLAT_EV_WHEEL,
    PLAT_EV_KEY,
    PLAT_EV_TEXT,
    PLAT_EV_DROP       /* a folder or file was dropped on the window */
};

enum PlatKey {
    PLAT_KEY_NONE = 0,
    PLAT_KEY_LEFT,
    PLAT_KEY_RIGHT,
    PLAT_KEY_UP,
    PLAT_KEY_DOWN,
    PLAT_KEY_HOME,
    PLAT_KEY_END,
    PLAT_KEY_BACKSPACE,
    PLAT_KEY_DELETE,
    PLAT_KEY_ENTER,
    PLAT_KEY_ESCAPE,
    PLAT_KEY_TAB,
    PLAT_KEY_PAGEUP,
    PLAT_KEY_PAGEDOWN
};

typedef struct PlatEvent {
    int type;
    int x, y;          /* logical 640x400 coordinates for mouse events */
    int button;        /* 1 = left */
    int wheel;         /* +1 up / -1 down */
    int key;
    int shift, ctrl;
    unsigned char text[8]; /* PLAT_EV_TEXT raw bytes (ACP on Windows, UTF-8 on SDL) */
    int text_len;
    char *path;        /* PLAT_EV_DROP: malloc'd, freed by the receiver */
} PlatEvent;

typedef void *PlatThread;
typedef void *PlatMutex;

/* Implemented by builder_gui_win32.c / builder_gui_sdl.c. */
int plat_init(const char *title, int hidden);
void plat_shutdown(void);
void plat_present(const uint32_t *fb, int w, int h);
int plat_poll_event(PlatEvent *ev, int timeout_ms);
void plat_set_visible(int visible);
int plat_pick_folder(const char *title, const char *initial,
                     char *out, size_t outsz);
uint64_t plat_ticks_ms(void);
void plat_sleep_ms(int ms);

PlatMutex plat_mutex_create(void);
void plat_mutex_destroy(PlatMutex m);
void plat_mutex_lock(PlatMutex m);
void plat_mutex_unlock(PlatMutex m);

PlatThread plat_thread_start(void (*fn)(void *), void *arg);
void plat_thread_wait(PlatThread t);

/* Shared integer-scaled letterbox viewport (crisp pixels on every backend). */
static inline void gui_calc_viewport(int ww, int wh, int *ox, int *oy, int *scale)
{
    int s = ww / GUI_W;
    int sy = wh / GUI_H;
    if (sy < s) s = sy;
    if (s < 1) s = 1;
    *scale = s;
    *ox = (ww - GUI_W * s) / 2;
    *oy = (wh - GUI_H * s) / 2;
    if (*ox < 0) *ox = 0;
    if (*oy < 0) *oy = 0;
}

static inline int gui_map_point(int wx, int wy, int ww, int wh, int *lx, int *ly)
{
    int ox, oy, scale;
    gui_calc_viewport(ww, wh, &ox, &oy, &scale);
    int x = (wx - ox) / scale;
    int y = (wy - oy) / scale;
    if (wx < ox || wy < oy || x < 0 || y < 0 || x >= GUI_W || y >= GUI_H)
        return 0;
    *lx = x;
    *ly = y;
    return 1;
}

#endif /* LOVELOCK_BUILDER_GUI_H */
