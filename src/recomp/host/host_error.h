/*
 * host_error.h - structured, actionable host errors (issue #27).
 *
 * Code that detects a problem keeps printing its usual console line, which
 * scripts depend on, and also records what failed here.  main.c later decides
 * whether anybody can see an error page (host/page_error.h).  Recording never
 * blocks or opens anything, so headless runs are unaffected.
 *
 * No SDL, Win32 window or guest dependency.  Main thread only.
 */
#ifndef LOVELOCK_HOST_ERROR_H
#define LOVELOCK_HOST_ERROR_H

#include "host_path.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Most important first: when several are recorded, the lowest one gives the
 * page its title and remedy. */
typedef enum HostErrorCode {
    HOST_ERR_NONE = 0,
    HOST_ERR_DATA_DIR,          /* data folder cannot be created or entered */
    HOST_ERR_SAVE_FOLDER,       /* the same, when it is save_dir in host.ini */
    HOST_ERR_PREFS,             /* host.ini cannot be read or has a bad line */
    HOST_ERR_ENVIRONMENT,       /* bad SIMEARTH_* variable */
    HOST_ERR_KEYMAP,
    HOST_ERR_GAME_EXE_MISSING,
    HOST_ERR_GAME_EXE_BAD,
    HOST_ERR_GAME_FILE_MISSING,
    HOST_ERR_GAME_FILE_BAD,
    HOST_ERR_CONFIG_MISSING,    /* SIMEARTH.CFG */
    HOST_ERR_CONFIG_BAD,
    HOST_ERR_CONFIG_DISPLAY,
    HOST_ERR_CONFIG_SOUND,
    HOST_ERR_DISPLAY,           /* no window */
    HOST_ERR_SAVE,
    HOST_ERR_LOAD,              /* the running planet was not touched */
    HOST_ERR_SNAPSHOT,
    HOST_ERR_DIALOG_GAME_DIR,   /* a file in the original game folder */
    HOST_ERR_DIALOG,
    HOST_ERR_BACKUP,            /* the save itself worked */
    HOST_ERR_SAVE_FOLDER_SAFE,  /* safe mode saves somewhere else */
    HOST_ERR_SYNC_COPY,         /* not a failure: two versions of one planet */
    HOST_ERR_SYNC_MAYBE,        /* the same, but only the name suggests it */
    HOST_ERR_COUNT
} HostErrorCode;

/* In button order. */
typedef enum HostErrorAction {
    HOST_ERR_ACT_COPY = 0,
    HOST_ERR_ACT_OPEN_FOLDER,
    HOST_ERR_ACT_CHOOSE_GAME_DIR,
    HOST_ERR_ACT_CHOOSE_SAVE_DIR,
    HOST_ERR_ACT_RETRY,
    HOST_ERR_ACT_SAFE_MODE,
    HOST_ERR_ACT_RESET_DISPLAY,
    HOST_ERR_ACT_CLOSE,
    HOST_ERR_ACT_COUNT
} HostErrorAction;
#define HOST_ERR_BIT(action) (1u << (action))

/* A cause names a path of any length and still has room for the reason. */
#define HOST_ERR_CAUSE_MAX (HOST_PATH_MAX + 512)

typedef struct HostError {
    HostErrorCode code;
    char path[HOST_PATH_MAX];       /* UTF-8, absolute; may be "" */
    char cause[HOST_ERR_CAUSE_MAX]; /* UTF-8, one sentence or console line */
} HostError;

#if defined(__GNUC__)
#define HOST_ERR_PRINTF(f, a) __attribute__((format(printf, f, a)))
#else
#define HOST_ERR_PRINTF(f, a)
#endif

/* Record an error.  Path and text are UTF-8.  path may be NULL; a relative one is
 * made absolute.  An exact repeat is dropped, as is anything past the limit. */
void host_error_report(HostErrorCode code, const char *path, const char *fmt, ...)
    HOST_ERR_PRINTF(3, 4);
/* Print the text to stderr exactly as given, and record it without its
 * "[TAG] ERROR: " or "error: " prefix and newline. */
void host_error_print(HostErrorCode code, const char *path, const char *fmt, ...)
    HOST_ERR_PRINTF(3, 4);

/* The same for paths and text in the system code page, as argv, the environment
 * and the settings file supply them.  The console line is not converted. */
void host_error_report_native(HostErrorCode code, const char *path,
                              const char *fmt, ...) HOST_ERR_PRINTF(3, 4);
void host_error_print_native(HostErrorCode code, const char *path,
                             const char *fmt, ...) HOST_ERR_PRINTF(3, 4);

#define HOST_ERROR_MAX 16
/* Enough for host_error_format_details() with every error at full length. */
#define HOST_ERR_DETAILS_MAX \
    (HOST_ERROR_MAX * (HOST_PATH_MAX + HOST_ERR_CAUSE_MAX + 64) + 8192)
int host_error_count(void);
/* While on, nothing is recorded: the caller tells the player itself. */
void host_error_mute(int on);
int host_error_total(void);             /* including dropped ones */
const HostError *host_error_get(int i);
const HostError *host_error_primary(void);      /* NULL when there is none */
void host_error_clear(void);
/* A failing autosave or backup folder fails again and again.  After
 * mark_shown(), the same save or backup failure is no longer recorded, until
 * resolved() says that writing there has worked.  Neither is the same note about
 * a second version. */
void host_error_mark_shown(void);
void host_error_resolved(HostErrorCode code, const char *path);

/* Stable name for logs and copied details, e.g. "game-exe-missing". */
const char *host_error_name(HostErrorCode code);
const char *host_error_title(HostErrorCode code);
const char *host_error_remedy(HostErrorCode code);
/* Actions that make sense for the code, as HOST_ERR_BIT()s.  The caller removes
 * the ones that cannot work in the current run. */
unsigned host_error_actions(HostErrorCode code);

/* What the original game printed before it stopped, or HOST_ERR_NONE.
 * contains(user, text) says whether the console output has the text. */
HostErrorCode host_error_from_guest_output(int (*contains)(void *user,
                                                           const char *text),
                                           void *user, const char **line);

/* Text for the clipboard; the result is always terminated UTF-8. */
void host_error_format_details(char *out, size_t outsz, const char *version,
                               const char *note);

/* A string in the system code page as valid UTF-8 for display. */
void host_error_to_utf8(const char *native, char *out, size_t outsz);
/* The nearest existing folder at or above path ("." if there is none).
 * Returns 0, or -1 if it does not fit. */
int host_error_folder(const char *path, char *out, size_t outsz);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_HOST_ERROR_H */
