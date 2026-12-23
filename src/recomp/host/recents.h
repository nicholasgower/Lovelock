/*
 * recents.h - planets the player saved or loaded last (issues #37 and #32).
 *
 * The list is host state: a small UTF-8 text file beside host.ini, one path per
 * line, newest first.  Nothing in it is trusted.  Call recents_check() before
 * showing or loading an entry; a file can be gone or damaged by then.
 *
 *     for (int i = 0; i < recents_count(); i++) {
 *         RecentInfo r;
 *         recents_check(recents_path(i), &r);
 *         ...r.state, r.planet, r.type, r.date...
 *     }
 *
 * To load an entry, use open_request_submit() (open_request.h).  recents_check()
 * takes any path, so it also describes files that are not in the list.
 *
 * Quick slots, autosaves and backups are not listed.  Main thread only.
 */
#ifndef LOVELOCK_RECENTS_H
#define LOVELOCK_RECENTS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RECENTS_MAX 10

/* Read the list from FILE (UTF-8).  "" keeps it in memory only.  A missing or
 * broken file is an empty list. */
void recents_init(const char *file);

/* While off, nothing is added and the list reads as empty.  The file stays. */
void recents_enable(int on);
int recents_enabled(void);

int recents_count(void);
/* Absolute UTF-8 path, 0 = newest; NULL if out of range.  Valid until the list
 * changes. */
const char *recents_path(int i);

/* The player saved or loaded PATH: put it first. */
void recents_note(const char *path);
/* Take entries off the list; the planets stay.  Return 0, or -1 if the list file
 * could not be written.  Both also work while the list is off. */
int recents_remove(const char *path);
int recents_clear(void);

/* Changes whenever the list does. */
unsigned recents_revision(void);

typedef enum RecentState {
    RECENT_OK = 0,
    RECENT_MISSING,         /* no such file */
    RECENT_DAMAGED,         /* the game must not load it */
    RECENT_UNREADABLE,      /* in use, no permission, or its drive is away */
    RECENT_ONLINE_ONLY      /* not read, because that would download it */
} RecentState;

typedef struct RecentInfo {
    RecentState state;
    unsigned file_errors;   /* PLA_ERR_* (pla_file.h) */
    int64_t mtime;          /* of the file, seconds since 1970; 0 = unknown */
    /* UTF-8, "" unless state is RECENT_OK. */
    char planet[68];
    char type[24];          /* "Random World", "Mars", ... */
    char date[48];          /* as in the game's title bar, absolute */
} RecentInfo;

/* Reads the file each time. */
RecentState recents_check(const char *path, RecentInfo *out);
/* A few words for the player about a state other than RECENT_OK. */
const char *recents_state_text(RecentState state);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_RECENTS_H */