/* save_retention.c - see save_retention.h. */
#include "save_retention.h"

#include "host_osd.h"
#include "host_path.h"
#include "host_text.h"
#include "save_backup.h"
#include "save_index.h"
#include "save_paths.h"
#include "save_service.h"
#include "../runtime16.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MESSAGE_MS 3000ul

static struct {
    int autosaves, backups, max_mb, days;   /* settings; 0 = no limit */
    unsigned seen;                          /* save_backup_count() */
    int asked;
} g = { 5, 0, 0, 0, 0, 0 };

/* ---- the plan ----------------------------------------------------------- */

static int same_group(const SaveArchiveItem *a, const SaveArchiveItem *b)
{
    return a->kind == b->kind &&
           !strcmp(a->kind == SAVE_ARCHIVE_BACKUP ? a->origin : a->group,
                   b->kind == SAVE_ARCHIVE_BACKUP ? b->origin : b->group);
}

/* The save is there but the game could not load it, or that is not known: its
 * backups may be needed.  A save that is gone says nothing; its newest backup
 * stays in any case. */
static int origin_in_doubt(const char *origin)
{
    HostStat st;
    if (!host_stat(origin, &st)) return host_path_kind(origin) != HOST_PATH_ABSENT;
    if (st.kind != HOST_PATH_FILE || st.online_only) return 1;
    size_t size = 0;
    uint8_t *data = pla_file_read(origin, &size);
    int bad = !data || pla_load_check(data, size, NULL) != 0;
    free(data);
    return bad;
}

static int same_path(const char *a, const char *b)
{
    static char x[HOST_PATH_MAX], y[HOST_PATH_MAX];
    return a[0] && b[0] && host_path_abs(a, x, sizeof x) &&
           host_path_abs(b, y, sizeof y) && !strcmp(x, y);
}

/* One group, from its newest item on.  With count_only, only find out whether
 * the limit for the group is exceeded. */
static int plan_group(SaveArchiveList *l, int first, const char *fresh, int count_only)
{
    SaveArchiveItem *head = &l->items[first];
    int backup = head->kind == SAVE_ARCHIVE_BACKUP;
    int keep = backup ? g.backups : g.autosaves, n = 0, latest = 0;
    int64_t now = (int64_t)time(NULL);
    int doubt = !count_only && backup && origin_in_doubt(head->origin);
    for (int i = first; i < l->n; i++) {
        SaveArchiveItem *it = &l->items[i];
        if (!it->recorded || !same_group(it, head)) continue;
        n++;
        if (count_only) continue;
        it->fate = keep && n > keep ? SAVE_FATE_REMOVE : SAVE_FATE_KEEP;
        if (backup && g.days && now - it->time_utc < (int64_t)g.days * 86400)
            it->fate = SAVE_FATE_RECENT;
        if (doubt) it->fate = SAVE_FATE_NEEDED;
        if (same_path(it->path, fresh) ||
            same_path(it->path, save_service_current_file())) it->fate = SAVE_FATE_IN_USE;
        if (!latest) {
            save_archive_read(it);
            if (it->checked && !it->errors) {
                latest = 1;
                it->fate = SAVE_FATE_LATEST;
            }
        }
    }
    return keep && n > keep;
}

static void plan(SaveArchiveList *l, const char *fresh, SaveRetentionReport *r)
{
    uint64_t total = 0, limit = (uint64_t)g.max_mb << 20;
    char *done = (char *)calloc((size_t)l->n + 1, 1);
    memset(r, 0, sizeof *r);
    for (int i = 0; i < l->n; i++) {
        total += l->items[i].size;
        l->items[i].fate = l->items[i].recorded ? SAVE_FATE_KEEP : SAVE_FATE_FOREIGN;
    }
    /* Files are only read if something may have to go.  Without memory for the
     * marks nothing goes. */
    int over = limit && total > limit;
    for (int pass = over; done && pass < 2; pass++) {
        memset(done, 0, (size_t)l->n);
        for (int i = 0; i < l->n; i++) {
            if (done[i] || !l->items[i].recorded) continue;
            for (int k = i; k < l->n; k++)
                if (l->items[k].recorded && same_group(&l->items[i], &l->items[k]))
                    done[k] = 1;
            over |= plan_group(l, i, fresh, pass == 0);
        }
        if (!over) break;
    }
    for (int i = 0; i < l->n; i++)
        if (l->items[i].fate == SAVE_FATE_REMOVE) {
            r->files++;
            r->bytes += l->items[i].size;
        }
    /* Then the oldest of all, until the rest fits. */
    for (int i = l->n; done && limit && i-- > 0 && total - r->bytes > limit; )
        if (l->items[i].fate == SAVE_FATE_KEEP) {
            l->items[i].fate = SAVE_FATE_REMOVE;
            r->files++;
            r->bytes += l->items[i].size;
        }
    r->left = l->n - r->files;
    r->left_bytes = total - r->bytes;
    r->over = limit && r->left_bytes > limit;
    free(done);
}

/* ---- carrying it out ---------------------------------------------------- */

/* The item that a preview marked, if this is still the same file. */
static int was_shown(const SaveArchiveList *shown, const SaveArchiveItem *it)
{
    for (int i = 0; i < shown->n; i++) {
        const SaveArchiveItem *s = &shown->items[i];
        if (s->fate == SAVE_FATE_REMOVE && !strcmp(s->path, it->path))
            return s->size == it->size && s->time_utc == it->time_utc;
    }
    return 0;
}

/* With shown, only what is marked there. */
static int clean(const char *fresh, const SaveArchiveList *shown, SaveRetentionReport *r)
{
    SaveArchiveList l;
    char dir[HOST_PATH_MAX];
    int touched = 0;
    memset(r, 0, sizeof *r);
    if (!save_archive_list(SAVE_ARCHIVE_AUTOSAVE | SAVE_ARCHIVE_BACKUP, 0, &l)) return 0;
    plan(&l, fresh, r);
    for (int i = l.n; i-- > 0; ) {
        const SaveArchiveItem *it = &l.items[i];
        HostStat st;
        if (it->fate != SAVE_FATE_REMOVE) continue;
        if (shown && !was_shown(shown, it)) {
            r->files--;
            r->bytes -= it->size;
            r->left++;
            r->left_bytes += it->size;
            continue;
        }
        /* Look again: only the file that was planned. */
        if (host_stat(it->path, &st) && st.kind == HOST_PATH_FILE && !st.is_link &&
            st.size == it->size && st.mtime == it->time_utc && host_remove(it->path)) {
            touched |= it->kind;
            continue;
        }
        fprintf(stderr, "[SAVE] cannot remove old '%s'\n", it->path);
        r->files--;
        r->bytes -= it->size;
        r->failed++;
        r->left++;
        r->left_bytes += it->size;
    }
    save_archive_free(&l);
    for (int i = 0; shown && i < shown->n; i++)
        r->spared += shown->items[i].fate == SAVE_FATE_REMOVE &&
                     host_path_kind(shown->items[i].path) != HOST_PATH_ABSENT;
    r->spared -= r->spared < r->failed ? r->spared : r->failed;
    if (g.max_mb) r->over = r->left_bytes > (uint64_t)g.max_mb << 20;
    if ((touched & SAVE_ARCHIVE_AUTOSAVE) &&
        save_dir_path(SAVE_DIR_AUTOSAVES, dir, sizeof dir)) (void)save_index_tidy(dir);
    if ((touched & SAVE_ARCHIVE_BACKUP) &&
        save_dir_path(SAVE_DIR_BACKUPS, dir, sizeof dir)) (void)save_index_tidy(dir);
    return 1;
}

int save_retention_preview(SaveArchiveList *list, SaveRetentionReport *r)
{
    SaveArchiveList l;
    memset(r, 0, sizeof *r);
    if (!save_archive_list(SAVE_ARCHIVE_AUTOSAVE | SAVE_ARCHIVE_BACKUP, 0, &l)) {
        if (list) memset(list, 0, sizeof *list);
        return 0;
    }
    plan(&l, "", r);
    if (list) *list = l;
    else save_archive_free(&l);
    return 1;
}

int save_retention_clean(SaveRetentionReport *r) { return clean("", NULL, r); }

static void log_report(const SaveRetentionReport *r)
{
    fprintf(stderr, "[SAVE] cleaned up: %d old removed, %llu bytes freed, %d left "
            "with %llu bytes%s\n", r->files, (unsigned long long)r->bytes, r->left,
            (unsigned long long)r->left_bytes, r->over ? ", over the limit" : "");
}

int save_retention_clean_shown(const SaveArchiveList *shown, SaveRetentionReport *r)
{
    if (!clean("", shown, r)) return 0;
    log_report(r);
    return 1;
}

int save_retention_backups_limited(void) { return g.backups || g.max_mb; }
int save_retention_max_mb(void) { return g.max_mb; }

void save_retention_after(const char *path)
{
    SaveRetentionReport r;
    if (clean(path, NULL, &r) && (r.files || r.failed)) log_report(&r);
}

void save_retention_text(const SaveRetentionReport *r, char *out, size_t n)
{
    /* Tenths of a megabyte, rounded up so that something freed is never 0. */
    unsigned long long t = (r->bytes * 10 + (1u << 20) - 1) >> 20;
    if (r->failed)
        snprintf(out, n, host_text("clean.failed",
                 "Old saves removed: %d.  %d could not be removed"), r->files, r->failed);
    else if (r->spared)
        snprintf(out, n, host_text("clean.spared",
                 "Old saves removed: %d.  %d stayed: something changed"), r->files, r->spared);
    else if (r->files)
        snprintf(out, n, host_text("clean.done",
                 "Old saves removed: %d (%llu.%llu MB)"), r->files, t / 10, t % 10);
    else
        snprintf(out, n, "%s", host_text("clean.nothing", "No old saves to remove"));
}

/* ---- driven from outside ------------------------------------------------ */

void save_retention_ask(void) { g.asked = 1; }

void save_retention_poll(unsigned long now)
{
    SaveRetentionReport r;
    char s[160];
    if (g.seen != save_backup_count()) {
        g.seen = save_backup_count();
        save_retention_after(save_backup_last());
    }
    if (!g.asked) return;
    g.asked = 0;
    if (!save_retention_clean(&r)) return;
    log_report(&r);
    save_retention_text(&r, s, sizeof s);
    host_osd_show(s, MESSAGE_MS, now);
    if (trace_enabled()) trace_log("[HOST] osd \"%s\"\n", s);
}

/* ---- settings ----------------------------------------------------------- */

void save_retention_keep_autosaves(int n) { g.autosaves = n < 1 ? 1 : n; }

void save_retention_start(const HostSettingValue *values)
{
    g.backups = values[HOST_UI_SET_BACKUP_KEEP].i;
    g.max_mb = values[HOST_UI_SET_BACKUP_MAX_MB].i;
    g.days = values[HOST_UI_SET_BACKUP_DAYS].i;
    g.seen = save_backup_count();
}

#define APPLY(name, field) \
    int host_apply_##name(const HostSettingValue *v, char *err, size_t errsz) \
    { \
        (void)err; \
        (void)errsz; \
        g.field = v->i; \
        return 0; \
    }
APPLY(backup_keep, backups)
APPLY(backup_max_mb, max_mb)
APPLY(backup_days, days)
