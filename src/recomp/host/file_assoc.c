/* file_assoc.c - see file_assoc.h. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE 1
#endif
#include "file_assoc.h"

#include "host_path.h"
#include "host_text.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32) || (!defined(__WIIU__) && !defined(__APPLE__))
#define HAVE_DESKTOP 1
#endif

#define COMMAND_MAX (5 * HOST_PATH_MAX)

static FileAssocProvider g_provider;

void file_assoc_use(const FileAssocProvider *p)
{
    if (p) g_provider = *p;
    else memset(&g_provider, 0, sizeof g_provider);
}

FileAssocState file_assoc_state(void)
{
    return g_provider.state ? g_provider.state(g_provider.user) : FILE_ASSOC_UNAVAILABLE;
}

int file_assoc_set(int on, char *err, size_t errsz)
{
    err[0] = '\0';
    if (g_provider.set) return g_provider.set(g_provider.user, on, err, errsz);
    snprintf(err, errsz, "%s", host_text("assoc.unavailable", "Not available here."));
    return -1;
}

/* ---- command lines ------------------------------------------------------ */

typedef struct Text {
    char *s;
    size_t n, len;
    int ok;
} Text;

static void put(Text *t, const char *s, size_t n)
{
    if (t->len + n >= t->n) {
        t->ok = 0;
        return;
    }
    memcpy(t->s + t->len, s, n);
    t->s[t->len += n] = '\0';
}

static void put_text(Text *t, const char *s) { put(t, s, strlen(s)); }

/* Windows: a backslash is just that, except before the closing quote. */
static void put_windows(Text *t, const char *path)
{
    size_t n = strlen(path), tail = 0;
    if (strpbrk(path, "\"%\r\n")) t->ok = 0;    /* Explorer would replace %d */
    while (tail < n && path[n - 1 - tail] == '\\') tail++;
    put_text(t, "\"");
    put(t, path, n);
    put(t, path + n - tail, tail);
    put_text(t, "\"");
}

/* Desktop Entry Specification: quoted, then escaped as a string value. */
static void put_xdg(Text *t, const char *path)
{
    if (strpbrk(path, "\r\n")) t->ok = 0;
    put_text(t, "\"");
    for (const char *p = path; *p; p++) {
        if (*p == '\\') put_text(t, "\\\\\\\\");
        else if (*p == '%') put_text(t, "%%");
        else {
            if (*p == '"' || *p == '`' || *p == '$') put_text(t, "\\\\");
            put(t, p, 1);
        }
    }
    put_text(t, "\"");
}

static int command(const FileAssocCommand *c, void (*quote)(Text *, const char *),
                   const char *file, char *out, size_t n)
{
    const struct { const char *option, *path; } part[] = {
        { "", c->exe }, { " --prefs ", c->prefs }, { " --data-dir ", c->data_dir },
        { " --game-dir ", c->game_dir } };
    Text t = { out, n, 0, 1 };
    out[0] = '\0';
    if (!c->exe || !*c->exe) return 0;
    for (size_t i = 0; i < sizeof part / sizeof part[0]; i++) {
        if (!part[i].path || !*part[i].path) continue;
        put_text(&t, part[i].option);
        quote(&t, part[i].path);
    }
    put_text(&t, " --open ");
    put_text(&t, file);
    return t.ok;
}

int file_assoc_windows_command(const FileAssocCommand *c, char *out, size_t n)
{
    return command(c, put_windows, "\"%1\"", out, n);
}

int file_assoc_xdg_exec(const FileAssocCommand *c, char *out, size_t n)
{
    return command(c, put_xdg, "%f", out, n);
}

/* ---- Windows registry --------------------------------------------------- */

#define PROGID "Lovelock.Planet"
#define KEY_COMMAND PROGID "\\shell\\open\\command"

FileAssocState file_assoc_registry_state(const FileAssocRegistry *r,
                                         const FileAssocCommand *c)
{
    static char want[COMMAND_MAX], have[COMMAND_MAX];
    if (!r->get(r->user, KEY_COMMAND, "", have, sizeof have)) return FILE_ASSOC_OFF;
    return file_assoc_windows_command(c, want, sizeof want) && !strcmp(want, have)
               ? FILE_ASSOC_ON : FILE_ASSOC_OTHER;
}

static void registry_undo(const FileAssocRegistry *r)
{
    static const char *const keys[] = { KEY_COMMAND, PROGID "\\shell\\open",
                                        PROGID "\\shell", PROGID "\\DefaultIcon", PROGID };
    static char now[COMMAND_MAX];
    if (r->get(r->user, ".pla", "", now, sizeof now) && !strcmp(now, PROGID))
        r->remove_value(r->user, ".pla", "");
    r->remove_value(r->user, ".pla\\OpenWithProgids", PROGID);
    r->remove_empty_key(r->user, ".pla\\OpenWithProgids");
    r->remove_empty_key(r->user, ".pla");
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        r->remove_value(r->user, keys[i], "");
        r->remove_empty_key(r->user, keys[i]);
    }
}

int file_assoc_registry_set(const FileAssocRegistry *r, const FileAssocCommand *c, int on)
{
    static char line[COMMAND_MAX], icon[HOST_PATH_MAX + 8], now[COMMAND_MAX];
    int ok = 1;
    if (on) {
        if (!file_assoc_windows_command(c, line, sizeof line)) return 0;
        snprintf(icon, sizeof icon, "\"%s\",0", c->exe);
        ok = r->set(r->user, PROGID, "", host_text("assoc.type", "SimEarth planet")) &&
             r->set(r->user, PROGID "\\DefaultIcon", "", icon) &&
             r->set(r->user, KEY_COMMAND, "", line) &&
             r->set(r->user, ".pla\\OpenWithProgids", PROGID, "");
        /* Another program's claim stays; Windows then offers both. */
        if (ok && !r->get(r->user, ".pla", "", now, sizeof now))
            ok = r->set(r->user, ".pla", "", PROGID);
    }
    if (!on || !ok) registry_undo(r);
    r->changed(r->user);
    if (!on && r->get(r->user, KEY_COMMAND, "", now, sizeof now)) ok = 0;
    return ok;
}

/* ---- freedesktop.org ---------------------------------------------------- */

#define XDG_DESKTOP "applications/lovelock-planet.desktop"
#define XDG_MIME "mime/packages/lovelock-planet.xml"
#define MIME_TYPE "application/x-simearth-planet"

static const char g_mime_xml[] =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<mime-info xmlns=\"http://www.freedesktop.org/standards/shared-mime-info\">\n"
    "  <mime-type type=\"" MIME_TYPE "\">\n"
    "    <comment>SimEarth planet</comment>\n"
    "    <glob pattern=\"*.pla\"/>\n"
    "  </mime-type>\n"
    "</mime-info>\n";

static int desktop_entry(const FileAssocCommand *c, char *out, size_t n)
{
    static char exec[COMMAND_MAX];
    return file_assoc_xdg_exec(c, exec, sizeof exec) &&
           snprintf(out, n, "[Desktop Entry]\nType=Application\nName=Lovelock\n"
                    "Comment=Open a SimEarth planet\nExec=%s\nMimeType=" MIME_TYPE ";\n"
                    "Terminal=false\nNoDisplay=true\n", exec) < (int)n;
}

static int xdg_path(const char *home, const char *name, char *out)
{
    return snprintf(out, HOST_PATH_MAX, "%s/%s", home, name) < HOST_PATH_MAX;
}

FileAssocState file_assoc_xdg_state(const char *data_home, const FileAssocCommand *c)
{
    static char want[COMMAND_MAX + 256], have[COMMAND_MAX + 256], path[HOST_PATH_MAX];
    if (!xdg_path(data_home, XDG_DESKTOP, path)) return FILE_ASSOC_UNAVAILABLE;
    FILE *f = host_fopen(path, "rb");
    if (!f) return FILE_ASSOC_OFF;
    size_t n = fread(have, 1, sizeof have - 1, f);
    have[n] = '\0';
    fclose(f);
    if (!desktop_entry(c, want, sizeof want) || strcmp(want, have)) return FILE_ASSOC_OTHER;
    return xdg_path(data_home, XDG_MIME, path) && host_path_kind(path) == HOST_PATH_FILE
               ? FILE_ASSOC_ON : FILE_ASSOC_OTHER;
}

static int write_file(const char *path, const char *text)
{
    static char part[HOST_PATH_MAX];
    snprintf(part, sizeof part, "%s", path);
    for (char *p = part + 1; *p; p++) {         /* the folders above it */
        if (*p != '/') continue;
        *p = '\0';
        if (host_path_kind(part) == HOST_PATH_ABSENT) (void)host_mkdir(part);
        *p = '/';
    }
    FILE *f = host_fopen(path, "wb");
    if (!f) return 0;
    int ok = fputs(text, f) >= 0;
    return fclose(f) == 0 && ok;
}

int file_assoc_xdg_set(const char *data_home, const FileAssocCommand *c, int on,
                       FileAssocUpdate update)
{
    static char entry[COMMAND_MAX + 256], desktop[HOST_PATH_MAX], mime[HOST_PATH_MAX],
                dir[HOST_PATH_MAX];
    int ok = 1;
    if (!xdg_path(data_home, XDG_DESKTOP, desktop) || !xdg_path(data_home, XDG_MIME, mime))
        return 0;
    if (on && !desktop_entry(c, entry, sizeof entry)) return 0;
    if (on) ok = write_file(mime, g_mime_xml) && write_file(desktop, entry);
    if (!on || !ok) {
        int gone = host_remove(desktop) || errno == ENOENT || errno == ENOTDIR;
        gone = (host_remove(mime) || errno == ENOENT || errno == ENOTDIR) && gone;
        if (!on) ok = gone;
    }
    if (update && xdg_path(data_home, "mime", dir)) update("update-mime-database", dir);
    if (update && xdg_path(data_home, "applications", dir))
        update("update-desktop-database", dir);
    return ok;
}

/* ---- the real desktop --------------------------------------------------- */

#ifdef HAVE_DESKTOP
static char g_part[4][HOST_PATH_MAX];
static FileAssocCommand g_command;

static int set_result(int ok, char *err, size_t errsz)
{
    if (ok) return 0;
    snprintf(err, errsz, "%s", host_text("assoc.failed", "Your system did not allow "
                                                         "this change."));
    return -1;
}
#endif

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#ifdef _MSC_VER
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")
#endif

#define CLASSES "Software\\Classes\\"

static HKEY open_key(const char *key, REGSAM access, int create)
{
    char full[200];
    wchar_t wide[200];
    HKEY h = NULL;
    LONG rc;
    snprintf(full, sizeof full, CLASSES "%s", key);
    if (!host_text_wide(full, wide, 200)) return NULL;
    rc = create ? RegCreateKeyExW(HKEY_CURRENT_USER, wide, 0, NULL, 0, access, NULL, &h, NULL)
                : RegOpenKeyExW(HKEY_CURRENT_USER, wide, 0, access, &h);
    return rc == ERROR_SUCCESS ? h : NULL;
}

static int reg_get(void *user, const char *key, const char *name, char *out, size_t n)
{
    static wchar_t value[COMMAND_MAX + 1];
    wchar_t wname[64];
    DWORD size = COMMAND_MAX * sizeof *value, type = 0;
    (void)user;
    out[0] = '\0';
    HKEY h = open_key(key, KEY_QUERY_VALUE, 0);
    if (!h) return 0;
    LONG rc = host_text_wide(name, wname, 64) ?
        RegQueryValueExW(h, wname, NULL, &type, (BYTE *)value, &size) : ERROR_FILE_NOT_FOUND;
    RegCloseKey(h);
    if (rc == ERROR_FILE_NOT_FOUND) return 0;
    if (rc == ERROR_SUCCESS && type == REG_SZ) {        /* else: there, but not ours */
        value[size / sizeof *value] = 0;
        if (!host_text_utf8(value, out, n)) out[0] = '\0';
    }
    return 1;
}

static int reg_set(void *user, const char *key, const char *name, const char *value)
{
    static wchar_t wide[COMMAND_MAX];
    wchar_t wname[64];
    (void)user;
    HKEY h = open_key(key, KEY_SET_VALUE, 1);
    if (!h) return 0;
    int ok = host_text_wide(name, wname, 64) && host_text_wide(value, wide, COMMAND_MAX) &&
             RegSetValueExW(h, wname, 0, REG_SZ, (const BYTE *)wide,
                            (DWORD)((wcslen(wide) + 1) * sizeof *wide)) == ERROR_SUCCESS;
    RegCloseKey(h);
    return ok;
}

static void reg_remove_value(void *user, const char *key, const char *name)
{
    wchar_t wname[64];
    (void)user;
    HKEY h = open_key(key, KEY_SET_VALUE, 0);
    if (!h) return;
    if (host_text_wide(name, wname, 64)) RegDeleteValueW(h, wname);
    RegCloseKey(h);
}

static void reg_remove_empty_key(void *user, const char *key)
{
    DWORD keys = 1, values = 1;
    char full[200];
    wchar_t wide[200];
    (void)user;
    HKEY h = open_key(key, KEY_QUERY_VALUE, 0);
    if (!h) return;
    LONG rc = RegQueryInfoKeyW(h, NULL, NULL, NULL, &keys, NULL, NULL, &values, NULL, NULL,
                               NULL, NULL);
    RegCloseKey(h);
    snprintf(full, sizeof full, CLASSES "%s", key);
    if (rc == ERROR_SUCCESS && !keys && !values && host_text_wide(full, wide, 200))
        RegDeleteKeyW(HKEY_CURRENT_USER, wide);
}

static void reg_changed(void *user)
{
    (void)user;
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
}

static const FileAssocRegistry g_registry = { reg_get, reg_set, reg_remove_value,
                                              reg_remove_empty_key, reg_changed, NULL };

static FileAssocState desktop_state(void *user)
{
    (void)user;
    return file_assoc_registry_state(&g_registry, &g_command);
}

static int desktop_set(void *user, int on, char *err, size_t errsz)
{
    (void)user;
    return set_result(file_assoc_registry_set(&g_registry, &g_command, on), err, errsz);
}

static int self_path(char *out, size_t n)
{
    static wchar_t wide[HOST_PATH_MAX];
    DWORD len = GetModuleFileNameW(NULL, wide, HOST_PATH_MAX);
    return len && len < HOST_PATH_MAX && host_text_utf8(wide, out, n);
}

#elif defined(HAVE_DESKTOP)
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;
static char g_home[HOST_PATH_MAX];

static void run_tool(const char *tool, const char *dir)
{
    char *argv[] = { (char *)tool, (char *)dir, NULL };
    pid_t pid;
    int status;
    if (posix_spawnp(&pid, tool, NULL, NULL, argv, environ) == 0)
        (void)waitpid(pid, &status, 0);
}

static FileAssocState desktop_state(void *user)
{
    (void)user;
    return file_assoc_xdg_state(g_home, &g_command);
}

static int desktop_set(void *user, int on, char *err, size_t errsz)
{
    (void)user;
    return set_result(file_assoc_xdg_set(g_home, &g_command, on, run_tool), err, errsz);
}

static int self_path(char *out, size_t n)
{
    const char *home = getenv("HOME"), *data = getenv("XDG_DATA_HOME");
    int len = data && data[0] == '/' ? snprintf(g_home, sizeof g_home, "%s", data) :
              home && home[0] == '/' ? snprintf(g_home, sizeof g_home, "%s/.local/share", home)
                                     : 0;
    if (len <= 0 || len >= (int)sizeof g_home) return 0;
    ssize_t got = readlink("/proc/self/exe", out, n - 1);
    if (got <= 0) return 0;
    out[got] = '\0';
    return 1;
}
#endif

void file_assoc_use_desktop(const FileAssocCommand *c)
{
#ifdef HAVE_DESKTOP
    static char self[HOST_PATH_MAX];
    const char *from[4] = { c->exe, c->prefs, c->data_dir, c->game_dir };
    const char **to[4] = { &g_command.exe, &g_command.prefs, &g_command.data_dir,
                           &g_command.game_dir };
    FileAssocProvider p = { desktop_state, desktop_set, NULL };
    if (!self_path(self, sizeof self)) return;
    if (!from[0]) from[0] = self;
    for (int i = 0; i < 4; i++) {
        *to[i] = NULL;
        if (!from[i] || !*from[i]) continue;
        if (!host_path_abs(from[i], g_part[i], sizeof g_part[i])) return;
        *to[i] = g_part[i];
    }
    file_assoc_use(&p);
#else
    (void)c;
#endif
}
