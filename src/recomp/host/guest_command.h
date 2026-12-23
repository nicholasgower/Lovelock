/*
 * guest_command.h - run the game's own menu commands, and host functions that
 * call the game, when the game is ready for them (issue #28).  See docs/GUEST_UI.md, "Running a menu command from the host".
 *
 *     GuestCmdTicket t = guest_command_submit(GUEST_CMD_SAVE_PLANET,
 *                                             GUEST_CMD_NEEDS_PLANET, 2000);
 *     ...later, from any poll...
 *     GuestCmdReason why;
 *     switch (guest_command_state(t, &why)) { ... }
 *
 * Submitting only queues.  Commands are delivered one at a time, in order, when
 * the game's main loop is about to read its events and has nothing else to do,
 * so a dialog can never swallow one.  While a dialog, an event notice or a menu
 * is open, or before the main screen exists, commands stay PENDING.
 *
 * guest_command_submit_call() queues a host function in the same line, for work
 * that calls guest routines directly.  So "pause, then save" runs in that order.
 *
 * Submit, query and cancel are safe anywhere on the main thread, including
 * inside a shortcut handler: they never touch the guest.
 */
#ifndef LOVELOCK_GUEST_COMMAND_H
#define LOVELOCK_GUEST_COMMAND_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Command numbers of the original menus (docs/GUEST_UI.md section 6).  Any
 * other original number works too.  For the Speed menu always use these: the
 * host's extra rows shift its numbers, and delivery takes care of that. */
enum {
    GUEST_CMD_NEW_PLANET = 0x00,
    GUEST_CMD_LOAD_PLANET = 0x01,
    GUEST_CMD_SAVE_PLANET = 0x02,
    GUEST_CMD_SAVE_AS = 0x03,
    GUEST_CMD_SNAPSHOT = 0x05,
    GUEST_CMD_QUIT = 0x07,
    GUEST_CMD_SPEED_FAST = 0x50,
    GUEST_CMD_SPEED_MODERATE = 0x51,
    GUEST_CMD_SPEED_SLOW = 0x52,
    GUEST_CMD_SPEED_PAUSE = 0x53,
    GUEST_CMD_RELATIVE_DATE = 0x55,
    GUEST_CMD_ABSOLUTE_DATE = 0x56,
    /* The host's own Speed rows; not original numbers. */
    GUEST_CMD_SPEED_ULTRA_FAST = 0x100,
    GUEST_CMD_SPEED_UNCAPPED = 0x101
};

struct CPU;

/* Identifies one submitted command or call; 0 is never valid. */
typedef uint32_t GuestCmdTicket;

typedef enum GuestCmdState {
    GUEST_CMD_UNKNOWN = 0,  /* bad ticket, or finished long ago */
    GUEST_CMD_PENDING,      /* waiting for the main loop */
    GUEST_CMD_POSTED,       /* in the game's event queue */
    GUEST_CMD_DELIVERED,    /* the menu handler has it, or the call is running */
    GUEST_CMD_FINISHED,     /* back in the main loop; any dialogs are closed */
    GUEST_CMD_REJECTED      /* will not run; see GuestCmdReason */
} GuestCmdState;

typedef enum GuestCmdReason {
    GUEST_CMD_OK = 0,
    GUEST_CMD_NO_PLANET,    /* GUEST_CMD_NEEDS_PLANET, and none is loaded */
    GUEST_CMD_TIMED_OUT,    /* still pending after max_wait_ms */
    GUEST_CMD_CANCELLED,
    GUEST_CMD_LOST,         /* the game dropped the event */
    GUEST_CMD_CLOSED,       /* the game is exiting or restarting */
    GUEST_CMD_OTHER_PLANET, /* GUEST_CMD_NEEDS_PLANET, and one was loaded or
                             * started after submitting */
    GUEST_CMD_FAILED        /* FINISHED, but the call returned nonzero */
} GuestCmdReason;

/* For a menu command, FINISHED says that it has run, not that it worked: the
 * player may have cancelled a save dialog, and the game does not tell.  A call
 * reports its own success: FINISHED with GUEST_CMD_OK or GUEST_CMD_FAILED. */

/* For the planet there is now: rejected when there is none, or when another one is
 * loaded or started first, even from the same file.  To act on a planet that a
 * queued item loads, submit from inside that call or after it is FINISHED. */
#define GUEST_CMD_NEEDS_PLANET 0x01u
/* Ahead of everything queued without this flag. */
#define GUEST_CMD_FIRST 0x02u

/* The last place is only for GUEST_CMD_FIRST, so a full queue cannot keep a pause
 * from going ahead of it. */
#define GUEST_CMD_QUEUE_MAX 16

/* Queue a command.  max_wait_ms limits the time spent PENDING; 0 waits
 * forever.  Returns 0 when the queue is full or the number is not one a menu
 * can have. */
GuestCmdTicket guest_command_submit(unsigned command, unsigned flags,
                                    unsigned long max_wait_ms);

/* A host function run at the safe point.  Returns 0 for success.
 *
 * It may rely on:
 *  - the main loop being between simulation steps, about to read events: no
 *    menu, dialog, notice, drag, waiting event or due File command;
 *  - DS = DGROUP, DF clear, and SS:SP a guest stack it can push arguments on;
 *  - the planet from the time of submitting, if GUEST_CMD_NEEDS_PLANET was given;
 *  - every earlier item being FINISHED or REJECTED, its effects included;
 *  - no interrupt handler, input poll or other queued call being active;
 *  - DGROUP:10D4 being 1, as while the game runs a File command itself, so a
 *    dialog cannot re-enter the event loop and guest_ui_idle() is 0.  It is
 *    cleared afterwards.  DGROUP:1396 stays 0; a call that stands in for a File
 *    command and needs its number there sets and clears it.
 *
 * It may call guest routines, dialogs included, and take as long as they do;
 * input, timer and window keep running through the usual polls.  Guest registers
 * are restored afterwards, guest memory is not.  It may submit more items, which
 * run on later passes.  It must not assume which speed is set, or that it is
 * paused.  Quitting or restarting inside it does not return to it. */
typedef int (*GuestCmdCall)(void *user, struct CPU *cpu);

/* Queue a call; otherwise like guest_command_submit().  user must stay valid
 * until the ticket is FINISHED or REJECTED, so prefer static storage. */
GuestCmdTicket guest_command_submit_call(GuestCmdCall fn, void *user,
                                         unsigned flags,
                                         unsigned long max_wait_ms);
/* why may be NULL.  The newest GUEST_CMD_HISTORY tickets are remembered. */
#define GUEST_CMD_HISTORY 32
GuestCmdState guest_command_state(GuestCmdTicket t, GuestCmdReason *why);
/* Withdraw a PENDING command.  Returns 0, or -1 if it is too late. */
int guest_command_cancel(GuestCmdTicket t);

/* ---- driven by the runtime ---------------------------------------------- */

typedef struct GuestCmdPort {
    struct CPU *cpu;
    int planet_loaded;
    int idle;               /* see GuestCmdCall */
    /* Put the command in the game's event queue; returns the number its menu
     * handler will see. */
    uint8_t (*post)(struct CPU *cpu, unsigned command);
    /* Run fn(user, cpu) with the promised guest state; returns its result. */
    int (*call)(struct CPU *cpu, GuestCmdCall fn, void *user);
} GuestCmdPort;

/* The main loop is about to read events: settle the last item, start the next
 * one.  Does nothing inside a call. */
void guest_command_pump(const GuestCmdPort *port, unsigned long now_ms);
/* The menu handler was entered.  Returns the ticket if the command is ours, 0
 * if the player chose it. */
GuestCmdTicket guest_command_entered(uint8_t raw);
/* The game began to load or start a planet. */
void guest_command_planet_changed(void);
/* Reject what has waited too long; the main loop may not be running. */
void guest_command_expire(unsigned long now_ms);
/* Nonzero while anything still has to be posted, delivered or settled. */
int guest_command_busy(void);
/* The game is exiting or restarting: reject everything, now and from now on.
 * Queued calls are not run. */
void guest_command_close(void);
/* Back to the initial state; for tests. */
void guest_command_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_GUEST_COMMAND_H */
