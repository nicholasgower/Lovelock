/*
 * save_session.h - notes that show whether Lovelock ended normally, and which
 * copies it had made since the player's last save (issue #33).
 *
 * While the game runs, a small log in SAVE_SESSION_DIR is open and locked:
 *
 *     lovelock-session 1
 *     copy Mars_20260102-030405-006-001.pla      an autosave or backup was made
 *     saved /home/me/mars.pla                    the player saved
 *     end                                        about to be removed
 *
 * A normal end removes it.  After a crash, a kill or a power cut it stays, and
 * nobody holds the lock.  The lock, not a process number, tells such a log from
 * that of another Lovelock that is still running.  Where files cannot be locked
 * there is no log, so nothing is ever taken for a crash by mistake.
 *
 * Nothing here opens a planet; see save_recover.h.  Main thread only, except
 * save_session_end().
 */
#ifndef LOVELOCK_SAVE_SESSION_H
#define LOVELOCK_SAVE_SESSION_H

#include "host_path.h"
#include "save_index.h"

#define SAVE_SESSION_DIR "work/sessions"

/* Start the log.  Returns 0, after a line in the console, if there is none. */
int save_session_begin(void);
/* A normal end.  Does nothing without a log, so it can be called anywhere. */
void save_session_end(void);
/* 1 while there is a log. */
int save_session_active(void);

/* An autosave or backup was made; fits save_index_on_add(). */
void save_session_copy(const char *path, SaveBackupWhy why);
/* The player saved to path, "" if it is not known. */
void save_session_saved(const char *path);

typedef struct SaveSessionLog {
    char path[HOST_PATH_MAX];
    char *text;                 /* everything in it */
    void *lock;
} SaveSessionLog;

/* Logs of runs that did not end normally, at most max.  Each stays locked, so no
 * other Lovelock offers the same copies, until save_session_release(). */
int save_session_find(SaveSessionLog *out, int max);
/* This run's own log, for the time after a crash that Lovelock survived.  The log
 * is closed.  Returns 0 if there is none. */
int save_session_take(SaveSessionLog *out);
/* With forget the log is removed; else the next start finds it again. */
void save_session_release(SaveSessionLog *log, int forget);

#endif /* LOVELOCK_SAVE_SESSION_H */
