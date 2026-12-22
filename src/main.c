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
#include "recomp/ui_geometry.h"
#include "recomp/keymap.h"
#include "recomp/host_ui.h"
#include "recomp/host/host_clipboard.h"
#include "recomp/host/screenshot.h"
#include "recomp/host/guest_state.h"
#include "recomp/host/window_title.h"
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
#include <direct.h>
#include <process.h>
#else
#include <pthread.h>
#include <unistd.h>
#include <sys/stat.h>
#include <dirent.h>
#endif
#ifdef SIMEARTH_USE_SDL2
#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include <SDL.h>
#include <SDL_syswm.h>
#include "recomp/host/app_icon.h"
#endif
#ifdef __WIIU__
#include <whb/sdcard.h>
#endif

void platform_sleep_ms(unsigned ms)
{
#ifdef _WIN32
    Sleep((DWORD)ms);
#elif defined(__WIIU__)
    SDL_Delay((Uint32)ms);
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

/* ---- host-only options and preferences --------------------------------
 * Host presentation/feature controls only: never write SIMEARTH.CFG or any
 * file in the game directory, and keep the default (no options/prefs) path
 * identical to the authentic 2x/1x windowed behavior. */
#ifndef SIMEARTH_VERSION
#define SIMEARTH_VERSION "0.6.0"
#endif

enum HostScaleMode {
    HOST_SCALE_AUTO = 0,   /* default: 2x if it fits the work area, else 1x */
    HOST_SCALE_FIT,        /* largest integer scale that fits the work area */
    HOST_SCALE_1,
    HOST_SCALE_2,
    HOST_SCALE_3
};

static enum HostScaleMode g_host_scale_mode = HOST_SCALE_AUTO;
static int g_host_fullscreen_start = 0;

/* Host screenshot actions: F12, Ctrl+F12 and Shift+F12. */
enum UiShotAction { UI_SHOT_NONE = 0, UI_SHOT_SAVE, UI_SHOT_COPY, UI_SHOT_REVEAL };
static enum UiShotAction g_ui_screenshot_req = UI_SHOT_NONE;
static ScreenshotFormat g_host_screenshot_format = SCREENSHOT_PNG;

enum HostSoundMode {
    HOST_SOUND_AUTO = 0,   /* default: upgrade original Sound Mode I to AdLib A */
    HOST_SOUND_CONFIG,     /* honor SIMEARTH.CFG verbatim */
    HOST_SOUND_FORCE       /* force sound_letter (N/A/B/C/I/T) */
};

struct HostPrefs {
    enum HostScaleMode scale_mode;
    int scale_set;
    int fullscreen;
    int fullscreen_set;
    int volume;
    int volume_set;
    int mute;
    int mute_set;
    int save_backups;
    int save_backups_set;
    int sound_mode;
    char sound_letter;
    int sound_set;
    char enhance[256];
    int enhance_set;
    char game_dir[1024];
    int game_dir_set;
    char keymap[1024];
    int keymap_set;
    int substitute_resources;
    int substitute_resources_set;
    char exe[1024];
    int exe_set;
    ScreenshotFormat screenshot_format;
    int screenshot_format_set;
};

struct HostCli {
    enum HostScaleMode scale_mode;
    int scale_set;
    int fullscreen;
    int fullscreen_set;
    int volume;
    int volume_set;
    int mute;
    int mute_set;
    int save_backups;
    int save_backups_set;
    int sound_mode;
    char sound_letter;
    int sound_set;
    char enhance[256];
    int enhance_set;
    const char *game_dir;
    const char *exe_arg;
    const char *keymap;
    int keymap_set;
    int substitute_resources;
    int substitute_resources_set;
    char prefs_path[1024];
    int prefs_set;
    char data_dir[1024];
    int data_dir_set;
    ScreenshotFormat screenshot_format;
    int screenshot_format_set;
};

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

static char *host_trim(char *s)
{
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' ||
                     s[n - 1] == '\r' || s[n - 1] == '\n'))
        s[--n] = '\0';
    return s;
}

static int host_parse_bool(const char *s, int *out)
{
    if (!s || !*s) return -1;
    if (!strcmp(s, "1") || host_str_eq_ci(s, "true") ||
        host_str_eq_ci(s, "yes") || host_str_eq_ci(s, "on")) {
        *out = 1;
        return 0;
    }
    if (!strcmp(s, "0") || host_str_eq_ci(s, "false") ||
        host_str_eq_ci(s, "no") || host_str_eq_ci(s, "off")) {
        *out = 0;
        return 0;
    }
    return -1;
}

static int host_parse_scale(const char *s, enum HostScaleMode *out)
{
    if (!s || !*s) return -1;
    if (!strcmp(s, "1")) *out = HOST_SCALE_1;
    else if (!strcmp(s, "2")) *out = HOST_SCALE_2;
    else if (!strcmp(s, "3")) *out = HOST_SCALE_3;
    else if (host_str_eq_ci(s, "fit")) *out = HOST_SCALE_FIT;
    else if (host_str_eq_ci(s, "auto")) *out = HOST_SCALE_AUTO;
    else return -1;
    return 0;
}

static int host_parse_volume(const char *s, int *out)
{
    if (!s || !*s) return -1;
    errno = 0;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (end == s || *end != '\0' || errno == ERANGE || v < 0 || v > 100)
        return -1;
    *out = (int)v;
    return 0;
}

static int host_parse_sound(const char *s, int *mode, char *letter)
{
    if (!s || !*s) return -1;
    *letter = 'A';
    if (host_str_eq_ci(s, "auto") || host_str_eq_ci(s, "default")) {
        *mode = HOST_SOUND_AUTO;
        return 0;
    }
    if (host_str_eq_ci(s, "config") || host_str_eq_ci(s, "cfg")) {
        *mode = HOST_SOUND_CONFIG;
        return 0;
    }
    *mode = HOST_SOUND_FORCE;
    if (host_str_eq_ci(s, "adlib") || host_str_eq_ci(s, "opl2") ||
        host_str_eq_ci(s, "a")) *letter = 'A';
    else if (host_str_eq_ci(s, "sb") || host_str_eq_ci(s, "soundblaster") ||
             host_str_eq_ci(s, "sound-blaster") ||
             host_str_eq_ci(s, "b")) *letter = 'B';
    else if (host_str_eq_ci(s, "pc") || host_str_eq_ci(s, "speaker") ||
             host_str_eq_ci(s, "i")) *letter = 'I';
    else if (host_str_eq_ci(s, "covox") || host_str_eq_ci(s, "ay") ||
             host_str_eq_ci(s, "ay8930") || host_str_eq_ci(s, "c")) *letter = 'C';
    else if (host_str_eq_ci(s, "tandy") || host_str_eq_ci(s, "sn76489") ||
             host_str_eq_ci(s, "t")) *letter = 'T';
    else if (host_str_eq_ci(s, "none") || host_str_eq_ci(s, "silent") ||
             host_str_eq_ci(s, "n")) *letter = 'N';
    else return -1;
    return 0;
}

static const char *host_sound_name(int mode, char letter, char *buf, size_t bufsz)
{
    if (mode == HOST_SOUND_AUTO) return "auto";
    if (mode == HOST_SOUND_CONFIG) return "config";
    snprintf(buf, bufsz, "%c", letter ? letter : 'A');
    return buf;
}

static const char *host_scale_name(enum HostScaleMode m)
{
    switch (m) {
        case HOST_SCALE_FIT: return "fit";
        case HOST_SCALE_1: return "1";
        case HOST_SCALE_2: return "2";
        case HOST_SCALE_3: return "3";
        case HOST_SCALE_AUTO:
        default: return "auto";
    }
}

/* Effective values from pre-existing environment variables, matching the
 * runtime/audio/env parsers (used for overlay display and source marking). */
static int host_env_volume_effective(const char *s)
{
    if (!s) return 100;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (end == s) return 100;
    while (*end == ' ' || *end == '\t') end++;
    if (*end != '\0') return 100;
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    return (int)v;
}

static int host_env_mute_effective(const char *s)
{
    if (!s) return 0;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (end == s) return 0;
    while (*end == ' ' || *end == '\t') end++;
    if (*end != '\0') return 0;
    return v ? 1 : 0;
}

static int host_env_false_word(const char *s)
{
    return !strcmp(s, "0") || host_str_eq_ci(s, "false") ||
           host_str_eq_ci(s, "no") || host_str_eq_ci(s, "off");
}

static int host_env_save_backups_effective(const char *s)
{
    if (!s || !*s) return 1;
    return host_env_false_word(s) ? 0 : 1;
}

static int host_env_substitute_effective(const char *s)
{
    if (!s || !*s) return 0;
    return host_env_false_word(s) ? 0 : 1;
}

static int host_setenv(const char *name, const char *value)
{
#ifdef _WIN32
    return _putenv_s(name, value) == 0 ? 0 : -1;
#else
    return setenv(name, value, 1) == 0 ? 0 : -1;
#endif
}

static int host_export_int_env(const char *name, int value)
{
    char buf[16];
    snprintf(buf, sizeof buf, "%d", value);
    return host_setenv(name, buf);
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

static int host_unsetenv_var(const char *name)
{
#ifdef _WIN32
    return _putenv_s(name, "") == 0 ? 0 : -1;
#else
    return unsetenv(name) == 0 ? 0 : -1;
#endif
}

/* ---- hard-restart (self-relaunch) state ------------------------------- */
/* The runtime has extensive static state, so Restart game self-relaunches
 * the executable with the original argv from the original startup cwd after
 * a clean shutdown.  We restore any environment variables this process
 * exported from CLI/prefs so the child re-reads the saved host prefs with the
 * normal CLI > env > prefs > default precedence. */
static int g_restart_pending;
static int g_restart_argc;
static char **g_restart_argv;
static char g_restart_cwd[1024];

struct HostSavedEnv {
    const char *name;
    int present;
    char value[1024];
};
static struct HostSavedEnv g_saved_env[4];

static void host_save_one_env(struct HostSavedEnv *e, const char *name)
{
    e->name = name;
    e->present = 0;
    e->value[0] = '\0';
    const char *v = getenv(name);
    if (!v) return;
    e->present = 1;
    snprintf(e->value, sizeof e->value, "%s", v);
}

static void host_save_original_env(void)
{
    host_save_one_env(&g_saved_env[0], "SIMEARTH_VOLUME");
    host_save_one_env(&g_saved_env[1], "SIMEARTH_MUTE");
    host_save_one_env(&g_saved_env[2], "SIMEARTH_SAVE_BACKUPS");
    host_save_one_env(&g_saved_env[3], "SIMEARTH_SUBSTITUTE_RESOURCES");
}

static void host_restore_original_env(void)
{
    for (int i = 0; i < 4; i++) {
        struct HostSavedEnv *e = &g_saved_env[i];
        if (e->present) host_setenv(e->name, e->value);
        else host_unsetenv_var(e->name);
    }
    /* Scripted overlay test input is one-shot across a restart. */
    host_unsetenv_var("SIMEARTH_UI_SCRIPT");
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
    host_restore_original_env();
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
    intptr_t rc = _spawnv(_P_NOWAIT, exe,
                          (const char *const *)g_restart_argv);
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

/* Create a missing prefs file (and its parent folder) with a valid default
 * template.  Generation is best-effort: an unwritable location must not stop
 * the game from booting, and an existing file is never overwritten. */
static const char host_default_prefs_text[] =
    "# Lovelock host preferences (generated with default settings)\n"
    "# Separate from SIMEARTH.CFG; edit by hand, or press F9 in the game for\n"
    "# the Lovelock settings overlay.  Values below are commented out so this\n"
    "# default file keeps the built-in behavior unchanged.\n"
    "\n"
    "# scale = fit            # auto | 1 | 2 | 3 | fit (auto: 2x if it fits, else 1x)\n"
    "# fullscreen = false     # true/false, on/off, 1/0\n"
    "\n"
    "# volume = 70            # 0..100 -> SIMEARTH_VOLUME\n"
    "# mute = off             # -> SIMEARTH_MUTE\n"
    "# save_backups = on      # -> SIMEARTH_SAVE_BACKUPS\n"
    "# sound = auto           # auto | config | adlib | sb | pc | covox | tandy | none\n"
    "# substitute_resources = off # -> SIMEARTH_SUBSTITUTE_RESOURCES (restart required)\n"
    "# enhance = guest-trace  # comma-separated features (docs/ENHANCEMENTS.md)\n"
    "# screenshot_format = png # png | bmp (F12 files under work/)\n"
    "\n"
    "# game_dir = C:\\path\\to\\SimEarth  # used when --game-dir/SIMEARTH_DIR unset\n"
    "# exe = C:\\path\\to\\SIMEARTH.EXE    # override SIMEARTH.EXE (restart required)\n"
    "# keymap = C:\\path\\to\\keys.map     # optional host key remap file\n";

static int host_mkdir_p(const char *path)
{
    if (!path || !*path) return 0;
    char tmp[1024];
    size_t n = strlen(path);
    if (n >= sizeof tmp) return -1;
    memcpy(tmp, path, n + 1);
    while (n > 1 && (tmp[n - 1] == '/' || tmp[n - 1] == '\\'))
        tmp[--n] = '\0';
    for (size_t i = 1; i < n; i++) {
        if (tmp[i] != '/' && tmp[i] != '\\') continue;
#ifdef _WIN32
        if (i == 2 && tmp[1] == ':') continue;   /* drive root C:\ */
        if (i == 1 && tmp[0] == '\\' && tmp[1] == '\\') continue; /* UNC */
#endif
        char save = tmp[i];
        tmp[i] = '\0';
#ifdef _WIN32
        int rc = _mkdir(tmp);
        tmp[i] = save;
        if (rc != 0 && errno != EEXIST) return -1;
#elif defined(__WIIU__)
        /* Wii U's newlib can report EIO/ENOENT for mkdir() on an existing
         * parent mount (/vol, /vol/external01, ...); the caller's write probe
         * decides whether the target is actually usable. */
        (void)mkdir(tmp, 0777);
        tmp[i] = save;
#else
        int rc = mkdir(tmp, 0777);
        tmp[i] = save;
        if (rc != 0 && errno != EEXIST) return -1;
#endif
    }
#ifdef _WIN32
    int rc = _mkdir(tmp);
    return (rc == 0 || errno == EEXIST) ? 0 : -1;
#elif defined(__WIIU__)
    (void)mkdir(tmp, 0777);
    return 0;
#else
    int rc = mkdir(tmp, 0777);
    return (rc == 0 || errno == EEXIST) ? 0 : -1;
#endif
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
    f = fopen(path, "wb");
    if (!f) return;
    fputs(host_default_prefs_text, f);
    fclose(f);
}

static int host_prefs_load(const char *path, struct HostPrefs *p)
{
    if (!path || !*path) return 0;
    errno = 0;
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (errno == ENOENT || errno == ENOTDIR) return 0;
        fprintf(stderr, "error: cannot read host prefs file '%s': %s\n",
                path, strerror(errno));
        return -1;
    }
    char line[1024];
    int lineno = 0;
    int rc = 0;
    int first = 1;
    while (fgets(line, sizeof line, f)) {
        lineno++;
        size_t len = strlen(line);
        if (len == sizeof(line) - 1 && line[len - 1] != '\n') {
            fprintf(stderr, "error: %s:%d: line too long\n", path, lineno);
            rc = -1;
            break;
        }
        char *s = line;
        if (first) {
            first = 0;
            if ((unsigned char)s[0] == 0xEF &&
                (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF)
                s += 3;
        }
        s = host_trim(s);
        if (!*s || *s == '#' || *s == ';') continue;
        char *eq = strchr(s, '=');
        if (!eq) eq = strchr(s, ':');
        if (!eq) {
            fprintf(stderr, "error: %s:%d: expected key = value\n", path, lineno);
            rc = -1;
            break;
        }
        *eq = '\0';
        char *key = host_trim(s);
        char *val = host_trim(eq + 1);
        size_t vn = strlen(val);
        if (vn >= 2 && ((val[0] == '"' && val[vn - 1] == '"') ||
                        (val[0] == '\'' && val[vn - 1] == '\''))) {
            val[vn - 1] = '\0';
            val++;
        }
        if (!*key) {
            fprintf(stderr, "error: %s:%d: empty key\n", path, lineno);
            rc = -1;
            break;
        }
        int bad = 0;
        if (host_str_eq_ci(key, "scale")) {
            if (host_parse_scale(val, &p->scale_mode) != 0) bad = 1;
            else p->scale_set = 1;
        } else if (host_str_eq_ci(key, "fullscreen")) {
            if (host_parse_bool(val, &p->fullscreen) != 0) bad = 1;
            else p->fullscreen_set = 1;
        } else if (host_str_eq_ci(key, "volume")) {
            if (host_parse_volume(val, &p->volume) != 0) bad = 1;
            else p->volume_set = 1;
        } else if (host_str_eq_ci(key, "mute")) {
            if (host_parse_bool(val, &p->mute) != 0) bad = 1;
            else p->mute_set = 1;
        } else if (host_str_eq_ci(key, "save_backups") ||
                   host_str_eq_ci(key, "save-backups")) {
            if (host_parse_bool(val, &p->save_backups) != 0) bad = 1;
            else p->save_backups_set = 1;
        } else if (host_str_eq_ci(key, "sound") ||
                   host_str_eq_ci(key, "sound_mode") ||
                   host_str_eq_ci(key, "sound-mode")) {
            if (host_parse_sound(val, &p->sound_mode, &p->sound_letter) != 0)
                bad = 1;
            else p->sound_set = 1;
        } else if (host_str_eq_ci(key, "enhance")) {
            if (strlen(val) >= sizeof p->enhance) bad = 2;
            else if (enhancements_check_spec(val) != 0) bad = 1;
            else {
                snprintf(p->enhance, sizeof p->enhance, "%s", val);
                p->enhance_set = 1;
            }
        } else if (host_str_eq_ci(key, "game_dir") ||
                   host_str_eq_ci(key, "game-dir")) {
            if (!*val || strlen(val) >= sizeof p->game_dir) bad = 2;
            else {
                snprintf(p->game_dir, sizeof p->game_dir, "%s", val);
                p->game_dir_set = 1;
            }
        } else if (host_str_eq_ci(key, "keymap")) {
            if (!*val || strlen(val) >= sizeof p->keymap) bad = 2;
            else {
                snprintf(p->keymap, sizeof p->keymap, "%s", val);
                p->keymap_set = 1;
            }
        } else if (host_str_eq_ci(key, "substitute_resources") ||
                   host_str_eq_ci(key, "substitute-resources")) {
            if (host_parse_bool(val, &p->substitute_resources) != 0) bad = 1;
            else p->substitute_resources_set = 1;
        } else if (host_str_eq_ci(key, "exe")) {
            if (!*val || strlen(val) >= sizeof p->exe) bad = 2;
            else {
                snprintf(p->exe, sizeof p->exe, "%s", val);
                p->exe_set = 1;
            }
        } else if (host_str_eq_ci(key, "screenshot_format") ||
                   host_str_eq_ci(key, "screenshot-format")) {
            if (screenshot_parse_format(val, &p->screenshot_format) != 0) bad = 1;
            else p->screenshot_format_set = 1;
        } else {
            fprintf(stderr, "error: %s:%d: unknown key '%s'\n",
                    path, lineno, key);
            rc = -1;
            break;
        }
        if (bad) {
            if (bad == 2)
                fprintf(stderr, "error: %s:%d: invalid value for '%s' "
                        "(path empty or too long)\n", path, lineno, key);
            else if (host_str_eq_ci(key, "enhance"))
                fprintf(stderr, "error: %s:%d: invalid value '%s' for '%s': %s\n",
                        path, lineno, val, key, enhancements_last_error());
            else
                fprintf(stderr, "error: %s:%d: invalid value '%s' for '%s'\n",
                        path, lineno, val, key);
            rc = -1;
            break;
        }
    }
    if (rc == 0 && ferror(f)) {
        fprintf(stderr, "error: cannot read host prefs file '%s'\n", path);
        rc = -1;
    }
    fclose(f);
    return rc;
}

static int host_opt_match(const char *arg, const char *name,
                          const char **inline_val)
{
    size_t n = strlen(name);
    if (strncmp(arg, name, n) != 0) return 0;
    if (arg[n] == '\0') { *inline_val = NULL; return 1; }
    if (arg[n] == '=') { *inline_val = arg + n + 1; return 1; }
    return 0;
}

static void host_print_help(void)
{
    printf(
        "Lovelock %s\n"
        "\n"
        "Usage: Lovelock [options]\n"
        "\n"
        "Game files:\n"
        "  --game-dir DIR          directory with SIMEARTH.EXE/.OVL/.DAT/.NDX/.WIN\n"
        "                          (default: SIMEARTH_DIR, host prefs game_dir,\n"
        "                          or the built-in local path)\n"
        "  --exe FILE              override SIMEARTH.EXE path (prefs exe\n"
        "                          fallback when CLI --exe is absent)\n"
        "\n"
        "Host window:\n"
        "  --scale auto|1|2|3|fit  integer window scale (default: auto = 2x if\n"
        "                          it fits, else 1x; fit = largest integer scale)\n"
        "  --fullscreen            start in borderless/desktop fullscreen\n"
        "  --windowed              start windowed (default)\n"
        "  Alt+Enter / F11         toggle host fullscreen (not sent to the guest)\n"
        "  F12                     write work/screenshot_<date>_<time>.png (host\n"
        "                          only; the guest frame without the overlay)\n"
        "  Ctrl+F12                copy the last screenshot to the clipboard\n"
        "                          (Windows; other platforms print a message)\n"
        "  Shift+F12               show the last screenshot in its folder\n"
        "  --screenshot-format png|bmp\n"
        "                          F12 file format (default png; env\n"
        "                          SIMEARTH_SCREENSHOT_FORMAT, prefs\n"
        "                          screenshot_format)\n"
        "  F9                      open/close the Lovelock settings overlay (host\n"
        "                          only; changes every host option below, saves\n"
        "                          to host prefs, marks CLI/env-fixed rows, and\n"
        "                          has a confirmed Restart game action)\n"
        "\n"
        "Host audio/save preferences (exported to the runtime/audio/file layer):\n"
        "  --volume 0..100         SIMEARTH_VOLUME=<n>\n"
        "  --mute / --no-mute      SIMEARTH_MUTE=1 / 0\n"
        "  --save-backups / --no-save-backups\n"
        "                          SIMEARTH_SAVE_BACKUPS=1 / 0\n"
        "  --sound MODE            guest sound system: auto (default: upgrade\n"
        "                          Sound Mode I to AdLib/OPL2), config (honor\n"
        "                          SIMEARTH.CFG), adlib, sb, pc, covox, tandy, none\n"
        "  --keymap FILE           host real-key remap file (overrides\n"
        "                          SIMEARTH_KEYMAP and prefs keymap; lines are\n"
        "                          host_key = guest_AX, e.g. A = 1C0D)\n"
        "  --prefs FILE            host prefs file (default: SIMEARTH_PREFS,\n"
        "                          DATA_DIR/host.ini when --data-dir is set,\n"
        "                          or per-user Lovelock/host.ini; a missing\n"
        "                          file is generated with default settings;\n"
        "                          never SIMEARTH.CFG or the game directory)\n"
        "  --data-dir DIR          writable data root (saves, prefs, work/,\n"
        "                          logs); overrides RECOMPLAUNCHER_DATA; the\n"
        "                          process cwd is switched there before boot\n"
        "\n"
        "Host resources (opt-in, default off; see docs/VIDEO.md):\n"
        "  --substitute-resources / --no-substitute-resources\n"
        "                          SIMEARTH_SUBSTITUTE_RESOURCES=1 / 0 (prefs\n"
        "                          substitute_resources); serve\n"
        "                          documented fallback lcegaIA/monoIA/tdygaIA\n"
        "                          resources from a private temp dir (HCEGAIA\n"
        "                          copies + embedded BIOS 8x8 font + blank\n"
        "                          tile/palette fallback; original game dir\n"
        "                          untouched; not authentic artwork/fonts)\n"
        "\n"
        "Host enhancements (opt-in, default off; see docs/ENHANCEMENTS.md):\n"
        "  --enhance LIST          comma-separated features: guest-trace,\n"
        "                          mute-focus, menu-es, reference-audio\n"
        "                          (or none; env SIMEARTH_ENHANCE)\n"
        "  --no-enhance            disable enhancements (overrides env/prefs)\n"
        "  SIMEARTH_ENHANCE_TRACE=1\n"
        "                          log generic [ENH] hook-fire telemetry\n"
        "\n"
        "Other:\n"
        "  --help, -h              show this help and exit 0\n"
        "  --version, -V           show version and exit 0\n"
        "\n"
        "Precedence: CLI > existing environment > host prefs > built-in default.\n",
        SIMEARTH_VERSION);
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
static void wiiu_watchdog_poll(void);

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
        if (down) g_real_mouse_hw_b |= mask;
        else g_real_mouse_hw_b &= ~mask;
        if (was != (down != 0)) {
            if (trace_enabled())
                trace_log("[HOST] mouse button %d %s at %d,%d buttons=0x%X\n",
                          button, down ? "down" : "up", mx, my,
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

/* The interactive window opens at the active video mode's DOS-scale size
 * (default auto is the historic 2x integer scale when it fits the desktop work
 * area, otherwise 1x, so mode E remains 1280x700).  Larger window clients keep
 * that base UI scale and instead expand the guest's virtual EGA canvas, giving
 * more desktop workspace with unchanged header-button size and a full-width
 * cyan header; only when the virtual canvas reaches EGA/line-table limits is
 * the integer physical scale increased.  Headless runs stay at native size. */

#ifdef SIMEARTH_USE_SDL2
static SDL_Window *g_sdl_win;
static SDL_Renderer *g_sdl_ren;
static SDL_Texture *g_sdl_tex;
static SDL_Cursor *g_sdl_blank_cursor;
static SDL_Cursor *g_sdl_arrow_cursor;
static int g_sdl_tex_w, g_sdl_tex_h;
static uint32_t g_sdl_argb[UI_FB_MAX_PIXELS];
static int g_sdl_fullscreen;
static int g_sdl_shortcut_enter;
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
 *   Plus                 -> host F9 settings/quit overlay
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
static int g_ui_closed;
static int g_ui_file_dialog_modal;
static uint8_t g_ui_bgr[UI_FB_MAX_PIXELS * 3];
static LRESULT CALLBACK ui_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
static int g_win_fullscreen;
static LONG_PTR g_win_prev_style, g_win_prev_exstyle;
static RECT g_win_prev_rect;
static WINDOWPLACEMENT g_win_prev_placement;
static int g_win_prev_placement_valid;
static int g_win_prev_maximized;
static int g_win_shortcut_enter;
/* Defer the Alt make until a non-host-shortcut key uses the chord, so
 * Alt+Enter never leaks even the Alt modifier to the guest while guest
 * Alt+<key> shortcuts still see the modifier before their key. */
static int g_win_alt_pending, g_win_alt_forwarded;
static uint16_t g_win_alt_ax;
static uint32_t g_win_alt_id;
/* Offscreen backbuffer so the black letterbox fill and stretched image are
 * composed before a single BitBlt to the window (no visible clear flicker). */
static HDC g_win_memdc;
static HBITMAP g_win_membmp;
static HBITMAP g_win_memold;
static int g_win_buf_w, g_win_buf_h;
static void win32_free_backbuffer(void);
static void win32_free_overlay(void);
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

/* Non-zero when the next display refresh interval has elapsed.  The deadline
 * advances by whole refresh periods so frames stay phase-locked to the display
 * rather than drifting with host_ms rounding and poll jitter; a long stall
 * resynchronises instead of bursting catch-up presents. */
static int ui_present_due(void)
{
    if (runtime_present_held()) return 0;
    unsigned long long now = host_us();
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

static int ui_get_work_area(int *aw, int *ah)
{
    if (aw) *aw = 0;
    if (ah) *ah = 0;
#ifdef _WIN32
    RECT wa;
    if (SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0)) {
        int w = wa.right - wa.left, h = wa.bottom - wa.top;
        if (w > 0 && h > 0) {
            if (aw) *aw = w;
            if (ah) *ah = h;
            return 1;
        }
    }
#elif defined(SIMEARTH_USE_SDL2)
    if (g_sdl_win) {
        int disp = SDL_GetWindowDisplayIndex(g_sdl_win);
        if (disp < 0) disp = 0;
        SDL_Rect b;
        if (SDL_GetDisplayUsableBounds(disp, &b) == 0 &&
            b.w > 0 && b.h > 0) {
            if (aw) *aw = b.w;
            if (ah) *ah = b.h;
            return 1;
        }
    }
#endif
    return 0;
}

static int ui_auto_scale(int vw, int vh)
{
    int scale = 2;
#ifdef _WIN32
    int aw = 0, ah = 0;
    if (ui_get_work_area(&aw, &ah) &&
        (vw * scale > aw || vh * scale > ah))
        scale = 1;
#else
    (void)vw;
    (void)vh;
#endif
    return scale;
}

static int ui_fit_scale(int vw, int vh)
{
    int aw = 0, ah = 0;
    if (vw <= 0) vw = 640;
    if (vh <= 0) vh = 350;
    if (ui_get_work_area(&aw, &ah) && aw > 0 && ah > 0) {
        int s = aw / vw;
        int sy = ah / vh;
        if (sy < s) s = sy;
        if (s < 1) s = 1;
        if (s > 16) s = 16;
        return s;
    }
    return 2;
}

static int ui_scale_for_mode(int vw, int vh)
{
    switch (g_host_scale_mode) {
        case HOST_SCALE_1: return 1;
        case HOST_SCALE_2: return 2;
        case HOST_SCALE_3: return 3;
        case HOST_SCALE_FIT: return ui_fit_scale(vw, vh);
        case HOST_SCALE_AUTO:
        default: return ui_auto_scale(vw, vh);
    }
}

static void ui_target_client_size(int vw, int vh, int *cw, int *ch)
{
    if (vw <= 0) vw = 640;
    if (vh <= 0) vh = 350;
    int scale = ui_scale_for_mode(vw, vh);
    *cw = vw * scale;
    *ch = vh * scale;
}

/* Recompute the guest's virtual UI canvas from a host client size.  The
 * baseline physical UI scale stays at the DOS-like 2x (or 1x when explicitly
 * selected), so a larger window grows the gray desktop workspace and header
 * background instead of zooming the header buttons. */
static void ui_apply_virtual_for_client(int cw, int ch, int apply_running)
{
    int nw = 640, nh = 350;
    video_get_native_size(&nw, &nh);
    g_ui_native_w = nw;
    g_ui_native_h = nh;
    int base = ui_scale_for_mode(nw, nh);
    int vw = nw, vh = nh, phys = base > 2 ? 2 : base;
    if (base < 1) base = 1;
    if (phys < 1) phys = 1;
    (void)ui_virtual_res_for_client(cw, ch, base, nw, nh, &vw, &vh, &phys);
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

static int ui_current_client_size(int *cw, int *ch)
{
    if (cw) *cw = 0;
    if (ch) *ch = 0;
#ifdef SIMEARTH_USE_SDL2
    if (g_sdl_win) {
        int w = 0, h = 0;
        SDL_GetWindowSize(g_sdl_win, &w, &h);
        if (g_sdl_fullscreen && g_sdl_ren) {
            int rw = 0, rh = 0;
            SDL_GetRendererOutputSize(g_sdl_ren, &rw, &rh);
            if (rw > 0 && rh > 0) {
                /* Renderer output is the physical fullscreen surface. */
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
    return host_pages_update(pages, &g_ovl_surface);
}

/* Route a key press.  Returns 1 when the guest must not see it: always while
 * a modal page is open and for F9, otherwise only if a HUD page took it. */
static int ui_overlay_key(HostUiKey key, unsigned mods, int repeat)
{
    int was_open = host_ui_is_open(&g_host_ui);
    if (was_open || key == HOST_UI_KEY_F9) {
        if (key != HOST_UI_KEY_NONE && (!repeat || was_open))
            host_ui_key_event_mods(&g_host_ui, key, mods);
        return 1;
    }
    return !repeat &&
           host_ui_key_event_mods(&g_host_ui, key, mods) != HOST_UI_EVENT_IGNORED;
}

#ifdef SIMEARTH_HAS_REAL_INPUT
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
static int g_mouse_x = 320, g_mouse_y = 175, g_mouse_b = 0;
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

/* Host mouse-wheel events delivered to the guest UI (Help window scrolling).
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
    if (x < 0) x = 0;
    if (x > 639) x = 639;
    if (y < 0) y = 0;
    if (y > 349) y = 349;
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
    unsigned long now = host_elapsed_ms();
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
 * Host-only shortcuts (Alt+Enter, F11, F12) are swallowed before this layer. */
#define MAX_HELD_GUEST_KEYS 32
struct HeldGuestKey { uint32_t id; uint16_t ax; };
static struct HeldGuestKey g_held_guest_keys[MAX_HELD_GUEST_KEYS];
static int g_held_guest_key_n;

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
}

static void ui_guest_key_break_id(uint32_t id)
{
    if (!id) return;
    int found = -1;
    for (int i = 0; i < g_held_guest_key_n; i++) {
        if (g_held_guest_keys[i].id == id) { found = i; break; }
    }
    if (found < 0) return;  /* already released by focus-loss safety */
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
/* Route typed text; same contract as ui_overlay_key(). */
static int ui_overlay_char(uint32_t cp)
{
    int modal = host_ui_is_open(&g_host_ui);
    int taken = host_ui_char_event(&g_host_ui, cp) != HOST_UI_EVENT_IGNORED;
    if (taken && !modal) ui_pending_cancel();   /* its key press was held back */
    return modal || taken;
}
#endif

/* Forget half-finished host shortcuts.  Their key releases may go to an
 * overlay or dialog, and a stale "Alt pending" would later press Alt in the
 * guest with no release to follow. */
static void ui_shortcut_state_reset(void)
{
#ifdef SIMEARTH_USE_SDL2
    g_sdl_alt_down = 0;
    g_sdl_alt_pending = 0;
    g_sdl_alt_forwarded = 0;
    g_sdl_shortcut_enter = 0;
#elif defined(_WIN32)
    g_win_alt_pending = 0;
    g_win_alt_forwarded = 0;
    g_win_shortcut_enter = 0;
#endif
}

static void ui_release_all_input(void)
{
    ui_pending_cancel();
    ui_guest_keys_release_all();
#ifdef SIMEARTH_HAS_REAL_INPUT
    ui_mouse_release_all();
#endif
}

/* ---- host settings overlay callbacks / restart trigger ------------------ */

static void ui_host_ui_opened(void *user)
{
    (void)user;
    /* Capture input safely: release every guest-held key/button so opening
     * the overlay cannot leave stuck input; show the OS pointer while open. */
    ui_release_all_input();
    ui_shortcut_state_reset();
    ui_cursor_overlay_mode(1);
}

static void ui_host_ui_closed(void *user)
{
    (void)user;
    ui_cursor_overlay_mode(0);
}

static void ui_host_ui_log(void *user, const char *line)
{
    (void)user;
    if (!line) return;
    if (trace_enabled()) trace_log("%s\n", line);
    host_log_line("%s\n", line);
}

static int ui_check_host_restart(void)
{
    if (!host_ui_take_restart_request(&g_host_ui)) return g_restart_pending ? 1 : 0;
    g_restart_pending = 1;
    host_log_line("Lovelock %s restart requested from settings overlay\n",
                  SIMEARTH_VERSION);
    if (trace_enabled())
        trace_log("[UI] host_restart_requested\n");
    return 1;
}

/* ---- scripted headless overlay input (tests) ----------------------------
 * SIMEARTH_UI_SCRIPT="ms:key:F9;ms:char:41;ms:str:text;ms:mouse:x:y:btn:down;
 *                     ms:move:x:y;ms:wheel:x:y:notches;ms:snap:name;
 *                     ms:shot:save|copy|reveal;ms:clip:text;
 *                     ms:press|down|up:CTRL+V;..."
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
 * fills the in-memory clipboard that replaces the real one in these runs. */
#define UI_SCRIPT_MAX_EV 256
enum UiScriptKind {
    UI_SCRIPT_KEY = 1, UI_SCRIPT_CHAR, UI_SCRIPT_MOUSE, UI_SCRIPT_MOVE,
    UI_SCRIPT_WHEEL, UI_SCRIPT_SNAP, UI_SCRIPT_SHOT, UI_SCRIPT_NATIVE,
    UI_SCRIPT_CLIP
};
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
static void ui_client_snapshot(const char *name);
static void ui_script_native_key(const char *name, int down);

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
        } else if (segn > 6 && strncmp(seg, "mouse:", 6) == 0) {
            char tmp[96];
            size_t n = segn - 6;
            if (n >= sizeof tmp) n = sizeof tmp - 1;
            memcpy(tmp, seg + 6, n);
            tmp[n] = '\0';
            int x = 0, y = 0, b = 0, d = 0;
            if (sscanf(tmp, "%d:%d:%d:%d", &x, &y, &b, &d) != 4) continue;
            struct UiScriptEv *e = &g_ui_script[g_ui_script_n++];
            memset(e, 0, sizeof *e);
            e->ms = ms; e->kind = UI_SCRIPT_MOUSE;
            e->x = x; e->y = y; e->button = b; e->down = d;
        } else if (segn > 6 && strncmp(seg, "press:", 6) == 0) {
            ui_script_add_chord(ms, seg + 6, segn - 6, 1, 1);
        } else if (segn > 5 && strncmp(seg, "down:", 5) == 0) {
            ui_script_add_chord(ms, seg + 5, segn - 5, 1, 0);
        } else if (segn > 3 && strncmp(seg, "up:", 3) == 0) {
            ui_script_add_chord(ms, seg + 3, segn - 3, 0, 1);
        } else if (segn >= 5 && strncmp(seg, "clip:", 5) == 0) {
            struct UiScriptEv *e = &g_ui_script[g_ui_script_n++];
            memset(e, 0, sizeof *e);
            e->ms = ms; e->kind = UI_SCRIPT_CLIP;
            size_t n = segn - 5;
            if (n >= sizeof e->name) n = sizeof e->name - 1;
            memcpy(e->name, seg + 5, n);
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
        } else if ((segn > 5 && strncmp(seg, "move:", 5) == 0) ||
                   (segn > 6 && strncmp(seg, "wheel:", 6) == 0)) {
            int wheel = seg[0] == 'w';
            char tmp[96];
            size_t n = segn < sizeof tmp ? segn : sizeof tmp - 1;
            memcpy(tmp, seg, n);
            tmp[n] = '\0';
            int x = 0, y = 0, d = 0;
            if (wheel ? sscanf(tmp, "wheel:%d:%d:%d", &x, &y, &d) != 3
                      : sscanf(tmp, "move:%d:%d", &x, &y) != 2) continue;
            struct UiScriptEv *e = &g_ui_script[g_ui_script_n++];
            memset(e, 0, sizeof *e);
            e->ms = ms; e->kind = wheel ? UI_SCRIPT_WHEEL : UI_SCRIPT_MOVE;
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
    if (!window_title_update(&g_window_title, &state)) return;
    ui_set_window_title(g_window_title.text);
    if (trace_enabled())
        trace_log("[HOST] title=\"%s\"\n", g_window_title.text);
}

/* No window is open.  Traced headless runs still log the title for tests. */
static void ui_title_poll_headless(CPU *cpu)
{
    static unsigned skip;
    if (!trace_enabled() || (skip++ & 15u)) return;
    ui_title_poll(cpu);
}

static int host_ui_script_poll(void)
{
    const char *spec = getenv("SIMEARTH_UI_SCRIPT");
    if (!spec || !*spec) return 0;
    ui_script_parse();
    if (g_ui_script_i >= g_ui_script_n) return 0;
    unsigned long now = host_elapsed_ms();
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
        else if (e->kind == UI_SCRIPT_CLIP)
            host_clipboard_memory_set(&g_script_clip, e->name, strlen(e->name));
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

#if defined(SIMEARTH_USE_SDL2) || !defined(_WIN32)
/* Software stand-in for the window compositor when there is no window. */
static void ui_soft_snapshot(const char *name)
{
    int cw = g_ui_headless_w, ch = g_ui_headless_h, gw = 0, gh = 0;
    if (!g_cpu || !g_cpu->mem) return;
    video_get_size(&gw, &gh);
    if (gw <= 0 || gh <= 0 || gw > UI_VIRTUAL_MAX_W || gh > UI_VIRTUAL_MAX_H)
        return;
    size_t n = (size_t)cw * (size_t)ch;
    uint8_t *rgb = (uint8_t *)calloc(n, 3);
    uint32_t *px = (uint32_t *)malloc(n * sizeof *px);
    if (rgb && px) {
        int dw = cw, dh = ch, dx = 0, dy = 0;
        if (g_ui_headless_full) {
            int k = cw / gw < ch / gh ? cw / gw : ch / gh;
            if (k < 1) k = 1;
            dw = gw * k; dh = gh * k;
            dx = (cw - dw) / 2; dy = (ch - dh) / 2;
        }
        video_render_rgb(g_cpu, g_ui_rgb);
        for (int y = 0; y < ch; y++)
            for (int x = 0; x < cw; x++) {
                if (x < dx || y < dy || x >= dx + dw || y >= dy + dh) continue;
                int sx = (int)((long long)(x - dx) * gw / dw);
                int sy = (int)((long long)(y - dy) * gh / dh);
                memcpy(rgb + ((size_t)y * cw + x) * 3,
                       g_ui_rgb + ((size_t)sy * gw + sx) * 3, 3);
            }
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

/* Host window focus transition: always release held input on loss (default
 * behavior); additionally notify opt-in enhancements (e.g. mute-focus). */
static void ui_focus_changed(int focused)
{
    if (!focused) ui_release_all_input();
    if (g_cpu) enhancements_dispatch_focus(g_cpu, focused);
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
    unsigned long now = host_elapsed_ms();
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
    if (host_ui_is_open(&g_host_ui)) {
        /* Guest mouse input is paused (neutral buttons) while the overlay is
         * open; held transitions were released when the overlay opened. */
        if (x) *x = g_mouse_x;
        if (y) *y = g_mouse_y;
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
        unsigned long now = host_elapsed_ms();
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
        ensure_work_dir();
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

/* Largest integer scale of vw x vh that fits in rw x rh, centered.  Used for
 * fullscreen crisp pixel presentation; returns 0 when sizes are invalid. */
static int sdl_fullscreen_rect(int rw, int rh, int vw, int vh,
                               int *dx, int *dy, int *dw, int *dh, int *scale)
{
    if (rw <= 0 || rh <= 0 || vw <= 0 || vh <= 0) return 0;
    int s = rw / vw;
    int sy = rh / vh;
    if (sy < s) s = sy;
    if (s < 1) s = 1;
    if (s > 16) s = 16;
    *dw = vw * s;
    *dh = vh * s;
    *dx = (rw - *dw) / 2;
    *dy = (rh - *dh) / 2;
    *scale = s;
    return 1;
}

/* Map a client point to the active virtual guest/overlay pixel grid
 * (fullscreen uses the centered integer presentation rectangle; windowed
 * stretches the client across the virtual canvas). */
static int sdl_map_mouse(int mx, int my, int *gx_out, int *gy_out)
{
    if (g_sdl_fullscreen && g_sdl_ren && g_ui_w > 0 && g_ui_h > 0) {
        int ww = 1280, wh = 700, rw = 0, rh = 0;
        if (g_sdl_win) SDL_GetWindowSize(g_sdl_win, &ww, &wh);
        SDL_GetRendererOutputSize(g_sdl_ren, &rw, &rh);
        if (ww <= 0) ww = rw > 0 ? rw : 1280;
        if (wh <= 0) wh = rh > 0 ? rh : 700;
        if (rw <= 0) rw = ww;
        if (rh <= 0) rh = wh;
        int px = mx * rw / ww, py = my * rh / wh;
        int dx, dy, dw, dh, s;
        if (sdl_fullscreen_rect(rw, rh, g_ui_w, g_ui_h,
                                &dx, &dy, &dw, &dh, &s)) {
            int gx = dw > 0 ? ((px - dx) * g_ui_w) / dw : 0;
            int gy = dh > 0 ? ((py - dy) * g_ui_h) / dh : 0;
            if (gx < 0) gx = 0;
            if (gx >= g_ui_w) gx = g_ui_w - 1;
            if (gy < 0) gy = 0;
            if (gy >= g_ui_h) gy = g_ui_h - 1;
            *gx_out = gx;
            *gy_out = gy;
            return 1;
        }
    }
    int ww = 1280, wh = 700;
    if (g_sdl_win) SDL_GetWindowSize(g_sdl_win, &ww, &wh);
    if (ww <= 0) ww = 1280;
    if (wh <= 0) wh = 700;
    int gx = 0, gy = 0;
    if (!ui_map_client_point(mx, my, ww, wh, g_ui_w, g_ui_h, &gx, &gy))
        return 0;
    *gx_out = gx;
    *gy_out = gy;
    return 1;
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
    int ww = 0, wh = 0, rw = 0, rh = 0;
    SDL_Rect r;
    if (g_sdl_win) SDL_GetWindowSize(g_sdl_win, &ww, &wh);
    if (g_sdl_ren) SDL_GetRendererOutputSize(g_sdl_ren, &rw, &rh);
    if (ww <= 0 || wh <= 0 || rw <= 0 || rh <= 0 || !sdl_overlay_rect(&r))
        return modal;
    host_pages_set_client(pages, r.w, r.h);
    int taken = host_pages_mouse(pages, type, mx * rw / ww - r.x,
                                 my * rh / wh - r.y, button, wheel);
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
    SDL_SetWindowFullscreen(g_sdl_win,
        on ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    if (!on) {
        int cw, ch;
        ui_target_client_size(g_ui_native_w, g_ui_native_h, &cw, &ch);
        SDL_SetWindowSize(g_sdl_win, cw, ch);
    }
    SDL_PumpEvents();
    int ccw = 0, cch = 0;
    if (ui_current_client_size(&ccw, &cch))
        ui_apply_virtual_for_client(ccw, cch, 1);
    if (trace_enabled()) trace_log("[HOST] fullscreen=%d\n", g_sdl_fullscreen);
}

static void sdl_toggle_fullscreen(void)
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

void platform_ui_init(void)
{
    if (getenv("SIMEARTH_HEADLESS")) return;
#ifdef _WIN32
    /* Match the Win32 backend: be DPI-aware before SDL creates the window so
     * SDL_SetWindowSize() and the captured client size are physical pixels
     * and scaled displays do not bilinearly blur/expand EGA output. */
    SetProcessDPIAware();
#endif
#ifdef __WIIU__
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK |
                 SDL_INIT_GAMECONTROLLER) != 0) {
        fprintf(stderr, "[SDL] init failed: %s\n", SDL_GetError());
        return;
    }
    SDL_JoystickEventState(SDL_ENABLE);
    SDL_GameControllerEventState(SDL_ENABLE);
#else
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "[SDL] init failed: %s\n", SDL_GetError());
        return;
    }
#endif
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
#ifdef __WIIU__
    int cw = WIIU_WINDOW_W, ch = WIIU_WINDOW_H;
    Uint32 win_flags = SDL_WINDOW_SHOWN;
#else
    int cw, ch;
    ui_target_client_size(g_ui_native_w, g_ui_native_h, &cw, &ch);
    Uint32 win_flags = SDL_WINDOW_RESIZABLE;
#endif
    g_sdl_win = SDL_CreateWindow("Lovelock",
                                 SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                 cw, ch, win_flags);
    if (!g_sdl_win) {
        fprintf(stderr, "[SDL] window failed: %s\n", SDL_GetError());
        SDL_Quit();
        return;
    }
    sdl_set_window_icon();
    g_sdl_ren = SDL_CreateRenderer(g_sdl_win, -1, SDL_RENDERER_ACCELERATED);
    if (!g_sdl_ren) g_sdl_ren = SDL_CreateRenderer(g_sdl_win, -1, 0);
    if (!g_sdl_ren) {
        fprintf(stderr, "[SDL] renderer failed: %s\n", SDL_GetError());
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
    if (g_host_fullscreen_start) sdl_set_fullscreen(1);
    int ccw = 0, cch = 0;
    if (!ui_current_client_size(&ccw, &cch)) { ccw = cw; cch = ch; }
    ui_apply_virtual_for_client(ccw, cch, 0);
#endif
}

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
    if (nw != g_ui_native_w || nh != g_ui_native_h) {
        g_ui_native_w = nw;
        g_ui_native_h = nh;
        if (g_sdl_win && !g_sdl_fullscreen) {
            int cw, ch;
            ui_target_client_size(nw, nh, &cw, &ch);
            SDL_SetWindowSize(g_sdl_win, cw, ch);
            ui_apply_virtual_for_client(cw, ch, 1);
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
    size_t n = (size_t)g_ui_w * (size_t)g_ui_h;
    for (size_t i = 0; i < n; i++) {
        uint32_t r = g_ui_rgb[i * 3 + 0];
        uint32_t g = g_ui_rgb[i * 3 + 1];
        uint32_t b = g_ui_rgb[i * 3 + 2];
        g_sdl_argb[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
    }
    SDL_UpdateTexture(g_sdl_tex, NULL, g_sdl_argb, g_ui_w * 4);
    SDL_RenderClear(g_sdl_ren);
#ifdef __WIIU__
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
    if (g_sdl_fullscreen) {
        int rw = 0, rh = 0;
        SDL_GetRendererOutputSize(g_sdl_ren, &rw, &rh);
        int dx, dy, dw, dh, s;
        if (sdl_fullscreen_rect(rw, rh, g_ui_w, g_ui_h,
                                &dx, &dy, &dw, &dh, &s)) {
            SDL_Rect dst;
            dst.x = dx; dst.y = dy; dst.w = dw; dst.h = dh;
            SDL_RenderCopy(g_sdl_ren, g_sdl_tex, NULL, &dst);
        } else {
            SDL_RenderCopy(g_sdl_ren, g_sdl_tex, NULL, NULL);
        }
    } else {
        SDL_RenderCopy(g_sdl_ren, g_sdl_tex, NULL, NULL);
    }
#endif
    sdl_draw_overlay();
    if (g_sdl_snap[0]) sdl_take_snapshot();
    SDL_RenderPresent(g_sdl_ren);
    enhancements_dispatch_video_present(cpu, g_ui_w, g_ui_h);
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

static void sdl_key_down(const SDL_KeyboardEvent *ev)
{
    SDL_Scancode sc = ev->keysym.scancode;
    SDL_Keycode sym = ev->keysym.sym;
    Uint8 mod = ev->keysym.mod;
    unsigned hmods = sdl_host_ui_mods(ev->keysym.mod);
    if (ui_overlay_key(sdl_host_ui_key(sym, sc, hmods), hmods,
                       ev->repeat))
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
    if (sym == SDLK_RETURN || sym == SDLK_KP_ENTER) {
        if ((mod & KMOD_ALT) ||
            (SDL_GetModState() & KMOD_ALT) || g_sdl_alt_down) {
            if (!ev->repeat) {
                g_sdl_shortcut_enter = 1;
                sdl_toggle_fullscreen();
            }
            return;
        }
    } else if (sym == SDLK_F11) {
        if (!ev->repeat) sdl_toggle_fullscreen();
        return;
    } else if (sym == SDLK_F12) {
        if (!ev->repeat)
            g_ui_screenshot_req = (mod & KMOD_CTRL) ? UI_SHOT_COPY :
                (mod & KMOD_SHIFT) ? UI_SHOT_REVEAL : UI_SHOT_SAVE;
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
    uint8_t fallback = sdl_fallback_ascii(sym, sc, mod);
    ui_pending_begin(id, scan, fallback);
}

static void sdl_key_up(const SDL_KeyboardEvent *ev)
{
    SDL_Scancode sc = ev->keysym.scancode;
    SDL_Keycode sym = ev->keysym.sym;
    if (host_ui_is_open(&g_host_ui) || sym == SDLK_F9) return;
    if (sym == SDLK_LALT || sym == SDLK_RALT) {
        if (g_sdl_alt_forwarded)
            ui_guest_key_break_id(g_sdl_alt_id);
        g_sdl_alt_down = 0;
        g_sdl_alt_pending = 0;
        g_sdl_alt_forwarded = 0;
        return;
    }
    if ((sym == SDLK_RETURN || sym == SDLK_KP_ENTER) &&
        g_sdl_shortcut_enter) {
        g_sdl_shortcut_enter = 0;
        return;
    }
    if (sym == SDLK_F11 || sym == SDLK_F12) return;
    uint8_t scan = sdl_key_scan(sc, sym);
    if (!scan) return;
    uint32_t id = sc ? ((uint32_t)sc | 0x10000u)
                     : ((uint32_t)scan | 0x20000u);
    if (ui_pending_keyup(id)) return;
    ui_guest_key_break_id(id);
}

/* SIMEARTH_UI_SCRIPT press/down/up: what the event loop does for one key.  Not
 * SDL_PushEvent(): sdl2-compat crashes on pushed text events. */
static void ui_script_native_key(const char *name, int down)
{
    static const struct { const char *name; SDL_Keycode sym; Uint16 mod; } keys[] = {
        { "CTRL", SDLK_LCTRL, KMOD_LCTRL }, { "SHIFT", SDLK_LSHIFT, KMOD_LSHIFT },
        { "ALT", SDLK_LALT, KMOD_LALT }, { "ENTER", SDLK_RETURN, 0 },
        { "ESC", SDLK_ESCAPE, 0 }, { "BACKSPACE", SDLK_BACKSPACE, 0 },
        { "TAB", SDLK_TAB, 0 }, { "SPACE", SDLK_SPACE, 0 }, { "F9", SDLK_F9, 0 },
        { "LEFT", SDLK_LEFT, 0 }, { "RIGHT", SDLK_RIGHT, 0 },
        { "UP", SDLK_UP, 0 }, { "DOWN", SDLK_DOWN, 0 },
        { "HOME", SDLK_HOME, 0 }, { "END", SDLK_END, 0 },
        { "INSERT", SDLK_INSERT, 0 }, { "DELETE", SDLK_DELETE, 0 },
    };
    static Uint8 held[SDL_NUM_SCANCODES];
    static Uint16 mods;
    SDL_Keycode sym = name[1] ? 0 : tolower((unsigned char)name[0]);
    Uint16 mod = 0;
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
        if (!strcmp(name, keys[i].name)) { sym = keys[i].sym; mod = keys[i].mod; }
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

void platform_ui_poll(CPU *cpu)
{
#ifdef __WIIU__
    /* Wii U builds have no pthreads: the timer tick refresh and watchdog are
     * pumped cooperatively from the runtime's regular UI poll points. */
    tick_pump_once();
    wiiu_watchdog_poll();
#endif
    if (g_wheel_script_i < g_wheel_script_n) wheel_script_poll();
    if (g_virtual_ev_n > 0) ui_virtual_script_poll(cpu);
    if (host_ui_script_poll() || g_restart_pending) {
        sim_terminate(0);
        return;
    }
    if (!g_ui_active) {
        ui_title_poll_headless(cpu);
        return;
    }
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        switch (ev.type) {
            case SDL_QUIT:
                g_ui_active = 0;
                sim_terminate(0);
                return;
            case SDL_WINDOWEVENT:
                if (ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                    ui_focus_changed(0);
                    g_sdl_alt_down = 0;
                    g_sdl_alt_pending = 0;
                    g_sdl_alt_forwarded = 0;
                    g_sdl_shortcut_enter = 0;
                } else if (ev.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                    ui_focus_changed(1);
                } else if (ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
                           ev.window.event == SDL_WINDOWEVENT_RESIZED) {
                    int ccw = 0, cch = 0;
                    if (ui_current_client_size(&ccw, &cch))
                        ui_apply_virtual_for_client(ccw, cch, 1);
                }
                break;
            case SDL_TEXTINPUT:
                sdl_text_input(ev.text.text);
                break;
            case SDL_RENDER_TARGETS_RESET:
            case SDL_RENDER_DEVICE_RESET:
                /* Texture contents are gone; the next present rebuilds it. */
                if (g_sdl_ovl_tex) SDL_DestroyTexture(g_sdl_ovl_tex);
                g_sdl_ovl_tex = NULL;
                break;
            case SDL_KEYDOWN:
                sdl_key_down(&ev.key);
                break;
            case SDL_KEYUP:
                sdl_key_up(&ev.key);
                break;
            case SDL_MOUSEMOTION:
                if (sdl_overlay_mouse(HW_MOUSE_MOVE, ev.motion.x, ev.motion.y,
                                      0, 0))
                    break;
                sdl_update_mouse(ev.motion.x, ev.motion.y, -1, 0);
                break;
            case SDL_MOUSEBUTTONDOWN:
            case SDL_MOUSEBUTTONUP: {
                int b = -1;
                if (ev.button.button == SDL_BUTTON_LEFT) b = 0;
                else if (ev.button.button == SDL_BUTTON_RIGHT) b = 1;
                if (b >= 0 &&
                    !sdl_overlay_mouse(ev.button.state == SDL_PRESSED ?
                                       HW_MOUSE_DOWN : HW_MOUSE_UP,
                                       ev.button.x, ev.button.y, b, 0)) {
                    sdl_update_mouse(ev.button.x, ev.button.y, b,
                                     ev.button.state == SDL_PRESSED);
                }
                break;
            }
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
                if (sdl_overlay_mouse(HW_MOUSE_WHEEL, mx, my, 0, dy)) break;
                if (sdl_map_mouse(mx, my, &gx, &gy))
                    ui_queue_wheel(gx, gy, dy);
                break;
            }
            default: break;
        }
    }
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
        sdl_present(cpu);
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

/* Fallback only when WM_CHAR/WM_SYSCHAR does not arrive for a key (e.g. a
 * dead key or synthetic keydown): produce the basic US/shift/caps letter or
 * digit so no printable key is silently dropped. */
static uint8_t win32_fallback_ascii(WPARAM wp)
{
    unsigned vk = (unsigned)wp;
    int shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    int caps = (GetKeyState(VK_CAPITAL) & 1) != 0;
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

static int win32_fullscreen_rect(int cw, int ch, int vw, int vh,
                                 int *dx, int *dy, int *dw, int *dh, int *scale)
{
    if (cw <= 0 || ch <= 0 || vw <= 0 || vh <= 0) return 0;
    int s = cw / vw;
    int sy = ch / vh;
    if (sy < s) s = sy;
    if (s < 1) s = 1;
    if (s > 16) s = 16;
    *dw = vw * s;
    *dh = vh * s;
    *dx = (cw - *dw) / 2;
    *dy = (ch - *dh) / 2;
    *scale = s;
    return 1;
}

/* Map a Win32 mouse lParam to the active virtual guest/overlay pixel grid
 * (fullscreen maps through the centered integer presentation rectangle). */
static int win32_map_mouse(HWND hwnd, LPARAM lp, int *gx_out, int *gy_out)
{
    if (!hwnd) return 0;
    RECT rc;
    GetClientRect(hwnd, &rc);
    int cw = rc.right - rc.left, chh = rc.bottom - rc.top;
    if (cw <= 0 || chh <= 0) return 0;
    int hx = (int)(short)LOWORD(lp), hy = (int)(short)HIWORD(lp);
    if (g_win_fullscreen && g_ui_w > 0 && g_ui_h > 0) {
        int dx, dy, dw, dh, s;
        if (win32_fullscreen_rect(cw, chh, g_ui_w, g_ui_h,
                                  &dx, &dy, &dw, &dh, &s)) {
            int gx = dw > 0 ? ((hx - dx) * g_ui_w) / dw : 0;
            int gy = dh > 0 ? ((hy - dy) * g_ui_h) / dh : 0;
            if (gx < 0) gx = 0;
            if (gx >= g_ui_w) gx = g_ui_w - 1;
            if (gy < 0) gy = 0;
            if (gy >= g_ui_h) gy = g_ui_h - 1;
            *gx_out = gx;
            *gy_out = gy;
            return 1;
        }
    }
    int gx = 0, gy = 0;
    if (!ui_map_client_point(hx, hy, cw, chh, g_ui_w, g_ui_h, &gx, &gy))
        return 0;
    *gx_out = gx;
    *gy_out = gy;
    return 1;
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
    return ((GetKeyState(VK_SHIFT) & 0x8000) ? HOST_UI_MOD_SHIFT : 0) |
           ((GetKeyState(VK_CONTROL) & 0x8000) ? HOST_UI_MOD_CTRL : 0) |
           ((GetKeyState(VK_MENU) & 0x8000) ? HOST_UI_MOD_ALT : 0);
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

static void win32_apply_client_size(int vw, int vh)
{
    if (!g_ui_hwnd || g_win_fullscreen) return;
    int cw, ch;
    ui_target_client_size(vw, vh, &cw, &ch);
    RECT wr = { 0, 0, cw, ch };
    DWORD style = (DWORD)GetWindowLongPtrA(g_ui_hwnd, GWL_STYLE);
    DWORD exstyle = (DWORD)GetWindowLongPtrA(g_ui_hwnd, GWL_EXSTYLE);
    AdjustWindowRectEx(&wr, style, FALSE, exstyle);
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
        if (g_win_prev_placement_valid) {
            SetWindowPlacement(g_ui_hwnd, &g_win_prev_placement);
        } else if (g_win_prev_rect.right > g_win_prev_rect.left) {
            SetWindowPos(g_ui_hwnd, NULL, g_win_prev_rect.left,
                         g_win_prev_rect.top,
                         g_win_prev_rect.right - g_win_prev_rect.left,
                         g_win_prev_rect.bottom - g_win_prev_rect.top,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
        g_win_fullscreen = 0;
        if (!g_win_prev_maximized)
            win32_apply_client_size(g_ui_native_w, g_ui_native_h);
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

static void ui_win32_toggle_fullscreen(void)
{
    ui_win32_set_fullscreen(!g_win_fullscreen);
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
            if (ui_overlay_key(win32_host_ui_key(wp, hmods), hmods, repeat))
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
            if (wp == VK_RETURN &&
                (g_win_alt_pending ||
                 (GetKeyState(VK_MENU) & 0x8000) ||
                 (GetKeyState(VK_LMENU) & 0x8000) ||
                 (GetKeyState(VK_RMENU) & 0x8000) ||
                 (lp & (1L << 29)))) {
                if (!repeat) {
                    g_win_shortcut_enter = 1;
                    ui_win32_toggle_fullscreen();
                }
                return 0;
            }
            if (wp == VK_F11) {
                if (!repeat) ui_win32_toggle_fullscreen();
                return 0;
            }
            if (wp == VK_F12) {
                if (!repeat)
                    g_ui_screenshot_req =
                        (GetKeyState(VK_CONTROL) & 0x8000) ? UI_SHOT_COPY :
                        (GetKeyState(VK_SHIFT) & 0x8000) ? UI_SHOT_REVEAL :
                        UI_SHOT_SAVE;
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
            ui_pending_begin(id, scan, win32_fallback_ascii(wp));
            return 0;
        }
        case WM_KEYUP:
        case WM_SYSKEYUP: {
            if (host_ui_is_open(&g_host_ui) || wp == VK_F9) return 0;
            int is_alt = wp == VK_MENU || wp == VK_LMENU || wp == VK_RMENU;
            if (is_alt) {
                if (g_win_alt_forwarded)
                    ui_guest_key_break_id(g_win_alt_id);
                g_win_alt_pending = 0;
                g_win_alt_forwarded = 0;
                return 0;
            }
            if (wp == VK_RETURN && g_win_shortcut_enter) {
                g_win_shortcut_enter = 0;
                return 0;
            }
            if (wp == VK_F11 || wp == VK_F12) return 0;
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
            if (host_ui_is_open(&g_host_ui)) return 0;
            ui_pending_dead();
            return 0;
        case WM_SYSCHAR:
            if (host_ui_is_open(&g_host_ui)) return 0;
            if (wp == VK_RETURN || wp == VK_F11 || wp == VK_F12) return 0;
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
                g_win_shortcut_enter = 0;
            } else {
                ui_focus_changed(1);
            }
            return DefWindowProcA(hwnd, msg, wp, lp);
        case WM_MOUSEMOVE:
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
            if (!down && GetCapture() == hwnd) ReleaseCapture();
            if (win32_overlay_mouse(hwnd, down ? HW_MOUSE_DOWN : HW_MOUSE_UP,
                                    (short)LOWORD(lp), (short)HIWORD(lp), b, 0))
                return 0;
            if (msg == WM_LBUTTONDOWN) ui_update_mouse(hwnd, lp, 0, 1);
            else if (msg == WM_LBUTTONUP) ui_update_mouse(hwnd, lp, 0, 0);
            else if (msg == WM_RBUTTONDOWN) ui_update_mouse(hwnd, lp, 1, 1);
            else ui_update_mouse(hwnd, lp, 1, 0);
            return 0;
        }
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
            LPARAM clp = MAKELPARAM(pt.x, pt.y);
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
        case WM_SIZE:
            if (g_ui_active && wp != SIZE_MINIMIZED) {
                int cw = LOWORD(lp), ch = HIWORD(lp);
                if (cw > 0 && ch > 0)
                    ui_apply_virtual_for_client(cw, ch, 1);
            }
            return 0;
        case WM_CLOSE:
            g_ui_closed = 1;
            return 0;
        case WM_DESTROY:
            win32_free_overlay();
            win32_free_backbuffer();
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcA(hwnd, msg, wp, lp);
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

/* SIMEARTH_UI_SCRIPT press/down/up: hand ui_wndproc the messages Windows would
 * send.  The key state set here is private to this thread. */
static void ui_script_native_key(const char *name, int down)
{
    static const struct { const char *name; UINT vk; int ext; } keys[] = {
        { "CTRL", VK_CONTROL, 0 }, { "SHIFT", VK_SHIFT, 0 },
        { "ALT", VK_MENU, 0 }, { "ENTER", VK_RETURN, 0 },
        { "ESC", VK_ESCAPE, 0 }, { "BACKSPACE", VK_BACK, 0 },
        { "TAB", VK_TAB, 0 }, { "SPACE", VK_SPACE, 0 }, { "F9", VK_F9, 0 },
        { "LEFT", VK_LEFT, 1 }, { "RIGHT", VK_RIGHT, 1 }, { "UP", VK_UP, 1 },
        { "DOWN", VK_DOWN, 1 }, { "HOME", VK_HOME, 1 }, { "END", VK_END, 1 },
        { "INSERT", VK_INSERT, 1 }, { "DELETE", VK_DELETE, 1 },
    };
    static BYTE state[256];
    UINT vk = name[1] ? 0 : (UINT)(unsigned char)name[0];
    int ext = 0;
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
        if (!strcmp(name, keys[i].name)) { vk = keys[i].vk; ext = keys[i].ext; }
    if (!vk) return;
    int was = (state[vk] & 0x80) != 0;
    state[vk] = down ? 0x80 : 0;
    SetKeyboardState(state);
    if (trace_enabled())
        trace_log("[UI] native %s %s\n", down ? "down" : "up", name);
    UINT scan = MapVirtualKeyA(vk, MAPVK_VK_TO_VSC);
    int sys = (state[VK_MENU] || vk == VK_MENU) && !state[VK_CONTROL];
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

/* Scale g_ui_rgb into the backbuffer, then blend the overlay on top. */
static void win32_compose(int cw, int chh, int fullscreen)
{
    size_t n = (size_t)g_ui_w * (size_t)g_ui_h;
    for (size_t i = 0; i < n; i++) {
        g_ui_bgr[i * 3 + 0] = g_ui_rgb[i * 3 + 2];
        g_ui_bgr[i * 3 + 1] = g_ui_rgb[i * 3 + 1];
        g_ui_bgr[i * 3 + 2] = g_ui_rgb[i * 3 + 0];
    }
    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof bmi);
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = g_ui_w;
    bmi.bmiHeader.biHeight = -g_ui_h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 24;
    bmi.bmiHeader.biCompression = BI_RGB;
    HDC mdc = g_win_memdc;
    SetStretchBltMode(mdc, COLORONCOLOR);
    if (fullscreen) {
        int dx, dy, dw, dh, s;
        RECT full;
        full.left = 0; full.top = 0; full.right = cw; full.bottom = chh;
        FillRect(mdc, &full, (HBRUSH)GetStockObject(BLACK_BRUSH));
        if (win32_fullscreen_rect(cw, chh, g_ui_w, g_ui_h,
                                  &dx, &dy, &dw, &dh, &s)) {
            StretchDIBits(mdc, dx, dy, dw, dh,
                          0, 0, g_ui_w, g_ui_h, g_ui_bgr, &bmi,
                          DIB_RGB_COLORS, SRCCOPY);
        }
    } else {
        StretchDIBits(mdc, 0, 0, cw, chh,
                      0, 0, g_ui_w, g_ui_h, g_ui_bgr, &bmi,
                      DIB_RGB_COLORS, SRCCOPY);
    }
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
        if (!g_win_fullscreen) {
            win32_apply_client_size(nw, nh);
            int cw, ch;
            ui_target_client_size(nw, nh, &cw, &ch);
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

/* Title bar, taskbar and Alt-Tab icons from the executable's own resource. */
static void ui_win32_set_icon(HINSTANCE inst)
{
    HICON big = (HICON)LoadImageA(inst, MAKEINTRESOURCEA(IDI_APPICON),
                                  IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                                  GetSystemMetrics(SM_CYICON), 0);
    HICON small_icon = (HICON)LoadImageA(inst, MAKEINTRESOURCEA(IDI_APPICON),
                                         IMAGE_ICON,
                                         GetSystemMetrics(SM_CXSMICON),
                                         GetSystemMetrics(SM_CYSMICON), 0);
    if (big) SendMessageA(g_ui_hwnd, WM_SETICON, ICON_BIG, (LPARAM)big);
    if (small_icon)
        SendMessageA(g_ui_hwnd, WM_SETICON, ICON_SMALL, (LPARAM)small_icon);
    if (trace_enabled())
        trace_log("[HOST] window icon=%s\n",
                  big && small_icon ? "win32" : "missing");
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
    /* Declare physical-pixel DPI awareness before creating the GDI window so
     * client sizes match video_get_size() at 2x on scaled displays and the
     * window is not bitmap-stretched by DWM (keeps EGA colours crisp). */
    SetProcessDPIAware();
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
    RECT r = { 0, 0, cw, ch };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    g_ui_hwnd = CreateWindowA("LovelockWindow", "Lovelock",
                              WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                              r.right - r.left, r.bottom - r.top,
                              NULL, NULL, wc.hInstance, NULL);
    if (g_ui_hwnd) {
        g_ui_active = 1;
        ui_win32_set_icon(wc.hInstance);
        ShowWindow(g_ui_hwnd, SW_SHOW);
        UpdateWindow(g_ui_hwnd);
        if (g_host_fullscreen_start) ui_win32_set_fullscreen(1);
        int ccw = 0, cch = 0;
        if (!ui_current_client_size(&ccw, &cch)) { ccw = cw; cch = ch; }
        ui_apply_virtual_for_client(ccw, cch, 0);
    }
}

void platform_ui_poll(CPU *cpu)
{
    if (g_wheel_script_i < g_wheel_script_n) wheel_script_poll();
    if (g_virtual_ev_n > 0) ui_virtual_script_poll(cpu);
    if (host_ui_script_poll() || g_restart_pending) {
        sim_terminate(0);
        return;
    }
    if (!g_ui_active) {
        ui_title_poll_headless(cpu);
        return;
    }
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
    if (g_ui_closed) {
        g_ui_active = 0;
        g_ui_closed = 0;
        if (g_ui_hwnd) { DestroyWindow(g_ui_hwnd); g_ui_hwnd = NULL; }
        sim_terminate(0);
        return;
    }
    if (g_ui_screenshot_req) {
        enum UiShotAction action = g_ui_screenshot_req;
        g_ui_screenshot_req = UI_SHOT_NONE;
        ui_screenshot_action(action);
    }
    if (ui_present_due()) {
        ui_present(cpu);
        ui_title_poll(cpu);
    }
}
#else
void platform_ui_init(void) {}
static void ui_set_window_title(const char *utf8) { (void)utf8; }
static void ui_cursor_overlay_mode(int overlay_open) { (void)overlay_open; }
static void ui_client_snapshot(const char *name) { ui_soft_snapshot(name); }
static void ui_script_native_key(const char *name, int down)
{
    (void)name; (void)down;     /* no window backend in this build */
}
void platform_ui_poll(CPU *cpu)
{
    if (g_wheel_script_i < g_wheel_script_n) wheel_script_poll();
    if (g_virtual_ev_n > 0) ui_virtual_script_poll(cpu);
    if (host_ui_script_poll() || g_restart_pending) {
        sim_terminate(0);
        return;
    }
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
#ifdef SIMEARTH_HAS_REAL_INPUT
    ui_release_all_input();
    ui_pending_cancel();
    ui_shortcut_state_reset();
#ifdef SIMEARTH_USE_SDL2
    /* Drop key/text/mouse events produced while the external dialog had
     * focus; window/quit events remain queued for normal handling. */
    SDL_FlushEvents(SDL_KEYDOWN, SDL_MOUSEWHEEL);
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

/* ---- host overlay validation / live-apply callbacks --------------------- */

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

static int host_ui_validate_cb(void *user, HostUiSettingId id, const char *text,
                               char *err, size_t errsz)
{
    (void)user;
    if (err && errsz) err[0] = '\0';
    switch (id) {
        case HOST_UI_SET_GAME_DIR: {
            /* Empty clears the prefs key and returns to the built-in path. */
            if (!text || !*text) return 0;
            if (strlen(text) >= 1024) {
                if (err) snprintf(err, errsz, "game directory path too long");
                return -1;
            }
            char resolved[1200];
            if (host_ui_resolve_rel(text, resolved, sizeof resolved) != 0) {
                if (err) snprintf(err, errsz, "invalid game directory path");
                return -1;
            }
            char found[1200];
            if (host_find_file_ci(resolved, "SIMEARTH.EXE", found,
                                  sizeof found) != 0) {
                if (err) snprintf(err, errsz,
                                  "no SIMEARTH.EXE in that directory");
                return -1;
            }
            return 0;
        }
        case HOST_UI_SET_EXE: {
            if (!text || !*text) return 0; /* clear prefs override -> auto */
            if (strlen(text) >= 1024) {
                if (err) snprintf(err, errsz, "executable path too long");
                return -1;
            }
            char resolved[1200];
            if (host_ui_resolve_rel(text, resolved, sizeof resolved) != 0) {
                if (err) snprintf(err, errsz, "invalid executable path");
                return -1;
            }
            FILE *f = fopen(resolved, "rb");
            if (!f) {
                if (err) snprintf(err, errsz, "cannot read executable file");
                return -1;
            }
            fclose(f);
            return 0;
        }
        case HOST_UI_SET_KEYMAP: {
            if (!text || !*text) return 0; /* clear prefs override -> none */
            if (strlen(text) >= 1024) {
                if (err) snprintf(err, errsz, "keymap path too long");
                return -1;
            }
            char resolved[1200];
            if (host_ui_resolve_rel(text, resolved, sizeof resolved) != 0) {
                if (err) snprintf(err, errsz, "invalid keymap path");
                return -1;
            }
            struct KeyMap km;
            keymap_init(&km);
            char ke[256];
            ke[0] = '\0';
            if (keymap_load_file(resolved, &km, ke, sizeof ke) != 0) {
                if (err) snprintf(err, errsz, "%s",
                                  ke[0] ? ke : "invalid keymap file");
                return -1;
            }
            return 0;
        }
        case HOST_UI_SET_ENHANCE: {
            if (strlen(text) >= 256) {
                if (err) snprintf(err, errsz, "enhancement list too long");
                return -1;
            }
            if (enhancements_check_spec(text) != 0) {
                if (err) snprintf(err, errsz, "%s", enhancements_last_error());
                return -1;
            }
            return 0;
        }
        default:
            return 0;
    }
}

static int host_ui_apply_cb(void *user, HostUiSettingId id, const char *text,
                            char *err, size_t errsz)
{
    (void)user;
    if (err && errsz) err[0] = '\0';
    switch (id) {
        case HOST_UI_SET_SCALE: {
            enum HostScaleMode mode;
            if (host_parse_scale(text, &mode) != 0) {
                if (err) snprintf(err, errsz, "invalid scale value");
                return -1;
            }
            g_host_scale_mode = mode;
            int vw = g_ui_native_w, vh = g_ui_native_h;
            if (vw <= 0) vw = 640;
            if (vh <= 0) vh = 350;
#ifdef SIMEARTH_USE_SDL2
            if (g_sdl_win && !g_sdl_fullscreen) {
                int cw, ch;
                ui_target_client_size(vw, vh, &cw, &ch);
                SDL_SetWindowSize(g_sdl_win, cw, ch);
                ui_apply_virtual_for_client(cw, ch, 1);
            }
#elif defined(_WIN32)
            if (g_ui_hwnd && !g_win_fullscreen) {
                win32_apply_client_size(vw, vh);
                int cw, ch;
                ui_target_client_size(vw, vh, &cw, &ch);
                ui_apply_virtual_for_client(cw, ch, 1);
            }
#endif
            if (trace_enabled())
                trace_log("[UI] apply id=scale value=%s\n", text);
            return 0;
        }
        case HOST_UI_SET_FULLSCREEN: {
            int on = 0;
            if (host_parse_bool(text, &on) != 0) {
                if (err) snprintf(err, errsz, "invalid fullscreen value");
                return -1;
            }
            g_host_fullscreen_start = on ? 1 : 0;
#ifdef SIMEARTH_USE_SDL2
            if (g_sdl_win) sdl_set_fullscreen(on);
#elif defined(_WIN32)
            if (g_ui_hwnd) ui_win32_set_fullscreen(on);
#endif
            if (trace_enabled())
                trace_log("[UI] apply id=fullscreen value=%s\n", on ? "true" : "false");
            return 0;
        }
        case HOST_UI_SET_VOLUME: {
            int v = 0;
            if (host_parse_volume(text, &v) != 0) {
                if (err) snprintf(err, errsz, "invalid volume value");
                return -1;
            }
            audio_set_master_volume((float)v / 100.0f);
            host_setenv("SIMEARTH_VOLUME", text);
            if (trace_enabled())
                trace_log("[UI] apply id=volume value=%d\n", v);
            return 0;
        }
        case HOST_UI_SET_MUTE: {
            int on = 0;
            if (host_parse_bool(text, &on) != 0) {
                if (err) snprintf(err, errsz, "invalid mute value");
                return -1;
            }
            audio_set_master_mute(on);
            host_setenv("SIMEARTH_MUTE", on ? "1" : "0");
            if (trace_enabled())
                trace_log("[UI] apply id=mute value=%d\n", on);
            return 0;
        }
        case HOST_UI_SET_SAVE_BACKUPS: {
            int on = 0;
            if (host_parse_bool(text, &on) != 0) {
                if (err) snprintf(err, errsz, "invalid save_backups value");
                return -1;
            }
            host_setenv("SIMEARTH_SAVE_BACKUPS", on ? "1" : "0");
            if (trace_enabled())
                trace_log("[UI] apply id=save_backups value=%d\n", on);
            return 0;
        }
        default:
            break;
    }
    return 0;
}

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
    snap_script_poll(g_cpu);
}

static void watchdog_fire(void)
{
    fprintf(stderr, "[watchdog] %ds elapsed - boot still running, exiting\n",
            g_watchdog_secs);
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
    platform_exit_process(3);
}

#ifdef __WIIU__
static void wiiu_watchdog_poll(void)
{
    if (g_done || g_watchdog_secs <= 0 || !g_cpu || g_cpu->halted) return;
    if (host_ms() - g_wall_start >= (unsigned long)g_watchdog_secs * 1000ul)
        watchdog_fire();
}
#endif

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

#ifdef _WIN32
static DWORD WINAPI watchdog_thread(LPVOID arg)
#else
static void *watchdog_thread(void *arg)
#endif
{
    (void)arg;
    int secs = g_watchdog_secs;
    if (secs <= 0) {
        while (!g_done) platform_sleep_ms(50);
    } else {
        platform_sleep_ms((unsigned)secs * 1000u);
        if (!g_done) watchdog_fire();
    }
#ifdef _WIN32
    return 0;
#else
    return NULL;
#endif
}

int main(int argc, char **argv)
{
#ifdef __WIIU__
    /* The SD card is the only writable storage available to a WUHB homebrew
     * app; mount it before any path probing. */
    (void)WHBMountSdCard();
#endif
    g_restart_argc = argc;
    g_restart_argv = argv;
    parse_wheel_script();
    if (host_getcwd_buf(g_restart_cwd, sizeof g_restart_cwd) != 0)
        g_restart_cwd[0] = '\0';
    host_save_original_env();

    struct HostCli cli;
    memset(&cli, 0, sizeof cli);
    cli.scale_mode = HOST_SCALE_AUTO;
    cli.volume = cli.mute = cli.save_backups = -1;

    /* Early pass: help/version must exit 0 without needing game files, and
     * --prefs must be known before loading the host prefs file.  Skip option
     * values so e.g. "--game-dir --help" is not mistaken for --help. */
    int show_help = 0, show_version = 0;
    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        const char *iv = NULL;
        if (!strcmp(arg, "--help") || !strcmp(arg, "-h")) { show_help = 1; continue; }
        if (!strcmp(arg, "--version") || !strcmp(arg, "-V")) { show_version = 1; continue; }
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
        if (!strcmp(arg, "--game-dir") || !strcmp(arg, "--exe") ||
            !strcmp(arg, "--scale") || !strcmp(arg, "--volume") ||
            !strcmp(arg, "--sound") || !strcmp(arg, "--screenshot-format") ||
            !strcmp(arg, "--keymap") || !strcmp(arg, "--enhance")) {
            if (i + 1 < argc) i++;
        }
    }
    if (show_help) {
        host_print_help();
        return 0;
    }
    if (show_version) {
        printf("Lovelock %s\n", SIMEARTH_VERSION);
        return 0;
    }

    char data_dir[1024];
    data_dir[0] = '\0';
    int data_dir_set = 0;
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
    if (cli.data_dir_set) {
        if (!cli.data_dir[0]) {
            fprintf(stderr, "--data-dir requires a directory argument\n");
            return 2;
        }
        snprintf(data_dir, sizeof data_dir, "%s", cli.data_dir);
        data_dir_set = 1;
    } else {
        const char *env_data = getenv("RECOMPLAUNCHER_DATA");
        if (!env_data || !*env_data) env_data = getenv("LOVELOCK_DATA");
        if (env_data && *env_data) {
            if (strlen(env_data) >= sizeof data_dir) {
                fprintf(stderr, "data directory path is too long\n");
                return 2;
            }
            snprintf(data_dir, sizeof data_dir, "%s", env_data);
            data_dir_set = 1;
        }
    }
    if (data_dir_set) {
        char data_abs[1024];
        if (host_make_abs(data_dir, data_abs, sizeof data_abs) != 0) {
            fprintf(stderr, "cannot resolve --data-dir '%s'\n", data_dir);
            return 2;
        }
        snprintf(data_dir, sizeof data_dir, "%s", data_abs);
        if (host_mkdir_p(data_dir) != 0) {
            fprintf(stderr, "cannot create data directory '%s'\n", data_dir);
            return 2;
        }
        char logs_dir[1100];
        snprintf(logs_dir, sizeof logs_dir, "%s/logs", data_dir);
        (void)host_mkdir_p(logs_dir);
        snprintf(g_host_log_path, sizeof g_host_log_path, "%s/lovelock.log", logs_dir);
    }

    char prefs_path[1024];
    prefs_path[0] = '\0';
    if (cli.prefs_set) {
        snprintf(prefs_path, sizeof prefs_path, "%s", cli.prefs_path);
    } else {
        const char *env_prefs = getenv("SIMEARTH_PREFS");
        if (env_prefs) snprintf(prefs_path, sizeof prefs_path, "%s", env_prefs);
        else if (data_dir_set) snprintf(prefs_path, sizeof prefs_path, "%s/host.ini", data_dir);
        else host_default_prefs_path(prefs_path, sizeof prefs_path);
    }
    if (prefs_path[0]) {
        char prefs_abs[1024];
        if (host_make_abs(prefs_path, prefs_abs, sizeof prefs_abs) == 0)
            snprintf(prefs_path, sizeof prefs_path, "%s", prefs_abs);
    }
    struct HostPrefs prefs;
    memset(&prefs, 0, sizeof prefs);
    prefs.scale_mode = HOST_SCALE_AUTO;
    prefs.volume = prefs.mute = prefs.save_backups = -1;
    prefs.enhance[0] = '\0';
    host_write_default_prefs(prefs_path);
    if (host_prefs_load(prefs_path, &prefs) != 0) return 2;

    /* Strict CLI pass: invalid options/values fail clearly before boot. */
    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        const char *iv = NULL;
        if (!strcmp(arg, "--help") || !strcmp(arg, "-h") ||
            !strcmp(arg, "--version") || !strcmp(arg, "-V"))
            continue;
        if (host_opt_match(arg, "--game-dir", &iv)) {
            if (!iv) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "--game-dir requires a directory argument\n");
                    return 2;
                }
                iv = argv[++i];
            }
            cli.game_dir = iv;
        } else if (host_opt_match(arg, "--exe", &iv)) {
            if (!iv) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "--exe requires a file argument\n");
                    return 2;
                }
                iv = argv[++i];
            }
            cli.exe_arg = iv;
        } else if (host_opt_match(arg, "--prefs", &iv)) {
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
        } else if (host_opt_match(arg, "--data-dir", &iv)) {
            if (!iv) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "--data-dir requires a directory argument\n");
                    return 2;
                }
                iv = argv[++i];
            }
            if (!*iv) {
                fprintf(stderr, "--data-dir requires a directory argument\n");
                return 2;
            }
        } else if (host_opt_match(arg, "--keymap", &iv)) {
            if (!iv) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "--keymap requires a file argument\n");
                    return 2;
                }
                iv = argv[++i];
            }
            if (!*iv) {
                fprintf(stderr, "--keymap requires a file argument\n");
                return 2;
            }
            cli.keymap = iv;
            cli.keymap_set = 1;
        } else if (host_opt_match(arg, "--scale", &iv)) {
            if (!iv) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "--scale requires a value\n");
                    return 2;
                }
                iv = argv[++i];
            }
            if (host_parse_scale(iv, &cli.scale_mode) != 0) {
                fprintf(stderr, "invalid --scale value '%s' "
                        "(expected auto, 1, 2, 3 or fit)\n", iv);
                return 2;
            }
            cli.scale_set = 1;
        } else if (host_opt_match(arg, "--volume", &iv)) {
            if (!iv) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "--volume requires a value\n");
                    return 2;
                }
                iv = argv[++i];
            }
            if (host_parse_volume(iv, &cli.volume) != 0) {
                fprintf(stderr, "invalid --volume value '%s' "
                        "(expected integer 0..100)\n", iv);
                return 2;
            }
            cli.volume_set = 1;
        } else if (host_opt_match(arg, "--sound", &iv)) {
            if (!iv) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "--sound requires a value\n");
                    return 2;
                }
                iv = argv[++i];
            }
            if (host_parse_sound(iv, &cli.sound_mode, &cli.sound_letter) != 0) {
                fprintf(stderr, "invalid --sound value '%s' "
                        "(expected auto, config, adlib, sb, pc, covox, tandy "
                        "or none)\n", iv);
                return 2;
            }
            cli.sound_set = 1;
        } else if (host_opt_match(arg, "--screenshot-format", &iv)) {
            if (!iv) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "--screenshot-format requires a value\n");
                    return 2;
                }
                iv = argv[++i];
            }
            if (screenshot_parse_format(iv, &cli.screenshot_format) != 0) {
                fprintf(stderr, "invalid --screenshot-format value '%s' "
                        "(expected png or bmp)\n", iv);
                return 2;
            }
            cli.screenshot_format_set = 1;
        } else if (host_opt_match(arg, "--enhance", &iv)) {
            if (!iv) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "--enhance requires a feature list\n");
                    return 2;
                }
                iv = argv[++i];
            }
            if (!*iv) {
                fprintf(stderr, "--enhance requires a feature list\n");
                return 2;
            }
            if (strlen(iv) >= sizeof cli.enhance) {
                fprintf(stderr, "--enhance value is too long\n");
                return 2;
            }
            if (enhancements_check_spec(iv) != 0) {
                fprintf(stderr, "invalid --enhance value '%s': %s\n", iv,
                        enhancements_last_error());
                return 2;
            }
            snprintf(cli.enhance, sizeof cli.enhance, "%s", iv);
            cli.enhance_set = 1;
        } else if (!strcmp(arg, "--no-enhance")) {
            cli.enhance[0] = '\0';
            cli.enhance_set = 1;
        } else if (!strcmp(arg, "--fullscreen")) {
            cli.fullscreen = 1;
            cli.fullscreen_set = 1;
        } else if (!strcmp(arg, "--windowed")) {
            cli.fullscreen = 0;
            cli.fullscreen_set = 1;
        } else if (!strcmp(arg, "--mute")) {
            cli.mute = 1;
            cli.mute_set = 1;
        } else if (!strcmp(arg, "--no-mute")) {
            cli.mute = 0;
            cli.mute_set = 1;
        } else if (!strcmp(arg, "--save-backups")) {
            cli.save_backups = 1;
            cli.save_backups_set = 1;
        } else if (!strcmp(arg, "--no-save-backups")) {
            cli.save_backups = 0;
            cli.save_backups_set = 1;
        } else if (!strcmp(arg, "--substitute-resources")) {
            cli.substitute_resources = 1;
            cli.substitute_resources_set = 1;
        } else if (!strcmp(arg, "--no-substitute-resources")) {
            cli.substitute_resources = 0;
            cli.substitute_resources_set = 1;
        } else {
            fprintf(stderr, "error: unknown option '%s' (try --help)\n", arg);
            return 2;
        }
    }

    HostUiSource scale_src = cli.scale_set ? HOST_UI_SRC_CLI :
        (prefs.scale_set ? HOST_UI_SRC_PREFS : HOST_UI_SRC_DEFAULT);
    enum HostScaleMode scale_mode = cli.scale_set ? cli.scale_mode :
        (prefs.scale_set ? prefs.scale_mode : HOST_SCALE_AUTO);
    HostUiSource fullscreen_src = cli.fullscreen_set ? HOST_UI_SRC_CLI :
        (prefs.fullscreen_set ? HOST_UI_SRC_PREFS : HOST_UI_SRC_DEFAULT);
    int fullscreen = cli.fullscreen_set ? cli.fullscreen :
        (prefs.fullscreen_set ? prefs.fullscreen : 0);

    const char *game_dir = NULL;
    HostUiSource game_dir_src = HOST_UI_SRC_DEFAULT;
    if (cli.game_dir) {
        game_dir = cli.game_dir;
        game_dir_src = HOST_UI_SRC_CLI;
        if (!*game_dir) {
            fprintf(stderr, "game directory is empty; pass --game-dir <dir> or set SIMEARTH_DIR\n");
            return 2;
        }
    } else {
        const char *env_dir = getenv("SIMEARTH_DIR");
        if (env_dir && *env_dir) {
            game_dir = env_dir;
            game_dir_src = HOST_UI_SRC_ENV;
        } else if (prefs.game_dir_set && prefs.game_dir[0]) {
            game_dir = prefs.game_dir;
            game_dir_src = HOST_UI_SRC_PREFS;
        } else {
#ifdef __WIIU__
            /* WUHB content is mounted at /vol/content.  If this is a loose
             * RPX launched from the SD card, fall back to the same app folder
             * where writes (saves) are stored. */
            game_dir = "/vol/content";
            {
                char probe[1200];
                if (host_find_file_ci("/vol/content", "SIMEARTH.EXE",
                                      probe, sizeof probe) != 0 &&
                    host_find_file_ci("/vol/external01/wiiu/apps/lovelock",
                                      "SIMEARTH.EXE", probe,
                                      sizeof probe) == 0)
                    game_dir = "/vol/external01/wiiu/apps/lovelock";
            }
#elif defined(_WIN32)
            game_dir = "C:\\Users\\steph\\Documents\\emulators\\emulators\\DOS\\roms\\SimEarth";
#else
            game_dir = ".";
#endif
        }
    }
    if (!game_dir || !*game_dir) {
        fprintf(stderr, "game directory is empty; pass --game-dir <dir> or set SIMEARTH_DIR\n");
        return 2;
    }

    /* Effective overlay values + their precedence source before we export any
     * prefs into the environment (so UI shows CLI > env > prefs > default and
     * locks CLI/env-fixed rows clearly). */
    HostUiSource volume_src = HOST_UI_SRC_DEFAULT;
    int volume_effective = 100;
    const char *env_volume_orig = getenv("SIMEARTH_VOLUME");
    if (cli.volume_set) {
        volume_effective = cli.volume;
        volume_src = HOST_UI_SRC_CLI;
    } else if (env_volume_orig && *env_volume_orig) {
        volume_effective = host_env_volume_effective(env_volume_orig);
        volume_src = HOST_UI_SRC_ENV;
    } else if (prefs.volume_set) {
        volume_effective = prefs.volume;
        volume_src = HOST_UI_SRC_PREFS;
    }
    HostUiSource mute_src = HOST_UI_SRC_DEFAULT;
    int mute_effective = 0;
    const char *env_mute_orig = getenv("SIMEARTH_MUTE");
    if (cli.mute_set) {
        mute_effective = cli.mute ? 1 : 0;
        mute_src = HOST_UI_SRC_CLI;
    } else if (env_mute_orig && *env_mute_orig) {
        mute_effective = host_env_mute_effective(env_mute_orig);
        mute_src = HOST_UI_SRC_ENV;
    } else if (prefs.mute_set) {
        mute_effective = prefs.mute ? 1 : 0;
        mute_src = HOST_UI_SRC_PREFS;
    }
    HostUiSource save_backups_src = HOST_UI_SRC_DEFAULT;
    int save_backups_effective = 1;
    const char *env_backups_orig = getenv("SIMEARTH_SAVE_BACKUPS");
    if (cli.save_backups_set) {
        save_backups_effective = cli.save_backups ? 1 : 0;
        save_backups_src = HOST_UI_SRC_CLI;
    } else if (env_backups_orig && *env_backups_orig) {
        save_backups_effective = host_env_save_backups_effective(env_backups_orig);
        save_backups_src = HOST_UI_SRC_ENV;
    } else if (prefs.save_backups_set) {
        save_backups_effective = prefs.save_backups ? 1 : 0;
        save_backups_src = HOST_UI_SRC_PREFS;
    }
    HostUiSource substitute_src = HOST_UI_SRC_DEFAULT;
    int substitute_effective = 0;
    const char *env_subst_orig = getenv("SIMEARTH_SUBSTITUTE_RESOURCES");
    if (cli.substitute_resources_set) {
        substitute_effective = cli.substitute_resources ? 1 : 0;
        substitute_src = HOST_UI_SRC_CLI;
    } else if (env_subst_orig && *env_subst_orig) {
        substitute_effective = host_env_substitute_effective(env_subst_orig);
        substitute_src = HOST_UI_SRC_ENV;
    } else if (prefs.substitute_resources_set) {
        substitute_effective = prefs.substitute_resources ? 1 : 0;
        substitute_src = HOST_UI_SRC_PREFS;
    }

    /* Export host audio/save preferences before any runtime/audio/guest init.
     * Precedence: explicit CLI option > existing environment > host prefs. */
    int forward_volume = -1, forward_mute = -1, forward_backups = -1;
    int forward_substitute = -1;
    if (cli.volume_set) forward_volume = cli.volume;
    else if (!env_volume_orig && prefs.volume_set)
        forward_volume = prefs.volume;
    if (forward_volume >= 0 &&
        host_export_int_env("SIMEARTH_VOLUME", forward_volume) != 0) {
        fprintf(stderr, "error: failed to set SIMEARTH_VOLUME\n");
        return 2;
    }
    if (cli.mute_set) forward_mute = cli.mute;
    else if (!env_mute_orig && prefs.mute_set)
        forward_mute = prefs.mute;
    if (forward_mute >= 0 &&
        host_export_int_env("SIMEARTH_MUTE", forward_mute) != 0) {
        fprintf(stderr, "error: failed to set SIMEARTH_MUTE\n");
        return 2;
    }
    if (cli.save_backups_set) forward_backups = cli.save_backups;
    else if (!env_backups_orig && prefs.save_backups_set)
        forward_backups = prefs.save_backups;
    if (forward_backups >= 0 &&
        host_export_int_env("SIMEARTH_SAVE_BACKUPS", forward_backups) != 0) {
        fprintf(stderr, "error: failed to set SIMEARTH_SAVE_BACKUPS\n");
        return 2;
    }
    if (cli.substitute_resources_set) forward_substitute = cli.substitute_resources;
    else if (!env_subst_orig && prefs.substitute_resources_set)
        forward_substitute = prefs.substitute_resources;
    if (forward_substitute >= 0 &&
        host_export_int_env("SIMEARTH_SUBSTITUTE_RESOURCES",
                            forward_substitute) != 0) {
        fprintf(stderr, "error: failed to set SIMEARTH_SUBSTITUTE_RESOURCES\n");
        return 2;
    }
    /* Sound-system selection: CLI > SIMEARTH_SOUND > host prefs > auto. */
    int sound_mode = HOST_SOUND_AUTO;
    char sound_letter = 'A';
    HostUiSource sound_src = HOST_UI_SRC_DEFAULT;
    if (cli.sound_set) {
        sound_mode = cli.sound_mode;
        sound_letter = cli.sound_letter;
        sound_src = HOST_UI_SRC_CLI;
    } else {
        const char *env_sound = getenv("SIMEARTH_SOUND");
        if (env_sound && *env_sound) {
            if (host_parse_sound(env_sound, &sound_mode, &sound_letter) != 0) {
                fprintf(stderr, "invalid SIMEARTH_SOUND value '%s' "
                        "(expected auto, config, adlib, sb, pc, covox, tandy "
                        "or none)\n", env_sound);
                return 2;
            }
            sound_src = HOST_UI_SRC_ENV;
        } else if (prefs.sound_set) {
            sound_mode = prefs.sound_mode;
            sound_letter = prefs.sound_letter;
            sound_src = HOST_UI_SRC_PREFS;
        }
    }
    sim_set_config_sound_policy(sound_mode, sound_letter);
    /* F12 file format: CLI > SIMEARTH_SCREENSHOT_FORMAT > prefs > png. */
    const char *shot_src = "default";
    const char *env_shot = getenv("SIMEARTH_SCREENSHOT_FORMAT");
    if (cli.screenshot_format_set) {
        g_host_screenshot_format = cli.screenshot_format;
        shot_src = "cli";
    } else if (env_shot && *env_shot) {
        if (screenshot_parse_format(env_shot, &g_host_screenshot_format) != 0) {
            fprintf(stderr, "invalid SIMEARTH_SCREENSHOT_FORMAT value '%s' "
                    "(expected png or bmp)\n", env_shot);
            return 2;
        }
        shot_src = "env";
    } else if (prefs.screenshot_format_set) {
        g_host_screenshot_format = prefs.screenshot_format;
        shot_src = "prefs";
    }
    g_host_scale_mode = scale_mode;
    g_host_fullscreen_start = fullscreen;
    /* Real host keyboard remap: CLI > existing SIMEARTH_KEYMAP > prefs.
     * Scripted SIMEARTH_KEYS/SIMEARTH_KEY_SCRIPT AX words bypass this map. */
    keymap_init(&g_host_keymap);
    const char *keymap_path = NULL;
    HostUiSource keymap_src = HOST_UI_SRC_DEFAULT;
    if (cli.keymap_set) {
        keymap_path = cli.keymap;
        keymap_src = HOST_UI_SRC_CLI;
    } else {
        const char *env_km = getenv("SIMEARTH_KEYMAP");
        if (env_km && *env_km) {
            keymap_path = env_km;
            keymap_src = HOST_UI_SRC_ENV;
        } else if (prefs.keymap_set && prefs.keymap[0]) {
            keymap_path = prefs.keymap;
            keymap_src = HOST_UI_SRC_PREFS;
        }
    }
    if (keymap_path) {
        char km_err[512];
        km_err[0] = '\0';
        if (keymap_load_file(keymap_path, &g_host_keymap,
                             km_err, sizeof km_err) != 0) {
            fprintf(stderr, "error: %s\n",
                    km_err[0] ? km_err : "invalid keymap file");
            return 2;
        }
    }

    /* Opt-in enhancement layer: CLI > existing SIMEARTH_ENHANCE env > prefs >
     * default off.  Invalid specs fail clearly before any runtime/guest init. */
    char enhance_final[256];
    enhance_final[0] = '\0';
    HostUiSource enhance_src = HOST_UI_SRC_DEFAULT;
    if (cli.enhance_set) {
        snprintf(enhance_final, sizeof enhance_final, "%s", cli.enhance);
        enhance_src = HOST_UI_SRC_CLI;
    } else {
        const char *env_enh = getenv("SIMEARTH_ENHANCE");
        if (env_enh) {
            if (strlen(env_enh) >= sizeof enhance_final) {
                fprintf(stderr, "SIMEARTH_ENHANCE is too long\n");
                return 2;
            }
            snprintf(enhance_final, sizeof enhance_final, "%s", env_enh);
            enhance_src = HOST_UI_SRC_ENV;
        } else if (prefs.enhance_set) {
            snprintf(enhance_final, sizeof enhance_final, "%s", prefs.enhance);
            enhance_src = HOST_UI_SRC_PREFS;
        }
    }
    if (enhancements_configure(enhance_final) != 0) {
        fprintf(stderr, "invalid enhancement configuration: %s\n",
                enhancements_last_error());
        return 2;
    }
    if (trace_enabled()) {
        const char *ev = getenv("SIMEARTH_VOLUME");
        const char *em = getenv("SIMEARTH_MUTE");
        const char *eb = getenv("SIMEARTH_SAVE_BACKUPS");
        trace_log("[HOST] prefs=%s scale=%s fullscreen=%d "
                  "volume=%s mute=%s save_backups=%s\n",
                  prefs_path[0] ? prefs_path : "-",
                  host_scale_name(scale_mode), fullscreen,
                  ev ? ev : "unset", em ? em : "unset",
                  eb ? eb : "unset");
        char sound_desc[16] = "auto";
        const char *sound_name = host_sound_name(sound_mode, sound_letter,
                                                  sound_desc,
                                                  sizeof sound_desc);
        trace_log("[HOST] sound=%s\n", sound_name);
        trace_log("[HOST] screenshot_format=%s source=%s\n",
                  screenshot_format_name(g_host_screenshot_format), shot_src);
        trace_log("[HOST] keymap=%s entries=%d\n",
                  keymap_path ? keymap_path : "-", g_host_keymap.count);
    }
    host_log_line("Lovelock %s starting: game_dir=%s data_dir=%s\n",
                  SIMEARTH_VERSION, game_dir,
                  data_dir_set ? data_dir : "-");

    char game_dir_abs[1024];
    if (host_make_abs(game_dir, game_dir_abs, sizeof game_dir_abs) != 0) {
        fprintf(stderr, "cannot resolve game directory '%s'\n", game_dir);
        return 2;
    }
    game_dir = game_dir_abs;

    const char *exe_arg = NULL;
    HostUiSource exe_src = HOST_UI_SRC_DEFAULT;
    if (cli.exe_arg) {
        exe_arg = cli.exe_arg;
        exe_src = HOST_UI_SRC_CLI;
    } else if (prefs.exe_set && prefs.exe[0]) {
        exe_arg = prefs.exe;
        exe_src = HOST_UI_SRC_PREFS;
    }
    char exe_arg_abs[1024];
    if (exe_arg) {
        if (host_make_abs(exe_arg, exe_arg_abs, sizeof exe_arg_abs) != 0) {
            fprintf(stderr, "cannot resolve executable path '%s'\n", exe_arg);
            return 2;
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
        fprintf(stderr, "game directory or executable path is too long (max %u chars)\n",
                (unsigned)(sizeof exe_path - 1));
        return 2;
    }
    if (data_dir_set && host_chdir(data_dir) != 0) {
        fprintf(stderr, "cannot enter data directory '%s'\n", data_dir);
        return 2;
    }
#ifdef __WIIU__
    host_log_line("Lovelock %s Wii U boot: data_dir=%s game_dir=%s\n",
                  SIMEARTH_VERSION, data_dir_set ? data_dir : "(cwd)", game_dir);
#endif
    const char *wd = getenv("SIMEARTH_WATCHDOG");
    if (wd) g_watchdog_secs = atoi(wd);
    const char *sm = getenv("SIMEARTH_SNAP_MS");
    if (sm) g_snap_ms = atoi(sm);
    parse_virtual_script();

    /* Crash reporting: bounded console tee + host fault guard + metadata.
     * Installed before guest image/resource validation so fatal validation
     * failures also have captured console output in the report. */
    char crash_settings[1024];
    {
        char crash_sound_buf[16];
        const char *crash_sound_desc =
            host_sound_name(sound_mode, sound_letter, crash_sound_buf,
                            sizeof crash_sound_buf);
        const char *cv = getenv("SIMEARTH_VOLUME");
        const char *cm = getenv("SIMEARTH_MUTE");
        const char *cb = getenv("SIMEARTH_SAVE_BACKUPS");
        snprintf(crash_settings, sizeof crash_settings,
                 "scale=%s fullscreen=%d sound=%s enhance=%s\n"
                 "volume=%s mute=%s save_backups=%s\n"
                 "game_dir=%s\n"
                 "prefs=%s data_dir=%s\n"
                 "keymap=%s",
                 host_scale_name(scale_mode), fullscreen, crash_sound_desc,
                 enhance_final[0] ? enhance_final : "(none)",
                 cv ? cv : "unset", cm ? cm : "unset", cb ? cb : "unset",
                 game_dir,
                 prefs_path[0] ? prefs_path : "(none)",
                 data_dir_set ? data_dir : "(cwd)",
                 keymap_path ? keymap_path : "(none)");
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
    sim_runtime_set_game_dir(game_dir);
    video_init();
    if (sim_load_image(&cpu, exe_path) != 0) {
        crash_report_handle_validation_failure("Failed to load SIMEARTH.EXE image");
        crash_report_shutdown();
        return 1;
    }
    if (sim_validate_resources() != 0) {
        crash_report_handle_validation_failure("Game resource validation failed");
        crash_report_shutdown();
        return 1;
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
    platform_ui_init();
    audio_init();
    enhancements_dispatch_audio_init(&cpu);

    /* Host settings overlay (F9): initialize with the merged effective values
     * and their precedence source (CLI > env > prefs > default). */
    {
        HostUiHost hui;
        memset(&hui, 0, sizeof hui);
        hui.prefs_path = prefs_path;
        hui.validate = host_ui_validate_cb;
        hui.apply = host_ui_apply_cb;
        hui.opened = ui_host_ui_opened;
        hui.closed = ui_host_ui_closed;
        hui.log = ui_host_ui_log;
        host_ui_init(&g_host_ui, &hui);
        char num[32];
        char snd[16];
        host_ui_set_initial(&g_host_ui, HOST_UI_SET_SCALE,
                            host_scale_name(scale_mode), scale_src);
        snprintf(num, sizeof num, "%d", fullscreen);
        host_ui_set_initial(&g_host_ui, HOST_UI_SET_FULLSCREEN, num,
                            fullscreen_src);
        snprintf(num, sizeof num, "%d", volume_effective);
        host_ui_set_initial(&g_host_ui, HOST_UI_SET_VOLUME, num, volume_src);
        snprintf(num, sizeof num, "%d", mute_effective);
        host_ui_set_initial(&g_host_ui, HOST_UI_SET_MUTE, num, mute_src);
        snprintf(num, sizeof num, "%d", save_backups_effective);
        host_ui_set_initial(&g_host_ui, HOST_UI_SET_SAVE_BACKUPS, num,
                            save_backups_src);
        const char *snd_name = host_sound_name(sound_mode, sound_letter, snd,
                                               sizeof snd);
        host_ui_set_initial(&g_host_ui, HOST_UI_SET_SOUND, snd_name, sound_src);
        snprintf(num, sizeof num, "%d", substitute_effective);
        host_ui_set_initial(&g_host_ui, HOST_UI_SET_SUBSTITUTE_RESOURCES, num,
                            substitute_src);
        host_ui_set_initial(&g_host_ui, HOST_UI_SET_ENHANCE,
                            enhance_final[0] ? enhance_final : "none",
                            enhance_src);
        host_ui_set_initial(&g_host_ui, HOST_UI_SET_GAME_DIR, game_dir,
                            game_dir_src);
        host_ui_set_initial(&g_host_ui, HOST_UI_SET_EXE,
                            exe_arg ? exe_arg : "", exe_src);
        host_ui_set_initial(&g_host_ui, HOST_UI_SET_KEYMAP,
                            keymap_path ? keymap_path : "", keymap_src);
        ui_headless_client_init();
        ui_clipboard_init();
    }

    printf("booting recompiled SimEarth from entry %04X:%04X...\n", cpu.cs, cpu.ip);
    fflush(stdout);
#ifdef _WIN32
    /* 1ms timer resolution so the fn_1AF13 idle-wait throttle's Sleep(1)
     * sleeps ~1ms rather than the default ~15ms system tick. */
    timeBeginPeriod(1);
#endif
#ifdef _WIN32
    CreateThread(NULL, 0, tick_thread, NULL, 0, NULL);
    CreateThread(NULL, 0, watchdog_thread, NULL, 0, NULL);
#elif defined(__WIIU__)
    /* No pthreads on Wii U: tick_pump_once() and wiiu_watchdog_poll() run
     * cooperatively from platform_ui_poll() on the main thread. */
#else
    pthread_t th_tick, th_watch;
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
    audio_shutdown();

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
    if (host_fault) {
        final_code = crash_report_handle_host_fault();
    } else if (g_sim_exit_code != 0) {
        char ckind[64], csum[256];
        crash_report_classify_guest_exit(g_sim_exit_code, ckind,
                                         sizeof ckind, csum, sizeof csum);
        final_code = crash_report_handle_fatal(ckind, csum,
                                               g_sim_exit_code & 0xFF);
    } else if (g_restart_pending) {
        char restart_err[512];
        restart_err[0] = '\0';
        host_log_line("Lovelock %s restarting child process after clean shutdown\n",
                      SIMEARTH_VERSION);
        if (trace_enabled())
            trace_log("[UI] host_restart_spawn\n");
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
    host_log_line("Lovelock %s exiting: code=%d\n", SIMEARTH_VERSION,
                  final_code & 0xFF);
#ifdef _WIN32
    timeEndPeriod(1);
#endif
    return final_code & 0xFF;
}
