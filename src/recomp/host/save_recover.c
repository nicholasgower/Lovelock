/* save_recover.c - see save_recover.h. */
#include "save_recover.h"

#include "host_text.h"
#include "save_catalog.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The last "saved" line of a log, or NULL. */
static const char *last_save(const char *text)
{
    const char *at = NULL;
    for (const char *p = text; (p = strstr(p, "\nsaved ")) != NULL; p++) at = p + 1;
    return at;
}

/* Is there a line "copy NAME" in text? */
static int has_copy(const char *text, const char *name)
{
    size_t n = strlen(name);
    for (const char *p = text; (p = strstr(p, "\ncopy ")) != NULL; p++)
        if (!strncmp(p + 6, name, n) && p[6 + n] == '\n') return 1;
    return 0;
}

static int save_is_bad(const char *path)
{
    HostStat st;
    size_t size = 0;
    if (!path[0] || host_path_kind(path) == HOST_PATH_ERROR) return 0;
    if (!host_stat(path, &st) || st.kind != HOST_PATH_FILE) return 1;
    if (st.online_only) return 0;               /* reading would download it */
    uint8_t *data = pla_file_read(path, &size);
    if (!data) return 0;                        /* in use, for example */
    int bad = pla_load_check(data, size > PLA_FILE_SIZE ? PLA_FILE_SIZE : size,
                             NULL) != 0;
    free(data);
    return bad;
}

/* Where the copies that count begin in each log. */
static void look_at_saves(SaveRecover *r, const char *from[SAVE_RECOVER_LOGS])
{
    const char *newest = "";
    for (int i = 0; i < r->logs; i++) {
        char path[HOST_PATH_MAX];
        const char *at = last_save(r->log[i].text);
        from[i] = r->log[i].text;
        if (!at) continue;
        snprintf(path, sizeof path, "%.*s", (int)strcspn(at + 6, "\n"), at + 6);
        int bad = save_is_bad(path);
        if (bad)
            fprintf(stderr, "[RECOVER] the last save '%s' is gone or damaged\n", path);
        else from[i] = at;
        if (strcmp(r->log[i].path, newest) < 0) continue;   /* named after the time */
        newest = r->log[i].path;
        memcpy(r->saved, path, sizeof path);
        r->saved_bad = bad;
    }
}

/* Say which copies are gone.  They only leave the list. */
static void report_gone(const char *from, const SaveArchiveList *all)
{
    for (const char *p = from; (p = strstr(p, "\ncopy ")) != NULL; p++) {
        int n = (int)strcspn(p + 6, "\n"), there = 0;
        for (int i = 0; i < all->n && !there; i++)
            there = strlen(all->items[i].name) == (size_t)n &&
                    !strncmp(all->items[i].name, p + 6, (size_t)n);
        if (!there) fprintf(stderr, "[RECOVER] not offered '%.*s': it is gone\n", n, p + 6);
    }
}

static int usable(SaveArchiveItem *it)
{
    save_archive_read(it);
    if (it->checked && !it->errors) return 1;
    fprintf(stderr, "[RECOVER] not offered '%s': %s\n", it->path,
            it->checked ? pla_load_error_text(it->errors) : "it is only online");
    return 0;
}

int save_recover_find(SaveRecover *r, int here)
{
    const char *from[SAVE_RECOVER_LOGS];
    int n = 0;
    memset(r, 0, sizeof *r);
    r->here = here;
    r->logs = here ? save_session_take(&r->log[0])
                   : save_session_find(r->log, SAVE_RECOVER_LOGS);
    if (!r->logs) return 0;
    look_at_saves(r, from);
    if (!save_archive_list(SAVE_ARCHIVE_AUTOSAVE | SAVE_ARCHIVE_BACKUP, 0, &r->list))
        return 0;
    for (int k = 0; k < r->logs; k++) report_gone(from[k], &r->list);
    for (int i = 0; i < r->list.n; i++) {
        SaveArchiveItem it = r->list.items[i];
        int wanted = 0;
        for (int k = 0; k < r->logs && !wanted; k++) wanted = has_copy(from[k], it.name);
        if (wanted && usable(&it)) r->list.items[n++] = it;
        else free(it.path);
    }
    r->list.n = n;
    fprintf(stderr, "[RECOVER] %s did not end normally; copies to offer: %d\n",
            here ? "this run" : "an earlier run", n);
    return n;
}

void save_recover_free(SaveRecover *r, int forget)
{
    for (int i = 0; i < r->logs; i++) save_session_release(&r->log[i], forget);
    r->logs = 0;
    save_archive_free(&r->list);
}

static const char *kind_word(SaveArchiveKind kind)
{
    return kind == SAVE_ARCHIVE_AUTOSAVE ? "autosave" : "backup";
}

int save_recover_name(const SaveArchiveItem *it, char *out, size_t n)
{
    return snprintf(out, n, "%s/%s", kind_word(it->kind), it->name) < (int)n;
}

void save_recover_label(const SaveArchiveItem *it, char *out, size_t n)
{
    if (it->kind == SAVE_ARCHIVE_AUTOSAVE)
        snprintf(out, n, host_text("recover.autosave_of", "%s (autosave)"),
                 it->planet[0] ? it->planet : it->group);
    else if (it->origin[0]) {
        char file[200];
        save_file_label(it->origin, file, sizeof file);
        snprintf(out, n, host_text("recover.backup_of", "%s (backup)"), file);
    }
    else
        snprintf(out, n, host_text("recover.backup_of_pla", "%s.pla (backup)"), it->group);
}

int save_recover_path(const char *name, char *path, size_t n, char *label, size_t label_n)
{
    char own[300];
    SaveArchiveList l;
    int ok = 0;
    if (!save_archive_list(SAVE_ARCHIVE_AUTOSAVE | SAVE_ARCHIVE_BACKUP, 0, &l)) return 0;
    for (int i = 0; i < l.n && !ok; i++) {
        if (!save_recover_name(&l.items[i], own, sizeof own) || strcmp(own, name)) continue;
        if (!usable(&l.items[i])) break;
        ok = snprintf(path, n, "%s", l.items[i].path) < (int)n;
        save_recover_label(&l.items[i], label, label_n);
    }
    save_archive_free(&l);
    if (!ok) fprintf(stderr, "[RECOVER] cannot load '%s'\n", name);
    return ok;
}
