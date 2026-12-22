/* Window title text built from a guest state snapshot. */
#ifndef WINDOW_TITLE_H
#define WINDOW_TITLE_H

#include "guest_state.h"

#define WINDOW_TITLE_STATIC "Lovelock"
/* Longest title: a 22-character name at 3 UTF-8 bytes each plus the clock and
 * speed fits well inside this. */
#define WINDOW_TITLE_MAX 160

typedef struct WindowTitle {
    int valid;                      /* last holds a published snapshot */
    GuestState last;
    char text[WINDOW_TITLE_MAX];    /* UTF-8 title currently shown */
} WindowTitle;

/* Pure formatter, e.g. "Lovelock - Earth, 4.5 Billion Years - Fast".  Gives
 * WINDOW_TITLE_STATIC before a planet exists.  Output is UTF-8, is always
 * terminated and is cut with "..." at a character boundary when too long. */
void window_title_format(const GuestState *s, char *out, size_t out_size);

/* Returns 1 and refreshes t->text only when the visible title changed. */
int window_title_update(WindowTitle *t, const GuestState *s);

#endif
