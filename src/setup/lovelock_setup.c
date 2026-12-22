/*
 * lovelock_setup.c - shipped Lovelock setup/play bootstrap.
 *
 * This small program is the only program players start.  It contains no
 * lifted SimEarth code and no game data.  In --prepare mode it validates a
 * user-supplied SimEarth DOS folder, copies the game files into {data},
 * runs the bundled Python lifter and Zig compiler, and builds the native
 * Lovelock program under {data}/build.  In --play mode it launches that
 * locally built program and forwards its exit code and extra arguments.
 *
 * Release layout (relative to this executable's directory):
 *   payload/python/...      portable Python 3.12 runtime (stdlib only)
 *   payload/zig/...         pinned Zig compiler
 *   payload/sdl/...         Linux SDL2 headers/static library
 *   payload/app/...         project tools, catalog, docs/MODULES.md, runtime C
 *   payload/BUILD_ID        release build identifier (optional)
 */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
#include <io.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "builder.h"

#ifndef LOVELOCK_VERSION
#define LOVELOCK_VERSION "0.6.0"
#endif

#define PATHBUF 2048
#define MAX_FILES 128
#define MAX_ARGS 512

static FILE *g_setup_log;
static BuilderOutputHook g_output_hook;
static void *g_output_user;
static char g_install_dir[PATHBUF];

void builder_set_output_hook(BuilderOutputHook hook, void *user)
{
    g_output_hook = hook;
    g_output_user = user;
}

static void emit_output(const char *data, size_t n)
{
    if (n == 0) return;
    if (!g_output_hook) {
        fwrite(data, 1, n, stdout);
        fflush(stdout);
    }
    if (g_setup_log) {
        fwrite(data, 1, n, g_setup_log);
        fflush(g_setup_log);
    }
    if (g_output_hook) g_output_hook(data, n, g_output_user);
}

static void say(const char *fmt, ...)
{
    char buf[4096];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    size_t len = (size_t)n;
    if (len >= sizeof buf) len = sizeof buf - 1;
    emit_output(buf, len);
}

static void say_err(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    size_t len = (size_t)n;
    if (len >= sizeof buf) len = sizeof buf - 1;
    if (g_output_hook) {
        emit_output(buf, len);
    } else {
        fwrite(buf, 1, len, stderr);
        fflush(stderr);
    }
}

static int str_ieq(const char *a, const char *b)
{
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}

static int str_iends(const char *s, const char *suffix)
{
    size_t ns = strlen(s), nx = strlen(suffix);
    if (nx > ns) return 0;
    return str_ieq(s + ns - nx, suffix);
}

static int str_istarts(const char *s, const char *prefix)
{
    size_t np = strlen(prefix);
    if (strlen(s) < np) return 0;
    for (size_t i = 0; i < np; i++)
        if (tolower((unsigned char)s[i]) != tolower((unsigned char)prefix[i]))
            return 0;
    return 1;
}

static int path_join(char *out, size_t outsz, const char *a, const char *b)
{
    size_t na = strlen(a);
    while (na > 1 && (a[na - 1] == '/' || a[na - 1] == '\\')) na--;
    const char *sep = (na > 0 && (a[na - 1] == '/' || a[na - 1] == '\\')) ? "" : "/";
    while (*b == '/' || *b == '\\') b++;
    int n = snprintf(out, outsz, "%.*s%s%s", (int)na, a, sep, b);
    return (n < 0 || (size_t)n >= outsz) ? -1 : 0;
}

static int path_dirname(const char *path, char *out, size_t outsz)
{
    size_t n = strlen(path);
    while (n > 1 && (path[n - 1] == '/' || path[n - 1] == '\\')) n--;
    const char *slash = NULL;
    for (size_t i = n; i > 0; i--) {
        if (path[i - 1] == '/' || path[i - 1] == '\\') { slash = path + i - 1; break; }
    }
    if (!slash) { snprintf(out, outsz, "."); return 0; }
    size_t len = (size_t)(slash - path);
    if (len == 0) len = 1;
#ifdef _WIN32
    if (len == 2 && path[1] == ':') len = 3;
#endif
    if (len >= outsz) return -1;
    memcpy(out, path, len);
    out[len] = '\0';
    return 0;
}

static int abs_path(const char *path, char *out, size_t outsz)
{
    if (!path || !*path) return -1;
#ifdef _WIN32
    if (!_fullpath(out, path, outsz)) return -1;
    return 0;
#else
    if (path[0] == '/') {
        if (snprintf(out, outsz, "%s", path) >= (int)outsz) return -1;
        return 0;
    }
    char cwd[PATHBUF];
    if (!getcwd(cwd, sizeof cwd)) return -1;
    if (snprintf(out, outsz, "%s/%s", cwd, path) >= (int)outsz) return -1;
    return 0;
#endif
}

static int dir_exists(const char *path)
{
#ifdef _WIN32
    DWORD a = GetFileAttributesA(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

static int file_size_of(const char *path, uint64_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
#ifdef _WIN32
    if (_fseeki64(f, 0, SEEK_END) != 0) { fclose(f); return 0; }
    __int64 n = _ftelli64(f);
#else
    if (fseeko(f, 0, SEEK_END) != 0) { fclose(f); return 0; }
    off_t n = ftello(f);
#endif
    fclose(f);
    if (n < 0) return 0;
    if (size) *size = (uint64_t)n;
    return 1;
}

static int mkdir_one(const char *path)
{
#ifdef _WIN32
    int rc = _mkdir(path);
#else
    int rc = mkdir(path, 0777);
#endif
    return rc == 0 || errno == EEXIST;
}

static int mkdir_p(const char *path)
{
    if (!path || !*path) return 0;
    char tmp[PATHBUF];
    if (snprintf(tmp, sizeof tmp, "%s", path) >= (int)sizeof tmp) return -1;
    size_t n = strlen(tmp);
    while (n > 1 && (tmp[n - 1] == '/' || tmp[n - 1] == '\\')) tmp[--n] = '\0';
    for (size_t i = 1; i < n; i++) {
        if (tmp[i] != '/' && tmp[i] != '\\') continue;
#ifdef _WIN32
        if (i == 2 && tmp[1] == ':') continue;
#endif
        char save = tmp[i];
        tmp[i] = '\0';
        int ok = mkdir_one(tmp);
        tmp[i] = save;
        if (!ok) return -1;
    }
    return mkdir_one(tmp) ? 0 : -1;
}

static int copy_file(const char *src, const char *dst)
{
    FILE *in = fopen(src, "rb");
    if (!in) return -1;
    char tmp[PATHBUF];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", dst) >= (int)sizeof tmp) {
        fclose(in);
        return -1;
    }
    FILE *out = fopen(tmp, "wb");
    if (!out) { fclose(in); return -1; }
    char buf[65536];
    int ok = 1;
    for (;;) {
        size_t n = fread(buf, 1, sizeof buf, in);
        if (n > 0 && fwrite(buf, 1, n, out) != n) { ok = 0; break; }
        if (n < sizeof buf) {
            if (ferror(in)) ok = 0;
            break;
        }
    }
    if (fclose(out) != 0) ok = 0;
    fclose(in);
    if (!ok) { remove(tmp); return -1; }
#ifdef _WIN32
    remove(dst);
#endif
    if (rename(tmp, dst) != 0) { remove(tmp); return -1; }
    return 0;
}

static int copy_tree(const char *src, const char *dst)
{
    if (mkdir_p(dst) != 0) return -1;
#ifdef _WIN32
    char pattern[PATHBUF];
    if (path_join(pattern, sizeof pattern, src, "*") != 0) return -1;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return -1;
    int ok = 1;
    do {
        if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
        char s[PATHBUF], d[PATHBUF];
        if (path_join(s, sizeof s, src, fd.cFileName) != 0 ||
            path_join(d, sizeof d, dst, fd.cFileName) != 0) { ok = 0; break; }
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (copy_tree(s, d) != 0) { ok = 0; break; }
        } else if (copy_file(s, d) != 0) { ok = 0; break; }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return ok ? 0 : -1;
#else
    DIR *dir = opendir(src);
    if (!dir) return -1;
    int ok = 1;
    struct dirent *de;
    while ((de = readdir(dir)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char s[PATHBUF], d[PATHBUF];
        if (path_join(s, sizeof s, src, de->d_name) != 0 ||
            path_join(d, sizeof d, dst, de->d_name) != 0) { ok = 0; break; }
        struct stat st;
        if (stat(s, &st) == 0 && S_ISDIR(st.st_mode)) {
            if (copy_tree(s, d) != 0) { ok = 0; break; }
        } else if (copy_file(s, d) != 0) { ok = 0; break; }
    }
    closedir(dir);
    return ok ? 0 : -1;
#endif
}

static void remove_tree(const char *path)
{
#ifdef _WIN32
    DWORD attr = GetFileAttributesA(path);
    if (attr == INVALID_FILE_ATTRIBUTES) return;
    if (!(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        SetFileAttributesA(path, FILE_ATTRIBUTE_NORMAL);
        DeleteFileA(path);
        return;
    }
    char pattern[PATHBUF];
    if (path_join(pattern, sizeof pattern, path, "*") != 0) return;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
            char child[PATHBUF];
            if (path_join(child, sizeof child, path, fd.cFileName) != 0) continue;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                remove_tree(child);
            } else {
                SetFileAttributesA(child, FILE_ATTRIBUTE_NORMAL);
                DeleteFileA(child);
            }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryA(path);
#else
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (!S_ISDIR(st.st_mode)) {
        unlink(path);
        return;
    }
    DIR *d = opendir(path);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            char child[PATHBUF];
            if (path_join(child, sizeof child, path, de->d_name) == 0)
                remove_tree(child);
        }
        closedir(d);
    }
    rmdir(path);
#endif
}

/* Remove build-only scratch data after a successful prepare (or on an
 * Already built rerun).  The copied game files (build/game), the built
 * program and ready.json stay, so a kept-copy rebuild after an update still
 * works: the next --prepare recreates src/.cache/tmp from the bundled
 * payload. */
static void cleanup_build_scratch(const char *build, const char *binary)
{
    char p[PATHBUF];
    if (path_join(p, sizeof p, build, "src") == 0) remove_tree(p);
    if (path_join(p, sizeof p, build, ".cache") == 0) remove_tree(p);
    if (path_join(p, sizeof p, build, "tmp") == 0) remove_tree(p);
    if (path_join(p, sizeof p, build, "lift_report.txt") == 0) remove(p);
    if (snprintf(p, sizeof p, "%s.pdb", binary) < (int)sizeof p) remove(p);
    if (snprintf(p, sizeof p, "%s.tmp.pdb", binary) < (int)sizeof p) remove(p);
#ifdef _WIN32
    if (snprintf(p, sizeof p, "%s.tmp.exe", binary) < (int)sizeof p) {
        remove(p);
        char pdb[PATHBUF];
        if (snprintf(pdb, sizeof pdb, "%s.pdb", p) < (int)sizeof pdb) remove(pdb);
    }
#else
    if (snprintf(p, sizeof p, "%s.tmp", binary) < (int)sizeof p) {
        remove(p);
        char pdb[PATHBUF];
        if (snprintf(pdb, sizeof pdb, "%s.pdb", p) < (int)sizeof pdb) remove(pdb);
    }
#endif
}

static int cmp_names(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

/* Collect regular files in dir matching filter.  Returns count, or -1. */
typedef int (*FileFilter)(const char *name);
static int collect_files(const char *dir, FileFilter filter,
                         char names[][256], int max_names)
{
    int count = 0;
#ifdef _WIN32
    char pattern[PATHBUF];
    if (path_join(pattern, sizeof pattern, dir, "*") != 0) return -1;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (!filter(fd.cFileName)) continue;
        if (count < max_names) {
            snprintf(names[count], 256, "%s", fd.cFileName);
            count++;
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(dir);
    if (!d) return -1;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        char full[PATHBUF];
        if (path_join(full, sizeof full, dir, de->d_name) != 0) continue;
        struct stat st;
        if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        if (!filter(de->d_name)) continue;
        if (count < max_names) {
            snprintf(names[count], 256, "%s", de->d_name);
            count++;
        }
    }
    closedir(d);
#endif
    qsort(names, (size_t)count, sizeof names[0], cmp_names);
    return count;
}

static int is_game_file(const char *name)
{
    return str_ieq(name, "SIMEARTH.EXE") ||
           str_iends(name, ".OVL") || str_iends(name, ".DAT") ||
           str_iends(name, ".NDX") || str_iends(name, ".WIN") ||
           str_iends(name, ".CFG");
}

static int is_gen_c(const char *name)
{
    return str_istarts(name, "recomp_") && str_iends(name, ".c");
}

static int is_c_file(const char *name)
{
    return str_iends(name, ".c");
}

static int is_any_file(const char *name)
{
    (void)name;
    return 1;
}

/* Find a required game file regardless of case on every filesystem.  DOS
 * dumps turn up with all-uppercase names or all-lowercase names; the copied
 * build directory is normalised to uppercase so the game itself has a stable
 * layout. */
static int find_game_file_ci(const char *dir, const char *wanted,
                             char *actual, size_t actualsz)
{
    char names[MAX_FILES][256];
    int n = collect_files(dir, is_any_file, names, MAX_FILES);
    for (int i = 0; i < n; i++) {
        if (str_ieq(names[i], wanted)) {
            snprintf(actual, actualsz, "%s", names[i]);
            return 0;
        }
    }
    return -1;
}

static const char *const k_required[] = {
    "SIMEARTH.EXE", "GR.OVL", "GLOBE.OVL", "MAP.OVL", "SIM.OVL",
    "SHARED.DAT", "SHARED.NDX", "HCEGAIA.DAT", "HCEGAIA.NDX",
    "SIMEARTH.CFG"
};

const char *const builder_required_files[BUILDER_REQUIRED_COUNT] = {
    "SIMEARTH.EXE", "GR.OVL", "GLOBE.OVL", "MAP.OVL", "SIM.OVL",
    "SHARED.DAT", "SHARED.NDX", "HCEGAIA.DAT", "HCEGAIA.NDX",
    "SIMEARTH.CFG"
};

int builder_validate_game(const char *dir, unsigned *present_mask,
                          char *reason, size_t reasonsz)
{
    unsigned mask = 0;
    if (present_mask) *present_mask = 0;
    if (reason && reasonsz) reason[0] = '\0';
    if (!dir || !*dir) {
        if (reason && reasonsz)
            snprintf(reason, reasonsz, "No SimEarth folder selected.");
        return -1;
    }
    char resolved[PATHBUF];
    if (abs_path(dir, resolved, sizeof resolved) != 0 || !dir_exists(resolved)) {
        if (reason && reasonsz)
            snprintf(reason, reasonsz, "The selected SimEarth folder does not exist.");
        return -1;
    }
    for (size_t i = 0; i < sizeof k_required / sizeof k_required[0]; i++) {
        char actual[256], p[PATHBUF];
        uint64_t sz = 0;
        if (find_game_file_ci(resolved, k_required[i], actual, sizeof actual) == 0 &&
            path_join(p, sizeof p, resolved, actual) == 0 &&
            file_size_of(p, &sz) && sz > 0)
            mask |= 1u << i;
    }
    if (present_mask) *present_mask = mask;
    for (size_t i = 0; i < sizeof k_required / sizeof k_required[0]; i++) {
        if (!(mask & (1u << i))) {
            if (reason && reasonsz)
                snprintf(reason, reasonsz,
                         "Missing required file %s in the SimEarth folder.", k_required[i]);
            return -1;
        }
    }
    char exe_name[256], exe[PATHBUF];
    uint64_t exe_sz = 0;
    if (find_game_file_ci(resolved, "SIMEARTH.EXE", exe_name, sizeof exe_name) != 0 ||
        path_join(exe, sizeof exe, resolved, exe_name) != 0 ||
        !file_size_of(exe, &exe_sz) || exe_sz < 0x5200) {
        if (reason && reasonsz)
            snprintf(reason, reasonsz, "SIMEARTH.EXE is too small to be the 1990 DOS release.");
        return -1;
    }
    FILE *f = fopen(exe, "rb");
    if (!f) {
        if (reason && reasonsz)
            snprintf(reason, reasonsz, "Cannot read SIMEARTH.EXE.");
        return -1;
    }
    unsigned char mz[2] = {0, 0};
    size_t got = fread(mz, 1, 2, f);
    fclose(f);
    if (got != 2 || mz[0] != 'M' || mz[1] != 'Z') {
        if (reason && reasonsz)
            snprintf(reason, reasonsz, "SIMEARTH.EXE is not a DOS MZ executable.");
        return -1;
    }
    return 0;
}

static int validate_game_dir(const char *dir, char *reason, size_t reasonsz)
{
    return builder_validate_game(dir, NULL, reason, reasonsz);
}

int builder_detect_games(const char *only_root, volatile int *cancel,
                         InstallDetectResult *out)
{
    InstallDetectOptions opt;
    memset(&opt, 0, sizeof opt);
    opt.program_dir = g_install_dir[0] ? g_install_dir : NULL;
    opt.only_root = only_root;
    opt.validate = builder_validate_game;
    opt.cancel = cancel;
    return install_detect_run(&opt, out);
}

/* --detect: print ranked candidates.  0 = at least one looks ready to build,
 * 1 = none does, 2 = the folder to search does not exist. */
static int detect(const char *only_root)
{
    static InstallDetectResult r;
    if (only_root && !dir_exists(only_root)) {
        say_err("error: folder to search does not exist: %s\n", only_root);
        return 2;
    }
    builder_detect_games(only_root, NULL, &r);
    for (int i = 0; i < r.count; i++) {
        const InstallCandidate *c = &r.items[i];
        say("candidate %d %s %d/%d %s\n", i + 1, install_status_name(c->status),
            c->found, INSTALL_DETECT_FILES, c->path);
        say("  %s\n", c->reason);
        say("  Found under: %s\n", c->source);
    }
    say("summary candidates=%d ready=%d locations=%d folders=%d entries=%d "
        "ms=%d stopped=%s\n", r.count, r.ready, r.locations, r.folders,
        r.entries, r.elapsed_ms, install_stop_name(r.stop));
    if (r.count)
        say("Nothing was selected. Use one with: Lovelock --prepare "
            "--game=<folder> --data=<data folder>\n");
    else
        say("No SimEarth folder was found. Pass yours with --game=<folder>, "
            "or use Browse in the graphical builder.\n");
    return r.ready ? 0 : 1;
}

int builder_abs_path(const char *path, char *out, size_t outsz)
{
    return abs_path(path, out, outsz);
}

int builder_dir_exists(const char *path)
{
    return dir_exists(path);
}

int builder_file_nonempty(const char *path)
{
    uint64_t sz = 0;
    return file_size_of(path, &sz) && sz > 0;
}

int builder_make_dirs(const char *path)
{
    return mkdir_p(path);
}

const char *builder_default_data_dir(char *out, size_t outsz)
{
    const char *env = getenv("LOVELOCK_BUILDER_DATA");
    if (env && *env) {
        if (snprintf(out, outsz, "%s", env) >= (int)outsz) return NULL;
        return out;
    }
#ifdef _WIN32
    const char *base = getenv("LOCALAPPDATA");
    if (!base || !*base) base = getenv("APPDATA");
    if (base && *base) {
        if (path_join(out, outsz, base, "Lovelock") == 0) return out;
    }
    const char *profile = getenv("USERPROFILE");
    if (profile && *profile) {
        char local[PATHBUF];
        if (path_join(local, sizeof local, profile, "AppData/Local") == 0 &&
            path_join(out, outsz, local, "Lovelock") == 0)
            return out;
    }
#else
    const char *xdg = getenv("XDG_DATA_HOME");
    const char *home = getenv("HOME");
    if (xdg && *xdg) {
        if (path_join(out, outsz, xdg, "Lovelock") == 0) return out;
    } else if (home && *home) {
        char base[PATHBUF];
        if (path_join(base, sizeof base, home, ".local/share") == 0 &&
            path_join(out, outsz, base, "Lovelock") == 0)
            return out;
    }
#endif
    if (g_install_dir[0]) {
        if (path_join(out, outsz, g_install_dir, "LovelockData") == 0) return out;
    }
    if (snprintf(out, outsz, "LovelockData") >= (int)outsz) return NULL;
    return out;
}

const char *builder_config_path(char *out, size_t outsz)
{
    const char *env = getenv("LOVELOCK_BUILDER_CONFIG");
    if (env && *env) {
        if (snprintf(out, outsz, "%s", env) >= (int)outsz) return NULL;
        return out;
    }
#ifdef _WIN32
    const char *base = getenv("APPDATA");
    if (!base || !*base) base = getenv("LOCALAPPDATA");
    if (base && *base) {
        char dir[PATHBUF];
        if (path_join(dir, sizeof dir, base, "Lovelock") == 0 &&
            path_join(out, outsz, dir, "builder.ini") == 0)
            return out;
    }
#else
    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    if (xdg && *xdg) {
        char dir[PATHBUF];
        if (path_join(dir, sizeof dir, xdg, "Lovelock") == 0 &&
            path_join(out, outsz, dir, "builder.ini") == 0)
            return out;
    } else if (home && *home) {
        char base[PATHBUF], dir[PATHBUF];
        if (path_join(base, sizeof base, home, ".config") == 0 &&
            path_join(dir, sizeof dir, base, "Lovelock") == 0 &&
            path_join(out, outsz, dir, "builder.ini") == 0)
            return out;
    }
#endif
    if (g_install_dir[0]) {
        if (path_join(out, outsz, g_install_dir, "builder.ini") == 0) return out;
    }
    return NULL;
}

int builder_build_ready(const char *data_dir, char *binary_out, size_t binary_sz)
{
    if (!data_dir || !*data_dir) return 0;
    char data[PATHBUF], build[PATHBUF], binary[PATHBUF], marker[PATHBUF];
    if (abs_path(data_dir, data, sizeof data) != 0 ||
        path_join(build, sizeof build, data, "build") != 0)
        return 0;
#ifdef _WIN32
    const char *binary_name = "Lovelock.exe";
#else
    const char *binary_name = "Lovelock";
#endif
    if (path_join(binary, sizeof binary, build, binary_name) != 0 ||
        path_join(marker, sizeof marker, build, "ready.json") != 0)
        return 0;
    if (!builder_file_nonempty(binary) || !builder_file_nonempty(marker))
        return 0;
    if (binary_out && binary_sz) snprintf(binary_out, binary_sz, "%s", binary);
    return 1;
}

static uint64_t fnv_update(uint64_t h, const void *data, size_t n)
{
    const unsigned char *p = (const unsigned char *)data;
    for (size_t i = 0; i < n; i++) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static int game_signature(const char *dir, char *out, size_t outsz)
{
    char names[MAX_FILES][256];
    int n = collect_files(dir, is_game_file, names, MAX_FILES);
    if (n < (int)(sizeof k_required / sizeof k_required[0])) return -1;
    uint64_t h = 1469598103934665603ULL;
    char buf[65536];
    for (int i = 0; i < n; i++) {
        h = fnv_update(h, names[i], strlen(names[i]) + 1);
        char p[PATHBUF];
        if (path_join(p, sizeof p, dir, names[i]) != 0) return -1;
        FILE *f = fopen(p, "rb");
        if (!f) return -1;
        size_t got;
        while ((got = fread(buf, 1, sizeof buf, f)) > 0)
            h = fnv_update(h, buf, got);
        if (ferror(f)) { fclose(f); return -1; }
        fclose(f);
    }
    snprintf(out, outsz, "%016llx", (unsigned long long)h);
    return 0;
}

static int read_text(const char *path, char *buf, size_t bufsz)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    size_t n = fread(buf, 1, bufsz - 1, f);
    fclose(f);
    buf[n] = '\0';
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' ||
                     buf[n - 1] == ' ' || buf[n - 1] == '\t'))
        buf[--n] = '\0';
    return 0;
}

static int write_text(const char *path, const char *text)
{
    char tmp[PATHBUF];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) return -1;
    FILE *f = fopen(tmp, "wb");
    if (!f) return -1;
    int ok = fputs(text, f) >= 0 && fclose(f) == 0;
    if (!ok) { remove(tmp); return -1; }
#ifdef _WIN32
    remove(path);
#endif
    if (rename(tmp, path) != 0) { remove(tmp); return -1; }
    return 0;
}

static int marker_value(const char *text, const char *key, char *out, size_t outsz)
{
    size_t klen = strlen(key);
    const char *p = text;
    while (*p) {
        const char *e = strchr(p, '\n');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len > klen && !strncmp(p, key, klen) && p[klen] == '=') {
            size_t vlen = len - klen - 1;
            if (vlen >= outsz) vlen = outsz - 1;
            memcpy(out, p + klen + 1, vlen);
            out[vlen] = '\0';
            return 0;
        }
        if (!e) break;
        p = e + 1;
    }
    return -1;
}

static int marker_valid(const char *marker, const char *version,
                        const char *build_id, const char *game_sig,
                        const char *binary)
{
    char text[1024], v[128], b[128], g[128];
    if (read_text(marker, text, sizeof text) != 0) return 0;
    if (marker_value(text, "version", v, sizeof v) != 0 || strcmp(v, version) != 0) return 0;
    if (marker_value(text, "build_id", b, sizeof b) != 0 || strcmp(b, build_id) != 0) return 0;
    if (marker_value(text, "game_signature", g, sizeof g) != 0 || strcmp(g, game_sig) != 0) return 0;
    uint64_t sz = 0;
    return file_size_of(binary, &sz) && sz > 0;
}

static int set_env(const char *name, const char *value)
{
#ifdef _WIN32
    return _putenv_s(name, value ? value : "") == 0 ? 0 : -1;
#else
    if (!value) return unsetenv(name) == 0 ? 0 : -1;
    return setenv(name, value, 1) == 0 ? 0 : -1;
#endif
}

/* Save/restore the environment variables --prepare changes so a long-lived
 * GUI session does not leak them into the launched game. */
typedef struct BuildEnvSnap {
    char *vals[11];
} BuildEnvSnap;

static const char *const k_build_env[] = {
    "PCRECOMP_HOME", "PYTHONHOME", "PYTHONNOUSERSITE",
    "PYTHONDONTWRITEBYTECODE", "PYTHONUTF8", "PYTHONPATH",
    "ZIG_GLOBAL_CACHE_DIR", "ZIG_LOCAL_CACHE_DIR", "TMP", "TEMP", "TMPDIR"
};

static char *dup_str(const char *s)
{
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static void env_snap_save(BuildEnvSnap *snap)
{
    for (size_t i = 0; i < sizeof k_build_env / sizeof k_build_env[0]; i++)
        snap->vals[i] = dup_str(getenv(k_build_env[i]));
}

static void env_snap_restore(BuildEnvSnap *snap)
{
    for (size_t i = 0; i < sizeof k_build_env / sizeof k_build_env[0]; i++) {
        set_env(k_build_env[i], snap->vals[i]);
        free(snap->vals[i]);
        snap->vals[i] = NULL;
    }
}

/* ---- child process runner with stdout/stderr tee into setup log ---- */

#ifdef _WIN32
static int append_quoted(char *cmd, size_t cmdsz, const char *arg)
{
    size_t pos = strlen(cmd);
    if (pos > 0 && pos + 1 < cmdsz) { cmd[pos++] = ' '; cmd[pos] = '\0'; }
    int quote = (*arg == '\0' || strpbrk(arg, " \t\"") != NULL);
    if (quote && pos + 1 < cmdsz) { cmd[pos++] = '"'; cmd[pos] = '\0'; }
    size_t slashes = 0;
    for (const char *p = arg; ; p++) {
        if (*p == '\\') { slashes++; continue; }
        if (*p == '"') {
            for (size_t i = 0; i < slashes * 2 + 1; i++) {
                if (pos + 1 < cmdsz) cmd[pos++] = '\\';
            }
            if (pos + 1 < cmdsz) cmd[pos++] = '"';
            slashes = 0;
            continue;
        }
        if (*p == '\0') {
            if (quote) {
                for (size_t i = 0; i < slashes; i++) {
                    if (pos + 1 < cmdsz) cmd[pos++] = '\\';
                }
                if (pos + 1 < cmdsz) cmd[pos++] = '"';
            } else {
                for (size_t i = 0; i < slashes; i++) {
                    if (pos + 1 < cmdsz) cmd[pos++] = '\\';
                }
            }
            break;
        }
        for (size_t i = 0; i < slashes; i++) {
            if (pos + 1 < cmdsz) cmd[pos++] = '\\';
        }
        slashes = 0;
        if (pos + 1 < cmdsz) cmd[pos++] = *p;
    }
    cmd[pos] = '\0';
    return 0;
}
#endif

static int run_process(char *const argv[], int *exit_code)
{
    *exit_code = 1;
    if (!argv[0]) return -1;
#ifdef _WIN32
    size_t cmdsz = 262144;
    char *cmd = (char *)calloc(1, cmdsz);
    if (!cmd) return -1;
    for (int i = 0; argv[i]; i++) append_quoted(cmd, cmdsz, argv[i]);
    SECURITY_ATTRIBUTES sa;
    memset(&sa, 0, sizeof sa);
    sa.nLength = sizeof sa;
    sa.bInheritHandle = TRUE;
    HANDLE rd = NULL, wr = NULL;
    if (!CreatePipe(&rd, &wr, &sa, 0)) { free(cmd); return -1; }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOA si;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = wr;
    si.hStdError = wr;
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof pi);
    BOOL ok = CreateProcessA(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW,
                             NULL, NULL, &si, &pi);
    free(cmd);
    CloseHandle(wr);
    if (!ok) { CloseHandle(rd); return -1; }
    char buf[4096];
    DWORD got = 0;
    while (ReadFile(rd, buf, sizeof buf, &got, NULL) && got > 0) {
        emit_output(buf, got);
    }
    CloseHandle(rd);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    *exit_code = (int)code;
    return 0;
#else
    int fds[2];
    if (pipe(fds) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) { close(fds[0]); close(fds[1]); return -1; }
    if (pid == 0) {
        close(fds[0]);
        dup2(fds[1], STDOUT_FILENO);
        dup2(fds[1], STDERR_FILENO);
        close(fds[1]);
        execvp(argv[0], argv);
        fprintf(stderr, "cannot run %s: %s\n", argv[0], strerror(errno));
        _exit(127);
    }
    close(fds[1]);
    char buf[4096];
    ssize_t got;
    while ((got = read(fds[0], buf, sizeof buf)) > 0) {
        emit_output(buf, (size_t)got);
    }
    close(fds[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) break;
    }
    if (WIFEXITED(status)) *exit_code = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) *exit_code = 128 + WTERMSIG(status);
    else *exit_code = 1;
    return 0;
#endif
}

static int exe_dir(const char *argv0, char *out, size_t outsz)
{
    char full[PATHBUF];
#ifdef _WIN32
    DWORD n = GetModuleFileNameA(NULL, full, (DWORD)sizeof full);
    if (n == 0 || n >= sizeof full) return -1;
#else
    ssize_t n = readlink("/proc/self/exe", full, sizeof full - 1);
    if (n > 0) {
        full[n] = '\0';
    } else if (abs_path(argv0, full, sizeof full) != 0) {
        return -1;
    }
#endif
    return path_dirname(full, out, outsz);
}

static void print_help(void)
{
    printf("Lovelock %s\n"
           "\n"
           "Usage:\n"
           "  Lovelock --prepare --game=<SimEarth folder> --data=<data folder>\n"
           "  Lovelock --play <data>/build --data=<data folder> [game options]\n"
           "  Lovelock --gui [--game=<SimEarth folder>] [--data=<data folder>]\n"
           "  Lovelock --detect[=<folder>]\n"
           "  Lovelock --help | --version\n"
           "\n"
           "The release ships build tools, not lifted game code.  --prepare\n"
           "lifts and compiles your own SimEarth DOS copy into the data folder;\n"
           "--play starts that locally built program.  Run with no arguments\n"
           "outside a terminal (for example by double-clicking it) to open the\n"
           "graphical builder menu; --gui forces that menu from a terminal.\n"
           "--detect lists likely SimEarth folders in common places (or only\n"
           "inside <folder>).  It reads local folders and selects nothing.\n",
           LOVELOCK_VERSION);
}

typedef struct Options {
    int prepare;
    int play;
    int gui;
    int detect;
    const char *detect_root;
    int help;
    int version;
    const char *game;
    const char *data;
    const char *play_dir;
    char *extra[MAX_ARGS];
    int extra_n;
} Options;

static int parse_args(int argc, char **argv, Options *o)
{
    memset(o, 0, sizeof *o);
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--help") || !strcmp(a, "-h")) {
            o->help = 1;
        } else if (!strcmp(a, "--version") || !strcmp(a, "-V")) {
            o->version = 1;
        } else if (!strcmp(a, "--gui")) {
            o->gui = 1;
        } else if (!strcmp(a, "--detect")) {
            o->detect = 1;
        } else if (!strncmp(a, "--detect=", 9)) {
            o->detect = 1;
            o->detect_root = a + 9;
        } else if (!strcmp(a, "--prepare")) {
            o->prepare = 1;
        } else if (!strcmp(a, "--play") || !strncmp(a, "--play=", 7)) {
            o->play = 1;
            if (!strncmp(a, "--play=", 7)) {
                o->play_dir = a + 7;
            } else if (i + 1 < argc && argv[i + 1][0] != '-') {
                o->play_dir = argv[++i];
            }
        } else if (!strncmp(a, "--game=", 7)) {
            o->game = a + 7;
        } else if (!strcmp(a, "--game") && i + 1 < argc) {
            o->game = argv[++i];
        } else if (!strncmp(a, "--data=", 7)) {
            o->data = a + 7;
        } else if (!strcmp(a, "--data") && i + 1 < argc) {
            o->data = argv[++i];
        } else if (!strncmp(a, "--data-dir=", 11)) {
            o->data = a + 11;
        } else if (!strcmp(a, "--data-dir") && i + 1 < argc) {
            o->data = argv[++i];
        } else {
            if (o->extra_n < MAX_ARGS - 1) o->extra[o->extra_n++] = argv[i];
        }
    }
    return 0;
}

static int prepare(const Options *o, const char *install_dir)
{
    char data[PATHBUF];
    const char *raw_data = o->data;
    if (!raw_data || !*raw_data) raw_data = getenv("RECOMPLAUNCHER_DATA");
    if (!raw_data || !*raw_data) raw_data = getenv("LOVELOCK_DATA");
    if (!raw_data || !*raw_data) {
        say_err("error: --data=<folder> or RECOMPLAUNCHER_DATA is required\n");
        return 1;
    }
    if (abs_path(raw_data, data, sizeof data) != 0) {
        say_err("error: cannot resolve data folder '%s'\n", raw_data);
        return 1;
    }
    char logs_dir[PATHBUF], log_path[PATHBUF];
    if (mkdir_p(data) != 0 || path_join(logs_dir, sizeof logs_dir, data, "logs") != 0 ||
        mkdir_p(logs_dir) != 0 || path_join(log_path, sizeof log_path, logs_dir, "setup.log") != 0) {
        say_err("error: cannot create data folder '%s'\n", data);
        return 1;
    }
    if (g_setup_log) fclose(g_setup_log);
    g_setup_log = fopen(log_path, "wb");

    char payload[PATHBUF], python[PATHBUF], zig[PATHBUF], app[PATHBUF];
    if (path_join(payload, sizeof payload, install_dir, "payload") != 0 ||
        path_join(app, sizeof app, payload, "app") != 0) {
        say("error: install path is too long\n");
        return 1;
    }
#ifdef _WIN32
    if (path_join(python, sizeof python, payload, "python/python.exe") != 0 ||
        path_join(zig, sizeof zig, payload, "zig/zig.exe") != 0) return 1;
#else
    if (path_join(python, sizeof python, payload, "python/bin/python3") != 0 ||
        path_join(zig, sizeof zig, payload, "zig/zig") != 0) return 1;
#endif
    if (!dir_exists(payload) || !dir_exists(app) || !file_size_of(python, NULL) ||
        !file_size_of(zig, NULL)) {
        say("error: Lovelock's bundled setup tools are missing. Reinstall the release. (dir=%s)\n",
            payload);
        return 1;
    }

    char build_id[256] = LOVELOCK_VERSION;
    char bi_path[PATHBUF];
    if (path_join(bi_path, sizeof bi_path, payload, "BUILD_ID") == 0) {
        char tmp[256];
        if (read_text(bi_path, tmp, sizeof tmp) == 0 && tmp[0])
            snprintf(build_id, sizeof build_id, "%s", tmp);
    }

    char build[PATHBUF], game_copy[PATHBUF], src_root[PATHBUF];
    if (path_join(build, sizeof build, data, "build") != 0 ||
        path_join(game_copy, sizeof game_copy, build, "game") != 0 ||
        path_join(src_root, sizeof src_root, build, "src") != 0 ||
        mkdir_p(build) != 0) {
        say("error: cannot create build folder under %s\n", data);
        return 1;
    }

    say("Lovelock %s setup\n", LOVELOCK_VERSION);
    say("progress 0.02 Checking your SimEarth copy\n");

    char reason[512];
    reason[0] = '\0';
    if (o->game && *o->game) {
        char game_src[PATHBUF];
        if (abs_path(o->game, game_src, sizeof game_src) != 0 || !dir_exists(game_src)) {
            say("wrong-input game The selected SimEarth folder does not exist.\n");
            return 1;
        }
        if (validate_game_dir(game_src, reason, sizeof reason) != 0) {
            say("wrong-input game %s\n", reason);
            return 1;
        }
        if (strcmp(game_src, game_copy) != 0) {
            char names[MAX_FILES][256];
            int n = collect_files(game_src, is_game_file, names, MAX_FILES);
            if (n <= 0 || mkdir_p(game_copy) != 0) {
                say("error: cannot prepare the game-file copy under %s\n", game_copy);
                return 1;
            }
            say("progress 0.05 Copying your SimEarth files into the data folder\n");
            for (int i = 0; i < n; i++) {
                char upper[256];
                snprintf(upper, sizeof upper, "%s", names[i]);
                for (char *u = upper; *u; u++)
                    *u = (char)toupper((unsigned char)*u);
                char s[PATHBUF], d[PATHBUF];
                if (path_join(s, sizeof s, game_src, names[i]) != 0 ||
                    path_join(d, sizeof d, game_copy, upper) != 0 ||
                    copy_file(s, d) != 0) {
                    say("error: cannot copy %s\n", names[i]);
                    return 1;
                }
            }
        }
    } else {
        if (!dir_exists(game_copy) || validate_game_dir(game_copy, reason, sizeof reason) != 0) {
            if (!reason[0])
                snprintf(reason, sizeof reason, "No SimEarth folder was selected.");
            say("wrong-input game %s\n", reason);
            return 1;
        }
    }

    char sig[64];
    if (game_signature(game_copy, sig, sizeof sig) != 0) {
        say("error: cannot read the copied game files under %s\n", game_copy);
        return 1;
    }

    char binary[PATHBUF], marker[PATHBUF];
#ifdef _WIN32
    const char *binary_name = "Lovelock.exe";
#else
    const char *binary_name = "Lovelock";
#endif
    if (path_join(binary, sizeof binary, build, binary_name) != 0 ||
        path_join(marker, sizeof marker, build, "ready.json") != 0) {
        say("error: build path is too long\n");
        return 1;
    }
    if (marker_valid(marker, LOVELOCK_VERSION, build_id, sig, binary)) {
        cleanup_build_scratch(build, binary);
        say("progress 1 Already built\n");
        return 0;
    }
    remove(marker);

    char cache_dir[PATHBUF], tmp_dir[PATHBUF], gen_dir[PATHBUF];
    if (path_join(cache_dir, sizeof cache_dir, build, ".cache/zig") != 0 ||
        mkdir_p(cache_dir) != 0 ||
        path_join(tmp_dir, sizeof tmp_dir, build, "tmp") != 0 ||
        mkdir_p(tmp_dir) != 0 ||
        path_join(gen_dir, sizeof gen_dir, src_root, "recomp/gen") != 0) {
        say("error: cannot create build work folders\n");
        return 1;
    }

    say("progress 0.08 Copying Lovelock runtime sources\n");
    char payload_src[PATHBUF];
    if (path_join(payload_src, sizeof payload_src, app, "src") != 0 ||
        copy_tree(payload_src, src_root) != 0 || mkdir_p(gen_dir) != 0) {
        say("error: cannot copy bundled runtime sources\n");
        return 1;
    }

    char pcrecomp_home[PATHBUF], python_home[PATHBUF], zig_global[PATHBUF], zig_local[PATHBUF];
    char lift_script[PATHBUF], catalog[PATHBUF], report[PATHBUF];
    if (path_join(pcrecomp_home, sizeof pcrecomp_home, app, "vendor/pcrecomp") != 0 ||
        path_join(python_home, sizeof python_home, payload, "python") != 0 ||
        path_join(zig_global, sizeof zig_global, cache_dir, "global") != 0 ||
        path_join(zig_local, sizeof zig_local, cache_dir, "local") != 0 ||
        path_join(lift_script, sizeof lift_script, app, "tools/lift_simearth.py") != 0 ||
        path_join(catalog, sizeof catalog, app, "analysis/semantic_symbols.toml") != 0 ||
        path_join(report, sizeof report, build, "lift_report.txt") != 0) {
        say("error: bundle path is too long\n");
        return 1;
    }
    mkdir_p(zig_global);
    mkdir_p(zig_local);
    set_env("PCRECOMP_HOME", pcrecomp_home);
    set_env("PYTHONHOME", python_home);
    set_env("PYTHONNOUSERSITE", "1");
    set_env("PYTHONDONTWRITEBYTECODE", "1");
    set_env("PYTHONUTF8", "1");
    set_env("PYTHONPATH", "");
    set_env("ZIG_GLOBAL_CACHE_DIR", zig_global);
    set_env("ZIG_LOCAL_CACHE_DIR", zig_local);
    set_env("TMP", tmp_dir);
    set_env("TEMP", tmp_dir);
    set_env("TMPDIR", tmp_dir);

    say("progress 0.12 Lifting your SimEarth copy\n");
    char game_arg[PATHBUF], out_arg[PATHBUF], report_arg[PATHBUF], catalog_arg[PATHBUF];
    snprintf(game_arg, sizeof game_arg, "--game-dir=%s", game_copy);
    snprintf(out_arg, sizeof out_arg, "--out=%s", gen_dir);
    snprintf(report_arg, sizeof report_arg, "--report=%s", report);
    snprintf(catalog_arg, sizeof catalog_arg, "--catalog=%s", catalog);
    char *lift_argv[] = {
        python, "-B", lift_script, game_arg, out_arg, report_arg, catalog_arg, NULL
    };
    int rc = 1;
    if (run_process(lift_argv, &rc) != 0 || rc != 0) {
        say("error: Lifting failed (exit %d). See %s for details.\n", rc, log_path);
        return 1;
    }

    say("progress 0.45 Compiling Lovelock for this PC\n");
    char names[MAX_FILES][256];
    int gen_n = collect_files(gen_dir, is_gen_c, names, MAX_FILES);
    if (gen_n < 2) {
        say("error: the lifter did not produce generated C files.\n");
        return 1;
    }
    /* Host feature modules are globbed, like the CMake and build.ps1 builds. */
    char host_dir[PATHBUF];
    static char host_names[MAX_FILES][256];  /* keep the GUI worker stack small */
    if (path_join(host_dir, sizeof host_dir, src_root, "recomp/host") != 0) return 1;
    int host_n = collect_files(host_dir, is_c_file, host_names, MAX_FILES);
    if (host_n < 1 || host_n >= MAX_FILES || gen_n >= MAX_FILES ||
        host_n + gen_n + 64 > MAX_ARGS) {
        say("error: unexpected number of Lovelock source files.\n");
        return 1;
    }

    char temp_bin[PATHBUF];
    if (snprintf(temp_bin, sizeof temp_bin, "%s.tmp%s", binary,
#ifdef _WIN32
                 ".exe"
#else
                 ""
#endif
                 ) >= (int)sizeof temp_bin) return 1;
    remove(temp_bin);

    char *zargv[MAX_ARGS];
    int za = 0;
    zargv[za++] = zig;
    zargv[za++] = "cc";
#ifdef _WIN32
    zargv[za++] = "-target";
    zargv[za++] = "x86_64-windows-gnu";
#else
    zargv[za++] = "-target";
    zargv[za++] = "x86_64-linux-musl";
#endif
    zargv[za++] = "-std=gnu11";
    zargv[za++] = "-O1";
    zargv[za++] = "-s";
    zargv[za++] = "-w";
    zargv[za++] = "-DRECOMP_MEM_HOOK";
    zargv[za++] = "-DRECOMP_TRACE";
    zargv[za++] = "-DRECOMP_IRQ";
    zargv[za++] = "-DSIMEARTH_VERSION=\"" LOVELOCK_VERSION "\"";
    char inc_src[PATHBUF], inc_recomp[PATHBUF], inc_gen[PATHBUF];
    char src_main[PATHBUF], src_cpu[PATHBUF], src_runtime[PATHBUF], src_video[PATHBUF];
    char src_audio[PATHBUF], src_enh[PATHBUF], src_file_dialog[PATHBUF];
    char src_crash[PATHBUF], src_host_ui[PATHBUF];
    if (snprintf(inc_src, sizeof inc_src, "%s", src_root) >= (int)sizeof inc_src ||
        path_join(inc_recomp, sizeof inc_recomp, src_root, "recomp") != 0 ||
        path_join(inc_gen, sizeof inc_gen, src_root, "recomp/gen") != 0 ||
        path_join(src_main, sizeof src_main, src_root, "main.c") != 0 ||
        path_join(src_cpu, sizeof src_cpu, src_root, "recomp/cpu.c") != 0 ||
        path_join(src_runtime, sizeof src_runtime, src_root, "recomp/runtime16.c") != 0 ||
        path_join(src_video, sizeof src_video, src_root, "recomp/video.c") != 0 ||
        path_join(src_audio, sizeof src_audio, src_root, "recomp/audio.c") != 0 ||
        path_join(src_enh, sizeof src_enh, src_root, "recomp/enhancements.c") != 0 ||
        path_join(src_file_dialog, sizeof src_file_dialog, src_root, "recomp/file_dialog.c") != 0 ||
        path_join(src_crash, sizeof src_crash, src_root, "recomp/crash_report.c") != 0 ||
        path_join(src_host_ui, sizeof src_host_ui, src_root, "recomp/host_ui.c") != 0) return 1;
    zargv[za++] = "-I"; zargv[za++] = inc_src;
    zargv[za++] = "-I"; zargv[za++] = inc_recomp;
    zargv[za++] = "-I"; zargv[za++] = inc_gen;
#ifndef _WIN32
    zargv[za++] = "-DSIMEARTH_USE_SDL2";
    zargv[za++] = "-DSDL_MAIN_HANDLED";
    char sdl_inc[PATHBUF], sdl_lib[PATHBUF];
    if (path_join(sdl_inc, sizeof sdl_inc, payload, "sdl/include") != 0 ||
        path_join(sdl_lib, sizeof sdl_lib, payload, "sdl/lib/libSDL2.a") != 0) return 1;
    zargv[za++] = "-I"; zargv[za++] = sdl_inc;
#endif
    zargv[za++] = src_main;
    zargv[za++] = src_cpu;
    zargv[za++] = src_runtime;
    zargv[za++] = src_video;
    zargv[za++] = src_audio;
    zargv[za++] = src_enh;
    zargv[za++] = src_file_dialog;
    zargv[za++] = src_crash;
    zargv[za++] = src_host_ui;
    for (int i = 0; i < host_n; i++) {
        char *p = (char *)malloc(PATHBUF);
        if (!p) return 1;
        if (path_join(p, PATHBUF, host_dir, host_names[i]) != 0) return 1;
        zargv[za++] = p;
    }
    for (int i = 0; i < gen_n; i++) {
        char *p = (char *)malloc(PATHBUF);
        if (!p) return 1;
        if (path_join(p, PATHBUF, gen_dir, names[i]) != 0) return 1;
        zargv[za++] = p;
    }
#ifndef _WIN32
    zargv[za++] = sdl_lib;
    zargv[za++] = "-ldl";
    zargv[za++] = "-lm";
    zargv[za++] = "-lpthread";
#else
    /* The pruned Zig bundle has no resource compiler, so package_builder.py
     * ships the icon already compiled.  A missing icon must not fail a build. */
    char icon_obj[PATHBUF];
    if (path_join(icon_obj, sizeof icon_obj, app, "res/lovelock_icon.o") != 0) return 1;
    if (file_size_of(icon_obj, NULL)) zargv[za++] = icon_obj;
    else say("note: %s is missing; building without an icon\n", icon_obj);
    zargv[za++] = "-luser32";
    zargv[za++] = "-lgdi32";
    zargv[za++] = "-lwinmm";
    zargv[za++] = "-lcomdlg32";
    zargv[za++] = "-lshell32";
#endif
    zargv[za++] = "-o";
    zargv[za++] = temp_bin;
    zargv[za] = NULL;

    char temp_pdb[PATHBUF], temp_pdb_alt[PATHBUF];
    snprintf(temp_pdb, sizeof temp_pdb, "%s.tmp.pdb", binary);
    snprintf(temp_pdb_alt, sizeof temp_pdb_alt, "%s.pdb", temp_bin);
    remove(temp_pdb);
    remove(temp_pdb_alt);
    if (run_process(zargv, &rc) != 0 || rc != 0 || !file_size_of(temp_bin, NULL)) {
        remove(temp_bin);
        remove(temp_pdb);
        remove(temp_pdb_alt);
        say("error: Compiling Lovelock failed (exit %d). See %s for details.\n", rc, log_path);
        return 1;
    }
#ifdef _WIN32
    remove(binary);
#endif
    if (rename(temp_bin, binary) != 0) {
        remove(temp_bin);
        remove(temp_pdb);
        remove(temp_pdb_alt);
        say("error: cannot install the built Lovelock program at %s\n", binary);
        return 1;
    }
    remove(temp_pdb);
    remove(temp_pdb_alt);

    char ready[768];
    snprintf(ready, sizeof ready,
             "version=%s\nbuild_id=%s\ngame_signature=%s\nbinary=%s\n",
             LOVELOCK_VERSION, build_id, sig, binary_name);
    if (write_text(marker, ready) != 0) {
        say("error: cannot write the build marker %s\n", marker);
        return 1;
    }
    cleanup_build_scratch(build, binary);
    say("progress 1 Built Lovelock %s\n", LOVELOCK_VERSION);
    return 0;
}

static int play_run(const Options *o, int *exit_code)
{
    *exit_code = 1;
    char data[PATHBUF];
    const char *raw_data = o->data;
    if (!raw_data || !*raw_data) raw_data = getenv("RECOMPLAUNCHER_DATA");
    if (!raw_data || !*raw_data) raw_data = getenv("LOVELOCK_DATA");
    if (!raw_data || !*raw_data) {
        say_err("error: --data=<folder> or RECOMPLAUNCHER_DATA is required\n");
        return -1;
    }
    if (abs_path(raw_data, data, sizeof data) != 0) {
        say_err("error: cannot resolve data folder '%s'\n", raw_data);
        return -1;
    }
    char build[PATHBUF];
    if (o->play_dir && *o->play_dir) {
        if (abs_path(o->play_dir, build, sizeof build) != 0) {
            say_err("error: cannot resolve build folder '%s'\n", o->play_dir);
            return -1;
        }
    } else if (path_join(build, sizeof build, data, "build") != 0) {
        return -1;
    }
#ifdef _WIN32
    const char *binary_name = "Lovelock.exe";
#else
    const char *binary_name = "Lovelock";
#endif
    char binary[PATHBUF], marker[PATHBUF], game_dir[PATHBUF];
    char prefs[PATHBUF], game_arg[PATHBUF], prefs_arg[PATHBUF], data_arg[PATHBUF];
    if (path_join(binary, sizeof binary, build, binary_name) != 0 ||
        path_join(marker, sizeof marker, build, "ready.json") != 0 ||
        path_join(game_dir, sizeof game_dir, build, "game") != 0 ||
        path_join(prefs, sizeof prefs, data, "host.ini") != 0) return -1;
    if (!file_size_of(binary, NULL) || !file_size_of(marker, NULL)) {
        say_err("error: Lovelock has not been built in %s yet. Run setup first.\n", build);
        return -1;
    }
    snprintf(game_arg, sizeof game_arg, "--game-dir=%s", game_dir);
    snprintf(prefs_arg, sizeof prefs_arg, "--prefs=%s", prefs);
    snprintf(data_arg, sizeof data_arg, "--data-dir=%s", data);
    char *pargv[MAX_ARGS];
    int pa = 0;
    pargv[pa++] = binary;
    pargv[pa++] = game_arg;
    pargv[pa++] = prefs_arg;
    pargv[pa++] = data_arg;
    for (int i = 0; i < o->extra_n && pa < MAX_ARGS - 1; i++)
        pargv[pa++] = o->extra[i];
    pargv[pa] = NULL;
    int rc = 1;
    if (run_process(pargv, &rc) != 0) {
        say_err("error: cannot start %s\n", binary);
        return -1;
    }
    *exit_code = rc;
    return 0;
}

static int play(const Options *o)
{
    int ec = 1;
    if (play_run(o, &ec) != 0) return 1;
    return ec;
}

int builder_prepare_game(const char *game_dir, const char *data_dir)
{
    if (g_setup_log) { fclose(g_setup_log); g_setup_log = NULL; }
    BuildEnvSnap snap;
    env_snap_save(&snap);
    Options o;
    memset(&o, 0, sizeof o);
    o.prepare = 1;
    o.game = game_dir;
    o.data = data_dir;
    int rc = prepare(&o, g_install_dir);
    env_snap_restore(&snap);
    if (g_setup_log) { fclose(g_setup_log); g_setup_log = NULL; }
    return rc;
}

int builder_play_game(const char *data_dir, int *exit_code)
{
    Options o;
    memset(&o, 0, sizeof o);
    o.play = 1;
    o.data = data_dir;
    int ec = 1;
    if (play_run(&o, &ec) != 0) return -1;
    if (exit_code) *exit_code = ec;
    return 0;
}

int builder_has_terminal(void)
{
#ifdef _WIN32
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    DWORD ot = (out && out != INVALID_HANDLE_VALUE) ? GetFileType(out) : FILE_TYPE_UNKNOWN;
    DWORD et = (err && err != INVALID_HANDLE_VALUE) ? GetFileType(err) : FILE_TYPE_UNKNOWN;
    if (ot == FILE_TYPE_PIPE || ot == FILE_TYPE_DISK ||
        et == FILE_TYPE_PIPE || et == FILE_TYPE_DISK)
        return 1;
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        freopen("CONOUT$", "w", stdout);
        freopen("CONOUT$", "w", stderr);
        return 1;
    }
    if (GetConsoleWindow() != NULL) return 1;
    return 0;
#else
    return isatty(STDIN_FILENO) || isatty(STDOUT_FILENO) || isatty(STDERR_FILENO);
#endif
}

int main(int argc, char **argv)
{
    int has_term = builder_has_terminal();
    Options o;
    parse_args(argc, argv, &o);
    if (o.help) {
        print_help();
        return 0;
    }
    if (o.version) {
        printf("Lovelock %s\n", LOVELOCK_VERSION);
        return 0;
    }
    char install[PATHBUF];
    if (exe_dir(argv[0], install, sizeof install) != 0) {
        say_err("error: cannot locate the Lovelock installation folder\n");
        return 1;
    }
    if (snprintf(g_install_dir, sizeof g_install_dir, "%s", install) >=
        (int)sizeof g_install_dir) {
        say_err("error: installation path is too long\n");
        return 1;
    }
    if (o.detect) {
        if (o.gui || o.prepare || o.play) {
            say_err("error: use --detect on its own\n");
            return 2;
        }
        return detect(o.detect_root);
    }
    if (o.gui || (argc == 1 && !has_term)) {
        if (o.prepare || o.play) {
            say_err("error: use either --gui or --prepare/--play, not both\n");
            return 2;
        }
        return builder_gui_run(o.game, o.data);
    }
    if (o.prepare && o.play) {
        say_err("error: use either --prepare or --play, not both\n");
        return 2;
    }
    int rc;
    if (o.prepare) rc = builder_prepare_game(o.game, o.data);
    else if (o.play) rc = play(&o);
    else {
        print_help();
        rc = 0;
    }
    return rc;
}
