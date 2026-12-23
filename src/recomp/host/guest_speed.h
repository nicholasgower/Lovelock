/*
 * guest_speed.h - who wants the simulation paused, and how fast it should run
 * (issue #28).  See docs/MENU_SPEED.md, "Speed control from the host".
 *
 * This keeps what is wanted; the game keeps what is.  When they differ, the
 * matching Speed menu command is submitted through guest_command.h.  Nothing
 * here writes guest memory.  What the player picks in the Speed menu is always
 * taken over as the new wish.
 *
 * Priority: a host pause (any owner but USER), then turbo, then the player's
 * own pause, then the running speed.  So turbo works from Pause and returns to
 * it.  A host pause ends turbo, and turbo cannot start under one.
 *
 * A pause runs before work already queued in guest_command.h, and a resume after
 * it.  Loading a planet, by the player or a queued call, changes nothing here:
 * the game keeps its speed and pause, and so do the owners.
 *
 * Every function here is safe inside a shortcut handler.  Main thread only.
 */
#ifndef LOVELOCK_GUEST_SPEED_H
#define LOVELOCK_GUEST_SPEED_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Reasons to pause.  Each owner holds and releases only its own; the game
 * resumes, at the speed it had, when none is left. */
typedef enum GuestPauseOwner {
    GUEST_PAUSE_USER = 0,   /* the pause shortcut or Speed -> Pause */
    GUEST_PAUSE_OVERLAY,    /* a host page is open */
    GUEST_PAUSE_FOCUS,      /* the window lost focus */
    GUEST_PAUSE_MINIMIZE,
    GUEST_PAUSE_OWNERS
} GuestPauseOwner;

/* Holding twice or releasing twice is harmless.  A pause held before a planet
 * is loaded applies once there is one. */
void guest_speed_pause(GuestPauseOwner owner, int hold);
int guest_speed_pause_held(GuestPauseOwner owner);

/* What the shortcuts do.  They give up with a notice if the game cannot take
 * them within GUEST_SPEED_WAIT_MS, so an old key press never acts late. */
#define GUEST_SPEED_WAIT_MS 1500ul
void guest_speed_toggle_pause(unsigned long now_ms);
/* +1 faster, -1 slower: Slow, Moderate, Fast, Ultra Fast, Uncapped.  While
 * paused this sets the speed used after resuming. */
void guest_speed_step(int dir, unsigned long now_ms);
/* Uncapped while on.  Turning it off restores the speed or pause from before.
 * Any pause, or picking a speed in the menu, ends it early. */
void guest_speed_turbo(int on, unsigned long now_ms);
/* Nonzero from the key press until turbo ends for any reason. */
int guest_speed_turbo_on(void);

/* ---- feedback ----------------------------------------------------------- */

typedef enum GuestSpeedNoticeKind {
    GUEST_SPEED_NOTICE_NONE = 0,
    GUEST_SPEED_NOTICE_SPEED,       /* running at speed */
    GUEST_SPEED_NOTICE_PAUSED,      /* speed = the one used after resuming */
    GUEST_SPEED_NOTICE_TURBO,       /* true while guest_speed_turbo_on() */
    GUEST_SPEED_NOTICE_NO_PLANET,
    GUEST_SPEED_NOTICE_BUSY,        /* a game dialog is in the way */
    GUEST_SPEED_NOTICE_HELD         /* only the host still pauses; speed = the one
                                     * used after that */
} GuestSpeedNoticeKind;

typedef struct GuestSpeedNotice {
    GuestSpeedNoticeKind kind;
    uint16_t speed;                 /* GUEST_SPEED_* (guest_state.h) */
} GuestSpeedNotice;

/* The result of the last shortcut, once, after the game has carried it out.
 * Returns 0 if there is nothing new. */
int guest_speed_take_notice(GuestSpeedNotice *out);

/* ---- driven by the runtime ---------------------------------------------- */

/* Main loop, before guest_command_pump().  mode is GUEST_SPEED_*, with
 * GUEST_SPEED_PAUSE whenever the game is paused. */
void guest_speed_tick(int planet_loaded, uint16_t mode);
/* The player chose this speed in the game's menu. */
void guest_speed_picked(uint16_t mode);
/* Any time: give up on shortcuts the game cannot take. */
void guest_speed_expire(int planet_loaded, unsigned long now_ms);
/* Nonzero while a shortcut waits for an answer or a notice is ready. */
int guest_speed_busy(void);
void guest_speed_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_GUEST_SPEED_H */
