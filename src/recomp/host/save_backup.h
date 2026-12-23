/*
 * save_backup.h - copies of a planet save made before it is replaced.
 *
 * A backup is "<stem>_<YYYYMMDD-HHMMSS-mmm>-<seq>.pla" in local time.  It is
 * written under a temporary name and renamed when it is safely on disk, so a
 * file with a backup's name is always complete.  On the Wii U it is renamed too,
 * but nothing there guarantees that the bytes have reached the disk by then, and
 * leftover temporary files are not removed.
 */
#ifndef LOVELOCK_SAVE_BACKUP_H
#define LOVELOCK_SAVE_BACKUP_H

#include "host_path.h"
#include "save_index.h"

#include <stdint.h>

/* Where a backup came from.  The file name cannot tell: it is shortened, and
 * two folders can hold the same name. */
typedef struct SaveBackupRecord {
    char     origin[HOST_PATH_MAX];     /* absolute path of the copied save */
    char     path[HOST_PATH_MAX];       /* the backup, as opened */
    int64_t  time_utc;                  /* seconds since 1970 */
    uint64_t size;
} SaveBackupRecord;

/* SIMEARTH_SAVE_BACKUPS; on unless it says 0, off, no or false. */
int save_backup_enabled(void);

/* Copy SRC into the backup folder, which must not be in GAME_DIR.  Returns 1
 * and fills REC (may be NULL), or 0 with a message.  SRC is only read, and a
 * failure leaves no file behind.  A backup is also recorded in the folder's index
 * (save_index.h). */
int save_backup_make(const char *src, const char *game_dir,
                     SaveBackupRecord *rec, char *err, size_t err_n);

/* The same for another reason than SAVE_BACKUP_SAVED. */
int save_backup_make_for(SaveBackupWhy why, const char *src, const char *game_dir,
                         SaveBackupRecord *rec, char *err, size_t err_n);

/* Take the name of a backup or an autosave apart.  Returns 0 if it is not one.
 * stem gets what comes before the date. */
int save_backup_parse_name(const char *name, char *stem, size_t n, int64_t *utc);

/* Backups made since the start, and the path of the last one or "". */
unsigned save_backup_count(void);
const char *save_backup_last(void);

/* The time now as in a backup's name, "YYYYMMDD-HHMMSS-mmm" in local time, and in
 * seconds since 1970. */
void save_backup_stamp(char *out, size_t n, int64_t *utc);

#endif /* LOVELOCK_SAVE_BACKUP_H */
