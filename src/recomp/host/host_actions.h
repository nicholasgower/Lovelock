/*
 * host_actions.h - host shortcuts: action registry, dispatch, rebinding and
 * profiles (issue #47).  See docs/QOL.md, "Host shortcuts".
 *
 * A feature describes its shortcut once and registers it at startup:
 *
 *     static void pause_press(void *user) { ... }
 *     static const HostActionDef g_pause = {
 *         .id = "pause", .label = "Pause or resume", .def = "Pause",
 *         .press = pause_press,
 *     };
 *     host_action_register(&g_pause, err, sizeof err);
 *
 * Both window backends feed every key to host_actions_key(), which runs before
 * the guest --keymap.  A key it takes never reaches the game.  Scripted guest
 * input (SIMEARTH_KEYS) does not pass through here.
 *
 * Nothing here knows about SDL, Win32 or guest memory.  Main thread only.
 */
#ifndef LOVELOCK_HOST_ACTIONS_H
#define LOVELOCK_HOST_ACTIONS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct KeyMap;                  /* keymap.h */

/* ---- bindings ----------------------------------------------------------- */

typedef enum HostBindKind {
    HOST_BIND_NONE = 0,
    HOST_BIND_KEY,              /* code = HOST_KEY_*, mods = HOST_UI_MOD_* */
    HOST_BIND_PAD,              /* code = HOST_PAD_* (host_gamepad.h) */
    HOST_BIND_MOUSE             /* code = HOST_MOUSE_* */
} HostBindKind;

typedef struct HostBinding {
    uint8_t kind;               /* HostBindKind */
    uint8_t mods;
    uint16_t code;              /* meaning depends on kind */
} HostBinding;

/* A physical key: its PC set-1 scan code, plus HOST_KEY_EXT for the keys that
 * send an E0 prefix (arrows, right Ctrl, ...).  Keypad Enter counts as Enter.
 * Letters and punctuation are named by US position, as in --keymap files. */
#define HOST_KEY_EXT    0x100u
#define HOST_KEY_ESC    0x01u
#define HOST_KEY_ENTER  0x1Cu
#define HOST_KEY_CAPS   0x3Au
#define HOST_KEY_F9     0x43u
#define HOST_KEY_PAUSE  (HOST_KEY_EXT | 0x46u)

/* Mouse buttons.  The left and right one belong to the game and the pages, so there
 * is no binding for them. */
enum { HOST_MOUSE_MIDDLE = 2, HOST_MOUSE_BACK, HOST_MOUSE_FORWARD };

uint16_t host_key_f(int n);                 /* F1..F24 */
uint16_t host_key_from_hid(unsigned usage); /* SDL_Scancode; 0 = unknown */
HostBinding host_bind_key(uint16_t code, unsigned mods);
HostBinding host_bind_pad(int button);      /* HOST_PAD_* */
HostBinding host_bind_mouse(int button);    /* HOST_MOUSE_*; others give NONE */
int host_binding_equal(HostBinding a, HostBinding b);
/* Would this press type a character? */
int host_binding_types(HostBinding b);

/* "Ctrl+Shift+F12", "Mouse:Middle" or "Pad:Start"; "none" when unbound.  This is the saved
 * form. */
const char *host_binding_text(HostBinding b, char *buf, size_t bufsz);
/* The same, with the character the current keyboard layout prints. */
const char *host_binding_label(HostBinding b, char *buf, size_t bufsz);
/* Returns 0, or -1 for unknown text. */
int host_binding_parse(const char *text, HostBinding *out);

/* ---- registry ----------------------------------------------------------- */

#define HOST_ACTIONS_MAX 48
/* Bindings per action: two keys or mouse buttons, then one gamepad button.  Each kind of device
 * has its own slots, so a button never uses up a key.  In the file and in
 * HostActionDef.def everything but a key carries a prefix, "Pad:Start"; a build
 * that does not know a prefix skips the binding and keeps it when saving. */
#define HOST_ACTION_KEY_SLOTS 2
#define HOST_ACTION_PAD_SLOT 2
#define HOST_ACTION_SLOTS 3

/* The action that opens the F9 menu.  Ctrl+Shift+F9 always triggers
 * it and cannot be assigned to anything else. */
#define HOST_ACTION_OVERLAY "overlay"

typedef struct HostActionDef {
    const char *id;             /* unique and permanent: [a-z0-9_], saved */
    const char *label;          /* English; shown through host_text() */
    const char *def;            /* "F11, Alt+Enter, Pad:Y"; "" = unbound */
    /* Runs inside the input pump, which can be anywhere in the middle of guest
     * code.  Only set a request and act on it at a safe point; never call guest
     * code, change guest memory or block.  The same goes for release. */
    void (*press)(void *user);
    /* Optional.  Called exactly once per press: when the key goes up, or
     * earlier if the window loses focus or an overlay or dialog opens.  With
     * both shortcuts of an action held, press runs for the first key down and
     * release for the last key up. */
    void (*release)(void *user);
    void *user;
    /* Only for the shortcuts of 0.6.0, which always came before --keymap.  Leave
     * it 0 in new actions: a default on a key that the player's --keymap changes
     * is then left out, so that updating Lovelock does not take the key away.
     * Assigning the key still works. */
    int overrides_keymap;
} HostActionDef;

typedef struct HostActionsEnv {     /* every member is optional */
    /* The guest's hotkey_lookup_table and the --keymap in use, for warnings. */
    const uint8_t *guest_hotkeys;
    size_t guest_hotkey_n;
    /* The guest's menu_key_table: up to guest_menu_key_n pairs of words. */
    const uint8_t *guest_menu_keys;
    size_t guest_menu_key_n;
    const struct KeyMap *keymap;
    /* Character printed on a key in the current layout; 0 = unknown. */
    uint32_t (*key_char)(uint16_t code);
    void (*log)(const char *line);
} HostActionsEnv;

/* Entries of hotkey_lookup_table that the guest's handler can match. */
#define HOST_GUEST_HOTKEYS 18
/* Entries of menu_key_table before its zero. */
#define HOST_GUEST_MENU_KEYS 31

/* Forget everything and start over. */
void host_actions_init(const HostActionsEnv *env);
/* def must outlive the registry.  Returns the action's index, or -1 with a
 * message in err (may be NULL): bad or duplicate id, invalid default, default
 * already used by another action, or no room.  Logs a default that is a key of
 * the game; playtests fail on that. */
int host_action_register(const HostActionDef *def, char *err, size_t errsz);

int host_action_count(void);
const HostActionDef *host_action(int index);    /* NULL if out of range */
int host_action_find(const char *id);           /* -1 if none */
const char *host_action_label(int index);
HostBinding host_action_binding(int index, int slot);
/* All bindings of an action: "F11, Alt+Enter" or "none". */
const char *host_action_text(int index, char *buf, size_t bufsz);
int host_action_is_default(int index);

/* ---- dispatch ----------------------------------------------------------- */

/* Feed a key, mouse button or gamepad button press or release, modifiers included.  b.mods holds the modifiers
 * down at that moment.  Returns 1 when nobody else may see the event. */
int host_actions_key(HostBinding b, int down, int repeat);
/* Release every held action and stop a running capture.  Call on focus loss
 * and whenever an overlay or dialog takes the keyboard. */
void host_actions_release_all(void);
/* Which action a press would trigger, -1 if none.  An exact match wins.  F9,
 * F11 and up, and Enter also match with extra modifiers held: Shift+F11 is
 * F11. */
int host_actions_match(HostBinding b);

/* ---- rebinding ---------------------------------------------------------- */

typedef enum HostConflict {
    HOST_CONFLICT_NONE = 0,
    HOST_CONFLICT_GUEST_KEY,    /* the game reads this key as text or in menus */
    HOST_CONFLICT_GUEST_HOTKEY, /* it is in the game's own hotkey table */
    HOST_CONFLICT_ACTION,       /* another host action has it */
    HOST_CONFLICT_REFUSED       /* reserved or unusable */
} HostConflict;

/* What binding b to action would run into.  *other gets the other action's
 * index or -1, msg a sentence for the user; both may be NULL. */
HostConflict host_action_check(int action, HostBinding b, int *other,
                               char *msg, size_t msgsz);

/* Changes take effect at once and are saved if a file is loaded.  They return
 * 0, or -1 with a message in err and nothing changed. */

/* Takes b away from an action that has it.  HOST_BIND_NONE clears the slot.
 * b must be of the slot's kind. */
int host_action_assign(int action, int slot, HostBinding b,
                       char *err, size_t errsz);
/* Back to the defaults.  Returns 1 with a message if a default stays with
 * another action that is now using it. */
int host_action_reset(int action, char *err, size_t errsz);
int host_actions_reset_all(char *err, size_t errsz);

typedef enum HostCaptureState {
    HOST_CAPTURE_OFF = 0,
    HOST_CAPTURE_LISTEN,        /* waiting for the new shortcut */
    HOST_CAPTURE_ASK            /* it conflicts: Enter or A keeps it, Esc or B
                                   cancels */
} HostCaptureState;

typedef struct HostCapture {
    HostCaptureState state;
    int action, slot;
    unsigned mods;              /* held so far, for display */
    HostBinding pending;        /* ASK */
    HostConflict conflict;      /* ASK */
    int saved;                  /* the last capture changed the binding */
    int error;                  /* message is an error */
    char message[200];          /* stays after the capture ends */
} HostCapture;

/* While a capture runs, host_actions_key() takes every key and button.  A key
 * slot takes only keys, and the gamepad slot only buttons.  Nothing changes
 * until it succeeds, so cancelling keeps the old binding. */
int host_capture_start(int action, int slot);   /* 0, or -1 */
void host_capture_accept(void);
void host_capture_cancel(void);
const HostCapture *host_capture(void);

/* ---- profiles ----------------------------------------------------------- */

#define HOST_PROFILES_MAX 8
#define HOST_PROFILE_NAME_MAX 24
#define HOST_PROFILE_DEFAULT "default"      /* always exists */
#define HOST_SHORTCUTS_VERSION 1

/* Read the shortcuts file and save later changes to it; a missing file is
 * fine.  Call after registering the actions.  Returns 0; 1 if some entries were
 * skipped; -1 if the file is unusable and the defaults apply.  err explains 1
 * and -1.  An unusable file is kept as <path>.bad when a change is saved. */
int host_profiles_load(const char *path, char *err, size_t errsz);
int host_profile_count(void);
const char *host_profile_name(int index);       /* NULL if out of range */
int host_profile_active(void);
int host_profile_select(int index, char *err, size_t errsz);
/* Copy the active profile under a new name and select it. */
int host_profile_create(const char *name, char *err, size_t errsz);
int host_profile_delete(int index, char *err, size_t errsz);

/* A profile from outside, such as an extension pack.  Its actions must exist, and
 * its shortcuts must be usable, different from each other and no keys of the game,
 * because nobody is asked about them one by one. */
typedef struct HostShortcut { const char *id, *keys; } HostShortcut;
/* 0, or -1 with a message in err; *at gets the entry it is about, or -1. */
int host_profile_check(const char *name, const HostShortcut *list, int n, int *at,
                       char *err, size_t errsz);
/* Check, add it as a profile of the player's own and select it.  Actions that list
 * does not name get their defaults.  Returns 1 if there is a profile of that name:
 * it is selected and otherwise left alone. */
int host_profile_add(const char *name, const HostShortcut *list, int n,
                     char *err, size_t errsz);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_HOST_ACTIONS_H */
