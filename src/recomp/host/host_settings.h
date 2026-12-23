/*
 * host_settings.h - the table of host settings (issue #41).
 *
 * One HostSetting row in host_settings.c describes a setting completely.  The
 * prefs parser and generated prefs file, command line, environment, precedence
 * (command line > environment > prefs > default), --help, the restore list used
 * by Restart game, and the F9 overlay all read it.  To add a setting, see
 * docs/ADDING_FEATURES.md section 4.1.
 *
 * Nothing here knows about SDL, Win32 or the guest.
 */
#ifndef LOVELOCK_HOST_SETTINGS_H
#define LOVELOCK_HOST_SETTINGS_H

#include <stddef.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Also the row order inside each overlay tab, --help section and the generated
 * prefs file. */
typedef enum HostUiSettingId {
    HOST_UI_SET_SCALE = 0,
    HOST_UI_SET_FULLSCREEN,
    HOST_UI_SET_REMEMBER_WINDOW,
    HOST_UI_SET_DISPLAY_FILTER,
    HOST_UI_SET_DISPLAY_ASPECT,
    HOST_UI_SET_DISPLAY_SCALING,
    HOST_UI_SET_PALETTE,
    HOST_UI_SET_CRT_SCANLINES,
    HOST_UI_SET_CRT_MASK,
    HOST_UI_SET_CRT_SOFTNESS,
    HOST_UI_SET_CRT_CURVATURE,
    HOST_UI_SET_CRT_VIGNETTE,
    HOST_UI_SET_BRIGHTNESS,
    HOST_UI_SET_GAMMA,
    HOST_UI_SET_REDUCE_MOTION,
    HOST_UI_SET_DEVICE_VOLUMES, /* hidden; before all that can reopen the sound
                                   device, so a reset does not use them again */
    HOST_UI_SET_VOLUME,
    HOST_UI_SET_MUTE,
    HOST_UI_SET_MUTE_MINIMIZED,
    HOST_UI_SET_SPEECH,
    HOST_UI_SET_SPEECH_RATE,
    HOST_UI_SET_AUDIO_DEVICE,
    HOST_UI_SET_AUDIO_LATENCY,
    HOST_UI_SET_SAVE_BACKUPS,
    HOST_UI_SET_BACKUP_KEEP,
    HOST_UI_SET_BACKUP_DAYS,
    HOST_UI_SET_BACKUP_MAX_MB,
    HOST_UI_SET_AUTOSAVE,
    HOST_UI_SET_AUTOSAVE_MINUTES,
    HOST_UI_SET_AUTOSAVE_YEARS,
    HOST_UI_SET_AUTOSAVE_QUIT,
    HOST_UI_SET_AUTOSAVE_SLOTS,
    HOST_UI_SET_SAVE_RECOVERY,
    HOST_UI_SET_SAVE_DIR,
    HOST_UI_SET_OPEN_FILES,
    HOST_UI_SET_RECENT_FILES,
    HOST_UI_SET_START_WITH,     /* HOST_START_* */
    HOST_UI_SET_SOUND,
    HOST_UI_SET_GAIN_SPEAKER,
    HOST_UI_SET_GAIN_ADLIB,
    HOST_UI_SET_GAIN_COVOX,
    HOST_UI_SET_GAIN_TANDY,
    HOST_UI_SET_BALANCE,
    HOST_UI_SET_MONO,
    HOST_UI_SET_LIMITER,
    HOST_UI_SET_SPEAKER_TONE,
    HOST_UI_SET_SPEAKER_CUTOFF,
    HOST_UI_SET_SUBSTITUTE_RESOURCES,
    HOST_UI_SET_ENHANCE,
    HOST_UI_SET_MAP_INSPECTOR,
    HOST_UI_SET_PAUSE_WHILE_OPEN,
    HOST_UI_SET_PAUSE_UNFOCUSED,
    HOST_UI_SET_PAUSE_MINIMIZED,
    HOST_UI_SET_MAP_UNDO,
    HOST_UI_SET_EVENT_LOG,
    HOST_UI_SET_EVENT_TOAST,
    HOST_UI_SET_CHECKLIST,
    HOST_UI_SET_SCREEN_CARDS,
    HOST_UI_SET_GOALS,
    HOST_UI_SET_GUIDE_SEEN,     /* hidden */
    HOST_UI_SET_EXTENSIONS,     /* hidden */
    HOST_UI_SET_SCREENSHOT_FORMAT,
    HOST_UI_SET_UI_CONTRAST,
    HOST_UI_SET_UI_TEXT_SIZE,
    HOST_UI_SET_LANGUAGE,
    HOST_UI_SET_GAME_DIR,
    HOST_UI_SET_EXE,
    HOST_UI_SET_MOUSE_WHEEL,
    HOST_UI_SET_POINTER_SPEED,
    HOST_UI_SET_POINTER_ACCELERATION,
    HOST_UI_SET_POINTER_HALO,
    HOST_UI_SET_POINTER_SIZE,
    HOST_UI_SET_GAMEPAD,
    HOST_UI_SET_GAMEPAD_SPEED,
    HOST_UI_SET_GAMEPAD_DEADZONE,
    HOST_UI_SET_STICKY_MODIFIERS,
    HOST_UI_SET_TOGGLE_RIGHT_CLICK,
    HOST_UI_SET_DRAG_LOCK,
    HOST_UI_SET_DOUBLE_CLICK,
    HOST_UI_SET_KEY_REPEAT,
    HOST_UI_SET_KEY_REPEAT_DELAY,
    HOST_UI_SET_KEYMAP,
    HOST_UI_SET_WINDOW_STATE,   /* hidden; last, so a reset clears it after
                                   the settings that resize the window */
    HOST_UI_SET_COUNT
} HostUiSettingId;

/* Choices of start_with. */
enum { HOST_START_TITLE = 0, HOST_START_LAST, HOST_START_RECENT };

/* Where a value came from, lowest to highest precedence. */
typedef enum HostUiSource {
    HOST_UI_SRC_DEFAULT = 0,
    HOST_UI_SRC_PREFS,
    HOST_UI_SRC_ENV,
    HOST_UI_SRC_CLI
} HostUiSource;

typedef enum HostSettingTab {
    HOST_TAB_DISPLAY = 0,
    HOST_TAB_AUDIO,
    HOST_TAB_INPUT,
    HOST_TAB_SAVES,
    HOST_TAB_ENHANCEMENTS,
    HOST_TAB_ADVANCED,
    HOST_TAB_PICTURE,
    HOST_TAB_COUNT
} HostSettingTab;

typedef enum HostSettingType {
    HOST_TYPE_BOOL = 0,
    HOST_TYPE_ENUM,
    HOST_TYPE_INT,
    HOST_TYPE_LIST,     /* comma-separated names; empty is saved as empty_text */
    HOST_TYPE_PATH      /* file, folder or device; empty removes the prefs key */
} HostSettingType;

/* How the environment variable is read. */
typedef enum HostEnvRule {
    HOST_ENV_STRICT = 0,    /* same syntax as elsewhere, else exit 2 */
    HOST_ENV_NUMBER,        /* a number, clamped to the range; junk = default */
    HOST_ENV_WORD           /* 0/false/no/off is off, anything else is on */
} HostEnvRule;

typedef enum HostHelpSection {
    HOST_HELP_GAME = 0,
    HOST_HELP_WINDOW,
    HOST_HELP_AUDIO_SAVE,
    HOST_HELP_RESOURCES,
    HOST_HELP_ENHANCE,
    HOST_HELP_COUNT
} HostHelpSection;

/* HostSetting.flags */
#define HOST_SET_EXPORT     0x01u   /* runtime reads .env: write the value back */
#define HOST_SET_ENV_EMPTY  0x02u   /* an empty variable counts as set */
#define HOST_SET_CLI_EMPTY  0x04u   /* main() reports an empty option value */
#define HOST_SET_SAFE_KEEP  0x08u   /* safe mode still uses the user's value */
#define HOST_SET_HIDDEN     0x10u   /* data Lovelock saves by itself: accepted in
                                       the prefs file and cleared by a reset,
                                       but no overlay row, option or --help */

typedef struct HostChoice {
    const char *name;           /* canonical, shown and saved */
    const char *aliases;        /* other accepted words, space separated */
} HostChoice;

typedef struct HostSettingValue {
    int i;                      /* bool 0/1, choice index or integer */
    const char *text;           /* lists and paths, else NULL */
    HostUiSource source;        /* DEFAULT = nothing given at this level */
} HostSettingValue;

typedef struct HostSetting HostSetting;

struct HostSetting {
    const char *key;            /* prefs key; '-' is accepted for '_' */
    const char *key_alias;      /* another accepted key, or NULL */
    const char *label;          /* overlay row */
    const char *help;           /* overlay description */
    HostSettingTab tab;
    HostSettingType type;
    int restart_required;       /* 0 = apply is called on every change */
    const char *def;            /* default value */
    const char *safe;           /* --safe-mode value; NULL = def */
    const HostChoice *choices;  /* HOST_TYPE_ENUM, ends with a NULL name */
    int min, max, step;         /* HOST_TYPE_INT */
    size_t max_text;            /* HOST_TYPE_LIST: buffer size of its user */
    const char *empty_text;     /* shown for an empty list or path */
    unsigned flags;             /* HOST_SET_* */

    const char *env;            /* environment variable, or NULL */
    HostEnvRule env_rule;

    const char *cli_value;      /* option taking a value, or NULL */
    const char *cli_needs;      /* "a value", "a file argument", ... */
    const char *cli_on, *cli_off;   /* options without a value, or NULL */

    HostHelpSection section;
    const char *usage;          /* --help lines */
    const char *prefs_line;     /* line(s) in the generated prefs file */

    /* Optional extra check; returns 0, or -1 with a message in err.  Lists are
     * checked wherever they are read, paths only when saved from the overlay
     * (boot reports a bad path itself).  text is NULL when the overlay is about
     * to go back to the default. */
    int (*validate)(const char *text, char *err, size_t errsz);
    /* Make a live setting take effect.  Leave NULL if exporting .env is
     * enough.  Returns 0, or -1 with a message in err. */
    int (*apply)(const HostSettingValue *v, char *err, size_t errsz);
};

/* Callbacks named in the table.  src/main.c defines them, except autosave.c and save_retention.c theirs; game-free tests
 * define them all through tools/host_tests/settings_stubs.h. */
#define HOST_SETTING_APPLY_LIST(X) \
    X(host_apply_scale) \
    X(host_apply_fullscreen) \
    X(host_apply_remember_window) \
    X(host_apply_display_filter) \
    X(host_apply_display_aspect) \
    X(host_apply_display_scaling) \
    X(host_apply_palette) \
    X(host_apply_crt_scanlines) \
    X(host_apply_crt_mask) \
    X(host_apply_crt_softness) \
    X(host_apply_crt_curvature) \
    X(host_apply_crt_vignette) \
    X(host_apply_brightness) \
    X(host_apply_gamma) \
    X(host_apply_reduce_motion) \
    X(host_apply_volume) \
    X(host_apply_mute) \
    X(host_apply_mute_minimized) \
    X(host_apply_audio_device) \
    X(host_apply_audio_latency) \
    X(host_apply_gain_speaker) \
    X(host_apply_gain_adlib) \
    X(host_apply_gain_covox) \
    X(host_apply_gain_tandy) \
    X(host_apply_balance) \
    X(host_apply_mono) \
    X(host_apply_limiter) \
    X(host_apply_speaker_tone) \
    X(host_apply_speaker_cutoff) \
    X(host_apply_screenshot_format) \
    X(host_apply_ui_contrast) \
    X(host_apply_ui_text_size) \
    X(host_apply_language) \
    X(host_apply_mouse_wheel) \
    X(host_apply_pointer_speed) \
    X(host_apply_pointer_acceleration) \
    X(host_apply_pointer_halo) \
    X(host_apply_pointer_size) \
    X(host_apply_gamepad) \
    X(host_apply_gamepad_speed) \
    X(host_apply_gamepad_deadzone) \
    X(host_apply_sticky_modifiers) \
    X(host_apply_toggle_right_click) \
    X(host_apply_drag_lock) \
    X(host_apply_double_click) \
    X(host_apply_key_repeat) \
    X(host_apply_key_repeat_delay) \
    X(host_apply_map_inspector) \
    X(host_apply_device_volumes) \
    X(host_apply_pause_while_open) \
    X(host_apply_pause_unfocused) \
    X(host_apply_pause_minimized) \
    X(host_apply_open_files) \
    X(host_apply_recent_files) \
    X(host_apply_map_undo) \
    X(host_apply_event_log) \
    X(host_apply_event_toast) \
    X(host_apply_speech) \
    X(host_apply_speech_rate) \
    X(host_apply_backup_keep) \
    X(host_apply_backup_days) \
    X(host_apply_backup_max_mb) \
    X(host_apply_checklist) \
    X(host_apply_screen_cards) \
    X(host_apply_goals) \
    X(host_apply_guide_seen) \
    X(host_apply_autosave) \
    X(host_apply_autosave_minutes) \
    X(host_apply_autosave_years) \
    X(host_apply_autosave_quit) \
    X(host_apply_autosave_slots) \
    X(host_apply_save_recovery) \
    X(host_apply_extensions) \
    X(host_apply_window_state)
#define HOST_SETTING_VALIDATE_LIST(X) \
    X(host_validate_enhance) \
    X(host_validate_game_dir) \
    X(host_validate_save_dir) \
    X(host_validate_exe) \
    X(host_validate_keymap)

#define HOST_DECLARE_APPLY(name) \
    int name(const HostSettingValue *v, char *err, size_t errsz);
#define HOST_DECLARE_VALIDATE(name) \
    int name(const char *text, char *err, size_t errsz);
HOST_SETTING_APPLY_LIST(HOST_DECLARE_APPLY)
HOST_SETTING_VALIDATE_LIST(HOST_DECLARE_VALIDATE)

/* ---- table access and values -------------------------------------------- */

const HostSetting *host_setting(int id);        /* NULL if out of range */
/* The setting a prefs key names, ignoring case; -1 if none. */
int host_setting_find(const char *key);
/* Stable name of a tab ("audio") and its English label. */
const char *host_tab_name(int tab);
const char *host_tab_label(int tab);

/* Strict parse of a bool, choice or integer; -1 if invalid.  Text types always
 * succeed and leave *i alone. */
int host_setting_parse(const HostSetting *s, const char *text, int *i);
/* The text to save for a value: "true", "fit", "70", a path, ... */
const char *host_setting_format(const HostSetting *s, int i, const char *text,
                                char *buf, size_t bufsz);
int host_choice_count(const HostSetting *s);
const char *host_ui_source_name(HostUiSource src);

/* ---- startup: read every source, then merge ------------------------------ */

typedef struct HostSettings {
    HostSettingValue cli[HOST_UI_SET_COUNT];
    HostSettingValue prefs[HOST_UI_SET_COUNT];
    HostSettingValue value[HOST_UI_SET_COUNT];  /* after host_settings_resolve */
    int export_env[HOST_UI_SET_COUNT];
    int saved[HOST_UI_SET_COUNT];       /* the prefs file names this key */
    /* --safe-mode, set before host_settings_load_prefs().  The prefs file and
     * environment then count only for HOST_SET_SAFE_KEEP rows, and errors in
     * the file are counted instead of fatal. */
    int safe_mode;
    int prefs_problems;
    char prefs_text[HOST_UI_SET_COUNT][1024];
    char problem[1400];         /* first error printed for the prefs file or
                                 * environment, without newline; "" = none */
} HostSettings;         /* zero-initialize */

/* 1 if arg is an option whose value is the next argument. */
int host_settings_arg_takes_value(const char *arg);
/* Match "--name" or "--name=value" (*inline_val, else NULL). */
int host_opt_match(const char *arg, const char *name, const char **inline_val);
/* Parse argv[*i], advancing *i past a separate value.  Returns 1 if it was a
 * setting, 0 if not, -1 after printing an error. */
int host_settings_parse_arg(HostSettings *hs, int argc, char **argv, int *i);
/* Returns 0 (also for a missing file), or -1 after printing an error.  In safe
 * mode it always returns 0 and prints only the first problem. */
int host_settings_load_prefs(HostSettings *hs, const char *path);
/* Fill value[] by precedence.  -1 after printing an error. */
int host_settings_resolve(HostSettings *hs);
/* Hand HOST_SET_EXPORT values to the runtime.  An existing variable changes
 * only for a command line option.  -1 after printing an error. */
int host_settings_export_env(const HostSettings *hs);

void host_settings_print_help(FILE *out, const char *version);
void host_settings_write_default_prefs(FILE *out);

/* ---- while running ------------------------------------------------------- */

/* Apply a live change: calls .apply, then exports .env. */
int host_setting_apply(const HostSetting *s, const HostSettingValue *v,
                       char *err, size_t errsz);

/* Remember the variables this process may export, and put them back before
 * Restart game starts the child: otherwise the child would see them as set by
 * the user, which locks the setting. */
void host_settings_save_env(void);
void host_settings_restore_env(void);
/* NULL unsets. */
int host_env_set(const char *name, const char *value);

/* ---- prefs file writer --------------------------------------------------- */

/* Update one `key = value` entry in the host prefs file, preserving comments,
 * blank lines, unrelated keys and all other lines.  Replaces active duplicate
 * occurrences (first occurrence position wins) or appends a new line.  Never
 * touches SIMEARTH.CFG or the game directory (the caller supplies the path).
 * Returns 0 on success, -1 with a message in err on failure. */
int host_prefs_update_file(const char *path, const char *key, const char *value,
                           char *err, size_t errsz);
/* Every function that writes the file replaces it in one step where the file
 * system allows it, so a failed write leaves the old one intact. */
int host_prefs_create_default(const char *path, char *err, size_t errsz);
int host_prefs_remove_key(const char *path, const char *key,
                          char *err, size_t errsz);
/* Turn every line that would stop a normal start into a comment.  Returns how
 * many there were (0 leaves the file untouched), or -1 with a message in err. */
int host_prefs_repair(const char *path, char *err, size_t errsz);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_HOST_SETTINGS_H */
