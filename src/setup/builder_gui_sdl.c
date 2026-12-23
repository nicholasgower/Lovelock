/*
 * builder_gui_sdl.c - SDL2 backend for the graphical Lovelock builder.
 *
 * Links the static SDL2 of the release payload, which opens the X11 libraries at
 * run time (scripts/build_sdl_linux.py).  SDL_VIDEODRIVER=dummy works for
 * headless scripted tests.  Presents the 640x400 framebuffer via a
 * streaming ARGB8888 texture with nearest-neighbour integer scaling and
 * provides POSIX folder pickers (zenity/kdialog), pthreads and a mutex.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include <SDL.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "builder.h"
#include "builder_gui.h"
#include "../recomp/platform/sdl_video_start.h"

static SDL_Window *g_win;
static SDL_Renderer *g_ren;
static SDL_Texture *g_tex;
static int g_hidden_mode;
static int g_visible = 1;
static int g_close_requested;

#define SDL_EVENT_QUEUE 64
static PlatEvent g_events[SDL_EVENT_QUEUE];
static int g_event_head, g_event_tail;

static void push_event(const PlatEvent *ev)
{
    int next = (g_event_tail + 1) % SDL_EVENT_QUEUE;
    if (next == g_event_head) return;
    g_events[g_event_tail] = *ev;
    g_event_tail = next;
}

static int pop_event(PlatEvent *ev)
{
    if (g_event_head == g_event_tail) return 0;
    *ev = g_events[g_event_head];
    g_event_head = (g_event_head + 1) % SDL_EVENT_QUEUE;
    return 1;
}

static int map_mouse(int wx, int wy, int *lx, int *ly)
{
    int ww = 0, wh = 0;
    if (g_win) SDL_GetWindowSize(g_win, &ww, &wh);
    return gui_map_point(wx, wy, ww, wh, lx, ly);
}

static int sdl_key_code(SDL_Keycode sym)
{
    switch (sym) {
    case SDLK_LEFT: return PLAT_KEY_LEFT;
    case SDLK_RIGHT: return PLAT_KEY_RIGHT;
    case SDLK_UP: return PLAT_KEY_UP;
    case SDLK_DOWN: return PLAT_KEY_DOWN;
    case SDLK_HOME: return PLAT_KEY_HOME;
    case SDLK_END: return PLAT_KEY_END;
    case SDLK_BACKSPACE: return PLAT_KEY_BACKSPACE;
    case SDLK_DELETE: return PLAT_KEY_DELETE;
    case SDLK_RETURN:
    case SDLK_KP_ENTER: return PLAT_KEY_ENTER;
    case SDLK_ESCAPE: return PLAT_KEY_ESCAPE;
    case SDLK_TAB: return PLAT_KEY_TAB;
    case SDLK_PAGEUP: return PLAT_KEY_PAGEUP;
    case SDLK_PAGEDOWN: return PLAT_KEY_PAGEDOWN;
    default: return PLAT_KEY_NONE;
    }
}

static int find_path_tool(const char *name, char *out, size_t outsz);
static int run_pick_tool(char *const argv[], char *out, size_t outsz, int *code);

/* Started from a desktop icon, stderr goes nowhere, so also try the dialog
 * tools: they can work where SDL cannot, for example on Wayland without X11. */
static void report_no_window(void)
{
    char msg[600], tool[1024], out[64];
    int code;
    snprintf(msg, sizeof msg, "Cannot open the Lovelock builder window: %s\n%s",
             SDL_GetError(), SDL_VIDEO_HELP);
    fprintf(stderr, "error: %s\n", msg);
    if (g_hidden_mode || isatty(STDERR_FILENO)) return;
    if (find_path_tool("zenity", tool, sizeof tool)) {
        char *argv[] = {tool, "--error", "--no-markup", "--text", msg, NULL};
        if (run_pick_tool(argv, out, sizeof out, &code) && code == 0) return;
    }
    if (find_path_tool("kdialog", tool, sizeof tool)) {
        char *argv[] = {tool, "--error", msg, NULL};
        run_pick_tool(argv, out, sizeof out, &code);
    }
}

int plat_init(const char *title, int hidden)
{
    g_hidden_mode = hidden ? 1 : 0;
    g_close_requested = 0;
    g_visible = !g_hidden_mode;
    g_event_head = g_event_tail = 0;
    SDL_SetMainReady();
    if (sdl_video_start() != 0) {
        report_no_window();
        return -1;
    }
    int scale = 2;
    SDL_DisplayMode dm;
    if (SDL_GetCurrentDisplayMode(0, &dm) == 0) {
        int avail_w = dm.w - 64;
        int avail_h = dm.h - 96;
        while (scale > 1 &&
               (GUI_W * scale > avail_w || GUI_H * scale > avail_h))
            scale--;
        if (GUI_W * scale > avail_w || GUI_H * scale > avail_h) scale = 1;
    }
    Uint32 flags = SDL_WINDOW_RESIZABLE;
    if (g_hidden_mode) flags |= SDL_WINDOW_HIDDEN;
    else flags |= SDL_WINDOW_SHOWN;
    g_win = SDL_CreateWindow(title ? title : "Lovelock Builder",
                             SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                             GUI_W * scale, GUI_H * scale, flags);
    if (!g_win) {
        report_no_window();
        SDL_Quit();
        return -1;
    }
    SDL_SetWindowMinimumSize(g_win, GUI_W, GUI_H);
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
    g_ren = SDL_CreateRenderer(g_win, -1, SDL_RENDERER_ACCELERATED);
    if (!g_ren) g_ren = SDL_CreateRenderer(g_win, -1, SDL_RENDERER_SOFTWARE);
    if (!g_ren) g_ren = SDL_CreateRenderer(g_win, -1, 0);
    if (!g_ren) {
        fprintf(stderr, "error: cannot create builder renderer: %s\n",
                SDL_GetError());
        SDL_DestroyWindow(g_win);
        g_win = NULL;
        SDL_Quit();
        return -1;
    }
    g_tex = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_ARGB8888,
                              SDL_TEXTUREACCESS_STREAMING, GUI_W, GUI_H);
    if (!g_tex) {
        fprintf(stderr, "error: cannot create builder texture: %s\n",
                SDL_GetError());
        SDL_DestroyRenderer(g_ren);
        SDL_DestroyWindow(g_win);
        g_ren = NULL;
        g_win = NULL;
        SDL_Quit();
        return -1;
    }
    SDL_SetTextureBlendMode(g_tex, SDL_BLENDMODE_NONE);
    SDL_StartTextInput();
    if (!g_hidden_mode) SDL_ShowWindow(g_win);
    return 0;
}

void plat_shutdown(void)
{
    SDL_StopTextInput();
    if (g_tex) { SDL_DestroyTexture(g_tex); g_tex = NULL; }
    if (g_ren) { SDL_DestroyRenderer(g_ren); g_ren = NULL; }
    if (g_win) { SDL_DestroyWindow(g_win); g_win = NULL; }
    SDL_Quit();
}

void plat_present(const uint32_t *fb, int w, int h)
{
    if (g_hidden_mode || !g_visible || !g_ren || !g_tex) return;
    SDL_UpdateTexture(g_tex, NULL, fb, w * 4);
    SDL_SetRenderDrawColor(g_ren, 0, 0, 0, 255);
    SDL_RenderClear(g_ren);
    int ww = 0, wh = 0;
    SDL_GetWindowSize(g_win, &ww, &wh);
    int ox, oy, scale;
    gui_calc_viewport(ww, wh, &ox, &oy, &scale);
    SDL_Rect dst = {ox, oy, GUI_W * scale, GUI_H * scale};
    SDL_RenderCopy(g_ren, g_tex, NULL, &dst);
    SDL_RenderPresent(g_ren);
}

void plat_set_visible(int visible)
{
    if (g_hidden_mode || !g_win) return;
    if (visible) {
        SDL_ShowWindow(g_win);
        SDL_RaiseWindow(g_win);
    } else {
        SDL_HideWindow(g_win);
    }
    g_visible = visible ? 1 : 0;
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
    SDL_Event sev;
    if (timeout_ms > 0) {
        if (SDL_WaitEventTimeout(&sev, timeout_ms) == 0) {
            if (pop_event(ev)) return 1;
            if (g_close_requested) {
                g_close_requested = 0;
                memset(ev, 0, sizeof *ev);
                ev->type = PLAT_EV_QUIT;
                return 1;
            }
            return 0;
        }
    } else {
        if (SDL_PollEvent(&sev) == 0) return 0;
    }
    for (;;) {
        PlatEvent out;
        memset(&out, 0, sizeof out);
        int produced = 0;
        switch (sev.type) {
        case SDL_QUIT:
            g_close_requested = 1;
            break;
        case SDL_WINDOWEVENT:
            if (sev.window.event == SDL_WINDOWEVENT_CLOSE) {
                g_close_requested = 1;
            } else if (sev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
                       sev.window.event == SDL_WINDOWEVENT_RESIZED ||
                       sev.window.event == SDL_WINDOWEVENT_RESTORED ||
                       sev.window.event == SDL_WINDOWEVENT_EXPOSED ||
                       sev.window.event == SDL_WINDOWEVENT_SHOWN) {
                out.type = PLAT_EV_REDRAW;
                produced = 1;
            }
            break;
        case SDL_MOUSEMOTION: {
            out.type = PLAT_EV_MOUSE_MOVE;
            if (!map_mouse(sev.motion.x, sev.motion.y, &out.x, &out.y)) {
                out.x = -1;
                out.y = -1;
            }
            produced = 1;
            break;
        }
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
            if (sev.button.button == SDL_BUTTON_LEFT) {
                out.type = sev.type == SDL_MOUSEBUTTONDOWN
                               ? PLAT_EV_MOUSE_DOWN : PLAT_EV_MOUSE_UP;
                out.button = 1;
                if (!map_mouse(sev.button.x, sev.button.y, &out.x, &out.y)) {
                    out.x = -1;
                    out.y = -1;
                }
                produced = 1;
            }
            break;
        case SDL_MOUSEWHEEL: {
            out.type = PLAT_EV_WHEEL;
            int mx = 0, my = 0;
            SDL_GetMouseState(&mx, &my);
            if (!map_mouse(mx, my, &out.x, &out.y)) {
                out.x = -1;
                out.y = -1;
            }
            out.wheel = sev.wheel.y > 0 ? 1 : (sev.wheel.y < 0 ? -1 : 0);
            produced = 1;
            break;
        }
        case SDL_KEYDOWN: {
            int key = sdl_key_code(sev.key.keysym.sym);
            if (key != PLAT_KEY_NONE) {
                out.type = PLAT_EV_KEY;
                out.key = key;
                out.shift = (sev.key.keysym.mod & KMOD_SHIFT) != 0;
                out.ctrl = (sev.key.keysym.mod & KMOD_CTRL) != 0;
                produced = 1;
            }
            break;
        }
        case SDL_TEXTINPUT: {
            const char *txt = sev.text.text;
            size_t len = strlen(txt);
            size_t first = len < 7 ? len : 7;
            out.type = PLAT_EV_TEXT;
            out.text_len = (int)first;
            memcpy(out.text, txt, first);
            produced = 1;
            if (len > first) {
                for (size_t pos = first; pos < len; pos += 7) {
                    size_t take = len - pos < 7 ? len - pos : 7;
                    PlatEvent extra;
                    memset(&extra, 0, sizeof extra);
                    extra.type = PLAT_EV_TEXT;
                    extra.text_len = (int)take;
                    memcpy(extra.text, txt + pos, take);
                    push_event(&extra);
                }
            }
            break;
        }
        default:
            break;
        }
        if (g_close_requested) {
            g_close_requested = 0;
            memset(ev, 0, sizeof *ev);
            ev->type = PLAT_EV_QUIT;
            return 1;
        }
        if (produced) {
            *ev = out;
            return 1;
        }
        if (SDL_PollEvent(&sev) == 0) break;
    }
    return 0;
}

static int find_path_tool(const char *name, char *out, size_t outsz)
{
    const char *path = getenv("PATH");
    if (!path || !*path) return 0;
    const char *p = path;
    while (*p) {
        const char *end = strchr(p, ':');
        size_t n = end ? (size_t)(end - p) : strlen(p);
        if (n == 0) {
            snprintf(out, outsz, "./%s", name);
        } else if (n + 1 + strlen(name) + 1 < outsz) {
            memcpy(out, p, n);
            out[n] = '/';
            strcpy(out + n + 1, name);
        } else {
            out[0] = '\0';
        }
        if (out[0] && access(out, X_OK) == 0) {
            struct stat st;
            if (stat(out, &st) == 0 && S_ISREG(st.st_mode)) return 1;
        }
        if (!end) break;
        p = end + 1;
    }
    return 0;
}

static int run_pick_tool(char *const argv[], char *out, size_t outsz, int *code)
{
    int fds[2];
    if (pipe(fds) != 0) return 0;
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return 0;
    }
    if (pid == 0) {
        close(fds[0]);
        dup2(fds[1], STDOUT_FILENO);
        close(fds[1]);
        int dn = open("/dev/null", O_WRONLY);
        if (dn >= 0) {
            dup2(dn, STDERR_FILENO);
            close(dn);
        }
        setenv("GTK_USE_PORTAL", "1", 0);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(fds[1]);
    size_t pos = 0;
    char buf[256];
    ssize_t n;
    while ((n = read(fds[0], buf, sizeof buf)) > 0) {
        if (pos + 1 < outsz) {
            size_t take = (size_t)n;
            if (pos + take >= outsz) take = outsz - 1 - pos;
            memcpy(out + pos, buf, take);
            pos += take;
        }
    }
    close(fds[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) break;
    }
    if (WIFEXITED(status)) *code = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) *code = 128 + WTERMSIG(status);
    else *code = 1;
    out[pos] = '\0';
    while (pos > 0 && (out[pos - 1] == '\n' || out[pos - 1] == '\r' ||
                       out[pos - 1] == ' ' || out[pos - 1] == '\t'))
        out[--pos] = '\0';
    return 1;
}

int plat_pick_folder(const char *title, const char *initial,
                     char *out, size_t outsz)
{
    if (g_hidden_mode) return -1;
    char zenity[1024], kdialog[1024];
    int have_zenity = find_path_tool("zenity", zenity, sizeof zenity);
    int have_kdialog = find_path_tool("kdialog", kdialog, sizeof kdialog);
    if (!have_zenity && !have_kdialog) return -1;
    const char *ttl = title ? title : "Choose folder";
    struct stat st;
    int have_initial = initial && *initial && stat(initial, &st) == 0 &&
                       S_ISDIR(st.st_mode);
    if (have_zenity) {
        char title_arg[300], file_arg[BUILDER_PATH_MAX + 32];
        char *argv[12];
        int ai = 0;
        argv[ai++] = zenity;
        argv[ai++] = "--file-selection";
        argv[ai++] = "--directory";
        snprintf(title_arg, sizeof title_arg, "--title=%s", ttl);
        argv[ai++] = title_arg;
        if (have_initial) {
            snprintf(file_arg, sizeof file_arg, "--filename=%s/", initial);
            argv[ai++] = file_arg;
        }
        argv[ai] = NULL;
        int code = 1;
        out[0] = '\0';
        if (run_pick_tool(argv, out, outsz, &code)) {
            if (code == 127) {
                have_zenity = 0;
            } else if (code == 0 && out[0]) {
                return 1;
            } else {
                return 0;
            }
        }
    }
    if (have_kdialog) {
        char *argv[12];
        int ai = 0;
        argv[ai++] = kdialog;
        argv[ai++] = "--title";
        argv[ai++] = (char *)ttl;
        argv[ai++] = "--getexistingdirectory";
        if (have_initial) argv[ai++] = (char *)initial;
        argv[ai] = NULL;
        int code = 1;
        out[0] = '\0';
        if (run_pick_tool(argv, out, outsz, &code)) {
            if (code == 127) return -1;
            if (code == 0 && out[0]) return 1;
            return 0;
        }
    }
    return -1;
}

uint64_t plat_ticks_ms(void)
{
    return (uint64_t)SDL_GetTicks64();
}

void plat_sleep_ms(int ms)
{
    if (ms > 0) SDL_Delay((Uint32)ms);
}

PlatMutex plat_mutex_create(void)
{
    pthread_mutex_t *m = (pthread_mutex_t *)malloc(sizeof *m);
    if (!m) return NULL;
    if (pthread_mutex_init(m, NULL) != 0) {
        free(m);
        return NULL;
    }
    return (PlatMutex)m;
}

void plat_mutex_destroy(PlatMutex m)
{
    if (!m) return;
    pthread_mutex_destroy((pthread_mutex_t *)m);
    free(m);
}

void plat_mutex_lock(PlatMutex m)
{
    if (m) pthread_mutex_lock((pthread_mutex_t *)m);
}

void plat_mutex_unlock(PlatMutex m)
{
    if (m) pthread_mutex_unlock((pthread_mutex_t *)m);
}

typedef struct SdlThreadWrap {
    void (*fn)(void *);
    void *arg;
} SdlThreadWrap;

static void *sdl_thread_entry(void *param)
{
    SdlThreadWrap w = *(SdlThreadWrap *)param;
    free(param);
    w.fn(w.arg);
    return NULL;
}

PlatThread plat_thread_start(void (*fn)(void *), void *arg)
{
    SdlThreadWrap *w = (SdlThreadWrap *)malloc(sizeof *w);
    pthread_t *t = (pthread_t *)malloc(sizeof *t);
    if (!w || !t) {
        free(w);
        free(t);
        return NULL;
    }
    w->fn = fn;
    w->arg = arg;
    if (pthread_create(t, NULL, sdl_thread_entry, w) != 0) {
        free(w);
        free(t);
        return NULL;
    }
    return (PlatThread)t;
}

void plat_thread_wait(PlatThread t)
{
    if (!t) return;
    pthread_join(*(pthread_t *)t, NULL);
    free(t);
}
