/* open_request.c - see open_request.h. */
#include "open_request.h"

#include "host_osd.h"
#include "host_path.h"
#include "host_settings.h"
#include "host_text.h"
#include "recents.h"
#include "save_paths.h"
#include "save_ui.h"
#include "../runtime16.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#endif

#define ERROR_MS 6000ul

static struct {
    int off, wanted;
    OpenFrom from;
    char path[HOST_PATH_MAX];
    RecentState resume;         /* why the last planet was not asked for */
} g;

void open_request_enable(int on) { g.off = !on; }
int open_request_enabled(void) { return !g.off; }

int open_request_submit(const char *path, OpenFrom from)
{
    if (!path || !*path || strlen(path) >= sizeof g.path) return 0;
    strcpy(g.path, path);
    g.from = from;
    g.wanted = 1;
    if (from != OPEN_FROM_LIST) g.resume = RECENT_OK;
    return 1;
}

void open_request_cancel(void) { g.wanted = 0; }

int open_request_resume(void)
{
    const char *path = recents_path(0);
    RecentInfo r;
    if (!path) return 0;
    /* A file that is only online would hold up the start while it downloads. */
    g.resume = recents_check(path, &r);
    if (trace_enabled())
        trace_log("[START] last '%s' state=%d planet=\"%s\" type=\"%s\" date=\"%s\"\n", path,
                  (int)g.resume, r.planet, r.type, r.date);
    if (g.resume == RECENT_OK) return open_request_submit(path, OPEN_FROM_LIST);
    (void)open_request_submit(path, OPEN_FROM_LIST);
    return 0;
}

static int is_pla(const char *path)
{
    size_t n = strlen(path);
    const char *want = ".pla";
    if (n < 5) return 0;
    for (int i = 0; i < 4; i++)
        if (tolower((unsigned char)path[n - 4 + (size_t)i]) != want[i]) return 0;
    return 1;
}

/* Why the file cannot be opened, or NULL.  What is in it is checked when it is
 * loaded, from the same bytes that the game then gets. */
static const char *problem(const char *path)
{
    char err[300];
    if (g.resume) {
        static char why[200];
        snprintf(why, sizeof why, host_text("open.not_resumed", "%s.  To load another or "
                 "remove it, see Recent planets in the Lovelock menu."),
                 recents_state_text(g.resume));
        return why;
    }
    if (g.off && g.from != OPEN_FROM_LIST)
        return host_text("open.off", "Opening files is turned off in the settings, on "
                                     "the Saves tab.");
    switch (host_path_kind(path)) {
        case HOST_PATH_FILE: break;
        case HOST_PATH_ABSENT:
            return host_text("open.missing", "This file is not there.");
        case HOST_PATH_ERROR:
            return host_text("open.unreadable", "This file cannot be read now.  Is its "
                                                "drive connected?");
        default:
            return host_text("open.not_file", "This is not a file.");
    }
    if (!is_pla(path))
        return host_text("open.type", "Lovelock opens only planet files (.pla).");
    /* As in the game's own Load Planet.  The list has only what was loaded before. */
    errno = 0;
    if (g.from != OPEN_FROM_LIST &&
        !save_path_check(path, sim_runtime_game_dir(), err, sizeof err) &&
        errno == EPERM)
        return host_text("open.game_dir", "Files in the original game folder cannot be "
                                          "opened.  Copy it to another folder first.");
    return NULL;
}

int open_request_poll(unsigned long now_ms)
{
    static const char *const from[] = { "command_line", "drop", "other_start", "list" };
    static char full[HOST_PATH_MAX];
    if (!g.wanted) return 0;
    g.wanted = 0;
    if (!host_path_abs(g.path, full, sizeof full)) strcpy(full, g.path);
    const char *why = problem(full), *name = host_path_base(full);
    g.resume = RECENT_OK;
    if (trace_enabled())
        trace_log("[OPEN] %s '%s' %s\n", from[g.from], full, why ? "refused" : "ok");
    if (!why) {
        (void)save_ui_open(full, name);
        return 0;
    }
    char text[400];
    snprintf(text, sizeof text, "%.90s: %s", name, why);
    fprintf(stderr, "[OPEN] '%s': %s\n", full, why);
    host_osd_show(text, ERROR_MS, now_ms);
    if (trace_enabled()) trace_log("[HOST] osd \"%s\"\n", text);
    return 1;
}

/* ---- command line ------------------------------------------------------- */

/* Argument i in UTF-8.  Windows gives main() a copy in the system code page, which
 * cannot hold every file name. */
static int argument(int argc, char **argv, int i, size_t skip, char *out, size_t n)
{
#ifdef _WIN32
    int count = 0, ok = 0;
    wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), &count);
    if (wide && count == argc && wcslen(wide[i]) >= skip)
        ok = host_text_utf8(wide[i] + skip, out, n);
    if (wide) LocalFree(wide);
    if (ok) return 1;
#else
    (void)argc;
#endif
    return host_path_from_native(argv[i] + skip, out, n);
}

int open_request_take_args(int *argc, char **argv, char *path, unsigned long n)
{
    static char given[HOST_PATH_MAX];
    int total = *argc, kept = 1, rc = 0, found = 0;
    path[0] = '\0';
    for (int i = 1; i < total; i++) {
        const char *arg = argv[i], *value = NULL;
        int at = 0;
        size_t skip = 0;
        if (host_opt_match(arg, "--open", &value)) {
            if (value) { at = i; skip = (size_t)(value - arg); }
            else if (i + 1 < total) at = ++i;
            if (!at || !argv[at][skip]) { rc = -1; continue; }
        } else if (arg[0] != '-' && is_pla(arg)) {
            at = i;
        } else {
            argv[kept++] = argv[i];
            /* An option's value may look like a planet. */
            if (i + 1 < total && (host_settings_arg_takes_value(arg) ||
                                  !strcmp(arg, "--prefs") || !strcmp(arg, "--data-dir")))
                argv[kept++] = argv[++i];
            continue;
        }
        found = argument(total, argv, at, skip, given, sizeof given) &&
                host_path_abs(given, path, n);
        if (!found) rc = -1;
    }
    argv[kept] = NULL;
    *argc = kept;
    return rc;
}