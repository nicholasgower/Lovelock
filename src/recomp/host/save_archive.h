/*
 * save_archive.h - the planet files that Lovelock keeps by itself: autosaves
 * and the backups of replaced saves.  The player's own saves and the quick
 * slots are never listed or removed here.  See docs/AUTOSAVE.md.
 *
 *     SaveArchiveList list;
 *     save_archive_list(SAVE_ARCHIVE_AUTOSAVE | SAVE_ARCHIVE_BACKUP, 1, &list);
 *     for (int i = 0; i < list.n; i++) ... list.items[i].path ...
 *     save_archive_free(&list);
 *
 * To load one for the player, pass its path to save_ui_load().
 */
#ifndef LOVELOCK_SAVE_ARCHIVE_H
#define LOVELOCK_SAVE_ARCHIVE_H

#include "pla_file.h"

#include <stddef.h>
#include <stdint.h>

typedef enum SaveArchiveKind {
    SAVE_ARCHIVE_AUTOSAVE = 1,
    SAVE_ARCHIVE_BACKUP = 2
} SaveArchiveKind;

typedef struct SaveArchiveItem {
    SaveArchiveKind kind;
    char *path;             /* UTF-8, as save_dir_path() gives the folder */
    const char *name;       /* the file name in path */
    char group[80];         /* start of the name: made from the planet's name for
                             * an autosave, from the save's file name for a backup */
    int64_t time_utc;       /* when it was made */
    uint64_t size;
    int online_only;        /* a cloud file; not read, so checked is 0 */
    int checked;            /* the fields below are filled */
    unsigned errors;        /* pla_load_check(); 0 = it can be loaded */
    char planet[68];        /* UTF-8 */
    PlaMeta meta;           /* date, scenario and so on */
} SaveArchiveItem;

typedef struct SaveArchiveList {
    SaveArchiveItem *items;     /* newest first */
    int n;
} SaveArchiveList;

/* List the files of these kinds (SAVE_ARCHIVE_* added together).  Only files
 * with a name that Lovelock gives are included.  With read_files, each is also
 * opened, checked and described; without, only the folder is read.  A folder
 * that does not exist yet is empty.  Returns 0, with an empty list, only if
 * memory runs out. */
int save_archive_list(unsigned kinds, int read_files, SaveArchiveList *out);
void save_archive_free(SaveArchiveList *list);

/* Is this "<group>_<YYYYMMDD-HHMMSS-mmm>-<seq>.pla"?  Gives the length of the
 * group, or 0. */
size_t save_archive_group_len(const char *name);

/* Remove the oldest autosaves of the group that FRESH belongs to, so that keep
 * (at least 1) are left.  FRESH, the autosave just written, always stays, and so
 * does one that was changed since: the player saved over it.
 * Returns how many were removed. */
int save_archive_rotate(const char *fresh, int keep);

#endif /* LOVELOCK_SAVE_ARCHIVE_H */
