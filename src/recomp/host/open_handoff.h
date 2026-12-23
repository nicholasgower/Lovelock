/*
 * open_handoff.h - give a file to a Lovelock that is already running (issue #37).
 *
 * The running one listens on a named pipe (Windows) or a socket in a private folder
 * (elsewhere) that only the same user can write to.  A message holds one path, which
 * is then checked like any other request (open_request.h).  Main thread only; nothing
 * here waits except open_handoff_send().  Wii U: does nothing.
 *
 * NAME tells instances apart: letters, digits, '-' and '_'.  Tests use a new one for
 * each run, so that they never reach the player's own game.
 */
#ifndef LOVELOCK_OPEN_HANDOFF_H
#define LOVELOCK_OPEN_HANDOFF_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OPEN_HANDOFF_WAIT_MS 3000ul

/* The name for normal use: one per user and desktop session. */
void open_handoff_default_name(char *out, size_t n);

/* Returns 1 if a running Lovelock has taken PATH (absolute, UTF-8), or 0 if there is
 * none, it refused, or it did not answer in OPEN_HANDOFF_WAIT_MS. */
int open_handoff_send(const char *name, const char *path);

/* Listen from the next poll on.  If another process has the name, try again now and
 * then, so that the last one left gets it. */
void open_handoff_listen(const char *name);
/* From the UI poll.  Returns 1 with a path if one came in.  With accept 0, senders are
 * told no. */
int open_handoff_poll(int accept_it, char *path, size_t n);
int open_handoff_listening(void);
void open_handoff_close(void);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_OPEN_HANDOFF_H */
