/*
 * win_dpi.h - per-monitor DPI on Windows, for windows of both backends.
 *
 * The functions are looked up at run time: older Windows versions lack them and
 * then use one scaling for all monitors, as Lovelock did before.
 */
#ifndef LOVELOCK_WIN_DPI_H
#define LOVELOCK_WIN_DPI_H
#ifdef _WIN32

#include <windows.h>

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif
#ifndef WM_GETDPISCALEDSIZE
#define WM_GETDPISCALEDSIZE 0x02E4
#endif

static inline FARPROC win_dpi_proc(const char *dll, const char *name)
{
    HMODULE m = GetModuleHandleA(dll);
    if (!m) m = LoadLibraryExA(dll, NULL, 0x800 /* LOAD_LIBRARY_SEARCH_SYSTEM32 */);
    return m ? GetProcAddress(m, name) : NULL;
}

/* Call before the first window.  Again is harmless. */
static inline void win_dpi_aware(void)
{
    typedef BOOL (WINAPI *Fn)(HANDLE);
    Fn fn = (Fn)(void *)win_dpi_proc("user32.dll", "SetProcessDpiAwarenessContext");
    /* -4 = DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 */
    if (!fn || !fn((HANDLE)(INT_PTR)-4)) SetProcessDPIAware();
}

static inline int win_dpi_of_monitor(HMONITOR mon)
{
    typedef HRESULT (WINAPI *Fn)(HMONITOR, int, UINT *, UINT *);
    static Fn fn;
    static int looked;
    if (!looked) {
        looked = 1;
        fn = (Fn)(void *)win_dpi_proc("shcore.dll", "GetDpiForMonitor");
    }
    UINT x = 0, y = 0;
    if (fn && mon && fn(mon, 0 /* MDT_EFFECTIVE_DPI */, &x, &y) == S_OK && x)
        return (int)x;
    HDC dc = GetDC(NULL);
    int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(NULL, dc);
    return dpi > 0 ? dpi : 96;
}

/* AdjustWindowRectEx() for a monitor with that scaling. */
static inline BOOL win_dpi_adjust(RECT *r, DWORD style, DWORD exstyle, int dpi)
{
    typedef BOOL (WINAPI *Fn)(RECT *, DWORD, BOOL, DWORD, UINT);
    static Fn fn;
    static int looked;
    if (!looked) {
        looked = 1;
        fn = (Fn)(void *)win_dpi_proc("user32.dll", "AdjustWindowRectExForDpi");
    }
    return fn ? fn(r, style, FALSE, exstyle, (UINT)dpi)
              : AdjustWindowRectEx(r, style, FALSE, exstyle);
}

#endif
#endif
