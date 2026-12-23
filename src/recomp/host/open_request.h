/*
 * open_request.h - open a planet file that something outside the game's own menus
 * named: a dropped file, --open, another start of Lovelock or the list of recent
 * planets (issue #37).
 *
 * A request only names a file.  It is checked here and then goes to save_ui_open(),
 * which has the game run its own Load Planet, with the questions about unsaved
 * progress and copy protection.  Main thread only.
 */
#ifndef LOVELOCK_OPEN_REQUEST_H
#define LOVELOCK_OPEN_REQUEST_H

#ifdef __cplusplus
extern "C" {
#endif

typedef enum OpenFrom {
    OPEN_FROM_COMMAND_LINE = 0,
    OPEN_FROM_DROP,
    OPEN_FROM_OTHER_START,      /* another Lovelock passed it on */
    OPEN_FROM_LIST              /* recent planets; always allowed */
} OpenFrom;

/* The setting open_files.  Off refuses everything but OPEN_FROM_LIST. */
void open_request_enable(int on);
int open_request_enabled(void);

/* Remember what to open (UTF-8, copied); of several, the last one counts.  Safe
 * inside an input handler.  Returns 0 if the path is too long. */
int open_request_submit(const char *path, OpenFrom from);

/* Forget what was asked for. */
void open_request_cancel(void);

/* Check the file and hand it over, or tell the player why not.  From the UI poll.
 * Returns 1 if there is such a message. */
int open_request_poll(unsigned long now_ms);

/* At the start: ask for the planet that was saved or loaded last (issue #32).  If it
 * cannot be loaded, the next poll says why and the game starts as usual.  Returns 1 if
 * it was asked for. */
int open_request_resume(void);

/* Take "--open FILE", "--open=FILE" or a plain FILE.pla out of the arguments, so
 * that neither the settings parser nor Restart game sees it.  path gets an absolute
 * UTF-8 path, or "" if there is none.  Returns 0, or -1 if the file is missing after
 * --open or the path cannot be used. */
int open_request_take_args(int *argc, char **argv, char *path, unsigned long n);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_OPEN_REQUEST_H */