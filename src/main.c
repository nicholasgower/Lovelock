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
#endif

void platform_sleep_ms(unsigned ms)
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

/* ---- host-only options and preferences --------------------------------
 * Host presentation/feature controls only: never write SIMEARTH.CFG or any
 * file in the game directory, and keep the default (no options/prefs) path
 * identical to the authentic 2x/1x windowed behavior. */
#ifndef SIMEARTH_VERSION
#define SIMEARTH_VERSION "0.4.1"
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
static int g_ui_screenshot_req = 0;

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
    "# Separate from SIMEARTH.CFG; edit by hand.  Values below are commented\n"
    "# out so this default file keeps the built-in behavior unchanged.\n"
    "\n"
    "# scale = fit            # auto | 1 | 2 | 3 | fit (auto: 2x if it fits, else 1x)\n"
    "# fullscreen = false     # true/false, on/off, 1/0\n"
    "\n"
    "# volume = 70            # 0..100 -> SIMEARTH_VOLUME\n"
    "# mute = off             # -> SIMEARTH_MUTE\n"
    "# save_backups = on      # -> SIMEARTH_SAVE_BACKUPS\n"
    "# sound = auto           # auto | config | adlib | sb | pc | covox | tandy | none\n"
    "# enhance = guest-trace # comma-separated features (docs/ENHANCEMENTS.md)\n"
    "\n"
    "# game_dir = C:\\path\\to\\SimEarth  # used when --game-dir/SIMEARTH_DIR unset\n"
    "# keymap = C:\\path\\to\\keys.map    # optional host key remap file\n";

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
#else
        int rc = mkdir(tmp, 0777);
#endif
        tmp[i] = save;
        if (rc != 0 && errno != EEXIST) return -1;
    }
#ifdef _WIN32
    int rc = _mkdir(tmp);
#else
    int rc = mkdir(tmp, 0777);
#endif
    return (rc == 0 || errno == EEXIST) ? 0 : -1;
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
        "  --exe FILE              override SIMEARTH.EXE path\n"
        "\n"
        "Host window:\n"
        "  --scale auto|1|2|3|fit  integer window scale (default: auto = 2x if\n"
        "                          it fits, else 1x; fit = largest integer scale)\n"
        "  --fullscreen            start in borderless/desktop fullscreen\n"
        "  --windowed              start windowed (default)\n"
        "  Alt+Enter / F11         toggle host fullscreen (not sent to the guest)\n"
        "  F12                     write work/screenshot_NNN.bmp (host only)\n"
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
        "                          SIMEARTH_SUBSTITUTE_RESOURCES=1 / 0; serve\n"
        "                          documented fallback lcegaIA/monoIA/tdygaIA\n"
        "                          resources from a private temp dir (HCEGAIA\n"
        "                          copies + embedded BIOS 8x8 font + blank\n"
        "                          tile/palette fallback; original game dir\n"
        "                          untouched; not authentic artwork/fonts)\n"
        "\n"
        "Host enhancements (opt-in, default off; see docs/ENHANCEMENTS.md):\n"
        "  --enhance LIST          comma-separated features: guest-trace,\n"
        "                          mute-focus (or none; env SIMEARTH_ENHANCE)\n"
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
static uint8_t g_ui_rgb[1024 * 1024 * 3];
static int g_ui_w = 640, g_ui_h = 350;

/* The interactive window follows the active video mode's native resolution:
 * default auto is the historic 2x integer scale when it fits the desktop work
 * area, otherwise 1x (so mode E remains 1280x700).  --scale/prefs can select
 * fixed 1x/2x/3x or fit (largest integer scale that fits).  Guest framebuffer
 * pixels and BMP snapshots are independent of host window scaling. */
static int g_ui_video_w, g_ui_video_h;

#ifdef SIMEARTH_USE_SDL2
static SDL_Window *g_sdl_win;
static SDL_Renderer *g_sdl_ren;
static SDL_Texture *g_sdl_tex;
static SDL_Cursor *g_sdl_blank_cursor;
static int g_sdl_tex_w, g_sdl_tex_h;
static uint32_t g_sdl_argb[1024 * 1024];
static int g_sdl_fullscreen;
static int g_sdl_shortcut_enter;
static int g_sdl_alt_down;
static int g_sdl_alt_pending, g_sdl_alt_forwarded;
static uint32_t g_sdl_alt_id;
static uint16_t g_sdl_alt_ax;
#elif defined(_WIN32)
static HWND g_ui_hwnd;
static int g_ui_closed;
static int g_ui_file_dialog_modal;
static uint8_t g_ui_bgr[1024 * 1024 * 3];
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

static void ui_release_all_input(void)
{
    ui_pending_cancel();
    ui_guest_keys_release_all();
#ifdef SIMEARTH_HAS_REAL_INPUT
    ui_mouse_release_all();
#endif
}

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

/* Host-only F12 screenshot: writes the current guest framebuffer through the
 * existing video_snapshot() BMP path under work/, without touching or
 * replacing the game's own File -> Snapshot PCX menu. */
static void ui_take_screenshot(void)
{
    if (!g_cpu || !g_cpu->mem) return;
    ensure_work_dir();
    char path[256];
    path[0] = '\0';
    for (int n = 1; n < 1000; n++) {
        snprintf(path, sizeof path, "work/screenshot_%03d.bmp", n);
        FILE *f = fopen(path, "rb");
        if (!f) break;
        fclose(f);
        path[0] = '\0';
    }
    if (!path[0])
        snprintf(path, sizeof path, "work/screenshot.bmp");
    video_snapshot(g_cpu, path);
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

static void sdl_update_mouse(int mx, int my, int button, int down)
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
            int gx = dw > 0 ? ((px - dx) * 640) / dw : 0;
            int gy = dh > 0 ? ((py - dy) * 350) / dh : 0;
            if (gx < 0) gx = 0;
            if (gx > 639) gx = 639;
            if (gy < 0) gy = 0;
            if (gy > 349) gy = 349;
            ui_mouse_raw(gx, gy, button, down);
            return;
        }
    }
    int ww = 1280, wh = 700;
    if (g_sdl_win) SDL_GetWindowSize(g_sdl_win, &ww, &wh);
    if (ww <= 0) ww = 1280;
    if (wh <= 0) wh = 700;
    int gx = 0, gy = 0;
    if (ui_map_client_point(mx, my, ww, wh, 640, 350, &gx, &gy))
        ui_mouse_raw(gx, gy, button, down);
}

static void sdl_set_fullscreen(int on)
{
    if (!g_sdl_win) return;
    on = on ? 1 : 0;
    if (g_sdl_fullscreen == on) return;
    g_sdl_fullscreen = on;
    SDL_SetWindowFullscreen(g_sdl_win,
        on ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    if (!on) {
        int vw = g_ui_video_w > 0 ? g_ui_video_w : g_ui_w;
        int vh = g_ui_video_h > 0 ? g_ui_video_h : g_ui_h;
        int cw, ch;
        ui_target_client_size(vw, vh, &cw, &ch);
        SDL_SetWindowSize(g_sdl_win, cw, ch);
    }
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
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
    int cw, ch;
    ui_target_client_size(640, 350, &cw, &ch);
    g_sdl_win = SDL_CreateWindow("Lovelock",
                                 SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                 cw, ch, SDL_WINDOW_RESIZABLE);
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
    SDL_SetRenderDrawColor(g_sdl_ren, 0, 0, 0, 255);
    SDL_StartTextInput();
    sdl_install_blank_cursor();
    g_ui_active = 1;
    if (g_host_fullscreen_start) sdl_set_fullscreen(1);
}

static void sdl_present(CPU *cpu)
{
    if (!g_ui_active || !cpu || !cpu->mem) return;
    video_get_size(&g_ui_w, &g_ui_h);
    if (g_ui_w <= 0 || g_ui_h <= 0 || g_ui_w > 1024 || g_ui_h > 1024) return;
    if (g_ui_w != g_ui_video_w || g_ui_h != g_ui_video_h) {
        g_ui_video_w = g_ui_w;
        g_ui_video_h = g_ui_h;
        if (g_sdl_win && !g_sdl_fullscreen) {
            int cw, ch;
            ui_target_client_size(g_ui_w, g_ui_h, &cw, &ch);
            SDL_SetWindowSize(g_sdl_win, cw, ch);
        }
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
    SDL_RenderPresent(g_sdl_ren);
    enhancements_dispatch_video_present(cpu, g_ui_w, g_ui_h);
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
            case SDL_WINDOWEVENT:
                if (ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                    ui_focus_changed(0);
                    g_sdl_alt_down = 0;
                    g_sdl_alt_pending = 0;
                    g_sdl_alt_forwarded = 0;
                    g_sdl_shortcut_enter = 0;
                } else if (ev.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                    ui_focus_changed(1);
                }
                break;
            case SDL_TEXTINPUT:
                if (g_pending_key.active && !g_pending_key.made) {
                    size_t tn = strlen(ev.text.text);
                    uint32_t cp = keymap_utf8_first(ev.text.text, tn);
                    ui_pending_text(cp);
                }
                break;
            case SDL_KEYDOWN: {
                SDL_Scancode sc = ev.key.keysym.scancode;
                SDL_Keycode sym = ev.key.keysym.sym;
                Uint8 mod = ev.key.keysym.mod;
                if (sym == SDLK_LALT || sym == SDLK_RALT) {
                    if (!ev.key.repeat) {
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
                    break;
                }
                if (sym == SDLK_RETURN || sym == SDLK_KP_ENTER) {
                    if ((mod & KMOD_ALT) ||
                        (SDL_GetModState() & KMOD_ALT) || g_sdl_alt_down) {
                        if (!ev.key.repeat) {
                            g_sdl_shortcut_enter = 1;
                            sdl_toggle_fullscreen();
                        }
                        break;
                    }
                } else if (sym == SDLK_F11) {
                    if (!ev.key.repeat) sdl_toggle_fullscreen();
                    break;
                } else if (sym == SDLK_F12) {
                    if (!ev.key.repeat) g_ui_screenshot_req = 1;
                    break;
                }
                if (ev.key.repeat) break;
                ui_pending_resolve();
                if (g_sdl_alt_pending && !g_sdl_alt_forwarded) {
                    ui_guest_key_make_id(g_sdl_alt_id, g_sdl_alt_ax);
                    g_sdl_alt_forwarded = 1;
                    g_sdl_alt_pending = 0;
                }
                uint8_t scan = sdl_key_scan(sc, sym);
                if (!scan) break;
                uint32_t id = sc ? ((uint32_t)sc | 0x10000u)
                                 : ((uint32_t)scan | 0x20000u);
                const struct KeyRemapEntry *r = keymap_find(&g_host_keymap,
                                                            scan);
                if (r) {
                    if (trace_enabled())
                        trace_log("[HOST] keymap host=%02X ax=%04X\n",
                                  scan, r->guest_ax);
                    ui_guest_key_make_id(id, r->guest_ax);
                    break;
                }
                uint8_t fixed = 0;
                if (sdl_immediate_ascii(sc, sym, &fixed)) {
                    ui_guest_key_make_id(id,
                        (uint16_t)(((unsigned)scan << 8) | fixed));
                    break;
                }
                uint8_t fallback = sdl_fallback_ascii(sym, sc, mod);
                ui_pending_begin(id, scan, fallback);
                break;
            }
            case SDL_KEYUP: {
                SDL_Scancode sc = ev.key.keysym.scancode;
                SDL_Keycode sym = ev.key.keysym.sym;
                if (sym == SDLK_LALT || sym == SDLK_RALT) {
                    if (g_sdl_alt_forwarded)
                        ui_guest_key_break_id(g_sdl_alt_id);
                    g_sdl_alt_down = 0;
                    g_sdl_alt_pending = 0;
                    g_sdl_alt_forwarded = 0;
                    break;
                }
                if ((sym == SDLK_RETURN || sym == SDLK_KP_ENTER) &&
                    g_sdl_shortcut_enter) {
                    g_sdl_shortcut_enter = 0;
                    break;
                }
                if (sym == SDLK_F11 || sym == SDLK_F12) break;
                uint8_t scan = sdl_key_scan(sc, sym);
                if (!scan) break;
                uint32_t id = sc ? ((uint32_t)sc | 0x10000u)
                                 : ((uint32_t)scan | 0x20000u);
                if (ui_pending_keyup(id)) break;
                ui_guest_key_break_id(id);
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
    ui_pending_resolve();
    if (g_ui_screenshot_req) {
        g_ui_screenshot_req = 0;
        ui_take_screenshot();
    }
    static unsigned long last_present;
    unsigned long now = host_ms();
    if (now - last_present >= 33) {
        last_present = now;
        sdl_present(cpu);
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

static void ui_update_mouse(HWND hwnd, LPARAM lp, int set_button, int down)
{
    RECT rc;
    GetClientRect(hwnd, &rc);
    int cw = rc.right - rc.left, chh = rc.bottom - rc.top;
    if (cw <= 0 || chh <= 0) return;
    int hx = (int)(short)LOWORD(lp), hy = (int)(short)HIWORD(lp);
    if (g_win_fullscreen && g_ui_w > 0 && g_ui_h > 0) {
        int dx, dy, dw, dh, s;
        if (win32_fullscreen_rect(cw, chh, g_ui_w, g_ui_h,
                                  &dx, &dy, &dw, &dh, &s)) {
            int gx = dw > 0 ? ((hx - dx) * 640) / dw : 0;
            int gy = dh > 0 ? ((hy - dy) * 350) / dh : 0;
            if (gx < 0) gx = 0;
            if (gx > 639) gx = 639;
            if (gy < 0) gy = 0;
            if (gy > 349) gy = 349;
            ui_mouse_raw(gx, gy, set_button, down);
            return;
        }
    }
    int gx = 0, gy = 0;
    if (ui_map_client_point(hx, hy, cw, chh, 640, 350, &gx, &gy))
        ui_mouse_raw(gx, gy, set_button, down);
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
        if (!g_win_prev_maximized) {
            int vw = g_ui_video_w > 0 ? g_ui_video_w : g_ui_w;
            int vh = g_ui_video_h > 0 ? g_ui_video_h : g_ui_h;
            win32_apply_client_size(vw, vh);
        }
        SetWindowPos(g_ui_hwnd, NULL, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
                     SWP_NOACTIVATE | SWP_FRAMECHANGED);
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
                if (!repeat) g_ui_screenshot_req = 1;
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
            if (g_pending_key.active && !g_pending_key.made)
                ui_pending_text((uint32_t)(wp & 0xFFFF));
            return 0;
        }
        case WM_DEADCHAR:
            ui_pending_dead();
            return 0;
        case WM_SYSCHAR:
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
            ui_update_mouse(hwnd, lp, -1, 0);
            return 0;
        case WM_LBUTTONDOWN: ui_update_mouse(hwnd, lp, 0, 1); return 0;
        case WM_LBUTTONUP:   ui_update_mouse(hwnd, lp, 0, 0); return 0;
        case WM_RBUTTONDOWN: ui_update_mouse(hwnd, lp, 1, 1); return 0;
        case WM_RBUTTONUP:   ui_update_mouse(hwnd, lp, 1, 0); return 0;
        case WM_SETCURSOR:
            /* Hide the OS pointer over the game client area; the guest draws
             * its own software cursor.  Keep normal frame/resize cursors. */
            if (LOWORD(lp) == HTCLIENT) {
                SetCursor(NULL);
                return TRUE;
            }
            break;
        case WM_ERASEBKGND:  return 1;
        case WM_CLOSE:
            g_ui_closed = 1;
            return 0;
        case WM_DESTROY:
            win32_free_backbuffer();
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcA(hwnd, msg, wp, lp);
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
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

static void ui_present(CPU *cpu)
{
    if (!g_ui_active || !g_ui_hwnd || !cpu || !cpu->mem) return;
    video_get_size(&g_ui_w, &g_ui_h);
    if (g_ui_w <= 0 || g_ui_h <= 0 || g_ui_w > 1024 || g_ui_h > 1024) return;
    if (g_ui_w != g_ui_video_w || g_ui_h != g_ui_video_h) {
        g_ui_video_w = g_ui_w;
        g_ui_video_h = g_ui_h;
        if (!g_win_fullscreen)
            win32_apply_client_size(g_ui_w, g_ui_h);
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
    int cw = rc.right - rc.left, chh = rc.bottom - rc.top;
    if (cw <= 0 || chh <= 0) return;
    HDC dc = GetDC(g_ui_hwnd);
    if (!dc) return;
    if (!win32_ensure_backbuffer(dc, cw, chh)) {
        ReleaseDC(g_ui_hwnd, dc);
        return;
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
    if (g_win_fullscreen) {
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
    BitBlt(dc, 0, 0, cw, chh, mdc, 0, 0, SRCCOPY);
    ReleaseDC(g_ui_hwnd, dc);
    enhancements_dispatch_video_present(cpu, g_ui_w, g_ui_h);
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
    ui_target_client_size(640, 350, &cw, &ch);
    RECT r = { 0, 0, cw, ch };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    g_ui_hwnd = CreateWindowA("LovelockWindow", "Lovelock",
                              WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                              r.right - r.left, r.bottom - r.top,
                              NULL, NULL, wc.hInstance, NULL);
    if (g_ui_hwnd) {
        g_ui_active = 1;
        ShowWindow(g_ui_hwnd, SW_SHOW);
        UpdateWindow(g_ui_hwnd);
        if (g_host_fullscreen_start) ui_win32_set_fullscreen(1);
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
    ui_pending_resolve();
    if (g_ui_closed) {
        g_ui_active = 0;
        g_ui_closed = 0;
        if (g_ui_hwnd) { DestroyWindow(g_ui_hwnd); g_ui_hwnd = NULL; }
        sim_terminate(0);
        return;
    }
    if (g_ui_screenshot_req) {
        g_ui_screenshot_req = 0;
        ui_take_screenshot();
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

/* ---- host modal file dialog input safety / native window handle -------- */

void platform_file_dialog_begin(void)
{
#ifdef SIMEARTH_HAS_REAL_INPUT
    ui_release_all_input();
    ui_pending_cancel();
#ifdef SIMEARTH_USE_SDL2
    g_sdl_alt_down = 0;
    g_sdl_alt_pending = 0;
    g_sdl_alt_forwarded = 0;
    g_sdl_shortcut_enter = 0;
#elif defined(_WIN32)
    g_win_alt_pending = 0;
    g_win_alt_forwarded = 0;
    g_win_shortcut_enter = 0;
    g_ui_file_dialog_modal = 1;
#endif
#endif
}

void platform_file_dialog_leave(void)
{
#ifdef SIMEARTH_HAS_REAL_INPUT
    ui_release_all_input();
    ui_pending_cancel();
#ifdef SIMEARTH_USE_SDL2
    g_sdl_alt_down = 0;
    g_sdl_alt_pending = 0;
    g_sdl_alt_forwarded = 0;
    g_sdl_shortcut_enter = 0;
    /* Drop key/text/mouse events produced while the external dialog had
     * focus; window/quit events remain queued for normal handling. */
    SDL_FlushEvents(SDL_KEYDOWN, SDL_MOUSEWHEEL);
#elif defined(_WIN32)
    g_ui_file_dialog_modal = 0;
    g_win_alt_pending = 0;
    g_win_alt_forwarded = 0;
    g_win_shortcut_enter = 0;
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
    crash_report_sync_console();
    sim_substitute_resources_cleanup();
    platform_exit_process(3);
#ifdef _WIN32
    return 0;
#else
    return NULL;
#endif
}

int main(int argc, char **argv)
{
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
            !strcmp(arg, "--sound") ||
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

    enum HostScaleMode scale_mode = cli.scale_set ? cli.scale_mode :
        (prefs.scale_set ? prefs.scale_mode : HOST_SCALE_AUTO);
    int fullscreen = cli.fullscreen_set ? cli.fullscreen :
        (prefs.fullscreen_set ? prefs.fullscreen : 0);

    const char *game_dir = NULL;
    if (cli.game_dir) {
        game_dir = cli.game_dir;
        if (!*game_dir) {
            fprintf(stderr, "game directory is empty; pass --game-dir <dir> or set SIMEARTH_DIR\n");
            return 2;
        }
    } else {
        const char *env_dir = getenv("SIMEARTH_DIR");
        if (env_dir && *env_dir) {
            game_dir = env_dir;
        } else if (prefs.game_dir_set && prefs.game_dir[0]) {
            game_dir = prefs.game_dir;
        } else {
#ifdef _WIN32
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

    /* Export host audio/save preferences before any runtime/audio/guest init.
     * Precedence: explicit CLI option > existing environment > host prefs. */
    int forward_volume = -1, forward_mute = -1, forward_backups = -1;
    if (cli.volume_set) forward_volume = cli.volume;
    else if (!getenv("SIMEARTH_VOLUME") && prefs.volume_set)
        forward_volume = prefs.volume;
    if (forward_volume >= 0 &&
        host_export_int_env("SIMEARTH_VOLUME", forward_volume) != 0) {
        fprintf(stderr, "error: failed to set SIMEARTH_VOLUME\n");
        return 2;
    }
    if (cli.mute_set) forward_mute = cli.mute;
    else if (!getenv("SIMEARTH_MUTE") && prefs.mute_set)
        forward_mute = prefs.mute;
    if (forward_mute >= 0 &&
        host_export_int_env("SIMEARTH_MUTE", forward_mute) != 0) {
        fprintf(stderr, "error: failed to set SIMEARTH_MUTE\n");
        return 2;
    }
    if (cli.save_backups_set) forward_backups = cli.save_backups;
    else if (!getenv("SIMEARTH_SAVE_BACKUPS") && prefs.save_backups_set)
        forward_backups = prefs.save_backups;
    if (forward_backups >= 0 &&
        host_export_int_env("SIMEARTH_SAVE_BACKUPS", forward_backups) != 0) {
        fprintf(stderr, "error: failed to set SIMEARTH_SAVE_BACKUPS\n");
        return 2;
    }
    if (cli.substitute_resources_set &&
        host_export_int_env("SIMEARTH_SUBSTITUTE_RESOURCES",
                            cli.substitute_resources) != 0) {
        fprintf(stderr, "error: failed to set SIMEARTH_SUBSTITUTE_RESOURCES\n");
        return 2;
    }
    /* Sound-system selection: CLI > SIMEARTH_SOUND > host prefs > auto. */
    int sound_mode = HOST_SOUND_AUTO;
    char sound_letter = 'A';
    if (cli.sound_set) {
        sound_mode = cli.sound_mode;
        sound_letter = cli.sound_letter;
    } else {
        const char *env_sound = getenv("SIMEARTH_SOUND");
        if (env_sound && *env_sound) {
            if (host_parse_sound(env_sound, &sound_mode, &sound_letter) != 0) {
                fprintf(stderr, "invalid SIMEARTH_SOUND value '%s' "
                        "(expected auto, config, adlib, sb, pc, covox, tandy "
                        "or none)\n", env_sound);
                return 2;
            }
        } else if (prefs.sound_set) {
            sound_mode = prefs.sound_mode;
            sound_letter = prefs.sound_letter;
        }
    }
    sim_set_config_sound_policy(sound_mode, sound_letter);
    g_host_scale_mode = scale_mode;
    g_host_fullscreen_start = fullscreen;
    /* Real host keyboard remap: CLI > existing SIMEARTH_KEYMAP > prefs.
     * Scripted SIMEARTH_KEYS/SIMEARTH_KEY_SCRIPT AX words bypass this map. */
    keymap_init(&g_host_keymap);
    const char *keymap_path = NULL;
    if (cli.keymap_set) {
        keymap_path = cli.keymap;
    } else {
        const char *env_km = getenv("SIMEARTH_KEYMAP");
        if (env_km && *env_km) keymap_path = env_km;
        else if (prefs.keymap_set && prefs.keymap[0]) keymap_path = prefs.keymap;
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
    if (cli.enhance_set) {
        snprintf(enhance_final, sizeof enhance_final, "%s", cli.enhance);
    } else {
        const char *env_enh = getenv("SIMEARTH_ENHANCE");
        if (env_enh) {
            if (strlen(env_enh) >= sizeof enhance_final) {
                fprintf(stderr, "SIMEARTH_ENHANCE is too long\n");
                return 2;
            }
            snprintf(enhance_final, sizeof enhance_final, "%s", env_enh);
        } else if (prefs.enhance_set) {
            snprintf(enhance_final, sizeof enhance_final, "%s", prefs.enhance);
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
        char sound_desc[16];
        host_sound_name(sound_mode, sound_letter, sound_desc, sizeof sound_desc);
        trace_log("[HOST] sound=%s\n", sound_desc);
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

    const char *exe_arg = cli.exe_arg ? cli.exe_arg : NULL;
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
    const char *wd = getenv("SIMEARTH_WATCHDOG");
    if (wd) g_watchdog_secs = atoi(wd);
    const char *sm = getenv("SIMEARTH_SNAP_MS");
    if (sm) g_snap_ms = atoi(sm);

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
    }
    crash_report_shutdown();
    host_log_line("Lovelock %s exiting: code=%d\n", SIMEARTH_VERSION,
                  final_code & 0xFF);
#ifdef _WIN32
    timeEndPeriod(1);
#endif
    return final_code & 0xFF;
}
