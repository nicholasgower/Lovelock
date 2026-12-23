/*
 * save_index.h - which files in a folder of autosaves or backups Lovelock made
 * (issue #38).  See docs/AUTOSAVE.md, "The index".
 *
 * "saves.index" in each folder is a text file, replaced atomically.  Only files
 * recorded in it, and not changed since, may ever be removed automatically.  So
 * losing an entry, or the whole index, only means that files stay.
 */
#ifndef LOVELOCK_SAVE_INDEX_H
#define LOVELOCK_SAVE_INDEX_H

#include "host_path.h"

#include <stddef.h>
#include <stdint.h>

#define SAVE_INDEX_NAME "saves.index"

/* Why a backup was made. */
typedef enum SaveBackupWhy {
    SAVE_BACKUP_UNKNOWN = 0,    /* also for autosaves */
    SAVE_BACKUP_SAVED,          /* a save replaced the file */
    SAVE_BACKUP_RESTORED        /* restoring an older backup replaced it */
} SaveBackupWhy;

typedef struct SaveIndexEntry {
    char *name;             /* in the folder */
    char *origin;           /* absolute path of the save that a backup is a copy
                             * of; "" for an autosave */
    SaveBackupWhy why;
    int64_t mtime;          /* as the file system gave it after writing */
    uint64_t size;
} SaveIndexEntry;

typedef struct SaveIndex {
    SaveIndexEntry *items;
    int n;
} SaveIndex;

/* Read the index of a folder.  Invalid lines are left out.  Returns 1, also if
 * there is none, or 0 if it cannot be read or a newer Lovelock wrote it: then
 * out is empty and the index must not be replaced. */
int save_index_read(const char *dir, SaveIndex *out);
void save_index_free(SaveIndex *x);
const SaveIndexEntry *save_index_find(const SaveIndex *x, const char *name);

/* Is the file still the one that was recorded?  e may be NULL. */
int save_index_same(const SaveIndexEntry *e, const HostStat *st);

/* Record the file PATH, just written, in the index of its folder.  Returns 0
 * after a line in the log if that fails; the file itself is not touched. */
int save_index_add(const char *path, const char *origin, SaveBackupWhy why);

/* fn is called by save_index_add() for every copy, recorded or not.  NULL
 * removes it. */
void save_index_on_add(void (*fn)(const char *path, SaveBackupWhy why));

/* Drop the entries of files that are gone. */
int save_index_tidy(const char *dir);

/* Is this "<group>_<YYYYMMDD-HHMMSS-mmm>-<seq>.pla", as Lovelock names autosaves
 * and backups?  Gives the length of the group, or 0. */
size_t save_archive_group_len(const char *name);

#endif /* LOVELOCK_SAVE_INDEX_H */
