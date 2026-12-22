/*
 * install_detect.c - bounded, read-only search for SimEarth DOS folders.
 *
 * A breadth-first walk over a fixed list of common locations.  Folders whose
 * names look game-related are visited first and may be followed deeper than
 * ordinary ones, so "Documents/emulators/DOS/roms/SimEarth" is found without
 * walking all of Documents.  Links are not followed, network drives and
 * online-only cloud files are not touched, and drive roots are never walked.
 *
 * Only directory listings are read, plus the header of SIMEARTH.EXE (through
 * the caller's validator) once a folder has all ten files.
 */
#ifndef _WIN32
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700   /* POSIX.1-2008 plus realpath() on musl */
#endif
#endif
#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#ifdef _MSC_VER
#pragma comment(lib, "advapi32")
#endif
#else
#include <dirent.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/vfs.h>
#endif
#endif

#include "install_detect.h"

#define MAX_ROOTS 96
#define MAX_QUEUE 10000
#define MIN_MARKERS 4   /* files needed to list a folder with no SIMEARTH.EXE */
#define EXE_BIT 1u
#define ALL_FILES ((1u << INSTALL_DETECT_FILES) - 1u)

const char *const install_detect_files[INSTALL_DETECT_FILES] = {
    "SIMEARTH.EXE", "GR.OVL", "GLOBE.OVL", "MAP.OVL", "SIM.OVL",
    "SHARED.DAT", "SHARED.NDX", "HCEGAIA.DAT", "HCEGAIA.NDX",
    "SIMEARTH.CFG"
};

/* About half the size of each file in the 1990 release.  Smaller files are
 * reported as probably truncated; the game's resource checks do the exact
 * validation later. */
static const uint64_t k_min_size[INSTALL_DETECT_FILES] = {
    200000, 9000, 9000, 10000, 12000, 50000, 700, 150000, 1800, 1
};

typedef struct Root {
    char *path;
    const char *label;
    int depth;
} Root;

typedef struct Node {
    struct Node *next;
    char *path;
    int depth;   /* ordinary levels used */
    int total;   /* all levels used */
    int root;
} Node;

typedef struct Queue {
    Node *head, *tail;
} Queue;

typedef struct Scan {
    const InstallDetectOptions *opt;
    InstallDetectResult *out;
    Root roots[MAX_ROOTS];
    int nroots;
    Queue likely, other;
    int queued;
    uint64_t *visited;
    int nvisited;
    uint64_t start;
    int max_ms, max_dirs, max_entries, max_depth;
} Scan;

/* What one folder listing said about the ten required files. */
typedef struct Listing {
    unsigned present;
    unsigned online_only;
    uint64_t size[INSTALL_DETECT_FILES];
} Listing;

/* ---- helpers ----------------------------------------------------------- */

static uint64_t now_ms(void)
{
#ifdef _WIN32
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
#endif
}

static int is_sep(char c)
{
#ifdef _WIN32
    return c == '/' || c == '\\';
#else
    return c == '/';
#endif
}

static int name_ieq(const char *a, const char *b)
{
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++;
        b++;
    }
    return *a == *b;
}

static int name_has(const char *name, const char *word)
{
    size_t n = strlen(word);
    for (; *name; name++) {
        size_t i = 0;
        while (i < n && name[i] &&
               tolower((unsigned char)name[i]) == word[i]) i++;
        if (i == n) return 1;
    }
    return 0;
}

static int join(char *out, size_t outsz, const char *dir, const char *name)
{
#ifdef _WIN32
    const char *sep = "\\";
#else
    const char *sep = "/";
#endif
    size_t n = strlen(dir);
    if (n > 0 && is_sep(dir[n - 1])) sep = "";
    int r = snprintf(out, outsz, "%s%s%s", dir, sep, name);
    return r > 0 && (size_t)r < outsz;
}

/* Remove the last path component; 0 when there is no parent left. */
static int parent_of(const char *path, char *out, size_t outsz)
{
    size_t n = strlen(path);
    while (n > 0 && is_sep(path[n - 1])) n--;
    while (n > 0 && !is_sep(path[n - 1])) n--;
    if (n == 0 || n >= outsz) return 0;
    memcpy(out, path, n);
    out[n] = '\0';
    while (n > 1 && is_sep(out[n - 1]) && out[n - 2] != ':') out[--n] = '\0';
    return 1;
}

static int is_drive_root(const char *path)
{
#ifdef _WIN32
    return isalpha((unsigned char)path[0]) && path[1] == ':' &&
           (path[2] == '\0' || (is_sep(path[2]) && path[3] == '\0'));
#else
    return !strcmp(path, "/");
#endif
}

static char *copy_str(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static void append(char *out, size_t outsz, const char *fmt, ...)
{
    size_t n = strlen(out);
    if (n + 1 >= outsz) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(out + n, outsz - n, fmt, ap);
    va_end(ap);
}

/* Absolute path of an existing local folder; 0 for anything else.  Network
 * locations are refused before they are opened. */
static int resolve_local_dir(const char *path, char *out, size_t outsz)
{
#ifdef _WIN32
    if (is_sep(path[0]) && is_sep(path[1])) return 0;   /* UNC */
    DWORD n = GetFullPathNameA(path, (DWORD)outsz, out, NULL);
    if (n == 0 || n >= outsz) return 0;
    if (is_sep(out[0]) && is_sep(out[1])) return 0;
    if (out[1] == ':') {
        char drive[4] = {out[0], ':', '\\', '\0'};
        UINT type = GetDriveTypeA(drive);
        if (type == DRIVE_REMOTE || type == DRIVE_NO_ROOT_DIR) return 0;
    }
    while (n > 3 && is_sep(out[n - 1])) out[--n] = '\0';
    DWORD attr = GetFileAttributesA(out);
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
#else
    char *real = realpath(path, NULL);
    if (!real) return 0;
    struct stat st;
    int ok = strlen(real) < outsz && stat(real, &st) == 0 && S_ISDIR(st.st_mode);
    if (ok) memcpy(out, real, strlen(real) + 1);
    free(real);
    return ok;
#endif
}

#ifndef _WIN32
static int is_network_dir(const char *path)
{
#ifdef __linux__
    struct statfs fs;
    if (statfs(path, &fs) != 0) return 0;
    switch ((unsigned long)fs.f_type & 0xFFFFFFFFul) {
    case 0x6969ul:        /* NFS */
    case 0x517Bul:        /* SMB */
    case 0xFF534D42ul:    /* CIFS */
    case 0xFE534D42ul:    /* SMB2 */
        return 1;
    default:
        return 0;
    }
#else
    (void)path;
    return 0;
#endif
}
#endif

/* ---- locations --------------------------------------------------------- */

static void add_root(Scan *s, const char *path, const char *label, int depth)
{
    char full[INSTALL_DETECT_PATH];
    if (!path || !*path || s->nroots >= MAX_ROOTS) return;
    if (!resolve_local_dir(path, full, sizeof full)) return;
    for (int i = 0; i < s->nroots; i++) {
#ifdef _WIN32
        if (name_ieq(s->roots[i].path, full)) return;
#else
        if (!strcmp(s->roots[i].path, full)) return;
#endif
    }
    /* Never walk a whole drive: look at the root folder itself only. */
    if (is_drive_root(full)) depth = -1;
    Root *r = &s->roots[s->nroots];
    r->path = copy_str(full);
    if (!r->path) return;
    r->label = label;
    r->depth = depth;
    s->nroots++;
}

static void add_under(Scan *s, const char *base, const char *sub,
                      const char *label)
{
    char p[INSTALL_DETECT_PATH];
    if (base && *base && join(p, sizeof p, base, sub))
        add_root(s, p, label, INSTALL_DETECT_DEPTH);
}

/* Steam records extra library folders in a small text file:
 *     "path"    "D:\\SteamLibrary" */
static void add_steam(Scan *s, const char *steam)
{
    static const char label[] = "Steam library";
    char vdf[INSTALL_DETECT_PATH], line[INSTALL_DETECT_PATH];
    if (!steam || !*steam) return;
    if (!resolve_local_dir(steam, vdf, sizeof vdf)) return;
    add_under(s, steam, "steamapps/common", label);
    if (!join(vdf, sizeof vdf, steam, "steamapps/libraryfolders.vdf")) return;
    FILE *f = fopen(vdf, "rb");
    if (!f) return;
    for (int i = 0; i < 4096 && fgets(line, sizeof line, f); i++) {
        char *p = strstr(line, "\"path\"");
        if (!p || !(p = strchr(p + 6, '"'))) continue;
        char lib[INSTALL_DETECT_PATH];
        size_t n = 0;
        for (p++; *p && *p != '"' && n + 1 < sizeof lib; p++) {
            if (*p == '\\' && p[1]) p++;
            lib[n++] = *p;
        }
        lib[n] = '\0';
        add_under(s, lib, "steamapps/common", label);
    }
    fclose(f);
}

#ifdef _WIN32
static int reg_string(HKEY base, const char *key, const char *value,
                      REGSAM view, char *out, size_t outsz)
{
    HKEY h;
    if (RegOpenKeyExA(base, key, 0, KEY_QUERY_VALUE | view, &h) != ERROR_SUCCESS)
        return 0;
    DWORD type = 0, n = (DWORD)(outsz - 1);
    LONG rc = RegQueryValueExA(h, value, NULL, &type, (BYTE *)out, &n);
    RegCloseKey(h);
    if (rc != ERROR_SUCCESS || type != REG_SZ) return 0;
    out[n] = '\0';
    return out[0] != '\0';
}

static void add_registry(Scan *s)
{
    char path[INSTALL_DETECT_PATH];
    if (reg_string(HKEY_CURRENT_USER, "Software\\Valve\\Steam", "SteamPath",
                   0, path, sizeof path))
        add_steam(s, path);
    if (reg_string(HKEY_LOCAL_MACHINE, "SOFTWARE\\Valve\\Steam", "InstallPath",
                   KEY_WOW64_32KEY, path, sizeof path))
        add_steam(s, path);

    static const char gog[] = "SOFTWARE\\GOG.com\\Games";
    HKEY h;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, gog, 0,
                      KEY_ENUMERATE_SUB_KEYS | KEY_WOW64_32KEY, &h) != ERROR_SUCCESS)
        return;
    for (DWORD i = 0; i < 256; i++) {
        char id[256], key[320], name[256];
        DWORD n = sizeof id;
        if (RegEnumKeyExA(h, i, id, &n, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        snprintf(key, sizeof key, "%s\\%s", gog, id);
        /* The rest of the GOG library is not our business. */
        if (reg_string(HKEY_LOCAL_MACHINE, key, "gameName", KEY_WOW64_32KEY,
                       name, sizeof name) &&
            (name_has(name, "simearth") || name_has(name, "sim earth")) &&
            reg_string(HKEY_LOCAL_MACHINE, key, "path", KEY_WOW64_32KEY,
                       path, sizeof path))
            add_root(s, path, "GOG registry entry", INSTALL_DETECT_DEPTH);
    }
    RegCloseKey(h);
}
#endif

/* LOVELOCK_DETECT_ROOTS replaces every built-in location. */
static int add_override_roots(Scan *s)
{
    const char *list = getenv("LOVELOCK_DETECT_ROOTS");
    if (!list) return 0;
#ifdef _WIN32
    const char sep = ';';
#else
    const char sep = ':';
#endif
    while (*list) {
        char path[INSTALL_DETECT_PATH];
        const char *end = strchr(list, sep);
        size_t n = end ? (size_t)(end - list) : strlen(list);
        if (n > 0 && n < sizeof path) {
            memcpy(path, list, n);
            path[n] = '\0';
            add_root(s, path, "LOVELOCK_DETECT_ROOTS", INSTALL_DETECT_DEPTH);
        }
        if (!end) break;
        list = end + 1;
    }
    return 1;
}

static void add_locations(Scan *s)
{
    char p[INSTALL_DETECT_PATH];
    if (s->opt->only_root) {
        add_root(s, s->opt->only_root, "chosen folder", INSTALL_DETECT_DEPTH);
        return;
    }
    if (add_override_roots(s)) return;

    add_root(s, getenv("SIMEARTH_DIR"), "SIMEARTH_DIR", 1);
    add_root(s, getenv("LOVELOCK_BUILDER_GAME"), "LOVELOCK_BUILDER_GAME", 1);

    static const char beside[] = "next to Lovelock";
    const char *program = s->opt->program_dir;
#ifndef _WIN32
    /* An AppImage runs from a temporary mount; use the file's own folder. */
    const char *appimage = getenv("APPIMAGE");
    char appdir[INSTALL_DETECT_PATH];
    if (appimage && parent_of(appimage, appdir, sizeof appdir)) program = appdir;
#endif
    if (program) {
        add_root(s, program, beside, 1);
        if (parent_of(program, p, sizeof p)) add_root(s, p, beside, 1);
    }
    add_root(s, ".", "current folder", 1);

#ifdef _WIN32
    static const char *const drive_dirs[] = {
        "SIMEARTH", "MAXIS", "GAMES", "DOS", "DOSGAMES", "OLDGAMES", "DOSBOX",
        "GOG Games", "eXoDOS"
    };
    static const char *const home_dirs[] = {
        "Games", "DOS", "DOSBox", "Emulation", "ROMs",
        "Downloads", "Desktop", "Documents"
    };
    const char *drive = getenv("SystemDrive");
    const char *home = getenv("USERPROFILE");
    add_registry(s);
    if (drive && *drive) {
        char base[INSTALL_DETECT_PATH];
        snprintf(base, sizeof base, "%s\\", drive);
        for (size_t i = 0; i < sizeof drive_dirs / sizeof drive_dirs[0]; i++)
            add_under(s, base, drive_dirs[i], "system drive game folder");
    }
    const char *pf[] = {getenv("ProgramFiles(x86)"), getenv("ProgramFiles")};
    for (int i = 0; i < 2; i++) {
        add_under(s, pf[i], "GOG Galaxy\\Games", "GOG Galaxy library");
        add_under(s, pf[i], "Maxis", "Program Files");
        if (pf[i] && join(p, sizeof p, pf[i], "Steam")) add_steam(s, p);
    }
    for (size_t i = 0; i < sizeof home_dirs / sizeof home_dirs[0]; i++)
        add_under(s, home, home_dirs[i], "user folder");
    const char *cloud = getenv("OneDrive");
    add_under(s, cloud, "Desktop", "user folder");
    add_under(s, cloud, "Documents", "user folder");
#else
    static const char *const home_dirs[] = {
        "Games", "games", "GOG Games", "dos", "DOS", "dosbox", "DOSBox",
        ".dosbox", "Emulation", "ROMs", "roms", "RetroPie/roms",
        "Downloads", "Desktop", "Documents"
    };
    static const char *const steam_dirs[] = {
        ".steam/steam", ".local/share/Steam",
        ".var/app/com.valvesoftware.Steam/.local/share/Steam"
    };
    const char *home = getenv("HOME");
    if (home && *home) {
        for (size_t i = 0; i < sizeof steam_dirs / sizeof steam_dirs[0]; i++)
            if (join(p, sizeof p, home, steam_dirs[i])) add_steam(s, p);
        for (size_t i = 0; i < sizeof home_dirs / sizeof home_dirs[0]; i++)
            add_under(s, home, home_dirs[i], "home folder");
    }
    add_root(s, "/usr/local/games", "system game folder", INSTALL_DETECT_DEPTH);
#endif
}

/* ---- walk -------------------------------------------------------------- */

static int likely_name(const char *name)
{
    static const char *const words[] = {
        "simear", "sim earth", "sim_earth", "sim-earth", "maxis", "dos",
        "game", "roms", "emulat", "retro", "exo"
    };
    for (size_t i = 0; i < sizeof words / sizeof words[0]; i++)
        if (name_has(name, words[i])) return 1;
    return 0;
}

static int skipped_name(const char *name)
{
    return name[0] == '.' || name[0] == '$' ||
           name_ieq(name, "node_modules") || name_ieq(name, "AppData");
}

static void stop_scan(Scan *s, InstallStop why)
{
    if (s->out->stop == INSTALL_STOP_NONE) s->out->stop = why;
}

/* 1 once a limit is reached. */
static int over_limit(Scan *s)
{
    if (s->out->stop != INSTALL_STOP_NONE) return 1;
    if (s->opt->cancel && *s->opt->cancel) stop_scan(s, INSTALL_STOP_CANCELLED);
    else if (now_ms() - s->start >= (uint64_t)s->max_ms)
        stop_scan(s, INSTALL_STOP_TIME);
    else if (s->out->folders >= s->max_dirs) stop_scan(s, INSTALL_STOP_FOLDERS);
    else if (s->out->entries >= s->max_entries)
        stop_scan(s, INSTALL_STOP_ENTRIES);
    return s->out->stop != INSTALL_STOP_NONE;
}

static void enqueue(Scan *s, int likely, const char *path, int depth,
                    int total, int root)
{
    if (s->queued >= MAX_QUEUE) {
        stop_scan(s, INSTALL_STOP_FOLDERS);
        return;
    }
    Node *n = (Node *)calloc(1, sizeof *n);
    char *copy = copy_str(path);
    if (!n || !copy) {
        free(n);
        free(copy);
        return;
    }
    n->path = copy;
    n->depth = depth;
    n->total = total;
    n->root = root;
    Queue *q = likely ? &s->likely : &s->other;
    if (q->tail) q->tail->next = n;
    else q->head = n;
    q->tail = n;
    s->queued++;
}

static Node *dequeue(Scan *s)
{
    Queue *q = s->likely.head ? &s->likely : &s->other;
    Node *n = q->head;
    if (!n) return NULL;
    q->head = n->next;
    if (!q->head) q->tail = NULL;
    s->queued--;
    return n;
}

/* Overlapping locations (Documents and the current folder, say) are common. */
static int already_visited(Scan *s, const char *path)
{
    uint64_t h = 1469598103934665603ULL;
    for (const char *p = path; *p; p++) {
        unsigned char c = (unsigned char)*p;
#ifdef _WIN32
        c = (unsigned char)(is_sep(*p) ? '\\' : tolower(c));
#endif
        h = (h ^ c) * 1099511628211ULL;
    }
    for (int i = 0; i < s->nvisited; i++)
        if (s->visited[i] == h) return 1;
    if (s->nvisited < s->max_dirs) s->visited[s->nvisited++] = h;
    return 0;
}

static void note_file(Listing *l, const char *name, uint64_t size, int online)
{
    for (int i = 0; i < INSTALL_DETECT_FILES; i++) {
        if (!name_ieq(name, install_detect_files[i])) continue;
        l->present |= 1u << i;
        l->size[i] = size;
        if (online) l->online_only |= 1u << i;
        return;
    }
}

static void note_subdir(Scan *s, const Node *at, const char *name)
{
    char child[INSTALL_DETECT_PATH];
    int limit = s->roots[at->root].depth;
    if (limit > s->max_depth) limit = s->max_depth;
    if (limit <= 0 || at->total >= INSTALL_DETECT_HINT_DEPTH ||
        skipped_name(name)) return;
    int likely = likely_name(name);
    int depth = at->depth + (likely ? 0 : 1);
    if (depth > limit || !join(child, sizeof child, at->path, name)) return;
    enqueue(s, likely, child, depth, at->total + 1, at->root);
}

/* List one folder: required files into *l, subfolders into the queues. */
static void list_dir(Scan *s, const Node *at, Listing *l)
{
#ifdef _WIN32
    const DWORD online_bits = 0x1000u | 0x40000u | 0x400000u; /* offline/recall */
    char pattern[INSTALL_DETECT_PATH];
    if (!join(pattern, sizeof pattern, at->path, "*")) return;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (over_limit(s)) break;
        s->out->entries++;
        DWORD attr = fd.dwFileAttributes;
        if (attr & FILE_ATTRIBUTE_DIRECTORY) {
            int link = (attr & FILE_ATTRIBUTE_REPARSE_POINT) &&
                       (fd.dwReserved0 == IO_REPARSE_TAG_SYMLINK ||
                        fd.dwReserved0 == IO_REPARSE_TAG_MOUNT_POINT);
            if (!link && !(attr & online_bits)) note_subdir(s, at, fd.cFileName);
        } else {
            note_file(l, fd.cFileName,
                      ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow,
                      (attr & online_bits) != 0);
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    if (is_network_dir(at->path)) return;
    DIR *d = opendir(at->path);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (over_limit(s)) break;
        s->out->entries++;
        char full[INSTALL_DETECT_PATH];
        struct stat st;
        if (!join(full, sizeof full, at->path, de->d_name) ||
            lstat(full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            note_subdir(s, at, de->d_name);
            continue;
        }
        if (S_ISLNK(st.st_mode) && stat(full, &st) != 0) continue;
        if (S_ISREG(st.st_mode))
            note_file(l, de->d_name, (uint64_t)st.st_size, 0);
    }
    closedir(d);
#endif
}

/* ---- candidates -------------------------------------------------------- */

static int count_bits(unsigned v)
{
    int n = 0;
    for (; v; v &= v - 1) n++;
    return n;
}

static void append_files(char *out, size_t outsz, unsigned mask,
                         const Listing *sizes)
{
    int first = 1;
    for (int i = 0; i < INSTALL_DETECT_FILES; i++) {
        if (!(mask & (1u << i))) continue;
        append(out, outsz, "%s%s", first ? "" : ", ", install_detect_files[i]);
        if (sizes)
            append(out, outsz, " (%llu bytes)",
                   (unsigned long long)sizes->size[i]);
        first = 0;
    }
}

/* <0 when a ranks above b. */
static int compare(const InstallCandidate *a, const InstallCandidate *b)
{
    if (a->status != b->status) return (int)a->status - (int)b->status;
    if (a->found != b->found) return b->found - a->found;
    int ta = count_bits(a->truncated_mask), tb = count_bits(b->truncated_mask);
    if (ta != tb) return ta - tb;
    if (a->location != b->location) return a->location - b->location;
    return strcmp(a->path, b->path);
}

static void insert(InstallDetectResult *out, const InstallCandidate *c)
{
    int at = out->count;
    while (at > 0 && compare(c, &out->items[at - 1]) < 0) at--;
    if (at >= INSTALL_DETECT_MAX_CANDIDATES) return;
    int last = out->count < INSTALL_DETECT_MAX_CANDIDATES
                   ? out->count++ : INSTALL_DETECT_MAX_CANDIDATES - 1;
    for (int i = last; i > at; i--) out->items[i] = out->items[i - 1];
    out->items[at] = *c;
}

static void consider(Scan *s, const Node *at, const Listing *l)
{
    /* One lone MAP.OVL belongs to some other game. */
    if (!(l->present & EXE_BIT) && count_bits(l->present) < MIN_MARKERS) return;

    InstallCandidate *c = (InstallCandidate *)calloc(1, sizeof *c);
    if (!c) return;
    unsigned empty = 0;
    for (int i = 0; i < INSTALL_DETECT_FILES; i++) {
        if (!(l->present & (1u << i))) continue;
        if (l->size[i] == 0) empty |= 1u << i;
        if (l->size[i] < k_min_size[i]) c->truncated_mask |= 1u << i;
    }
    unsigned missing = ALL_FILES & ~l->present;
    c->found_mask = l->present & ~empty;
    c->found = count_bits(c->found_mask);
    c->missing = count_bits(missing);
    c->location = at->root;
    snprintf(c->path, sizeof c->path, "%s", at->path);
    snprintf(c->source, sizeof c->source, "%s", s->roots[at->root].label);

    char why[256] = "";
    c->status = INSTALL_READY;
    if (c->found_mask != ALL_FILES) {
        c->status = INSTALL_INCOMPLETE;
    } else if (l->online_only) {
        /* Reading the files would download them. */
        c->status = INSTALL_SUSPECT;
        snprintf(why, sizeof why,
                 "Files are stored online only; make the folder available offline.");
    } else if (s->opt->validate &&
               s->opt->validate(at->path, NULL, why, sizeof why) != 0) {
        c->status = INSTALL_SUSPECT;
    } else {
        why[0] = '\0';
        if (c->truncated_mask) c->status = INSTALL_SUSPECT;
    }

    if (c->found_mask == ALL_FILES)
        append(c->reason, sizeof c->reason, "All %d required files found.",
               INSTALL_DETECT_FILES);
    else
        append(c->reason, sizeof c->reason, "%d of %d required files found.",
               c->found, INSTALL_DETECT_FILES);
    if (missing) {
        append(c->reason, sizeof c->reason, " Missing: ");
        append_files(c->reason, sizeof c->reason, missing, NULL);
        append(c->reason, sizeof c->reason, ".");
    }
    if (c->truncated_mask) {
        append(c->reason, sizeof c->reason, " Looks truncated: ");
        append_files(c->reason, sizeof c->reason, c->truncated_mask, l);
        append(c->reason, sizeof c->reason, ".");
    }
    if (why[0]) append(c->reason, sizeof c->reason, " %s", why);
    insert(s->out, c);
    free(c);
}

static int lower_limit(const char *spec, const char *key, int value)
{
    const char *p = strstr(spec, key);
    if (!p) return value;
    int v = atoi(p + strlen(key));
    return v >= 0 && v < value ? v : value;
}

int install_detect_run(const InstallDetectOptions *opt, InstallDetectResult *out)
{
    memset(out, 0, sizeof *out);
    Scan *s = (Scan *)calloc(1, sizeof *s);
    if (!s) return 0;
    s->opt = opt;
    s->out = out;
    s->start = now_ms();
    const char *spec = getenv("LOVELOCK_DETECT_LIMITS");
    if (!spec) spec = "";
    s->max_ms = lower_limit(spec, "ms=", INSTALL_DETECT_MS);
    s->max_dirs = lower_limit(spec, "folders=", INSTALL_DETECT_DIRS);
    s->max_entries = lower_limit(spec, "entries=", INSTALL_DETECT_ENTRIES);
    s->max_depth = lower_limit(spec, "depth=", INSTALL_DETECT_DEPTH);
    s->visited = (uint64_t *)calloc((size_t)s->max_dirs + 1, sizeof *s->visited);

    if (s->visited) {
        add_locations(s);
        out->locations = s->nroots;
        /* Every location itself is listed before anything below it. */
        for (int i = 0; i < s->nroots; i++)
            enqueue(s, 1, s->roots[i].path, 0, 0, i);
    }
    Node *n;
    while ((n = dequeue(s)) != NULL) {
        if (!over_limit(s) && !already_visited(s, n->path)) {
            Listing l;
            memset(&l, 0, sizeof l);
            out->folders++;
            list_dir(s, n, &l);
            /* A listing cut short would report files as missing. */
            if (out->stop == INSTALL_STOP_NONE || l.present == ALL_FILES)
                consider(s, n, &l);
        }
        free(n->path);
        free(n);
    }
    for (int i = 0; i < out->count; i++)
        if (out->items[i].status == INSTALL_READY) out->ready++;
    for (int i = 0; i < s->nroots; i++) free(s->roots[i].path);
    out->elapsed_ms = (int)(now_ms() - s->start);
    free(s->visited);
    free(s);
    return out->count;
}

const char *install_status_name(InstallStatus st)
{
    return st == INSTALL_READY ? "ready"
           : st == INSTALL_SUSPECT ? "suspect" : "incomplete";
}

const char *install_stop_name(InstallStop st)
{
    switch (st) {
    case INSTALL_STOP_TIME: return "time";
    case INSTALL_STOP_FOLDERS: return "folders";
    case INSTALL_STOP_ENTRIES: return "entries";
    case INSTALL_STOP_CANCELLED: return "cancelled";
    default: return "none";
    }
}
