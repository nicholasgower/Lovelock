/*
 * input_assist.h - input for players who cannot hold keys or buttons, or press
 * them quickly (issue #63).  See docs/ACCESSIBILITY.md.
 *
 * The window code asks this module about each key and mouse button before the
 * game gets it.  The module only decides; it can hold a release back, ask for it
 * later, or add a click.  So the game sees ordinary presses, each with one
 * release.  With every option off, everything passes through unchanged.
 *
 * Nothing here knows about SDL, Win32 or guest memory.  Main thread only.
 */
#ifndef LOVELOCK_INPUT_ASSIST_H
#define LOVELOCK_INPUT_ASSIST_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct InputAssistConfig {  /* all 0: off */
    int sticky;                 /* modifiers stay down for the next key */
    int toggle_right;           /* right button: click to hold, click to let go */
    int drag_lock_ms;           /* left button stays down once held this long */
    int double_click_ms;        /* longest time between the two clicks */
    int repeat_rate;            /* repeats per second of a held key */
    int repeat_delay_ms;        /* before the first one */
} InputAssistConfig;

/* ---- modifiers ----------------------------------------------------------- */

enum { ASSIST_SHIFT = 1, ASSIST_CTRL = 2, ASSIST_ALT = 4 };
#define ASSIST_MODS 3           /* index 0..2 = Shift, Ctrl, Alt */

/* What a key is.  AltGr, Windows and lock keys do not stick, and do not use up a
 * modifier that waits for the next key. */
enum { ASSIST_KEY_OTHER = -1, ASSIST_KEY_IGNORED = -2 };

/* ---- mouse --------------------------------------------------------------- */

#define ASSIST_EDGES_MAX 6

typedef struct AssistEdge { int source, button, down; } AssistEdge;

typedef enum AssistNotice {
    ASSIST_NOTICE_NONE = 0,
    ASSIST_NOTICE_LEFT_HELD, ASSIST_NOTICE_RIGHT_HELD, ASSIST_NOTICE_LET_GO,
    ASSIST_NOTICE_NEXT_KEY, ASSIST_NOTICE_LOCKED, ASSIST_NOTICE_OFF
} AssistNotice;

typedef struct InputAssist {    /* zero-initialize */
    InputAssistConfig cfg;
    AssistNotice notice;        /* news for the player; the owner clears it */
    int notice_mod;             /* ASSIST_*, for the last three */

    int mod_state[ASSIST_MODS]; /* 0, 1 = for the next key, 2 = locked */
    int mod_keys[ASSIST_MODS];  /* physical keys down */
    int mod_used[ASSIST_MODS];  /* something else was pressed meanwhile */
    unsigned mod_release;       /* the owner has to let go of these */
    uint32_t mod_user;          /* the key that uses the waiting modifiers */

    int locked[2];              /* source + 1 that holds the button for good */
    unsigned held[2], swallow[2];   /* one bit per source */
    unsigned long down_ms[2];
    int click_valid, click_x, click_y;
    unsigned long click_ms;
    int late, late_up;          /* source + 1 of a press sent later; it is up again */
    unsigned long late_ms;

    uint32_t repeat_id;         /* the held key, 0 = none */
    uint16_t repeat_ax;
    unsigned long repeat_ms;    /* time of the next repeat */
} InputAssist;

/* Lets go of modifiers that an option no longer keeps.  Release the mouse
 * buttons with input_assist_mouse_off() first. */
void input_assist_config(InputAssist *a, const InputAssistConfig *cfg);
/* The owner has released everything itself: lost focus, or a page opened. */
void input_assist_reset(InputAssist *a);

/* A key goes down or up.  mod is 0..2 or ASSIST_KEY_*; id is the same for both and
 * not 0.  Returns 1 when the game must not get the event. */
int input_assist_key(InputAssist *a, int mod, uint32_t id, int down, int repeat);
/* Modifiers that are down only because of this module: ASSIST_*. */
unsigned input_assist_mods(const InputAssist *a);
/* Modifiers to release now, by the last key whose press input_assist_key() let
 * through.  It may be up already.  Asking clears them. */
unsigned input_assist_take_release(InputAssist *a);

/* A mouse button (0 left, 1 right) goes down or up at game pixel x, y.  source
 * tells devices apart (0..7).  can_double: the thing clicked last
 * reacts to a double-click.  Elsewhere the extra click could do harm.
 * Fills out with what the game gets, in order, and returns how many. */
int input_assist_button(InputAssist *a, int source, int button, int down,
                        int x, int y, int can_double, unsigned long now_ms,
                        AssistEdge out[ASSIST_EDGES_MAX]);
/* The press that input_assist_button() held back, once it is due.  Ask often. */
int input_assist_button_due(InputAssist *a, unsigned long now_ms,
                            AssistEdge out[ASSIST_EDGES_MAX]);
/* Hold a button without a finger on it, or let go. */
int input_assist_hold(InputAssist *a, int source, int button,
                      AssistEdge out[ASSIST_EDGES_MAX]);
/* Let go of every button held by this module, and send what it held back. */
int input_assist_mouse_off(InputAssist *a, AssistEdge out[ASSIST_EDGES_MAX]);

/* A key the game has got.  ax is its BIOS word, scan code in the high byte. */
void input_assist_repeat_down(InputAssist *a, uint32_t id, uint16_t ax,
                              unsigned long now_ms);
void input_assist_repeat_up(InputAssist *a, uint32_t id);
/* Returns 1 when the held key repeats now. */
int input_assist_repeat_due(InputAssist *a, unsigned long now_ms, uint16_t *ax);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_INPUT_ASSIST_H */
