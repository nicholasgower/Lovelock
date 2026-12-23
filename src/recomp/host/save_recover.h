/*
 * save_recover.h - what a run that ended in a crash left behind: the autosaves and
 * backups newer than the player's last save (issue #33).  See docs/RECOVERY.md.
 *
 *     SaveRecover r;
 *     if (save_recover_find(&r, 0)) ... r.list.items[i] ...
 *     save_recover_free(&r, 1);
 *
 * Reads planets and never writes one.  To load a copy, pass its path to
 * save_ui_load().
 */
#ifndef LOVELOCK_SAVE_RECOVER_H
#define LOVELOCK_SAVE_RECOVER_H

#include "save_archive.h"
#include "save_session.h"

#define SAVE_RECOVER_LOGS 8

typedef struct SaveRecover {
    SaveArchiveList list;           /* newest first; all can be loaded */
    int here;                       /* this run crashed, not an earlier one */
    char saved[HOST_PATH_MAX];      /* the player's last save, or "" */
    int saved_bad;                  /* it is gone or cannot be loaded */
    SaveSessionLog log[SAVE_RECOVER_LOGS];
    int logs;
} SaveRecover;

/* A copy counts if it was made after the last save of its run, or at any time in
 * that run if the saved file is gone or damaged.  Copies that are gone or cannot
 * be loaded are left out, with the reason in the console.
 *
 * With here, looks at this run after a crash, else at earlier ones.  Returns the
 * number of copies.  Call save_recover_free() in any case. */
int save_recover_find(SaveRecover *r, int here);

/* With forget they are not offered again.  The copies stay. */
void save_recover_free(SaveRecover *r, int forget);

/* A copy by name, for a new process: "autosave/<file name>" or "backup/<file
 * name>".  save_recover_path() gives its path, or 0 if it is no longer there or
 * cannot be loaded. */
int save_recover_name(const SaveArchiveItem *it, char *out, size_t n);
int save_recover_path(const char *name, char *path, size_t n, char *label, size_t label_n);

/* "Mars (autosave)" or "mars.pla (backup)". */
void save_recover_label(const SaveArchiveItem *it, char *out, size_t n);

#endif /* LOVELOCK_SAVE_RECOVER_H */
