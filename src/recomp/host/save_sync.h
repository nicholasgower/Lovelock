/*
 * save_sync.h - planet saves in folders that a sync program watches (issue #74).
 *
 * Lovelock talks to no sync service.  This recognizes the copies such programs
 * make when two computers changed the same file, and says in plain words why a
 * file there cannot be used.  Nothing here changes, removes or renames a file.
 * Paths are UTF-8 (host_path.h).  See docs/CLOUD_SAVES.md.
 */
#ifndef LOVELOCK_SAVE_SYNC_H
#define LOVELOCK_SAVE_SYNC_H

#include <stddef.h>

typedef enum {
    SAVE_COPY_NONE,
    SAVE_COPY_CONFLICT,     /* only a sync program writes such a name */
    SAVE_COPY_POSSIBLE      /* a player could have chosen it too; it counts only
                             * while the original is in the same folder */
} SaveCopyKind;

/* What a file name says.  Unless it is SAVE_COPY_NONE, original gets the name
 * of the file it is a copy of. */
SaveCopyKind save_copy_name(const char *name, char *original, size_t n);

/* Is the save at PATH a conflict copy, or are there copies of it beside it?
 * Fills out with a sentence for the player unless it returns SAVE_COPY_NONE.  Never
 * advise deleting anything after SAVE_COPY_POSSIBLE.  Reads names only, so that an
 * online-only file is not downloaded. */
SaveCopyKind save_copy_notice(const char *path, char *out, size_t n);

/* Why PATH could not be written or read, for the end of a sentence.  err is the
 * errno of the failure, or 0. */
void save_write_problem(const char *path, int err, char *out, size_t n);
void save_read_problem(const char *path, int err, char *out, size_t n);

/* Is PATH a file whose content is not on this computer? */
int save_online_only(const char *path);

/* Tests only: SIMEARTH_SAVE_FAULT=read or read-online makes every read of a
 * planet fail, the second as for an online-only file.  Sets errno. */
int save_read_fault(void);

#endif /* LOVELOCK_SAVE_SYNC_H */
