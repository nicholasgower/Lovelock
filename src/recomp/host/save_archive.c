/* save_archive.c - see save_archive.h. */
#include "save_archive.h"

#include "guest_state.h"
#include "host_path.h"
#include "save_paths.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

size_t save_archive_group_len(const char *name)
{
    static const char tail[] = "_dddddddd-dddddd-ddd-ddd";
    size_t len = strlen(name), n = sizeof tail - 1;
    if (len < 5 || strcmp(name + len - 4, ".pla")) return 0;
    len -= 4;
    /* The sequence number has a fourth digit from 1000 on. */
    for (int extra = 0; extra < 2; extra++) {
        if (len <= n + (size_t)extra) return 0;
        const char *s = name + len - n - extra;
        size_t i = 0;
        while (i < n && (tail[i] == 'd' ? isdigit((unsigned char)s[i]) != 0
                                        : s[i] == tail[i])) i++;
        if (i == n && (!extra || isdigit((unsigned char)s[n])))
            return (size_t)(s - name);
    }
    return 0;
}

typedef struct Scan {
    SaveArchiveList *list;
    SaveArchiveKind kind;
    const char *dir;
    int room, failed;
} Scan;

static int scan_one(void *user, const char *name)
{
    Scan *s = (Scan *)user;
    SaveArchiveList *l = s->list;
    size_t group = save_archive_group_len(name);
    HostStat st;
    if (!group || group >= sizeof l->items->group) return 0;
    if (l->n == s->room) {
        int room = s->room ? 2 * s->room : 32;
        void *p = realloc(l->items, (size_t)room * sizeof *l->items);
        if (!p) return s->failed = 1;
        l->items = (SaveArchiveItem *)p;
        s->room = room;
    }
    size_t dir = strlen(s->dir), n = dir + strlen(name) + 2;
    char *path = (char *)malloc(n);
    if (!path) return s->failed = 1;
    snprintf(path, n, "%s/%s", s->dir, name);
    if (!host_stat(path, &st) || st.kind != HOST_PATH_FILE || st.is_link) {
        free(path);
        return 0;
    }
    SaveArchiveItem *it = &l->items[l->n++];
    memset(it, 0, sizeof *it);
    it->kind = s->kind;
    it->path = path;
    it->name = path + dir + 1;
    memcpy(it->group, name, group);
    it->time_utc = st.mtime;
    it->size = st.size;
    it->online_only = st.online_only;
    return 0;
}

static int newest_first(const void *a, const void *b)
{
    const SaveArchiveItem *x = (const SaveArchiveItem *)a;
    const SaveArchiveItem *y = (const SaveArchiveItem *)b;
    if (x->time_utc != y->time_utc) return x->time_utc < y->time_utc ? 1 : -1;
    /* Within a second the names decide; they end in the milliseconds. */
    int c = strcmp(y->name + strlen(y->group), x->name + strlen(x->group));
    return c ? c : strcmp(x->path, y->path);
}

static void describe(SaveArchiveItem *it)
{
    size_t size = 0;
    if (it->online_only) return;
    uint8_t *data = pla_file_read(it->path, &size);
    it->checked = 1;
    if (!data) {
        it->errors = PLA_ERR_IO;
        return;
    }
    it->errors = pla_load_check(data, size, &it->meta);
    guest_cp437_to_utf8(it->meta.name, it->planet, sizeof it->planet);
    free(data);
}

int save_archive_list(unsigned kinds, int read_files, SaveArchiveList *out)
{
    static const struct { SaveArchiveKind kind; SaveDirKind dir; } where[] = {
        { SAVE_ARCHIVE_AUTOSAVE, SAVE_DIR_AUTOSAVES },
        { SAVE_ARCHIVE_BACKUP, SAVE_DIR_BACKUPS }
    };
    char dir[HOST_PATH_MAX];
    Scan s;
    memset(&s, 0, sizeof s);
    memset(out, 0, sizeof *out);
    s.list = out;
    s.dir = dir;
    for (int i = 0; i < 2 && !s.failed; i++) {
        s.kind = where[i].kind;
        if ((kinds & (unsigned)s.kind) && save_dir_path(where[i].dir, dir, sizeof dir))
            (void)host_list_dir(dir, scan_one, &s);
    }
    if (s.failed) {
        save_archive_free(out);
        return 0;
    }
    if (out->n > 1) qsort(out->items, (size_t)out->n, sizeof *out->items, newest_first);
    for (int i = 0; read_files && i < out->n; i++) describe(&out->items[i]);
    return 1;
}

void save_archive_free(SaveArchiveList *list)
{
    for (int i = 0; i < list->n; i++) free(list->items[i].path);
    free(list->items);
    list->items = NULL;
    list->n = 0;
}

/* Is the file as old as its name says?  If not, the player has loaded it and
 * saved over it, and it is theirs now. */
static int as_written(const SaveArchiveItem *it)
{
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    if (sscanf(it->name + strlen(it->group), "_%4d%2d%2d-%2d%2d%2d", &tm.tm_year,
               &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min, &tm.tm_sec) != 6)
        return 0;
    tm.tm_year -= 1900;
    tm.tm_mon -= 1;
    tm.tm_isdst = -1;
    time_t t = mktime(&tm);
    return t != (time_t)-1 && it->time_utc >= (int64_t)t - 120 &&
           it->time_utc <= (int64_t)t + 120;
}

int save_archive_rotate(const char *fresh, int keep)
{
    SaveArchiveList l;
    const char *name = host_path_base(fresh);
    size_t group = save_archive_group_len(name);
    int left = 1, removed = 0;
    if (!group || !save_archive_list(SAVE_ARCHIVE_AUTOSAVE, 0, &l)) return 0;
    for (int i = 0; i < l.n; i++) {
        const SaveArchiveItem *it = &l.items[i];
        if (strlen(it->group) != group || memcmp(it->group, name, group) ||
            !strcmp(it->name, name) || !as_written(it) || ++left <= keep) continue;
        if (host_remove(it->path)) removed++;
        else fprintf(stderr, "[SAVE] cannot remove old autosave '%s'\n", it->path);
    }
    save_archive_free(&l);
    return removed;
}
