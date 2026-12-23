/*
 * save_archive.h - the planet files that Lovelock keeps by itself: autosaves
 * and the backups of replaced saves.  The player's own saves and the quick
 * slots are never listed here.  To remove old ones, see save_retention.h.  See docs/AUTOSAVE.md.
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
#include "save_index.h"

#include <stddef.h>
#include <stdint.h>

typedef enum SaveArchiveKind {
    SAVE_ARCHIVE_AUTOSAVE = 1,
    SAVE_ARCHIVE_BACKUP = 2
} SaveArchiveKind;

/* What cleaning up does with a file; only from save_retention_preview(). */
typedef enum SaveFate {
    SAVE_FATE_KEEP = 0,     /* within the limits */
    SAVE_FATE_REMOVE,
    SAVE_FATE_FOREIGN,      /* not made by Lovelock, or changed since, or older
                             * than the index: never removed */
    SAVE_FATE_LATEST,       /* the newest that can be loaded */
    SAVE_FATE_NEEDED,       /* the save it was copied from cannot be loaded */
    SAVE_FATE_IN_USE,       /* the planet being played, or just written */
    SAVE_FATE_RECENT        /* younger than the days to keep all */
} SaveFate;

typedef struct SaveArchiveItem {
    SaveArchiveKind kind;
    char *path;             /* UTF-8, as save_dir_path() gives the folder */
    const char *name;       /* the file name in path */
    char group[80];         /* start of the name: made from the planet's name for
                             * an autosave, from the save's file name for a backup */
    const char *origin;     /* a backup: absolute path of the save it was copied
                             * from, "" if not known */
    int recorded;           /* in the index and unchanged since */
    SaveFate fate;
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

/* Fill the fields that need the file, if that has not been done. */
void save_archive_read(SaveArchiveItem *it);

#endif /* LOVELOCK_SAVE_ARCHIVE_H */
