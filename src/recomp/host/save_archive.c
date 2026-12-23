/* save_archive.c - see save_archive.h. */
#include "save_archive.h"

#include "guest_state.h"
#include "host_path.h"
#include "save_index.h"
#include "save_paths.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Scan {
    SaveArchiveList *list;
    SaveArchiveKind kind;
    const char *dir;
    SaveIndex index;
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
    const SaveIndexEntry *e = save_index_find(&s->index, name);
    const char *from = e ? e->origin : "";
    char *path = (char *)malloc(n + strlen(from) + 1);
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
    it->origin = strcpy(path + n, from);
    memcpy(it->group, name, group);
    it->time_utc = st.mtime;
    it->size = st.size;
    it->online_only = st.online_only;
    it->recorded = save_index_same(e, &st);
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

void save_archive_read(SaveArchiveItem *it)
{
    size_t size = 0;
    if (it->online_only || it->checked) return;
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
        if (!(kinds & (unsigned)s.kind) || !save_dir_path(where[i].dir, dir, sizeof dir))
            continue;
        (void)save_index_read(dir, &s.index);       /* unusable: nothing is recorded */
        (void)host_list_dir(dir, scan_one, &s);
        save_index_free(&s.index);
    }
    if (s.failed) {
        save_archive_free(out);
        return 0;
    }
    if (out->n > 1) qsort(out->items, (size_t)out->n, sizeof *out->items, newest_first);
    for (int i = 0; read_files && i < out->n; i++) save_archive_read(&out->items[i]);
    return 1;
}

void save_archive_free(SaveArchiveList *list)
{
    for (int i = 0; i < list->n; i++) free(list->items[i].path);
    free(list->items);
    list->items = NULL;
    list->n = 0;
}
