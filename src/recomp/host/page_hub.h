/*
 * page_hub.h - the menu that F9 opens (issue #25): back to the game, pause,
 * save, load, settings, guide pages, restart and quit.
 *
 * Every entry is one row of the table in page_hub.c, and most need nothing else.
 * The hub does no work of its own: it opens other pages, or has the game run its
 * own menu commands (guest_command.h).
 */
#ifndef LOVELOCK_PAGE_HUB_H
#define LOVELOCK_PAGE_HUB_H

#include "guest_state.h"
#include "host_pages.h"

#ifdef __cplusplus
extern "C" {
#endif

struct CPU;

#define HOST_PAGE_HUB "hub"

typedef struct HostHubHost {
    void *user;
    /* The game as it is now. */
    void (*state)(void *user, GuestState *out);
    /* Let the player choose a planet file and load it.  Runs at the safe point of
     * guest_command_submit_call() with every page closed.  Returns NULL, or what
     * to tell the player; the hub then opens again and shows it. */
    const char *(*load)(void *user, struct CPU *cpu);
    /* Ask, then restart Lovelock. */
    void (*restart)(void *user);
    void (*log)(void *user, const char *line);
    /* Optional: leave, asking about unsaved progress.  Returns 0 if it cannot ask;
     * the game's own Quit, which does, then runs instead. */
    int (*quit)(void *user);
} HostHubHost;

/* Register the other pages first or later; entries of pages that do not exist are
 * left out.  Returns 0, or -1 if the registry is full. */
int host_hub_register(HostPages *pages, const HostHubHost *host);

/* Follow the game and the command in progress.  Call from the UI poll. */
void host_hub_poll(unsigned long now_ms);

/* Show a short message in the hub, if it is open: status text that the game
 * picture shows otherwise would be hidden behind it. */
void host_hub_notice(const char *text, int is_error);

/* Whether an entry shows this action's shortcut, which should then work here. */
int host_hub_shows_action(const char *action);

/* ---- for tests ---------------------------------------------------------- */

/* Listed entries, top to bottom. */
int host_hub_count(void);
const char *host_hub_id(int row);
int host_hub_selected(void);
const char *host_hub_message(void);
/* Client px rect of a row; 0 if it is not visible. */
int host_hub_row(int row, HwRect *out);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_PAGE_HUB_H */
