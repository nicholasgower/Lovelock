/* preboot.c - see preboot.h. */
#if !defined(_WIN32) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700       /* unsetenv */
#endif
#include "preboot.h"
#include "host_dpi.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(SIMEARTH_USE_SDL2) && !defined(__WIIU__)
#define PREBOOT_SDL 1
#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include <SDL.h>
#include "../platform/sdl_video_start.h"
#ifdef _WIN32
#include <SDL_syswm.h>
#endif
#include "app_icon.h"
#elif defined(_WIN32)
#define PREBOOT_WIN32 1
#endif
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include "resource.h"
#include "win_drop.h"
#include "../platform/win_dpi.h"
#include "../platform/win_icon.h"
#endif

#define VIEW_W 640              /* logical px */
#define VIEW_H 350
#define TICK_MS 50
#define DROP_MAX 4096           /* bytes of a dropped path */

#if defined(PREBOOT_SDL) || defined(PREBOOT_WIN32)
/* Size of the window: px per logical px that leave some room around it. */
static int window_scale(int work_w, int work_h, int dpi)
{
    int k = host_dpi_scale(2, dpi);
    while (k > 1 && (work_w < VIEW_W * k + 40 || work_h < VIEW_H * k + 80)) k--;
    return k;
}
#endif
#ifdef _WIN32
static HMONITOR primary_monitor(void)
{
    POINT at = { 0, 0 };
    return MonitorFromPoint(at, MONITOR_DEFAULTTOPRIMARY);
}
#endif

int preboot_scripted(void)
{
    const char *s = getenv("SIMEARTH_PREBOOT_SCRIPT");
    return s && *s;
}

/* A run with a time limit or scripted input has nobody to close a window. */
static int automated(void)
{
    static const char *const names[] = {
        "SIMEARTH_UI_SCRIPT", "SIMEARTH_KEYS", "SIMEARTH_KEY_SCRIPT",
        "SIMEARTH_MOUSE", "SIMEARTH_MOUSE_SCRIPT", "SIMEARTH_WHEEL_SCRIPT",
        "SIMEARTH_VIRTUAL_SCRIPT", "SIMEARTH_FILE_DIALOG_SCRIPT",
    };
    const char *s = getenv("SIMEARTH_WATCHDOG");
    if (s && atoi(s) > 0) return 1;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        if ((s = getenv(names[i])) != NULL && *s) return 1;
    return 0;
}

static void (*g_tick)(void *user);
static void *g_tick_user;

void preboot_set_tick(void (*tick)(void *user), void *user)
{
    g_tick = tick;
    g_tick_user = user;
}

static void (*g_watch)(HostPages *pages);
static HostPages *g_watched;

void preboot_set_watch(void (*watch)(HostPages *pages)) { g_watch = watch; }

static void tick(void)
{
    if (g_tick) g_tick(g_tick_user);
    if (g_watch && g_watched) g_watch(g_watched);
}

static void (*g_drop)(void *user, const char *path);
static void *g_drop_user;

void preboot_set_drop(void (*drop)(void *user, const char *path), void *user)
{
    g_drop = drop;
    g_drop_user = user;
}

static void dropped(const char *path)
{
    if (g_drop && path && *path) g_drop(g_drop_user, path);
}

int preboot_available(void)
{
    if (preboot_scripted()) return 1;
    if (automated()) return 0;
#if defined(PREBOOT_SDL) || defined(PREBOOT_WIN32)
#ifdef PREBOOT_SDL
    if (sdl_driver_is_blind(getenv("SDL_VIDEODRIVER")))
        return 0;       /* nobody could close the window */
#endif
    return getenv("SIMEARTH_HEADLESS") == NULL;
#else
    return 0;
#endif
}

/* The window is gone, so every page is. */
static PrebootResult close_all(HostPages *p)
{
    while (p->stack_n > 0)
        host_pages_close(p, p->page[p->stack[p->stack_n - 1]].def->id);
    return PREBOOT_WINDOW_CLOSED;
}

/* Pages are drawn over nothing, so give them an opaque background. */
static void flatten(HwSurface *s)
{
    for (size_t i = 0, n = (size_t)s->w * (size_t)s->h; i < n; i++) {
        uint32_t c = s->px[i], a = c >> 24;
        uint32_t r = ((c >> 16) & 0xFF) * a / 255, g = ((c >> 8) & 0xFF) * a / 255;
        uint32_t b = (c & 0xFF) * a / 255;
        s->px[i] = 0xFF000000u | r << 16 | g << 8 | b;
    }
}

/* ---- scripted runs ------------------------------------------------------- */

static HostUiKey script_key(const char *name, unsigned *mods)
{
    static const struct { const char *name; HostUiKey key; } keys[] = {
        { "UP", HOST_UI_KEY_UP }, { "DOWN", HOST_UI_KEY_DOWN },
        { "LEFT", HOST_UI_KEY_LEFT }, { "RIGHT", HOST_UI_KEY_RIGHT },
        { "ENTER", HOST_UI_KEY_ENTER }, { "ESC", HOST_UI_KEY_ESCAPE },
        { "TAB", HOST_UI_KEY_TAB }, { "BACKTAB", HOST_UI_KEY_BACKTAB },
        { "SPACE", HOST_UI_KEY_SPACE }, { "HOME", HOST_UI_KEY_HOME },
        { "END", HOST_UI_KEY_END }, { "PGUP", HOST_UI_KEY_PAGE_UP },
        { "PGDN", HOST_UI_KEY_PAGE_DOWN }, { "F9", HOST_UI_KEY_F9 },
        { "COPY", HOST_UI_KEY_C },
    };
    *mods = !strcmp(name, "COPY") ? HOST_UI_MOD_CTRL : 0;
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
        if (!strcmp(name, keys[i].name)) return keys[i].key;
    return HOST_UI_KEY_NONE;
}

static void script_snap(HostPages *p, HwSurface *s, const char *name)
{
    char path[128];
    if (!host_pages_render(p, s)) return;
    flatten(s);
    snprintf(path, sizeof path, "work/ui_%.60s.ppm", name);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", s->w, s->h);
    for (size_t i = 0, n = (size_t)s->w * (size_t)s->h; i < n; i++) {
        unsigned char rgb[3] = { (unsigned char)(s->px[i] >> 16),
                                 (unsigned char)(s->px[i] >> 8),
                                 (unsigned char)s->px[i] };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

PrebootResult preboot_run_script(HostPages *p, const char **at, int w, int h)
{
    const char *script = *at;
    HwSurface s = { 0 };
    host_pages_set_client(p, w, h);
    while (host_pages_visible(p) && *script) {
        char step[DROP_MAX + 8];
        size_t n = strcspn(script, ";");
        snprintf(step, sizeof step, "%.*s",
                 (int)(n < sizeof step ? n : sizeof step - 1), script);
        script += n + (script[n] == ';');
        int x = 0, y = 0, k = 0;
        unsigned mods;
        if (!strncmp(step, "key:", 4)) {
            HostUiKey key = script_key(step + 4, &mods);
            host_pages_key(p, key, mods);
        } else if (!strncmp(step, "str:", 4)) {
            const char *t = step + 4;
            for (uint32_t cp; (cp = hw_utf8_next(&t)) != 0;) host_pages_char(p, cp);
        } else if (sscanf(step, "move:%d:%d", &x, &y) == 2) {
            host_pages_mouse(p, HW_MOUSE_MOVE, x, y, 0, 0);
        } else if (sscanf(step, "click:%d:%d", &x, &y) == 2) {
            host_pages_mouse(p, HW_MOUSE_DOWN, x, y, 0, 0);
            host_pages_mouse(p, HW_MOUSE_UP, x, y, 0, 0);
        } else if (sscanf(step, "wheel:%d:%d:%d", &x, &y, &k) == 3) {
            host_pages_mouse(p, HW_MOUSE_WHEEL, x, y, 0, k);
        } else if (!strncmp(step, "snap:", 5)) {
            script_snap(p, &s, step + 5);
        } else if (!strcmp(step, "tick")) {
            tick();
        } else if (!strncmp(step, "drop:", 5)) {
            dropped(step + 5);
        } else if (!strcmp(step, "close")) {
            break;
        }
    }
    *at = script;
    hw_surface_free(&s);
    return host_pages_visible(p) ? close_all(p) : PREBOOT_DONE;
}

/* ---- SDL2 window --------------------------------------------------------- */

#if defined(PREBOOT_SDL)
static SDL_Window *g_win;

/* Start SDL video; the caller stops it.  0, with nothing started, without a
 * display or with a driver that shows nothing. */
static int video_start(void)
{
    if (sdl_video_start() != 0) return 0;
    /* SDL_VIDEODRIVER can be a list, such as "x11,dummy". */
    if (!sdl_driver_is_blind(SDL_GetCurrentVideoDriver())) return 1;
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return 0;
}

void *preboot_window_handle(void)
{
#ifdef _WIN32
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (g_win && SDL_GetWindowWMInfo(g_win, &info) &&
        info.subsystem == SDL_SYSWM_WINDOWS)
        return (void *)info.info.win.window;
#endif
    return NULL;
}

static HostUiKey sdl_key(const SDL_Keysym *k, unsigned *mods)
{
    *mods = ((k->mod & KMOD_SHIFT) ? HOST_UI_MOD_SHIFT : 0) |
            ((k->mod & KMOD_CTRL) ? HOST_UI_MOD_CTRL : 0) |
            ((k->mod & (KMOD_ALT | KMOD_MODE)) ? HOST_UI_MOD_ALT : 0);
    switch (k->sym) {
    case SDLK_UP: return HOST_UI_KEY_UP;
    case SDLK_DOWN: return HOST_UI_KEY_DOWN;
    case SDLK_LEFT: return HOST_UI_KEY_LEFT;
    case SDLK_RIGHT: return HOST_UI_KEY_RIGHT;
    case SDLK_RETURN: case SDLK_KP_ENTER: return HOST_UI_KEY_ENTER;
    case SDLK_ESCAPE: return HOST_UI_KEY_ESCAPE;
    case SDLK_BACKSPACE: return HOST_UI_KEY_BACKSPACE;
    case SDLK_DELETE: return HOST_UI_KEY_DELETE;
    case SDLK_INSERT: return HOST_UI_KEY_INSERT;
    case SDLK_TAB:
        return (*mods & HOST_UI_MOD_SHIFT) ? HOST_UI_KEY_BACKTAB : HOST_UI_KEY_TAB;
    case SDLK_SPACE: return HOST_UI_KEY_SPACE;
    case SDLK_HOME: return HOST_UI_KEY_HOME;
    case SDLK_END: return HOST_UI_KEY_END;
    case SDLK_PAGEUP: return HOST_UI_KEY_PAGE_UP;
    case SDLK_PAGEDOWN: return HOST_UI_KEY_PAGE_DOWN;
    case SDLK_F9: return HOST_UI_KEY_F9;
    case SDLK_a: return (*mods & HOST_UI_MOD_CTRL) ? HOST_UI_KEY_A : HOST_UI_KEY_NONE;
    case SDLK_c: return (*mods & HOST_UI_MOD_CTRL) ? HOST_UI_KEY_C : HOST_UI_KEY_NONE;
    case SDLK_v: return (*mods & HOST_UI_MOD_CTRL) ? HOST_UI_KEY_V : HOST_UI_KEY_NONE;
    case SDLK_x: return (*mods & HOST_UI_MOD_CTRL) ? HOST_UI_KEY_X : HOST_UI_KEY_NONE;
    default: return HOST_UI_KEY_NONE;
    }
}

static void sdl_mouse(HostPages *p, SDL_Renderer *ren, HwMouseType type, int x,
                      int y, int button, int wheel)
{
    int ww = 0, wh = 0, rw = 0, rh = 0;
    SDL_GetWindowSize(g_win, &ww, &wh);
    SDL_GetRendererOutputSize(ren, &rw, &rh);
    if (ww > 0 && wh > 0)
        host_pages_mouse(p, type, x * rw / ww, y * rh / wh, button, wheel);
}

static int g_drop_seen;         /* later files of the same drop are ignored */

/* Returns 1 when the event closes the window. */
static int sdl_event(HostPages *p, SDL_Renderer *ren, const SDL_Event *ev)
{
    switch (ev->type) {
    case SDL_DROPBEGIN: g_drop_seen = 0; break;
    case SDL_DROPFILE:
        if (!g_drop_seen++) dropped(ev->drop.file);
        SDL_free(ev->drop.file);
        break;
    case SDL_DROPTEXT: SDL_free(ev->drop.file); break;
    case SDL_QUIT: return 1;
    case SDL_WINDOWEVENT:
        if (ev->window.event == SDL_WINDOWEVENT_CLOSE &&
            ev->window.windowID == SDL_GetWindowID(g_win)) return 1;
        host_pages_invalidate(p);
        break;
    case SDL_KEYDOWN: {
        unsigned mods;
        HostUiKey key = sdl_key(&ev->key.keysym, &mods);
        if (!ev->key.repeat || host_pages_key_repeats(key))
            host_pages_key(p, key, mods);
        break;
    }
    case SDL_TEXTINPUT: {
        const char *t = ev->text.text;
        for (uint32_t cp; (cp = hw_utf8_next(&t)) != 0;) host_pages_char(p, cp);
        break;
    }
    case SDL_MOUSEMOTION:
        sdl_mouse(p, ren, HW_MOUSE_MOVE, ev->motion.x, ev->motion.y, 0, 0);
        break;
    case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP:
        if (ev->button.button == SDL_BUTTON_LEFT ||
            ev->button.button == SDL_BUTTON_RIGHT)
            sdl_mouse(p, ren, ev->type == SDL_MOUSEBUTTONDOWN ? HW_MOUSE_DOWN
                                                              : HW_MOUSE_UP,
                      ev->button.x, ev->button.y,
                      ev->button.button == SDL_BUTTON_RIGHT, 0);
        break;
    case SDL_MOUSEWHEEL: {
        int x = 0, y = 0;
        SDL_GetMouseState(&x, &y);
        sdl_mouse(p, ren, HW_MOUSE_WHEEL, x, y, 0,
                  ev->wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -ev->wheel.y
                                                                : ev->wheel.y);
        break;
    }
    default: break;
    }
    return 0;
}

static PrebootResult run_window(HostPages *p, const char *title)
{
#ifdef _WIN32
    win_dpi_aware();
#endif
    if (!video_start()) return PREBOOT_UNAVAILABLE;
    SDL_Rect area = { 0, 0, VIEW_W, VIEW_H };
    (void)SDL_GetDisplayUsableBounds(0, &area);
    int dpi = HOST_DPI_100;
#ifdef _WIN32
    dpi = win_dpi_of_monitor(primary_monitor());
#endif
    int k = window_scale(area.w, area.h, dpi);
    SDL_Renderer *ren = NULL;
    SDL_Texture *tex = NULL;
    HwSurface s = { 0 };
    int tw = 0, th = 0, closed = 0, drawn = 0, failed = 0;
    Uint32 ticked = SDL_GetTicks();
    SDL_Cursor *arrow = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW);
    g_win = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                             VIEW_W * k, VIEW_H * k,
                             SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    /* The software renderer also works where the game's renderer failed. */
    if (g_win) ren = SDL_CreateRenderer(g_win, -1, SDL_RENDERER_SOFTWARE);
    if (g_win && !ren) ren = SDL_CreateRenderer(g_win, -1, 0);
    if (ren) {
        SDL_Surface *icon = SDL_CreateRGBSurfaceWithFormatFrom(
            (void *)g_app_icon_argb, APP_ICON_SIZE, APP_ICON_SIZE, 32,
            APP_ICON_SIZE * 4, SDL_PIXELFORMAT_ARGB8888);
        if (icon) SDL_SetWindowIcon(g_win, icon);
        SDL_FreeSurface(icon);
#ifdef _WIN32
        HWND win = (HWND)preboot_window_handle();
        if (win) win_set_icon(win);
#endif
        /* The game leaves a blank pointer behind. */
        if (arrow) SDL_SetCursor(arrow);
        SDL_ShowCursor(SDL_ENABLE);
        SDL_StartTextInput();
        SDL_EventState(SDL_DROPFILE, g_drop ? SDL_ENABLE : SDL_DISABLE);
        host_clipboard_use(host_clipboard_platform(NULL));
        SDL_RaiseWindow(g_win);
    } else {
        failed = 1;
    }
    while (!failed && !closed && host_pages_visible(p)) {
        SDL_Event ev;
        int w = 0, h = 0;
        SDL_GetRendererOutputSize(ren, &w, &h);
        if (w > 0 && h > 0) {
            host_pages_set_client(p, w, h);
            if (!tex || tw != w || th != h) {
                if (tex) SDL_DestroyTexture(tex);
                tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888,
                                        SDL_TEXTUREACCESS_STREAMING, w, h);
                tw = w;
                th = h;
                host_pages_invalidate(p);
                if (!tex && !drawn) { failed = 1; break; }
            }
            if (tex && p->dirty && host_pages_render(p, &s)) {
                flatten(&s);
                SDL_UpdateTexture(tex, NULL, s.px, w * 4);
                SDL_RenderClear(ren);
                SDL_RenderCopy(ren, tex, NULL, NULL);
                SDL_RenderPresent(ren);
                drawn = 1;
            }
        }
        for (int have = SDL_WaitEventTimeout(&ev, 50);
             have && !closed && host_pages_visible(p); have = SDL_PollEvent(&ev)) {
            if (ev.type == SDL_RENDER_DEVICE_RESET ||
                ev.type == SDL_RENDER_TARGETS_RESET) {
                if (tex) SDL_DestroyTexture(tex);
                tex = NULL;
            }
            closed = sdl_event(p, ren, &ev);
        }
        if (!closed && SDL_GetTicks() - ticked >= TICK_MS) {
            ticked = SDL_GetTicks();
            tick();
        }
    }
    PrebootResult r = failed ? PREBOOT_UNAVAILABLE :
                      host_pages_visible(p) ? close_all(p) : PREBOOT_DONE;
    hw_surface_free(&s);
    if (tex) SDL_DestroyTexture(tex);
    if (ren) SDL_DestroyRenderer(ren);
    if (g_win) SDL_DestroyWindow(g_win);
    if (arrow) SDL_FreeCursor(arrow);
    g_win = NULL;
    /* The game window must not see a quit meant for this one. */
    SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
    SDL_EventState(SDL_DROPFILE, SDL_ENABLE);           /* as SDL starts */
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return r;
}

/* ---- Win32 window -------------------------------------------------------- */

#elif defined(PREBOOT_WIN32)
static HWND g_win;
static HostPages *g_pages;
static HwSurface g_surface;
static int g_closed;

void *preboot_window_handle(void) { return (void *)g_win; }

static unsigned win_mods(void)
{
    return ((GetKeyState(VK_SHIFT) & 0x8000) ? HOST_UI_MOD_SHIFT : 0) |
           ((GetKeyState(VK_CONTROL) & 0x8000) ? HOST_UI_MOD_CTRL : 0) |
           ((GetKeyState(VK_MENU) & 0x8000) ? HOST_UI_MOD_ALT : 0);
}

static HostUiKey win_key(WPARAM wp, unsigned mods)
{
    switch (wp) {
    case VK_UP: return HOST_UI_KEY_UP;
    case VK_DOWN: return HOST_UI_KEY_DOWN;
    case VK_LEFT: return HOST_UI_KEY_LEFT;
    case VK_RIGHT: return HOST_UI_KEY_RIGHT;
    case VK_RETURN: return HOST_UI_KEY_ENTER;
    case VK_ESCAPE: return HOST_UI_KEY_ESCAPE;
    case VK_BACK: return HOST_UI_KEY_BACKSPACE;
    case VK_DELETE: return HOST_UI_KEY_DELETE;
    case VK_INSERT: return HOST_UI_KEY_INSERT;
    case VK_TAB:
        return (mods & HOST_UI_MOD_SHIFT) ? HOST_UI_KEY_BACKTAB : HOST_UI_KEY_TAB;
    case VK_SPACE: return HOST_UI_KEY_SPACE;
    case VK_HOME: return HOST_UI_KEY_HOME;
    case VK_END: return HOST_UI_KEY_END;
    case VK_PRIOR: return HOST_UI_KEY_PAGE_UP;
    case VK_NEXT: return HOST_UI_KEY_PAGE_DOWN;
    case VK_F9: return HOST_UI_KEY_F9;
    case 'A': return (mods & HOST_UI_MOD_CTRL) ? HOST_UI_KEY_A : HOST_UI_KEY_NONE;
    case 'C': return (mods & HOST_UI_MOD_CTRL) ? HOST_UI_KEY_C : HOST_UI_KEY_NONE;
    case 'V': return (mods & HOST_UI_MOD_CTRL) ? HOST_UI_KEY_V : HOST_UI_KEY_NONE;
    case 'X': return (mods & HOST_UI_MOD_CTRL) ? HOST_UI_KEY_X : HOST_UI_KEY_NONE;
    default: return HOST_UI_KEY_NONE;
    }
}

static void win_paint(HWND hwnd)
{
    PAINTSTRUCT ps;
    RECT rc;
    HDC dc = BeginPaint(hwnd, &ps);
    GetClientRect(hwnd, &rc);
    if (dc && rc.right > 0 && rc.bottom > 0) {
        host_pages_set_client(g_pages, rc.right, rc.bottom);
        if (host_pages_render(g_pages, &g_surface)) {
            BITMAPINFO bi;
            memset(&bi, 0, sizeof bi);
            bi.bmiHeader.biSize = sizeof bi.bmiHeader;
            bi.bmiHeader.biWidth = g_surface.w;
            bi.bmiHeader.biHeight = -g_surface.h;
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;
            flatten(&g_surface);
            SetDIBitsToDevice(dc, 0, 0, (DWORD)g_surface.w, (DWORD)g_surface.h, 0, 0,
                              0, (UINT)g_surface.h, g_surface.px, &bi, DIB_RGB_COLORS);
        }
    }
    EndPaint(hwnd, &ps);
}

static void win_drop(HDROP drop)
{
    static char path[DROP_MAX];
    if (win_drop_take(drop, path, sizeof path)) dropped(path);
}

static LRESULT CALLBACK win_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (!g_pages) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_KEYDOWN: {
        unsigned mods = win_mods();
        HostUiKey key = win_key(wp, mods);
        if (!(lp & (1 << 30)) || host_pages_key_repeats(key))
            host_pages_key(g_pages, key, mods);
        return 0;
    }
    case WM_CHAR: {
        static uint32_t high;
        uint32_t cp = (uint32_t)wp;
        if (cp >= 0xD800 && cp < 0xDC00) { high = cp; return 0; }
        if (cp >= 0xDC00 && cp < 0xE000)
            cp = high ? 0x10000u + ((high - 0xD800u) << 10) + (cp - 0xDC00u) : 0;
        high = 0;
        if (cp >= 0x20) host_pages_char(g_pages, cp);
        return 0;
    }
    case WM_MOUSEMOVE:
        host_pages_mouse(g_pages, HW_MOUSE_MOVE, (short)LOWORD(lp),
                         (short)HIWORD(lp), 0, 0);
        return 0;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN:
        SetCapture(hwnd);
        host_pages_mouse(g_pages, HW_MOUSE_DOWN, (short)LOWORD(lp),
                         (short)HIWORD(lp), msg == WM_RBUTTONDOWN, 0);
        return 0;
    case WM_LBUTTONUP: case WM_RBUTTONUP:
        ReleaseCapture();
        host_pages_mouse(g_pages, HW_MOUSE_UP, (short)LOWORD(lp),
                         (short)HIWORD(lp), msg == WM_RBUTTONUP, 0);
        return 0;
    case WM_MOUSEWHEEL: {
        static int turned;
        POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
        ScreenToClient(hwnd, &pt);
        turned += GET_WHEEL_DELTA_WPARAM(wp);
        int n = turned / WHEEL_DELTA;
        turned -= n * WHEEL_DELTA;
        if (n) host_pages_mouse(g_pages, HW_MOUSE_WHEEL, pt.x, pt.y, 0, n);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: InvalidateRect(hwnd, NULL, FALSE); return 0;
    case WM_DPICHANGED: {   /* the page picks its own scale from the size */
        const RECT *r = (const RECT *)lp;
        SetWindowPos(hwnd, NULL, r->left, r->top, r->right - r->left,
                     r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_PAINT: win_paint(hwnd); return 0;
    case WM_TIMER: tick(); return 0;
    case WM_DROPFILES: win_drop((HDROP)wp); return 0;
    case WM_CLOSE: g_closed = 1; return 0;
    default: return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

static PrebootResult run_window(HostPages *p, const char *title)
{
    HINSTANCE inst = GetModuleHandleW(NULL);
    WCHAR wide[128];
    WNDCLASSW wc;
    RECT area = { 0, 0, VIEW_W, VIEW_H };
    MONITORINFO mi;
    win_dpi_aware();
    int dpi = win_dpi_of_monitor(primary_monitor());
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = win_proc;
    wc.hInstance = inst;
    wc.lpszClassName = L"LovelockPageWindow";
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APPICON));
    RegisterClassW(&wc);        /* fails harmlessly the second time */
    if (!MultiByteToWideChar(CP_UTF8, 0, title, -1, wide, 128)) wide[0] = 0;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    if (GetMonitorInfoW(primary_monitor(), &mi)) area = mi.rcWork;
    int aw = area.right - area.left, ah = area.bottom - area.top;
    int k = window_scale(aw, ah, dpi);
    RECT r = { 0, 0, VIEW_W * k, VIEW_H * k };
    win_dpi_adjust(&r, WS_OVERLAPPEDWINDOW, 0, dpi);
    int w = r.right - r.left, h = r.bottom - r.top;
    g_pages = p;
    g_closed = 0;
    g_win = CreateWindowW(L"LovelockPageWindow", wide, WS_OVERLAPPEDWINDOW,
                          area.left + (aw - w) / 2, area.top + (ah - h) / 2, w, h,
                          NULL, NULL, inst, NULL);
    if (!g_win) {
        g_pages = NULL;
        return PREBOOT_UNAVAILABLE;
    }
    host_clipboard_use(host_clipboard_platform(g_win));
    SetTimer(g_win, 1, TICK_MS, NULL);
    DragAcceptFiles(g_win, g_drop != NULL);
    ShowWindow(g_win, SW_SHOW);
    SetForegroundWindow(g_win);
    while (host_pages_visible(p) && !g_closed) {
        MSG msg;
        if (p->dirty) InvalidateRect(g_win, NULL, FALSE);
        if (GetMessageW(&msg, NULL, 0, 0) <= 0) break;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    PrebootResult res = host_pages_visible(p) ? close_all(p) : PREBOOT_DONE;
    g_pages = NULL;
    DestroyWindow(g_win);
    g_win = NULL;
    hw_surface_free(&g_surface);
    return res;
}

#else
void *preboot_window_handle(void) { return NULL; }
static PrebootResult run_window(HostPages *p, const char *title)
{
    (void)p; (void)title;
    return PREBOOT_UNAVAILABLE;
}
#endif

/* ---- entry points -------------------------------------------------------- */

PrebootResult preboot_run(HostPages *pages, const char *title)
{
    g_watched = pages;
    if (!host_pages_visible(pages)) return PREBOOT_DONE;
    if (!preboot_available()) return PREBOOT_UNAVAILABLE;
    const HostClipboard *before = host_clipboard();
    PrebootResult r;
    if (preboot_scripted()) {
        static HostClipboardMemory memory;
        static HostClipboard clip;
        static const char *at;          /* the next page goes on from here */
        if (!at) at = getenv("SIMEARTH_PREBOOT_SCRIPT");
        clip = host_clipboard_memory(&memory);
        host_clipboard_use(&clip);
        r = preboot_run_script(pages, &at, VIEW_W, VIEW_H);
    } else {
        r = run_window(pages, title);
    }
    host_clipboard_use(before);
    return r;
}

int preboot_message_box(const char *title, const char *text)
{
    if (preboot_scripted() || !preboot_available()) return -1;
#if defined(_WIN32)
    WCHAR wt[128];
    size_t n = strlen(text) + 1;
    WCHAR *w = (WCHAR *)malloc(n * sizeof *w);
    int ok = w && MultiByteToWideChar(CP_UTF8, 0, title, -1, wt, 128) &&
             MultiByteToWideChar(CP_UTF8, 0, text, -1, w, (int)n) &&
             MessageBoxW(NULL, w, wt, MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    free(w);
    return ok ? 0 : -1;
#elif defined(PREBOOT_SDL)
    /* Without a display SDL may start zenity, whose failure looks like an
     * answer. */
    if (!video_start()) return -1;
    int rc = SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title, text, NULL);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return rc == 0 ? 0 : -1;
#else
    (void)title; (void)text;
    return -1;
#endif
}
