/* save_catalog.c - see save_catalog.h. */
#include "save_catalog.h"

#include "guest_state.h"
#include "host_path.h"
#include "host_text.h"
#include "save_paths.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
    SaveEntry **entry;
    int n, cap;
    uint32_t last_id;
    SaveSource source[SAVE_KINDS];      /* list NULL = the built-in one */
    int failed[SAVE_KINDS];
    int full;
    SaveEntry **old;                    /* the list before, during a scan */
    int old_n;
    const char *current;                /* during a scan */
    SaveIndex index;                    /* of the folder being listed */
} g;

static void free_entry(SaveEntry *e)
{
    if (!e) return;
    free(e->path);
    free(e->origin);
    free(e->map);
    free(e);
}

/* ---- listing ------------------------------------------------------------ */

static int is_pla(const char *name)
{
    size_t n = strlen(name);
    if (n < 5) return 0;
    const char *e = name + n - 4;
    return e[0] == '.' && (e[1] | 32) == 'p' && (e[2] | 32) == 'l' && (e[3] | 32) == 'a';
}

static SaveEntry *take_old(SaveKind kind, const char *path, const HostStat *st)
{
    for (int i = 0; i < g.old_n; i++) {
        SaveEntry *e = g.old[i];
        if (!e || e->kind != kind || strcmp(e->path, path)) continue;
        if (e->size != st->size || e->mtime != st->mtime ||
            e->online_only != st->online_only) return NULL;
        g.old[i] = NULL;
        return e;
    }
    return NULL;
}

/* What Lovelock wrote down about a copy, or what its name says. */
static void copy_facts(SaveEntry *e)
{
    char stem[128];
    const char *name = host_path_base(e->path);
    const SaveIndexEntry *x = save_index_find(&g.index, name);
    if (!x) {
        (void)save_backup_parse_name(name, stem, sizeof stem, &e->when);
        return;
    }
    e->when = x->mtime;
    e->why = x->why;
    if (!x->origin[0]) return;
    e->origin = (char *)malloc(strlen(x->origin) + 1);
    if (e->origin) strcpy(e->origin, x->origin);
}

void save_catalog_add(SaveKind kind, const char *path)
{
    HostStat st;
    if ((int)kind < 0 || kind >= SAVE_KINDS || !is_pla(host_path_base(path)) ||
        !host_stat(path, &st) || st.kind != HOST_PATH_FILE) return;
    if (g.n >= SAVE_CATALOG_MAX) {
        g.full = 1;
        return;
    }
    if (g.n == g.cap) {
        int cap = g.cap ? 2 * g.cap : 64;
        SaveEntry **p = (SaveEntry **)realloc(g.entry, (size_t)cap * sizeof *p);
        if (!p) return;
        g.entry = p;
        g.cap = cap;
    }
    SaveEntry *e = take_old(kind, path, &st);
    if (!e) {
        e = (SaveEntry *)calloc(1, sizeof *e);
        if (e) e->path = (char *)malloc(strlen(path) + 1);
        if (!e || !e->path) {
            free(e);
            return;
        }
        strcpy(e->path, path);
        if (!++g.last_id) g.last_id = 1;
        e->id = g.last_id;
        e->kind = kind;
        e->size = st.size;
        e->mtime = e->when = st.mtime;
        if (kind == SAVE_KIND_BACKUP || kind == SAVE_KIND_AUTOSAVE) copy_facts(e);
        e->online_only = st.online_only;
        e->read = st.online_only;
    }
    g.entry[g.n++] = e;
}

typedef struct Folder { SaveKind kind; const char *dir; } Folder;

static int add_name(void *user, const char *name)
{
    const Folder *f = (const Folder *)user;
    char path[HOST_PATH_MAX];
    size_t n = strlen(f->dir);
    if (!is_pla(name)) return 0;
    /* Plain names for the current folder: see save_path_check(). */
    int len = !strcmp(f->dir, ".") ? snprintf(path, sizeof path, "%s", name) :
              snprintf(path, sizeof path, "%s%s%s", f->dir,
                       n && (f->dir[n - 1] == '/' || f->dir[n - 1] == '\\') ? "" : "/",
                       name);
    if (len > 0 && (size_t)len < sizeof path) save_catalog_add(f->kind, path);
    return g.full;
}

int save_catalog_add_folder(SaveKind kind, const char *dir)
{
    Folder f = { kind, dir };
    if (host_list_dir(dir, add_name, &f)) return 0;
    return host_path_kind(dir) == HOST_PATH_ABSENT ? 0 : -1;
}

static int same_folder(const char *a, const char *b)
{
    char x[HOST_PATH_MAX], y[HOST_PATH_MAX];
    return host_path_resolve(a, x, sizeof x) && host_path_resolve(b, y, sizeof y) &&
           !strcmp(x, y);
}

static int list_builtin(SaveKind kind)
{
    static const SaveDirKind dirs[SAVE_KINDS] = {
        SAVE_DIR_PLAYER, SAVE_DIR_QUICK, SAVE_DIR_AUTOSAVES, SAVE_DIR_BACKUPS
    };
    char dir[HOST_PATH_MAX], other[HOST_PATH_MAX];
    if (!save_dir_path(dirs[kind], dir, sizeof dir)) return -1;
    if (kind == SAVE_KIND_BACKUP || kind == SAVE_KIND_AUTOSAVE)
        (void)save_index_read(dir, &g.index);
    int rc = save_catalog_add_folder(kind, dir);
    save_index_free(&g.index);
    /* The Save folder is on a drive that is gone; Lovelock never makes it again. */
    if (kind == SAVE_KIND_PLANET && host_path_kind(dir) == HOST_PATH_ABSENT) rc = -1;
    /* Players may keep planets elsewhere, such as in a synced folder. */
    if (kind == SAVE_KIND_PLANET && g.current && *g.current &&
        host_path_dir(g.current, other, sizeof other) && !same_folder(dir, other))
        (void)save_catalog_add_folder(kind, other);
    return rc;
}

void save_catalog_set_source(const SaveSource *src)
{
    if (src && (int)src->kind >= 0 && src->kind < SAVE_KINDS)
        g.source[src->kind] = *src;
}

void save_catalog_scan(const char *current)
{
    g.old = g.entry;
    g.old_n = g.n;
    g.entry = NULL;
    g.n = g.cap = g.full = 0;
    g.current = current;
    for (int k = 0; k < SAVE_KINDS; k++) {
        const SaveSource *s = &g.source[k];
        g.failed[k] = (s->list ? s->list(s->user) : list_builtin((SaveKind)k)) != 0;
    }
    for (int i = 0; i < g.old_n; i++) free_entry(g.old[i]);
    free(g.old);
    g.old = NULL;
    g.old_n = 0;
    g.current = NULL;
}

/* ---- contents ----------------------------------------------------------- */

/* The terrain classes of map_classes.c, from the file instead of the running
 * game: sea by depth, land in bands of three levels.  Same rules as
 * guest_grid_cell(); save_catalog_test.c compares the two. */
static uint8_t *read_map(const uint8_t *data, const PlaMeta *m)
{
    uint8_t *map = (uint8_t *)malloc(SAVE_MAP_W * SAVE_MAP_H);
    int sea = (int16_t)m->sea_level;
    for (int i = 0; map && i < SAVE_MAP_W * SAVE_MAP_H; i++) {
        const uint8_t *p = data + PLA_TERRAIN_OFFSET + 2 * i;
        int cls, depth = sea - (p[0] & 0x1F);
        if (p[1] & 0x80) cls = depth < 3 ? 2 : depth < 6 ? 1 : 0;
        else cls = depth >= 0 ? 3 : 3 + (-depth / 3 < 4 ? -depth / 3 : 4);
        map[(i % SAVE_MAP_H) * SAVE_MAP_W + i / SAVE_MAP_H] = (uint8_t)cls;
    }
    return map;
}

static void read_entry(SaveEntry *e)
{
    size_t size = 0;
    /* Not host_fopen_wait(): a file in use must not hold up the list. */
    FILE *f = host_fopen(e->path, "rb");
    uint8_t *data = f ? pla_stream_read(f, &size) : NULL;
    e->read = 1;
    e->errors = PLA_ERR_IO;
    if (!data) return;
    /* As in save_service.c: old downloads can be padded. */
    e->errors = pla_load_check(data, size > PLA_FILE_SIZE ? PLA_FILE_SIZE : size,
                               &e->meta);
    if (size >= PLA_FILE_SIZE) {
        guest_cp437_to_utf8(e->meta.name, e->planet, sizeof e->planet);
        if (!e->errors) e->map = read_map(data, &e->meta);
    }
    free(data);
}

int save_catalog_step(int max)
{
    int n = 0;
    for (int i = 0; i < g.n && n < max; i++) {
        if (g.entry[i]->read) continue;
        read_entry(g.entry[i]);
        n++;
    }
    return n;
}

int save_catalog_count(void) { return g.n; }

const SaveEntry *save_catalog_at(int i)
{
    return i >= 0 && i < g.n ? g.entry[i] : NULL;
}

const SaveEntry *save_catalog_find(uint32_t id)
{
    for (int i = 0; id && i < g.n; i++)
        if (g.entry[i]->id == id) return g.entry[i];
    return NULL;
}

int save_catalog_failed(SaveKind kind)
{
    return (int)kind >= 0 && kind < SAVE_KINDS && g.failed[kind];
}

int save_catalog_full(void) { return g.full; }

/* ---- texts -------------------------------------------------------------- */

int save_entry_loadable(const SaveEntry *e)
{
    /* The loader may download an online-only file; the player decides that. */
    return e && e->read && !e->errors;
}

const char *save_entry_problem(const SaveEntry *e)
{
    return e && e->read ? pla_load_error_text(e->errors) : "";
}

/* Is this file in the folder of the quick slots? */
static int in_quick_folder(const char *path)
{
    char abs[HOST_PATH_MAX], dir[HOST_PATH_MAX], quick[HOST_PATH_MAX], full[HOST_PATH_MAX];
    return host_path_abs(path, abs, sizeof abs) && host_path_dir(abs, dir, sizeof dir) &&
           save_dir_path(SAVE_DIR_QUICK, quick, sizeof quick) &&
           host_path_abs(quick, full, sizeof full) && !strcmp(dir, full);
}

void save_file_label(const char *path, char *out, size_t n)
{
    const char *base = host_path_base(path);
    int slot, end = 0;
    if (sscanf(base, "slot_%d.pla%n", &slot, &end) == 1 && end && !base[end] &&
        in_quick_folder(path))
        snprintf(out, n, host_text("save.slot", "Slot %d"), slot);
    else
        snprintf(out, n, "%s", base);
}

void save_entry_label(const SaveEntry *e, char *out, size_t n)
{
    char stem[128];
    int64_t when;
    if ((e->kind == SAVE_KIND_BACKUP || e->kind == SAVE_KIND_AUTOSAVE) && !e->origin &&
        save_backup_parse_name(host_path_base(e->path), stem, sizeof stem, &when))
        snprintf(out, n, "%s%s", stem, e->kind == SAVE_KIND_BACKUP ? ".pla" : "");
    else
        save_file_label(e->origin ? e->origin : e->path, out, n);
}

void save_meta_clock(const PlaMeta *m, char *out, size_t n)
{
    GuestState s;
    memset(&s, 0, sizeof s);
    s.planet_loaded = 1;
    s.timescale = m->scene_selector;
    s.time_age = m->clock_age;
    s.time_fraction = m->clock_fraction;
    s.time_digit = m->clock_digit;
    guest_state_format_clock(&s, out, n);
}

void save_entry_clock(const SaveEntry *e, char *out, size_t n)
{
    if (n) out[0] = '\0';
    if (save_entry_loadable(e) && !e->online_only) save_meta_clock(&e->meta, out, n);
}

const char *save_entry_scenario(const SaveEntry *e)
{
    const char *s = guest_scenario_name(e->meta.scenario_id);
    return s ? s : host_text("saves.other_scenario", "Unknown planet type");
}

void save_catalog_reset(void)
{
    for (int i = 0; i < g.n; i++) free_entry(g.entry[i]);
    free(g.entry);
    memset(&g, 0, sizeof g);
}
