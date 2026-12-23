/* The window system side of remembering the window; see window_place.h. */
#include "window_place.h"
#include "host_dpi.h"
#include "window_size.h"
#include "../platform/win_dpi.h"
#include "../runtime16.h"

#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#ifdef _MSC_VER
#pragma comment(lib, "user32.lib")
#endif
#endif
#ifdef SIMEARTH_USE_SDL2
#include <SDL.h>
#endif

#define PLACE_MAX_MONITORS 16
/* Window managers finish placing and resizing a window a little later. */
#define SETTLE_MS 1000u

static WindowPlaceConfig g_cfg;
static WindowState g_saved;
static int g_have_saved;
static WindowRestorePlan g_plan;
static WindowTracker g_track;
static unsigned g_settle_from;
static int g_last_full, g_last_nw, g_last_nh;
static int g_dpi = HOST_DPI_100, g_forced_dpi, g_scale = 2;

static int enabled(void)
{
    return window_state_enabled(g_cfg.remember, g_cfg.headless, g_cfg.safe_mode);
}

/* ---- backends ------------------------------------------------------------ */

#ifdef _WIN32
static int title_height(int dpi)
{
    RECT r = { 0, 0, 0, 0 };
    win_dpi_adjust(&r, WS_OVERLAPPEDWINDOW, 0, dpi);
    return -r.top;
}
#else
static int title_height(int dpi)
{
    (void)dpi;
    return HOST_TITLE_POINTS;   /* SDL knows the real one only after the window is shown */
}
#endif

#if defined(SIMEARTH_USE_SDL2) && !defined(__WIIU__)
static WinRect from_sdl(SDL_Rect r)
{
    WinRect o = { r.x, r.y, r.w, r.h };
    return o;
}

/* 0 = unknown: macOS and Wayland tell it only through the size of the window. */
static int dpi_at(const SDL_Rect *r)
{
#ifdef _WIN32
    static int real = -1;       /* the monitor of SDL's dummy driver is not */
    if (real < 0) {
        const char *driver = SDL_GetCurrentVideoDriver();
        real = driver && !strcmp(driver, "windows");
    }
    RECT at = { r->x, r->y, r->x + r->w, r->y + r->h };
    return real ? win_dpi_of_monitor(MonitorFromRect(&at, MONITOR_DEFAULTTONEAREST))
                : HOST_DPI_100;
#else
    (void)r;
    return 0;
#endif
}

static int describe(int i, WindowMonitor *m)
{
    SDL_Rect r;
    memset(m, 0, sizeof *m);
    if (i < 0 || SDL_GetDisplayBounds(i, &r) != 0) return 0;
    m->bounds = m->work = from_sdl(r);
    m->dpi = dpi_at(&r);
#ifdef _WIN32
    m->title_h = title_height(m->dpi);
#endif
    if (SDL_GetDisplayUsableBounds(i, &r) == 0 && r.w > 0 && r.h > 0)
        m->work = from_sdl(r);
    m->primary = i == 0;
    window_monitor_set_name(m->name, SDL_GetDisplayName(i));
    return 1;
}

static int list_monitors(WindowMonitor *m, int max)
{
    int n = SDL_GetNumVideoDisplays(), count = 0;
    for (int i = 0; i < n && count < max; i++)
        count += describe(i, &m[count]);
    return count;
}

static int monitor_of(void *window, WindowMonitor *m)
{
    return describe(SDL_GetWindowDisplayIndex((SDL_Window *)window), m);
}

/* Runs for every frame. */
static int dpi_of(void *window)
{
#ifdef _WIN32
    SDL_Rect r;
    int i = SDL_GetWindowDisplayIndex((SDL_Window *)window);
    return i >= 0 && SDL_GetDisplayBounds(i, &r) == 0 ? dpi_at(&r) : g_dpi;
#else
    (void)window;
    return 0;
#endif
}

static int width_of(void *window)
{
    int w = 0;
    SDL_GetWindowSize((SDL_Window *)window, &w, NULL);
    return w;
}

static int look(void *window, WindowObservation *o)
{
    SDL_Window *w = (SDL_Window *)window;
    Uint32 flags = SDL_GetWindowFlags(w);
    int display = SDL_GetWindowDisplayIndex(w);
    SDL_Rect r;
    SDL_GetWindowPosition(w, &o->client.x, &o->client.y);
    SDL_GetWindowSize(w, &o->client.w, &o->client.h);
    o->minimized = (flags & SDL_WINDOW_MINIMIZED) != 0;
    o->maximized = (flags & SDL_WINDOW_MAXIMIZED) != 0;
    if (display < 0 || SDL_GetDisplayBounds(display, &r) != 0) return 0;
    o->monitor = from_sdl(r);
    o->monitor_name = SDL_GetDisplayName(display);
    return 1;
}

static unsigned now_ms(void) { return SDL_GetTicks(); }
#elif defined(_WIN32) && !defined(SIMEARTH_USE_SDL2)
static WinRect from_win32(RECT r)
{
    WinRect o = { r.left, r.top, r.right - r.left, r.bottom - r.top };
    return o;
}

static int describe(HMONITOR h, WindowMonitor *m)
{
    MONITORINFOEXA mi;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    memset(m, 0, sizeof *m);
    if (!GetMonitorInfoA(h, (MONITORINFO *)&mi)) return 0;
    m->bounds = from_win32(mi.rcMonitor);
    m->work = from_win32(mi.rcWork);
    m->primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    m->dpi = win_dpi_of_monitor(h);
    m->title_h = title_height(m->dpi);
    window_monitor_set_name(m->name, mi.szDevice);
    return 1;
}

static int monitor_of(void *window, WindowMonitor *m)
{
    return describe(MonitorFromWindow((HWND)window, MONITOR_DEFAULTTONEAREST), m);
}

static int dpi_of(void *window)
{
    return win_dpi_of_monitor(MonitorFromWindow((HWND)window,
                                                MONITOR_DEFAULTTONEAREST));
}

static int width_of(void *window) { (void)window; return 0; }

struct MonitorList { WindowMonitor *m; int max, count; };

static BOOL CALLBACK add_monitor(HMONITOR h, HDC dc, LPRECT rc, LPARAM user)
{
    struct MonitorList *l = (struct MonitorList *)user;
    (void)dc;
    (void)rc;
    if (l->count >= l->max) return FALSE;
    l->count += describe(h, &l->m[l->count]);
    return TRUE;
}

static int list_monitors(WindowMonitor *m, int max)
{
    struct MonitorList l = { m, max, 0 };
    EnumDisplayMonitors(NULL, NULL, add_monitor, (LPARAM)&l);
    return l.count;
}

static int look(void *window, WindowObservation *o)
{
    static MONITORINFOEXA mi;           /* o points at its name */
    HWND w = (HWND)window;
    RECT r;
    POINT at = { 0, 0 };
    HMONITOR h = MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST);
    if (!GetClientRect(w, &r) || !ClientToScreen(w, &at)) return 0;
    o->client.x = at.x;
    o->client.y = at.y;
    o->client.w = r.right;
    o->client.h = r.bottom;
    o->minimized = IsIconic(w) != 0;
    o->maximized = IsZoomed(w) != 0;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    if (!GetMonitorInfoA(h, (MONITORINFO *)&mi)) return 0;
    o->monitor = from_win32(mi.rcMonitor);
    o->monitor_name = mi.szDevice;
    return 1;
}

static unsigned now_ms(void) { return (unsigned)GetTickCount(); }
#else
static int list_monitors(WindowMonitor *m, int max) { (void)m; (void)max; return 0; }
static int monitor_of(void *window, WindowMonitor *m) { (void)window; (void)m; return 0; }
static int dpi_of(void *window) { (void)window; return 0; }
static int width_of(void *window) { (void)window; return 0; }
static int look(void *window, WindowObservation *o)
{
    (void)window; (void)o;
    return 0;
}
static unsigned now_ms(void) { return 0; }
#endif

/* ---- simulated monitors (tests) ------------------------------------------ */

static WindowMonitor g_sim[4];
static int g_sim_n;

void window_place_simulate(const char *s)
{
    WinRect r;
    int dpi, used;
    g_sim_n = 0;
    while (g_sim_n < 4 && sscanf(s, "%d,%d,%d,%d,%d%n", &r.x, &r.y, &r.w, &r.h,
                                 &dpi, &used) == 5) {
        WindowMonitor *m = &g_sim[g_sim_n];
        memset(m, 0, sizeof *m);
        m->bounds = m->work = r;
        m->dpi = dpi;
        m->title_h = title_height(dpi < 0 ? -dpi : dpi);
        m->primary = g_sim_n == 0;
        snprintf(m->name, sizeof m->name, "SIM%d", ++g_sim_n);
        s += used;
        if (*s == ';') s++;
    }
}

static const WindowMonitor *sim_at(WinRect c)
{
    int x = c.x + c.w / 2, y = c.y + c.h / 2;
    for (int i = 0; i < g_sim_n; i++) {
        const WinRect *b = &g_sim[i].bounds;
        if (x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h)
            return &g_sim[i];
    }
    return &g_sim[0];
}

static int all_monitors(WindowMonitor *m, int max)
{
    if (!g_sim_n) return list_monitors(m, max);
    for (int i = 0; i < g_sim_n; i++) {
        m[i] = g_sim[i];
        if (m[i].dpi < 0) m[i].dpi = 0;
    }
    return g_sim_n;
}

static int observe(void *window, WindowObservation *o)
{
    if (!look(window, o)) return 0;
    if (g_sim_n) {
        const WindowMonitor *m = sim_at(o->client);
        o->monitor = m->bounds;
        o->monitor_name = m->name;
    }
    return 1;
}

static int window_monitor(void *window, WindowMonitor *m)
{
    WindowObservation o;
    if (!g_sim_n) return monitor_of(window, m);
    if (!look(window, &o)) return 0;
    *m = *sim_at(o.client);
    if (m->dpi < 0) m->dpi = -m->dpi;
    return 1;
}

static int window_dpi(void *window)
{
    WindowMonitor m;
    if (!g_sim_n) return dpi_of(window);
    return window_monitor(window, &m) ? m.dpi : g_dpi;
}

/* ---- shared -------------------------------------------------------------- */

void window_place_init(const WindowPlaceConfig *cfg)
{
    g_cfg = *cfg;
    window_place_set_scale(cfg->scale);
    if (!enabled()) return;             /* headless runs do not even look */
    g_have_saved = window_state_parse(cfg->saved, &g_saved);
    if (!g_have_saved && cfg->saved && *cfg->saved && trace_enabled())
        trace_log("[HOST] window_state ignored: not valid\n");
}

static void restore_input(WindowRestoreInput *in,
                          WindowMonitor monitors[PLACE_MAX_MONITORS])
{
    memset(in, 0, sizeof *in);
    in->saved = g_have_saved ? &g_saved : NULL;
    in->monitors = monitors;
    in->monitor_count = all_monitors(monitors, PLACE_MAX_MONITORS);
    for (int i = 0; g_forced_dpi && i < in->monitor_count; i++)
        monitors[i].dpi = g_forced_dpi;
    in->title_h = title_height(HOST_DPI_100);
    in->scale = g_scale;
    in->points = window_place_points();
    in->remember = g_cfg.remember;
    in->headless = g_cfg.headless;
    in->safe_mode = g_cfg.safe_mode;
    in->cli_size = g_cfg.cli_size;
    in->cli_fullscreen = g_cfg.cli_fullscreen;
    in->set_size = g_cfg.set_size;
    in->set_fullscreen = g_cfg.set_fullscreen;
}

int window_place_points(void)
{
#ifdef _WIN32
    return 0;
#else
    /* Also right on X11, where the scaling is always 96.  A simulated scaling (tests)
     * cannot change how many px SDL draws, so there it works as on Windows. */
    return !g_forced_dpi && !g_sim_n;
#endif
}

int window_place_dpi(void) { return g_dpi; }
void window_place_set_dpi(int dpi) { g_dpi = host_dpi_clean(dpi); }
int window_place_message_dpi(int dpi) { return g_forced_dpi ? g_forced_dpi : host_dpi_clean(dpi); }
void window_place_force_dpi(int dpi) { g_forced_dpi = dpi ? host_dpi_clean(dpi) : 0; }
void window_place_set_scale(int scale) { g_scale = scale == 1 ? 1 : 2; }

int window_place_monitor(void *window, WindowMonitor *m)
{
    WindowMonitor monitors[PLACE_MAX_MONITORS];
    WindowRestoreInput in;
    restore_input(&in, monitors);
    int i = window_restore_monitor(&in);
    if (i < 0) return 0;
    *m = monitors[i];
    if (window && !window_monitor(window, m)) return 0;
    if (g_forced_dpi) m->dpi = g_forced_dpi;
#ifdef _WIN32
    /* SDL's idea of the primary work area can differ, as with the dummy driver. */
    if (m->primary && !g_sim_n) {
        POINT at = { 0, 0 };
        MONITORINFO mi;
        memset(&mi, 0, sizeof mi);
        mi.cbSize = sizeof mi;
        if (GetMonitorInfoA(MonitorFromPoint(at, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            m->work.x = mi.rcWork.left;
            m->work.y = mi.rcWork.top;
            m->work.w = mi.rcWork.right - mi.rcWork.left;
            m->work.h = mi.rcWork.bottom - mi.rcWork.top;
        }
    }
#endif
    return 1;
}

int window_place_message_monitor(void *window, int dpi, int px, int py,
                                 WindowMonitor *m)
{
    WindowMonitor monitors[PLACE_MAX_MONITORS], own;
    WindowRestoreInput in;
    int known = window_place_monitor(window, &own);
    restore_input(&in, monitors);
    const WindowMonitor *at = window_dpi_monitor(monitors, in.monitor_count,
                                                 known ? &own : NULL,
                                                 window_place_message_dpi(dpi), px, py);
    if (at) *m = *at;
    return at != NULL;
}

int window_place_find_dpi(void *window, int px_w)
{
    WindowMonitor m;
    if (g_forced_dpi) return g_forced_dpi;
    if (window) return host_dpi_of(width_of(window), px_w, window_dpi(window));
    if (!window_place_monitor(NULL, &m)) return g_dpi;
    return host_dpi_of(0, px_w, m.dpi);
}

int window_place_last_size(int *w, int *h, int *dpi)
{
    if (!g_track.have_client || g_track.state.client.w <= 0) return 0;
    *w = g_track.state.client.w;
    *h = g_track.state.client.h;
    *dpi = g_track.state.dpi;
    return 1;
}

void window_place_dpi_resized(int w, int h)
{
    window_tracker_set_dpi(&g_track, w, h, g_dpi);
}

const WindowRestorePlan *window_place_plan(int default_w, int default_h)
{
    WindowMonitor monitors[PLACE_MAX_MONITORS];
    WindowRestoreInput in;
    restore_input(&in, monitors);
    in.default_w = default_w;
    in.default_h = default_h;
    window_restore_decide(&in, &g_plan);
    window_tracker_init(&g_track, &g_plan);
    g_last_full = g_plan.fullscreen;
    window_place_host_resized();
    if (g_plan.placed && trace_enabled())
        trace_log("[HOST] window restore at=%d,%d size=%dx%d max=%d full=%d "
                  "monitor=%d/%d\n",
                  g_plan.client.x, g_plan.client.y, g_plan.client.w,
                  g_plan.client.h, g_plan.maximized, g_plan.fullscreen,
                  g_plan.monitor, in.monitor_count);
    return &g_plan;
}

void window_place_host_resized(void) { g_settle_from = now_ms(); }

void window_place_sample(void *window, int fullscreen, int native_w, int native_h)
{
    WindowObservation o;
    if (!window) return;
    memset(&o, 0, sizeof o);
    if (!observe(window, &o)) return;
    o.fullscreen = fullscreen;
    o.native_w = native_w;
    o.native_h = native_h;
    o.dpi = g_dpi;
    /* Both of these resize the window without the player dragging it. */
    if (fullscreen != g_last_full || native_w != g_last_nw ||
        native_h != g_last_nh)
        window_place_host_resized();
    g_last_full = fullscreen;
    g_last_nw = native_w;
    g_last_nh = native_h;
    o.settling = now_ms() - g_settle_from < SETTLE_MS;
    window_tracker_observe(&g_track, &o);
}

void window_place_set_size(int w, int h, int by_player)
{
    window_tracker_set_size(&g_track, w, h, by_player);
    g_track.state.dpi = g_dpi;
}

void window_place_normal_size(int *w, int *h)
{
    int dpi;
    if (enabled() && window_place_last_size(w, h, &dpi))
        host_dpi_resize(w, h, g_scale, dpi, g_dpi, window_place_points());
}

void window_place_mode_size(int native_w, int native_h, int *w, int *h)
{
    if (enabled() &&
        window_tracker_mode_size(&g_track, native_w, native_h, w, h) &&
        !g_track.state.maximized)
        host_dpi_resize(w, h, g_scale, g_plan.dpi, g_dpi, window_place_points());
}

void window_place_set_remember(int on) { g_cfg.remember = on; }

void window_place_forget(void)
{
    window_tracker_forget(&g_track);
    window_place_host_resized();
}

int window_place_text(const char *set_size, int set_fullscreen,
                      char *out, size_t outsz)
{
    WindowState s;
    return enabled() &&
           window_tracker_state(&g_track, set_size, set_fullscreen, &s) &&
           window_state_format(&s, out, outsz);
}
