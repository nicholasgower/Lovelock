/* host_error.c - see host_error.h. */
#if !defined(_WIN32) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700       /* getcwd, stat */
#endif
#include "host_error.h"
#include "host_text.h"

#include <stdarg.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#ifndef S_ISDIR
#define S_ISDIR(mode) (((mode) & _S_IFMT) == _S_IFDIR)     /* MSVC */
#endif
#else
#include <unistd.h>
#endif

static HostError g_err[HOST_ERROR_MAX];
static int g_n, g_total;

/* ---- what each code means ------------------------------------------------ */

#define COPY   HOST_ERR_BIT(HOST_ERR_ACT_COPY)
#define FOLDER HOST_ERR_BIT(HOST_ERR_ACT_OPEN_FOLDER)
#define CHOOSE HOST_ERR_BIT(HOST_ERR_ACT_CHOOSE_GAME_DIR)
#define SAVES  HOST_ERR_BIT(HOST_ERR_ACT_CHOOSE_SAVE_DIR)
#define RETRY  HOST_ERR_BIT(HOST_ERR_ACT_RETRY)
#define SAFE   HOST_ERR_BIT(HOST_ERR_ACT_SAFE_MODE)
#define RESET  HOST_ERR_BIT(HOST_ERR_ACT_RESET_DISPLAY)

static const struct {
    const char *name;
    const char *title_key, *title;
    const char *remedy_key, *remedy;
    unsigned actions;
} g_info[HOST_ERR_COUNT] = {
    [HOST_ERR_NONE] = { "none", "error.none", "", "error.none_fix", "", 0 },
    [HOST_ERR_DATA_DIR] = { "data-dir",
        "error.data_dir", "The data folder cannot be used",
        "error.data_dir_fix",
        "Saves and logs go to this folder.  Check that the drive is connected and "
        "that you may write to it, or start with another folder: --data-dir FOLDER.",
        COPY | FOLDER },
    [HOST_ERR_SAVE_FOLDER] = { "save-folder",
        "error.save_folder", "Your save folder cannot be used",
        "error.save_folder_fix",
        "If it is on a drive that is not connected, connect it and choose Try "
        "again.  Or choose another folder for new saves; planets in the old one stay "
        "there.",
        COPY | FOLDER | SAVES | RETRY | SAFE },
    [HOST_ERR_PREFS] = { "prefs",
        "error.prefs", "The settings file has a problem",
        "error.prefs_fix",
        "Start in safe mode, press F9, choose Reset all settings and then Save "
        "reset.  Or open the folder and correct the file in a text editor.",
        COPY | FOLDER | SAFE },
    [HOST_ERR_ENVIRONMENT] = { "environment",
        "error.environment", "An environment variable has a bad value",
        "error.environment_fix",
        "Correct or remove the variable, then start again.  Safe mode ignores it.",
        COPY | SAFE },
    [HOST_ERR_KEYMAP] = { "keymap",
        "error.keymap", "The keymap file cannot be used",
        "error.keymap_fix",
        "Correct the file, or choose another one or none in F9, Input, Keymap.  "
        "Safe mode starts without it.",
        COPY | FOLDER | SAFE },
    [HOST_ERR_GAME_EXE_MISSING] = { "game-exe-missing",
        "error.exe_missing", "SimEarth was not found",
        "error.exe_missing_fix",
        "Choose the folder that holds your copy of SimEarth for DOS.  It must "
        "contain SIMEARTH.EXE.",
        COPY | FOLDER | CHOOSE },
    [HOST_ERR_GAME_EXE_BAD] = { "game-exe-bad",
        "error.exe_bad", "SIMEARTH.EXE cannot be used",
        "error.exe_bad_fix",
        "The file is damaged or is not the DOS version.  Copy it again from your "
        "original disks or download, or choose another game folder.",
        COPY | FOLDER | CHOOSE },
    [HOST_ERR_GAME_FILE_MISSING] = { "game-file-missing",
        "error.file_missing", "A game file is missing",
        "error.file_missing_fix",
        "Copy the missing file from your original SimEarth into the game folder, "
        "or choose a folder that has all of them.",
        COPY | FOLDER | CHOOSE },
    [HOST_ERR_GAME_FILE_BAD] = { "game-file-bad",
        "error.file_bad", "A game file is damaged",
        "error.file_bad_fix",
        "Copy the file again from your original SimEarth, or choose a folder with "
        "a complete copy.",
        COPY | FOLDER | CHOOSE },
    [HOST_ERR_CONFIG_MISSING] = { "config-missing",
        "error.cfg_missing", "SIMEARTH.CFG is missing",
        "error.cfg_missing_fix",
        "Copy it from your original SimEarth, or create a text file with these two "
        "lines:\nDisplay Mode: E\nSound Mode: I",
        COPY | FOLDER | CHOOSE },
    [HOST_ERR_CONFIG_BAD] = { "config-bad",
        "error.cfg_bad", "SIMEARTH.CFG cannot be read",
        "error.cfg_bad_fix",
        "Open it in a text editor and leave only these two lines:\n"
        "Display Mode: E\nSound Mode: I\nLovelock never changes this file.",
        COPY | FOLDER | CHOOSE },
    [HOST_ERR_CONFIG_DISPLAY] = { "config-display-mode",
        "error.cfg_display", "SIMEARTH.CFG has a bad display mode",
        "error.cfg_display_fix",
        "Open it in a text editor and make this its first line:\n"
        "Display Mode: E\nLovelock never changes this file.",
        COPY | FOLDER | CHOOSE },
    [HOST_ERR_CONFIG_SOUND] = { "config-sound-mode",
        "error.cfg_sound", "SIMEARTH.CFG has a bad sound mode",
        "error.cfg_sound_fix",
        "Open it in a text editor and make this its second line:\n"
        "Sound Mode: I\nLovelock never changes this file.",
        COPY | FOLDER | CHOOSE },
    [HOST_ERR_DISPLAY] = { "display",
        "error.display", "The game window could not be opened",
        "error.display_fix",
        "Reset the display settings, or start in safe mode.  If neither helps, "
        "update your graphics driver.",
        COPY | FOLDER | SAFE | RESET },
    [HOST_ERR_SAVE] = { "save",
        "error.save", "The planet was not saved",
        "error.save_fix",
        "An earlier save with this name is unchanged.  Save again to another "
        "folder, or free some disk space and check that the file is not read-only.",
        COPY | FOLDER },
    [HOST_ERR_SNAPSHOT] = { "snapshot",
        "error.snapshot", "The snapshot was not saved",
        "error.snapshot_fix",
        "Check that this folder allows new files and that the disk is not full.  "
        "F12 takes a screenshot instead.",
        COPY | FOLDER },
    [HOST_ERR_DIALOG_GAME_DIR] = { "dialog-game-folder",
        "error.dialog_game_dir", "That folder is protected",
        "error.dialog_game_dir_fix",
        "Lovelock keeps your original game folder unchanged.  Use a file in another "
        "folder.  The game's own file list is open now; Cancel closes it.",
        COPY | FOLDER },
    [HOST_ERR_DIALOG] = { "dialog",
        "error.dialog", "The file window could not be used",
        "error.dialog_fix",
        "Use the game's own file list, which is open now.  It saves to and loads "
        "from the folder above.",
        COPY | FOLDER },
    [HOST_ERR_BACKUP] = { "backup",
        "error.backup", "No backup was made of your old save",
        "error.backup_fix",
        "The game continues to save normally.  To get backups again, make this "
        "folder writable or free some disk space.",
        COPY | FOLDER },
    [HOST_ERR_SAVE_FOLDER_SAFE] = { "save-folder-safe",
        "error.save_folder_safe", "Planets are saved in another folder for now",
        "error.save_folder_safe_fix",
        "The setting is unchanged.  Start without safe mode to use your save folder "
        "again or to choose another one.",
        COPY | FOLDER },
};

static int valid(HostErrorCode code)
{
    return (int)code > HOST_ERR_NONE && (int)code < HOST_ERR_COUNT;
}

const char *host_error_name(HostErrorCode code)
{
    return g_info[valid(code) ? code : HOST_ERR_NONE].name;
}

const char *host_error_title(HostErrorCode code)
{
    int i = valid(code) ? (int)code : HOST_ERR_NONE;
    return host_text(g_info[i].title_key, g_info[i].title);
}

const char *host_error_remedy(HostErrorCode code)
{
    int i = valid(code) ? (int)code : HOST_ERR_NONE;
    return host_text(g_info[i].remedy_key, g_info[i].remedy);
}

unsigned host_error_actions(HostErrorCode code)
{
    return g_info[valid(code) ? code : HOST_ERR_NONE].actions |
           HOST_ERR_BIT(HOST_ERR_ACT_CLOSE);
}

/* ---- text ---------------------------------------------------------------- */

/* Copy text as valid UTF-8 on whole characters; bad bytes become '?'. */
static void copy_utf8(const char *s, char *out, size_t outsz)
{
    size_t n = 0;
    while (*s) {
        unsigned char c = (unsigned char)*s;
        int len = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 :
                  c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
        for (int i = 1; i < len; i++)
            if (((unsigned char)s[i] & 0xC0) != 0x80) { len = 0; break; }
        size_t put = len ? (size_t)len : 1;
        if (n + put >= outsz) break;
        if (len) memmove(out + n, s, put);
        else out[n] = '?';
        n += put;
        s += put;
    }
    out[n] = '\0';
}

void host_error_to_utf8(const char *native, char *out, size_t outsz)
{
    if (!outsz) return;
#ifdef _WIN32
    WCHAR wide[HOST_ERR_PATH_MAX];
    char text[HOST_ERR_PATH_MAX * 3];
    if (MultiByteToWideChar(CP_ACP, 0, native, -1, wide, HOST_ERR_PATH_MAX) &&
        WideCharToMultiByte(CP_UTF8, 0, wide, -1, text, (int)sizeof text, NULL,
                            NULL)) {
        copy_utf8(text, out, outsz);
        return;
    }
#endif
    copy_utf8(native, out, outsz);
}

/* ---- recorded errors ----------------------------------------------------- */

/* The game may have another current folder by the time the path is used. */
static void absolute(const char *path, char *out, size_t outsz)
{
    out[0] = '\0';
    if (!path || !*path) return;
#ifdef _WIN32
    if (_fullpath(out, path, outsz)) return;
#else
    char cwd[1024];
    while (path[0] == '.' && path[1] == '/') path += 2;
    if (path[0] != '/' && getcwd(cwd, sizeof cwd)) {
        snprintf(out, outsz, "%s%s%s", cwd, strcmp(path, ".") ? "/" : "",
                 strcmp(path, ".") ? path : "");
        return;
    }
#endif
    snprintf(out, outsz, "%s", path);
}

#define SHOWN_MAX 8
static HostError g_shown[SHOWN_MAX];
static int g_shown_next;

static int was_shown(const HostError *e)
{
    for (int i = 0; i < SHOWN_MAX; i++)
        if (g_shown[i].code == e->code && !strcmp(g_shown[i].path, e->path) &&
            /* A backup's cause also names the save it was for. */
            (e->code == HOST_ERR_BACKUP || !strcmp(g_shown[i].cause, e->cause)))
            return 1;
    return 0;
}

static void record(HostErrorCode code, const char *path, const char *text)
{
    HostError e;
    if (!valid(code)) return;
    memset(&e, 0, sizeof e);
    e.code = code;
    absolute(path, e.path, sizeof e.path);
    host_error_to_utf8(text, e.cause, sizeof e.cause);
    if (was_shown(&e)) return;
    for (int i = 0; i < g_n; i++)
        if (g_err[i].code == e.code && !strcmp(g_err[i].path, e.path) &&
            !strcmp(g_err[i].cause, e.cause)) return;
    g_total++;
    if (g_n < HOST_ERROR_MAX) g_err[g_n++] = e;
}

void host_error_report(HostErrorCode code, const char *path, const char *fmt, ...)
{
    char text[1024];
    va_list ap;
    int saved = errno;
    va_start(ap, fmt);
    if (vsnprintf(text, sizeof text, fmt, ap) < 0) text[0] = '\0';
    va_end(ap);
    record(code, path, text);
    errno = saved;
}

static const char *after(const char *s, const char *prefix)
{
    size_t n = strlen(prefix);
    return strncmp(s, prefix, n) ? s : s + n;
}

void host_error_print(HostErrorCode code, const char *path, const char *fmt, ...)
{
    char text[1400];
    va_list ap, ap2;
    int saved = errno;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    vfprintf(stderr, fmt, ap);
    if (vsnprintf(text, sizeof text, fmt, ap2) < 0) text[0] = '\0';
    va_end(ap2);
    va_end(ap);
    text[strcspn(text, "\r\n")] = '\0';
    char *s = text, *end;
    if (*s == '[' && (end = strstr(s, "] ")) != NULL) s = end + 2;
    s = (char *)after(after(s, "ERROR: "), "error: ");
    /* Make it a sentence, unless it starts with a file name. */
    if (*s >= 'a' && *s <= 'z' && (!path || !*path || strncmp(s, path, strlen(path))))
        *s = (char)(*s - 'a' + 'A');
    record(code, path, s);
    errno = saved;
}

int host_error_count(void) { return g_n; }
int host_error_total(void) { return g_total; }

const HostError *host_error_get(int i)
{
    return i >= 0 && i < g_n ? &g_err[i] : NULL;
}

const HostError *host_error_primary(void)
{
    const HostError *best = NULL;
    for (int i = 0; i < g_n; i++)
        if (!best || g_err[i].code < best->code) best = &g_err[i];
    return best;
}

void host_error_clear(void) { g_n = g_total = 0; }

void host_error_mark_shown(void)
{
    for (int i = 0; i < g_n; i++)
        if ((g_err[i].code == HOST_ERR_SAVE || g_err[i].code == HOST_ERR_BACKUP) &&
            !was_shown(&g_err[i])) {
            g_shown[g_shown_next] = g_err[i];
            g_shown_next = (g_shown_next + 1) % SHOWN_MAX;
        }
}

void host_error_resolved(HostErrorCode code, const char *path)
{
    char full[HOST_ERR_PATH_MAX];
    absolute(path, full, sizeof full);
    for (int i = 0; i < SHOWN_MAX; i++)
        if (g_shown[i].code == code && !strcmp(g_shown[i].path, full))
            g_shown[i].code = HOST_ERR_NONE;
}

HostErrorCode host_error_from_guest_output(int (*contains)(void *user,
                                                           const char *text),
                                           void *user, const char **line)
{
    static const struct { HostErrorCode code; const char *text; } said[] = {
        { HOST_ERR_CONFIG_MISSING, "SimEarth configuration file missing" },
        { HOST_ERR_CONFIG_DISPLAY, "Bad 'Display Mode' in configuration file" },
        { HOST_ERR_CONFIG_SOUND, "Bad sound mode in configuration file" },
    };
    for (size_t i = 0; i < sizeof said / sizeof said[0]; i++)
        if (contains(user, said[i].text)) {
            if (line) *line = said[i].text;
            return said[i].code;
        }
    return HOST_ERR_NONE;
}

void host_error_format_details(char *out, size_t outsz, const char *version,
                               const char *note)
{
    const HostError *p = host_error_primary();
    size_t n = 0;
#define ADD(...) do { \
        int k = snprintf(out + n, outsz - n, __VA_ARGS__); \
        if (k < 0) return; \
        n = (size_t)k < outsz - n ? n + (size_t)k : outsz - 1; \
    } while (0)
    if (!outsz) return;
    out[0] = '\0';
    if (!p) return;
    ADD("Lovelock %s\n%s\n", version ? version : "?", host_error_title(p->code));
    for (int i = -1; i < g_n; i++) {
        const HostError *e = i < 0 ? p : &g_err[i];
        char path[HOST_ERR_PATH_MAX];
        if (i >= 0 && e == p) continue;
        host_error_to_utf8(e->path, path, sizeof path);
        ADD("\nError: %s\n", host_error_name(e->code));
        if (path[0]) ADD("Path: %s\n", path);
        ADD("Cause: %s\n", e->cause);
    }
    if (g_total > g_n) ADD("\n(%d more)\n", g_total - g_n);
    ADD("\nWhat to do: %s\n", host_error_remedy(p->code));
    if (note && *note) ADD("%s\n", note);
#undef ADD
    copy_utf8(out, out, outsz);     /* a cut can split a character */
}

/* ---- folders ------------------------------------------------------------- */

static int is_folder(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

int host_error_folder(const char *path, char *out, size_t outsz)
{
    int len = snprintf(out, outsz, "%s", path && *path ? path : ".");
    if (len < 0 || (size_t)len >= outsz) return -1;
    while (!is_folder(out)) {
        size_t n = strlen(out), end = n;
        while (n > 0 && out[n - 1] != '/' && out[n - 1] != '\\') n--;
        size_t keep = n;                            /* with the separator */
        while (n > 0 && (out[n - 1] == '/' || out[n - 1] == '\\')) n--;
        if (n == 0 || out[n - 1] == ':') n = keep;  /* "/" and "C:\" */
        if (n == 0 || n == end) return snprintf(out, outsz, ".") < (int)outsz ? 0 : -1;
        out[n] = '\0';
    }
    return 0;
}
