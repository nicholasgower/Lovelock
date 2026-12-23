/*
 * page_error.h - the error page: what failed, where, what to do, and buttons
 * that do it (issue #27).
 *
 * It shows the errors recorded in host_error.h.  The same page works before the
 * game starts (host/preboot.h) and over the running game.  Everything that
 * touches the desktop goes through a callback, so tests can replace it.
 */
#ifndef LOVELOCK_PAGE_ERROR_H
#define LOVELOCK_PAGE_ERROR_H

#include "host_error.h"
#include "host_pages.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HOST_PAGE_ERROR "error"

typedef struct PageErrorHost {
    void *user;
    /* Carry out an action other than CLOSE.  Returns 1 when the page should
     * close, 0 to stay open, -1 on failure; msg (UTF-8) is shown in the last
     * two cases. */
    int (*act)(void *user, HostErrorAction action, char *msg, size_t msgsz);
    /* The page closed, for any reason. */
    void (*closed)(void *user);
    void (*log)(void *user, const char *line);
} PageErrorHost;

typedef struct PageError {
    PageErrorHost host;
    HostPages *pages;
    HostErrorCode code;         /* of the error shown first */
    unsigned actions;           /* HOST_ERR_BIT()s shown */
    char *body;                 /* cause, path, remedy */
    HwScroll scroll;
    int focus, hover;           /* HostErrorAction; hover -1 = none */
    HostErrorAction result;     /* what closed the page */
    char status[256];
    int status_is_error;
} PageError;

/* Register the page.  Returns 0, or -1. */
int page_error_init(PageError *pe, const PageErrorHost *host, HostPages *pages);
void page_error_free(PageError *pe);

/* Show the recorded errors with the given actions; CLOSE is always there and
 * has the focus.  Call it again to show newer errors.  note is an extra line below the remedy, or NULL.  Returns 0,
 * or -1 if nothing is recorded or there is no memory. */
int page_error_open(PageError *pe, unsigned actions, const char *note);

const char *page_error_action_name(HostErrorAction action);     /* for logs */
/* Where a button is drawn, in logical px; 0 if it is not shown. */
int page_error_button_rect(const PageError *pe, HwView v, HostErrorAction action,
                           HwRect *out);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_PAGE_ERROR_H */
