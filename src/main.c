/*
 * main.c - SimEarthRecomp boot harness.
 *
 * Loads the original SIMEARTH.EXE image into the recomp16 1 MB guest space at
 * linear 0, sets up a PSP/environment and the MZ initial registers, then enters
 * the lifted CRT entry fn_02A0EF.  Hardware services are provided by
 * runtime16.c/video.c; this file holds the platform key/mouse sources, the
 * watchdog thread that keeps the BIOS tick counter moving and leaves evidence
 * (snapshots, dispatch misses) if a headless run wedges.
 */
#include "recomp/cpu.h"
#include "recomp/runtime16.h"
#include "recomp/gen/recomp_all.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#ifdef _WIN32
#include <windows.h>
#endif

extern void runtime_report(CPU *cpu);
extern void fn_2A0EF(CPU *cpu);
extern void sim_set_exit_jmp(jmp_buf *jb);

static CPU *g_cpu;
static volatile int g_done;
static int g_watchdog_secs = 0;   /* 0 = run until window close (unless env set) */
static unsigned long g_wall_start;
static int g_snap_ms;
static int g_snap_no;

#ifdef _WIN32
static HWND g_ui_hwnd;
static int g_ui_active, g_ui_closed;
static uint8_t g_ui_rgb[1024 * 1024 * 3];
static uint8_t g_ui_bgr[1024 * 1024 * 3];
static int g_ui_w = 640, g_ui_h = 350;
static uint16_t g_real_key;
static int g_real_mouse_x = 320, g_real_mouse_y = 175, g_real_mouse_b;
static int g_real_mouse_seen;
static LRESULT CALLBACK ui_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
#endif

/* ---- platform input ---------------------------------------------------- */

#define MAX_KEYS 128
static uint16_t g_keys[MAX_KEYS];
static int g_key_n;
static int g_key_i;
static int g_key_period = 400;
static unsigned long g_key_last_ms;
static int g_key_init_done;
static int g_mouse_x = 320, g_mouse_y = 175, g_mouse_b = 0;
/* Scripted mouse timeline: SIMEARTH_MOUSE_SCRIPT="ms:x:y:buttons;..." */
struct MouseEv { unsigned long ms; int x, y, buttons; };
static struct MouseEv g_mouse_ev[64];
static int g_mouse_ev_n;

static void parse_keys(void)
{
    if (g_key_init_done) return;
    g_key_init_done = 1;
    const char *s = getenv("SIMEARTH_KEYS");
    if (!s || !*s) return;
    while (*s && g_key_n < MAX_KEYS) {
        char *end = NULL;
        unsigned long v = strtoul(s, &end, 16);
        if (end == s) break;
        /* Allow both "1c0d" (AX word) and bare "39" (scancode, ascii 0). */
        if (v <= 0x7F) v <<= 8;
        g_keys[g_key_n++] = (uint16_t)v;
        s = end;
        while (*s == ',' || *s == ' ' || *s == ';') s++;
    }
    const char *p = getenv("SIMEARTH_KEY_PERIOD");
    if (p) g_key_period = atoi(p);
    if (g_key_period < 20) g_key_period = 20;
    const char *m = getenv("SIMEARTH_MOUSE");
    if (m) sscanf(m, "%d,%d,%d", &g_mouse_x, &g_mouse_y, &g_mouse_b);
    const char *ms = getenv("SIMEARTH_MOUSE_SCRIPT");
    if (ms && *ms) {
        const char *q = ms;
        while (*q && g_mouse_ev_n < 64) {
            unsigned long t = 0; int x = 0, y = 0, b = 0;
            int consumed = 0;
            if (sscanf(q, "%lu:%d:%d:%d%n", &t, &x, &y, &b, &consumed) == 4) {
                g_mouse_ev[g_mouse_ev_n].ms = t;
                g_mouse_ev[g_mouse_ev_n].x = x;
                g_mouse_ev[g_mouse_ev_n].y = y;
                g_mouse_ev[g_mouse_ev_n].buttons = b;
                g_mouse_ev_n++;
                q += consumed;
            }
            while (*q && *q != ';') q++;
            if (*q == ';') q++;
        }
    }
}

int platform_key_pending(void)
{
    parse_keys();
#ifdef _WIN32
    if (g_real_key) return 1;
#endif
    if (g_key_i >= g_key_n) return 0;
    unsigned long now = host_elapsed_ms();
    if (!g_key_last_ms) g_key_last_ms = now;
    return (now - g_key_last_ms >= (unsigned long)g_key_period) ? 1 : 0;
}

int platform_pop_key(void)
{
    parse_keys();
#ifdef _WIN32
    if (g_real_key) { int k = g_real_key; g_real_key = 0; return k; }
#endif
    if (g_key_i >= g_key_n) return -1;
    unsigned long now = host_elapsed_ms();
    if (!g_key_last_ms) g_key_last_ms = now;
    if (now - g_key_last_ms < (unsigned long)g_key_period) return -1;
    g_key_last_ms = now;
    return (int)g_keys[g_key_i++];
}

int platform_wait_key(void)
{
    for (;;) {
        int k = platform_pop_key();
        if (k >= 0) return k;
        video_poll(g_cpu);
#ifdef _WIN32
        Sleep(10);
#endif
    }
}

void platform_mouse(int *x, int *y, int *buttons)
{
    parse_keys();
    int mx = g_mouse_x, my = g_mouse_y, mb = g_mouse_b;
#ifdef _WIN32
    if (g_real_mouse_seen) {
        mx = g_real_mouse_x; my = g_real_mouse_y; mb = g_real_mouse_b;
    }
#endif
    if (g_mouse_ev_n > 0 && !(g_real_mouse_seen)) {
        unsigned long now = host_elapsed_ms();
        for (int i = 0; i < g_mouse_ev_n; i++) {
            if (now >= g_mouse_ev[i].ms) {
                mx = g_mouse_ev[i].x; my = g_mouse_ev[i].y; mb = g_mouse_ev[i].buttons;
            }
        }
    }
    if (x) *x = mx;
    if (y) *y = my;
    if (buttons) *buttons = mb;
}

/* ---- optional Win32 interactive window (headless if SIMEARTH_HEADLESS) -- */
#ifdef _WIN32
static uint16_t ui_vk_to_ax(WPARAM wp)
{
    unsigned vk = (unsigned)wp;
    unsigned scan = MapVirtualKeyA(vk, 0) & 0xFF;
    unsigned ch = 0;
    switch (vk) {
        case VK_RETURN: scan = 0x1C; ch = 0x0D; break;
        case VK_ESCAPE: scan = 0x01; ch = 0x1B; break;
        case VK_SPACE:  scan = 0x39; ch = 0x20; break;
        case VK_BACK:   scan = 0x0E; ch = 0x08; break;
        case VK_TAB:    scan = 0x0F; ch = 0x09; break;
        default:
            if (vk >= 'A' && vk <= 'Z') ch = vk + ('a' - 'A');
            else if (vk >= '0' && vk <= '9') ch = vk;
            else if (vk >= VK_F1 && vk <= VK_F10) { scan = 0x3B + (vk - VK_F1); ch = 0; }
            break;
    }
    if (!scan) scan = 0x39;
    return (uint16_t)((scan << 8) | (ch & 0xFF));
}

static void ui_update_mouse(HWND hwnd, LPARAM lp, int set_button, int down)
{
    RECT rc;
    GetClientRect(hwnd, &rc);
    int cw = rc.right - rc.left, chh = rc.bottom - rc.top;
    if (cw <= 0 || chh <= 0) return;
    int hx = (int)(short)LOWORD(lp), hy = (int)(short)HIWORD(lp);
    g_real_mouse_x = hx * 640 / cw;
    g_real_mouse_y = hy * 350 / chh;
    if (g_real_mouse_x < 0) g_real_mouse_x = 0;
    if (g_real_mouse_x > 639) g_real_mouse_x = 639;
    if (g_real_mouse_y < 0) g_real_mouse_y = 0;
    if (g_real_mouse_y > 349) g_real_mouse_y = 349;
    if (set_button >= 0) {
        if (down) g_real_mouse_b |= (1 << set_button);
        else g_real_mouse_b &= ~(1 << set_button);
    }
    g_real_mouse_seen = 1;
}

static LRESULT CALLBACK ui_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            g_real_key = ui_vk_to_ax(wp);
            return 0;
        case WM_MOUSEMOVE:
            ui_update_mouse(hwnd, lp, -1, 0);
            return 0;
        case WM_LBUTTONDOWN: ui_update_mouse(hwnd, lp, 0, 1); return 0;
        case WM_LBUTTONUP:   ui_update_mouse(hwnd, lp, 0, 0); return 0;
        case WM_RBUTTONDOWN: ui_update_mouse(hwnd, lp, 1, 1); return 0;
        case WM_RBUTTONUP:   ui_update_mouse(hwnd, lp, 1, 0); return 0;
        case WM_ERASEBKGND:  return 1;
        case WM_CLOSE:
            g_ui_closed = 1;
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcA(hwnd, msg, wp, lp);
    }
}

static void ui_present(CPU *cpu)
{
    if (!g_ui_active || !g_ui_hwnd || !cpu || !cpu->mem) return;
    video_get_size(&g_ui_w, &g_ui_h);
    if (g_ui_w <= 0 || g_ui_h <= 0 || g_ui_w > 1024 || g_ui_h > 1024) return;
    video_render_rgb(cpu, g_ui_rgb);
    size_t n = (size_t)g_ui_w * (size_t)g_ui_h;
    for (size_t i = 0; i < n; i++) {
        g_ui_bgr[i * 3 + 0] = g_ui_rgb[i * 3 + 2];
        g_ui_bgr[i * 3 + 1] = g_ui_rgb[i * 3 + 1];
        g_ui_bgr[i * 3 + 2] = g_ui_rgb[i * 3 + 0];
    }
    RECT rc;
    GetClientRect(g_ui_hwnd, &rc);
    HDC dc = GetDC(g_ui_hwnd);
    if (!dc) return;
    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof bmi);
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = g_ui_w;
    bmi.bmiHeader.biHeight = -g_ui_h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 24;
    bmi.bmiHeader.biCompression = BI_RGB;
    SetStretchBltMode(dc, COLORONCOLOR);
    StretchDIBits(dc, 0, 0, rc.right - rc.left, rc.bottom - rc.top,
                  0, 0, g_ui_w, g_ui_h, g_ui_bgr, &bmi, DIB_RGB_COLORS, SRCCOPY);
    ReleaseDC(g_ui_hwnd, dc);
}

void platform_ui_init(void)
{
    if (getenv("SIMEARTH_HEADLESS")) return;
    WNDCLASSA wc;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = ui_wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "SimEarthRecompWindow";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    RegisterClassA(&wc);
    RECT r = { 0, 0, 640 * 2, 350 * 2 };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    g_ui_hwnd = CreateWindowA("SimEarthRecompWindow", "SimEarthRecomp",
                              WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                              r.right - r.left, r.bottom - r.top,
                              NULL, NULL, wc.hInstance, NULL);
    if (g_ui_hwnd) {
        g_ui_active = 1;
        ShowWindow(g_ui_hwnd, SW_SHOW);
        UpdateWindow(g_ui_hwnd);
    }
}

void platform_ui_poll(CPU *cpu)
{
    if (!g_ui_active) return;
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    if (g_ui_closed) {
        g_ui_active = 0;
        g_ui_closed = 0;
        if (g_ui_hwnd) { DestroyWindow(g_ui_hwnd); g_ui_hwnd = NULL; }
        sim_terminate(0);
        return;
    }
    static unsigned long last_present;
    unsigned long now = host_ms();
    if (now - last_present >= 33) {
        last_present = now;
        ui_present(cpu);
    }
}
#else
void platform_ui_init(void) {}
void platform_ui_poll(CPU *cpu) { (void)cpu; }
#endif

/* ---- watchdog / tick thread -------------------------------------------- */

#ifdef _WIN32
static DWORD WINAPI tick_thread(LPVOID unused)
{
    (void)unused;
    for (;;) {
        if (g_done) return 0;
        if (g_cpu && g_cpu->mem) {
            unsigned long t = vga_ticks();
            uint8_t *p = &g_cpu->mem[0x46C];
            p[0] = (uint8_t)t; p[1] = (uint8_t)(t >> 8);
            p[2] = (uint8_t)(t >> 16); p[3] = (uint8_t)(t >> 24);
            if (g_snap_ms > 0) {
                unsigned long el = host_elapsed_ms();
                static unsigned long last;
                if (el - last >= (unsigned long)g_snap_ms && !g_done) {
                    last = el;
                    char path[256];
                    snprintf(path, sizeof path, "work/snap_%03d.bmp", g_snap_no++);
                    video_snapshot(g_cpu, path);
                }
            }
        }
        Sleep(25);
    }
}

static DWORD WINAPI watchdog_thread(LPVOID arg)
{
    (void)arg;
    int secs = g_watchdog_secs;
    if (secs <= 0) {
        while (!g_done) Sleep(50);
        return 0;
    }
    Sleep((DWORD)secs * 1000u);
    if (g_done) return 0;
    fprintf(stderr, "[watchdog] %ds elapsed - boot still running, exiting\n", secs);
    if (g_cpu) {
        video_snapshot(g_cpu, "work/timeout.bmp");
        runtime_report(g_cpu);
        recomp_dump_misses("work/dispatch_misses.txt");
        /* Dump DGROUP (segment 0x5169) for state inspection */
        FILE *f = fopen("work/dgroup.bin", "wb");
        if (f) {
            fwrite(g_cpu->mem + 0x5169 * 16, 1, 0x10000, f);
            fclose(f);
        }
    }
    fflush(stderr);
    fflush(stdout);
    ExitProcess(3);
    return 0;
}
#endif

int main(int argc, char **argv)
{
    const char *game_dir = getenv("SIMEARTH_DIR");
    if (!game_dir || !*game_dir)
        game_dir = "C:\\Users\\steph\\Documents\\emulators\\emulators\\DOS\\roms\\SimEarth";
    const char *exe_arg = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--game-dir") && i + 1 < argc) game_dir = argv[++i];
        else if (!strcmp(argv[i], "--exe") && i + 1 < argc) exe_arg = argv[++i];
    }
    char exe_path[1024];
    if (exe_arg) snprintf(exe_path, sizeof exe_path, "%s", exe_arg);
    else snprintf(exe_path, sizeof exe_path, "%s%sSIMEARTH.EXE", game_dir,
                  (game_dir[strlen(game_dir) - 1] == '\\' ||
                   game_dir[strlen(game_dir) - 1] == '/') ? "" : "\\");
    const char *wd = getenv("SIMEARTH_WATCHDOG");
    if (wd) g_watchdog_secs = atoi(wd);
    const char *sm = getenv("SIMEARTH_SNAP_MS");
    if (sm) g_snap_ms = atoi(sm);

    CPU cpu;
    cpu_init(&cpu);
    g_cpu = &cpu;
    if (cpu_alloc_mem(&cpu) != 0) return 1;
    sim_runtime_set_game_dir(game_dir);
    video_init();
    if (sim_load_image(&cpu, exe_path) != 0) return 1;
    platform_ui_init();

    printf("booting recompiled SimEarth from entry %04X:%04X...\n", cpu.cs, cpu.ip);
    fflush(stdout);
#ifdef _WIN32
    CreateThread(NULL, 0, tick_thread, NULL, 0, NULL);
    CreateThread(NULL, 0, watchdog_thread, NULL, 0, NULL);
#endif
    g_wall_start = host_ms();
    static jmp_buf exit_buf;
    sim_set_exit_jmp(&exit_buf);
    if (setjmp(exit_buf) == 0) {
        fn_2A0EF(&cpu);
    } else {
        printf("lifted program terminated via DOS exit code %d\n", g_sim_exit_code);
    }
    g_done = 1;

    printf("lifted entry returned (halted=%d AX=%04X SP=%04X)\n", cpu.halted, cpu.ax, cpu.sp);
    video_snapshot(&cpu, "work/exit.bmp");
    runtime_report(&cpu);
    recomp_dump_misses("work/dispatch_misses.txt");
    if (getenv("SIMEARTH_MEMDUMP")) {
        FILE *mf = fopen("work/mem.bin", "wb");
        if (mf) { fwrite(cpu.mem, 1, 0xA0000, mf); fclose(mf); }
    }
    fflush(stdout);
    return 0;
}
