/*
 * host_ui.h - host overlay root and the F9 settings page (issues #4, #40).
 *
 * HostUi owns the page registry (host/host_pages.h) that every overlay shares,
 * plus the settings page itself.  There are no SDL/Win32 dependencies: main.c
 * feeds normalized input, composites the overlay surface after scaling the
 * game, and does backend work through HostUiHost callbacks.  The same code is
 * exercised headlessly by tools/host_ui_test.py.
 *
 * With no overlay open nothing is drawn or logged.  F9, or a scripted test
 * event, opens the settings page.
 */
#ifndef SIMEARTH_HOST_UI_H
#define SIMEARTH_HOST_UI_H

#include <stddef.h>
#include <stdint.h>
#include "host/host_pages.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Every UI-configurable host option (representing the CLI options documented
 * in docs/QOL.md).  Meta options (--help/--version) and launch-context paths
 * (--prefs, --data-dir) are intentionally not settings rows. */
typedef enum HostUiSettingId {
    HOST_UI_SET_SCALE = 0,          /* --scale */
    HOST_UI_SET_FULLSCREEN,         /* --fullscreen / --windowed */
    HOST_UI_SET_VOLUME,             /* --volume */
    HOST_UI_SET_MUTE,               /* --mute / --no-mute */
    HOST_UI_SET_SAVE_BACKUPS,       /* --save-backups / --no-save-backups */
    HOST_UI_SET_SOUND,              /* --sound */
    HOST_UI_SET_SUBSTITUTE_RESOURCES, /* --substitute-resources / --no-... */
    HOST_UI_SET_ENHANCE,            /* --enhance / --no-enhance */
    HOST_UI_SET_GAME_DIR,           /* --game-dir */
    HOST_UI_SET_EXE,                /* --exe */
    HOST_UI_SET_KEYMAP,             /* --keymap */
    HOST_UI_SET_COUNT
} HostUiSettingId;

/* Where the current effective value came from (lowest to highest precedence). */
typedef enum HostUiSource {
    HOST_UI_SRC_DEFAULT = 0,
    HOST_UI_SRC_PREFS,
    HOST_UI_SRC_ENV,
    HOST_UI_SRC_CLI
} HostUiSource;

typedef enum HostUiSettingType {
    HOST_UI_TYPE_ENUM = 0,
    HOST_UI_TYPE_BOOL,
    HOST_UI_TYPE_INT,
    HOST_UI_TYPE_TEXT
} HostUiSettingType;

typedef struct HostUiSettingDesc {
    HostUiSettingId id;
    const char *key;            /* host prefs file key */
    const char *label;          /* overlay row label */
    const char *cli;            /* CLI option(s) represented */
    HostUiSettingType type;
    int restart_required;       /* 1 = takes effect after Restart game */
    const char *const *choices; /* enum choice names, NULL terminated */
    int min, max, step;         /* integer range/step (volume) */
    const char *help;           /* short description */
} HostUiSettingDesc;

int host_ui_setting_count(void);
const HostUiSettingDesc *host_ui_setting_desc(int id);

typedef HwRect HostUiRect;

#define HOST_UI_PAGE_SETTINGS "settings"

/* Layout/action rows after the settings rows. */
#define HOST_UI_ROW_RESTART HOST_UI_SET_COUNT
#define HOST_UI_ROW_CLOSE   (HOST_UI_SET_COUNT + 1)
#define HOST_UI_ROW_COUNT   (HOST_UI_SET_COUNT + 2)

/* Confirmation button ids for host_ui_confirm_button_rect(). */
#define HOST_UI_CONFIRM_CANCEL  0
#define HOST_UI_CONFIRM_RESTART 1

/* Text-edit button ids for host_ui_edit_button_rect(). */
#define HOST_UI_EDIT_OK     0
#define HOST_UI_EDIT_CANCEL 1

typedef struct HostUiHost {
    void *user;
    const char *prefs_path;     /* existing host prefs file to update */
    /* Optional checks before a setting is persisted; return 0 on success and
     * fill err on failure.  Called with the canonical persisted value text. */
    int (*validate)(void *user, HostUiSettingId id, const char *text,
                    char *err, size_t errsz);
    /* Apply a live (hot-swappable) setting; return 0 on success.  Not called
     * for restart-required settings. */
    int (*apply)(void *user, HostUiSettingId id, const char *text,
                 char *err, size_t errsz);
    void (*opened)(void *user);
    void (*closed)(void *user);
    void (*log)(void *user, const char *line);
} HostUiHost;

typedef struct HostUiSettingState {
    int i;                      /* enum index, bool 0/1, or integer value */
    char text[1024];            /* text settings (paths, enhancement list) */
    HostUiSource source;
    int pending_restart;
} HostUiSettingState;

typedef struct HostUi {
    HostUiHost host;
    HostUiSettingState s[HOST_UI_SET_COUNT];
    int initialized;
    int mode;                   /* HostUiMode */
    int selected;               /* 0 .. HOST_UI_ROW_COUNT-1 */
    int confirm_choice;         /* HOST_UI_CONFIRM_CANCEL/RESTART */
    int edit_setting;           /* setting being text-edited */
    char edit_buf[1024];
    size_t edit_len;            /* mirrors field.len */
    HwTextField field;          /* edits edit_buf */
    int hover_row, hover_button;        /* -1 = none */
    HwList list;                /* setting rows and their scroll position */
    HostPages pages;
    int restart_requested;
    char status[256];
    int status_is_error;
    unsigned long status_seq;
} HostUi;

void host_ui_init(HostUi *ui, const HostUiHost *host);
/* Set an initial effective value/source from main.c's CLI/env/prefs merge. */
int host_ui_set_initial(HostUi *ui, HostUiSettingId id, const char *text,
                        HostUiSource source);
int host_ui_is_open(const HostUi *ui);
int host_ui_restart_needed(const HostUi *ui);
int host_ui_take_restart_request(HostUi *ui);
int host_ui_setting_locked(const HostUi *ui, HostUiSettingId id);

/* Canonical persisted text (what gets written to host prefs), display text
 * (what the overlay row shows) and source tag ("CLI", "ENV", "PREFS", "default"). */
const char *host_ui_setting_persist_text(const HostUi *ui, HostUiSettingId id,
                                         char *buf, size_t bufsz);
const char *host_ui_setting_value_text(const HostUi *ui, HostUiSettingId id,
                                       char *buf, size_t bufsz);
const char *host_ui_source_name(HostUiSource src);

/* Registry shared by all overlays; other pages register here after
 * host_ui_init().  NULL before that. */
HostPages *host_ui_pages(HostUi *ui);

/* Input events return a HOST_UI_EVENT_* bitmask.  While any modal page is open
 * (host_ui_is_open) every event is reported handled so backends swallow it.
 * With only HUD pages open an IGNORED event belongs to the guest.
 * Mouse positions are client px: pixels of the overlay surface, which covers
 * the window client area (docs/OVERLAY.md, "Coordinate spaces"). */
int host_ui_key_event(HostUi *ui, HostUiKey key);
/* With the held modifiers (HOST_UI_MOD_*); text field shortcuts need them. */
int host_ui_key_event_mods(HostUi *ui, HostUiKey key, unsigned mods);
int host_ui_char_event(HostUi *ui, uint32_t cp);
int host_ui_mouse_move(HostUi *ui, int x, int y);
int host_ui_mouse_button(HostUi *ui, int x, int y, int button, int down);
int host_ui_mouse_wheel(HostUi *ui, int x, int y, int notches);
void host_ui_set_client_size(HostUi *ui, int w, int h);

/* Client px rects of the drawn controls, for tests and scripted input.  Return
 * 0 for an unknown control or a row that is scrolled out of view. */
int host_ui_row_rect(const HostUi *ui, int row, HostUiRect *out);
int host_ui_confirm_button_rect(const HostUi *ui, int which, HostUiRect *out);
int host_ui_edit_button_rect(const HostUi *ui, int which, HostUiRect *out);

/* Composite the open pages over a top-down RGB24 client image and set the
 * client size to w x h.  Returns 1 when drawn; 0 leaves rgb untouched. */
int host_ui_render_rgb(HostUi *ui, uint8_t *rgb, int w, int h);

/* Update one `key = value` entry in the host prefs file, preserving comments,
 * blank lines, unrelated keys and all other lines.  Replaces active duplicate
 * occurrences (first occurrence position wins) or appends a new line.  Never
 * touches SIMEARTH.CFG or the game directory (the caller supplies the path).
 * Returns 0 on success, -1 with a message in err on failure. */
int host_prefs_update_file(const char *path, const char *key, const char *value,
                           char *err, size_t errsz);
int host_prefs_remove_key(const char *path, const char *key,
                          char *err, size_t errsz);

/* Headless test backend: drives the same state machine/renderer with synthetic
 * events and an in-memory RGB frame (no window/SDL/Win32 dependency). */
typedef struct HostUiHeadless {
    HostUi *ui;
    uint8_t *rgb;
    int w, h;
} HostUiHeadless;

void host_ui_headless_init(HostUiHeadless *hb, HostUi *ui,
                           uint8_t *rgb, int w, int h);
int host_ui_headless_frame(HostUiHeadless *hb, const uint8_t *game_rgb);
int host_ui_headless_key(HostUiHeadless *hb, HostUiKey key);
int host_ui_headless_char(HostUiHeadless *hb, uint32_t cp);
int host_ui_headless_mouse(HostUiHeadless *hb, int x, int y, int button, int down);

#ifdef __cplusplus
}
#endif

#endif /* SIMEARTH_HOST_UI_H */
