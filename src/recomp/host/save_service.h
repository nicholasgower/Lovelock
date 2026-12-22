/*
 * save_service.h - save to, or load from, a given path without dialogs (issue
 * #31).  PROPOSED INTERFACE: not implemented yet.  The traced design and its
 * evidence are in docs/SAVE_SERVICE.md.
 *
 *     SaveRequest r = {0};
 *     r.op = SAVE_OP_SAVE;
 *     r.path = slot_path;
 *     r.max_wait_ms = 2000;
 *     SaveTicket t = save_service_request(&r);
 *     ...later, from any poll...
 *     SaveOutcome o;
 *     if (save_service_poll(t, &o) == SAVE_STATE_DONE) { ... }
 *
 * A request only queues.  The game's own writer or reader then runs, start to
 * finish, the next time the main loop is idle.  While a menu, dialog or window
 * drag is in progress the request stays PENDING.  Only the prompts raised by
 * that run are answered; saves and loads the player starts are untouched.
 *
 * Files are ordinary .pla saves.  They go through save_txn.h, so a failed save
 * leaves the previous file as it was.
 *
 * Main thread only.  Request, poll and cancel never touch the guest.
 */
#ifndef LOVELOCK_SAVE_SERVICE_H
#define LOVELOCK_SAVE_SERVICE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum SaveOp { SAVE_OP_SAVE = 1, SAVE_OP_LOAD } SaveOp;

/* SaveRequest.flags */
enum {
    /* Save: leave the game's unsaved-changes flag as it was.  For autosaves:
     * the player's own file is still out of date. */
    SAVE_KEEP_DIRTY = 0x01u,
    /* Save: do not copy the replaced file to the backup folder.  For callers
     * that rotate slots themselves. */
    SAVE_NO_BACKUP = 0x02u,
    /* Load: throw away unsaved changes.  Without it, a load with unsaved
     * changes ends in SAVE_FAIL_DIRTY and the planet is untouched. */
    SAVE_DISCARD_CHANGES = 0x04u,
    /* Load: show the game's own "Save changes before loading?" question
     * instead.  The player can cancel, or save first in the usual dialog. */
    SAVE_ASK_CHANGES = 0x08u,
    /* Make path the current file, which File > Save Planet then offers.
     * Without it, a save leaves the current file alone and a load clears it,
     * so that Save Planet cannot overwrite a slot or the previous planet. */
    SAVE_ADOPT_PATH = 0x10u
};

typedef struct SaveRequest {
    SaveOp op;
    unsigned flags;
    const char *path;           /* host path, copied; the folder must exist */
    unsigned long max_wait_ms;  /* limit on time spent PENDING; 0 = no limit */
} SaveRequest;

typedef enum SaveState {
    SAVE_STATE_UNKNOWN = 0,     /* bad ticket, or finished long ago */
    SAVE_STATE_PENDING,
    SAVE_STATE_RUNNING,         /* seen only from polls inside the guest call */
    SAVE_STATE_DONE             /* the outcome is final */
} SaveState;

typedef enum SaveResult {
    SAVE_OK = 0,
    SAVE_FAIL_CANCELLED,        /* by save_service_cancel or by the player */
    SAVE_FAIL_TIMED_OUT,        /* the game stayed busy for max_wait_ms */
    SAVE_FAIL_NO_PLANET,        /* save: none is running */
    SAVE_FAIL_DIRTY,            /* load: unsaved changes, and no flag given */
    SAVE_FAIL_NOT_FOUND,        /* load: no such file */
    SAVE_FAIL_BAD_FILE,         /* load: not a usable save */
    SAVE_FAIL_NOT_WRITABLE,     /* save: read-only, or no such folder */
    SAVE_FAIL_WRITE,            /* save: disk full, or the file failed a check */
    SAVE_FAIL_READ              /* load: reading failed; see planet_lost */
} SaveResult;

typedef struct SaveOutcome {
    SaveResult result;
    int planet_lost;            /* a failed load left no planet running */
    char message[160];          /* one line for the player; empty when OK */
} SaveOutcome;

/* 0 is never a valid ticket. */
typedef uint32_t SaveTicket;

/* Queue a request.  Returns 0, with nothing queued, when another request is
 * unfinished, the game is shutting down, or the request is malformed (no path,
 * path too long, unknown flag). */
SaveTicket save_service_request(const SaveRequest *req);

/* out may be NULL and is filled only when DONE.  The last few outcomes are
 * remembered. */
SaveState save_service_poll(SaveTicket t, SaveOutcome *out);

/* Withdraw a PENDING request.  Returns 0, or -1 if it is too late. */
int save_service_cancel(SaveTicket t);

/* Nonzero while a request is unfinished. */
int save_service_busy(void);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_SAVE_SERVICE_H */
