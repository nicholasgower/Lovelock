/*
 * save_txn.h - atomic replacement of .pla saves at the DOS file-handle layer.
 *
 * The guest writer (ovl24_2E747) keeps writing through INT 21h, but its bytes
 * go to "~$<name>.<pid>-<n>.lvtmp" next to the destination.  The write that
 * completes the 40,987-byte image flushes, validates, backs up and renames it
 * over the destination before returning to the guest.  Publishing there,
 * rather than at INT 21h 3Eh, matters because the guest shows its modal
 * "Saved correctly" box between the last write and the close: publishing later
 * could lose a save the player was told is safe, and could no longer report a
 * failure.  See docs/SAVE_FORMAT.md "Atomic host writes".
 */
#ifndef SIMEARTH_HOST_SAVE_TXN_H
#define SIMEARTH_HOST_SAVE_TXN_H

#include <stddef.h>
#include <stdio.h>

/* Replace-by-rename is unverified on the Wii U filesystem, so that port keeps
 * writing saves in place. */
#ifdef __WIIU__
#define SAVE_TXN_SUPPORTED 0
#else
#define SAVE_TXN_SUPPORTED 1
#endif

typedef struct SaveTxn SaveTxn;

typedef enum {
    SAVE_TXN_PUBLISHED,  /* destination replaced */
    SAVE_TXN_UNUSED,     /* closed without a write; destination untouched */
    SAVE_TXN_FAILED,     /* failed, and a write already told the guest so */
    SAVE_TXN_INCOMPLETE  /* closed or terminated part-way through */
} SaveTxnResult;

/* Called with the destination just before an existing file is replaced.  Return 1
 * to go on, or 0 to give up: the save then fails and dest stays as it was. */
typedef int (*SaveTxnBackupFn)(const char *dest);

/* Start a save.  create=1 is a DOS create (dest may be absent); create=0 is a
 * DOS open for writing (dest must exist, and its bytes stay readable through
 * the handle).  Returns NULL with nothing changed when dest is not writable or
 * the temp file cannot be made, and with errno EPERM when save_path_check()
 * refuses dest because of game_dir, the original game folder. */
SaveTxn *save_txn_begin(const char *dest, const char *game_dir, int create,
                        SaveTxnBackupFn backup);

/* Stream for reads and seeks; NULL once the save is published or failed. */
FILE *save_txn_file(SaveTxn *t);

/* The file being replaced, with links followed. */
const char *save_txn_dest(const SaveTxn *t);

/* Write at the current position.  Returns n, or 0 after any failure: the guest
 * CRT treats 0 as "disk full" but silently accepts a nonzero short count. */
long save_txn_write(SaveTxn *t, const void *data, size_t n);

/* Close and free.  Anything not published is discarded. */
SaveTxnResult save_txn_end(SaveTxn *t);

/* Remove temp files over a day old, left in dir by processes that no longer
 * exist. */
int save_txn_sweep_stale(const char *dir);

/* True for names made by save_txn_begin(). */
int save_txn_is_temp_name(const char *name);

#endif
