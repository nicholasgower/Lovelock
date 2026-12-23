/* host_error.c - see host_error.h. */
#include "host_error.h"
#include "host_text.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static HostError g_err[HOST_ERROR_MAX];
static int g_n, g_total, g_muted;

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
        "Start in safe mode, press Ctrl+F9, choose Reset all settings and then Save "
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
        "Correct the file, or choose another one or none in the settings (Ctrl+F9), "
        "Input, Keymap.  Safe mode starts without it.",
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
        "Your planet is still in the game.  An earlier save with this name is unchanged.  Save again to another "
        "folder, or check that the drive is connected and not full and that the file "
        "is not read-only.",
        COPY | FOLDER },
    [HOST_ERR_LOAD] = { "load",
        "error.load", "The planet was not loaded",
        "error.load_fix",
        "The planet you were playing is still there.  Try again when the file can "
        "be read, or load another one.  Backups are in work/backups.",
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
        "folder writable, free some disk space, or set SIMEARTH_BACKUP_DIR to "
        "another folder.",
        COPY | FOLDER },
    [HOST_ERR_SAVE_FOLDER_SAFE] = { "save-folder-safe",
        "error.save_folder_safe", "Planets are saved in another folder for now",
        "error.save_folder_safe_fix",
        "The setting is unchanged.  Start without safe mode to use your save folder "
        "again or to choose another one.",
        COPY | FOLDER },
    [HOST_ERR_SYNC_COPY] = { "sync-copy",
        "error.sync_copy", "There are two versions of this planet",
        "error.sync_copy_fix",
        "A sync program keeps both when two computers changed a planet before they "
        "were in sync.  Lovelock never replaces or deletes the other version by "
        "itself.  Load each one to see which you want to keep.  Then delete or "
        "rename the other in your file manager.",
        COPY | FOLDER },
    [HOST_ERR_SYNC_MAYBE] = { "sync-maybe",
        "error.sync_maybe", "There may be two versions of this planet",
        "error.sync_maybe_fix",
        "Some sync programs add a computer's name to the second version of a file.  "
        "It can also be a planet of its own, and Lovelock leaves both files alone.  "
        "Load each one to see what it is.  To tell them apart, rename one in your "
        "file manager.",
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
    char text[HOST_ERR_CAUSE_MAX];
    if (!outsz) return;
    copy_utf8(host_path_from_native(native, text, sizeof text) ? text : native,
              out, outsz);
}

/* ---- recorded errors ----------------------------------------------------- */

/* The game may have another current folder by the time the path is used. */
static void absolute(const char *path, char *out, size_t outsz)
{
    out[0] = '\0';
    if (path && *path && !host_path_abs(path, out, outsz))
        copy_utf8(path, out, outsz);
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

static void record(HostErrorCode code, const char *path, const char *text,
                   int native)
{
    static HostError e;
    char utf8[HOST_PATH_MAX];
    if (g_muted || !valid(code)) return;
    memset(&e, 0, sizeof e);
    e.code = code;
    if (native) {
        host_error_to_utf8(path ? path : "", utf8, sizeof utf8);
        path = utf8;
        host_error_to_utf8(text, e.cause, sizeof e.cause);
    } else {
        copy_utf8(text, e.cause, sizeof e.cause);
    }
    absolute(path, e.path, sizeof e.path);
    if (was_shown(&e)) return;
    for (int i = 0; i < g_n; i++)
        if (g_err[i].code == e.code && !strcmp(g_err[i].path, e.path) &&
            !strcmp(g_err[i].cause, e.cause)) return;
    g_total++;
    if (g_n < HOST_ERROR_MAX) g_err[g_n++] = e;
}

static void report(HostErrorCode code, const char *path, int native,
                   const char *fmt, va_list ap)
{
    char text[HOST_ERR_CAUSE_MAX];
    int saved = errno;
    if (vsnprintf(text, sizeof text, fmt, ap) < 0) text[0] = '\0';
    record(code, path, text, native);
    errno = saved;
}

static const char *after(const char *s, const char *prefix)
{
    size_t n = strlen(prefix);
    return strncmp(s, prefix, n) ? s : s + n;
}

static void print(HostErrorCode code, const char *path, int native,
                  const char *fmt, va_list ap)
{
    char text[HOST_ERR_CAUSE_MAX];
    va_list ap2;
    int saved = errno;
    va_copy(ap2, ap);
    /* One write: stderr is unbuffered, and stdout could get in between. */
    int n = vsnprintf(text, sizeof text, fmt, ap2);
    if (n >= 0 && (size_t)n < sizeof text) (void)fwrite(text, 1, (size_t)n, stderr);
    else vfprintf(stderr, fmt, ap);
    if (n < 0) text[0] = '\0';
    va_end(ap2);
    text[strcspn(text, "\r\n")] = '\0';
    char *s = text, *end;
    if (*s == '[' && (end = strstr(s, "] ")) != NULL) s = end + 2;
    s = (char *)after(after(s, "ERROR: "), "error: ");
    /* Make it a sentence, unless it starts with a file name. */
    if (*s >= 'a' && *s <= 'z' && (!path || !*path || strncmp(s, path, strlen(path))))
        *s = (char)(*s - 'a' + 'A');
    record(code, path, s, native);
    errno = saved;
}

#define FORWARD(name, to, native) \
    void name(HostErrorCode code, const char *path, const char *fmt, ...) \
    { \
        va_list ap; \
        va_start(ap, fmt); \
        to(code, path, native, fmt, ap); \
        va_end(ap); \
    }
FORWARD(host_error_report, report, 0)
FORWARD(host_error_report_native, report, 1)
FORWARD(host_error_print, print, 0)
FORWARD(host_error_print_native, print, 1)

int host_error_count(void) { return g_n; }
int host_error_total(void) { return g_total; }
void host_error_mute(int on) { g_muted = on; }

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
        if ((g_err[i].code == HOST_ERR_SAVE || g_err[i].code == HOST_ERR_BACKUP ||
             g_err[i].code == HOST_ERR_SYNC_COPY ||
             g_err[i].code == HOST_ERR_SYNC_MAYBE) &&
            !was_shown(&g_err[i])) {
            g_shown[g_shown_next] = g_err[i];
            g_shown_next = (g_shown_next + 1) % SHOWN_MAX;
        }
}

void host_error_resolved(HostErrorCode code, const char *path)
{
    char full[HOST_PATH_MAX];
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
        if (i >= 0 && e == p) continue;
        ADD("\nError: %s\n", host_error_name(e->code));
        if (e->path[0]) ADD("Path: %s\n", e->path);
        ADD("Cause: %s\n", e->cause);
    }
    if (g_total > g_n) ADD("\n(%d more)\n", g_total - g_n);
    ADD("\nWhat to do: %s\n", host_error_remedy(p->code));
    if (note && *note) ADD("%s\n", note);
#undef ADD
    copy_utf8(out, out, outsz);     /* a cut can split a character */
}

/* ---- folders ------------------------------------------------------------- */

int host_error_folder(const char *path, char *out, size_t outsz)
{
    int len = snprintf(out, outsz, "%s", path && *path ? path : ".");
    if (len < 0 || (size_t)len >= outsz) return -1;
    while (host_path_kind(out) != HOST_PATH_DIR) {
        size_t before = strlen(out);
        if (!host_path_dir(out, out, outsz)) return -1;
        if (strlen(out) >= before)      /* a root, or nothing left */
            return snprintf(out, outsz, ".") < (int)outsz ? 0 : -1;
    }
    return 0;
}
