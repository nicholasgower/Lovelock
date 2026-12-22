/*
 * builder_gui_win32.c - Win32 GDI backend for the graphical Lovelock builder.
 *
 * Presents the common 640x400 framebuffer with StretchDIBits (integer-scale
 * letterboxed, nearest-neighbour), translates window messages to PlatEvents
 * and provides the native folder picker, threads, mutex and clock helpers.
 */
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "builder.h"
#include "builder_gui.h"

static HWND g_hwnd;
static int g_hidden_mode;
static int g_close_requested;
static int g_resize_pending;
static int g_com_ready;
static const uint32_t *g_present_fb;
static int g_present_w, g_present_h;

#define WIN_EVENT_QUEUE 128
static PlatEvent g_events[WIN_EVENT_QUEUE];
static int g_event_head, g_event_tail;

static void push_event(const PlatEvent *ev)
{
    int next = (g_event_tail + 1) % WIN_EVENT_QUEUE;
    if (next == g_event_head) return;
    g_events[g_event_tail] = *ev;
    g_event_tail = next;
}

static int pop_event(PlatEvent *ev)
{
    if (g_event_head == g_event_tail) return 0;
    *ev = g_events[g_event_head];
    g_event_head = (g_event_head + 1) % WIN_EVENT_QUEUE;
    return 1;
}

static void acp_to_wide(const char *s, wchar_t *w, int wn)
{
    if (wn <= 0) return;
    w[0] = 0;
    if (!s || !*s) return;
    if (MultiByteToWideChar(CP_ACP, 0, s, -1, w, wn) == 0) w[0] = 0;
}

static int wide_to_acp(const wchar_t *w, char *out, size_t outsz)
{
    if (!out || !outsz) return 0;
    out[0] = 0;
    int n = WideCharToMultiByte(CP_ACP, 0, w, -1, out, (int)outsz, NULL, NULL);
    return n > 0;
}

static int map_client_point(HWND hwnd, LPARAM lparam, int *lx, int *ly)
{
    POINT pt;
    pt.x = (short)LOWORD(lparam);
    pt.y = (short)HIWORD(lparam);
    RECT rc;
    GetClientRect(hwnd, &rc);
    return gui_map_point(pt.x, pt.y, rc.right - rc.left, rc.bottom - rc.top,
                         lx, ly);
}

static void win_paint(HWND hwnd, HDC dc)
{
    if (!g_present_fb || g_hidden_mode) return;
    RECT rc;
    GetClientRect(hwnd, &rc);
    int rw = rc.right - rc.left;
    int rh = rc.bottom - rc.top;
    if (rw <= 0 || rh <= 0) return;
    HBRUSH black = (HBRUSH)GetStockObject(BLACK_BRUSH);
    FillRect(dc, &rc, black);
    int ox, oy, scale;
    gui_calc_viewport(rw, rh, &ox, &oy, &scale);
    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof bmi);
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = g_present_w;
    bmi.bmiHeader.biHeight = -g_present_h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    StretchDIBits(dc, ox, oy, g_present_w * scale, g_present_h * scale,
                  0, 0, g_present_w, g_present_h, g_present_fb, &bmi,
                  DIB_RGB_COLORS, SRCCOPY);
}

static int translate_vk(WPARAM vk)
{
    switch (vk) {
    case VK_LEFT: return PLAT_KEY_LEFT;
    case VK_RIGHT: return PLAT_KEY_RIGHT;
    case VK_UP: return PLAT_KEY_UP;
    case VK_DOWN: return PLAT_KEY_DOWN;
    case VK_HOME: return PLAT_KEY_HOME;
    case VK_END: return PLAT_KEY_END;
    case VK_BACK: return PLAT_KEY_BACKSPACE;
    case VK_DELETE: return PLAT_KEY_DELETE;
    case VK_RETURN: return PLAT_KEY_ENTER;
    case VK_ESCAPE: return PLAT_KEY_ESCAPE;
    case VK_TAB: return PLAT_KEY_TAB;
    case VK_PRIOR: return PLAT_KEY_PAGEUP;
    case VK_NEXT: return PLAT_KEY_PAGEDOWN;
    default: return PLAT_KEY_NONE;
    }
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg) {
    case WM_CLOSE:
        g_close_requested = 1;
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        win_paint(hwnd, dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SIZE:
        if (wparam != SIZE_MINIMIZED) g_resize_pending = 1;
        return 0;
    case WM_LBUTTONDOWN: {
        SetFocus(hwnd);
        PlatEvent ev;
        memset(&ev, 0, sizeof ev);
        ev.type = PLAT_EV_MOUSE_DOWN;
        ev.button = 1;
        if (map_client_point(hwnd, lparam, &ev.x, &ev.y)) push_event(&ev);
        return 0;
    }
    case WM_LBUTTONUP: {
        PlatEvent ev;
        memset(&ev, 0, sizeof ev);
        ev.type = PLAT_EV_MOUSE_UP;
        ev.button = 1;
        if (map_client_point(hwnd, lparam, &ev.x, &ev.y)) push_event(&ev);
        return 0;
    }
    case WM_MOUSEMOVE: {
        PlatEvent ev;
        memset(&ev, 0, sizeof ev);
        ev.type = PLAT_EV_MOUSE_MOVE;
        if (map_client_point(hwnd, lparam, &ev.x, &ev.y)) push_event(&ev);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        POINT pt;
        pt.x = (short)LOWORD(lparam);
        pt.y = (short)HIWORD(lparam);
        ScreenToClient(hwnd, &pt);
        RECT rc;
        GetClientRect(hwnd, &rc);
        int lx = 0, ly = 0;
        gui_map_point(pt.x, pt.y, rc.right - rc.left, rc.bottom - rc.top, &lx, &ly);
        PlatEvent ev;
        memset(&ev, 0, sizeof ev);
        ev.type = PLAT_EV_WHEEL;
        ev.x = lx;
        ev.y = ly;
        ev.wheel = GET_WHEEL_DELTA_WPARAM(wparam) > 0 ? 1 : -1;
        push_event(&ev);
        return 0;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        int key = translate_vk(wparam);
        if (key == PLAT_KEY_NONE) return 0;
        PlatEvent ev;
        memset(&ev, 0, sizeof ev);
        ev.type = PLAT_EV_KEY;
        ev.key = key;
        ev.shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        ev.ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        push_event(&ev);
        return 0;
    }
    case WM_CHAR: {
        wchar_t wc = (wchar_t)wparam;
        if (wc < 32 || wc == 127) return 0;
        char bytes[8];
        memset(bytes, 0, sizeof bytes);
        int n = WideCharToMultiByte(CP_ACP, 0, &wc, 1, bytes, 7, NULL, NULL);
        if (n <= 0) return 0;
        PlatEvent ev;
        memset(&ev, 0, sizeof ev);
        ev.type = PLAT_EV_TEXT;
        ev.text_len = n < 7 ? n : 7;
        memcpy(ev.text, bytes, (size_t)ev.text_len);
        push_event(&ev);
        return 0;
    }
    case WM_DROPFILES: {
        HDROP drop = (HDROP)wparam;
        wchar_t wpath[BUILDER_PATH_MAX];
        PlatEvent ev;
        memset(&ev, 0, sizeof ev);
        ev.type = PLAT_EV_DROP;
        ev.path = (char *)calloc(1, BUILDER_PATH_MAX);
        if (ev.path && DragQueryFileW(drop, 0, wpath, BUILDER_PATH_MAX) &&
            wide_to_acp(wpath, ev.path, BUILDER_PATH_MAX) &&
            (g_event_tail + 1) % WIN_EVENT_QUEUE != g_event_head)
            push_event(&ev);
        else
            free(ev.path);
        DragFinish(drop);
        return 0;
    }
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

int plat_init(const char *title, int hidden)
{
    g_hidden_mode = hidden ? 1 : 0;
    g_close_requested = 0;
    g_resize_pending = 0;
    g_event_head = g_event_tail = 0;
    g_present_fb = NULL;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    g_com_ready = SUCCEEDED(hr) ? 1 : 0;

    HINSTANCE inst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    /* Icon resource 1, linked by scripts/package_builder.py. */
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = L"LovelockBuilderWindow";
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return -1;

    RECT work = {0, 0, 1280, 800};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int avail_w = (work.right - work.left) - 64;
    int avail_h = (work.bottom - work.top) - 96;
    int scale = 2;
    while (scale > 1 && (GUI_W * scale > avail_w || GUI_H * scale > avail_h))
        scale--;
    if (GUI_W * scale > avail_w || GUI_H * scale > avail_h) scale = 1;
    RECT wr = {0, 0, GUI_W * scale, GUI_H * scale};
    DWORD style = WS_OVERLAPPEDWINDOW;
    AdjustWindowRectEx(&wr, style, FALSE, 0);
    int ww = wr.right - wr.left;
    int wh = wr.bottom - wr.top;
    int wx = work.left + (work.right - work.left - ww) / 2;
    int wy = work.top + (work.bottom - work.top - wh) / 2;
    if (wx < work.left) wx = work.left;
    if (wy < work.top) wy = work.top;

    wchar_t wtitle[256];
    acp_to_wide(title ? title : "Lovelock Builder", wtitle, 256);
    g_hwnd = CreateWindowExW(0, wc.lpszClassName, wtitle, style, wx, wy, ww, wh,
                             NULL, NULL, inst, NULL);
    if (!g_hwnd) return -1;
    if (!g_hidden_mode) {
        DragAcceptFiles(g_hwnd, TRUE);
        ShowWindow(g_hwnd, SW_SHOWNORMAL);
        UpdateWindow(g_hwnd);
    }
    return 0;
}

void plat_shutdown(void)
{
    if (g_hwnd) {
        DestroyWindow(g_hwnd);
        g_hwnd = NULL;
    }
    UnregisterClassW(L"LovelockBuilderWindow", GetModuleHandleW(NULL));
    if (g_com_ready) {
        CoUninitialize();
        g_com_ready = 0;
    }
    g_present_fb = NULL;
}

void plat_present(const uint32_t *fb, int w, int h)
{
    g_present_fb = fb;
    g_present_w = w;
    g_present_h = h;
    if (g_hidden_mode || !g_hwnd) return;
    if (!IsWindowVisible(g_hwnd)) return;
    HDC dc = GetDC(g_hwnd);
    if (dc) {
        win_paint(g_hwnd, dc);
        ReleaseDC(g_hwnd, dc);
    }
}

void plat_set_visible(int visible)
{
    if (g_hidden_mode || !g_hwnd) return;
    if (visible) {
        ShowWindow(g_hwnd, SW_SHOW);
        SetForegroundWindow(g_hwnd);
        InvalidateRect(g_hwnd, NULL, FALSE);
    } else {
        ShowWindow(g_hwnd, SW_HIDE);
    }
}

int plat_poll_event(PlatEvent *ev, int timeout_ms)
{
    if (pop_event(ev)) return 1;
    if (g_close_requested) {
        g_close_requested = 0;
        memset(ev, 0, sizeof *ev);
        ev->type = PLAT_EV_QUIT;
        return 1;
    }
    if (g_resize_pending) {
        g_resize_pending = 0;
        memset(ev, 0, sizeof *ev);
        ev->type = PLAT_EV_REDRAW;
        return 1;
    }
    if (timeout_ms > 0) {
        DWORD r = MsgWaitForMultipleObjects(0, NULL, FALSE, (DWORD)timeout_ms,
                                            QS_ALLINPUT);
        if (r == WAIT_TIMEOUT) {
            if (pop_event(ev)) return 1;
            if (g_close_requested) {
                g_close_requested = 0;
                memset(ev, 0, sizeof *ev);
                ev->type = PLAT_EV_QUIT;
                return 1;
            }
            return 0;
        }
    }
    MSG msg;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            memset(ev, 0, sizeof *ev);
            ev->type = PLAT_EV_QUIT;
            return 1;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
        if (pop_event(ev)) return 1;
        if (g_close_requested) {
            g_close_requested = 0;
            memset(ev, 0, sizeof *ev);
            ev->type = PLAT_EV_QUIT;
            return 1;
        }
        if (g_resize_pending) {
            g_resize_pending = 0;
            memset(ev, 0, sizeof *ev);
            ev->type = PLAT_EV_REDRAW;
            return 1;
        }
    }
    return 0;
}

static int CALLBACK browse_callback(HWND hwnd, UINT msg, LPARAM lparam,
                                    LPARAM data)
{
    (void)lparam;
    if (msg == BFFM_INITIALIZED && data)
        SendMessageW(hwnd, BFFM_SETSELECTIONW, TRUE, data);
    return 0;
}

int plat_pick_folder(const char *title, const char *initial,
                     char *out, size_t outsz)
{
    if (!g_hwnd || g_hidden_mode) return -1;
    wchar_t wtitle[256];
    wchar_t winit[BUILDER_PATH_MAX];
    acp_to_wide(title ? title : "Choose folder", wtitle, 256);
    acp_to_wide(initial ? initial : "", winit, BUILDER_PATH_MAX);
    BROWSEINFOW bi;
    memset(&bi, 0, sizeof bi);
    bi.hwndOwner = g_hwnd;
    bi.lpszTitle = wtitle;
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
    bi.lpfn = browse_callback;
    bi.lParam = (LPARAM)(winit[0] ? winit : NULL);
    LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return 0;
    wchar_t wpath[BUILDER_PATH_MAX];
    if (!SHGetPathFromIDListW(pidl, wpath)) {
        CoTaskMemFree(pidl);
        return -1;
    }
    CoTaskMemFree(pidl);
    if (!wide_to_acp(wpath, out, outsz)) return -1;
    return 1;
}

uint64_t plat_ticks_ms(void)
{
    return (uint64_t)GetTickCount64();
}

void plat_sleep_ms(int ms)
{
    if (ms > 0) Sleep((DWORD)ms);
}

PlatMutex plat_mutex_create(void)
{
    CRITICAL_SECTION *cs = (CRITICAL_SECTION *)malloc(sizeof *cs);
    if (!cs) return NULL;
    InitializeCriticalSection(cs);
    return (PlatMutex)cs;
}

void plat_mutex_destroy(PlatMutex m)
{
    if (!m) return;
    CRITICAL_SECTION *cs = (CRITICAL_SECTION *)m;
    DeleteCriticalSection(cs);
    free(cs);
}

void plat_mutex_lock(PlatMutex m)
{
    if (m) EnterCriticalSection((CRITICAL_SECTION *)m);
}

void plat_mutex_unlock(PlatMutex m)
{
    if (m) LeaveCriticalSection((CRITICAL_SECTION *)m);
}

typedef struct WinThreadWrap {
    void (*fn)(void *);
    void *arg;
} WinThreadWrap;

static DWORD WINAPI win_thread_entry(LPVOID param)
{
    WinThreadWrap w = *(WinThreadWrap *)param;
    free(param);
    w.fn(w.arg);
    return 0;
}

PlatThread plat_thread_start(void (*fn)(void *), void *arg)
{
    WinThreadWrap *w = (WinThreadWrap *)malloc(sizeof *w);
    if (!w) return NULL;
    w->fn = fn;
    w->arg = arg;
    HANDLE h = CreateThread(NULL, 0, win_thread_entry, w, 0, NULL);
    if (!h) {
        free(w);
        return NULL;
    }
    return (PlatThread)h;
}

void plat_thread_wait(PlatThread t)
{
    if (!t) return;
    WaitForSingleObject((HANDLE)t, INFINITE);
    CloseHandle((HANDLE)t);
}
