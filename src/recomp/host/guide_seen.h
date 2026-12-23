/*
 * guide_seen.h - what the player has already done or read in the guide, as the
 * hidden setting guide_seen (issue #22).
 *
 * A short list of permanent ids such as "step.speed".  Ids this version does not
 * know are kept, so that a newer one finds them again.  Nothing here writes a
 * file: the owner saves guide_seen_text() when guide_seen_take_change() says so.
 */
#ifndef LOVELOCK_GUIDE_SEEN_H
#define LOVELOCK_GUIDE_SEEN_H

#include <stddef.h>

#define GUIDE_SEEN_TEXT 1000    /* must fit in a line of the prefs file */

/* Replace the list.  Damaged parts are left out.  Not a change to save. */
void guide_seen_load(const char *text);
/* Comma-separated, in the order the ids were added; "" if empty. */
const char *guide_seen_text(void);
int guide_seen_has(const char *id);
void guide_seen_set(const char *id, int on);
/* 1 once after guide_seen_set() has changed something. */
int guide_seen_take_change(void);

#endif /* LOVELOCK_GUIDE_SEEN_H */
