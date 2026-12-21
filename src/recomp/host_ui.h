/*
 * host_ui.h - host-owned settings overlay (issue #4).
 *
 * A small, dependency-free host UI layer drawn over the guest framebuffer
 * (no SDL/Win32 headers needed here; main.c feeds it normalized input and
 * delegates backend-specific work through HostUiHost callbacks).  The same
 * state machine, renderer and prefs writer are exercised headlessly by
 * tools/host_ui_test.c / tools/host_ui_test.py.
 *
 * Default behavior is unchanged: the overlay is closed and nothing is drawn or
 * logged until the host hotkey (F9) or a scripted/headless test event opens it.
 */
#ifndef SIMEARTH_HOST_UI_H
#define SIMEARTH_HOST_UI_H

#include <stddef.h>
#include <stdint.h>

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

/* Normalized key events (main.c maps Win32/SDL2 keys to these). */
typedef enum HostUiKey {
    HOST_UI_KEY_NONE = 0,
    HOST_UI_KEY_UP,
    HOST_UI_KEY_DOWN,
    HOST_UI_KEY_LEFT,
    HOST_UI_KEY_RIGHT,
    HOST_UI_KEY_ENTER,
    HOST_UI_KEY_ESCAPE,
    HOST_UI_KEY_BACKSPACE,
    HOST_UI_KEY_DELETE,
    HOST_UI_KEY_TAB,
    HOST_UI_KEY_SPACE,
    HOST_UI_KEY_HOME,
    HOST_UI_KEY_END,
    HOST_UI_KEY_F9
} HostUiKey;

typedef enum HostUiEventResult {
    HOST_UI_EVENT_IGNORED = 0,
    HOST_UI_EVENT_HANDLED = 1,
    HOST_UI_EVENT_OPENED = 2,
    HOST_UI_EVENT_CLOSED = 4,
    HOST_UI_EVENT_CHANGED = 8,
    HOST_UI_EVENT_RESTART_REQUESTED = 16
} HostUiEventResult;

typedef struct HostUiRect {
    int x, y, w, h;
} HostUiRect;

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
    int open;
    int mode;                   /* HostUiMode */
    int selected;               /* 0 .. HOST_UI_ROW_COUNT-1 */
    int confirm_choice;         /* HOST_UI_CONFIRM_CANCEL/RESTART */
    int edit_setting;           /* setting being text-edited */
    char edit_buf[1024];
    size_t edit_len;
    int mouse_x, mouse_y, hover_row;
    int frame_w, frame_h;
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

/* Input events.  Key/mouse handlers return a HOST_UI_EVENT_* bitmask.
 * host_ui_mouse_button() only acts on button==0 and down!=0; all events are
 * reported handled while the overlay is open so backends can swallow them. */
int host_ui_key_event(HostUi *ui, HostUiKey key);
int host_ui_char_event(HostUi *ui, uint32_t cp);
int host_ui_mouse_move(HostUi *ui, int x, int y);
int host_ui_mouse_button(HostUi *ui, int x, int y, int button, int down);
void host_ui_set_frame_size(HostUi *ui, int w, int h);

/* Hit-test helpers shared by the renderer and the headless test backend. */
int host_ui_row_rect(const HostUi *ui, int row, HostUiRect *out);
int host_ui_confirm_button_rect(const HostUi *ui, int which, HostUiRect *out);
int host_ui_edit_button_rect(const HostUi *ui, int which, HostUiRect *out);

/* Draw the overlay over a top-down RGB24 guest frame.  Updates ui->frame_w/h,
 * returns 1 when open and drawn, 0 when closed/untouched. */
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
