/*
 * save_retention.h - remove old autosaves and backups (issue #38).  See
 * docs/AUTOSAVE.md, "Cleaning up".
 *
 * Runs by itself after a new autosave or backup, and on demand:
 *
 *     SaveArchiveList list;
 *     SaveRetentionReport r;
 *     if (save_retention_preview(&list, &r)) {
 *         ... list.items[i].fate says what would happen to each file ...
 *         save_archive_free(&list);
 *     }
 *     save_retention_clean(&r);        or save_retention_clean_shown(&list, &r)
 *     save_retention_text(&r, text, sizeof text);
 *
 * Main thread only.
 */
#ifndef LOVELOCK_SAVE_RETENTION_H
#define LOVELOCK_SAVE_RETENTION_H

#include "host_settings.h"
#include "save_archive.h"

#include <stddef.h>
#include <stdint.h>

typedef struct SaveRetentionReport {
    int files;              /* removed, or in a preview: would be */
    uint64_t bytes;         /* freed by that */
    int failed;             /* could not be removed */
    int spared;             /* save_retention_clean_shown(): were to go, but
                             * something changed */
    int left;               /* files that stay */
    uint64_t left_bytes;
    int over;               /* they still need more than the limit, because the
                             * rest is protected */
} SaveRetentionReport;

/* Take the settings at startup: values has HOST_UI_SET_COUNT entries.  Later
 * changes come through the host_apply_backup_*() callbacks. */
void save_retention_start(const HostSettingValue *values);
/* Autosaves to keep for each planet name, at least 1. */
void save_retention_keep_autosaves(int n);

/* What save_retention_clean() would do now, with the fate of every autosave and
 * backup in list, newest first.  Nothing is changed.  list may be NULL.  Returns
 * 0, with an empty list, if memory runs out. */
int save_retention_preview(SaveArchiveList *list, SaveRetentionReport *r);

/* Remove what the settings say.  Returns 0 if memory runs out. */
int save_retention_clean(SaveRetentionReport *r);

/* The same after the player agreed to a preview: removes only files that it marked,
 * that are unchanged since, and that may still go.  Writes a line to the log. */
int save_retention_clean_shown(const SaveArchiveList *shown, SaveRetentionReport *r);

/* Whether a setting limits the backups. */
int save_retention_backups_limited(void);
/* The limit for the space of backups and autosaves together, 0 = none. */
int save_retention_max_mb(void);

/* The same after PATH was written, which stays whatever its date is.  Writes a
 * line to the log if something was removed. */
void save_retention_after(const char *path);

/* One sentence for the player about a finished clean-up. */
void save_retention_text(const SaveRetentionReport *r, char *out, size_t n);

/* Clean up at the next poll and tell the player: for a shortcut. */
void save_retention_ask(void);

/* Every UI poll: clean up after new backups. */
void save_retention_poll(unsigned long now_ms);

#endif /* LOVELOCK_SAVE_RETENTION_H */
