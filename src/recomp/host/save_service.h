/*
 * save_service.h - save to, or load from, a given path without the game's
 * dialogs (issue #31).  See docs/SAVE_SERVICE.md.
 *
 *     SaveRequest r = {0};
 *     r.op = SAVE_OP_SAVE;
 *     r.path = slot_path;
 *     r.max_wait_ms = 1500;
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
 * To load a file for the player, use save_ui_load() (save_ui.h).  It asks about
 * unsaved progress and reports errors.
 *
 * Main thread only.  Request, poll and cancel never touch the guest, so they
 * are safe inside a shortcut handler.
 */
#ifndef LOVELOCK_SAVE_SERVICE_H
#define LOVELOCK_SAVE_SERVICE_H

#include "save_backup.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct CPU;

typedef enum SaveOp { SAVE_OP_SAVE = 1, SAVE_OP_LOAD } SaveOp;

/* SaveRequest.flags */
enum {
    /* Save: this is not the player's own save.  The game's unsaved-changes flag
     * and the unsaved-progress check stay as they were.  For autosaves. */
    SAVE_KEEP_UNSAVED = 0x01u,
    /* Save: do not copy the replaced file to the backup folder.  For callers
     * that rotate files themselves. */
    SAVE_NO_BACKUP = 0x02u,
    /* Load: throw away unsaved progress.  Without it, a load with unsaved
     * progress ends in SAVE_FAIL_UNSAVED and changes nothing. */
    SAVE_DISCARD_UNSAVED = 0x04u,
    /* Load: let the game ask its copy-protection question if it has not been
     * answered yet, as its own Load Planet does.  Without it, it is skipped. */
    SAVE_ASK_PROTECTION = 0x08u
};

typedef struct SaveRequest {
    SaveOp op;
    unsigned flags;
    const char *path;           /* UTF-8, copied; the folder must exist */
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
    SAVE_FAIL_CANCELLED,        /* or the game is closing */
    SAVE_FAIL_TIMED_OUT,        /* the game stayed busy for max_wait_ms */
    SAVE_FAIL_NO_PLANET,        /* save: none is running */
    SAVE_FAIL_UNSAVED,          /* load: see SAVE_DISCARD_UNSAVED */
    SAVE_FAIL_NOT_FOUND,        /* load: no such file */
    SAVE_FAIL_BAD_FILE,         /* load: see SaveOutcome.file_errors */
    SAVE_FAIL_READ,             /* load: the file or the game's loader failed */
    SAVE_FAIL_OTHER_PLANET,     /* save: another planet came first */
    SAVE_FAIL_REFUSED,          /* save: the path is in the game folder */
    SAVE_FAIL_NOT_WRITABLE,     /* save: read-only */
    SAVE_FAIL_BACKUP,           /* save: the old file could not be backed up */
    SAVE_FAIL_WRITE,            /* save: disk full or similar; old file kept */
    SAVE_FAIL_BUSY,             /* another program has the file open */
    SAVE_FAIL_NO_FOLDER         /* save: the folder is not there (any more) */
} SaveResult;

#define SAVE_PLANET_MAX 68      /* 22 CP437 characters */

typedef struct SaveOutcome {
    SaveResult result;
    unsigned file_errors;       /* PLA_ERR_* (pla_file.h) */
    int planet_lost;            /* a failed load left no planet running */
    char planet[SAVE_PLANET_MAX];   /* name in the file, UTF-8; "" if unknown */
    int64_t time_utc;           /* save: when it was on disk; 0 = it is not */
    SaveBackupRecord backup;    /* save: of the replaced file; path "" = none */
    char why[400];              /* read failure: the reason, or "" */
} SaveOutcome;

/* What went wrong, in one or two sentences for the player.  Never NULL; "" for
 * SAVE_OK. */
const char *save_outcome_text(const SaveOutcome *o);

/* 0 is never a valid ticket. */
typedef uint32_t SaveTicket;

/* Queue a request.  Returns 0, with nothing queued, when another request is
 * unfinished or the request is malformed (no path, path too long).  A save with
 * SAVE_KEEP_UNSAVED that is still PENDING gives way to any request without it,
 * and ends in SAVE_FAIL_CANCELLED. */
SaveTicket save_service_request(const SaveRequest *req);

/* out may be NULL and is filled only when DONE.  The newest SAVE_HISTORY
 * outcomes are remembered. */
#define SAVE_HISTORY 8
SaveState save_service_poll(SaveTicket t, SaveOutcome *out);

/* Withdraw a PENDING request.  Returns 0, or -1 if it is too late. */
int save_service_cancel(SaveTicket t);

/* Nonzero while a request is unfinished. */
int save_service_busy(void);

/* Save at once, from inside a guest call.  Only for a place where the game could
 * itself run its save writer: see save_service_on_quit().  A waiting autosave
 * gives way.  Returns 1 with the outcome, or 0 with nothing done if another
 * request is unfinished or req is not a valid save. */
int save_service_save_now(struct CPU *cpu, const SaveRequest *req,
                          SaveOutcome *out);

/* ---- unsaved progress --------------------------------------------------- */

/* Nonzero if the running planet was edited, or simulated time has passed,
 * since the player last saved or loaded it or it was started.  All saves and
 * loads count, from the game's menus too; those with SAVE_KEEP_UNSAVED do not. */
int save_service_unsaved(const struct CPU *cpu);
/* The game's own Load Planet asks about unsaved progress only after map edits
 * (138E).  True if it will. */
int save_service_game_asks(const struct CPU *cpu);

/* Same question since the last save of any kind.  0 means that an autosave
 * would repeat what is already on disk. */
int save_service_autosave_due(const struct CPU *cpu);

/* How many times the player has saved, from the game's menus or through a
 * request without SAVE_KEEP_UNSAVED.  Only good for noticing a change. */
unsigned save_service_player_saves(void);
/* The file of the newest of these, or "" if it is not known. */
const char *save_service_player_saved(void);

/* Changes with every planet that is started or loaded. */
uint32_t save_service_planet(void);

/* The file the player last saved this planet to or loaded it from with the
 * game's menus, or "" if there is none or it is not known.  Quick slots and
 * other host loads do not count. */
const char *save_service_current_file(void);

/* Whether that file is no longer the one the player loaded or saved: another
 * size or date, as when a sync program brought a version from another computer. */
typedef enum SaveFileChange {
    SAVE_FILE_SAME = 0, SAVE_FILE_CHANGED, SAVE_FILE_GONE
} SaveFileChange;
SaveFileChange save_service_file_change(void);

/* Called with the path after the player saved to or loaded from a file, in the
 * game's menus or through this service.  Autosaves do not count. */
void save_service_on_file(void (*fn)(const char *path));

/* ---- driven by the runtime ---------------------------------------------- */

/* The game is about to read a planet from PATH.  Call before opening it: a file
 * that changes after that then counts as changed. */
void save_service_opening(const char *path);
/* Record a note for the player if there seem to be two versions of this planet
 * (save_sync.h). */
void save_service_report_copies(const char *path);

/* fn is called when the game's own Quit begins, before it asks its question.
 * Quit is a File command, so no queued request could still run; the game would
 * call its save writer here itself.  NULL removes it. */
void save_service_on_quit(void (*fn)(struct CPU *cpu));

/* At every lifted function entry, before other hooks.  Returns nonzero when
 * the guest function must be skipped; AX and SP are then already set. */
int save_service_guest_enter(struct CPU *cpu, const char *fn);
/* Back to the initial state; for tests. */
void save_service_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_SAVE_SERVICE_H */
