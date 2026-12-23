/*
 * event_log.h - bounded list of the game's notices (issue #55).
 *
 * Filled from guest_notice.h at the moment the game raises a notice, and kept in
 * memory only.  Each planet has its own section.  See docs/EVENT_LOG.md.
 *
 * To follow it from elsewhere, remember event_log_latest() and, from the UI poll,
 * read what event_log_next() returns after it.  There are no callbacks, because
 * entries are added in the middle of guest code.  Main thread only.
 */
#ifndef LOVELOCK_EVENT_LOG_H
#define LOVELOCK_EVENT_LOG_H

#include "guest_notice.h"

/* When it is full, the oldest entry of the most common kind goes, so that storms
 * do not push out the history of life. */
#define EVENT_LOG_MAX 256
/* A repeating notice becomes a new entry after this many simulation steps
 * without it.  The game rechecks its alerts every 8 or 16 steps. */
#define EVENT_LOG_REARM_STEPS 32ul

typedef struct EventLogEntry {
    uint32_t serial;            /* 1, 2, ... in order; never reused */
    uint32_t planet;            /* section number; changes with the planet */
    uint32_t count;             /* times raised, 1 or more */
    GuestNotice notice;         /* as it was the first time */
    GuestState last;            /* planet and date the last time */
} EventLogEntry;

/* Off by default.  Turning it off keeps what is there. */
void event_log_enable(int on);
int event_log_enabled(void);

/* ---- from the guest hooks ------------------------------------------------ */

/* Returns 1 for a new entry, 0 if it was added to an existing one or the log is
 * off. */
int event_log_add(const GuestNotice *n);
/* A simulation step begins.  Entries from before the planet had a date, such as
 * the page that opens its first timescale, get this one. */
void event_log_step(const GuestState *now);
void event_log_new_planet(void);    /* another planet is loaded or started */

/* ---- reading ------------------------------------------------------------ */

/* Serial of the newest entry ever added, 0 if none. */
uint32_t event_log_latest(void);
/* Oldest entry with a serial above `after`, or NULL.  Valid until the next add. */
const EventLogEntry *event_log_next(uint32_t after);
const EventLogEntry *event_log_find(uint32_t serial);
/* Changes whenever anything a reader can see has changed. */
uint32_t event_log_revision(void);

/* The game's wording, or "Notice 12" if it could not be read. */
void event_log_text(const EventLogEntry *e, char *out, size_t n);

/* Take entries off the list.  This never touches the game. */
void event_log_dismiss(uint32_t serial);
void event_log_dismiss_all(void);

/* Back to the state at start. */
void event_log_reset(void);

#endif /* LOVELOCK_EVENT_LOG_H */
