/*
 * page_recover.h - asks whether to load an autosave or backup after a crash
 * (issue #33).  Shown in a window of its own (preboot.h), after the crash window
 * or before the next start.
 */
#ifndef LOVELOCK_PAGE_RECOVER_H
#define LOVELOCK_PAGE_RECOVER_H

#include "host_pages.h"
#include "save_recover.h"

#define HOST_PAGE_RECOVER "recover"

typedef enum RecoverArea {
    RECOVER_LOAD, RECOVER_LATER,
    RECOVER_AREAS,              /* the buttons end here */
    RECOVER_LIST = RECOVER_AREAS    /* the copies; Enter recovers */
} RecoverArea;

typedef struct PageRecover {
    const SaveRecover *found;
    HostPages *pages;
    void (*log)(void *user, const char *line);
    HwList list;
    int selected;               /* in found->list */
    HwView view;                /* last laid out */
    int focus, hover;           /* RecoverArea; hover -1 = none */
    int choice;                 /* -1 = none yet, else one of the buttons */
} PageRecover;

/* Register and open the page.  found stays the caller's.  Returns 0, or -1. */
int page_recover_open(PageRecover *p, const SaveRecover *found, HostPages *pages,
                      void (*log)(void *user, const char *line));

/* Where a button or a row is drawn, in logical px; 0 if it is not shown. */
int page_recover_button_rect(PageRecover *p, HwView v, RecoverArea a, HwRect *out);
int page_recover_row_rect(PageRecover *p, HwView v, int row, HwRect *out);

#endif /* LOVELOCK_PAGE_RECOVER_H */
