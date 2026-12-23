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
#include "keymap.h"
#include "host/guest_state.h"
#include "host/host_path.h"
#include "host/host_text.h"
#include "host/save_paths.h"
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

#define FD_PATH_MAX HOST_PATH_MAX
#define FD_MAX_MAPS 64
#define FD_ERR_LEN (HOST_PATH_MAX + 300)

static const char *fd_title_save(void) { return host_text("dialog.save", "Save Planet"); }
static const char *fd_title_load(void) { return host_text("dialog.load", "Load Planet"); }
static const char *fd_filter_planets(void)
{
    return host_text("dialog.planets", "SimEarth planet saves (*.pla)");
}
static const char *fd_filter_all(void) { return host_text("dialog.all", "All files (*.*)"); }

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
static char g_fake_script[HOST_PATH_MAX];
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

/* The path, or just its file name if that is too long, in the guest's CP437. */
static void fd_display_path(const char *host_path, char *out, size_t outsz)
{
    const char *from[2] = { host_path, host_path_base(host_path) };
    for (int i = 0; i < 2; i++) {
        size_t pos = 0;
        const char *p = from[i];
        while (*p && pos + 1 < outsz) {
            size_t len = 1;
            while (((unsigned char)p[len] & 0xC0) == 0x80) len++;
            char c = (char)keymap_unicode_to_dos(keymap_utf8_first(p, len));
            if (c) out[pos++] = c;
            p += len;
        }
        out[pos] = 0;
        if (!*p) return;
    }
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
        if (!host_path_getenv("SIMEARTH_FILE_DIALOG_SCRIPT", g_fake_script,
                              sizeof g_fake_script)) g_fake_script[0] = 0;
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
static FileDialogResult win_native_provider(void *user,
                                            const FileDialogRequest *req,
                                            char *out, size_t outsz)
{
    (void)user;
    wchar_t wfile[HOST_PATH_MAX];
    wchar_t wtitle[256];
    wchar_t wdir[HOST_PATH_MAX];
    (void)host_text_wide(req->default_path ? req->default_path : "",
                         wfile, sizeof wfile / sizeof wfile[0]);
    (void)host_text_wide(req->title ? req->title :
                         (req->is_save ? fd_title_save() : fd_title_load()),
                         wtitle, sizeof wtitle / sizeof wtitle[0]);
    int have_dir = 0;
    if (req->initial_dir && *req->initial_dir) {
        (void)host_text_wide(req->initial_dir, wdir,
                             sizeof wdir / sizeof wdir[0]);
        have_dir = wdir[0] != 0;
    }
    wchar_t filter[360] = L"", wext[16];    /* label, pattern, ..., each with its NUL */
    const char *part[] = { req->filter_label, req->filter_pattern, fd_filter_all(), "*.*" };
    size_t fn = 0;
    for (int i = part[0] && part[1] ? 0 : 2; i < 4; i++) {
        (void)host_text_wide(part[i], filter + fn, 80);
        fn += wcslen(filter + fn) + 1;
        filter[fn] = 0;
    }
    (void)host_text_wide(req->ext ? req->ext + 1 : "pla", wext, 16);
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
        ofn.lpstrDefExt = wext;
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
    if (!host_text_utf8(wfile, out, outsz)) {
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
        (void)host_text_wide(req->title, wtitle, 256);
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
        if (host_text_utf8(path, out, outsz)) r = FILE_DIALOG_RESULT_CHOSEN;
        else fd_set_error("the folder name is too long");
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
        char arg_title[300], arg_file[FD_PATH_MAX + 32], arg_filter[200], arg_all[160];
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
            snprintf(arg_filter, sizeof arg_filter, "--file-filter=%s | %s",
                     req->filter_label, req->filter_pattern);
            argv[ai++] = arg_filter;
            snprintf(arg_all, sizeof arg_all, "--file-filter=%s | *", fd_filter_all());
            argv[ai++] = arg_all;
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
        char arg_title[300], arg_start[FD_PATH_MAX + 32], arg_filter[200];
        char *argv[16];
        int ai = 0;
        argv[ai++] = kdialog;
        argv[ai++] = req->folder ? "--getexistingdirectory" :
                     req->is_save ? "--getsavefilename" : "--getopenfilename";
        snprintf(arg_start, sizeof arg_start, "%s", start);
        argv[ai++] = arg_start;
        if (!req->folder) {
            snprintf(arg_filter, sizeof arg_filter, "%s", req->filter_label);
            argv[ai++] = arg_filter;
        }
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

/* A plain name in the Save folder, if one is set and there. */
static void fd_in_save_folder(char *path, size_t n)
{
    char dir[FD_PATH_MAX], full[FD_PATH_MAX];
    if (host_path_base(path) == path && save_dir_path(SAVE_DIR_PLAYER, dir, sizeof dir) &&
        strcmp(dir, ".") && host_path_kind(dir) == HOST_PATH_DIR &&
        save_player_path(path, full, sizeof full) && strlen(full) < n)
        strcpy(path, full);
}

/* A CP437 character takes up to three bytes in UTF-8. */
#define PLANET_UTF8_MAX (GUEST_PLANET_NAME_MAX * 3 + 1)

static void fd_planet_file_name(CPU *cpu, char *out, size_t outsz)
{
    char planet[PLANET_UTF8_MAX], name[PLANET_UTF8_MAX];
    char raw[GUEST_PLANET_NAME_MAX + 1];
    fd_guest_read(cpu, 0x3B2Du, 0xFF3Du, raw, sizeof raw);
    guest_cp437_to_utf8(raw, planet, sizeof planet);
    save_name_clean(planet, name, sizeof name);
    snprintf(out, outsz, "%s%s", name[0] ? name : "SIMEARTH",
             strchr(name, '.') ? "" : ".pla");
}

static void fd_build_default_name(CPU *cpu, int is_save, char *out,
                                  size_t outsz)
{
    out[0] = 0;
    if (is_save) {
        if (g_last_save_path[0]) {
            char dir[HOST_PATH_MAX];
            /* Windows refuses to open the dialog at all in a folder that is gone,
             * as on a drive that was pulled out.  Offer the name alone. */
            int there = host_path_dir(g_last_save_path, dir, sizeof dir) &&
                        host_path_kind(dir) == HOST_PATH_DIR;
            snprintf(out, outsz, "%s", there ? g_last_save_path
                                             : host_path_base(g_last_save_path));
            return;
        }
        if (g_prev_default_valid && g_prev_default[0] &&
            !fd_is_synthetic(g_prev_default)) {
            snprintf(out, outsz, "%s", g_prev_default);
            fd_in_save_folder(out, outsz);
            return;
        }
        fd_planet_file_name(cpu, out, outsz);
        fd_in_save_folder(out, outsz);
    } else {
        const char *last = g_last_load_path[0] ? g_last_load_path
                                               : g_last_save_path;
        if (last[0]) {
            if (!host_path_dir(last, out, outsz)) out[0] = 0;
        } else if (!save_dir_path(SAVE_DIR_PLAYER, out, outsz) || !strcmp(out, ".") ||
                   host_path_kind(out) != HOST_PATH_DIR) {
            out[0] = 0;
        }
    }
}

/* Show the dialog.  out gets an absolute path, for a save with an extension.
 * The dialog asks before it replaces a file, but only for the name it returned.
 * If adding ".pla" leads to another file, show it again with that name. */
static FileDialogResult fd_choose(const FileDialogRequest *request, char *out,
                                  size_t outsz)
{
    FileDialogRequest req = *request;
    char chosen[FD_PATH_MAX], full[FD_PATH_MAX], again[FD_PATH_MAX], title[300];
    g_last_error[0] = 0;
    for (int tries = 0; tries < 20; tries++) {
        chosen[0] = 0;
        FileDialogResult r = fd_call_provider(&req, chosen, sizeof chosen);
        if (r != FILE_DIALOG_RESULT_CHOSEN) return r;
        if (!chosen[0]) {
            fd_set_error("dialog returned an empty path");
            return FILE_DIALOG_RESULT_ERROR;
        }
        if (!host_path_abs(chosen, full, sizeof full)) {
            fd_set_error("cannot use '%s': %s", chosen, strerror(errno));
            return FILE_DIALOG_RESULT_ERROR;
        }
        int add = req.is_save && !strchr(host_path_base(full), '.');
        int n = snprintf(out, outsz, "%s%s", full, !add ? "" : req.ext ? req.ext : ".pla");
        if (n < 0 || (size_t)n >= outsz) {
            fd_set_error("cannot use '%s': the name is too long", chosen);
            return FILE_DIALOG_RESULT_ERROR;
        }
        if (!add || host_path_kind(out) <= HOST_PATH_ABSENT)
            return FILE_DIALOG_RESULT_CHOSEN;
        trace_log("[DIALOG] '%s' exists; asking again\n", out);
        snprintf(again, sizeof again, "%s", out);
        snprintf(title, sizeof title, host_text("dialog.exists",
                 "%.150s already exists. Save again to replace it."),
                 host_path_base(again));
        req.default_path = again;
        req.title = title;
    }
    fd_set_error("the dialog kept returning a name without an extension");
    return FILE_DIALOG_RESULT_ERROR;
}

FileDialogResult file_dialog_ask_save(CPU *cpu, const char *title, char *out,
                                      size_t outsz)
{
    char suggest[FD_PATH_MAX];
    FileDialogRequest req;
    memset(&req, 0, sizeof req);
    if (!file_dialog_enabled()) return FILE_DIALOG_RESULT_UNAVAILABLE;
    fd_planet_file_name(cpu, suggest, sizeof suggest);
    fd_in_save_folder(suggest, sizeof suggest);
    req.is_save = 1;
    req.title = title ? title : fd_title_save();
    req.filter_label = fd_filter_planets();
    req.filter_pattern = "*.pla";
    req.default_path = suggest;
    FileDialogResult r = fd_choose(&req, out, outsz);
    trace_log("[DIALOG] host save title='%s' suggest='%s' result=%d '%s'\n", req.title,
              suggest, (int)r, r == FILE_DIALOG_RESULT_CHOSEN ? out : "");
    return r;
}

static void fd_load_request(CPU *cpu, FileDialogRequest *req, char *dir,
                            size_t dirsz)
{
    fd_build_default_name(cpu, 0, dir, dirsz);
    memset(req, 0, sizeof *req);
    req->title = fd_title_load();
    req->filter_label = fd_filter_planets();
    req->filter_pattern = "*.pla";
    req->initial_dir = dir[0] ? dir : NULL;
}

FileDialogResult file_dialog_choose_planet(char *out, size_t outsz)
{
    char dir[FD_PATH_MAX], chosen[FD_PATH_MAX] = "";
    FileDialogRequest req;
    out[0] = 0;
    g_last_error[0] = 0;
    if (!file_dialog_enabled()) return FILE_DIALOG_RESULT_UNAVAILABLE;
    fd_load_request(NULL, &req, dir, sizeof dir);
    FileDialogResult r = fd_call_provider(&req, chosen, sizeof chosen);
    if (r != FILE_DIALOG_RESULT_CHOSEN) return r;
    if (!chosen[0] || !host_path_abs(chosen, out, outsz)) {
        out[0] = 0;
        fd_set_error("cannot use '%s'", chosen);
        return FILE_DIALOG_RESULT_ERROR;
    }
    snprintf(g_last_load_path, sizeof g_last_load_path, "%s", out);
    return r;
}

FileDialogResult file_dialog_choose_bundle(const char *suggest, char *out, size_t outsz)
{
    FileDialogRequest req;
    memset(&req, 0, sizeof req);
    out[0] = 0;
    g_last_error[0] = 0;
    if (!file_dialog_enabled()) return FILE_DIALOG_RESULT_UNAVAILABLE;
    req.is_save = suggest != NULL;
    req.title = suggest ? host_text("bundle.dialog_export", "Export planets")
                        : host_text("bundle.dialog_import", "Import planets");
    req.filter_label = host_text("bundle.dialog_filter", "Lovelock bundles (*.zip)");
    req.filter_pattern = "*.zip";
    req.ext = ".zip";
    req.default_path = suggest;
    return fd_choose(&req, out, outsz);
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
    FileDialogRequest req;
    fd_load_request(cpu, &req, default_buf, sizeof default_buf);
    if (is_save) {
        fd_build_default_name(cpu, 1, default_buf, sizeof default_buf);
        req.is_save = 1;
        req.title = fd_title_save();
        req.default_path = default_buf[0] ? default_buf : NULL;
        req.initial_dir = NULL;
    }

    char final_path[FD_PATH_MAX], why[200] = "";
    int refused = 0;
    FileDialogResult res = fd_choose(&req, final_path, sizeof final_path);

    if (res == FILE_DIALOG_RESULT_CHOSEN) {
        if (!save_path_check(final_path, sim_runtime_game_dir(), why,
                             sizeof why) && errno != EPERM) {
            fd_set_error("cannot use '%s': %s", final_path, why);
            res = FILE_DIALOG_RESULT_ERROR;
        } else if (why[0]) {
            fd_set_error("refusing to use original game directory: %s (%s)",
                         final_path, why);
            fprintf(stderr, "[DIALOG] %s\n", g_last_error);
            host_error_report(HOST_ERR_DIALOG_GAME_DIR, final_path,
                              host_text("dialog.in_game_dir",
                              "'%s' is in your original game folder"), final_path);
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
        if (!save_dir_path(SAVE_DIR_PLAYER, default_buf, sizeof default_buf))
            strcpy(default_buf, ".");
        if (!refused)       /* the folder that the game's own list shows */
            host_error_report(HOST_ERR_DIALOG, default_buf, is_save ?
                              host_text("dialog.failed_save", "The save window failed: %s") :
                              host_text("dialog.failed_load", "The load window failed: %s"),
                              g_last_error[0] ? g_last_error : "error");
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
    trace_log("[DIALOG] Saved correctly modal path '%s'\n", host_path);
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
