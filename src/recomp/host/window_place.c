/* The window system side of remembering the window; see window_place.h. */
#include "window_place.h"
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

static int enabled(void)
{
    return window_state_enabled(g_cfg.remember, g_cfg.headless, g_cfg.safe_mode);
}

/* ---- backends ------------------------------------------------------------ */

#if defined(SIMEARTH_USE_SDL2) && !defined(__WIIU__)
static WinRect from_sdl(SDL_Rect r)
{
    WinRect o = { r.x, r.y, r.w, r.h };
    return o;
}

static int list_monitors(WindowMonitor *m, int max)
{
    int n = SDL_GetNumVideoDisplays(), count = 0;
    for (int i = 0; i < n && count < max; i++) {
        SDL_Rect r;
        if (SDL_GetDisplayBounds(i, &r) != 0) continue;
        memset(&m[count], 0, sizeof m[count]);
        m[count].bounds = m[count].work = from_sdl(r);
        if (SDL_GetDisplayUsableBounds(i, &r) == 0 && r.w > 0 && r.h > 0)
            m[count].work = from_sdl(r);
        m[count].primary = i == 0;
        window_monitor_set_name(m[count].name, SDL_GetDisplayName(i));
        count++;
    }
    return count;
}

static int title_height(void)
{
#ifdef _WIN32
    RECT r = { 0, 0, 0, 0 };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    return -r.top;
#else
    return 40;      /* SDL knows the real one only after the window is shown */
#endif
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

struct MonitorList { WindowMonitor *m; int max, count; };

static BOOL CALLBACK add_monitor(HMONITOR h, HDC dc, LPRECT rc, LPARAM user)
{
    struct MonitorList *l = (struct MonitorList *)user;
    MONITORINFOEXA mi;
    (void)dc;
    (void)rc;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    if (!GetMonitorInfoA(h, (MONITORINFO *)&mi)) return TRUE;
    if (l->count >= l->max) return FALSE;
    WindowMonitor *m = &l->m[l->count++];
    memset(m, 0, sizeof *m);
    m->bounds = from_win32(mi.rcMonitor);
    m->work = from_win32(mi.rcWork);
    m->primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    window_monitor_set_name(m->name, mi.szDevice);
    return TRUE;
}

static int list_monitors(WindowMonitor *m, int max)
{
    struct MonitorList l = { m, max, 0 };
    EnumDisplayMonitors(NULL, NULL, add_monitor, (LPARAM)&l);
    return l.count;
}

static int title_height(void)
{
    RECT r = { 0, 0, 0, 0 };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    return -r.top;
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
static int title_height(void) { return 0; }
static int look(void *window, WindowObservation *o)
{
    (void)window; (void)o;
    return 0;
}
static unsigned now_ms(void) { return 0; }
#endif

/* ---- shared -------------------------------------------------------------- */

void window_place_init(const WindowPlaceConfig *cfg)
{
    g_cfg = *cfg;
    if (!enabled()) return;             /* headless runs do not even look */
    g_have_saved = window_state_parse(cfg->saved, &g_saved);
    if (!g_have_saved && cfg->saved && *cfg->saved && trace_enabled())
        trace_log("[HOST] window_state ignored: not valid\n");
}

const WindowRestorePlan *window_place_plan(int default_w, int default_h)
{
    WindowMonitor monitors[PLACE_MAX_MONITORS];
    WindowRestoreInput in;
    memset(&in, 0, sizeof in);
    in.saved = g_have_saved ? &g_saved : NULL;
    in.monitors = monitors;
    in.monitor_count = list_monitors(monitors, PLACE_MAX_MONITORS);
    in.title_h = title_height();
    in.default_w = default_w;
    in.default_h = default_h;
    in.remember = g_cfg.remember;
    in.headless = g_cfg.headless;
    in.safe_mode = g_cfg.safe_mode;
    in.cli_scale = g_cfg.cli_scale;
    in.cli_fullscreen = g_cfg.cli_fullscreen;
    in.set_scale = g_cfg.set_scale;
    in.set_fullscreen = g_cfg.set_fullscreen;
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
    if (!look(window, &o)) return;
    o.fullscreen = fullscreen;
    o.native_w = native_w;
    o.native_h = native_h;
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
}

void window_place_normal_size(int *w, int *h)
{
    if (!enabled() || !g_track.have_client) return;
    *w = g_track.state.client.w;
    *h = g_track.state.client.h;
}

void window_place_mode_size(int native_w, int native_h, int *w, int *h)
{
    if (enabled())
        (void)window_tracker_mode_size(&g_track, native_w, native_h, w, h);
}

void window_place_set_remember(int on) { g_cfg.remember = on; }

void window_place_forget(void)
{
    window_tracker_forget(&g_track);
    window_place_host_resized();
}

int window_place_text(const char *set_scale, int set_fullscreen,
                      char *out, size_t outsz)
{
    WindowState s;
    return enabled() &&
           window_tracker_state(&g_track, set_scale, set_fullscreen, &s) &&
           window_state_format(&s, out, outsz);
}
