/*
 * main.c - Lovelock boot harness.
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
#include "recomp/enhancements.h"
#include "recomp/crash_report.h"
#include "recomp/file_dialog.h"
#include "recomp/ui_geometry.h"
#include "recomp/keymap.h"
#include "recomp/host_ui.h"
#include "recomp/host/guide_panel.h"
#include "recomp/host/host_actions.h"
#include "recomp/audio_mixer.h"
#include "recomp/audio_output.h"
#include "recomp/host/host_clipboard.h"
#include "recomp/host/page_reference.h"
#include "recomp/host/page_shortcuts.h"
#include "recomp/host/assist.h"
#include "recomp/host/page_assist.h"
#include "recomp/host/page_audio.h"
#include "recomp/host/reference_entries.h"
#include "recomp/host/screenshot.h"
#include "recomp/host/host_path.h"
#include "recomp/host/save_txn.h"
#include "recomp/host/guest_command.h"
#include "recomp/host/guest_speed.h"
#include "recomp/host/input_assist.h"
#include "recomp/host/pointer_aid.h"
#include "recomp/host/pointer_motion.h"
#include "recomp/host/guest_state.h"
#include "recomp/host/host_motion.h"
#include "recomp/host/host_osd.h"
#include "recomp/host/host_text.h"
#include "recomp/host/host_theme.h"
#include "recomp/host/autosave.h"
#include "recomp/host/host_speech.h"
#include "recomp/host/save_retention.h"
#include "recomp/host/save_service.h"
#include "recomp/host/speech_out.h"
#include "recomp/host/save_txn.h"
#include "recomp/host/save_ui.h"
#include "recomp/host/script_clock.h"
#include "recomp/host/map_inspector.h"
#include "recomp/host/map_undo.h"
#include "recomp/host/guest_wheel.h"
#include "recomp/host/host_gamepad.h"
#include "recomp/host/host_pointer.h"
#include "recomp/host/guest_windows.h"
#include "recomp/host/guide_cards.h"
#include "recomp/host/guide_checklist.h"
#include "recomp/host/guide_goals.h"
#include "recomp/host/guide_seen.h"
#include "recomp/host/page_packs.h"
#include "recomp/host/page_profiles.h"
#include "recomp/host/window_title.h"
#include "recomp/host/window_place.h"
#include "recomp/host/host_dpi.h"
#include "recomp/host/window_size.h"
#include "recomp/platform/win_dpi.h"
#include "recomp/platform/win_icon.h"
#include "recomp/host/host_present.h"
#include "recomp/host/page_dashboard.h"
#include "recomp/host/page_bundle.h"
#include "recomp/host/page_events.h"
#include "recomp/host/page_saves.h"
#include "recomp/host/page_mapview.h"
#include "recomp/host/page_hub.h"
#include "recomp/host/page_recents.h"
#include "recomp/host/recents.h"
#include "recomp/host/open_request.h"
#include "recomp/host/open_handoff.h"
#include "recomp/host/file_assoc.h"
#include "recomp/host/win_drop.h"
#include "recomp/host/export_file.h"
#include "recomp/host/game_files.h"
#include "recomp/host/host_dirs.h"
#include "recomp/host/host_error.h"
#include "recomp/host/page_error.h"
#include "recomp/host/page_setup.h"
#include "recomp/host/save_bundle.h"
#include "recomp/host/save_import.h"
#include "recomp/host/page_recover.h"
#include "recomp/host/save_recover.h"
#include "recomp/host/save_paths.h"
#include "recomp/host/preboot.h"
#include "recomp/host/win_args.h"
#include "recomp/host/resource.h"
#include "recomp/gen/recomp_all.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#include <direct.h>
#include <process.h>
#else
#include <pthread.h>
#include <unistd.h>
#include <sys/stat.h>
#include <dirent.h>
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#ifdef LOVELOCK_MAC_APP
#include "recomp/host/mac_app.h"
#endif
#ifdef SIMEARTH_USE_SDL2
#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include <SDL.h>
#include <SDL_syswm.h>
#include "recomp/host/app_icon.h"
#include "recomp/host/sdl_gamepad.h"
#include "recomp/platform/sdl_video_start.h"
#endif
#ifdef __WIIU__
#include <whb/sdcard.h>
#endif

static void wall_sleep_ms(unsigned ms)
{
#ifdef _WIN32
    Sleep((DWORD)ms);
#elif defined(__WIIU__)
    SDL_Delay((Uint32)ms);
#else
    usleep(ms * 1000u);
#endif
}

void platform_sleep_ms(unsigned ms)
{
    if (runtime_vclock_active()) runtime_vclock_sleep(ms);
    else wall_sleep_ms(ms);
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

/* ---- host-only options and preferences --------------------------------
 * Host presentation/feature controls only: never write SIMEARTH.CFG or any
 * file in the game directory, and keep the default (no options/prefs) path
 * identical to the authentic 2x/1x windowed behavior. */
#ifndef SIMEARTH_VERSION
#define SIMEARTH_VERSION "0.7.0"
#endif

static enum HostScaleMode g_host_scale_mode = HOST_SCALE_AUTO;
static int g_host_fullscreen_start = 0;

/* Host screenshot actions: F12, Ctrl+F12 and Shift+F12. */
enum UiShotAction { UI_SHOT_NONE = 0, UI_SHOT_SAVE, UI_SHOT_COPY, UI_SHOT_REVEAL };
static enum UiShotAction g_ui_screenshot_req = UI_SHOT_NONE;
#define UI_ACTION_REFERENCE "reference"     /* as in g_ui_actions */
#define UI_ACTION_SPEECH "speech"
#define UI_ACTION_SPEECH_READ "speech_read"
#define UI_ACTION_SETTINGS "settings"
static const char *g_ui_page_req;       /* page a shortcut wants to open */
static ScreenshotFormat g_host_screenshot_format = SCREENSHOT_PNG;

enum HostSoundMode {
    HOST_SOUND_AUTO = 0,   /* default: upgrade original Sound Mode I to AdLib A */
    HOST_SOUND_CONFIG,     /* honor SIMEARTH.CFG verbatim */
    HOST_SOUND_FORCE       /* force sound_letter (N/A/B/C/I/T) */
};

/* Guest Sound Mode letter for each choice of the sound setting. */
static const char g_sound_letters[] = {
    'A' /* auto */, 'A' /* config */, 'A', 'B', 'I', 'C', 'T', 'N'
};

static HostSettings g_host_settings;
static struct KeyMap g_host_keymap;

static int host_str_eq_ci(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return 0;
        a++;
        b++;
    }
    return *a == 0 && *b == 0;
}

/* "auto", "config" or the forced Sound Mode letter. */
static const char *host_sound_name(int choice, char buf[2])
{
    if (choice == HOST_SOUND_AUTO) return "auto";
    if (choice == HOST_SOUND_CONFIG) return "config";
    buf[0] = g_sound_letters[choice];
    buf[1] = '\0';
    return buf;
}

static int host_chdir(const char *path)
{
#ifdef _WIN32
    return _chdir(path);
#else
    return chdir(path);
#endif
}

static int host_getcwd_buf(char *out, size_t outsz)
{
    if (!out || !outsz) return -1;
#ifdef _WIN32
    return _getcwd(out, (int)outsz) ? 0 : -1;
#else
    return getcwd(out, outsz) ? 0 : -1;
#endif
}

/* ---- hard-restart (self-relaunch) state ------------------------------- */
/* The runtime has extensive static state, so Restart game self-relaunches
 * the executable with the original argv from the original startup cwd after
 * a clean shutdown.  host_settings_restore_env() first puts back the
 * environment variables this process exported from CLI/prefs, so the child
 * re-reads the saved host prefs with the normal precedence. */
static int g_restart_pending;
static int g_restart_argc;
static char **g_restart_argv;
static char g_restart_cwd[1024];
/* argv entries that are the --safe-mode option point here, so a restart can
 * leave them out and keep an option value spelled the same. */
static char g_safe_mode_arg[] = "--safe-mode";

/* Restart game after a saved reset: the original argv without --safe-mode. */
static void host_restart_leave_safe_mode(void)
{
    int n = 0;
    for (int i = 0; i < g_restart_argc; i++)
        if (g_restart_argv[i] != g_safe_mode_arg)
            g_restart_argv[n++] = g_restart_argv[i];
    g_restart_argv[n] = NULL;
    g_restart_argc = n;
}

/* The restart must not see the game folder or EXE named outside the prefs. */
static int g_restart_drop_game;

/* Change the arguments of the restart: add --safe-mode first, where no option
 * can take it for its value, or leave out settings. */
enum { RESTART_DROP_GAME = 1, RESTART_DROP_KEYMAP = 2 };

static int restart_drops(int what, int id)
{
    if (id == HOST_UI_SET_GAME_DIR || id == HOST_UI_SET_EXE) return what & RESTART_DROP_GAME;
    return id == HOST_UI_SET_KEYMAP ? what & RESTART_DROP_KEYMAP : 0;
}

static int host_restart_edit_args(int add_safe_mode, int what)
{
    char **v = (char **)calloc((size_t)g_restart_argc + 2, sizeof *v);
    int n = 0;
    if (!v || g_restart_argc < 1) { free(v); return -1; }
    v[n++] = g_restart_argv[0];
    if (add_safe_mode) v[n++] = g_safe_mode_arg;
    for (int i = 1; i < g_restart_argc; i++) {
        char *arg = g_restart_argv[i];
        const char *iv = NULL;
        int drop = 0;
        for (int id = 0; id < HOST_UI_SET_COUNT; id++)
            if (restart_drops(what, id) && host_setting(id)->cli_value &&
                host_opt_match(arg, host_setting(id)->cli_value, &iv)) drop = 1;
        int pair = i + 1 < g_restart_argc &&
            (host_settings_arg_takes_value(arg) || !strcmp(arg, "--prefs") ||
             !strcmp(arg, "--data-dir"));
        if (!drop) v[n++] = arg;
        if (pair) {
            i++;
            if (!drop) v[n++] = g_restart_argv[i];
        }
    }
    g_restart_argv = v;         /* kept until the process ends */
    g_restart_argc = n;
    if (what & RESTART_DROP_GAME) g_restart_drop_game = 1;
    return 0;
}

static int host_self_exe_path(char *out, size_t outsz)
{
    if (!out || outsz < 2) return -1;
#ifdef _WIN32
    DWORD n = GetModuleFileNameA(NULL, out, (DWORD)outsz);
    if (n == 0 || n >= (DWORD)outsz) return -1;
    return 0;
#elif defined(__WIIU__)
    /* Wii U title relaunch uses the ProcUI/title launch path, not exec. */
    (void)out;
    return -1;
#elif defined(__APPLE__)
    uint32_t size = (uint32_t)outsz;
    return _NSGetExecutablePath(out, &size) == 0 ? 0 : -1;
#else
    ssize_t n = readlink("/proc/self/exe", out, outsz - 1);
    if (n > 0) {
        out[n] = '\0';
        return 0;
    }
    if (!g_restart_argv || !g_restart_argv[0] || !g_restart_argv[0][0])
        return -1;
    snprintf(out, outsz, "%s", g_restart_argv[0]);
    return 0;
#endif
}

/* The copy that the restarted program loads: save_recover_name(). */
static char g_restart_recover[300];

/* Spawn the replacement process with original argv and startup cwd.  The
 * caller has already shut down guest/audio/resources and flushed output. */
static int host_restart_spawn(char *err, size_t errsz)
{
    if (err && errsz) err[0] = '\0';
#ifdef __WIIU__
    /* A WUHB/RPX cannot exec a replacement image; return to the Wii U menu
     * (or leave SDL's ProcUI SDL_QUIT path) instead. */
    if (err && errsz) snprintf(err, errsz, "restart is not supported on Wii U");
    return -1;
#endif
    if (!g_restart_argv || g_restart_argc <= 0 || !g_restart_argv[0]) {
        if (err && errsz) snprintf(err, errsz, "missing original argv");
        return -1;
    }
    host_settings_restore_env();
    /* Scripted overlay test input is one-shot across a restart. */
    (void)host_env_set("SIMEARTH_UI_SCRIPT", NULL);
    /* Tests can give the restarted program a script of its own. */
    char next[512] = "";
    const char *script = getenv("SIMEARTH_PREBOOT_SCRIPT_RESTART");
    if (script) snprintf(next, sizeof next, "%s", script);
    (void)host_env_set("SIMEARTH_PREBOOT_SCRIPT", next[0] ? next : NULL);
    (void)host_env_set("SIMEARTH_PREBOOT_SCRIPT_RESTART", NULL);
    (void)host_env_set("SIMEARTH_DISPLAY_FAULT", NULL);
    (void)host_env_set("SIMEARTH_SAVE_DIR_FAULT", NULL);
    (void)host_env_set("SIMEARTH_RECOVER", g_restart_recover[0] ? g_restart_recover : NULL);
    if (g_restart_drop_game)
        (void)host_env_set(host_setting(HOST_UI_SET_GAME_DIR)->env, NULL);
    if (g_restart_cwd[0] && host_chdir(g_restart_cwd) != 0) {
        if (err && errsz)
            snprintf(err, errsz, "cannot restore cwd '%s': %s",
                     g_restart_cwd, strerror(errno));
        return -1;
    }
    char exe[1024];
    if (host_self_exe_path(exe, sizeof exe) != 0) {
        if (err && errsz) snprintf(err, errsz, "cannot resolve executable path");
        return -1;
    }
    fflush(NULL);
#ifdef _WIN32
    char **quoted = (char **)calloc((size_t)g_restart_argc + 1, sizeof *quoted);
    int ready = quoted != NULL;
    for (int i = 0; ready && i < g_restart_argc; i++)
        ready = (quoted[i] = host_quote_win_arg(g_restart_argv[i])) != NULL;
    errno = ENOMEM;
    intptr_t rc = ready ? _spawnv(_P_NOWAIT, exe, (const char *const *)quoted) : -1;
    int spawn_errno = errno;
    for (int i = 0; quoted && i < g_restart_argc; i++) free(quoted[i]);
    free(quoted);
    errno = spawn_errno;
    if (rc == -1) {
        if (err && errsz)
            snprintf(err, errsz, "cannot launch '%s': %s", exe, strerror(errno));
        return -1;
    }
    return 0;
#elif defined(__WIIU__)
    return -1;
#else
    pid_t pid = fork();
    if (pid < 0) {
        if (err && errsz)
            snprintf(err, errsz, "cannot fork: %s", strerror(errno));
        return -1;
    }
    if (pid == 0) {
        if (g_restart_cwd[0] && chdir(g_restart_cwd) != 0) _exit(127);
        execv(exe, g_restart_argv);
        _exit(127);
    }
    return 0;
#endif
}

/* Resolve a game file name in dir without depending on filesystem case
 * sensitivity (DOS dumps occur in both all-caps and all-lowercase forms). */
static int host_find_file_ci(const char *dir, const char *wanted,
                             char *out_name, size_t outsz)
{
    if (!dir || !*dir || !wanted || !*wanted) return -1;
#ifdef _WIN32
    char pattern[1024], full[1024];
    if (snprintf(pattern, sizeof pattern, "%s/*", dir) >= (int)sizeof pattern) return -1;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return -1;
    int found = 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (!host_str_eq_ci(fd.cFileName, wanted)) continue;
        if (snprintf(full, sizeof full, "%s/%s", dir, fd.cFileName) < (int)sizeof full) {
            snprintf(out_name, outsz, "%s", full);
            found = 1;
        }
        break;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return found ? 0 : -1;
#else
    DIR *d = opendir(dir);
    if (!d) return -1;
    struct dirent *de;
    int found = 0;
    while ((de = readdir(d)) != NULL) {
        if (!host_str_eq_ci(de->d_name, wanted)) continue;
        char full[1024];
        if (snprintf(full, sizeof full, "%s/%s", dir, de->d_name) < (int)sizeof full) {
            snprintf(out_name, outsz, "%s", full);
            found = 1;
        }
        break;
    }
    closedir(d);
    return found ? 0 : -1;
#endif
}

/* Resolve an existing/soon-to-exist path against the starting cwd.  Used
 * before --data-dir changes cwd so relative CLI prefs/keymap/game paths keep
 * pointing at the same places. */
static int host_make_abs(const char *path, char *out, size_t outsz)
{
    if (!path || !*path) return -1;
#ifdef _WIN32
    return _fullpath(out, path, outsz) ? 0 : -1;
#else
#ifdef __WIIU__
    /* Accept both POSIX mounts (/vol/...) and Cafe filesystem prefixes
     * (fs:/vol/...) as absolute Wii U paths. */
    if (path[0] == '/' || (path[0] && path[1] && path[2] == ':')) {
        if (snprintf(out, outsz, "%s", path) >= (int)outsz) return -1;
        return 0;
    }
#endif
    if (path[0] == '/') {
        if (snprintf(out, outsz, "%s", path) >= (int)outsz) return -1;
        return 0;
    }
    char cwd[1024];
    if (!getcwd(cwd, sizeof cwd)) return -1;
    if (snprintf(out, outsz, "%s/%s", cwd, path) >= (int)outsz) return -1;
    return 0;
#endif
}

static void host_default_prefs_path(char *out, size_t outsz)
{
    out[0] = '\0';
#ifdef _WIN32
    const char *base = getenv("APPDATA");
    if (base && *base) {
        snprintf(out, outsz, "%s\\Lovelock\\host.ini", base);
        return;
    }
    base = getenv("USERPROFILE");
    if (base && *base) {
        snprintf(out, outsz, "%s\\.config\\lovelock\\host.ini", base);
        return;
    }
#elif defined(__WIIU__)
    snprintf(out, outsz, "/vol/external01/wiiu/apps/lovelock/host.ini");
#else
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg) {
        snprintf(out, outsz, "%s/lovelock/host.ini", xdg);
        return;
    }
    const char *home = getenv("HOME");
    if (home && *home) {
        snprintf(out, outsz, "%s/.config/lovelock/host.ini", home);
        return;
    }
#endif
    /* No safe per-user location: read no prefs rather than touching cwd/game. */
}

/* Check that a directory exists (creating it) and accepts a small probe
 * file.  Used by the Wii U default data-root probe. */
static int host_dir_writable(const char *path)
{
    if (!path || !*path) return 0;
    if (host_mkdir_p(path) != 0) return 0;
    char probe[1200];
    if (snprintf(probe, sizeof probe, "%s/.lovelock_write_test", path) >=
        (int)sizeof probe)
        return 0;
    FILE *f = fopen(probe, "wb");
    if (!f) return 0;
    fputc('x', f);
    fclose(f);
    remove(probe);
    return 1;
}

static char g_host_log_path[1200];

static void host_log_line(const char *fmt, ...)
{
    if (!g_host_log_path[0]) return;
    FILE *f = fopen(g_host_log_path, "ab");
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fclose(f);
}

/* Create a missing prefs file (and its parent folder) with a valid default
 * template.  Generation is best-effort: an unwritable location must not stop
 * the game from booting, and an existing file is never overwritten. */
static void host_write_default_prefs(const char *path)
{
    if (!path || !*path) return;
    errno = 0;
    FILE *f = fopen(path, "rb");
    if (f) {
        fclose(f);
        return;
    }
    if (errno != ENOENT && errno != ENOTDIR) return;
    char parent[1024];
    snprintf(parent, sizeof parent, "%s", path);
    char *sep = NULL;
    for (char *p = parent; *p; p++)
        if (*p == '/' || *p == '\\') sep = p;
    if (sep && sep != parent) {
        *sep = '\0';
        (void)host_mkdir_p(parent);
    }
    char err[1200];
    (void)host_prefs_create_default(path, err, sizeof err);
}

extern void runtime_report(CPU *cpu);
extern void fn_2A0EF(CPU *cpu);
extern void sim_set_exit_jmp(jmp_buf *jb);

struct GuestRunCtx {
    CPU *cpu;
    jmp_buf *exit_buf;
    int terminated;
};

/* Runs the lifted guest inside crash_report_run_guarded().  sim_terminate()
 * longjmps back to exit_buf for clean/nonzero DOS termination; host faults are
 * recovered by the outer SEH/signal guard before any UI or allocation code. */
static void guest_run_body(void *arg)
{
    struct GuestRunCtx *c = (struct GuestRunCtx *)arg;
    if (setjmp(*c->exit_buf) == 0) {
        crash_report_test_hook_guest();
        fn_2A0EF(c->cpu);
        recomp_run_tail(c->cpu);
    } else {
        c->terminated = 1;
        printf("lifted program terminated via DOS exit code %d\n",
               g_sim_exit_code);
        fflush(stdout);
    }
}

static CPU *g_cpu;
static volatile int g_done;
static int g_watchdog_secs = 0;   /* 0 = run until window close (unless env set) */
static unsigned long g_wall_start;
static int g_snap_ms;
static int g_snap_no;
static int g_ui_w = 640, g_ui_h = 350;
static void tick_pump_once(void);
static void watchdog_poll(void);

#if defined(_WIN32) || defined(SIMEARTH_USE_SDL2)
#define SIMEARTH_HAS_REAL_INPUT 1
#endif

/* input_assist.c decides what becomes of a key or button; the ui_assist_*()
 * functions carry it out (docs/ACCESSIBILITY.md). */
static InputAssist g_assist;
static CPU *g_ui_cpu;           /* running guest, once the UI polls */

#ifdef SIMEARTH_HAS_REAL_INPUT
/* Real window mouse state.  Raw OS events update the current pointer
 * position/buttons, but button transitions are queued as state snapshots so a
 * fast press+release that arrives between two guest polls is still delivered
 * as a distinct press and release edge instead of being collapsed to "up". */
#define MAX_UI_MOUSE_EV 64
struct UiMouseState { int x, y, buttons; };
static int g_real_mouse_x = 320, g_real_mouse_y = 175;
static int g_real_mouse_px = 320, g_real_mouse_py = 175, g_real_mouse_b;
static int g_real_mouse_hw_b;       /* held by any of these: */
enum { UI_MOUSE_REAL, UI_MOUSE_PAD, UI_MOUSE_HOLD, UI_MOUSE_SOURCES };
static int g_mouse_held[UI_MOUSE_SOURCES];
static int g_real_mouse_seen;
static struct UiMouseState g_ui_mouse_ev[MAX_UI_MOUSE_EV];
static int g_ui_mouse_head, g_ui_mouse_tail;

/* A button is up once no source holds it. */
static void ui_mouse_edge(int source, int mx, int my, int button, int down)
{
    int maxx = g_ui_w > 0 ? g_ui_w - 1 : 639;
    int maxy = g_ui_h > 0 ? g_ui_h - 1 : 349;
    if (mx < 0) mx = 0;
    if (mx > maxx) mx = maxx;
    if (my < 0) my = 0;
    if (my > maxy) my = maxy;
    g_real_mouse_x = mx;
    g_real_mouse_y = my;
    g_real_mouse_seen = 1;
    if (button >= 0) {
        int mask = 1 << button;
        int was = (g_real_mouse_hw_b & mask) != 0;
        if (down) g_mouse_held[source] |= mask;
        else g_mouse_held[source] &= ~mask;
        g_real_mouse_hw_b = 0;
        for (int i = 0; i < UI_MOUSE_SOURCES; i++)
            g_real_mouse_hw_b |= g_mouse_held[i];
        int is = (g_real_mouse_hw_b & mask) != 0;
        if (was != is) {
            if (trace_enabled())
                trace_log("[HOST] mouse button %d %s at %d,%d buttons=0x%X\n",
                          button, is ? "down" : "up", mx, my,
                          g_real_mouse_hw_b);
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

static void ui_mouse_edges(const AssistEdge *e, int n, int mx, int my)
{
    for (int i = 0; i < n; i++) {
        ui_mouse_edge(e[i].source, mx, my, e[i].button, e[i].down);
        /* A click uses up a waiting modifier, as a key does. */
        input_assist_key(&g_assist, ASSIST_KEY_OTHER,
                         0xFFFFFF00u + (unsigned)e[i].button, e[i].down, 0);
    }
}

/* Movement (button -1) or a button of one source. */
static void ui_mouse_from(int source, int mx, int my, int button, int down)
{
    AssistEdge e[ASSIST_EDGES_MAX];
    ui_mouse_edge(source, mx, my, -1, 0);
    if (button < 0) return;
    int can_double = down && g_assist.cfg.double_click_ms &&
                     guest_double_click_target(g_ui_cpu);
    ui_mouse_edges(e, input_assist_button(&g_assist, source, button, down, mx, my,
                                          can_double, host_ms(), e), mx, my);
}

static void ui_mouse_raw(int mx, int my, int button, int down)
{
    ui_mouse_from(UI_MOUSE_REAL, mx, my, button, down);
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

/* Release any held real mouse buttons by queuing a zero-button state snapshot
 * so the guest observes a genuine up transition even if the OS never sends
 * the button-up after focus loss. */
static void ui_mouse_release_all(void)
{
    memset(g_mouse_held, 0, sizeof g_mouse_held);
    if (!g_real_mouse_hw_b) return;
    int next = (g_ui_mouse_tail + 1) % MAX_UI_MOUSE_EV;
    if (next != g_ui_mouse_head) {
        g_ui_mouse_ev[g_ui_mouse_tail].x = g_real_mouse_x;
        g_ui_mouse_ev[g_ui_mouse_tail].y = g_real_mouse_y;
        g_ui_mouse_ev[g_ui_mouse_tail].buttons = 0;
        g_ui_mouse_tail = next;
    }
    if (trace_enabled())
        trace_log("[HOST] focus-lost release mouse buttons=0x%X\n",
                  g_real_mouse_hw_b);
    g_real_mouse_hw_b = 0;
}
#endif

static int g_ui_active;
#define UI_FB_MAX_PIXELS (2048 * 1024)
static uint8_t g_ui_rgb[UI_FB_MAX_PIXELS * 3];
static int g_ui_native_w = 640, g_ui_native_h = 350;
static int g_ui_virtual_w = 640, g_ui_virtual_h = 350;
static HostPresentConfig g_present_cfg;     /* zero = original presentation */
static HostPresent g_present;

/* At a scaling such as 150% the window cannot always have the size asked for: 700 px
 * are 466.67 desktop units, and 467 units are 701 px.  Leave that px black, or one
 * line of the picture would be thicker than the others. */
static int ui_whole_px(int px, int frame)
{
    int rounded = window_place_points() && window_place_dpi() % HOST_DPI_100 != 0;
    return rounded && frame > 0 && px > frame && px % frame == 1 ? px - 1 : px;
}

/* The current frame in a cw x ch client area, for drawing and for the mouse. */
static HostPresentView ui_present_view(int cw, int ch, int fullscreen)
{
    cw = ui_whole_px(cw, g_ui_w);
    ch = ui_whole_px(ch, g_ui_h);
    HostPresentView v = { cw, ch, g_ui_w, g_ui_h, 0, 0, fullscreen };
    video_get_native_size(&v.native_w, &v.native_h);
    return v;
}

/* The interactive window opens at the active video mode's DOS-scale size
 * (default auto is the historic 2x integer scale when it fits the desktop work
 * area, otherwise 1x, so mode E remains 1280x700).  Larger window clients keep
 * that base UI scale and instead expand the guest's virtual EGA canvas, giving
 * more desktop workspace with unchanged header-button size and a full-width
 * cyan header; only when the virtual canvas reaches EGA/line-table limits is
 * the integer physical scale increased.  Headless runs stay at native size. */

#ifdef SIMEARTH_USE_SDL2
static SDL_Window *g_sdl_win;
static unsigned long g_sdl_win_ms;  /* host_elapsed_ms() when it opened */
static SDL_Renderer *g_sdl_ren;
static SDL_Texture *g_sdl_tex;
static SDL_Cursor *g_sdl_blank_cursor;
static SDL_Cursor *g_sdl_arrow_cursor;
static int g_sdl_tex_w, g_sdl_tex_h;
static uint32_t g_sdl_argb[UI_FB_MAX_PIXELS];
static int g_sdl_fullscreen;
static int g_sdl_prev_maximized;     /* before fullscreen */
static int g_sdl_alt_down;
static int g_sdl_alt_pending, g_sdl_alt_forwarded;
static uint32_t g_sdl_alt_id;
static uint16_t g_sdl_alt_ax;

/* Forward declarations for helpers defined later in the input section. */
static HostUi g_host_ui;
static void ui_guest_key_make_id(uint32_t id, uint16_t ax);
static void ui_guest_key_break_id(uint32_t id);

#ifdef __WIIU__
/* ---- Wii U GamePad input / presentation --------------------------------
 * The Wii U SDL2 port emits GamePad buttons/axes as SDL joystick events and
 * the GamePad touchscreen as SDL finger events (normalized 0..1 over the
 * 1280x720 touch surface; SDL only delivers them while the GamePad joystick
 * is open).  We keep the guest's 640x350-era mouse/keyboard model untouched
 * and translate:
 *   touchscreen          -> absolute pointer + left mouse button (drag works)
 *   right stick          -> relative pointer movement (drawn host cursor)
 *   ZR / ZL              -> left / right mouse button
 *   A/B/X/Y              -> Enter/Escape/Space/Backspace
 *   D-pad                -> arrow keys
 *   L / R                -> F1 (guest Help) / Tab
 *   Plus                 -> host F9 menu
 *   Minus                -> Wii U software keyboard (text input)
 * A physical USB keyboard/mouse still works through the generic SDL path. */
#define WIIU_WINDOW_W 1280
#define WIIU_WINDOW_H 720
#define WIIU_PAD_A 0
#define WIIU_PAD_B 1
#define WIIU_PAD_X 2
#define WIIU_PAD_Y 3
#define WIIU_PAD_L 6
#define WIIU_PAD_R 7
#define WIIU_PAD_ZL 8
#define WIIU_PAD_ZR 9
#define WIIU_PAD_PLUS 10
#define WIIU_PAD_MINUS 11
#define WIIU_PAD_LEFT 12
#define WIIU_PAD_UP 13
#define WIIU_PAD_RIGHT 14
#define WIIU_PAD_DOWN 15

static SDL_Joystick *g_wiiu_joy;
static SDL_JoystickID g_wiiu_joy_instance = -1;
static int g_wiiu_btn[32];
static int g_wiiu_touch_down;
static float g_wiiu_stick_fx = 320.0f, g_wiiu_stick_fy = 175.0f;
static int g_wiiu_pointer_x = 320, g_wiiu_pointer_y = 175;
static int g_wiiu_pointer_seen;
static int g_wiiu_prev_left, g_wiiu_prev_right;
static int g_wiiu_route_host;
static int g_wiiu_swkbd_open;
static int g_wiiu_dst_x, g_wiiu_dst_y, g_wiiu_dst_w, g_wiiu_dst_h;

static void wiiu_fit_rect(int ow, int oh, int vw, int vh,
                          int *dx, int *dy, int *dw, int *dh)
{
    if (ow <= 0) ow = WIIU_WINDOW_W;
    if (oh <= 0) oh = WIIU_WINDOW_H;
    if (vw <= 0) vw = 640;
    if (vh <= 0) vh = 350;
    int w, h;
    if ((long long)vw * oh <= (long long)vh * ow) {
        /* guest frame is narrower than output: height-limited */
        h = oh;
        w = (int)(((long long)vw * oh) / vh);
    } else {
        w = ow;
        h = (int)(((long long)vh * ow) / vw);
    }
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    *dw = w; *dh = h;
    *dx = (ow - w) / 2;
    *dy = (oh - h) / 2;
}

static void wiiu_pointer_clamp(void)
{
    float maxx = (float)(g_ui_w > 0 ? g_ui_w - 1 : 639);
    float maxy = (float)(g_ui_h > 0 ? g_ui_h - 1 : 349);
    if (g_wiiu_stick_fx < 0.0f) g_wiiu_stick_fx = 0.0f;
    if (g_wiiu_stick_fx > maxx) g_wiiu_stick_fx = maxx;
    if (g_wiiu_stick_fy < 0.0f) g_wiiu_stick_fy = 0.0f;
    if (g_wiiu_stick_fy > maxy) g_wiiu_stick_fy = maxy;
}

static void wiiu_overlay_point(int *ox, int *oy);

static void wiiu_pointer_sync(void)
{
    if (!g_ui_active) return;
    wiiu_pointer_clamp();
    int gx = (int)(g_wiiu_stick_fx + 0.5f);
    int gy = (int)(g_wiiu_stick_fy + 0.5f);
    int want_left = (g_wiiu_touch_down || g_wiiu_btn[WIIU_PAD_ZR]) ? 1 : 0;
    int want_right = g_wiiu_btn[WIIU_PAD_ZL] ? 1 : 0;
    if (want_left || want_right) g_wiiu_pointer_seen = 1;
    g_wiiu_pointer_x = gx;
    g_wiiu_pointer_y = gy;
    int host = host_ui_is_open(&g_host_ui) ? 1 : 0;
    if (host != g_wiiu_route_host) {
        /* Opening the overlay already released guest input in
         * ui_host_ui_opened(); reset edge tracking for the new consumer. */
        g_wiiu_route_host = host;
        g_wiiu_prev_left = 0;
        g_wiiu_prev_right = 0;
    }
    if (host) {
        int ox, oy;
        wiiu_overlay_point(&ox, &oy);
        host_ui_mouse_move(&g_host_ui, ox, oy);
        if (want_left != g_wiiu_prev_left)
            host_ui_mouse_button(&g_host_ui, ox, oy, 0, want_left);
        if (want_right != g_wiiu_prev_right)
            host_ui_mouse_button(&g_host_ui, ox, oy, 1, want_right);
    } else if (g_wiiu_pointer_seen) {
        /* Pages over the game follow the stick too, as with SDL mouse events. */
        int ox, oy;
        wiiu_overlay_point(&ox, &oy);
        host_ui_mouse_move(&g_host_ui, ox, oy);
        ui_mouse_raw(gx, gy, -1, 0);
        if (want_left != g_wiiu_prev_left)
            ui_mouse_raw(gx, gy, 0, want_left);
        if (want_right != g_wiiu_prev_right)
            ui_mouse_raw(gx, gy, 1, want_right);
    }
    g_wiiu_prev_left = want_left;
    g_wiiu_prev_right = want_right;
}

static int wiiu_touch_to_guest(float nx, float ny, int *gx, int *gy)
{
    int ww = WIIU_WINDOW_W, wh = WIIU_WINDOW_H;
    if (g_sdl_win) SDL_GetWindowSize(g_sdl_win, &ww, &wh);
    if (ww <= 0) ww = WIIU_WINDOW_W;
    if (wh <= 0) wh = WIIU_WINDOW_H;
    float wx = nx * (float)ww;
    float wy = ny * (float)wh;
    int dx = g_wiiu_dst_x, dy = g_wiiu_dst_y;
    int dw = g_wiiu_dst_w, dh = g_wiiu_dst_h;
    if (dw <= 0 || dh <= 0) {
        /* Before the first present, fit against the current frame size. */
        wiiu_fit_rect(ww, wh, g_ui_w, g_ui_h, &dx, &dy, &dw, &dh);
    }
    float fx = (wx - (float)dx) * (float)g_ui_w / (float)dw;
    float fy = (wy - (float)dy) * (float)g_ui_h / (float)dh;
    if (fx < 0.0f) fx = 0.0f;
    if (fx > (float)(g_ui_w > 0 ? g_ui_w - 1 : 639))
        fx = (float)(g_ui_w > 0 ? g_ui_w - 1 : 639);
    if (fy < 0.0f) fy = 0.0f;
    if (fy > (float)(g_ui_h > 0 ? g_ui_h - 1 : 349))
        fy = (float)(g_ui_h > 0 ? g_ui_h - 1 : 349);
    *gx = (int)(fx + 0.5f);
    *gy = (int)(fy + 0.5f);
    return 1;
}

/* Classic 11x16 arrow pointer: black outline, white interior. */
static const char *const g_wiiu_arrow[16] = {
    "X..........",
    "XX.........",
    "XWX........",
    "XWWX.......",
    "XWWWX......",
    "XWWWWX.....",
    "XWWWWWX....",
    "XWWWWWWX...",
    "XWWWWWWWX..",
    "XWWWWWWWWX.",
    "XWWWWWXXXXX",
    "XWWXWWX....",
    "XWX.XWWX...",
    "XX..XWWX...",
    "X....XWWX..",
    ".....XXX...",
};

static void wiiu_draw_pointer(uint8_t *rgb, int w, int h)
{
    if (!rgb || !g_wiiu_pointer_seen || w <= 0 || h <= 0) return;
    int px = g_wiiu_pointer_x, py = g_wiiu_pointer_y;
    for (int row = 0; row < 16; row++) {
        for (int col = 0; col < 11; col++) {
            char c = g_wiiu_arrow[row][col];
            if (c == '.') continue;
            int x = px + col, y = py + row;
            if (x < 0 || x >= w || y < 0 || y >= h) continue;
            uint8_t *p = &rgb[((size_t)y * (size_t)w + (size_t)x) * 3];
            uint8_t v = (c == 'W') ? 0xFF : 0x00;
            p[0] = v; p[1] = v; p[2] = v;
        }
    }
}

/* Overlay px of the pointer.  The overlay covers exactly the guest's
 * destination rectangle, so the pointer can reach all of it. */
static void wiiu_overlay_point(int *ox, int *oy)
{
    *ox = g_ui_w > 0 ? g_wiiu_pointer_x * g_wiiu_dst_w / g_ui_w : 0;
    *oy = g_ui_h > 0 ? g_wiiu_pointer_y * g_wiiu_dst_h / g_ui_h : 0;
}

/* The guest-frame pointer is hidden by an open page, so repeat it on top. */
static void wiiu_draw_overlay_pointer(void)
{
    if (!g_wiiu_pointer_seen || g_ui_w <= 0) return;
    int ox, oy, s = g_wiiu_dst_w / g_ui_w;
    if (s < 1) s = 1;
    wiiu_overlay_point(&ox, &oy);
    for (int row = 0; row < 16; row++) {
        for (int col = 0; col < 11; col++) {
            char c = g_wiiu_arrow[row][col];
            if (c == '.') continue;
            Uint8 v = c == 'W' ? 255 : 0;
            SDL_Rect r = { g_wiiu_dst_x + ox + col * s,
                           g_wiiu_dst_y + oy + row * s, s, s };
            SDL_SetRenderDrawColor(g_sdl_ren, v, v, v, 255);
            SDL_RenderFillRect(g_sdl_ren, &r);
        }
    }
    SDL_SetRenderDrawColor(g_sdl_ren, 0, 0, 0, 255);
}

static uint8_t wiiu_scan_for_ascii(uint8_t c)
{
    static const uint8_t scan_az[26] = {
        0x1E,0x30,0x2E,0x20,0x12,0x21,0x22,0x23,0x17,0x24,0x25,0x26,
        0x32,0x31,0x18,0x19,0x10,0x13,0x1F,0x14,0x16,0x2F,0x11,0x2D,
        0x15,0x2C
    };
    if (c >= 'a' && c <= 'z') return scan_az[c - 'a'];
    if (c >= 'A' && c <= 'Z') return scan_az[c - 'A'];
    if (c >= '0' && c <= '9')
        return c == '0' ? 0x0B : (uint8_t)(0x02 + (c - '1'));
    switch (c) {
        case ' ': return 0x39;
        case '\r': case '\n': return 0x1C;
        case '\t': return 0x0F;
        case '\b': return 0x0E;
        case '!': return 0x02; case '@': return 0x03; case '#': return 0x04;
        case '$': return 0x05; case '%': return 0x06; case '^': return 0x07;
        case '&': return 0x08; case '*': return 0x09; case '(': return 0x0A;
        case ')': return 0x0B;
        case '-': case '_': return 0x0C;
        case '=': case '+': return 0x0D;
        case '[': case '{': return 0x1A;
        case ']': case '}': return 0x1B;
        case ';': case ':': return 0x27;
        case '\'': case '"': return 0x28;
        case '`': case '~': return 0x29;
        case '\\': case '|': return 0x2B;
        case ',': case '<': return 0x33;
        case '.': case '>': return 0x34;
        case '/': case '?': return 0x35;
        default: return 0x39; /* best-effort scan for CP437 symbols */
    }
}

/* Turn a UTF-8 string from the Wii U software keyboard into guest INT 09h
 * make/break pairs (or feed the host overlay text editor when it is open). */
static void wiiu_inject_text(const char *text)
{
    if (!text) return;
    int host = host_ui_is_open(&g_host_ui) ? 1 : 0;
    const unsigned char *p = (const unsigned char *)text;
    unsigned seq = 0;
    while (*p) {
        uint32_t cp = 0;
        unsigned char c = *p++;
        if (c < 0x80) cp = c;
        else if ((c & 0xE0) == 0xC0 && (p[0] & 0xC0) == 0x80) {
            cp = ((uint32_t)(c & 0x1F) << 6) | (uint32_t)(p[0] & 0x3F);
            p += 1;
        } else if ((c & 0xF0) == 0xE0 && (p[0] & 0xC0) == 0x80 &&
                   (p[1] & 0xC0) == 0x80) {
            cp = ((uint32_t)(c & 0x0F) << 12) |
                 ((uint32_t)(p[0] & 0x3F) << 6) | (uint32_t)(p[1] & 0x3F);
            p += 2;
        } else if ((c & 0xF8) == 0xF0 && (p[0] & 0xC0) == 0x80 &&
                   (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
            cp = ((uint32_t)(c & 0x07) << 18) |
                 ((uint32_t)(p[0] & 0x3F) << 12) |
                 ((uint32_t)(p[1] & 0x3F) << 6) | (uint32_t)(p[2] & 0x3F);
            p += 3;
        } else {
            continue;
        }
        if (cp == '\r' || cp == '\n') cp = '\r';
        if (host) {
            host_ui_char_event(&g_host_ui, cp);
        } else {
            uint8_t ascii = keymap_unicode_to_dos(cp);
            if (!ascii) continue;
            uint8_t scan = wiiu_scan_for_ascii(ascii);
            uint32_t id = 0x40000u | ((seq++ & 0xFFu) << 16) |
                          ((uint32_t)scan << 8) | ascii;
            ui_guest_key_make_id(id, (uint16_t)(((unsigned)scan << 8) | ascii));
            ui_guest_key_break_id(id);
        }
    }
}

static void wiiu_swkbd_toggle(void)
{
    if (g_wiiu_swkbd_open) return;
    g_wiiu_swkbd_open = 1;
    if (trace_enabled()) trace_log("[WIIU] open software keyboard\n");
    SDL_StartTextInput();
}

static uint16_t wiiu_pad_guest_ax(int b)
{
    switch (b) {
        case WIIU_PAD_A: return 0x1C0D;
        case WIIU_PAD_B: return 0x011B;
        case WIIU_PAD_X: return 0x3920;
        case WIIU_PAD_Y: return 0x0E08;
        case WIIU_PAD_L: return 0x3B00;          /* F1 */
        case WIIU_PAD_R: return 0x0F00;          /* Tab */
        case WIIU_PAD_LEFT: return 0x4B00;
        case WIIU_PAD_UP: return 0x4800;
        case WIIU_PAD_RIGHT: return 0x4D00;
        case WIIU_PAD_DOWN: return 0x5000;
        default: return 0;
    }
}

static HostUiKey wiiu_pad_host_key(int b)
{
    switch (b) {
        case WIIU_PAD_A: return HOST_UI_KEY_ENTER;
        case WIIU_PAD_B: return HOST_UI_KEY_ESCAPE;
        case WIIU_PAD_X: return HOST_UI_KEY_SPACE;
        case WIIU_PAD_Y: return HOST_UI_KEY_BACKSPACE;
        case WIIU_PAD_L: return HOST_UI_KEY_HOME;
        case WIIU_PAD_R: return HOST_UI_KEY_END;
        case WIIU_PAD_LEFT: return HOST_UI_KEY_LEFT;
        case WIIU_PAD_UP: return HOST_UI_KEY_UP;
        case WIIU_PAD_RIGHT: return HOST_UI_KEY_RIGHT;
        case WIIU_PAD_DOWN: return HOST_UI_KEY_DOWN;
        default: return HOST_UI_KEY_NONE;
    }
}

static void wiiu_gamepad_button(int b, int down)
{
    if (b < 0 || b >= 32) return;
    int was = g_wiiu_btn[b] != 0;
    if (was == (down != 0)) return;
    g_wiiu_btn[b] = down ? 1 : 0;
    if (trace_enabled())
        trace_log("[WIIU] pad button %d %s\n", b, down ? "down" : "up");
    /* ZL/ZR are mouse buttons. */
    if (b == WIIU_PAD_ZL || b == WIIU_PAD_ZR) {
        wiiu_pointer_sync();
        return;
    }
    if (b == WIIU_PAD_PLUS) {
        if (down) host_ui_key_event(&g_host_ui, HOST_UI_KEY_F9);
        return;
    }
    if (b == WIIU_PAD_MINUS) {
        if (down) wiiu_swkbd_toggle();
        return;
    }
    if (host_ui_is_open(&g_host_ui)) {
        if (!down) return;
        HostUiKey hk = wiiu_pad_host_key(b);
        if (hk != HOST_UI_KEY_NONE) host_ui_key_event(&g_host_ui, hk);
        return;
    }
    uint16_t ax = wiiu_pad_guest_ax(b);
    if (!ax) return;
    uint32_t id = 0x30000u | (uint32_t)b;
    if (down) ui_guest_key_make_id(id, ax);
    else ui_guest_key_break_id(id);
}

static void wiiu_joystick_open(int device_index)
{
    if (g_wiiu_joy) return;
    g_wiiu_joy = SDL_JoystickOpen(device_index);
    if (!g_wiiu_joy) {
        if (trace_enabled())
            trace_log("[WIIU] joystick open %d failed: %s\n", device_index,
                      SDL_GetError());
        return;
    }
    g_wiiu_joy_instance = SDL_JoystickInstanceID(g_wiiu_joy);
    const char *name = SDL_JoystickName(g_wiiu_joy);
    if (trace_enabled())
        trace_log("[WIIU] joystick %d opened: %s (instance %d)\n",
                  device_index, name ? name : "?", (int)g_wiiu_joy_instance);
    memset(g_wiiu_btn, 0, sizeof g_wiiu_btn);
}

static void wiiu_joystick_close_instance(SDL_JoystickID inst)
{
    if (g_wiiu_joy && g_wiiu_joy_instance == inst) {
        SDL_JoystickClose(g_wiiu_joy);
        g_wiiu_joy = NULL;
        g_wiiu_joy_instance = -1;
        memset(g_wiiu_btn, 0, sizeof g_wiiu_btn);
        wiiu_pointer_sync();
        /* If another pad is present, open it so touch events resume. */
        int n = SDL_NumJoysticks();
        if (n > 0) wiiu_joystick_open(0);
    }
}

static void wiiu_pointer_stick_axis(int axis, Sint16 value)
{
    if (axis != 2 && axis != 3) return;
    float v = (float)value / 32767.0f;
    if (v > -0.18f && v < 0.18f) v = 0.0f;
    if (v != 0.0f) {
        float speed = 8.0f + 8.0f * (v < 0.0f ? -v : v);
        float delta = (v < 0.0f ? -1.0f : 1.0f) * speed *
                      ((v < 0.0f ? -v : v) - 0.18f) / 0.82f;
        if (axis == 2) g_wiiu_stick_fx += delta;
        else g_wiiu_stick_fy += delta;
        g_wiiu_pointer_seen = 1;
        wiiu_pointer_sync();
    }
}
#endif /* __WIIU__ */
#elif defined(_WIN32)
static HWND g_ui_hwnd;
static int g_ui_file_dialog_modal;
static uint8_t g_ui_bgr[UI_FB_MAX_PIXELS * 3];
static LRESULT CALLBACK ui_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
static int g_win_fullscreen;
static LONG_PTR g_win_prev_style, g_win_prev_exstyle;
static RECT g_win_prev_rect;
static WINDOWPLACEMENT g_win_prev_placement;
static int g_win_prev_placement_valid;
static int g_win_prev_maximized;
/* Defer the Alt make until a non-host-shortcut key uses the chord, so
 * Alt+Enter never leaks even the Alt modifier to the guest while guest
 * Alt+<key> shortcuts still see the modifier before their key. */
static int g_win_alt_pending, g_win_alt_forwarded;
static uint16_t g_win_alt_ax;
static uint32_t g_win_alt_id;
static struct { WPARAM wp; LPARAM lp; } g_win_mod_key[ASSIST_MODS];  /* pressed last */
static int g_win_assist_done;       /* this key release has been through them */
/* Offscreen backbuffer so the black letterbox fill and stretched image are
 * composed before a single BitBlt to the window (no visible clear flicker). */
static HDC g_win_memdc;
static HBITMAP g_win_membmp;
static HBITMAP g_win_memold;
static int g_win_buf_w, g_win_buf_h;
static void win32_free_backbuffer(void);
static void win32_free_overlay(void);
static void win32_free_pointer_aid(void);
#endif

/* ---- host display refresh / frame pacing --------------------------------
 * The guest draws its own software cursor into the framebuffer.  Presenting at
 * a fixed 30 Hz (33 ms) made the cursor visibly trail the host pointer, so the
 * frame/cursor poll is paced to the active display's refresh rate instead
 * (falling back to 60 Hz when the backend cannot report one).  Monitor or mode
 * changes are picked up lazily at most once per second. */
#define HOST_REFRESH_FALLBACK_HZ 60
#define HOST_REFRESH_QUERY_US 1000000ULL

#if defined(SIMEARTH_USE_SDL2) || defined(_WIN32)
#ifdef SIMEARTH_USE_SDL2
static int ui_query_display_refresh_hz(void)
{
    if (!g_sdl_win) return 0;
    int disp = SDL_GetWindowDisplayIndex(g_sdl_win);
    if (disp < 0) disp = 0;
    SDL_DisplayMode mode;
    memset(&mode, 0, sizeof mode);
    if (SDL_GetCurrentDisplayMode(disp, &mode) == 0 &&
        mode.refresh_rate > 0)
        return mode.refresh_rate;
    return 0;
}
#else /* _WIN32 */
static int ui_query_display_refresh_hz(void)
{
    char device[32];
    device[0] = '\0';
    HMONITOR mon = g_ui_hwnd
                       ? MonitorFromWindow(g_ui_hwnd, MONITOR_DEFAULTTONEAREST)
                       : NULL;
    if (mon) {
        MONITORINFOEXA mi;
        memset(&mi, 0, sizeof mi);
        mi.cbSize = sizeof mi;
        if (GetMonitorInfoA(mon, (LPMONITORINFO)&mi))
            snprintf(device, sizeof device, "%s", mi.szDevice);
    }
    DEVMODEA dm;
    memset(&dm, 0, sizeof dm);
    dm.dmSize = sizeof dm;
    if (EnumDisplaySettingsA(device[0] ? device : NULL,
                             ENUM_CURRENT_SETTINGS, &dm) &&
        dm.dmDisplayFrequency > 1)
        return (int)dm.dmDisplayFrequency;
    HDC dc = GetDC(NULL);
    if (dc) {
        int hz = GetDeviceCaps(dc, VREFRESH);
        ReleaseDC(NULL, dc);
        if (hz > 1) return hz;
    }
    return 0;
}
#endif

static int g_ui_refresh_hz;
static unsigned long long g_ui_refresh_checked_us;
static unsigned long long g_ui_next_present_us;
static unsigned long long g_ui_rest_until_us;   /* 0 without a filter */

static int ui_display_refresh_hz(void)
{
    unsigned long long now = host_us();
    if (g_ui_refresh_hz <= 0 ||
        now < g_ui_refresh_checked_us ||
        now - g_ui_refresh_checked_us >= HOST_REFRESH_QUERY_US) {
        int hz = ui_query_display_refresh_hz();
        if (hz <= 1 || hz > 1000) hz = HOST_REFRESH_FALLBACK_HZ;
        if (hz != g_ui_refresh_hz && trace_enabled())
            trace_log("[HOST] display refresh rate %d Hz\n", hz);
        g_ui_refresh_hz = hz;
        g_ui_refresh_checked_us = now;
    }
    return g_ui_refresh_hz;
}

/* Asking the OS for window events costs about as much as thousands of guest
 * instructions, and the guest polls far more often than a person can act. */
#define UI_PUMP_INTERVAL_US 250ULL

static int ui_pump_due(void)
{
    static unsigned long long last;
    unsigned long long now = host_us();
    if (last && now - last < UI_PUMP_INTERVAL_US) return 0;
    last = now;
    return 1;
}

/* Non-zero when the next display refresh interval has elapsed.  The deadline
 * advances by whole refresh periods so frames stay phase-locked to the display
 * rather than drifting with host_ms rounding and poll jitter; a long stall
 * resynchronises instead of bursting catch-up presents. */
static int ui_present_due(void)
{
    if (runtime_present_held()) return 0;
    unsigned long long now = host_us();
    if (now < g_ui_rest_until_us) return 0;
    unsigned long long period = 1000000ULL / (unsigned long long)ui_display_refresh_hz();
    if (period < 1000ULL) period = 1000ULL;
    if (g_ui_next_present_us == 0 ||
        now + period * 4ULL < g_ui_next_present_us ||
        now > g_ui_next_present_us + period * 4ULL) {
        g_ui_next_present_us = now;
    }
    if (now < g_ui_next_present_us) return 0;
    if (now - g_ui_next_present_us >= period)
        g_ui_next_present_us = now + period;
    else
        g_ui_next_present_us += period;
    return 1;
}
#endif

static int ui_px(int desktop)
{
    return host_dpi_to_px(desktop, window_place_dpi(), window_place_points());
}

/* The work area that window sizes are chosen for.  It is looked up again when the
 * scaling, the monitors or the settings change, but not while the window is dragged:
 * that must not change the picture. */
static WinRect g_ui_area;

static void ui_area_update(void *window)
{
    WindowMonitor m;
    if (window_place_monitor(window, &m)) g_ui_area = m.work;
}

/* In desktop units; w = 0 if unknown. */
static WinRect ui_area(void)
{
#ifdef _WIN32
    if (g_ui_area.w <= 0) {     /* no window yet, or none at all */
        RECT wa;
        if (SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0)) {
            g_ui_area.w = wa.right - wa.left;
            g_ui_area.h = wa.bottom - wa.top;
        }
    }
    return g_ui_area;
#else
    WinRect r = { 0, 0, 0, 0 };
#ifdef SIMEARTH_USE_SDL2
    if (g_sdl_win) {
        int disp = SDL_GetWindowDisplayIndex(g_sdl_win);
        SDL_Rect b;
        if (SDL_GetDisplayUsableBounds(disp < 0 ? 0 : disp, &b) == 0) {
            r.w = b.w;
            r.h = b.h;
        }
    }
#endif
    return r;
#endif
}

/* The settings on a monitor with this scaling and work area. */
static WindowSizing ui_sizing_at(int dpi, WinRect area)
{
    WindowSizing s;
    memset(&s, 0, sizeof s);
    s.mode = g_host_scale_mode;
    s.present = g_present_cfg;
    s.native_w = g_ui_native_w;
    s.native_h = g_ui_native_h;
    s.dpi = dpi;
    s.points = window_place_points();
    if (area.w > 0 && area.h > 0) {
        s.work_w = s.room_w = host_dpi_to_px(area.w, dpi, s.points);
        s.work_h = s.room_h = host_dpi_to_px(area.h, dpi, s.points);
    }
#ifdef SIMEARTH_USE_SDL2
    SDL_Rect b;                     /* the window does not exist yet */
    if (s.room_w <= 0 && SDL_GetDisplayUsableBounds(0, &b) == 0) {
        s.room_w = host_dpi_to_px(b.w, dpi, s.points);
        s.room_h = host_dpi_to_px(b.h, dpi, s.points);
    }
#endif
#ifdef _WIN32
    RECT frame = { 0, 0, 0, 0 };
    s.limit = 1;
    if (s.room_w > 0 && win_dpi_adjust(&frame, WS_OVERLAPPEDWINDOW, 0, dpi)) {
        s.room_w -= frame.right - frame.left;
        s.room_h -= frame.bottom - frame.top;
    }
#else
    /* Laptops at 200% are often too small for the size of that scaling.  At 100%,
     * and so always on X11, the size stays what it was. */
    if (s.points && s.dpi > HOST_DPI_100 && s.room_h > 0) {
        s.limit = 1;
        s.room_h -= host_dpi_to_px(HOST_TITLE_POINTS, s.dpi, s.points);
    }
#endif
    return s;
}

static WindowSizing ui_sizing(void)
{
    return ui_sizing_at(window_place_dpi(), ui_area());
}

/* Client size (desktop units) that the settings ask for. */
static void ui_target_client_size(int vw, int vh, int *cw, int *ch)
{
    WindowSizing s = ui_sizing();
    s.native_w = vw;
    s.native_h = vh;
    window_size_default(&s, cw, ch);
}

/* Recompute the guest's virtual UI canvas from a host client size in px.  The
 * baseline physical UI scale stays at the DOS-like 2x (or 1x when explicitly
 * selected; more px on a monitor above 100%), so a larger window grows the gray
 * desktop workspace and header background instead of zooming the header buttons. */
static void ui_apply_virtual_for_client(int cw, int ch, int apply_running)
{
    int nw = 640, nh = 350;
    video_get_native_size(&nw, &nh);
    g_ui_native_w = nw;
    g_ui_native_h = nh;
    WindowSizing s = ui_sizing();
    int most = host_dpi_scale(2, s.dpi);
    int base = window_size_auto_4_3(&s) ? most : window_size_scale(
        &s, nw, host_present_display_height(&g_present_cfg, nw, nh, nh));
    int vw = nw, vh = nh, phys = base > most ? most : base;
    if (base < 1) base = 1;
    if (phys < 1) phys = 1;
    (void)ui_virtual_res_for_client_max(
        cw, host_present_canvas_height(&g_present_cfg, nw, nh, ch), base, most,
        nw, nh, &vw, &vh, &phys);
    if (vw != g_ui_virtual_w || vh != g_ui_virtual_h) {
        g_ui_virtual_w = vw;
        g_ui_virtual_h = vh;
        runtime_set_virtual_resolution(vw, vh);
        if (apply_running && g_cpu)
            runtime_apply_virtual_resolution(g_cpu);
    }
    if (trace_enabled())
        trace_log("[HOST] virtual UI %dx%d physical=%d client=%dx%d "
                  "native=%dx%d base=%d\n",
                  vw, vh, phys, cw, ch, nw, nh, base);
}

/* In px. */
static int ui_current_client_size(int *cw, int *ch)
{
    if (cw) *cw = 0;
    if (ch) *ch = 0;
#ifdef SIMEARTH_USE_SDL2
    if (g_sdl_win) {
        int w = 0, h = 0;
        SDL_GetWindowSize(g_sdl_win, &w, &h);
        if (g_sdl_ren) {
            int rw = 0, rh = 0;
            SDL_GetRendererOutputSize(g_sdl_ren, &rw, &rh);
            if (rw > 0 && rh > 0) {
                /* Renderer output is what is really drawn. */
                w = rw; h = rh;
            }
        }
        if (w > 0 && h > 0) {
            if (cw) *cw = w;
            if (ch) *ch = h;
            return 1;
        }
    }
#elif defined(_WIN32)
    if (g_ui_hwnd) {
        RECT rc;
        if (GetClientRect(g_ui_hwnd, &rc)) {
            int w = rc.right - rc.left, h = rc.bottom - rc.top;
            if (w > 0 && h > 0) {
                if (cw) *cw = w;
                if (ch) *ch = h;
                return 1;
            }
        }
    }
#endif
    return 0;
}

/* 4:3 pixels have another shape in another video mode, so the canvas has to be
 * chosen again.  Square pixels keep the canvas the mode was set with. */
static void ui_fullscreen_mode_changed(void)
{
    int cw, ch;
    if (g_present_cfg.aspect == HOST_ASPECT_4_3 &&
        ui_current_client_size(&cw, &ch))
        ui_apply_virtual_for_client(cw, ch, 1);
}

#if defined(SIMEARTH_HAS_REAL_INPUT) && !defined(__WIIU__)
/* The normal window's client size after a change of scaling from now to next. */
static void ui_rescaled(const WindowSizing *now, const WindowSizing *next,
                        int *cw, int *ch)
{
    int w = 0, h = 0, dpi = 0;
    (void)window_place_last_size(&w, &h, &dpi);
    window_size_rescaled(now, next, w, h, dpi, cw, ch);
}

/* The window's scaling became dpi, on monitor at (NULL = unknown): use both from now
 * on, and give the size for a normal window (desktop units). */
static void ui_adopt_dpi(int dpi, const WindowMonitor *at, int *cw, int *ch)
{
    WindowSizing now = ui_sizing(), next;
    /* The window is on the new monitor already; its size was made for the old one. */
    if (window_place_points() && g_ui_area.w > 0)
        now = ui_sizing_at(window_place_dpi(), g_ui_area);
    window_place_set_dpi(dpi);
    if (at) g_ui_area = at->work;
    next = ui_sizing();
    ui_rescaled(&now, &next, cw, ch);
    if (trace_enabled())
        trace_log("[HOST] dpi=%d client=%dx%d\n", dpi, *cw, *ch);
}

#ifdef _WIN32
/* A new window without a remembered place: Windows and SDL do not keep a large one
 * inside the work area.  top is the height of a title bar that is not part of the
 * rectangle.  Returns 1 if *x, *y changed.  At 100% it stays where it always was. */
static int ui_first_place(void *window, int top, int w, int h, int *x, int *y)
{
    WindowMonitor at;
    int ox = *x, oy = *y;
    if (window_place_dpi() <= HOST_DPI_100 ||
        !window_place_monitor(window, &at)) return 0;
    host_dpi_recenter(x, y, w, h, w, h, at.work.x, at.work.y + top, at.work.w,
                      at.work.h - top);
    if (*x == ox && *y == oy) return 0;
    if (trace_enabled()) trace_log("[HOST] placed at %d,%d\n", *x, *y);
    return 1;
}
#endif

/* Before the window is opened: the scaling of the monitor it will be on. */
static void ui_opening_dpi(void)
{
    const char *test = getenv("SIMEARTH_UI_DPI");
    if (test) window_place_force_dpi(atoi(test));
    test = getenv("SIMEARTH_UI_MONITORS");
    if (test) window_place_simulate(test);
    window_place_set_dpi(window_place_find_dpi(NULL, 0));
    ui_area_update(NULL);
    if (window_place_dpi() != HOST_DPI_100 && trace_enabled())
        trace_log("[HOST] dpi=%d\n", window_place_dpi());
}
#endif

static HostUi g_host_ui;
static void ui_cursor_overlay_mode(int overlay_open);

/* ---- host overlay surface / input routing -------------------------------
 * Overlay pages draw into their own surface at client resolution, which the
 * backends composite after scaling the game (docs/OVERLAY.md).  With no page
 * open none of this touches the frame. */
static HwSurface g_ovl_surface;
/* Overlay client area for runs without a window (SIMEARTH_UI_CLIENT). */
static int g_ui_headless_w = 640, g_ui_headless_h = 350;
static int g_ui_headless_full;

/* Bring the surface up to date for a w x h client.  Returns 1 when there is
 * something to composite; releases the surface once nothing is open. */
static int ui_overlay_update(int w, int h)
{
    HostPages *pages = host_ui_pages(&g_host_ui);
    if (!pages) return 0;
    if (!host_pages_visible(pages)) {
        hw_surface_free(&g_ovl_surface);
        return 0;
    }
    host_pages_set_client(pages, w, h);
    static unsigned long meters_ms;
    if (host_elapsed_ms() - meters_ms >= 50) {
        meters_ms = host_elapsed_ms();
        host_ui_update_meters(&g_host_ui);
    }
    return host_pages_update(pages, &g_ovl_surface);
}

#ifdef SIMEARTH_HAS_REAL_INPUT
/* Set while the key pressed last belongs to the host, so that the character it
 * types is dropped as well. */
static int g_ui_key_taken;

static int ui_open_wanted_page(void)
{
    const char *page = g_ui_page_req;
    g_ui_page_req = NULL;
    if (page) host_pages_open(host_ui_pages(&g_host_ui), page);
    return page != NULL;
}

/* Route a key press; both backends call this first.  key is its meaning to
 * overlay pages and b the physical key.  Returns 1 when the guest must not see
 * it: always while a modal page is open or a shortcut is being captured,
 * otherwise only if a host shortcut or a HUD page took it. */
static int ui_host_key_up(HostBinding b);

static int ui_host_key_down(HostUiKey key, HostBinding b, int repeat)
{
    static HostBinding spent;   /* taken by a capture, or opened a page */
    g_ui_key_taken = 1;
    if (!repeat) spent.kind = HOST_BIND_NONE;
    if (host_capture()->state != HOST_CAPTURE_OFF) {
        spent = b;
        host_actions_key(b, 1, repeat);
        host_pages_invalidate(host_ui_pages(&g_host_ui));
        return 1;
    }
    /* Still held after that: the page must not see it. */
    if (repeat && spent.kind == b.kind && spent.code == b.code &&
        b.kind != HOST_BIND_NONE) return 1;
    if (host_ui_is_open(&g_host_ui)) {
        /* The overlay shortcut also closes, unless a page can use the key. */
        int i = host_actions_match(b);
        HostPages *pages = host_ui_pages(&g_host_ui);
        /* Reading aloud is for the pages. */
        if (i >= 0 && key == HOST_UI_KEY_NONE && !host_binding_types(b) &&
            (i == host_action_find(UI_ACTION_SPEECH) ||
             i == host_action_find(UI_ACTION_SPEECH_READ))) {
            host_actions_key(b, 1, repeat);
            return 1;
        }
        /* The menu shows shortcuts, so they work there. */
        if (i >= 0 && (key == HOST_UI_KEY_NONE || key == HOST_UI_KEY_F9) &&
            i != host_action_find(HOST_ACTION_OVERLAY) &&
            host_pages_is_top(pages, HOST_PAGE_HUB) && !host_binding_types(b) &&
            host_hub_shows_action(host_action(i)->id)) {
            host_actions_key(b, 1, repeat);
            if (ui_open_wanted_page()) spent = b;
            return 1;
        }
        if (i >= 0 && i == host_action_find(UI_ACTION_REFERENCE) &&
            key == HOST_UI_KEY_NONE && !host_binding_types(b) &&
            host_pages_is_open(pages, HOST_PAGE_REFERENCE)) {
            if (!repeat) host_pages_close(pages, HOST_PAGE_REFERENCE);
            return 1;
        }
        int toggle = i >= 0 && (i == host_action_find(HOST_ACTION_OVERLAY) ||
                                (i == host_action_find(UI_ACTION_SETTINGS) &&
                                 host_pages_is_open(pages, HOST_UI_PAGE_SETTINGS))) &&
                     !host_binding_types(b) &&
                     (key == HOST_UI_KEY_NONE || key == HOST_UI_KEY_F9);
        if (toggle) key = HOST_UI_KEY_F9;
        else if (key == HOST_UI_KEY_F9) key = HOST_UI_KEY_NONE;
        g_ui_key_taken = 0;
        /* A held key moves and edits, but opens, confirms and closes once. */
        if (key != HOST_UI_KEY_NONE && (!repeat || host_pages_key_repeats(key)))
            host_ui_key_event_mods(&g_host_ui, key, b.mods);
        return 1;
    }
    if (host_actions_key(b, 1, repeat)) {
        ui_open_wanted_page();
        if (host_ui_is_open(&g_host_ui)) spent = b;
        return 1;
    }
    g_ui_key_taken = 0;
    if (key == HOST_UI_KEY_F9) return 0;    /* unassigned: an ordinary key */
    return !repeat && host_ui_key_event_mods(&g_host_ui, key, b.mods) !=
                      HOST_UI_EVENT_IGNORED;
}

/* A middle or side button: only shortcuts use them.  Returns 1 if one did. */
static int ui_host_mouse_button(int button, int down)
{
    HostBinding b = host_bind_mouse(button);
    int taken = g_ui_key_taken;         /* that is about the keyboard */
    int used;
    if (down) used = ui_host_key_down(HOST_UI_KEY_NONE, b, 0);
    else used = ui_host_key_up(b);
    g_ui_key_taken = taken;
    return used;
}

/* Route a key release; same contract. */
static int ui_host_key_up(HostBinding b)
{
    g_ui_key_taken = 0;
    return host_actions_key(b, 0, 0) || host_ui_is_open(&g_host_ui);
}

/* ---- input assists ------------------------------------------------------- */

/* Release Shift, Ctrl or Alt (0..2) as if the key pressed last had gone up. */
static void ui_native_mod_up(int mod);

/* now: also while the game has not got every click yet. */
static void ui_assist_flush(int now)
{
    if (!now && g_ui_mouse_head != g_ui_mouse_tail) return;
    unsigned mods = input_assist_take_release(&g_assist);
    for (int m = 0; m < ASSIST_MODS; m++)
        if (mods >> m & 1) ui_native_mod_up(m);
}

/* The backends ask this first about each key.  mod is 0..2 or ASSIST_KEY_*, and id
 * names the key.  Returns 1 when nobody else may see the event. */
static int ui_assist_key(int mod, uint32_t id, int down, int repeat)
{
    if (host_ui_is_open(&g_host_ui)) return 0;
    if (down) ui_assist_flush(1);
    return input_assist_key(&g_assist, mod, id | 0x1000000u, down, repeat);
}

/* Letters of Ctrl shortcuts.  Without Ctrl they reach the overlay as text. */
static HostUiKey ui_shortcut_letter(int upper, unsigned mods)
{
    if (!(mods & HOST_UI_MOD_CTRL)) return HOST_UI_KEY_NONE;
    switch (upper) {
        case 'A': return HOST_UI_KEY_A;
        case 'C': return HOST_UI_KEY_C;
        case 'V': return HOST_UI_KEY_V;
        case 'X': return HOST_UI_KEY_X;
        default: return HOST_UI_KEY_NONE;
    }
}
#endif

/* ---- platform input ---------------------------------------------------- */

/* Keyboard events are delivered to the guest as hardware INT 09h IRQs.  An
 * event word has the BIOS AX form scan<<8|ascii; a break (release) event has
 * bit 7 of the scancode byte set.  Scripted keys are expanded into a make
 * event followed by a synthetic break after SIMEARTH_KEY_HOLD ms so the
 * guest's key-table state machine sees both edges. */
#define MAX_KEYS 128
#define MAX_RAW_EV 64
#define MAX_MOUSE_EV 4096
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
/* Time for the SIMEARTH_*_SCRIPT timelines: wall time, or the script clock when
 * SIMEARTH_SCRIPT_HOLDS is set (host/script_clock.h). */
static ScriptClock g_script;
static unsigned long script_ms(void)
{
    return g_script.count ? g_script.ms : host_elapsed_ms();
}

static int g_mouse_x = 320, g_mouse_y = 175, g_mouse_b = 0;
static int g_pointer_x = 320, g_pointer_y = 175;    /* last given to the guest */
/* Scripted mouse timeline: SIMEARTH_MOUSE_SCRIPT="ms:x:y:buttons;..." */
struct MouseEv { unsigned long ms; int x, y, buttons; };
static struct MouseEv g_mouse_ev[MAX_MOUSE_EV];
static int g_mouse_ev_n;
static int g_mouse_log_idx = -1;
/* Optional queued scripted-mouse mode (SIMEARTH_MOUSE_QUEUE=1): preserve
 * press/release edges like the real-input queue even when several timeline
 * entries become due between two guest polls. */
struct ScriptMouseState { int x, y, buttons, idx; };
static struct ScriptMouseState g_mouse_q[MAX_MOUSE_EV];
static int g_mouse_q_head, g_mouse_q_tail, g_mouse_q_scan;
static int g_mouse_q_enabled = -1;
static int g_mouse_q_x = 320, g_mouse_q_y = 175, g_mouse_q_b;
static int g_mouse_q_live_idx = -1;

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

/* Host mouse-wheel events delivered to the guest UI (host/guest_wheel.c).
 * Real SDL2/Win32 wheel events and the headless SIMEARTH_WHEEL_SCRIPT test
 * timeline share this FIFO.  delta is in wheel notches (positive = wheel up,
 * i.e. scroll toward the start of the text). */
#define MAX_WHEEL_EV 64
struct HostWheelEv { int x, y, delta; };
static struct HostWheelEv g_wheel_ev[MAX_WHEEL_EV];
static int g_wheel_head, g_wheel_tail;

static void ui_queue_wheel(int x, int y, int delta)
{
    if (!delta) return;
    int gw = 640, gh = 350;
    video_get_size(&gw, &gh); /* larger than 640x350 on an expanded canvas */
    if (x > gw - 1) x = gw - 1;
    if (x < 0) x = 0;
    if (y > gh - 1) y = gh - 1;
    if (y < 0) y = 0;
    if (trace_enabled())
        trace_log("[INPUT] wheel %d,%d delta=%d\n", x, y, delta);
    int next = (g_wheel_tail + 1) % MAX_WHEEL_EV;
    if (next == g_wheel_head) return; /* queue full: drop */
    g_wheel_ev[g_wheel_tail].x = x;
    g_wheel_ev[g_wheel_tail].y = y;
    g_wheel_ev[g_wheel_tail].delta = delta;
    g_wheel_tail = next;
    runtime_wheel_notify();
}

/* Scripted wheel timeline: SIMEARTH_WHEEL_SCRIPT="ms:x:y:delta;..." */
#define MAX_WHEEL_SCRIPT_EV 128
struct WheelScriptEv { unsigned long ms; int x, y, delta; };
static struct WheelScriptEv g_wheel_script_ev[MAX_WHEEL_SCRIPT_EV];
static int g_wheel_script_n;
static int g_wheel_script_i;
static int g_wheel_script_parsed;

static void parse_wheel_script(void)
{
    if (g_wheel_script_parsed) return;
    g_wheel_script_parsed = 1;
    const char *ws = getenv("SIMEARTH_WHEEL_SCRIPT");
    if (!ws || !*ws) return;
    const char *q = ws;
    while (*q && g_wheel_script_n < MAX_WHEEL_SCRIPT_EV) {
        unsigned long t = 0;
        int x = 0, y = 0, d = 0, consumed = 0;
        if (sscanf(q, "%lu:%d:%d:%d%n", &t, &x, &y, &d, &consumed) == 4) {
            g_wheel_script_ev[g_wheel_script_n].ms = t;
            g_wheel_script_ev[g_wheel_script_n].x = x;
            g_wheel_script_ev[g_wheel_script_n].y = y;
            g_wheel_script_ev[g_wheel_script_n].delta = d;
            g_wheel_script_n++;
            q += consumed;
        }
        while (*q && *q != ';') q++;
        if (*q == ';') q++;
    }
}

static void wheel_script_poll(void)
{
    parse_wheel_script();
    if (g_wheel_script_i >= g_wheel_script_n) return;
    unsigned long now = script_ms();
    while (g_wheel_script_i < g_wheel_script_n &&
           now >= g_wheel_script_ev[g_wheel_script_i].ms) {
        const struct WheelScriptEv *e =
            &g_wheel_script_ev[g_wheel_script_i++];
        ui_queue_wheel(e->x, e->y, e->delta);
    }
}

/* Test-only live virtual-resolution timeline, standing in for interactive
 * window resizes in headless runs: SIMEARTH_VIRTUAL_SCRIPT="ms:WxH;..." */
struct VirtualEv { unsigned long ms; int w, h; int done; };
static struct VirtualEv g_virtual_ev[32];
static int g_virtual_ev_n;
static int g_virtual_ev_parsed;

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

/* Track guest-visible keys pressed by the real OS window so a focus loss can
 * synthesize the matching break events and input never sticks.  Each held
 * key is tracked by its host-key identity and its mapped guest AX word, so
 * remapped keys and two physical keys mapping to one guest scan still get
 * matched make/break edges and focus loss releases every make exactly once.
 * Host shortcuts (host_actions.h) are swallowed before this layer. */
#define MAX_HELD_GUEST_KEYS 32
struct HeldGuestKey { uint32_t id; uint16_t ax; };
static struct HeldGuestKey g_held_guest_keys[MAX_HELD_GUEST_KEYS];
static int g_held_guest_key_n;

/* For keys the host presses by itself.  No real key has these ids, so both can be
 * down. */
#define UI_GAME_KEY_ID 0x50000u

static void ui_guest_key_make_id(uint32_t id, uint16_t ax)
{
    uint8_t scan = (uint8_t)(ax >> 8);
    if (!scan || (scan & 0x80)) return;
    if (!id) id = scan;
    for (int i = 0; i < g_held_guest_key_n; i++) {
        if (g_held_guest_keys[i].id == id) return; /* already held */
    }
    if (g_held_guest_key_n < MAX_HELD_GUEST_KEYS) {
        g_held_guest_keys[g_held_guest_key_n].id = id;
        g_held_guest_keys[g_held_guest_key_n].ax = ax;
        g_held_guest_key_n++;
    }
    push_raw_event(ax);
    if ((id & 0xF0000u) != UI_GAME_KEY_ID)
        input_assist_repeat_down(&g_assist, id, ax, host_ms());
}

static void ui_guest_key_break_id(uint32_t id)
{
    if (!id) return;
    int found = -1;
    for (int i = 0; i < g_held_guest_key_n; i++) {
        if (g_held_guest_keys[i].id == id) { found = i; break; }
    }
    if (found < 0) return;  /* already released by focus-loss safety */
    input_assist_repeat_up(&g_assist, id);
    uint8_t scan = (uint8_t)(g_held_guest_keys[found].ax >> 8);
    g_held_guest_keys[found] = g_held_guest_keys[--g_held_guest_key_n];
    if (scan && !(scan & 0x80))
        push_raw_event((uint16_t)((((unsigned)(scan | 0x80)) << 8) | 0));
}

static void ui_guest_keys_release_all(void)
{
    int n = g_held_guest_key_n;
    for (int i = 0; i < n; i++) {
        uint8_t scan = (uint8_t)(g_held_guest_keys[i].ax >> 8);
        if (scan && !(scan & 0x80))
            push_raw_event((uint16_t)((((unsigned)(scan | 0x80)) << 8) | 0));
    }
    g_held_guest_key_n = 0;
    if (n && trace_enabled())
        trace_log("[HOST] focus-lost release keys=%d\n", n);
}

/* Pending printable key: real Win32 WM_CHAR / SDL2 SDL_TEXTINPUT carries the
 * keyboard-layout/shift/caps/AltGr translated character, while the key-down
 * provides the physical PC set-1 scan code.  The make is emitted when the
 * text arrives (or with a fallback on resolve) and the release still uses the
 * same guest scan.  Host shortcuts never enter this pending path. */
static struct {
    int active;
    int made;
    int keyup_seen;
    uint32_t id;
    uint8_t scan;
    uint8_t fallback_ascii;
} g_pending_key;

static void ui_pending_emit_make(uint8_t ascii)
{
    if (!g_pending_key.active || g_pending_key.made) return;
    uint16_t ax = (uint16_t)(((unsigned)g_pending_key.scan << 8) | ascii);
    g_pending_key.made = 1;
    ui_guest_key_make_id(g_pending_key.id, ax);
    if (trace_enabled())
        trace_log("[HOST] key pending scan=%02X ascii=%02X id=%02X\n",
                  g_pending_key.scan, ascii, (unsigned)g_pending_key.id);
}

static void ui_pending_resolve(void)
{
    if (!g_pending_key.active) return;
    if (!g_pending_key.made)
        ui_pending_emit_make(g_pending_key.fallback_ascii);
    if (g_pending_key.keyup_seen)
        ui_guest_key_break_id(g_pending_key.id);
    g_pending_key.active = 0;
    g_pending_key.made = 0;
    g_pending_key.keyup_seen = 0;
}

static void ui_pending_cancel(void)
{
    g_pending_key.active = 0;
    g_pending_key.made = 0;
    g_pending_key.keyup_seen = 0;
}

static void ui_pending_begin(uint32_t id, uint8_t scan, uint8_t fallback_ascii)
{
    ui_pending_resolve();
    if (!id) id = scan;
    memset(&g_pending_key, 0, sizeof g_pending_key);
    g_pending_key.active = 1;
    g_pending_key.id = id;
    g_pending_key.scan = scan;
    g_pending_key.fallback_ascii = fallback_ascii;
}

static void ui_pending_text(uint32_t unicode_cp)
{
    if (!g_pending_key.active || g_pending_key.made) return;
    uint8_t ascii = keymap_unicode_to_dos(unicode_cp);
    if (!ascii) ascii = g_pending_key.fallback_ascii;
    ui_pending_emit_make(ascii);
    if (g_pending_key.keyup_seen) {
        ui_guest_key_break_id(g_pending_key.id);
        g_pending_key.active = 0;
        g_pending_key.made = 0;
        g_pending_key.keyup_seen = 0;
    }
}

static void ui_pending_dead(void)
{
    /* Dead key: do not emit a guest make; the OS composes the accented
     * character on the next key's WM_CHAR/SDL_TEXTINPUT. */
    ui_pending_cancel();
}

static int ui_pending_keyup(uint32_t id)
{
    if (g_pending_key.active && g_pending_key.id == id) {
        g_pending_key.keyup_seen = 1;
        return 1;
    }
    return 0;
}

#ifdef SIMEARTH_HAS_REAL_INPUT
/* Route typed text; same contract as ui_host_key_down(). */
static int ui_overlay_char(uint32_t cp)
{
    if (g_ui_key_taken) return 1;
    int modal = host_ui_is_open(&g_host_ui);
    int taken = host_ui_char_event(&g_host_ui, cp) != HOST_UI_EVENT_IGNORED;
    if (taken && !modal) ui_pending_cancel();   /* its key press was held back */
    return modal || taken;
}
#endif

/* Forget half-finished host shortcuts.  Their key releases may go to an
 * overlay or dialog, and a stale "Alt pending" would later press Alt in the
 * guest with no release to follow. */
static void ui_alt_state_reset(void)
{
#ifdef SIMEARTH_USE_SDL2
    g_sdl_alt_down = 0;
    g_sdl_alt_pending = 0;
    g_sdl_alt_forwarded = 0;
#elif defined(_WIN32)
    g_win_alt_pending = 0;
    g_win_alt_forwarded = 0;
#endif
}

static void ui_shortcut_state_reset(void)
{
    ui_alt_state_reset();
    host_actions_release_all();
}

static void ui_release_all_input(void)
{
    ui_pending_cancel();
    ui_guest_keys_release_all();
    if (input_assist_mods(&g_assist) & ASSIST_ALT) ui_alt_state_reset();
    input_assist_reset(&g_assist);
#ifdef SIMEARTH_HAS_REAL_INPUT
    ui_mouse_release_all();
#endif
}

/* ---- host settings overlay callbacks / restart trigger ------------------ */

static int g_pause_while_open;          /* setting pause_while_open */

/* Only ever takes back its own pause, so the player's pause and speed stay. */
static void ui_overlay_pause_update(int open)
{
    guest_speed_pause(GUEST_PAUSE_OVERLAY, open && g_pause_while_open);
}

static void ui_host_ui_opened(void *user)
{
    (void)user;
    /* Capture input safely: release every guest-held key/button so opening
     * the overlay cannot leave stuck input; show the OS pointer while open. */
    ui_release_all_input();
    ui_shortcut_state_reset();
    ui_cursor_overlay_mode(1);
    ui_overlay_pause_update(1);
}

static void ui_host_ui_closed(void *user)
{
    (void)user;
    ui_cursor_overlay_mode(0);
    ui_overlay_pause_update(0);
}

static void ui_host_ui_log(void *user, const char *line)
{
    (void)user;
    if (!line) return;
    if (trace_enabled()) trace_log("%s\n", line);
    host_log_line("%s\n", line);
}

/* Only a person pressing the button may make a sound: scripted runs may have
 * a real sound device open. */
static int ui_host_ui_test_tone(void *user, int speaker)
{
    const char *script = getenv("SIMEARTH_UI_SCRIPT");
    (void)user;
    if (script && *script) return 0;
    return speaker ? audio_play_speaker_tone() : audio_play_test_tone();
}

static void ui_host_ui_meters(void *user, AudioMeters *out)
{
    (void)user;
    audio_get_meters(out);
}

/* ---- leaving ------------------------------------------------------------- */

static SaveUiLeave g_leave_request;

/* A test, not a person. */
static int ui_scripted(void)
{
    static const char *const scripted[] = {
        "SIMEARTH_HEADLESS", "SIMEARTH_UI_SCRIPT", "SIMEARTH_KEYS",
        "SIMEARTH_KEY_SCRIPT", "SIMEARTH_MOUSE_SCRIPT" };
    const char *v;
    for (size_t i = 0; i < sizeof scripted / sizeof scripted[0]; i++)
        if ((v = getenv(scripted[i])) != NULL && *v) return 1;
    return 0;
}

/* Only a person can answer a question.  SIMEARTH_ASK_BEFORE_CLOSE=1 or 0
 * decides it for tests. */
static int ui_asks_before_leaving(void)
{
    const char *v = getenv("SIMEARTH_ASK_BEFORE_CLOSE");
    if (!SAVE_TXN_SUPPORTED || !g_ui_cpu) return 0;
    if (v && *v) return *v != '0';
    return !ui_scripted() && g_ui_active;
}

static int ui_asks_restart(void *user)
{
    (void)user;
    return ui_asks_before_leaving() && save_service_unsaved(g_ui_cpu);
}

static int ui_ask_save_name(const char *title, char *out, size_t n)
{
    return (int)file_dialog_ask_save(g_ui_cpu, title, out, n);
}

/* ---- recovery after a crash (docs/RECOVERY.md) --------------------------- */

static char g_recover_path[HOST_PATH_MAX], g_recover_label[300];

/* Note the player's saves, so that older copies are not offered. */
static void recover_poll(void)
{
    static unsigned seen;
    if (seen == save_service_player_saves()) return;
    seen = save_service_player_saves();
    save_session_saved(save_service_player_saved());
}

/* The game's main screen is ready. */
static int recover_load(void *user, CPU *cpu)
{
    (void)user; (void)cpu;
    return !save_ui_load(g_recover_path, g_recover_label);
}

int host_apply_save_recovery(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err;
    (void)errsz;
    if (v->i) (void)save_session_begin();
    else save_session_end();
    return 0;
}

/* The game starts now. */
static void recover_start(int on)
{
    save_index_on_add(save_session_copy);
    if (on) (void)save_session_begin();
    if (g_recover_path[0]) (void)guest_command_submit_call(recover_load, NULL, 0, 0);
}

static void ui_show_window(void);

/* Returns 1 when it is time to end the game. */
static int ui_leave_poll(void)
{
    static SaveUiLeave leaving;     /* decided; the last autosave may still run */
    static int saved;
    SaveUiLeave how = g_leave_request;
    g_leave_request = (SaveUiLeave)0;
    if (how && !leaving) autosave_withdraw(host_ms());
    if (leaving) {
        how = leaving;
    } else if (!how) {
        how = save_ui_leave_ready();
        saved = how && save_ui_leave_saved();
    } else if (ui_asks_before_leaving() && !save_ui_may_leave(g_ui_cpu, how)) {
        ui_show_window();       /* a minimized window can be closed too */
        how = (SaveUiLeave)0;
    }
    if (!how) return 0;
    leaving = how;
    if (!autosave_leave(g_ui_cpu, saved, host_ms())) return 0;
    if (how == SAVE_UI_RESTART) g_restart_pending = 1;
    if (trace_enabled())
        trace_log("[HOST] leaving: %s\n", how == SAVE_UI_RESTART ? "restart" : "close");
    return 1;
}

static unsigned ui_host_ui_mute_sources(void *user)
{
    (void)user;
    return audio_mute_sources();
}

static int ui_check_host_restart(void)
{
    if (!host_ui_take_restart_request(&g_host_ui)) return g_restart_pending ? 1 : 0;
    g_leave_request = SAVE_UI_RESTART;
    host_log_line("Lovelock %s restart requested from settings overlay\n",
                  SIMEARTH_VERSION);
    if (trace_enabled())
        trace_log("[UI] host_restart_requested\n");
    return 0;                   /* ui_leave_poll() decides */
}

/* ---- host shortcuts ------------------------------------------------------
 * Actions main.c owns.  Other features register their own the same way. */

static void ui_toggle_fullscreen(void);

static void ui_action_overlay(void *user)
{
    (void)user;
    host_ui_key_event(&g_host_ui, HOST_UI_KEY_F9);
}

static void ui_action_fullscreen(void *user)
{
    (void)user;
    ui_toggle_fullscreen();
}

/* ui_host_key_down() opens the page before it reads another key, so nothing
 * typed right after the shortcut reaches the game. */
static void ui_action_reference(void *user)
{
    (void)user;
    g_ui_page_req = HOST_PAGE_REFERENCE;
}

static void ui_action_settings(void *user)
{
    (void)user;
    g_ui_page_req = HOST_UI_PAGE_SETTINGS;
}

static enum UiShotAction g_ui_shot_actions[] = {
    UI_SHOT_SAVE, UI_SHOT_COPY, UI_SHOT_REVEAL
};

/* Taken later from the poll loop, outside the key handler. */
static void ui_action_screenshot(void *user)
{
    g_ui_screenshot_req = *(const enum UiShotAction *)user;
}

/* Speed shortcuts only record a wish; the game's main loop acts on it
 * (host/guest_speed.h). */
static void ui_action_pause(void *user)
{
    (void)user;
    guest_speed_toggle_pause(host_ms());
}

static const int g_ui_speed_dir[] = { 1, -1 };

static void ui_action_speed(void *user)
{
    guest_speed_step(*(const int *)user, host_ms());
}

static void ui_action_turbo(void *user)
{
    (void)user;
    guest_speed_turbo(1, host_ms());
}

static void ui_action_turbo_end(void *user)
{
    (void)user;
    guest_speed_turbo(0, host_ms());
}

/* Input for the game, defined with the other gamepad code below. */
static void ui_action_click(void *user);
static void ui_action_click_end(void *user);
static void ui_action_hold(void *user);
static void ui_action_game_key(void *user);
static void ui_action_game_key_end(void *user);
static void ui_action_switch_view(void *user);
static void ui_action_switch_view_end(void *user);

static const int g_ui_button[] = { 0, 1 };
/* What the keyboard sends the game: scan code and character. */
enum { UI_KEY_ESC = 0x011B, UI_KEY_CTRL_E = 0x1205, UI_KEY_CTRL_M = 0x320D };
static const uint16_t g_ui_game_key[] = { UI_KEY_ESC, UI_KEY_CTRL_E, UI_KEY_CTRL_M };

static const int g_ui_slot[SAVE_UI_SLOTS] = { 1, 2, 3 };

static void ui_action_quick_save(void *user)
{
    save_ui_quick_save(*(const int *)user);
}

static void ui_action_quick_load(void *user)
{
    save_ui_quick_load(*(const int *)user);
}

static void ui_action_clean_saves(void *user)
{
    (void)user;
    save_retention_ask();
}
static void ui_action_undo(void *user) { (void)user; map_undo_request(0); }
static void ui_action_redo(void *user) { (void)user; map_undo_request(1); }

/* ---- reading aloud (host/speech_out.h) ---------------------------------- */

static int g_speech, g_speech_rate;     /* as the settings say now */
static int g_speech_toggle;

static void ui_speech_apply(void) { speech_out_set(g_speech, g_speech_rate); }

/* For the pages shown without the game. */
static void ui_speech_watch(HostPages *pages) { speech_out_poll(pages, host_ms()); }

static void ui_speech_start(void)
{
    g_speech = g_host_settings.value[HOST_UI_SET_SPEECH].i;
    g_speech_rate = g_host_settings.value[HOST_UI_SET_SPEECH_RATE].i;
    preboot_set_watch(ui_speech_watch);
    ui_speech_apply();
}

static void ui_speech_poll(HostPages *pages)
{
    if (g_speech_toggle) {
        int want = !host_speech_on();
        g_speech_toggle = 0;
        if (g_speech != want) host_ui_step_setting(&g_host_ui, HOST_UI_SET_SPEECH, 1);
        host_ui_clear_message(&g_host_ui);
        if (g_speech != want) {         /* fixed by the command line: just for now */
            g_speech = want;
            ui_speech_apply();
        }
        host_osd_show(want ? host_text("speech.on", "Speech on") :
                             host_text("speech.off", "Speech off"),
                      HOST_OSD_BRIEF_MS, host_ms());
    }
    speech_out_poll(pages, host_ms());
}

static void ui_action_speech(void *user)
{
    (void)user;
    g_speech_toggle = 1;
}

static void ui_action_speech_read(void *user)
{
    (void)user;
    host_speech_read_all(host_ui_pages(&g_host_ui));
}

static const HostActionDef g_ui_actions[] = {
    { HOST_ACTION_OVERLAY, "Open or close the menu", "F9, Pad:Start",
      ui_action_overlay, NULL, NULL, 1 },
    { "settings", "Open or close settings", "Ctrl+F9",
      ui_action_settings, NULL, NULL, 1 },
    { "fullscreen", "Toggle fullscreen", "F11, Alt+Enter",
      ui_action_fullscreen, NULL, NULL, 1 },
    { "screenshot", "Save a screenshot", "F12",
      ui_action_screenshot, NULL, &g_ui_shot_actions[0], 1 },
    { "screenshot_copy", "Copy the last screenshot", "Ctrl+F12",
      ui_action_screenshot, NULL, &g_ui_shot_actions[1], 1 },
    { "screenshot_reveal", "Show the last screenshot", "Shift+F12",
      ui_action_screenshot, NULL, &g_ui_shot_actions[2], 1 },
    { "reference", "Open or close the reference", "Ctrl+F2",
      ui_action_reference, NULL, NULL, 0 },
    { "pause", "Pause or resume", "Pause, Pad:RB", ui_action_pause, NULL, NULL, 0 },
    { "speed_down", "Slower", "Ctrl+F6, Pad:LT",
      ui_action_speed, NULL, (void *)&g_ui_speed_dir[1], 0 },
    { "speed_up", "Faster", "Ctrl+F7, Pad:RT",
      ui_action_speed, NULL, (void *)&g_ui_speed_dir[0], 0 },
    { "turbo", "Turbo while held", "F10",
      ui_action_turbo, ui_action_turbo_end, NULL, 0 },
    { "quick_save_1", "Quick-save to slot 1", "Ctrl+1",
      ui_action_quick_save, NULL, (void *)&g_ui_slot[0], 0 },
    { "quick_save_2", "Quick-save to slot 2", "Ctrl+2",
      ui_action_quick_save, NULL, (void *)&g_ui_slot[1], 0 },
    { "quick_save_3", "Quick-save to slot 3", "Ctrl+3",
      ui_action_quick_save, NULL, (void *)&g_ui_slot[2], 0 },
    { "quick_load_1", "Quick-load slot 1", "Ctrl+Shift+1",
      ui_action_quick_load, NULL, (void *)&g_ui_slot[0], 0 },
    { "quick_load_2", "Quick-load slot 2", "Ctrl+Shift+2",
      ui_action_quick_load, NULL, (void *)&g_ui_slot[1], 0 },
    { "quick_load_3", "Quick-load slot 3", "Ctrl+Shift+3",
      ui_action_quick_load, NULL, (void *)&g_ui_slot[2], 0 },
    { "clean_saves", "Remove old backups and autosaves", "",
      ui_action_clean_saves, NULL, NULL, 0 },
    { "undo", "Undo a land edit", "Ctrl+Backspace",
      ui_action_undo, NULL, NULL, 0 },
    { "redo", "Redo a land edit", "Ctrl+Shift+Backspace",
      ui_action_redo, NULL, NULL, 0 },
    /* The gamepad's layout follows the SNES game (docs/GAMEPAD.md). */
    { "click", "Left mouse button", "Pad:A",
      ui_action_click, ui_action_click_end, (void *)&g_ui_button[0], 0 },
    { "right_click", "Right mouse button", "Pad:X",
      ui_action_click, ui_action_click_end, (void *)&g_ui_button[1], 0 },
    { "cancel", "Cancel in the game", "Pad:B",
      ui_action_game_key, ui_action_game_key_end, (void *)&g_ui_game_key[0], 0 },
    { "edit_window", "Edit window", "Pad:Y",
      ui_action_game_key, ui_action_game_key_end, (void *)&g_ui_game_key[1], 0 },
    { "map_window", "Map window", "Pad:LB",
      ui_action_game_key, ui_action_game_key_end, (void *)&g_ui_game_key[2], 0 },
    { "switch_view", "Switch Edit and Map", "Pad:Back",
      ui_action_switch_view, ui_action_switch_view_end, NULL, 0 },
    { "speech", "Read menus aloud on or off", "Ctrl+F10",
      ui_action_speech, NULL, NULL, 0 },
    { "speech_read", "Read this page again", "Ctrl+Shift+F10",
      ui_action_speech_read, NULL, NULL, 0 },
    { "hold_click", "Hold or let go of left button", "",
      ui_action_hold, NULL, (void *)&g_ui_button[0], 0 },
    { "hold_right_click", "Hold or let go of right button", "",
      ui_action_hold, NULL, (void *)&g_ui_button[1], 0 },
};

/* Tell the player what a speed shortcut did. */
static void ui_speed_notice(const GuestSpeedNotice *n)
{
    static const struct { const char *run, *run_en, *paused, *paused_en; }
        text[] = {      /* by GUEST_SPEED_* */
        { "osd.speed.fast", "Speed: Fast",
          "osd.paused.fast", "Paused (Fast)" },
        { "osd.speed.moderate", "Speed: Moderate",
          "osd.paused.moderate", "Paused (Moderate)" },
        { "osd.speed.slow", "Speed: Slow",
          "osd.paused.slow", "Paused (Slow)" },
        { "osd.paused", "Paused", "osd.paused", "Paused" },
        { "osd.speed.ultra", "Speed: Ultra Fast",
          "osd.paused.ultra", "Paused (Ultra Fast)" },
        { "osd.speed.uncapped", "Speed: Uncapped",
          "osd.paused.uncapped", "Paused (Uncapped)" },
    };
    const char *s;
    unsigned long ms = HOST_OSD_BRIEF_MS;
    switch (n->kind) {
        case GUEST_SPEED_NOTICE_TURBO:
            s = host_text("osd.turbo", "Turbo");
            ms = 0;             /* until the key goes up */
            break;
        case GUEST_SPEED_NOTICE_NO_PLANET:
            s = host_text("osd.no_planet", "No planet is loaded");
            break;
        case GUEST_SPEED_NOTICE_BUSY:
            s = host_text("osd.busy", "Not available right now");
            break;
        case GUEST_SPEED_NOTICE_PAUSED:
            s = host_text(text[n->speed].paused, text[n->speed].paused_en);
            break;
        default:
            s = host_text(text[n->speed].run, text[n->speed].run_en);
            break;
    }
    /* The game picture shows its text only once the pages are closed, and then the
     * planet runs again. */
    host_osd_show(s, ms, host_ms());
    if (n->kind == GUEST_SPEED_NOTICE_HELD)
        s = host_text("hub.time.held", "Time runs again when this menu closes.");
    host_hub_notice(s, n->kind == GUEST_SPEED_NOTICE_BUSY ||
                       n->kind == GUEST_SPEED_NOTICE_NO_PLANET);
    if (trace_enabled()) trace_log("[HOST] osd \"%s\"\n", s);
}

/* ---- guide (docs/GUIDE.md) ------------------------------------------------
 * Only reads the game, between simulation steps, and only while it is on. */
#define UI_GUIDE_MS 100ul

static void ui_guide_main_loop(CPU *cpu)
{
    static unsigned long next_ms;
    unsigned long now = host_ms();
    if ((long)(now - next_ms) < 0) return;
    next_ms = now + UI_GUIDE_MS;
    GuideSample s;
    guide_sample_read(cpu->mem, MEM_SIZE, &s);
    s.user_pause = guest_speed_pause_held(GUEST_PAUSE_USER);
    s.saves = save_service_player_saves();
    int front = s.state.planet_loaded ? guest_windows_front(cpu->mem, MEM_SIZE) : -1;
    const char *card = guide_cards_watch(front, guest_windows_dialog(cpu->mem, MEM_SIZE));
    if (card && trace_enabled()) trace_log("[HOST] guide shows %s\n", card);
    if (guide_goals_shown()) {
        GoalSample gs;
        guide_goals_read(cpu->mem, MEM_SIZE, &gs);
        unsigned got = guide_goals_watch(&gs);
        for (int i = 0; i < GUIDE_GOALS && trace_enabled(); i++)
            if (got >> i & 1)
                trace_log("[HOST] guide goal %s age=%u biomass=%d population=%d\n",
                          guide_goals_id((GuideGoal)i), (unsigned)gs.state.time_age,
                          (int)gs.biomass, (int)gs.population);
    }
    if (!guide_checklist_shown()) return;
    unsigned did = guide_checklist_watch(&s);
    for (int i = 0; i < GUIDE_STEPS && trace_enabled(); i++)
        if (did >> i & 1)
            trace_log("[HOST] guide done %s\n", guide_checklist_id((GuideStep)i));
}

static void ui_guide_hook(void)
{
    runtime_set_main_loop_hook(ui_guide_main_loop,
                               guide_checklist_shown() || guide_cards_shown() ||
                               guide_goals_shown());
}

static void ui_checklist_set(int on)
{
    guide_checklist_show(on);
    ui_guide_hook();
}

static void ui_cards_set(int on)
{
    guide_cards_show(on);
    ui_guide_hook();
}

static void ui_goals_set(int on)
{
    guide_goals_show(on);
    ui_guide_hook();
}

/* The player's choice, from the panel or the Guide page.  A value fixed for this
 * run cannot be saved, but it must not keep the panel on the picture. */
static void ui_guide_wish(int setting, int on)
{
    if (g_host_ui.s[setting].i != on) host_ui_step_setting(&g_host_ui, setting, 1);
    host_ui_clear_message(&g_host_ui);
}

static void ui_checklist_wish(int on)
{
    ui_guide_wish(HOST_UI_SET_CHECKLIST, on);
    if (guide_checklist_shown() != on) ui_checklist_set(on);
}

static void ui_cards_wish(int on)
{
    ui_guide_wish(HOST_UI_SET_SCREEN_CARDS, on);
    if (guide_cards_shown() != on) ui_cards_set(on);
}

static void ui_goals_wish(int on)
{
    ui_guide_wish(HOST_UI_SET_GOALS, on);
    if (guide_goals_shown() != on) ui_goals_set(on);
}

static void ui_cards_replay(void) { host_pages_close_all(host_ui_pages(&g_host_ui)); }

/* Every UI poll. */
static void ui_guide_poll(CPU *cpu)
{
    static unsigned long next_ms;
    if (guide_seen_take_change()) {
        char text[GUIDE_SEEN_TEXT];     /* saving loads it again */
        snprintf(text, sizeof text, "%s", guide_seen_text());
        host_ui_set_text(&g_host_ui, HOST_UI_SET_GUIDE_SEEN, text);
        host_ui_clear_message(&g_host_ui);
    }
    if (!guide_panel_wanted() || !cpu) return;
    unsigned long now = host_ms();
    if ((long)(now - next_ms) < 0) return;
    next_ms = now + UI_GUIDE_MS / 2;
    guide_panel_set_covered(guest_windows_dialog(cpu->mem, MEM_SIZE));
    static HwRect logged;
    HwRect r = { 0, 0, 0, 0 };
    guide_panel_rect(&r);
    if (trace_enabled() && memcmp(&r, &logged, sizeof r)) {
        logged = r;
        trace_log("[HOST] guide panel %d,%d %dx%d\n", r.x, r.y, r.w, r.h);
    }
}

static void ui_guide_init(const char *seen, int checklist, int cards, int goals)
{
    guide_seen_load(seen);
    if (guide_panel_init(host_ui_pages(&g_host_ui)) != 0 ||
        guide_page_init(host_ui_pages(&g_host_ui)) != 0 ||
        guide_checklist_init(ui_checklist_wish) != 0 ||
        guide_goals_init(ui_goals_wish) != 0 ||
        guide_cards_init(ui_cards_wish, ui_cards_replay) != 0) return;
    if (cards) ui_cards_set(1);
    if (goals) ui_goals_set(1);
    if (checklist) ui_checklist_set(1);
}

/* ---- opening planets from outside (host/open_request.h) ------------------ */

/* The name for handing files to a running Lovelock; "" = do not.  Scripted runs must
 * never reach the player's own game, so they need SIMEARTH_INSTANCE. */
static void ui_instance_name(char *out, size_t n)
{
    const char *given = getenv("SIMEARTH_INSTANCE");
    out[0] = '\0';
    if (given) snprintf(out, n, "%s", given);
    else if (!ui_scripted() && !preboot_scripted()) open_handoff_default_name(out, n);
}

static void ui_dropped(const char *path)
{
    (void)open_request_submit(path, OPEN_FROM_DROP);
}

static void ui_open_poll(void)
{
    static char path[HOST_PATH_MAX];
    HostPages *pages = host_ui_pages(&g_host_ui);
    if (open_handoff_poll(open_request_enabled(), path, sizeof path)) {
        (void)open_request_submit(path, OPEN_FROM_OTHER_START);
        ui_show_window();
    }
    /* Pages would hide the reason. */
    if (open_request_poll(host_ms()) && pages && !host_pages_is_open(pages, SAVE_UI_PAGE))
        host_pages_close_all(pages);
    recents_page_poll();
}

static int ui_reveal(const char *path, char *err, size_t errsz)
{
    ScreenshotProvider p = g_ui_active && !ui_scripted()
        ? screenshot_desktop_provider(platform_main_window_handle())
        : screenshot_null_provider("not available in headless mode");
    return p.reveal(p.user, path, err, errsz);
}

#define UI_UNDO_MS 3000ul

static void ui_undo_poll(void)
{
    const char *s = map_undo_take_notice();
    if (!s) return;
    host_osd_show(s, UI_UNDO_MS, host_ms());
    if (trace_enabled()) trace_log("[HOST] osd \"%s\"\n", s);
}

static void ui_packs_log(const char *line)
{
    host_log_line("%s\n", line);
    if (trace_enabled()) trace_log("%s\n", line);
}

/* The data folder is the current folder by now.  Needs the shortcuts. */
static void ui_packs_init(const char *enabled)
{
    static char dir[HOST_PATH_MAX];
    if (!host_path_abs("extensions", dir, sizeof dir)) return;
    packs_init(dir, ui_packs_log);
    packs_set_enabled(enabled);
    packs_scan();
    if (packs_page_register(&g_host_ui) != 0)
        fprintf(stderr, "[HOST] cannot add the extension packs page\n");
}

/* Runs on every UI poll; does nothing until a shortcut was used. */
static void ui_speed_poll(CPU *cpu)
{
    HostPages *pages = host_ui_pages(&g_host_ui);
    if (pages) host_pages_tick(pages, host_ms());
    if (guest_speed_busy() && cpu) {
        GuestState state;
        GuestSpeedNotice n;
        guest_state_read(cpu->mem, MEM_SIZE, &state);
        guest_speed_expire(state.planet_loaded, host_ms());
        if (guest_speed_take_notice(&n)) ui_speed_notice(&n);
    }
    /* The speed that follows may take a while to apply, or need a planet. */
    if (!guest_speed_turbo_on()) host_osd_drop_lasting();
    if (guest_command_busy()) guest_command_expire(host_ms());
    ui_open_poll();
    ui_undo_poll();
    save_ui_poll(host_ms());
    autosave_poll(cpu, host_ms());
    save_retention_poll(host_ms());
    recover_poll();
    host_hub_poll(host_ms());
    ui_guide_poll(cpu);
    host_saves_poll();
    bundle_page_poll();
    assist_page_poll(host_ms());
    if (host_osd_text()[0]) host_osd_poll(host_ms());
    ui_speech_poll(pages);
}

/* ---- the F9 menu -------------------------------------------------------- */

static void ui_hub_state(void *user, GuestState *out)
{
    guest_state_read(((CPU *)user)->mem, MEM_SIZE, out);
}

static const char *ui_hub_load(void *user, CPU *cpu)
{
    char path[HOST_PATH_MAX];
    (void)user;
    switch (file_dialog_choose_planet(path, sizeof path)) {
        case FILE_DIALOG_RESULT_CHOSEN:
            save_ui_load(path, host_path_base(path));
            return NULL;
        case FILE_DIALOG_RESULT_CANCELLED:
            return "";
        default:
            break;
    }
    if (file_dialog_last_error()[0])
        fprintf(stderr, "[DIALOG] load: %s\n", file_dialog_last_error());
    save_ui_load_in_game(cpu);
    return NULL;
}

static void ui_hub_restart(void *user)
{
    (void)user;
    host_ui_ask_restart(&g_host_ui);
}

static int ui_hub_quit(void *user)
{
    (void)user;
    if (!ui_asks_before_leaving()) return 0;
    g_leave_request = SAVE_UI_CLOSE;
    return 1;
}

static void ui_hub_init(CPU *cpu)
{
    HostHubHost host = { cpu, ui_hub_state, ui_hub_load, ui_hub_restart,
                         ui_host_ui_log, ui_hub_quit };
    host_hub_register(host_ui_pages(&g_host_ui), &host);
}

static uint32_t ui_key_char(uint16_t code);

static void ui_actions_log(const char *line)
{
    if (trace_enabled()) trace_log("%s\n", line);
}

/* The overlay's shortcut as its close hint shows it. */
static const char *ui_close_key(void *user, char *buf, size_t bufsz)
{
    int i = host_action_find(HOST_ACTION_OVERLAY);
    (void)user;
    buf[0] = '\0';
    for (int s = 0; s < HOST_ACTION_SLOTS && !buf[0]; s++) {
        HostBinding b = host_action_binding(i, s);
        if (b.kind == HOST_BIND_KEY && !host_binding_types(b))
            host_binding_label(b, buf, bufsz);
    }
    return buf;
}

/* host.ini keeps its shortcuts in host.shortcuts.ini. */
static void ui_beside_prefs(const char *prefs, const char *name, char *out, size_t outsz)
{
    size_t n = strlen(prefs);
    if (n > 4 && !strcmp(prefs + n - 4, ".ini")) n -= 4;
    snprintf(out, outsz, "%.*s.%s", (int)n, prefs, name);
}

static int g_prefs_default;     /* prefs_path is the player's own, not a given one */

/* Safe mode has no prefs_path, so its list starts empty and is not saved.  Nor may a
 * test put its planets on the player's list. */
static void ui_recents_init(const char *prefs_path)
{
    char native[1100] = "", file[HOST_PATH_MAX];
    if (prefs_path[0] && !(g_prefs_default && ui_scripted()))
        ui_beside_prefs(prefs_path, "recents.txt", native, sizeof native);
    if (!host_path_from_native(native, file, sizeof file)) file[0] = '\0';
    recents_init(file);
    save_service_on_file(recents_note);
    if (recents_page_init(host_ui_pages(&g_host_ui), ui_reveal) != 0)
        fprintf(stderr, "[HOST] cannot add the recent planets page\n");
}

/* Needs host_ui_init() first. */
static void ui_actions_init(CPU *cpu, const char *prefs_path)
{
    HostActionsEnv env;
    char err[1200], path[1100];
    memset(&env, 0, sizeof env);
    env.guest_hotkeys = cpu->mem + SIMEARTH_SYM_HOTKEY_LOOKUP_TABLE_LINEAR;
    env.guest_hotkey_n = HOST_GUEST_HOTKEYS;
    env.guest_menu_keys = cpu->mem + SIMEARTH_SYM_MENU_KEY_TABLE_LINEAR;
    env.guest_menu_key_n = HOST_GUEST_MENU_KEYS;
    env.keymap = &g_host_keymap;
    env.key_char = ui_key_char;
    env.log = ui_actions_log;
    host_actions_init(&env);
    for (size_t i = 0; i < sizeof g_ui_actions / sizeof g_ui_actions[0]; i++)
        if (host_action_register(&g_ui_actions[i], err, sizeof err) < 0)
            fprintf(stderr, "[HOST] shortcut: %s\n", err);
    err[0] = '\0';
    if (prefs_path[0]) {
        ui_beside_prefs(prefs_path, "shortcuts.ini", path, sizeof path);
        if (host_profiles_load(path, err, sizeof err) != 0)
            fprintf(stderr, "[HOST] shortcuts: %s\n", err);
    }
    host_shortcuts_page_register(host_ui_pages(&g_host_ui), err);
    profiles_page_register(&g_host_ui);
    host_reference_page_register(host_ui_pages(&g_host_ui));
    const char *missing = host_reference_missing_action();
    if (missing)
        fprintf(stderr, "[HOST] reference: no topic describes shortcut '%s'\n",
                missing);
    host_osd_init(host_ui_pages(&g_host_ui));
    save_ui_init(host_ui_pages(&g_host_ui));
    save_ui_set_ask_name(ui_ask_save_name);
    g_ui_cpu = cpu;
    ui_recents_init(prefs_path);
    ui_hub_init(cpu);
}

/* ---- scripted headless overlay input (tests) ----------------------------
 * SIMEARTH_UI_SCRIPT="ms:key:F9;ms:char:41;ms:str:text;ms:mouse:x:y:btn:down;
 *                     ms:move:x:y;ms:motion:dx:dy;ms:wheel:x:y:notches;ms:snap:name;
 *                     ms:shot:save|copy|reveal;ms:clip:text;
 *                     ms:press|down|up:CTRL+V;
 *                     ms:window:focus|blur|minimize|restore;
 *                     0:window:start-unfocused;..."
 * only read when explicitly set; default runs are untouched.  Events drive
 * the same HostUi state machine as real window input and work without a
 * window (SIMEARTH_HEADLESS=1).
 *
 * Positions are client px of the overlay surface, never guest px.  Without a
 * window the client area is 640x350 at scale 1, or whatever
 * SIMEARTH_UI_CLIENT="WxH" or "WxH:full" (fullscreen geometry) says.  snap
 * writes the composed client area to work/ui_<name>.ppm.
 *
 * press/down/up go through the backend's own key handler (ui_wndproc or the
 * SDL event loop), so they also reach the guest when no page is open.  clip
 * fills the in-memory clipboard that replaces the real one in these runs.
 * button:x:y:btn:down is one mouse event of the backend (client px); btn -1
 * only moves.
 * window goes through the backend's window event handler; no window changes.
 * start-unfocused makes the SDL2 start check find no focus, because SDL's dummy
 * driver always gives it.
 *
 * ms:drop:PATH drops a file on the window; paths over 63 characters are cut.
 *
 * ms:motion:dx:dy moves the mouse by that much client px, as a hand would, and
 * sends the event to the backend.  Only without a window; it starts at the center.
 *
 * ms:pad:connect, pad:disconnect, pad:down|up|press:A and pad:axis:LX:32767 are
 * a gamepad.  In an SDL2 build with a window (SDL_VIDEODRIVER=dummy) they come
 * from a gamepad that SDL makes up.
 *
 * ms:close acts like the window's close button and ms:quit like the system
 * ending the program. */
#define UI_SCRIPT_MAX_EV 256
enum UiScriptKind {
    UI_SCRIPT_KEY = 1, UI_SCRIPT_CHAR, UI_SCRIPT_MOUSE, UI_SCRIPT_MOVE,
    UI_SCRIPT_WHEEL, UI_SCRIPT_SNAP, UI_SCRIPT_SHOT, UI_SCRIPT_NATIVE,
    UI_SCRIPT_CLICK, UI_SCRIPT_BUTTON, UI_SCRIPT_MOTION,
    UI_SCRIPT_CLIP, UI_SCRIPT_WINDOW, UI_SCRIPT_STALL, UI_SCRIPT_DPI, UI_SCRIPT_WINPOS,
    UI_SCRIPT_CLOSE, UI_SCRIPT_QUIT, UI_SCRIPT_DROP, UI_SCRIPT_PAD, UI_SCRIPT_CRASH
};
enum UiWindowEvent { UI_WIN_FOCUS, UI_WIN_BLUR, UI_WIN_MINIMIZE, UI_WIN_RESTORE };
struct UiScriptEv {
    unsigned long ms;
    int kind;
    int key;
    uint32_t ch;
    int x, y, button, down;
    char name[64];
};
static struct UiScriptEv g_ui_script[UI_SCRIPT_MAX_EV];
static int g_ui_script_n;
static int g_ui_script_i;
static int g_ui_script_parsed;
static int g_ui_script_unfocused;   /* window:start-unfocused */
static void ui_client_snapshot(const char *name);
static void ui_script_native_key(const char *name, int down);
static void ui_script_close(int by_system);
static void ui_script_drop(const char *path);
static void ui_script_window(enum UiWindowEvent event);
static void ui_script_native_button(int x, int y, int button, int down);
#ifndef __WIIU__
static void ui_script_native_motion(int x, int y);
#endif
static void ui_script_motion(int dx, int dy);
static void ui_script_button(int x, int y, int button, int down);
static void ui_pad_script(const char *what);

static HostClipboardMemory g_script_clip;

/* The real clipboard belongs to interactive windows only. */
static void ui_clipboard_init(void)
{
    static HostClipboard memory;
    const char *spec = getenv("SIMEARTH_UI_SCRIPT");
    if (spec && *spec) {
        memory = host_clipboard_memory(&g_script_clip);
        host_clipboard_use(&memory);
    } else if (g_ui_active) {
        host_clipboard_use(host_clipboard_platform(platform_main_window_handle()));
    }
}

static void ui_script_add_native(unsigned long ms, const char *name, size_t n,
                                 int down)
{
    if (g_ui_script_n >= UI_SCRIPT_MAX_EV) return;
    struct UiScriptEv *e = &g_ui_script[g_ui_script_n];
    if (!n || n >= sizeof e->name) return;
    memset(e, 0, sizeof *e);
    e->ms = ms; e->kind = UI_SCRIPT_NATIVE; e->down = down;
    for (size_t i = 0; i < n; i++)
        e->name[i] = (char)toupper((unsigned char)name[i]);
    g_ui_script_n++;
}

/* "CTRL+V": press left to right, release right to left. */
static void ui_script_add_chord(unsigned long ms, const char *s, size_t n,
                                int down, int up)
{
    if (down)
        for (size_t a = 0, b; a < n; a = b + 1) {
            for (b = a; b < n && s[b] != '+';) b++;
            ui_script_add_native(ms, s + a, b - a, 1);
        }
    if (up)
        for (size_t b = n, a; b > 0; b = a ? a - 1 : 0) {
            for (a = b; a > 0 && s[a - 1] != '+';) a--;
            ui_script_add_native(ms, s + a, b - a, 0);
        }
}

static int ui_script_key_from_name(const char *name, size_t len, int *out)
{
    static const struct { const char *name; int key; } keys[] = {
        { "UP", HOST_UI_KEY_UP }, { "DOWN", HOST_UI_KEY_DOWN },
        { "LEFT", HOST_UI_KEY_LEFT }, { "RIGHT", HOST_UI_KEY_RIGHT },
        { "ENTER", HOST_UI_KEY_ENTER }, { "RETURN", HOST_UI_KEY_ENTER },
        { "ESC", HOST_UI_KEY_ESCAPE }, { "ESCAPE", HOST_UI_KEY_ESCAPE },
        { "BACKSPACE", HOST_UI_KEY_BACKSPACE }, { "BS", HOST_UI_KEY_BACKSPACE },
        { "DELETE", HOST_UI_KEY_DELETE }, { "DEL", HOST_UI_KEY_DELETE },
        { "TAB", HOST_UI_KEY_TAB }, { "SPACE", HOST_UI_KEY_SPACE },
        { "HOME", HOST_UI_KEY_HOME }, { "END", HOST_UI_KEY_END },
        { "F9", HOST_UI_KEY_F9 }, { "BACKTAB", HOST_UI_KEY_BACKTAB },
        { "PGUP", HOST_UI_KEY_PAGE_UP }, { "PGDN", HOST_UI_KEY_PAGE_DOWN },
    };
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        size_t n = strlen(keys[i].name);
        if (n != len) continue;
        size_t j = 0;
        while (j < n &&
               tolower((unsigned char)name[j]) ==
               tolower((unsigned char)keys[i].name[j]))
            j++;
        if (j == n) {
            *out = keys[i].key;
            return 0;
        }
    }
    return -1;
}

static void ui_script_parse(void)
{
    if (g_ui_script_parsed) return;
    g_ui_script_parsed = 1;
    const char *spec = getenv("SIMEARTH_UI_SCRIPT");
    if (!spec || !*spec) return;
    const char *p = spec;
    while (*p && g_ui_script_n < UI_SCRIPT_MAX_EV) {
        while (*p == ' ' || *p == '\t' || *p == ';') p++;
        if (!*p) break;
        char *end = NULL;
        unsigned long ms = strtoul(p, &end, 10);
        if (end == p || *end != ':') break;
        p = end + 1;
        const char *seg = p;
        while (*p && *p != ';') p++;
        size_t segn = (size_t)(p - seg);
        if (*p == ';') p++;
        if (segn > 4 && strncmp(seg, "key:", 4) == 0) {
            int key = 0;
            if (ui_script_key_from_name(seg + 4, segn - 4, &key) != 0) continue;
            struct UiScriptEv *e = &g_ui_script[g_ui_script_n++];
            memset(e, 0, sizeof *e);
            e->ms = ms; e->kind = UI_SCRIPT_KEY; e->key = key;
        } else if (segn > 5 && strncmp(seg, "char:", 5) == 0) {
            char tmp[32];
            size_t n = segn - 5;
            if (n >= sizeof tmp) n = sizeof tmp - 1;
            memcpy(tmp, seg + 5, n);
            tmp[n] = '\0';
            char *ce = NULL;
            unsigned long cp = strtoul(tmp, &ce, 16);
            if (ce == tmp) continue;
            struct UiScriptEv *e = &g_ui_script[g_ui_script_n++];
            memset(e, 0, sizeof *e);
            e->ms = ms; e->kind = UI_SCRIPT_CHAR; e->ch = (uint32_t)cp;
        } else if (segn > 4 && strncmp(seg, "str:", 4) == 0) {
            for (size_t i = 4; i < segn && g_ui_script_n < UI_SCRIPT_MAX_EV; i++) {
                struct UiScriptEv *e = &g_ui_script[g_ui_script_n++];
                memset(e, 0, sizeof *e);
                e->ms = ms; e->kind = UI_SCRIPT_CHAR;
                e->ch = (uint32_t)(unsigned char)seg[i];
            }
        } else if ((segn > 6 && strncmp(seg, "mouse:", 6) == 0) ||
                   (segn > 7 && strncmp(seg, "button:", 7) == 0)) {
            int native = seg[0] == 'b';
            char tmp[96];
            size_t n = segn - 6 - (size_t)native;
            if (n >= sizeof tmp) n = sizeof tmp - 1;
            memcpy(tmp, seg + 6 + native, n);
            tmp[n] = '\0';
            int x = 0, y = 0, b = 0, d = 0;
            if (sscanf(tmp, "%d:%d:%d:%d", &x, &y, &b, &d) != 4) continue;
            struct UiScriptEv *e = &g_ui_script[g_ui_script_n++];
            memset(e, 0, sizeof *e);
            e->ms = ms; e->kind = native ? UI_SCRIPT_BUTTON : UI_SCRIPT_MOUSE;
            e->x = x; e->y = y; e->button = b; e->down = d;
        } else if (segn > 6 && strncmp(seg, "press:", 6) == 0) {
            ui_script_add_chord(ms, seg + 6, segn - 6, 1, 1);
        } else if (segn > 5 && strncmp(seg, "down:", 5) == 0) {
            ui_script_add_chord(ms, seg + 5, segn - 5, 1, 0);
        } else if (segn > 3 && strncmp(seg, "up:", 3) == 0) {
            ui_script_add_chord(ms, seg + 3, segn - 3, 0, 1);
        } else if (segn >= 5 && (strncmp(seg, "clip:", 5) == 0 ||
                                 strncmp(seg, "drop:", 5) == 0)) {
            struct UiScriptEv *e = &g_ui_script[g_ui_script_n++];
            memset(e, 0, sizeof *e);
            e->ms = ms; e->kind = seg[0] == 'c' ? UI_SCRIPT_CLIP : UI_SCRIPT_DROP;
            size_t n = segn - 5;
            if (n >= sizeof e->name) n = sizeof e->name - 1;
            memcpy(e->name, seg + 5, n);
        } else if ((segn == 5 && strncmp(seg, "close", 5) == 0) ||
                   (segn == 4 && strncmp(seg, "quit", 4) == 0)) {
            struct UiScriptEv *e = &g_ui_script[g_ui_script_n++];
            memset(e, 0, sizeof *e);
            e->ms = ms;
            e->kind = seg[0] == 'c' ? UI_SCRIPT_CLOSE : UI_SCRIPT_QUIT;
        } else if (segn > 6 && strncmp(seg, "stall:", 6) == 0) {
            struct UiScriptEv *e = &g_ui_script[g_ui_script_n++];
            memset(e, 0, sizeof *e);
            e->ms = ms; e->kind = UI_SCRIPT_STALL; e->key = atoi(seg + 6);
        } else if (segn > 4 && strncmp(seg, "dpi:", 4) == 0) {
            struct UiScriptEv *e = &g_ui_script[g_ui_script_n++];
            memset(e, 0, sizeof *e);
            e->ms = ms; e->kind = UI_SCRIPT_DPI; e->key = atoi(seg + 4);
        } else if (segn > 7 && strncmp(seg, "winpos:", 7) == 0) {
            int x, y;
            if (sscanf(seg + 7, "%d:%d", &x, &y) == 2) {
                struct UiScriptEv *e = &g_ui_script[g_ui_script_n++];
                memset(e, 0, sizeof *e);
                e->ms = ms; e->kind = UI_SCRIPT_WINPOS; e->x = x; e->y = y;
            }
        } else if (segn > 5 && strncmp(seg, "shot:", 5) == 0) {
            static const char *const acts[] = { "save", "copy", "reveal" };
            for (int a = 0; a < 3; a++) {
                if (strlen(acts[a]) != segn - 5 ||
                    strncmp(acts[a], seg + 5, segn - 5) != 0) continue;
                struct UiScriptEv *e = &g_ui_script[g_ui_script_n++];
                memset(e, 0, sizeof *e);
                e->ms = ms; e->kind = UI_SCRIPT_SHOT;
                e->key = UI_SHOT_SAVE + a;
            }
        } else if (segn > 6 && segn < 40 && strncmp(seg, "crash:", 6) == 0) {
            struct UiScriptEv *e = &g_ui_script[g_ui_script_n++];
            memset(e, 0, sizeof *e);
            e->ms = ms; e->kind = UI_SCRIPT_CRASH;
            memcpy(e->name, seg + 6, segn - 6);
        } else if (segn > 4 && segn < 60 && strncmp(seg, "pad:", 4) == 0) {
            struct UiScriptEv *e = &g_ui_script[g_ui_script_n++];
            memset(e, 0, sizeof *e);
            e->ms = ms; e->kind = UI_SCRIPT_PAD;
            memcpy(e->name, seg + 4, segn - 4);
        } else if (segn > 7 && strncmp(seg, "window:", 7) == 0) {
            static const char *const evs[] = { "focus", "blur", "minimize", "restore" };
            if (segn == 22 && strncmp(seg + 7, "start-unfocused", 15) == 0)
                g_ui_script_unfocused = 1;
            for (int a = 0; a < 4; a++) {
                if (strlen(evs[a]) != segn - 7 ||
                    strncmp(evs[a], seg + 7, segn - 7) != 0) continue;
                struct UiScriptEv *e = &g_ui_script[g_ui_script_n++];
                memset(e, 0, sizeof *e);
                e->ms = ms; e->kind = UI_SCRIPT_WINDOW; e->key = a;
            }
        } else if ((segn > 5 && strncmp(seg, "move:", 5) == 0) ||
                   (segn > 6 && strncmp(seg, "click:", 6) == 0) ||
                   (segn > 7 && strncmp(seg, "motion:", 7) == 0) ||
                   (segn > 6 && strncmp(seg, "wheel:", 6) == 0)) {
            int wheel = seg[0] == 'w', click = seg[0] == 'c', motion = seg[2] == 't';
            char tmp[96];
            size_t n = segn < sizeof tmp ? segn : sizeof tmp - 1;
            memcpy(tmp, seg, n);
            tmp[n] = '\0';
            int x = 0, y = 0, d = 0;
            if (wheel ? sscanf(tmp, "wheel:%d:%d:%d", &x, &y, &d) != 3
                      : sscanf(tmp, click ? "click:%d:%d" :
                                   motion ? "motion:%d:%d" : "move:%d:%d",
                               &x, &y) != 2) continue;
            struct UiScriptEv *e = &g_ui_script[g_ui_script_n++];
            memset(e, 0, sizeof *e);
            e->ms = ms;
            e->kind = wheel ? UI_SCRIPT_WHEEL :
                      click ? UI_SCRIPT_CLICK :
                      motion ? UI_SCRIPT_MOTION : UI_SCRIPT_MOVE;
            e->x = x; e->y = y; e->down = d;
        } else if (segn > 5 && strncmp(seg, "snap:", 5) == 0) {
            struct UiScriptEv *e = &g_ui_script[g_ui_script_n++];
            memset(e, 0, sizeof *e);
            e->ms = ms; e->kind = UI_SCRIPT_SNAP;
            size_t o = 0;
            for (size_t i = 5; i < segn && o + 1 < sizeof e->name; i++)
                if (isalnum((unsigned char)seg[i]) || seg[i] == '_')
                    e->name[o++] = seg[i];
        }
    }
    if (g_ui_script_n > 0 && trace_enabled())
        trace_log("[UI] script_events=%d\n", g_ui_script_n);
}

static void ui_screenshot_action(enum UiShotAction action);

/* ---- window title -------------------------------------------------------
 * The title follows documented guest state.  It is sampled a few times a second
 * from the ordinary UI poll and the native call is made only when the visible
 * text changes, so a running clock never causes per-frame title traffic. */
#define UI_TITLE_POLL_MS 250ul

static WindowTitle g_window_title;

static void ui_set_window_title(const char *utf8);

/* ---- map-cell inspector (docs/MAP_INSPECTOR.md) --------------------------
 * Costs one comparison per poll while off.  While on it reads guest RAM at most
 * 30 times a second and redraws only when the text or the pointer changed. */
#define UI_INSPECTOR_POLL_MS 33ul

static MapInspector g_inspector;

static void ui_inspector_init(int mode)
{
    map_inspector_init(&g_inspector, host_ui_pages(&g_host_ui));
    map_inspector_set_mode(&g_inspector, (MapInspectorMode)mode);
}

/* The game frame in the current window, or in the client area of a run without
 * one. */
#ifndef __WIIU__
static HostPresentView ui_client_view(void)
{
    int w = g_ui_headless_w, h = g_ui_headless_h, full = g_ui_headless_full;
#ifdef SIMEARTH_USE_SDL2
    if (g_sdl_ren) {
        SDL_GetRendererOutputSize(g_sdl_ren, &w, &h);
        full = g_sdl_fullscreen;
    }
#elif defined(_WIN32)
    if (g_ui_hwnd) {
        ui_current_client_size(&w, &h);
        full = g_win_fullscreen;
    }
#endif
    HostPresentView v = ui_present_view(w, h, full);
    video_get_size(&v.frame_w, &v.frame_h);
    return v;
}
#endif

static void ui_inspector_poll(CPU *cpu)
{
    static unsigned long next_ms;
    if (g_inspector.mode == MAP_INSPECTOR_OFF || !cpu) return;
    unsigned long now = host_ms();
    if (next_ms && (long)(now - next_ms) < 0) return;
    next_ms = (now + UI_INSPECTOR_POLL_MS) | 1ul;
    uint8_t palette[48];
    int w, h;
    video_get_palette16(palette);
    video_get_size(&w, &h);
#ifndef __WIIU__                /* there the overlay covers just the game */
    /* The legend shows the colors that are on screen. */
    host_present_colors(&g_present, &g_present_cfg, palette, 16, 1);
    HostPresentView view = ui_client_view();
    HostPresentRect at = { g_pointer_x, g_pointer_y, 1, 1 }, px;
    if (host_present_unmap(&g_present_cfg, &view, &at, &px))
        map_inspector_set_pointer(&g_inspector, px.x, px.y);
#endif
    if (map_inspector_update(&g_inspector, cpu->mem, MEM_SIZE, g_pointer_x,
                             g_pointer_y, w, h, palette) && trace_enabled()) {
        char line[512];
        map_inspector_describe(&g_inspector, line, sizeof line);
        trace_log("[HOST] inspector %s\n", line);
    }
    static HwRect logged;
    if (trace_enabled() && memcmp(&logged, &g_inspector.box, sizeof logged)) {
        logged = g_inspector.box;
        trace_log("[HOST] inspector box %d,%d %dx%d\n", logged.x, logged.y,
                  logged.w, logged.h);
    }
}

static void ui_title_poll(CPU *cpu)
{
    static unsigned long next_ms;
    static int started;
    unsigned long now = host_ms();
    if (!cpu || (started && (long)(now - next_ms) < 0)) return;
    started = 1;
    next_ms = now + UI_TITLE_POLL_MS;
    GuestState state;
    guest_state_read(cpu->mem, MEM_SIZE, &state);
    g_window_title.assisted = assist_active();
    if (!window_title_update(&g_window_title, &state)) return;
    ui_set_window_title(g_window_title.text);
    if (trace_enabled())
        trace_log("[HOST] title=\"%s\"\n", g_window_title.text);
}

/* No window is open.  Traced headless runs still log the title for tests. */
static void ui_title_poll_headless(CPU *cpu)
{
    static unsigned skip;
    ui_inspector_poll(cpu);
    if (!trace_enabled() || (skip++ & 15u)) return;
    ui_title_poll(cpu);
}

/* ---- planet dashboard and map viewer ------------------------------------
 * Both copy guest state between simulation steps, and only while open. */
#define UI_SAMPLE_MS 100ul

static Dashboard g_dashboard;
static MapView g_mapview;

/* 1 for the first sample after opening and then every UI_SAMPLE_MS. */
static int ui_sample_due(int sampled, unsigned long *next_ms)
{
    unsigned long now = host_ms();
    if (sampled && (long)(now - *next_ms) < 0) return 0;
    *next_ms = now + UI_SAMPLE_MS;
    return 1;
}

static void ui_dashboard_main_loop(CPU *cpu)
{
    static unsigned long next_ms;
    if (ui_sample_due(g_dashboard.sampled, &next_ms))
        dashboard_sample(&g_dashboard, cpu->mem, MEM_SIZE);
}

static unsigned long g_mapview_quiet_ms;    /* since the last step boundary */

/* Every UI poll.  A game message runs its own loop, so no boundary comes.  A
 * long gap between two polls is the computer's, not the game's. */
static void ui_mapview_watch(void)
{
    static unsigned long last_ms;
    unsigned long now = host_ms(), gap = now - last_ms;
    last_ms = now;
    if (!g_mapview.mem) return;
    g_mapview_quiet_ms += gap < 100 ? gap : 100;
    if (g_mapview_quiet_ms >= 1000) mapview_set_waiting(&g_mapview, 1);
}

static void ui_mapview_main_loop(CPU *cpu)
{
    static unsigned long next_ms;
    g_mapview_quiet_ms = 0;
    mapview_set_waiting(&g_mapview, 0);
    if (ui_sample_due(g_mapview.sampled, &next_ms))
        mapview_sample(&g_mapview, cpu->mem, MEM_SIZE);
}

static void ui_dashboard_active(void *user, int on)
{
    (void)user;
    runtime_set_main_loop_hook(ui_dashboard_main_loop, on);
}

static void ui_mapview_active(void *user, int on)
{
    (void)user;
    g_mapview_quiet_ms = 0;
    runtime_set_main_loop_hook(ui_mapview_main_loop, on);
}

/* Runs very often; the service itself waits between its checks. */
static void ui_audio_poll(void)
{
    static unsigned seen;
    audio_output_service();
    if (audio_output_changes() == seen) return;
    seen = audio_output_changes();
    AudioOutputStatus st;
    audio_output_status(&st);
    char line[400];
    snprintf(line, sizeof line, "[AUDIO] output backend=%s open=%d device=%s "
             "fallback=%d frames=%u", st.backend, st.open,
             st.device[0] ? st.device : "default", st.fallback, st.frames);
    ui_host_ui_log(NULL, line);
    host_audio_page_refresh();
}

/* ---- saved planets (docs/SAVE_MANAGER.md) --------------------------------- */

static const char *ui_saves_current(void *user)
{
    (void)user;
    return save_service_current_file();
}

static void ui_saves_load(void *user, const char *path, const char *label)
{
    (void)user;
    save_ui_load(path, label);
}

static int ui_saves_reveal(void *user, const char *path, char *err, size_t err_n)
{
    (void)user;
    ScreenshotProvider p = getenv("SIMEARTH_HEADLESS")
        ? screenshot_null_provider("not available in headless mode")
        : screenshot_desktop_provider(platform_main_window_handle());
    return p.reveal(p.user, path, err, err_n);
}

static SaveTrashResult ui_saves_trash(void *user, const char *path, char *err,
                                      size_t err_n)
{
    (void)user;
    /* Test runs must not fill the trash of the person at this computer. */
    if (getenv("SIMEARTH_HEADLESS")) return SAVE_TRASH_NONE;
#ifdef LOVELOCK_MAC_APP
    return mac_move_to_trash(path, err, err_n);
#else
    return save_trash_desktop(platform_main_window_handle(), path, err, err_n);
#endif
}

static void ui_saves_init(void)
{
    HostSavesHost host = { NULL, sim_runtime_game_dir(), ui_saves_current,
                           ui_saves_load, ui_saves_reveal, ui_saves_trash, NULL,
                           ui_host_ui_log };
    host_saves_register(host_ui_pages(&g_host_ui), &host);
}

#ifndef __WIIU__        /* no file windows, and no other computer to share with */
static int ui_bundle_choose(void *user, const char *suggest, char *out, size_t n,
                            char *err, size_t err_n)
{
    (void)user;
    FileDialogResult r = file_dialog_choose_bundle(suggest, out, n);
    if (r == FILE_DIALOG_RESULT_CHOSEN) return 1;
    if (r == FILE_DIALOG_RESULT_CANCELLED) return 0;
    if (r == FILE_DIALOG_RESULT_UNAVAILABLE)
        snprintf(err, err_n, "%s", host_text("bundle.no_window", "There is no file window "
                 "on this system.  Start Lovelock with --export-saves FILE or "
                 "--import-saves FILE instead."));
    else
        snprintf(err, err_n, host_text("bundle.window_failed", "The file window failed: %s"),
                 file_dialog_last_error());
    return -1;
}
#endif

static void ui_views_init(void)
{
    DashboardHost dash = { NULL, "work", sim_runtime_game_dir(),
                           ui_dashboard_active, ui_host_ui_log };
    MapViewHost map = { NULL, "work", sim_runtime_game_dir(),
                        ui_mapview_active, ui_host_ui_log };
    dashboard_init(&g_dashboard, &dash, host_ui_pages(&g_host_ui));
    mapview_init(&g_mapview, &map, host_ui_pages(&g_host_ui));
    events_page_init(host_ui_pages(&g_host_ui));
    ui_saves_init();
#ifndef __WIIU__
    BundleHost bundle = { NULL, sim_runtime_game_dir(), ui_bundle_choose, ui_host_ui_log };
    bundle_page_init(host_ui_pages(&g_host_ui), &bundle);
#endif
    assist_page_init(host_ui_pages(&g_host_ui), ui_host_ui_log);
}

/* Setting reduce_motion.  Auto asks the system again each time it is set. */
static void ui_motion_set(int setting)
{
    static int now;
    int on = host_motion_reduced(setting);
    if (on == now) return;
    now = on;
    host_osd_set_calm(on);
    host_ui_set_still(&g_host_ui, on);
    if (trace_enabled())
        trace_log("[HOST] reduced motion %s%s\n", on ? "on" : "off",
                  setting == HOST_MOTION_AUTO ? " (system)" : "");
}

/* ---- event log (docs/EVENT_LOG.md) --------------------------------------- */
#define UI_TOAST_MS 4000ul

static int g_event_toast;           /* setting event_toast */

/* Every UI poll. */
static void ui_events_poll(void)
{
    static uint32_t seen;
    const EventLogEntry *e, *show = NULL;
    events_page_poll();
    if (seen == event_log_latest()) return;
    /* A message about a save, for example, keeps its time on screen. */
    if (g_event_toast && host_osd_event_waits(host_ms())) return;
    /* Of several at once the newest is enough.  Map events are too many. */
    for (uint32_t s = seen; g_event_toast && (e = event_log_next(s)); s = e->serial)
        if (e->notice.kind != GUEST_NOTICE_MAP) show = e;
    seen = event_log_latest();
    if (!show || host_pages_modal_open(host_ui_pages(&g_host_ui))) return;
    char text[160];
    event_log_text(show, text, sizeof text);
    host_osd_show_event(text, UI_TOAST_MS, host_ms());
    if (trace_enabled()) trace_log("[HOST] osd \"%s\"\n", text);
}

/* ---- error page over the running game ----------------------------------- */

static const char *g_error_prefs = "";      /* prefs file, or "" */
static PageError g_error_page;
static int g_error_seen;                    /* host_error_total() on the page */
static int error_act(void *user, HostErrorAction action, char *msg, size_t msgsz);
static unsigned error_page_actions(const char **note);

static void error_page_closed(void *user)
{
    (void)user;
    host_error_clear();
    g_error_seen = 0;
}

static void error_page_init(void)
{
    PageErrorHost host = { NULL, error_act, error_page_closed, ui_host_ui_log };
    (void)page_error_init(&g_error_page, &host, host_ui_pages(&g_host_ui));
}

/* Saves and dialogs only record what went wrong.  The page opens here, where the
 * game waits for input, on top of any message box of its own. */
static void error_page_poll(void)
{
    /* Runs at every guest function entry, so the usual case comes first. */
    if (!host_error_total() || host_error_total() == g_error_seen ||
        !g_error_page.pages) return;
    const char *script = getenv("SIMEARTH_UI_SCRIPT");
    if (!g_ui_active && !(script && *script)) return;
    const char *note = NULL;
    unsigned actions = error_page_actions(&note);
    /* A newer error while the page is open is added to it. */
    if (page_error_open(&g_error_page, actions, note) == 0) {
        g_error_seen = host_error_total();
        host_error_mark_shown();
    }
}

/* ---- script holds (host/script_clock.h) ---------------------------------- */
static void evidence_exit(int code);
static void snap_script_poll(CPU *cpu, unsigned long late);

/* Every UI poll while holds are in use. */
static void script_clock_poll(void)
{
    unsigned long now = host_elapsed_ms();
    script_clock_advance(&g_script, now);
    /* Normally taken by script_hold_poll, when nothing is half drawn. */
    snap_script_poll(g_cpu, 200);
    if (script_clock_expired(&g_script, now)) {
        fprintf(stderr, "[SCRIPT] hold %s never came true (%lums)\n",
                g_script.hold[g_script.next].name, now - g_script.since);
        evidence_exit(4);
    }
}

/* INT 16h: the guest is asking for input, so no window is half drawn. */
static void script_hold_poll(CPU *cpu)
{
    snap_script_poll(cpu, 0);
    static int front = -2;
    ScriptView v;
    unsigned long held;
    script_view_read(&v, cpu->mem, MEM_SIZE);
    v.sampled = g_dashboard.sampled || g_mapview.sampled;
    GuestCursor pointer;
    guest_cursor_read(cpu->mem, MEM_SIZE, 0, &pointer);
    v.pointer_x = pointer.x;
    v.pointer_y = pointer.y;
    /* sim_step on the call stack: this poll is in the middle of a step. */
    for (int i = 0; v.state.paused && i < g_recomp_fn_depth && i < RECOMP_FN_STACK_MAX; i++)
        if (g_recomp_fn_stack[i] && !strcmp(g_recomp_fn_stack[i], "fn_0D93F"))
            v.stepping = 1;
    if (v.front_window != front && trace_enabled())
        trace_log("[SCRIPT] window %d in front at %lu+%lu ms\n", v.front_window,
                  g_script.ms, g_script.lag);
    front = v.front_window;
    const ScriptHold *h = script_clock_test(&g_script, &v, host_elapsed_ms(), &held);
    if (h) fprintf(stderr, "[SCRIPT] hold %s %lums\n", h->name, held);
}

static int host_ui_script_poll(void)
{
    if (runtime_vclock_active()) {
        tick_pump_once();       /* no tick thread: its timing would vary */
        if (runtime_vclock_expired()) return 1;
        watchdog_poll();
    }
    if (g_script.count) script_clock_poll();
    ui_script_parse();
    if (g_ui_script_i >= g_ui_script_n) return 0;
    unsigned long now = script_ms();
    while (g_ui_script_i < g_ui_script_n &&
           now >= g_ui_script[g_ui_script_i].ms) {
        const struct UiScriptEv *e = &g_ui_script[g_ui_script_i++];
        if (e->kind == UI_SCRIPT_KEY)
            host_ui_key_event(&g_host_ui, (HostUiKey)e->key);
        else if (e->kind == UI_SCRIPT_CHAR)
            host_ui_char_event(&g_host_ui, e->ch);
        else if (e->kind == UI_SCRIPT_MOUSE)
            host_ui_mouse_button(&g_host_ui, e->x, e->y, e->button, e->down);
        else if (e->kind == UI_SCRIPT_SHOT)
            ui_screenshot_action((enum UiShotAction)e->key);
        else if (e->kind == UI_SCRIPT_MOVE)
            host_ui_mouse_move(&g_host_ui, e->x, e->y);
        else if (e->kind == UI_SCRIPT_WHEEL)
            host_ui_mouse_wheel(&g_host_ui, e->x, e->y, e->down);
        else if (e->kind == UI_SCRIPT_SNAP)
            ui_client_snapshot(e->name);
        else if (e->kind == UI_SCRIPT_NATIVE)
            ui_script_native_key(e->name, e->down);
        else if (e->kind == UI_SCRIPT_WINDOW)
            ui_script_window((enum UiWindowEvent)e->key);
        else if (e->kind == UI_SCRIPT_CLICK)
        {
            ui_script_button(e->x, e->y, 0, 1);
            ui_script_button(e->x, e->y, 0, 0);
        }
        else if (e->kind == UI_SCRIPT_BUTTON)
            ui_script_button(e->x, e->y, e->button, e->down);
        else if (e->kind == UI_SCRIPT_MOTION)
            ui_script_motion(e->x, e->y);
        else if (e->kind == UI_SCRIPT_DPI)
            window_place_force_dpi(e->key);
#if defined(SIMEARTH_USE_SDL2) && !defined(__WIIU__)
        else if (e->kind == UI_SCRIPT_WINPOS)
            SDL_SetWindowPosition(g_sdl_win, e->x, e->y);
#endif
        else if (e->kind == UI_SCRIPT_CLIP)
            host_clipboard_memory_set(&g_script_clip, e->name, strlen(e->name));
        else if (e->kind == UI_SCRIPT_CRASH) {
            g_ui_script_i++;
            if (!strcmp(e->name, "kill")) platform_exit_process(9);
            crash_report_test_crash(e->name);
        }
        else if (e->kind == UI_SCRIPT_DROP)
            ui_script_drop(e->name);
        else if (e->kind == UI_SCRIPT_PAD)
            ui_pad_script(e->name);
        else if (e->kind == UI_SCRIPT_CLOSE)
            ui_script_close(0);
        else if (e->kind == UI_SCRIPT_QUIT)
            ui_script_close(1);
        if (ui_check_host_restart()) return 1;
    }
    return 0;
}

/* Give a run without a window its virtual client area. */
static void ui_headless_client_init(void)
{
    const char *spec = getenv("SIMEARTH_UI_CLIENT");
    int w = 0, h = 0;
    if (g_ui_active) return;
    if (spec && sscanf(spec, "%dx%d", &w, &h) == 2 &&
        w > 0 && h > 0 && w <= HW_SURFACE_MAX_DIM && h <= HW_SURFACE_MAX_DIM) {
        g_ui_headless_w = w;
        g_ui_headless_h = h;
        g_ui_headless_full = strstr(spec, ":full") != NULL;
    }
    host_ui_set_client_size(&g_host_ui, g_ui_headless_w, g_ui_headless_h);
}

/* 0xAARRGGBB rows to a binary PPM under work/ (test evidence only). */
static void ui_write_ppm(const char *name, const uint32_t *px, int w, int h)
{
    char path[80];
    ensure_work_dir();
    snprintf(path, sizeof path, "work/ui_%s.ppm", name);
    size_t n = (size_t)w * (size_t)h;
    uint8_t *rgb = (uint8_t *)malloc(n * 3);
    FILE *f = rgb ? fopen(path, "wb") : NULL;
    int ok = f != NULL;
    if (f) {
        for (size_t i = 0; i < n; i++) {
            rgb[i * 3] = (uint8_t)(px[i] >> 16);
            rgb[i * 3 + 1] = (uint8_t)(px[i] >> 8);
            rgb[i * 3 + 2] = (uint8_t)px[i];
        }
        fprintf(f, "P6\n%d %d\n255\n", w, h);
        ok = fwrite(rgb, 3, n, f) == n;
        if (fclose(f) != 0) ok = 0;
    }
    free(rgb);
    if (trace_enabled())
        trace_log("[UI] snap %s %dx%d%s\n", path, w, h, ok ? "" : " failed");
}

/* The host window, as last reported by the backend.  Only ui_window_changed()
 * writes it. */
static struct { int focused, minimized; } g_window = { 1, 0 };

/* ---- pointer speed, ring and size (docs/QOL.md, "Pointer speed and visibility")
 * The backends give ui_pointer_scale() each mouse position before anyone uses it,
 * and draw what ui_pointer_aid() returns between the game and the pages. */
static PointerMotion g_pointer_motion = { .speed = 100 };
static PointerAidConfig g_pointer_aid_cfg;
#ifndef __WIIU__        /* draws its own pointer and has no mouse to scale */
static PointerAid g_pointer_aid;
/* Stands in for the system pointer in runs without a window. */
static int g_pointer_sim_x, g_pointer_sim_y, g_pointer_sim_on;

/* Where the system pointer is now, in the units of mouse events. */
static int ui_pointer_get(int *x, int *y, int *w, int *h);
static void ui_pointer_set(int x, int y);

static void ui_pointer_scale(int *x, int *y)
{
    int w, h, sx = *x, sy = *y, nx, ny;
    if (!pointer_motion_active(&g_pointer_motion)) return;
    if (!g_window.focused || g_window.minimized || host_ui_is_open(&g_host_ui) ||
        !ui_pointer_get(&sx, &sy, &w, &h)) {
        pointer_motion_drop(&g_pointer_motion);
        return;
    }
    if (pointer_motion_move(&g_pointer_motion, sx, sy, w, h, host_ms(), &nx, &ny)) {
        int ax = nx, ay = ny;
        ui_pointer_set(nx, ny);
        if (ui_pointer_get(&ax, &ay, &w, &h) &&
            pointer_motion_was_set(&g_pointer_motion, sx, sy, ax, ay))
            host_log_line("pointer speed is not available: this system does not let "
                          "Lovelock move the pointer\n");
        if (!g_pointer_motion.synced) { nx = sx; ny = sy; }
    }
    *x = nx;
    *y = ny;
    if (trace_enabled())
        trace_log("[HOST] pointer %d,%d -> %d,%d\n", sx, sy, nx, ny);
}

/* Returns the image to draw over the frame, or NULL. */
static const PointerAid *ui_pointer_aid(const HostPresentView *view)
{
    static unsigned long seen_ms;
    static GuestCursor last;
    GuestCursor cur;
    uint8_t palette[48];
    if (!g_pointer_aid_cfg.halo && !g_pointer_aid_cfg.size) {
        if (g_pointer_aid.img.px) pointer_aid_free(&g_pointer_aid);
        return NULL;
    }
    if (!g_cpu || !g_cpu->mem || host_ui_is_open(&g_host_ui)) return NULL;
    uint8_t mode = video_get_mode();
    /* The game hides its pointer for a moment whenever it draws; do not flicker. */
    if (guest_cursor_read(g_cpu->mem, MEM_SIZE, mode == 0x0D || mode == 0x0E ||
                          mode == 0x10 || mode == 0x12, &cur)) {
        last = cur;
        seen_ms = host_ms();
    } else if (!last.visible || host_ms() - seen_ms > 100) {
        last.visible = 0;
        return NULL;
    }
    video_get_palette16(palette);
    return pointer_aid_update(&g_pointer_aid, &g_pointer_aid_cfg, &last, palette,
                              &g_present_cfg, view) ? &g_pointer_aid : NULL;
}

static void ui_script_motion(int dx, int dy)
{
    int full = g_ui_headless_full;
    if (g_ui_active) return;            /* never move a real pointer */
    if (!g_pointer_sim_on) {
        g_pointer_sim_on = 1;
        g_pointer_sim_x = g_ui_headless_w / 2;
        g_pointer_sim_y = g_ui_headless_h / 2;
        ui_script_native_motion(g_pointer_sim_x, g_pointer_sim_y);
    }
    int x = g_pointer_sim_x + dx, y = g_pointer_sim_y + dy;
    /* A screen edge stops the pointer; a window's edge does not. */
    if (full && x >= g_ui_headless_w) x = g_ui_headless_w - 1;
    if (full && y >= g_ui_headless_h) y = g_ui_headless_h - 1;
    g_pointer_sim_x = full && x < 0 ? 0 : x;
    g_pointer_sim_y = full && y < 0 ? 0 : y;
    ui_script_native_motion(g_pointer_sim_x, g_pointer_sim_y);
}

static void ui_script_button(int x, int y, int button, int down)
{
    if (!g_ui_active) {
        g_pointer_sim_on = 1;
        g_pointer_sim_x = x;
        g_pointer_sim_y = y;
        pointer_motion_drop(&g_pointer_motion);
    }
    ui_script_native_button(x, y, button, down);
}
#else
static void ui_script_motion(int dx, int dy) { (void)dx; (void)dy; }
static void ui_script_button(int x, int y, int button, int down)
{
    ui_script_native_button(x, y, button, down);
}
#endif

#if defined(SIMEARTH_USE_SDL2) || !defined(_WIN32)
/* Software stand-in for the window compositor when there is no window. */
static void ui_soft_snapshot(const char *name)
{
    int cw = g_ui_headless_w, ch = g_ui_headless_h;
    if (!g_cpu || !g_cpu->mem) return;
    video_get_size(&g_ui_w, &g_ui_h);
    if (g_ui_w <= 0 || g_ui_h <= 0 ||
        g_ui_w > UI_VIRTUAL_MAX_W || g_ui_h > UI_VIRTUAL_MAX_H) return;
    size_t n = (size_t)cw * (size_t)ch;
    uint8_t *rgb = (uint8_t *)calloc(n, 3);
    uint32_t *px = (uint32_t *)malloc(n * sizeof *px);
    if (rgb && px) {
        HostPresentView v = ui_present_view(cw, ch, g_ui_headless_full);
        video_render_rgb(g_cpu, g_ui_rgb);
        host_present_colors(&g_present, &g_present_cfg, g_ui_rgb, g_ui_w, g_ui_h);
        host_present_compose(&g_present, &g_present_cfg, &v, g_ui_rgb, rgb);
#ifndef __WIIU__
        const PointerAid *aid = ui_pointer_aid(&v);
        if (aid) pointer_aid_composite_rgb24(aid, rgb, cw, ch);
#endif
        if (ui_overlay_update(cw, ch))
            hw_surface_composite_rgb24(&g_ovl_surface, rgb);
        for (size_t i = 0; i < n; i++)
            px[i] = 0xFF000000u | ((uint32_t)rgb[i * 3] << 16) |
                    ((uint32_t)rgb[i * 3 + 1] << 8) | rgb[i * 3 + 2];
        ui_write_ppm(name, px, cw, ch);
    }
    free(rgb);
    free(px);
}
#endif

static int g_mute_minimized;        /* setting mute_minimized */

/* Call when a source other than the user may have changed. */
static void ui_mute_sources_changed(unsigned before)
{
    unsigned now = audio_mute_sources();
    if (now == before) return;
    HostPages *pages = host_ui_pages(&g_host_ui);
    if (pages) host_pages_invalidate(pages);    /* F9 shows the reason */
    if (trace_enabled())
        trace_log("[HOST] mute user=%d focus=%d minimized=%d\n",
                  (now & AUDIO_MUTE_USER) != 0, (now & AUDIO_MUTE_FOCUS) != 0,
                  (now & AUDIO_MUTE_MINIMIZED) != 0);
}

/* The window or the setting changed. */
static void ui_mute_minimized_update(void)
{
    unsigned before = audio_mute_sources();
    audio_set_mute_source(AUDIO_MUTE_MINIMIZED,
                          g_window.minimized && g_mute_minimized);
    ui_mute_sources_changed(before);
}

/* The look of Lovelock's own pages; "auto" follows the system. */
static HostLook g_ui_contrast, g_ui_text_size;

static void ui_theme_update(void)
{
    static const HwTheme *shown;
    const HwTheme *t = host_theme_for(g_ui_contrast, g_ui_text_size, host_theme_system());
    HostPages *pages = host_ui_pages(&g_host_ui);
    if (!pages || pages->theme == t) return;
    host_pages_set_theme(pages, t);
    if (shown || t != hw_theme_default()) {
        char line[64];
        snprintf(line, sizeof line, "[UI] look high_contrast=%d large_text=%d",
                 t->strong_focus, t->large_text);
        ui_host_ui_log(NULL, line);
    }
    shown = t;
}

static int g_pause_unfocused, g_pause_minimized;    /* settings of the same names */

/* The window or a setting changed.  Like the overlay's, each pause is taken back
 * only by its own reason (host/guest_speed.h). */
static void ui_window_pause_update(void)
{
    guest_speed_pause(GUEST_PAUSE_FOCUS, !g_window.focused && g_pause_unfocused);
    guest_speed_pause(GUEST_PAUSE_MINIMIZE, g_window.minimized && g_pause_minimized);
}

/* The one place that reacts to a new window state.  Backends may repeat a state;
 * everything below the first check runs once per real change. */
static void ui_window_changed(int focused, int minimized)
{
    int focus = focused != g_window.focused;
    if (!focus && minimized == g_window.minimized) return;
    g_window.focused = focused;
    g_window.minimized = minimized;
    if (focus && focused) ui_theme_update();    /* back from the system's settings */
    ui_window_pause_update();
    ui_mute_minimized_update();
    if (focus && g_cpu) {
        unsigned before = audio_mute_sources();
        enhancements_dispatch_focus(g_cpu, focused);    /* mute-focus */
        ui_mute_sources_changed(before);
    }
}

static void ui_set_minimized(int minimized)
{
    ui_window_changed(g_window.focused, minimized);
}

/* Held input is released on every loss, repeated or not: a key that slipped in
 * between must not stick. */
static void ui_focus_changed(int focused)
{
    if (!focused) {
        host_pads_release_all();
        ui_release_all_input();
        host_actions_release_all();
        HostPages *pages = host_ui_pages(&g_host_ui);
        if (pages) {
            host_pages_release_buttons(pages);
            host_pages_invalidate(pages);           /* a capture has ended */
        }
    }
    ui_window_changed(focused, g_window.minimized);
}

/* ---- gamepads (docs/GAMEPAD.md) ------------------------------------------
 * host_gamepad.c decides what a gamepad does; this carries it out through the
 * same functions as the mouse and the keyboard. */

/* The settings. */
static int g_pad_on = 1, g_pad_speed = 100, g_pad_deadzone = 20;

/* Where the game has the pointer, or will have it. */
static void ui_pointer_at(int *x, int *y)
{
    *x = g_pointer_x;
    *y = g_pointer_y;
#ifdef SIMEARTH_HAS_REAL_INPUT
    if (g_real_mouse_seen) {
        *x = g_real_mouse_x;
        *y = g_real_mouse_y;
        if (*x != g_pointer_x || *y != g_pointer_y ||
            g_ui_mouse_head != g_ui_mouse_tail) return;     /* on its way */
    }
#endif
    /* The game moves it itself for the arrow keys. */
    if (!g_ui_cpu) return;
    GuestCursor c;
    guest_cursor_read(g_ui_cpu->mem, MEM_SIZE, 0, &c);
    (void)runtime_key_pointer(c.x, c.y, g_pointer_x, g_pointer_y, x, y);
}

/* Give a pointer event at game pixel x, y to the pages drawn over the game.
 * Returns 1 when the game must not see it. */
static int ui_pointer_on_page(HwMouseType type, int x, int y, int button)
{
#ifndef __WIIU__
    HostPages *pages = host_ui_pages(&g_host_ui);
    HostPresentRect at = { x, y, 1, 1 }, px;
    if (!pages || !host_pages_visible(pages)) return 0;
    HostPresentView view = ui_client_view();
    if (!host_present_unmap(&g_present_cfg, &view, &at, &px)) return 0;
    host_pages_set_client(pages, view.client_w, view.client_h);
    return host_pages_mouse(pages, type, px.x + px.w / 2, px.y + px.h / 2,
                            button, 0) != HOST_UI_EVENT_IGNORED;
#else
    (void)type; (void)x; (void)y; (void)button;
    return 0;
#endif
}

/* Press or release a mouse button without a mouse.  source: UI_MOUSE_*. */
static void ui_pointer_button(int source, int button, int down)
{
    int x, y;
    ui_pointer_at(&x, &y);
    if (ui_pointer_on_page(down ? HW_MOUSE_DOWN : HW_MOUSE_UP, x, y, button) && down)
        return;
#ifdef SIMEARTH_HAS_REAL_INPUT
    ui_mouse_from(source, x, y, button, down);
#else
    (void)source;
#endif
}

/* Move the pointer by game pixels without a mouse. */
static void ui_pointer_move(HostPointer *p, double dx, double dy)
{
    int x, y, w = 0, h = 0;
    ui_pointer_at(&x, &y);
    video_get_size(&w, &h);
    if (!host_pointer_move(p, &x, &y, dx, dy, w, h)) return;
    ui_pointer_on_page(HW_MOUSE_MOVE, x, y, 0);
#ifdef SIMEARTH_HAS_REAL_INPUT
    ui_mouse_from(UI_MOUSE_PAD, x, y, -1, 0);
#endif
}

static void ui_action_click(void *user)
{
    ui_pointer_button(UI_MOUSE_PAD, *(const int *)user, 1);
}

static void ui_action_click_end(void *user)
{
    ui_pointer_button(UI_MOUSE_PAD, *(const int *)user, 0);
}

/* Hold a mouse button, or let go, without keeping anything pressed. */
static void ui_action_hold(void *user)
{
#ifdef SIMEARTH_HAS_REAL_INPUT
    AssistEdge e[ASSIST_EDGES_MAX];
    int x, y;
    ui_pointer_at(&x, &y);
    ui_mouse_edges(e, input_assist_hold(&g_assist, UI_MOUSE_HOLD,
                                        *(const int *)user, e), x, y);
#else
    (void)user;
#endif
}

static void ui_action_game_key(void *user)
{
    uint16_t ax = *(const uint16_t *)user;
    ui_guest_key_make_id(UI_GAME_KEY_ID | ax, ax);
}

static void ui_action_game_key_end(void *user)
{
    ui_guest_key_break_id(UI_GAME_KEY_ID | *(const uint16_t *)user);
}

static uint16_t g_ui_view_key;

static void ui_action_switch_view(void *user)
{
    ScriptView v;
    (void)user;
    if (!g_ui_cpu) return;
    script_view_read(&v, g_ui_cpu->mem, MEM_SIZE);
    g_ui_view_key = v.front_window == 0 ? UI_KEY_CTRL_M : UI_KEY_CTRL_E;
    ui_action_game_key(&g_ui_view_key);
}

static void ui_action_switch_view_end(void *user)
{
    (void)user;
    ui_action_game_key_end(&g_ui_view_key);
}

#ifdef SIMEARTH_HAS_REAL_INPUT
static HostUiKey ui_pad_menu_key(HostPadButton b)
{
    switch (b) {
        case HOST_PAD_UP: return HOST_UI_KEY_UP;
        case HOST_PAD_DOWN: return HOST_UI_KEY_DOWN;
        case HOST_PAD_LEFT: return HOST_UI_KEY_LEFT;
        case HOST_PAD_RIGHT: return HOST_UI_KEY_RIGHT;
        case HOST_PAD_A: return HOST_UI_KEY_ENTER;
        case HOST_PAD_B: return HOST_UI_KEY_ESCAPE;
        case HOST_PAD_X: return HOST_UI_KEY_DELETE;
        case HOST_PAD_Y: return HOST_UI_KEY_BACKSPACE;
        case HOST_PAD_LB: return HOST_UI_KEY_BACKTAB;
        case HOST_PAD_RB: return HOST_UI_KEY_TAB;
        case HOST_PAD_LT: return HOST_UI_KEY_PAGE_UP;
        case HOST_PAD_RT: return HOST_UI_KEY_PAGE_DOWN;
        default: return HOST_UI_KEY_NONE;
    }
}
#endif

static void ui_pad_button(void *user, HostPadButton b, int down, int repeat)
{
    (void)user;
#ifdef SIMEARTH_HAS_REAL_INPUT
    int taken = g_ui_key_taken;         /* that is about the keyboard */
    if (down)
        ui_host_key_down(host_ui_is_open(&g_host_ui) ? ui_pad_menu_key(b)
                                                     : HOST_UI_KEY_NONE,
                         host_bind_pad(b), repeat);
    else
        ui_host_key_up(host_bind_pad(b));
    g_ui_key_taken = taken;
#else
    host_actions_key(host_bind_pad(b), down, repeat);
#endif
}

static void ui_pad_pointer(void *user, double dx, double dy)
{
    static HostPointer pointer;
    int w = 0, h = 0;
    (void)user;
    video_get_size(&w, &h);
    /* A larger game picture takes as long to cross. */
    double k = h > 350 ? h / 350.0 : 1;
    ui_pointer_move(&pointer, dx * k, dy * k);
}

/* Ctrl and the arrow keys scroll the Edit map (without Ctrl they move the game's
 * pointer), and a page scrolls like with the wheel. */
static void ui_pad_scroll(void *user, int dx, int dy, int menu)
{
    static const uint16_t key[4] = { 0x4B00, 0x4D00, 0x4800, 0x5000 };
    const uint16_t ctrl = 0x1D00;
    const int want[4] = { dx < 0, dx > 0, dy < 0, dy > 0 };
    HostPages *pages = host_ui_pages(&g_host_ui);
    (void)user;
    if (menu) {
        if (pages && dy)
            host_pages_mouse(pages, HW_MOUSE_WHEEL, pages->client_w / 2,
                             pages->client_h / 2, 0, -dy);
        return;
    }
    if (dx || dy) ui_guest_key_make_id(UI_GAME_KEY_ID | ctrl, ctrl);
    for (int i = 0; i < 4; i++) {
        if (want[i]) ui_guest_key_make_id(UI_GAME_KEY_ID | key[i], key[i]);
        else ui_guest_key_break_id(UI_GAME_KEY_ID | key[i]);
    }
    if (!dx && !dy) ui_guest_key_break_id(UI_GAME_KEY_ID | ctrl);
}

#if defined(SIMEARTH_USE_SDL2) && !defined(__WIIU__)
static void ui_pad_log(const char *line)
{
    ui_host_ui_log(NULL, line);
}
#endif

/* Gamepads on or off, at the start and when the setting changes. */
static void ui_pads_switch(int on)
{
#if defined(SIMEARTH_USE_SDL2) && !defined(__WIIU__)
    if (g_ui_active) {
        const char *script = getenv("SIMEARTH_UI_SCRIPT");
        if (on) sdl_gamepad_start(script && *script, ui_pad_log);
        else sdl_gamepad_stop();
    }
#endif
    if (!on) host_pads_release_all();
}

/* Every UI poll. */
static void ui_pads_poll(void)
{
    if (host_pad_count())
        host_pads_tick(host_ms(), host_ui_is_open(&g_host_ui));
}

/* ---- input assists: the parts that know the game and the player ----------- */

static void ui_assist_tell(void)
{
    static const char *const key[] = { "Shift", "Ctrl", "Alt" };
    char text[80];
    AssistNotice n = g_assist.notice;
    const char *mod = key[g_assist.notice_mod >> 1 & 3 ? g_assist.notice_mod >> 1 : 0];
    g_assist.notice = ASSIST_NOTICE_NONE;
    switch (n) {
        case ASSIST_NOTICE_LEFT_HELD:
            snprintf(text, sizeof text, "%s",
                     host_text("osd.hold.left", "Left button held"));
            break;
        case ASSIST_NOTICE_RIGHT_HELD:
            snprintf(text, sizeof text, "%s",
                     host_text("osd.hold.right", "Right button held"));
            break;
        case ASSIST_NOTICE_LET_GO:
            snprintf(text, sizeof text, "%s",
                     host_text("osd.hold.off", "Button released"));
            break;
        case ASSIST_NOTICE_NEXT_KEY:
            snprintf(text, sizeof text, "%s: %s", mod,
                     host_text("osd.sticky.next", "for the next key"));
            break;
        case ASSIST_NOTICE_LOCKED:
            snprintf(text, sizeof text, "%s: %s", mod,
                     host_text("osd.sticky.locked", "locked"));
            break;
        case ASSIST_NOTICE_OFF:
            snprintf(text, sizeof text, "%s: %s", mod,
                     host_text("osd.sticky.off", "released"));
            break;
        default: return;
    }
    host_osd_show(text, HOST_OSD_BRIEF_MS, host_ms());
    if (trace_enabled()) trace_log("[HOST] osd \"%s\"\n", text);
}

/* Every UI poll. */
static void ui_assist_poll(void)
{
    uint16_t ax;
#ifdef SIMEARTH_HAS_REAL_INPUT
    if (g_assist.late) {
        AssistEdge e[ASSIST_EDGES_MAX];
        int x, y;
        ui_pointer_at(&x, &y);
        ui_mouse_edges(e, input_assist_button_due(&g_assist, host_ms(), e), x, y);
    }
    if (g_assist.mod_release) ui_assist_flush(0);
#endif
    if (input_assist_repeat_due(&g_assist, host_ms(), &ax) &&
        g_raw_head == g_raw_tail) {
        /* As a PC keyboard does: more presses, and one release at the end. */
        push_raw_event(ax);
        if (trace_enabled()) trace_log("[HOST] key repeat %04X\n", ax);
    }
    if (g_assist.notice) ui_assist_tell();
}

static void ui_assist_config(const InputAssistConfig *cfg)
{
#ifdef SIMEARTH_HAS_REAL_INPUT
    AssistEdge e[ASSIST_EDGES_MAX];
    int x, y;
    if (cfg->toggle_right != g_assist.cfg.toggle_right ||
        cfg->drag_lock_ms != g_assist.cfg.drag_lock_ms ||
        cfg->double_click_ms != g_assist.cfg.double_click_ms) {
        ui_pointer_at(&x, &y);
        ui_mouse_edges(e, input_assist_mouse_off(&g_assist, e), x, y);
    }
#endif
    input_assist_config(&g_assist, cfg);
}

/* SIMEARTH_UI_SCRIPT pad:... */
static void ui_pad_script(const char *what)
{
    static const char *const axes[] = { "LX", "LY", "RX", "RY", "LT", "RT" };
    const int id = 1;
    int sdl = 0;
#if defined(SIMEARTH_USE_SDL2) && !defined(__WIIU__)
    sdl = g_ui_active;
#endif
    if (trace_enabled()) trace_log("[UI] pad %s\n", what);
    if (!strcmp(what, "connect") || !strcmp(what, "disconnect")) {
        int on = what[0] == 'c';
#if defined(SIMEARTH_USE_SDL2) && !defined(__WIIU__)
        if (sdl) sdl_gamepad_test_connect(on);
#endif
        if (sdl) return;
        if (!on) host_pad_remove(id);
        else if (g_pad_on) host_pad_add(id);
        return;
    }
    if (!strncmp(what, "axis:", 5)) {
        for (int a = 0; a < HOST_PAD_AXES; a++) {
            if (strncmp(what + 5, axes[a], 2) || what[7] != ':') continue;
            int v = atoi(what + 8);
#if defined(SIMEARTH_USE_SDL2) && !defined(__WIIU__)
            if (sdl) sdl_gamepad_test_axis(a, v);
#endif
            if (!sdl) host_pad_axis(id, (HostPadAxis)a, v);
        }
        return;
    }
    const char *name = strchr(what, ':');
    HostPadButton b = name ? host_pad_button_find(name + 1) : HOST_PAD_NONE;
    if (!b) return;
    for (int down = 1; down >= 0; down--) {
        if (!strncmp(what, down ? "up:" : "down:", down ? 3 : 5)) continue;
#if defined(SIMEARTH_USE_SDL2) && !defined(__WIIU__)
        if (sdl) {
            sdl_gamepad_test_button(b, down);
            SDL_JoystickUpdate();       /* or a press would be lost */
            continue;
        }
#endif
        host_pad_button(id, b, down);
    }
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

static void parse_virtual_script(void)
{
    if (g_virtual_ev_parsed) return;
    g_virtual_ev_parsed = 1;
    const char *vs = getenv("SIMEARTH_VIRTUAL_SCRIPT");
    if (!vs || !*vs) return;
    const char *q = vs;
    while (*q && g_virtual_ev_n < 32) {
        unsigned long t = 0; int w = 0, h = 0, consumed = 0;
        if (sscanf(q, "%lu:%dx%d%n", &t, &w, &h, &consumed) != 3 ||
            consumed <= 0 || w <= 0 || h <= 0)
            break;
        q += consumed;
        while (*q && *q != ';') q++;
        if (*q == ';') q++;
        g_virtual_ev[g_virtual_ev_n].ms = t;
        g_virtual_ev[g_virtual_ev_n].w = w;
        g_virtual_ev[g_virtual_ev_n].h = h;
        g_virtual_ev[g_virtual_ev_n].done = 0;
        g_virtual_ev_n++;
    }
}

static void ui_virtual_script_poll(CPU *cpu)
{
    parse_virtual_script();
    if (g_virtual_ev_n <= 0 || !cpu) return;
    unsigned long now = script_ms();
    for (int i = 0; i < g_virtual_ev_n; i++) {
        if (!g_virtual_ev[i].done && now >= g_virtual_ev[i].ms) {
            g_virtual_ev[i].done = 1;
            int w = g_virtual_ev[i].w, h = g_virtual_ev[i].h;
            g_ui_virtual_w = w;
            g_ui_virtual_h = h;
            runtime_set_virtual_resolution(w, h);
            runtime_apply_virtual_resolution(cpu);
            if (trace_enabled())
                trace_log("[HOST] virtual script -> %dx%d\n", w, h);
        }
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
    if (host_ui_is_open(&g_host_ui)) return 0; /* guest input paused while open */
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
        now = script_ms();
        if (now < g_key_ev[g_key_ev_i].ms) return 0;
        uint16_t k = g_key_ev[g_key_ev_i].key;
        if (trace_enabled())
            trace_log("[INPUT] key %04X at %lu ms (script #%d)\n",
                      k, now, g_key_ev_i);
        g_key_ev_i++;
        /* The break follows on wall time, so a hold never holds a key down. */
        return emit_key_make(k, host_elapsed_ms(), ax);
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
    if (host_ui_is_open(&g_host_ui)) {
        /* Guest mouse input is paused (neutral buttons) while the overlay is
         * open; held transitions were released when the overlay opened.  The
         * pointer stays, also where the arrow keys have put it. */
        if (x) *x = g_pointer_x;
        if (y) *y = g_pointer_y;
        if (buttons) *buttons = 0;
        return;
    }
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
        unsigned long now = script_ms();
        if (g_mouse_q_enabled < 0) {
            const char *qenv = getenv("SIMEARTH_MOUSE_QUEUE");
            g_mouse_q_enabled = (qenv && *qenv && strcmp(qenv, "0") != 0);
        }
        if (g_mouse_q_enabled) {
            while (g_mouse_q_scan < g_mouse_ev_n &&
                   now >= g_mouse_ev[g_mouse_q_scan].ms) {
                int next = (g_mouse_q_tail + 1) % MAX_MOUSE_EV;
                if (next != g_mouse_q_head) {
                    g_mouse_q[g_mouse_q_tail].x = g_mouse_ev[g_mouse_q_scan].x;
                    g_mouse_q[g_mouse_q_tail].y = g_mouse_ev[g_mouse_q_scan].y;
                    g_mouse_q[g_mouse_q_tail].buttons = g_mouse_ev[g_mouse_q_scan].buttons;
                    g_mouse_q[g_mouse_q_tail].idx = g_mouse_q_scan;
                    g_mouse_q_tail = next;
                }
                g_mouse_q_scan++;
            }
            int idx;
            if (g_mouse_q_head != g_mouse_q_tail) {
                struct ScriptMouseState st = g_mouse_q[g_mouse_q_head];
                g_mouse_q_head = (g_mouse_q_head + 1) % MAX_MOUSE_EV;
                g_mouse_q_x = st.x; g_mouse_q_y = st.y; g_mouse_q_b = st.buttons;
                idx = st.idx;
            } else {
                idx = g_mouse_q_scan > 0 ? g_mouse_q_scan - 1 : -1;
                if (g_mouse_q_scan > 0) {
                    g_mouse_q_x = g_mouse_ev[g_mouse_q_scan - 1].x;
                    g_mouse_q_y = g_mouse_ev[g_mouse_q_scan - 1].y;
                    g_mouse_q_b = g_mouse_ev[g_mouse_q_scan - 1].buttons;
                }
            }
            mx = g_mouse_q_x; my = g_mouse_q_y; mb = g_mouse_q_b;
            if (idx != g_mouse_q_live_idx && idx >= 0) {
                g_mouse_q_live_idx = idx;
                if (trace_enabled())
                    trace_log("[INPUT] mouse %d,%d buttons=%d at %lu ms (script #%d)\n",
                              mx, my, mb, now, idx);
            }
        } else {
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
    }
    g_pointer_x = mx;
    g_pointer_y = my;
    if (x) *x = mx;
    if (y) *y = my;
    if (buttons) *buttons = mb;
}

/* Next queued host wheel event (positive delta = wheel up/toward start). */
int platform_next_wheel_event(int *x, int *y, int *delta)
{
    if (host_ui_is_open(&g_host_ui)) {
        g_wheel_head = g_wheel_tail = 0;
        return 0;
    }
    if (g_wheel_head == g_wheel_tail) return 0;
    struct HostWheelEv ev = g_wheel_ev[g_wheel_head];
    g_wheel_head = (g_wheel_head + 1) % MAX_WHEEL_EV;
    if (x) *x = ev.x;
    if (y) *y = ev.y;
    if (delta) *delta = ev.delta;
    return 1;
}

/* Host-only screenshots.  UI_SHOT_SAVE renders the same guest frame as
 * video_snapshot(), before the overlay and presentation scaling, and writes a
 * new timestamped file under work/.  The game's own File -> Snapshot PCX menu
 * and the scripted SIMEARTH_SNAP_* BMP files are separate and unchanged. */
static void ui_screenshot_action(enum UiShotAction action)
{
    char path[256], err[512];
    int rc;
    path[0] = err[0] = '\0';
    if (action == UI_SHOT_SAVE) {
        if (!g_cpu || !g_cpu->mem) return;
        int w = 0, h = 0;
        video_get_size(&w, &h);
        if (w <= 0 || h <= 0 || w > 2048 || h > 2048) return;
        uint8_t *rgb = (uint8_t *)malloc((size_t)w * (size_t)h * 3);
        if (!rgb) return;
        video_render_rgb(g_cpu, rgb);
        rc = export_dir_prepare("work", sim_runtime_game_dir(), err, sizeof err);
        if (rc == 0)
            rc = screenshot_save("work", g_host_screenshot_format, time(NULL),
                                 rgb, w, h, path, sizeof path, err, sizeof err);
        free(rgb);
        if (rc == 0)
            printf("[HOST] screenshot saved %s (%dx%d)\n", path, w, h);
        else
            fprintf(stderr, "[HOST] screenshot failed: %s\n", err);
    } else {
        /* Headless runs must never change the user's clipboard or desktop. */
        ScreenshotProvider p = getenv("SIMEARTH_HEADLESS")
            ? screenshot_null_provider("not available in headless mode")
            : screenshot_desktop_provider(platform_main_window_handle());
        int copy = action == UI_SHOT_COPY;
        rc = copy ? screenshot_copy_last(&p, err, sizeof err)
                  : screenshot_reveal_last(&p, err, sizeof err);
        const char *what = copy ? "copy" : "reveal";
        if (rc == 0) printf("[HOST] screenshot %s ok\n", what);
        else fprintf(stderr, "[HOST] screenshot %s failed: %s\n", what, err);
    }
    if (rc != 0) host_log_line("screenshot action failed: %s\n", err);
    fflush(stdout);
}

/* ---- optional interactive window ------------------------------------- */
#ifdef SIMEARTH_USE_SDL2
/* Legacy symbol fallback for synthetic SDL events that omit a usable
 * scancode; normal OS events use the physical SDL_Scancode (USB HID) table in
 * keymap.h so layout changes do not move guest scan codes. */
static uint8_t sdl_sym_fallback_scan(SDL_Keycode sym)
{
    static const unsigned char scan_az[26] = {
        0x1E,0x30,0x2E,0x20,0x12,0x21,0x22,0x23,0x17,0x24,0x25,0x26,
        0x32,0x31,0x18,0x19,0x10,0x13,0x1F,0x14,0x16,0x2F,0x11,0x2D,
        0x15,0x2C
    };
    if (sym >= SDLK_a && sym <= SDLK_z)
        return scan_az[(int)(sym - SDLK_a)];
    if (sym >= SDLK_0 && sym <= SDLK_9) {
        if (sym == SDLK_0) return 0x0B;
        return (uint8_t)(0x02 + (unsigned)(sym - SDLK_1));
    }
    if (sym >= SDLK_F1 && sym <= SDLK_F10)
        return (uint8_t)(0x3B + (unsigned)(sym - SDLK_F1));
    switch (sym) {
        case SDLK_RETURN: case SDLK_KP_ENTER: return 0x1C;
        case SDLK_ESCAPE: return 0x01;
        case SDLK_SPACE: return 0x39;
        case SDLK_BACKSPACE: return 0x0E;
        case SDLK_TAB: return 0x0F;
        case SDLK_UP: return 0x48;
        case SDLK_DOWN: return 0x50;
        case SDLK_LEFT: return 0x4B;
        case SDLK_RIGHT: return 0x4D;
        case SDLK_LSHIFT: case SDLK_RSHIFT: return 0x2A;
        case SDLK_LCTRL: case SDLK_RCTRL: return 0x1D;
        case SDLK_LALT: case SDLK_RALT: return 0x38;
        case SDLK_CAPSLOCK: return 0x3A;
        default: return 0;
    }
}

static uint8_t sdl_key_scan(SDL_Scancode sc, SDL_Keycode sym)
{
    uint8_t scan = keymap_scan_from_hid((unsigned)sc);
    if (!scan) scan = sdl_sym_fallback_scan(sym);
    return scan;
}

/* Keys whose guest ASCII is fixed (not layout/shift dependent).  Returns 1
 * for immediate keys and sets *ascii (0 for function/navigation/modifiers). */
static int sdl_immediate_ascii(SDL_Scancode sc, SDL_Keycode sym, uint8_t *ascii)
{
    *ascii = 0;
    switch (sc) {
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: *ascii = 0x0D; return 1;
        case SDL_SCANCODE_ESCAPE: *ascii = 0x1B; return 1;
        case SDL_SCANCODE_SPACE: *ascii = 0x20; return 1;
        case SDL_SCANCODE_BACKSPACE: *ascii = 0x08; return 1;
        case SDL_SCANCODE_TAB: *ascii = 0x09; return 1;
        case SDL_SCANCODE_F1: case SDL_SCANCODE_F2: case SDL_SCANCODE_F3:
        case SDL_SCANCODE_F4: case SDL_SCANCODE_F5: case SDL_SCANCODE_F6:
        case SDL_SCANCODE_F7: case SDL_SCANCODE_F8: case SDL_SCANCODE_F9:
        case SDL_SCANCODE_F10: case SDL_SCANCODE_PRINTSCREEN:
        case SDL_SCANCODE_SCROLLLOCK: case SDL_SCANCODE_PAUSE:
        case SDL_SCANCODE_INSERT: case SDL_SCANCODE_HOME:
        case SDL_SCANCODE_PAGEUP: case SDL_SCANCODE_DELETE:
        case SDL_SCANCODE_END: case SDL_SCANCODE_PAGEDOWN:
        case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_LEFT:
        case SDL_SCANCODE_DOWN: case SDL_SCANCODE_UP:
        case SDL_SCANCODE_NUMLOCKCLEAR: case SDL_SCANCODE_CAPSLOCK:
        case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_LSHIFT:
        case SDL_SCANCODE_RCTRL: case SDL_SCANCODE_RSHIFT:
        case SDL_SCANCODE_LGUI: case SDL_SCANCODE_RGUI:
            return 1;
        default: break;
    }
    switch (sym) {
        case SDLK_RETURN: case SDLK_KP_ENTER: *ascii = 0x0D; return 1;
        case SDLK_ESCAPE: *ascii = 0x1B; return 1;
        case SDLK_SPACE: *ascii = 0x20; return 1;
        case SDLK_BACKSPACE: *ascii = 0x08; return 1;
        case SDLK_TAB: *ascii = 0x09; return 1;
        case SDLK_F1: case SDLK_F2: case SDLK_F3: case SDLK_F4:
        case SDLK_F5: case SDLK_F6: case SDLK_F7: case SDLK_F8:
        case SDLK_F9: case SDLK_F10:
        case SDLK_CAPSLOCK: case SDLK_NUMLOCKCLEAR: case SDLK_SCROLLLOCK:
        case SDLK_INSERT: case SDLK_HOME: case SDLK_PAGEUP:
        case SDLK_DELETE: case SDLK_END: case SDLK_PAGEDOWN:
        case SDLK_UP: case SDLK_DOWN: case SDLK_LEFT: case SDLK_RIGHT:
        case SDLK_LSHIFT: case SDLK_RSHIFT: case SDLK_LCTRL:
        case SDLK_RCTRL: case SDLK_LGUI: case SDLK_RGUI:
            return 1;
        default: break;
    }
    return 0;
}

/* Best-effort character when no SDL_TEXTINPUT follows a printable keydown
 * (dead key, synthetic event).  Normal real input uses SDL_TEXTINPUT, which
 * already reflects layout/shift/caps/AltGr. */
static uint8_t sdl_fallback_ascii(SDL_Keycode sym, SDL_Scancode sc, Uint16 mod)
{
    int shift = (mod & KMOD_SHIFT) != 0;
    int caps = (mod & KMOD_CAPS) != 0;
    if (sym >= SDLK_a && sym <= SDLK_z) {
        uint8_t c = (uint8_t)sym;
        if (shift ^ caps) c = (uint8_t)(c - 'a' + 'A');
        return c;
    }
    if (sym >= SDLK_0 && sym <= SDLK_9) {
        static const char us_shifted[] = ")!@#$%^&*(";
        if (shift) return (uint8_t)us_shifted[sym - SDLK_0];
        return (uint8_t)sym;
    }
    switch (sc) {
        case SDL_SCANCODE_KP_0: return (mod & KMOD_NUM) ? '0' : 0;
        case SDL_SCANCODE_KP_1: return (mod & KMOD_NUM) ? '1' : 0;
        case SDL_SCANCODE_KP_2: return (mod & KMOD_NUM) ? '2' : 0;
        case SDL_SCANCODE_KP_3: return (mod & KMOD_NUM) ? '3' : 0;
        case SDL_SCANCODE_KP_4: return (mod & KMOD_NUM) ? '4' : 0;
        case SDL_SCANCODE_KP_5: return (mod & KMOD_NUM) ? '5' : 0;
        case SDL_SCANCODE_KP_6: return (mod & KMOD_NUM) ? '6' : 0;
        case SDL_SCANCODE_KP_7: return (mod & KMOD_NUM) ? '7' : 0;
        case SDL_SCANCODE_KP_8: return (mod & KMOD_NUM) ? '8' : 0;
        case SDL_SCANCODE_KP_9: return (mod & KMOD_NUM) ? '9' : 0;
        case SDL_SCANCODE_KP_PERIOD: return '.';
        case SDL_SCANCODE_KP_MULTIPLY: return '*';
        case SDL_SCANCODE_KP_MINUS: return '-';
        case SDL_SCANCODE_KP_PLUS: return '+';
        case SDL_SCANCODE_KP_DIVIDE: return '/';
        case SDL_SCANCODE_KP_EQUALS: return '=';
        default: break;
    }
    if (sym > 0x20 && sym <= 0x7E) return (uint8_t)sym;
    if (sym >= 0xA0 && sym <= 0xFF) return keymap_unicode_to_dos((uint32_t)sym);
    return 0;
}

static HostDpiMap sdl_dpi_map(void)
{
    HostDpiMap m = { 0, 0, 0, 0 };
    if (g_sdl_win) SDL_GetWindowSize(g_sdl_win, &m.win_w, &m.win_h);
    if (g_sdl_ren) SDL_GetRendererOutputSize(g_sdl_ren, &m.px_w, &m.px_h);
    return m;
}

/* Map a window point to the active virtual guest pixel grid, through the
 * rectangle the frame is drawn in. */
static int sdl_map_mouse(int mx, int my, int *gx_out, int *gy_out)
{
    HostDpiMap m = sdl_dpi_map();
    int x, y;
    if (m.win_w <= 0) m.win_w = m.px_w > 0 ? m.px_w : g_ui_headless_w;
    if (m.win_h <= 0) m.win_h = m.px_h > 0 ? m.px_h : g_ui_headless_h;
    if (m.px_w <= 0) m.px_w = m.win_w;
    if (m.px_h <= 0) m.px_h = m.win_h;
    HostPresentView v = ui_present_view(m.px_w, m.px_h,
                                        g_sdl_win ? g_sdl_fullscreen
                                                  : g_ui_headless_full);
    host_dpi_point(&m, mx, my, &x, &y);
    return host_present_map(&g_present_cfg, &v, x, y, gx_out, gy_out);
}

static void sdl_update_mouse(int mx, int my, int button, int down)
{
    int gx = 0, gy = 0;
    if (sdl_map_mouse(mx, my, &gx, &gy))
        ui_mouse_raw(gx, gy, button, down);
}

/* Where the overlay goes, in renderer output px. */
static int sdl_overlay_rect(SDL_Rect *r)
{
#ifdef __WIIU__
    r->x = g_wiiu_dst_x; r->y = g_wiiu_dst_y;
    r->w = g_wiiu_dst_w; r->h = g_wiiu_dst_h;
#else
    r->x = r->y = r->w = r->h = 0;
    if (g_sdl_ren) SDL_GetRendererOutputSize(g_sdl_ren, &r->w, &r->h);
#endif
    return r->w > 0 && r->h > 0;
}

/* Send a pointer event (window px) to the overlay as overlay px.  Returns 1
 * when the guest must not see it. */
static int sdl_overlay_mouse(HwMouseType type, int mx, int my, int button,
                             int wheel)
{
    HostPages *pages = host_ui_pages(&g_host_ui);
    if (!pages || !host_pages_visible(pages)) return 0;
    int modal = host_pages_modal_open(pages);
    HostDpiMap m = sdl_dpi_map();
    int x, y;
    SDL_Rect r;
    if (m.win_w <= 0 || m.win_h <= 0 || m.px_w <= 0 || m.px_h <= 0 ||
        !sdl_overlay_rect(&r))
        return modal;
    host_dpi_point(&m, mx, my, &x, &y);
    host_pages_set_client(pages, r.w, r.h);
    int taken = host_pages_mouse(pages, type, x - r.x, y - r.y, button, wheel);
    return modal || taken != HOST_UI_EVENT_IGNORED;
}

static unsigned sdl_host_ui_mods(Uint16 mod)
{
    return ((mod & KMOD_SHIFT) ? HOST_UI_MOD_SHIFT : 0) |
           ((mod & KMOD_CTRL) ? HOST_UI_MOD_CTRL : 0) |
           ((mod & (KMOD_ALT | KMOD_MODE)) ? HOST_UI_MOD_ALT : 0);
}

static HostUiKey sdl_host_ui_key(SDL_Keycode sym, SDL_Scancode sc,
                                 unsigned mods)
{
    /* Layouts without Latin letters keep the shortcuts on the US positions. */
    if (sym > 0x7F && !(sym & SDLK_SCANCODE_MASK) &&
        sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z)
        sym = 'a' + (sc - SDL_SCANCODE_A);
    switch (sym) {
        case SDLK_UP: return HOST_UI_KEY_UP;
        case SDLK_DOWN: return HOST_UI_KEY_DOWN;
        case SDLK_LEFT: return HOST_UI_KEY_LEFT;
        case SDLK_RIGHT: return HOST_UI_KEY_RIGHT;
        case SDLK_RETURN: case SDLK_KP_ENTER: return HOST_UI_KEY_ENTER;
        case SDLK_ESCAPE: return HOST_UI_KEY_ESCAPE;
        case SDLK_BACKSPACE: return HOST_UI_KEY_BACKSPACE;
        case SDLK_DELETE: return HOST_UI_KEY_DELETE;
        case SDLK_TAB:
            return (mods & HOST_UI_MOD_SHIFT) ? HOST_UI_KEY_BACKTAB
                                              : HOST_UI_KEY_TAB;
        case SDLK_INSERT: return HOST_UI_KEY_INSERT;
        case SDLK_a: case SDLK_c: case SDLK_v: case SDLK_x:
            return ui_shortcut_letter('A' + (sym - SDLK_a), mods);
        case SDLK_PAGEUP: return HOST_UI_KEY_PAGE_UP;
        case SDLK_PAGEDOWN: return HOST_UI_KEY_PAGE_DOWN;
        case SDLK_SPACE: return HOST_UI_KEY_SPACE;
        case SDLK_HOME: return HOST_UI_KEY_HOME;
        case SDLK_END: return HOST_UI_KEY_END;
        case SDLK_F9: return HOST_UI_KEY_F9;
        default: return HOST_UI_KEY_NONE;
    }
}

static void sdl_set_fullscreen(int on)
{
    if (!g_sdl_win) return;
#ifdef __WIIU__
    /* Wii U output is always fullscreen on TV + GamePad; aspect-fit is
     * applied in sdl_present() rather than via SDL fullscreen flags. */
    (void)on;
    return;
#endif
    on = on ? 1 : 0;
    if (g_sdl_fullscreen == on) return;
    g_sdl_fullscreen = on;
    if (on) g_sdl_prev_maximized =
        (SDL_GetWindowFlags(g_sdl_win) & SDL_WINDOW_MAXIMIZED) != 0;
    SDL_SetWindowFullscreen(g_sdl_win,
        on ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    if (!on && !g_sdl_prev_maximized) {
        int cw, ch;
        ui_target_client_size(g_ui_native_w, g_ui_native_h, &cw, &ch);
        window_place_normal_size(&cw, &ch);
        SDL_SetWindowSize(g_sdl_win, cw, ch);
    }
    SDL_PumpEvents();
    int ccw = 0, cch = 0;
    if (ui_current_client_size(&ccw, &cch))
        ui_apply_virtual_for_client(ccw, cch, 1);
    if (trace_enabled()) trace_log("[HOST] fullscreen=%d\n", g_sdl_fullscreen);
}

#ifndef __WIIU__
/* Follow the monitor's scaling, before each frame. */
static void sdl_check_dpi(void)
{
    if (!g_sdl_win || !g_sdl_ren) return;
    HostDpiMap m = sdl_dpi_map();
    int dpi = window_place_find_dpi(g_sdl_win, m.px_w), cw, ch;
    Uint32 flags = SDL_GetWindowFlags(g_sdl_win);
    if (dpi == window_place_dpi() || (flags & SDL_WINDOW_MINIMIZED)) return;
    /* Which monitor it is on must be known before it grows: that can move its center
     * to the one it came from. */
    WindowMonitor at;
    int known = window_place_monitor(g_sdl_win, &at);
    ui_adopt_dpi(dpi, known ? &at : NULL, &cw, &ch);
    if (!g_sdl_fullscreen && !(flags & SDL_WINDOW_MAXIMIZED)) {
        int x, y;
        SDL_GetWindowPosition(g_sdl_win, &x, &y);
        SDL_SetWindowSize(g_sdl_win, cw, ch);
        if (known && !window_place_points()) {
            host_dpi_recenter(&x, &y, m.win_w, m.win_h, cw, ch, at.work.x,
                              at.work.y + at.title_h, at.work.w,
                              at.work.h - at.title_h);
            SDL_SetWindowPosition(g_sdl_win, x, y);
            if (trace_enabled()) trace_log("[HOST] moved to %d,%d\n", x, y);
        }
        window_place_dpi_resized(cw, ch);
    }
    if (ui_current_client_size(&cw, &ch)) ui_apply_virtual_for_client(cw, ch, 1);
}
#endif

static void ui_toggle_fullscreen(void)
{
    sdl_set_fullscreen(!g_sdl_fullscreen);
}

/* The guest renders its own software cursor in the framebuffer; hide the OS
 * pointer while it is over the game window using a fully transparent cursor. */
static void sdl_install_blank_cursor(void)
{
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, 8, 8, 32,
                                                    SDL_PIXELFORMAT_ARGB8888);
    if (!s) {
        SDL_ShowCursor(SDL_DISABLE);
        return;
    }
    SDL_FillRect(s, NULL, SDL_MapRGBA(s->format, 0, 0, 0, 0));
    g_sdl_blank_cursor = SDL_CreateColorCursor(s, 0, 0);
    SDL_FreeSurface(s);
    if (g_sdl_blank_cursor) SDL_SetCursor(g_sdl_blank_cursor);
    else SDL_ShowCursor(SDL_DISABLE);
    g_sdl_arrow_cursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW);
}

/* Show the ordinary OS pointer while the settings overlay is open so mouse
 * navigation has a visible cursor (the guest software cursor is paused). */
static void ui_cursor_overlay_mode(int overlay_open)
{
    if (!g_sdl_win) return;
#ifdef __WIIU__
    /* The Wii U host draws its own arrow pointer over the frame; SDL's Wii U
     * backend has no OS cursor. */
    (void)overlay_open;
    return;
#endif
    if (overlay_open) {
        if (g_sdl_arrow_cursor) SDL_SetCursor(g_sdl_arrow_cursor);
        else SDL_ShowCursor(SDL_ENABLE);
    } else {
        if (g_sdl_blank_cursor) SDL_SetCursor(g_sdl_blank_cursor);
        else SDL_ShowCursor(SDL_DISABLE);
    }
}

static void ui_set_window_title(const char *utf8)
{
    if (g_sdl_win) SDL_SetWindowTitle(g_sdl_win, utf8);
}

static void sdl_set_window_icon(void)
{
#ifdef _WIN32
    HWND win = (HWND)platform_main_window_handle();
    if (win && win_set_icon(win)) {
        if (trace_enabled()) trace_log("[HOST] window icon=win32\n");
        return;
    }
#endif
#ifndef __WIIU__
    SDL_Surface *icon = SDL_CreateRGBSurfaceWithFormatFrom(
        (void *)g_app_icon_argb, APP_ICON_SIZE, APP_ICON_SIZE, 32,
        APP_ICON_SIZE * 4, SDL_PIXELFORMAT_ARGB8888);
    if (icon) {
        SDL_SetWindowIcon(g_sdl_win, icon);
        SDL_FreeSurface(icon);
    }
    if (trace_enabled())
        trace_log("[HOST] window icon=%s\n", icon ? "sdl2" : "missing");
#endif
}

static void sdl_no_window(const char *what)
{
    host_error_print_native(HOST_ERR_DISPLAY, g_error_prefs,
                     "error: cannot open the Lovelock window (%s): %s\n%s\n",
                     what, SDL_GetError(), SDL_VIDEO_HELP);
}

void platform_ui_init(void)
{
    if (getenv("SIMEARTH_HEADLESS")) return;
#ifdef _WIN32
    /* As in the Win32 backend.  SDL then uses px for all sizes, on every monitor;
     * its own scaling (SDL_WINDOWS_DPI_SCALING) stays off. */
    win_dpi_aware();
#endif
#ifdef __WIIU__
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK |
                 SDL_INIT_GAMECONTROLLER) != 0) {
        host_error_print_native(HOST_ERR_DISPLAY, g_error_prefs, "[SDL] init failed: %s\n",
                         SDL_GetError());
        return;
    }
    SDL_JoystickEventState(SDL_ENABLE);
    SDL_GameControllerEventState(SDL_ENABLE);
#else
    if (sdl_video_start() != 0) {
        sdl_no_window("video");
        return;
    }
#endif
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
    int wx = SDL_WINDOWPOS_CENTERED, wy = SDL_WINDOWPOS_CENTERED;
#ifdef __WIIU__
    int cw = WIIU_WINDOW_W, ch = WIIU_WINDOW_H;
    Uint32 win_flags = SDL_WINDOW_SHOWN;
#else
    int cw, ch;
    ui_opening_dpi();
    ui_target_client_size(g_ui_native_w, g_ui_native_h, &cw, &ch);
    Uint32 win_flags = SDL_WINDOW_RESIZABLE;
#ifndef _WIN32
    win_flags |= SDL_WINDOW_ALLOW_HIGHDPI;  /* draw in px, not points */
#endif
    const WindowRestorePlan *plan = window_place_plan(cw, ch);
    if (plan->placed) {
        wx = plan->client.x; wy = plan->client.y;
        cw = plan->client.w; ch = plan->client.h;
    }
#endif
    g_sdl_win = SDL_CreateWindow("Lovelock", wx, wy, cw, ch, win_flags);
    if (!g_sdl_win) {
        sdl_no_window("window");
        SDL_Quit();
        return;
    }
    g_sdl_win_ms = host_elapsed_ms();
    sdl_set_window_icon();
    g_sdl_ren = SDL_CreateRenderer(g_sdl_win, -1, SDL_RENDERER_ACCELERATED);
    if (!g_sdl_ren) g_sdl_ren = SDL_CreateRenderer(g_sdl_win, -1, 0);
    if (!g_sdl_ren) {
        sdl_no_window("renderer");
        SDL_DestroyWindow(g_sdl_win); g_sdl_win = NULL;
        SDL_Quit();
        return;
    }
    SDL_SetRenderDrawColor(g_sdl_ren, 0, 0, 0, 255);
#ifdef __WIIU__
    g_ui_active = 1;
    /* Open the GamePad joystick immediately so SDL starts delivering touch
     * events; hot-plug/add events below handle late detection too. */
    {
        int n = SDL_NumJoysticks();
        if (trace_enabled())
            trace_log("[WIIU] SDL init ok, joysticks=%d window=%dx%d\n",
                      n, WIIU_WINDOW_W, WIIU_WINDOW_H);
        if (n > 0) wiiu_joystick_open(0);
    }
    /* SDL_StartTextInput is intentionally NOT called here: on Wii U it opens
     * the system software keyboard.  Minus opens it on demand. */
#else
    SDL_StartTextInput();
    sdl_install_blank_cursor();
    g_ui_active = 1;
    /* An X11 window manager puts the frame, not the client area, at the place
     * given to SDL_CreateWindow().  Once the window is shown SDL knows the
     * frame's size and gets it right.  Elsewhere this changes nothing. */
    if (plan->placed) {
        SDL_PumpEvents();
        SDL_SetWindowPosition(g_sdl_win, wx, wy);
    }
#ifndef _WIN32
    ui_area_update(g_sdl_win);
#endif
    /* macOS and Wayland tell the scaling only now. */
    int dpi = window_place_find_dpi(g_sdl_win, sdl_dpi_map().px_w);
    /* The size may be saved for another one, also if it is 100% now. */
    if (dpi != window_place_dpi() ||
        (plan->sized && plan->dpi > 0 && plan->dpi != dpi)) {
        int nw, nh;
        window_place_set_dpi(dpi);
        ui_area_update(g_sdl_win);
        ui_target_client_size(g_ui_native_w, g_ui_native_h, &nw, &nh);
        if (plan->sized) window_place_normal_size(&nw, &nh);
        if (nw != cw || nh != ch) SDL_SetWindowSize(g_sdl_win, nw, nh);
        window_place_dpi_resized(nw, nh);
        if (trace_enabled()) trace_log("[HOST] dpi=%d client=%dx%d\n", dpi, nw, nh);
    }
#ifdef _WIN32
    if (!plan->placed) {
        WindowMonitor at;
        SDL_GetWindowPosition(g_sdl_win, &wx, &wy);
        SDL_GetWindowSize(g_sdl_win, &cw, &ch);
        if (window_place_monitor(g_sdl_win, &at) &&
            ui_first_place(g_sdl_win, at.title_h, cw, ch, &wx, &wy))
            SDL_SetWindowPosition(g_sdl_win, wx, wy);
    }
#endif
    window_place_sample(g_sdl_win, 0, g_ui_native_w, g_ui_native_h);
    if (plan->maximized) SDL_MaximizeWindow(g_sdl_win);
    if (plan->fullscreen) sdl_set_fullscreen(1);
    int ccw = 0, cch = 0;
    if (!ui_current_client_size(&ccw, &cch)) { ccw = ui_px(cw); cch = ui_px(ch); }
    ui_apply_virtual_for_client(ccw, cch, 0);
#endif
}

#ifndef __WIIU__
static int ui_pointer_get(int *x, int *y, int *w, int *h)
{
    int wx, wy;
    if (!g_sdl_win) {
        *x = g_pointer_sim_x;
        *y = g_pointer_sim_y;
        *w = g_ui_headless_w;
        *h = g_ui_headless_h;
        return 1;
    }
    /* Not SDL_GetMouseState(): events still waiting are older than this. */
    SDL_GetGlobalMouseState(x, y);
    SDL_GetWindowPosition(g_sdl_win, &wx, &wy);
    SDL_GetWindowSize(g_sdl_win, w, h);
    *x -= wx;
    *y -= wy;
    return 1;
}

static void ui_pointer_set(int x, int y)
{
    if (g_sdl_win) SDL_WarpMouseInWindow(g_sdl_win, x, y);
    else { g_pointer_sim_x = x; g_pointer_sim_y = y; }
}

static SDL_Texture *g_sdl_aid_tex;
static unsigned long g_sdl_aid_frame;       /* PointerAid.frame uploaded */

static void sdl_draw_pointer_aid(void)
{
    int w = 0, h = 0;
    SDL_GetRendererOutputSize(g_sdl_ren, &w, &h);
    HostPresentView v = ui_present_view(w, h, g_sdl_fullscreen);
    const PointerAid *a = ui_pointer_aid(&v);
    if (g_sdl_aid_tex && (a ? g_sdl_aid_frame != a->frame : !g_pointer_aid.img.px)) {
        SDL_DestroyTexture(g_sdl_aid_tex);
        g_sdl_aid_tex = NULL;
    }
    if (!a) return;
    if (!g_sdl_aid_tex) {
        g_sdl_aid_tex = SDL_CreateTexture(g_sdl_ren, SDL_PIXELFORMAT_ARGB8888,
                                          SDL_TEXTUREACCESS_STATIC, a->img.w, a->img.h);
        if (!g_sdl_aid_tex) return;
        SDL_SetTextureBlendMode(g_sdl_aid_tex, SDL_BLENDMODE_BLEND);
        SDL_UpdateTexture(g_sdl_aid_tex, NULL, a->img.px, a->img.w * 4);
        g_sdl_aid_frame = a->frame;
    }
    SDL_Rect dst = { a->x, a->y, a->img.w, a->img.h };
    SDL_RenderCopy(g_sdl_ren, g_sdl_aid_tex, NULL, &dst);
}
#endif

static SDL_Texture *g_sdl_ovl_tex;
static int g_sdl_ovl_w, g_sdl_ovl_h;
static unsigned long g_sdl_ovl_frame;       /* HostPages.frame uploaded */

/* Blend the open overlay pages over the scaled game image. */
static void sdl_draw_overlay(void)
{
    SDL_Rect r;
    if (!sdl_overlay_rect(&r) || !ui_overlay_update(r.w, r.h)) {
        if (g_sdl_ovl_tex) SDL_DestroyTexture(g_sdl_ovl_tex);
        g_sdl_ovl_tex = NULL;
        return;
    }
    unsigned long frame = host_ui_pages(&g_host_ui)->frame;
    if (!g_sdl_ovl_tex || g_sdl_ovl_w != r.w || g_sdl_ovl_h != r.h) {
        if (g_sdl_ovl_tex) SDL_DestroyTexture(g_sdl_ovl_tex);
        g_sdl_ovl_tex = SDL_CreateTexture(g_sdl_ren, SDL_PIXELFORMAT_ARGB8888,
                                          SDL_TEXTUREACCESS_STREAMING, r.w, r.h);
        if (!g_sdl_ovl_tex) {
            if (trace_enabled())
                trace_log("[UI] overlay texture %dx%d failed: %s\n", r.w, r.h,
                          SDL_GetError());
            return;
        }
        SDL_SetTextureBlendMode(g_sdl_ovl_tex, SDL_BLENDMODE_BLEND);
        g_sdl_ovl_w = r.w;
        g_sdl_ovl_h = r.h;
        g_sdl_ovl_frame = frame - 1;
    }
    if (g_sdl_ovl_frame != frame) {
        SDL_UpdateTexture(g_sdl_ovl_tex, NULL, g_ovl_surface.px, r.w * 4);
        g_sdl_ovl_frame = frame;
    }
    SDL_RenderCopy(g_sdl_ren, g_sdl_ovl_tex, NULL, &r);
#ifdef __WIIU__
    if (host_ui_is_open(&g_host_ui)) wiiu_draw_overlay_pointer();
#endif
}

#ifndef __WIIU__
static SDL_Texture *g_sdl_filter_tex;
static int g_sdl_filter_w, g_sdl_filter_h;
static int g_sdl_filter_failed;     /* no texture of that size: draw unfiltered */

/* Draw the frame where the display settings put it.  A filtered image already
 * has its final size; otherwise the renderer scales with nearest sampling. */
static void sdl_draw_frame(void)
{
    int rw = 0, rh = 0;
    HostPresentRect r;
    HostPresentImage img;
    SDL_GetRendererOutputSize(g_sdl_ren, &rw, &rh);
    HostPresentView v = ui_present_view(rw, rh, g_sdl_fullscreen);
    host_present_colors(&g_present, &g_present_cfg, g_ui_rgb, g_ui_w, g_ui_h);
    if (host_present_rect(&g_present_cfg, &v, &r) &&
        (r.w != g_sdl_filter_w || r.h != g_sdl_filter_h))
        g_sdl_filter_failed = 0;
    int filtered = !g_sdl_filter_failed &&
        host_present_filter(&g_present, &g_present_cfg, &v, g_ui_rgb, &img);
    if (g_sdl_filter_tex && (!filtered || g_sdl_filter_w != img.rect.w ||
                             g_sdl_filter_h != img.rect.h)) {
        SDL_DestroyTexture(g_sdl_filter_tex);
        g_sdl_filter_tex = NULL;
    }
    if (filtered && !g_sdl_filter_tex) {
        g_sdl_filter_tex = SDL_CreateTexture(g_sdl_ren,
            SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
            img.rect.w, img.rect.h);
        g_sdl_filter_w = img.rect.w;
        g_sdl_filter_h = img.rect.h;
        img.y0 = 0;
        img.y1 = img.rect.h;
        if (!g_sdl_filter_tex) {
            g_sdl_filter_failed = 1;
            fprintf(stderr, "[SDL] display filter off, no %dx%d texture: %s\n",
                    img.rect.w, img.rect.h, SDL_GetError());
        }
    }
    if (filtered && g_sdl_filter_tex) {
        SDL_Rect dst = { img.rect.x, img.rect.y, img.rect.w, img.rect.h };
        SDL_Rect rows = { 0, img.y0, img.rect.w, img.y1 - img.y0 };
        if (rows.h > 0)
            SDL_UpdateTexture(g_sdl_filter_tex, &rows,
                              img.px + (size_t)img.y0 * img.rect.w,
                              img.rect.w * 4);
        SDL_RenderCopy(g_sdl_ren, g_sdl_filter_tex, NULL, &dst);
        return;
    }
    size_t n = (size_t)g_ui_w * (size_t)g_ui_h;
    for (size_t i = 0; i < n; i++)
        g_sdl_argb[i] = 0xFF000000u | ((uint32_t)g_ui_rgb[i * 3] << 16) |
                        ((uint32_t)g_ui_rgb[i * 3 + 1] << 8) |
                        g_ui_rgb[i * 3 + 2];
    SDL_UpdateTexture(g_sdl_tex, NULL, g_sdl_argb, g_ui_w * 4);
    if (host_present_rect(&g_present_cfg, &v, &r)) {
        SDL_Rect dst = { r.x, r.y, r.w, r.h };
        SDL_RenderCopy(g_sdl_ren, g_sdl_tex, NULL, &dst);
    } else {
        SDL_RenderCopy(g_sdl_ren, g_sdl_tex, NULL, NULL);
    }
}
#endif

static char g_sdl_snap[32];     /* pending SIMEARTH_UI_SCRIPT snapshot */

static void ui_client_snapshot(const char *name)
{
    if (g_ui_active) snprintf(g_sdl_snap, sizeof g_sdl_snap, "%s", name);
    else ui_soft_snapshot(name);
}

/* Read the composed frame back before it is presented. */
static void sdl_take_snapshot(void)
{
    int w = 0, h = 0;
    SDL_GetRendererOutputSize(g_sdl_ren, &w, &h);
    uint32_t *px = w > 0 && h > 0 ?
        (uint32_t *)malloc((size_t)w * (size_t)h * 4) : NULL;
    if (px && SDL_RenderReadPixels(g_sdl_ren, NULL, SDL_PIXELFORMAT_ARGB8888,
                                   px, w * 4) == 0)
        ui_write_ppm(g_sdl_snap, px, w, h);
    free(px);
    g_sdl_snap[0] = '\0';
}

static void sdl_present(CPU *cpu)
{
    if (!g_ui_active || !cpu || !cpu->mem) return;
    int nw = 640, nh = 350;
    video_get_native_size(&nw, &nh);
#ifndef __WIIU__
    sdl_check_dpi();
    if (nw != g_ui_native_w || nh != g_ui_native_h) {
        g_ui_native_w = nw;
        g_ui_native_h = nh;
        int cw, ch;
        ui_target_client_size(nw, nh, &cw, &ch);
        window_place_mode_size(nw, nh, &cw, &ch);
        if (g_sdl_fullscreen) {
            window_place_set_size(cw, ch, 0);
            ui_fullscreen_mode_changed();
        } else if (g_sdl_win) {
            SDL_SetWindowSize(g_sdl_win, cw, ch);
            ui_apply_virtual_for_client(ui_px(cw), ui_px(ch), 1);
        }
    }
#else
    (void)nw; (void)nh;
#endif
    video_get_size(&g_ui_w, &g_ui_h);
    if (g_ui_w <= 0 || g_ui_h <= 0 ||
        g_ui_w > UI_VIRTUAL_MAX_W || g_ui_h > UI_VIRTUAL_MAX_H) return;
    if (!g_sdl_tex || g_sdl_tex_w != g_ui_w || g_sdl_tex_h != g_ui_h) {
        if (g_sdl_tex) SDL_DestroyTexture(g_sdl_tex);
        g_sdl_tex = SDL_CreateTexture(g_sdl_ren, SDL_PIXELFORMAT_ARGB8888,
                                      SDL_TEXTUREACCESS_STREAMING, g_ui_w, g_ui_h);
        g_sdl_tex_w = g_ui_w;
        g_sdl_tex_h = g_ui_h;
        if (!g_sdl_tex) return;
    }
    video_render_rgb(cpu, g_ui_rgb);
#ifdef __WIIU__
    wiiu_pointer_clamp();
    g_wiiu_pointer_x = (int)(g_wiiu_stick_fx + 0.5f);
    g_wiiu_pointer_y = (int)(g_wiiu_stick_fy + 0.5f);
    wiiu_draw_pointer(g_ui_rgb, g_ui_w, g_ui_h);
#endif
    SDL_RenderClear(g_sdl_ren);
#ifdef __WIIU__
    size_t n = (size_t)g_ui_w * (size_t)g_ui_h;
    for (size_t i = 0; i < n; i++) {
        uint32_t r = g_ui_rgb[i * 3 + 0];
        uint32_t g = g_ui_rgb[i * 3 + 1];
        uint32_t b = g_ui_rgb[i * 3 + 2];
        g_sdl_argb[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
    }
    SDL_UpdateTexture(g_sdl_tex, NULL, g_sdl_argb, g_ui_w * 4);
    {
        /* Keep the guest aspect ratio on both the TV (16:9 720p/1080p) and
         * the GamePad (16:9 854x480) by pillarboxing/letterboxing inside the
         * 1280x720 window.  Touch input uses this exact destination rect. */
        int ww = WIIU_WINDOW_W, wh = WIIU_WINDOW_H;
        if (g_sdl_win) SDL_GetWindowSize(g_sdl_win, &ww, &wh);
        wiiu_fit_rect(ww, wh, g_ui_w, g_ui_h,
                      &g_wiiu_dst_x, &g_wiiu_dst_y,
                      &g_wiiu_dst_w, &g_wiiu_dst_h);
        SDL_Rect dst;
        dst.x = g_wiiu_dst_x;
        dst.y = g_wiiu_dst_y;
        dst.w = g_wiiu_dst_w;
        dst.h = g_wiiu_dst_h;
        SDL_RenderCopy(g_sdl_ren, g_sdl_tex, NULL, &dst);
    }
#else
    sdl_draw_frame();
    sdl_draw_pointer_aid();
#endif
    sdl_draw_overlay();
    if (g_sdl_snap[0]) sdl_take_snapshot();
    SDL_RenderPresent(g_sdl_ren);
    enhancements_dispatch_video_present(cpu, g_ui_w, g_ui_h);
}

/* The physical key of an event, with the modifiers held. */
static HostBinding sdl_binding(const SDL_Keysym *k)
{
    unsigned code = host_key_from_hid((unsigned)k->scancode);
    if (k->sym == SDLK_RETURN || k->sym == SDLK_KP_ENTER)
        code = HOST_KEY_ENTER;
    else if (k->sym >= SDLK_F1 && k->sym <= SDLK_F12)
        code = host_key_f((int)(k->sym - SDLK_F1) + 1);
    else if (k->sym >= SDLK_F13 && k->sym <= SDLK_F24)
        code = host_key_f((int)(k->sym - SDLK_F13) + 13);
    else if (k->sym == SDLK_ESCAPE)     /* Esc and Caps Lock may be swapped */
        code = HOST_KEY_ESC;
    else if (k->sym == SDLK_CAPSLOCK)
        code = HOST_KEY_CAPS;
    unsigned mods = sdl_host_ui_mods(k->mod & ~KMOD_MODE);
    if ((SDL_GetModState() & KMOD_ALT) || g_sdl_alt_down)
        mods |= HOST_UI_MOD_ALT;
    /* AltGr types characters, but AltGr+Enter is still Enter. */
    if ((k->mod & KMOD_MODE) && code != HOST_KEY_ENTER)
        mods |= HOST_UI_MOD_ALT;
    return host_bind_key((uint16_t)code, mods);
}

static uint32_t ui_key_char(uint16_t code)
{
    for (int sc = SDL_SCANCODE_A; sc <= SDL_SCANCODE_NONUSBACKSLASH; sc++) {
        if (host_key_from_hid((unsigned)sc) != code) continue;
        SDL_Keycode sym = SDL_GetKeyFromScancode((SDL_Scancode)sc);
        return sym & SDLK_SCANCODE_MASK ? 0 : (uint32_t)sym;
    }
    return 0;
}

/* Keyboard events, shared by the event loop and SIMEARTH_UI_SCRIPT. */
static void sdl_text_input(const char *text)
{
#ifdef __WIIU__
    /* Text returned by the Wii U software keyboard is a whole
     * string (and may contain several characters). */
    if (g_wiiu_swkbd_open) {
        wiiu_inject_text(text);
        return;
    }
#endif
    if (host_ui_is_open(&g_host_ui)) {
        const char *t = text;
        for (uint32_t cp; (cp = hw_utf8_next(&t)) != 0;)
            ui_overlay_char(cp);
        return;
    }
    if (ui_overlay_char(keymap_utf8_first(text, strlen(text)))) return;
    if (g_pending_key.active && !g_pending_key.made) {
        size_t tn = strlen(text);
        uint32_t cp = keymap_utf8_first(text, tn);
        ui_pending_text(cp);
    }
}

static int sdl_assist_mod(SDL_Keycode sym)
{
    switch (sym) {
        case SDLK_LSHIFT: case SDLK_RSHIFT: return 0;
        case SDLK_LCTRL: case SDLK_RCTRL: return 1;
        case SDLK_LALT: return 2;
        case SDLK_RALT: case SDLK_MODE: case SDLK_LGUI: case SDLK_RGUI:
        case SDLK_CAPSLOCK: case SDLK_NUMLOCKCLEAR: case SDLK_SCROLLLOCK:
            return ASSIST_KEY_IGNORED;
        default: return ASSIST_KEY_OTHER;
    }
}

/* What a key types with a sticky modifier.  The system does not know about that
 * modifier, so its text is no use; SDL only gives the character without Shift, and
 * punctuation then follows the US layout. */
static uint8_t sdl_sticky_ascii(SDL_Keycode sym, SDL_Scancode sc, Uint16 mod)
{
    static const char plain[] = "`-=[]\\;',./", shifted[] = "~_+{}|:\"<>?";
    const char *p = sym > 0x20 && sym < 0x7F && (mod & KMOD_SHIFT)
                    ? strchr(plain, (int)sym) : NULL;
    return p ? (uint8_t)shifted[p - plain] : sdl_fallback_ascii(sym, sc, mod);
}

/* After the input assists.  sticky: some modifier is only down because of them. */
static void sdl_key_down_now(const SDL_KeyboardEvent *ev, int sticky)
{
    SDL_Scancode sc = ev->keysym.scancode;
    SDL_Keycode sym = ev->keysym.sym;
    Uint8 mod = ev->keysym.mod;
    unsigned hmods = sdl_host_ui_mods(ev->keysym.mod);
    /* SDL or the window manager closes the window.  The game would take it for
     * F4 and open a menu. */
    if (sym == SDLK_F4 && (ev->keysym.mod & KMOD_ALT) &&
        !(ev->keysym.mod & KMOD_CTRL)) return;
    if (ui_host_key_down(sdl_host_ui_key(sym, sc, hmods),
                         sdl_binding(&ev->keysym), ev->repeat))
        return;
    if (sym == SDLK_LALT || sym == SDLK_RALT) {
        if (!ev->repeat) {
            g_sdl_alt_down = 1;
            uint8_t scan = sdl_key_scan(sc, sym);
            if (scan) {
                uint16_t ax = keymap_apply(&g_host_keymap, scan,
                                           (uint16_t)(scan << 8));
                g_sdl_alt_id = sc ? ((uint32_t)sc | 0x10000u)
                                  : ((uint32_t)scan | 0x20000u);
                g_sdl_alt_ax = ax;
                g_sdl_alt_pending = ax ? 1 : 0;
                g_sdl_alt_forwarded = 0;
            }
        }
        return;
    }
    if (ev->repeat) return;
    ui_pending_resolve();
    if (g_sdl_alt_pending && !g_sdl_alt_forwarded) {
        ui_guest_key_make_id(g_sdl_alt_id, g_sdl_alt_ax);
        g_sdl_alt_forwarded = 1;
        g_sdl_alt_pending = 0;
    }
    uint8_t scan = sdl_key_scan(sc, sym);
    if (!scan) return;
    uint32_t id = sc ? ((uint32_t)sc | 0x10000u)
                     : ((uint32_t)scan | 0x20000u);
    const struct KeyRemapEntry *r = keymap_find(&g_host_keymap,
                                                scan);
    if (r) {
        if (trace_enabled())
            trace_log("[HOST] keymap host=%02X ax=%04X\n",
                      scan, r->guest_ax);
        ui_guest_key_make_id(id, r->guest_ax);
        return;
    }
    uint8_t fixed = 0;
    if (sdl_immediate_ascii(sc, sym, &fixed)) {
        ui_guest_key_make_id(id,
            (uint16_t)(((unsigned)scan << 8) | fixed));
        return;
    }
    if (sticky) {               /* its own text event finds nothing waiting */
        ui_pending_resolve();
        ui_guest_key_make_id(id, (uint16_t)(((unsigned)scan << 8) |
                                            sdl_sticky_ascii(sym, sc, ev->keysym.mod)));
        return;
    }
    uint8_t fallback = sdl_fallback_ascii(sym, sc, mod);
    ui_pending_begin(id, scan, fallback);
}

static SDL_Keysym g_sdl_mod_key[ASSIST_MODS];   /* pressed last */

static void sdl_key_down(const SDL_KeyboardEvent *ev)
{
    SDL_KeyboardEvent e = *ev;
    int mod = sdl_assist_mod(ev->keysym.sym);
    if (ui_assist_key(mod, ev->keysym.scancode ? (uint32_t)ev->keysym.scancode
                                               : (uint32_t)ev->keysym.sym,
                      1, ev->repeat)) return;
    if (mod >= 0 && !ev->repeat) g_sdl_mod_key[mod] = ev->keysym;
    unsigned sticky = input_assist_mods(&g_assist);
    if (sticky & ASSIST_SHIFT) e.keysym.mod |= KMOD_LSHIFT;
    if (sticky & ASSIST_CTRL) e.keysym.mod |= KMOD_LCTRL;
    if (sticky & ASSIST_ALT) e.keysym.mod |= KMOD_LALT;
    sdl_key_down_now(&e, sticky != 0);
}

static void sdl_key_up_now(const SDL_KeyboardEvent *ev)
{
    SDL_Scancode sc = ev->keysym.scancode;
    SDL_Keycode sym = ev->keysym.sym;
    if (ui_host_key_up(sdl_binding(&ev->keysym))) return;
    if (sym == SDLK_LALT || sym == SDLK_RALT) {
        if (g_sdl_alt_forwarded)
            ui_guest_key_break_id(g_sdl_alt_id);
        g_sdl_alt_down = 0;
        g_sdl_alt_pending = 0;
        g_sdl_alt_forwarded = 0;
        return;
    }
    uint8_t scan = sdl_key_scan(sc, sym);
    if (!scan) return;
    uint32_t id = sc ? ((uint32_t)sc | 0x10000u)
                     : ((uint32_t)scan | 0x20000u);
    if (ui_pending_keyup(id)) return;
    ui_guest_key_break_id(id);
}

static void sdl_key_up(const SDL_KeyboardEvent *ev)
{
    if (!ui_assist_key(sdl_assist_mod(ev->keysym.sym),
                       ev->keysym.scancode ? (uint32_t)ev->keysym.scancode
                                           : (uint32_t)ev->keysym.sym, 0, 0))
        sdl_key_up_now(ev);
    ui_assist_flush(1);
}

static void ui_native_mod_up(int mod)
{
    SDL_KeyboardEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SDL_KEYUP;
    ev.keysym = g_sdl_mod_key[mod];
    if (ev.keysym.sym) sdl_key_up_now(&ev);
}

static void sdl_mouse_motion(int x, int y)
{
#ifndef __WIIU__
    ui_pointer_scale(&x, &y);
#endif
    if (!sdl_overlay_mouse(HW_MOUSE_MOVE, x, y, 0, 0)) sdl_update_mouse(x, y, -1, 0);
}

#ifndef __WIIU__
/* SIMEARTH_UI_SCRIPT motion: the pointer has moved to here. */
static void ui_script_native_motion(int x, int y) { sdl_mouse_motion(x, y); }
#endif

static void sdl_mouse_button(const SDL_MouseButtonEvent *ev)
{
    int x = ev->x, y = ev->y;
#ifndef __WIIU__
    ui_pointer_scale(&x, &y);
#endif
    int b = ev->button == SDL_BUTTON_LEFT ? 0 :
            ev->button == SDL_BUTTON_RIGHT ? 1 : -1;
    int down = ev->state == SDL_PRESSED;
    int extra = ev->button == SDL_BUTTON_MIDDLE ? HOST_MOUSE_MIDDLE :
                ev->button == SDL_BUTTON_X1 ? HOST_MOUSE_BACK :
                ev->button == SDL_BUTTON_X2 ? HOST_MOUSE_FORWARD : 0;
    if (extra) (void)ui_host_mouse_button(extra, down);
    if (b >= 0 && !sdl_overlay_mouse(down ? HW_MOUSE_DOWN : HW_MOUSE_UP,
                                     x, y, b, 0))
        sdl_update_mouse(x, y, b, down);
}

/* SIMEARTH_UI_SCRIPT click and button, as the event loop sees them. */
static void ui_script_native_button(int x, int y, int button, int down)
{
    SDL_MouseButtonEvent ev;
    if (button < 0) {
        sdl_update_mouse(x, y, -1, 0);
        return;
    }
    memset(&ev, 0, sizeof ev);
    static const Uint8 name[] = { SDL_BUTTON_LEFT, SDL_BUTTON_RIGHT, SDL_BUTTON_MIDDLE,
                                  SDL_BUTTON_X1, SDL_BUTTON_X2 };
    if (button > 4) return;
    ev.button = name[button];
    ev.x = x;
    ev.y = y;
    ev.state = down ? SDL_PRESSED : SDL_RELEASED;
    sdl_mouse_button(&ev);
}

/* SIMEARTH_UI_SCRIPT press/down/up: what the event loop does for one key.  Not
 * SDL_PushEvent(): sdl2-compat crashes on pushed text events. */
static void ui_script_native_key(const char *name, int down)
{
    static const struct { const char *name; SDL_Keycode sym; Uint16 mod; } keys[] = {
        { "CTRL", SDLK_LCTRL, KMOD_LCTRL }, { "SHIFT", SDLK_LSHIFT, KMOD_LSHIFT },
        { "ALT", SDLK_LALT, KMOD_LALT }, { "ENTER", SDLK_RETURN, 0 },
        { "ESC", SDLK_ESCAPE, 0 }, { "BACKSPACE", SDLK_BACKSPACE, 0 },
        { "TAB", SDLK_TAB, 0 }, { "SPACE", SDLK_SPACE, 0 },
        { "LEFT", SDLK_LEFT, 0 }, { "RIGHT", SDLK_RIGHT, 0 },
        { "UP", SDLK_UP, 0 }, { "DOWN", SDLK_DOWN, 0 },
        { "HOME", SDLK_HOME, 0 }, { "END", SDLK_END, 0 },
        { "INSERT", SDLK_INSERT, 0 }, { "DELETE", SDLK_DELETE, 0 },
        { "PAUSE", SDLK_PAUSE, 0 },
    };
    static Uint8 held[SDL_NUM_SCANCODES];
    static Uint16 mods;
    SDL_Keycode sym = name[1] ? 0 : tolower((unsigned char)name[0]);
    Uint16 mod = 0;
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
        if (!strcmp(name, keys[i].name)) { sym = keys[i].sym; mod = keys[i].mod; }
    int fn = name[0] == 'F' ? atoi(name + 1) : 0;
    if (fn >= 1 && fn <= 12) sym = SDLK_F1 + (fn - 1);
    if (!sym) return;
    mods = (Uint16)(down ? mods | mod : mods & ~mod);
    if (trace_enabled())
        trace_log("[UI] native %s %s\n", down ? "down" : "up", name);
    SDL_KeyboardEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.type = down ? SDL_KEYDOWN : SDL_KEYUP;
    ev.state = down ? SDL_PRESSED : SDL_RELEASED;
    ev.keysym.sym = sym;
    ev.keysym.scancode = SDL_GetScancodeFromKey(sym);
    /* Without a window SDL2 has no keymap yet; sdl2-compat always has one. */
    if (ev.keysym.scancode == SDL_SCANCODE_UNKNOWN)
        ev.keysym.scancode = SDL_GetScancodeFromName(SDL_GetKeyName(sym));
    ev.keysym.mod = mods;
    ev.repeat = down && held[ev.keysym.scancode];
    held[ev.keysym.scancode] = down ? 1 : 0;
    if (down) sdl_key_down(&ev);
    else sdl_key_up(&ev);
    if (down && sym >= 0x20 && sym < 0x7F && !(mods & (KMOD_CTRL | KMOD_ALT))) {
        char text[2] = { (char)((mods & KMOD_SHIFT) ? toupper(sym) : sym), 0 };
        sdl_text_input(text);
    }
    ui_pending_resolve();
}

static void ui_show_window(void)
{
    if (!g_sdl_win) return;
    if (SDL_GetWindowFlags(g_sdl_win) & SDL_WINDOW_MINIMIZED)
        SDL_RestoreWindow(g_sdl_win);
    SDL_RaiseWindow(g_sdl_win);
}

static void ui_end_window(void)
{
    if (g_ui_active)
        window_place_sample(g_sdl_win, g_sdl_fullscreen, g_ui_native_w,
                            g_ui_native_h);
    g_ui_active = 0;
}

/* Later files of the same drop are ignored. */
static void sdl_drop_event(const SDL_DropEvent *ev)
{
    static int seen;
    if (ev->type == SDL_DROPBEGIN) seen = 0;
    if (ev->type == SDL_DROPFILE && ev->file && !seen++) ui_dropped(ev->file);
    SDL_free(ev->file);
}

static void ui_script_drop(const char *path)
{
    SDL_DropEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SDL_DROPBEGIN;
    sdl_drop_event(&ev);
    ev.type = SDL_DROPFILE;
    ev.file = SDL_strdup(path);
    sdl_drop_event(&ev);
}

/* SIMEARTH_UI_SCRIPT close/quit: the events SDL would send. */
static void ui_script_close(int by_system)
{
    SDL_Event ev;
    if (!g_ui_active) {
        if (by_system) sim_terminate(0);
        g_leave_request = SAVE_UI_CLOSE;
        return;
    }
    memset(&ev, 0, sizeof ev);
    if (!by_system) {
        ev.type = SDL_WINDOWEVENT;
        ev.window.event = SDL_WINDOWEVENT_CLOSE;
        SDL_PushEvent(&ev);
        memset(&ev, 0, sizeof ev);
    }
    ev.type = SDL_QUIT;
    SDL_PushEvent(&ev);
}

static void sdl_window_event(Uint8 event, int minimized)
{
    ui_set_minimized(minimized);
    if (event == SDL_WINDOWEVENT_FOCUS_LOST) {
        ui_focus_changed(0);
        g_sdl_alt_down = 0;
        g_sdl_alt_pending = 0;
        g_sdl_alt_forwarded = 0;
    } else if (event == SDL_WINDOWEVENT_FOCUS_GAINED) {
        ui_focus_changed(1);
    } else if (event == SDL_WINDOWEVENT_SIZE_CHANGED ||
               event == SDL_WINDOWEVENT_RESIZED) {
        int ccw = 0, cch = 0;
#ifndef __WIIU__
        sdl_check_dpi();
#endif
        if (ui_current_client_size(&ccw, &cch))
            ui_apply_virtual_for_client(ccw, cch, 1);
    }
}

static int sdl_minimized(void)
{
    return g_sdl_win && (SDL_GetWindowFlags(g_sdl_win) & SDL_WINDOW_MINIMIZED) != 0;
}

/* A window that opens without focus gets no event for it, so look once.  X11,
 * Wayland and macOS give focus some time after the window opens. */
#ifdef _WIN32
#define SDL_START_FOCUS_MS 0
#else
#define SDL_START_FOCUS_MS 500
#endif
static void sdl_check_start_focus(void)
{
#ifndef __WIIU__    /* always in front; SDL may not report focus there */
    static int done;
    if (done || host_elapsed_ms() - g_sdl_win_ms < SDL_START_FOCUS_MS) return;
    done = 1;
    ui_focus_changed(!g_ui_script_unfocused &&
                     (SDL_GetWindowFlags(g_sdl_win) & SDL_WINDOW_INPUT_FOCUS) != 0);
#endif
}

static void ui_script_window(enum UiWindowEvent event)
{
    static const Uint8 sdl[] = {
        SDL_WINDOWEVENT_FOCUS_GAINED, SDL_WINDOWEVENT_FOCUS_LOST,
        SDL_WINDOWEVENT_MINIMIZED, SDL_WINDOWEVENT_RESTORED,
    };
    sdl_window_event(sdl[event], event == UI_WIN_MINIMIZE ||
                     (event != UI_WIN_RESTORE && g_window.minimized));
}

void platform_ui_poll(CPU *cpu)
{
#ifdef __WIIU__
    /* Wii U builds have no pthreads: the timer tick refresh and watchdog are
     * pumped cooperatively from the runtime's regular UI poll points. */
    tick_pump_once();
    watchdog_poll();
#endif
    if (g_wheel_script_i < g_wheel_script_n) wheel_script_poll();
    if (g_virtual_ev_n > 0) ui_virtual_script_poll(cpu);
    error_page_poll();
    ui_mapview_watch();
    ui_events_poll();
    ui_pads_poll();
    ui_assist_poll();
    if (host_ui_script_poll() || g_restart_pending) {
        sim_terminate(0);
        return;
    }
    ui_speed_poll(cpu);
    if (ui_leave_poll()) {
        ui_end_window();
        sim_terminate(0);
        return;
    }
    ui_audio_poll();
    if (!g_ui_active) {
        ui_title_poll_headless(cpu);
        return;
    }
    if (!ui_pump_due()) return;
    static int close_event;
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        switch (ev.type) {
            case SDL_QUIT:
                /* Closing the window sends a window event first.  Without it,
                 * a signal or the system wants the program to end now. */
                if (close_event) {
                    close_event = 0;
                    g_leave_request = SAVE_UI_CLOSE;
                    break;
                }
                window_place_sample(g_sdl_win, g_sdl_fullscreen, g_ui_native_w,
                                    g_ui_native_h);
                g_ui_active = 0;
                sim_terminate(0);
                return;
#ifndef __WIIU__
            case SDL_DISPLAYEVENT:      /* another resolution or set of monitors */
                if (g_sdl_win) ui_area_update(g_sdl_win);
                break;
#endif
            case SDL_WINDOWEVENT:
                if (ev.window.event == SDL_WINDOWEVENT_CLOSE) close_event = 1;
                sdl_window_event(ev.window.event, sdl_minimized());
                break;
            case SDL_TEXTINPUT:
                sdl_text_input(ev.text.text);
                break;
            case SDL_DROPBEGIN:
            case SDL_DROPFILE:
            case SDL_DROPTEXT:
                sdl_drop_event(&ev.drop);
                break;
            case SDL_RENDER_TARGETS_RESET:
            case SDL_RENDER_DEVICE_RESET:
                /* Texture contents are gone; the next present rebuilds it. */
                if (g_sdl_ovl_tex) SDL_DestroyTexture(g_sdl_ovl_tex);
                g_sdl_ovl_tex = NULL;
#ifndef __WIIU__
                if (g_sdl_filter_tex) SDL_DestroyTexture(g_sdl_filter_tex);
                g_sdl_filter_tex = NULL;
                if (g_sdl_aid_tex) SDL_DestroyTexture(g_sdl_aid_tex);
                g_sdl_aid_tex = NULL;
#endif
                break;
            case SDL_KEYDOWN:
                sdl_key_down(&ev.key);
                break;
            case SDL_KEYUP:
                sdl_key_up(&ev.key);
                break;
            case SDL_MOUSEMOTION:
                sdl_mouse_motion(ev.motion.x, ev.motion.y);
                break;
            case SDL_MOUSEBUTTONDOWN:
            case SDL_MOUSEBUTTONUP:
                sdl_mouse_button(&ev.button);
                break;
#ifdef __WIIU__
            case SDL_FINGERDOWN:
            case SDL_FINGERMOTION: {
                if (ev.tfinger.fingerId != 0) break;
                int gx = 0, gy = 0;
                wiiu_touch_to_guest(ev.tfinger.x, ev.tfinger.y, &gx, &gy);
                g_wiiu_stick_fx = (float)gx;
                g_wiiu_stick_fy = (float)gy;
                g_wiiu_pointer_seen = 1;
                if (ev.type == SDL_FINGERDOWN) g_wiiu_touch_down = 1;
                wiiu_pointer_sync();
                break;
            }
            case SDL_FINGERUP:
                if (ev.tfinger.fingerId == 0) {
                    g_wiiu_touch_down = 0;
                    wiiu_pointer_sync();
                }
                break;
            case SDL_JOYDEVICEADDED:
                wiiu_joystick_open(ev.jdevice.which);
                break;
            case SDL_JOYDEVICEREMOVED:
                wiiu_joystick_close_instance(ev.jdevice.which);
                break;
            case SDL_JOYBUTTONDOWN:
            case SDL_JOYBUTTONUP:
                if (g_wiiu_joy && ev.jbutton.which == g_wiiu_joy_instance)
                    wiiu_gamepad_button(ev.jbutton.button,
                                        ev.type == SDL_JOYBUTTONDOWN);
                break;
            case SDL_JOYAXISMOTION:
                if (g_wiiu_joy && ev.jaxis.which == g_wiiu_joy_instance)
                    wiiu_pointer_stick_axis(ev.jaxis.axis, ev.jaxis.value);
                break;
            case SDL_SYSWMEVENT:
                if (ev.syswm.msg && ev.syswm.msg->subsystem == SDL_SYSWM_WIIU) {
                    unsigned we = ev.syswm.msg->msg.wiiu.event;
                    if (we == SDL_WIIU_SYSWM_SWKBD_OK_FINISH_EVENT ||
                        we == SDL_WIIU_SYSWM_SWKBD_CANCEL_EVENT) {
                        g_wiiu_swkbd_open = 0;
                        SDL_StopTextInput();
                    }
                }
                break;
#endif
            case SDL_MOUSEWHEEL: {
                int dy = ev.wheel.y;
#if SDL_VERSION_ATLEAST(2, 0, 4)
                if (ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) dy = -dy;
#endif
                if (!dy) break;
                int mx = 0, my = 0, gx = 0, gy = 0;
                SDL_GetMouseState(&mx, &my);
#ifndef __WIIU__
                ui_pointer_scale(&mx, &my);
#endif
                if (sdl_overlay_mouse(HW_MOUSE_WHEEL, mx, my, 0, dy)) break;
                if (sdl_map_mouse(mx, my, &gx, &gy))
                    ui_queue_wheel(gx, gy, dy);
                break;
            }
            default:
#ifndef __WIIU__
                sdl_gamepad_event(&ev);
#endif
                break;
        }
    }
    sdl_check_start_focus();
#ifdef __WIIU__
    wiiu_pointer_sync();
#endif
    ui_pending_resolve();
    if (ui_check_host_restart() || g_restart_pending) {
        sim_terminate(0);
        return;
    }
    if (g_ui_screenshot_req) {
        enum UiShotAction action = g_ui_screenshot_req;
        g_ui_screenshot_req = UI_SHOT_NONE;
        ui_screenshot_action(action);
    }
    if (ui_present_due()) {
        unsigned long long start = host_us();
        sdl_present(cpu);
        window_place_sample(g_sdl_win, g_sdl_fullscreen, g_ui_native_w,
                            g_ui_native_h);
        g_ui_rest_until_us =
            host_present_rest_until(&g_present_cfg, start, host_us());
        ui_inspector_poll(cpu);
        ui_title_poll(cpu);
    }
}
#elif defined(_WIN32)
static uint8_t win32_event_scan(WPARAM wp, LPARAM lp)
{
    unsigned vk = (unsigned)wp;
    unsigned scan = (unsigned)((lp >> 16) & 0xFF);
    if (!scan) scan = MapVirtualKeyA(vk, MAPVK_VK_TO_VSC) & 0xFF;
    if (!scan) {
        switch (vk) {
            case VK_RETURN: scan = 0x1C; break;
            case VK_ESCAPE: scan = 0x01; break;
            case VK_SPACE: scan = 0x39; break;
            case VK_BACK: scan = 0x0E; break;
            case VK_TAB: scan = 0x0F; break;
            case VK_MENU: case VK_LMENU: case VK_RMENU: scan = 0x38; break;
            case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: scan = 0x2A; break;
            case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL: scan = 0x1D; break;
            case VK_CAPITAL: scan = 0x3A; break;
            case VK_NUMLOCK: scan = 0x45; break;
            case VK_SCROLL: scan = 0x46; break;
            case VK_UP: scan = 0x48; break;
            case VK_DOWN: scan = 0x50; break;
            case VK_LEFT: scan = 0x4B; break;
            case VK_RIGHT: scan = 0x4D; break;
            default:
                if (vk >= VK_F1 && vk <= VK_F10)
                    scan = 0x3B + (vk - VK_F1);
                break;
        }
    }
    return (uint8_t)scan;
}

/* Host-key identity for make/break matching (track physical extended keys
 * separately even when their set-1 scan byte is the same, e.g. right Ctrl). */
static uint32_t win32_event_id(WPARAM wp, LPARAM lp)
{
    uint8_t scan = win32_event_scan(wp, lp);
    uint32_t id = (uint32_t)scan;
    if (lp & (1L << 24)) id |= 0x100u;
    if (!id) id = ((uint32_t)((unsigned)wp & 0xFFFF) << 16) | 0x10000u;
    return id;
}

/* Keys whose guest ASCII byte is fixed regardless of layout/shift/AltGr. */
static int win32_immediate_ascii(WPARAM wp, uint8_t *ascii)
{
    unsigned vk = (unsigned)wp;
    *ascii = 0;
    switch (vk) {
        case VK_RETURN: *ascii = 0x0D; return 1;
        case VK_ESCAPE: *ascii = 0x1B; return 1;
        case VK_SPACE: *ascii = 0x20; return 1;
        case VK_BACK: *ascii = 0x08; return 1;
        case VK_TAB: *ascii = 0x09; return 1;
        case VK_UP: case VK_DOWN: case VK_LEFT: case VK_RIGHT:
        case VK_HOME: case VK_END: case VK_PRIOR: case VK_NEXT:
        case VK_INSERT: case VK_DELETE:
        case VK_F1: case VK_F2: case VK_F3: case VK_F4:
        case VK_F5: case VK_F6: case VK_F7: case VK_F8:
        case VK_F9: case VK_F10:
        case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT:
        case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL:
        case VK_CAPITAL: case VK_NUMLOCK: case VK_SCROLL:
        case VK_LWIN: case VK_RWIN:
            return 1;
        default:
            return 0;
    }
}

/* Keys held by SIMEARTH_UI_SCRIPT.  Once a script presses a key, only these
 * count: GetKeyState() can return what is held on the real keyboard, even in a
 * run without a window. */
static BYTE g_win_script_state[256];
static int g_win_script_keys;

static int win32_key_down(int vk)
{
    int mod = vk == VK_SHIFT ? ASSIST_SHIFT : vk == VK_CONTROL ? ASSIST_CTRL :
              vk == VK_MENU ? ASSIST_ALT : 0;
    if (input_assist_mods(&g_assist) & (unsigned)mod) return 1;
    return g_win_script_keys ? (g_win_script_state[vk] & 0x80) != 0
                             : (GetKeyState(vk) & 0x8000) != 0;
}

/* Fallback only when WM_CHAR/WM_SYSCHAR does not arrive for a key (e.g. a
 * dead key or synthetic keydown): produce the basic US/shift/caps letter or
 * digit so no printable key is silently dropped. */
static uint8_t win32_fallback_ascii(WPARAM wp)
{
    unsigned vk = (unsigned)wp;
    int shift = win32_key_down(VK_SHIFT);
    int caps = !g_win_script_keys && (GetKeyState(VK_CAPITAL) & 1) != 0;
    if (vk >= 'A' && vk <= 'Z') {
        uint8_t c = (uint8_t)vk;
        if (!(shift ^ caps)) c = (uint8_t)(c - 'A' + 'a');
        return c;
    }
    if (vk >= '0' && vk <= '9') return (uint8_t)vk;
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9)
        return (uint8_t)('0' + (vk - VK_NUMPAD0));
    return 0;
}

/* What a key types with a sticky modifier, which Windows does not know about. */
static uint8_t win32_sticky_ascii(WPARAM wp, uint8_t scan)
{
    BYTE state[256];
    WCHAR ch[4] = { 0 };
    unsigned sticky = input_assist_mods(&g_assist);
    if (g_win_script_keys) memcpy(state, g_win_script_state, sizeof state);
    else if (!GetKeyboardState(state)) memset(state, 0, sizeof state);
    if (sticky & ASSIST_SHIFT) state[VK_SHIFT] |= 0x80;
    if (sticky & ASSIST_CTRL) state[VK_CONTROL] |= 0x80;
    if (sticky & ASSIST_ALT) state[VK_MENU] |= 0x80;
    /* 4: leave a dead key typed before alone. */
    if (ToUnicode((UINT)wp, scan, state, ch, 4, 4) == 1)
        return keymap_unicode_to_dos(ch[0]);
    return win32_fallback_ascii(wp);
}

static int win32_assist_mod(WPARAM wp, LPARAM lp)
{
    switch (wp) {
        case VK_SHIFT: return 0;
        case VK_CONTROL: return 1;
        case VK_MENU: return lp & (1L << 24) ? ASSIST_KEY_IGNORED : 2;
        case VK_LWIN: case VK_RWIN: case VK_CAPITAL: case VK_NUMLOCK:
        case VK_SCROLL: return ASSIST_KEY_IGNORED;
        default: return ASSIST_KEY_OTHER;
    }
}

/* Map a Win32 mouse lParam to the active virtual guest pixel grid, through the
 * rectangle the frame is drawn in. */
static int win32_map_mouse(HWND hwnd, LPARAM lp, int *gx_out, int *gy_out)
{
    RECT rc = { 0, 0, g_ui_headless_w, g_ui_headless_h };
    if (hwnd && !GetClientRect(hwnd, &rc)) return 0;
    HostPresentView v = ui_present_view(rc.right - rc.left, rc.bottom - rc.top,
                                        hwnd ? g_win_fullscreen
                                             : g_ui_headless_full);
    return host_present_map(&g_present_cfg, &v, (short)LOWORD(lp),
                            (short)HIWORD(lp), gx_out, gy_out);
}

static LPARAM win32_scale_pointer(LPARAM lp)
{
    int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
    ui_pointer_scale(&x, &y);
    return MAKELPARAM(x, y);
}

static void ui_update_mouse(HWND hwnd, LPARAM lp, int set_button, int down)
{
    int gx = 0, gy = 0;
    if (win32_map_mouse(hwnd, lp, &gx, &gy))
        ui_mouse_raw(gx, gy, set_button, down);
}

/* Send a pointer event (client px) to the overlay.  Returns 1 when the guest
 * must not see it. */
static int win32_overlay_mouse(HWND hwnd, HwMouseType type, int x, int y,
                               int button, int wheel)
{
    HostPages *pages = host_ui_pages(&g_host_ui);
    RECT rc;
    if (!pages || !host_pages_visible(pages)) return 0;
    int modal = host_pages_modal_open(pages);
    if (!GetClientRect(hwnd, &rc) || rc.right <= 0 || rc.bottom <= 0)
        return modal;
    host_pages_set_client(pages, rc.right, rc.bottom);
    int taken = host_pages_mouse(pages, type, x, y, button, wheel);
    int own = modal || taken != HOST_UI_EVENT_IGNORED;
    /* Keep drags (scrollbar thumbs) alive outside the window. */
    if (own && type == HW_MOUSE_DOWN) SetCapture(hwnd);
    return own;
}

static unsigned win32_host_ui_mods(void)
{
    return (win32_key_down(VK_SHIFT) ? HOST_UI_MOD_SHIFT : 0) |
           (win32_key_down(VK_CONTROL) ? HOST_UI_MOD_CTRL : 0) |
           (win32_key_down(VK_MENU) ? HOST_UI_MOD_ALT : 0);
}

static HostUiKey win32_host_ui_key(WPARAM wp, unsigned mods)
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
        case VK_TAB:
            return (mods & HOST_UI_MOD_SHIFT) ? HOST_UI_KEY_BACKTAB
                                              : HOST_UI_KEY_TAB;
        case VK_INSERT: return HOST_UI_KEY_INSERT;
        case 'A': case 'C': case 'V': case 'X':
            return ui_shortcut_letter((int)wp, mods);
        case VK_PRIOR: return HOST_UI_KEY_PAGE_UP;
        case VK_NEXT: return HOST_UI_KEY_PAGE_DOWN;
        case VK_SPACE: return HOST_UI_KEY_SPACE;
        case VK_HOME: return HOST_UI_KEY_HOME;
        case VK_END: return HOST_UI_KEY_END;
        case VK_F9: return HOST_UI_KEY_F9;
        default: return HOST_UI_KEY_NONE;
    }
}

/* Show the ordinary OS arrow while the overlay is open; restore the hidden
 * pointer otherwise (client area hides the guest software cursor's OS twin). */
static void ui_cursor_overlay_mode(int overlay_open)
{
    if (!g_ui_hwnd) return;
    POINT pt;
    RECT rc;
    if (!GetCursorPos(&pt) || !GetClientRect(g_ui_hwnd, &rc)) return;
    ScreenToClient(g_ui_hwnd, &pt);
    if (pt.x >= rc.left && pt.x < rc.right &&
        pt.y >= rc.top && pt.y < rc.bottom) {
        if (overlay_open) SetCursor(LoadCursorA(NULL, IDC_ARROW));
        else SetCursor(NULL);
    }
}

/* For title bar and borders, which Windows draws: never the test value. */
static int win32_frame_dpi(void)
{
    return win_dpi_of_monitor(MonitorFromWindow(g_ui_hwnd,
                                                MONITOR_DEFAULTTONEAREST));
}

static WindowDpiAsked g_win_asked;

static int win32_message_monitor(int dpi, WindowMonitor *m)
{
    POINT p = { 0, 0 };
    GetCursorPos(&p);
    return window_place_message_monitor(g_ui_hwnd, dpi, p.x, p.y, m);
}

/* Size of title bar and borders. */
static void win32_frame_size(int dpi, int *w, int *h)
{
    RECT r = { 0, 0, 0, 0 };
    win_dpi_adjust(&r, (DWORD)GetWindowLongPtrA(g_ui_hwnd, GWL_STYLE),
                   (DWORD)GetWindowLongPtrA(g_ui_hwnd, GWL_EXSTYLE), dpi);
    *w = r.right - r.left;
    *h = r.bottom - r.top;
}

/* WM_GETDPISCALEDSIZE: while the window is dragged to a monitor with another
 * scaling, Windows asks for its next size, and picks the place to match. */
static int win32_next_size(int dpi, SIZE *size)
{
    WindowMonitor at;
    WindowDpiAsked a = { 0, 0, 0, 0, 0 };
    g_win_asked = a;
    if (!g_ui_active || g_win_fullscreen || IsZoomed(g_ui_hwnd) ||
        !win32_message_monitor(dpi, &at)) return 0;
    WindowSizing now = ui_sizing();
    WindowSizing next = ui_sizing_at(window_place_message_dpi(dpi), at.work);
    ui_rescaled(&now, &next, &a.client_w, &a.client_h);
    win32_frame_size(dpi, &a.w, &a.h);
    a.dpi = dpi;
    size->cx = a.w += a.client_w;
    size->cy = a.h += a.client_h;
    g_win_asked = a;
    return 1;
}

/* WM_DPICHANGED: another monitor, or a new scaling in the system settings. */
static void win32_apply_dpi(int dpi, const RECT *s)
{
    WindowMonitor at;
    WindowDpiChange c;
    WindowDpiResult r;
    int cw, ch, use = window_place_message_dpi(dpi);
    memset(&c, 0, sizeof c);
    c.dpi = dpi;
    c.suggested.x = s->left;
    c.suggested.y = s->top;
    c.suggested.w = s->right - s->left;
    c.suggested.h = s->bottom - s->top;
    c.fullscreen = g_win_fullscreen;
    c.maximized = IsZoomed(g_ui_hwnd) != 0;
    c.minimized = IsIconic(g_ui_hwnd) != 0;
    if (win32_message_monitor(dpi, &at)) c.monitor = &at;
    ui_adopt_dpi(use, c.monitor, &c.client_w, &c.client_h);
    win32_frame_size(dpi, &c.frame_w, &c.frame_h);
    window_dpi_changed(&c, &g_win_asked, &r);
    if (r.move)
        SetWindowPos(g_ui_hwnd, NULL, r.rect.x, r.rect.y, r.rect.w, r.rect.h,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    if (r.save_w > 0) window_place_dpi_resized(r.save_w, r.save_h);
    if (ui_current_client_size(&cw, &ch)) ui_apply_virtual_for_client(cw, ch, 1);
}

static void win32_dpi_changed(int dpi, const RECT *s)
{
    static int busy, later;     /* resizing can send the message again */
    static RECT later_rect;
    RECT r = *s;
    if (!g_ui_active) return;
    if (busy) {
        later = dpi;
        later_rect = r;
        return;
    }
    busy = 1;
    for (int i = 0; i < 3; i++) {       /* never back and forth without end */
        later = 0;
        win32_apply_dpi(dpi, &r);
        if (!later || window_place_message_dpi(later) == window_place_dpi()) break;
        dpi = later;
        r = later_rect;
    }
    busy = 0;
}

static void win32_apply_client_size(int cw, int ch)
{
    if (!g_ui_hwnd || g_win_fullscreen) return;
    RECT wr = { 0, 0, cw, ch };
    DWORD style = (DWORD)GetWindowLongPtrA(g_ui_hwnd, GWL_STYLE);
    DWORD exstyle = (DWORD)GetWindowLongPtrA(g_ui_hwnd, GWL_EXSTYLE);
    win_dpi_adjust(&wr, style, exstyle, win32_frame_dpi());
    SetWindowPos(g_ui_hwnd, NULL, 0, 0, wr.right - wr.left,
                 wr.bottom - wr.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static void ui_win32_set_fullscreen(int on)
{
    if (!g_ui_hwnd) return;
    on = on ? 1 : 0;
    if (g_win_fullscreen == on) return;
    if (on) {
        g_win_prev_style = GetWindowLongPtrA(g_ui_hwnd, GWL_STYLE);
        g_win_prev_exstyle = GetWindowLongPtrA(g_ui_hwnd, GWL_EXSTYLE);
        GetWindowRect(g_ui_hwnd, &g_win_prev_rect);
        g_win_prev_maximized = IsZoomed(g_ui_hwnd) ? 1 : 0;
        memset(&g_win_prev_placement, 0, sizeof g_win_prev_placement);
        g_win_prev_placement.length = sizeof g_win_prev_placement;
        g_win_prev_placement_valid =
            GetWindowPlacement(g_ui_hwnd, &g_win_prev_placement) ? 1 : 0;
        RECT target;
        int got = 0;
        HMONITOR mon = MonitorFromWindow(g_ui_hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi;
        memset(&mi, 0, sizeof mi);
        mi.cbSize = sizeof mi;
        if (mon && GetMonitorInfoA(mon, &mi)) {
            target = mi.rcMonitor;
            got = 1;
        } else if (SystemParametersInfoA(SPI_GETWORKAREA, 0, &target, 0)) {
            got = 1;
        }
        if (!got) target = g_win_prev_rect;
        LONG_PTR popup_style = (LONG_PTR)(WS_POPUP | WS_VISIBLE);
        LONG_PTR popup_ex = g_win_prev_exstyle &
            ~(LONG_PTR)(WS_EX_CLIENTEDGE | WS_EX_WINDOWEDGE |
                        WS_EX_DLGMODALFRAME);
        SetWindowLongPtrA(g_ui_hwnd, GWL_STYLE, popup_style);
        SetWindowLongPtrA(g_ui_hwnd, GWL_EXSTYLE, popup_ex);
        SetWindowPos(g_ui_hwnd, HWND_TOP, target.left, target.top,
                     target.right - target.left, target.bottom - target.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        g_win_fullscreen = 1;
    } else {
        SetWindowLongPtrA(g_ui_hwnd, GWL_STYLE, g_win_prev_style);
        SetWindowLongPtrA(g_ui_hwnd, GWL_EXSTYLE, g_win_prev_exstyle);
        g_win_fullscreen = 0;   /* before a WM_DPICHANGED from the move back */
        if (g_win_prev_placement_valid) {
            SetWindowPlacement(g_ui_hwnd, &g_win_prev_placement);
        } else if (g_win_prev_rect.right > g_win_prev_rect.left) {
            SetWindowPos(g_ui_hwnd, NULL, g_win_prev_rect.left,
                         g_win_prev_rect.top,
                         g_win_prev_rect.right - g_win_prev_rect.left,
                         g_win_prev_rect.bottom - g_win_prev_rect.top,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
        if (!g_win_prev_maximized) {
            int cw, ch;
            ui_target_client_size(g_ui_native_w, g_ui_native_h, &cw, &ch);
            window_place_normal_size(&cw, &ch);
            win32_apply_client_size(cw, ch);
        }
        SetWindowPos(g_ui_hwnd, NULL, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
                     SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    {
        int ccw = 0, cch = 0;
        if (ui_current_client_size(&ccw, &cch))
            ui_apply_virtual_for_client(ccw, cch, 1);
    }
    if (trace_enabled()) trace_log("[HOST] fullscreen=%d\n", g_win_fullscreen);
}

static void ui_toggle_fullscreen(void)
{
    ui_win32_set_fullscreen(!g_win_fullscreen);
}

/* The physical key of a message, with the modifiers held. */
static HostBinding win32_binding(WPARAM wp, LPARAM lp)
{
    unsigned code = win32_event_scan(wp, lp) & 0x7Fu;
    if (code && (lp & (1L << 24))) code |= HOST_KEY_EXT;
    if (wp == VK_RETURN) code = HOST_KEY_ENTER;
    else if (wp == VK_PAUSE) code = HOST_KEY_PAUSE;
    else if (wp >= VK_F1 && wp <= VK_F24) code = host_key_f((int)(wp - VK_F1) + 1);
    unsigned mods = win32_host_ui_mods();
    if (g_win_alt_pending || (lp & (1L << 29))) mods |= HOST_UI_MOD_ALT;
    return host_bind_key((uint16_t)code, mods);
}

static uint32_t ui_key_char(uint16_t code)
{
    UINT vk = MapVirtualKeyA(code, MAPVK_VSC_TO_VK);
    UINT ch = vk ? MapVirtualKeyW(vk, MAPVK_VK_TO_CHAR) : 0;
    return ch & 0xFFFF;     /* the top bit marks a dead key */
}

static LRESULT CALLBACK ui_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (g_ui_file_dialog_modal) {
        switch (msg) {
            case WM_KEYDOWN: case WM_SYSKEYDOWN:
            case WM_KEYUP: case WM_SYSKEYUP:
            case WM_CHAR: case WM_DEADCHAR: case WM_SYSCHAR:
            case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_LBUTTONUP:
            case WM_RBUTTONDOWN: case WM_RBUTTONUP:
            case WM_MBUTTONDOWN: case WM_MBUTTONUP:
            case WM_XBUTTONDOWN: case WM_XBUTTONUP:
                return 0;
            default:
                break;
        }
    }
    switch (msg) {
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            int repeat = (lp & (1 << 30)) != 0;
            int is_alt = wp == VK_MENU || wp == VK_LMENU || wp == VK_RMENU;
            unsigned hmods = win32_host_ui_mods();
            /* Alt+F4, as DefWindowProc does it.  The game has no use for it,
             * but would take it for F4 and open a menu. */
            if (msg == WM_SYSKEYDOWN && wp == VK_F4 && (lp & (1L << 29))) {
                if (!repeat) ui_wndproc(hwnd, WM_CLOSE, 0, 0);
                return 0;
            }
            int mod = win32_assist_mod(wp, lp);
            if (ui_assist_key(mod, win32_event_id(wp, lp), 1, repeat)) return 0;
            if (mod >= 0 && !repeat) {
                g_win_mod_key[mod].wp = wp;
                g_win_mod_key[mod].lp = lp;
            }
            hmods = win32_host_ui_mods();       /* a release may have been due */
            if (ui_host_key_down(win32_host_ui_key(wp, hmods),
                                 win32_binding(wp, lp), repeat))
                return 0;
            if (is_alt) {
                if (!repeat) {
                    uint8_t scan = win32_event_scan(wp, lp);
                    uint16_t ax = scan ? keymap_apply(&g_host_keymap, scan,
                                                      (uint16_t)(scan << 8)) : 0;
                    g_win_alt_id = win32_event_id(wp, lp);
                    g_win_alt_ax = ax;
                    g_win_alt_pending = ax ? 1 : 0;
                    g_win_alt_forwarded = 0;
                }
                return 0;
            }
            if (repeat) return 0;
            ui_pending_resolve();
            if (g_win_alt_pending && !g_win_alt_forwarded) {
                ui_guest_key_make_id(g_win_alt_id, g_win_alt_ax);
                g_win_alt_forwarded = 1;
                g_win_alt_pending = 0;
            }
            uint8_t scan = win32_event_scan(wp, lp);
            if (!scan) return 0;
            uint32_t id = win32_event_id(wp, lp);
            const struct KeyRemapEntry *r = keymap_find(&g_host_keymap, scan);
            if (r) {
                if (trace_enabled())
                    trace_log("[HOST] keymap host=%02X ax=%04X\n",
                              scan, r->guest_ax);
                ui_guest_key_make_id(id, r->guest_ax);
                return 0;
            }
            uint8_t fixed = 0;
            if (win32_immediate_ascii(wp, &fixed)) {
                ui_guest_key_make_id(id,
                    (uint16_t)(((unsigned)scan << 8) | fixed));
                return 0;
            }
            if (input_assist_mods(&g_assist)) {     /* WM_CHAR finds nothing */
                ui_pending_resolve();
                ui_guest_key_make_id(id, (uint16_t)(((unsigned)scan << 8) |
                                                    win32_sticky_ascii(wp, scan)));
                return 0;
            }
            ui_pending_begin(id, scan, win32_fallback_ascii(wp));
            return 0;
        }
        case WM_KEYUP:
        case WM_SYSKEYUP: {
            if (!g_win_assist_done) {
                if (!ui_assist_key(win32_assist_mod(wp, lp), win32_event_id(wp, lp),
                                   0, 0)) {
                    g_win_assist_done = 1;
                    ui_wndproc(hwnd, msg, wp, lp);
                    g_win_assist_done = 0;
                }
                ui_assist_flush(1);
                return 0;
            }
            if (ui_host_key_up(win32_binding(wp, lp))) return 0;
            int is_alt = wp == VK_MENU || wp == VK_LMENU || wp == VK_RMENU;
            if (is_alt) {
                if (g_win_alt_forwarded)
                    ui_guest_key_break_id(g_win_alt_id);
                g_win_alt_pending = 0;
                g_win_alt_forwarded = 0;
                return 0;
            }
            uint8_t scan = win32_event_scan(wp, lp);
            if (!scan) return 0;
            uint32_t id = win32_event_id(wp, lp);
            if (ui_pending_keyup(id)) return 0;
            ui_guest_key_break_id(id);
            return 0;
        }
        case WM_CHAR: {
            uint32_t cp = (uint32_t)(wp & 0xFFFF);
            if (cp >= 0x80 && cp <= 0xFF) {     /* ANSI window: code page */
                char mb = (char)cp;
                WCHAR wc = 0;
                if (MultiByteToWideChar(CP_ACP, 0, &mb, 1, &wc, 1) == 1) cp = wc;
            }
            if (host_ui_is_open(&g_host_ui)) {
                if (cp >= 0x20) ui_overlay_char(cp);
                return 0;
            }
            if (cp >= 0x20 && ui_overlay_char(cp)) return 0;
            if (g_pending_key.active && !g_pending_key.made)
                ui_pending_text((uint32_t)(wp & 0xFFFF));
            return 0;
        }
        case WM_DEADCHAR:
            if (g_ui_key_taken || host_ui_is_open(&g_host_ui)) return 0;
            ui_pending_dead();
            return 0;
        case WM_SYSCHAR:
            if (g_ui_key_taken || host_ui_is_open(&g_host_ui)) return 0;
            if (g_pending_key.active && !g_pending_key.made)
                ui_pending_text((uint32_t)(wp & 0xFFFF));
            return 0;
        case WM_KILLFOCUS:
            ui_focus_changed(0);
            g_win_alt_pending = 0;
            g_win_alt_forwarded = 0;
            return 0;
        case WM_SETFOCUS:
            ui_focus_changed(1);
            return DefWindowProcA(hwnd, msg, wp, lp);
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) {
                ui_focus_changed(0);
                g_win_alt_pending = 0;
                g_win_alt_forwarded = 0;
            } else {
                ui_focus_changed(1);
            }
            return DefWindowProcA(hwnd, msg, wp, lp);
        case WM_MOUSEMOVE:
            lp = win32_scale_pointer(lp);
            if (win32_overlay_mouse(hwnd, HW_MOUSE_MOVE, (short)LOWORD(lp),
                                    (short)HIWORD(lp), 0, 0))
                return 0;
            ui_update_mouse(hwnd, lp, -1, 0);
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP: {
            int b = (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP) ? 0 : 1;
            int down = msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN;
            lp = win32_scale_pointer(lp);
            int own = win32_overlay_mouse(hwnd, down ? HW_MOUSE_DOWN : HW_MOUSE_UP,
                                          (short)LOWORD(lp), (short)HIWORD(lp), b, 0);
            /* Not while the other button still drags something. */
            if (!down && !(wp & (MK_LBUTTON | MK_RBUTTON)) && GetCapture() == hwnd)
                ReleaseCapture();
            if (own) return 0;
            if (msg == WM_LBUTTONDOWN) ui_update_mouse(hwnd, lp, 0, 1);
            else if (msg == WM_LBUTTONUP) ui_update_mouse(hwnd, lp, 0, 0);
            else if (msg == WM_RBUTTONDOWN) ui_update_mouse(hwnd, lp, 1, 1);
            else ui_update_mouse(hwnd, lp, 1, 0);
            return 0;
        }
        case WM_MBUTTONDOWN:
        case WM_MBUTTONUP:
        case WM_XBUTTONDOWN:
        case WM_XBUTTONUP: {
            int down = msg == WM_MBUTTONDOWN || msg == WM_XBUTTONDOWN;
            int b = msg == WM_MBUTTONDOWN || msg == WM_MBUTTONUP ? HOST_MOUSE_MIDDLE :
                    HIWORD(wp) == XBUTTON1 ? HOST_MOUSE_BACK : HOST_MOUSE_FORWARD;
            if (ui_host_mouse_button(b, down)) return 0;
            return DefWindowProcA(hwnd, msg, wp, lp);
        }
        case WM_CAPTURECHANGED:         /* the button-up may go elsewhere */
            if ((HWND)lp != hwnd)
                host_pages_release_buttons(host_ui_pages(&g_host_ui));
            return 0;
        case WM_MOUSEWHEEL: {
            int gx = 0, gy = 0;
            POINT pt;
            pt.x = (short)LOWORD(lp);
            pt.y = (short)HIWORD(lp);
            ScreenToClient(hwnd, &pt);
            int raw = GET_WHEEL_DELTA_WPARAM(wp);
            static int wheel_accum;
            wheel_accum += raw;
            int notches = wheel_accum / WHEEL_DELTA;
            wheel_accum -= notches * WHEEL_DELTA;
            if (win32_overlay_mouse(hwnd, HW_MOUSE_WHEEL, pt.x, pt.y, 0,
                                    notches))
                return 0;
            LPARAM clp = win32_scale_pointer(MAKELPARAM(pt.x, pt.y));
            if (!win32_map_mouse(hwnd, clp, &gx, &gy)) return 0;
            for (; notches > 0; notches--) ui_queue_wheel(gx, gy, 1);
            for (; notches < 0; notches++) ui_queue_wheel(gx, gy, -1);
            return 0;
        }
        case WM_SETCURSOR:
            /* Hide the OS pointer over the game client area; the guest draws
             * its own software cursor.  While the settings overlay is open
             * show the OS arrow for mouse navigation.  Keep normal frame and
             * resize cursors. */
            if (LOWORD(lp) == HTCLIENT) {
                if (host_ui_is_open(&g_host_ui))
                    SetCursor(LoadCursorA(NULL, IDC_ARROW));
                else
                    SetCursor(NULL);
                return TRUE;
            }
            break;
        case WM_ERASEBKGND:  return 1;
        case WM_DISPLAYCHANGE:      /* another resolution or set of monitors */
            if (g_ui_active) ui_area_update(hwnd);
            break;
        case WM_GETDPISCALEDSIZE:
            if (win32_next_size((int)wp, (SIZE *)lp)) return TRUE;
            break;
        case WM_DPICHANGED:
            win32_dpi_changed(HIWORD(wp), (const RECT *)lp);
            return 0;
        case WM_SIZE:
            ui_set_minimized(wp == SIZE_MINIMIZED);
            if (g_ui_active && wp != SIZE_MINIMIZED) {
                int cw = LOWORD(lp), ch = HIWORD(lp);
                if (cw > 0 && ch > 0)
                    ui_apply_virtual_for_client(cw, ch, 1);
            }
            return 0;
        case WM_CLOSE:
            g_leave_request = SAVE_UI_CLOSE;        /* at the next poll */
            return 0;
        case WM_DROPFILES: {
            static char dropped[HOST_PATH_MAX];
            if (win_drop_take((HDROP)wp, dropped, sizeof dropped)) ui_dropped(dropped);
            return 0;
        }
        case WM_DESTROY:
            win32_free_overlay();
            win32_free_pointer_aid();
            win32_free_backbuffer();
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcA(hwnd, msg, wp, lp);
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

/* Focus changes arrive as two messages, as from Windows. */
static void ui_script_window(enum UiWindowEvent event)
{
    if (event == UI_WIN_FOCUS) {
        ui_wndproc(g_ui_hwnd, WM_ACTIVATE, WA_ACTIVE, 0);
        ui_wndproc(g_ui_hwnd, WM_SETFOCUS, 0, 0);
    } else if (event == UI_WIN_BLUR) {
        ui_wndproc(g_ui_hwnd, WM_ACTIVATE, WA_INACTIVE, 0);
        ui_wndproc(g_ui_hwnd, WM_KILLFOCUS, 0, 0);
    } else {
        ui_wndproc(g_ui_hwnd, WM_SIZE,
                   event == UI_WIN_MINIMIZE ? SIZE_MINIMIZED : SIZE_RESTORED, 0);
    }
}

/* SIMEARTH_UI_SCRIPT drop: the message Explorer would send. */
static void ui_script_drop(const char *path)
{
    WCHAR wide[HOST_PATH_MAX];
    DROPFILES *d;
    if (!host_text_wide(path, wide, HOST_PATH_MAX)) return;
    size_t n = (wcslen(wide) + 1) * sizeof *wide;
    HGLOBAL mem = GlobalAlloc(GHND, sizeof *d + n + sizeof *wide);
    if (!mem || (d = (DROPFILES *)GlobalLock(mem)) == NULL) return;
    d->pFiles = sizeof *d;
    d->fWide = TRUE;
    memcpy(d + 1, wide, n);
    GlobalUnlock(mem);
    ui_wndproc(g_ui_hwnd, WM_DROPFILES, (WPARAM)mem, 0);
}

/* SIMEARTH_UI_SCRIPT motion: the pointer has moved to here. */
static void ui_script_native_motion(int x, int y)
{
    ui_wndproc(g_ui_hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(x, y));
}

/* SIMEARTH_UI_SCRIPT click and button, as ui_wndproc sees them. */
static void ui_script_native_button(int x, int y, int button, int down)
{
    if (button < 0) ui_wndproc(g_ui_hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(x, y));
    else if (button == HOST_MOUSE_MIDDLE)
        ui_wndproc(g_ui_hwnd, down ? WM_MBUTTONDOWN : WM_MBUTTONUP, 0, MAKELPARAM(x, y));
    else if (button > HOST_MOUSE_MIDDLE)
        ui_wndproc(g_ui_hwnd, down ? WM_XBUTTONDOWN : WM_XBUTTONUP,
                   MAKEWPARAM(0, button == HOST_MOUSE_BACK ? XBUTTON1 : XBUTTON2),
                   MAKELPARAM(x, y));
    else if (button) ui_wndproc(g_ui_hwnd, down ? WM_RBUTTONDOWN : WM_RBUTTONUP,
                           down ? MK_RBUTTON : 0, MAKELPARAM(x, y));
    else ui_wndproc(g_ui_hwnd, down ? WM_LBUTTONDOWN : WM_LBUTTONUP,
                    down ? MK_LBUTTON : 0, MAKELPARAM(x, y));
}

static void ui_native_mod_up(int mod)
{
    int done = g_win_assist_done;
    if (!g_win_mod_key[mod].wp) return;
    g_win_assist_done = 1;
    ui_wndproc(g_ui_hwnd, WM_KEYUP, g_win_mod_key[mod].wp,
               g_win_mod_key[mod].lp | (LPARAM)(LONG)0xC0000000);
    g_win_assist_done = done;
}

/* SIMEARTH_UI_SCRIPT press/down/up: hand ui_wndproc the messages Windows would
 * send. */
static void ui_script_native_key(const char *name, int down)
{
    static const struct { const char *name; UINT vk; int ext; } keys[] = {
        { "CTRL", VK_CONTROL, 0 }, { "SHIFT", VK_SHIFT, 0 },
        { "ALT", VK_MENU, 0 }, { "ENTER", VK_RETURN, 0 },
        { "ESC", VK_ESCAPE, 0 }, { "BACKSPACE", VK_BACK, 0 },
        { "TAB", VK_TAB, 0 }, { "SPACE", VK_SPACE, 0 },
        { "LEFT", VK_LEFT, 1 }, { "RIGHT", VK_RIGHT, 1 }, { "UP", VK_UP, 1 },
        { "DOWN", VK_DOWN, 1 }, { "HOME", VK_HOME, 1 }, { "END", VK_END, 1 },
        { "INSERT", VK_INSERT, 1 }, { "DELETE", VK_DELETE, 1 },
        { "PAUSE", VK_PAUSE, 0 },
    };
    BYTE *state = g_win_script_state;
    UINT vk = name[1] ? 0 : (UINT)(unsigned char)name[0];
    int ext = 0;
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
        if (!strcmp(name, keys[i].name)) { vk = keys[i].vk; ext = keys[i].ext; }
    int fn = name[0] == 'F' ? atoi(name + 1) : 0;
    if (fn >= 1 && fn <= 24) vk = VK_F1 + (UINT)(fn - 1);
    if (!vk) return;
    int was = (state[vk] & 0x80) != 0;
    state[vk] = down ? 0x80 : 0;
    g_win_script_keys = 1;
    if (trace_enabled())
        trace_log("[UI] native %s %s\n", down ? "down" : "up", name);
    UINT scan = MapVirtualKeyA(vk, MAPVK_VK_TO_VSC);
    int sys = ((state[VK_MENU] || vk == VK_MENU) && !state[VK_CONTROL]) ||
              vk == VK_F10;
    DWORD lp = 1u | (scan << 16) | (ext ? 1u << 24 : 0) |
               (state[VK_MENU] ? 1u << 29 : 0) |
               (was ? 1u << 30 : 0) | (down ? 0 : 1u << 31);
    ui_wndproc(g_ui_hwnd, down ? (sys ? WM_SYSKEYDOWN : WM_KEYDOWN)
                               : (sys ? WM_SYSKEYUP : WM_KEYUP),
               vk, (LPARAM)(LONG)lp);
    WORD ch[2] = { 0, 0 };
    if (down && ToAscii(vk, scan, state, ch, 0) == 1)
        ui_wndproc(g_ui_hwnd, sys ? WM_SYSCHAR : WM_CHAR, ch[0] & 0xFF,
                   (LPARAM)(LONG)lp);
    ui_pending_resolve();
}

static void win32_free_backbuffer(void)
{
    if (g_win_memdc) {
        if (g_win_memold)
            SelectObject(g_win_memdc, g_win_memold);
        if (g_win_membmp)
            DeleteObject(g_win_membmp);
        DeleteDC(g_win_memdc);
    }
    g_win_memdc = NULL;
    g_win_membmp = NULL;
    g_win_memold = NULL;
    g_win_buf_w = 0;
    g_win_buf_h = 0;
}

static int win32_ensure_backbuffer(HDC dc, int cw, int chh)
{
    if (!g_win_memdc) {
        g_win_memdc = CreateCompatibleDC(dc);
        if (!g_win_memdc) return 0;
    }
    if (g_win_membmp && g_win_buf_w == cw && g_win_buf_h == chh)
        return 1;
    if (g_win_membmp) {
        if (g_win_memold)
            SelectObject(g_win_memdc, g_win_memold);
        DeleteObject(g_win_membmp);
        g_win_membmp = NULL;
        g_win_memold = NULL;
    }
    g_win_membmp = CreateCompatibleBitmap(dc, cw, chh);
    if (!g_win_membmp) {
        g_win_buf_w = g_win_buf_h = 0;
        return 0;
    }
    g_win_memold = (HBITMAP)SelectObject(g_win_memdc, g_win_membmp);
    g_win_buf_w = cw;
    g_win_buf_h = chh;
    return 1;
}

static int ui_pointer_get(int *x, int *y, int *w, int *h)
{
    POINT p;
    RECT rc;
    if (!g_ui_hwnd) {
        *x = g_pointer_sim_x;
        *y = g_pointer_sim_y;
        *w = g_ui_headless_w;
        *h = g_ui_headless_h;
        return 1;
    }
    if (!GetCursorPos(&p) || !ScreenToClient(g_ui_hwnd, &p) ||
        !GetClientRect(g_ui_hwnd, &rc)) return 0;
    *x = p.x;
    *y = p.y;
    *w = rc.right;
    *h = rc.bottom;
    return 1;
}

static void ui_pointer_set(int x, int y)
{
    POINT p = { x, y };
    if (!g_ui_hwnd) { g_pointer_sim_x = x; g_pointer_sim_y = y; }
    else if (ClientToScreen(g_ui_hwnd, &p)) SetCursorPos(p.x, p.y);
}

static HDC g_win_aid_dc;
static HBITMAP g_win_aid_bmp, g_win_aid_old;
static unsigned long g_win_aid_frame;       /* PointerAid.frame copied */

static void win32_free_pointer_aid(void)
{
    if (g_win_aid_bmp) {
        SelectObject(g_win_aid_dc, g_win_aid_old);
        DeleteObject(g_win_aid_bmp);
    }
    if (g_win_aid_dc) DeleteDC(g_win_aid_dc);
    g_win_aid_dc = NULL;
    g_win_aid_bmp = NULL;
}

static void win32_draw_pointer_aid(HDC dst, const HostPresentView *v)
{
    const PointerAid *a = ui_pointer_aid(v);
    if (g_win_aid_bmp && (a ? g_win_aid_frame != a->frame : !g_pointer_aid.img.px))
        win32_free_pointer_aid();
    if (!a) return;
    if (!g_win_aid_bmp) {
        BITMAPINFO bi;
        void *bits = NULL;
        memset(&bi, 0, sizeof bi);
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = a->img.w;
        bi.bmiHeader.biHeight = -a->img.h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        g_win_aid_dc = CreateCompatibleDC(dst);
        if (g_win_aid_dc)
            g_win_aid_bmp = CreateDIBSection(dst, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
        if (!g_win_aid_bmp) {
            win32_free_pointer_aid();
            return;
        }
        g_win_aid_old = (HBITMAP)SelectObject(g_win_aid_dc, g_win_aid_bmp);
        hw_surface_premultiply(&a->img, (uint32_t *)bits);
        g_win_aid_frame = a->frame;
    }
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    GdiAlphaBlend(dst, a->x, a->y, a->img.w, a->img.h, g_win_aid_dc, 0, 0,
                  a->img.w, a->img.h, bf);
}

static HDC g_win_ovl_dc;
static HBITMAP g_win_ovl_bmp, g_win_ovl_old;
static uint32_t *g_win_ovl_bits;
static int g_win_ovl_w, g_win_ovl_h;
static unsigned long g_win_ovl_frame;       /* HostPages.frame copied */

static void win32_free_overlay(void)
{
    if (g_win_ovl_bmp) {
        SelectObject(g_win_ovl_dc, g_win_ovl_old);
        DeleteObject(g_win_ovl_bmp);
    }
    if (g_win_ovl_dc) DeleteDC(g_win_ovl_dc);
    g_win_ovl_dc = NULL;
    g_win_ovl_bmp = NULL;
    g_win_ovl_bits = NULL;
    g_win_ovl_w = g_win_ovl_h = 0;
}

/* Blend the open overlay pages over the scaled game image in dst. */
static void win32_draw_overlay(HDC dst, int cw, int chh)
{
    if (!ui_overlay_update(cw, chh)) {
        win32_free_overlay();
        return;
    }
    unsigned long frame = host_ui_pages(&g_host_ui)->frame;
    if (!g_win_ovl_bmp || g_win_ovl_w != cw || g_win_ovl_h != chh) {
        BITMAPINFO bi;
        void *bits = NULL;
        win32_free_overlay();
        memset(&bi, 0, sizeof bi);
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = cw;
        bi.bmiHeader.biHeight = -chh;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        g_win_ovl_dc = CreateCompatibleDC(dst);
        if (g_win_ovl_dc)
            g_win_ovl_bmp = CreateDIBSection(dst, &bi, DIB_RGB_COLORS, &bits,
                                             NULL, 0);
        if (!g_win_ovl_bmp) {
            if (trace_enabled())
                trace_log("[UI] overlay bitmap %dx%d failed\n", cw, chh);
            win32_free_overlay();
            return;
        }
        g_win_ovl_old = (HBITMAP)SelectObject(g_win_ovl_dc, g_win_ovl_bmp);
        g_win_ovl_bits = (uint32_t *)bits;
        g_win_ovl_w = cw;
        g_win_ovl_h = chh;
        g_win_ovl_frame = frame - 1;
    }
    if (g_win_ovl_frame != frame) {
        GdiFlush();
        hw_surface_premultiply(&g_ovl_surface, g_win_ovl_bits);
        g_win_ovl_frame = frame;
    }
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    GdiAlphaBlend(dst, 0, 0, cw, chh, g_win_ovl_dc, 0, 0, cw, chh, bf);
}

/* Put g_ui_rgb into the backbuffer where the display settings say, then blend
 * the overlay on top. */
static void win32_compose(int cw, int chh, int fullscreen)
{
    HDC mdc = g_win_memdc;
    HostPresentView v = ui_present_view(cw, chh, fullscreen);
    HostPresentRect r;
    HostPresentImage img;
    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof bmi);
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biCompression = BI_RGB;
    (void)host_present_rect(&g_present_cfg, &v, &r);
    if (r.x > 0 || r.y > 0 || r.w < cw || r.h < chh) {
        RECT full = { 0, 0, cw, chh };
        FillRect(mdc, &full, (HBRUSH)GetStockObject(BLACK_BRUSH));
    }
    SetStretchBltMode(mdc, COLORONCOLOR);
    host_present_colors(&g_present, &g_present_cfg, g_ui_rgb, g_ui_w, g_ui_h);
    if (host_present_filter(&g_present, &g_present_cfg, &v, g_ui_rgb, &img)) {
        bmi.bmiHeader.biWidth = r.w;
        bmi.bmiHeader.biHeight = -r.h;
        bmi.bmiHeader.biBitCount = 32;
        StretchDIBits(mdc, r.x, r.y, r.w, r.h, 0, 0, r.w, r.h, img.px, &bmi,
                      DIB_RGB_COLORS, SRCCOPY);
    } else {
        size_t n = (size_t)g_ui_w * (size_t)g_ui_h;
        for (size_t i = 0; i < n; i++) {
            g_ui_bgr[i * 3 + 0] = g_ui_rgb[i * 3 + 2];
            g_ui_bgr[i * 3 + 1] = g_ui_rgb[i * 3 + 1];
            g_ui_bgr[i * 3 + 2] = g_ui_rgb[i * 3 + 0];
        }
        bmi.bmiHeader.biWidth = g_ui_w;
        bmi.bmiHeader.biHeight = -g_ui_h;
        bmi.bmiHeader.biBitCount = 24;
        StretchDIBits(mdc, r.x, r.y, r.w, r.h, 0, 0, g_ui_w, g_ui_h, g_ui_bgr,
                      &bmi, DIB_RGB_COLORS, SRCCOPY);
    }
    win32_draw_pointer_aid(mdc, &v);
    win32_draw_overlay(mdc, cw, chh);
}

static void ui_present(CPU *cpu)
{
    if (!g_ui_active || !g_ui_hwnd || !cpu || !cpu->mem) return;
    int nw = 640, nh = 350;
    video_get_native_size(&nw, &nh);
    if (nw != g_ui_native_w || nh != g_ui_native_h) {
        g_ui_native_w = nw;
        g_ui_native_h = nh;
        int cw, ch;
        ui_target_client_size(nw, nh, &cw, &ch);
        window_place_mode_size(nw, nh, &cw, &ch);
        if (g_win_fullscreen) {
            window_place_set_size(cw, ch, 0);
            ui_fullscreen_mode_changed();
        } else {
            win32_apply_client_size(cw, ch);
            ui_apply_virtual_for_client(cw, ch, 1);
        }
    }
    video_get_size(&g_ui_w, &g_ui_h);
    if (g_ui_w <= 0 || g_ui_h <= 0 ||
        g_ui_w > UI_VIRTUAL_MAX_W || g_ui_h > UI_VIRTUAL_MAX_H) return;
    video_render_rgb(cpu, g_ui_rgb);
    RECT rc;
    GetClientRect(g_ui_hwnd, &rc);
    int cw = rc.right - rc.left, chh = rc.bottom - rc.top;
    if (cw <= 0 || chh <= 0) return;
    HDC dc = GetDC(g_ui_hwnd);
    if (!dc) return;
    if (!win32_ensure_backbuffer(dc, cw, chh)) {
        ReleaseDC(g_ui_hwnd, dc);
        return;
    }
    win32_compose(cw, chh, g_win_fullscreen);
    BitBlt(dc, 0, 0, cw, chh, g_win_memdc, 0, 0, SRCCOPY);
    ReleaseDC(g_ui_hwnd, dc);
    enhancements_dispatch_video_present(cpu, g_ui_w, g_ui_h);
}

static void ui_set_window_title(const char *utf8)
{
    WCHAR wide[WINDOW_TITLE_MAX];
    if (!g_ui_hwnd ||
        !MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wide, WINDOW_TITLE_MAX))
        return;
    /* The window class is ANSI, so SetWindowTextW() would convert the text to
     * the system code page on the way in.  Storing it directly keeps accented
     * planet names intact on every locale. */
    DefWindowProcW(g_ui_hwnd, WM_SETTEXT, 0, (LPARAM)wide);
}

/* SIMEARTH_UI_SCRIPT snapshot through the real GDI compositor.  It needs only
 * memory DCs, so it also works without a window. */
static void ui_client_snapshot(const char *name)
{
    int cw = g_ui_headless_w, chh = g_ui_headless_h;
    int full = g_ui_headless_full;
    if (!g_cpu || !g_cpu->mem) return;
    if (g_ui_hwnd) {
        if (!ui_current_client_size(&cw, &chh)) return;
        full = g_win_fullscreen;
    }
    video_get_size(&g_ui_w, &g_ui_h);
    if (g_ui_w <= 0 || g_ui_h <= 0 ||
        g_ui_w > UI_VIRTUAL_MAX_W || g_ui_h > UI_VIRTUAL_MAX_H) return;
    video_render_rgb(g_cpu, g_ui_rgb);
    HDC dc = GetDC(NULL);
    uint32_t *px = (uint32_t *)malloc((size_t)cw * (size_t)chh * 4);
    if (dc && px && win32_ensure_backbuffer(dc, cw, chh)) {
        BITMAPINFO bi;
        memset(&bi, 0, sizeof bi);
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = cw;
        bi.bmiHeader.biHeight = -chh;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        win32_compose(cw, chh, full);
        /* GetDIBits wants the bitmap deselected. */
        SelectObject(g_win_memdc, g_win_memold);
        if (GetDIBits(dc, g_win_membmp, 0, (UINT)chh, px, &bi, DIB_RGB_COLORS))
            ui_write_ppm(name, px, cw, chh);
        SelectObject(g_win_memdc, g_win_membmp);
    }
    free(px);
    if (dc) ReleaseDC(NULL, dc);
}

void platform_ui_init(void)
{
    if (getenv("SIMEARTH_HEADLESS")) return;
    /* Before creating the window, so that client sizes are px on every monitor and
     * Windows never stretches the picture. */
    win_dpi_aware();
    ui_opening_dpi();
    WNDCLASSA wc;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = ui_wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "LovelockWindow";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    RegisterClassA(&wc);
    int cw, ch;
    ui_target_client_size(g_ui_native_w, g_ui_native_h, &cw, &ch);
    const WindowRestorePlan *plan = window_place_plan(cw, ch);
    if (plan->placed) { cw = plan->client.w; ch = plan->client.h; }
    RECT r = { 0, 0, cw, ch };
    win_dpi_adjust(&r, WS_OVERLAPPEDWINDOW, 0, window_place_dpi());
    g_ui_hwnd = CreateWindowA("LovelockWindow", "Lovelock", WS_OVERLAPPEDWINDOW,
                              plan->placed ? plan->client.x + r.left : CW_USEDEFAULT,
                              plan->placed ? plan->client.y + r.top : CW_USEDEFAULT,
                              r.right - r.left, r.bottom - r.top,
                              NULL, NULL, wc.hInstance, NULL);
    if (g_ui_hwnd) {
        /* Windows may have put a new window on another monitor than expected. */
        int dpi = window_place_find_dpi(g_ui_hwnd, 0);
        if (dpi != window_place_dpi()) {
            WindowMonitor at;
            int known = window_place_monitor(g_ui_hwnd, &at);
            ui_adopt_dpi(dpi, known ? &at : NULL, &cw, &ch);
            window_place_dpi_resized(cw, ch);
        }
        if (dpi != HOST_DPI_100 || win32_frame_dpi() != dpi)
            win32_apply_client_size(cw, ch);
        if (!plan->placed && GetWindowRect(g_ui_hwnd, &r)) {
            int x = r.left, y = r.top;
            if (ui_first_place(g_ui_hwnd, 0, r.right - r.left, r.bottom - r.top, &x, &y))
                SetWindowPos(g_ui_hwnd, NULL, x, y, 0, 0,
                             SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        g_ui_active = 1;
        int icon = win_set_icon(g_ui_hwnd);
        if (trace_enabled())
            trace_log("[HOST] window icon=%s\n", icon ? "win32" : "missing");
        DragAcceptFiles(g_ui_hwnd, TRUE);
        ShowWindow(g_ui_hwnd, SW_SHOW);
        UpdateWindow(g_ui_hwnd);
        window_place_sample(g_ui_hwnd, 0, g_ui_native_w, g_ui_native_h);
        if (plan->maximized) ShowWindow(g_ui_hwnd, SW_SHOWMAXIMIZED);
        if (plan->fullscreen) ui_win32_set_fullscreen(1);
        int ccw = 0, cch = 0;
        if (!ui_current_client_size(&ccw, &cch)) { ccw = cw; cch = ch; }
        ui_apply_virtual_for_client(ccw, cch, 0);
        /* No message arrives when the window opens behind another one. */
        ui_focus_changed(GetForegroundWindow() == g_ui_hwnd);
    } else {
        host_error_print_native(HOST_ERR_DISPLAY, g_error_prefs,
                         "error: cannot open the Lovelock window: Windows error %lu\n",
                         (unsigned long)GetLastError());
    }
}

static void ui_show_window(void)
{
    if (!g_ui_hwnd) return;
    if (IsIconic(g_ui_hwnd)) ShowWindow(g_ui_hwnd, SW_RESTORE);
    SetForegroundWindow(g_ui_hwnd);
}

static void ui_end_window(void)
{
    if (g_ui_hwnd)
        window_place_sample(g_ui_hwnd, g_win_fullscreen, g_ui_native_w,
                            g_ui_native_h);
    g_ui_active = 0;
    if (g_ui_hwnd) { DestroyWindow(g_ui_hwnd); g_ui_hwnd = NULL; }
}

/* SIMEARTH_UI_SCRIPT close/quit.  Windows ends a program without asking it, so
 * only close has a message. */
static void ui_script_close(int by_system)
{
    if (by_system) sim_terminate(0);
    if (g_ui_hwnd) PostMessageA(g_ui_hwnd, WM_CLOSE, 0, 0);
    else g_leave_request = SAVE_UI_CLOSE;
}

void platform_ui_poll(CPU *cpu)
{
    if (g_wheel_script_i < g_wheel_script_n) wheel_script_poll();
    if (g_virtual_ev_n > 0) ui_virtual_script_poll(cpu);
    error_page_poll();
    ui_mapview_watch();
    ui_events_poll();
    ui_pads_poll();
    ui_assist_poll();
    if (host_ui_script_poll() || g_restart_pending) {
        sim_terminate(0);
        return;
    }
    ui_speed_poll(cpu);
    if (ui_leave_poll()) {
        ui_end_window();
        sim_terminate(0);
        return;
    }
    ui_audio_poll();
    if (!g_ui_active) {
        ui_title_poll_headless(cpu);
        return;
    }
    if (!ui_pump_due()) return;
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    ui_pending_resolve();
    if (ui_check_host_restart() || g_restart_pending) {
        sim_terminate(0);
        return;
    }
    if (g_ui_screenshot_req) {
        enum UiShotAction action = g_ui_screenshot_req;
        g_ui_screenshot_req = UI_SHOT_NONE;
        ui_screenshot_action(action);
    }
    if (ui_present_due()) {
        unsigned long long start = host_us();
        ui_present(cpu);
        window_place_sample(g_ui_hwnd, g_win_fullscreen, g_ui_native_w,
                            g_ui_native_h);
        g_ui_rest_until_us =
            host_present_rest_until(&g_present_cfg, start, host_us());
        ui_inspector_poll(cpu);
        ui_title_poll(cpu);
    }
}
#else
void platform_ui_init(void) {}
static void ui_show_window(void) {}
static void ui_script_close(int by_system)
{
    if (by_system) sim_terminate(0);
    g_leave_request = SAVE_UI_CLOSE;
}
static void ui_script_drop(const char *path) { ui_dropped(path); }
static void ui_set_window_title(const char *utf8) { (void)utf8; }
static void ui_cursor_overlay_mode(int overlay_open) { (void)overlay_open; }
static void ui_toggle_fullscreen(void) {}
static uint32_t ui_key_char(uint16_t code) { (void)code; return 0; }
static void ui_client_snapshot(const char *name) { ui_soft_snapshot(name); }
static void ui_script_native_key(const char *name, int down)
{
    (void)name; (void)down;     /* no window backend in this build */
}
static void ui_script_window(enum UiWindowEvent event)
{
    if (event <= UI_WIN_BLUR) ui_focus_changed(event == UI_WIN_FOCUS);
    else ui_set_minimized(event == UI_WIN_MINIMIZE);
}
static void ui_script_native_button(int x, int y, int button, int down)
{
    (void)x; (void)y; (void)button; (void)down;
}
static void ui_script_native_motion(int x, int y) { ui_pointer_scale(&x, &y); }
static int ui_pointer_get(int *x, int *y, int *w, int *h)
{
    *x = g_pointer_sim_x;
    *y = g_pointer_sim_y;
    *w = g_ui_headless_w;
    *h = g_ui_headless_h;
    return 1;
}
static void ui_pointer_set(int x, int y) { g_pointer_sim_x = x; g_pointer_sim_y = y; }
void platform_ui_poll(CPU *cpu)
{
    if (g_wheel_script_i < g_wheel_script_n) wheel_script_poll();
    if (g_virtual_ev_n > 0) ui_virtual_script_poll(cpu);
    error_page_poll();
    ui_mapview_watch();
    ui_events_poll();
    ui_pads_poll();
    ui_assist_poll();
    if (host_ui_script_poll() || g_restart_pending) {
        sim_terminate(0);
        return;
    }
    ui_speed_poll(cpu);
    if (ui_leave_poll()) {
        sim_terminate(0);
        return;
    }
    ui_audio_poll();
    ui_title_poll_headless(cpu);
}
#endif

/* ---- host modal file dialog input safety / native window handle -------- */

void platform_file_dialog_begin(void)
{
#ifdef SIMEARTH_HAS_REAL_INPUT
    ui_release_all_input();
    ui_pending_cancel();
    ui_shortcut_state_reset();
#if defined(_WIN32) && !defined(SIMEARTH_USE_SDL2)
    g_ui_file_dialog_modal = 1;
#endif
#endif
}

void platform_file_dialog_leave(void)
{
    host_pads_release_all();
#ifdef SIMEARTH_HAS_REAL_INPUT
    ui_release_all_input();
    ui_pending_cancel();
    ui_shortcut_state_reset();
#ifdef SIMEARTH_USE_SDL2
    /* Drop key/text/mouse events produced while the external dialog had
     * focus; window/quit events remain queued for normal handling. */
    SDL_FlushEvents(SDL_KEYDOWN, SDL_MOUSEWHEEL);
    SDL_FlushEvent(SDL_CONTROLLERBUTTONDOWN);
#elif defined(_WIN32)
    g_ui_file_dialog_modal = 0;
    if (g_ui_hwnd && g_ui_active) {
        SetForegroundWindow(g_ui_hwnd);
        SetFocus(g_ui_hwnd);
    }
#endif
#endif
}

void *platform_main_window_handle(void)
{
#ifdef SIMEARTH_USE_SDL2
#ifdef _WIN32
    if (g_sdl_win) {
        SDL_SysWMinfo info;
        SDL_VERSION(&info.version);
        if (SDL_GetWindowWMInfo(g_sdl_win, &info) &&
            info.subsystem == SDL_SYSWM_WINDOWS)
            return (void *)info.info.win.window;
    }
#endif
    return NULL;
#elif defined(_WIN32)
    return (void *)g_ui_hwnd;
#else
    return NULL;
#endif
}

/* The game folder when nothing names one, or NULL: then setup asks for it. */
static const char *host_builtin_game_dir(void)
{
#ifdef __WIIU__
    /* WUHB content is mounted at /vol/content.  If this is a loose RPX launched
     * from the SD card, fall back to the same app folder where writes (saves)
     * are stored. */
    static const char sd[] = "/vol/external01/wiiu/apps/lovelock";
    char probe[1200];
    if (host_find_file_ci("/vol/content", "SIMEARTH.EXE",
                          probe, sizeof probe) != 0 &&
        host_find_file_ci(sd, "SIMEARTH.EXE", probe, sizeof probe) == 0)
        return sd;
    return "/vol/content";
#elif defined(_WIN32)
    return NULL;
#else
    return ".";
#endif
}

/* ---- setting callbacks named in host/host_settings.c -------------------- */

static int host_ui_resolve_rel(const char *text, char *out, size_t outsz)
{
    if (!text || !*text) return -1;
#ifdef _WIN32
    int absolute = (isalpha((unsigned char)text[0]) && text[1] == ':') ||
                   text[0] == '\\' || text[0] == '/';
#else
    int absolute = text[0] == '/';
#endif
    if (absolute) {
        if (snprintf(out, outsz, "%s", text) >= (int)outsz) return -1;
        return 0;
    }
    if (g_restart_cwd[0]) {
        if (snprintf(out, outsz, "%s/%s", g_restart_cwd, text) >= (int)outsz)
            return -1;
    } else {
        if (snprintf(out, outsz, "%s", text) >= (int)outsz) return -1;
    }
    return 0;
}

/* A translation in the system code page, for messages with paths in it.  Valid
 * until the next call. */
static const char *native_text(const char *text)
{
    static char out[600];
    return host_path_to_native(text, out, sizeof out) ? out : text;
}

static int host_resolve_checked(const char *text, const char *what,
                                char resolved[1200], char *err, size_t errsz)
{
    if (strlen(text) >= 1024) {
        snprintf(err, errsz, host_text("settings.error.path_long", "%s path too long"), what);
        return -1;
    }
    if (host_ui_resolve_rel(text, resolved, 1200) != 0) {
        snprintf(err, errsz, host_text("settings.error.path", "invalid %s path"), what);
        return -1;
    }
    return 0;
}

/* 1 if dir, which need not exist yet, is in the game folder, 0 if not, -1 if its
 * drive is not there, or -2 if that cannot be told.  System code page. */
static int host_dir_where(const char *dir, const char *game_dir)
{
    char dir8[HOST_PATH_MAX], game[HOST_PATH_MAX], near_dir[HOST_PATH_MAX];
    if (!host_is_dir(game_dir)) return 0;
    if (!host_path_from_native(dir, dir8, sizeof dir8) ||
        !host_path_from_native(game_dir, game, sizeof game) ||
        host_error_folder(dir8, near_dir, sizeof near_dir) != 0 ||
        (!strcmp(near_dir, ".") && strcmp(dir, "."))) return -1;
    int in = export_dir_is_inside(near_dir, game);
    return in < 0 ? -2 : in;
}

/* The same for places to write to: 1 also if it cannot be told. */
static int host_dir_in_game(const char *dir, const char *game_dir)
{
    int in = host_dir_where(dir, game_dir);
    return in == -2 ? 1 : in;
}

/* The folder the next start would use: what F9 shows, else otherwise. */
static void host_next_dir(HostUiSettingId id, const char *otherwise, char out[1200])
{
    if (!g_host_ui.s[id].text[0] ||
        host_ui_resolve_rel(g_host_ui.s[id].text, out, 1200) != 0)
        snprintf(out, 1200, "%s", otherwise);
}

int host_validate_game_dir(const char *text, char *err, size_t errsz)
{
    char resolved[1200], found[1200], saves[1200];
    if (!text) {
        /* Without this check a reset could leave a game that cannot start. */
        if (host_find_file_ci(host_builtin_game_dir(), "SIMEARTH.EXE", found,
                              sizeof found) == 0)
            return 0;
        snprintf(err, errsz, "%s", host_text("settings.error.needed", "the game cannot start without it"));
        return -1;
    }
    if (!*text) return 0;       /* clears the prefs key */
    if (host_resolve_checked(text, host_text("settings.path.game", "game directory"), resolved, err, errsz) != 0)
        return -1;
    if (host_find_file_ci(resolved, "SIMEARTH.EXE", found, sizeof found) != 0) {
        snprintf(err, errsz, "%s", host_text("settings.error.no_exe", "no SIMEARTH.EXE in that directory"));
        return -1;
    }
    host_next_dir(HOST_UI_SET_SAVE_DIR, "", saves);
    if (g_host_ui.s[HOST_UI_SET_SAVE_DIR].source != HOST_UI_SRC_DEFAULT && saves[0] &&
        host_dir_in_game(saves, resolved) > 0) {
        snprintf(err, errsz, "%s", host_text("settings.error.saves_inside", "your save folder is in there; change Save folder first"));
        return -1;
    }
    return 0;
}

int host_validate_save_dir(const char *text, char *err, size_t errsz)
{
    char resolved[1200], game[1200];
    if (!text) {        /* a reset; the planets would seem to be gone */
        snprintf(err, errsz, "%s", host_text("settings.error.planets", "it has your planets"));
        return -1;
    }
    host_next_dir(HOST_UI_SET_GAME_DIR, sim_runtime_game_dir(), game);
    if (!*text) {       /* the folder Lovelock is started in */
        if (!host_dir_in_game(g_restart_cwd[0] ? g_restart_cwd : ".", game)) return 0;
        snprintf(err, errsz, "%s", host_text("settings.error.needed_here", "needed, because Lovelock starts in the game folder"));
        return -1;
    }
    if (host_resolve_checked(text, host_text("settings.path.saves", "save folder"), resolved, err, errsz) != 0)
        return -1;
    if (host_dir_in_game(resolved, game) > 0) {
        snprintf(err, errsz, "%s", host_text("settings.error.outside", "use a folder outside the game folder"));
        return -1;
    }
    if (!host_dir_writable(resolved)) {
        snprintf(err, errsz, "%s", host_text("settings.error.folder", "cannot write to that folder"));
        return -1;
    }
    return 0;
}

int host_validate_exe(const char *text, char *err, size_t errsz)
{
    char resolved[1200];
    if (!text || !*text) return 0;      /* automatic */
    if (host_resolve_checked(text, host_text("settings.path.exe", "executable"), resolved, err, errsz) != 0)
        return -1;
    FILE *f = fopen(resolved, "rb");
    if (!f) {
        snprintf(err, errsz, "%s", host_text("settings.error.exe", "cannot read executable file"));
        return -1;
    }
    fclose(f);
    return 0;
}

int host_validate_keymap(const char *text, char *err, size_t errsz)
{
    char resolved[1200], why[256];
    struct KeyMap km;
    if (!text || !*text) return 0;      /* none */
    if (host_resolve_checked(text, host_text("settings.path.keymap", "keymap"), resolved, err, errsz) != 0)
        return -1;
    keymap_init(&km);
    why[0] = '\0';
    if (keymap_load_file(resolved, &km, why, sizeof why) != 0) {
        snprintf(err, errsz, "%s", why[0] ? why :
                 host_text("settings.error.keymap", "invalid keymap file"));
        return -1;
    }
    return 0;
}

int host_validate_enhance(const char *text, char *err, size_t errsz)
{
    if (!text) return 0;
    if (strlen(text) >= host_setting(HOST_UI_SET_ENHANCE)->max_text) {
        snprintf(err, errsz, "%s", host_text("settings.error.enhance", "enhancement list too long"));
        return -1;
    }
    if (enhancements_check_spec(text) != 0) {
        snprintf(err, errsz, "%s", enhancements_last_error());
        return -1;
    }
    return 0;
}

/* Give a normal window the size that the scale and aspect settings ask for. */
static void ui_refit_window(void)
{
    int vw = g_ui_native_w, vh = g_ui_native_h;
    if (vw <= 0) vw = 640;
    if (vh <= 0) vh = 350;
    int cw, ch;
    /* The monitor or its work area may have changed since the last resize. */
#if defined(SIMEARTH_USE_SDL2) && !defined(__WIIU__)
    if (g_sdl_win) ui_area_update(g_sdl_win);
#elif defined(_WIN32)
    if (g_ui_hwnd) ui_area_update(g_ui_hwnd);
#endif
    ui_target_client_size(vw, vh, &cw, &ch);
    window_place_set_size(cw, ch, 1);
#ifdef SIMEARTH_USE_SDL2
    if (g_sdl_win && !g_sdl_fullscreen) {
        SDL_SetWindowSize(g_sdl_win, cw, ch);
        ui_apply_virtual_for_client(ui_px(cw), ui_px(ch), 1);
    }
#elif defined(_WIN32)
    if (g_ui_hwnd && !g_win_fullscreen) {
        win32_apply_client_size(cw, ch);
        ui_apply_virtual_for_client(cw, ch, 1);
    }
#endif
}

int host_apply_scale(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err;
    (void)errsz;
    g_host_scale_mode = (enum HostScaleMode)v->i;
    window_place_set_scale(g_host_scale_mode == HOST_SCALE_1 ? 1 : 2);
    ui_refit_window();
    return 0;
}

int host_apply_display_filter(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err;
    (void)errsz;
    g_present_cfg.filter = (HostFilter)v->i;
    return 0;
}

int host_apply_display_scaling(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err;
    (void)errsz;
    g_present_cfg.fit = (HostFit)v->i;
    return 0;
}

/* 4:3 needs a taller window.  A fullscreen or maximized one keeps its size and
 * changes the game's canvas instead. */
int host_apply_display_aspect(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err;
    (void)errsz;
#ifndef __WIIU__                /* it always keeps square pixels */
    int nw = g_ui_native_w, nh = g_ui_native_h, cw, ch, fixed = 0;
    int before = host_present_display_height(&g_present_cfg, nw, nh, nh);
    g_present_cfg.aspect = (HostAspect)v->i;
    if (host_present_display_height(&g_present_cfg, nw, nh, nh) == before)
        return 0;
#ifdef SIMEARTH_USE_SDL2
    fixed = g_sdl_fullscreen || (g_sdl_win &&
        (SDL_GetWindowFlags(g_sdl_win) & SDL_WINDOW_MAXIMIZED));
#elif defined(_WIN32)
    fixed = g_win_fullscreen || (g_ui_hwnd && IsZoomed(g_ui_hwnd));
#endif
    if (!fixed) {
        ui_refit_window();
        return 0;
    }
    ui_target_client_size(nw, nh, &cw, &ch);    /* for when it is normal again */
    window_place_set_size(cw, ch, 1);
    if (ui_current_client_size(&cw, &ch))
        ui_apply_virtual_for_client(cw, ch, 1);
#else
    (void)v;
#endif
    return 0;
}

int host_apply_fullscreen(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err;
    (void)errsz;
    g_host_fullscreen_start = v->i;
#ifdef SIMEARTH_USE_SDL2
    if (g_sdl_win) sdl_set_fullscreen(v->i);
#elif defined(_WIN32)
    if (g_ui_hwnd) ui_win32_set_fullscreen(v->i);
#endif
    return 0;
}

int host_apply_remember_window(const HostSettingValue *v, char *err,
                               size_t errsz)
{
    (void)err;
    (void)errsz;
    window_place_set_remember(v->i);
    return 0;
}

/* Only a reset gets here: the row is hidden. */
int host_apply_window_state(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)v;
    (void)err;
    (void)errsz;
    window_place_forget();
    return 0;
}

/* A setting as saved or defaulted, not as fixed by the command line or the
 * environment for this session.  now is its value in use. */
static int host_setting_unforced(int id, int now)
{
    const HostSetting *s = host_setting(id);
    if (g_host_settings.value[id].source < HOST_UI_SRC_ENV) return now;
    if (g_host_settings.prefs[id].source) return g_host_settings.prefs[id].i;
    (void)host_setting_parse(s, s->def, &now);
    return now;
}

/* The settings that choose the window size, as saved with it: "auto,square". */
static void host_window_size_settings(int scale, int aspect,
                                      char out[WINDOW_SET_SIZE_MAX])
{
    char a[16], b[16];
    snprintf(out, WINDOW_SET_SIZE_MAX, "%s,%s",
        host_setting_format(host_setting(HOST_UI_SET_SCALE),
            host_setting_unforced(HOST_UI_SET_SCALE, scale), NULL, a, sizeof a),
        host_setting_format(host_setting(HOST_UI_SET_DISPLAY_ASPECT),
            host_setting_unforced(HOST_UI_SET_DISPLAY_ASPECT, aspect), NULL,
            b, sizeof b));
}

static void host_window_place_init(void)
{
    const HostSettingValue *v = g_host_settings.value;
    const HostSettingValue *full = &v[HOST_UI_SET_FULLSCREEN];
    static char size[WINDOW_SET_SIZE_MAX];
    WindowPlaceConfig cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.saved = v[HOST_UI_SET_WINDOW_STATE].text;
    cfg.remember = v[HOST_UI_SET_REMEMBER_WINDOW].i;
    cfg.headless = getenv("SIMEARTH_HEADLESS") != NULL;
    cfg.safe_mode = g_host_settings.safe_mode;  /* neither reads nor writes */
    cfg.scale = v[HOST_UI_SET_SCALE].i == HOST_SCALE_1 ? 1 : 2;
    cfg.cli_size = v[HOST_UI_SET_SCALE].source >= HOST_UI_SRC_ENV ||
                   v[HOST_UI_SET_DISPLAY_ASPECT].source >= HOST_UI_SRC_ENV;
    cfg.cli_fullscreen = full->source >= HOST_UI_SRC_ENV ? full->i : -1;
    host_window_size_settings(v[HOST_UI_SET_SCALE].i,
                              v[HOST_UI_SET_DISPLAY_ASPECT].i, size);
    cfg.set_size = size;
    cfg.set_fullscreen = host_setting_unforced(HOST_UI_SET_FULLSCREEN, full->i);
    window_place_init(&cfg);
}

/* After a clean close only; a failure costs nothing but the position. */
static void host_window_place_save(const char *prefs_path)
{
    /* After "Don't save" the file must come back as it was. */
    static const int rows[] = {
        HOST_UI_SET_SCALE, HOST_UI_SET_FULLSCREEN, HOST_UI_SET_DISPLAY_ASPECT,
        HOST_UI_SET_REMEMBER_WINDOW, HOST_UI_SET_WINDOW_STATE,
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++)
        if (g_host_ui.s[rows[i]].session) return;
    char size[WINDOW_SET_SIZE_MAX], text[WINDOW_STATE_TEXT_MAX], err[512];
    host_window_size_settings(g_host_ui.s[HOST_UI_SET_SCALE].i,
                              g_host_ui.s[HOST_UI_SET_DISPLAY_ASPECT].i, size);
    if (!prefs_path[0] ||
        !window_place_text(size,
            host_setting_unforced(HOST_UI_SET_FULLSCREEN,
                                  g_host_ui.s[HOST_UI_SET_FULLSCREEN].i),
            text, sizeof text) ||
        !strcmp(text, g_host_ui.s[HOST_UI_SET_WINDOW_STATE].text))
        return;
    int rc = host_prefs_update_file(prefs_path,
        host_setting(HOST_UI_SET_WINDOW_STATE)->key, text, err, sizeof err);
    if (rc != 0) host_log_line("window state not saved: %s\n", err);
    if (trace_enabled())
        trace_log("[HOST] window_state %s\n", rc == 0 ? text : err);
}

int host_apply_volume(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err;
    (void)errsz;
    audio_set_master_volume((float)v->i / 100.0f);
    return 0;
}

int host_apply_mute(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err;
    (void)errsz;
    audio_set_master_mute(v->i);
    return 0;
}

int host_apply_mute_minimized(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err;
    (void)errsz;
    g_mute_minimized = v->i;
    ui_mute_minimized_update();
    return 0;
}

int host_apply_audio_device(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err;
    (void)errsz;
    audio_output_set_device(v->text);
    return 0;
}

int host_apply_audio_latency(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err;
    (void)errsz;
    audio_output_set_latency(v->i);
    return 0;
}

/* Used when a device opens; see host_ui_set_output_device(). */
int host_apply_device_volumes(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)v; (void)err; (void)errsz;
    return 0;
}

static void ui_output_opened(const char *device)
{
    host_ui_set_output_device(&g_host_ui, device);
}

int host_apply_pause_while_open(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err; (void)errsz;
    g_pause_while_open = v->i;
    ui_overlay_pause_update(host_ui_is_open(&g_host_ui));
    return 0;
}

int host_apply_pause_unfocused(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err; (void)errsz;
    g_pause_unfocused = v->i;
    ui_window_pause_update();
    return 0;
}

int host_apply_pause_minimized(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err; (void)errsz;
    g_pause_minimized = v->i;
    ui_window_pause_update();
    return 0;
}

int host_apply_map_inspector(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err; (void)errsz;
    map_inspector_set_mode(&g_inspector, (MapInspectorMode)v->i);
    return 0;
}

int host_apply_open_files(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err; (void)errsz;
    open_request_enable(v->i);
    return 0;
}

int host_apply_recent_files(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err; (void)errsz;
    recents_enable(v->i);
    return 0;
}

int host_apply_map_undo(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err; (void)errsz;
    map_undo_enable(v->i);
    return 0;
}

int host_apply_event_log(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err; (void)errsz;
    event_log_enable(v->i);
    return 0;
}

int host_apply_event_toast(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err; (void)errsz;
    g_event_toast = v->i;
    return 0;
}

int host_apply_speech(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err; (void)errsz;
    g_speech = v->i;
    ui_speech_apply();
    return 0;
}

int host_apply_speech_rate(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err; (void)errsz;
    g_speech_rate = v->i;
    ui_speech_apply();
    return 0;
}

int host_apply_checklist(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err; (void)errsz;
    ui_checklist_set(v->i);
    return 0;
}

int host_apply_screen_cards(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err; (void)errsz;
    ui_cards_set(v->i);
    return 0;
}

int host_apply_goals(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err; (void)errsz;
    ui_goals_set(v->i);
    return 0;
}

int host_apply_extensions(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err; (void)errsz;
    packs_set_enabled(v->text);
    return 0;
}

int host_apply_guide_seen(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err; (void)errsz;
    guide_seen_load(v->text);
    guide_panel_refresh();
    return 0;
}

#define HOST_APPLY(name, call) \
    int host_apply_##name(const HostSettingValue *v, char *err, size_t errsz) \
    { \
        (void)err; \
        (void)errsz; \
        call; \
        return 0; \
    }
HOST_APPLY(gain_speaker, audio_set_source_gain(AUDIO_SRC_SPEAKER, v->i))
HOST_APPLY(gain_adlib, audio_set_source_gain(AUDIO_SRC_OPL2, v->i))
HOST_APPLY(gain_covox, audio_set_source_gain(AUDIO_SRC_AY, v->i))
HOST_APPLY(gain_tandy, audio_set_source_gain(AUDIO_SRC_TANDY, v->i))
HOST_APPLY(balance, audio_set_balance(v->i))
HOST_APPLY(mono, audio_set_mono(v->i))
HOST_APPLY(limiter, audio_set_limiter(v->i))
HOST_APPLY(speaker_tone, audio_set_speaker_tone(v->i))
HOST_APPLY(speaker_cutoff, audio_set_speaker_cutoff(v->i))
HOST_APPLY(palette, g_present_cfg.palette = v->i)
HOST_APPLY(crt_scanlines, g_present_cfg.scanlines = v->i)
HOST_APPLY(crt_mask, g_present_cfg.mask = v->i)
HOST_APPLY(crt_softness, g_present_cfg.softness = v->i)
HOST_APPLY(crt_curvature, g_present_cfg.curvature = v->i)
HOST_APPLY(crt_vignette, g_present_cfg.vignette = v->i)
HOST_APPLY(brightness, g_present_cfg.brightness = v->i)
HOST_APPLY(gamma, g_present_cfg.gamma = v->i)
HOST_APPLY(reduce_motion, ui_motion_set(v->i))

int host_apply_screenshot_format(const HostSettingValue *v, char *err,
                                 size_t errsz)
{
    (void)err;
    (void)errsz;
    g_host_screenshot_format = (ScreenshotFormat)v->i;
    return 0;
}

static void ui_language_update(int choice)
{
    host_text_set_language(host_setting(HOST_UI_SET_LANGUAGE)->choices[choice].name);
    if (strcmp(host_text_language(), "en") && trace_enabled())
        trace_log("[HOST] language=%s\n", host_text_language());
}

int host_apply_language(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err;
    (void)errsz;
    ui_language_update(v->i);
    host_pages_invalidate(host_ui_pages(&g_host_ui));
    return 0;
}

int host_apply_ui_contrast(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err;
    (void)errsz;
    g_ui_contrast = (HostLook)v->i;
    ui_theme_update();
    return 0;
}

int host_apply_ui_text_size(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err;
    (void)errsz;
    g_ui_text_size = (HostLook)v->i;
    ui_theme_update();
    return 0;
}

int host_apply_mouse_wheel(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err;
    (void)errsz;
    guest_wheel_set_enabled(v->i);
    return 0;
}

int host_apply_pointer_speed(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err; (void)errsz;
    pointer_motion_configure(&g_pointer_motion, v->i, g_pointer_motion.accel);
    return 0;
}

int host_apply_pointer_acceleration(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err; (void)errsz;
    pointer_motion_configure(&g_pointer_motion, g_pointer_motion.speed, v->i);
    return 0;
}

int host_apply_pointer_halo(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err; (void)errsz;
    g_pointer_aid_cfg.halo = v->i;
    return 0;
}

int host_apply_pointer_size(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err; (void)errsz;
    g_pointer_aid_cfg.size = v->i;
    return 0;
}

int host_apply_gamepad(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err;
    (void)errsz;
    g_pad_on = v->i;
    ui_pads_switch(g_pad_on);
    return 0;
}

int host_apply_gamepad_speed(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err;
    (void)errsz;
    g_pad_speed = v->i;
    host_pads_config(g_pad_deadzone, g_pad_speed);
    return 0;
}

int host_apply_gamepad_deadzone(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err;
    (void)errsz;
    g_pad_deadzone = v->i;
    host_pads_config(g_pad_deadzone, g_pad_speed);
    return 0;
}

/* One option of g_assist.cfg each. */
#define UI_ASSIST_APPLY(name, field) \
    int host_apply_##name(const HostSettingValue *v, char *err, size_t errsz) \
    { \
        InputAssistConfig cfg = g_assist.cfg; \
        (void)err; (void)errsz; \
        cfg.field = v->i; \
        ui_assist_config(&cfg); \
        return 0; \
    }
UI_ASSIST_APPLY(sticky_modifiers, sticky)
UI_ASSIST_APPLY(toggle_right_click, toggle_right)
UI_ASSIST_APPLY(drag_lock, drag_lock_ms)
UI_ASSIST_APPLY(double_click, double_click_ms)
UI_ASSIST_APPLY(key_repeat, repeat_rate)
UI_ASSIST_APPLY(key_repeat_delay, repeat_delay_ms)

static void ui_assist_init(const HostSettingValue *val)
{
    InputAssistConfig cfg;
    cfg.sticky = val[HOST_UI_SET_STICKY_MODIFIERS].i;
    cfg.toggle_right = val[HOST_UI_SET_TOGGLE_RIGHT_CLICK].i;
    cfg.drag_lock_ms = val[HOST_UI_SET_DRAG_LOCK].i;
    cfg.double_click_ms = val[HOST_UI_SET_DOUBLE_CLICK].i;
    cfg.repeat_rate = val[HOST_UI_SET_KEY_REPEAT].i;
    cfg.repeat_delay_ms = val[HOST_UI_SET_KEY_REPEAT_DELAY].i;
    ui_assist_config(&cfg);
    if (trace_enabled() && (cfg.sticky || cfg.toggle_right || cfg.drag_lock_ms ||
                            cfg.double_click_ms || cfg.repeat_rate ||
                            cfg.repeat_delay_ms != 500))
        trace_log("[HOST] assists sticky=%d right=%d drag=%d double=%d repeat=%d/%d\n",
                  cfg.sticky, cfg.toggle_right, cfg.drag_lock_ms,
                  cfg.double_click_ms, cfg.repeat_rate, cfg.repeat_delay_ms);
}

static void ui_pads_init(const HostSettingValue *val)
{
    static const HostPadOut out = { NULL, ui_pad_button, ui_pad_pointer,
                                    ui_pad_scroll };
    host_pads_init(&out);
    g_pad_on = val[HOST_UI_SET_GAMEPAD].i;
    g_pad_speed = val[HOST_UI_SET_GAMEPAD_SPEED].i;
    g_pad_deadzone = val[HOST_UI_SET_GAMEPAD_DEADZONE].i;
    host_pads_config(g_pad_deadzone, g_pad_speed);
    if (trace_enabled() && (!g_pad_on || g_pad_speed != 100 || g_pad_deadzone != 20))
        trace_log("[HOST] gamepad=%s speed=%d deadzone=%d\n",
                  g_pad_on ? "on" : "off", g_pad_speed, g_pad_deadzone);
    ui_pads_switch(g_pad_on);
}

/* ---- watchdog / tick thread -------------------------------------------- */

/* Take the snapshots that are due and at least `late` ms overdue. */
static void snap_script_poll(CPU *cpu, unsigned long late)
{
    parse_snap_script();
    if (g_snap_ev_n <= 0 || !cpu || !cpu->mem) return;
    unsigned long now = script_ms();
    for (int i = 0; i < g_snap_ev_n; i++) {
        if (!g_snap_ev[i].done && now >= g_snap_ev[i].ms + late) {
            g_snap_ev[i].done = 1;
            char path[256];
            snprintf(path, sizeof path, "work/snap_%s.bmp", g_snap_ev[i].name);
            video_snapshot(cpu, path);
            if (trace_enabled())
                trace_log("[SNAP] %s step=%u\n", g_snap_ev[i].name,
                          mem_read16(cpu, SIMEARTH_SYM_SIM_STEP_COUNTER_SEGMENT,
                                     SIMEARTH_SYM_SIM_STEP_COUNTER_OFFSET));
        }
    }
}

static void tick_pump_once(void)
{
    if (g_done || !g_cpu || !g_cpu->mem) return;
    unsigned long t = vga_ticks();
    runtime_set_bda_ticks(g_cpu, t);
    if (g_snap_ms > 0) {
        unsigned long el = host_elapsed_ms();
        static unsigned long last;
        if (el - last >= (unsigned long)g_snap_ms) {
            last = el;
            char path[256];
            snprintf(path, sizeof path, "work/snap_%03d.bmp", g_snap_no++);
            video_snapshot(g_cpu, path);
        }
    }
    if (!g_script.count) snap_script_poll(g_cpu, 0);
}

/* Leave evidence of a wedged or finished test run, then exit. */
static void evidence_exit(int code)
{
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
    crash_report_sync_console();
    sim_substitute_resources_cleanup();
    save_session_end();
    platform_exit_process(code);
}

static void watchdog_fire(void)
{
    fprintf(stderr, "[watchdog] %ds elapsed - boot still running, exiting at %lu ms\n",
            g_watchdog_secs, host_elapsed_ms());
    if (g_script.holding)
        fprintf(stderr, "[SCRIPT] still waiting for hold %s\n",
                g_script.hold[g_script.next].name);
    evidence_exit(3);
}

/* Watchdog without a thread: Wii U has none, and under the virtual clock time
 * only moves on the main thread. */
static volatile unsigned g_watchdog_polls;

static void watchdog_poll(void)
{
    g_watchdog_polls++;
    if (g_done || g_watchdog_secs <= 0 || !g_cpu || g_cpu->halted) return;
    if (host_ms() - g_wall_start >=
        (unsigned long)g_watchdog_secs * 1000ul + g_script.lag)
        watchdog_fire();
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
        tick_pump_once();
        platform_sleep_ms(25);
    }
}

/* SIMEARTH_WATCHDOG_FROM=sound|video (tests): start counting when the sound driver
 * has set the timer or the game has set a graphics mode, so a slow boot does not
 * shorten the measured time.  A boot that takes too long is reported as such.
 * The virtual clock does not need this and ignores it. */
#ifndef __WIIU__
#define WATCHDOG_BOOT_MS 15000
static void watchdog_wait_boot(void)
{
    const char *from = getenv("SIMEARTH_WATCHDOG_FROM");
    int sound = from && !strcmp(from, "sound");
    if (!sound && !(from && !strcmp(from, "video"))) return;
    unsigned long start = host_ms();
    while (!g_done) {
        uint8_t mode = video_get_mode();
        if (sound ? runtime_pit0_divisor() != 65536u : mode > 3 && mode != 7) {
            fprintf(stderr, "[watchdog] %s ready at %lu ms timer_dispatches=%lu\n",
                    from, host_elapsed_ms(), runtime_timer_dispatches());
            return;
        }
        if (host_ms() - start >= WATCHDOG_BOOT_MS) {
            fprintf(stderr, "[watchdog] boot stalled: %s not ready after %d ms\n",
                    from, WATCHDOG_BOOT_MS);
            g_watchdog_secs = 0;
            watchdog_fire();
        }
        platform_sleep_ms(2);
    }
}
#endif

#define VCLOCK_STUCK_MS 5000    /* wall time */

#ifdef _WIN32
static DWORD WINAPI watchdog_thread(LPVOID arg)
#else
static void *watchdog_thread(void *arg)
#endif
{
    (void)arg;
    int secs = g_watchdog_secs;
    if (runtime_vclock_active()) {
        /* watchdog_poll() ends the run.  This only catches guest code that is
         * stuck where nothing polls, so no virtual time limit is seen. */
        unsigned seen = g_watchdog_polls, idle = 0;
        while (secs > 0 && !g_done && idle < VCLOCK_STUCK_MS) {
            wall_sleep_ms(50);
            idle = seen == g_watchdog_polls ? idle + 50 : 0;
            seen = g_watchdog_polls;
        }
        if (secs > 0 && !g_done) {
            fprintf(stderr, "[watchdog] stuck: no poll for %d ms\n",
                    VCLOCK_STUCK_MS);
            watchdog_fire();
        }
    } else if (secs <= 0) {
        while (!g_done) platform_sleep_ms(50);
    } else {
#ifndef __WIIU__
        watchdog_wait_boot();
#endif
        unsigned long start = host_ms();
        platform_sleep_ms((unsigned)secs * 1000u);
        /* Give back the time the script clock lost.  It only grows while the
         * guest polls, so a hung run still ends. */
        while (!g_done &&
               host_ms() - start < (unsigned long)secs * 1000ul + g_script.lag)
            platform_sleep_ms(20);
        if (!g_done) watchdog_fire();
    }
#ifdef _WIN32
    return 0;
#else
    return NULL;
#endif
}

/* ---- error page: actions, and showing it without the game --------------- */

static int g_error_restart;             /* the page asked for a new process */
static int g_error_from_setup;          /* playing the copy that setup made */

static int scripted_ui(void)
{
    const char *s = getenv("SIMEARTH_UI_SCRIPT");
    return preboot_scripted() || (s && *s);
}

/* What Reset display removes: settings that can stop the window from opening or
 * being usable.  Add new ones here; screenshot_format is not one of them. */
static const HostUiSettingId g_display_reset[] = {
    HOST_UI_SET_SCALE,
    HOST_UI_SET_FULLSCREEN,
    HOST_UI_SET_DISPLAY_FILTER,
    HOST_UI_SET_DISPLAY_ASPECT,
    HOST_UI_SET_DISPLAY_SCALING,
    HOST_UI_SET_PALETTE,
    HOST_UI_SET_CRT_SCANLINES,
    HOST_UI_SET_CRT_MASK,
    HOST_UI_SET_CRT_SOFTNESS,
    HOST_UI_SET_CRT_CURVATURE,
    HOST_UI_SET_CRT_VIGNETTE,
    HOST_UI_SET_BRIGHTNESS,
    HOST_UI_SET_GAMMA,
    HOST_UI_SET_WINDOW_STATE,
};
#define DISPLAY_RESET_N (sizeof g_display_reset / sizeof g_display_reset[0])

/* The actions that can work in this run, and a hint about their limits. */
static unsigned error_page_actions(const char **note)
{
    const HostSettings *hs = &g_host_settings;
    const HostError *e = host_error_primary();
    unsigned a = e ? host_error_actions(e->code) : 0;
    int display_fixed = 0;
    for (size_t i = 0; i < DISPLAY_RESET_N; i++)
        if (hs->value[g_display_reset[i]].source > HOST_UI_SRC_PREFS)
            display_fixed = 1;
    if (hs->safe_mode)
        a &= ~(HOST_ERR_BIT(HOST_ERR_ACT_SAFE_MODE) |
               HOST_ERR_BIT(HOST_ERR_ACT_RESET_DISPLAY));
    if (!g_error_prefs[0] || display_fixed)
        a &= ~HOST_ERR_BIT(HOST_ERR_ACT_RESET_DISPLAY);
    if (!g_error_prefs[0]) a &= ~HOST_ERR_BIT(HOST_ERR_ACT_CHOOSE_GAME_DIR);
    *note = NULL;
    if (e && e->code == HOST_ERR_SAVE_FOLDER) {
        static char set_in[HOST_PATH_MAX + 64];
        char path[HOST_PATH_MAX];
        host_error_to_utf8(g_error_prefs, path, sizeof path);
        snprintf(set_in, sizeof set_in, "%s %s", host_text("error.note_save_folder",
                 "The folder is set by save_dir in"), path);
        *note = set_in;
        /* With its drive gone, there is nothing near it to open. */
        if (host_error_folder(e->path, path, sizeof path) != 0 || !strcmp(path, "."))
            a &= ~HOST_ERR_BIT(HOST_ERR_ACT_OPEN_FOLDER);
    }
    if (a & HOST_ERR_BIT(HOST_ERR_ACT_CHOOSE_GAME_DIR)) {
        HostUiSource dir = hs->value[HOST_UI_SET_GAME_DIR].source;
        if (g_error_from_setup)
            *note = host_text("error.note_setup",
                "Setup made this copy of the game.  Run setup again from the "
                "launcher to repair it.  A folder chosen here works for this start "
                "only.");
        else if (dir == HOST_UI_SRC_CLI || hs->cli[HOST_UI_SET_EXE].source)
            *note = host_text("error.note_cli",
                "The game folder was given on the command line.  A folder chosen "
                "here works for this start; also change the shortcut or launcher "
                "that starts Lovelock.");
        else if (dir == HOST_UI_SRC_ENV)
            *note = host_text("error.note_env",
                "The game folder comes from the SIMEARTH_DIR variable.  A folder "
                "chosen here works for this start; also change or remove the "
                "variable.");
    }
    return a;
}

static int error_copy(char *msg, size_t msgsz)
{
    const char *note = NULL;
    const HostClipboard *clip = host_clipboard();
    size_t cap = HOST_ERR_DETAILS_MAX;
    char *text = (char *)malloc(cap);
    HostClipResult r = HOST_CLIP_FAILED;
    (void)error_page_actions(&note);
    if (text && clip && host_error_count()) {
        host_error_format_details(text, cap, SIMEARTH_VERSION, note);
        r = clip->set_text(clip->user, text, strlen(text));
    }
    free(text);
    snprintf(msg, msgsz, "%s", r == HOST_CLIP_OK
             ? host_text("error.copied", "Details copied")
             : host_text("error.copy_failed", "The clipboard cannot be used now"));
    return r == HOST_CLIP_OK ? 0 : -1;
}

static int error_open_folder(void *window, const char *path, char *msg, size_t msgsz)
{
    char dir[HOST_PATH_MAX], line[HOST_PATH_MAX + 32], err[300] = "";
    if (host_error_folder(path, dir, sizeof dir) != 0) return -1;
    snprintf(line, sizeof line, "[ERROR] open_folder %s", dir);
    ui_host_ui_log(NULL, line);
    if (scripted_ui() || getenv("SIMEARTH_HEADLESS")) return 0;
    int rc = desktop_open_folder(window, dir, err, sizeof err);
    host_error_to_utf8(err, msg, msgsz);
    return rc;
}

/* 0 if dir has every game file, else -1 with the missing ones in msg. */
static int check_game_files(const char *dir, char *msg, size_t msgsz)
{
    static const char *const files[] = { LOVELOCK_GAME_FILES };
    char found[1200];
    size_t n = 0;
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++) {
        if (host_find_file_ci(dir, files[i], found, sizeof found) == 0) continue;
        int k = snprintf(msg + n, msgsz - n, "%s%s",
                         n ? ", " : host_text("error.missing_files", "Missing there: "),
                         files[i]);
        if (k < 0 || (size_t)k >= msgsz - n) return -1;
        n += (size_t)k;
    }
    return n ? -1 : 0;
}

/* The folder of the settings file; it may not exist yet. */
static void prefs_folder(char out[1024])
{
    snprintf(out, 1024, "%s", g_error_prefs);
    size_t n = strlen(out);
    while (n > 0 && out[n - 1] != '/' && out[n - 1] != '\\') n--;
    out[n] = '\0';
    if (!n) snprintf(out, 1024, ".");
}

/* The game folder is never written to, and saving a choice in a settings file
 * there would.  Returns 0 if the file is elsewhere, or -1 with msg. */
static int check_prefs_outside(const char *dir, char *msg, size_t msgsz)
{
    char prefs_dir[1024];
    if (!g_error_prefs[0]) return 0;
    prefs_folder(prefs_dir);
    int in = host_dir_where(prefs_dir, dir);
    char folder[HOST_PATH_MAX];
    if (!in && host_path_from_native(prefs_dir, folder, sizeof folder)) {
        /* A file where that folder should be: nothing can be saved there. */
        size_t n = strlen(folder);
        if (n > 1 && (folder[n - 1] == '/' || folder[n - 1] == '\\')) folder[n - 1] = '\0';
        if (host_path_kind(folder) == HOST_PATH_FILE) in = -2;
    }
    if (!in) return 0;
    snprintf(msg, msgsz, "%s", in > 0
        ? host_text("error.prefs_in_game_dir",
                    "The settings file is in that folder; start with --prefs FILE")
        : host_text("error.prefs_unknown",
                    "Could not check the settings file's folder; start with "
                    "--prefs FILE"));
    return -1;
}

/* Ask for a folder.  Returns 1 with it, 0 if cancelled, or -1 with msg.  All of it
 * is UTF-8. */
static int pick_folder(void *window, const char *title, const char *from, char *out,
                       size_t outsz, char *msg, size_t msgsz)
{
    if ((scripted_ui() || getenv("SIMEARTH_HEADLESS")) &&
        !getenv("SIMEARTH_FILE_DIALOG_SCRIPT")) {
        snprintf(msg, msgsz, "no desktop");
        return -1;
    }
    FileDialogResult r = file_dialog_choose_folder(title, from, window, out, outsz);
    if (r == FILE_DIALOG_RESULT_CHOSEN) return 1;
    if (r == FILE_DIALOG_RESULT_CANCELLED) return 0;
    snprintf(msg, msgsz, "%s", file_dialog_last_error());
    return -1;
}

/* The settings file and most of start-up use the system code page.  Returns 0, or
 * -1 with msg. */
static int folder_native(const char *utf8, char *out, size_t outsz, char *msg,
                         size_t msgsz)
{
    if (host_path_to_native(utf8, out, outsz)) return 0;
    snprintf(msg, msgsz, "%s", errno == EILSEQ
        ? host_text("error.folder_letters",
                    "The folder name has characters that Lovelock cannot use; "
                    "rename or move the folder")
        : host_text("error.folder_long", "The folder's path is too long"));
    return -1;
}

/* pick_folder() for a folder that goes into the settings file. */
static int pick_native(void *window, const char *title, char dir[1024], char *msg,
                       size_t msgsz)
{
    char chosen[HOST_PATH_MAX];
    int rc = pick_folder(window, title, NULL, chosen, sizeof chosen, msg, msgsz);
    return rc == 1 && folder_native(chosen, dir, 1024, msg, msgsz) != 0 ? -1 : rc;
}

/* Where saves go when no folder is set, or a set one cannot be used: the current
 * folder, else "data" beside the settings file, but never the game folder.
 * Returns 0, or -1 with "". */
static int default_save_dir(const char *game_dir, char out[1024])
{
    if (host_getcwd_buf(out, 1024) == 0 && !host_dir_in_game(out, game_dir) &&
        host_dir_writable(out)) return 0;
    if (g_error_prefs[0]) {
        prefs_folder(out);
        size_t n = strlen(out);
        snprintf(out + n, 1024 - n, "%sdata",
                 out[n - 1] == '/' || out[n - 1] == '\\' ? "" : "/");
        if (!host_dir_in_game(out, game_dir)) return 0;
    }
    out[0] = '\0';
    return -1;
}

/* Where everything except the planets goes when a Save folder is set: "data" beside
 * the settings file, because the current folder can differ from start to start and
 * the Save folder can be synced.  If that is not possible, the current folder, and
 * at last the Save folder itself. */
static void own_data_dir(const char *game_dir, const char *saves, int create,
                         char out[1024])
{
    if (g_error_prefs[0]) {
        prefs_folder(out);
        size_t n = strlen(out);
        if (snprintf(out + n, 1024 - n, "%sdata",
                     out[n - 1] == '/' || out[n - 1] == '\\' ? "" : "/") <
                (int)(1024 - n) &&
            !host_dir_in_game(out, game_dir) && (!create || host_dir_writable(out)))
            return;
    }
    if (host_getcwd_buf(out, 1024) == 0 && !host_dir_in_game(out, game_dir) &&
        (!create || host_dir_writable(out))) return;
    snprintf(out, 1024, "%s", saves);
}

/* Why saves cannot go to dir, or NULL.  A missing folder is not made again: on a
 * drive that is not mounted, planets would then go somewhere else unnoticed. */
static const char *save_dir_problem(const char *dir, const char *game_dir)
{
    static int asked;
    if (!asked++ && getenv("SIMEARTH_SAVE_DIR_FAULT"))      /* tests only */
        return "SIMEARTH_SAVE_DIR_FAULT";
    if (host_dir_in_game(dir, game_dir) > 0)
        return host_text("error.save_dir_in_game",
                         "it is in the game folder, which is never written to");
    if (!host_is_dir(dir))
        return host_text("error.save_dir_gone",
                         "it does not exist, or its drive is not connected");
    if (!host_dir_writable(dir))
        return host_text("error.save_dir_read_only", "Lovelock cannot write to it");
    return NULL;
}

/* The save folder and game folder of a HOST_ERR_SAVE_FOLDER. */
static char g_save_dir[1024], g_save_game[1024];

/* Ask for a save folder that works with game_dir, and save it.  Returns 1, 0 if
 * cancelled, or -1 with msg. */
static int choose_save_dir(void *window, const char *title, const char *game_dir,
                           char *msg, size_t msgsz)
{
    char dir[1024], err[1200] = "";
    int rc = pick_native(window, title, dir, msg, msgsz);
    if (rc != 1) return rc;
    if (host_dir_in_game(dir, game_dir) > 0) {
        snprintf(msg, msgsz, "%s", host_text("error.choose_in_game",
                 "That is in the game folder, which is never written to"));
        return -1;
    }
    if (!host_dir_writable(dir)) {
        char dir8[HOST_PATH_MAX];
        host_error_to_utf8(dir, dir8, sizeof dir8);
        snprintf(msg, msgsz, host_text("error.choose_read_only",
                 "Lovelock cannot write to %s"), dir8);
        return -1;
    }
    if (host_prefs_update_file(g_error_prefs, host_setting(HOST_UI_SET_SAVE_DIR)->key,
                               dir, err, sizeof err) == 0) return 1;
    host_error_to_utf8(err, msg, msgsz);
    return -1;
}

static int retry_save_dir(char *msg, size_t msgsz)
{
    const char *why = save_dir_problem(g_save_dir, g_save_game);
    if (!why) return 1;
    char dir8[HOST_PATH_MAX];
    host_error_to_utf8(g_save_dir, dir8, sizeof dir8);
    snprintf(msg, msgsz, host_text("error.still", "%s still cannot be used: %s"), dir8,
             why);
    return -1;
}

/* A save folder in the new game folder has to change with it.  Returns 1 if all is
 * well, 0 if the player cancelled, or -1; msg says why. */
static int check_save_dir_outside(void *window, const char *dir, char *msg,
                                  size_t msgsz)
{
    const HostSettings *hs = &g_host_settings;
    const HostSettingValue *v = &hs->value[HOST_UI_SET_SAVE_DIR];
    char saves[1200];
    int fixed = v->source > HOST_UI_SRC_PREFS;
    if (!fixed) v = &hs->prefs[HOST_UI_SET_SAVE_DIR];
    if (!v->source || !*v->text || host_ui_resolve_rel(v->text, saves, sizeof saves) ||
        host_dir_in_game(saves, dir) <= 0) return 1;
    if (fixed) {
        snprintf(msg, msgsz, "%s", host_text("error.saves_fixed_in_game",
                 "Saves go to a folder in there; start with another --data-dir"));
        return -1;
    }
    int rc = choose_save_dir(window, host_text("error.choose_saves_title",
                             "Your save folder is in this game folder.  Choose another "
                             "folder for saves"), dir, msg, msgsz);
    if (!rc)
        snprintf(msg, msgsz, "%s", host_text("error.saves_in_game",
                 "Not changed: your save folder is in that game folder"));
    return rc;
}

/* Returns 1 with the folder saved and the restart prepared. */
static int error_choose_game_dir(void *window, char *msg, size_t msgsz)
{
    char dir[1024], err[1200] = "";
    const HostSettings *hs = &g_host_settings;
    int rc = pick_native(window, host_text("error.choose_title",
                         "Choose the folder with SIMEARTH.EXE"), dir, msg, msgsz);
    if (rc != 1) return rc;
    if (check_game_files(dir, msg, msgsz) != 0) return -1;
    if (check_prefs_outside(dir, msg, msgsz) != 0) return -1;
    if ((rc = check_save_dir_outside(window, dir, msg, msgsz)) != 1) return rc;
    if (host_prefs_update_file(g_error_prefs, host_setting(HOST_UI_SET_GAME_DIR)->key,
                               dir, err, sizeof err) != 0 ||
        /* Another EXE would still be used instead of the one in the folder. */
        (hs->saved[HOST_UI_SET_EXE] &&
         host_prefs_remove_key(g_error_prefs, host_setting(HOST_UI_SET_EXE)->key,
                               err, sizeof err) != 0)) {
        host_error_to_utf8(err, msg, msgsz);
        return -1;
    }
    return host_restart_edit_args(0, RESTART_DROP_GAME) == 0 ? 1 : -1;
}

static int error_reset_display(char *msg, size_t msgsz)
{
    char err[1200] = "";
    for (size_t i = 0; i < DISPLAY_RESET_N; i++) {
        const HostSetting *set = host_setting(g_display_reset[i]);
        if (!g_host_settings.saved[g_display_reset[i]]) continue;
        if (host_prefs_remove_key(g_error_prefs, set->key, err, sizeof err) != 0) {
            host_error_to_utf8(err, msg, msgsz);
            return -1;
        }
    }
    return 1;
}

static int error_act(void *user, HostErrorAction action, char *msg, size_t msgsz)
{
    const HostError *e = host_error_primary();
    void *window = preboot_window_handle();
    int rc = -1;
    (void)user;
    if (!window) window = platform_main_window_handle();
    switch (action) {
    case HOST_ERR_ACT_COPY: return error_copy(msg, msgsz);
    case HOST_ERR_ACT_OPEN_FOLDER:
        return error_open_folder(window, e ? e->path : "", msg, msgsz);
    case HOST_ERR_ACT_CHOOSE_GAME_DIR:
        rc = error_choose_game_dir(window, msg, msgsz);
        break;
    case HOST_ERR_ACT_CHOOSE_SAVE_DIR:
        rc = choose_save_dir(window, host_text("error.choose_save_dir_title",
                             "Choose the folder for saves"), g_save_game, msg, msgsz);
        break;
    case HOST_ERR_ACT_RETRY: rc = retry_save_dir(msg, msgsz); break;
    case HOST_ERR_ACT_SAFE_MODE:
        /* The command line wins over safe mode, so the bad file must go. */
        rc = host_restart_edit_args(1, e && e->code == HOST_ERR_KEYMAP ?
                                    RESTART_DROP_KEYMAP : 0) == 0 ? 1 : -1;
        break;
    case HOST_ERR_ACT_RESET_DISPLAY: rc = error_reset_display(msg, msgsz); break;
    default: break;
    }
    if (rc == 1) g_error_restart = 1;
    return rc;
}

/* Snapshots of a scripted page go to work/. */
static void preboot_work_dir(void)
{
    if (preboot_scripted() && strstr(getenv("SIMEARTH_PREBOOT_SCRIPT"), "snap:"))
        ensure_work_dir();
}

/* A page before the game starts.  A setting that could not be read is "auto". */
static void preboot_pages_init(HostPages *pages)
{
    const HostSettingValue *v = g_host_settings.value;
    host_pages_init(pages, NULL);
    host_pages_set_theme(pages, host_theme_for((HostLook)v[HOST_UI_SET_UI_CONTRAST].i,
                                               (HostLook)v[HOST_UI_SET_UI_TEXT_SIZE].i,
                                               host_theme_system()));
}

/* Show the recorded errors in a window of their own and wait.  Returns 1 if the
 * player saw them, 0 if this run cannot show anything. */
static int error_page_run(void)
{
    static HostPages pages;
    static PageError page;
    PageErrorHost host = { NULL, error_act, NULL, ui_host_ui_log };
    const char *note = NULL;
    int shown = 0;
    if (!host_error_count() || !preboot_available()) return 0;
    preboot_work_dir();
    preboot_pages_init(&pages);
    unsigned actions = error_page_actions(&note);
    if (page_error_init(&page, &host, &pages) == 0 &&
        page_error_open(&page, actions, note) == 0) {
        ui_speech_apply();              /* it ended with the game */
        shown = preboot_run(&pages, "Lovelock") != PREBOOT_UNAVAILABLE;
        speech_out_end();
    }
    if (!shown) {
        char *text = (char *)malloc(HOST_ERR_DETAILS_MAX);
        if (text) {
            host_error_format_details(text, HOST_ERR_DETAILS_MAX, SIMEARTH_VERSION, note);
            shown = preboot_message_box("Lovelock", text) == 0;
            if (!shown) fprintf(stderr, "%s", text);
        }
        free(text);
    }
    page_error_free(&page);
    host_error_clear();
    return shown;
}

/* Start the new process if the page asked for one; else rc is the exit code. */
static int error_finish(int rc)
{
    char err[512] = "";
    if (!g_error_restart) return rc;
    host_log_line("Lovelock %s restarting from the error page\n", SIMEARTH_VERSION);
    if (host_restart_spawn(err, sizeof err) == 0) return 0;
    fprintf(stderr, "error: restart failed: %s\n", err);
    return rc;
}

/* A startup error that was already printed and recorded. */
static int startup_error(int rc)
{
    (void)error_page_run();
    return error_finish(rc);
}

static int error_show_hook(void *user, const char *report, const char *path,
                           const char *url, int *action)
{
    (void)user; (void)report; (void)path; (void)url; (void)action;
    return error_page_run() ? 0 : -1;
}

/* Write the crash report.  With a recorded error the error page replaces the
 * crash window, so one failure never opens both. */
static int fatal_error(const char *kind, const char *summary, int rc)
{
    CrashReportHooks hooks;
    memset(&hooks, 0, sizeof hooks);
    hooks.show = error_show_hook;
    if (host_error_count() && preboot_available()) crash_report_set_hooks(&hooks);
    rc = crash_report_handle_fatal(kind, summary, rc);
    crash_report_set_hooks(NULL);
    return rc;
}

static int console_has(void *user, const char *text)
{
    (void)user;
    return crash_report_console_contains(text);
}

static void hide_game_window(void)
{
#ifdef SIMEARTH_USE_SDL2
    if (g_sdl_win) SDL_HideWindow(g_sdl_win);
#elif defined(_WIN32)
    if (g_ui_hwnd) ShowWindow(g_ui_hwnd, SW_HIDE);
#endif
}

/* The original game explains a bad SIMEARTH.CFG on its text screen and stops. */
static void record_guest_exit(const char *game_dir)
{
    char path[1100];
    const char *line = NULL;
    host_error_clear();         /* anything older did not stop the game */
    HostErrorCode code = host_error_from_guest_output(console_has, NULL, &line);
    if (code == HOST_ERR_NONE) return;
    if (host_find_file_ci(".", "SIMEARTH.CFG", path, sizeof path) != 0 &&
        host_find_file_ci(game_dir, "SIMEARTH.CFG", path, sizeof path) != 0)
        snprintf(path, sizeof path, "%s/SIMEARTH.CFG", game_dir);
    host_error_report_native(code, path, native_text(host_text("error.cause.stopped",
                             "SimEarth stopped: %s")), line);
    if (preboot_available()) hide_game_window();
}

typedef enum RecoverAnswer {
    RECOVER_NONE,               /* nothing to ask, or the player said not now */
    RECOVER_YES,                /* out has the name of a copy */
    RECOVER_CLOSED              /* the window was closed: ask again next time */
} RecoverAnswer;

/* Ask in a window of its own and wait.  Nothing is written but the notes. */
static RecoverAnswer recover_ask(int here, char *out, size_t n)
{
    static HostPages pages;
    static PageRecover page;
    static SaveRecover found;
    RecoverAnswer answer = RECOVER_NONE;
    int forget = 1;
    out[0] = '\0';
    if (save_recover_find(&found, here) > 0) {
        PrebootResult r = PREBOOT_UNAVAILABLE;
        forget = 0;
        preboot_pages_init(&pages);
        if (preboot_available() &&
            page_recover_open(&page, &found, &pages, ui_host_ui_log) == 0) {
            if (here) ui_speech_apply();        /* it ended with the game */
            r = preboot_run(&pages, "Lovelock");
            if (here) speech_out_end();
        }
        if (r == PREBOOT_UNAVAILABLE)
            fprintf(stderr, "[RECOVER] this run cannot ask; the next start will\n");
        else if (page.choice < 0)
            answer = RECOVER_CLOSED;
        else {
            forget = 1;
            if (page.choice == RECOVER_LOAD &&
                save_recover_name(&found.list.items[page.selected], out, n))
                answer = RECOVER_YES;
        }
    }
    save_recover_free(&found, forget);
    return answer;
}

/* After a crash that has been reported: offer newer copies.  Recovering starts
 * Lovelock again, because nothing in this process can be trusted. */
static void recover_after_crash(void)
{
    if (!save_session_active()) return;
    if (preboot_available()) hide_game_window();
    if (recover_ask(1, g_restart_recover, sizeof g_restart_recover) == RECOVER_YES)
        g_error_restart = 1;
}

/* ---- first-run setup ----------------------------------------------------- */

#define SETUP_T(key, english) host_text("setup." key, english)

/* An absolute native path: a typed one may be relative. */
static int setup_folder(const char *utf8, char out[1024], char *msg, size_t msgsz)
{
    char native[1024];
    if (folder_native(utf8, native, sizeof native, msg, msgsz) != 0) return -1;
    if (host_make_abs(native, out, 1024) == 0) return 0;
    snprintf(msg, msgsz, "%s", SETUP_T("not_found", "This folder does not exist."));
    return -1;
}

typedef struct Setup {
    char game[1024], data[1024];        /* the result, native and absolute */
    const char *exe;                    /* --exe, or NULL */
    int data_fixed;
    int only_saves;                     /* the game folder is known and stays */
    int session;                        /* the settings file is not written */
    char known[80];                     /* saves the player knows cannot be copied */
    int known_n;
    int copied, tried;                  /* saves so far; settings may be written */
} Setup;

static int setup_choose(void *user, PageSetupFolder what, const char *initial,
                        char *out, size_t outsz, char *msg, size_t msgsz)
{
    char from[HOST_PATH_MAX];
    const char *title =
        what == PAGE_SETUP_PICK_GAME
            ? host_text("error.choose_title", "Choose the folder with SIMEARTH.EXE") :
        what == PAGE_SETUP_PICK_DATA
            ? SETUP_T("choose_data", "Choose the folder for saves")
            : SETUP_T("choose_saves", "Choose the folder with your old saves");
    (void)user;
    if (!*initial || host_error_folder(initial, from, sizeof from) != 0) from[0] = '\0';
    return pick_folder(preboot_window_handle(), title, from[0] ? from : NULL, out, outsz,
                       msg, msgsz);
}

/* The startup checks decide; this only says which file each problem is about. */
static int setup_check(void *user, const char *game, PageSetupFile *files, char *msg,
                       size_t msgsz)
{
    static const char *const names[] = { LOVELOCK_GAME_FILES };
    Setup *s = (Setup *)user;
    char dir[1024], found[1200], exe[1200];
    int missing = 0;
    if (setup_folder(game, dir, msg, msgsz) != 0) return 0;
    if (strlen(dir) > 500) {            /* the runtime's limit, with a file name */
        snprintf(msg, msgsz, "%s", SETUP_T("too_long", "The folder's path is too long."));
        return 0;
    }
    if (!host_is_dir(dir)) {
        snprintf(msg, msgsz, "%s", SETUP_T("not_found", "This folder does not exist."));
        return 0;
    }
    for (int i = 0; i < PAGE_SETUP_FILES; i++) {
        int ok = host_find_file_ci(dir, names[i], found, sizeof found) == 0;
        files[i] = ok ? PAGE_SETUP_FOUND : PAGE_SETUP_MISSING;
        missing += !ok;
        if (i == 0 && ok) snprintf(exe, sizeof exe, "%s", found);
    }
    if (missing || check_prefs_outside(dir, msg, msgsz) != 0) return 0;
    if (s->data_fixed && host_dir_in_game(s->data, dir) > 0) {
        snprintf(msg, msgsz, "%s", host_text("error.saves_fixed_in_game",
                 "Saves go to a folder in there; start with another --data-dir"));
        return 0;
    }
    host_error_clear();
    char dir8[HOST_PATH_MAX], exe8[HOST_PATH_MAX];
    int ok = host_path_from_native(dir, dir8, sizeof dir8) &&
             host_path_from_native(s->exe ? s->exe : exe, exe8, sizeof exe8) &&
             sim_check_game_folder(exe8, dir8) == 0;
    for (int e = 0; e < host_error_count(); e++) {
        const HostError *err = host_error_get(e);
        const char *base = err->path;
        for (const char *p = base; *p; p++)
            if (*p == '/' || *p == '\\') base = p + 1;
        for (int i = 0; i < PAGE_SETUP_FILES; i++)
            if (host_str_eq_ci(base, names[i])) files[i] = PAGE_SETUP_DAMAGED;
    }
    if (ok) snprintf(s->game, sizeof s->game, "%s", dir);
    else
        snprintf(msg, msgsz, "%s", host_error_primary() ? host_error_primary()->cause :
                 SETUP_T("check_failed", "The files could not be checked."));
    host_error_clear();
    return ok;
}

/* The saved folder, else the same one as without setup. */
static void setup_suggest_data(void *user, const char *game, char *out, size_t outsz)
{
    char dir[1024], folder[1024], why[300];
    (void)user;
    const HostSettingValue *saved = &g_host_settings.value[HOST_UI_SET_SAVE_DIR];
    if (saved->source == HOST_UI_SRC_PREFS) {
        host_error_to_utf8(saved->text, out, outsz);
        return;
    }
    if (setup_folder(game, dir, why, sizeof why) != 0 ||
        default_save_dir(dir, folder) != 0) folder[0] = '\0';
    host_error_to_utf8(folder, out, outsz);
}

/* Copy the quick-saves of the data folder FROM_DIR to the data folder TO_DIR, or
 * only count them.  Returns 0 if there are none.  UTF-8. */
static int import_quick(const char *from_dir, const char *to_dir, int copy, SaveImport *q)
{
    char from[HOST_PATH_MAX], to[HOST_PATH_MAX], native[HOST_PATH_MAX];
    if (snprintf(from, sizeof from, "%s/work/quick", from_dir) >= (int)sizeof from ||
        snprintf(to, sizeof to, "%s/work/quick", to_dir) >= (int)sizeof to ||
        host_path_kind(from) != HOST_PATH_DIR || save_import(from, to, 0, q) != 0)
        return 0;
    if (copy && q->good) {
        if (host_path_to_native(to, native, sizeof native)) (void)host_mkdir_p(native);
        (void)save_import(from, to, 1, q);
    }
    return 1;
}

static int setup_import(const Setup *s, const char *saves, const char *data, int copy,
                        SaveImport *r, char *msg, size_t msgsz)
{
    char own[1024], to[HOST_PATH_MAX], native[1024];
    SaveImport q;
    if (save_import(saves, data, copy, r) != 0) {
        snprintf(msg, msgsz, "%s",
                 SETUP_T("saves_unreadable", "This folder cannot be read."));
        return -1;
    }
    /* A folder Lovelock was used in also has quick-saves; they stay quick-saves. */
    snprintf(to, sizeof to, "%s", data);
    if (!s->data_fixed && host_path_to_native(data, native, sizeof native)) {
        own_data_dir(s->game, native, copy, own);
        host_error_to_utf8(own, to, sizeof to);
    }
    if (!import_quick(saves, to, copy, &q)) return 0;
    r->good += q.good;
    r->exists += q.exists;
    r->damaged += q.damaged;
    r->failed += q.failed;
    if (!r->example[0]) snprintf(r->example, sizeof r->example, "%s", q.example);
    if (q.failed_names[0]) {
        size_t n = strlen(r->failed_names);
        snprintf(r->failed_names + n, sizeof r->failed_names - n, "%s%s", n ? ", " : "",
                 q.failed_names);
    }
    return 0;
}

/* The saves in dir and dir/work/quick, as "DIR (2)".  All of it is UTF-8. */
static void setup_find_saves(const char *dir, char *list, size_t listsz, char *first,
                             size_t firstsz)
{
    char path[HOST_PATH_MAX];
    int any = 0;
    for (int quick = 0; quick < 2; quick++) {
        SaveImport r;
        size_t n = strlen(list);
        if (snprintf(path, sizeof path, "%s%s", dir, quick ?
#ifdef _WIN32
                     "\\work\\quick"
#else
                     "/work/quick"
#endif
                     : "") >= (int)sizeof path) return;
        /* Copied onto itself, every save is already there. */
        if (host_path_kind(path) != HOST_PATH_DIR ||
            save_import(path, path, 0, &r) != 0 || !r.exists) continue;
        snprintf(list + n, listsz - n, "%s%s (%d)", n ? ", " : "", path, r.exists);
        any = 1;
    }
    if (any && !first[0]) snprintf(first, firstsz, "%s", dir);
}

/* Say why only the save folder is asked for, and which saves are in the game. */
static void setup_only_saves(PageSetup *page, Setup *s, const char *game_dir)
{
    char game[HOST_PATH_MAX], cwd[1024], start[HOST_PATH_MAX] = "", why[1024];
    char found[2 * PAGE_SETUP_PATH] = "", first[HOST_PATH_MAX] = "";
    char text[PAGE_SETUP_PATH + 512], note[2 * PAGE_SETUP_PATH + 256] = "";
    s->only_saves = 1;
    snprintf(s->game, sizeof s->game, "%s", game_dir);
    /* A settings file in the game folder is not written either. */
    s->session = check_prefs_outside(game_dir, why, sizeof why) != 0;
    host_error_to_utf8(game_dir, game, sizeof game);
    snprintf(text, sizeof text, SETUP_T("why_only_data",
             "Lovelock was started in your SimEarth folder, %s.  It never writes there, "
             "so your saves need another folder."), game);
    if (s->session) {
        size_t n = strlen(text);
        snprintf(text + n, sizeof text - n, "  %s", SETUP_T("why_every_time",
                 "Your settings file is in there too, so this is asked at every start."));
    }
    if (host_getcwd_buf(cwd, sizeof cwd) == 0) host_error_to_utf8(cwd, start, sizeof start);
    if (start[0]) setup_find_saves(start, found, sizeof found, first, sizeof first);
    if (!start[0] || host_dir_in_game(game_dir, cwd) <= 0)      /* a folder below */
        setup_find_saves(game, found, sizeof found, first, sizeof first);
    if (found[0])
        snprintf(note, sizeof note, SETUP_T("old_in_game",
                 "There are saves in it, which stay there: %s.  Copy old saves can also "
                 "copy them to the folder above."), found);
    page_setup_only_saves(page, game, text, note, first);
}

static int setup_scan_saves(void *user, const char *saves, const char *data, char *msg,
                            size_t msgsz)
{
    Setup *s = (Setup *)user;
    SaveImport r;
    if (setup_import(s, saves, data, 0, &r, msg, msgsz) != 0) return 0;
    snprintf(s->known, sizeof s->known, "%s", r.failed_names);
    s->known_n = r.failed;
    int n = snprintf(msg, msgsz, SETUP_T("saves_found", "Saves to copy: %d, from %s."),
                     r.good, saves);
    if (r.example[0] && n > 0 && (size_t)n < msgsz)
        snprintf(msg + n, msgsz - (size_t)n,
                 SETUP_T("saves_skipped", "  Skipped: %d already there, %d damaged or "
                                          "unreadable (such as %s)."),
                 r.exists, r.damaged + r.failed, r.example);
    return r.good;
}

static int setup_save_prefs(const Setup *s, char *err, size_t errsz)
{
    const HostSettings *hs = &g_host_settings;
    char dir[1024];
    if (!g_error_prefs[0] || s->session) return 0;      /* this start only */
    prefs_folder(dir);
    (void)host_mkdir_p(dir);            /* safe mode makes no settings file */
    /* The game folder comes last: with it, setup counts as done. */
    if ((!s->data_fixed &&
         host_prefs_update_file(g_error_prefs, host_setting(HOST_UI_SET_SAVE_DIR)->key,
                                s->data, err, errsz) != 0))
        return -1;
    if (s->only_saves) return 0;
    if (/* An old EXE would be used instead of the one that was checked. */
        hs->saved[HOST_UI_SET_EXE] &&
        host_prefs_remove_key(g_error_prefs, host_setting(HOST_UI_SET_EXE)->key, err,
                              errsz) != 0)
        return -1;
    return host_prefs_update_file(g_error_prefs, host_setting(HOST_UI_SET_GAME_DIR)->key,
                                  s->game, err, errsz);
}

static int setup_finish(void *user, const char *game, const char *data,
                        const char *saves, char *msg, size_t msgsz)
{
    Setup *s = (Setup *)user;
    char err[1200] = "";
    if (setup_folder(game, s->game, msg, msgsz) != 0) return 0;
    if (!s->data_fixed) {
        if (!*data) {
            snprintf(msg, msgsz, "%s", SETUP_T("no_data", "Choose a folder for saves."));
            return 0;
        }
        if (setup_folder(data, s->data, msg, msgsz) != 0) return 0;
        if (host_dir_in_game(s->data, s->game) > 0) {
            snprintf(msg, msgsz, "%s", SETUP_T("data_in_game",
                     "Lovelock keeps your SimEarth folder unchanged.  Choose another "
                     "folder for saves."));
            return 0;
        }
        if (!host_dir_writable(s->data)) {
            snprintf(msg, msgsz, SETUP_T("data_unwritable",
                     "Lovelock cannot write to %s.  Choose another folder for saves."),
                     data);
            return 0;
        }
    }
    if (*saves) {
        SaveImport r;
        if (setup_import(s, saves, data, 1, &r, msg, msgsz) != 0) return 0;
        fprintf(stderr, "[SETUP] copied %d saves\n", r.good);
        s->copied += r.good;
        /* Say it once; what the page announced before is left out silently. */
        if (r.failed != s->known_n || strcmp(r.failed_names, s->known)) {
            snprintf(s->known, sizeof s->known, "%s", r.failed_names);
            s->known_n = r.failed;
            if (r.failed) {
                snprintf(msg, msgsz, SETUP_T("copy_failed",
                         "Not copied: %s.  Press Start SimEarth again to go on without."),
                         r.failed_names);
                return 0;
            }
        }
    }
    s->tried = 1;
    if (setup_save_prefs(s, err, sizeof err) != 0) {
        host_error_to_utf8(err, msg, msgsz);
        return 0;
    }
    return 1;
}

/* A dropped file stands for its folder, so SIMEARTH.EXE works too.  Only a save
 * on the page for saves stands for itself. */
static void setup_drop(void *user, const char *path)
{
    char folder[PAGE_SETUP_PATH + 8];
    snprintf(folder, sizeof folder, "%s", path);
    size_t len = strlen(path);
    int save = ((PageSetup *)user)->screen && len > 4 &&
               host_str_eq_ci(path + len - 4, ".pla");
    if (!save && host_path_kind(path) != HOST_PATH_DIR) {
        size_t n = strlen(folder);
        while (n > 0 && folder[n - 1] != '/' && folder[n - 1] != '\\') n--;
        if (n > 1 && folder[n - 2] != ':') n--;         /* keep "/" and "C:\" */
        folder[n] = '\0';
    }
    page_setup_drop((PageSetup *)user, folder);
}

/* Use what setup chose as if it had been in the settings file. */
static void setup_use(HostUiSettingId id, const char *text)
{
    HostSettings *hs = &g_host_settings;
    snprintf(hs->prefs_text[id], sizeof hs->prefs_text[id], "%s", text);
    hs->saved[id] = g_error_prefs[0] != 0;
    hs->prefs[id] = (HostSettingValue){ 0, hs->prefs_text[id], HOST_UI_SRC_PREFS };
    hs->value[id] = hs->prefs[id];
}

/* Ask for the game folder, or if only_for names it, just for a save folder.
 * data_dir is the save folder if the command line or environment fixed it, else
 * NULL.  Returns 1 with the settings changed, 0 if the player left, -1 if this run
 * cannot ask. */
static int setup_run(const char *exe, const char *data_dir, const char *only_for)
{
    static HostPages pages;
    static PageSetup page;
    static Setup s;
    PageSetupHost host = { &s, setup_choose, setup_check, setup_suggest_data,
                           setup_scan_saves, setup_finish, ui_host_ui_log };
    char prefs[HOST_PATH_MAX], data[HOST_PATH_MAX] = "";
    if (!preboot_available()) return -1;
    preboot_work_dir();
    memset(&s, 0, sizeof s);
    s.exe = exe;
    s.data_fixed = data_dir != NULL;
    if (data_dir) {
        snprintf(s.data, sizeof s.data, "%s", data_dir);
        host_error_to_utf8(data_dir, data, sizeof data);
    }
    host_error_to_utf8(g_error_prefs, prefs, sizeof prefs);
    preboot_pages_init(&pages);
    if (page_setup_init(&page, &host, &pages, prefs, data_dir ? data : NULL,
                        data_dir ? SETUP_T("data_fixed", "Set by --data-dir or the "
                                           "environment.") : NULL) != 0)
        return -1;
    if (only_for) setup_only_saves(&page, &s, only_for);
    page_setup_open(&page);
    preboot_set_tick(page_setup_tick, &page);
    preboot_set_drop(setup_drop, &page);
    PrebootResult r = preboot_run(&pages, "Lovelock");
    preboot_set_tick(NULL, NULL);
    preboot_set_drop(NULL, NULL);
    if (r == PREBOOT_UNAVAILABLE) return -1;
    if (!page.done) {
        if (s.copied)
            fprintf(stderr, "setup was closed; saves already copied to '%s': %d\n",
                    s.data, s.copied);
        else
            fprintf(stderr, "setup was closed; %s\n",
                    s.tried ? "not all settings were saved" : "nothing was changed");
        return 0;
    }
    if (!s.data_fixed) setup_use(HOST_UI_SET_SAVE_DIR, s.data);
    if (s.session) g_host_settings.saved[HOST_UI_SET_SAVE_DIR] = 0;
    if (s.only_saves) return 1;
    setup_use(HOST_UI_SET_GAME_DIR, s.game);
    if (g_host_settings.value[HOST_UI_SET_EXE].source == HOST_UI_SRC_PREFS) {
        memset(&g_host_settings.prefs[HOST_UI_SET_EXE], 0, sizeof(HostSettingValue));
        g_host_settings.saved[HOST_UI_SET_EXE] = 0;
        g_host_settings.value[HOST_UI_SET_EXE] = (HostSettingValue){ 0, "",
                                                      HOST_UI_SRC_DEFAULT };
    }
    return 1;
}

/* Make data_dir absolute, create it and start its log.  Returns 0, or -1 with the
 * error recorded. */
static int data_dir_prepare(char data_dir[1024])
{
    char data_abs[1024], logs_dir[1100];
    if (host_make_abs(data_dir, data_abs, sizeof data_abs) != 0) {
        host_error_print_native(HOST_ERR_DATA_DIR, data_dir, native_text(host_text("error.cause.data_dir", "cannot resolve --data-dir '%s'\n")), data_dir);
        return -1;
    }
    snprintf(data_dir, 1024, "%s", data_abs);
    if (host_mkdir_p(data_dir) != 0) {
        host_error_print_native(HOST_ERR_DATA_DIR, data_dir, native_text(host_text("error.cause.data_dir_create", "cannot create data directory '%s'\n")), data_dir);
        return -1;
    }
    snprintf(logs_dir, sizeof logs_dir, "%s/logs", data_dir);
    (void)host_mkdir_p(logs_dir);
    snprintf(g_host_log_path, sizeof g_host_log_path, "%s/lovelock.log", logs_dir);
    return 0;
}

/* A desktop starts programs in any folder, so everything that prefs_path does not
 * say itself is named.  Paths are in the system code page; "" leaves one out. */
static void ui_file_assoc_init(const char *prefs, const char *data_dir,
                               const char *game_dir)
{
    static char path[3][HOST_PATH_MAX];
    const char *from[3] = { prefs, data_dir, game_dir };
    for (int i = 0; i < 3; i++)
        if (!host_path_from_native(from[i], path[i], sizeof path[i])) return;
    FileAssocCommand c = { NULL, path[0], path[1], path[2] };
    file_assoc_use_desktop(&c);
}

/* ---- --export-saves and --import-saves (docs/SAVE_BUNDLES.md) ------------- */

static SaveBundleCli g_bundle_cli;
static const char *g_bundle_planets[SAVE_BUNDLE_MAX];

/* Options are used up here, before the current folder can change.  Returns 1 for one
 * of ours, 0 for another option, or -1 after a message. */
static int bundle_arg(int argc, char **argv, int *i)
{
    static const char *const takes[] = { "--export-saves", "--import-saves", "--planet",
                                         "--if-exists" };
    static const char *const modes[] = { "keep-both", "skip", "replace" };
    static char file[HOST_PATH_MAX];
    SaveBundleCli *c = &g_bundle_cli;
    const char *arg = argv[*i], *iv = NULL;
    int k = 0;
    if (!strcmp(arg, "--with-backups")) return c->with_backups = 1;
    if (!strcmp(arg, "--dry-run")) return c->dry_run = 1;
    while (k < 4 && !host_opt_match(arg, takes[k], &iv)) k++;
    if (k == 4) return 0;
    if (!iv && *i + 1 < argc) iv = argv[++*i];
    if (!iv || !*iv) {
        fprintf(stderr, "%s requires a value\n", takes[k]);
        return -1;
    }
    char *utf8 = (char *)malloc(HOST_PATH_MAX);     /* kept until the program ends */
    if (!utf8 || !host_path_from_native(iv, utf8, HOST_PATH_MAX)) {
        fprintf(stderr, "%s: cannot use '%s'\n", takes[k], iv);
        return -1;
    }
    if (k == 2) {
        if (c->planets == SAVE_BUNDLE_MAX) {
            fprintf(stderr, "--planet: at most %d\n", SAVE_BUNDLE_MAX);
            return -1;
        }
        g_bundle_planets[c->planets++] = utf8;
        return 1;
    }
    if (k == 3) {
        for (int m = 0; m < SAVE_BUNDLE_CHOICES; m++)
            if (!strcmp(iv, modes[m])) { c->taken = m; return 1; }
        fprintf(stderr, "--if-exists: use keep-both, skip or replace, not '%s'\n", iv);
        return -1;
    }
    if (c->export_to || c->import_from) {
        fprintf(stderr, "use --export-saves or --import-saves once\n");
        return -1;
    }
    if (!host_path_abs(utf8, file, sizeof file)) {
        fprintf(stderr, "%s: cannot use '%s'\n", takes[k], iv);
        return -1;
    }
    if (k == 0) c->export_to = file;
    else c->import_from = file;
    return 1;
}

/* Take our options out of argv.  Returns 1 if there are any, or -1 for bad ones. */
static int bundle_args(int *argc, char **argv)
{
    SaveBundleCli *c = &g_bundle_cli;
    int n = 1, any = 0;
    c->taken = -1;
    c->planet = g_bundle_planets;
    for (int i = 1; i < *argc; i++) {
        int from = i, mine = bundle_arg(*argc, argv, &i);
        if (mine < 0) return -1;
        any |= mine;
        if (mine) continue;
        argv[n++] = argv[from];
        if ((host_settings_arg_takes_value(argv[from]) || !strcmp(argv[from], "--prefs") ||
             !strcmp(argv[from], "--data-dir")) && i + 1 < *argc) argv[n++] = argv[++i];
    }
    *argc = n;
    argv[n] = NULL;
    if (!any) return 0;
    if (!c->export_to && !c->import_from) {
        fprintf(stderr, "error: this option needs --export-saves or --import-saves\n");
        return -1;
    }
    if (c->export_to ? c->taken >= 0 : c->planets || c->with_backups) {
        fprintf(stderr, "error: %s\n", c->export_to ?
                "--if-exists is for --import-saves" :
                "--planet and --with-backups are for --export-saves");
        return -1;
    }
    return 1;
}

int main(int argc, char **argv)
{
#ifdef __WIIU__
    /* The SD card is the only writable storage available to a WUHB homebrew
     * app; mount it before any path probing. */
    (void)WHBMountSdCard();
#endif
#ifdef LOVELOCK_MAC_APP
    (void)mac_app_enter_data_dir();
#endif
#ifndef __WIIU__
    /* Before --open, which takes every planet file: --planet may name one too. */
    int bundle_only = bundle_args(&argc, argv);
    if (bundle_only < 0) return 2;
#endif
    /* First, so that Restart game does not open the file again. */
    static char open_path[HOST_PATH_MAX];
    if (open_request_take_args(&argc, argv, open_path, sizeof open_path) != 0) {
        fprintf(stderr, "--open requires a file argument\n");
        return 2;
    }
    g_restart_argc = argc;
    g_restart_argv = argv;
    parse_wheel_script();
    if (host_getcwd_buf(g_restart_cwd, sizeof g_restart_cwd) != 0)
        g_restart_cwd[0] = '\0';
    host_settings_save_env();

    HostSettings *hs = &g_host_settings;
    struct {
        char prefs_path[1024];
        int prefs_set;
        char data_dir[1024];
        int data_dir_set;
    } cli;
    memset(&cli, 0, sizeof cli);

    /* Early pass: help/version must exit 0 without needing game files, and
     * --prefs and --safe-mode must be known before loading the host prefs file,
     * which safe mode survives even if it is broken.  Skip option
     * values so e.g. "--game-dir --help" is not mistaken for --help. */
    int show_help = 0, show_version = 0;
    const char *language = getenv("SIMEARTH_LANGUAGE");     /* for the first messages */
    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        const char *iv = NULL;
        if (!strcmp(arg, "--help") || !strcmp(arg, "-h")) { show_help = 1; continue; }
        if (!strcmp(arg, "--version") || !strcmp(arg, "-V")) { show_version = 1; continue; }
        if (!strcmp(arg, g_safe_mode_arg)) {
            hs->safe_mode = 1;
            argv[i] = g_safe_mode_arg;
            continue;
        }
        if (host_opt_match(arg, "--prefs", &iv)) {
            if (iv) {
                snprintf(cli.prefs_path, sizeof cli.prefs_path, "%s", iv);
                cli.prefs_set = 1;
            } else if (i + 1 < argc) {
                snprintf(cli.prefs_path, sizeof cli.prefs_path, "%s", argv[++i]);
                cli.prefs_set = 1;
            }
            continue;
        }
        if (host_opt_match(arg, "--language", &iv)) {
            if (iv) language = iv;
            else if (i + 1 < argc) language = argv[++i];
            continue;
        }
        if (host_opt_match(arg, "--data-dir", &iv)) {
            if (iv) {
                snprintf(cli.data_dir, sizeof cli.data_dir, "%s", iv);
                cli.data_dir_set = 1;
            } else if (i + 1 < argc) {
                snprintf(cli.data_dir, sizeof cli.data_dir, "%s", argv[++i]);
                cli.data_dir_set = 1;
            }
            continue;
        }
        if (host_settings_arg_takes_value(arg) && i + 1 < argc) i++;
    }
    if (show_help) {
        host_settings_print_help(stdout, SIMEARTH_VERSION);
        return 0;
    }
    if (show_version) {
        printf("Lovelock %s\n", SIMEARTH_VERSION);
        return 0;
    }

    char data_dir[1024];
    data_dir[0] = '\0';
    int data_dir_set = 0;
    HostUiSource data_source = HOST_UI_SRC_DEFAULT;
#ifdef __WIIU__
    /* Minimal Wii U layout: keep saves/prefs/work on the SD card (or the
     * title's persistent save mount when no SD card is present).  A WUHB's
     * /vol/content is read-only, so the process cwd must move to writable
     * storage before boot; an explicit --data-dir/RECOMPLAUNCHER_DATA still
     * wins. */
    {
        const char *env_data_wiiu = getenv("RECOMPLAUNCHER_DATA");
        if (!env_data_wiiu || !*env_data_wiiu)
            env_data_wiiu = getenv("LOVELOCK_DATA");
        if (!env_data_wiiu || !*env_data_wiiu) {
            static const char *const cands[] = {
                "/vol/external01/wiiu/apps/lovelock",
                "/vol/save",
                "work/data",
            };
            for (size_t ci = 0; ci < sizeof cands / sizeof cands[0]; ci++) {
                if (host_dir_writable(cands[ci])) {
                    snprintf(data_dir, sizeof data_dir, "%s", cands[ci]);
                    data_dir_set = 1;
                    break;
                }
            }
        }
    }
#endif
    host_text_set_language(language);   /* until the settings are read */
    if (cli.data_dir_set) {
        if (!cli.data_dir[0]) {
            fprintf(stderr, "--data-dir requires a directory argument\n");
            return 2;
        }
        snprintf(data_dir, sizeof data_dir, "%s", cli.data_dir);
        data_dir_set = 1;
        data_source = HOST_UI_SRC_CLI;
    } else {
        const char *env_data = getenv("RECOMPLAUNCHER_DATA");
        if (!env_data || !*env_data) env_data = getenv("LOVELOCK_DATA");
        if (env_data && *env_data) {
            if (strlen(env_data) >= sizeof data_dir) {
                host_error_print_native(HOST_ERR_DATA_DIR, NULL, "%s\n",
                    native_text(host_text("error.cause.data_dir_long", "data directory path is too long")));
                return startup_error(2);
            }
            snprintf(data_dir, sizeof data_dir, "%s", env_data);
            data_dir_set = 1;
            data_source = HOST_UI_SRC_ENV;
        }
    }
    if (data_dir_set && data_dir_prepare(data_dir) != 0) return startup_error(2);

    char prefs_path[1024];
    prefs_path[0] = '\0';
    if (cli.prefs_set) {
        snprintf(prefs_path, sizeof prefs_path, "%s", cli.prefs_path);
    } else {
        const char *env_prefs = getenv("SIMEARTH_PREFS");
        if (env_prefs) snprintf(prefs_path, sizeof prefs_path, "%s", env_prefs);
        else if (data_dir_set) snprintf(prefs_path, sizeof prefs_path, "%s/host.ini", data_dir);
        else {
            host_default_prefs_path(prefs_path, sizeof prefs_path);
            g_prefs_default = 1;
        }
    }
    if (prefs_path[0]) {
        char prefs_abs[1024];
        if (host_make_abs(prefs_path, prefs_abs, sizeof prefs_abs) == 0)
            snprintf(prefs_path, sizeof prefs_path, "%s", prefs_abs);
        /* Remove temporary files of a crash while saving the settings. */
        char dir[1024];
        snprintf(dir, sizeof dir, "%s", prefs_path);
        size_t n = strlen(dir);
        while (n > 0 && dir[n - 1] != '/' && dir[n - 1] != '\\') n--;
        dir[n] = '\0';
        char dir_utf8[HOST_PATH_MAX];
        if (host_path_from_native(n ? dir : ".", dir_utf8, sizeof dir_utf8))
            (void)save_txn_sweep_stale(dir_utf8);
    }
    if (hs->safe_mode)
        fprintf(stderr, "safe mode: using neutral settings; press Ctrl+F9 in the "
                "game to reset the saved ones\n");
    else
        host_write_default_prefs(prefs_path);
    g_error_prefs = prefs_path;
    if (host_settings_load_prefs(hs, prefs_path) != 0) {
        const char *why = hs->problem;
        if (!strncmp(why, "error: ", 7)) why += 7;
        host_error_report_native(HOST_ERR_PREFS, prefs_path, "%s", why);
        return startup_error(2);
    }

    /* Strict CLI pass: invalid options/values fail clearly before boot. */
    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        const char *iv = NULL;
        if (!strcmp(arg, "--help") || !strcmp(arg, "-h") ||
            !strcmp(arg, "--version") || !strcmp(arg, "-V") ||
            arg == g_safe_mode_arg)
            continue;
        int parsed = host_settings_parse_arg(hs, argc, argv, &i);
        if (parsed < 0) return 2;
        if (parsed) continue;
        if (host_opt_match(arg, "--prefs", &iv)) {
            if (!iv) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "--prefs requires a file argument\n");
                    return 2;
                }
                iv = argv[++i];
            }
            if (!*iv) {
                fprintf(stderr, "--prefs requires a file argument\n");
                return 2;
            }
        } else {
            fprintf(stderr, "error: unknown option '%s' (try --help)\n", arg);
            return 2;
        }
    }

    if (hs->cli[HOST_UI_SET_GAME_DIR].source && !*hs->cli[HOST_UI_SET_GAME_DIR].text) {
        fprintf(stderr, "game directory is empty; pass --game-dir <dir> or set SIMEARTH_DIR\n");
        return 2;
    }
    /* Merge before exporting: afterwards our own exports would look like
     * variables set by the user. */
    if (host_settings_resolve(hs) != 0) {
        host_error_report_native(HOST_ERR_ENVIRONMENT, NULL, "%s", hs->problem);
        return startup_error(2);
    }
    if (host_settings_export_env(hs) != 0) return 2;
    const HostSettingValue *val = hs->value;
    ui_language_update(val[HOST_UI_SET_LANGUAGE].i);

    char instance[64];
    ui_instance_name(instance, sizeof instance);
    open_request_enable(val[HOST_UI_SET_OPEN_FILES].i);
    if (open_path[0]) {
        if (open_request_enabled() && !hs->safe_mode &&
            open_handoff_send(instance, open_path)) {
            printf("The Lovelock that is already running opens '%s'.\n", open_path);
            return 0;
        }
        (void)open_request_submit(open_path, OPEN_FROM_COMMAND_LINE);
    }
    ui_speech_start();

    const char *game_dir = val[HOST_UI_SET_GAME_DIR].text;
    if (val[HOST_UI_SET_GAME_DIR].source == HOST_UI_SRC_DEFAULT) {
        const char *exe = val[HOST_UI_SET_EXE].source ? val[HOST_UI_SET_EXE].text : NULL;
        char found[1200], exe_abs[1024];
        game_dir = host_builtin_game_dir();
#ifndef __WIIU__
        /* The current folder counts only if the game is there. */
        if (game_dir && !(exe && host_path_kind(exe) == HOST_PATH_FILE) &&
            host_find_file_ci(game_dir, "SIMEARTH.EXE", found, sizeof found) != 0)
            game_dir = NULL;
        /* First start: nothing says where the game is. */
        if (!game_dir) {
            if (val[HOST_UI_SET_EXE].source != HOST_UI_SRC_CLI ||
                host_make_abs(exe, exe_abs, sizeof exe_abs) != 0) exe = NULL;
            int rc = setup_run(exe ? exe_abs : NULL, data_dir_set ? data_dir : NULL, NULL);
            if (rc == 0) return 0;
            if (rc == 1) game_dir = val[HOST_UI_SET_GAME_DIR].text;
        }
#else
        (void)exe; (void)found; (void)exe_abs;
#endif
    }
    if (!game_dir || !*game_dir) {
        host_error_print_native(HOST_ERR_GAME_EXE_MISSING, NULL,
                         "%s\n", native_text(host_text("error.cause.no_game_dir",
                         "no game folder is set; use --game-dir <dir>, SIMEARTH_DIR or "
                         "game_dir in the host prefs file")));
        return startup_error(1);
    }
    char game_dir_abs[1024];
    if (host_make_abs(game_dir, game_dir_abs, sizeof game_dir_abs) != 0) {
        host_error_print_native(HOST_ERR_GAME_EXE_MISSING, game_dir, native_text(host_text("error.cause.game_dir", "cannot resolve game directory '%s'\n")), game_dir);
        return startup_error(2);
    }
#ifndef __WIIU__
    /* Without a save folder everything is written to the current folder, which must
     * not be the game's.  A run that cannot ask still does, because tests and
     * scripts must never wait. */
    if (!data_dir_set && val[HOST_UI_SET_SAVE_DIR].source == HOST_UI_SRC_DEFAULT &&
        preboot_available()) {
        char exe_path[1200], cwd[1024];
        int inside = host_dir_in_game(".", game_dir_abs) > 0;
        if (!val[HOST_UI_SET_EXE].source &&
            host_find_file_ci(game_dir_abs, "SIMEARTH.EXE", exe_path,
                              sizeof exe_path) != 0) {
            /* The error page comes up and offers another game folder, which may well
             * be this one.  The crash report must not be written to it. */
            if ((inside || host_find_file_ci(".", "SIMEARTH.EXE", exe_path,
                                             sizeof exe_path) == 0) &&
                host_getcwd_buf(cwd, sizeof cwd) == 0 &&
                default_save_dir(cwd, data_dir) == 0) {
                if (data_dir_prepare(data_dir) != 0) return startup_error(2);
                data_dir_set = 1;
            }
        } else if (inside) {
            int rc = setup_run(NULL, NULL, game_dir_abs);
            if (rc == 0) return 0;
            if (rc < 0) {
                host_error_print_native(HOST_ERR_DISPLAY, NULL,
                    "%s\n", native_text(host_text("error.cause.in_game_dir",
                    "Lovelock was started in the game folder, where nothing is saved, and "
                    "could not ask for a save folder; use --data-dir <dir> or save_dir in "
                    "the host prefs file")));
                return startup_error(2);
            }
        }
    }
#endif
    /* A save folder from the prefs file moves the planets only.  The rest must stay on
     * this computer, because that folder can be synced (docs/CLOUD_SAVES.md). */
    static char save_notice[2 * HOST_PATH_MAX + 300];
    const char *planet_dir = NULL;      /* NULL: with everything else */
    static char saves_utf8[HOST_PATH_MAX], data_utf8[HOST_PATH_MAX];
    if (!data_dir_set && val[HOST_UI_SET_SAVE_DIR].source == HOST_UI_SRC_PREFS) {
        data_source = HOST_UI_SRC_PREFS;
        if (host_make_abs(val[HOST_UI_SET_SAVE_DIR].text, g_save_dir,
                          sizeof g_save_dir) != 0)
            snprintf(g_save_dir, sizeof g_save_dir, "%s", val[HOST_UI_SET_SAVE_DIR].text);
        snprintf(g_save_game, sizeof g_save_game, "%s", game_dir_abs);
        const char *why = save_dir_problem(g_save_dir, game_dir_abs);
        char saved[HOST_PATH_MAX];
        host_error_to_utf8(g_save_dir, saved, sizeof saved);
        if (!why || hs->safe_mode)
            own_data_dir(game_dir_abs, why ? "" : g_save_dir, 1, data_dir);
        if (why && data_dir[0]) {
            /* F9 then shows this folder, marked as for this session. */
            data_source = HOST_UI_SRC_DEFAULT;
            char used[HOST_PATH_MAX];
            host_error_to_utf8(data_dir, used, sizeof used);
            snprintf(save_notice, sizeof save_notice,
                     host_text("error.cause.save_folder_safe",
                     "the save folder '%s' cannot be used: %s.  Until you close the "
                     "game, planets are saved in '%s'"), saved, why, used);
            fprintf(stderr, "safe mode: %s\n", save_notice);
        } else if (why) {
            host_error_print(HOST_ERR_SAVE_FOLDER, saved,
                             host_text("error.cause.save_folder",
                             "the save folder '%s' cannot be used: %s\n"), saved, why);
            return startup_error(2);
        }
        if (data_dir_prepare(data_dir) != 0) return startup_error(2);
        data_dir_set = 1;
        if (!why) {
            if (!save_dir_set_player(saved)) return startup_error(2);
            planet_dir = g_save_dir;
            snprintf(saves_utf8, sizeof saves_utf8, "%s", saved);
            host_error_to_utf8(data_dir, data_utf8, sizeof data_utf8);
            /* The slots must not seem empty after this setting is first used: 0.7.0
             * kept them in the Save folder, and without one they are in the current
             * folder.  Bring them along once. */
            char quick[HOST_PATH_MAX];
            if (snprintf(quick, sizeof quick, "%s/work/quick", data_utf8) <
                    (int)sizeof quick && host_path_kind(quick) == HOST_PATH_ABSENT) {
                const char *from[2] = { saved, host_dir_in_game(".", game_dir_abs) ?
                                               NULL : "." };
                for (int i = 0; i < 2; i++) {
                    SaveImport q;
                    if (from[i] && import_quick(from[i], data_utf8, 1, &q) && q.good)
                        fprintf(stderr, "copied %d quick-saves from '%s' to '%s'\n",
                                q.good, from[i], data_utf8);
                }
            }
        }
    }
    hs->value[HOST_UI_SET_SAVE_DIR] =
        (HostSettingValue){ 0, planet_dir ? planet_dir : data_dir, data_source };

#ifndef __WIIU__
    if (bundle_only) {
        char game[HOST_PATH_MAX];
        host_error_to_utf8(game_dir_abs, game, sizeof game);
        if (data_dir_set && host_chdir(data_dir) != 0) {
            fprintf(stderr, "cannot enter data directory '%s'\n", data_dir);
            return 1;
        }
        return save_bundle_cli(&g_bundle_cli, game);
    }
#endif

    int sound = val[HOST_UI_SET_SOUND].i;
    sim_set_config_sound_policy(sound < HOST_SOUND_FORCE ? sound : HOST_SOUND_FORCE,
                                g_sound_letters[sound]);
    g_host_screenshot_format = (ScreenshotFormat)val[HOST_UI_SET_SCREENSHOT_FORMAT].i;
    g_host_scale_mode = (enum HostScaleMode)val[HOST_UI_SET_SCALE].i;
    g_host_fullscreen_start = val[HOST_UI_SET_FULLSCREEN].i;
#ifndef __WIIU__
    g_present_cfg.filter = (HostFilter)val[HOST_UI_SET_DISPLAY_FILTER].i;
    g_present_cfg.aspect = (HostAspect)val[HOST_UI_SET_DISPLAY_ASPECT].i;
    g_present_cfg.fit = (HostFit)val[HOST_UI_SET_DISPLAY_SCALING].i;
    g_present_cfg.palette = val[HOST_UI_SET_PALETTE].i;
    g_present_cfg.scanlines = val[HOST_UI_SET_CRT_SCANLINES].i;
    g_present_cfg.mask = val[HOST_UI_SET_CRT_MASK].i;
    g_present_cfg.softness = val[HOST_UI_SET_CRT_SOFTNESS].i;
    g_present_cfg.curvature = val[HOST_UI_SET_CRT_CURVATURE].i;
    g_present_cfg.vignette = val[HOST_UI_SET_CRT_VIGNETTE].i;
    g_present_cfg.brightness = val[HOST_UI_SET_BRIGHTNESS].i;
    g_present_cfg.gamma = val[HOST_UI_SET_GAMMA].i;
#endif
    guest_wheel_set_enabled(val[HOST_UI_SET_MOUSE_WHEEL].i);
    pointer_motion_configure(&g_pointer_motion, val[HOST_UI_SET_POINTER_SPEED].i,
                             val[HOST_UI_SET_POINTER_ACCELERATION].i);
    g_pointer_aid_cfg.halo = val[HOST_UI_SET_POINTER_HALO].i;
    g_pointer_aid_cfg.size = val[HOST_UI_SET_POINTER_SIZE].i;
    /* Real host keyboard remap: CLI > existing SIMEARTH_KEYMAP > prefs.
     * Scripted SIMEARTH_KEYS/SIMEARTH_KEY_SCRIPT AX words bypass this map. */
    keymap_init(&g_host_keymap);
    const char *keymap_path = val[HOST_UI_SET_KEYMAP].text;
    if (!*keymap_path) keymap_path = NULL;
    if (keymap_path) {
        char km_err[512];
        km_err[0] = '\0';
        if (keymap_load_file(keymap_path, &g_host_keymap,
                             km_err, sizeof km_err) != 0) {
            host_error_print_native(HOST_ERR_KEYMAP, keymap_path, "error: %s\n",
                             km_err[0] ? km_err :
                             native_text(host_text("settings.error.keymap",
                                                   "invalid keymap file")));
            return startup_error(2);
        }
    }

    /* Opt-in enhancement layer.  Invalid specs fail clearly before any
     * runtime/guest init. */
    const char *enhance = val[HOST_UI_SET_ENHANCE].text;
    if (strlen(enhance) >= host_setting(HOST_UI_SET_ENHANCE)->max_text) {
        fprintf(stderr, "SIMEARTH_ENHANCE is too long\n");
        return 2;
    }
    if (enhancements_configure(enhance) != 0) {
        fprintf(stderr, "invalid enhancement configuration: %s\n",
                enhancements_last_error());
        if (val[HOST_UI_SET_ENHANCE].source == HOST_UI_SRC_ENV)
            host_error_report_native(HOST_ERR_ENVIRONMENT, NULL, "SIMEARTH_ENHANCE: %s",
                              enhancements_last_error());
        return startup_error(2);
    }
    char scale_name[16], sound_buf[2];
    host_setting_format(host_setting(HOST_UI_SET_SCALE), g_host_scale_mode, NULL,
                        scale_name, sizeof scale_name);
    const char *sound_name = host_sound_name(sound, sound_buf);
    if (trace_enabled()) {
        const char *ev = getenv("SIMEARTH_VOLUME");
        const char *em = getenv("SIMEARTH_MUTE");
        const char *eb = getenv("SIMEARTH_SAVE_BACKUPS");
        trace_log("[HOST] prefs=%s scale=%s fullscreen=%d "
                  "volume=%s mute=%s save_backups=%s\n",
                  prefs_path[0] ? prefs_path : "-",
                  scale_name, g_host_fullscreen_start,
                  ev ? ev : "unset", em ? em : "unset",
                  eb ? eb : "unset");
        if (planet_dir)
            trace_log("[HOST] save_dir=%s data_dir=%s\n", saves_utf8, data_utf8);
        if (hs->safe_mode)
            trace_log("[HOST] safe_mode=1 prefs_problems=%d\n",
                      hs->prefs_problems);
        trace_log("[HOST] sound=%s\n", sound_name);
        for (int id = HOST_UI_SET_DISPLAY_FILTER;
             id <= HOST_UI_SET_REDUCE_MOTION; id++) {
            const HostSetting *s = host_setting(id);
            char now[16];
            if (val[id].source != HOST_UI_SRC_DEFAULT)
                trace_log("[HOST] %s=%s source=%s\n", s->key,
                          host_setting_format(s, val[id].i, NULL, now, sizeof now),
                          host_ui_source_name(val[id].source));
        }
        trace_log("[HOST] screenshot_format=%s source=%s\n",
                  screenshot_format_name(g_host_screenshot_format),
                  host_ui_source_name(val[HOST_UI_SET_SCREENSHOT_FORMAT].source));
        if (!guest_wheel_enabled())
            trace_log("[HOST] mouse_wheel=off source=%s\n",
                      host_ui_source_name(val[HOST_UI_SET_MOUSE_WHEEL].source));
        for (int id = HOST_UI_SET_POINTER_SPEED; id <= HOST_UI_SET_POINTER_SIZE; id++)
            if (val[id].source != HOST_UI_SRC_DEFAULT)
                trace_log("[HOST] %s=%d source=%s\n", host_setting(id)->key,
                          val[id].i, host_ui_source_name(val[id].source));
        trace_log("[HOST] keymap=%s entries=%d\n",
                  keymap_path ? keymap_path : "-", g_host_keymap.count);
    }
    host_log_line("Lovelock %s starting: game_dir=%s data_dir=%s save_dir=%s\n",
                  SIMEARTH_VERSION, game_dir,
                  data_dir_set ? data_dir : "-", planet_dir ? planet_dir : "-");
    if (hs->safe_mode)
        host_log_line("Lovelock %s safe mode: %d problems in prefs=%s\n",
                      SIMEARTH_VERSION, hs->prefs_problems,
                      prefs_path[0] ? prefs_path : "-");

    game_dir = game_dir_abs;
    /* The setup program's --play always passes <data>/build/game. */
    if (data_dir_set && val[HOST_UI_SET_GAME_DIR].source == HOST_UI_SRC_CLI) {
        char copy[1100], copy_abs[1100];
        snprintf(copy, sizeof copy, "%s/build/game", data_dir);
        g_error_from_setup = host_make_abs(copy, copy_abs, sizeof copy_abs) == 0 &&
                             !strcmp(copy_abs, game_dir);
    }

    const char *exe_arg = val[HOST_UI_SET_EXE].source ?
        val[HOST_UI_SET_EXE].text : NULL;
    char exe_arg_abs[1024];
    if (exe_arg) {
        if (host_make_abs(exe_arg, exe_arg_abs, sizeof exe_arg_abs) != 0) {
            host_error_print_native(HOST_ERR_GAME_EXE_MISSING, exe_arg, native_text(host_text("error.cause.exe", "cannot resolve executable path '%s'\n")), exe_arg);
            return startup_error(2);
        }
        exe_arg = exe_arg_abs;
    }
    char exe_path[1024];
    int path_n;
    if (exe_arg) {
        path_n = snprintf(exe_path, sizeof exe_path, "%s", exe_arg);
    } else {
        char found_exe[1024];
        if (host_find_file_ci(game_dir, "SIMEARTH.EXE", found_exe, sizeof found_exe) == 0) {
            path_n = snprintf(exe_path, sizeof exe_path, "%s", found_exe);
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
    }
    if (path_n < 0 || (size_t)path_n >= sizeof exe_path) {
        host_error_print_native(HOST_ERR_GAME_EXE_MISSING, NULL, native_text(host_text("error.cause.path_long",
                "game directory or executable path is too long (max %u chars)\n")),
                (unsigned)(sizeof exe_path - 1));
        return startup_error(2);
    }
    /* The runtime takes UTF-8; everything up to here is in the system code page. */
    static char game_dir_utf8[HOST_PATH_MAX], exe_utf8[HOST_PATH_MAX];
    if (!host_path_from_native(game_dir, game_dir_utf8, sizeof game_dir_utf8) ||
        !host_path_from_native(exe_path, exe_utf8, sizeof exe_utf8)) {
        host_error_print_native(HOST_ERR_GAME_EXE_MISSING, game_dir,
                         native_text(host_text("error.cause.game_dir_use", "cannot use the game directory '%s'\n")), game_dir);
        return startup_error(2);
    }
    if (data_dir_set && host_chdir(data_dir) != 0) {
        host_error_print_native(HOST_ERR_DATA_DIR, data_dir, native_text(host_text("error.cause.data_dir_enter", "cannot enter data directory '%s'\n")), data_dir);
        return startup_error(2);
    }
#ifdef __WIIU__
    host_log_line("Lovelock %s Wii U boot: data_dir=%s game_dir=%s\n",
                  SIMEARTH_VERSION, data_dir_set ? data_dir : "(cwd)", game_dir);
#endif
    const char *wd = getenv("SIMEARTH_WATCHDOG");
    if (wd) g_watchdog_secs = atoi(wd);
    char hold_err[160];
    if (script_clock_parse(&g_script, getenv("SIMEARTH_SCRIPT_HOLDS"), hold_err,
                           sizeof hold_err) < 0) {
        fprintf(stderr, "%s\n", hold_err);
        return 2;
    }
    if (g_script.count) runtime_set_input_poll_hook(script_hold_poll);
    const char *sm = getenv("SIMEARTH_SNAP_MS");
    if (sm) g_snap_ms = atoi(sm);
    parse_virtual_script();
    runtime_vclock_init();

    /* Crash reporting: bounded console tee + host fault guard + metadata.
     * Installed before guest image/resource validation so fatal validation
     * failures also have captured console output in the report. */
    char crash_settings[1024];
    {
        const char *cv = getenv("SIMEARTH_VOLUME");
        const char *cm = getenv("SIMEARTH_MUTE");
        const char *cb = getenv("SIMEARTH_SAVE_BACKUPS");
        snprintf(crash_settings, sizeof crash_settings,
                 "scale=%s fullscreen=%d sound=%s enhance=%s\n"
                 "volume=%s mute=%s save_backups=%s\n"
                 "game_dir=%s\n"
                 "prefs=%s data_dir=%s%s%s\n"
                 "keymap=%s%s",
                 scale_name, g_host_fullscreen_start, sound_name,
                 enhance[0] ? enhance : "(none)",
                 cv ? cv : "unset", cm ? cm : "unset", cb ? cb : "unset",
                 game_dir,
                 prefs_path[0] ? prefs_path : "(none)",
                 data_dir_set ? data_dir : "(cwd)",
                 planet_dir ? " save_dir=" : "", planet_dir ? planet_dir : "",
                 keymap_path ? keymap_path : "(none)",
                 hs->safe_mode ? "\nsafe_mode=1" : "");
    }
    crash_report_configure(SIMEARTH_VERSION, crash_settings);
    crash_report_install();

    CPU cpu;
    cpu_init(&cpu);
    g_cpu = &cpu;
    if (cpu_alloc_mem(&cpu) != 0) {
        crash_report_handle_validation_failure("Failed to allocate guest memory");
        crash_report_shutdown();
        return 1;
    }
    ensure_work_dir();
    sim_runtime_set_game_dir(game_dir_utf8);
    video_init();
    if (sim_load_image(&cpu, exe_utf8) != 0) {
        int rc = fatal_error("runtime-validation", "Failed to load SIMEARTH.EXE image", 1);
        crash_report_shutdown();
        return error_finish(rc);
    }
    if (sim_validate_resources() != 0) {
        int rc = fatal_error("runtime-validation", "Game resource validation failed", 1);
        crash_report_shutdown();
        return error_finish(rc);
    }
    if (crash_report_test_requested("fatal_validation")) {
        fprintf(stderr, "[RES] ERROR: synthetic fatal runtime validation failure\n");
        fflush(stderr);
        crash_report_handle_fatal("runtime-validation",
                                  "Synthetic fatal runtime validation failure",
                                  1);
        crash_report_shutdown();
        return 1;
    }
    if (val[HOST_UI_SET_SAVE_RECOVERY].i) {
        char name[300] = "";
        const char *asked = getenv("SIMEARTH_RECOVER");     /* host_restart_spawn() */
        if (asked && *asked) snprintf(name, sizeof name, "%s", asked);
        else if (recover_ask(0, name, sizeof name) == RECOVER_CLOSED) {
            sim_substitute_resources_cleanup();
            crash_report_shutdown();
            return 0;
        }
        if (name[0] && !save_recover_path(name, g_recover_path, sizeof g_recover_path,
                                          g_recover_label, sizeof g_recover_label))
            g_recover_path[0] = '\0';
        if (g_recover_path[0]) open_request_cancel();   /* one planet, the chosen one */
    }
    (void)host_env_set("SIMEARTH_RECOVER", NULL);
    g_mute_minimized = val[HOST_UI_SET_MUTE_MINIMIZED].i;
    g_pause_while_open = val[HOST_UI_SET_PAUSE_WHILE_OPEN].i;
    g_pause_unfocused = val[HOST_UI_SET_PAUSE_UNFOCUSED].i;
    g_pause_minimized = val[HOST_UI_SET_PAUSE_MINIMIZED].i;
    host_window_place_init();
    if (getenv("SIMEARTH_DISPLAY_FAULT"))       /* tests only */
        host_error_print_native(HOST_ERR_DISPLAY, g_error_prefs,
                         "[UI] window failed: SIMEARTH_DISPLAY_FAULT\n");
    else
        platform_ui_init();
    if (host_error_count()) {
        /* Always stop, even if no page could be shown: a game without its window
         * would run on unseen.  Runs that want no window do not get here. */
        (void)error_page_run();
        sim_substitute_resources_cleanup();
        crash_report_shutdown();
        host_log_line("Lovelock %s could not open a window\n", SIMEARTH_VERSION);
        return error_finish(1);
    }
    if (val[HOST_UI_SET_AUDIO_DEVICE].source > HOST_UI_SRC_PREFS) {
        /* Windows passes it in its own encoding. */
        static char name[AUDIO_DEVICE_ID_MAX];
        host_error_to_utf8(val[HOST_UI_SET_AUDIO_DEVICE].text, name, sizeof name);
        hs->value[HOST_UI_SET_AUDIO_DEVICE].text = name;
    }
    audio_output_set_device(val[HOST_UI_SET_AUDIO_DEVICE].text);
    audio_output_set_latency(val[HOST_UI_SET_AUDIO_LATENCY].i);
    audio_init();
    enhancements_dispatch_audio_init(&cpu);

    /* Host settings overlay (F9): initialize with the merged effective values
     * and their precedence source (CLI > env > prefs > default). */
    {
        HostUiHost hui;
        memset(&hui, 0, sizeof hui);
        hui.prefs_path = prefs_path;
        hui.opened = ui_host_ui_opened;
        hui.closed = ui_host_ui_closed;
        hui.log = ui_host_ui_log;
        hui.asks_restart = ui_asks_restart;
        hui.close_key = ui_close_key;
        hui.test_tone = ui_host_ui_test_tone;
        hui.meters = ui_host_ui_meters;
        hui.mute_sources = ui_host_ui_mute_sources;
        host_ui_init(&g_host_ui, &hui);
        g_ui_contrast = (HostLook)val[HOST_UI_SET_UI_CONTRAST].i;
        g_ui_text_size = (HostLook)val[HOST_UI_SET_UI_TEXT_SIZE].i;
        ui_theme_update();
        /* Safe mode neither reads nor writes the shortcuts file. */
        ui_actions_init(&cpu, hs->safe_mode ? "" : prefs_path);
        ui_assist_init(val);
        ui_pads_init(val);
        for (int id = 0; id < HOST_UI_SET_COUNT; id++) {
            const char *text = val[id].text;
            char buf[1024];
            /* Paths are shown the way they were resolved. */
            if (id == HOST_UI_SET_GAME_DIR) text = game_dir;
            else if (id == HOST_UI_SET_EXE) text = exe_arg;
            host_ui_set_initial(&g_host_ui, (HostUiSettingId)id,
                                host_setting_format(host_setting(id), val[id].i,
                                                    text, buf, sizeof buf),
                                val[id].source);
        }
        ui_views_init();
        (void)host_audio_page_register(&g_host_ui);
        error_page_init();
        const char *script = getenv("SIMEARTH_UI_SCRIPT");
        if (save_notice[0] && (g_ui_active || (script && *script))) {
            save_notice[0] = 'T';       /* a sentence of its own here */
            char used[HOST_PATH_MAX];
            host_error_to_utf8(data_dir, used, sizeof used);
            host_error_report(HOST_ERR_SAVE_FOLDER_SAFE, used, "%s.", save_notice);
        }
        host_ui_set_safe_mode(&g_host_ui, hs);
        ui_output_opened(audio_output_current());
        audio_output_on_open(ui_output_opened);
        ui_headless_client_init();
        ui_clipboard_init();
        ui_inspector_init(val[HOST_UI_SET_MAP_INSPECTOR].i);
        autosave_start(val);
        save_retention_start(val);
        recover_start(val[HOST_UI_SET_SAVE_RECOVERY].i);
        recents_enable(val[HOST_UI_SET_RECENT_FILES].i);
        /* A file named on the command line or recovered after a crash wins. */
        int start = open_path[0] || g_recover_path[0] ? HOST_START_TITLE : val[HOST_UI_SET_START_WITH].i;
        if (start == HOST_START_LAST) (void)open_request_resume();
        if (start == HOST_START_RECENT && recents_count())
            host_pages_open(host_ui_pages(&g_host_ui), HOST_PAGE_RECENTS);
        if (g_ui_active || getenv("SIMEARTH_INSTANCE")) open_handoff_listen(instance);
        if (g_ui_active && !ui_scripted() && !hs->safe_mode)
            ui_file_assoc_init(prefs_path, data_source == HOST_UI_SRC_PREFS ? "" :
                               data_dir_set ? data_dir : ".",
                               val[HOST_UI_SET_GAME_DIR].source == HOST_UI_SRC_PREFS ?
                               "" : game_dir);
        host_speech_add_hud(GUIDE_PANEL_PAGE);
        event_log_enable(val[HOST_UI_SET_EVENT_LOG].i);
        map_undo_enable(val[HOST_UI_SET_MAP_UNDO].i);
        g_event_toast = val[HOST_UI_SET_EVENT_TOAST].i;
        ui_motion_set(val[HOST_UI_SET_REDUCE_MOTION].i);
        ui_guide_init(val[HOST_UI_SET_GUIDE_SEEN].text, val[HOST_UI_SET_CHECKLIST].i,
                      val[HOST_UI_SET_SCREEN_CARDS].i, val[HOST_UI_SET_GOALS].i);
        ui_packs_init(val[HOST_UI_SET_EXTENSIONS].text);
    }

    printf("booting recompiled SimEarth from entry %04X:%04X...\n", cpu.cs, cpu.ip);
    fflush(stdout);
#ifdef _WIN32
    /* 1ms timer resolution so the fn_1AF13 idle-wait throttle's Sleep(1)
     * sleeps ~1ms rather than the default ~15ms system tick. */
    timeBeginPeriod(1);
#endif
#ifdef _WIN32
    if (!runtime_vclock_active())
        CreateThread(NULL, 0, tick_thread, NULL, 0, NULL);
    CreateThread(NULL, 0, watchdog_thread, NULL, 0, NULL);
#elif defined(__WIIU__)
    /* No pthreads on Wii U: tick_pump_once() and watchdog_poll() run
     * cooperatively from platform_ui_poll() on the main thread. */
#else
    pthread_t th_tick, th_watch;
    if (!runtime_vclock_active())
        pthread_create(&th_tick, NULL, tick_thread, NULL);
    pthread_create(&th_watch, NULL, watchdog_thread, NULL);
#endif
    g_wall_start = host_ms();
    enhancements_checkpoint(&cpu, "boot");
    static jmp_buf exit_buf;
    struct GuestRunCtx gctx;
    memset(&gctx, 0, sizeof gctx);
    gctx.cpu = &cpu;
    gctx.exit_buf = &exit_buf;
    sim_set_exit_jmp(&exit_buf);
    int host_fault = crash_report_run_guarded(guest_run_body, &gctx);
    if (host_fault)
        g_sim_exit_code = crash_report_fault_exit_code();
    enhancements_checkpoint(&cpu, "exit");
    g_done = 1;
    open_handoff_close();       /* the restarted game wants the name */
    audio_shutdown();
    speech_out_end();

    if (host_fault) {
        printf("lifted entry aborted by host fault: %s (%s) AX=%04X SP=%04X\n",
               crash_report_fault_kind(), crash_report_fault_summary(),
               cpu.ax, cpu.sp);
    } else {
        printf("lifted entry returned (halted=%d AX=%04X SP=%04X)\n",
               cpu.halted, cpu.ax, cpu.sp);
        video_snapshot(&cpu, "work/exit.bmp");
        runtime_report(&cpu);
        recomp_dump_misses("work/dispatch_misses.txt");
        if (getenv("SIMEARTH_MEMDUMP")) {
            FILE *mf = fopen("work/mem.bin", "wb");
            if (mf) { fwrite(cpu.mem, 1, 0xA0000, mf); fclose(mf); }
        }
    }
    fflush(stdout);
    sim_substitute_resources_cleanup();
    int final_code = host_fault ? crash_report_fault_exit_code()
                                : (g_sim_exit_code & 0xFF);
    if (!host_fault && g_sim_exit_code == 0) {
        save_session_end();
        host_window_place_save(prefs_path);
    }
    if (host_fault) {
        final_code = crash_report_handle_host_fault();
        recover_after_crash();
    } else if (g_sim_exit_code != 0) {
        char ckind[64], csum[256];
        crash_report_classify_guest_exit(g_sim_exit_code, ckind,
                                         sizeof ckind, csum, sizeof csum);
        record_guest_exit(game_dir);
        final_code = fatal_error(ckind, csum, g_sim_exit_code & 0xFF);
        recover_after_crash();
    } else if (g_restart_pending) {
        char restart_err[512];
        restart_err[0] = '\0';
        host_log_line("Lovelock %s restarting child process after clean shutdown\n",
                      SIMEARTH_VERSION);
        if (trace_enabled())
            trace_log("[UI] host_restart_spawn\n");
        if (host_ui_safe_mode_done(&g_host_ui)) host_restart_leave_safe_mode();
        if (host_restart_spawn(restart_err, sizeof restart_err) == 0) {
            host_log_line("Lovelock %s restart spawned child process\n",
                          SIMEARTH_VERSION);
            final_code = 0;
        } else {
            fprintf(stderr, "error: restart failed: %s\n", restart_err);
            host_log_line("Lovelock %s restart failed: %s\n",
                          SIMEARTH_VERSION, restart_err);
            final_code = 2;
        }
        g_restart_pending = 0;
    }
    crash_report_shutdown();
    final_code = error_finish(final_code);
    host_log_line("Lovelock %s exiting: code=%d\n", SIMEARTH_VERSION,
                  final_code & 0xFF);
#ifdef _WIN32
    timeEndPeriod(1);
#endif
    return final_code & 0xFF;
}
