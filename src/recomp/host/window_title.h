/* Window title text built from a guest state snapshot. */
#ifndef WINDOW_TITLE_H
#define WINDOW_TITLE_H

#include "guest_state.h"

#define WINDOW_TITLE_STATIC "Lovelock"
/* Fits a 22-character name at 3 UTF-8 bytes each, the scenario, the clock and
 * the speed. */
#define WINDOW_TITLE_MAX 160

typedef struct WindowTitle {
    int valid;                      /* last holds a published snapshot */
    GuestState last;
    int assisted;                   /* set by the caller: name it in the title */
    int last_assisted;
    char text[WINDOW_TITLE_MAX];    /* UTF-8 title currently shown */
} WindowTitle;

/* Pure formatter, e.g. "Lovelock - Mars, 12.4 Years - Fast".  Gives
 * WINDOW_TITLE_STATIC before a planet exists.  Output is UTF-8, is always
 * terminated and is cut with "..." at a character boundary when too long.
 * assisted gives "Lovelock (assisted) - Mars, ...". */
void window_title_format(const GuestState *s, int assisted, char *out, size_t out_size);

/* Returns 1 and refreshes t->text only when the visible title changed. */
int window_title_update(WindowTitle *t, const GuestState *s);

#endif
