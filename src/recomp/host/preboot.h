/*
 * preboot.h - run overlay pages in a window of their own, without the game
 * (issue #27).
 *
 * The game window shows overlay pages over a guest frame, so it needs a loaded
 * game.  This host needs nothing: register pages in a HostPages, open one, and
 * call preboot_run().  It blocks until no page is open.  The error page uses it
 * before the game starts and after it has stopped; it knows nothing about
 * errors, so other startup pages can use it too.
 *
 * With SIMEARTH_HEADLESS or an SDL driver without a screen it refuses to run, so nothing opens or waits.
 * The same goes for runs with a watchdog or scripted input.
 * SIMEARTH_PREBOOT_SCRIPT holds input for tests and replaces the window in
 * every kind of run.
 */
#ifndef LOVELOCK_PREBOOT_H
#define LOVELOCK_PREBOOT_H

#include "host_pages.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum PrebootResult {
    PREBOOT_DONE = 0,           /* the pages closed themselves */
    PREBOOT_WINDOW_CLOSED,      /* closed with the window; pages are closed too */
    PREBOOT_UNAVAILABLE         /* nothing was shown; pages are still open */
} PrebootResult;

/* 1 if preboot_run() may show something in this run. */
int preboot_available(void);
/* 1 if input comes from SIMEARTH_PREBOOT_SCRIPT. */
int preboot_scripted(void);

/* title is UTF-8. */
PrebootResult preboot_run(HostPages *pages, const char *title);

/* The native window (HWND) while preboot_run() shows one, else NULL. */
void *preboot_window_handle(void);

/* Last resort when no window can be opened: the system's own message box.
 * Returns 0 once it was dismissed, -1 if it could not be shown.  Never shown in
 * headless or scripted runs. */
int preboot_message_box(const char *title, const char *text);

/* Run a script against the pages at a client size of w x h.  Steps are
 * separated by ';':
 *   key:NAME        UP DOWN LEFT RIGHT ENTER ESC TAB BACKTAB SPACE HOME END
 *                   PGUP PGDN F9 COPY (Ctrl+C)
 *   str:TEXT        typed characters
 *   move:X:Y  click:X:Y  wheel:X:Y:N    client px
 *   snap:NAME       write work/ui_NAME.ppm
 *   close           close the window
 * A script that ends with a page still open closes the window. */
PrebootResult preboot_run_script(HostPages *pages, const char *script, int w, int h);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_PREBOOT_H */
