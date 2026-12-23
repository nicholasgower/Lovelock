/*
 * save_backup.h - copies of a planet save made before it is replaced.
 *
 * A backup is "<stem>_<YYYYMMDD-HHMMSS-mmm>-<seq>.pla" in local time.  It is
 * written under a temporary name and renamed when it is safely on disk, so a
 * file with a backup's name is always complete.  On the Wii U it is renamed too,
 * but nothing there guarantees that the bytes have reached the disk by then, and
 * leftover temporary files are not removed.
 *
 * SAVE_BACKUP_INDEX in the same folder gets a line for each backup, with what its
 * name cannot tell.  Backups work without it: those of older versions have none,
 * and a line that cannot be written is no reason to fail a save.
 */
#ifndef LOVELOCK_SAVE_BACKUP_H
#define LOVELOCK_SAVE_BACKUP_H

#include "host_path.h"

#include <stdint.h>

/* Where a backup came from.  The file name cannot tell: it is shortened, and
 * two folders can hold the same name. */
typedef struct SaveBackupRecord {
    char     origin[HOST_PATH_MAX];     /* absolute path of the copied save */
    char     path[HOST_PATH_MAX];       /* the backup, as opened */
    int64_t  time_utc;                  /* seconds since 1970 */
    uint64_t size;
} SaveBackupRecord;

/* Why a backup was made. */
typedef enum SaveBackupWhy {
    SAVE_BACKUP_UNKNOWN = 0,
    SAVE_BACKUP_SAVED,          /* a save replaced the file */
    SAVE_BACKUP_RESTORED        /* restoring an older backup replaced it */
} SaveBackupWhy;

/* SIMEARTH_SAVE_BACKUPS; on unless it says 0, off, no or false. */
int save_backup_enabled(void);

/* Copy SRC into the backup folder, which must not be in GAME_DIR.  Returns 1
 * and fills REC (may be NULL), or 0 with a message.  SRC is only read, and a
 * failure leaves no file behind. */
int save_backup_make(const char *src, const char *game_dir,
                     SaveBackupRecord *rec, char *err, size_t err_n);

/* The same for another reason than SAVE_BACKUP_SAVED. */
int save_backup_make_for(SaveBackupWhy why, const char *src, const char *game_dir,
                         SaveBackupRecord *rec, char *err, size_t err_n);

/* ---- what is known about the backups in a folder ------------------------- */

/* UTF-8, one line for each backup: name, seconds since 1970, reason and the full
 * path it came from, separated by tabs.  Lines are only added. */
#define SAVE_BACKUP_INDEX "backups.txt"

typedef struct SaveBackupInfo {
    const char   *name;         /* the backup's file name */
    const char   *origin;       /* full path of the file it is a copy of */
    int64_t       time_utc;
    SaveBackupWhy why;
} SaveBackupInfo;

typedef struct SaveBackupIndex SaveBackupIndex;

/* NULL if there is none.  Lines that make no sense are skipped. */
SaveBackupIndex *save_backup_index_read(const char *dir);
/* The latest line for a file name, or NULL.  Valid until the index is freed. */
const SaveBackupInfo *save_backup_index_find(const SaveBackupIndex *ix,
                                             const char *name);
void save_backup_index_free(SaveBackupIndex *ix);

/* Take a backup's name apart.  Returns 0 if it is not one.  stem gets the part
 * from save_backup_stem(). */
int save_backup_parse_name(const char *name, char *stem, size_t n, int64_t *utc);

#endif /* LOVELOCK_SAVE_BACKUP_H */
