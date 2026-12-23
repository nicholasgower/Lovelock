/*
 * file_dialog.c - host OS file dialog adapter for Save/Load Planet.
 *
 * Hook points (all via recomp_enter, no generated C edits):
 *   - ovl24_2E747 (save_planet_writer) entry: Save Planet normally checks its
 *     remembered path and may show the guest OVERWRITE prompt before calling
 *     the picker.  When host dialogs are active we remember/clear that path so
 *     the writer always reaches the picker; the host Save dialog handles
 *     overwrite confirmation.
 *   - ovl24_2E937 (save_load_path_dialog) entry: replace the guest picker with
 *     a host dialog, write a synthetic DOS-safe filename into the caller's
 *     buffer and return AX=1, or AX=0 on Cancel.  On dialog unavailability we
 *     let the guest picker body run unchanged.
 *   - fn_25F0A (sprintf) entry: only for the Save writer's "%s\nSaved
 *     correctly" message, replace the synthetic alias with the host path in
 *     the message buffer so the guest modal shows the chosen destination.
 *
 * The synthetic filename is mapped in the DOS file layer (open/create/delete)
 * to the host path; unrelated guest paths keep their existing cwd-only/game
 * directory isolation rules.
 */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif
#include "file_dialog.h"
#include "runtime16.h"
#include "host/host_error.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdarg.h>
#include <errno.h>
#ifdef _WIN32
#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <commdlg.h>
#include <objbase.h>
#include <shobjidl.h>
#include <direct.h>
#elif defined(__WIIU__)
#include <unistd.h>
#include <sys/stat.h>
#elif !defined(__WIIU__)
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#endif
#ifdef LOVELOCK_MAC_APP
#include "host/mac_app.h"
#endif

#define FD_PATH_MAX 2048
#define FD_MAX_MAPS 64
#define FD_ERR_LEN 512

typedef struct DialogMap {
    int used;
    int kind;
    char dos_name[32];
    char host_path[FD_PATH_MAX];
} DialogMap;

static DialogMap g_maps[FD_MAX_MAPS];
static unsigned g_next_token;
static char g_prev_default[256];
static int g_prev_default_valid;
static int g_prev_default_cleared;
static char g_last_save_path[FD_PATH_MAX];
static char g_last_load_path[FD_PATH_MAX];
static char g_last_error[FD_ERR_LEN];

static FileDialogProviderFn g_custom_provider;
static void *g_custom_user;

/* fake script state */
static int g_fake_loaded;
static char g_fake_script[8192];
static size_t g_fake_pos;

/* ---- small string/path helpers ----------------------------------------- */

static int fd_ieq(const char *a, const char *b)
{
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return *a == *b;
}

static int fd_truthy_off(const char *s)
{
    if (!s) return 0;
    return !strcmp(s, "0") || !strcmp(s, "off") || !strcmp(s, "false") ||
           !strcmp(s, "no") || !strcmp(s, "guest") || !strcmp(s, "none");
}

static int fd_truthy_on(const char *s)
{
    if (!s) return 0;
    return !strcmp(s, "1") || !strcmp(s, "on") || !strcmp(s, "true") ||
           !strcmp(s, "yes") || !strcmp(s, "host") || !strcmp(s, "native");
}

static const char *fd_basename(const char *path)
{
    const char *base = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    return base;
}

static void fd_dirname(const char *path, char *out, size_t outsz)
{
    const char *slash = NULL;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\') slash = p;
    if (!slash) {
        snprintf(out, outsz, ".");
        return;
    }
    size_t n = (size_t)(slash - path);
    if (n == 0) n = 1; /* root */
    if (n >= outsz) n = outsz - 1;
    memcpy(out, path, n);
    out[n] = 0;
}

/* Convert to a lexically normalized absolute path.  Windows uses _fullpath;
 * POSIX combines with getcwd and collapses '.'/'..'. */
static int fd_make_abs(const char *in, char *out, size_t outsz)
{
    if (!in || !*in || outsz < 2) return 0;
#ifdef _WIN32
    if (_fullpath(out, in, outsz)) return 1;
    snprintf(out, outsz, "%s", in);
    return 1;
#else
    char tmp[4096];
    if (in[0] == '/') {
        snprintf(tmp, sizeof tmp, "%s", in);
    } else {
        char cwd[2048];
        if (!getcwd(cwd, sizeof cwd)) return 0;
        snprintf(tmp, sizeof tmp, "%s/%s", cwd, in);
    }
    char copy[4096];
    snprintf(copy, sizeof copy, "%s", tmp);
    const char *segs[256];
    int ns = 0;
    char *p = copy;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        char *s = p;
        while (*p && *p != '/') p++;
        if (*p) *p++ = 0;
        if (!strcmp(s, ".")) continue;
        if (!strcmp(s, "..")) {
            if (ns > 0) ns--;
            continue;
        }
        if (ns < (int)(sizeof segs / sizeof segs[0])) segs[ns++] = s;
    }
    size_t pos = 0;
    if (ns == 0) {
        snprintf(out, outsz, "/");
        return 1;
    }
    for (int i = 0; i < ns; i++) {
        size_t sl = strlen(segs[i]);
        if (pos + 1 + sl + 1 >= outsz) return 0;
        out[pos++] = '/';
        memcpy(out + pos, segs[i], sl);
        pos += sl;
    }
    out[pos] = 0;
    return 1;
#endif
}

static int fd_path_inside_dir(const char *path, const char *dir)
{
    if (!path || !*path || !dir || !*dir) return 0;
    char a[4096], b[4096];
    if (!fd_make_abs(path, a, sizeof a) || !fd_make_abs(dir, b, sizeof b))
        return 0;
    size_t bl = strlen(b);
    while (bl > 1 && (b[bl - 1] == '/' || b[bl - 1] == '\\')) b[--bl] = 0;
    size_t al = strlen(a);
    if (al < bl) return 0;
#ifdef _WIN32
    for (size_t i = 0; i < bl; i++) {
        char ca = a[i], cb = b[i];
        if (ca == '\\') ca = '/';
        if (cb == '\\') cb = '/';
        if (tolower((unsigned char)ca) != tolower((unsigned char)cb))
            return 0;
    }
#else
    if (strncmp(a, b, bl) != 0) return 0;
#endif
    if (al == bl) return 0; /* exact directory path, not inside it */
    char c = a[bl];
    return c == '/' || c == '\\';
}

static void fd_append_pla_if_missing(const char *path, char *out, size_t outsz)
{
    const char *base = fd_basename(path);
    int has_dot = 0;
    for (const char *p = base; *p; p++) {
        if (*p == '.') { has_dot = 1; break; }
    }
    if (has_dot) {
        snprintf(out, outsz, "%s", path);
    } else {
        size_t n = strlen(path);
        if (n + 4 < outsz) {
            memcpy(out, path, n);
            memcpy(out + n, ".pla", 5);
        } else {
            snprintf(out, outsz, "%s", path);
        }
    }
}

static void fd_display_path(const char *host_path, char *out, size_t outsz)
{
    if (!outsz) return;
    size_t n = strlen(host_path);
    if (n < outsz) {
        snprintf(out, outsz, "%s", host_path);
        return;
    }
    const char *base = fd_basename(host_path);
    if (strlen(base) < outsz) {
        snprintf(out, outsz, "%s", base);
        return;
    }
    snprintf(out, outsz, "%.*s", (int)(outsz - 1), base);
}

static void fd_set_error(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_last_error, sizeof g_last_error, fmt, ap);
    va_end(ap);
}

/* ---- configuration / provider selection -------------------------------- */

int file_dialog_enabled(void)
{
    if (g_custom_provider) return 1;
    if (getenv("SIMEARTH_FILE_DIALOG_SCRIPT")) return 1;
    const char *mode = getenv("SIMEARTH_FILE_DIALOGS");
    if (mode && *mode) {
        if (fd_truthy_off(mode)) return 0;
        if (fd_truthy_on(mode)) return 1;
        /* auto/anything else: fall through */
    }
    if (getenv("SIMEARTH_HEADLESS")) return 0;
    return 1;
}

const char *file_dialog_last_error(void)
{
    return g_last_error;
}

void file_dialog_reset_for_tests(void)
{
    memset(g_maps, 0, sizeof g_maps);
    g_next_token = 0;
    g_prev_default[0] = 0;
    g_prev_default_valid = 0;
    g_prev_default_cleared = 0;
    g_last_save_path[0] = 0;
    g_last_load_path[0] = 0;
    g_last_error[0] = 0;
    g_fake_loaded = 0;
    g_fake_pos = 0;
    g_fake_script[0] = 0;
}

void file_dialog_set_provider(FileDialogProviderFn fn, void *user)
{
    g_custom_provider = fn;
    g_custom_user = user;
}

/* ---- fake/scripted provider (headless tests) ---------------------------- */

static int fake_next_token(char *out, size_t outsz)
{
    if (!g_fake_loaded) {
        const char *s = getenv("SIMEARTH_FILE_DIALOG_SCRIPT");
        snprintf(g_fake_script, sizeof g_fake_script, "%s", s ? s : "");
        g_fake_pos = 0;
        g_fake_loaded = 1;
    }
    const char *p = g_fake_script + g_fake_pos;
    while (*p == ';' || *p == '\n' || *p == '\r' || *p == ' ' || *p == '\t') p++;
    if (!*p) {
        g_fake_pos = (size_t)(p - g_fake_script);
        return 0;
    }
    const char *start = p;
    while (*p && *p != ';' && *p != '\n' && *p != '\r') p++;
    const char *end = p;
    while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
    g_fake_pos = (size_t)(p - g_fake_script);
    size_t n = (size_t)(end - start);
    if (n >= outsz) n = outsz - 1;
    memcpy(out, start, n);
    out[n] = 0;
    return 1;
}

static FileDialogResult fake_provider(void *user, const FileDialogRequest *req,
                                      char *out, size_t outsz)
{
    (void)user;
    char tok[FD_PATH_MAX + 64];
    if (!fake_next_token(tok, sizeof tok)) {
        fd_set_error("SIMEARTH_FILE_DIALOG_SCRIPT exhausted");
        trace_log("[DIALOG] script exhausted; treating %s dialog as cancelled\n",
                  req->is_save ? "save" : "open");
        return FILE_DIALOG_RESULT_CANCELLED;
    }
    if (!strcmp(tok, "cancel")) return FILE_DIALOG_RESULT_CANCELLED;
    if (!strcmp(tok, "unavailable") || !strcmp(tok, "guest"))
        return FILE_DIALOG_RESULT_UNAVAILABLE;
    if (!strcmp(tok, "error")) {
        fd_set_error("scripted dialog error");
        return FILE_DIALOG_RESULT_ERROR;
    }
    const char *path = NULL;
    int token_save = -1;
    if (!strncmp(tok, "save:", 5)) {
        token_save = 1;
        path = tok + 5;
    } else if (!strncmp(tok, "open:", 5)) {
        token_save = 0;
        path = tok + 5;
    } else if (!strncmp(tok, "folder:", 7)) {
        token_save = 2;
        path = tok + 7;
    } else if (!strncmp(tok, "path:", 5)) {
        path = tok + 5;
    } else {
        fd_set_error("invalid dialog script token '%s'", tok);
        return FILE_DIALOG_RESULT_ERROR;
    }
    if (token_save >= 0 && token_save != (req->folder ? 2 : req->is_save ? 1 : 0)) {
        fd_set_error("dialog script kind mismatch for '%s'", tok);
        return FILE_DIALOG_RESULT_ERROR;
    }
    if (!path || !*path || strlen(path) >= outsz) {
        fd_set_error("dialog script path empty/too long");
        return FILE_DIALOG_RESULT_ERROR;
    }
    snprintf(out, outsz, "%s", path);
    return FILE_DIALOG_RESULT_CHOSEN;
}

/* ---- Windows native common dialogs ------------------------------------- */

#ifdef _WIN32
static void fd_acp_to_wide(const char *s, wchar_t *w, int wn)
{
    if (!wn) return;
    w[0] = 0;
    if (!s || !*s) return;
    if (MultiByteToWideChar(CP_ACP, 0, s, -1, w, wn) == 0) w[0] = 0;
}

static FileDialogResult win_native_provider(void *user,
                                            const FileDialogRequest *req,
                                            char *out, size_t outsz)
{
    (void)user;
    wchar_t wfile[4096];
    wchar_t wtitle[256];
    wchar_t wdir[2048];
    fd_acp_to_wide(req->default_path ? req->default_path : "", wfile,
                   (int)(sizeof wfile / sizeof wfile[0]));
    fd_acp_to_wide(req->title ? req->title :
                   (req->is_save ? "Save Planet" : "Load Planet"),
                   wtitle, (int)(sizeof wtitle / sizeof wtitle[0]));
    int have_dir = 0;
    if (req->initial_dir && *req->initial_dir) {
        fd_acp_to_wide(req->initial_dir, wdir,
                       (int)(sizeof wdir / sizeof wdir[0]));
        have_dir = wdir[0] != 0;
    }
    static const wchar_t filter[] =
        L"SimEarth planet saves (*.pla)\0*.pla\0All files (*.*)\0*.*\0\0";
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = (HWND)platform_main_window_handle();
    ofn.lpstrFilter = filter;
    ofn.nFilterIndex = 1;
    ofn.lpstrFile = wfile;
    ofn.nMaxFile = (DWORD)(sizeof wfile / sizeof wfile[0]);
    ofn.lpstrTitle = wtitle;
    ofn.lpstrInitialDir = have_dir ? wdir : NULL;
    ofn.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR |
                OFN_HIDEREADONLY;
    BOOL ok;
    if (req->is_save) {
        ofn.Flags |= OFN_OVERWRITEPROMPT;
        ofn.lpstrDefExt = L"pla";
        ok = GetSaveFileNameW(&ofn);
    } else {
        ofn.Flags |= OFN_FILEMUSTEXIST;
        ok = GetOpenFileNameW(&ofn);
    }
    if (!ok) {
        DWORD err = CommDlgExtendedError();
        if (err == 0) return FILE_DIALOG_RESULT_CANCELLED;
        fd_set_error("Windows common dialog error 0x%08lX", (unsigned long)err);
        return FILE_DIALOG_RESULT_ERROR;
    }
    if (WideCharToMultiByte(CP_ACP, 0, wfile, -1, out, (int)outsz,
                            NULL, NULL) == 0) {
        fd_set_error("cannot convert dialog path");
        return FILE_DIALOG_RESULT_ERROR;
    }
    return FILE_DIALOG_RESULT_CHOSEN;
}

/* The Vista folder dialog.  ole32 is loaded here so that no build has to link
 * it for this one button. */
static FileDialogResult win_folder_provider(const FileDialogRequest *req,
                                            char *out, size_t outsz)
{
    static const GUID clsid = { 0xDC1C5A9C, 0xE88A, 0x4DDE,
        { 0xA5, 0xA1, 0x60, 0xF8, 0x2A, 0x20, 0xAE, 0xF7 } };   /* FileOpenDialog */
    static const GUID iid = { 0xD57C7288, 0xD4AD, 0x4768,
        { 0xBE, 0x02, 0x9D, 0x96, 0x95, 0x32, 0xD9, 0x60 } };   /* IFileOpenDialog */
    typedef HRESULT (WINAPI *InitFn)(void *, DWORD);
    typedef void (WINAPI *UninitFn)(void);
    typedef HRESULT (WINAPI *CreateFn)(const GUID *, void *, DWORD, const GUID *,
                                       void **);
    typedef void (WINAPI *FreeFn)(void *);
    HMODULE ole = LoadLibraryExW(L"ole32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    InitFn init = ole ? (InitFn)(void *)GetProcAddress(ole, "CoInitializeEx") : NULL;
    UninitFn uninit = ole ? (UninitFn)(void *)GetProcAddress(ole, "CoUninitialize") : NULL;
    CreateFn create = ole ? (CreateFn)(void *)GetProcAddress(ole, "CoCreateInstance") : NULL;
    FreeFn release = ole ? (FreeFn)(void *)GetProcAddress(ole, "CoTaskMemFree") : NULL;
    IFileOpenDialog *dlg = NULL;
    IShellItem *item = NULL;
    WCHAR *path = NULL, wtitle[256];
    FileDialogResult r = FILE_DIALOG_RESULT_ERROR;
    if (!init || !uninit || !create || !release) {
        fd_set_error("the Windows folder dialog is not available");
        return FILE_DIALOG_RESULT_ERROR;
    }
    HRESULT started = init(NULL, COINIT_APARTMENTTHREADED);
    HRESULT hr = create(&clsid, NULL, CLSCTX_INPROC_SERVER, &iid, (void **)&dlg);
    if (SUCCEEDED(hr)) {
        DWORD opts = 0;
        fd_acp_to_wide(req->title, wtitle, 256);
        (void)dlg->lpVtbl->GetOptions(dlg, &opts);
        (void)dlg->lpVtbl->SetOptions(dlg, opts | FOS_PICKFOLDERS |
                                      FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
        (void)dlg->lpVtbl->SetTitle(dlg, wtitle);
        hr = dlg->lpVtbl->Show(dlg, (HWND)req->owner);
        if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) r = FILE_DIALOG_RESULT_CANCELLED;
    }
    if (SUCCEEDED(hr)) hr = dlg->lpVtbl->GetResult(dlg, &item);
    if (SUCCEEDED(hr)) hr = item->lpVtbl->GetDisplayName(item, SIGDN_FILESYSPATH, &path);
    if (SUCCEEDED(hr)) {
        /* The rest of the host opens files by ANSI name. */
        BOOL lossy = FALSE;
        int n = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, path, -1, out,
                                    (int)outsz, NULL, &lossy);
        if (n && !lossy) r = FILE_DIALOG_RESULT_CHOSEN;
        else fd_set_error("the folder name has characters that Lovelock cannot "
                          "use; rename or move the folder");
    } else if (r != FILE_DIALOG_RESULT_CANCELLED) {
        fd_set_error("Windows folder dialog error 0x%08lX", (unsigned long)hr);
    }
    if (path) release(path);
    if (item) item->lpVtbl->Release(item);
    if (dlg) dlg->lpVtbl->Release(dlg);
    if (SUCCEEDED(started)) uninit();
    return r;
}
#elif !defined(__WIIU__) && !defined(LOVELOCK_MAC_APP)
/* ---- Linux/Unix: zenity or kdialog subprocess fallback ------------------ */

static int fd_find_tool(const char *name, char *out, size_t outsz)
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
            out[0] = 0;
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

static int fd_run_capture(char *const argv[], char *out, size_t outsz,
                          int *exit_code)
{
    int fds[2];
    if (pipe(fds) != 0) return 0;
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]); close(fds[1]);
        return 0;
    }
    if (pid == 0) {
        close(fds[0]);
        dup2(fds[1], STDOUT_FILENO);
        close(fds[1]);
        int dn = open("/dev/null", O_WRONLY);
        if (dn >= 0) { dup2(dn, STDERR_FILENO); close(dn); }
        /* Let GTK (zenity) use the XDG desktop portal when the session has
         * one; otherwise GTK uses its normal native chooser. */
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
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) { }
    if (WIFEXITED(status)) *exit_code = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) *exit_code = 128 + WTERMSIG(status);
    else *exit_code = 1;
    out[pos] = 0;
    while (pos > 0 && (out[pos - 1] == '\n' || out[pos - 1] == '\r'))
        out[--pos] = 0;
    return 1;
}

static FileDialogResult posix_native_provider(void *user,
                                              const FileDialogRequest *req,
                                              char *out, size_t outsz)
{
    (void)user;
    char zenity[1024], kdialog[1024];
    int have_zenity = fd_find_tool("zenity", zenity, sizeof zenity);
    int have_kdialog = fd_find_tool("kdialog", kdialog, sizeof kdialog);
    if (!have_zenity && !have_kdialog) {
        fd_set_error("no zenity or kdialog found on PATH");
        return FILE_DIALOG_RESULT_UNAVAILABLE;
    }
    const char *start = (req->default_path && *req->default_path)
                            ? req->default_path
                            : (req->initial_dir && *req->initial_dir)
                                  ? req->initial_dir : ".";
    if (have_zenity) {
        char arg_title[300], arg_file[FD_PATH_MAX + 32];
        char *argv[16];
        int ai = 0;
        argv[ai++] = zenity;
        argv[ai++] = "--file-selection";
        if (req->folder) argv[ai++] = "--directory";
        if (req->is_save) {
            argv[ai++] = "--save";
            argv[ai++] = "--confirm-overwrite";
        }
        if (req->title && *req->title) {
            snprintf(arg_title, sizeof arg_title, "--title=%s", req->title);
            argv[ai++] = arg_title;
        }
        if (req->default_path && *req->default_path) {
            snprintf(arg_file, sizeof arg_file, "--filename=%s",
                     req->default_path);
            argv[ai++] = arg_file;
        } else if (req->initial_dir && *req->initial_dir) {
            snprintf(arg_file, sizeof arg_file, "--filename=%s/",
                     req->initial_dir);
            argv[ai++] = arg_file;
        }
        if (!req->folder) {
            argv[ai++] = "--file-filter=SimEarth planet saves (*.pla) | *.pla";
            argv[ai++] = "--file-filter=All files | *";
        }
        argv[ai] = NULL;
        int code = 1;
        out[0] = 0;
        if (fd_run_capture(argv, out, outsz, &code)) {
            if (code == 127) {
                have_zenity = 0; /* exec failed; try kdialog if available */
            } else if (code == 0 && out[0]) {
                return FILE_DIALOG_RESULT_CHOSEN;
            } else if (code == 0) {
                fd_set_error("zenity returned an empty path");
                return FILE_DIALOG_RESULT_ERROR;
            } else {
                return FILE_DIALOG_RESULT_CANCELLED;
            }
        } else {
            have_zenity = 0;
        }
    }
    if (have_kdialog) {
        char arg_title[300], arg_start[FD_PATH_MAX + 32];
        char *argv[16];
        int ai = 0;
        argv[ai++] = kdialog;
        argv[ai++] = req->folder ? "--getexistingdirectory" :
                     req->is_save ? "--getsavefilename" : "--getopenfilename";
        snprintf(arg_start, sizeof arg_start, "%s", start);
        argv[ai++] = arg_start;
        if (!req->folder) argv[ai++] = "SimEarth planet saves (*.pla)";
        if (req->title && *req->title) {
            argv[ai++] = "--title";
            snprintf(arg_title, sizeof arg_title, "%s", req->title);
            argv[ai++] = arg_title;
        }
        argv[ai] = NULL;
        int code = 1;
        out[0] = 0;
        if (fd_run_capture(argv, out, outsz, &code)) {
            if (code == 0 && out[0]) return FILE_DIALOG_RESULT_CHOSEN;
            if (code == 0) {
                fd_set_error("kdialog returned an empty path");
                return FILE_DIALOG_RESULT_ERROR;
            }
            if (code == 127) {
                fd_set_error("kdialog exec failed");
                return FILE_DIALOG_RESULT_UNAVAILABLE;
            }
            return FILE_DIALOG_RESULT_CANCELLED;
        }
    }
    fd_set_error("zenity/kdialog failed to run");
    return FILE_DIALOG_RESULT_UNAVAILABLE;
}
#else
/* Wii U: no host file dialog; let the guest's own Save/Load picker run.
 * Lovelock.app: the provider is in host/mac_app.m. */
#endif

static FileDialogResult fd_call_provider(const FileDialogRequest *req,
                                         char *out, size_t outsz)
{
    platform_file_dialog_begin();
    FileDialogResult r;
    if (g_custom_provider) {
        r = g_custom_provider(g_custom_user, req, out, outsz);
    } else if (getenv("SIMEARTH_FILE_DIALOG_SCRIPT")) {
        r = fake_provider(NULL, req, out, outsz);
    } else {
#ifdef _WIN32
        r = req->folder ? win_folder_provider(req, out, outsz)
                        : win_native_provider(NULL, req, out, outsz);
#elif defined(__WIIU__)
        (void)out;
        (void)outsz;
        fd_set_error("host file dialog is unavailable on Wii U; using guest picker");
        r = FILE_DIALOG_RESULT_UNAVAILABLE;
#elif defined(LOVELOCK_MAC_APP)
        r = mac_file_dialog_provider(NULL, req, out, outsz);
        if (r == FILE_DIALOG_RESULT_UNAVAILABLE)
            fd_set_error("no macOS desktop session");
        else if (r == FILE_DIALOG_RESULT_ERROR)
            fd_set_error("cannot use the path chosen in the macOS panel");
#else
        r = posix_native_provider(NULL, req, out, outsz);
#endif
    }
    platform_file_dialog_leave();
    return r;
}

FileDialogResult file_dialog_choose_folder(const char *title, const char *initial,
                                           void *owner, char *out, size_t outsz)
{
    FileDialogRequest req;
    memset(&req, 0, sizeof req);
    req.folder = 1;
    req.title = title;
    req.initial_dir = initial;
    req.owner = owner ? owner : platform_main_window_handle();
    g_last_error[0] = 0;
    out[0] = 0;
    return fd_call_provider(&req, out, outsz);
}

/* ---- synthetic DOS filename mapping ------------------------------------ */

static int fd_mapping_exists(const char *dos_name)
{
    for (int i = 0; i < FD_MAX_MAPS; i++)
        if (g_maps[i].used && fd_ieq(g_maps[i].dos_name, dos_name)) return 1;
    return 0;
}

static int fd_add_mapping(const char *dos_name, int kind, const char *host_path)
{
    int slot = -1;
    for (int i = 0; i < FD_MAX_MAPS; i++) {
        if (g_maps[i].used && fd_ieq(g_maps[i].dos_name, dos_name)) {
            slot = i;
            break;
        }
        if (slot < 0 && !g_maps[i].used) slot = i;
    }
    if (slot < 0) slot = (int)(g_next_token % FD_MAX_MAPS);
    g_maps[slot].used = 1;
    g_maps[slot].kind = kind;
    snprintf(g_maps[slot].dos_name, sizeof g_maps[slot].dos_name, "%s",
             dos_name);
    snprintf(g_maps[slot].host_path, sizeof g_maps[slot].host_path, "%s",
             host_path);
    return 1;
}

static int fd_make_token(int kind, char *out, size_t outsz)
{
    for (unsigned tries = 0; tries < 9999; tries++) {
        g_next_token = (g_next_token % 9999u) + 1u;
        snprintf(out, outsz, "LVLK%c%03u.PLA",
                 kind == FILE_DIALOG_KIND_SAVE ? 'S' : 'L',
                 g_next_token % 1000u);
        if (!fd_mapping_exists(out)) return 1;
    }
    return 0;
}

int file_dialog_lookup_mapping(const char *dos_name, int *kind,
                               char *host_path, size_t host_path_size)
{
    if (!dos_name || !*dos_name) return 0;
    if (dos_name[0] != 'L' && dos_name[0] != 'l') return 0;
    for (int i = 0; i < FD_MAX_MAPS; i++) {
        if (!g_maps[i].used) continue;
        if (!fd_ieq(g_maps[i].dos_name, dos_name)) continue;
        if (kind) *kind = g_maps[i].kind;
        if (host_path && host_path_size)
            snprintf(host_path, host_path_size, "%s", g_maps[i].host_path);
        return 1;
    }
    return 0;
}

/* ---- guest memory helpers ---------------------------------------------- */

static void fd_guest_read(CPU *cpu, uint16_t seg, uint16_t off,
                          char *out, size_t outsz)
{
    if (!outsz) return;
    uint32_t lin = seg_off(seg, off);
    size_t i = 0;
    for (; i + 1 < outsz && lin + i < MEM_SIZE; i++) {
        char c = (char)cpu->mem[lin + i];
        if (!c) break;
        out[i] = c;
    }
    out[i] = 0;
}

static void fd_guest_write(CPU *cpu, uint16_t seg, uint16_t off,
                           const char *s, size_t maxbytes)
{
    uint32_t lin = seg_off(seg, off);
    size_t n = strlen(s);
    if (maxbytes && n >= maxbytes) n = maxbytes - 1;
    size_t i = 0;
    for (; i < n && lin + i < MEM_SIZE; i++)
        cpu->mem[lin + i] = (uint8_t)s[i];
    if (lin + i < MEM_SIZE) cpu->mem[lin + i] = 0;
}

/* Emulate the lifted function's retf and set AX; used when skipping the body. */
static int fd_skip_retf(CPU *cpu, uint16_t ax)
{
    uint16_t ip = mem_read16(cpu, cpu->ss, cpu->sp);
    uint16_t cs = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 2));
    cpu->sp = (uint16_t)(cpu->sp + 4);
    cpu->ax = ax;
    if (ip != 0xFFFF && ip != 0) recomp_dispatch(cpu, cs, ip);
    return 1;
}

/* ---- guest hook handlers ------------------------------------------------ */

#define SAVE_DEFAULT_SEG 0x4B2Du
#define SAVE_DEFAULT_OFF 0x5D84u
#define SAVE_SUCCESS_FMT_SEG 0x5169u
#define SAVE_SUCCESS_FMT_OFF 0x6F54u

static void fd_capture_default(CPU *cpu)
{
    char buf[256];
    fd_guest_read(cpu, SAVE_DEFAULT_SEG, SAVE_DEFAULT_OFF, buf, sizeof buf);
    snprintf(g_prev_default, sizeof g_prev_default, "%s", buf);
    g_prev_default_valid = 1;
    g_prev_default_cleared = 0;
}

static void fd_restore_default(CPU *cpu)
{
    if (!g_prev_default_valid) return;
    mem_write8(cpu, SAVE_DEFAULT_SEG, SAVE_DEFAULT_OFF, 0);
    uint32_t lin = seg_off(SAVE_DEFAULT_SEG, SAVE_DEFAULT_OFF);
    size_t n = strlen(g_prev_default);
    if (n > 240) n = 240;
    for (size_t i = 0; i < n && lin + i + 1 < MEM_SIZE; i++)
        cpu->mem[lin + i] = (uint8_t)g_prev_default[i];
    if (lin + n < MEM_SIZE) cpu->mem[lin + n] = 0;
}

static int fd_is_synthetic(const char *name)
{
    return file_dialog_lookup_mapping(name, NULL, NULL, 0);
}

static void fd_build_default_name(CPU *cpu, int is_save, char *out,
                                  size_t outsz)
{
    out[0] = 0;
    if (is_save) {
        if (g_last_save_path[0]) {
            snprintf(out, outsz, "%s", g_last_save_path);
            return;
        }
        if (g_prev_default_valid && g_prev_default[0] &&
            !fd_is_synthetic(g_prev_default)) {
            snprintf(out, outsz, "%s", g_prev_default);
            return;
        }
        /* Guest planet name field 3B2D:FF3D (22 bytes, NUL padded). */
        char planet[23];
        uint32_t lin = seg_off(0x3B2Du, 0xFF3Du);
        int i = 0;
        for (; i < 22 && lin + (uint32_t)i < MEM_SIZE; i++) {
            char c = (char)cpu->mem[lin + i];
            if (!c) break;
            if ((unsigned char)c < 0x20) c = '_';
            if (strchr("\\/:*?\"<>|", c)) c = '_';
            planet[i] = c;
        }
        planet[i] = 0;
        while (i > 0 && planet[i - 1] == ' ') planet[--i] = 0;
        if (!planet[0]) snprintf(planet, sizeof planet, "SIMEARTH");
        if (strchr(planet, '.'))
            snprintf(out, outsz, "%s", planet);
        else
            snprintf(out, outsz, "%s.pla", planet);
    } else {
        const char *last = g_last_load_path[0] ? g_last_load_path
                                               : g_last_save_path;
        if (last[0]) {
            char dir[FD_PATH_MAX];
            fd_dirname(last, dir, sizeof dir);
            snprintf(out, outsz, "%s", dir);
        }
    }
}

static int fd_handle_writer_entry(CPU *cpu)
{
    uint16_t arg = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 4));
    fd_capture_default(cpu);
    if (arg != 0) {
        /* Save Planet (arg=1): suppress the guest remembered-path
         * open/OVERWRITE shortcut so the host Save dialog always runs and
         * handles overwrite confirmation. */
        mem_write8(cpu, SAVE_DEFAULT_SEG, SAVE_DEFAULT_OFF, 0);
        g_prev_default_cleared = 1;
    }
    trace_log("[DIALOG] save writer entry arg=%u default='%s'\n", arg,
              g_prev_default);
    return 0;
}

static int fd_handle_picker(CPU *cpu)
{
    uint16_t sp = cpu->sp;
    uint16_t buf_off = mem_read16(cpu, cpu->ss, (uint16_t)(sp + 4));
    uint16_t buf_seg = mem_read16(cpu, cpu->ss, (uint16_t)(sp + 6));
    uint16_t selector = mem_read16(cpu, cpu->ss, (uint16_t)(sp + 8));
    int is_save = selector != 0;
    int kind = is_save ? FILE_DIALOG_KIND_SAVE : FILE_DIALOG_KIND_LOAD;
    const char *kind_name = is_save ? "save" : "load";

    char default_buf[FD_PATH_MAX];
    fd_build_default_name(cpu, is_save, default_buf, sizeof default_buf);
    FileDialogRequest req;
    memset(&req, 0, sizeof req);
    req.is_save = is_save;
    req.title = is_save ? "Save Planet" : "Load Planet";
    req.filter_label = "SimEarth planet saves (*.pla)";
    req.filter_pattern = "*.pla";
    if (is_save) {
        req.default_path = default_buf[0] ? default_buf : NULL;
        req.initial_dir = NULL;
    } else {
        req.default_path = NULL;
        req.initial_dir = default_buf[0] ? default_buf : NULL;
    }

    char chosen[FD_PATH_MAX];
    chosen[0] = 0;
    g_last_error[0] = 0;
    int refused = 0;
    FileDialogResult res = fd_call_provider(&req, chosen, sizeof chosen);

    if (res == FILE_DIALOG_RESULT_CHOSEN) {
        if (!chosen[0]) {
            fd_set_error("dialog returned an empty path");
            res = FILE_DIALOG_RESULT_ERROR;
        } else {
            char norm[FD_PATH_MAX];
            if (!fd_make_abs(chosen, norm, sizeof norm))
                snprintf(norm, sizeof norm, "%s", chosen);
            char final_path[FD_PATH_MAX];
            if (is_save) {
                fd_append_pla_if_missing(norm, final_path, sizeof final_path);
            } else {
                snprintf(final_path, sizeof final_path, "%s", norm);
            }
            const char *game_dir = sim_runtime_game_dir();
            if (game_dir && *game_dir &&
                fd_path_inside_dir(final_path, game_dir)) {
                fd_set_error("refusing to use original game directory: %s",
                             final_path);
                fprintf(stderr, "[DIALOG] %s\n", g_last_error);
                host_error_report(HOST_ERR_DIALOG_GAME_DIR, final_path,
                                  "'%s' is in your original game folder", final_path);
                refused = 1;
                res = FILE_DIALOG_RESULT_ERROR;
            } else {
                char token[32];
                if (!fd_make_token(kind, token, sizeof token)) {
                    fd_set_error("cannot allocate synthetic filename");
                    res = FILE_DIALOG_RESULT_ERROR;
                } else {
                    fd_add_mapping(token, kind, final_path);
                    fd_guest_write(cpu, buf_seg, buf_off, token, 32);
                    if (is_save)
                        snprintf(g_last_save_path, sizeof g_last_save_path,
                                 "%s", final_path);
                    else
                        snprintf(g_last_load_path, sizeof g_last_load_path,
                                 "%s", final_path);
                    trace_log("[DIALOG] %s chosen '%s' -> guest alias '%s'\n",
                              kind_name, final_path, token);
                    g_prev_default_cleared = 0;
                    return fd_skip_retf(cpu, 1);
                }
            }
        }
    }

    if (res == FILE_DIALOG_RESULT_CANCELLED) {
        trace_log("[DIALOG] %s cancelled\n", kind_name);
        if (is_save && g_prev_default_cleared) {
            fd_restore_default(cpu);
            g_prev_default_cleared = 0;
        }
        return fd_skip_retf(cpu, 0);
    }

    /* Unavailable/error: restore the remembered default and fall back to the
     * original guest picker body. */
    if (is_save && g_prev_default_cleared) {
        fd_restore_default(cpu);
        if (g_prev_default[0])
            fd_guest_write(cpu, buf_seg, buf_off, g_prev_default, 104);
        g_prev_default_cleared = 0;
    }
    if (res == FILE_DIALOG_RESULT_UNAVAILABLE) {
        trace_log("[DIALOG] host %s dialog unavailable (%s); using guest picker\n",
                  kind_name, g_last_error[0] ? g_last_error : "no backend");
    } else {
        fprintf(stderr, "[DIALOG] host %s dialog failed (%s); using guest picker\n",
                kind_name, g_last_error[0] ? g_last_error : "error");
        if (!refused)
            host_error_report(HOST_ERR_DIALOG, ".", "The %s window failed: %s",
                              kind_name, g_last_error[0] ? g_last_error : "error");
    }
    return 0;
}

static int fd_handle_save_modal_sprintf(CPU *cpu)
{
    int any = 0;
    for (int i = 0; i < FD_MAX_MAPS && !any; i++)
        if (g_maps[i].used) any = 1;
    if (!any) return 0;
    uint16_t fmt_off = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 8));
    uint16_t fmt_seg = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 10));
    if (fmt_seg != SAVE_SUCCESS_FMT_SEG || fmt_off != SAVE_SUCCESS_FMT_OFF)
        return 0;
    uint16_t var_off = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 12));
    uint16_t var_seg = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 14));
    char alias[64];
    fd_guest_read(cpu, var_seg, var_off, alias, sizeof alias);
    char host_path[FD_PATH_MAX];
    int kind = 0;
    if (!file_dialog_lookup_mapping(alias, &kind, host_path,
                                    sizeof host_path) ||
        kind != FILE_DIALOG_KIND_SAVE)
        return 0;
    /* The Save writer formats "%s\nSaved correctly" into a 100-byte stack
     * buffer, so keep the displayed path short enough (basename fallback in
     * fd_display_path) to avoid overflowing that guest buffer. */
    char disp[64];
    fd_display_path(host_path, disp, sizeof disp);
    /* Save writer's filename buffer is 104 bytes; keep NUL within it. */
    fd_guest_write(cpu, var_seg, var_off, disp, 100);
    trace_log("[DIALOG] Saved correctly modal path '%s'\n", disp);
    return 0;
}

int file_dialog_guest_enter(CPU *cpu, const char *fn)
{
    if (!cpu || !fn) return 0;
    if (fn[0] != 'o' && fn[0] != 'f') return 0;
    if (!strcmp(fn, "ovl24_2E747")) {
        if (!file_dialog_enabled()) return 0;
        return fd_handle_writer_entry(cpu);
    }
    if (!strcmp(fn, "ovl24_2E937")) {
        if (!file_dialog_enabled()) return 0;
        return fd_handle_picker(cpu);
    }
    if (!strcmp(fn, "fn_25F0A")) {
        return fd_handle_save_modal_sprintf(cpu);
    }
    return 0;
}
