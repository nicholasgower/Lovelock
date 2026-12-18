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
#include "recomp/ui_geometry.h"
#include "recomp/gen/recomp_all.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <stdint.h>
#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#else
#include <pthread.h>
#include <unistd.h>
#include <sys/stat.h>
#endif
#ifdef SIMEARTH_USE_SDL2
#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include <SDL.h>
#endif

static void platform_sleep_ms(unsigned ms)
{
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    usleep(ms * 1000u);
#endif
}

static void platform_exit_process(int code)
{
#ifdef _WIN32
    ExitProcess((UINT)code);
#else
    _exit(code);
#endif
}

/* Snapshots, watchdog dumps and dispatch-miss reports all go under work/.
 * Create it on startup so they still work when the process runs from a fresh
 * directory without a pre-existing work/ folder (existing directory is fine). */
static void ensure_work_dir(void)
{
#ifdef _WIN32
    (void)_mkdir("work");
#else
    (void)mkdir("work", 0777);
#endif
}

extern void runtime_report(CPU *cpu);
extern void fn_2A0EF(CPU *cpu);
extern void sim_set_exit_jmp(jmp_buf *jb);

static CPU *g_cpu;
static volatile int g_done;
static int g_watchdog_secs = 0;   /* 0 = run until window close (unless env set) */
static unsigned long g_wall_start;
static int g_snap_ms;
static int g_snap_no;

#if defined(_WIN32) || defined(SIMEARTH_USE_SDL2)
#define SIMEARTH_HAS_REAL_INPUT 1
#endif

#ifdef SIMEARTH_HAS_REAL_INPUT
/* Real window mouse state.  Raw OS events update the current pointer
 * position/buttons, but button transitions are queued as state snapshots so a
 * fast press+release that arrives between two guest polls is still delivered
 * as a distinct press and release edge instead of being collapsed to "up". */
#define MAX_UI_MOUSE_EV 64
struct UiMouseState { int x, y, buttons; };
static int g_real_mouse_x = 320, g_real_mouse_y = 175;
static int g_real_mouse_px = 320, g_real_mouse_py = 175, g_real_mouse_b;
static int g_real_mouse_hw_b;
static int g_real_mouse_seen;
static struct UiMouseState g_ui_mouse_ev[MAX_UI_MOUSE_EV];
static int g_ui_mouse_head, g_ui_mouse_tail;

static void ui_mouse_raw(int mx, int my, int button, int down)
{
    if (mx < 0) mx = 0;
    if (mx > 639) mx = 639;
    if (my < 0) my = 0;
    if (my > 349) my = 349;
    g_real_mouse_x = mx;
    g_real_mouse_y = my;
    g_real_mouse_seen = 1;
    if (button >= 0) {
        int mask = 1 << button;
        int was = (g_real_mouse_hw_b & mask) != 0;
        if (down) g_real_mouse_hw_b |= mask;
        else g_real_mouse_hw_b &= ~mask;
        if (was != (down != 0)) {
            int next = (g_ui_mouse_tail + 1) % MAX_UI_MOUSE_EV;
            if (next != g_ui_mouse_head) {
                g_ui_mouse_ev[g_ui_mouse_tail].x = mx;
                g_ui_mouse_ev[g_ui_mouse_tail].y = my;
                g_ui_mouse_ev[g_ui_mouse_tail].buttons = g_real_mouse_hw_b;
                g_ui_mouse_tail = next;
            }
        }
    }
}

/* Return the next real-input mouse state for the guest: queued button edges
 * first (oldest first), then the live pointer position with current buttons. */
static void ui_mouse_next_state(int *x, int *y, int *buttons)
{
    if (g_ui_mouse_head != g_ui_mouse_tail) {
        struct UiMouseState st = g_ui_mouse_ev[g_ui_mouse_head];
        g_ui_mouse_head = (g_ui_mouse_head + 1) % MAX_UI_MOUSE_EV;
        g_real_mouse_px = st.x;
        g_real_mouse_py = st.y;
        g_real_mouse_b = st.buttons;
    } else {
        g_real_mouse_px = g_real_mouse_x;
        g_real_mouse_py = g_real_mouse_y;
        g_real_mouse_b = g_real_mouse_hw_b;
    }
    *x = g_real_mouse_px;
    *y = g_real_mouse_py;
    *buttons = g_real_mouse_b;
}
#endif

static int g_ui_active;
static uint8_t g_ui_rgb[1024 * 1024 * 3];
static int g_ui_w = 640, g_ui_h = 350;

/* The interactive window follows the active video mode's native resolution:
 * 2x integer scale when it fits the desktop work area, otherwise 1x.  This
 * keeps the existing 1280x700 default mode-E window while giving mode 12
 * (640x480), Lores EGA (320x200) and Hercules (720x348) matching aspect and
 * integer pixel scaling instead of always stretching to 1280x700. */
static int g_ui_video_w, g_ui_video_h;

static void ui_target_client_size(int vw, int vh, int *cw, int *ch)
{
    int aw = 0, ah = 0;
#ifdef _WIN32
    RECT wa;
    if (SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0)) {
        aw = wa.right - wa.left;
        ah = wa.bottom - wa.top;
    }
#endif
    ui_target_client_size_for(vw, vh, aw, ah, cw, ch);
}

#ifdef SIMEARTH_USE_SDL2
static SDL_Window *g_sdl_win;
static SDL_Renderer *g_sdl_ren;
static SDL_Texture *g_sdl_tex;
static int g_sdl_tex_w, g_sdl_tex_h;
static uint32_t g_sdl_argb[1024 * 1024];
#elif defined(_WIN32)
static HWND g_ui_hwnd;
static int g_ui_closed;
static uint8_t g_ui_bgr[1024 * 1024 * 3];
static LRESULT CALLBACK ui_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
#endif

/* ---- platform input ---------------------------------------------------- */

/* Keyboard events are delivered to the guest as hardware INT 09h IRQs.  An
 * event word has the BIOS AX form scan<<8|ascii; a break (release) event has
 * bit 7 of the scancode byte set.  Scripted keys are expanded into a make
 * event followed by a synthetic break after SIMEARTH_KEY_HOLD ms so the
 * guest's key-table state machine sees both edges. */
#define MAX_KEYS 128
#define MAX_RAW_EV 64
#define MAX_MOUSE_EV 256
static uint16_t g_keys[MAX_KEYS];
static int g_key_n;
static int g_key_i;
static int g_key_period = 400;
static int g_key_hold = 50;
static int g_key_sched_init;
static int g_key_init_done;
static unsigned long g_key_next_ms;
static int g_key_break_pending;
static unsigned long g_key_break_ms;
static uint16_t g_key_break_ax;
static uint16_t g_raw_ev[MAX_RAW_EV];
static int g_raw_head, g_raw_tail;
static int g_mouse_x = 320, g_mouse_y = 175, g_mouse_b = 0;
/* Scripted mouse timeline: SIMEARTH_MOUSE_SCRIPT="ms:x:y:buttons;..." */
struct MouseEv { unsigned long ms; int x, y, buttons; };
static struct MouseEv g_mouse_ev[MAX_MOUSE_EV];
static int g_mouse_ev_n;
static int g_mouse_log_idx = -1;

/* Absolute-time key timeline: SIMEARTH_KEY_SCRIPT="ms:key;ms:key;..." */
struct KeyEv { unsigned long ms; uint16_t key; };
static struct KeyEv g_key_ev[256];
static int g_key_ev_n;
static int g_key_ev_i;

/* Named snapshots at absolute times: SIMEARTH_SNAP_SCRIPT="ms:name;..." */
struct SnapEv { unsigned long ms; char name[40]; int done; };
static struct SnapEv g_snap_ev[64];
static int g_snap_ev_n;
static int g_snap_ev_parsed;

static void push_raw_event(uint16_t ax)
{
    int next = (g_raw_tail + 1) % MAX_RAW_EV;
    if (next == g_raw_head) return;            /* queue full: drop */
    g_raw_ev[g_raw_tail] = ax;
    g_raw_tail = next;
}

static int pop_raw_event(uint16_t *ax)
{
    if (g_raw_head == g_raw_tail) return 0;
    *ax = g_raw_ev[g_raw_head];
    g_raw_head = (g_raw_head + 1) % MAX_RAW_EV;
    return 1;
}

static uint16_t parse_key_token(const char *s, const char **endp)
{
    char *end = NULL;
    unsigned long v = strtoul(s, &end, 16);
    if (end == s) { *endp = s; return 0; }
    /* Allow both "1c0d" (AX word) and bare "39" (scancode, ascii 0). */
    if (v <= 0x7F) v <<= 8;
    *endp = end;
    return (uint16_t)v;
}

static void parse_key_script(void)
{
    const char *ks = getenv("SIMEARTH_KEY_SCRIPT");
    if (!ks || !*ks) return;
    const char *q = ks;
    while (*q && g_key_ev_n < 256) {
        unsigned long t = 0; int consumed = 0;
        if (sscanf(q, "%lu:%n", &t, &consumed) == 0 || consumed <= 0) break;
        q += consumed;
        const char *end = NULL;
        uint16_t k = parse_key_token(q, &end);
        if (end == q) break;
        g_key_ev[g_key_ev_n].ms = t;
        g_key_ev[g_key_ev_n].key = k;
        g_key_ev_n++;
        q = end;
        while (*q && *q != ';') q++;
        if (*q == ';') q++;
    }
}

static void parse_snap_script(void)
{
    if (g_snap_ev_parsed) return;
    g_snap_ev_parsed = 1;
    const char *ss = getenv("SIMEARTH_SNAP_SCRIPT");
    if (!ss || !*ss) return;
    const char *q = ss;
    while (*q && g_snap_ev_n < 64) {
        unsigned long t = 0; int consumed = 0;
        if (sscanf(q, "%lu:%n", &t, &consumed) == 0 || consumed <= 0) break;
        q += consumed;
        char name[40];
        int n = 0;
        while (*q && *q != ';' && n < (int)sizeof(name) - 1) {
            char c = *q++;
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '_' || c == '-')
                name[n++] = c;
        }
        name[n] = '\0';
        while (*q && *q != ';') q++;
        if (*q == ';') q++;
        if (n == 0) continue;
        g_snap_ev[g_snap_ev_n].ms = t;
        snprintf(g_snap_ev[g_snap_ev_n].name, sizeof g_snap_ev[g_snap_ev_n].name, "%s", name);
        g_snap_ev[g_snap_ev_n].done = 0;
        g_snap_ev_n++;
    }
}

static void parse_keys(void)
{
    if (g_key_init_done) return;
    g_key_init_done = 1;
    parse_key_script();
    const char *s = getenv("SIMEARTH_KEYS");
    if (s && *s) {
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
    }
    const char *p = getenv("SIMEARTH_KEY_PERIOD");
    if (p) g_key_period = atoi(p);
    if (g_key_period < 20) g_key_period = 20;
    const char *h = getenv("SIMEARTH_KEY_HOLD");
    if (h) g_key_hold = atoi(h);
    if (g_key_hold < 5) g_key_hold = 5;
    if (g_key_hold > g_key_period - 5 && g_key_period > 10)
        g_key_hold = g_key_period / 2;
    const char *m = getenv("SIMEARTH_MOUSE");
    if (m) sscanf(m, "%d,%d,%d", &g_mouse_x, &g_mouse_y, &g_mouse_b);
    const char *ms = getenv("SIMEARTH_MOUSE_SCRIPT");
    if (ms && *ms) {
        const char *q = ms;
        while (*q && g_mouse_ev_n < MAX_MOUSE_EV) {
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

/* Emit a make event and schedule its synthetic break after g_key_hold ms. */
static int emit_key_make(uint16_t k, unsigned long now, uint16_t *ax)
{
    uint8_t scan = (uint8_t)(k >> 8);
    if (ax) *ax = k;
    if (scan) {
        g_key_break_pending = 1;
        g_key_break_ax = (uint16_t)((((unsigned)(scan | 0x80)) << 8) | 0);
        g_key_break_ms = now + (unsigned long)g_key_hold;
    }
    return 1;
}

/* Next raw keyboard event for the guest's INT 09h path, or 0 if none is due.
 * Real window input from the SDL/Win32 UI queue takes priority; scripted keys
 * follow either the absolute SIMEARTH_KEY_SCRIPT timeline (when set) or the
 * periodic SIMEARTH_KEYS list, with a make/break pair around each key. */
int platform_next_key_event(uint16_t *ax)
{
    parse_keys();
    if (!g_key_sched_init) {
        g_key_sched_init = 1;
        g_key_next_ms = host_elapsed_ms() + (unsigned long)g_key_period;
    }
    if (pop_raw_event(ax)) return 1;
    unsigned long now = host_elapsed_ms();
    if (g_key_break_pending) {
        if (now < g_key_break_ms) return 0;
        g_key_break_pending = 0;
        if (ax) *ax = g_key_break_ax;
        return 1;
    }
    if (g_key_ev_n > 0) {
        if (g_key_ev_i >= g_key_ev_n) return 0;
        if (now < g_key_ev[g_key_ev_i].ms) return 0;
        uint16_t k = g_key_ev[g_key_ev_i].key;
        if (trace_enabled())
            trace_log("[INPUT] key %04X at %lu ms (script #%d)\n",
                      k, now, g_key_ev_i);
        g_key_ev_i++;
        return emit_key_make(k, now, ax);
    }
    if (g_key_i < g_key_n && now >= g_key_next_ms) {
        uint16_t k = g_keys[g_key_i++];
        if (trace_enabled())
            trace_log("[INPUT] key %04X at %lu ms (list #%d)\n",
                      k, now, g_key_i - 1);
        g_key_next_ms = now + (unsigned long)g_key_period;
        return emit_key_make(k, now, ax);
    }
    return 0;
}

int platform_wait_key(void)
{
    uint16_t ax;
    for (;;) {
        if (platform_next_key_event(&ax)) return (int)ax;
        if (g_cpu) {
            video_poll(g_cpu);
            platform_ui_poll(g_cpu);
        }
        platform_sleep_ms(5);
    }
}

void platform_mouse(int *x, int *y, int *buttons)
{
    parse_keys();
    int mx = g_mouse_x, my = g_mouse_y, mb = g_mouse_b;
#ifdef SIMEARTH_HAS_REAL_INPUT
    if (g_real_mouse_seen) {
        ui_mouse_next_state(&mx, &my, &mb);
    }
#endif
    int scripted_mouse = 1;
#ifdef SIMEARTH_HAS_REAL_INPUT
    if (g_real_mouse_seen) scripted_mouse = 0;
#endif
    if (g_mouse_ev_n > 0 && scripted_mouse) {
        unsigned long now = host_elapsed_ms();
        int idx = -1;
        for (int i = 0; i < g_mouse_ev_n; i++) {
            if (now >= g_mouse_ev[i].ms) {
                mx = g_mouse_ev[i].x; my = g_mouse_ev[i].y; mb = g_mouse_ev[i].buttons;
                idx = i;
            }
        }
        if (idx != g_mouse_log_idx) {
            g_mouse_log_idx = idx;
            if (idx >= 0 && trace_enabled())
                trace_log("[INPUT] mouse %d,%d buttons=%d at %lu ms (script #%d)\n",
                          mx, my, mb, now, idx);
        }
    }
    if (x) *x = mx;
    if (y) *y = my;
    if (buttons) *buttons = mb;
}

/* ---- optional interactive window ------------------------------------- */
#ifdef SIMEARTH_USE_SDL2
static uint16_t sdl_key_to_ax(SDL_Keycode sym)
{
    unsigned char ch = 0;
    unsigned scan = 0;
    if (sym == SDLK_RETURN || sym == SDLK_KP_ENTER) { scan = 0x1C; ch = 0x0D; }
    else if (sym == SDLK_ESCAPE) { scan = 0x01; ch = 0x1B; }
    else if (sym == SDLK_SPACE) { scan = 0x39; ch = 0x20; }
    else if (sym == SDLK_BACKSPACE) { scan = 0x0E; ch = 0x08; }
    else if (sym == SDLK_TAB) { scan = 0x0F; ch = 0x09; }
    else if (sym >= SDLK_a && sym <= SDLK_z) {
        int o = (int)(sym - SDLK_a);
        ch = (unsigned char)('a' + o);
        static const unsigned char scan_az[26] = {
            0x1E,0x30,0x2E,0x20,0x12,0x21,0x22,0x23,0x17,0x24,0x25,0x26,
            0x32,0x31,0x18,0x19,0x10,0x13,0x1F,0x14,0x16,0x2F,0x11,0x2D,
            0x15,0x2C
        };
        scan = scan_az[o];
    } else if (sym >= SDLK_0 && sym <= SDLK_9) {
        ch = (unsigned char)sym;
        scan = 0x0B - (unsigned)(sym - SDLK_0);
        if (sym == SDLK_0) scan = 0x0B;
        else scan = 0x02 + (unsigned)(sym - SDLK_1);
    } else if (sym >= SDLK_F1 && sym <= SDLK_F10) {
        scan = 0x3B + (unsigned)(sym - SDLK_F1);
    } else if (sym == SDLK_UP) scan = 0x48;
    else if (sym == SDLK_DOWN) scan = 0x50;
    else if (sym == SDLK_LEFT) scan = 0x4B;
    else if (sym == SDLK_RIGHT) scan = 0x4D;
    else return 0;
    return (uint16_t)((scan << 8) | ch);
}

static void sdl_update_mouse(int mx, int my, int button, int down)
{
    int ww = 1280, wh = 700;
    if (g_sdl_win) SDL_GetWindowSize(g_sdl_win, &ww, &wh);
    if (ww <= 0) ww = 1280;
    if (wh <= 0) wh = 700;
    int gx = 0, gy = 0;
    if (ui_map_client_point(mx, my, ww, wh, 640, 350, &gx, &gy))
        ui_mouse_raw(gx, gy, button, down);
}

void platform_ui_init(void)
{
    if (getenv("SIMEARTH_HEADLESS")) return;
#ifdef _WIN32
    /* Match the Win32 backend: be DPI-aware before SDL creates the window so
     * SDL_SetWindowSize() and the captured client size are physical pixels
     * and scaled displays do not bilinearly blur/expand EGA output. */
    SetProcessDPIAware();
#endif
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "[SDL] init failed: %s\n", SDL_GetError());
        return;
    }
    g_sdl_win = SDL_CreateWindow("SimEarthRecomp",
                                 SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                 1280, 700, SDL_WINDOW_RESIZABLE);
    if (!g_sdl_win) {
        fprintf(stderr, "[SDL] window failed: %s\n", SDL_GetError());
        SDL_Quit();
        return;
    }
    g_sdl_ren = SDL_CreateRenderer(g_sdl_win, -1, SDL_RENDERER_ACCELERATED);
    if (!g_sdl_ren) g_sdl_ren = SDL_CreateRenderer(g_sdl_win, -1, 0);
    if (!g_sdl_ren) {
        fprintf(stderr, "[SDL] renderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(g_sdl_win); g_sdl_win = NULL;
        SDL_Quit();
        return;
    }
    g_ui_active = 1;
}

static void sdl_present(CPU *cpu)
{
    if (!g_ui_active || !cpu || !cpu->mem) return;
    video_get_size(&g_ui_w, &g_ui_h);
    if (g_ui_w <= 0 || g_ui_h <= 0 || g_ui_w > 1024 || g_ui_h > 1024) return;
    if (g_ui_w != g_ui_video_w || g_ui_h != g_ui_video_h) {
        g_ui_video_w = g_ui_w;
        g_ui_video_h = g_ui_h;
        int cw, ch;
        ui_target_client_size(g_ui_w, g_ui_h, &cw, &ch);
        if (g_sdl_win) SDL_SetWindowSize(g_sdl_win, cw, ch);
    }
    if (!g_sdl_tex || g_sdl_tex_w != g_ui_w || g_sdl_tex_h != g_ui_h) {
        if (g_sdl_tex) SDL_DestroyTexture(g_sdl_tex);
        g_sdl_tex = SDL_CreateTexture(g_sdl_ren, SDL_PIXELFORMAT_ARGB8888,
                                      SDL_TEXTUREACCESS_STREAMING, g_ui_w, g_ui_h);
        g_sdl_tex_w = g_ui_w;
        g_sdl_tex_h = g_ui_h;
        if (!g_sdl_tex) return;
    }
    video_render_rgb(cpu, g_ui_rgb);
    size_t n = (size_t)g_ui_w * (size_t)g_ui_h;
    for (size_t i = 0; i < n; i++) {
        uint32_t r = g_ui_rgb[i * 3 + 0];
        uint32_t g = g_ui_rgb[i * 3 + 1];
        uint32_t b = g_ui_rgb[i * 3 + 2];
        g_sdl_argb[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
    }
    SDL_UpdateTexture(g_sdl_tex, NULL, g_sdl_argb, g_ui_w * 4);
    SDL_RenderClear(g_sdl_ren);
    SDL_RenderCopy(g_sdl_ren, g_sdl_tex, NULL, NULL);
    SDL_RenderPresent(g_sdl_ren);
}

void platform_ui_poll(CPU *cpu)
{
    if (!g_ui_active) return;
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        switch (ev.type) {
            case SDL_QUIT:
                g_ui_active = 0;
                sim_terminate(0);
                return;
            case SDL_KEYDOWN: {
                if (!ev.key.repeat) {
                    uint16_t ax = sdl_key_to_ax(ev.key.keysym.sym);
                    if (ax) push_raw_event(ax);
                }
                break;
            }
            case SDL_KEYUP: {
                uint16_t ax = sdl_key_to_ax(ev.key.keysym.sym);
                if (ax) push_raw_event((uint16_t)((((unsigned)((ax >> 8) | 0x80)) << 8) | 0));
                break;
            }
            case SDL_MOUSEMOTION:
                sdl_update_mouse(ev.motion.x, ev.motion.y, -1, 0);
                break;
            case SDL_MOUSEBUTTONDOWN:
            case SDL_MOUSEBUTTONUP: {
                int b = -1;
                if (ev.button.button == SDL_BUTTON_LEFT) b = 0;
                else if (ev.button.button == SDL_BUTTON_RIGHT) b = 1;
                if (b >= 0) {
                    sdl_update_mouse(ev.button.x, ev.button.y, b,
                                     ev.button.state == SDL_PRESSED);
                }
                break;
            }
            default: break;
        }
    }
    static unsigned long last_present;
    unsigned long now = host_ms();
    if (now - last_present >= 33) {
        last_present = now;
        sdl_present(cpu);
    }
}
#elif defined(_WIN32)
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
    int gx = 0, gy = 0;
    if (ui_map_client_point(hx, hy, cw, chh, 640, 350, &gx, &gy))
        ui_mouse_raw(gx, gy, set_button, down);
}

static LRESULT CALLBACK ui_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            uint16_t ax = ui_vk_to_ax(wp);
            if (ax && !(lp & (1 << 30))) push_raw_event(ax);
            return 0;
        }
        case WM_KEYUP:
        case WM_SYSKEYUP: {
            uint16_t ax = ui_vk_to_ax(wp);
            if (ax) push_raw_event((uint16_t)((((unsigned)((ax >> 8) | 0x80)) << 8) | 0));
            return 0;
        }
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
    if (g_ui_w != g_ui_video_w || g_ui_h != g_ui_video_h) {
        g_ui_video_w = g_ui_w;
        g_ui_video_h = g_ui_h;
        int cw, ch;
        ui_target_client_size(g_ui_w, g_ui_h, &cw, &ch);
        RECT wr = { 0, 0, cw, ch };
        DWORD style = (DWORD)GetWindowLongA(g_ui_hwnd, GWL_STYLE);
        DWORD exstyle = (DWORD)GetWindowLongA(g_ui_hwnd, GWL_EXSTYLE);
        AdjustWindowRectEx(&wr, style, FALSE, exstyle);
        SetWindowPos(g_ui_hwnd, NULL, 0, 0, wr.right - wr.left,
                     wr.bottom - wr.top,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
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
    /* Declare physical-pixel DPI awareness before creating the GDI window so
     * client sizes match video_get_size() at 2x on scaled displays and the
     * window is not bitmap-stretched by DWM (keeps EGA colours crisp). */
    SetProcessDPIAware();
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

static void snap_script_poll(CPU *cpu)
{
    parse_snap_script();
    if (g_snap_ev_n <= 0 || !cpu || !cpu->mem) return;
    unsigned long now = host_elapsed_ms();
    for (int i = 0; i < g_snap_ev_n; i++) {
        if (!g_snap_ev[i].done && now >= g_snap_ev[i].ms) {
            g_snap_ev[i].done = 1;
            char path[256];
            snprintf(path, sizeof path, "work/snap_%s.bmp", g_snap_ev[i].name);
            video_snapshot(cpu, path);
        }
    }
}

#ifdef _WIN32
static DWORD WINAPI tick_thread(LPVOID unused)
#else
static void *tick_thread(void *unused)
#endif
{
    (void)unused;
    for (;;) {
#ifdef _WIN32
        if (g_done) return 0;
#else
        if (g_done) return NULL;
#endif
        if (g_cpu && g_cpu->mem) {
            unsigned long t = vga_ticks();
            runtime_set_bda_ticks(g_cpu, t);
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
            snap_script_poll(g_cpu);
        }
        platform_sleep_ms(25);
    }
}

#ifdef _WIN32
static DWORD WINAPI watchdog_thread(LPVOID arg)
#else
static void *watchdog_thread(void *arg)
#endif
{
    (void)arg;
    int secs = g_watchdog_secs;
#ifdef _WIN32
    if (secs <= 0) {
        while (!g_done) platform_sleep_ms(50);
        return 0;
    }
#else
    if (secs <= 0) {
        while (!g_done) platform_sleep_ms(50);
        return NULL;
    }
#endif
    platform_sleep_ms((unsigned)secs * 1000u);
#ifdef _WIN32
    if (g_done) return 0;
#else
    if (g_done) return NULL;
#endif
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
    platform_exit_process(3);
#ifdef _WIN32
    return 0;
#else
    return NULL;
#endif
}

int main(int argc, char **argv)
{
    const char *game_dir = getenv("SIMEARTH_DIR");
    if (!game_dir || !*game_dir)
#ifdef _WIN32
        game_dir = "C:\\Users\\steph\\Documents\\emulators\\emulators\\DOS\\roms\\SimEarth";
#else
        game_dir = ".";
#endif
    const char *exe_arg = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--game-dir")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "--game-dir requires a directory argument\n");
                return 2;
            }
            game_dir = argv[++i];
        } else if (!strcmp(argv[i], "--exe")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "--exe requires a file argument\n");
                return 2;
            }
            exe_arg = argv[++i];
        }
    }
    if (!game_dir || !*game_dir) {
        fprintf(stderr, "game directory is empty; pass --game-dir <dir> or set SIMEARTH_DIR\n");
        return 2;
    }
    char exe_path[1024];
    int path_n;
    if (exe_arg) {
        path_n = snprintf(exe_path, sizeof exe_path, "%s", exe_arg);
    } else {
        char last = game_dir[strlen(game_dir) - 1];
        path_n = snprintf(exe_path, sizeof exe_path, "%s%sSIMEARTH.EXE", game_dir,
                          (last == '\\' || last == '/') ? "" :
#ifdef _WIN32
                          "\\");
#else
                          "/");
#endif
    }
    if (path_n < 0 || (size_t)path_n >= sizeof exe_path) {
        fprintf(stderr, "game directory or executable path is too long (max %u chars)\n",
                (unsigned)(sizeof exe_path - 1));
        return 2;
    }
    const char *wd = getenv("SIMEARTH_WATCHDOG");
    if (wd) g_watchdog_secs = atoi(wd);
    const char *sm = getenv("SIMEARTH_SNAP_MS");
    if (sm) g_snap_ms = atoi(sm);

    CPU cpu;
    cpu_init(&cpu);
    g_cpu = &cpu;
    if (cpu_alloc_mem(&cpu) != 0) return 1;
    ensure_work_dir();
    sim_runtime_set_game_dir(game_dir);
    video_init();
    if (sim_load_image(&cpu, exe_path) != 0) return 1;
    if (sim_validate_resources() != 0) return 1;
    platform_ui_init();
    audio_init();

    printf("booting recompiled SimEarth from entry %04X:%04X...\n", cpu.cs, cpu.ip);
    fflush(stdout);
#ifdef _WIN32
    CreateThread(NULL, 0, tick_thread, NULL, 0, NULL);
    CreateThread(NULL, 0, watchdog_thread, NULL, 0, NULL);
#else
    pthread_t th_tick, th_watch;
    pthread_create(&th_tick, NULL, tick_thread, NULL);
    pthread_create(&th_watch, NULL, watchdog_thread, NULL);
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
    audio_shutdown();

    printf("lifted entry returned (halted=%d AX=%04X SP=%04X)\n", cpu.halted, cpu.ax, cpu.sp);
    video_snapshot(&cpu, "work/exit.bmp");
    runtime_report(&cpu);
    recomp_dump_misses("work/dispatch_misses.txt");
    if (getenv("SIMEARTH_MEMDUMP")) {
        FILE *mf = fopen("work/mem.bin", "wb");
        if (mf) { fwrite(cpu.mem, 1, 0xA0000, mf); fclose(mf); }
    }
    fflush(stdout);
    return g_sim_exit_code & 0xFF;
}
